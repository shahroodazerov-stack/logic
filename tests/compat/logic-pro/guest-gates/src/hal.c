/* LINK: CoreAudio AudioToolbox CoreFoundation */
/* CoreAudio's hardware layer against a PulseAudio server that has a null sink
 * "loop" whose monitor feeds the source "loopin" (see linux_gates.py). What
 * is played must come back, on the same channel at the same sample time. */
#include "check.h"
#include <AudioToolbox/AudioWorkInterval.h>
#include <errno.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <mach/mach_time.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>

#define ADDRESS(selector, scope, element) (&(AudioObjectPropertyAddress){ selector, scope, element })
#define GLOBAL(selector) ADDRESS(selector, kAudioObjectPropertyScopeGlobal, 0)
enum { In = kAudioObjectPropertyScopeInput, Out = kAudioObjectPropertyScopeOutput };

static UInt32 get32(AudioObjectID o, UInt32 selector, UInt32 scope)
{
	UInt32 v = 0xdeadbeef, size = sizeof v;
	CHECK_EQ(AudioObjectGetPropertyData(o, ADDRESS(selector, scope, 0), 0, NULL, &size, &v), 0);
	return v;
}
static AudioObjectID device(const char *uid)
{
	CFStringRef s = CFStringCreateWithCString(NULL, uid, kCFStringEncodingUTF8);
	AudioObjectID id = 0; UInt32 size = sizeof id;
	CHECK_EQ(AudioObjectGetPropertyData(kAudioObjectSystemObject, GLOBAL(kAudioHardwarePropertyTranslateUIDToDevice), sizeof s, &s, &size, &id), 0);
	CFRelease(s);
	return id;
}
static int wait_for(atomic_int *v, int at_least)
{
	for (int i = 0; i < 500 && atomic_load(v) < at_least; i++) usleep(10000);
	return atomic_load(v) >= at_least;
}

static void host_clock(void)
{
	const UInt64 a = AudioGetCurrentHostTime(), b = mach_absolute_time(), c = AudioGetCurrentHostTime();
	CHECK(a && a <= b && b <= c, "one clock domain");
	const UInt64 values[] = { 0, 1, 999, 1000000007ull, 1ull << 40, 1ull << 62 };
	for (int i = 0; i < 6; i++)
		CHECK_NEAR((double)AudioConvertNanosToHostTime(AudioConvertHostTimeToNanos(values[i])) - (double)values[i], 0, 1);
	const UInt64 before = AudioConvertHostTimeToNanos(AudioGetCurrentHostTime()); usleep(100000);
	const double slept = AudioConvertHostTimeToNanos(AudioGetCurrentHostTime()) - before;
	CHECK(slept >= 99e6 && slept < 1e9, "100 ms measured as %g ns", slept);
	CHECK_NEAR(AudioGetHostClockFrequency() * AudioConvertHostTimeToNanos(1000000000) / 1e9, 1e9, 1);
}

