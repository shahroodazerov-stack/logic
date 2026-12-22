/* LINK: AudioToolbox CoreFoundation cxx */
/* The standard Audio Units, against their documented parameters, properties and behaviour. */
#include "auhelpers.h"
#include <AudioToolbox/AudioComponent.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <string>

static const double kRate = 48000;

struct Unit
{
	AudioUnit u;
	Source source;
	Unit(OSType type, OSType subtype) : u(makeApple(type, subtype)) {}
	~Unit() { CHECK_EQ(AudioComponentInstanceDispose(u), noErr); }
	void formats(UInt32 in, UInt32 out)
	{
		CHECK_EQ(setProperty(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, floatFormat(kRate, in)), noErr);
		CHECK_EQ(setProperty(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, floatFormat(kRate, out)), noErr);
	}
	void feed(std::function<Float32(UInt32, Float64)> f, UInt32 bus = 0)
	{
		source.sample = f;
		CHECK_EQ(setProperty(u, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, bus, source.callback()), noErr);
	}
	void initialize() { CHECK_EQ(AudioUnitInitialize(u), noErr); }
};
static Float32 sine(double f, double t, double rate = kRate) { return sin(2 * M_PI * f * t / rate); }
static std::function<Float32(UInt32, Float64)> sines(double f, double amplitude = 1) { return [=](UInt32, Float64 t) { return Float32(amplitude * sine(f, t)); }; }
static bool finite(const std::vector<Float32>& v) { return std::all_of(v.begin(), v.end(), [](Float32 x) { return std::isfinite(x); }); }
static Float32 peak(const std::vector<Float32>& v, size_t from = 0) { Float32 p = 0; for (size_t i = from; i < v.size(); i++) p = std::max(p, std::fabs(v[i])); return p; }

/* amplitude of a tone that went through the unit, once it has settled */
static double gainAt(Unit& u, double f)
{
	u.feed(sines(f, 0.1));
	CHECK_EQ(AudioUnitReset(u.u, kAudioUnitScope_Global, 0), noErr);
	Buffers b(2, 48000);
	static Float64 start = 0;
	CHECK_EQ(renderAll(u.u, b, 512, start), noErr);
	start += 48000;
	return tone(b[0], f, kRate, 24000, 48000) * 10;
}
static double dB(double gain) { return 20 * log10(gain); }

struct Expected { OSType type, subtype; AudioUnitParameterID id; Float32 min, max, value; };
static const Float32 N = 24000;	/* half the sample rate */
static const Expected kExpected[] = {
	{ 'aufx', 'lpas', kLowPassParam_CutoffFrequency, 10, N, 6900 }, { 'aufx', 'lpas', kLowPassParam_Resonance, -20, 40, 0 },
	{ 'aufx', 'hpas', kHipassParam_CutoffFrequency, 10, N, 6900 }, { 'aufx', 'hpas', kHipassParam_Resonance, -20, 40, 0 },
	{ 'aufx', 'bpas', kBandpassParam_CenterFrequency, 20, N, 5000 }, { 'aufx', 'bpas', kBandpassParam_Bandwidth, 100, 12000, 600 },
	{ 'aufx', 'hshf', kHighShelfParam_CutOffFrequency, 10000, N, 10000 }, { 'aufx', 'hshf', kHighShelfParam_Gain, -40, 40, 0 },
	{ 'aufx', 'lshf', kAULowShelfParam_CutoffFrequency, 10, 200, 80 }, { 'aufx', 'lshf', kAULowShelfParam_Gain, -40, 40, 0 },
	{ 'aufx', 'pmeq', kParametricEQParam_CenterFreq, 20, N, 2000 }, { 'aufx', 'pmeq', kParametricEQParam_Q, 0.1, 20, 1 }, { 'aufx', 'pmeq', kParametricEQParam_Gain, -20, 20, 0 },
	{ 'aufx', 'greq', 0, -20, 20, 0 }, { 'aufx', 'greq', 30, -20, 20, 0 }, { 'aufx', 'greq', kGraphicEQParam_NumberOfBands, 0, 1, 1 },
	{ 'aufx', 'nbeq', kAUNBandEQParam_GlobalGain, -96, 24, 0 }, { 'aufx', 'nbeq', kAUNBandEQParam_BypassBand, 0, 1, 1 }, { 'aufx', 'nbeq', kAUNBandEQParam_FilterType, 0, 10, 0 },
	{ 'aufx', 'nbeq', kAUNBandEQParam_Frequency, 20, N, 1000 }, { 'aufx', 'nbeq', kAUNBandEQParam_Gain + 1, -96, 24, 0 }, { 'aufx', 'nbeq', kAUNBandEQParam_Bandwidth, 0.05, 5, 0.5 },
	{ 'aufx', 'dely', kDelayParam_WetDryMix, 0, 100, 50 }, { 'aufx', 'dely', kDelayParam_DelayTime, 0, 2, 1 }, { 'aufx', 'dely', kDelayParam_Feedback, -100, 100, 50 }, { 'aufx', 'dely', kDelayParam_LopassCutoff, 10, N, 15000 },
	{ 'aufx', 'lmtr', kLimiterParam_AttackTime, 0.001, 0.03, 0.012 }, { 'aufx', 'lmtr', kLimiterParam_DecayTime, 0.001, 0.06, 0.024 }, { 'aufx', 'lmtr', kLimiterParam_PreGain, -40, 40, 0 },
	{ 'aufx', 'dcmp', kDynamicsProcessorParam_Threshold, -40, 20, -20 }, { 'aufx', 'dcmp', kDynamicsProcessorParam_HeadRoom, 0.1, 40, 5 }, { 'aufx', 'dcmp', kDynamicsProcessorParam_ExpansionRatio, 1, 50, 2 },
	{ 'aufx', 'dcmp', kDynamicsProcessorParam_AttackTime, 0.0001, 0.2, 0.001 }, { 'aufx', 'dcmp', kDynamicsProcessorParam_ReleaseTime, 0.01, 3, 0.05 }, { 'aufx', 'dcmp', kDynamicsProcessorParam_MasterGain, -40, 40, 0 },
	{ 'aufx', 'dist', kDistortionParam_Delay, 0.1, 500, 0.1 }, { 'aufx', 'dist', kDistortionParam_Decay, 0.1, 50, 1 }, { 'aufx', 'dist', kDistortionParam_CubicTerm, 0, 20, 0 },
	{ 'aufx', 'dist', kDistortionParam_RingModFreq1, 0.5, 8000, 100 }, { 'aufx', 'dist', kDistortionParam_SoftClipGain, -80, 20, -6 }, { 'aufx', 'dist', kDistortionParam_FinalMix, 0, 100, 50 },
	{ 'aufx', 'rvb2', kReverb2Param_DryWetMix, 0, 100, 100 }, { 'aufx', 'rvb2', kReverb2Param_Gain, -20, 20, 0 }, { 'aufx', 'rvb2', kReverb2Param_MinDelayTime, 0.0001, 1, 0.008 },
	{ 'aufx', 'rvb2', kReverb2Param_MaxDelayTime, 0.0001, 1, 0.05 }, { 'aufx', 'rvb2', kReverb2Param_DecayTimeAt0Hz, 0.001, 20, 1 }, { 'aufx', 'rvb2', kReverb2Param_DecayTimeAtNyquist, 0.001, 20, 0.5 }, { 'aufx', 'rvb2', kReverb2Param_RandomizeReflections, 1, 1000, 1 },
	{ 'aufx', 'mrev', kReverbParam_DryWetMix, 0, 100, 100 }, { 'aufx', 'mrev', kReverbParam_LargeSize, 0.005, 0.15, 0.04 }, { 'aufx', 'mrev', kReverbParam_FilterBandwidth, 0.05, 4, 3 },
	{ 'aufc', 'vari', kVarispeedParam_PlaybackRate, 0.25, 4, 1 }, { 'aufc', 'vari', kVarispeedParam_PlaybackCents, -2400, 2400, 0 },
	{ 'aufc', 'nutp', kNewTimePitchParam_Rate, 1 / 32.f, 32, 1 }, { 'aufc', 'nutp', kNewTimePitchParam_Pitch, -2400, 2400, 0 }, { 'aufc', 'nutp', kNewTimePitchParam_Overlap, 3, 32, 8 }, { 'aufc', 'nutp', kNewTimePitchParam_EnablePeakLocking, 0, 1, 1 },
};

