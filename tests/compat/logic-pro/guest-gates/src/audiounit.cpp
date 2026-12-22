/* LINK: AudioToolbox CoreFoundation cxx */
/* Audio Component discovery, lifetime, dispatch and validation with fixture bundles.
 * Contracts: AudioComponent.h, AUComponent.h, AudioUnitProperties.h and the Audio Unit
 * Programming Guide. */
#include "aufixtures.h"
#include "check.h"
#include <atomic>
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <thread>
#include <vector>

static AudioComponentDescription describe(OSType type, OSType subtype, OSType manufacturer = kFixtureManufacturer)
{
	AudioComponentDescription desc = { type, subtype, manufacturer, 0, 0 };
	return desc;
}

static AudioComponent find(OSType type, OSType subtype, OSType manufacturer = kFixtureManufacturer)
{
	AudioComponentDescription desc = describe(type, subtype, manufacturer);
	return AudioComponentFindNext(NULL, &desc);
}

static AudioUnit make(OSType type, OSType subtype)
{
	AudioUnit unit = NULL;
	CHECK_EQ(AudioComponentInstanceNew(find(type, subtype), &unit), noErr);
	return unit;
}

static bool nameIs(AudioComponent c, const char* want)
{
	CFStringRef name = NULL;
	char buffer[256] = "";
	if (AudioComponentCopyName(c, &name) == noErr && name)
	{
		CFStringGetCString(name, buffer, sizeof(buffer), kCFStringEncodingUTF8);
		CFRelease(name);
	}
	if (strcmp(buffer, want))
		printf("  name is \"%s\"\n", buffer);
	return strcmp(buffer, want) == 0;
}

template <int Channels> struct ABL
{
	AudioBufferList list;
	AudioBuffer more[Channels];
	std::vector<Float32> data[Channels];
	ABL(UInt32 frames) { for (auto& d : data) d.assign(frames, 0); reset(); }
	AudioBufferList* reset()
	{
		list.mNumberBuffers = Channels;
		for (int i = 0; i < Channels; i++)
			list.mBuffers[i] = { 1, UInt32(data[i].size() * 4), data[i].data() };
		return &list;
	}
};

static AudioTimeStamp stamp(Float64 t)
{
	AudioTimeStamp ts = {};
	ts.mFlags = kAudioTimeStampSampleTimeValid;
	ts.mSampleTime = t;
	return ts;
}

static OSStatus ones(void*, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 frames, AudioBufferList* data)
{
	for (UInt32 b = 0; b < data->mNumberBuffers; b++)
		for (UInt32 i = 0; i < frames; i++)
			((Float32*) data->mBuffers[b].mData)[i] = 1;
	return noErr;
}

static void feedOnes(AudioUnit unit)
{
	AURenderCallbackStruct cb = { ones, NULL };
	CHECK_EQ(AudioUnitSetProperty(unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof(cb)), noErr);
}

static const FixtureComponent kUnits[] = {
	{ "aufx", "gain", "Fixture: G\xc3\xa4in \xe2\x99\xab", "GainFactory", 0x10203, "<key>sandboxSafe</key><true/>" },
	{ "aumu", "puls", "Fixture: Pulse", "PulseFactory", 1 },
	{ "aufx", "nan ", "Fixture: NaN", "NotANumberFactory", 1 },
	{ "aufx", "rerr", "Fixture: Render error", "RenderErrorFactory", 1 },
	{ "aufx", "crsh", "Fixture: Crash", "CrasherFactory", 1 },
	{ "aufx", "hang", "Fixture: Hang", "HangerFactory", 1 },
	{ "aufx", "inif", "Fixture: Initialize fails", "InitFailureFactory", 1 },
	{ "aufx", "auth", "Fixture: Unauthorized", "UnauthorizedFactory", 1 },
	{ "aufx", "opnf", "Fixture: Open fails", "OpenFailureFactory", 1 },
	{ "aufx", "null", "Fixture: Factory fails", "NoInstanceFactory", 1 },
	{ "aufx", "miss", "Fixture: No such factory", "NotThereFactory", 1 },
	/* and entries that are not components at all */
	{ "aufx", "nofa", "Fixture: No factory name", NULL, 1 },
	{ "toolong", "gain", "Fixture: Bad type", "GainFactory", 1 },
};

