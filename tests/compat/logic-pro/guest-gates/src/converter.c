/* LINK: AudioToolbox CoreAudio */
/* AudioConverter: exact PCM packing, channel maps, resampling accuracy,
 * streaming with pauses, and codec round trips. */
#include "check.h"
#include <AudioToolbox/AudioToolbox.h>
#include <stdlib.h>

enum { Float = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked, Int = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked,
	Split = kAudioFormatFlagIsNonInterleaved, Big = kAudioFormatFlagIsBigEndian, High = kAudioFormatFlagIsAlignedHigh | kAudioFormatFlagIsSignedInteger };

static AudioStreamBasicDescription pcm(double rate, UInt32 flags, int channels, int bits, int bytes)
{
	const UInt32 frame = bytes * (flags & Split ? 1 : channels);
	return (AudioStreamBasicDescription){ rate, kAudioFormatLinearPCM, flags, frame, 1, frame, channels, bits, 0 };
}

static void pcm_bytes_are_exact(void)
{
	/* 1/4, -1, the largest 16-bit value, and one step, in every packing. */
	const SInt16 in[] = { 0x2000, -0x8000, 0x7fff, 1 };
	const AudioStreamBasicDescription from = pcm(48000, Int, 1, 16, 2);
	struct { AudioStreamBasicDescription f; UInt8 want[4][8]; } t[] = {
		{ pcm(48000, Int | Big, 1, 16, 2), { { 0x20, 0 }, { 0x80, 0 }, { 0x7f, 0xff }, { 0, 1 } } },
		{ pcm(48000, Int, 1, 24, 3), { { 0, 0, 0x20 }, { 0, 0, 0x80 }, { 0, 0xff, 0x7f }, { 0, 1, 0 } } },
		{ pcm(48000, Int | Big, 1, 24, 3), { { 0x20, 0, 0 }, { 0x80, 0, 0 }, { 0x7f, 0xff, 0 }, { 0, 1, 0 } } },
		{ pcm(48000, High, 1, 24, 4), { { 0, 0, 0, 0x20 }, { 0, 0, 0, 0x80 }, { 0, 0, 0xff, 0x7f }, { 0, 0, 1, 0 } } },
		{ pcm(48000, kAudioFormatFlagIsSignedInteger, 1, 24, 4), { { 0, 0, 0x20, 0 }, { 0, 0, 0x80, 0xff }, { 0, 0xff, 0x7f, 0 }, { 0, 1, 0, 0 } } },
		{ pcm(48000, kAudioFormatFlagIsPacked, 1, 8, 1), { { 0xa0 }, { 0 }, { 0xff }, { 0x80 } } },
		{ pcm(48000, Int, 1, 32, 4), { { 0, 0, 0, 0x20 }, { 0, 0, 0, 0x80 }, { 0, 0, 0xff, 0x7f }, { 0, 0, 1, 0 } } },
		{ pcm(48000, Float, 1, 32, 4), { { 0, 0, 0x80, 0x3e }, { 0, 0, 0x80, 0xbf }, { 0, 0xfe, 0x7f, 0x3f }, { 0, 0, 0, 0x38 } } },
		{ pcm(48000, Int | 24 << kLinearPCMFormatFlagsSampleFractionShift, 1, 32, 4), { { 0, 0, 0x40, 0 }, { 0, 0, 0, 0xff }, { 0, 0xfe, 0xff, 0 }, { 0, 2, 0, 0 } } },
	};
	for (int i = 0; i < 9; i++) {
		AudioConverterRef c = NULL; UInt8 out[32]; UInt32 size = sizeof out; const UInt32 n = t[i].f.mBytesPerFrame;
		CHECK_EQ(AudioConverterNew(&from, &t[i].f, &c), 0);
		CHECK_EQ(AudioConverterConvertBuffer(c, sizeof in, in, &size, out), 0); CHECK_EQ(size, 4 * n);
		for (int k = 0; k < 4; k++) CHECK(!memcmp(out + k * n, t[i].want[k], n), "format %d value %d: %02x %02x %02x %02x", i, k, out[k * n], out[k * n + 1], out[k * n + 2], out[k * n + 3]);
		AudioConverterDispose(c);
	}
	/* Out of range clips; not-a-number is silence. */
	const float loud[] = { 2, -2, NAN, 1 }; SInt16 s[4]; UInt32 size = sizeof s; AudioConverterRef c;
	const AudioStreamBasicDescription f = pcm(48000, Float, 1, 32, 4);
	AudioConverterNew(&f, &from, &c); CHECK_EQ(AudioConverterConvertBuffer(c, sizeof loud, loud, &size, s), 0);
	CHECK(s[0] == 32767 && s[1] == -32768 && s[2] == 0 && s[3] == 32767, "clipping %d %d %d %d", s[0], s[1], s[2], s[3]);
	size = 7; CHECK_EQ(AudioConverterConvertBuffer(c, sizeof loud, loud, &size, s), kAudioConverterErr_InvalidOutputSize);
	size = 8; CHECK_EQ(AudioConverterConvertBuffer(c, 15, loud, &size, s), kAudioConverterErr_InvalidInputSize);
	AudioConverterDispose(c);
}