static void parameters(void)
{
	for (const Expected& e : kExpected)
	{
		Unit u(e.type, e.subtype);
		u.formats(2, 2);
		AudioUnitParameterInfo info = {};
		UInt32 size = sizeof(info);
		CHECK_EQ(AudioUnitGetProperty(u.u, kAudioUnitProperty_ParameterInfo, kAudioUnitScope_Global, e.id, &info, &size), noErr);
		const char* unit = (const char[]) { char(e.subtype >> 24), char(e.subtype >> 16), char(e.subtype >> 8), char(e.subtype), 0 };
		CHECK(std::fabs(info.minValue - e.min) < 1e-5 && std::fabs(info.maxValue - e.max) < 1e-3 && std::fabs(info.defaultValue - e.value) < 1e-5, "%s %u: %g...%g, %g", unit, e.id, info.minValue, info.maxValue, info.defaultValue);
		CHECK_NEAR(parameter(u.u, e.id), e.value, 1e-5);
		CHECK((info.flags & (kAudioUnitParameterFlag_IsReadable | kAudioUnitParameterFlag_IsWritable)) == (kAudioUnitParameterFlag_IsReadable | kAudioUnitParameterFlag_IsWritable));
		CHECK(info.flags & kAudioUnitParameterFlag_HasCFNameString && info.cfNameString && CFStringGetLength(info.cfNameString));
		if (info.flags & kAudioUnitParameterFlag_CFNameRelease)
			CFRelease(info.cfNameString);
	}
	Unit u('aufx', 'lpas');
	CHECK_EQ(setParameter(u.u, 77, 1), kAudioUnitErr_InvalidParameter);
	Float32 v;
	CHECK_EQ(AudioUnitGetParameter(u.u, 77, kAudioUnitScope_Global, 0, &v), kAudioUnitErr_InvalidParameter);
	Unit d('aufx', 'dcmp');
	CHECK(setParameter(d.u, kDynamicsProcessorParam_InputAmplitude, 1) != noErr);
}

struct Name { OSType type, subtype; UInt32 in, out; };
static const Name kAll[] = {
	{ 'aufc', 'conv', 2, 2 }, { 'aufc', 'vari', 2, 2 }, { 'aufc', 'nutp', 2, 2 }, { 'aufc', 'tmpt', 2, 2 }, { 'aufc', 'splt', 2, 2 }, { 'aufc', 'mspl', 2, 2 },
	{ 'auou', 'genr', 2, 2 }, { 'aumx', 'smxr', 2, 2 }, { 'aumx', 'mcmx', 2, 2 }, { 'aumx', 'mxmx', 2, 2 },
	{ 'aufx', 'lpas', 2, 2 }, { 'aufx', 'hpas', 2, 2 }, { 'aufx', 'bpas', 2, 2 }, { 'aufx', 'hshf', 2, 2 }, { 'aufx', 'lshf', 2, 2 }, { 'aufx', 'pmeq', 2, 2 },
	{ 'aufx', 'greq', 2, 2 }, { 'aufx', 'nbeq', 2, 2 }, { 'aufx', 'dely', 2, 2 }, { 'aufx', 'lmtr', 2, 2 }, { 'aufx', 'dcmp', 2, 2 }, { 'aufx', 'mcmp', 2, 2 },
	{ 'aufx', 'dist', 2, 2 }, { 'aufx', 'rvb2', 2, 2 }, { 'aufx', 'mrev', 2, 2 },
};

/* Changes every parameter, saves, restores into a new instance, and renders with it */
static void state(void)
{
	for (const Name& n : kAll)
	{
		Unit a(n.type, n.subtype), b(n.type, n.subtype);
		a.formats(n.in, n.out);
		b.formats(n.in, n.out);
		UInt32 size = 0;
		CHECK_EQ(AudioUnitGetPropertyInfo(a.u, kAudioUnitProperty_ParameterList, kAudioUnitScope_Global, 0, &size, NULL), noErr);
		std::vector<AudioUnitParameterID> ids(size / sizeof(AudioUnitParameterID));
		if (size)
			CHECK_EQ(AudioUnitGetProperty(a.u, kAudioUnitProperty_ParameterList, kAudioUnitScope_Global, 0, ids.data(), &size), noErr);
		std::map<AudioUnitParameterID, Float32> values;
		if (n.type != 'aumx')
			for (AudioUnitParameterID id : ids)
			{
				const AudioUnitParameterInfo info = property<AudioUnitParameterInfo>(a.u, kAudioUnitProperty_ParameterInfo, kAudioUnitScope_Global, id);
				if (!(info.flags & kAudioUnitParameterFlag_IsWritable) || info.unit == kAudioUnitParameterUnit_Boolean || info.unit == kAudioUnitParameterUnit_Indexed)
					continue;
				CHECK_EQ(setParameter(a.u, id, info.minValue + (info.maxValue - info.minValue) * 0.37f), noErr);
			}
		for (AudioUnitParameterID id : ids)
			if (id < 1000 || n.subtype == 'nbeq')
				if (n.type != 'aumx')
					values[id] = parameter(a.u, id);
		CFPropertyListRef info = property<CFPropertyListRef>(a.u, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global);
		CFDataRef flat = CFPropertyListCreateData(NULL, info, kCFPropertyListBinaryFormat_v1_0, 0, NULL);
		CHECK(flat != NULL);
		CFPropertyListRef back = CFPropertyListCreateWithData(NULL, flat, 0, NULL, NULL);
		CHECK_EQ(setProperty(b.u, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, back), noErr);
		for (auto& v : values)
			CHECK_NEAR(parameter(b.u, v.first), v.second, 0);
		CFRelease(flat);
		CFRelease(back);

		/* cut short, the data is refused */
		CFMutableDictionaryRef broken = CFDictionaryCreateMutableCopy(NULL, 0, (CFDictionaryRef) info);
		CFDataRef data = (CFDataRef) CFDictionaryGetValue(broken, CFSTR(kAUPresetDataKey));
		if (data && CFDataGetLength(data) > 12)
		{
			CFDataRef part = CFDataCreate(NULL, CFDataGetBytePtr(data), CFDataGetLength(data) - 5);
			CFDictionarySetValue(broken, CFSTR(kAUPresetDataKey), part);
			CHECK(setProperty<CFPropertyListRef>(b.u, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, broken) != noErr);
			CFRelease(part);
		}
		CFRelease(broken);
		CFRelease(info);

		b.feed(sines(1000, 0.5));
		b.initialize();
		Buffers out(n.out, 8192);
		CHECK_EQ(renderAll(b.u, out, 512), noErr);
		CHECK(finite(out[0]) && finite(out[n.out - 1]));
		CHECK_EQ(AudioUnitUninitialize(b.u), noErr);
	}
}