static void enumeration(void)
{
	UInt32 size = 0;
	CHECK_EQ(AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, GLOBAL(kAudioHardwarePropertyDevices), 0, NULL, &size), 0);
	CHECK_EQ(size, 3 * sizeof(AudioObjectID)); /* sink, source, both */
	AudioObjectID ids[8]; size = sizeof ids;
	CHECK_EQ(AudioObjectGetPropertyData(kAudioObjectSystemObject, GLOBAL(kAudioHardwarePropertyDevices), 0, NULL, &size, ids), 0);
	CHECK_EQ(size, 3 * sizeof(AudioObjectID));
	/* An array is returned as far as it fits, in whole elements. */
	AudioObjectID two[3] = { 0, 0, 77 }; size = 2 * sizeof(AudioObjectID) + 1;
	CHECK_EQ(AudioObjectGetPropertyData(kAudioObjectSystemObject, GLOBAL(kAudioHardwarePropertyDevices), 0, NULL, &size, two), 0);
	CHECK_EQ(size, 2 * sizeof(AudioObjectID)); CHECK_EQ(two[2], 77);

	const AudioObjectID out = device("PulseAudio:Sink:loop"), in = device("PulseAudio:Source:loopin");
	CHECK(out && in && out != in, "both endpoints");
	CHECK_EQ(device("no such device"), kAudioObjectUnknown);
	CHECK_EQ(get32(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal), out);
	CHECK_EQ(get32(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultInputDevice, kAudioObjectPropertyScopeGlobal), in);

	for (int i = 0; i < 3; i++) {
		CFStringRef uid = NULL, name = NULL; size = sizeof uid;
		CHECK_EQ(AudioObjectGetPropertyData(ids[i], GLOBAL(kAudioDevicePropertyDeviceUID), 0, NULL, &size, &uid), 0);
		CHECK_EQ(AudioObjectGetPropertyData(ids[i], GLOBAL(kAudioObjectPropertyName), 0, NULL, &size, &name), 0);
		CHECK(uid && CFGetTypeID(uid) == CFStringGetTypeID() && name && CFStringGetLength(name), "names");
		char text[128]; if (uid && CFStringGetCString(uid, text, sizeof text, kCFStringEncodingUTF8)) CHECK_EQ(device(text), ids[i]);
		if (uid) CFRelease(uid);
		if (name) CFRelease(name);
		CHECK_EQ(get32(ids[i], kAudioDevicePropertyDeviceIsAlive, kAudioObjectPropertyScopeGlobal), 1);
		CHECK_EQ(get32(ids[i], kAudioDevicePropertyDeviceIsRunning, kAudioObjectPropertyScopeGlobal), 0);
	}
	/* Directions are truthful. */
	AudioBufferList list; size = sizeof list;
	CHECK_EQ(AudioObjectGetPropertyData(out, ADDRESS(kAudioDevicePropertyStreamConfiguration, Out, 0), 0, NULL, &size, &list), 0);
	CHECK_EQ(list.mNumberBuffers, 1); CHECK_EQ(list.mBuffers[0].mNumberChannels, 2);
	size = sizeof list;
	CHECK_EQ(AudioObjectGetPropertyData(out, ADDRESS(kAudioDevicePropertyStreamConfiguration, In, 0), 0, NULL, &size, &list), 0);
	CHECK_EQ(list.mNumberBuffers, 0);
	/* Every stream belongs to its device and has its direction. */
	AudioStreamID stream = 0; size = sizeof stream;
	CHECK_EQ(AudioObjectGetPropertyData(in, ADDRESS(kAudioDevicePropertyStreams, In, 0), 0, NULL, &size, &stream), 0);
	CHECK_EQ(get32(stream, kAudioStreamPropertyDirection, kAudioObjectPropertyScopeGlobal), 1);
	CHECK_EQ(get32(stream, kAudioObjectPropertyOwner, kAudioObjectPropertyScopeGlobal), in);
	CHECK_EQ(get32(stream, kAudioObjectPropertyClass, kAudioObjectPropertyScopeGlobal), kAudioStreamClassID);
}

static void errors(void)
{
	const AudioObjectID out = device("PulseAudio:Sink:loop");
	UInt32 v, size = sizeof v; Boolean settable;
	CHECK_EQ(AudioObjectGetPropertyData(9999, GLOBAL(kAudioObjectPropertyName), 0, NULL, &size, &v), kAudioHardwareBadObjectError);
	CHECK_EQ(AudioObjectGetPropertyData(out, GLOBAL('zzzz'), 0, NULL, &size, &v), kAudioHardwareUnknownPropertyError);
	CHECK(!AudioObjectHasProperty(out, GLOBAL('zzzz')), "unknown property");
	CHECK(!AudioObjectHasProperty(out, ADDRESS(kAudioDevicePropertyStreamFormat, In, 0)), "no input side");
	struct { AudioStreamBasicDescription f; UInt32 guard; } g; memset(&g, 0x5a, sizeof g); size = sizeof g.f - 1;
	CHECK_EQ(AudioObjectGetPropertyData(out, ADDRESS(kAudioDevicePropertyStreamFormat, Out, 0), 0, NULL, &size, &g), kAudioHardwareBadPropertySizeError);
	CHECK_EQ(g.f.mFormatID, 0x5a5a5a5a); CHECK_EQ(g.guard, 0x5a5a5a5a);
	CHECK_EQ(AudioObjectIsPropertySettable(out, GLOBAL(kAudioDevicePropertyDeviceIsAlive), &settable), 0); CHECK_EQ(settable, 0);
	v = 1; CHECK_EQ(AudioObjectSetPropertyData(out, GLOBAL(kAudioDevicePropertyDeviceIsAlive), 0, NULL, sizeof v, &v), kAudioHardwareUnsupportedOperationError);
	Float64 rate = 12345; CHECK_EQ(AudioObjectSetPropertyData(out, GLOBAL(kAudioDevicePropertyNominalSampleRate), 0, NULL, sizeof rate, &rate), kAudioDeviceUnsupportedFormatError);
	CHECK_EQ(AudioObjectSetPropertyData(out, GLOBAL(kAudioDevicePropertyNominalSampleRate), 0, NULL, 4, &rate), kAudioHardwareBadPropertySizeError);
	AudioTimeStamp t; CHECK_EQ(AudioDeviceGetCurrentTime(out, &t), kAudioHardwareNotRunningError);
	CHECK_EQ(AudioDeviceStart(out, (AudioDeviceIOProcID)12345), kAudioHardwareIllegalOperationError);
	CHECK_EQ(AudioDeviceStart(9999, NULL), kAudioHardwareBadDeviceError);
}