static void wide_integers_survive(void)
{
	const AudioStreamBasicDescription i32 = pcm(48000, Int, 2, 32, 4), f64 = pcm(48000, Float | Split, 2, 64, 8);
	SInt32 in[512], back[512]; double l[256], r[256]; struct { AudioBufferList l; AudioBuffer more; } split = { { 2, { { 1, sizeof l, l } } }, { 1, sizeof r, r } };
	for (int i = 0; i < 512; i++) in[i] = (SInt32)(i * 2654435761u);
	AudioBufferList a = { 1, { { 2, sizeof in, in } } }, b = { 1, { { 2, sizeof back, back } } }; AudioConverterRef c, d;
	CHECK_EQ(AudioConverterNew(&i32, &f64, &c), 0); CHECK_EQ(AudioConverterNew(&f64, &i32, &d), 0);
	CHECK_EQ(AudioConverterConvertComplexBuffer(c, 256, &a, &split.l), 0); CHECK_EQ(l[1], in[2] / 2147483648.0); CHECK_EQ(r[1], in[3] / 2147483648.0);
	CHECK_EQ(AudioConverterConvertComplexBuffer(d, 256, &split.l, &b), 0); CHECK(!memcmp(in, back, sizeof in), "bit exact");
	AudioConverterDispose(c); AudioConverterDispose(d);
}

static void g711(void)
{
	const AudioStreamBasicDescription mu = { 8000, kAudioFormatULaw, 0, 1, 1, 1, 1, 8 }, a = { 8000, kAudioFormatALaw, 0, 1, 1, 1, 1, 8 }, s16 = pcm(8000, Int, 1, 16, 2);
	const UInt8 muIn[] = { 0xff, 0x80, 0x00, 0xfe }, aIn[] = { 0xd5, 0xaa, 0x2a, 0x55 }; const SInt16 muWant[] = { 0, 32124, -32124, 8 }, aWant[] = { 8, 32256, -32256, -8 };
	SInt16 out[256]; UInt8 all[256], back[256]; AudioConverterRef c; UInt32 size;
	for (int k = 0; k < 2; k++) {
		CHECK_EQ(AudioConverterNew(k ? &a : &mu, &s16, &c), 0); size = sizeof out; CHECK_EQ(AudioConverterConvertBuffer(c, 4, k ? aIn : muIn, &size, out), 0);
		CHECK(!memcmp(out, k ? aWant : muWant, 8), "law %d: %d %d %d %d", k, out[0], out[1], out[2], out[3]);
		for (int i = 0; i < 256; i++) all[i] = i;
		size = sizeof out; AudioConverterConvertBuffer(c, 256, all, &size, out); AudioConverterDispose(c);
		CHECK_EQ(AudioConverterNew(&s16, k ? &a : &mu, &c), 0); size = 256; CHECK_EQ(AudioConverterConvertBuffer(c, 512, out, &size, back), 0); AudioConverterDispose(c);
		int wrong = 0; for (int i = 0; i < 256; i++) wrong += back[i] != i && !(k == 0 && i == 0x7f); /* mu-law has two zeros */
		CHECK_EQ(wrong, 0);
	}
}

