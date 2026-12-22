/* LINK: AudioToolbox CoreAudio CoreFoundation cxx */
/* AUHAL, DefaultOutput and SystemOutput against the PulseAudio loop described in hal.c.
 * Contracts: AudioUnitProperties.h, AudioOutputUnit.h and Technical Note TN2091. */
#include "auhelpers.h"
#include <CoreAudio/CoreAudio.h>
#include <atomic>
#include <unistd.h>

static AudioDeviceID device(const char* uid)
{
	CFStringRef s = CFStringCreateWithCString(NULL, uid, kCFStringEncodingUTF8);
	AudioObjectPropertyAddress a = { kAudioHardwarePropertyTranslateUIDToDevice, kAudioObjectPropertyScopeGlobal, 0 };
	AudioDeviceID id = 0;
	UInt32 size = sizeof(id);
	CHECK_EQ(AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, sizeof(s), &s, &size, &id), noErr);
	CFRelease(s);
	return id;
}

static bool waitFor(std::atomic<int>& value, int atLeast)
{
	for (int i = 0; i < 500 && value < atLeast; i++)
		usleep(10000);
	return value >= atLeast;
}

static AudioUnit outputUnit(OSType subtype = kAudioUnitSubType_HALOutput) { return makeApple(kAudioUnitType_Output, subtype); }

/* Records from a device through its own unit */
struct Recorder
{
	AudioUnit unit;
	std::vector<Float32> left, right;
	Buffers scratch { 2, 8192 };
	std::atomic<int> frames { 0 };
	OSStatus error = noErr, outside = noErr;
	Float64 expected = 0;
	int gaps = 0;
	bool ioDataWasNull = true;

	explicit Recorder(AudioDeviceID id, UInt32 capacity = 96000)
	{
		left.resize(capacity);
		right.resize(capacity);
		unit = outputUnit();
		CHECK_EQ(setProperty<UInt32>(unit, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Input, 1, 1), noErr);
		CHECK_EQ(setProperty<UInt32>(unit, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Output, 0, 0), noErr);
		CHECK_EQ(setProperty(unit, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, id), noErr);
		AURenderCallbackStruct cb = { proc, this };
		CHECK_EQ(setProperty(unit, kAudioOutputUnitProperty_SetInputCallback, kAudioUnitScope_Global, 0, cb), noErr);
		CHECK_EQ(AudioUnitInitialize(unit), noErr);
	}
	~Recorder() { CHECK_EQ(AudioComponentInstanceDispose(unit), noErr); }
	static OSStatus proc(void* user, AudioUnitRenderActionFlags* flags, const AudioTimeStamp* ts, UInt32 bus, UInt32 count, AudioBufferList* data)
	{
		Recorder* r = (Recorder*) user;
		r->ioDataWasNull &= data == NULL;
		if (r->frames && ts->mSampleTime != r->expected)
			r->gaps++;
		r->expected = ts->mSampleTime + count;
		OSStatus status = AudioUnitRender(r->unit, flags, ts, bus, count, r->scratch.list(0, count));
		if (status)
			r->error = status;
		const UInt32 n = std::min<UInt32>(count, r->left.size() - r->frames);
		std::copy_n(r->scratch[0].begin(), n, r->left.begin() + r->frames);
		std::copy_n(r->scratch[1].begin(), n, r->right.begin() + r->frames);
		r->frames += n;
		return noErr;
	}
	void start() { CHECK_EQ(AudioOutputUnitStart(unit), noErr); }
	void stop() { CHECK_EQ(AudioOutputUnitStop(unit), noErr); }
};