static void formats(void)
{
	const AudioObjectID out = device("PulseAudio:Sink:loop");
	const AudioObjectPropertyAddress format = { kAudioDevicePropertyStreamFormat, Out, 0 };
	AudioStreamBasicDescription f; UInt32 size = sizeof f;
	Float64 rates[] = { 44100, 48000, 88200, 96000, 176400, 192000 };
	for (int i = 0; i < 6; i++) {
		CHECK_EQ(AudioObjectSetPropertyData(out, GLOBAL(kAudioDevicePropertyNominalSampleRate), 0, NULL, sizeof rates[i], &rates[i]), 0);
		CHECK_EQ(AudioObjectGetPropertyData(out, &format, 0, NULL, &size, &f), 0);
		CHECK_EQ(f.mSampleRate, rates[i]); CHECK_EQ(f.mFormatID, kAudioFormatLinearPCM); CHECK_EQ(f.mChannelsPerFrame, 2);
		CHECK_EQ(f.mBytesPerFrame, 8); CHECK_EQ(f.mBytesPerPacket, 8); CHECK_EQ(f.mFramesPerPacket, 1); CHECK_EQ(f.mBitsPerChannel, 32);
	}
	AudioStreamBasicDescription bad[5] = { f, f, f, f, f };
	bad[0].mBytesPerFrame = 44100 * 8; bad[1].mChannelsPerFrame = 200; bad[2].mFormatFlags = kAudioFormatFlagIsSignedInteger; bad[3].mFormatID = 'aac '; bad[4].mSampleRate = 0;
	for (int i = 0; i < 5; i++) CHECK_EQ(AudioObjectSetPropertyData(out, &format, 0, NULL, sizeof f, &bad[i]), kAudioDeviceUnsupportedFormatError);
	f.mSampleRate = 48000; CHECK_EQ(AudioObjectSetPropertyData(out, &format, 0, NULL, sizeof f, &f), 0);
	Float64 rate = 0; size = sizeof rate; CHECK_EQ(AudioObjectGetPropertyData(out, GLOBAL(kAudioDevicePropertyNominalSampleRate), 0, NULL, &size, &rate), 0); CHECK_EQ(rate, 48000);
}

/* Full duplex: a coded signal is played, and every captured frame is checked
 * against what was played at its sample time. */
#define TEST_FRAMES (48000 * 4)
struct loop {
	double origin, next_out, next_in, next_host; int frames, started, gaps, badTimes, offset;
	float *captured; atomic_int cycles, done; UInt32 expectFrames;
};
static float signal_at(int channel, long i) { return i < 0 ? 0 : ((i * (channel ? 7919 : 104729) + channel * 31) % 32749) / 32768.0f - 0.5f; }
static OSStatus loop_proc(AudioObjectID id, const AudioTimeStamp *now, const AudioBufferList *in, const AudioTimeStamp *inTime,
	AudioBufferList *out, const AudioTimeStamp *outTime, void *p)
{
	struct loop *l = p; const UInt32 frames = out->mBuffers[0].mDataByteSize / 8; const float *i = in->mBuffers[0].mData; float *o = out->mBuffers[0].mData;
	if (atomic_load(&l->done)) return 0;
	if (frames != l->expectFrames || in->mBuffers[0].mDataByteSize != frames * 8 || in->mBuffers[0].mNumberChannels != 2) l->badTimes++;
	if (!l->started) { l->started = 1; l->origin = l->next_out = outTime->mSampleTime; l->next_in = inTime->mSampleTime; }
	if (outTime->mSampleTime != l->next_out || inTime->mSampleTime != l->next_in) { l->gaps++; l->next_in = inTime->mSampleTime; l->next_out = outTime->mSampleTime; }
	if (!(outTime->mFlags & kAudioTimeStampHostTimeValid) || !(inTime->mFlags & kAudioTimeStampHostTimeValid) || outTime->mHostTime <= l->next_host
		|| inTime->mHostTime > now->mHostTime || outTime->mHostTime + 1000000 < now->mHostTime) l->badTimes++;
	l->next_host = outTime->mHostTime;
	for (UInt32 f = 0; f < frames; f++) {
		const long at = outTime->mSampleTime - l->origin + f, from = inTime->mSampleTime - l->origin + f;
		o[f * 2] = signal_at(0, at); o[f * 2 + 1] = signal_at(1, at);
		if (from >= 0 && from < TEST_FRAMES) { l->captured[from * 2] = i[f * 2]; l->captured[from * 2 + 1] = i[f * 2 + 1]; }
	}
	l->next_out += frames; l->next_in += frames; atomic_fetch_add(&l->cycles, 1);
	if (inTime->mSampleTime - l->origin >= TEST_FRAMES) atomic_store(&l->done, 1);
	return 0;
}
static OSStatus count_overload(AudioObjectID o, UInt32 n, const AudioObjectPropertyAddress *a, void *p) { atomic_fetch_add((atomic_int *)p, 1); return 0; }
/* 512 frames must be lossless. Smaller buffers depend on how promptly the
 * host schedules, so they may lose audio, but never without saying so. */
