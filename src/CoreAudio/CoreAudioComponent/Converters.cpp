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

// Format converters: AUConverter, GenericOutput, Varispeed, NewTimePitch and TimePitch.
#include "UnitSupport.h"
#include <Accelerate/Accelerate.h>
#include <complex>

#pragma GCC visibility push(hidden)

// MARK: AUConverter and GenericOutput

class ConverterUnit : public AUBase
{
public:
	ConverterUnit(AudioComponentInstance instance) : AUBase(instance, 1, 1) { CreateElements(); }

	OSStatus Version() override { return 0x10600; }
	bool CanScheduleParameters() const override { return false; }
	bool StreamFormatWritable(AudioUnitScope, AudioUnitElement) override { return !IsInitialized(); }
	bool ValidFormat(AudioUnitScope, AudioUnitElement, const CAStreamBasicDescription& format) override { return isConvertibleFormat(format); }

	OSStatus Initialize() override
	{
		OSStatus status = m_converter.setup(this, 0, GetStreamFormat(kAudioUnitScope_Output, 0));
		if (status == noErr)
			applyQuality();
		return status;
	}
	void Cleanup() override { m_converter.clear(); }
	OSStatus Reset(AudioUnitScope scope, AudioUnitElement element) override
	{
		m_converter.reset();
		return AUBase::Reset(scope, element);
	}
	OSStatus Render(AudioUnitRenderActionFlags& flags, const AudioTimeStamp& ts, UInt32 frames) override
	{
		AudioBufferList& out = GetOutput(0)->GetBufferList();
		return m_converter.pull(flags, ts, frames, out);
	}

	OSStatus GetPropertyInfo(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, UInt32& size, Boolean& writable) override
	{
		if (scope == kAudioUnitScope_Global && (id == kAudioUnitProperty_RenderQuality || id == kAudioUnitProperty_SampleRateConverterComplexity))
		{
			size = sizeof(UInt32);
			writable = true;
			return noErr;
		}
		return AUBase::GetPropertyInfo(id, scope, element, size, writable);
	}
	OSStatus GetProperty(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, void* data) override
	{
		if (scope == kAudioUnitScope_Global && id == kAudioUnitProperty_RenderQuality)
			*(UInt32*) data = m_quality;
		else if (scope == kAudioUnitScope_Global && id == kAudioUnitProperty_SampleRateConverterComplexity)
			*(UInt32*) data = m_complexity;
		else
			return AUBase::GetProperty(id, scope, element, data);
		return noErr;
	}
	OSStatus SetProperty(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, const void* data, UInt32 size) override
	{
		if (scope != kAudioUnitScope_Global || (id != kAudioUnitProperty_RenderQuality && id != kAudioUnitProperty_SampleRateConverterComplexity))
			return AUBase::SetProperty(id, scope, element, data, size);
		if (size != sizeof(UInt32))
			return kAudioUnitErr_InvalidPropertyValue;
		const UInt32 value = *(const UInt32*) data;
		if (id == kAudioUnitProperty_RenderQuality)
		{
			if (value > kRenderQuality_Max)
				return kAudioUnitErr_InvalidPropertyValue;
			m_quality = value;
		}
		else
		{
			if (value != kAudioUnitSampleRateConverterComplexity_Linear && value != kAudioUnitSampleRateConverterComplexity_Normal && value != kAudioUnitSampleRateConverterComplexity_Mastering)
				return kAudioUnitErr_InvalidPropertyValue;
			m_complexity = value;
			m_quality = value == kAudioUnitSampleRateConverterComplexity_Linear ? kRenderQuality_Min
				: value == kAudioUnitSampleRateConverterComplexity_Normal ? kRenderQuality_High : kRenderQuality_Max;
		}
		if (IsInitialized())
			applyQuality();
		return noErr;
	}
private:
	// both scales run from 0 to 127
	void applyQuality() { m_converter.setQuality(m_quality); }

	PullConverter m_converter;
	UInt32 m_quality = kRenderQuality_Max, m_complexity = kAudioUnitSampleRateConverterComplexity_Normal;
};