struct Tone
{
	double rate = 48000, f[2] = { 1000, 3000 };
	std::atomic<int> calls { 0 };
	Float64 first = -1;
	OSStatus result = noErr;
	AudioUnit stopThis = NULL;
	UInt32 largest = 0;
	bool int16 = false;
	AURenderCallbackStruct callback() { return { proc, this }; }
	static OSStatus proc(void* user, AudioUnitRenderActionFlags*, const AudioTimeStamp* ts, UInt32, UInt32 frames, AudioBufferList* list)
	{
		Tone* t = (Tone*) user;
		if (t->first < 0)
			t->first = ts->mSampleTime;
		t->largest = std::max(t->largest, frames);
		UInt32 channel = 0;
		for (UInt32 b = 0; b < list->mNumberBuffers; b++)
			for (UInt32 c = 0; c < list->mBuffers[b].mNumberChannels; c++, channel++)
				for (UInt32 i = 0; i < frames; i++)
				{
					const double v = 0.5 * sin(2 * M_PI * t->f[channel % 2] * (ts->mSampleTime + i) / t->rate);
					const UInt32 at = i * list->mBuffers[b].mNumberChannels + c;
					if (t->int16)
						((SInt16*) list->mBuffers[b].mData)[at] = SInt16(lrint(v * 32767));
					else
						((Float32*) list->mBuffers[b].mData)[at] = v;
				}
		t->calls++;
		if (t->stopThis && t->calls == 5)
			AudioOutputUnitStop(t->stopThis);
		return t->result;
	}
};

static void feed(AudioUnit unit, Tone& tone)
{
	CHECK_EQ(setProperty(unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, tone.callback()), noErr);
}

static void properties(void)
{
	const AudioDeviceID out = device("PulseAudio:Sink:loop"), in = device("PulseAudio:Source:loopin"), both = device("PulseAudio:Duplex");
	AudioUnit u = outputUnit();
	UInt32 size;
	Boolean writable;

	CHECK_EQ(property<UInt32>(u, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Output, 0), 1);
	CHECK_EQ(property<UInt32>(u, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Input, 1), 0);
	CHECK_EQ(property<AudioDeviceID>(u, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global), out);
	CHECK_EQ(property<UInt32>(u, kAudioOutputUnitProperty_HasIO, kAudioUnitScope_Output, 0), 1);
	CHECK_EQ(property<UInt32>(u, kAudioOutputUnitProperty_HasIO, kAudioUnitScope_Input, 1), 0);
	CHECK_EQ(property<UInt32>(u, kAudioOutputUnitProperty_IsRunning, kAudioUnitScope_Global), 0);
	CHECK_EQ(AudioUnitGetPropertyInfo(u, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, &size, &writable), noErr);
	CHECK_EQ(size, 4);
	CHECK(writable);
	CHECK_EQ(AudioUnitGetPropertyInfo(u, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Output, 2, &size, &writable), kAudioUnitErr_InvalidElement);

	/* one device for both directions; the formats follow it */
	CHECK_EQ(setProperty(u, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, both), noErr);
	CHECK_EQ(property<UInt32>(u, kAudioOutputUnitProperty_HasIO, kAudioUnitScope_Input, 1), 1);
	CHECK_EQ(property<UInt32>(u, kAudioOutputUnitProperty_HasIO, kAudioUnitScope_Output, 0), 1);
	const AudioStreamBasicDescription hw = property<AudioStreamBasicDescription>(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 1);
	CHECK_EQ(hw.mSampleRate, 48000);
	CHECK_EQ(hw.mChannelsPerFrame, 2);
	CHECK_EQ(property<AudioStreamBasicDescription>(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0).mSampleRate, 48000);
	CHECK(setProperty(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, floatFormat(44100, 2)) != noErr);

	/* the client's side takes what can be converted */
	CHECK_EQ(property<AudioStreamBasicDescription>(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0).mSampleRate, 48000);
	CHECK_EQ(setProperty(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, floatFormat(22050, 1)), noErr);
	AudioStreamBasicDescription bad = floatFormat(48000, 2);
	bad.mBitsPerChannel = 13;
	CHECK_EQ(setProperty(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, bad), kAudioUnitErr_FormatNotSupported);
	CHECK_EQ(property<AudioStreamBasicDescription>(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0).mSampleRate, 22050);

	CHECK_EQ(setProperty<AudioDeviceID>(u, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, 0x7ffffff0), kAudioUnitErr_InvalidPropertyValue);
	CHECK_EQ(property<AudioDeviceID>(u, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global), both);

	/* what the device lacks cannot be used */
	CHECK_EQ(AudioOutputUnitStart(u), kAudioUnitErr_Uninitialized);
	CHECK_EQ(setProperty(u, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, in), noErr);
	CHECK(AudioUnitInitialize(u) != noErr);
	CHECK_EQ(setProperty(u, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, out), noErr);
	CHECK_EQ(setProperty<UInt32>(u, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Output, 0, 0), noErr);
	CHECK(AudioUnitInitialize(u) != noErr);
	CHECK_EQ(setProperty<UInt32>(u, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Output, 0, 1), noErr);
	CHECK_EQ(AudioUnitInitialize(u), noErr);
	CHECK(setProperty<UInt32>(u, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Input, 1, 1) != noErr);
	/* nothing was recorded */
	Buffers b(2, 64);
	CHECK(renderAll(u, b, 64, 0, 1) != noErr);

	Float32 volume = parameter(u, kHALOutputParam_Volume);
	CHECK_NEAR(volume, 1, 0);
	CHECK_EQ(AudioComponentInstanceDispose(u), noErr);
}

