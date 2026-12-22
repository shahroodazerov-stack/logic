/* LINK: AudioToolbox CoreAudio CoreFoundation system */
/* AudioFormat properties, against the channel orders and formulas in CoreAudioTypes.h and AudioFormat.h. */
#include <AudioToolbox/AudioToolbox.h>
#include <stdlib.h>
#include "check.h"

static UInt32 number(UInt32 id, UInt32 size, const void *spec, OSStatus want)
{
	UInt32 v = 0xdeadbeef, n = sizeof v;
	CHECK_EQ(AudioFormatGetProperty(id, size, spec, &n, &v), want);
	return v;
}

static void every_tag(void)
{
	for (UInt32 channels = 1; channels <= 21; channels++)
	{
		UInt32 size = 0;
		CHECK_EQ(AudioFormatGetPropertyInfo(kAudioFormatProperty_TagsForNumberOfChannels, 4, &channels, &size), noErr);
		UInt32 *tags = malloc(size);
		CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_TagsForNumberOfChannels, 4, &channels, &size, tags), noErr);
		CHECK(size >= 4);
		for (UInt32 i = 0; i < size / 4; i++)
		{
			CHECK_EQ(tags[i] & 0xffff, channels);
			const AudioChannelLayout tagged = { .mChannelLayoutTag = tags[i] };
			CHECK_EQ(number(kAudioFormatProperty_NumberOfChannelsForLayout, sizeof tagged, &tagged, noErr), channels);
			UInt32 n = 0;
			CHECK_EQ(AudioFormatGetPropertyInfo(kAudioFormatProperty_ChannelLayoutForTag, 4, &tags[i], &n), noErr);
			AudioChannelLayout *l = calloc(1, n);
			CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_ChannelLayoutForTag, 4, &tags[i], &n, l), noErr);
			CHECK_EQ(l->mNumberChannelDescriptions, channels);
			for (UInt32 a = 0; a < channels; a++)
				for (UInt32 b = a + 1; b < channels; b++)
					CHECK(l->mChannelDescriptions[a].mChannelLabel != l->mChannelDescriptions[b].mChannelLabel, "tag %u repeats a channel", tags[i] >> 16);
			const AudioChannelLayout *pair[2] = { &tagged, l };
			CHECK_EQ(number(kAudioFormatProperty_AreChannelLayoutsEquivalent, sizeof pair, pair, noErr), 1);
			CHECK_EQ(number(kAudioFormatProperty_ChannelLayoutHash, n, l, noErr), number(kAudioFormatProperty_ChannelLayoutHash, sizeof tagged, &tagged, noErr));
			CFStringRef name = NULL;
			UInt32 s = sizeof name;
			CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_ChannelLayoutName, n, l, &s, &name), noErr);
			CHECK(name && CFStringGetLength(name) > 0);
			if (name) CFRelease(name);
			free(l);
		}
		free(tags);
	}
}

static void labels(UInt32 tag, UInt32 count, const UInt32 *want)
{
	char buffer[1024];
	UInt32 n = sizeof buffer;
	CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_ChannelLayoutForTag, 4, &tag, &n, buffer), noErr);
	for (UInt32 i = 0; i < count; i++)
		CHECK_EQ(((AudioChannelLayout *)buffer)->mChannelDescriptions[i].mChannelLabel, want[i]);
}