static void discovery(void)
{
	AudioComponent gain = find('aufx', 'gain');
	CHECK(gain != NULL);
	CHECK(nameIs(gain, "Fixture: G\xc3\xa4in \xe2\x99\xab"));

	AudioComponentDescription desc;
	UInt32 version = 0;
	CHECK_EQ(AudioComponentGetDescription(gain, &desc), noErr);
	CHECK_EQ(desc.componentType, 'aufx');
	CHECK_EQ(desc.componentSubType, 'gain');
	CHECK_EQ(desc.componentManufacturer, kFixtureManufacturer);
	CHECK(desc.componentFlags & kAudioComponentFlag_SandboxSafe);
	CHECK(!(desc.componentFlags & kAudioComponentFlag_IsV3AudioUnit));
	CHECK_EQ(AudioComponentGetVersion(gain, &version), noErr);
	CHECK_EQ(version, 0x10203);

	/* zero is a wildcard, and iteration agrees with the count */
	AudioComponentDescription mine = describe(0, 0);
	UInt32 count = 0;
	bool seenTwice = false;
	std::vector<AudioComponent> seen;
	for (AudioComponent c = NULL; (c = AudioComponentFindNext(c, &mine)) && count < 100; count++)
	{
		for (AudioComponent s : seen)
			seenTwice |= s == c;
		seen.push_back(c);
	}
	CHECK_EQ(count, 11);
	CHECK(!seenTwice);
	CHECK_EQ(AudioComponentCount(&mine), count);
	AudioComponentDescription none = describe('aufx', '????');
	CHECK_EQ(AudioComponentCount(&none), 0);
	CHECK(AudioComponentFindNext(NULL, &none) == NULL);
	CHECK(find('aufx', 'nofa') == NULL);

	/* the flags of a search are only looked at through its mask */
	desc = describe('aufx', 0);
	desc.componentFlags = desc.componentFlagsMask = kAudioComponentFlag_SandboxSafe;
	CHECK(AudioComponentFindNext(NULL, &desc) == gain);
	CHECK(AudioComponentFindNext(gain, &desc) == NULL);

	/* system units are there too, and all of it can be iterated to the end */
	CHECK(find(kAudioUnitType_Output, kAudioUnitSubType_HALOutput, kAudioUnitManufacturer_Apple) != NULL);
	AudioComponentDescription any = {};
	count = 0;
	for (AudioComponent c = NULL; (c = AudioComponentFindNext(c, &any)) && count < 10000;)
		count++;
	CHECK_EQ(AudioComponentCount(&any), count);

	CHECK(AudioComponentFindNext(NULL, NULL) == NULL);
	CHECK_EQ(AudioComponentCount(NULL), 0);
	CFStringRef name = (CFStringRef) 1;
	CHECK(AudioComponentCopyName((AudioComponent) 0x8fffffff, &name) != noErr);
	CHECK(name == NULL);
	CHECK(AudioComponentGetVersion((AudioComponent) 0x8fffffff, &version) != noErr);
}

static std::atomic<int> registrationChanges;
static void registrationsChanged(CFNotificationCenterRef, void*, CFStringRef, const void*, CFDictionaryRef) { registrationChanges++; }

static void rescan(void)
{
	CFNotificationCenterAddObserver(CFNotificationCenterGetLocalCenter(), &registrationChanges, registrationsChanged,
		kAudioComponentRegistrationsChangedNotification, NULL, CFNotificationSuspensionBehaviorDeliverImmediately);
	const FixtureComponent v1 = { "aufx", "late", "Late 1", "GainFactory", 1 }, v2 = { "aufx", "late", "Late 2", "GainFactory", 2 },
		v3 = { "aufx", "late", "Late 3", "GainFactory", 3 };

	CHECK(find('aufx', 'late') == NULL);
	CHECK_EQ(registrationChanges, 0);
	const std::string first = installComponent("Late \xe2\x99\xab", &v1, 1);
	AudioComponent c1 = find('aufx', 'late');
	CHECK(nameIs(c1, "Late 1"));
	CHECK_EQ(registrationChanges, 1);
	AudioUnit unit = make('aufx', 'late');

	/* of two versions, the newer one is found first, whatever the installation order */
	const std::string second = installComponent("Another", &v3, 1);
	CHECK(nameIs(find('aufx', 'late'), "Late 3"));
	AudioComponentDescription desc = describe('aufx', 'late');
	CHECK_EQ(AudioComponentCount(&desc), 2);
	removeTree(second);
	CHECK(nameIs(find('aufx', 'late'), "Late 1"));

	/* replaced in place */
	removeTree(first);
	installComponent("Late \xe2\x99\xab", &v2, 1);
	CHECK(nameIs(find('aufx', 'late'), "Late 2"));
	CHECK_EQ(AudioComponentCount(&desc), 1);

	removeTree(first);
	CHECK(find('aufx', 'late') == NULL);
	/* what is running keeps running */
	CHECK_EQ(AudioUnitSetParameter(unit, kFixtureGain_Gain, kAudioUnitScope_Global, 0, 2, 0), noErr);
	CHECK(AudioComponentInstanceGetComponent(unit) == c1);
	CHECK_EQ(AudioComponentInstanceDispose(unit), noErr);
	CFNotificationCenterRemoveObserver(CFNotificationCenterGetLocalCenter(), &registrationChanges, kAudioComponentRegistrationsChangedNotification, NULL);

	/* bundles that make no sense are skipped */
	const std::string broken = componentsDirectory() + "/Broken.component/Contents";
	makePath(broken);
	writeText(broken + "/Info.plist", "this is no property list");
	makePath(componentsDirectory() + "/Empty.component");
	CHECK(find('aufx', 'gain') != NULL);
	writeText(broken + "/Info.plist", infoPlist("x", "x", "<key>AudioComponents</key><string>none</string>"));
	CHECK(find('aufx', 'gain') != NULL);
}

static int liveInstances()
{
	static int (*live)(void);
	if (!live)
	{
		AudioUnit unit = make('aufx', 'gain');
		AudioUnitCocoaViewInfo view = {};
		UInt32 size = sizeof(view);
		CHECK_EQ(AudioUnitGetProperty(unit, kAudioUnitProperty_CocoaUI, kAudioUnitScope_Global, 0, &view, &size), noErr);
		CFURLRef resources = CFURLCreateCopyDeletingLastPathComponent(NULL, view.mCocoaAUViewBundleLocation);
		CFURLRef contents = CFURLCreateCopyDeletingLastPathComponent(NULL, resources), bundleURL = CFURLCreateCopyDeletingLastPathComponent(NULL, contents);
		CFBundleRef bundle = CFBundleCreate(NULL, bundleURL);
		CHECK(bundle != NULL);
		if (bundle)
			live = (int (*)(void)) CFBundleGetFunctionPointerForName(bundle, CFSTR("FixtureLiveInstances"));
		CHECK(live != NULL);
		CFRelease(resources); CFRelease(contents); CFRelease(bundleURL);
		CFRelease(view.mCocoaAUViewBundleLocation); CFRelease(view.mCocoaAUViewClass[0]);
		AudioComponentInstanceDispose(unit);
	}
	return live ? live() : -1;
}