static void loop(void)
{
	/* two tones, exchanged by the channel map, at half the volume */
	AudioUnit u = outputUnit();
	Tone t;
	CHECK_EQ(setProperty(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, floatFormat(48000, 2)), noErr);
	feed(u, t);
	const SInt32 map[2] = { 1, 0 };
	CHECK_EQ(AudioUnitSetProperty(u, kAudioOutputUnitProperty_ChannelMap, kAudioUnitScope_Output, 0, map, sizeof(map)), noErr);
	CHECK_EQ(setParameter(u, kHALOutputParam_Volume, 0.5), noErr);
	CHECK_EQ(AudioUnitInitialize(u), noErr);
	Recorder r(device("PulseAudio:Source:loopin"));
	r.start();
	CHECK_EQ(AudioOutputUnitStart(u), noErr);
	CHECK_EQ(property<UInt32>(u, kAudioOutputUnitProperty_IsRunning, kAudioUnitScope_Global), 1);
	CHECK(waitFor(r.frames, 72000));
	CHECK_EQ(AudioOutputUnitStop(u), noErr);
	CHECK_EQ(property<UInt32>(u, kAudioOutputUnitProperty_IsRunning, kAudioUnitScope_Global), 0);
	const int calls = t.calls;
	usleep(50000);
	CHECK_EQ(t.calls, calls);
	r.stop();
	CHECK_EQ(r.error, noErr);
	CHECK(r.ioDataWasNull);
	CHECK_EQ(t.first, 0);
	CHECK_NEAR(tone(r.left, 3000, 48000, 48000, 72000), 0.25, 0.01);
	CHECK_NEAR(tone(r.right, 1000, 48000, 48000, 72000), 0.25, 0.01);
	CHECK(tone(r.left, 1000, 48000, 48000, 72000) < 0.01);
	CHECK_EQ(AudioComponentInstanceDispose(u), noErr);
}

static void conversion(void)
{
	/* 16-bit interleaved mono at another rate, asked for in small slices */
	AudioUnit u = outputUnit(kAudioUnitSubType_DefaultOutput);
	Tone t;
	t.rate = 44100;
	t.int16 = true;
	AudioStreamBasicDescription f = {};
	f.mSampleRate = 44100;
	f.mFormatID = kAudioFormatLinearPCM;
	f.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
	f.mBitsPerChannel = 16;
	f.mChannelsPerFrame = f.mFramesPerPacket = 1;
	f.mBytesPerFrame = f.mBytesPerPacket = 2;
	CHECK_EQ(setProperty(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, f), noErr);
	CHECK_EQ(setProperty<UInt32>(u, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, 100), noErr);
	feed(u, t);
	CHECK_EQ(AudioUnitInitialize(u), noErr);
	Recorder r(device("PulseAudio:Source:loopin"));
	r.start();
	CHECK_EQ(AudioOutputUnitStart(u), noErr);
	CHECK(waitFor(r.frames, 72000));
	CHECK_EQ(AudioComponentInstanceDispose(u), noErr);
	r.stop();
	CHECK(t.largest <= 100);
	CHECK_EQ(t.first, 0);
	/* a single channel is heard on both sides */
	CHECK_NEAR(tone(r.left, 1000, 48000, 48000, 72000), 0.5, 0.02);
	CHECK_NEAR(tone(r.right, 1000, 48000, 48000, 72000), 0.5, 0.02);
}