// The same without a device behind it: whoever renders it drives it
class GenericOutputUnit : public ConverterUnit
{
public:
	using ConverterUnit::ConverterUnit;
	OSStatus Start() override
	{
		if (!IsInitialized())
			return kAudioUnitErr_Uninitialized;
		return setRunning(true);
	}
	OSStatus Stop() override { return setRunning(false); }
	void Cleanup() override
	{
		setRunning(false);
		ConverterUnit::Cleanup();
	}
	OSStatus GetPropertyInfo(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, UInt32& size, Boolean& writable) override
	{
		if (id == kAudioOutputUnitProperty_IsRunning)
		{
			size = sizeof(UInt32);
			writable = false;
			return noErr;
		}
		return ConverterUnit::GetPropertyInfo(id, scope, element, size, writable);
	}
	OSStatus GetProperty(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, void* data) override
	{
		if (id != kAudioOutputUnitProperty_IsRunning)
			return ConverterUnit::GetProperty(id, scope, element, data);
		*(UInt32*) data = m_running;
		return noErr;
	}
private:
	OSStatus setRunning(bool running)
	{
		if (m_running != running)
		{
			m_running = running;
			PropertyChanged(kAudioOutputUnitProperty_IsRunning, kAudioUnitScope_Global, 0);
		}
		return noErr;
	}
	bool m_running = false;
};

// MARK: Units that change the speed

// The input is kept with its own sample positions; output frame 0 is input frame 0, for
// which the unit pulls ahead as far as its algorithm looks.
class RateUnit : public TableUnit<AUBase>
{
public:
	RateUnit(AudioComponentInstance instance, const std::vector<ParamSpec>& params) : TableUnit(params, kNoPresets, instance, 1, 1) {}

	bool CanScheduleParameters() const override { return true; }
	bool StreamFormatWritable(AudioUnitScope, AudioUnitElement) override { return !IsInitialized(); }

	OSStatus Initialize() override
	{
		const CAStreamBasicDescription &in = GetStreamFormat(kAudioUnitScope_Input, 0), &out = GetStreamFormat(kAudioUnitScope_Output, 0);
		if (in.mSampleRate != out.mSampleRate || in.mChannelsPerFrame != out.mChannelsPerFrame)
			return kAudioUnitErr_FormatNotSupported;
		SincReader::prepare();
		m_out.resize(in.mChannelsPerFrame);
		prepare(in.mChannelsPerFrame);
		restart();
		return noErr;
	}
	OSStatus Reset(AudioUnitScope scope, AudioUnitElement element) override
	{
		if (IsInitialized())
			restart();
		return TableUnit::Reset(scope, element);
	}
	OSStatus Render(AudioUnitRenderActionFlags& flags, const AudioTimeStamp& ts, UInt32 frames) override
	{
		if (!HasInput(0))
			return kAudioUnitErr_NoConnection;
		if (!m_started)
		{
			m_started = true;
			m_firstTime = ts;
		}
		AudioBufferList& out = GetOutput(0)->GetBufferList();
		for (size_t c = 0; c < m_out.size(); c++)
			m_out[c] = (Float32*) out.mBuffers[c].mData;
		if (mParamList.empty())
			return produce(0, frames);
		return ProcessForScheduledParams(mParamList, frames, nullptr);
	}
protected:
	OSStatus processPiece(void*, UInt32 start, UInt32 frames, UInt32) override { return produce(start, frames); }
	virtual void prepare(UInt32 channels) = 0;
	virtual void restart()
	{
		m_input.reset();
		m_started = false;
	}
	virtual OSStatus produce(UInt32 start, UInt32 frames) = 0;