static void channel_maps(void)
{
	const AudioStreamBasicDescription two = pcm(48000, Float, 2, 32, 4), four = pcm(48000, Float, 4, 32, 4); AudioConverterRef c; UInt32 size;
	const float in[] = { .25f, .5f }; float out[4]; SInt32 map[4];
	CHECK_EQ(AudioConverterNew(&two, &four, &c), 0); size = sizeof out; AudioConverterConvertBuffer(c, 8, in, &size, out);
	CHECK(out[0] == .25f && out[1] == .5f && out[2] == 0 && out[3] == 0, "extra channels are silent");
	size = sizeof map; CHECK_EQ(AudioConverterGetProperty(c, kAudioConverterChannelMap, &size, map), 0); CHECK(size == 16 && map[1] == 1 && map[3] == -1, "default map");
	const SInt32 swap[] = { 1, 0, -1, 1 }, bad[] = { 0, 1, 2, 3 };
	CHECK_EQ(AudioConverterSetProperty(c, kAudioConverterChannelMap, sizeof swap, swap), 0); size = sizeof out; AudioConverterConvertBuffer(c, 8, in, &size, out);
	CHECK(out[0] == .5f && out[1] == .25f && out[2] == 0 && out[3] == .5f, "mapped");
	CHECK(AudioConverterSetProperty(c, kAudioConverterChannelMap, sizeof bad, bad) != 0, "a channel that does not exist");
	CHECK_EQ(AudioConverterSetProperty(c, kAudioConverterChannelMap, 4, swap), kAudioConverterErr_BadPropertySizeError);
	CHECK_EQ(AudioConverterGetProperty(c, 'zzzz', &size, out), kAudioConverterErr_PropertyNotSupported);
	AudioConverterDispose(c);
}

struct feed { const void *data; UInt32 frames, at, chunk, bytes, pauseAt; int asked; const AudioStreamPacketDescription *packets; AudioStreamPacketDescription one[64]; };
static OSStatus feed(AudioConverterRef c, UInt32 *packets, AudioBufferList *data, AudioStreamPacketDescription **d, void *p)
{
	struct feed *f = p; f->asked++;
	if (f->pauseAt && f->at >= f->pauseAt) { f->pauseAt = 0; *packets = 0; return 'wait'; }
	UInt32 n = f->frames - f->at; if (n > f->chunk) n = f->chunk; if (n > *packets) n = *packets;
	if (f->packets) { if (n > 64) n = 64;
		const SInt64 base = f->packets[f->at].mStartOffset; UInt32 bytes = 0;
		for (UInt32 i = 0; i < n; i++) { f->one[i] = f->packets[f->at + i]; f->one[i].mStartOffset -= base; bytes += f->one[i].mDataByteSize; }
		*d = f->one; data->mBuffers[0].mData = (char *)f->data + (n ? base : 0); data->mBuffers[0].mDataByteSize = bytes;
	} else { data->mBuffers[0].mData = (char *)f->data + f->at * f->bytes; data->mBuffers[0].mDataByteSize = n * f->bytes; }
	f->at += n; *packets = n; return 0;
}
static UInt32 drain(AudioConverterRef c, struct feed *f, float *out, UInt32 capacity, UInt32 chunk, int channels)
{
	UInt32 total = 0;
	while (total < capacity) {
		UInt32 n = capacity - total < chunk ? capacity - total : chunk; AudioBufferList l = { 1, { { channels, n * channels * 4, out + total * channels } } };
		const OSStatus s = AudioConverterFillComplexBuffer(c, feed, f, &n, &l, NULL); CHECK(s == 0 || s == 'wait', "status %d", (int)s);
		CHECK_EQ(l.mBuffers[0].mDataByteSize, n * channels * 4); total += n; if (!n && !s) break;
	}
	return total;
}