static void presets(void)
{
	const struct { OSType subtype; CFIndex count; } units[] = { { 'dist', 22 }, { 'mrev', 13 }, { 'rvb2', 13 } };
	for (auto& p : units)
	{
		Unit u('aufx', p.subtype);
		u.formats(2, 2);
		CFArrayRef list = property<CFArrayRef>(u.u, kAudioUnitProperty_FactoryPresets, kAudioUnitScope_Global);
		CHECK_EQ(CFArrayGetCount(list), p.count);
		u.feed([](UInt32, Float64 t) { return Float32(t < 64 ? 0.5 : 0); });
		u.initialize();
		for (CFIndex i = 0; i < CFArrayGetCount(list); i++)
		{
			const AUPreset preset = *(const AUPreset*) CFArrayGetValueAtIndex(list, i);
			CHECK_EQ(preset.presetNumber, i);
			CHECK_EQ(setProperty(u.u, kAudioUnitProperty_PresentPreset, kAudioUnitScope_Global, 0, preset), noErr);
			AUPreset now = property<AUPreset>(u.u, kAudioUnitProperty_PresentPreset, kAudioUnitScope_Global);
			CHECK_EQ(now.presetNumber, i);
			CHECK(CFEqual(now.presetName, preset.presetName));
			CFRelease(now.presetName);
			CHECK_EQ(AudioUnitReset(u.u, kAudioUnitScope_Global, 0), noErr);
			Buffers b(2, 24000);
			CHECK_EQ(renderAll(u.u, b, 512, i * 24000.0), noErr);
			CHECK(finite(b[0]) && peak(b[0]) < 4);
		}
		CFRelease(list);
		const AUPreset none = { 1000, CFSTR("none") };
		CHECK(setProperty(u.u, kAudioUnitProperty_PresentPreset, kAudioUnitScope_Global, 0, none) != noErr);
	}
	Unit m('aufx', 'mrev');
	CHECK_EQ(setProperty<UInt32>(m.u, kAudioUnitProperty_ReverbRoomType, kAudioUnitScope_Global, 0, kReverbRoomType_Cathedral), noErr);
	CHECK_EQ(property<UInt32>(m.u, kAudioUnitProperty_ReverbRoomType, kAudioUnitScope_Global), kReverbRoomType_Cathedral);
	CHECK_EQ(setProperty<UInt32>(m.u, kAudioUnitProperty_ReverbRoomType, kAudioUnitScope_Global, 0, 99), kAudioUnitErr_InvalidPropertyValue);
}

static void converter(void)
{
	/* 16 bit stereo at 44.1 kHz to Float32 stereo at 48 kHz */
	Unit u('aufc', 'conv');
	AudioStreamBasicDescription in = {};
	in.mSampleRate = 44100; in.mFormatID = kAudioFormatLinearPCM; in.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
	in.mBitsPerChannel = 16; in.mChannelsPerFrame = 2; in.mFramesPerPacket = 1; in.mBytesPerFrame = in.mBytesPerPacket = 4;
	CHECK_EQ(setProperty(u.u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, in), noErr);
	CHECK_EQ(setProperty(u.u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, floatFormat(48000, 2)), noErr);
	struct Shorts
	{
		Float64 expected = 0;
		bool contiguous = true;
		UInt32 largest = 0;
		static OSStatus proc(void* user, AudioUnitRenderActionFlags*, const AudioTimeStamp* ts, UInt32, UInt32 frames, AudioBufferList* list)
		{
			Shorts* s = (Shorts*) user;
			s->contiguous = s->contiguous && ts->mSampleTime == s->expected;
			s->expected = ts->mSampleTime + frames;
			s->largest = std::max(s->largest, frames);
			for (UInt32 i = 0; i < frames; i++)
				for (int c = 0; c < 2; c++)
					((SInt16*) list->mBuffers[0].mData)[2 * i + c] = lrint(16384 * sine(1000 * (c + 1), ts->mSampleTime + i, 44100));
			return noErr;
		}
	} shorts;
	const AURenderCallbackStruct cb = { Shorts::proc, &shorts };
	CHECK_EQ(setProperty(u.u, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, cb), noErr);
	CHECK_EQ(setProperty<UInt32>(u.u, kAudioUnitProperty_RenderQuality, kAudioUnitScope_Global, 0, 200), kAudioUnitErr_InvalidPropertyValue);
	CHECK_EQ(setProperty<UInt32>(u.u, kAudioUnitProperty_SampleRateConverterComplexity, kAudioUnitScope_Global, 0, kAudioUnitSampleRateConverterComplexity_Mastering), noErr);
	CHECK_EQ(property<UInt32>(u.u, kAudioUnitProperty_SampleRateConverterComplexity, kAudioUnitScope_Global), kAudioUnitSampleRateConverterComplexity_Mastering);
	u.initialize();
	Buffers b(2, 48000);
	CHECK_EQ(renderAll(u.u, b, 441), noErr);
	CHECK_NEAR(tone(b[0], 1000, 48000, 4800), 0.5, 0.002);
	CHECK_NEAR(tone(b[1], 2000, 48000, 4800), 0.5, 0.002);
	CHECK(shorts.contiguous);
	CHECK(shorts.largest <= property<UInt32>(u.u, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global));
	CHECK(std::fabs(shorts.expected - 44100) < 1200, "%g frames taken", shorts.expected);

	/* the generic output does the same without a device */
	Unit g('auou', 'genr');
	CHECK_EQ(AudioOutputUnitStart(g.u), kAudioUnitErr_Uninitialized);
	g.formats(2, 2);
	g.feed([](UInt32 c, Float64 t) { return Float32(t + c); });
	g.initialize();
	CHECK_EQ(property<UInt32>(g.u, kAudioOutputUnitProperty_IsRunning, kAudioUnitScope_Global), 0);
	CHECK_EQ(AudioOutputUnitStart(g.u), noErr);
	CHECK_EQ(property<UInt32>(g.u, kAudioOutputUnitProperty_IsRunning, kAudioUnitScope_Global), 1);
	Buffers o(2, 1000);
	CHECK_EQ(renderAll(g.u, o, 100), noErr);
	for (int i = 0; i < 1000; i += 99)
		CHECK(o[0][i] == i && o[1][i] == i + 1, "%d: %g %g", i, o[0][i], o[1][i]);
	CHECK_EQ(AudioOutputUnitStop(g.u), noErr);
	CHECK_EQ(property<UInt32>(g.u, kAudioOutputUnitProperty_IsRunning, kAudioUnitScope_Global), 0);

	/* errors of the source come through */
	g.source.result = -4242;
	CHECK_EQ(renderAll(g.u, o, 100, 5000), -4242);
}

static void varispeed(void)
{
	Unit u('aufc', 'vari');
	u.formats(2, 2);
	u.feed([](UInt32 c, Float64 t) { return Float32(0.5 * sine(c ? 500 : 1000, t)); });
	CHECK_EQ(setParameter(u.u, kVarispeedParam_PlaybackCents, 1200), noErr);
	CHECK_NEAR(parameter(u.u, kVarispeedParam_PlaybackRate), 2, 1e-5);
	CHECK_EQ(setParameter(u.u, kVarispeedParam_PlaybackRate, 0.5), noErr);
	CHECK_NEAR(parameter(u.u, kVarispeedParam_PlaybackCents), -1200, 1e-3);
	u.initialize();
	Float64 at = 0;
	for (double rate : { 0.5, 1.0, 1.5, 4.0, 0.25 })
	{
		CHECK_EQ(setParameter(u.u, kVarispeedParam_PlaybackRate, rate), noErr);
		CHECK_EQ(AudioUnitReset(u.u, kAudioUnitScope_Global, 0), noErr);
		u.source.requests.clear();
		u.source.requests.reserve(10000);
		Buffers b(2, 24000);
		CHECK_EQ(renderAll(u.u, b, 500, at), noErr);
		at += 24000;
		CHECK_NEAR(tone(b[0], 1000 * rate, kRate, 2400), 0.5, 0.003);
		CHECK_NEAR(tone(b[1], 500 * rate, kRate, 2400), 0.5, 0.003);
		UInt32 taken = 0;
		for (auto& r : u.source.requests)
			taken += r.second;
		CHECK(std::fabs(taken - 24000 * rate) < 200, "rate %g: took %u", rate, taken);
		if (rate == 1)
			for (int i = 0; i < 24000; i += 997)
				CHECK_NEAR(b[0][i], 0.5 * sine(1000, at - 24000 + i), 1e-3);
	}
}