static void lifecycle(void)
{
	CHECK_EQ(liveInstances(), 0);
	AudioComponent gain = find('aufx', 'gain');
	ABL<2> out(64);
	AudioUnit previous = NULL, first = NULL;
	int bad = 0;
	for (int i = 0; i < 1000; i++)
	{
		AudioUnit unit = NULL;
		bad += AudioComponentInstanceNew(gain, &unit) != noErr || unit == previous || !unit;
		AURenderCallbackStruct cb = { ones, NULL };
		bad += AudioUnitSetProperty(unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof(cb)) != noErr;
		bad += AudioUnitInitialize(unit) != noErr;
		bad += AudioUnitInitialize(unit) != noErr; /* again is harmless */
		AudioTimeStamp ts = stamp(0);
		bad += AudioUnitRender(unit, NULL, &ts, 0, 64, out.reset()) != noErr || out.data[1][63] != 1;
		if (i % 2)
			bad += AudioUnitUninitialize(unit) != noErr || AudioUnitUninitialize(unit) != noErr;
		bad += AudioComponentInstanceDispose(unit) != noErr;
		previous = unit;
		if (!first)
			first = unit;
	}
	CHECK_EQ(bad, 0);
	CHECK_EQ(liveInstances(), 0);

	/* handles that are gone, or never were */
	AudioTimeStamp ts = stamp(0);
	Float32 value;
	for (AudioUnit stale : { previous, first, (AudioUnit) 0x80000001, (AudioUnit) 0xffffffff, (AudioUnit) NULL })
	{
		CHECK(AudioUnitInitialize(stale) != noErr);
		CHECK(AudioUnitRender(stale, NULL, &ts, 0, 64, out.reset()) != noErr);
		CHECK(AudioUnitGetParameter(stale, 0, kAudioUnitScope_Global, 0, &value) != noErr);
		CHECK(MusicDeviceMIDIEvent(stale, 0x90, 1, 1, 0) != noErr);
		CHECK(AudioComponentInstanceDispose(stale) != noErr);
		CHECK(AudioComponentInstanceGetComponent(stale) == NULL);
		CHECK(!AudioComponentInstanceCanDo(stale, kAudioUnitRenderSelect));
	}
	CHECK_EQ(AudioComponentInstanceNew(gain, NULL), kAudio_ParamError);
}

static void failures(void)
{
	AudioUnit unit = (AudioUnit) 1;
	CHECK_EQ(AudioComponentInstanceNew(find('aufx', 'opnf'), &unit), kFixtureErr_Open);
	CHECK(unit == NULL);
	unit = (AudioUnit) 1;
	CHECK(AudioComponentInstanceNew(find('aufx', 'null'), &unit) != noErr);
	CHECK(unit == NULL);
	unit = (AudioUnit) 1;
	CHECK(AudioComponentInstanceNew(find('aufx', 'miss'), &unit) != noErr);
	CHECK(unit == NULL);
	CHECK(AudioComponentInstanceNew((AudioComponent) 0x8fffffff, &unit) != noErr);
	for (int i = 0; i < 100; i++)
		AudioComponentInstanceNew(find('aufx', 'opnf'), &unit);
	CHECK_EQ(liveInstances(), 0);

	unit = make('aufx', 'inif');
	CHECK_EQ(AudioUnitInitialize(unit), kAudioUnitErr_FailedInitialization);
	ABL<2> out(16);
	AudioTimeStamp ts = stamp(0);
	CHECK_EQ(AudioUnitRender(unit, NULL, &ts, 0, 16, out.reset()), kAudioUnitErr_Uninitialized);
	CHECK_EQ(AudioComponentInstanceDispose(unit), noErr);

	unit = make('aufx', 'rerr');
	feedOnes(unit);
	CHECK_EQ(AudioUnitInitialize(unit), noErr);
	CHECK_EQ(AudioUnitRender(unit, NULL, &ts, 0, 16, out.reset()), kAudioUnitErr_InvalidFile);
	OSStatus error = 0;
	UInt32 size = sizeof(error);
	CHECK_EQ(AudioUnitGetProperty(unit, kAudioUnitProperty_LastRenderError, kAudioUnitScope_Global, 0, &error, &size), noErr);
	AudioComponentInstanceDispose(unit);
}

static OSStatus passThrough(void*, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32, AudioBufferList*) { return noErr; }

