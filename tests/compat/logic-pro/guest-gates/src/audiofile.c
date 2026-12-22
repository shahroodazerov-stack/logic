/* LINK: AudioToolbox CoreFoundation */
/* AudioFile: what is written must come back, for every type and format it
 * says it can write; damaged and oversized files must fail truthfully. With a
 * directory argument the files are also left there for an independent reader. */
#include "check.h"
#include <AudioToolbox/AudioToolbox.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

static UInt32 seed = 1;
static UInt32 rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }

/* A file in memory in which pages of zeros take no room, so it can be huge. */
enum { Page = 65536, Pages = 1 << 18 };
struct store { UInt8 *page[Pages]; SInt64 size, limit; int noWrites; };
static struct store *new_store(void) { struct store *s = calloc(1, sizeof *s); s->limit = (SInt64)Page * Pages; return s; }
static void free_store(struct store *s) { for (int i = 0; i < Pages; i++) free(s->page[i]); free(s); }
static OSStatus get_bytes(void *p, SInt64 at, UInt32 n, void *to, UInt32 *got)
{
	struct store *s = p; *got = 0;
	while (n && at >= 0 && at < s->size) {
		UInt32 step = Page - at % Page; if (step > n) step = n; if (step > s->size - at) step = s->size - at;
		const UInt8 *page = s->page[at / Page];
		if (page) memcpy(to, page + at % Page, step); else memset(to, 0, step);
		at += step; n -= step; *got += step; to = (char *)to + step;
	}
	return 0;
}
static OSStatus put_bytes(void *p, SInt64 at, UInt32 n, const void *from, UInt32 *done)
{
	static const UInt8 zeros[Page]; struct store *s = p; *done = 0;
	if (s->noWrites) return kAudioFilePermissionsError;
	while (n) {
		if (at >= s->limit) return dskFulErr;
		UInt32 step = Page - at % Page; if (step > n) step = n; if (step > s->limit - at) step = s->limit - at;
		UInt8 **page = &s->page[at / Page];
		if (!*page && memcmp(from, zeros, step)) *page = calloc(1, Page);
		if (*page) memcpy(*page + at % Page, from, step);
		at += step; n -= step; *done += step; from = (const char *)from + step; if (at > s->size) s->size = at;
	}
	return 0;
}
static SInt64 get_size(void *p) { return ((struct store *)p)->size; }
static OSStatus set_size(void *p, SInt64 n)
{
	struct store *s = p; if (n > s->limit) return dskFulErr;
	for (SInt64 i = n; i < s->size; ) { UInt32 done, step = Page - i % Page; if (step > s->size - i) step = s->size - i; if (s->page[i / Page]) memset(s->page[i / Page] + i % Page, 0, step); (void)done; i += step; }
	s->size = n; return 0;
}
static OSStatus create(struct store *s, UInt32 type, const AudioStreamBasicDescription *f, UInt32 flags, AudioFileID *a)
{ return AudioFileInitializeWithCallbacks(s, get_bytes, put_bytes, get_size, set_size, type, f, flags, a); }
static OSStatus reopen(struct store *s, AudioFileID *a) { return AudioFileOpenWithCallbacks(s, get_bytes, NULL, get_size, NULL, 0, a); }
static OSStatus edit(struct store *s, AudioFileID *a) { return AudioFileOpenWithCallbacks(s, get_bytes, put_bytes, get_size, set_size, 0, a); }

static const char *directory; static int saved;
static void save(struct store *s, const char *extension)
{
	if (!directory) return;
	char path[1024]; snprintf(path, sizeof path, "%s/%03d.%s", directory, saved++, extension);
	FILE *f = fopen(path, "wb"); void *b = malloc(s->size); UInt32 got; get_bytes(s, 0, s->size, b, &got);
	CHECK(f && fwrite(b, 1, got, f) == got, "%s", path); if (f) fclose(f); free(b);
}
static const char *extension(UInt32 type)
{
	switch (type) { case kAudioFileWAVEType: case kAudioFileRF64Type: return "wav"; case kAudioFileAIFFType: return "aiff"; case kAudioFileAIFCType: return "aifc"; case kAudioFileCAFType: return "caf";
		case kAudioFileNextType: return "au"; case kAudioFileFLACType: return "flac"; case kAudioFileAAC_ADTSType: return "aac"; default: return "m4a"; }
}
static SInt64 number(AudioFileID a, UInt32 id)
{
	SInt64 v = 0; UInt32 size = 0, w; CHECK_EQ(AudioFileGetPropertyInfo(a, id, &size, &w), 0); CHECK(size == 4 || size == 8, "size %u", size);
	CHECK_EQ(AudioFileGetProperty(a, id, &size, &v), 0); return v;
}
static UInt32 number32(AudioFileID a, UInt32 id) { return (UInt32)number(a, id); }