static void duplex(UInt32 frames, double rate)
{
	atomic_int overloads = 0;
	const AudioObjectID both = device("PulseAudio:Duplex");
	struct loop l = { .captured = calloc(TEST_FRAMES * 2, sizeof(float)), .expectFrames = frames };
	AudioDeviceIOProcID proc = NULL;
	CHECK_EQ(AudioObjectSetPropertyData(both, GLOBAL(kAudioDevicePropertyBufferFrameSize), 0, NULL, sizeof frames, &frames), 0);
	CHECK_EQ(AudioObjectSetPropertyData(both, GLOBAL(kAudioDevicePropertyNominalSampleRate), 0, NULL, sizeof rate, &rate), 0);
	CHECK_EQ(AudioDeviceCreateIOProcID(both, loop_proc, &l, &proc), 0);
	CHECK_EQ(AudioObjectAddPropertyListener(both, GLOBAL(kAudioDeviceProcessorOverload), count_overload, &overloads), 0);
	CHECK_EQ(AudioDeviceStart(both, proc), 0);
	CHECK_EQ(get32(both, kAudioDevicePropertyDeviceIsRunning, kAudioObjectPropertyScopeGlobal), 1);
	for (int i = 0; i < 1500 && !atomic_load(&l.done); i++) usleep(10000);
	CHECK(atomic_load(&l.done), "the run must complete (%d cycles)", atomic_load(&l.cycles));
	CHECK_EQ(AudioDeviceStop(both, proc), 0); CHECK_EQ(AudioDeviceDestroyIOProcID(both, proc), 0);
	usleep(50000); AudioObjectRemovePropertyListener(both, GLOBAL(kAudioDeviceProcessorOverload), count_overload, &overloads);
	const int excused = frames < 512 && atomic_load(&overloads);
	if (!excused) { CHECK_EQ(l.gaps, 0); CHECK_EQ(l.badTimes, 0); }
	/* Find where the played signal landed, then require every frame there. */
	int found = 0, shift = 0;
	const long probe = 24000;
	for (int s = -4800; s <= 4800 && !found && rate == 48000; s++) {
		found = 1;
		for (int f = 0; f < 32 && found; f++) found = fabsf(l.captured[(probe + s + f) * 2] - signal_at(0, probe + f)) < 1e-6f;
		shift = s;
	}
	if (rate == 48000) {
		CHECK(found, "the played signal must come back");
		long wrong = 0;
		for (long f = 9600; found && f < TEST_FRAMES - 4801; f++) for (int c = 0; c < 2; c++) wrong += fabsf(l.captured[(f + shift) * 2 + c] - signal_at(c, f)) > 1e-6f;
		if (!excused) CHECK_EQ(wrong, 0);
		printf("  %u frames: %ld samples lost, %d overloads reported\n", frames, wrong, atomic_load(&overloads));
		printf("  %u frames: loop-back lands %d frames from its sample time\n", frames, shift);
		CHECK(abs(shift) <= 480, "within 10 ms, got %d frames", shift);
	}
	free(l.captured);
}
static void duplex_loopback(void) { duplex(512, 48000); duplex(256, 48000); duplex(128, 48000); }
static void duplex_other_rates(void) { duplex(512, 44100); duplex(512, 96000); duplex(512, 48000); }

struct tone { float value; atomic_int calls; int stopAfter; AudioDeviceIOProcID self; AudioObjectID device; double first; };
static OSStatus tone_proc(AudioObjectID id, const AudioTimeStamp *now, const AudioBufferList *in, const AudioTimeStamp *it, AudioBufferList *out, const AudioTimeStamp *ot, void *p)
{
	struct tone *t = p; float *o = out->mNumberBuffers ? out->mBuffers[0].mData : NULL;
	for (UInt32 i = 0; o && i < out->mBuffers[0].mDataByteSize / 4; i++) o[i] = t->value;
	const int n = atomic_fetch_add(&t->calls, 1) + 1;
	if (n == 1) t->first = ot->mSampleTime;
	if (n == t->stopAfter) AudioDeviceStop(id, t->self);
	return 0;
}
struct meter { float last; atomic_int calls; };
static OSStatus meter_proc(AudioObjectID id, const AudioTimeStamp *now, const AudioBufferList *in, const AudioTimeStamp *it, AudioBufferList *out, const AudioTimeStamp *ot, void *p)
{
	struct meter *m = p; if (in->mNumberBuffers) m->last = ((float *)in->mBuffers[0].mData)[0]; atomic_fetch_add(&m->calls, 1); return 0;
}
static void clients_are_mixed(void)
{
	const AudioObjectID out = device("PulseAudio:Sink:loop"), in = device("PulseAudio:Source:loopin");
	struct tone a = { .value = 0.25f }, b = { .value = 0.5f }; struct meter m = {0}; AudioDeviceIOProcID pa, pb, pm;
	CHECK_EQ(AudioDeviceCreateIOProcID(out, tone_proc, &a, &pa), 0); CHECK_EQ(AudioDeviceCreateIOProcID(out, tone_proc, &b, &pb), 0); CHECK(pa != pb, "distinct IDs");
	CHECK_EQ(AudioDeviceCreateIOProcID(in, meter_proc, &m, &pm), 0);
	CHECK_EQ(AudioDeviceStart(in, pm), 0); CHECK_EQ(AudioDeviceStart(out, pa), 0); CHECK_EQ(AudioDeviceStart(out, pb), 0);
	usleep(700000); CHECK(m.last == 0.75f, "sum, got %g", m.last);
	CHECK_EQ(AudioDeviceStop(out, pb), 0); const int calls = atomic_load(&b.calls); usleep(500000);
	CHECK(m.last == 0.25f, "one client left, got %g", m.last); CHECK_EQ(atomic_load(&b.calls), calls);
	CHECK_EQ(AudioDeviceStop(out, pa), 0); CHECK_EQ(AudioDeviceStop(out, pa), kAudioHardwareNotRunningError); CHECK_EQ(AudioDeviceStop(in, pm), 0);
	CHECK_EQ(get32(out, kAudioDevicePropertyDeviceIsRunning, kAudioObjectPropertyScopeGlobal), 0);
	AudioDeviceDestroyIOProcID(out, pa); AudioDeviceDestroyIOProcID(out, pb); AudioDeviceDestroyIOProcID(in, pm);
	CHECK_EQ(AudioDeviceDestroyIOProcID(out, pa), kAudioHardwareIllegalOperationError);
}

