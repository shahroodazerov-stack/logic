/*
This file is part of Darling.

Copyright (C) 2020 Lubos Dolezel

Darling is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

Darling is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Darling.  If not, see <http://www.gnu.org/licenses/>.
*/

// Effects: filters and equalizers, delay, dynamics, distortion and reverberation.
#include "UnitSupport.h"
#include <memory>

#pragma GCC visibility push(hidden)

typedef TableUnit<AUEffectBase> EffectUnit;

// MARK: Second order sections

// Coefficients after the well-known Audio EQ Cookbook by Robert Bristow-Johnson
struct Section
{
	double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;

	static Section make(double b0, double b1, double b2, double a0, double a1, double a2) { return { b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0 }; }
	static double omega(double f, double rate) { return 2 * M_PI * std::max(1e-6, std::min(f / rate, 0.4999)); }

	static Section lowPass(double f, double q, double rate)
	{
		const double w = omega(f, rate), c = std::cos(w), alpha = std::sin(w) / (2 * q);
		return make((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + alpha, -2 * c, 1 - alpha);
	}
	static Section highPass(double f, double q, double rate)
	{
		const double w = omega(f, rate), c = std::cos(w), alpha = std::sin(w) / (2 * q);
		return make((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + alpha, -2 * c, 1 - alpha);
	}
	static double octavesToAlpha(double w, double octaves) { return std::sin(w) * std::sinh(std::log(2.0) / 2 * octaves * w / std::sin(w)); }
	static Section bandPass(double f, double octaves, double rate)
	{
		const double w = omega(f, rate), c = std::cos(w), alpha = octavesToAlpha(w, octaves);
		return make(alpha, 0, -alpha, 1 + alpha, -2 * c, 1 - alpha);
	}
	static Section bandStop(double f, double octaves, double rate)
	{
		const double w = omega(f, rate), c = std::cos(w), alpha = octavesToAlpha(w, octaves);
		return make(1, -2 * c, 1, 1 + alpha, -2 * c, 1 - alpha);
	}
	static Section peak(double f, double alpha, double dB, double rate)
	{
		const double w = omega(f, rate), c = std::cos(w), a = std::pow(10.0, dB / 40);
		return make(1 + alpha * a, -2 * c, 1 - alpha * a, 1 + alpha / a, -2 * c, 1 - alpha / a);
	}
	static Section peakQ(double f, double q, double dB, double rate) { return peak(f, std::sin(omega(f, rate)) / (2 * q), dB, rate); }
	static Section peakOctaves(double f, double octaves, double dB, double rate) { return peak(f, octavesToAlpha(omega(f, rate), octaves), dB, rate); }
	static Section shelf(bool high, double f, double slope, double dB, double rate)
	{
		const double w = omega(f, rate), a = std::pow(10.0, dB / 40), s = high ? -1 : 1, c = std::cos(w) * s;
		const double alpha = std::sin(w) / 2 * std::sqrt((a + 1 / a) * (1 / slope - 1) + 2), r = 2 * std::sqrt(a) * alpha;
		return make(a * ((a + 1) - (a - 1) * c + r), s * 2 * a * ((a - 1) - (a + 1) * c), a * ((a + 1) - (a - 1) * c - r),
			(a + 1) + (a - 1) * c + r, s * -2 * ((a - 1) + (a + 1) * c), (a + 1) + (a - 1) * c - r);
	}
};

// Its memory, for one channel
struct SectionState
{
	double z1 = 0, z2 = 0;
	void process(const Section& s, const Float32* in, Float32* out, UInt32 frames, UInt32 stride)
	{
		double a = z1, b = z2;
		for (UInt32 i = 0; i < frames; i++)
		{
			const double x = in[i * stride], y = s.b0 * x + a;
			a = s.b1 * x - s.a1 * y + b;
			b = s.b2 * x - s.a2 * y;
			out[i * stride] = y;
		}
		z1 = std::fabs(a) < 1e-20 ? 0 : a;
		z2 = std::fabs(b) < 1e-20 ? 0 : b;
	}
};

// A chain of sections, the same for every channel
class FilterUnit : public EffectUnit
{
public:
	FilterUnit(AudioComponentInstance instance, const std::vector<ParamSpec>& params, UInt32 sections) : EffectUnit(params, kNoPresets, instance), m_sections(sections)
	{
		SetParamHasSampleRateDependency(true);
	}
	OSStatus Initialize() override
	{
		m_states.assign(size_t(m_sections) * GetNumberOfChannels(), SectionState());
		m_design.assign(m_sections, Section());
		return EffectUnit::Initialize();
	}
	OSStatus Reset(AudioUnitScope scope, AudioUnitElement element) override
	{
		std::fill(m_states.begin(), m_states.end(), SectionState());
		return EffectUnit::Reset(scope, element);
	}
	bool SupportsTail() override { return true; }
	Float64 GetTailTime() override { return 0.1; }

	OSStatus ProcessBufferLists(AudioUnitRenderActionFlags& flags, const AudioBufferList& in, AudioBufferList& out, UInt32 frames) override
	{
		const UInt32 used = design(m_design.data());
		for (UInt32 c = 0; c < in.mNumberBuffers; c++)
		{
			const Float32* from = (const Float32*) in.mBuffers[c].mData;
			Float32* to = (Float32*) out.mBuffers[c].mData;
			if (!used && from != to)
				memcpy(to, from, frames * 4);
			for (UInt32 s = 0; s < used; s++, from = to)
				m_states[c * m_sections + s].process(m_design[s], from, to, frames, 1);
		}
		flags &= ~kAudioUnitRenderAction_OutputIsSilence;
		return noErr;
	}
protected:
	// Fills in the sections for the present parameters, returns their number
	virtual UInt32 design(Section* sections) = 0;
	void setSections(UInt32 count) { m_sections = count; }
	Float64 rate() { return GetSampleRate(); }
private:
	UInt32 m_sections;
	std::vector<Section> m_design;
	std::vector<SectionState> m_states;
};

enum { Hz = kAudioUnitParameterUnit_Hertz, dB = kAudioUnitParameterUnit_Decibels, Seconds = kAudioUnitParameterUnit_Seconds,
	Percent = kAudioUnitParameterUnit_Percent, Linear = kAudioUnitParameterUnit_LinearGain, Generic = kAudioUnitParameterUnit_Generic,
	Log = kAudioUnitParameterFlag_DisplayLogarithmic };

#define FILTER_UNIT(name, params, sections, body) \
	class name : public FilterUnit { \
	public: name(AudioComponentInstance instance) : FilterUnit(instance, params, sections) {} \
	protected: UInt32 design(Section* s) override body };

static const std::vector<ParamSpec> kLowPassParams = {
	{ kLowPassParam_CutoffFrequency, "cutoff frequency", Hz, 10, kNyquist, 6900, Log },
	{ kLowPassParam_Resonance, "resonance", dB, -20, 40, 0 },
};
// the resonance is the gain at the cutoff frequency, compared with that of a Butterworth filter
static double resonanceQ(double dB) { return M_SQRT1_2 * std::pow(10.0, dB / 20); }
FILTER_UNIT(LowPassUnit, kLowPassParams, 1, { s[0] = Section::lowPass(param(kLowPassParam_CutoffFrequency), resonanceQ(param(kLowPassParam_Resonance)), rate()); return 1; })

static const std::vector<ParamSpec> kHighPassParams = {
	{ kHipassParam_CutoffFrequency, "cutoff frequency", Hz, 10, kNyquist, 6900, Log },
	{ kHipassParam_Resonance, "resonance", dB, -20, 40, 0 },
};
FILTER_UNIT(HighPassUnit, kHighPassParams, 1, { s[0] = Section::highPass(param(kHipassParam_CutoffFrequency), resonanceQ(param(kHipassParam_Resonance)), rate()); return 1; })

static const std::vector<ParamSpec> kBandPassParams = {
	{ kBandpassParam_CenterFrequency, "center frequency", Hz, 20, kNyquist, 5000, Log },
	{ kBandpassParam_Bandwidth, "bandwidth", kAudioUnitParameterUnit_Cents, 100, 12000, 600 },
};
FILTER_UNIT(BandPassUnit, kBandPassParams, 1, { s[0] = Section::bandPass(param(kBandpassParam_CenterFrequency), param(kBandpassParam_Bandwidth) / 1200, rate()); return 1; })

static const std::vector<ParamSpec> kHighShelfParams = {
	{ kHighShelfParam_CutOffFrequency, "cutoff frequency", Hz, 10000, kNyquist, 10000, Log },
	{ kHighShelfParam_Gain, "gain", dB, -40, 40, 0 },
};
FILTER_UNIT(HighShelfUnit, kHighShelfParams, 1, { s[0] = Section::shelf(true, param(kHighShelfParam_CutOffFrequency), 1, param(kHighShelfParam_Gain), rate()); return 1; })

static const std::vector<ParamSpec> kLowShelfParams = {
	{ kAULowShelfParam_CutoffFrequency, "cutoff frequency", Hz, 10, 200, 80, Log },
	{ kAULowShelfParam_Gain, "gain", dB, -40, 40, 0 },
};
FILTER_UNIT(LowShelfUnit, kLowShelfParams, 1, { s[0] = Section::shelf(false, param(kAULowShelfParam_CutoffFrequency), 1, param(kAULowShelfParam_Gain), rate()); return 1; })

static const std::vector<ParamSpec> kParametricParams = {
	{ kParametricEQParam_CenterFreq, "center frequency", Hz, 20, kNyquist, 2000, Log },
	{ kParametricEQParam_Q, "Q", Generic, 0.1, 20, 1 },
	{ kParametricEQParam_Gain, "gain", dB, -20, 20, 0 },
};
FILTER_UNIT(ParametricEQUnit, kParametricParams, 1, { s[0] = Section::peakQ(param(kParametricEQParam_CenterFreq), param(kParametricEQParam_Q), param(kParametricEQParam_Gain), rate()); return 1; })

// MARK: GraphicEQ

static const Float32 kThirds[31] = { 20, 25, 31.5, 40, 50, 63, 80, 100, 125, 160, 200, 250, 315, 400, 500, 630, 800, 1000, 1250, 1600, 2000, 2500, 3150, 4000, 5000, 6300, 8000, 10000, 12500, 16000, 20000 };
static const char* const kThirdNames[31] = { "20 Hz", "25 Hz", "31.5 Hz", "40 Hz", "50 Hz", "63 Hz", "80 Hz", "100 Hz", "125 Hz", "160 Hz", "200 Hz", "250 Hz", "315 Hz", "400 Hz", "500 Hz", "630 Hz", "800 Hz",
	"1 kHz", "1.25 kHz", "1.6 kHz", "2 kHz", "2.5 kHz", "3.15 kHz", "4 kHz", "5 kHz", "6.3 kHz", "8 kHz", "10 kHz", "12.5 kHz", "16 kHz", "20 kHz" };

static const std::vector<ParamSpec>& graphicParams()
{
	static const std::vector<ParamSpec> specs = [] {
		std::vector<ParamSpec> v;
		for (UInt32 i = 0; i < 31; i++)
			v.push_back({ i, kThirdNames[i], dB, -20, 20, 0 });
		v.push_back({ kGraphicEQParam_NumberOfBands, "number of bands", kAudioUnitParameterUnit_Indexed, 0, 1, 1, 0, { "10 bands", "31 bands" } });
		return v;
	}();
	return specs;
}

// 31 bands a third of an octave apart, or ten that are an octave apart
class GraphicEQUnit : public FilterUnit
{
public:
	GraphicEQUnit(AudioComponentInstance instance) : FilterUnit(instance, graphicParams(), 31) {}
	OSStatus GetParameterList(AudioUnitScope scope, AudioUnitParameterID* list, UInt32& count) override
	{
		if (scope != kAudioUnitScope_Global)
			return FilterUnit::GetParameterList(scope, list, count);
		const UInt32 n = bands();
		for (UInt32 i = 0; list && i <= n; i++)
			list[i] = i < n ? i : UInt32(kGraphicEQParam_NumberOfBands);
		count = n + 1;
		return noErr;
	}
	OSStatus GetParameterInfo(AudioUnitScope scope, AudioUnitParameterID id, AudioUnitParameterInfo& info) override
	{
		OSStatus status = FilterUnit::GetParameterInfo(scope, id, info);
		if (status == noErr && id < 31 && bands() == 10)
		{
			if (id >= 10)
				return kAudioUnitErr_InvalidParameter;
			CFRelease(info.cfNameString);
			info.cfNameString = makeString(kThirdNames[2 + 3 * id]);
			CFStringGetCString(info.cfNameString, info.name, sizeof(info.name), kCFStringEncodingUTF8);
		}
		return status;
	}
	OSStatus SetParameter(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, AudioUnitParameterValue value, UInt32 offset) override
	{
		const UInt32 before = bands();
		OSStatus status = FilterUnit::SetParameter(id, scope, element, value, offset);
		if (status == noErr && before != bands())
			PropertyChanged(kAudioUnitProperty_ParameterList, kAudioUnitScope_Global, 0);
		return status;
	}
protected:
	UInt32 bands() { return param(kGraphicEQParam_NumberOfBands) >= 0.5f ? 31 : 10; }
	UInt32 design(Section* s) override
	{
		const UInt32 n = bands();
		for (UInt32 i = 0; i < n; i++)
		{
			const Float32 f = kThirds[n == 10 ? 2 + 3 * i : i], gain = param(i);
			s[i] = gain == 0 || f >= rate() / 2 ? Section() : Section::peakOctaves(f, n == 10 ? 1 : 1 / 3., gain, rate());
		}
		return n;
	}
};

// MARK: NBandEQ

enum { kMaxBands = 16, kDefaultBands = 8 };
static const std::vector<ParamSpec>& nBandParams()
{
	static const std::vector<ParamSpec> specs = [] {
		std::vector<ParamSpec> v = { { kAUNBandEQParam_GlobalGain, "global gain", dB, -96, 24, 0 } };
		for (UInt32 i = 0; i < kMaxBands; i++)
		{
			v.push_back({ kAUNBandEQParam_BypassBand + i, "bypass", kAudioUnitParameterUnit_Boolean, 0, 1, 1 });
			v.push_back({ kAUNBandEQParam_FilterType + i, "filter type", kAudioUnitParameterUnit_Indexed, 0, kNumAUNBandEQFilterTypes - 1, 0, 0,
				{ "Parametric", "Butterworth Low Pass", "Butterworth High Pass", "Resonant Low Pass", "Resonant High Pass", "Band Pass", "Band Stop", "Low Shelf", "High Shelf", "Resonant Low Shelf", "Resonant High Shelf" } });
			v.push_back({ kAUNBandEQParam_Frequency + i, "frequency", Hz, 20, kNyquist, 1000, Log });
			v.push_back({ kAUNBandEQParam_Gain + i, "gain", dB, -96, 24, 0 });
			v.push_back({ kAUNBandEQParam_Bandwidth + i, "bandwidth", kAudioUnitParameterUnit_Octaves, 0.05, 5, 0.5 });
		}
		return v;
	}();
	return specs;
}

class NBandEQUnit : public FilterUnit
{
public:
	NBandEQUnit(AudioComponentInstance instance) : FilterUnit(instance, nBandParams(), kMaxBands) {}

	OSStatus GetPropertyInfo(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, UInt32& size, Boolean& writable) override
	{
		if (id != kAUNBandEQProperty_NumberOfBands && id != kAUNBandEQProperty_MaxNumberOfBands && id != kAUNBandEQProperty_BiquadCoefficients)
			return FilterUnit::GetPropertyInfo(id, scope, element, size, writable);
		if (scope != kAudioUnitScope_Global)
			return kAudioUnitErr_InvalidScope;
		size = id == kAUNBandEQProperty_BiquadCoefficients ? 5 * sizeof(Float64) * m_bands : sizeof(UInt32);
		writable = id == kAUNBandEQProperty_NumberOfBands;
		return noErr;
	}
	OSStatus GetProperty(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, void* data) override
	{
		switch (id)
		{
			case kAUNBandEQProperty_NumberOfBands:
				*(UInt32*) data = m_bands;
				return noErr;
			case kAUNBandEQProperty_MaxNumberOfBands:
				*(UInt32*) data = kMaxBands;
				return noErr;
			case kAUNBandEQProperty_BiquadCoefficients:
			{
				Float64* out = (Float64*) data;
				for (UInt32 i = 0; i < m_bands; i++, out += 5)
				{
					const Section s = band(i);
					out[0] = s.b0, out[1] = s.b1, out[2] = s.b2, out[3] = s.a1, out[4] = s.a2;
				}
				return noErr;
			}
		}
		return FilterUnit::GetProperty(id, scope, element, data);
	}
	OSStatus SetProperty(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, const void* data, UInt32 size) override
	{
		if (id == kAUNBandEQProperty_MaxNumberOfBands || id == kAUNBandEQProperty_BiquadCoefficients)
			return kAudioUnitErr_PropertyNotWritable;
		if (id != kAUNBandEQProperty_NumberOfBands)
			return FilterUnit::SetProperty(id, scope, element, data, size);
		if (size != sizeof(UInt32) || !*(const UInt32*) data || *(const UInt32*) data > kMaxBands)
			return kAudioUnitErr_InvalidPropertyValue;
		if (IsInitialized())
			return kAudioUnitErr_Initialized;
		m_bands = *(const UInt32*) data;
		PropertyChanged(id, scope, element);
		PropertyChanged(kAudioUnitProperty_ParameterList, kAudioUnitScope_Global, 0);
		return noErr;
	}
	OSStatus GetParameterList(AudioUnitScope scope, AudioUnitParameterID* list, UInt32& count) override
	{
		if (scope != kAudioUnitScope_Global)
			return FilterUnit::GetParameterList(scope, list, count);
		count = 1 + 5 * m_bands;
		if (list)
		{
			*list++ = kAUNBandEQParam_GlobalGain;
			for (AudioUnitParameterID first : { kAUNBandEQParam_BypassBand, kAUNBandEQParam_FilterType, kAUNBandEQParam_Frequency, kAUNBandEQParam_Gain, kAUNBandEQParam_Bandwidth })
				for (UInt32 i = 0; i < m_bands; i++)
					*list++ = first + i;
		}
		return noErr;
	}
	OSStatus SaveState(CFPropertyListRef* out) override
	{
		OSStatus status = FilterUnit::SaveState(out);
		if (status == noErr)
		{
			CFNumberRef n = CFNumberCreate(nullptr, kCFNumberSInt32Type, &m_bands);
			CFDictionarySetValue((CFMutableDictionaryRef) *out, CFSTR("number of bands"), n);
			CFRelease(n);
		}
		return status;
	}
	OSStatus RestoreState(CFPropertyListRef in) override
	{
		OSStatus status = FilterUnit::RestoreState(in);
		if (status != noErr)
			return status;
		CFNumberRef n = (CFNumberRef) CFDictionaryGetValue((CFDictionaryRef) in, CFSTR("number of bands"));
		SInt32 count = 0;
		if (n && CFGetTypeID(n) == CFNumberGetTypeID() && CFNumberGetValue(n, kCFNumberSInt32Type, &count) && count > 0 && count <= kMaxBands)
			m_bands = count;
		return noErr;
	}
protected:
	UInt32 design(Section* s) override
	{
		for (UInt32 i = 0; i < m_bands; i++)
			s[i] = band(i);
		const Float32 gain = fromDB(param(kAUNBandEQParam_GlobalGain));
		s[0].b0 *= gain, s[0].b1 *= gain, s[0].b2 *= gain;
		return m_bands;
	}
	Section band(UInt32 i)
	{
		if (param(kAUNBandEQParam_BypassBand + i) >= 0.5f)
			return Section();
		const double f = param(kAUNBandEQParam_Frequency + i), gain = param(kAUNBandEQParam_Gain + i), octaves = param(kAUNBandEQParam_Bandwidth + i);
		// a shelf's bandwidth is that of its slope: steeper when narrow
		const double slope = std::min(1.0, 1 / octaves);
		switch (int(param(kAUNBandEQParam_FilterType + i) + 0.5f))
		{
			case kAUNBandEQFilterType_2ndOrderButterworthLowPass: return Section::lowPass(f, M_SQRT1_2, rate());
			case kAUNBandEQFilterType_2ndOrderButterworthHighPass: return Section::highPass(f, M_SQRT1_2, rate());
			case kAUNBandEQFilterType_ResonantLowPass: return Section::lowPass(f, quality(octaves), rate());
			case kAUNBandEQFilterType_ResonantHighPass: return Section::highPass(f, quality(octaves), rate());
			case kAUNBandEQFilterType_BandPass: return Section::bandPass(f, octaves, rate());
			case kAUNBandEQFilterType_BandStop: return Section::bandStop(f, octaves, rate());
			case kAUNBandEQFilterType_LowShelf: return Section::shelf(false, f, 1, gain, rate());
			case kAUNBandEQFilterType_HighShelf: return Section::shelf(true, f, 1, gain, rate());
			case kAUNBandEQFilterType_ResonantLowShelf: return Section::shelf(false, f, slope, gain, rate());
			case kAUNBandEQFilterType_ResonantHighShelf: return Section::shelf(true, f, slope, gain, rate());
			default: return Section::peakOctaves(f, octaves, gain, rate());
		}
	}
	static double quality(double octaves) { return 1 / (2 * std::sinh(std::log(2.0) / 2 * octaves)); }
	UInt32 m_bands = kDefaultBands;
};

// MARK: Delay

// A delay line for one channel, with a fractional read position
class DelayLine
{
public:
	void allocate(UInt32 frames)
	{
		UInt32 size = 1;
		while (size < frames + 4)
			size *= 2;
		m_data.assign(size, 0);
		m_write = 0;
	}
	void clear() { std::fill(m_data.begin(), m_data.end(), 0); }
	void write(Float32 v)
	{
		m_data[m_write] = v;
		m_write = (m_write + 1) & (m_data.size() - 1);
	}
	// What was written `delay` samples before the next write; at least 1
	Float32 read(UInt32 delay) const { return m_data[(m_write - delay) & (m_data.size() - 1)]; }
	Float32 read(Float32 delay) const
	{
		const UInt32 whole = UInt32(delay);
		const Float32 a = read(whole), b = read(whole + 1);
		return a + (b - a) * (delay - whole);
	}
private:
	std::vector<Float32> m_data;
	UInt32 m_write = 0;
};

static const std::vector<ParamSpec> kDelayParams = {
	{ kDelayParam_WetDryMix, "dry/wet mix", kAudioUnitParameterUnit_EqualPowerCrossfade, 0, 100, 50 },
	{ kDelayParam_DelayTime, "delay time", Seconds, 0, 2, 1 },
	{ kDelayParam_Feedback, "feedback", Percent, -100, 100, 50 },
	{ kDelayParam_LopassCutoff, "lowpass cutoff frequency", Hz, 10, kNyquist, 15000, Log },
};

class DelayUnit : public EffectUnit
{
public:
	DelayUnit(AudioComponentInstance instance) : EffectUnit(kDelayParams, kNoPresets, instance) { SetParamHasSampleRateDependency(true); }
	bool SupportsTail() override { return true; }
	Float64 GetTailTime() override
	{
		const Float64 time = param(kDelayParam_DelayTime), feedback = std::min(0.999f, std::fabs(param(kDelayParam_Feedback)) / 100);
		// until the repetitions are 60 dB down
		return time * (feedback > 0.001 ? 1 + std::log(0.001) / std::log(feedback) : 1);
	}
	OSStatus SetParameter(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, AudioUnitParameterValue value, UInt32 offset) override
	{
		OSStatus status = EffectUnit::SetParameter(id, scope, element, value, offset);
		if (status == noErr && (id == kDelayParam_DelayTime || id == kDelayParam_Feedback))
			PropertyChanged(kAudioUnitProperty_TailTime, kAudioUnitScope_Global, 0);
		return status;
	}
	OSStatus Initialize() override
	{
		m_channels.resize(GetNumberOfChannels());
		for (Channel& c : m_channels)
			c.line.allocate(UInt32(std::ceil(2 * GetSampleRate())) + 2);
		return EffectUnit::Initialize();
	}
	OSStatus Reset(AudioUnitScope scope, AudioUnitElement element) override
	{
		for (Channel& c : m_channels)
		{
			c.line.clear();
			c.low = 0;
			c.delay = -1;
		}
		return EffectUnit::Reset(scope, element);
	}
	OSStatus ProcessBufferLists(AudioUnitRenderActionFlags& flags, const AudioBufferList& in, AudioBufferList& out, UInt32 frames) override
	{
		const Float32 rate = GetSampleRate(), mix = param(kDelayParam_WetDryMix) / 100, feedback = param(kDelayParam_Feedback) / 100;
		const Float32 cutoff = param(kDelayParam_LopassCutoff), k = cutoff >= rate / 2 ? 1 : 1 - std::exp(-2 * Float32(M_PI) * cutoff / rate);
		const Float32 target = param(kDelayParam_DelayTime) * rate, glide = 1 - std::exp(-1 / (0.02f * rate));
		const Float32 wet = std::sin(mix * Float32(M_PI_2)), dry = std::cos(mix * Float32(M_PI_2));
		for (UInt32 n = 0; n < in.mNumberBuffers; n++)
		{
			Channel& c = m_channels[n];
			const Float32* from = (const Float32*) in.mBuffers[n].mData;
			Float32* to = (Float32*) out.mBuffers[n].mData;
			if (c.delay < 0)
				c.delay = target;
			for (UInt32 i = 0; i < frames; i++)
			{
				// a new time is approached like a tape machine would
				c.delay += (target - c.delay) * glide;
				if (std::fabs(target - c.delay) < 0.01f)
					c.delay = target;
				const Float32 x = from[i], delayed = c.delay < 1 ? x : c.line.read(c.delay);
				c.low += k * (delayed - c.low);
				if (!(std::fabs(c.low) > 1e-15f))
					c.low = 0;
				c.line.write(x + (c.delay < 1 ? 0 : c.low * feedback));
				to[i] = x * dry + (k == 1 ? delayed : c.low) * wet;
			}
		}
		flags &= ~kAudioUnitRenderAction_OutputIsSilence;
		return noErr;
	}
private:
	struct Channel { DelayLine line; Float32 low = 0, delay = -1; };
	std::vector<Channel> m_channels;
};

// MARK: Dynamics

static const std::vector<ParamSpec> kLimiterParams = {
	{ kLimiterParam_AttackTime, "attack time", Seconds, 0.001, 0.03, 0.012 },
	{ kLimiterParam_DecayTime, "decay time", Seconds, 0.001, 0.06, 0.024 },
	{ kLimiterParam_PreGain, "pre-gain", dB, -40, 40, 0 },
};

// Looks ahead by the attack time, so that the gain is down when a peak arrives: nothing
// leaves this unit above 0 dB.
class PeakLimiterUnit : public EffectUnit
{
public:
	PeakLimiterUnit(AudioComponentInstance instance) : EffectUnit(kLimiterParams, kNoPresets, instance) {}
	Float64 GetLatency() override { return lookAhead() / GetSampleRate(); }
	bool SupportsTail() override { return true; }
	OSStatus SetParameter(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, AudioUnitParameterValue value, UInt32 offset) override
	{
		const UInt32 before = lookAhead();
		OSStatus status = EffectUnit::SetParameter(id, scope, element, value, offset);
		if (status == noErr && lookAhead() != before)
			PropertyChanged(kAudioUnitProperty_Latency, kAudioUnitScope_Global, 0);
		return status;
	}
	OSStatus Initialize() override
	{
		const UInt32 longest = UInt32(std::ceil(0.03 * GetSampleRate())) + 1;
		m_lines.resize(GetNumberOfChannels());
		for (DelayLine& l : m_lines)
			l.allocate(longest);
		m_needed.assign(longest, 1);
		return EffectUnit::Initialize();
	}
	OSStatus Reset(AudioUnitScope scope, AudioUnitElement element) override
	{
		for (DelayLine& l : m_lines)
			l.clear();
		std::fill(m_needed.begin(), m_needed.end(), 1);
		m_at = 0;
		m_gain = 1;
		return EffectUnit::Reset(scope, element);
	}
	OSStatus ProcessBufferLists(AudioUnitRenderActionFlags& flags, const AudioBufferList& in, AudioBufferList& out, UInt32 frames) override
	{
		const UInt32 ahead = lookAhead();
		const Float32 pre = fromDB(param(kLimiterParam_PreGain)), release = 1 - std::exp(-1 / Float32(param(kLimiterParam_DecayTime) * GetSampleRate()));
		for (UInt32 i = 0; i < frames; i++)
		{
			Float32 peak = 0;
			for (UInt32 c = 0; c < in.mNumberBuffers; c++)
				peak = std::max(peak, std::fabs(((const Float32*) in.mBuffers[c].mData)[i] * pre));
			// the window holds the gain needed for every sample still under way
			m_needed[m_at] = peak > 1 ? 1 / peak : 1;
			Float32 slope = 0;
			if (m_gain > m_needed[m_at])
				slope = (m_gain - m_needed[m_at]) / ahead;
			if (slope > m_slope)
				m_slope = slope;
			m_gain -= m_slope;
			// recover only while nothing under way needs less
			if (peak > 1)
				m_hold = ahead + 1;
			if (m_hold)
			{
				m_hold--;
				m_floor = std::min(m_floor, m_needed[m_at]);
				if (m_gain <= m_floor)
				{
					m_gain = m_floor;
					m_slope = 0;
				}
			}
			else
			{
				m_slope = 0;
				m_floor = 1;
				m_gain += (1 - m_gain) * release;
			}
			m_at = m_at + 1 == m_needed.size() ? 0 : m_at + 1;
			for (UInt32 c = 0; c < in.mNumberBuffers; c++)
			{
				m_lines[c].write(((const Float32*) in.mBuffers[c].mData)[i] * pre);
				const Float32 v = m_lines[c].read(ahead + 1) * m_gain;
				((Float32*) out.mBuffers[c].mData)[i] = std::max(-1.0f, std::min(1.0f, v));
			}
		}
		flags &= ~kAudioUnitRenderAction_OutputIsSilence;
		return noErr;
	}
private:
	UInt32 lookAhead() { return UInt32(param(kLimiterParam_AttackTime) * GetSampleRate() + 0.5); }
	std::vector<DelayLine> m_lines;
	std::vector<Float32> m_needed;
	UInt32 m_at = 0, m_hold = 0;
	Float32 m_gain = 1, m_slope = 0, m_floor = 1;
};

// The gain computer shared by the compressors: above the threshold the level bends towards
// threshold + headroom and never gets there; below the expansion threshold it falls faster.
struct Dynamics
{
	Float32 envelope = 0, gain = 1;		// in linear terms, gain without the make-up
	Float32 step(Float32 peak, Float32 attack, Float32 release, Float32 threshold, Float32 headRoom, Float32 ratio, Float32 expansion)
	{
		envelope += (peak - envelope) * (peak > envelope ? attack : release);
		if (envelope < 1e-7f)
			envelope = 0;
		const Float32 level = toDB(envelope);
		Float32 change = 0;
		if (level > threshold)
			change = threshold + headRoom * (1 - std::exp(-(level - threshold) / headRoom)) - level;
		else if (level < expansion)
			change = std::max(-120.0f, (level - expansion) * (ratio - 1));
		return gain = fromDB(change);
	}
};

static const std::vector<ParamSpec> kDynamicsParams = {
	{ kDynamicsProcessorParam_Threshold, "threshold", dB, -40, 20, -20 },
	{ kDynamicsProcessorParam_HeadRoom, "headroom", dB, 0.1, 40, 5 },
	{ kDynamicsProcessorParam_ExpansionRatio, "expansion ratio", kAudioUnitParameterUnit_Rate, 1, 50, 2 },
	{ kDynamicsProcessorParam_ExpansionThreshold, "expansion threshold", dB, -120, 0, -100 },
	{ kDynamicsProcessorParam_AttackTime, "attack time", Seconds, 0.0001, 0.2, 0.001 },
	{ kDynamicsProcessorParam_ReleaseTime, "release time", Seconds, 0.01, 3, 0.05 },
	{ kDynamicsProcessorParam_MasterGain, "master gain", dB, -40, 40, 0 },
	{ kDynamicsProcessorParam_CompressionAmount, "compression amount", dB, 0, 40, 0, kMeter },
	{ kDynamicsProcessorParam_InputAmplitude, "input amplitude", dB, -120, 40, -120, kMeter },
	{ kDynamicsProcessorParam_OutputAmplitude, "output amplitude", dB, -120, 40, -120, kMeter },
};

class DynamicsProcessorUnit : public EffectUnit
{
public:
	DynamicsProcessorUnit(AudioComponentInstance instance) : EffectUnit(kDynamicsParams, kNoPresets, instance) {}
	bool SupportsTail() override { return true; }
	OSStatus Reset(AudioUnitScope scope, AudioUnitElement element) override
	{
		m_dynamics = Dynamics();
		m_in = m_out = 0;
		return EffectUnit::Reset(scope, element);
	}
	OSStatus GetParameter(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, AudioUnitParameterValue& value) override
	{
		if (scope == kAudioUnitScope_Global && id == kDynamicsProcessorParam_CompressionAmount)
			value = std::max(0.0f, -toDB(m_dynamics.gain));
		else if (scope == kAudioUnitScope_Global && id == kDynamicsProcessorParam_InputAmplitude)
			value = toDB(m_in);
		else if (scope == kAudioUnitScope_Global && id == kDynamicsProcessorParam_OutputAmplitude)
			value = toDB(m_out);
		else
			return EffectUnit::GetParameter(id, scope, element, value);
		return noErr;
	}
	OSStatus ProcessBufferLists(AudioUnitRenderActionFlags& flags, const AudioBufferList& in, AudioBufferList& out, UInt32 frames) override
	{
		const Float32 rate = GetSampleRate(), attack = 1 - std::exp(-1 / (param(kDynamicsProcessorParam_AttackTime) * rate)),
			release = 1 - std::exp(-1 / (param(kDynamicsProcessorParam_ReleaseTime) * rate)), threshold = param(kDynamicsProcessorParam_Threshold),
			headRoom = param(kDynamicsProcessorParam_HeadRoom), ratio = param(kDynamicsProcessorParam_ExpansionRatio),
			expansion = param(kDynamicsProcessorParam_ExpansionThreshold), master = fromDB(param(kDynamicsProcessorParam_MasterGain));
		Float32 top = 0, topOut = 0;
		for (UInt32 i = 0; i < frames; i++)
		{
			Float32 peak = 0;
			for (UInt32 c = 0; c < in.mNumberBuffers; c++)
				peak = std::max(peak, std::fabs(((const Float32*) in.mBuffers[c].mData)[i]));
			const Float32 gain = m_dynamics.step(peak, attack, release, threshold, headRoom, ratio, expansion) * master;
			top = std::max(top, peak);
			topOut = std::max(topOut, peak * gain);
			for (UInt32 c = 0; c < in.mNumberBuffers; c++)
				((Float32*) out.mBuffers[c].mData)[i] = ((const Float32*) in.mBuffers[c].mData)[i] * gain;
		}
		m_in = top;
		m_out = topOut;
		return noErr;
	}
private:
	Dynamics m_dynamics;
	Float32 m_in = 0, m_out = 0;
};

static const std::vector<ParamSpec>& multibandParams()
{
	static const std::vector<ParamSpec> specs = [] {
		std::vector<ParamSpec> v = {
			{ kMultibandCompressorParam_Pregain, "pre-gain", dB, -40, 40, 0 },
			{ kMultibandCompressorParam_Postgain, "post-gain", dB, -40, 40, 0 },
			{ kMultibandCompressorParam_Crossover1, "crossover 1", Hz, 20, kNyquist, 120, Log },
			{ kMultibandCompressorParam_Crossover2, "crossover 2", Hz, 20, kNyquist, 700, Log },
			{ kMultibandCompressorParam_Crossover3, "crossover 3", Hz, 20, kNyquist, 3000, Log },
			{ kMultibandCompressorParam_AttackTime, "attack time", Seconds, 0.001, 0.2, 0.08 },
			{ kMultibandCompressorParam_ReleaseTime, "release time", Seconds, 0.01, 3, 0.12 },
		};
		static const char* const names[6][4] = { { "threshold 1", "threshold 2", "threshold 3", "threshold 4" }, { "headroom 1", "headroom 2", "headroom 3", "headroom 4" },
			{ "EQ 1", "EQ 2", "EQ 3", "EQ 4" }, { "compression 1", "compression 2", "compression 3", "compression 4" },
			{ "input 1", "input 2", "input 3", "input 4" }, { "output 1", "output 2", "output 3", "output 4" } };
		for (UInt32 b = 0; b < 4; b++)
		{
			v.push_back({ kMultibandCompressorParam_Threshold1 + b, names[0][b], dB, -100, 0, -22 });
			v.push_back({ kMultibandCompressorParam_Headroom1 + b, names[1][b], dB, 0.1, 40, 5 });
			v.push_back({ kMultibandCompressorParam_EQ1 + b, names[2][b], dB, -20, 20, 0 });
			v.push_back({ kMultibandCompressorParam_CompressionAmount1 + b * 1000, names[3][b], dB, 0, 40, 0, kMeter });
			v.push_back({ kMultibandCompressorParam_InputAmplitude1 + b * 1000, names[4][b], dB, -120, 40, -120, kMeter });
			v.push_back({ kMultibandCompressorParam_OutputAmplitude1 + b * 1000, names[5][b], dB, -120, 40, -120, kMeter });
		}
		return v;
	}();
	return specs;
}

class MultiBandCompressorUnit : public EffectUnit
{
public:
	MultiBandCompressorUnit(AudioComponentInstance instance) : EffectUnit(multibandParams(), kNoPresets, instance) {}
	bool SupportsTail() override { return true; }
	OSStatus Initialize() override
	{
		m_states.assign(GetNumberOfChannels(), Splitter());
		m_bands.assign(size_t(GetNumberOfChannels()) * 4 * GetMaxFramesPerSlice(), 0);
		return EffectUnit::Initialize();
	}
	OSStatus Reset(AudioUnitScope scope, AudioUnitElement element) override
	{
		std::fill(m_states.begin(), m_states.end(), Splitter());
		for (Dynamics& d : m_dynamics)
			d = Dynamics();
		return EffectUnit::Reset(scope, element);
	}
	OSStatus GetParameter(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, AudioUnitParameterValue& value) override
	{
		if (scope != kAudioUnitScope_Global || id < 1000 || id % 1000 || id > 12000)
			return EffectUnit::GetParameter(id, scope, element, value);
		const UInt32 band = (id / 1000 - 1) % 4, kind = (id / 1000 - 1) / 4;
		value = kind == 0 ? std::max(0.0f, -toDB(m_dynamics[band].gain)) : toDB(kind == 1 ? m_in[band] : m_out[band]);
		return noErr;
	}
	OSStatus ProcessBufferLists(AudioUnitRenderActionFlags& flags, const AudioBufferList& in, AudioBufferList& out, UInt32 frames) override
	{
		const Float64 rate = GetSampleRate();
		const Float32 pre = fromDB(param(kMultibandCompressorParam_Pregain)), post = fromDB(param(kMultibandCompressorParam_Postgain));
		const Float32 attack = 1 - std::exp(-1 / (param(kMultibandCompressorParam_AttackTime) * rate)), release = 1 - std::exp(-1 / (param(kMultibandCompressorParam_ReleaseTime) * rate));
		Section low[3], high[3];
		for (int x = 0; x < 3; x++)
		{
			const Float32 f = param(kMultibandCompressorParam_Crossover1 + x);
			low[x] = Section::lowPass(f, M_SQRT1_2, rate);
			high[x] = Section::highPass(f, M_SQRT1_2, rate);
		}
		const UInt32 stride = GetMaxFramesPerSlice();
		for (UInt32 c = 0; c < in.mNumberBuffers; c++)
		{
			// fourth order Linkwitz-Riley crossovers, one after the other
			Float32* band[4];
			for (int b = 0; b < 4; b++)
				band[b] = &m_bands[(c * 4 + b) * stride];
			const Float32* from = (const Float32*) in.mBuffers[c].mData;
			for (UInt32 i = 0; i < frames; i++)
				band[3][i] = from[i] * pre;
			for (int x = 0; x < 3; x++)
			{
				SectionState* s = m_states[c].state[x];
				s[0].process(low[x], band[3], band[x], frames, 1);
				s[1].process(low[x], band[x], band[x], frames, 1);
				s[2].process(high[x], band[3], band[3], frames, 1);
				s[3].process(high[x], band[3], band[3], frames, 1);
			}
		}
		for (UInt32 c = 0; c < out.mNumberBuffers; c++)
			memset(out.mBuffers[c].mData, 0, frames * 4);
		for (int b = 0; b < 4; b++)
		{
			const Float32 threshold = param(kMultibandCompressorParam_Threshold1 + b), headRoom = param(kMultibandCompressorParam_Headroom1 + b),
				eq = fromDB(param(kMultibandCompressorParam_EQ1 + b)) * post;
			m_in[b] = m_out[b] = 0;
			for (UInt32 i = 0; i < frames; i++)
			{
				Float32 peak = 0;
				for (UInt32 c = 0; c < out.mNumberBuffers; c++)
					peak = std::max(peak, std::fabs(m_bands[(c * 4 + b) * stride + i]));
				const Float32 gain = m_dynamics[b].step(peak, attack, release, threshold, headRoom, 1, -120) * eq;
				m_in[b] = std::max(m_in[b], peak);
				m_out[b] = std::max(m_out[b], peak * gain);
				for (UInt32 c = 0; c < out.mNumberBuffers; c++)
					((Float32*) out.mBuffers[c].mData)[i] += m_bands[(c * 4 + b) * stride + i] * gain;
			}
		}
		flags &= ~kAudioUnitRenderAction_OutputIsSilence;
		return noErr;
	}
private:
	struct Splitter { SectionState state[3][4]; };
	std::vector<Splitter> m_states;
	std::vector<Float32> m_bands;
	Dynamics m_dynamics[4];
	Float32 m_in[4] = {}, m_out[4] = {};
};

// MARK: Distortion

static const std::vector<ParamSpec> kDistortionParams = {
	{ kDistortionParam_Delay, "delay", kAudioUnitParameterUnit_Milliseconds, 0.1, 500, 0.1 },
	{ kDistortionParam_Decay, "decay", kAudioUnitParameterUnit_Rate, 0.1, 50, 1 },
	{ kDistortionParam_DelayMix, "delay mix", Percent, 0, 100, 50 },
	{ kDistortionParam_Decimation, "decimation", Percent, 0, 100, 50 },
	{ kDistortionParam_Rounding, "rounding", Percent, 0, 100, 0 },
	{ kDistortionParam_DecimationMix, "decimation mix", Percent, 0, 100, 50 },
	{ kDistortionParam_LinearTerm, "linear term", Linear, 0, 1, 0.5 },
	{ kDistortionParam_SquaredTerm, "squared term", Linear, 0, 20, 0 },
	{ kDistortionParam_CubicTerm, "cubic term", Linear, 0, 20, 0 },
	{ kDistortionParam_PolynomialMix, "polynomial mix", Percent, 0, 100, 50 },
	{ kDistortionParam_RingModFreq1, "ring mod frequency 1", Hz, 0.5, 8000, 100, Log },
	{ kDistortionParam_RingModFreq2, "ring mod frequency 2", Hz, 0.5, 8000, 100, Log },
	{ kDistortionParam_RingModBalance, "ring mod balance", Percent, 0, 100, 50 },
	{ kDistortionParam_RingModMix, "ring mod mix", Percent, 0, 100, 0 },
	{ kDistortionParam_SoftClipGain, "soft clip gain", dB, -80, 20, -6 },
	{ kDistortionParam_FinalMix, "final mix", Percent, 0, 100, 50 },
};

enum { D = kDistortionParam_Delay, Dc = kDistortionParam_Decay, DM = kDistortionParam_DelayMix, X = kDistortionParam_Decimation, R = kDistortionParam_Rounding,
	XM = kDistortionParam_DecimationMix, L = kDistortionParam_LinearTerm, S2 = kDistortionParam_SquaredTerm, S3 = kDistortionParam_CubicTerm, PM = kDistortionParam_PolynomialMix,
	F1 = kDistortionParam_RingModFreq1, F2 = kDistortionParam_RingModFreq2, RB = kDistortionParam_RingModBalance, RM = kDistortionParam_RingModMix, SC = kDistortionParam_SoftClipGain };

// The names are those of AVAudioUnitDistortionPreset, the settings our own
static const std::vector<PresetSpec> kDistortionPresets = {
	{ "Drums Bit Brush", { { DM, 0 }, { X, 30 }, { R, 60 }, { XM, 80 }, { PM, 20 } } },
	{ "Drums Buffer Beats", { { D, 120 }, { Dc, 3 }, { DM, 60 }, { XM, 20 }, { PM, 10 } } },
	{ "Drums LoFi", { { DM, 0 }, { X, 65 }, { R, 35 }, { XM, 90 }, { PM, 30 }, { S3, 2 } } },
	{ "Multi Broken Speaker", { { D, 2 }, { DM, 25 }, { X, 40 }, { XM, 40 }, { S2, 6 }, { S3, 8 }, { PM, 70 }, { SC, 6 } } },
	{ "Multi Cellphone Concert", { { D, 8 }, { DM, 40 }, { X, 75 }, { R, 25 }, { XM, 70 }, { S3, 4 }, { PM, 40 } } },
	{ "Multi Decimated 1", { { DM, 0 }, { X, 35 }, { XM, 100 }, { PM, 0 } } },
	{ "Multi Decimated 2", { { DM, 0 }, { X, 55 }, { XM, 100 }, { PM, 0 } } },
	{ "Multi Decimated 3", { { DM, 0 }, { X, 70 }, { R, 20 }, { XM, 100 }, { PM, 0 } } },
	{ "Multi Decimated 4", { { DM, 0 }, { X, 85 }, { R, 40 }, { XM, 100 }, { PM, 0 } } },
	{ "Multi Distorted Funk", { { DM, 0 }, { XM, 0 }, { S2, 3 }, { S3, 3 }, { PM, 80 }, { SC, 4 } } },
	{ "Multi Distorted Cubed", { { DM, 0 }, { XM, 0 }, { S3, 14 }, { PM, 100 }, { SC, 0 } } },
	{ "Multi Distorted Squared", { { DM, 0 }, { XM, 0 }, { S2, 14 }, { PM, 100 }, { SC, 0 } } },
	{ "Multi Echo 1", { { D, 200 }, { Dc, 2 }, { DM, 60 }, { XM, 0 }, { PM, 0 } } },
	{ "Multi Echo 2", { { D, 350 }, { Dc, 1 }, { DM, 60 }, { XM, 0 }, { PM, 0 } } },
	{ "Multi Echo Tight 1", { { D, 40 }, { Dc, 4 }, { DM, 60 }, { XM, 0 }, { PM, 0 } } },
	{ "Multi Echo Tight 2", { { D, 70 }, { Dc, 3 }, { DM, 60 }, { XM, 0 }, { PM, 0 } } },
	{ "Multi Everything Is Broken", { { D, 30 }, { Dc, 1 }, { DM, 70 }, { X, 80 }, { R, 50 }, { XM, 80 }, { S2, 10 }, { S3, 10 }, { PM, 80 }, { F1, 330 }, { F2, 1200 }, { RM, 40 }, { SC, 8 } } },
	{ "Speech Alien Chatter", { { DM, 0 }, { XM, 0 }, { PM, 20 }, { F1, 440 }, { F2, 880 }, { RM, 90 } } },
	{ "Speech Cosmic Interference", { { D, 15 }, { DM, 40 }, { XM, 30 }, { F1, 6 }, { F2, 3000 }, { RB, 30 }, { RM, 70 } } },
	{ "Speech Golden Pi", { { DM, 0 }, { XM, 0 }, { F1, 161.8 }, { F2, 314.2 }, { RM, 80 } } },
	{ "Speech Radio Tower", { { DM, 0 }, { X, 60 }, { XM, 60 }, { S3, 8 }, { PM, 70 }, { SC, 6 } } },
	{ "Speech Waves", { { DM, 0 }, { XM, 0 }, { F1, 0.7 }, { F2, 3 }, { RM, 80 } } },
};

// Delay, decimator, polynomial, ring modulator and soft clipper in a row, each with its mix
class DistortionUnit : public EffectUnit
{
public:
	DistortionUnit(AudioComponentInstance instance) : EffectUnit(kDistortionParams, kDistortionPresets, instance)
	{
		// the first preset is current after creation, with the published default values
		for (const ParamSpec& p : m_params)
			Globals()->SetParameter(p.id, p.value);
	}
	bool SupportsTail() override { return true; }
	Float64 GetTailTime() override { return param(kDistortionParam_DelayMix) > 0 ? 7 * param(kDistortionParam_Delay) / 1000 : 0; }
	OSStatus Initialize() override
	{
		m_channels.resize(GetNumberOfChannels());
		for (Channel& c : m_channels)
			c.line.allocate(UInt32(0.5 * GetSampleRate()) + 2);
		return EffectUnit::Initialize();
	}
	OSStatus Reset(AudioUnitScope scope, AudioUnitElement element) override
	{
		for (Channel& c : m_channels)
		{
			c.line.clear();
			c.phase = 1;
			c.held = 0;
			c.ring[0] = c.ring[1] = 0;
		}
		return EffectUnit::Reset(scope, element);
	}
	OSStatus ProcessBufferLists(AudioUnitRenderActionFlags& flags, const AudioBufferList& in, AudioBufferList& out, UInt32 frames) override
	{
		const Float32 rate = GetSampleRate();
		auto part = [this](AudioUnitParameterID id) { return param(id) / 100; };
		const Float32 delay = std::max(1.0f, param(D) / 1000 * rate), feedback = std::exp(-param(Dc)), delayMix = part(DM);
		// up to 1/64 of the sample rate, down to two bits
		const Float32 hold = std::pow(2.0f, -6 * part(X)), steps = part(R) > 0 ? std::pow(2.0f, 15 - 14 * part(R)) : 0, decimationMix = part(XM);
		const Float32 a1 = param(L), a2 = param(S2), a3 = param(S3), polynomialMix = part(PM);
		const Float32 w1 = param(F1) / rate, w2 = param(F2) / rate, balance = part(RB), ringMix = part(RM), drive = fromDB(param(SC)), final = part(kDistortionParam_FinalMix);
		for (UInt32 n = 0; n < in.mNumberBuffers; n++)
		{
			Channel& c = m_channels[n];
			const Float32* from = (const Float32*) in.mBuffers[n].mData;
			Float32* to = (Float32*) out.mBuffers[n].mData;
			for (UInt32 i = 0; i < frames; i++)
			{
				const Float32 dry = from[i];
				Float32 v = dry;
				const Float32 echo = c.line.read(delay);
				c.line.write(v + echo * feedback);
				v += echo * delayMix;

				if ((c.phase += hold) >= 1)
				{
					c.phase -= 1;
					c.held = steps ? std::round(v * steps) / steps : v;
				}
				v += (c.held - v) * decimationMix;

				v += (v * (a1 + v * (a2 + v * a3)) - v) * polynomialMix;

				const Float32 ring = std::sin(2 * Float32(M_PI) * c.ring[0]) * (1 - balance) + std::sin(2 * Float32(M_PI) * c.ring[1]) * balance;
				c.ring[0] += w1;
				c.ring[1] += w2;
				c.ring[0] -= std::floor(c.ring[0]);
				c.ring[1] -= std::floor(c.ring[1]);
				v += (v * ring - v) * ringMix;

				v = std::tanh(v * drive);
				to[i] = dry + (v - dry) * final;
			}
		}
		flags &= ~kAudioUnitRenderAction_OutputIsSilence;
		return noErr;
	}
private:
	struct Channel { DelayLine line; Float32 phase = 1, held = 0, ring[2] = {}; };
	std::vector<Channel> m_channels;
};

// MARK: Reverberation

// Eight delay lines feeding each other through a Hadamard matrix. Each has a filter that sets
// how long low and high frequencies take to fall by 60 dB.
class FeedbackNetwork
{
public:
	enum { N = 8 };
	void allocate(Float64 rate, Float32 longest)
	{
		m_rate = rate;
		m_longest = longest;
		for (DelayLine& l : m_line)
			l.allocate(UInt32(longest * rate) + 64);
		for (DelayLine& l : m_diffuser)
			l.allocate(UInt32(0.02 * rate) + 8);
	}
	void clear()
	{
		for (DelayLine& l : m_line)
			l.clear();
		for (DelayLine& l : m_diffuser)
			l.clear();
		std::fill_n(m_low, int(N), 0.0f);
		m_phase = 0;
	}
	// Times in seconds. `seed` picks one of many arrangements of the delays in between.
	void configure(Float32 shortest, Float32 longest, Float32 lowTime, Float32 highTime, Float32 density, UInt32 seed)
	{
		longest = std::min(std::max(longest, shortest * 1.1f + 0.0002f), m_longest);
		shortest = std::min(shortest, longest);
		for (int i = 0; i < N; i++)
		{
			// evenly spread in a logarithmic sense, and moved a little
			seed = seed * 1103515245 + 12345;
			const Float32 jitter = Float32((seed >> 16) & 0x7fff) / 32768 - 0.5f;
			const Float32 position = std::max(0.0f, std::min(1.0f, (i + 0.4f * jitter) / (N - 1)));
			m_delay[i] = std::max(8.0f + 3 * i, std::floor(Float32(m_rate) * shortest * std::pow(longest / shortest, position)) + i);
			const Float32 seconds = m_delay[i] / m_rate, g0 = std::pow(10.0f, -3 * seconds / lowTime), g1 = std::pow(10.0f, -3 * seconds / highTime);
			m_pole[i] = (g0 - g1) / (g0 + g1);
			m_gain[i] = 2 * g0 * g1 / (g0 + g1);
		}
		m_density = 0.7f * density;
	}
	void process(Float32 left, Float32 right, Float32* outLeft, Float32* outRight, Float32 modulation, Float32 modulationStep)
	{
		// two allpasses per side make the first echoes dense
		static const Float32 kDiffuser[4] = { 0.0047f, 0.0113f, 0.0053f, 0.0127f };
		Float32 in[2] = { left, right };
		for (int d = 0; d < 4; d++)
		{
			Float32& x = in[d / 2];
			const Float32 held = m_diffuser[d].read(UInt32(kDiffuser[d] * m_rate) + 1), y = held - m_density * x;
			m_diffuser[d].write(x + m_density * y);
			x = y;
		}
		Float32 v[N];
		for (int i = 0; i < N; i++)
		{
			Float32 delay = m_delay[i];
			if (modulation)
				delay += modulation * (1 + std::sin(2 * Float32(M_PI) * (m_phase + i / Float32(N))));
			const Float32 x = modulation ? m_line[i].read(delay) : m_line[i].read(UInt32(delay));
			m_low[i] = x * m_gain[i] + m_low[i] * m_pole[i];
			if (!(std::fabs(m_low[i]) > 1e-15f))
				m_low[i] = 0;
			v[i] = m_low[i];
		}
		m_phase += modulationStep;
		m_phase -= std::floor(m_phase);
		*outLeft = (v[0] - v[2] + v[4] - v[6]) * 0.5f;
		*outRight = (v[1] - v[3] + v[5] - v[7]) * 0.5f;
		for (int step = 1; step < N; step *= 2)
			for (int i = 0; i < N; i++)
				if (!(i & step))
				{
					const Float32 a = v[i], b = v[i + step];
					v[i] = a + b;
					v[i + step] = a - b;
				}
		for (int i = 0; i < N; i++)
			m_line[i].write(v[i] * 0.35355339f + in[i & 1] * 0.5f);
	}
private:
	Float64 m_rate = 44100;
	Float32 m_longest = 0, m_density = 0, m_phase = 0;
	DelayLine m_line[N], m_diffuser[4];
	Float32 m_delay[N] = {}, m_gain[N] = {}, m_pole[N] = {}, m_low[N] = {};
};

static const std::vector<ParamSpec> kReverb2Params = {
	{ kReverb2Param_DryWetMix, "dry/wet mix", kAudioUnitParameterUnit_EqualPowerCrossfade, 0, 100, 100 },
	{ kReverb2Param_Gain, "gain", dB, -20, 20, 0 },
	{ kReverb2Param_MinDelayTime, "min delay time", Seconds, 0.0001, 1, 0.008 },
	{ kReverb2Param_MaxDelayTime, "max delay time", Seconds, 0.0001, 1, 0.05 },
	{ kReverb2Param_DecayTimeAt0Hz, "decay time at 0 Hz", Seconds, 0.001, 20, 1 },
	{ kReverb2Param_DecayTimeAtNyquist, "decay time at Nyquist", Seconds, 0.001, 20, 0.5 },
	{ kReverb2Param_RandomizeReflections, "randomize reflections", Generic, 1, 1000, 1 },
};
enum { MinD = kReverb2Param_MinDelayTime, MaxD = kReverb2Param_MaxDelayTime, T0 = kReverb2Param_DecayTimeAt0Hz, T1 = kReverb2Param_DecayTimeAtNyquist };
// The room types of AudioUnitProperties.h; the settings are our own
static const std::vector<PresetSpec> kReverb2Presets = {
	{ "Small Room", { { MinD, 0.003 }, { MaxD, 0.015 }, { T0, 0.4 }, { T1, 0.2 } } },
	{ "Medium Room", { { MinD, 0.005 }, { MaxD, 0.025 }, { T0, 0.7 }, { T1, 0.35 } } },
	{ "Large Room", { { MinD, 0.008 }, { MaxD, 0.04 }, { T0, 1.1 }, { T1, 0.5 } } },
	{ "Medium Hall", { { MinD, 0.012 }, { MaxD, 0.06 }, { T0, 1.8 }, { T1, 0.7 } } },
	{ "Large Hall", { { MinD, 0.018 }, { MaxD, 0.09 }, { T0, 2.8 }, { T1, 0.9 } } },
	{ "Plate", { { MinD, 0.004 }, { MaxD, 0.03 }, { T0, 1.6 }, { T1, 1.2 } } },
	{ "Medium Chamber", { { MinD, 0.007 }, { MaxD, 0.035 }, { T0, 1.2 }, { T1, 0.8 } } },
	{ "Large Chamber", { { MinD, 0.01 }, { MaxD, 0.055 }, { T0, 1.9 }, { T1, 1.1 } } },
	{ "Cathedral", { { MinD, 0.03 }, { MaxD, 0.15 }, { T0, 5.5 }, { T1, 1.2 } } },
	{ "Large Room 2", { { MinD, 0.009 }, { MaxD, 0.045 }, { T0, 1.3 }, { T1, 0.4 } } },
	{ "Medium Hall 2", { { MinD, 0.014 }, { MaxD, 0.065 }, { T0, 2.0 }, { T1, 0.5 } } },
	{ "Medium Hall 3", { { MinD, 0.011 }, { MaxD, 0.07 }, { T0, 1.6 }, { T1, 0.9 } } },
	{ "Large Hall 2", { { MinD, 0.02 }, { MaxD, 0.11 }, { T0, 3.4 }, { T1, 0.8 } } },
};

// What both reverberators need from an effect: mono or stereo, mono into stereo
class ReverbUnit : public EffectUnit
{
public:
	ReverbUnit(AudioComponentInstance instance, const std::vector<ParamSpec>& params, const std::vector<PresetSpec>& presets) : EffectUnit(params, presets, instance, false)
	{
		for (const ParamSpec& p : params)
			Globals()->SetParameter(p.id, p.value);
	}
	bool SupportsTail() override { return true; }
	UInt32 SupportedNumChannels(const AUChannelInfo** info) override
	{
		static const AUChannelInfo kChannels[] = { { 1, 1 }, { 1, 2 }, { 2, 2 } };
		if (info)
			*info = kChannels;
		return 3;
	}
	OSStatus ProcessBufferLists(AudioUnitRenderActionFlags& flags, const AudioBufferList& in, AudioBufferList& out, UInt32 frames) override
	{
		const Float32* from[2] = { (const Float32*) in.mBuffers[0].mData, (const Float32*) in.mBuffers[in.mNumberBuffers - 1].mData };
		Float32* to[2] = { (Float32*) out.mBuffers[0].mData, (Float32*) out.mBuffers[out.mNumberBuffers - 1].mData };
		update();
		for (UInt32 i = 0; i < frames; i++)
		{
			const Float32 l = from[0][i], r = from[1][i];
			Float32 wet[2] = {};
			reverberate(l, r, wet);
			if (out.mNumberBuffers == 1)
				to[0][i] = l * m_dry + (wet[0] + wet[1]) * M_SQRT1_2 * m_wet;
			else
			{
				to[0][i] = l * m_dry + wet[0] * m_wet;
				to[1][i] = r * m_dry + wet[1] * m_wet;
			}
		}
		flags &= ~kAudioUnitRenderAction_OutputIsSilence;
		return noErr;
	}
protected:
	virtual void update() = 0;
	virtual void reverberate(Float32 left, Float32 right, Float32* out) = 0;
	void setMix(Float32 percent)
	{
		m_dry = std::cos(percent / 100 * Float32(M_PI_2));
		m_wet = std::sin(percent / 100 * Float32(M_PI_2));
		if (percent >= 100)
			m_dry = 0;
	}
	Float32 m_dry = 0, m_wet = 1;
};

class Reverb2Unit : public ReverbUnit
{
public:
	Reverb2Unit(AudioComponentInstance instance) : ReverbUnit(instance, kReverb2Params, kReverb2Presets) {}
	Float64 GetTailTime() override { return std::max(param(T0), param(T1)); }
	OSStatus SetParameter(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, AudioUnitParameterValue value, UInt32 offset) override
	{
		OSStatus status = ReverbUnit::SetParameter(id, scope, element, value, offset);
		if (status == noErr && (id == T0 || id == T1))
			PropertyChanged(kAudioUnitProperty_TailTime, kAudioUnitScope_Global, 0);
		return status;
	}
	OSStatus Initialize() override
	{
		m_network.allocate(GetSampleRate(), 1.01);
		return ReverbUnit::Initialize();
	}
	OSStatus Reset(AudioUnitScope scope, AudioUnitElement element) override
	{
		m_network.clear();
		return ReverbUnit::Reset(scope, element);
	}
protected:
	void update() override
	{
		setMix(param(kReverb2Param_DryWetMix));
		m_wet *= fromDB(param(kReverb2Param_Gain));
		m_network.configure(param(MinD), param(MaxD), param(T0), param(T1), 1, UInt32(param(kReverb2Param_RandomizeReflections)));
	}
	void reverberate(Float32 left, Float32 right, Float32* out) override { m_network.process(left, right, &out[0], &out[1], 0, 0); }
private:
	FeedbackNetwork m_network;
};

static const std::vector<ParamSpec> kMatrixReverbParams = {
	{ kReverbParam_DryWetMix, "dry/wet mix", kAudioUnitParameterUnit_EqualPowerCrossfade, 0, 100, 100 },
	{ kReverbParam_SmallLargeMix, "small/large mix", kAudioUnitParameterUnit_EqualPowerCrossfade, 0, 100, 50 },
	{ kReverbParam_SmallSize, "small size", Seconds, 0.0001, 0.05, 0.0048 },
	{ kReverbParam_LargeSize, "large size", Seconds, 0.005, 0.15, 0.04 },
	{ kReverbParam_PreDelay, "pre-delay", Seconds, 0.001, 0.03, 0.025 },
	{ kReverbParam_LargeDelay, "large delay", Seconds, 0.001, 0.1, 0.035 },
	{ kReverbParam_SmallDensity, "small density", kAudioUnitParameterUnit_Rate, 0, 1, 0.28 },
	{ kReverbParam_LargeDensity, "large density", kAudioUnitParameterUnit_Rate, 0, 1, 0.82 },
	{ kReverbParam_LargeDelayRange, "large delay range", kAudioUnitParameterUnit_Rate, 0, 1, 0.3 },
	{ kReverbParam_SmallBrightness, "small brightness", kAudioUnitParameterUnit_Rate, 0.1, 1, 0.96 },
	{ kReverbParam_LargeBrightness, "large brightness", kAudioUnitParameterUnit_Rate, 0.1, 1, 0.49 },
	{ kReverbParam_SmallDelayRange, "small delay range", kAudioUnitParameterUnit_Rate, 0, 1, 0.5 },
	{ kReverbParam_ModulationRate, "modulation rate", Hz, 0.001, 2, 1 },
	{ kReverbParam_ModulationDepth, "modulation depth", kAudioUnitParameterUnit_Rate, 0, 1, 0.2 },
	{ kReverbParam_FilterFrequency, "filter frequency", Hz, 10, kNyquist, 800, Log },
	{ kReverbParam_FilterBandwidth, "filter bandwidth", kAudioUnitParameterUnit_Octaves, 0.05, 4, 3 },
	{ kReverbParam_FilterGain, "filter gain", dB, -18, 18, 0 },
};
enum { SL = kReverbParam_SmallLargeMix, SS = kReverbParam_SmallSize, LS = kReverbParam_LargeSize, PD = kReverbParam_PreDelay, LD = kReverbParam_LargeDelay, LB = kReverbParam_LargeBrightness };
static const std::vector<PresetSpec> kMatrixReverbPresets = {
	{ "Small Room", { { SL, 20 }, { SS, 0.004 }, { LS, 0.008 }, { PD, 0.003 }, { LD, 0.004 }, { LB, 0.7 } } },
	{ "Medium Room", { { SL, 35 }, { SS, 0.006 }, { LS, 0.014 }, { PD, 0.006 }, { LD, 0.008 }, { LB, 0.65 } } },
	{ "Large Room", { { SL, 45 }, { SS, 0.009 }, { LS, 0.022 }, { PD, 0.01 }, { LD, 0.013 }, { LB, 0.6 } } },
	{ "Medium Hall", { { SL, 60 }, { SS, 0.012 }, { LS, 0.036 }, { PD, 0.015 }, { LD, 0.025 }, { LB, 0.5 } } },
	{ "Large Hall", { { SL, 70 }, { SS, 0.016 }, { LS, 0.056 }, { PD, 0.022 }, { LD, 0.04 }, { LB, 0.45 } } },
	{ "Plate", { { SL, 50 }, { SS, 0.007 }, { LS, 0.032 }, { PD, 0.001 }, { LD, 0.001 }, { LB, 0.95 } } },
	{ "Medium Chamber", { { SL, 45 }, { SS, 0.007 }, { LS, 0.024 }, { PD, 0.008 }, { LD, 0.012 }, { LB, 0.75 } } },
	{ "Large Chamber", { { SL, 55 }, { SS, 0.01 }, { LS, 0.038 }, { PD, 0.012 }, { LD, 0.02 }, { LB, 0.7 } } },
	{ "Cathedral", { { SL, 85 }, { SS, 0.025 }, { LS, 0.11 }, { PD, 0.03 }, { LD, 0.07 }, { LB, 0.35 } } },
	{ "Large Room 2", { { SL, 50 }, { SS, 0.008 }, { LS, 0.026 }, { PD, 0.012 }, { LD, 0.016 }, { LB, 0.4 } } },
	{ "Medium Hall 2", { { SL, 65 }, { SS, 0.013 }, { LS, 0.04 }, { PD, 0.018 }, { LD, 0.03 }, { LB, 0.4 } } },
	{ "Medium Hall 3", { { SL, 55 }, { SS, 0.01 }, { LS, 0.032 }, { PD, 0.014 }, { LD, 0.022 }, { LB, 0.6 } } },
	{ "Large Hall 2", { { SL, 75 }, { SS, 0.018 }, { LS, 0.068 }, { PD, 0.026 }, { LD, 0.05 }, { LB, 0.4 } } },
};

// Two networks, for the early and the late part. A room rings about fifty times its size.
class MatrixReverbUnit : public ReverbUnit
{
public:
	MatrixReverbUnit(AudioComponentInstance instance) : ReverbUnit(instance, kMatrixReverbParams, kMatrixReverbPresets) { SetParamHasSampleRateDependency(true); }
	Float64 GetTailTime() override { return 50 * std::max(param(SS), param(LS)) + param(PD) + param(LD); }
	OSStatus SetParameter(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, AudioUnitParameterValue value, UInt32 offset) override
	{
		OSStatus status = ReverbUnit::SetParameter(id, scope, element, value, offset);
		if (status == noErr && (id == SS || id == LS))
			PropertyChanged(kAudioUnitProperty_TailTime, kAudioUnitScope_Global, 0);
		return status;
	}
	OSStatus GetPropertyInfo(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, UInt32& size, Boolean& writable) override
	{
		if (id != kAudioUnitProperty_ReverbRoomType || scope != kAudioUnitScope_Global)
			return ReverbUnit::GetPropertyInfo(id, scope, element, size, writable);
		size = sizeof(UInt32);
		writable = true;
		return noErr;
	}
	OSStatus GetProperty(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, void* data) override
	{
		if (id != kAudioUnitProperty_ReverbRoomType || scope != kAudioUnitScope_Global)
			return ReverbUnit::GetProperty(id, scope, element, data);
		*(UInt32*) data = m_room;
		return noErr;
	}
	OSStatus SetProperty(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, const void* data, UInt32 size) override
	{
		if (id != kAudioUnitProperty_ReverbRoomType || scope != kAudioUnitScope_Global)
			return ReverbUnit::SetProperty(id, scope, element, data, size);
		if (size != sizeof(UInt32) || *(const UInt32*) data >= kMatrixReverbPresets.size())
			return kAudioUnitErr_InvalidPropertyValue;
		return NewFactoryPresetSet(m_presetStorage[*(const UInt32*) data]);
	}
	OSStatus NewFactoryPresetSet(const AUPreset& preset) override
	{
		OSStatus status = ReverbUnit::NewFactoryPresetSet(preset);
		if (status == noErr)
			m_room = preset.presetNumber;
		return status;
	}
	OSStatus Initialize() override
	{
		m_small.allocate(GetSampleRate(), 0.06);
		m_large.allocate(GetSampleRate(), 0.2);
		for (DelayLine& l : m_delay)
			l.allocate(UInt32(0.14 * GetSampleRate()) + 4);
		return ReverbUnit::Initialize();
	}
	OSStatus Reset(AudioUnitScope scope, AudioUnitElement element) override
	{
		m_small.clear();
		m_large.clear();
		for (DelayLine& l : m_delay)
			l.clear();
		m_state[0] = m_state[1] = SectionState();
		return ReverbUnit::Reset(scope, element);
	}
protected:
	void update() override
	{
		const Float64 rate = GetSampleRate();
		setMix(param(kReverbParam_DryWetMix));
		const Float32 mix = param(SL) / 100, smallTime = std::max(0.01f, 50 * param(SS)), largeTime = 50 * param(LS);
		m_smallGain = std::cos(mix * Float32(M_PI_2));
		m_largeGain = std::sin(mix * Float32(M_PI_2));
		m_small.configure(param(SS) * (1 - 0.8f * param(kReverbParam_SmallDelayRange)), param(SS), smallTime, smallTime * param(kReverbParam_SmallBrightness), param(kReverbParam_SmallDensity), 1);
		m_large.configure(param(LS) * (1 - 0.8f * param(kReverbParam_LargeDelayRange)), param(LS), largeTime, largeTime * param(LB), param(kReverbParam_LargeDensity), 2);
		m_preDelay = std::max<UInt32>(1, param(PD) * rate);
		m_largeDelay = m_preDelay + UInt32(param(LD) * rate);
		m_modulation = param(kReverbParam_ModulationDepth) * 8;
		m_step = param(kReverbParam_ModulationRate) / rate;
		m_filter = param(kReverbParam_FilterGain) == 0 ? Section() : Section::peakOctaves(param(kReverbParam_FilterFrequency), param(kReverbParam_FilterBandwidth), param(kReverbParam_FilterGain), rate);
	}
	void reverberate(Float32 left, Float32 right, Float32* out) override
	{
		m_delay[0].write(left);
		m_delay[1].write(right);
		Float32 small[2], large[2];
		m_small.process(m_delay[0].read(m_preDelay), m_delay[1].read(m_preDelay), &small[0], &small[1], 0, 0);
		m_large.process(m_delay[0].read(m_largeDelay), m_delay[1].read(m_largeDelay), &large[0], &large[1], m_modulation, m_step);
		for (int c = 0; c < 2; c++)
		{
			const Float32 v = small[c] * m_smallGain + large[c] * m_largeGain;
			m_state[c].process(m_filter, &v, &out[c], 1, 1);
		}
	}
private:
	FeedbackNetwork m_small, m_large;
	DelayLine m_delay[2];
	Section m_filter;
	SectionState m_state[2];
	Float32 m_smallGain = 1, m_largeGain = 1, m_modulation = 0, m_step = 0;
	UInt32 m_preDelay = 1, m_largeDelay = 1, m_room = 0;
};

#pragma GCC visibility pop
#pragma GCC visibility push(default)
#define EFFECT_ENTRY(name) AUDIOCOMPONENT_ENTRY(AUBaseProcessFactory, name)
EFFECT_ENTRY(LowPassUnit)
EFFECT_ENTRY(HighPassUnit)
EFFECT_ENTRY(BandPassUnit)
EFFECT_ENTRY(HighShelfUnit)
EFFECT_ENTRY(LowShelfUnit)
EFFECT_ENTRY(ParametricEQUnit)
EFFECT_ENTRY(GraphicEQUnit)
EFFECT_ENTRY(NBandEQUnit)
EFFECT_ENTRY(DelayUnit)
EFFECT_ENTRY(PeakLimiterUnit)
EFFECT_ENTRY(DynamicsProcessorUnit)
EFFECT_ENTRY(MultiBandCompressorUnit)
EFFECT_ENTRY(DistortionUnit)
EFFECT_ENTRY(Reverb2Unit)
EFFECT_ENTRY(MatrixReverbUnit)
#pragma GCC visibility pop