	// Pulls until input frame `end` - 1 is held, keeping nothing before `begin`
	OSStatus fetch(int64_t begin, int64_t end)
	{
		m_input.discardBefore(begin);
		while (m_input.end() < end)
		{
			const UInt32 frames = GetMaxFramesPerSlice();
			AudioTimeStamp ts = m_firstTime;
			ts.mSampleTime += m_input.end();
			if (m_input.end())
				ts.mFlags = kAudioTimeStampSampleTimeValid;
			const UInt32 count = std::min<int64_t>(frames, end - m_input.end());
			AudioUnitRenderActionFlags flags = 0;
			AUInputElement* element = GetInput(0);
			OSStatus status = element->PullInput(flags, ts, 0, count);
			if (status != noErr)
				return status;
			const AudioBufferList& in = element->GetBufferList();
			for (UInt32 c = 0; c < m_input.channels(); c++)
			{
				Float32* to = m_input.writable(c, count);
				if (flags & kAudioUnitRenderAction_OutputIsSilence)
					memset(to, 0, count * sizeof(Float32));
				else
					memcpy(to, in.mBuffers[c].mData, count * sizeof(Float32));
			}
			m_input.commit(count);
			m_input.discardBefore(begin);
		}
		return noErr;
	}

	SampleFifo m_input;
	std::vector<Float32*> m_out;
private:
	bool m_started = false;
	AudioTimeStamp m_firstTime = {};
};

static const std::vector<ParamSpec> kVarispeedParams = {
	{ kVarispeedParam_PlaybackRate, "playback rate", kAudioUnitParameterUnit_Rate, 0.25, 4, 1, kAudioUnitParameterFlag_IsGlobalMeta },
	{ kVarispeedParam_PlaybackCents, "pitch", kAudioUnitParameterUnit_Cents, -2400, 2400, 0, kAudioUnitParameterFlag_IsGlobalMeta },
};

// One value, published as a rate and as cents
class VarispeedUnit : public RateUnit
{
public:
	VarispeedUnit(AudioComponentInstance instance) : RateUnit(instance, kVarispeedParams) {}
	OSStatus SetParameter(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, AudioUnitParameterValue value, UInt32 offset) override
	{
		OSStatus status = RateUnit::SetParameter(id, scope, element, value, offset);
		if (status != noErr)
			return status;
		if (id == kVarispeedParam_PlaybackRate)
			Globals()->SetParameter(kVarispeedParam_PlaybackCents, 1200 * std::log2(param(kVarispeedParam_PlaybackRate)));
		else
			Globals()->SetParameter(kVarispeedParam_PlaybackRate, std::pow(2.0f, param(kVarispeedParam_PlaybackCents) / 1200));
		m_byCents = id == kVarispeedParam_PlaybackCents;
		return noErr;
	}
protected:
	void prepare(UInt32 channels) override { m_input.allocate(channels, 4 * SincReader::reach(4) + 2 * GetMaxFramesPerSlice()); }
	void restart() override
	{
		RateUnit::restart();
		m_position = 0;
	}
	OSStatus produce(UInt32 start, UInt32 frames) override
	{
		// a scheduled event moves one of the two parameters; the other one is brought along
		if (m_byCents)
			Globals()->SetParameter(kVarispeedParam_PlaybackRate, std::pow(2.0f, param(kVarispeedParam_PlaybackCents) / 1200));
		const double rate = param(kVarispeedParam_PlaybackRate);
		const int64_t reach = SincReader::reach(rate);
		for (UInt32 i = 0; i < frames; i++)
		{
			const int64_t at = int64_t(std::floor(m_position));
			if (m_input.end() <= at + reach)
			{
				// as much as the rest of this slice needs, as far as it fits
				const int64_t end = std::min<int64_t>(at + int64_t(std::ceil((frames - i) * rate)) + reach + 1, at + reach + GetMaxFramesPerSlice());
				OSStatus status = fetch(at - reach, std::max(end, at + reach + 1));
				if (status != noErr)
					return status;
			}
			SincReader::read(m_input, m_position, rate, m_out.data(), start + i);
			m_position += rate;
		}
		return noErr;
	}
private:
	double m_position = 0;
	bool m_byCents = false;
};

// Phase vocoder. Every synthesis frame takes two spectra of the input, one synthesis hop
// apart, so that their phase difference is just the advance the output needs. The rotation is
// computed once for all channels, at the peaks, and shared by the bins around them.
class Stretcher
{
public:
	enum { kLog2 = 12, kSize = 1 << kLog2, kHalf = kSize / 2 };

