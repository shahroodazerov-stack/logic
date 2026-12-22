/* LINK: AudioToolbox CoreAudio CoreFoundation system */
/* ExtAudioFile: conversion on the way in and out, exact lengths, seeking, async writing. */
#include <AudioToolbox/AudioToolbox.h>
#include <stdlib.h>
#include <unistd.h>
#include "check.h"

static const char *path = "/tmp/guest-extaudiofile";
static CFURLRef url(void) { return CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, strlen(path), false); }
static AudioStreamBasicDescription pcm(double rate, UInt32 channels, UInt32 bits, UInt32 flags)
{
	const UInt32 b = bits / 8 * (flags & kAudioFormatFlagIsNonInterleaved ? 1 : channels);
	return (AudioStreamBasicDescription){ rate, kAudioFormatLinearPCM, flags, b, 1, b, channels, bits, 0 };
}
static AudioStreamBasicDescription floats(double rate, UInt32 channels) { return pcm(rate, channels, 32, kAudioFormatFlagsNativeFloatPacked); }
static float tone(SInt64 frame, UInt32 channel, double rate) { return 0.5 * sin(2 * M_PI * (channel ? 660 : 440) * frame / rate); }
enum { Seconds = 2 };

static OSStatus set_client(ExtAudioFileRef f, AudioStreamBasicDescription c) { return ExtAudioFileSetProperty(f, kExtAudioFileProperty_ClientDataFormat, sizeof c, &c); }
static SInt64 length(ExtAudioFileRef f)
{
	SInt64 n = -1;
	UInt32 size = sizeof n;
	CHECK_EQ(ExtAudioFileGetProperty(f, kExtAudioFileProperty_FileLengthFrames, &size, &n), noErr);
	return n;
}

static void write_tone(UInt32 type, AudioStreamBasicDescription format, double rate, bool async)
{
	CFURLRef u = url();
	ExtAudioFileRef f = NULL;
	CHECK_EQ(ExtAudioFileCreateWithURL(u, type, &format, NULL, kAudioFileFlags_EraseFile, &f), noErr);
	CFRelease(u);
	if (!f) return;
	const UInt32 c = format.mChannelsPerFrame;
	CHECK_EQ(set_client(f, floats(rate, c)), noErr);
	if (async) CHECK_EQ(ExtAudioFileWriteAsync(f, 0, NULL), noErr);
	static float block[2 * 1111];
	for (SInt64 at = 0, total = Seconds * rate; at < total;)
	{
		const UInt32 n = total - at < 1111 ? total - at : 1111;
		for (UInt32 i = 0; i < n * c; i++) block[i] = tone(at + i / c, i % c, rate);
		AudioBufferList l = { 1, { { c, n * c * 4, block } } };
		OSStatus err;
		while ((err = async ? ExtAudioFileWriteAsync(f, n, &l) : ExtAudioFileWrite(f, n, &l)) == kExtAudioFileError_AsyncWriteBufferOverflow) usleep(1000);
		CHECK_EQ(err, noErr);
		if (err) break;
		at += n;
	}
	CHECK_EQ(ExtAudioFileDispose(f), noErr);
}

/* The largest difference from the tone over the frames read, away from the ends of a lossy file. */
static double read_back(double fileRate, double rate, UInt32 channels, SInt64 seek)
{
	CFURLRef u = url();
	ExtAudioFileRef f = NULL;
	CHECK_EQ(ExtAudioFileOpenURL(u, &f), noErr);
	CFRelease(u);
	if (!f) return 1;
	CHECK_EQ(length(f), Seconds * fileRate);
	CHECK_EQ(set_client(f, floats(rate, channels)), noErr);
	CHECK_EQ(ExtAudioFileSeek(f, seek), noErr);
	const SInt64 start = llround(seek * rate / fileRate), total = Seconds * rate;
	SInt64 at = start;
	double worst = 0;
	for (;;)
	{
		float block[2 * 777];
		UInt32 n = 777;
		AudioBufferList l = { 1, { { channels, n * channels * 4, block } } };
		CHECK_EQ(ExtAudioFileRead(f, &n, &l), noErr);
		if (!n) break;
		for (UInt32 i = 0; i < n * channels; i++)
			if (at + i / channels > 1500 && at + i / channels < total - 1500)
				worst = fmax(worst, fabs(block[i] - tone(at + i / channels, i % channels, rate)));
		at += n;
		if (at > total * 2) break;
	}
	CHECK(llabs(at - total) <= (fileRate == rate ? 0 : 1), "read to %lld of %lld", at, total);
	SInt64 tell = -1;
	CHECK_EQ(ExtAudioFileTell(f, &tell), noErr);
	CHECK(llabs(tell - (SInt64)(Seconds * fileRate)) <= (fileRate == rate ? 0 : 1), "tell %lld", tell);
	CHECK_EQ(ExtAudioFileDispose(f), noErr);
	return worst;
}