static void round_trip(UInt32 type, AudioStreamBasicDescription f)
{
	enum { Frames = 3001 };
	const UInt32 bpp = f.mBytesPerPacket, bytes = Frames * bpp; UInt8 *in = malloc(bytes), *out = malloc(bytes + 64);
	for (UInt32 i = 0; i < bytes; i++) in[i] = rnd();
	/* Random bits as floats would include values no reader can print. */
	if (f.mFormatID == kAudioFormatLinearPCM && f.mFormatFlags & kAudioFormatFlagIsFloat) for (UInt32 i = 0; i < bytes / (f.mBitsPerChannel / 8); i++) {
		UInt8 v[8]; if (f.mBitsPerChannel == 32) { float x = (int)rnd() / 2147483648.f; memcpy(v, &x, 4); } else { double x = (int)rnd() / 2147483648.; memcpy(v, &x, 8); }
		const int n = f.mBitsPerChannel / 8; for (int k = 0; k < n; k++) in[i * n + k] = v[f.mFormatFlags & kAudioFormatFlagIsBigEndian ? n - 1 - k : k]; }
	struct store *s = new_store(); AudioFileID a = NULL;
	CHECK_EQ(create(s, type, &f, rnd() & 1 ? kAudioFileFlags_DontPageAlignAudioData : 0, &a), 0); if (!a) goto done;
	for (UInt32 at = 0; at < Frames; ) { UInt32 n = 1 + rnd() % 700; if (n > Frames - at) n = Frames - at;
		if (at & 1) { UInt32 m = n; CHECK_EQ(AudioFileWritePackets(a, 0, n * bpp, NULL, at, &m, in + at * bpp), 0); CHECK_EQ(m, n); }
		else { UInt32 m = n * bpp; CHECK_EQ(AudioFileWriteBytes(a, 0, (SInt64)at * bpp, &m, in + at * bpp), 0); CHECK_EQ(m, n * bpp); }
		at += n; }
	UInt32 n = 5; CHECK_EQ(AudioFileWritePackets(a, 0, 5 * bpp, NULL, 100, &n, in + 100 * bpp), 0); /* over what is there */
	CHECK_EQ(AudioFileClose(a), 0); save(s, extension(type)); a = NULL;
	CHECK_EQ(reopen(s, &a), 0); if (!a) goto done;
	CHECK_EQ(number32(a, kAudioFilePropertyFileFormat), type);
	AudioStreamBasicDescription g; UInt32 size = sizeof g; CHECK_EQ(AudioFileGetProperty(a, kAudioFilePropertyDataFormat, &size, &g), 0);
	CHECK(g.mSampleRate == f.mSampleRate && g.mFormatID == f.mFormatID && g.mBytesPerPacket == bpp && g.mFramesPerPacket == f.mFramesPerPacket && g.mChannelsPerFrame == f.mChannelsPerFrame, "format of %.4s", (char *)&type);
	if (f.mFormatID == kAudioFormatLinearPCM) { CHECK_EQ(g.mBitsPerChannel, f.mBitsPerChannel); const UInt32 care = f.mBitsPerChannel == 8 ? ~(UInt32)kAudioFormatFlagIsBigEndian : ~0u; CHECK_EQ(g.mFormatFlags & care, f.mFormatFlags & care); }
	CHECK_EQ(number(a, kAudioFilePropertyAudioDataByteCount), bytes); CHECK_EQ(number(a, kAudioFilePropertyAudioDataPacketCount), Frames);
	CHECK_EQ(number32(a, kAudioFilePropertyMaximumPacketSize), bpp); CHECK_EQ(number32(a, kAudioFilePropertyPacketSizeUpperBound), bpp);
	CHECK_EQ(number32(a, kAudioFilePropertyIsOptimized), 1);
	double seconds; size = 8; CHECK_EQ(AudioFileGetProperty(a, kAudioFilePropertyEstimatedDuration, &size, &seconds), 0); CHECK_NEAR(seconds, Frames * (double)f.mFramesPerPacket / f.mSampleRate, 1e-9);
	CHECK_NEAR(number32(a, kAudioFilePropertyBitRate), bpp * 8. * f.mSampleRate / f.mFramesPerPacket, 1);
	size = bytes; CHECK_EQ(AudioFileReadBytes(a, 0, 0, &size, out), 0); CHECK(size == bytes && !memcmp(in, out, bytes), "every byte");
	for (int i = 0; i < 40; i++) {
		const UInt32 at = i ? rnd() % Frames : Frames - 1, want = 1 + rnd() % 400, have = want < Frames - at ? want : Frames - at; n = want; size = want * bpp; if (size > bytes) size = bytes;
		const OSStatus r = AudioFileReadPacketData(a, 0, &size, NULL, at, &n, out);
		CHECK_EQ(r, have < want ? kAudioFileEndOfFileError : 0); CHECK_EQ(n, have); CHECK_EQ(size, have * bpp); CHECK(!memcmp(in + at * bpp, out, size), "seek to %u", at); }
	n = 1; size = bpp; CHECK_EQ(AudioFileReadPacketData(a, 0, &size, NULL, Frames, &n, out), kAudioFileEndOfFileError); CHECK(n == 0 && size == 0, "past the end");
	n = 1; CHECK_EQ(AudioFileReadPackets(a, 0, &size, NULL, 1ll << 60, &n, out), kAudioFileEndOfFileError); CHECK_EQ(n, 0);
	n = 1; size = bpp; CHECK_EQ(AudioFileReadPacketData(a, 0, &size, NULL, -1, &n, out), kAudio_ParamError);
	n = 1; CHECK_EQ(AudioFileWritePackets(a, 0, bpp, NULL, 0, &n, in), kAudioFilePermissionsError);
	CHECK_EQ(AudioFileClose(a), 0);
	/* Add to a finished file. */
	CHECK_EQ(edit(s, &a), 0); n = 7; CHECK_EQ(AudioFileWritePackets(a, 0, 7 * bpp, NULL, Frames, &n, in), 0); n = 1; CHECK_EQ(AudioFileWritePackets(a, 0, bpp, NULL, Frames + 9, &n, in), kAudioFileInvalidPacketOffsetError); CHECK_EQ(AudioFileClose(a), 0);
	CHECK_EQ(reopen(s, &a), 0); CHECK_EQ(number(a, kAudioFilePropertyAudioDataPacketCount), Frames + 7); n = 7; size = 7 * bpp; CHECK_EQ(AudioFileReadPacketData(a, 0, &size, NULL, Frames, &n, out), 0); CHECK(!memcmp(in, out, 7 * bpp), "added"); AudioFileClose(a);
done: free(in); free(out); free_store(s);
}

static void constant_formats_round_trip(void)
{
	UInt32 types[32], size = sizeof types; CHECK_EQ(AudioFileGetGlobalInfo(kAudioFileGlobalInfo_WritableTypes, 0, NULL, &size, types), 0); int tried = 0;
	const UInt32 formats[] = { kAudioFormatLinearPCM, kAudioFormatULaw, kAudioFormatALaw }, channels[] = { 1, 2, 6 }; const double rates[] = { 44100, 96000, 48000 };
	for (UInt32 t = 0; t < size / 4; t++) for (int f = 0; f < 3; f++) {
		AudioFileTypeAndFormatID q = { types[t], formats[f] }; AudioStreamBasicDescription d[32]; UInt32 n = sizeof d;
		const OSStatus r = AudioFileGetGlobalInfo(kAudioFileGlobalInfo_AvailableStreamDescriptionsForFormat, sizeof q, &q, &n, d);
		if (r) { CHECK_EQ(r, kAudioFileUnsupportedDataFormatError); continue; }
		for (UInt32 i = 0; i < n / sizeof d[0]; i++) for (int c = 0; c < 3; c++) {
			AudioStreamBasicDescription x = d[i]; x.mSampleRate = rates[c]; x.mChannelsPerFrame = channels[c]; x.mFramesPerPacket = 1;
			x.mBytesPerFrame = x.mBytesPerPacket = x.mBitsPerChannel / 8 * channels[c]; round_trip(types[t], x); tried++; } }
	const AudioStreamBasicDescription ima = { 44100, kAudioFormatAppleIMA4, 0, 68, 64, 0, 2, 0, 0 }; round_trip(kAudioFileAIFCType, ima); round_trip(kAudioFileCAFType, ima);
	CHECK(tried >= 100, "%d combinations", tried);
}