	Stretcher() : m_setup(vDSP_create_fftsetup(kLog2, kFFTRadix2)), m_window(kSize), m_frame(kSize), m_magnitude(kHalf + 1), m_rotation(kHalf + 1)
	{
		for (int i = 0; i < kSize; i++)
			m_window[i] = 0.5 - 0.5 * std::cos(2 * M_PI * i / kSize);
	}
	~Stretcher() { vDSP_destroy_fftsetup(m_setup); }

	void prepare(UInt32 channels)
	{
		m_now.assign(channels, Spectrum(kHalf + 1));
		m_before = m_last = m_now;
		m_overlap.assign(channels, std::vector<Float32>(kSize));
		restart();
	}
	void restart()
	{
		for (std::vector<Float32>& o : m_overlap)
			std::fill(o.begin(), o.end(), 0);
		m_first = true;
	}
	// Adds the frame centered at input position `center` and moves `hop` finished samples to
	// the end of `out`
	void step(const SampleFifo& in, int64_t center, UInt32 hop, bool lockPeaks, SampleFifo& out)
	{
		const UInt32 channels = m_now.size();
		for (UInt32 c = 0; c < channels; c++)
		{
			analyze(in, c, center, m_now[c]);
			if (!m_first)
				analyze(in, c, center - hop, m_before[c]);
		}
		if (m_first)
			std::fill(m_rotation.begin(), m_rotation.end(), std::complex<Float32>(1, 0));
		else
			rotate(channels, lockPeaks);
		m_first = false;

		// overlapping squared Hann windows add up to 3/8 of their number
		const Float32 gain = 1 / (0.375f * kSize / hop);
		for (UInt32 c = 0; c < channels; c++)
		{
			for (int k = 0; k <= kHalf; k++)
				m_last[c][k] = m_now[c][k] * m_rotation[k];
			synthesize(m_last[c]);
			std::vector<Float32>& sum = m_overlap[c];
			for (int i = 0; i < kSize; i++)
				sum[i] += m_frame[i] * m_window[i] * gain;
			memcpy(out.writable(c, hop), sum.data(), hop * sizeof(Float32));
			memmove(sum.data(), sum.data() + hop, (kSize - hop) * sizeof(Float32));
			std::fill(sum.end() - hop, sum.end(), 0);
		}
		out.commit(hop);
	}
private:
	typedef std::vector<std::complex<Float32>> Spectrum;

