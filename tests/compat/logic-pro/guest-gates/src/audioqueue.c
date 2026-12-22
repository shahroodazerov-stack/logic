/* LINK: AudioToolbox CoreAudio CoreFoundation system */
/* Audio queues: offline for exact sound, then against the PulseAudio loop described in hal.c,
 * where an input queue must hear what an output queue plays. */
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <dispatch/dispatch.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>
#include "check.h"

static AudioStreamBasicDescription pcm(double rate, UInt32 channels, UInt32 bits, UInt32 flags)
{
	return (AudioStreamBasicDescription){ rate, kAudioFormatLinearPCM, flags | kAudioFormatFlagIsPacked, bits / 8 * channels, 1, bits / 8 * channels, channels, bits, 0 };
}
static int wait_for(atomic_int *v, int at_least)
{
	for (int i = 0; i < 500 && atomic_load(v) < at_least; i++) usleep(10000);
	return atomic_load(v) >= at_least;
}
static UInt32 running(AudioQueueRef q)
{
	UInt32 v = 77, size = sizeof v;
	CHECK_EQ(AudioQueueGetProperty(q, kAudioQueueProperty_IsRunning, &v, &size), noErr);
	return v;
}
static atomic_int returned, changes;
static void count(void *user, AudioQueueRef q, AudioQueueBufferRef b) { atomic_fetch_add(&returned, 1); }
static void changed(void *user, AudioQueueRef q, AudioQueuePropertyID id) { atomic_fetch_add(&changes, 1); }

static void offline_is_exact(void)
{
	const AudioStreamBasicDescription f = pcm(48000, 2, 16, kAudioFormatFlagIsSignedInteger);
	AudioQueueRef q;
	AudioQueueBufferRef a, b, c, out;
	CHECK_EQ(AudioQueueNewOutput(&f, count, NULL, NULL, NULL, 0, &q), noErr);
	CHECK_EQ(AudioQueueOfflineRender(q, &(AudioTimeStamp){ 0 }, NULL, 0), kAudioQueueErr_InvalidOfflineMode);
	CHECK_EQ(AudioQueueSetOfflineRenderFormat(q, &f, NULL), noErr);
	AudioQueueAllocateBuffer(q, 4000, &a); AudioQueueAllocateBuffer(q, 4000, &b); AudioQueueAllocateBuffer(q, 4000, &c); AudioQueueAllocateBuffer(q, 20000, &out);
	short *x = a->mAudioData, *y = b->mAudioData, *z = c->mAudioData;
	for (int i = 0; i < 2000; i++) x[i] = i, y[i] = -i, z[i] = 1000;
	atomic_store(&returned, 0);
	CHECK_EQ(AudioQueueEnqueueBuffer(q, a, 0, NULL), kAudioQueueErr_BufferEmpty);
	a->mAudioDataByteSize = b->mAudioDataByteSize = c->mAudioDataByteSize = 4000;
	AudioTimeStamp at;
	CHECK_EQ(AudioQueueEnqueueBufferWithParameters(q, a, 0, NULL, 100, 200, 0, NULL, NULL, &at), noErr);
	CHECK_EQ(at.mSampleTime, 0);
	CHECK_EQ(AudioQueueEnqueueBuffer(q, a, 0, NULL), kAudioQueueErr_BufferEnqueuedTwice);
	CHECK_EQ(AudioQueueFreeBuffer(q, a), kAudioQueueErr_BufferInQueue);
	CHECK_EQ(AudioQueueEnqueueBufferWithParameters(q, b, 0, NULL, 0, 0, 0, NULL, NULL, &at), noErr);
	CHECK_EQ(at.mSampleTime, 700);
	const AudioTimeStamp later = { .mSampleTime = 2000, .mFlags = kAudioTimeStampSampleTimeValid };
	CHECK_EQ(AudioQueueEnqueueBufferWithParameters(q, c, 0, NULL, 0, 0, 0, NULL, &later, &at), noErr);
	CHECK_EQ(at.mSampleTime, 2000);
	CHECK_EQ(AudioQueueStart(q, NULL), noErr);
	short got[2 * 3100] = { 0 };
	int frames = 0;
	AudioTimeStamp t = { .mFlags = kAudioTimeStampSampleTimeValid };
	for (int step = 1; frames < 3000 && step < 100; step++)
	{
		t.mSampleTime = frames;
		CHECK_EQ(AudioQueueOfflineRender(q, &t, out, step * 37), noErr);
		if (!out->mAudioDataByteSize) break;
		memcpy(got + frames * 2, out->mAudioData, out->mAudioDataByteSize);
		frames += out->mAudioDataByteSize / 4;
	}
	CHECK_EQ(frames, 3000);
	for (int i = 0; i < 700 * 2; i++) CHECK_EQ(got[i], i + 200);
	for (int i = 0; i < 2000; i++) CHECK_EQ(got[1400 + i], -i);
	for (int i = 1700 * 2; i < 2000 * 2; i++) CHECK_EQ(got[i], 0);
	for (int i = 2000 * 2; i < 3000 * 2; i++) CHECK_EQ(got[i], 1000);
	CHECK(wait_for(&returned, 3)); CHECK_EQ(atomic_load(&returned), 3);
	CHECK_EQ(AudioQueueSetParameter(q, kAudioQueueParam_Volume, 0.5), noErr);
	CHECK_EQ(AudioQueueEnqueueBuffer(q, c, 0, NULL), noErr);
	CHECK_EQ(AudioQueueOfflineRender(q, &t, out, 1000), noErr);
	CHECK_EQ(((short *)out->mAudioData)[500], 500);
	CHECK_EQ(AudioQueueDispose(q, true), noErr);
	CHECK_EQ(AudioQueueDispose(q, true), kAudioQueueErr_QueueInvalidated);
}