static void dispatchErrors(void)
{
	AudioUnit unit = make('aufx', 'gain');
	Float32 value = -1;
	CHECK_EQ(AudioUnitSetParameter(unit, kFixtureGain_Gain, kAudioUnitScope_Global, 0, 0.375f, 0), noErr);
	CHECK_EQ(AudioUnitGetParameter(unit, kFixtureGain_Gain, kAudioUnitScope_Global, 0, &value), noErr);
	CHECK_NEAR(value, 0.375, 0);
	CHECK_EQ(AudioUnitGetParameter(unit, 77, kAudioUnitScope_Global, 0, &value), kAudioUnitErr_InvalidParameter);
	CHECK_EQ(AudioUnitGetParameter(unit, kFixtureGain_Gain, 99, 0, &value), kAudioUnitErr_InvalidScope);
	CHECK_EQ(AudioUnitGetParameter(unit, kFixtureGain_Gain, kAudioUnitScope_Input, 5, &value), kAudioUnitErr_InvalidElement);
	CHECK_EQ(AudioUnitGetParameter(unit, kFixtureGain_Gain, kAudioUnitScope_Global, 0, NULL), kAudio_ParamError);
	CHECK_NEAR(value, 0.375, 0);

	UInt32 size = 0, frames = 0;
	Boolean writable = false;
	CHECK_EQ(AudioUnitGetPropertyInfo(unit, 12345, kAudioUnitScope_Global, 0, &size, &writable), kAudioUnitErr_InvalidProperty);
	CHECK_EQ(AudioUnitGetPropertyInfo(unit, kAudioUnitProperty_Latency, kAudioUnitScope_Input, 0, &size, &writable), kAudioUnitErr_InvalidScope);
	CHECK_EQ(AudioUnitGetPropertyInfo(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 3, &size, &writable), kAudioUnitErr_InvalidElement);
	CHECK_EQ(AudioUnitGetPropertyInfo(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &size, &writable), noErr);
	CHECK_EQ(size, sizeof(AudioStreamBasicDescription));
	CHECK(writable);
	/* a buffer that is too small is an error or a partial copy, never an overrun */
	struct { UInt16 value, guard; } small = { 0, 0xbeef };
	size = 2;
	AudioUnitGetProperty(unit, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &small.value, &size);
	CHECK_EQ(small.guard, 0xbeef);
	frames = 3;
	CHECK_EQ(AudioUnitSetProperty(unit, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &frames, 2), kAudioUnitErr_InvalidPropertyValue);
	size = sizeof(frames);
	CHECK_EQ(AudioUnitGetProperty(unit, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &frames, &size), noErr);
	CHECK(frames >= 1156);
	CHECK_EQ(AudioUnitSetProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, NULL, 0) != noErr, 1);

	/* selectors a component lacks are reported as such */
	CHECK(AudioComponentInstanceCanDo(unit, kAudioUnitRenderSelect));
	CHECK(AudioComponentInstanceCanDo(unit, kAudioUnitProcessSelect));
	CHECK(!AudioComponentInstanceCanDo(unit, kMusicDeviceMIDIEventSelect));
	CHECK(MusicDeviceMIDIEvent(unit, 0x90, 60, 100, 0) != noErr);
	CHECK(MusicDeviceSysEx(unit, NULL, 0) != noErr);
	CHECK(AudioOutputUnitStart(unit) != noErr);

	/* AudioUnitProcess works on the caller's buffers, without any input connected */
	ABL<2> io(32);
	for (auto& d : io.data) for (float& f : d) f = 2;
	AudioTimeStamp ts = stamp(0);
	AudioUnitRenderActionFlags flags = 0;
	CHECK_EQ(AudioUnitProcess(unit, &flags, &ts, 32, io.reset()), kAudioUnitErr_Uninitialized);
	CHECK_EQ(AudioUnitInitialize(unit), noErr);
	CHECK_EQ(AudioUnitProcess(unit, &flags, &ts, 32, io.reset()), noErr);
	CHECK_NEAR(io.data[0][0], 0.75, 1e-6);
	CHECK_NEAR(io.data[1][31], 0.75, 1e-6);
	CHECK_EQ(AudioUnitProcess(unit, &flags, NULL, 32, io.reset()), kAudio_ParamError);
	AudioBufferList* list = io.reset();
	const AudioBufferList* input = list;
	CHECK(AudioUnitProcessMultiple(unit, &flags, &ts, 32, 1, &input, 1, &list) != noErr);
	CHECK_EQ(AudioUnitSetProperty(unit, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &frames, sizeof(frames)), kAudioUnitErr_Initialized);

	/* render without a source, with too many frames, on a bus that is not there */
	ts.mSampleTime = 32; /* a time stamp that was rendered already is served from the cache */
	CHECK_EQ(AudioUnitRender(unit, &flags, &ts, 0, 32, io.reset()), kAudioUnitErr_NoConnection);
	AURenderCallbackStruct cb = { passThrough, NULL };
	AudioUnitSetProperty(unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof(cb));
	CHECK_EQ(AudioUnitRender(unit, &flags, &ts, 0, frames + 1, io.reset()), kAudioUnitErr_TooManyFramesToProcess);
	CHECK_EQ(AudioUnitRender(unit, &flags, &ts, 1, 32, io.reset()), kAudioUnitErr_InvalidElement);
	CHECK_EQ(AudioComponentInstanceDispose(unit), noErr);
}

struct Listener { int calls; AudioUnitPropertyID id; };
static void propertyChanged(void* user, AudioUnit, AudioUnitPropertyID id, AudioUnitScope, AudioUnitElement)
{
	Listener* l = (Listener*) user;
	l->calls++;
	l->id = id;
}

struct Notify { int pre, post; };
static OSStatus renderNotify(void* user, AudioUnitRenderActionFlags* flags, const AudioTimeStamp*, UInt32, UInt32, AudioBufferList*)
{
	Notify* n = (Notify*) user;
	n->pre += (*flags & kAudioUnitRenderAction_PreRender) != 0;
	n->post += (*flags & kAudioUnitRenderAction_PostRender) != 0;
	return noErr;
}