static void layouts(void)
{
	labels(kAudioChannelLayoutTag_MPEG_5_1_A, 6, (UInt32[]){ 1, 2, 3, 4, 5, 6 });
	labels(kAudioChannelLayoutTag_MPEG_5_1_C, 6, (UInt32[]){ 1, 3, 2, 5, 6, 4 });
	labels(kAudioChannelLayoutTag_MPEG_7_1_C, 8, (UInt32[]){ 1, 2, 3, 4, 5, 6, 33, 34 });
	labels(kAudioChannelLayoutTag_DiscreteInOrder | 3, 3, (UInt32[]){ 0x10000, 0x10001, 0x10002 });

	UInt32 tag = kAudioChannelLayoutTag_MPEG_5_1_A, bits = 0x3f;
	CHECK_EQ(number(kAudioFormatProperty_BitmapForLayoutTag, 4, &tag, noErr), 0x3f);
	tag = kAudioChannelLayoutTag_MPEG_5_1_C;
	number(kAudioFormatProperty_BitmapForLayoutTag, 4, &tag, kAudioFormatUnsupportedDataFormatError);
	char buffer[1024];
	UInt32 n = sizeof buffer;
	CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_ChannelLayoutForBitmap, 4, &bits, &n, buffer), noErr);
	CHECK_EQ(number(kAudioFormatProperty_TagForChannelLayout, n, buffer, noErr), kAudioChannelLayoutTag_MPEG_5_1_A);
	/* a count that the size cannot hold */
	((AudioChannelLayout *)buffer)->mNumberChannelDescriptions = 7;
	number(kAudioFormatProperty_NumberOfChannelsForLayout, n, buffer, kAudioFormatBadSpecifierSizeError);
	CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_ValidateChannelLayout, 4, &tag, NULL, NULL), kAudioFormatBadSpecifierSizeError);
	n = 2;
	CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_NumberOfChannelsForLayout, sizeof(AudioChannelLayout), &(AudioChannelLayout){ .mChannelLayoutTag = kAudioChannelLayoutTag_Stereo }, &n, buffer), kAudioFormatBadPropertySizeError);
	number('zzzz', 0, NULL, kAudioFormatUnsupportedPropertyError);
}

static void maps(void)
{
	const AudioChannelLayout a = { .mChannelLayoutTag = kAudioChannelLayoutTag_MPEG_5_1_A }, c = { .mChannelLayoutTag = kAudioChannelLayoutTag_MPEG_5_1_C },
		stereo = { .mChannelLayoutTag = kAudioChannelLayoutTag_Stereo }, mono = { .mChannelLayoutTag = kAudioChannelLayoutTag_Mono };
	const AudioChannelLayout *pair[2] = { &a, &c };
	SInt32 map[6];
	UInt32 n = sizeof map;
	CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_ChannelMap, sizeof pair, pair, &n, map), noErr);
	CHECK(!memcmp(map, (SInt32[]){ 0, 2, 1, 4, 5, 3 }, sizeof map));
	Float32 m[12];
	pair[1] = &stereo;
	n = sizeof m;
	CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_MatrixMixMap, sizeof pair, pair, &n, m), noErr);
	CHECK_EQ(n, sizeof m);
	/* ITU-R BS.775: L = L + 0.707 C + 0.707 Ls */
	const Float32 h = M_SQRT1_2, want[12] = { 1, 0, 0, 1, h, h, 0, 0, h, 0, 0, h };
	for (int i = 0; i < 12; i++) CHECK_NEAR(m[i], want[i], 1e-6);
	pair[0] = &mono;
	n = sizeof m;
	CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_MatrixMixMap, sizeof pair, pair, &n, m), noErr);
	CHECK_NEAR(m[0], h, 1e-6); CHECK_NEAR(m[1], h, 1e-6);
}

static void panning(void)
{
	const AudioChannelLayout stereo = { .mChannelLayoutTag = kAudioChannelLayoutTag_Stereo }, surround = { .mChannelLayoutTag = kAudioChannelLayoutTag_MPEG_5_1_A };
	Float32 g[6];
	for (int mode = kPanningMode_SoundField; mode <= kPanningMode_VectorBasedPanning; mode++)
		for (int angle = -180; angle < 180; angle += 5)
		{
			AudioPanningInfo p = { mode, 0, { angle, 0, 1 }, 1, &surround };
			UInt32 n = sizeof g;
			CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_PanningMatrix, sizeof p, &p, &n, g), noErr);
			double power = 0;
			for (int i = 0; i < 6; i++) power += g[i] * g[i];
			CHECK_NEAR(power, 1, 1e-5);
			CHECK_EQ(g[3], 0);
			if (mode == kPanningMode_VectorBasedPanning && angle == 30) CHECK_NEAR(g[1], 1, 1e-5);
			if (mode == kPanningMode_VectorBasedPanning && angle == -110) CHECK_NEAR(g[4], 1, 1e-5);
		}
	AudioBalanceFade b = { 0.5, 0, kAudioBalanceFadeType_MaxUnityGain, &stereo };
	UInt32 n = sizeof g;
	CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_BalanceFade, sizeof b, &b, &n, g), noErr);
	CHECK_NEAR(g[0], 0.5, 1e-6); CHECK_NEAR(g[1], 1, 1e-6);
	b.mType = kAudioBalanceFadeType_EqualPower;
	n = sizeof g;
	CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_BalanceFade, sizeof b, &b, &n, g), noErr);
	CHECK_NEAR(g[0] / g[1], tan(M_PI / 8), 1e-5);
	b.mLeftRightBalance = 1.5;
	n = sizeof g;
	CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_BalanceFade, sizeof b, &b, &n, g), kAudio_ParamError);
}