static void rejected_formats(void)
{
	const UInt32 F = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked, I = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked, B = kAudioFormatFlagIsBigEndian;
	struct { UInt32 type; AudioStreamBasicDescription f; OSStatus want; } t[] = {
		{ kAudioFileWAVEType, { 48000, 'lpcm', I | B, 2, 1, 2, 1, 16 }, kAudioFileUnsupportedDataFormatError },
		{ kAudioFileAIFFType, { 48000, 'lpcm', I, 2, 1, 2, 1, 16 }, kAudioFileUnsupportedDataFormatError },
		{ kAudioFileAIFFType, { 48000, 'lpcm', F | B, 4, 1, 4, 1, 32 }, kAudioFileUnsupportedDataFormatError },
		{ kAudioFileWAVEType, { 48000, 'lpcm', F | kAudioFormatFlagIsNonInterleaved, 4, 1, 4, 2, 32 }, kAudioFileUnsupportedDataFormatError },
		{ kAudioFileWAVEType, { 0, 'lpcm', I, 2, 1, 2, 1, 16 }, kAudioFileUnsupportedDataFormatError },
		{ kAudioFileWAVEType, { 48000, 'lpcm', I, 0, 1, 0, 0, 16 }, kAudioFileUnsupportedDataFormatError },
		{ kAudioFileM4AType, { 48000, 'lpcm', I, 2, 1, 2, 1, 16 }, kAudioFileUnsupportedDataFormatError },
		{ kAudioFileMP3Type, { 48000, kAudioFormatMPEGLayer3, 0, 0, 1152, 0, 2, 0 }, kAudioFileUnsupportedFileTypeError },
		{ 'nope', { 48000, 'lpcm', I, 2, 1, 2, 1, 16 }, kAudioFileUnsupportedFileTypeError } };
	for (int i = 0; i < 9; i++) { struct store *s = new_store(); AudioFileID a = (AudioFileID)1; CHECK_EQ(create(s, t[i].type, &t[i].f, 0, &a), t[i].want); CHECK(!a && !s->size, "nothing written for %d", i); free_store(s); }
	struct store *s = new_store(); AudioFileID a; CHECK(reopen(s, &a) != 0, "empty"); UInt32 n; put_bytes(s, 0, 64, "This is not a sound file at all, however long you look at it.....", &n); CHECK_EQ(reopen(s, &a), kAudioFileUnsupportedFileTypeError); free_store(s);
	CHECK_EQ(AudioFileClose(NULL), kAudio_ParamError); CHECK_EQ(AudioFileOpenURL(NULL, 1, 0, &a), kAudio_ParamError);
}

/* Packets from the real encoders. */
struct coded { AudioStreamBasicDescription f; UInt8 *data, cookie[256]; AudioStreamPacketDescription d[400]; UInt32 count, bytes, cookieSize; AudioConverterPrimeInfo prime; };
struct source { const float *data; UInt32 frames, at, channels; };
static OSStatus supply(AudioConverterRef c, UInt32 *n, AudioBufferList *l, AudioStreamPacketDescription **d, void *p)
{
	struct source *s = p; if (*n > s->frames - s->at) *n = s->frames - s->at;
	l->mBuffers[0].mData = (void *)(s->data + s->at * s->channels); l->mBuffers[0].mDataByteSize = *n * s->channels * 4; s->at += *n; return 0;
}
enum { Length = 50001 };
static void encode(UInt32 format, int channels, struct coded *k)
{
	const AudioStreamBasicDescription pcm = { 44100, 'lpcm', kAudioFormatFlagsNativeFloatPacked, 4 * channels, 1, 4 * channels, channels, 32 };
	AudioStreamBasicDescription out = { 44100, format, format == kAudioFormatFLAC || format == kAudioFormatAppleLossless ? 1 : 0, 0, 0, 0, channels, 0 };
	float *in = malloc(Length * channels * 4); for (int i = 0; i < Length; i++) for (int c = 0; c < channels; c++) in[i * channels + c] = .4f * sinf(i * (.03f + c * .011f)) * (.5f + .5f * sinf(i * 1e-4f));
	memset(k, 0, sizeof *k); k->data = malloc(1 << 20); AudioConverterRef c = NULL; CHECK_EQ(AudioConverterNew(&pcm, &out, &c), 0);
	struct source s = { in, Length, 0, channels }; UInt32 max = 0, size = 4; AudioConverterGetProperty(c, kAudioConverterPropertyMaximumOutputPacketSize, &size, &max);
	for (;;) { UInt32 n = 1; AudioBufferList l = { 1, { { channels, max, k->data + k->bytes } } }; if (k->count == 400 || k->bytes + max > 1 << 20) { CHECK(0, "room"); break; }
		CHECK_EQ(AudioConverterFillComplexBuffer(c, supply, &s, &n, &l, &k->d[k->count]), 0); if (!n) break;
		k->d[k->count].mStartOffset = k->bytes; k->bytes += k->d[k->count++].mDataByteSize; }
	size = sizeof k->f; AudioConverterGetProperty(c, kAudioConverterCurrentOutputStreamDescription, &size, &k->f); size = sizeof k->prime; AudioConverterGetProperty(c, kAudioConverterPrimeInfo, &size, &k->prime);
	k->cookieSize = sizeof k->cookie; if (AudioConverterGetProperty(c, kAudioConverterCompressionMagicCookie, &k->cookieSize, k->cookie)) k->cookieSize = 0;
	AudioConverterDispose(c); free(in);
}
static void write_coded(struct store *s, UInt32 type, struct coded *k)
{
	AudioFileID a = NULL; CHECK_EQ(create(s, type, &k->f, 0, &a), 0); if (!a) return;
	if (k->cookieSize && type != kAudioFileAAC_ADTSType) CHECK_EQ(AudioFileSetProperty(a, kAudioFilePropertyMagicCookieData, k->cookieSize, k->cookie), 0);
	for (UInt32 at = 0; at < k->count; ) { UInt32 n = 1 + rnd() % 9; if (n > k->count - at) n = k->count - at; const UInt32 want = n;
		CHECK_EQ(AudioFileWritePackets(a, 0, k->bytes, k->d + at, at, &n, k->data), 0); CHECK_EQ(n, want); at += want; }
	UInt32 n = 1; CHECK_EQ(AudioFileWritePackets(a, 0, k->bytes, k->d, 0, &n, k->data), kAudioFileInvalidPacketOffsetError);
	if (type != kAudioFileAAC_ADTSType) { const AudioFilePacketTableInfo t = { Length, k->prime.leadingFrames, k->prime.trailingFrames }; CHECK_EQ(AudioFileSetProperty(a, kAudioFilePropertyPacketTableInfo, sizeof t, &t), 0); }
	CHECK_EQ(AudioFileClose(a), 0);
}
static const struct { UInt32 type, format; } kinds[] = { { kAudioFileCAFType, kAudioFormatMPEG4AAC }, { kAudioFileCAFType, kAudioFormatAppleLossless }, { kAudioFileCAFType, kAudioFormatFLAC }, { kAudioFileM4AType, kAudioFormatMPEG4AAC },
	{ kAudioFileM4AType, kAudioFormatAppleLossless }, { kAudioFileMPEG4Type, kAudioFormatMPEG4AAC }, { kAudioFileM4BType, kAudioFormatMPEG4AAC }, { kAudioFileAAC_ADTSType, kAudioFormatMPEG4AAC }, { kAudioFileFLACType, kAudioFormatFLAC } };