static void resampling(void)
{
	const double rates[][2] = { { 44100, 48000 }, { 48000, 44100 }, { 96000, 48000 }, { 48000, 96000 }, { 192000, 44100 } };
	enum { N = 48000 }; float *in = malloc(N * 4), *out = malloc(N * 5 * 4), *again = malloc(N * 5 * 4);
	for (int k = 0; k < 5; k++) {
		const AudioStreamBasicDescription a = pcm(rates[k][0], Float, 1, 32, 4), b = pcm(rates[k][1], Float, 1, 32, 4); AudioConverterRef c;
		for (int i = 0; i < N; i++) in[i] = 0.5 * sin(2 * M_PI * 997 * i / rates[k][0]);
		CHECK_EQ(AudioConverterNew(&a, &b, &c), 0); UInt32 q = kAudioConverterQuality_Max; CHECK_EQ(AudioConverterSetProperty(c, kAudioConverterSampleRateConverterQuality, 4, &q), 0);
		struct feed f = { in, N, 0, 1000, 4 }; const UInt32 got = drain(c, &f, out, N * 5, 512, 1);
		CHECK_EQ(got, llround(N * rates[k][1] / rates[k][0]));
		double noise = 0, power = 0; /* aligned with the input's time, away from the ends */
		for (UInt32 i = 1000; i + 1000 < got; i++) { const double want = 0.5 * sin(2 * M_PI * 997 * i / rates[k][1]); noise += (out[i] - want) * (out[i] - want); power += want * want; }
		const double snr = 10 * log10(power / noise); CHECK(snr > 90, "%g to %g: %.1f dB", rates[k][0], rates[k][1], snr);
		/* Chunk sizes, and a pause in the input, change nothing. */
		AudioConverterReset(c); struct feed g = { in, N, 0, 77, 4, 20000 }; const UInt32 same = drain(c, &g, again, N * 5, 111, 1);
		CHECK_EQ(same, got); CHECK(!memcmp(out, again, got * 4), "independent of chunking"); AudioConverterDispose(c);
	}
	free(in); free(out); free(again);
}

static void no_extra_input(void)
{
	const AudioStreamBasicDescription a = pcm(48000, Float, 2, 32, 4), b = pcm(48000, Int, 2, 16, 2); AudioConverterRef c; float in[1024] = {0}; SInt16 out[1024];
	CHECK_EQ(AudioConverterNew(&a, &b, &c), 0); struct feed f = { in, 512, 0, 512, 8 }; UInt32 n = 100; AudioBufferList l = { 1, { { 2, sizeof out, out } } };
	CHECK_EQ(AudioConverterFillComplexBuffer(c, feed, &f, &n, &l, NULL), 0); CHECK_EQ(n, 100); CHECK_EQ(f.at, 100); CHECK_EQ(l.mBuffers[0].mDataByteSize, 400);
	n = 600; l.mBuffers[0].mDataByteSize = sizeof out; CHECK_EQ(AudioConverterFillComplexBuffer(c, feed, &f, &n, &l, NULL), kAudioConverterErr_InvalidOutputSize);
	n = 512; CHECK_EQ(AudioConverterFillComplexBuffer(c, feed, &f, &n, &l, NULL), 0); CHECK_EQ(n, 412); /* end of stream */
	AudioConverterDispose(c);
	AudioStreamBasicDescription bad = a; bad.mFormatID = 'none'; CHECK_EQ(AudioConverterNew(&a, &bad, &c), kAudioConverterErr_FormatNotSupported); CHECK(!c, "no object");
	bad = a; bad.mSampleRate = 0; CHECK_EQ(AudioConverterNew(&bad, &a, &c), kAudioConverterErr_FormatNotSupported);
	bad = a; bad.mBytesPerFrame = 7; CHECK_EQ(AudioConverterNew(&bad, &a, &c), kAudioConverterErr_FormatNotSupported);
}