static void duplex(void)
{
	/* one unit plays and records, its input callback comes first in every cycle */
	struct Duplex
	{
		AudioUnit unit;
		std::atomic<int> inputs { 0 }, outputs { 0 }, frames { 0 };
		int outOfOrder = 0;
		OSStatus error = noErr;
		std::vector<Float32> heard;
		Buffers scratch { 1, 8192 };
	} d;
	d.heard.resize(72000);
	d.unit = outputUnit();
	const AudioDeviceID both = device("PulseAudio:Duplex");
	CHECK_EQ(setProperty<UInt32>(d.unit, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Input, 1, 1), noErr);
	CHECK_EQ(setProperty(d.unit, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, both), noErr);
	CHECK_EQ(setProperty(d.unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, floatFormat(48000, 2, true)), noErr);
	CHECK_EQ(setProperty(d.unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 1, floatFormat(48000, 1)), noErr);
	/* only the device's right channel is recorded */
	const SInt32 map[1] = { 1 };
	CHECK_EQ(AudioUnitSetProperty(d.unit, kAudioOutputUnitProperty_ChannelMap, kAudioUnitScope_Input, 1, map, sizeof(map)), noErr);
	AURenderCallbackStruct in = { [](void* user, AudioUnitRenderActionFlags* flags, const AudioTimeStamp* ts, UInt32 bus, UInt32 count, AudioBufferList*) -> OSStatus {
		Duplex* d = (Duplex*) user;
		d->outOfOrder += d->inputs != d->outputs;
		d->inputs++;
		/* fetched in two parts */
		AudioTimeStamp second = *ts;
		second.mSampleTime += count / 2;
		OSStatus status = AudioUnitRender(d->unit, flags, ts, bus, count / 2, d->scratch.list(0, count / 2));
		if (!status)
			status = AudioUnitRender(d->unit, flags, &second, bus, count - count / 2, d->scratch.list(count / 2, count - count / 2));
		if (status)
			d->error = status;
		const int n = std::min<int>(count, d->heard.size() - d->frames);
		std::copy_n(d->scratch[0].begin(), n, d->heard.begin() + d->frames);
		d->frames += n;
		return noErr;
	}, &d };
	AURenderCallbackStruct out = { [](void* user, AudioUnitRenderActionFlags*, const AudioTimeStamp* ts, UInt32, UInt32 count, AudioBufferList* list) -> OSStatus {
		Duplex* d = (Duplex*) user;
		d->outputs++;
		Float32* to = (Float32*) list->mBuffers[0].mData;
		for (UInt32 i = 0; i < count; i++)
		{
			to[2 * i] = 0;
			to[2 * i + 1] = 0.5 * sin(2 * M_PI * 2000 * (ts->mSampleTime + i) / 48000);
		}
		return noErr;
	}, &d };
	CHECK_EQ(setProperty(d.unit, kAudioOutputUnitProperty_SetInputCallback, kAudioUnitScope_Global, 0, in), noErr);
	CHECK_EQ(setProperty(d.unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, out), noErr);
	CHECK_EQ(AudioUnitInitialize(d.unit), noErr);
	CHECK_EQ(AudioOutputUnitStart(d.unit), noErr);
	CHECK(waitFor(d.frames, 72000));
	CHECK_EQ(AudioOutputUnitStop(d.unit), noErr);
	CHECK_EQ(d.error, noErr);
	CHECK_EQ(d.outOfOrder, 0);
	CHECK_EQ(d.inputs, d.outputs);
	CHECK_NEAR(tone(d.heard, 2000, 48000, 48000, 72000), 0.5, 0.01);
	CHECK_EQ(AudioComponentInstanceDispose(d.unit), noErr);

	/* recording does not change the rate */
	AudioUnit u = outputUnit();
	setProperty<UInt32>(u, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Input, 1, 1);
	setProperty(u, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, both);
	CHECK_EQ(setProperty(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 1, floatFormat(44100, 2)), noErr);
	CHECK_EQ(AudioUnitInitialize(u), kAudioUnitErr_FormatNotSupported);
	AudioComponentInstanceDispose(u);
}