static void timePitch(void)
{
	for (OSType subtype : { OSType('nutp'), OSType('tmpt') })
	{
		Unit u('aufc', subtype);
		u.formats(2, 2);
		/* a tone that sounds in every other quarter of a second of the input */
		u.feed([](UInt32, Float64 t) { return Float32(0.5 * sine(1000, t)); });
		u.initialize();
		Float64 at = 0;
		const struct { double rate, cents; } settings[] = { { 1, 0 }, { 0.5, 0 }, { 2, 0 }, { 1, 1200 }, { 1, -1200 }, { 1.25, 700 }, { 0.8, -300 } };
		for (auto& s : settings)
		{
			/* the ids of rate and pitch are the same for both units */
			CHECK_EQ(setParameter(u.u, kNewTimePitchParam_Rate, s.rate), noErr);
			CHECK_EQ(setParameter(u.u, kNewTimePitchParam_Pitch, s.cents), noErr);
			CHECK_EQ(AudioUnitReset(u.u, kAudioUnitScope_Global, 0), noErr);
			u.source.requests.clear();
			u.source.requests.reserve(10000);
			Buffers b(2, 48000);
			CHECK_EQ(renderAll(u.u, b, 512, at), noErr);
			at += 48000;
			const double f = 1000 * pow(2, s.cents / 1200);
			const double level = tone(b[0], f, kRate, 12000, 48000), all = rms(b[0], 12000) * sqrt(2);
			CHECK(std::fabs(level - 0.5) < 0.03 && std::fabs(all - 0.5) < 0.03, "rate %g, %g cents: %g of %g", s.rate, s.cents, level, all);
			UInt32 taken = 0;
			for (auto& r : u.source.requests)
				taken += r.second;
			CHECK(std::fabs(taken - 48000 * s.rate) < 6000 + 4096 * s.rate, "rate %g: took %u", s.rate, taken);
		}
	}
}

static void stereoAndMultiChannelMixer(void)
{
	Unit u('aumx', 'mcmx');
	CHECK_EQ(setProperty<UInt32>(u.u, kAudioUnitProperty_ElementCount, kAudioUnitScope_Input, 0, 3), noErr);
	CHECK(setProperty<UInt32>(u.u, kAudioUnitProperty_ElementCount, kAudioUnitScope_Output, 0, 3) != noErr);
	CHECK_EQ(setProperty(u.u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, floatFormat(kRate, 2)), noErr);
	CHECK_EQ(setProperty(u.u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 1, floatFormat(kRate, 1)), noErr);
	CHECK_EQ(setProperty(u.u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 2, floatFormat(24000, 2)), noErr);
	CHECK_EQ(setProperty(u.u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, floatFormat(kRate, 2)), noErr);
	Source s[3];
	s[0].sample = [](UInt32 c, Float64) { return c ? 0.25f : 0.5f; };
	s[1].sample = [](UInt32, Float64) { return 0.125f; };
	s[2].sample = [](UInt32, Float64 t) { return Float32(0.1 * sine(1000, t, 24000)); };
	for (UInt32 i = 0; i < 2; i++)
		CHECK_EQ(setProperty(u.u, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, i, s[i].callback()), noErr);
	CHECK_NEAR(parameter(u.u, kMultiChannelMixerParam_Volume, kAudioUnitScope_Input, 1), 1, 0);
	CHECK_NEAR(parameter(u.u, kMultiChannelMixerParam_Enable, kAudioUnitScope_Input, 1), 1, 0);
	CHECK_NEAR(parameter(u.u, kMultiChannelMixerParam_Pan, kAudioUnitScope_Input, 1), 0, 0);
	CHECK_EQ(setProperty<UInt32>(u.u, kAudioUnitProperty_MeteringMode, kAudioUnitScope_Input, 0, 1), noErr);
	CHECK_EQ(property<UInt32>(u.u, kAudioUnitProperty_MeteringMode, kAudioUnitScope_Input, 0), 1);
	CHECK_EQ(property<UInt32>(u.u, kAudioUnitProperty_MeteringMode, kAudioUnitScope_Input, 1), 0);
	u.initialize();
	CHECK_EQ(setProperty<UInt32>(u.u, kAudioUnitProperty_ElementCount, kAudioUnitScope_Input, 0, 4), kAudioUnitErr_Initialized);

	Float64 at = 0;
	auto expect = [&](Float32 l, Float32 r) {
		Buffers b(2, 1024);
		CHECK_EQ(renderAll(u.u, b, 512, at), noErr);
		at += 1024;
		CHECK(std::fabs(b[0][1000] - l) < 1e-5 && std::fabs(b[1][1000] - r) < 1e-5, "%g %g, want %g %g", b[0][1000], b[1][1000], l, r);
	};
	expect(0.625, 0.375);
	CHECK_EQ(setParameter(u.u, kMultiChannelMixerParam_Volume, 0.5, kAudioUnitScope_Input, 0), noErr);
	expect(0.375, 0.25);
	CHECK_EQ(setParameter(u.u, kMultiChannelMixerParam_Enable, 0, kAudioUnitScope_Input, 1), noErr);
	const size_t before = (s[1].requests.reserve(100), s[1].requests.size());
	expect(0.25, 0.125);
	CHECK_EQ(s[1].requests.size(), before);
	CHECK_EQ(setParameter(u.u, kMultiChannelMixerParam_Volume, 0.5, kAudioUnitScope_Output, 0), noErr);
	expect(0.125, 0.0625);
	CHECK_EQ(setParameter(u.u, kMultiChannelMixerParam_Pan, -1, kAudioUnitScope_Input, 0), noErr);
	expect(0.125, 0);
	CHECK_NEAR(parameter(u.u, kMultiChannelMixerParam_PrePeakHoldLevel, kAudioUnitScope_Input, 0), dB(0.5), 0.1);
	CHECK_NEAR(parameter(u.u, kMultiChannelMixerParam_PrePeakHoldLevel + 1, kAudioUnitScope_Input, 0), dB(0.25), 0.1);
	CHECK_NEAR(parameter(u.u, kMultiChannelMixerParam_PostPeakHoldLevel, kAudioUnitScope_Input, 0), dB(0.25), 0.1);

	/* a volume ramp is exact to the sample */
	CHECK_EQ(setParameter(u.u, kMultiChannelMixerParam_Pan, 0, kAudioUnitScope_Input, 0), noErr);
	CHECK_EQ(setParameter(u.u, kMultiChannelMixerParam_Volume, 1, kAudioUnitScope_Output, 0), noErr);
	AudioUnitParameterEvent ramp = {};
	ramp.scope = kAudioUnitScope_Input;
	ramp.parameter = kMultiChannelMixerParam_Volume;
	ramp.eventType = kParameterEvent_Ramped;
	ramp.eventValues.ramp = { 100, 200, 0, 1 };
	CHECK_EQ(AudioUnitScheduleParameters(u.u, &ramp, 1), noErr);
	Buffers b(2, 512);
	CHECK_EQ(renderAll(u.u, b, 512, at), noErr);
	at += 512;
	for (int i = 100; i <= 300; i += 25)
		CHECK_NEAR(b[0][i], 0.5 * (i - 100) / 200.0, 1e-5);
	CHECK_NEAR(b[0][511], 0.5, 1e-5);

	/* an input with another rate */
	CHECK_EQ(setParameter(u.u, kMultiChannelMixerParam_Enable, 0, kAudioUnitScope_Input, 0), noErr);
	CHECK_EQ(setProperty(u.u, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 2, s[2].callback()), noErr);
	Buffers c(2, 24000);
	CHECK_EQ(renderAll(u.u, c, 512, at), noErr);
	CHECK_NEAR(tone(c[0], 1000, kRate, 4800), 0.1, 0.001);

	/* two channels, panned from 0 to 1 */
	Unit m('aumx', 'smxr');
	CHECK_NEAR(parameter(m.u, kStereoMixerParam_Pan, kAudioUnitScope_Input, 0), 0.5, 0);
	CHECK_EQ(setProperty(m.u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, floatFormat(kRate, 1)), noErr);
	CHECK_EQ(setProperty(m.u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, floatFormat(kRate, 2)), noErr);
	CHECK_EQ(setProperty(m.u, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, s[1].callback()), noErr);
	CHECK_EQ(AudioUnitInitialize(m.u), noErr);
	Buffers d(2, 512);
	CHECK_EQ(renderAll(m.u, d, 512), noErr);
	CHECK(d[0][500] == d[1][500] && d[0][500] > 0.08);
	CHECK_EQ(setParameter(m.u, kStereoMixerParam_Pan, 1, kAudioUnitScope_Input, 0), noErr);
	CHECK_EQ(renderAll(m.u, d, 512, 512), noErr);
	CHECK(d[0][500] == 0 && d[1][500] > 0.08);
}