	void analyze(const SampleFifo& in, UInt32 channel, int64_t center, Spectrum& out)
	{
		in.read(channel, center - kHalf, kSize, m_frame.data());
		for (int i = 0; i < kSize; i++)
			m_frame[i] *= m_window[i];
		Float32 re[kHalf], im[kHalf];
		DSPSplitComplex split = { re, im };
		vDSP_ctoz((const DSPComplex*) m_frame.data(), 2, &split, 1, kHalf);
		vDSP_fft_zrip(m_setup, &split, 1, kLog2, kFFTDirection_Forward);
		out[0] = re[0] * 0.5f;
		out[kHalf] = im[0] * 0.5f;
		for (int k = 1; k < kHalf; k++)
			out[k] = std::complex<Float32>(re[k], im[k]) * 0.5f;
	}
	void synthesize(const Spectrum& in)
	{
		Float32 re[kHalf], im[kHalf];
		DSPSplitComplex split = { re, im };
		re[0] = in[0].real();
		im[0] = in[kHalf].real();
		for (int k = 1; k < kHalf; k++)
		{
			re[k] = in[k].real();
			im[k] = in[k].imag();
		}
		vDSP_fft_zrip(m_setup, &split, 1, kLog2, kFFTDirection_Inverse);
		vDSP_ztoc(&split, 1, (DSPComplex*) m_frame.data(), 2, kHalf);
		for (int i = 0; i < kSize; i++)
			m_frame[i] /= kSize;
	}
	std::complex<Float32> rotationAt(UInt32 channels, int k) const
	{
		std::complex<Float32> sum = 0;
		for (UInt32 c = 0; c < channels; c++)
			sum += m_last[c][k] * std::conj(m_before[c][k]);
		const Float32 a = std::abs(sum);
		return a > 1e-30f ? sum / a : std::complex<Float32>(1, 0);
	}
	void rotate(UInt32 channels, bool lockPeaks)
	{
		if (!lockPeaks)
		{
			for (int k = 0; k <= kHalf; k++)
				m_rotation[k] = rotationAt(channels, k);
			return;
		}
		for (int k = 0; k <= kHalf; k++)
		{
			m_magnitude[k] = 0;
			for (UInt32 c = 0; c < channels; c++)
				m_magnitude[k] += std::norm(m_now[c][k]);
		}
		// a peak is larger than its two neighbours on either side; its region ends at the
		// lowest bin before the next one
		auto isPeak = [&](int k) {
			for (int d = -2; d <= 2; d++)
				if (d && k + d >= 0 && k + d <= kHalf && m_magnitude[k + d] > m_magnitude[k])
					return false;
			return true;
		};
		int from = 0, last = -1;
		std::complex<Float32> rotation(1, 0);
		for (int k = 0; k <= kHalf; k++)
		{
			if (!isPeak(k))
				continue;
			const std::complex<Float32> next = rotationAt(channels, k);
			if (last >= 0)
			{
				const int border = int(std::min_element(m_magnitude.begin() + last, m_magnitude.begin() + k) - m_magnitude.begin());
				std::fill(m_rotation.begin() + from, m_rotation.begin() + border, rotation);
				from = border;
			}
			rotation = next;
			last = k;
		}
		std::fill(m_rotation.begin() + from, m_rotation.end(), rotation);
	}

	FFTSetup m_setup;
	std::vector<Float32> m_window, m_frame, m_magnitude;
	Spectrum m_rotation;
	std::vector<Spectrum> m_now, m_before, m_last;
	std::vector<std::vector<Float32>> m_overlap;
	bool m_first = true;
};

// Stretches by pitch / rate, then reads the result `pitch` times as fast
class StretchingUnit : public RateUnit
{
public:
	using RateUnit::RateUnit;
protected:
	struct Setting { double rate, pitch; UInt32 hop; bool lockPeaks; Float32 blend; };
	virtual Setting setting() = 0;
	UInt32 m_lag = 0;	// how far the original may be read behind the spectra

	void prepare(UInt32 channels) override
	{
		m_input.allocate(channels, m_lag + 3 * Stretcher::kSize + 2 * GetMaxFramesPerSlice());
		m_stretched.allocate(channels, 2 * Stretcher::kSize + 4 * SincReader::reach(4));
		m_stretcher.prepare(channels);
		m_dry.assign(channels, 0);
	}
	void restart() override
	{
		RateUnit::restart();
		m_stretcher.restart();
		// the first frame that is finished starts half a frame before the first sample
		m_stretched.reset(-Stretcher::kSize);
		m_center = m_position = m_time = 0;
		m_synthesis = -Stretcher::kHalf;
	}
	OSStatus produce(UInt32 start, UInt32 frames) override
	{
		const Setting s = setting();
		const int64_t reach = SincReader::reach(s.pitch), dryReach = SincReader::reach(s.rate);
		for (UInt32 i = 0; i < frames; i++)
		{
			const int64_t at = int64_t(std::floor(m_position));
			while (m_stretched.end() <= at + reach)
			{
				// before the first sample the output runs into silence, at any speed
				const int64_t center = m_synthesis < 0 ? m_synthesis : int64_t(std::floor(m_center + 0.5));
				const int64_t dryAt = int64_t(m_time) - dryReach;
				OSStatus status = fetch(std::min<int64_t>(center - s.hop - Stretcher::kHalf, s.blend < 1 ? dryAt : INT64_MAX), center + Stretcher::kHalf);
				if (status != noErr)
					return status;
				m_stretched.discardBefore(at - reach);
				m_stretcher.step(m_input, center, s.hop, s.lockPeaks, m_stretched);
				m_synthesis += s.hop;
				if (m_synthesis > 0)
					m_center += std::min<double>(m_synthesis, s.hop) * s.rate / s.pitch;
			}
			SincReader::read(m_stretched, m_position, s.pitch, m_out.data(), start + i);
			if (s.blend < 1)
			{
				Float32* dry[m_dry.size()];
				for (size_t c = 0; c < m_dry.size(); c++)
					dry[c] = &m_dry[c];
				if (m_input.end() <= int64_t(m_time) + dryReach)
				{
					OSStatus status = fetch(m_input.begin(), int64_t(m_time) + dryReach + 1);
					if (status != noErr)
						return status;
				}
				SincReader::read(m_input, m_time, s.rate, dry, 0);
				for (size_t c = 0; c < m_dry.size(); c++)
					m_out[c][start + i] = m_out[c][start + i] * s.blend + m_dry[c] * (1 - s.blend);
			}
			m_position += s.pitch;
			m_time += s.rate;
		}
		return noErr;
	}
private:
	Stretcher m_stretcher;
	SampleFifo m_stretched;
	std::vector<Float32> m_dry;
	double m_center = 0, m_position = 0, m_time = 0;
	int64_t m_synthesis = 0;
};