struct Events { std::atomic<int> pre { 0 }, post { 0 }, errors { 0 }, running { 0 }; bool sawTone = false; };

static void errorsAndNotifications(void)
{
	Events e;
	AudioUnit u = outputUnit(kAudioUnitSubType_DefaultOutput);
	Tone t;
	setProperty(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, floatFormat(48000, 2));
	feed(u, t);
	AURenderCallback notify = [](void* user, AudioUnitRenderActionFlags* flags, const AudioTimeStamp*, UInt32, UInt32, AudioBufferList* data) -> OSStatus {
		Events* e = (Events*) user;
		if (*flags & kAudioUnitRenderAction_PreRender)
			e->pre++;
		if (*flags & kAudioUnitRenderAction_PostRender)
		{
			e->post++;
			e->sawTone |= data && ((Float32*) data->mBuffers[0].mData)[5] != 0;
		}
		if (*flags & kAudioUnitRenderAction_PostRenderError)
			e->errors++;
		return noErr;
	};
	AudioUnitPropertyListenerProc running = [](void* user, AudioUnit, AudioUnitPropertyID, AudioUnitScope, AudioUnitElement) { ((Events*) user)->running++; };
	CHECK_EQ(AudioUnitAddRenderNotify(u, notify, &e), noErr);
	CHECK_EQ(AudioUnitAddPropertyListener(u, kAudioOutputUnitProperty_IsRunning, running, &e), noErr);
	CHECK_EQ(AudioUnitInitialize(u), noErr);
	CHECK_EQ(AudioOutputUnitStart(u), noErr);
	CHECK_EQ(AudioOutputUnitStart(u), noErr);
	CHECK_EQ(e.running, 1);
	CHECK(waitFor(t.calls, 10));
	CHECK_EQ(AudioOutputUnitStop(u), noErr);
	CHECK_EQ(AudioOutputUnitStop(u), noErr);
	CHECK_EQ(e.running, 2);
	CHECK_EQ(e.pre, t.calls);
	CHECK_EQ(e.post, t.calls);
	CHECK_EQ(e.errors, 0);
	CHECK(e.sawTone);

	/* the client fails: its buffers are not played, and the error can be looked up */
	Recorder r(device("PulseAudio:Source:loopin"));
	t.result = -12345;
	r.start();
	CHECK(waitFor(r.frames, 24000));	/* whatever was still under way */
	const int from = r.frames;
	CHECK_EQ(AudioOutputUnitStart(u), noErr);
	CHECK(waitFor(r.frames, from + 24000));
	r.stop();
	CHECK_EQ(AudioOutputUnitStop(u), noErr);
	CHECK(e.errors > 0);
	CHECK_NEAR(rms(r.left, from, from + 24000), 0, 1e-6);
	CHECK_EQ(property<OSStatus>(u, kAudioUnitProperty_LastRenderError, kAudioUnitScope_Global), -12345);

	/* stopping from the render callback */
	t.result = noErr;
	t.calls = 0;
	t.stopThis = u;
	CHECK_EQ(AudioOutputUnitStart(u), noErr);
	CHECK(waitFor(t.calls, 5));
	usleep(100000);
	CHECK_EQ(t.calls, 5);
	CHECK_EQ(property<UInt32>(u, kAudioOutputUnitProperty_IsRunning, kAudioUnitScope_Global), 0);
	CHECK_EQ(AudioComponentInstanceDispose(u), noErr);

	/* nothing connected is silence, not a failure to start */
	u = outputUnit();
	CHECK_EQ(AudioUnitInitialize(u), noErr);
	CHECK_EQ(AudioOutputUnitStart(u), noErr);
	usleep(50000);
	CHECK_EQ(AudioComponentInstanceDispose(u), noErr);
}