static void matrixMixer(void)
{
	Unit u('aumx', 'mxmx');
	CHECK_EQ(setProperty<UInt32>(u.u, kAudioUnitProperty_ElementCount, kAudioUnitScope_Input, 0, 2), noErr);
	CHECK_EQ(setProperty<UInt32>(u.u, kAudioUnitProperty_ElementCount, kAudioUnitScope_Output, 0, 2), noErr);
	CHECK_EQ(setProperty(u.u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, floatFormat(kRate, 2)), noErr);
	CHECK_EQ(setProperty(u.u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 1, floatFormat(kRate, 1)), noErr);
	CHECK_EQ(setProperty(u.u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, floatFormat(kRate, 2)), noErr);
	CHECK_EQ(setProperty(u.u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 1, floatFormat(kRate, 2)), noErr);
	Source s[2];
	s[0].sample = [](UInt32 c, Float64) { return c ? 0.25f : 0.5f; };
	s[1].sample = [](UInt32, Float64) { return 0.125f; };
	for (UInt32 i = 0; i < 2; i++)
		CHECK_EQ(setProperty(u.u, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, i, s[i].callback()), noErr);
	u.initialize();
	UInt32 dims[2] = {}, size = sizeof(dims);
	CHECK_EQ(AudioUnitGetProperty(u.u, kAudioUnitProperty_MatrixDimensions, kAudioUnitScope_Global, 0, dims, &size), noErr);
	CHECK_EQ(dims[0], 3);
	CHECK_EQ(dims[1], 4);

	auto volume = [&](AudioUnitScope scope, AudioUnitElement e, Float32 v) { return setParameter(u.u, kMatrixMixerParam_Volume, v, scope, e); };
	CHECK_EQ(volume(kAudioUnitScope_Global, 0xFFFFFFFF, 0.5), noErr);
	for (UInt32 i = 0; i < 3; i++)
		CHECK_EQ(volume(kAudioUnitScope_Input, i, 1), noErr);
	for (UInt32 o = 0; o < 4; o++)
		CHECK_EQ(volume(kAudioUnitScope_Output, o, 1), noErr);
	CHECK_EQ(volume(kAudioUnitScope_Input, 3, 1), kAudioUnitErr_InvalidElement);
	CHECK_EQ(volume(kAudioUnitScope_Global, (3 << 16) | 0, 1), kAudioUnitErr_InvalidElement);
	for (UInt32 i = 0; i < 3; i++)
		for (UInt32 o = 0; o < 4; o++)
			CHECK_EQ(volume(kAudioUnitScope_Global, (i << 16) | o, 0), noErr);
	CHECK_EQ(volume(kAudioUnitScope_Global, (0 << 16) | 3, 1), noErr);
	CHECK_EQ(volume(kAudioUnitScope_Global, (2 << 16) | 1, 0.5), noErr);
	CHECK_EQ(volume(kAudioUnitScope_Global, (1 << 16) | 1, 1), noErr);
	CHECK_EQ(volume(kAudioUnitScope_Output, 1, 0.5), noErr);

	std::vector<Float32> levels(20);
	size = 80;
	CHECK_EQ(AudioUnitGetProperty(u.u, kAudioUnitProperty_MatrixLevels, kAudioUnitScope_Global, 0, levels.data(), &size), noErr);
	CHECK_EQ(size, 80);
	CHECK(levels[3] == 1 && levels[5 + 1] == 1 && levels[10 + 1] == 0.5f && levels[4] == 1 && levels[15 + 1] == 0.5f && levels[19] == 0.5f);

	/* every output of one time stamp comes from the same pull */
	s[0].requests.reserve(100);
	Buffers a(2, 256), b(2, 256);
	CHECK_EQ(renderAll(u.u, a, 256, 0, 0), noErr);
	CHECK_EQ(renderAll(u.u, b, 256, 0, 1), noErr);
	CHECK_EQ(s[0].requests.size(), 1);
	CHECK_NEAR(a[0][100], 0, 0);
	CHECK_NEAR(a[1][100], (0.25 + 0.125 * 0.5) * 0.5 * 0.5, 1e-6);
	CHECK_NEAR(b[0][100], 0, 0);
	CHECK_NEAR(b[1][100], 0.25, 1e-6);

	CHECK_EQ(setParameter(u.u, kMatrixMixerParam_Enable, 0, kAudioUnitScope_Input, 0), noErr);
	CHECK_EQ(renderAll(u.u, b, 256, 256, 1), noErr);
	CHECK_NEAR(b[1][100], 0, 0);
	CHECK_EQ(setParameter(u.u, kMatrixMixerParam_Enable, 1, kAudioUnitScope_Input, 0), noErr);

	AudioUnitParameterEvent ramp = {};
	ramp.scope = kAudioUnitScope_Global;
	ramp.element = (0 << 16) | 3;
	ramp.parameter = kMatrixMixerParam_Volume;
	ramp.eventType = kParameterEvent_Ramped;
	ramp.eventValues.ramp = { 50, 100, 1, 0 };
	CHECK_EQ(AudioUnitScheduleParameters(u.u, &ramp, 1), noErr);
	CHECK_EQ(renderAll(u.u, b, 256, 512, 1), noErr);
	CHECK_NEAR(b[1][49], 0.25, 1e-6);
	CHECK_NEAR(b[1][100], 0.125, 1e-5);
	CHECK_NEAR(b[1][149], 0.0025, 1e-5);
	CHECK_NEAR(b[1][200], 0, 1e-6);
	CHECK_NEAR(parameter(u.u, kMatrixMixerParam_Volume, kAudioUnitScope_Global, 3), 0, 0);

	/* the levels are part of the state */
	Unit v('aumx', 'mxmx');
	v.formats(2, 2);
	CHECK_EQ(setParameter(v.u, kMatrixMixerParam_Volume, 0.75, kAudioUnitScope_Global, (1 << 16) | 0), noErr);
	CFPropertyListRef info = property<CFPropertyListRef>(v.u, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global);
	CHECK_EQ(setParameter(v.u, kMatrixMixerParam_Volume, 0, kAudioUnitScope_Global, (1 << 16) | 0), noErr);
	CHECK_EQ(setProperty(v.u, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, info), noErr);
	CHECK_NEAR(parameter(v.u, kMatrixMixerParam_Volume, kAudioUnitScope_Global, (1 << 16) | 0), 0.75, 0);
	CFRelease(info);
}