static void linear(void)
{
	const struct { UInt32 type, bits, flags; double tolerance; } t[] = {
		{ kAudioFileWAVEType, 16, kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked, 1.0 / 32000 },
		{ kAudioFileAIFFType, 24, kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked | kAudioFormatFlagIsBigEndian, 1e-6 },
		{ kAudioFileCAFType, 32, kAudioFormatFlagsNativeFloatPacked, 0 } };
	for (int i = 0; i < 3; i++)
	{
		write_tone(t[i].type, pcm(48000, 2, t[i].bits, t[i].flags), 48000, false);
		for (SInt64 seek = 0; seek < 96000; seek += 31333) CHECK(read_back(48000, 48000, 2, seek) <= t[i].tolerance);
		write_tone(t[i].type, pcm(48000, 2, t[i].bits, t[i].flags), 48000, true);
		CHECK(read_back(48000, 48000, 2, 0) <= t[i].tolerance);
	}
}

static void rates(void)
{
	write_tone(kAudioFileCAFType, floats(48000, 2), 44100, false);
	CHECK(read_back(48000, 48000, 2, 0) < 0.002, "error %g", read_back(48000, 48000, 2, 0));
	CHECK(read_back(48000, 44100, 2, 0) < 0.002);
	CHECK(read_back(48000, 96000, 2, 40001) < 0.002);
}

static void encoded(void)
{
	const struct { UInt32 type, format; double tolerance; } t[] = { { kAudioFileM4AType, kAudioFormatAppleLossless, 1.0 / 32000 }, { kAudioFileCAFType, kAudioFormatAppleLossless, 1.0 / 32000 },
		{ kAudioFileM4AType, kAudioFormatMPEG4AAC, 0.05 }, { kAudioFileCAFType, kAudioFormatMPEG4AAC, 0.05 }, { kAudioFileCAFType, kAudioFormatAppleIMA4, 0.05 } };
	for (int i = 0; i < 5; i++)
	{
		AudioStreamBasicDescription f = { .mSampleRate = 48000, .mFormatID = t[i].format, .mChannelsPerFrame = 2, .mFormatFlags = t[i].format == kAudioFormatAppleLossless ? kAppleLosslessFormatFlag_16BitSourceData : 0 };
		write_tone(t[i].type, f, 48000, false);
		for (SInt64 seek = 0; seek < 96000; seek += 31333)
		{
			const double e = read_back(48000, 48000, 2, seek);
			CHECK(e <= t[i].tolerance, "file %d from %lld: error %g", i, seek, e);
		}
	}
}