enum { Kinds = sizeof kinds / sizeof kinds[0] };

static void variable_packets(void)
{
	for (int i = 0; i < Kinds * 2; i++) {
		static struct coded k; encode(kinds[i / 2].format, 1 + i % 2, &k); struct store *s = new_store(); const UInt32 type = kinds[i / 2].type; write_coded(s, type, &k); save(s, extension(type));
		AudioFileID a = NULL; CHECK_EQ(reopen(s, &a), 0); if (!a) { printf("  kind %d\n", i / 2); free_store(s); continue; }
		CHECK_EQ(number32(a, kAudioFilePropertyFileFormat), type); CHECK_EQ(number(a, kAudioFilePropertyAudioDataPacketCount), k.count);
		AudioStreamBasicDescription g; UInt32 size = sizeof g; AudioFileGetProperty(a, kAudioFilePropertyDataFormat, &size, &g);
		CHECK(g.mFormatID == k.f.mFormatID && g.mSampleRate == 44100 && g.mChannelsPerFrame == k.f.mChannelsPerFrame && !g.mBytesPerPacket, "format of kind %d", i / 2);
		CHECK_EQ(g.mFramesPerPacket, k.f.mFramesPerPacket);
		UInt32 max = 0; for (UInt32 p = 0; p < k.count; p++) if (k.d[p].mDataByteSize > max) max = k.d[p].mDataByteSize;
		CHECK_EQ(number32(a, kAudioFilePropertyMaximumPacketSize), max);
		UInt8 *out = malloc(k.bytes); AudioStreamPacketDescription d[400]; UInt32 n = 400; size = k.bytes;
		CHECK_EQ(AudioFileReadPacketData(a, 0, &size, d, 0, &n, out), kAudioFileEndOfFileError); CHECK_EQ(n, k.count); CHECK_EQ(size, k.bytes); CHECK(!memcmp(out, k.data, k.bytes), "every byte of kind %d", i / 2);
		for (int j = 0; j < 30; j++) { const UInt32 at = rnd() % k.count; n = 1 + rnd() % 5; if (n > k.count - at) n = k.count - at; const UInt32 want = n; size = k.bytes;
			CHECK_EQ(AudioFileReadPacketData(a, 0, &size, d, at, &n, out), 0); CHECK_EQ(n, want); CHECK(!memcmp(out, k.data + k.d[at].mStartOffset, size), "packet %u", at);
			for (UInt32 p = 0; p < n; p++) { CHECK_EQ(d[p].mDataByteSize, k.d[at + p].mDataByteSize); CHECK_EQ(d[p].mStartOffset, k.d[at + p].mStartOffset - k.d[at].mStartOffset); if (!g.mFramesPerPacket) CHECK_EQ(d[p].mVariableFramesInPacket, k.d[at + p].mVariableFramesInPacket); } }
		/* Only as many whole packets as fit. */
		n = 3; size = k.d[0].mDataByteSize + k.d[1].mDataByteSize; CHECK_EQ(AudioFileReadPacketData(a, 0, &size, d, 0, &n, out), 0); CHECK_EQ(n, 2);
		n = 1; CHECK_EQ(AudioFileReadPacketData(a, 0, &size, NULL, 0, &n, out), kAudio_ParamError);
		if (type != kAudioFileAAC_ADTSType) {
			AudioFilePacketTableInfo t = { 0 }; size = sizeof t; CHECK_EQ(AudioFileGetProperty(a, kAudioFilePropertyPacketTableInfo, &size, &t), 0); CHECK_EQ(t.mNumberValidFrames, Length);
			if (type != kAudioFileFLACType) { CHECK_EQ(t.mPrimingFrames, k.prime.leadingFrames); CHECK_EQ(t.mRemainderFrames, k.prime.trailingFrames); }
			UInt8 cookie[256]; size = sizeof cookie; CHECK_EQ(AudioFileGetProperty(a, kAudioFilePropertyMagicCookieData, &size, cookie), 0); CHECK_EQ(size, k.cookieSize); if (type != kAudioFileFLACType) CHECK(!memcmp(cookie, k.cookie, size), "cookie"); }
		else { UInt8 cookie[256]; UInt32 w; size = 0; CHECK_EQ(AudioFileGetPropertyInfo(a, kAudioFilePropertyMagicCookieData, &size, &w), 0); size = sizeof cookie; CHECK_EQ(AudioFileGetProperty(a, kAudioFilePropertyMagicCookieData, &size, cookie), 0); }
		for (UInt32 p = 0, frame = 0, byte = 0; p < k.count; p++) {
			const UInt32 frames = k.d[p].mVariableFramesInPacket ? k.d[p].mVariableFramesInPacket : k.f.mFramesPerPacket; AudioFramePacketTranslation t = { -1, p, 9 }; size = sizeof t;
			CHECK_EQ(AudioFileGetProperty(a, kAudioFilePropertyPacketToFrame, &size, &t), 0); CHECK_EQ(t.mFrame, frame);
			t.mFrame = frame + frames - 1; CHECK_EQ(AudioFileGetProperty(a, kAudioFilePropertyFrameToPacket, &size, &t), 0); CHECK(t.mPacket == p && t.mFrameOffsetInPacket == frames - 1, "frame to packet %u", p);
			AudioBytePacketTranslation b = { -1, p, 9 }; size = sizeof b; CHECK_EQ(AudioFileGetProperty(a, kAudioFilePropertyPacketToByte, &size, &b), 0); if (type != kAudioFileAAC_ADTSType) CHECK_EQ(b.mByte, byte);
			b.mByte += k.d[p].mDataByteSize - 1; CHECK_EQ(AudioFileGetProperty(a, kAudioFilePropertyByteToPacket, &size, &b), 0); CHECK(b.mPacket == p && b.mByteOffsetInPacket == k.d[p].mDataByteSize - 1, "byte to packet %u", p);
			frame += frames; byte += k.d[p].mDataByteSize; }
		AudioFileClose(a); free(out); free(k.data); free_store(s); }
}