static void stop_inside_callback(void)
{
	const AudioObjectID out = device("PulseAudio:Sink:loop"); struct tone t = { .stopAfter = 3 };
	CHECK_EQ(AudioDeviceCreateIOProcID(out, tone_proc, &t, &t.self), 0); CHECK_EQ(AudioDeviceStart(out, t.self), 0);
	CHECK(wait_for(&t.calls, 3), "three calls"); usleep(200000); CHECK_EQ(atomic_load(&t.calls), 3);
	CHECK_EQ(get32(out, kAudioDevicePropertyDeviceIsRunning, kAudioObjectPropertyScopeGlobal), 0);
	CHECK_EQ(AudioDeviceDestroyIOProcID(out, t.self), 0);
}

static void start_at_time(void)
{
	const AudioObjectID out = device("PulseAudio:Sink:loop"); struct tone keep = {0}, late = {0}; AudioDeviceIOProcID k, l; UInt32 frames = 0, size = sizeof frames;
	AudioObjectGetPropertyData(out, GLOBAL(kAudioDevicePropertyBufferFrameSize), 0, NULL, &size, &frames);
	AudioDeviceCreateIOProcID(out, tone_proc, &keep, &k); AudioDeviceCreateIOProcID(out, tone_proc, &late, &l);
	CHECK_EQ(AudioDeviceStart(out, k), 0); CHECK(wait_for(&keep.calls, 5), "running");
	AudioTimeStamp now = {0}, at, host = { .mFlags = kAudioTimeStampHostTimeValid }, back = { .mFlags = kAudioTimeStampSampleTimeValid };
	CHECK_EQ(AudioDeviceGetCurrentTime(out, &now), 0); CHECK_EQ(now.mFlags & kAudioTimeStampSampleHostTimeValid, kAudioTimeStampSampleHostTimeValid);
	at = (AudioTimeStamp){ .mSampleTime = floor(now.mSampleTime) + 24000, .mFlags = kAudioTimeStampSampleTimeValid };
	CHECK_EQ(AudioDeviceTranslateTime(out, &at, &host), 0); CHECK_NEAR(AudioConvertHostTimeToNanos(host.mHostTime - now.mHostTime) / 1e9, 0.5, 0.01);
	CHECK_EQ(AudioDeviceTranslateTime(out, &host, &back), 0); CHECK_NEAR(back.mSampleTime, at.mSampleTime, 5); /* the line is re-estimated every cycle */
	const double requested = at.mSampleTime;
	CHECK_EQ(AudioDeviceStartAtTime(out, l, &at, 0), 0); CHECK_NEAR(at.mSampleTime, requested, 1e-6);
	CHECK(wait_for(&late.calls, 1), "started"); CHECK(late.first <= requested && late.first + frames > requested, "first cycle %g for %g", late.first, requested);
	AudioDeviceStop(out, l); AudioDeviceStop(out, k); AudioDeviceDestroyIOProcID(out, l); AudioDeviceDestroyIOProcID(out, k);
}

static void hundred_cycles(void)
{
	const AudioObjectID both = device("PulseAudio:Duplex"); struct tone t = {0};
	const int first = dup(0); close(first);
	for (int i = 0; i < 100; i++) {
		AudioDeviceIOProcID p; const int before = atomic_load(&t.calls);
		CHECK_EQ(AudioDeviceCreateIOProcID(both, tone_proc, &t, &p), 0); CHECK_EQ(AudioDeviceStart(both, p), 0);
		CHECK(wait_for(&t.calls, before + 1), "cycle %d ran", i);
		CHECK_EQ(AudioDeviceStop(both, p), 0); const int after = atomic_load(&t.calls); CHECK_EQ(AudioDeviceDestroyIOProcID(both, p), 0);
		CHECK_EQ(atomic_load(&t.calls), after);
	}
	const int last = dup(0); close(last); CHECK(last <= first + 2, "descriptors leaked: %d then %d", first, last);
}