static void mergerAndSplitters(void)
{
	Unit m('aufc', 'merg');
	for (UInt32 i = 0; i < 2; i++)
		CHECK_EQ(setProperty(m.u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, i, floatFormat(kRate, 1)), noErr);
	CHECK_EQ(setProperty(m.u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, floatFormat(kRate, 2)), noErr);
	Source s[2];
	for (int i = 0; i < 2; i++)
	{
		s[i].sample = [i](UInt32, Float64 t) { return Float32(t + 1000 * i); };
		CHECK_EQ(setProperty(m.u, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, i, s[i].callback()), noErr);
	}
	m.initialize();
	Buffers b(2, 256);
	CHECK_EQ(renderAll(m.u, b, 128), noErr);
	CHECK(b[0][200] == 200 && b[1][200] == 1200);

	Unit p('aufc', 'splt');
	p.formats(2, 2);
	CHECK_EQ(setProperty(p.u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 1, floatFormat(kRate, 2)), noErr);
	CHECK(setProperty<UInt32>(p.u, kAudioUnitProperty_ElementCount, kAudioUnitScope_Output, 0, 3) != noErr);
	p.feed([](UInt32 c, Float64 t) { return Float32(t + 1000 * c); });
	p.source.requests.reserve(100);
	p.initialize();
	Buffers c(2, 128);
	CHECK_EQ(renderAll(p.u, c, 128, 0, 0), noErr);
	CHECK(c[0][100] == 100 && c[1][100] == 1100);
	Buffers d(2, 128);
	CHECK_EQ(renderAll(p.u, d, 128, 0, 1), noErr);
	CHECK(d[0][100] == 100 && d[1][100] == 1100);
	CHECK_EQ(p.source.requests.size(), 1);

	Unit q('aufc', 'mspl');
	CHECK_EQ(setProperty<UInt32>(q.u, kAudioUnitProperty_ElementCount, kAudioUnitScope_Output, 0, 5), noErr);
	CHECK_EQ(property<UInt32>(q.u, kAudioUnitProperty_ElementCount, kAudioUnitScope_Output), 5);
	CHECK_EQ(AudioUnitInitialize(q.u), noErr);
	CHECK(renderAll(q.u, d, 128) != noErr);	/* there is no input */
}

static void filters(void)
{
	Unit low('aufx', 'lpas');
	low.formats(2, 2);
	low.initialize();
	CHECK_EQ(setParameter(low.u, kLowPassParam_CutoffFrequency, 1000), noErr);
	CHECK_NEAR(dB(gainAt(low, 50)), 0, 0.05);
	CHECK_NEAR(dB(gainAt(low, 1000)), -3.01, 0.1);
	CHECK_NEAR(dB(gainAt(low, 8000)), -37.5, 2);
	CHECK_EQ(setParameter(low.u, kLowPassParam_Resonance, 20), noErr);
	CHECK_NEAR(dB(gainAt(low, 1000)), 17, 0.2);

	Unit high('aufx', 'hpas');
	high.formats(2, 2);
	high.initialize();
	CHECK_EQ(setParameter(high.u, kHipassParam_CutoffFrequency, 1000), noErr);
	CHECK_NEAR(dB(gainAt(high, 10000)), 0, 0.05);
	CHECK_NEAR(dB(gainAt(high, 1000)), -3.01, 0.1);
	CHECK_NEAR(dB(gainAt(high, 100)), -40, 0.5);

	Unit band('aufx', 'bpas');
	band.formats(2, 2);
	band.initialize();
	CHECK_EQ(setParameter(band.u, kBandpassParam_CenterFrequency, 1000), noErr);
	CHECK_EQ(setParameter(band.u, kBandpassParam_Bandwidth, 1200), noErr);
	CHECK_NEAR(dB(gainAt(band, 1000)), 0, 0.05);
	CHECK_NEAR(dB(gainAt(band, 1000 * M_SQRT2)), -3, 0.2);
	CHECK_NEAR(dB(gainAt(band, 1000 / M_SQRT2)), -3, 0.2);

	Unit hs('aufx', 'hshf');
	hs.formats(2, 2);
	hs.initialize();
	CHECK_EQ(setParameter(hs.u, kHighShelfParam_Gain, 12), noErr);
	CHECK_NEAR(dB(gainAt(hs, 200)), 0, 0.1);
	CHECK_NEAR(dB(gainAt(hs, 10000)), 6, 0.2);
	CHECK_NEAR(dB(gainAt(hs, 23000)), 12, 0.2);

	Unit ls('aufx', 'lshf');
	ls.formats(2, 2);
	ls.initialize();
	CHECK_EQ(setParameter(ls.u, kAULowShelfParam_CutoffFrequency, 200), noErr);
	CHECK_EQ(setParameter(ls.u, kAULowShelfParam_Gain, -12), noErr);
	CHECK_NEAR(dB(gainAt(ls, 20)), -12, 0.2);
	CHECK_NEAR(dB(gainAt(ls, 200)), -6, 0.2);
	CHECK_NEAR(dB(gainAt(ls, 5000)), 0, 0.1);

	Unit pm('aufx', 'pmeq');
	pm.formats(2, 2);
	pm.initialize();
	CHECK_EQ(setParameter(pm.u, kParametricEQParam_Gain, 9), noErr);
	CHECK_EQ(setParameter(pm.u, kParametricEQParam_Q, 4), noErr);
	CHECK_NEAR(dB(gainAt(pm, 2000)), 9, 0.1);
	CHECK_NEAR(dB(gainAt(pm, 200)), 0, 0.1);
	CHECK_NEAR(dB(gainAt(pm, 15000)), 0, 0.1);
}