static void listeners(void)
{
	AudioUnit unit = make('aufx', 'gain');
	Listener a = {}, b = {};
	CHECK_EQ(AudioUnitAddPropertyListener(unit, kAudioUnitProperty_Latency, propertyChanged, &a), noErr);
	CHECK_EQ(AudioUnitAddPropertyListener(unit, kAudioUnitProperty_Latency, propertyChanged, &b), noErr);
	AudioUnitSetParameter(unit, kFixtureGain_Latency, kAudioUnitScope_Global, 0, 100, 0);
	CHECK_EQ(a.calls, 1);
	CHECK_EQ(b.calls, 1);
	CHECK_EQ(a.id, kAudioUnitProperty_Latency);
	CHECK_EQ(AudioUnitRemovePropertyListenerWithUserData(unit, kAudioUnitProperty_Latency, propertyChanged, &a), noErr);
	AudioUnitSetParameter(unit, kFixtureGain_Latency, kAudioUnitScope_Global, 0, 200, 0);
	CHECK_EQ(a.calls, 1);
	CHECK_EQ(b.calls, 2);
	Float64 latency = 0;
	UInt32 size = sizeof(latency);
	CHECK_EQ(AudioUnitGetProperty(unit, kAudioUnitProperty_Latency, kAudioUnitScope_Global, 0, &latency, &size), noErr);
	CHECK_NEAR(latency * 44100, 200, 1e-6);

	Notify n = {};
	CHECK_EQ(AudioUnitAddRenderNotify(unit, renderNotify, &n), noErr);
	feedOnes(unit);
	AudioUnitInitialize(unit);
	ABL<2> out(16);
	AudioTimeStamp ts = stamp(0);
	AudioUnitRender(unit, NULL, &ts, 0, 16, out.reset());
	CHECK_EQ(n.pre, 1);
	CHECK_EQ(n.post, 1);
	CHECK_EQ(AudioUnitRemoveRenderNotify(unit, renderNotify, &n), noErr);
	ts = stamp(16);
	AudioUnitRender(unit, NULL, &ts, 0, 16, out.reset());
	CHECK_EQ(n.pre, 1);
	AudioComponentInstanceDispose(unit);
}

/* A gain ramp from 0 to 1 over 480 samples starting at 100, then a jump to 3 at 1000,
 * rendered in pieces: the result does not depend on the size of the pieces. */
static void ramps(void)
{
	std::vector<Float32> reference(2048);
	for (int i = 0; i < 2048; i++)
		reference[i] = i < 100 ? 0 : i < 580 ? (i - 100) / 480.0f : i < 1000 ? 1 : 3;

	for (UInt32 slice : { 2048u, 512u, 256u, 128u, 100u, 64u, 37u })
	{
		AudioUnit unit = make('aufx', 'gain');
		feedOnes(unit);
		UInt32 max = 2048;
		AudioUnitSetProperty(unit, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &max, sizeof(max));
		AudioUnitSetParameter(unit, kFixtureGain_Gain, kAudioUnitScope_Global, 0, 0, 0);
		CHECK_EQ(AudioUnitInitialize(unit), noErr);
		double worst = 0;
		int worstAt = 0;
		for (UInt32 at = 0; at < 2048; at += slice)
		{
			const UInt32 frames = 2048 - at < slice ? 2048 - at : slice;
			AudioUnitParameterEvent events[2];
			UInt32 count = 0;
			if (1000 >= at && 1000 < at + frames) /* later one first: order is by offset */
			{
				events[count] = { kAudioUnitScope_Global, 0, kFixtureGain_Gain, kParameterEvent_Immediate, {} };
				events[count].eventValues.immediate.bufferOffset = 1000 - at;
				events[count++].eventValues.immediate.value = 3;
			}
			if (100 < at + frames && 580 > at) /* a running ramp starts at a negative offset */
			{
				events[count] = { kAudioUnitScope_Global, 0, kFixtureGain_Gain, kParameterEvent_Ramped, {} };
				events[count].eventValues.ramp.startBufferOffset = 100 - SInt32(at);
				events[count].eventValues.ramp.durationInFrames = 480;
				events[count].eventValues.ramp.startValue = 0;
				events[count++].eventValues.ramp.endValue = 1;
			}
			if (count)
				CHECK_EQ(AudioUnitScheduleParameters(unit, events, count), noErr);
			ABL<2> out(frames);
			AudioTimeStamp ts = stamp(at);
			CHECK_EQ(AudioUnitRender(unit, NULL, &ts, 0, frames, out.reset()), noErr);
			for (UInt32 i = 0; i < frames; i++)
			{
				const double error = fabs(out.data[1][i] - reference[at + i]);
				if (error > worst)
				{
					worst = error;
					worstAt = at + i;
				}
			}
		}
		CHECK(worst < 1e-4, "slice %u: off by %g at %d", slice, worst, worstAt);
		Float32 value = 0;
		AudioUnitGetParameter(unit, kFixtureGain_Gain, kAudioUnitScope_Global, 0, &value);
		CHECK_NEAR(value, 3, 0);
		AudioComponentInstanceDispose(unit);
	}
}

static void state(void)
{
	AudioUnit unit = make('aufx', 'gain');
	AudioUnitSetParameter(unit, kFixtureGain_Gain, kAudioUnitScope_Global, 0, 2.25f, 0);
	AudioUnitSetParameter(unit, kFixtureGain_Latency, kAudioUnitScope_Global, 0, 33, 0);
	AUPreset preset = { -1, CFSTR("M\u00fcsic") };
	CHECK_EQ(AudioUnitSetProperty(unit, kAudioUnitProperty_PresentPreset, kAudioUnitScope_Global, 0, &preset, sizeof(preset)), noErr);
	CFPropertyListRef plist = NULL;
	UInt32 size = sizeof(plist);
	CHECK_EQ(AudioUnitGetProperty(unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &plist, &size), noErr);
	AudioComponentInstanceDispose(unit);

	/* survives a trip through a file, as in a saved document */
	CFDataRef data = CFPropertyListCreateData(NULL, plist, kCFPropertyListXMLFormat_v1_0, 0, NULL);
	CHECK(data != NULL);
	CFRelease(plist);
	CFPropertyListRef loaded = CFPropertyListCreateWithData(NULL, data, 0, NULL, NULL);
	CFRelease(data);

	unit = make('aufx', 'gain');
	CHECK_EQ(AudioUnitSetProperty(unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &loaded, sizeof(loaded)), noErr);
	Float32 gain = 0, latency = 0;
	AudioUnitGetParameter(unit, kFixtureGain_Gain, kAudioUnitScope_Global, 0, &gain);
	AudioUnitGetParameter(unit, kFixtureGain_Latency, kAudioUnitScope_Global, 0, &latency);
	CHECK_NEAR(gain, 2.25, 0);
	CHECK_NEAR(latency, 33, 0);
	AUPreset restored = {};
	size = sizeof(restored);
	CHECK_EQ(AudioUnitGetProperty(unit, kAudioUnitProperty_PresentPreset, kAudioUnitScope_Global, 0, &restored, &size), noErr);
	CHECK(restored.presetName && CFEqual(restored.presetName, CFSTR("M\u00fcsic")));
	if (restored.presetName)
		CFRelease(restored.presetName);

	/* the state of another unit is refused and changes nothing */
	CFMutableDictionaryRef foreign = CFDictionaryCreateMutableCopy(NULL, 0, (CFDictionaryRef) loaded);
	SInt32 other = 'xxxx';
	CFNumberRef number = CFNumberCreate(NULL, kCFNumberSInt32Type, &other);
	CFDictionarySetValue(foreign, CFSTR(kAUPresetSubtypeKey), number);
	AudioUnitSetParameter(unit, kFixtureGain_Gain, kAudioUnitScope_Global, 0, 1.5f, 0);
	CHECK(AudioUnitSetProperty(unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &foreign, sizeof(foreign)) != noErr);
	AudioUnitGetParameter(unit, kFixtureGain_Gain, kAudioUnitScope_Global, 0, &gain);
	CHECK_NEAR(gain, 1.5, 0);
	CFRelease(number);
	CFRelease(foreign);
	CFRelease(loaded);
	AudioComponentInstanceDispose(unit);
}