static void defaults(void)
{
	for (OSType subtype : { OSType(kAudioUnitSubType_DefaultOutput), OSType(kAudioUnitSubType_SystemOutput) })
	{
		AudioUnit u = outputUnit(subtype);
		UInt32 size, count;
		Boolean writable = true;
		const AudioDeviceID out = device("PulseAudio:Sink:loop");
		CHECK_EQ(property<AudioDeviceID>(u, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global), out);
		CHECK_EQ(AudioUnitGetPropertyInfo(u, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, &size, &writable), noErr);
		CHECK(!writable);
		CHECK(setProperty(u, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, out) != noErr);
		CHECK(setProperty<UInt32>(u, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Input, 1, 1) != noErr);
		size = sizeof(count);
		CHECK_EQ(AudioUnitGetProperty(u, kAudioUnitProperty_ElementCount, kAudioUnitScope_Input, 0, &count, &size), noErr);
		CHECK_EQ(count, 1);
		CHECK_EQ(AudioComponentInstanceDispose(u), noErr);
	}
}

static void deviceProperties(void)
{
	AudioUnit u = outputUnit();
	const UInt32 frames = property<UInt32>(u, kAudioDevicePropertyBufferFrameSize, kAudioUnitScope_Global);
	AudioObjectPropertyAddress a = { kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, 0 };
	UInt32 now = 0, size = sizeof(now);
	Boolean writable = false;
	CHECK_EQ(AudioUnitGetPropertyInfo(u, kAudioDevicePropertyBufferFrameSize, kAudioUnitScope_Global, 0, &size, &writable), noErr);
	CHECK(writable);
	CHECK_EQ(size, 4);
	CHECK_EQ(setProperty<UInt32>(u, kAudioDevicePropertyBufferFrameSize, kAudioUnitScope_Global, 0, 256), noErr);
	CHECK_EQ(AudioObjectGetPropertyData(device("PulseAudio:Sink:loop"), &a, 0, NULL, &size, &now), noErr);
	CHECK_EQ(now, 256);

	/* a change while running is followed */
	Tone t;
	feed(u, t);
	AudioUnitInitialize(u);
	CHECK_EQ(AudioOutputUnitStart(u), noErr);
	CHECK(waitFor(t.calls, 5));
	CHECK_EQ(setProperty<UInt32>(u, kAudioDevicePropertyBufferFrameSize, kAudioUnitScope_Global, 0, 1024), noErr);
	t.largest = 0;
	const int calls = t.calls;
	CHECK(waitFor(t.calls, calls + 10));
	CHECK_EQ(t.largest, 1024);
	CHECK_EQ(property<UInt32>(u, kAudioOutputUnitProperty_IsRunning, kAudioUnitScope_Global), 1);
	CHECK_EQ(setProperty(u, kAudioDevicePropertyBufferFrameSize, kAudioUnitScope_Global, 0, frames), noErr);
	CHECK_EQ(AudioComponentInstanceDispose(u), noErr);
	CHECK_EQ(AudioUnitGetPropertyInfo(u, 0x3f3f3f3f, kAudioUnitScope_Global, 0, &size, &writable) != noErr, 1);
}

static void restarts(void)
{
	int bad = 0;
	Tone t;
	for (int i = 0; i < 30; i++)
	{
		AudioComponentDescription desc = { kAudioUnitType_Output, kAudioUnitSubType_HALOutput, kAudioUnitManufacturer_Apple, 0, 0 };
		AudioUnit u;
		bad += AudioComponentInstanceNew(AudioComponentFindNext(NULL, &desc), &u) != noErr;
		bad += setProperty(u, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, t.callback()) != noErr;
		bad += AudioUnitInitialize(u) != noErr;
		const int calls = t.calls;
		bad += AudioOutputUnitStart(u) != noErr;
		bad += !waitFor(t.calls, calls + 1);
		if (i % 3 == 0)
			bad += AudioOutputUnitStop(u) != noErr;
		if (i % 3 == 1)
			bad += AudioUnitUninitialize(u) != noErr;
		bad += AudioComponentInstanceDispose(u) != noErr;	/* running, every third time */
	}
	CHECK_EQ(bad, 0);
}

int main(void)
{
	CASE(properties);
	CASE(loop);
	CASE(conversion);
	CASE(duplex);
	CASE(errorsAndNotifications);
	CASE(defaults);
	CASE(deviceProperties);
	CASE(restarts);
	return CHECK_DONE();
}