struct heard { atomic_int calls; UInt32 selector; AudioObjectID object; };
static OSStatus listener(AudioObjectID o, UInt32 n, const AudioObjectPropertyAddress *a, void *p) { struct heard *h = p; h->selector = a[0].mSelector; h->object = o; atomic_fetch_add(&h->calls, 1); return 0; }
static void notifications(void)
{
	const AudioObjectID out = device("PulseAudio:Sink:loop"); struct heard h = {0}, w = {0}; UInt32 frames = 1024, size = sizeof frames;
	const AudioObjectPropertyAddress any = { kAudioObjectPropertySelectorWildcard, kAudioObjectPropertyScopeWildcard, kAudioObjectPropertyElementWildcard };
	CHECK_EQ(AudioObjectAddPropertyListener(out, GLOBAL(kAudioDevicePropertyBufferFrameSize), listener, &h), 0);
	CHECK_EQ(AudioObjectAddPropertyListener(out, GLOBAL(kAudioDevicePropertyBufferFrameSize), listener, &h), 0); /* no second registration */
	CHECK_EQ(AudioObjectAddPropertyListener(out, &any, listener, &w), 0);
	__block atomic_int blocks = 0; atomic_int *blockCount = &blocks; dispatch_queue_t q = dispatch_queue_create("listener", NULL);
	AudioObjectPropertyListenerBlock b = ^(UInt32 n, const AudioObjectPropertyAddress *a) { atomic_fetch_add(blockCount, 1); };
	CHECK_EQ(AudioObjectAddPropertyListenerBlock(out, GLOBAL(kAudioDevicePropertyBufferFrameSize), q, b), 0);
	CHECK_EQ(AudioObjectSetPropertyData(out, GLOBAL(kAudioDevicePropertyBufferFrameSize), 0, NULL, size, &frames), 0);
	CHECK_EQ(get32(out, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal), 1024);
	CHECK(wait_for(&h.calls, 1) && wait_for(&w.calls, 1) && wait_for(blockCount, 1), "all three forms"); usleep(100000);
	CHECK_EQ(atomic_load(&h.calls), 1); CHECK_EQ(h.selector, kAudioDevicePropertyBufferFrameSize); CHECK_EQ(h.object, out);
	CHECK_EQ(AudioObjectSetPropertyData(out, GLOBAL(kAudioDevicePropertyBufferFrameSize), 0, NULL, size, &frames), 0); usleep(100000); CHECK_EQ(atomic_load(&h.calls), 1); /* unchanged value */
	CHECK_EQ(AudioObjectRemovePropertyListener(out, GLOBAL(kAudioDevicePropertyBufferFrameSize), listener, &h), 0);
	CHECK_EQ(AudioObjectRemovePropertyListenerBlock(out, GLOBAL(kAudioDevicePropertyBufferFrameSize), q, b), 0);
	const int wild = atomic_load(&w.calls); frames = 5; /* below the range: nearest legal size, truthfully read back */
	CHECK_EQ(AudioObjectSetPropertyData(out, GLOBAL(kAudioDevicePropertyBufferFrameSize), 0, NULL, size, &frames), 0);
	CHECK_EQ(get32(out, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal), 16);
	CHECK(wait_for(&w.calls, wild + 1), "wildcard"); CHECK_EQ(atomic_load(&h.calls), 1); CHECK_EQ(atomic_load(blockCount), 1);
	frames = 512; AudioObjectSetPropertyData(out, GLOBAL(kAudioDevicePropertyBufferFrameSize), 0, NULL, size, &frames);
	AudioObjectRemovePropertyListener(out, &any, listener, &w);
}