static CFStringRef text(CFDictionaryRef d, const char *key) { CFStringRef k = CFStringCreateWithCString(NULL, key, kCFStringEncodingUTF8), v = CFDictionaryGetValue(d, k); CFRelease(k); return v; }
static int same(CFStringRef a, const char *b) { char t[256] = ""; return a && CFStringGetCString(a, t, sizeof t, kCFStringEncodingUTF8) && !strcmp(t, b); }

static void metadata(void)
{
	const UInt32 types[] = { kAudioFileWAVEType, kAudioFileRF64Type, kAudioFileAIFFType, kAudioFileAIFCType, kAudioFileCAFType };
	for (int i = 0; i < 5; i++) {
		const UInt32 endian = types[i] == kAudioFileAIFFType || types[i] == kAudioFileAIFCType ? kAudioFormatFlagIsBigEndian : 0;
		const AudioStreamBasicDescription f = { 48000, 'lpcm', kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked | endian, 18, 1, 18, 6, 24 }; struct store *s = new_store(); AudioFileID a; CHECK_EQ(create(s, types[i], &f, 0, &a), 0);
		UInt8 data[18 * 11]; for (int k = 0; k < (int)sizeof data; k++) data[k] = k; UInt32 n = 11, size, w; CHECK_EQ(AudioFileWritePackets(a, 0, sizeof data, NULL, 0, &n, data), 0);
		CHECK_EQ(AudioFileSetUserData(a, 'AbCd', 0, 5, "hello"), 0); CHECK_EQ(AudioFileSetUserData(a, 'AbCd', 1, 4, "more"), 0); CHECK_EQ(AudioFileSetUserData(a, 'gone', 0, 4, "soon"), 0); CHECK_EQ(AudioFileRemoveUserData(a, 'gone', 0), 0);
		CHECK_EQ(AudioFileSetUserData(a, types[i] == kAudioFileCAFType ? 'desc' : endian ? 'COMM' : 'fmt ', 0, 4, "evil"), kAudioFileOperationNotSupportedError);
		CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
		CFDictionarySetValue(d, CFSTR("title"), CFSTR("A song")); CFDictionarySetValue(d, CFSTR("artist"), CFSTR("Someone")); CFDictionarySetValue(d, CFSTR("copyright"), CFSTR("odd"));
		CHECK_EQ(AudioFileSetProperty(a, kAudioFilePropertyInfoDictionary, sizeof d, &d), 0); CFRelease(d);
		struct { AudioFileMarkerList l; AudioFileMarker more[2]; } m; memset(&m, 0, sizeof m); m.l.mNumberMarkers = 3; const char *names[] = { "Verse", "Chorus!", "" };
		for (int k = 0; k < 3; k++) { m.l.mMarkers[k].mFramePosition = 2 + k * 4; m.l.mMarkers[k].mMarkerID = k + 1; m.l.mMarkers[k].mName = CFStringCreateWithCString(NULL, names[k], kCFStringEncodingUTF8); }
		CHECK_EQ(AudioFileSetProperty(a, kAudioFilePropertyMarkerList, NumAudioFileMarkersToNumBytes(3), &m), 0); CHECK_EQ(AudioFileSetProperty(a, kAudioFilePropertyMarkerList, 12, &m), kAudioFileBadPropertySizeError);
		for (int k = 0; k < 3; k++) CFRelease(m.l.mMarkers[k].mName);
		const AudioChannelLayout layout = { kAudioChannelLayoutTag_MPEG_5_1_A }; CHECK_EQ(AudioFileSetProperty(a, kAudioFilePropertyChannelLayout, offsetof(AudioChannelLayout, mChannelDescriptions), &layout), 0);
		CHECK_EQ(AudioFileClose(a), 0); save(s, extension(types[i]));
		for (int pass = 0; pass < 2; pass++) { /* the second time after adding sound to the finished file */
			CHECK_EQ(reopen(s, &a), 0); CHECK_EQ(number(a, kAudioFilePropertyAudioDataPacketCount), 11 + pass);
			UInt8 back[sizeof data]; size = sizeof back; CHECK_EQ(AudioFileReadBytes(a, 0, 0, &size, back), 0); CHECK(!memcmp(back, data, sizeof back), "sound");
			CHECK_EQ(AudioFileCountUserData(a, 'AbCd', &n), 0); CHECK_EQ(n, 2); CHECK_EQ(AudioFileCountUserData(a, 'gone', &n), 0); CHECK_EQ(n, 0);
			char b[16] = ""; CHECK_EQ(AudioFileGetUserDataSize(a, 'AbCd', 0, &size), 0); CHECK_EQ(size, 5); size = 16; CHECK_EQ(AudioFileGetUserData(a, 'AbCd', 0, &size, b), 0); CHECK(size == 5 && !memcmp(b, "hello", 5), "user data");
			size = 2; CHECK_EQ(AudioFileGetUserData(a, 'AbCd', 1, &size, b), 0); CHECK(size == 2 && !memcmp(b, "mollo", 5), "part of it"); CHECK_EQ(AudioFileGetUserDataSize(a, 'AbCd', 2, &size), kAudioFileInvalidChunkError);
			CHECK_EQ(AudioFileGetPropertyInfo(a, kAudioFilePropertyChunkIDs, &size, &w), 0); UInt32 ids[32]; int found = 0; CHECK_EQ(AudioFileGetProperty(a, kAudioFilePropertyChunkIDs, &size, ids), 0); for (UInt32 k = 0; k < size / 4; k++) found += ids[k] == 'AbCd'; CHECK_EQ(found, 2);
			CFDictionaryRef info; size = sizeof info; CHECK_EQ(AudioFileGetProperty(a, kAudioFilePropertyInfoDictionary, &size, &info), 0); CHECK(same(text(info, "title"), "A song") && same(text(info, "artist"), "Someone") && same(text(info, "copyright"), "odd"), "information, type %d", i);
			CHECK(text(info, kAFInfoDictionary_ApproximateDurationInSeconds) != NULL, "duration"); CFRelease(info);
			CHECK_EQ(AudioFileGetPropertyInfo(a, kAudioFilePropertyMarkerList, &size, &w), 0); CHECK_EQ(NumBytesToNumAudioFileMarkers(size), 3); CHECK_EQ(w, 0); memset(&m, 0, sizeof m); size = sizeof m; CHECK_EQ(AudioFileGetProperty(a, kAudioFilePropertyMarkerList, &size, &m), 0); CHECK_EQ(m.l.mNumberMarkers, 3);
			for (UInt32 k = 0; k < m.l.mNumberMarkers; k++) { CHECK(m.l.mMarkers[k].mFramePosition == 2 + k * 4 && m.l.mMarkers[k].mMarkerID == (SInt32)k + 1, "marker %u", k); CHECK(same(m.l.mMarkers[k].mName, names[k]), "name of marker %u, type %d", k, i); if (m.l.mMarkers[k].mName) CFRelease(m.l.mMarkers[k].mName); }
			AudioChannelLayout back2; size = sizeof back2; CHECK_EQ(AudioFileGetProperty(a, kAudioFilePropertyChannelLayout, &size, &back2), 0);
			CHECK(back2.mChannelLayoutTag == kAudioChannelLayoutTag_MPEG_5_1_A || (back2.mChannelLayoutTag == kAudioChannelLayoutTag_UseChannelBitmap && back2.mChannelBitmap == 0x3f), "layout %x", back2.mChannelLayoutTag);
			CFStringRef name = NULL; size = sizeof name; CHECK_EQ(AudioFileGetProperty(a, kAudioFilePropertyDataFormatName, &size, &name), 0); CHECK(name && CFStringGetLength(name) > 0, "format name"); if (name) CFRelease(name);
			CHECK_EQ(number32(a, kAudioFilePropertySourceBitDepth), 24); size = 1; CHECK_EQ(AudioFileGetProperty(a, kAudioFilePropertyFileFormat, &size, &n), kAudioFileBadPropertySizeError); CHECK_EQ(AudioFileGetPropertyInfo(a, 'zzzz', &size, &w), kAudioFileUnsupportedPropertyError);
			CHECK_EQ(AudioFileSetUserData(a, 'AbCd', 0, 1, "x"), kAudioFilePermissionsError); AudioFileClose(a);
			if (!pass) { CHECK_EQ(edit(s, &a), 0); n = 1; CHECK_EQ(AudioFileWritePackets(a, 0, 18, NULL, 11, &n, data), 0); CHECK_EQ(AudioFileClose(a), 0); } }
		free_store(s); }
}