struct source { float *data; UInt32 left; };
static OSStatus supply(AudioConverterRef c, UInt32 *n, AudioBufferList *l, AudioStreamPacketDescription **d, void *user)
{
	struct source *s = user;
	if (*n > s->left) *n = s->left;
	l->mBuffers[0].mData = s->data; l->mBuffers[0].mDataByteSize = *n * 4;
	s->data += *n; s->left -= *n;
	return noErr;
}

static void offline_compressed(void)
{
	/* Packets with descriptions, mono to stereo at another rate. */
	const AudioStreamBasicDescription in = { 44100, kAudioFormatLinearPCM, kAudioFormatFlagsNativeFloatPacked, 4, 1, 4, 1, 32 }, out = pcm(48000, 2, 32, kAudioFormatFlagIsFloat);
	AudioStreamBasicDescription f = { .mSampleRate = 44100, .mFormatID = kAudioFormatAppleLossless, .mFormatFlags = kAppleLosslessFormatFlag_16BitSourceData, .mChannelsPerFrame = 1 };
	enum { N = 40960 };
	static float x[N];
	for (int i = 0; i < N; i++) x[i] = 0.5 * sin(2 * M_PI * 1000 * i / 44100);
	AudioConverterRef c;
	CHECK_EQ(AudioConverterNew(&in, &f, &c), noErr);
	UInt32 size = sizeof f, cookieSize = 256;
	UInt8 cookie[256];
	AudioConverterGetProperty(c, kAudioConverterCurrentOutputStreamDescription, &size, &f);
	AudioConverterGetProperty(c, kAudioConverterCompressionMagicCookie, &cookieSize, cookie);
	AudioQueueRef q;
	AudioQueueBufferRef b, o;
	CHECK_EQ(AudioQueueNewOutput(&f, count, NULL, NULL, NULL, 0, &q), noErr);
	CHECK_EQ(AudioQueueSetProperty(q, kAudioQueueProperty_MagicCookie, cookie, cookieSize), noErr);
	CHECK_EQ(AudioQueueSetOfflineRenderFormat(q, &out, NULL), noErr);
	CHECK_EQ(AudioQueueAllocateBufferWithPacketDescriptions(q, 1 << 18, 16, &b), noErr);
	struct source s = { x, N };
	UInt32 n = 16;
	AudioBufferList l = { 1, { { 1, 1 << 18, b->mAudioData } } };
	CHECK_EQ(AudioConverterFillComplexBuffer(c, supply, &s, &n, &l, b->mPacketDescriptions), noErr);
	AudioConverterDispose(c);
	CHECK_EQ(n, 10);
	b->mAudioDataByteSize = l.mBuffers[0].mDataByteSize;
	CHECK_EQ(AudioQueueEnqueueBuffer(q, b, 0, NULL), kAudio_ParamError);
	b->mPacketDescriptionCount = n;
	CHECK_EQ(AudioQueueEnqueueBuffer(q, b, 0, NULL), noErr);
	CHECK_EQ(AudioQueueStart(q, NULL), noErr);
	AudioQueueAllocateBuffer(q, 40000 * 8, &o);
	CHECK_EQ(AudioQueueOfflineRender(q, &(AudioTimeStamp){ .mFlags = 1 }, o, 40000), noErr);
	CHECK_EQ(o->mAudioDataByteSize, 40000 * 8);
	const float *y = o->mAudioData;
	double worst = 0;
	for (int i = 1000; i < 39000; i++) for (int k = 0; k < 2; k++) worst = fmax(worst, fabs(y[i * 2 + k] - 0.5 * sin(2 * M_PI * 1000 * i / 48000)));
	CHECK(worst < 0.001, "%g", worst);
	CHECK_EQ(AudioQueueDispose(q, true), noErr);
}