static void equalizers(void)
{
	Unit g('aufx', 'greq');
	g.formats(2, 2);
	g.initialize();
	UInt32 size;
	CHECK_EQ(AudioUnitGetPropertyInfo(g.u, kAudioUnitProperty_ParameterList, kAudioUnitScope_Global, 0, &size, NULL), noErr);
	CHECK_EQ(size / 4, 32);
	CHECK_NEAR(dB(gainAt(g, 1000)), 0, 0.01);
	CHECK_EQ(setParameter(g.u, 17, 12), noErr);	/* 1 kHz */
	CHECK_NEAR(dB(gainAt(g, 1000)), 12, 0.1);
	CHECK_NEAR(dB(gainAt(g, 100)), 0, 0.1);
	CHECK_EQ(setParameter(g.u, 17, 0), noErr);
	CHECK_EQ(setParameter(g.u, kGraphicEQParam_NumberOfBands, 0), noErr);
	CHECK_EQ(AudioUnitGetPropertyInfo(g.u, kAudioUnitProperty_ParameterList, kAudioUnitScope_Global, 0, &size, NULL), noErr);
	CHECK_EQ(size / 4, 11);
	CHECK_EQ(setParameter(g.u, 5, -12), noErr);	/* 1 kHz again */
	CHECK_NEAR(dB(gainAt(g, 1000)), -12, 0.1);

	Unit n('aufx', 'nbeq');
	CHECK_EQ(property<UInt32>(n.u, kAUNBandEQProperty_MaxNumberOfBands, kAudioUnitScope_Global), 16);
	CHECK_EQ(setProperty<UInt32>(n.u, kAUNBandEQProperty_NumberOfBands, kAudioUnitScope_Global, 0, 17), kAudioUnitErr_InvalidPropertyValue);
	CHECK_EQ(setProperty<UInt32>(n.u, kAUNBandEQProperty_NumberOfBands, kAudioUnitScope_Global, 0, 2), noErr);
	n.formats(2, 2);
	n.initialize();
	auto band = [&](int i, int type, double f, double gain, double octaves) {
		CHECK_EQ(setParameter(n.u, kAUNBandEQParam_BypassBand + i, 0), noErr);
		CHECK_EQ(setParameter(n.u, kAUNBandEQParam_FilterType + i, type), noErr);
		CHECK_EQ(setParameter(n.u, kAUNBandEQParam_Frequency + i, f), noErr);
		CHECK_EQ(setParameter(n.u, kAUNBandEQParam_Gain + i, gain), noErr);
		CHECK_EQ(setParameter(n.u, kAUNBandEQParam_Bandwidth + i, octaves), noErr);
	};
	CHECK_NEAR(dB(gainAt(n, 1000)), 0, 0.01);
	band(0, kAUNBandEQFilterType_Parametric, 1000, 6, 1);
	band(1, kAUNBandEQFilterType_2ndOrderButterworthHighPass, 100, 0, 1);
	CHECK_NEAR(dB(gainAt(n, 1000)), 6, 0.1);
	CHECK_NEAR(dB(gainAt(n, 100)), -3, 0.1);
	CHECK_EQ(setParameter(n.u, kAUNBandEQParam_GlobalGain, -6), noErr);
	CHECK_NEAR(dB(gainAt(n, 1000)), 0, 0.1);
	CHECK_EQ(setParameter(n.u, kAUNBandEQParam_GlobalGain, 0), noErr);
	/* the published coefficients describe what the unit does */
	for (int type = 0; type < kNumAUNBandEQFilterTypes; type++)
	{
		band(0, type, 2000, -9, 1.5);
		CHECK_EQ(setParameter(n.u, kAUNBandEQParam_BypassBand + 1, 1), noErr);
		Float64 c[10];
		size = sizeof(c);
		CHECK_EQ(AudioUnitGetProperty(n.u, kAUNBandEQProperty_BiquadCoefficients, kAudioUnitScope_Global, 0, c, &size), noErr);
		CHECK_EQ(size, 80);
		CHECK(c[5] == 1 && c[6] == 0 && c[9] == 0);
		const double w = 2 * M_PI * 3000 / kRate;
		auto magnitude = [&](double a, double b, double d) { return hypot(a + b * cos(w) + d * cos(2 * w), b * sin(w) + d * sin(2 * w)); };
		CHECK_NEAR(gainAt(n, 3000), magnitude(c[0], c[1], c[2]) / magnitude(1, c[3], c[4]), 0.002);
	}
}

static void delay(void)
{
	Unit u('aufx', 'dely');
	u.formats(2, 2);
	u.feed([](UInt32, Float64 t) { return t == 100 ? 1.f : 0.f; });
	CHECK_EQ(setParameter(u.u, kDelayParam_DelayTime, 0.1), noErr);
	CHECK_EQ(setParameter(u.u, kDelayParam_LopassCutoff, 24000), noErr);
	CHECK_EQ(setParameter(u.u, kDelayParam_WetDryMix, 100), noErr);
	u.initialize();
	Buffers b(2, 24000);
	CHECK_EQ(renderAll(u.u, b, 512), noErr);
	CHECK_NEAR(b[0][100], 0, 1e-6);
	CHECK_NEAR(b[0][4900], 1, 1e-5);
	CHECK_NEAR(b[0][9700], 0.5, 1e-5);
	CHECK_NEAR(b[1][14500], 0.25, 1e-5);
	CHECK_NEAR(b[0][4901], 0, 1e-5);
	CHECK(property<Float64>(u.u, kAudioUnitProperty_TailTime, kAudioUnitScope_Global) >= 0.1);
	CHECK_NEAR(property<Float64>(u.u, kAudioUnitProperty_Latency, kAudioUnitScope_Global), 0, 0);
	CHECK_EQ(AudioUnitReset(u.u, kAudioUnitScope_Global, 0), noErr);
	CHECK_EQ(setParameter(u.u, kDelayParam_WetDryMix, 0), noErr);
	CHECK_EQ(renderAll(u.u, b, 512, 0), noErr);
	CHECK_NEAR(b[0][100], 1, 1e-6);
	CHECK_NEAR(peak(b[0], 101), 0, 1e-6);
}

static void dynamics(void)
{
	Unit l('aufx', 'lmtr');
	l.formats(2, 2);
	/* loud bursts */
	l.feed([](UInt32, Float64 t) { return Float32((fmod(t, 9600) < 2400 ? 0.9 : 0.05) * sine(700, t)); });
	CHECK_EQ(setParameter(l.u, kLimiterParam_PreGain, 20), noErr);
	l.initialize();
	const Float64 latency = property<Float64>(l.u, kAudioUnitProperty_Latency, kAudioUnitScope_Global);
	CHECK_NEAR(latency, 0.012, 1e-3);
	Buffers b(2, 48000);
	CHECK_EQ(renderAll(l.u, b, 512), noErr);
	CHECK(peak(b[0]) <= 1 && peak(b[0]) > 0.9, "peak %g", peak(b[0]));
	CHECK(finite(b[0]));
	/* below the limit it only delays */
	CHECK_EQ(setParameter(l.u, kLimiterParam_PreGain, 0), noErr);
	CHECK_EQ(AudioUnitReset(l.u, kAudioUnitScope_Global, 0), noErr);
	l.feed(sines(1000, 0.5));
	CHECK_EQ(renderAll(l.u, b, 512, 48000), noErr);
	const int lag = lrint(latency * kRate);
	for (int i = lag; i < 48000; i += 4999)
		CHECK_NEAR(b[0][i], 0.5 * sine(1000, 48000 + i - lag), 1e-4);

	Unit d('aufx', 'dcmp');
	d.formats(2, 2);
	d.initialize();
	CHECK_NEAR(dB(gainAt(d, 1000)), 0, 0.3);	/* -20 dB, at the threshold */
	CHECK_EQ(setParameter(d.u, kDynamicsProcessorParam_Threshold, -40), noErr);
	const double squeezed = dB(gainAt(d, 1000));
	CHECK(squeezed < -10 && squeezed > -20.5, "%g dB", squeezed);
	CHECK(parameter(d.u, kDynamicsProcessorParam_CompressionAmount) > 10);
	CHECK_NEAR(parameter(d.u, kDynamicsProcessorParam_InputAmplitude), -20, 0.5);
	CHECK_NEAR(parameter(d.u, kDynamicsProcessorParam_OutputAmplitude), -20 + squeezed, 1.5);
	CHECK_EQ(setParameter(d.u, kDynamicsProcessorParam_MasterGain, 10), noErr);
	CHECK_NEAR(dB(gainAt(d, 1000)), squeezed + 10, 0.2);
	CHECK_EQ(setParameter(d.u, kDynamicsProcessorParam_MasterGain, 0), noErr);
	CHECK_EQ(setParameter(d.u, kDynamicsProcessorParam_Threshold, 0), noErr);
	CHECK_EQ(setParameter(d.u, kDynamicsProcessorParam_ExpansionThreshold, -10), noErr);
	CHECK(dB(gainAt(d, 1000)) < -8);

	/* the bands add up to the input when nothing is compressed */
	Unit m('aufx', 'mcmp');
	m.formats(2, 2);
	for (int i = 0; i < 4; i++)
		CHECK_EQ(setParameter(m.u, kMultibandCompressorParam_Threshold1 + i, 0), noErr);
	m.initialize();
	CHECK_NEAR(dB(gainAt(m, 30)), 0, 1);
	CHECK_NEAR(dB(gainAt(m, 350)), 0, 1);
	CHECK_NEAR(dB(gainAt(m, 10000)), 0, 1);
	CHECK_EQ(setParameter(m.u, kMultibandCompressorParam_Threshold1 + 3, -60), noErr);
	CHECK(dB(gainAt(m, 10000)) < -20);
	CHECK_NEAR(dB(gainAt(m, 30)), 0, 1);
}