static void global_information(void)
{
	UInt32 types[32], size = 0; CHECK_EQ(AudioFileGetGlobalInfoSize(kAudioFileGlobalInfo_ReadableTypes, 0, NULL, &size), 0); const UInt32 count = size / 4; CHECK(count >= 10 && size <= sizeof types, "%u types", count); CHECK_EQ(AudioFileGetGlobalInfo(kAudioFileGlobalInfo_ReadableTypes, 0, NULL, &size, types), 0);
	for (UInt32 i = 0; i < count; i++) {
		CFStringRef name = NULL; size = sizeof name; CHECK_EQ(AudioFileGetGlobalInfo(kAudioFileGlobalInfo_FileTypeName, 4, &types[i], &size, &name), 0); CHECK(name && CFStringGetLength(name), "name"); if (name) CFRelease(name);
		const UInt32 lists[][2] = { { kAudioFileGlobalInfo_ExtensionsForType, kAudioFileGlobalInfo_TypesForExtension }, { kAudioFileGlobalInfo_UTIsForType, kAudioFileGlobalInfo_TypesForUTI }, { kAudioFileGlobalInfo_MIMETypesForType, kAudioFileGlobalInfo_TypesForMIMEType } };
		for (int k = 0; k < 3; k++) { CFArrayRef l = NULL; size = sizeof l; CHECK_EQ(AudioFileGetGlobalInfo(lists[k][0], 4, &types[i], &size, &l), 0); CHECK(l && CFArrayGetCount(l), "list %d", k); if (!l) continue;
			for (CFIndex j = 0; j < CFArrayGetCount(l); j++) { CFStringRef v = CFArrayGetValueAtIndex(l, j); UInt32 back[32]; int found = 0; size = sizeof back; CHECK_EQ(AudioFileGetGlobalInfo(lists[k][1], sizeof v, &v, &size, back), 0); for (UInt32 b = 0; b < size / 4; b++) found += back[b] == types[i]; CHECK_EQ(found, 1); }
			CFRelease(l); }
		UInt32 formats[32]; size = sizeof formats; CHECK_EQ(AudioFileGetGlobalInfo(kAudioFileGlobalInfo_AvailableFormatIDs, 4, &types[i], &size, formats), 0); CHECK(size >= 4, "formats"); size = 3; CHECK_EQ(AudioFileGetGlobalInfo(kAudioFileGlobalInfo_AvailableFormatIDs, 4, &types[i], &size, formats), kAudioFileBadPropertySizeError); }
	const UInt32 all[] = { kAudioFileGlobalInfo_AllExtensions, kAudioFileGlobalInfo_AllUTIs, kAudioFileGlobalInfo_AllMIMETypes };
	for (int k = 0; k < 3; k++) { CFArrayRef l = NULL; size = sizeof l; CHECK_EQ(AudioFileGetGlobalInfo(all[k], 0, NULL, &size, &l), 0); CHECK(l && CFArrayGetCount(l) >= 5, "all"); if (l) CFRelease(l); }
	UInt32 bad = 'nope'; size = sizeof types; CHECK_EQ(AudioFileGetGlobalInfo(kAudioFileGlobalInfo_FileTypeName, 4, &bad, &size, types), kAudioFileUnsupportedFileTypeError); CHECK_EQ(AudioFileGetGlobalInfoSize('zzzz', 0, NULL, &size), kAudioFileUnsupportedPropertyError);
}