static void codec(AudioFormatID format, int bits, double minimumSNR)
{
	enum { N = 50000 }; const AudioStreamBasicDescription p = pcm(44100, Float, 2, 32, 4); AudioStreamBasicDescription z = { 44100, format, 0, 0, 0, 0, 2 };
	float *in = malloc(N * 8), *out = malloc((N + 20000) * 8); UInt8 *bytes = malloc(1 << 20); AudioStreamPacketDescription d[1024]; UInt32 packets = 0, used = 0, size = sizeof z, biggest; AudioConverterRef c;
	for (int i = 0; i < N; i++) { in[i * 2] = rint(0.4 * sin(i * 0.05) * 32768) / 32768; in[i * 2 + 1] = rint(0.3 * sin(i * 0.031) * 32768) / 32768; }
	CHECK_EQ(AudioConverterNew(&p, &z, &c), 0); if (!c) return; CHECK_EQ(AudioConverterGetProperty(c, kAudioConverterCurrentOutputStreamDescription, &size, &z), 0); CHECK(z.mFramesPerPacket > 0, "filled in");
	size = 4; CHECK_EQ(AudioConverterGetProperty(c, kAudioConverterPropertyMaximumOutputPacketSize, &size, &biggest), 0);
	struct feed f = { in, N, 0, 3000, 8 };
	for (;;) { UInt32 n = 3; AudioStreamPacketDescription t[3]; AudioBufferList l = { 1, { { 2, biggest * 3, bytes + used } } }; CHECK_EQ(AudioConverterFillComplexBuffer(c, feed, &f, &n, &l, t), 0); if (!n) break;
		UInt32 sum = 0; for (UInt32 i = 0; i < n; i++) { CHECK_EQ(t[i].mStartOffset, sum); sum += t[i].mDataByteSize; d[packets] = t[i]; d[packets++].mStartOffset += used; } CHECK_EQ(sum, l.mBuffers[0].mDataByteSize); used += sum; }
	AudioConverterPrimeInfo prime; size = sizeof prime; CHECK_EQ(AudioConverterGetProperty(c, kAudioConverterPrimeInfo, &size, &prime), 0);
	UInt8 cookie[256]; UInt32 cookieSize = sizeof cookie; const OSStatus hasCookie = AudioConverterGetProperty(c, kAudioConverterCompressionMagicCookie, &cookieSize, cookie); AudioConverterDispose(c);
	CHECK(used < N * 4, "smaller than 16-bit PCM: %u", used);
	CHECK_EQ(AudioConverterNew(&z, &p, &c), 0); if (!c) return; if (!hasCookie) CHECK_EQ(AudioConverterSetProperty(c, kAudioConverterDecompressionMagicCookie, cookieSize, cookie), 0);
	struct feed g = { bytes, packets, 0, 5, 0, 0, 0, d }; const UInt32 got = drain(c, &g, out, N + 20000, 1000, 2); AudioConverterDispose(c);
	CHECK(got >= N + prime.leadingFrames, "%u frames back, %u leading", got, prime.leadingFrames);
	double noise = 0, power = 0; for (int i = 2000 * 2; i < (N - 3000) * 2; i++) { const double e = out[i + prime.leadingFrames * 2] - in[i]; noise += e * e; power += in[i] * in[i]; }
	const double snr = noise ? 10 * log10(power / noise) : 999; CHECK(snr >= minimumSNR, "%.4s: %.1f dB", (char *)&(UInt32){ __builtin_bswap32(format) }, snr);
	free(in); free(out); free(bytes);
}
static void aac_round_trip(void) { codec(kAudioFormatMPEG4AAC, 0, 25); }
static void lossless_round_trips(void) { codec(kAudioFormatAppleLossless, 24, 999); codec(kAudioFormatFLAC, 24, 999); }

int main(void)
{
	CASE(pcm_bytes_are_exact); CASE(wide_integers_survive); CASE(g711); CASE(channel_maps); CASE(resampling); CASE(no_extra_input); CASE(aac_round_trip); CASE(lossless_round_trips);
	return CHECK_DONE();
}