/* What the input queue heard, and when. */
static float *heard;
static atomic_int heardFrames, inputBuffers;
static double firstHost;
enum { Heard = 48000 * 3 };
static void hear(void *user, AudioQueueRef q, AudioQueueBufferRef b, const AudioTimeStamp *t, UInt32 packets, const AudioStreamPacketDescription *d)
{
	const int at = atomic_load(&heardFrames), n = b->mAudioDataByteSize / 8;
	if (!at && n && t->mFlags & kAudioTimeStampHostTimeValid) firstHost = AudioConvertHostTimeToNanos(t->mHostTime);
	if (n) atomic_fetch_add(&inputBuffers, 1);
	if (n) CHECK_EQ(t->mSampleTime, at);
	for (int i = 0; i < n && at + i < Heard; i++) heard[at + i] = ((float *)b->mAudioData)[i * 2];
	atomic_store(&heardFrames, at + n < Heard ? at + n : Heard);
	AudioQueueEnqueueBuffer(q, b, 0, NULL);
}

static AudioQueueRef listen_to_loop(void)
{
	const AudioStreamBasicDescription f = pcm(48000, 2, 32, kAudioFormatFlagIsFloat);
	AudioQueueRef in = NULL;
	atomic_store(&heardFrames, 0); atomic_store(&inputBuffers, 0);
	heard = calloc(Heard, 4);
	CHECK_EQ(AudioQueueNewInput(&f, hear, NULL, NULL, NULL, 0, &in), noErr);
	for (int i = 0; i < 4; i++) { AudioQueueBufferRef b; CHECK_EQ(AudioQueueAllocateBuffer(in, 1024 * 8, &b), noErr); CHECK_EQ(AudioQueueEnqueueBuffer(in, b, 0, NULL), noErr); }
	CHECK_EQ(AudioQueueStart(in, NULL), noErr);
	CHECK(wait_for(&inputBuffers, 1), "nothing recorded");
	return in;
}

static struct { SInt64 phase, left; } tone;
static void more(void *user, AudioQueueRef q, AudioQueueBufferRef b)
{
	atomic_fetch_add(&returned, 1);
	int n = b->mAudioDataBytesCapacity / 4;
	if (n > tone.left) n = tone.left;
	if (!n) return;
	short *s = b->mAudioData;
	for (int i = 0; i < n; i++) s[i * 2] = s[i * 2 + 1] = 16000 * sin(2 * M_PI * 441 * (tone.phase + i) / 44100);
	tone.phase += n; tone.left -= n; b->mAudioDataByteSize = n * 4;
	CHECK_EQ(AudioQueueEnqueueBuffer(q, b, 0, NULL), noErr);
}