static void beyond_four_gigabytes(void)
{
	const AudioStreamBasicDescription f = { 192000, 'lpcm', kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked, 48, 1, 48, 24, 16 }; const UInt32 block = 48 << 20; UInt8 *zeros = calloc(1, block);
	const UInt32 types[] = { kAudioFileRF64Type, kAudioFileCAFType, kAudioFileWAVEType };
	for (int i = 0; i < 3; i++) {
		struct store *s = new_store(); AudioFileID a = NULL; CHECK_EQ(create(s, types[i], &f, 0, &a), 0); UInt32 n, on = 1; SInt64 at = 0; OSStatus r = 0; CHECK_EQ(AudioFileSetProperty(a, kAudioFilePropertyDeferSizeUpdates, 4, &on), 0);
		for (int k = 0; k < 100 && !r; k++) { n = block; r = AudioFileWriteBytes(a, 0, at, &n, zeros); at += n; }
		if (types[i] == kAudioFileWAVEType) { CHECK_EQ(r, kAudioFileDoesNotAllow64BitDataSizeError); CHECK(at < 1ll << 32 && at > (1ll << 32) - block - 65536, "stopped at %lld", at); }
		else { CHECK_EQ(r, 0); CHECK_EQ(at, 100ll * block); }
		UInt8 mark[48]; for (int k = 0; k < 48; k++) mark[k] = k + 1; n = 1; CHECK_EQ(AudioFileWritePackets(a, 0, 48, NULL, at / 48, &n, mark), 0); CHECK_EQ(AudioFileClose(a), 0);
		CHECK_EQ(reopen(s, &a), 0); CHECK_EQ(number(a, kAudioFilePropertyAudioDataByteCount), at + 48); CHECK_EQ(number(a, kAudioFilePropertyAudioDataPacketCount), at / 48 + 1);
		UInt8 back[96]; n = 2; UInt32 size = 96; CHECK_EQ(AudioFileReadPacketData(a, 0, &size, NULL, at / 48 - 1, &n, back), 0); CHECK(n == 2 && !back[47] && !memcmp(back + 48, mark, 48), "the last frame"); AudioFileClose(a); free_store(s); }
	free(zeros);
}

static UInt64 opened, refused;
static void exercise(struct store *s)
{
	AudioFileID a = NULL; static UInt8 out[65536]; AudioStreamPacketDescription d[64]; if (reopen(s, &a)) { refused++; CHECK(!a, "no file on failure"); return; } opened++;
	const UInt32 ids[] = { 'ffmt', 'dfmt', 'optm', 'mgic', 'bcnt', 'pcnt', 'psze', 'doff', 'cmap', 'mkls', 'pkub', 'edur', 'brat', 'pnfo', 'chid', 'info', 'flst', 'sbtd' }; union { UInt8 b[4096]; void *p; } u;
	SInt64 packets = -1, bytes = -1; UInt32 size = 8; AudioFileGetProperty(a, 'pcnt', &size, &packets); size = 8; AudioFileGetProperty(a, 'bcnt', &size, &bytes); CHECK(packets >= 0 && bytes >= 0 && bytes <= s->size && packets <= s->size + 1, "%lld packets, %lld bytes of %lld", packets, bytes, s->size);
	for (int i = 0; i < 18; i++) { size = sizeof u; const OSStatus r = AudioFileGetProperty(a, ids[i], &size, &u); if (r) continue; CHECK(size <= sizeof u, "size"); if (ids[i] == 'info') CFRelease(u.p);
		if (ids[i] == 'mkls') { AudioFileMarkerList *l = (void *)&u; for (UInt32 k = 0; k < l->mNumberMarkers; k++) if (l->mMarkers[k].mName) CFRelease(l->mMarkers[k].mName); } }
	SInt64 at = 0; for (int i = 0; i < 40; i++) { UInt32 n = 64; size = sizeof out; const OSStatus r = AudioFileReadPacketData(a, 0, &size, d, at, &n, out); CHECK(size <= sizeof out && n <= 64, "read"); if (r || !n) break; at += n; }
	AudioFileClose(a);
}
static void damaged_files(void)
{
	for (int kind = 0; kind < Kinds + 6; kind++) {
		struct store *s = new_store(); static struct coded k;
		if (kind < Kinds) { encode(kinds[kind].format, 2, &k); write_coded(s, kinds[kind].type, &k); free(k.data); }
		else { const UInt32 types[] = { kAudioFileWAVEType, kAudioFileRF64Type, kAudioFileAIFFType, kAudioFileAIFCType, kAudioFileCAFType, kAudioFileNextType }, type = types[kind - Kinds]; const int big = type == kAudioFileAIFFType || type == kAudioFileAIFCType || type == kAudioFileNextType;
			const AudioStreamBasicDescription f = { 48000, 'lpcm', kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked | (big ? kAudioFormatFlagIsBigEndian : 0), 6, 1, 6, 2, 24 }; AudioFileID a; CHECK_EQ(create(s, type, &f, kAudioFileFlags_DontPageAlignAudioData, &a), 0);
			UInt8 b[6000]; for (int i = 0; i < 6000; i++) b[i] = rnd(); UInt32 n = 1000; AudioFileWritePackets(a, 0, 6000, NULL, 0, &n, b);
			if (type != kAudioFileNextType) { AudioFileMarkerList m = { 0, 1, { { 5, CFSTR("name"), 1 } } }; CHECK_EQ(AudioFileSetProperty(a, kAudioFilePropertyMarkerList, NumAudioFileMarkersToNumBytes(1), &m), 0); CFDictionaryRef d = CFDictionaryCreate(NULL, (const void *[]){ CFSTR("title") }, (const void *[]){ CFSTR("t") }, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks); CHECK_EQ(AudioFileSetProperty(a, kAudioFilePropertyInfoDictionary, sizeof d, &d), 0); CFRelease(d); }
			CHECK_EQ(AudioFileClose(a), 0); }
		const UInt32 size = s->size; UInt8 *whole = malloc(size); UInt32 got; get_bytes(s, 0, size, whole, &got);
		for (int i = 0; i < 250; i++) {
			UInt32 done; put_bytes(s, 0, size, whole, &done);
			for (int j = rnd() % 6; j >= 0; j--) { /* near the start and the end, where the headers are */
				const UInt32 span = size < 700 ? size : 700, at = rnd() & 1 ? rnd() % span : size - 1 - rnd() % span; static const UInt8 nasty[] = { 0, 1, 0x7f, 0x80, 0xff }; UInt8 v[4]; const int n = 1 + rnd() % 4;
				for (int b = 0; b < 4; b++) v[b] = rnd() & 1 ? nasty[rnd() % 5] : rnd(); if (at + n <= size) put_bytes(s, at, n, v, &done); }
			if (rnd() % 3 == 0) set_size(s, rnd() % size);
			exercise(s); }
		free(whole); free_store(s); }
	CHECK(opened > 500 && refused > 500, "%llu opened, %llu refused", opened, refused);
	struct rusage u; getrusage(RUSAGE_SELF, &u); CHECK(u.ru_maxrss < 700 << 20, "%ld bytes at most", (long)u.ru_maxrss);
}