static void formats(void)
{
	UInt32 size = 0, aac = 0, alac = 0;
	CHECK_EQ(AudioFormatGetPropertyInfo(kAudioFormatProperty_EncodeFormatIDs, 0, NULL, &size), noErr);
	UInt32 *ids = malloc(size);
	CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_EncodeFormatIDs, 0, NULL, &size, ids), noErr);
	for (UInt32 i = 0; i < size / 4; i++) aac |= ids[i] == kAudioFormatMPEG4AAC, alac |= ids[i] == kAudioFormatAppleLossless;
	CHECK(aac && alac);
	free(ids);
	AudioStreamBasicDescription f = { .mSampleRate = 44100, .mFormatID = kAudioFormatMPEG4AAC, .mChannelsPerFrame = 2 };
	size = sizeof f;
	CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_FormatInfo, 0, NULL, &size, &f), noErr);
	CHECK_EQ(f.mFramesPerPacket, 1024);
	CHECK_EQ(number(kAudioFormatProperty_FormatIsVBR, sizeof f, &f, noErr), 1);
	CHECK_EQ(number(kAudioFormatProperty_FormatIsExternallyFramed, sizeof f, &f, noErr), 1);
	CFStringRef name = NULL;
	size = sizeof name;
	CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_FormatName, sizeof f, &f, &size, &name), noErr);
	CHECK(name && CFStringFind(name, CFSTR("AAC"), 0).length == 3);
	if (name) CFRelease(name);
	f.mFormatID = 'none';
	size = sizeof f;
	CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_FormatInfo, 0, NULL, &size, &f), kAudioFormatUnsupportedDataFormatError);

	/* AudioSpecificConfig 0x12 0x10: AAC LC, 44100 Hz, stereo (ISO/IEC 14496-3 1.6.2.1) */
	const UInt8 esds[] = { 3, 25, 0, 0, 0, 4, 17, 0x40, 0x15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 5, 2, 0x12, 0x10, 6, 1, 2 };
	size = sizeof f;
	CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_ASBDFromESDS, sizeof esds, esds, &size, &f), noErr);
	CHECK_EQ(f.mSampleRate, 44100); CHECK_EQ(f.mChannelsPerFrame, 2);
	for (UInt32 n = 0; n < sizeof esds; n++)		/* cut anywhere: an answer, never a crash */
	{
		UInt8 *cut = malloc(n + 1);
		memcpy(cut, esds, n);
		size = sizeof f;
		AudioFormatGetProperty(kAudioFormatProperty_ASBDFromESDS, n, cut, &size, &f);
		free(cut);
	}

	/* ID3v2.3 with TIT2 "Hi" */
	const UInt8 tag[] = { 'I', 'D', '3', 3, 0, 0, 0, 0, 0, 13, 'T', 'I', 'T', '2', 0, 0, 0, 3, 0, 0, 0, 'H', 'i' };
	CHECK_EQ(number(kAudioFormatProperty_ID3TagSize, 10, tag, noErr), sizeof tag);
	CFDictionaryRef d = NULL;
	size = sizeof d;
	CHECK_EQ(AudioFormatGetProperty(kAudioFormatProperty_ID3TagToDictionary, sizeof tag, tag, &size, &d), noErr);
	CHECK(d && CFDictionaryGetValue(d, CFSTR("title")) && CFEqual(CFDictionaryGetValue(d, CFSTR("title")), CFSTR("Hi")));
	if (d) CFRelease(d);
	number(kAudioFormatProperty_ID3TagSize, 10, "not a tag!", kAudioFormatUnsupportedDataFormatError);
}

int main(void)
{
	CASE(every_tag); CASE(layouts); CASE(maps); CASE(panning); CASE(formats);
	return CHECK_DONE();
}