static void asynchronous(void)
{
	static std::atomic<int> calls, wrong;
	dispatch_group_t group = dispatch_group_create();
	AudioComponent gain = find('aufx', 'gain'), bad = find('aufx', 'opnf');
	for (int i = 0; i < 200; i++)
	{
		const bool fails = i % 4 == 0;
		dispatch_group_enter(group);
		AudioComponentInstantiate(fails ? bad : gain, i % 2 ? kAudioComponentInstantiation_LoadInProcess : 0, ^(AudioComponentInstance unit, OSStatus status) {
			calls++;
			if (fails ? (unit != NULL || status != kFixtureErr_Open) : (unit == NULL || status != noErr))
				wrong++;
			if (unit)
				AudioComponentInstanceDispose(unit);
			dispatch_group_leave(group);
		});
	}
	dispatch_group_enter(group);
	AudioComponentInstantiate((AudioComponent) 0x8fffffff, 0, ^(AudioComponentInstance unit, OSStatus status) {
		calls++;
		if (unit || status == noErr)
			wrong++;
		dispatch_group_leave(group);
	});
	CHECK_EQ(dispatch_group_wait(group, dispatch_time(DISPATCH_TIME_NOW, 60 * NSEC_PER_SEC)), 0);
	usleep(100000);
	CHECK_EQ(calls, 201);
	CHECK_EQ(wrong, 0);
	CHECK_EQ(liveInstances(), 0);
	dispatch_release(group);
}

static void concurrency(void)
{
	/* instances come and go on some threads while another unit renders and a third
	 * thread moves its parameter */
	std::atomic<bool> stop(false);
	std::atomic<int> errors(0);
	AudioUnit unit = make('aufx', 'gain');
	feedOnes(unit);
	CHECK_EQ(AudioUnitInitialize(unit), noErr);

	std::vector<std::thread> threads;
	for (int t = 0; t < 3; t++)
		threads.emplace_back([&] {
			AudioComponentDescription desc = describe('aufx', 'gain');
			for (int i = 0; i < 300; i++)
			{
				AudioUnit other = NULL;
				if (AudioComponentInstanceNew(AudioComponentFindNext(NULL, &desc), &other) != noErr || AudioUnitInitialize(other) != noErr
					|| AudioComponentInstanceDispose(other) != noErr)
					errors++;
			}
		});
	std::thread ui([&] {
		for (int i = 0; !stop; i++)
			if (AudioUnitSetParameter(unit, kFixtureGain_Gain, kAudioUnitScope_Global, 0, i & 1 ? 2 : 1, 0) != noErr)
				errors++;
	});
	int renders = 0, torn = 0;
	ABL<2> out(64);
	std::thread render([&] {
		for (; !stop; renders++)
		{
			AudioTimeStamp ts = stamp(renders * 64);
			if (AudioUnitRender(unit, NULL, &ts, 0, 64, out.reset()) != noErr)
				errors++;
			for (float f : out.data[0])
				torn += f != 1 && f != 2;
		}
	});
	for (auto& t : threads)
		t.join();
	stop = true;
	ui.join();
	render.join();
	CHECK_EQ(errors, 0);
	CHECK_EQ(torn, 0);
	CHECK(renders > 100);
	AudioComponentInstanceDispose(unit);
	CHECK_EQ(liveInstances(), 0);
}

static AudioComponentValidationResult validate(OSType type, OSType subtype, double timeout = 0, bool force = false)
{
	CFMutableDictionaryRef params = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	if (timeout)
	{
		CFNumberRef number = CFNumberCreate(NULL, kCFNumberFloat64Type, &timeout);
		CFDictionarySetValue(params, CFSTR(kAudioComponentValidationParameter_TimeOut), number);
		CFRelease(number);
	}
	if (force)
		CFDictionarySetValue(params, CFSTR(kAudioComponentValidationParameter_ForceValidation), kCFBooleanTrue);
	AudioComponentValidationResult result = 99;
	CHECK_EQ(AudioComponentValidate(find(type, subtype), params, &result), noErr);
	CFRelease(params);
	return result;
}