static void order_and_errors(void)
{
	CFURLRef u = url();
	ExtAudioFileRef f = NULL;
	const AudioStreamBasicDescription file = pcm(48000, 2, 16, kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked);
	unlink(path);
	CHECK(ExtAudioFileOpenURL(u, &f) != noErr && !f);
	CHECK_EQ(ExtAudioFileCreateWithURL(u, kAudioFileWAVEType, &file, &(AudioChannelLayout){ .mChannelLayoutTag = kAudioChannelLayoutTag_MPEG_5_1_A }, 0, &f), kExtAudioFileError_InvalidChannelMap);
	CHECK_EQ(ExtAudioFileCreateWithURL(u, kAudioFileWAVEType, &file, NULL, 0, &f), noErr);
	CHECK_EQ(ExtAudioFileSeek(f, 0), kExtAudioFileError_InvalidSeek);
	short s[200] = { 0 };
	UInt32 n = 100;
	AudioBufferList l = { 1, { { 2, sizeof s, s } } };
	CHECK_EQ(ExtAudioFileRead(f, &n, &l), kExtAudioFileError_InvalidOperationOrder);
	CHECK_EQ(ExtAudioFileSetProperty(f, 'zzzz', 4, &n), kExtAudioFileError_InvalidProperty);
	CHECK_EQ(ExtAudioFileSetProperty(f, kExtAudioFileProperty_ClientDataFormat, 4, &n), kExtAudioFileError_InvalidPropertySize);
	AudioStreamBasicDescription bad = file;
	bad.mFormatID = kAudioFormatMPEG4AAC;
	CHECK_EQ(set_client(f, bad), kExtAudioFileError_NonPCMClientFormat);
	CHECK_EQ(ExtAudioFileWrite(f, 100, &l), noErr);
	CHECK_EQ(ExtAudioFileWrite(f, 101, &l), kAudio_ParamError);
	CHECK_EQ(set_client(f, floats(48000, 2)), kExtAudioFileError_InvalidOperationOrder);
	CHECK_EQ(length(f), 100);
	CHECK_EQ(ExtAudioFileDispose(f), noErr);
	CHECK_EQ(ExtAudioFileCreateWithURL(u, kAudioFileWAVEType, &file, NULL, 0, &f), kAudioFilePermissionsError);
	CFRelease(u);
}

static void surround(void)
{
	/* The file is L R C LFE Ls Rs, the client asks for L C R Ls Rs LFE, split into buffers. */
	const AudioStreamBasicDescription file = pcm(48000, 6, 16, kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked),
		client = pcm(48000, 6, 16, kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked | kAudioFormatFlagIsNonInterleaved);
	const AudioChannelLayout a = { .mChannelLayoutTag = kAudioChannelLayoutTag_MPEG_5_1_A }, c = { .mChannelLayoutTag = kAudioChannelLayoutTag_MPEG_5_1_C };
	CFURLRef u = url();
	ExtAudioFileRef f = NULL;
	CHECK_EQ(ExtAudioFileCreateWithURL(u, kAudioFileCAFType, &file, &a, kAudioFileFlags_EraseFile, &f), noErr);
	short s[600], out[6][100];
	for (int i = 0; i < 600; i++) s[i] = i % 6 * 1000 + i / 6;
	AudioBufferList l = { 1, { { 6, sizeof s, s } } };
	CHECK_EQ(ExtAudioFileWrite(f, 100, &l), noErr);
	CHECK_EQ(ExtAudioFileDispose(f), noErr);
	CHECK_EQ(ExtAudioFileOpenURL(u, &f), noErr);
	CFRelease(u);
	CHECK_EQ(set_client(f, client), noErr);
	CHECK_EQ(ExtAudioFileSetProperty(f, kExtAudioFileProperty_ClientChannelLayout, sizeof c, &c), noErr);
	struct { UInt32 n; AudioBuffer b[6]; } split = { 6 };
	for (int i = 0; i < 6; i++) split.b[i] = (AudioBuffer){ 1, 200, out[i] };
	UInt32 n = 100;
	CHECK_EQ(ExtAudioFileRead(f, &n, (AudioBufferList *)&split), noErr);
	CHECK_EQ(n, 100);
	const int from[] = { 0, 2, 1, 4, 5, 3 };
	for (int i = 0; i < 6; i++) CHECK_EQ(out[i][99], from[i] * 1000 + 99);
	CHECK_EQ(ExtAudioFileDispose(f), noErr);
}

int main(void)
{
	CASE(linear); CASE(rates); CASE(encoded); CASE(order_and_errors); CASE(surround);
	unlink(path);
	return CHECK_DONE();
}