static void cut_short(void)
{
	/* A recording that ends without its last writes keeps every whole frame. */
	const UInt32 types[] = { kAudioFileWAVEType, kAudioFileRF64Type, kAudioFileCAFType }; const AudioStreamBasicDescription f = { 48000, 'lpcm', kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked, 4, 1, 4, 2, 16 };
	for (int i = 0; i < 3; i++) { struct store *s = new_store(); AudioFileID a; create(s, types[i], &f, 0, &a); UInt8 b[4000]; for (int k = 0; k < 4000; k++) b[k] = rnd(); UInt32 n = 1000; CHECK_EQ(AudioFileWritePackets(a, 0, 4000, NULL, 0, &n, b), 0);
		AudioFileID r; CHECK_EQ(reopen(s, &r), 0); CHECK_EQ(number(r, kAudioFilePropertyAudioDataPacketCount), 1000); AudioFileClose(r); /* the header was already right */
		set_size(s, s->size - 402); CHECK_EQ(reopen(s, &r), 0); CHECK_EQ(number(r, kAudioFilePropertyAudioDataPacketCount), 899); UInt8 back[4000]; n = 4000; CHECK_EQ(AudioFileReadBytes(r, 0, 0, &n, back), kAudioFileEndOfFileError); CHECK(n == 3596 && !memcmp(b, back, n), "whole frames"); AudioFileClose(r);
		AudioFileClose(a); free_store(s); }
}

static void full_disk(void)
{
	const UInt32 types[] = { kAudioFileWAVEType, kAudioFileCAFType }; const AudioStreamBasicDescription f = { 48000, 'lpcm', kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked, 4, 1, 4, 2, 16 }; static UInt8 b[40000];
	for (int i = 0; i < 2; i++) { struct store *s = new_store(); s->limit = 100000; AudioFileID a; CHECK_EQ(create(s, types[i], &f, 0, &a), 0); OSStatus r = 0; int k = 0; UInt32 n = 0; for (; k < 5 && !r; k++) { n = 10000; r = AudioFileWritePackets(a, 0, 40000, NULL, k * 10000, &n, b); }
		CHECK_EQ(r, dskFulErr); CHECK_EQ(n, 0); CHECK_EQ(k, 3); AudioFileClose(a); CHECK_EQ(reopen(s, &a), 0); CHECK(number(a, kAudioFilePropertyAudioDataPacketCount) >= 20000, "what was accepted is there"); AudioFileClose(a);
		s->limit = 10; CHECK_EQ(create(s, types[i], &f, 0, &a), dskFulErr); free_store(s); }
	/* The same through the file system. */
	CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)"/tmp/audiofile-gate.wav", 23, false); struct rlimit old, l; getrlimit(RLIMIT_FSIZE, &old); l = old; l.rlim_cur = 100000; signal(SIGXFSZ, SIG_IGN); AudioFileID a = NULL;
	CHECK_EQ(AudioFileCreateWithURL(url, kAudioFileWAVEType, &f, kAudioFileFlags_EraseFile, &a), 0); if (!setrlimit(RLIMIT_FSIZE, &l)) { OSStatus r = 0; for (int k = 0; k < 5 && !r; k++) { UInt32 n = 10000; r = AudioFileWritePackets(a, 0, 40000, NULL, k * 10000, &n, b); } CHECK(r != 0, "a limit was hit"); setrlimit(RLIMIT_FSIZE, &old); }
	AudioFileClose(a); CHECK_EQ(AudioFileOpenURL(url, kAudioFileReadPermission, 0, &a), 0); CHECK(number(a, kAudioFilePropertyAudioDataPacketCount) >= 20000, "readable"); AudioFileClose(a);
	CHECK_EQ(AudioFileCreateWithURL(url, kAudioFileWAVEType, &f, 0, &a), kAudioFilePermissionsError); /* it exists */
	CHECK_EQ(AudioFileOpenURL(url, 0, 0, &a), kAudio_ParamError); unlink("/tmp/audiofile-gate.wav"); CHECK_EQ(AudioFileOpenURL(url, kAudioFileReadPermission, 0, &a), kAudioFileFileNotFoundError); CFRelease(url);
	url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)"/tmp", 4, true); CHECK(AudioFileOpenURL(url, kAudioFileReadPermission, 0, &a) != 0, "a directory"); CFRelease(url);
	url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)"/no/such/place.wav", 18, false); CHECK_EQ(AudioFileCreateWithURL(url, kAudioFileWAVEType, &f, 1, &a), kAudioFileFileNotFoundError); CFRelease(url);
	struct store *s = new_store(); s->noWrites = 1; CHECK_EQ(create(s, kAudioFileWAVEType, &f, 0, &a), kAudioFilePermissionsError); free_store(s);
}

int main(int argc, char **argv)
{
	directory = argc > 1 ? argv[1] : NULL;
	CASE(constant_formats_round_trip); CASE(rejected_formats); CASE(variable_packets); CASE(metadata); CASE(global_information);
	CASE(beyond_four_gigabytes); CASE(damaged_files); CASE(cut_short); CASE(full_disk);
	return CHECK_DONE();
}