static const std::vector<ParamSpec> kNewTimePitchParams = {
	{ kNewTimePitchParam_Rate, "rate", kAudioUnitParameterUnit_Rate, 1 / 32.f, 32, 1 },
	{ kNewTimePitchParam_Pitch, "pitch", kAudioUnitParameterUnit_Cents, -2400, 2400, 0 },
	{ kNewTimePitchParam_Overlap, "overlap", kAudioUnitParameterUnit_Generic, 3, 32, 8 },
	{ kNewTimePitchParam_EnablePeakLocking, "enable peak locking", kAudioUnitParameterUnit_Boolean, 0, 1, 1 },
};

class NewTimePitchUnit : public StretchingUnit
{
public:
	NewTimePitchUnit(AudioComponentInstance instance) : StretchingUnit(instance, kNewTimePitchParams) {}
protected:
	Setting setting() override
	{
		return { param(kNewTimePitchParam_Rate), std::pow(2.0, param(kNewTimePitchParam_Pitch) / 1200.0),
			UInt32(Stretcher::kSize / param(kNewTimePitchParam_Overlap)), param(kNewTimePitchParam_EnablePeakLocking) >= 0.5f, 1 };
	}
};

static const std::vector<ParamSpec> kTimePitchParams = {
	{ kTimePitchParam_Rate, "rate", kAudioUnitParameterUnit_Rate, 1 / 32.f, 32, 1 },
	{ kTimePitchParam_Pitch, "pitch", kAudioUnitParameterUnit_Cents, -2400, 2400, 0 },
	{ kTimePitchParam_EffectBlend, "effect blend", kAudioUnitParameterUnit_Percent, 0, 100, 100 },
};

class TimePitchUnit : public StretchingUnit
{
public:
	TimePitchUnit(AudioComponentInstance instance) : StretchingUnit(instance, kTimePitchParams)
	{
		m_lag = 128 * (Stretcher::kHalf + Stretcher::kSize / 8 + SincReader::reach(4));
	}
protected:
	Setting setting() override
	{
		return { param(kTimePitchParam_Rate), std::pow(2.0, param(kTimePitchParam_Pitch) / 1200.0), Stretcher::kSize / 8, true,
			param(kTimePitchParam_EffectBlend) / 100 };
	}
};

#pragma GCC visibility pop
#pragma GCC visibility push(default)
AUDIOCOMPONENT_ENTRY(AUBaseFactory, ConverterUnit)
AUDIOCOMPONENT_ENTRY(AUOutputBaseFactory, GenericOutputUnit)
AUDIOCOMPONENT_ENTRY(AUBaseFactory, VarispeedUnit)
AUDIOCOMPONENT_ENTRY(AUBaseFactory, NewTimePitchUnit)
AUDIOCOMPONENT_ENTRY(AUBaseFactory, TimePitchUnit)
#pragma GCC visibility pop