static void volume_and_mute(void)
{
	const AudioObjectID out = device("PulseAudio:Sink:loop"); Float32 v = 0.5f, dB; UInt32 size = sizeof v, mute = 1; struct heard h = {0};
	const AudioObjectPropertyAddress right = { kAudioDevicePropertyVolumeScalar, Out, 2 };
	CHECK_EQ(AudioObjectAddPropertyListener(out, &right, listener, &h), 0);
	CHECK_EQ(AudioObjectSetPropertyData(out, &right, 0, NULL, size, &v), 0); CHECK(wait_for(&h.calls, 1), "volume notification");
	CHECK_EQ(AudioObjectGetPropertyData(out, &right, 0, NULL, &size, &v), 0); CHECK_NEAR(v, 0.5, 1e-4);
	CHECK_EQ(AudioObjectGetPropertyData(out, ADDRESS(kAudioDevicePropertyVolumeScalar, Out, 1), 0, NULL, &size, &v), 0); CHECK_NEAR(v, 1, 1e-4);
	CHECK_EQ(AudioObjectGetPropertyData(out, ADDRESS(kAudioDevicePropertyVolumeDecibels, Out, 2), 0, NULL, &size, &dB), 0); CHECK_NEAR(dB, 60 * log10(0.5), 0.01);
	CHECK_EQ(AudioObjectGetPropertyData(out, ADDRESS(kAudioDevicePropertyVolumeScalar, Out, 3), 0, NULL, &size, &v), kAudioHardwareUnknownPropertyError);
	v = 1; CHECK_EQ(AudioObjectSetPropertyData(out, &right, 0, NULL, size, &v), 0);
	const AudioObjectPropertyAddress m = { kAudioDevicePropertyMute, Out, 0 };
	CHECK_EQ(AudioObjectSetPropertyData(out, &m, 0, NULL, sizeof mute, &mute), 0); CHECK_EQ(get32(out, kAudioDevicePropertyMute, Out), 1);
	mute = 0; CHECK_EQ(AudioObjectSetPropertyData(out, &m, 0, NULL, sizeof mute, &mute), 0); CHECK_EQ(get32(out, kAudioDevicePropertyMute, Out), 0);
	AudioObjectRemovePropertyListener(out, &right, listener, &h);
}