static void playback_is_recorded(void)
{
	/* One second of 441 Hz at 44100 Hz, whole periods of 100 frames; at 48000 Hz the same tone. */
	AudioQueueRef in = listen_to_loop(), q;
	const AudioStreamBasicDescription f = pcm(44100, 2, 16, kAudioFormatFlagIsSignedInteger);
	CHECK_EQ(AudioQueueNewOutput(&f, more, NULL, NULL, NULL, 0, &q), noErr);
	CHECK_EQ(AudioQueueAddPropertyListener(q, kAudioQueueProperty_IsRunning, changed, NULL), noErr);
	tone.phase = 0; tone.left = 44100;
	atomic_store(&returned, 0); atomic_store(&changes, 0);
	for (int i = 0; i < 3; i++) { AudioQueueBufferRef b; CHECK_EQ(AudioQueueAllocateBuffer(q, 2000 * 4, &b), noErr); more(NULL, q, b); }
	UInt32 on = 1, prepared = 0;
	CHECK_EQ(AudioQueueSetProperty(q, kAudioQueueProperty_EnableLevelMetering, &on, sizeof on), noErr);
	CHECK_EQ(AudioQueuePrime(q, 0, &prepared), noErr);
	CHECK(prepared >= 5900 && prepared <= 6000, "%u", prepared);
	CHECK_EQ(running(q), 0);
	AudioTimeStamp start = { .mFlags = kAudioTimeStampHostTimeValid, .mHostTime = AudioGetCurrentHostTime() + AudioConvertNanosToHostTime(200000000) }, now;
	CHECK_EQ(AudioQueueGetCurrentTime(q, NULL, &now, NULL), kAudioQueueErr_InvalidRunState);
	CHECK_EQ(AudioQueueStart(q, &start), noErr);
	CHECK_EQ(running(q), 1);
	usleep(700000);
	CHECK_EQ(AudioQueueGetCurrentTime(q, NULL, &now, NULL), noErr);
	CHECK(now.mSampleTime > 0.4 * 44100 && now.mSampleTime < 0.65 * 44100, "queue time %g", now.mSampleTime);
	AudioQueueLevelMeterState m[2];
	UInt32 size = sizeof m;
	CHECK_EQ(AudioQueueGetProperty(q, kAudioQueueProperty_CurrentLevelMeter, m, &size), noErr);
	CHECK_NEAR(m[0].mPeakPower, 16000 / 32768., 0.05); CHECK_NEAR(m[1].mAveragePower, 16000 / 32768. * M_SQRT1_2, 0.05);
	while (tone.left) usleep(5000);
	usleep(20000);		/* the callback that took the last of it returns */
	CHECK_EQ(AudioQueueStop(q, false), noErr);
	CHECK(wait_for(&changes, 2), "never said it stopped");
	CHECK_EQ(running(q), 0);
	CHECK_EQ(tone.phase, 44100);
	usleep(300000);
	CHECK_EQ(AudioQueueStop(in, true), noErr);
	CHECK_EQ(AudioQueueDispose(in, true), noErr);
	CHECK_EQ(AudioQueueDispose(q, true), noErr);
	const int n = atomic_load(&heardFrames);
	int first = 0, last = n - 1;
	while (first < n && fabsf(heard[first]) < 0.01) first++;
	while (last > first && fabsf(heard[last]) < 0.01) last--;
	CHECK(abs(last - first - 48000) < 100, "%d frames of tone, from %d of %d", last - first, first, n);
	CHECK_NEAR((firstHost + first / 48000. * 1e9 - AudioConvertHostTimeToNanos(start.mHostTime)) / 1e6, 0, 60);
	/* No gap: the tone repeats every 48000 / 441 frames all the way. */
	double s = 0, c = 0, worst = 0;
	for (int i = 0; i < 40000; i++) { const double w = 2 * M_PI * 441 * i / 48000; s += heard[first + 2000 + i] * sin(w); c += heard[first + 2000 + i] * cos(w); }
	s /= 20000; c /= 20000;
	for (int i = 0; i < 40000; i++) { const double w = 2 * M_PI * 441 * i / 48000; worst = fmax(worst, fabs(heard[first + 2000 + i] - s * sin(w) - c * cos(w))); }
	CHECK_NEAR(hypot(s, c), 16000 / 32768., 0.005);
	CHECK(worst < 0.01, "%g from a steady tone", worst);
	free(heard);
}