static void validation(void)
{
	CHECK_EQ(validate('aufx', 'gain'), kAudioComponentValidationResult_Passed);
	CHECK_EQ(validate('aumu', 'puls'), kAudioComponentValidationResult_Passed);
	CHECK_EQ(validate('aufx', 'nan '), kAudioComponentValidationResult_Failed);
	CHECK_EQ(validate('aufx', 'rerr'), kAudioComponentValidationResult_Failed);
	CHECK_EQ(validate('aufx', 'crsh'), kAudioComponentValidationResult_Failed); /* and this process survives */
	CHECK_EQ(validate('aufx', 'hang', 3), kAudioComponentValidationResult_TimedOut);
	CHECK_EQ(validate('aufx', 'inif'), kAudioComponentValidationResult_Failed);
	CHECK_EQ(validate('aufx', 'auth'), kAudioComponentValidationResult_UnauthorizedError_Init);
	CHECK_EQ(validate('aufx', 'opnf'), kAudioComponentValidationResult_Failed);
	CHECK_EQ(validate('aufx', 'null'), kAudioComponentValidationResult_Failed);
	CHECK_EQ(validate('aufx', 'miss'), kAudioComponentValidationResult_Failed);

	/* remembered, until the bundle changes or the caller insists */
	CFAbsoluteTime start = CFAbsoluteTimeGetCurrent();
	for (int i = 0; i < 20; i++)
		CHECK_EQ(validate('aufx', 'nan '), kAudioComponentValidationResult_Failed);
	const double cached = CFAbsoluteTimeGetCurrent() - start;
	start = CFAbsoluteTimeGetCurrent();
	CHECK_EQ(validate('aufx', 'nan ', 0, true), kAudioComponentValidationResult_Failed);
	CHECK(cached / 20 < CFAbsoluteTimeGetCurrent() - start, "%g", cached);

	AudioComponentValidationResult result = 99;
	CHECK_EQ(AudioComponentValidate(find('aufx', 'gain'), NULL, NULL), kAudio_ParamError);
	CHECK(AudioComponentValidate((AudioComponent) 0x8fffffff, NULL, &result) != noErr);
	CHECK_EQ(result, kAudioComponentValidationResult_Unknown);
}

static SInt32 integerAt(CFArrayRef array, CFIndex i)
{
	SInt32 value = -99;
	if (array && i < CFArrayGetCount(array))
		CFNumberGetValue((CFNumberRef) CFArrayGetValueAtIndex(array, i), kCFNumberSInt32Type, &value);
	return value;
}

static void configurationInfo(void)
{
	CFDictionaryRef info = NULL;
	CHECK_EQ(AudioComponentCopyConfigurationInfo(find('aufx', 'gain'), &info), noErr);
	CHECK(info != NULL);
	if (info)
	{
		CHECK(CFDictionaryGetValue(info, CFSTR(kAudioUnitConfigurationInfo_HasCustomView)) == kCFBooleanTrue);
		CFArrayRef inputs = (CFArrayRef) CFDictionaryGetValue(info, CFSTR(kAudioUnitConfigurationInfo_InitialInputs));
		CFArrayRef outputs = (CFArrayRef) CFDictionaryGetValue(info, CFSTR(kAudioUnitConfigurationInfo_InitialOutputs));
		CHECK_EQ(integerAt(inputs, 0), 2);
		CHECK_EQ(integerAt(inputs, 1), -99);
		CHECK_EQ(integerAt(outputs, 0), 2);
		CFRelease(info);
	}
	info = NULL;
	CHECK_EQ(AudioComponentCopyConfigurationInfo(find('aumu', 'puls'), &info), noErr);
	if (info)
	{
		CHECK(CFDictionaryGetValue(info, CFSTR(kAudioUnitConfigurationInfo_HasCustomView)) == kCFBooleanFalse);
		CFArrayRef outputs = (CFArrayRef) CFDictionaryGetValue(info, CFSTR(kAudioUnitConfigurationInfo_InitialOutputs));
		CHECK_EQ(integerAt(outputs, 1), 2);
		CFRelease(info);
	}
	info = (CFDictionaryRef) 1;
	CHECK_EQ(AudioComponentCopyConfigurationInfo(find('aufx', 'opnf'), &info), kFixtureErr_Open);
	CHECK(info == NULL);
	CHECK_EQ(liveInstances(), 0);
}