static void distortion(void)
{
	Unit u('aufx', 'dist');
	u.formats(2, 2);
	u.initialize();
	CHECK_EQ(setParameter(u.u, kDistortionParam_FinalMix, 0), noErr);
	CHECK_NEAR(gainAt(u, 1000), 1, 1e-3);
	/* only the cubic term: a third harmonic appears */
	CHECK_EQ(setParameter(u.u, kDistortionParam_FinalMix, 100), noErr);
	CHECK_EQ(setParameter(u.u, kDistortionParam_DelayMix, 0), noErr);
	CHECK_EQ(setParameter(u.u, kDistortionParam_DecimationMix, 0), noErr);
	CHECK_EQ(setParameter(u.u, kDistortionParam_LinearTerm, 0), noErr);
	CHECK_EQ(setParameter(u.u, kDistortionParam_CubicTerm, 10), noErr);
	CHECK_EQ(setParameter(u.u, kDistortionParam_PolynomialMix, 100), noErr);
	CHECK_EQ(setParameter(u.u, kDistortionParam_SoftClipGain, -20), noErr);
	u.feed(sines(1000, 0.5));
	Buffers b(2, 48000);
	CHECK_EQ(renderAll(u.u, b, 512, 1e6), noErr);
	const double cubed = 10 * 0.125 * 0.1;	/* a^3 (3/4 sin x - 1/4 sin 3x) */
	CHECK_NEAR(tone(b[0], 1000, kRate), cubed * 0.75, 0.003);
	CHECK_NEAR(tone(b[0], 3000, kRate), cubed * 0.25, 0.003);
	/* ring modulation moves the tone to the sum and the difference */
	CHECK_EQ(setParameter(u.u, kDistortionParam_PolynomialMix, 0), noErr);
	CHECK_EQ(setParameter(u.u, kDistortionParam_RingModMix, 100), noErr);
	CHECK_EQ(setParameter(u.u, kDistortionParam_RingModBalance, 0), noErr);
	CHECK_EQ(renderAll(u.u, b, 512, 2e6), noErr);
	CHECK_NEAR(tone(b[0], 1100, kRate), 0.025, 0.001);
	CHECK_NEAR(tone(b[0], 900, kRate), 0.025, 0.001);
	CHECK(tone(b[0], 1000, kRate) < 0.001);
}

static void reverbs(void)
{
	/* noise that stops, and how far the level falls afterwards */
	for (OSType subtype : { OSType('rvb2'), OSType('mrev') })
	{
		Unit u('aufx', subtype);
		u.formats(2, 2);
		UInt32 seed = 1;
		u.feed([&](UInt32, Float64 t) { seed = seed * 1664525 + 1013904223; return t < 48000 ? Float32(seed) / 4294967296.f * 0.4f - 0.2f : 0.f; });
		if (subtype == 'rvb2')
		{
			CHECK_EQ(setParameter(u.u, kReverb2Param_DecayTimeAt0Hz, 1), noErr);
			CHECK_EQ(setParameter(u.u, kReverb2Param_DecayTimeAtNyquist, 1), noErr);
			CHECK_NEAR(property<Float64>(u.u, kAudioUnitProperty_TailTime, kAudioUnitScope_Global), 1, 0.01);
		}
		u.initialize();
		Buffers b(2, 48000 * 3);
		CHECK_EQ(renderAll(u.u, b, 512), noErr);
		CHECK(finite(b[0]) && finite(b[1]));
		const double loud = rms(b[0], 24000, 48000), early = rms(b[0], 52800, 57600), late = rms(b[0], 76800, 81600);
		CHECK(loud > 0.02 && loud < 0.8, "level %g", loud);
		CHECK(early > late && late > 0);
		if (subtype == 'rvb2')
			CHECK(std::fabs(dB(early / late) - 30) < 6, "fell %g dB in half a second", dB(early / late));
		CHECK(peak(b[0], 48000 * 3 - 4800) < 0.02);
		double cross = 0;
		for (int i = 24000; i < 48000; i++)
			cross += b[0][i] * b[1][i];
		CHECK(std::fabs(cross / 24000 / (loud * loud)) < 0.7);
		CHECK_EQ(setParameter(u.u, 0, 0), noErr);	/* dry */
		CHECK_EQ(renderAll(u.u, b, 512, 1e6), noErr);
		CHECK_NEAR(rms(b[0]), 0, 1e-6);
	}
}

/* Rendering in small and uneven slices gives what one large slice gives */
static void slices(void)
{
	for (const Name& n : kAll)
	{
		std::vector<Float32> result[2];
		for (int pass = 0; pass < 2; pass++)
		{
			Unit u(n.type, n.subtype);
			u.formats(2, 2);
			if (n.subtype == 'mxmx')
				CHECK_EQ(setParameter(u.u, kMatrixMixerParam_Volume, 1, kAudioUnitScope_Global, 0), noErr);
			CHECK_EQ(setProperty<UInt32>(u.u, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, 4096), noErr);
			u.feed([](UInt32 c, Float64 t) { return Float32(0.3 * sine(440 * (c + 1), t) + 0.3 * sine(3100, t)); });
			u.initialize();
			Buffers b(2, 12288);
			if (pass == 0)
				CHECK_EQ(renderAll(u.u, b, 4096), noErr);
			else
				CHECK_EQ(renderAll(u.u, b, 333), noErr);
			result[pass] = b[0];
		}
		Float32 worst = 0;
		for (size_t i = 0; i < result[0].size(); i++)
			worst = std::max(worst, std::fabs(result[0][i] - result[1][i]));
		const char name[] = { char(n.subtype >> 24), char(n.subtype >> 16), char(n.subtype >> 8), char(n.subtype), 0 };
		CHECK(worst < 1e-3, "%s differs by %g", name, worst);
		CHECK(peak(result[0]) > 0.01, "%s is silent", name);
	}
}

static void validation(void)
{
	for (const Name& n : kAll)
	{
		AudioComponentDescription desc = { n.type, n.subtype, kAudioUnitManufacturer_Apple, 0, 0 };
		AudioComponentValidationResult result = kAudioComponentValidationResult_Unknown;
		CHECK_EQ(AudioComponentValidate(AudioComponentFindNext(NULL, &desc), NULL, &result), noErr);
		const char name[] = { char(n.subtype >> 24), char(n.subtype >> 16), char(n.subtype >> 8), char(n.subtype), 0 };
		CHECK(result == kAudioComponentValidationResult_Passed, "%s: %u", name, result);
	}
}

int main(void)
{
	CASE(parameters);
	CASE(state);
	CASE(presets);
	CASE(converter);
	CASE(varispeed);
	CASE(timePitch);
	CASE(stereoAndMultiChannelMixer);
	CASE(matrixMixer);
	CASE(mergerAndSplitters);
	CASE(filters);
	CASE(equalizers);
	CASE(delay);
	CASE(dynamics);
	CASE(distortion);
	CASE(reverbs);
	CASE(slices);
	CASE(validation);
	return CHECK_DONE();
}