static void silence(void *user, AudioQueueRef q, AudioQueueBufferRef b)
{
	atomic_fetch_add(&returned, 1);
	AudioQueueEnqueueBuffer(q, b, 0, NULL);
}
static void pause_reset_stop(void)
{
	const AudioStreamBasicDescription f = pcm(48000, 1, 16, kAudioFormatFlagIsSignedInteger);
	AudioQueueRef q;
	AudioQueueTimelineRef line;
	AudioTimeStamp a, b;
	Boolean jump = 9;
	CHECK_EQ(AudioQueueNewOutput(&f, silence, NULL, NULL, NULL, 0, &q), noErr);
	CHECK_EQ(AudioQueueNewOutput(&f, NULL, NULL, NULL, NULL, 0, &(AudioQueueRef){ 0 }), kAudio_ParamError);
	CHECK_EQ(AudioQueueCreateTimeline(q, &line), noErr);
	for (int i = 0; i < 4; i++) { AudioQueueBufferRef x; AudioQueueAllocateBuffer(q, 9600, &x); memset(x->mAudioData, 0, 9600); x->mAudioDataByteSize = 9600; CHECK_EQ(AudioQueueEnqueueBuffer(q, x, 0, NULL), noErr); }
	atomic_store(&returned, 0);
	CHECK_EQ(AudioQueueStart(q, NULL), noErr);
	CHECK(wait_for(&returned, 8));
	CHECK_EQ(AudioQueueGetCurrentTime(q, line, &a, &jump), noErr);
	CHECK_EQ(AudioQueuePause(q), noErr);
	usleep(50000);
	CHECK_EQ(AudioQueueGetCurrentTime(q, line, &a, &jump), noErr);
	usleep(100000);
	CHECK_EQ(AudioQueueGetCurrentTime(q, line, &b, &jump), noErr);
	CHECK_EQ(a.mSampleTime, b.mSampleTime);
	const int before = atomic_load(&returned);
	CHECK_EQ(AudioQueueStart(q, NULL), noErr);
	CHECK(wait_for(&returned, before + 4), "did not resume");
	CHECK_EQ(AudioQueueGetCurrentTime(q, line, &b, NULL), noErr);
	CHECK(b.mSampleTime > a.mSampleTime);
	CHECK_EQ(AudioQueueReset(q), noErr);
	CHECK_EQ(running(q), 1);
	CHECK_EQ(AudioQueueStop(q, true), noErr);
	CHECK_EQ(running(q), 0);
	usleep(100000);
	const int after = atomic_load(&returned);
	usleep(200000);
	CHECK_EQ(atomic_load(&returned), after);
	CHECK_EQ(AudioQueueGetCurrentTime(q, line, &b, NULL), kAudioQueueErr_InvalidRunState);
	CHECK_EQ(AudioQueueDisposeTimeline(q, line), noErr);
	CHECK_EQ(AudioQueueDispose(q, true), noErr);
}

static pthread_t callbackThread;
static void on_loop(void *user, AudioQueueRef q, AudioQueueBufferRef b)
{
	callbackThread = pthread_self();
	atomic_fetch_add(&returned, 1);
	CHECK_EQ(AudioQueueDispose(q, true), noErr);		/* from its own callback */
	CFRunLoopStop(CFRunLoopGetCurrent());
}
static void run_loops_and_queues(void)
{
	const AudioStreamBasicDescription f = pcm(48000, 2, 16, kAudioFormatFlagIsSignedInteger);
	AudioQueueRef q;
	AudioQueueBufferRef b;
	atomic_store(&returned, 0);
	CHECK_EQ(AudioQueueNewOutput(&f, on_loop, NULL, CFRunLoopGetCurrent(), kCFRunLoopCommonModes, 0, &q), noErr);
	AudioQueueAllocateBuffer(q, 4000, &b); b->mAudioDataByteSize = 4000; memset(b->mAudioData, 0, 4000);
	CHECK_EQ(AudioQueueEnqueueBuffer(q, b, 0, NULL), noErr);
	CHECK_EQ(AudioQueueStart(q, NULL), noErr);
	usleep(200000);
	CHECK_EQ(atomic_load(&returned), 0);
	CHECK_EQ(CFRunLoopRunInMode(kCFRunLoopDefaultMode, 5, false), kCFRunLoopRunStopped);
	CHECK(callbackThread == pthread_self()); CHECK_EQ(atomic_load(&returned), 1);

	/* Disposal that waits for the sound, with callbacks on a dispatch queue. */
	dispatch_queue_t d = dispatch_queue_create("test", NULL);
	__block int ours = 0;
	static int key;
	dispatch_queue_set_specific(d, &key, &key, NULL);
	dispatch_semaphore_t s = dispatch_semaphore_create(0);
	CHECK_EQ(AudioQueueNewOutputWithDispatchQueue(&q, &f, 0, d, ^(AudioQueueRef r, AudioQueueBufferRef x) { ours = dispatch_get_specific(&key) == &key; dispatch_semaphore_signal(s); }), noErr);
	AudioQueueAllocateBuffer(q, 40000, &b); b->mAudioDataByteSize = 40000; memset(b->mAudioData, 0, 40000);
	CHECK_EQ(AudioQueueEnqueueBuffer(q, b, 0, NULL), noErr);
	CHECK_EQ(AudioQueueStart(q, NULL), noErr);
	CHECK_EQ(AudioQueueDispose(q, false), noErr);
	CHECK_EQ(AudioQueuePause(q), kAudioQueueErr_DisposalPending);
	CHECK_EQ(dispatch_semaphore_wait(s, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)), 0);
	CHECK(ours);
	OSStatus e = 0;
	for (int i = 0; i < 200 && e != kAudioQueueErr_QueueInvalidated; i++) { usleep(10000); e = AudioQueuePause(q); }
	CHECK_EQ(e, kAudioQueueErr_QueueInvalidated);
}