static void music(void)
{
	AudioUnit unit = make('aumu', 'puls');
	CHECK_EQ(AudioUnitInitialize(unit), noErr);

	/* start, middle and end of a block, and equal offsets in order */
	CHECK_EQ(MusicDeviceMIDIEvent(unit, 0x90, 60, 64, 0), noErr);
	CHECK_EQ(MusicDeviceMIDIEvent(unit, 0x80, 60, 0, 256), noErr);
	CHECK_EQ(MusicDeviceMIDIEvent(unit, 0x91, 62, 32, 256), noErr);
	CHECK_EQ(MusicDeviceMIDIEvent(unit, 0x91, 62, 0, 511), noErr); /* velocity 0 is note off */
	CHECK_EQ(MusicDeviceMIDIEvent(unit, 0x90, 64, 16, 511), noErr);
	CHECK_EQ(MusicDeviceMIDIEvent(unit, 0xe0, 1, 64, 7), noErr);
	CHECK_EQ(MusicDeviceMIDIEvent(unit, 0xc2, 5, 0, 0), noErr);
	CHECK_EQ(MusicDeviceMIDIEvent(unit, 0xb0, 64, 127, 9), noErr);
	const UInt8 sysex[] = { 0xf0, 0x7e, 0x7f, 9, 1, 0xf7 };
	CHECK_EQ(MusicDeviceSysEx(unit, sysex, sizeof(sysex)), noErr);
	CHECK(MusicDeviceSysEx(unit, sysex, sizeof(sysex) - 1) != noErr);
	std::vector<UInt8> large(100000, 1);
	large.front() = 0xf0;
	large.back() = 0xf7;
	CHECK_EQ(MusicDeviceSysEx(unit, large.data(), UInt32(large.size())), noErr);

	static FixtureEventLog log;
	UInt32 size = sizeof(log);
	CHECK_EQ(AudioUnitGetProperty(unit, kFixtureProperty_EventLog, kAudioUnitScope_Global, 0, &log, &size), noErr);
	const FixtureEvent want[] = {
		{ kFixtureEvent_NoteOn, 60, 64, 0, 0 }, { kFixtureEvent_NoteOff, 60, 0, 256, 0 }, { kFixtureEvent_NoteOn, 62, 32, 256, 1 },
		{ kFixtureEvent_NoteOff, 62, 0, 511, 1 }, { kFixtureEvent_NoteOn, 64, 16, 511, 0 }, { kFixtureEvent_PitchBend, 1, 64, 7, 0 },
		{ kFixtureEvent_Program, 5, 0, 0, 2 }, { kFixtureEvent_Control, 64, 127, 9, 0 }, { kFixtureEvent_SysEx, 6, 0xf0 + 0x7e + 0x7f + 9 + 1 + 0xf7, 0, 0 },
		{ kFixtureEvent_SysEx, 100000, 0xf0 + 0xf7 + 99998, 0, 0 },
	};
	CHECK_EQ(log.count, sizeof(want) / sizeof(*want));
	for (size_t i = 0; i < sizeof(want) / sizeof(*want); i++)
		CHECK(memcmp(&log.events[i], &want[i], sizeof(FixtureEvent)) == 0, "event %zu: %u %u %u @%u #%u", i, log.events[i].kind, log.events[i].a,
			log.events[i].b, log.events[i].offset, log.events[i].note);

	ABL<2> out(512);
	AudioTimeStamp ts = stamp(0);
	CHECK_EQ(AudioUnitRender(unit, NULL, &ts, 0, 512, out.reset()), noErr);
	CHECK_NEAR(out.data[0][0], 0.5 + 1 / 1024.0, 1e-6);
	CHECK_NEAR(out.data[0][1], 1 / 1024.0, 1e-6);
	CHECK_NEAR(out.data[0][256], 0.25 + 1 / 1024.0, 1e-6);
	CHECK_NEAR(out.data[1][511], 0.125 + 1 / 1024.0, 1e-6);

	/* notes by identifier; overlapping ones of the same pitch are distinct */
	NoteInstanceID a = 0, b = 0;
	MusicDeviceNoteParams params = {};
	params.argCount = 2;
	params.mPitch = 60.5f;
	params.mVelocity = 64;
	CHECK_EQ(MusicDeviceStartNote(unit, kMusicNoteEvent_UseGroupInstrument, 0, &a, 10, &params), noErr);
	CHECK_EQ(MusicDeviceStartNote(unit, kMusicNoteEvent_UseGroupInstrument, 0, &b, 20, &params), noErr);
	CHECK(a != b);
	CHECK_EQ(MusicDeviceStopNote(unit, 0, a, 30), noErr);
	CHECK(MusicDeviceStopNote(unit, 0, 9999, 30) != noErr);
	CHECK(MusicDeviceStartNote(unit, kMusicNoteEvent_UseGroupInstrument, 0, NULL, 0, &params) != noErr);
	CHECK(MusicDeviceStartNote(unit, kMusicNoteEvent_UseGroupInstrument, 0, &a, 0, NULL) != noErr);

	/* all sound off leaves nothing hanging */
	CHECK_EQ(MusicDeviceMIDIEvent(unit, 0xb0, 120, 0, 0), noErr);
	ts = stamp(512);
	CHECK_EQ(AudioUnitRender(unit, NULL, &ts, 0, 512, out.reset()), noErr);
	double sum = 0;
	for (float f : out.data[0])
		sum += fabs(f);
	CHECK_NEAR(sum, 0, 0);
	AudioComponentInstanceDispose(unit);
}

static AudioComponentPlugInInterface* rejectingFactory(const AudioComponentDescription*) { return NULL; }

static void registration(void)
{
	AudioComponentDescription desc = describe('augn', 'inpr');
	CHECK(AudioComponentRegister(&desc, NULL, 1, rejectingFactory) == NULL);
	CHECK(AudioComponentRegister(&desc, CFSTR("x"), 1, NULL) == NULL);
	desc.componentFlags = kAudioComponentFlag_Unsearchable;
	AudioComponent c = AudioComponentRegister(&desc, CFSTR("In process \u266b"), 7, rejectingFactory);
	CHECK(c != NULL);
	CHECK(nameIs(c, "In process \xe2\x99\xab"));
	CHECK(find('augn', 'inpr') == c);
	/* unsearchable: only an exact request finds it */
	CHECK(find('augn', 0) == NULL);
	AudioUnit unit;
	CHECK(AudioComponentInstanceNew(c, &unit) != noErr);
	AudioComponentValidationResult result;
	CHECK_EQ(AudioComponentValidate(c, NULL, &result), noErr);
	CHECK_EQ(result, kAudioComponentValidationResult_Failed);
}

int main(void)
{
	installComponent("Fixtures", kUnits, sizeof(kUnits) / sizeof(*kUnits));
	CASE(discovery);
	CASE(rescan);
	CASE(lifecycle);
	CASE(failures);
	CASE(dispatchErrors);
	CASE(listeners);
	CASE(ramps);
	CASE(state);
	CASE(music);
	CASE(asynchronous);
	CASE(concurrency);
	CASE(configurationInfo);
	CASE(registration);
	CASE(validation);
	removeTree(privateHome());
	return CHECK_DONE();
}