static void aggregate_devices(void)
{
	CFStringRef uids[] = { CFSTR("PulseAudio:Sink:loop"), CFSTR("PulseAudio:Source:loopin") }; const void *subs[2]; const void *key = CFSTR(kAudioSubDeviceUIDKey);
	for (int i = 0; i < 2; i++) subs[i] = CFDictionaryCreate(NULL, &key, (const void **)&uids[i], 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	CFArrayRef list = CFArrayCreate(NULL, subs, 2, &kCFTypeArrayCallBacks);
	const void *keys[] = { CFSTR(kAudioAggregateDeviceUIDKey), CFSTR(kAudioAggregateDeviceNameKey), CFSTR(kAudioAggregateDeviceSubDeviceListKey) }, *values[] = { CFSTR("test.aggregate"), CFSTR("Test"), list };
	CFDictionaryRef d = CFDictionaryCreate(NULL, keys, values, 3, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	AudioObjectID a = 0; CHECK_EQ(AudioHardwareCreateAggregateDevice(d, &a), 0); CHECK_EQ(device("test.aggregate"), a);
	CHECK_EQ(get32(a, kAudioObjectPropertyClass, kAudioObjectPropertyScopeGlobal), kAudioAggregateDeviceClassID);
	struct tone t = {0}; AudioDeviceIOProcID p; CHECK_EQ(AudioDeviceCreateIOProcID(a, tone_proc, &t, &p), 0); CHECK_EQ(AudioDeviceStart(a, p), 0); CHECK(wait_for(&t.calls, 3), "aggregate runs");
	CHECK_EQ(AudioHardwareDestroyAggregateDevice(a), kAudioHardwareIllegalOperationError); AudioDeviceStop(a, p); AudioDeviceDestroyIOProcID(a, p);
	CHECK_EQ(AudioHardwareDestroyAggregateDevice(a), 0); CHECK_EQ(device("test.aggregate"), 0);
	UInt32 v, size = sizeof v; CHECK_EQ(AudioObjectGetPropertyData(a, GLOBAL(kAudioObjectPropertyClass), 0, NULL, &size, &v), kAudioHardwareBadObjectError);
	CHECK_EQ(AudioHardwareCreateAggregateDevice(NULL, &a), kAudioHardwareIllegalOperationError);
	CFRelease(d); CFRelease(list); CFRelease(subs[0]); CFRelease(subs[1]);
}

/* linux_gates.py unloads and reloads the source while this case runs. */
/* Render threads of an application work with the I/O thread as one group; os/workgroup.h */
struct grouped { os_workgroup_t group; _Atomic int calls, already; };
static OSStatus grouped_proc(AudioObjectID d, const AudioTimeStamp *now, const AudioBufferList *in, const AudioTimeStamp *it, AudioBufferList *out, const AudioTimeStamp *ot, void *p)
{
	struct grouped *g = p; os_workgroup_join_token_s token;
	if (os_workgroup_join(g->group, &token) == EALREADY) atomic_fetch_add(&g->already, 1);
	atomic_fetch_add(&g->calls, 1);
	return 0;
}
static void *group_member(void *p)
{
	os_workgroup_join_token_s token, other;
	if (os_workgroup_join(p, &token) != 0) return "join";
	if (os_workgroup_join(p, &other) != EALREADY) return "join twice";
	os_workgroup_leave(p, &token);
	return NULL;
}
static void workgroups(void)
{
	const AudioObjectID out = get32(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal);
	struct grouped g = {0}; UInt32 size = sizeof(g.group); AudioDeviceIOProcID p; pthread_t t; void *problem;
	CHECK_EQ(AudioObjectGetPropertyData(out, GLOBAL(kAudioDevicePropertyIOThreadOSWorkgroup), 0, NULL, &size, &g.group), 0);
	CHECK(g.group && size == sizeof(g.group));
	CHECK_EQ(AudioDeviceCreateIOProcID(out, grouped_proc, &g, &p), 0); CHECK_EQ(AudioDeviceStart(out, p), 0);
	CHECK(wait_for(&g.calls, 10), "called"); CHECK_EQ(atomic_load(&g.already), atomic_load(&g.calls));	/* the I/O thread is a member */
	for (int i = 0; i < 3; i++) { pthread_create(&t, NULL, group_member, g.group); pthread_join(t, &problem); CHECK(!problem, "%s", (char *) problem); }
	CHECK_EQ(os_workgroup_max_parallel_threads(g.group, NULL), sysconf(_SC_NPROCESSORS_ONLN));
	CHECK_EQ(AudioDeviceStop(out, p), 0); AudioDeviceDestroyIOProcID(out, p); os_release(g.group);

	os_workgroup_interval_t own = AudioWorkIntervalCreate("own", OS_CLOCK_MACH_ABSOLUTE_TIME, NULL);
	os_workgroup_join_token_s token; const uint64_t now = mach_absolute_time();
	CHECK(own != NULL); CHECK_EQ(os_workgroup_join((os_workgroup_t) own, &token), 0);
	CHECK_EQ(os_workgroup_interval_finish(own, NULL), EINVAL);	/* not started */
	CHECK_EQ(os_workgroup_interval_start(own, now, now - 1, NULL), EINVAL);
	CHECK_EQ(os_workgroup_interval_start(own, now, now + 1000000, NULL), 0);
	CHECK(os_workgroup_interval_start(own, now, now + 1000000, NULL) != 0);	/* already started */
	CHECK_EQ(os_workgroup_interval_update(own, now + 2000000, NULL), 0);
	CHECK_EQ(os_workgroup_interval_finish(own, NULL), 0);
	os_workgroup_leave((os_workgroup_t) own, &token);
	os_workgroup_cancel((os_workgroup_t) own); CHECK(os_workgroup_testcancel((os_workgroup_t) own));
	CHECK_EQ(os_workgroup_join((os_workgroup_t) own, &token), EINVAL);
	os_release(own);
}

static void hotplug(void)
{
	const AudioObjectID in = device("PulseAudio:Source:loopin"); struct heard alive = {0}, list = {0}, stopped = {0}; struct meter m = {0}; AudioDeviceIOProcID p;
	AudioObjectAddPropertyListener(in, GLOBAL(kAudioDevicePropertyDeviceIsAlive), listener, &alive); AudioObjectAddPropertyListener(in, GLOBAL(kAudioDevicePropertyIOStoppedAbnormally), listener, &stopped);
	AudioObjectAddPropertyListener(kAudioObjectSystemObject, GLOBAL(kAudioHardwarePropertyDevices), listener, &list);
	CHECK_EQ(AudioDeviceCreateIOProcID(in, meter_proc, &m, &p), 0); CHECK_EQ(AudioDeviceStart(in, p), 0); CHECK(wait_for(&m.calls, 2), "capturing");
	puts("HOTPLUG remove"); fflush(stdout);
	CHECK(wait_for(&alive.calls, 1) && wait_for(&list.calls, 1) && wait_for(&stopped.calls, 1), "removal is announced");
	CHECK_EQ(get32(in, kAudioDevicePropertyDeviceIsAlive, kAudioObjectPropertyScopeGlobal), 0); CHECK_EQ(get32(in, kAudioDevicePropertyDeviceIsRunning, kAudioObjectPropertyScopeGlobal), 0);
	CHECK_EQ(device("PulseAudio:Source:loopin"), 0); CHECK_EQ(AudioDeviceStart(in, p), kAudioHardwareBadDeviceError);
	puts("HOTPLUG add"); fflush(stdout);
	CHECK(wait_for(&alive.calls, 2), "return is announced"); CHECK_EQ(device("PulseAudio:Source:loopin"), in); /* identity survives */
	const int before = atomic_load(&m.calls); CHECK_EQ(AudioDeviceStart(in, p), 0); CHECK(wait_for(&m.calls, before + 2), "capturing again"); CHECK_EQ(AudioDeviceStop(in, p), 0); AudioDeviceDestroyIOProcID(in, p);
}

int main(int argc, char **argv)
{
	CASE(host_clock); CASE(enumeration); CASE(errors); CASE(formats); CASE(duplex_loopback); CASE(duplex_other_rates); CASE(clients_are_mixed);
	CASE(stop_inside_callback); CASE(start_at_time); CASE(hundred_cycles); CASE(notifications); CASE(volume_and_mute); CASE(aggregate_devices); CASE(workgroups);
	if (argc > 1 && !strcmp(argv[1], "hotplug")) CASE(hotplug);
	return CHECK_DONE();
}