static atomic_int soundsDone;
static void sound_done(SystemSoundID id, void *user) { *(SystemSoundID *)user = id; CFRunLoopStop(CFRunLoopGetCurrent()); }
static void system_sounds(void)
{
	const char *path = "/tmp/guest-sound.wav";
	const AudioStreamBasicDescription f = pcm(48000, 2, 16, kAudioFormatFlagIsSignedInteger);
	CFURLRef u = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, strlen(path), false);
	AudioFileID file;
	static short x[9600 * 2];
	for (int i = 0; i < 9600 * 2; i++) x[i] = 8000;
	UInt32 bytes = sizeof x;
	CHECK_EQ(AudioFileCreateWithURL(u, kAudioFileWAVEType, &f, kAudioFileFlags_EraseFile, &file), noErr);
	CHECK_EQ(AudioFileWriteBytes(file, false, 0, &bytes, x), noErr);
	CHECK_EQ(AudioFileClose(file), noErr);
	SystemSoundID id = 0, told = 0;
	CHECK_EQ(AudioServicesCreateSystemSoundID(u, &id), noErr);
	AudioQueueRef in = listen_to_loop();
	CHECK_EQ(AudioServicesAddSystemSoundCompletion(id, NULL, NULL, sound_done, &told), noErr);
	AudioServicesPlaySystemSoundWithCompletion(id, ^{ atomic_fetch_add(&soundsDone, 1); });
	CHECK_EQ(CFRunLoopRunInMode(kCFRunLoopDefaultMode, 5, false), kCFRunLoopRunStopped);
	CHECK_EQ(told, id); CHECK_EQ(atomic_load(&soundsDone), 1);
	usleep(200000);
	CHECK_EQ(AudioQueueDispose(in, true), noErr);
	int loud = 0;
	for (int i = 0; i < Heard; i++) loud += fabs(heard[i] - 8000 / 32768.) < 0.001;
	CHECK(abs(loud - 9600) <= 2, "%d frames heard", loud);
	free(heard);
	CHECK_EQ(AudioServicesDisposeSystemSoundID(id), noErr);
	CHECK(AudioServicesDisposeSystemSoundID(id) != noErr);
	AudioServicesPlaySystemSoundWithCompletion(id, ^{ atomic_fetch_add(&soundsDone, 1); });	/* gone: silent, but it ends */
	CHECK(wait_for(&soundsDone, 2));
	unlink(path);
	CHECK(AudioServicesCreateSystemSoundID(u, &id) != noErr);
	CFRelease(u);
}

int main(void)
{
	CASE(offline_is_exact); CASE(offline_compressed); CASE(playback_is_recorded); CASE(pause_reset_stop); CASE(run_loops_and_queues); CASE(system_sounds);
	return CHECK_DONE();
}
