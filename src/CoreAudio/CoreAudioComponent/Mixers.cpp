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

// Mixers and routing: StereoMixer, MultiChannelMixer, MatrixMixer, Merger, Splitter and
// MultiSplitter.
#include "UnitSupport.h"
#include <memory>

#pragma GCC visibility push(hidden)

// MARK: Common ground

enum { kMeterPreAverage = 1000, kMeterPrePeak = 2000, kMeterPostAverage = 3000, kMeterPostPeak = 4000 };

struct ElementMeters
{
	bool enabled = false;
	std::vector<Meter> pre, post;
	AudioUnitMeterClipping clipping = {};
};

// Any number of inputs, converted to what the mixer works in. An input that is not connected,
// or that fails, is silent; its error is kept as the last render error.
class MixerUnit : public AUBase
{
public:
	MixerUnit(AudioComponentInstance instance, UInt32 inputs, UInt32 outputs) : AUBase(instance, inputs, outputs)
	{
		CreateElements();
	}
	OSStatus Version() override { return 0x10600; }
	bool CanScheduleParameters() const override { return true; }
	bool StreamFormatWritable(AudioUnitScope, AudioUnitElement) override { return !IsInitialized(); }
	bool ValidFormat(AudioUnitScope scope, AudioUnitElement, const CAStreamBasicDescription& format) override
	{
		return scope == kAudioUnitScope_Input ? isConvertibleFormat(format) : isCanonicalFormat(format);
	}

	OSStatus Initialize() override
	{
		const UInt32 inputs = Inputs().GetNumberOfElements();
		const UInt32 frames = GetMaxFramesPerSlice();
		m_ports.clear();
		m_ports.resize(inputs);
		for (UInt32 i = 0; i < inputs; i++)
		{
			Port& port = m_ports[i];
			const CAStreamBasicDescription& format = GetStreamFormat(kAudioUnitScope_Input, i);
			CAStreamBasicDescription wanted;
			wanted.SetAUCanonical(format.mChannelsPerFrame, false);
			wanted.mSampleRate = GetStreamFormat(kAudioUnitScope_Output, 0).mSampleRate;
			port.converter.reset(new PullConverter);
			OSStatus status = port.converter->setup(this, i, wanted);
			if (status != noErr)
				return status;
			port.channels = format.mChannelsPerFrame;
			port.data.resize(port.channels);
			if (!isCanonicalFormat(format) || format.mSampleRate != wanted.mSampleRate)
				port.buffer.assign(size_t(frames) * port.channels, 0);
			port.list.resize(sizeof(AudioBufferList) + port.channels * sizeof(AudioBuffer));
		}
		setUpMeters(m_inputMeters, kAudioUnitScope_Input);
		setUpMeters(m_outputMeters, kAudioUnitScope_Output);
		return noErr;
	}
	void Cleanup() override { m_ports.clear(); }
	OSStatus Reset(AudioUnitScope scope, AudioUnitElement element) override
	{
		for (Port& port : m_ports)
			port.converter->reset();
		for (std::vector<ElementMeters>* list : { &m_inputMeters, &m_outputMeters })
			for (ElementMeters& e : *list)
				for (std::vector<Meter>* meters : { &e.pre, &e.post })
					for (Meter& m : *meters)
						m.reset();
		return AUBase::Reset(scope, element);
	}

	// All outputs are made at once
	OSStatus RenderBus(AudioUnitRenderActionFlags& flags, const AudioTimeStamp& ts, UInt32 bus, UInt32 frames) override
	{
		if (!NeedsToRender(ts))
			return noErr;
		for (UInt32 i = 0; i < m_ports.size(); i++)
			pull(i, ts, frames);
		if (!prepareOutputs(bus, frames))
			return kAudio_ParamError;
		OSStatus status = mParamList.empty() ? mix(0, frames) : ProcessForScheduledParams(mParamList, frames, nullptr);
		if (status != noErr)
			return status;
		meterOutputs(frames);
		return noErr;
	}
	OSStatus ProcessScheduledSlice(void*, UInt32 start, UInt32 frames, UInt32) override { return mix(start, frames); }

	OSStatus GetPropertyInfo(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, UInt32& size, Boolean& writable) override
	{
		if (id == kAudioUnitProperty_MeteringMode && scope <= kAudioUnitScope_Output)
		{
			size = sizeof(UInt32);
			writable = true;
			return noErr;
		}
		if (id == kAudioUnitProperty_MeterClipping && (scope == kAudioUnitScope_Input || scope == kAudioUnitScope_Output))
		{
			size = sizeof(AudioUnitMeterClipping);
			writable = false;
			return noErr;
		}
		return AUBase::GetPropertyInfo(id, scope, element, size, writable);
	}
	OSStatus GetProperty(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, void* data) override
	{
		if (id == kAudioUnitProperty_MeteringMode)
		{
			*(UInt32*) data = scope == kAudioUnitScope_Global ? m_allMetering : meters(scope, element) && meters(scope, element)->enabled;
			return noErr;
		}
		if (id == kAudioUnitProperty_MeterClipping)
		{
			ElementMeters* m = meters(scope, element);
			*(AudioUnitMeterClipping*) data = m ? m->clipping : AudioUnitMeterClipping();
			if (m)
				m->clipping = {};
			return noErr;
		}
		return AUBase::GetProperty(id, scope, element, data);
	}
	OSStatus SetProperty(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, const void* data, UInt32 size) override
	{
		if (id != kAudioUnitProperty_MeteringMode)
			return AUBase::SetProperty(id, scope, element, data, size);
		if (size != sizeof(UInt32))
			return kAudioUnitErr_InvalidPropertyValue;
		const bool enable = *(const UInt32*) data != 0;
		if (scope == kAudioUnitScope_Global)
			m_allMetering = enable;
		for (AudioUnitScope s : { kAudioUnitScope_Input, kAudioUnitScope_Output })
			for (UInt32 e = 0; e < GetScope(s).GetNumberOfElements(); e++)
				if (scope == kAudioUnitScope_Global || (s == scope && e == element))
					meters(s, e)->enabled = enable;
		return noErr;
	}

	OSStatus GetParameter(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, AudioUnitParameterValue& value) override
	{
		if (isMeter(id))
			return meterValue(id, scope, element, value);
		return AUBase::GetParameter(id, scope, element, value);
	}
	OSStatus SetParameter(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, AudioUnitParameterValue value, UInt32 offset) override
	{
		if (isMeter(id) || std::isnan(value) || !SafeGetElement(scope, element)->HasParameterID(id))
			return kAudioUnitErr_InvalidParameter;
		return AUBase::SetParameter(id, scope, element, value, offset);
	}
	OSStatus GetParameterList(AudioUnitScope scope, AudioUnitParameterID* list, UInt32& count) override
	{
		// the meters follow the parameters that are stored
		OSStatus status = AUBase::GetParameterList(scope, list, count);
		if (status != noErr || !metered(scope))
			return status;
		if (list)
			for (int i = 0; i < 4; i++)
				list[count + i] = kMeterPreAverage * (i + 1);
		count += 4;
		return noErr;
	}
	OSStatus GetParameterInfo(AudioUnitScope scope, AudioUnitParameterID id, AudioUnitParameterInfo& info) override
	{
		if (scope >= 3)
			return kAudioUnitErr_InvalidScope;
		static const ParamSpec kMeters[] = {
			{ kMeterPreAverage, "pre average power", kAudioUnitParameterUnit_Decibels, -120, 20, -120, kMeter },
			{ kMeterPrePeak, "pre peak hold level", kAudioUnitParameterUnit_Decibels, -120, 20, -120, kMeter },
			{ kMeterPostAverage, "post average power", kAudioUnitParameterUnit_Decibels, -120, 20, -120, kMeter },
			{ kMeterPostPeak, "post peak hold level", kAudioUnitParameterUnit_Decibels, -120, 20, -120, kMeter },
		};
		if (metered(scope) && describeParameter(kMeters, 4, 0, id, info))
			return noErr;
		const std::vector<ParamSpec>& specs = params(scope);
		return describeParameter(specs.data(), specs.size(), 0, id, info) ? OSStatus(noErr) : OSStatus(kAudioUnitErr_InvalidParameter);
	}
protected:
	struct Port
	{
		std::unique_ptr<PullConverter> converter;
		UInt32 channels = 0;
		bool active = false;
		std::vector<const Float32*> data;	// one per channel, while active
		std::vector<Float32> buffer;
		std::vector<char> list;
	};

	virtual const std::vector<ParamSpec>& params(AudioUnitScope scope) = 0;
	virtual bool metered(AudioUnitScope scope) { return scope == kAudioUnitScope_Input || scope == kAudioUnitScope_Output; }
	virtual bool wantsInput(UInt32) { return true; }
	virtual OSStatus mix(UInt32 start, UInt32 frames) = 0;

	AUElement* CreateElement(AudioUnitScope scope, AudioUnitElement element) override
	{
		AUElement* e = AUBase::CreateElement(scope, element);
		if (scope < 3)
			for (const ParamSpec& p : elementParams(scope))
				e->SetParameter(p.id, p.value);
		return e;
	}
	// CreateElement() is needed before the derived class exists, so it cannot be asked
	void setDefaults(AudioUnitScope scope, const std::vector<ParamSpec>& specs)
	{
		m_defaults[scope] = &specs;
		for (UInt32 i = 0; i < GetScope(scope).GetNumberOfElements(); i++)
			for (const ParamSpec& p : specs)
				GetScope(scope).GetElement(i)->SetParameter(p.id, p.value);
	}
	const std::vector<ParamSpec>& elementParams(AudioUnitScope scope)
	{
		static const std::vector<ParamSpec> none;
		return m_defaults[scope] ? *m_defaults[scope] : none;
	}

	// The value of a parameter over a slice: a line, constant unless it is being ramped
	struct Line { Float32 value, step; };
	Line line(AUElement* element, AudioUnitParameterID id)
	{
		Float32 start, end, step;
		element->GetRampSliceStartEnd(id, start, end, step);
		return { start, step };
	}

	void pull(UInt32 i, const AudioTimeStamp& ts, UInt32 frames)
	{
		Port& port = m_ports[i];
		port.active = false;
		if (!HasInput(i) || !wantsInput(i))
			return;
		AudioBufferList* list = (AudioBufferList*) port.list.data();
		list->mNumberBuffers = port.channels;
		for (UInt32 c = 0; c < port.channels; c++)
			list->mBuffers[c] = { 1, UInt32(frames * 4), port.buffer.empty() ? nullptr : port.buffer.data() + size_t(c) * GetMaxFramesPerSlice() };
		AudioUnitRenderActionFlags flags = 0;
		OSStatus status = port.converter->pull(flags, ts, frames, *list);
		if (status != noErr)
		{
			SetRenderError(status);
			return;
		}
		port.active = true;
		for (UInt32 c = 0; c < port.channels; c++)
			port.data[c] = (const Float32*) list->mBuffers[c].mData;

		ElementMeters& m = m_inputMeters[i];
		if (m.enabled)
			measure(m, m.pre, port.data.data(), port.channels, frames, GetStreamFormat(kAudioUnitScope_Output, 0).mSampleRate);
	}

	bool prepareOutputs(UInt32 rendered, UInt32 frames)
	{
		m_outputs.clear();
		for (UInt32 o = 0; o < Outputs().GetNumberOfElements(); o++)
		{
			AUOutputElement* element = GetOutput(o);
			if (o != rendered)
				element->PrepareBuffer(frames);
			AudioBufferList& list = element->GetBufferList();
			for (UInt32 b = 0; b < list.mNumberBuffers; b++)
			{
				if (!list.mBuffers[b].mData || m_outputs.size() == m_outputs.capacity())
					return false;
				memset(list.mBuffers[b].mData, 0, frames * 4);
				m_outputs.push_back((Float32*) list.mBuffers[b].mData);
			}
		}
		return true;
	}

	static void measure(ElementMeters& m, std::vector<Meter>& meters, const Float32* const* data, UInt32 channels, UInt32 frames, Float64 rate)
	{
		for (UInt32 c = 0; c < channels && c < meters.size(); c++)
		{
			meters[c].process(data[c], frames, 1, rate);
			for (UInt32 i = 0; i < frames; i++)
			{
				const Float32 v = std::fabs(data[c][i]);
				if (std::isnan(v))
					m.clipping.sawNotANumber = true;
				else if (std::isinf(v))
					m.clipping.sawInfinity = true;
				else
					m.clipping.peakValueSinceLastCall = std::max(m.clipping.peakValueSinceLastCall, v);
			}
		}
	}
	ElementMeters* meters(AudioUnitScope scope, AudioUnitElement element)
	{
		std::vector<ElementMeters>& list = scope == kAudioUnitScope_Input ? m_inputMeters : m_outputMeters;
		if (list.size() < GetScope(scope).GetNumberOfElements() && !IsInitialized())
			list.resize(GetScope(scope).GetNumberOfElements());
		return element < list.size() ? &list[element] : nullptr;
	}

	std::vector<Port> m_ports;
	std::vector<Float32*> m_outputs;	// all channels of all outputs, while rendering
	std::vector<ElementMeters> m_inputMeters, m_outputMeters;
private:
	static bool isMeter(AudioUnitParameterID id) { return id >= 1000 && id < 9000 && id % 1000 < 512; }

	void setUpMeters(std::vector<ElementMeters>& list, AudioUnitScope scope)
	{
		list.resize(GetScope(scope).GetNumberOfElements());
		size_t channels = 0;
		for (size_t i = 0; i < list.size(); i++)
		{
			const UInt32 n = GetStreamFormat(scope, i).mChannelsPerFrame;
			list[i].pre.assign(n, Meter());
			list[i].post.assign(n, Meter());
			channels += n;
		}
		if (scope == kAudioUnitScope_Output)
			m_outputs.reserve(channels);
	}
	void meterOutputs(UInt32 frames)
	{
		size_t first = 0;
		for (size_t o = 0; o < m_outputMeters.size(); o++)
		{
			const UInt32 channels = m_outputMeters[o].post.size();
			if (m_outputMeters[o].enabled)
				measure(m_outputMeters[o], m_outputMeters[o].post, m_outputs.data() + first, channels, frames, GetStreamFormat(kAudioUnitScope_Output, 0).mSampleRate);
			first += channels;
		}
	}
	virtual OSStatus meterValue(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, AudioUnitParameterValue& value)
	{
		if (!metered(scope))
			return kAudioUnitErr_InvalidParameter;
		if (element >= GetScope(scope).GetNumberOfElements())
			return kAudioUnitErr_InvalidElement;
		const ElementMeters* m = meters(scope, element);
		return readMeter(id, m, id % 1000, value);
	}
protected:
	OSStatus readMeter(AudioUnitParameterID id, const ElementMeters* m, UInt32 channel, AudioUnitParameterValue& value)
	{
		const bool linear = id >= 5000;
		const UInt32 kind = id / 1000 - (linear ? 4 : 0);
		value = linear ? 0 : -120;
		if (!m || !m->enabled || m->post.empty())
			return noErr;
		if (channel >= m->post.size())
			return kAudioUnitErr_InvalidParameter;
		// an output has one level, and what an input delivers is only turned down by its volume
		const Meter& meter = kind <= 2 && !m->pre.empty() && m->pre[channel].peak > 0 ? m->pre[channel] : m->post[channel];
		const Float32 level = kind % 2 ? meter.average : meter.peak;
		value = linear ? level : toDB(level);
		return noErr;
	}
private:
	const std::vector<ParamSpec>* m_defaults[3] = {};
	bool m_allMetering = false;
};

// MARK: StereoMixer and MultiChannelMixer

static const std::vector<ParamSpec> kNothing;
static const std::vector<ParamSpec> kVolumeOnly = { { 0, "volume", kAudioUnitParameterUnit_LinearGain, 0, 1, 1 } };
static const std::vector<ParamSpec> kStereoMixerInput = {
	{ kStereoMixerParam_Volume, "volume", kAudioUnitParameterUnit_LinearGain, 0, 1, 1 },
	{ kStereoMixerParam_Pan, "pan", kAudioUnitParameterUnit_EqualPowerCrossfade, 0, 1, 0.5 },
};
static const std::vector<ParamSpec> kMultiChannelMixerInput = {
	{ kMultiChannelMixerParam_Volume, "volume", kAudioUnitParameterUnit_LinearGain, 0, 1, 1 },
	{ kMultiChannelMixerParam_Enable, "enable", kAudioUnitParameterUnit_Boolean, 0, 1, 1 },
	{ kMultiChannelMixerParam_Pan, "pan", kAudioUnitParameterUnit_Pan, -1, 1, 0 },
};
static const std::vector<ParamSpec> kMultiChannelMixerOutput = {
	{ kMultiChannelMixerParam_Volume, "volume", kAudioUnitParameterUnit_LinearGain, 0, 1, 1 },
	{ kMultiChannelMixerParam_Pan, "pan", kAudioUnitParameterUnit_Pan, -1, 1, 0 },
};

// Inputs with one or two channels, or as many as the output, into one output
class PanningMixerUnit : public MixerUnit
{
public:
	PanningMixerUnit(AudioComponentInstance instance, bool stereoOnly) : MixerUnit(instance, stereoOnly ? 1 : 8, 1), m_stereoOnly(stereoOnly)
	{
		setDefaults(kAudioUnitScope_Input, stereoOnly ? kStereoMixerInput : kMultiChannelMixerInput);
		setDefaults(kAudioUnitScope_Output, stereoOnly ? kVolumeOnly : kMultiChannelMixerOutput);
	}
	bool BusCountWritable(AudioUnitScope scope) override { return scope == kAudioUnitScope_Input; }
	OSStatus Initialize() override
	{
		const UInt32 out = GetStreamFormat(kAudioUnitScope_Output, 0).mChannelsPerFrame;
		if (m_stereoOnly && out != 2)
			return kAudioUnitErr_FormatNotSupported;
		for (UInt32 i = 0; i < Inputs().GetNumberOfElements(); i++)
		{
			const UInt32 in = GetStreamFormat(kAudioUnitScope_Input, i).mChannelsPerFrame;
			if (in > 2 && (m_stereoOnly || in != out))
				return kAudioUnitErr_FormatNotSupported;
		}
		return MixerUnit::Initialize();
	}
	UInt32 SupportedNumChannels(const AUChannelInfo** info) override
	{
		static const AUChannelInfo kStereo[] = { { 1, 2 }, { 2, 2 } };
		static const AUChannelInfo kAny[] = { { 1, 1 }, { 1, 2 }, { 2, 1 }, { 2, 2 }, { -1, -1 } };
		if (info)
			*info = m_stereoOnly ? kStereo : kAny;
		return m_stereoOnly ? 2 : 5;
	}
protected:
	const std::vector<ParamSpec>& params(AudioUnitScope scope) override
	{
		return scope == kAudioUnitScope_Input ? (m_stereoOnly ? kStereoMixerInput : kMultiChannelMixerInput)
			: scope == kAudioUnitScope_Output ? (m_stereoOnly ? kVolumeOnly : kMultiChannelMixerOutput) : kNothing;
	}
	bool wantsInput(UInt32 i) override
	{
		return m_stereoOnly || GetInput(i)->GetParameter(kMultiChannelMixerParam_Enable) >= 0.5f || !mParamList.empty();
	}
	// -1 ... 1 to the gain of a side. The center leaves both sides alone; moving away turns
	// the other side down.
	static Float32 sideGain(Float32 pan, UInt32 side)
	{
		pan = std::max(-1.0f, std::min(1.0f, pan));
		return std::min(1.0f, side ? 1 + pan : 1 - pan);
	}
	OSStatus mix(UInt32 start, UInt32 frames) override
	{
		const UInt32 outputs = m_outputs.size();
		AUElement* master = GetOutput(0);
		const Line volume = line(master, 0), masterPan = m_stereoOnly ? Line { 0, 0 } : line(master, kMultiChannelMixerParam_Pan);
		for (UInt32 i = 0; i < m_ports.size(); i++)
		{
			const Port& port = m_ports[i];
			if (!port.active)
				continue;
			AUElement* element = GetInput(i);
			if (!m_stereoOnly && element->GetParameter(kMultiChannelMixerParam_Enable) < 0.5f)
				continue;
			const Line gain = line(element, 0);
			Line pan = line(element, m_stereoOnly ? int(kStereoMixerParam_Pan) : int(kMultiChannelMixerParam_Pan));
			if (m_stereoOnly)
				pan = { pan.value * 2 - 1, pan.step * 2 };
			const bool steady = !gain.step && !pan.step && !volume.step && !masterPan.step;

			// mono goes everywhere on the way to stereo, stereo is added up on the way to mono
			for (UInt32 o = 0; o < outputs; o++)
				for (UInt32 c = 0; c < port.channels; c++)
				{
					if (port.channels > 1 && outputs > 1 && c != o)
						continue;
					if (port.channels == 1 && o > 1)
						continue;
					const bool panned = outputs == 2;
					const Float32* from = port.data[c] + start;
					Float32* to = m_outputs[o] + start;
					const Float32 sum = port.channels == 2 && outputs == 1 ? 0.5f : 1;
					if (steady)
					{
						const Float32 g = sum * gain.value * volume.value * (panned ? sideGain(pan.value, o) * sideGain(masterPan.value, o) : 1);
						for (UInt32 n = 0; n < frames; n++)
							to[n] += from[n] * g;
					}
					else
						for (UInt32 n = 0; n < frames; n++)
							to[n] += from[n] * sum * (gain.value + gain.step * n) * (volume.value + volume.step * n)
								* (panned ? sideGain(pan.value + pan.step * n, o) * sideGain(masterPan.value + masterPan.step * n, o) : 1);
				}
			ElementMeters& m = m_inputMeters[i];
			if (m.enabled)
				for (UInt32 c = 0; c < port.channels; c++)
				{
					m.post[c].average = m.pre[c].average * gain.value;
					m.post[c].peak = m.pre[c].peak * gain.value;
				}
		}
		return noErr;
	}
private:
	const bool m_stereoOnly;
};

class StereoMixerUnit : public PanningMixerUnit
{
public:
	StereoMixerUnit(AudioComponentInstance instance) : PanningMixerUnit(instance, true) {}
};
class MultiChannelMixerUnit : public PanningMixerUnit
{
public:
	MultiChannelMixerUnit(AudioComponentInstance instance) : PanningMixerUnit(instance, false) {}
};

// MARK: MatrixMixer

static const std::vector<ParamSpec> kMatrixChannel = {
	{ kMatrixMixerParam_Volume, "volume", kAudioUnitParameterUnit_LinearGain, 0, 1, 1 },
	{ kMatrixMixerParam_Enable, "enable", kAudioUnitParameterUnit_Boolean, 0, 1, 1 },
};

// Every channel of every input to every channel of every output. Channels are counted through
// all elements of a scope and are the "elements" of the parameters; the global scope's
// element is 0xFFFFFFFF or 0 for the master volume, else (input << 16) | output.
class MatrixMixerUnit : public MixerUnit
{
public:
	MatrixMixerUnit(AudioComponentInstance instance) : MixerUnit(instance, 1, 1) { resizeMatrix(); }

	bool BusCountWritable(AudioUnitScope scope) override { return scope == kAudioUnitScope_Input || scope == kAudioUnitScope_Output; }
	OSStatus Initialize() override
	{
		for (UInt32 o = 1; o < Outputs().GetNumberOfElements(); o++)
			if (GetStreamFormat(kAudioUnitScope_Output, o).mSampleRate != GetStreamFormat(kAudioUnitScope_Output, 0).mSampleRate)
				return kAudioUnitErr_FormatNotSupported;
		resizeMatrix();
		return MixerUnit::Initialize();
	}
	UInt32 SupportedNumChannels(const AUChannelInfo** info) override
	{
		static const AUChannelInfo kAny[] = { { -1, -2 } };
		if (info)
			*info = kAny;
		return 1;
	}

	OSStatus GetPropertyInfo(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, UInt32& size, Boolean& writable) override
	{
		if (id == kAudioUnitProperty_MatrixDimensions || id == kAudioUnitProperty_MatrixLevels)
		{
			if (scope != kAudioUnitScope_Global)
				return kAudioUnitErr_InvalidScope;
			resizeMatrix();
			size = id == kAudioUnitProperty_MatrixDimensions ? 2 * sizeof(UInt32) : UInt32((m_in.size() + 1) * (m_out.size() + 1) * sizeof(Float32));
			writable = id == kAudioUnitProperty_MatrixLevels;
			return noErr;
		}
		return MixerUnit::GetPropertyInfo(id, scope, element, size, writable);
	}
	OSStatus GetProperty(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, void* data) override
	{
		if (id == kAudioUnitProperty_MatrixDimensions)
		{
			((UInt32*) data)[0] = m_in.size();
			((UInt32*) data)[1] = m_out.size();
			return noErr;
		}
		if (id == kAudioUnitProperty_MatrixLevels)
		{
			// a row per input channel; the last column has the inputs' volumes, the last row
			// the outputs', the corner the master volume
			Float32* v = (Float32*) data;
			for (size_t i = 0; i <= m_in.size(); i++)
				for (size_t o = 0; o <= m_out.size(); o++)
					*v++ = i < m_in.size() ? (o < m_out.size() ? m_levels[i * m_out.size() + o].value : m_in[i].volume.value)
						: (o < m_out.size() ? m_out[o].volume.value : m_master.volume.value);
			return noErr;
		}
		return MixerUnit::GetProperty(id, scope, element, data);
	}
	OSStatus SetProperty(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, const void* data, UInt32 size) override
	{
		if (id == kAudioUnitProperty_MatrixDimensions)
			return kAudioUnitErr_PropertyNotWritable;
		if (id == kAudioUnitProperty_MatrixLevels)
		{
			resizeMatrix();
			if (size != (m_in.size() + 1) * (m_out.size() + 1) * sizeof(Float32))
				return kAudioUnitErr_InvalidPropertyValue;
			const Float32* v = (const Float32*) data;
			for (size_t i = 0; i <= m_in.size(); i++)
				for (size_t o = 0; o <= m_out.size(); o++, v++)
					(i < m_in.size() ? (o < m_out.size() ? m_levels[i * m_out.size() + o] : m_in[i].volume)
						: (o < m_out.size() ? m_out[o].volume : m_master.volume)) = { *v, 0, 0 };
			return noErr;
		}
		OSStatus status = MixerUnit::SetProperty(id, scope, element, data, size);
		if (!IsInitialized())
			resizeMatrix();
		return status;
	}

	OSStatus GetParameter(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, AudioUnitParameterValue& value) override
	{
		if (id >= 1000)
			return MixerUnit::GetParameter(id, scope, element, value);
		Point* p;
		bool* enabled;
		OSStatus status = find(id, scope, element, &p, &enabled);
		if (status == noErr)
			value = p ? p->value : *enabled;
		return status;
	}
	OSStatus SetParameter(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, AudioUnitParameterValue value, UInt32) override
	{
		Point* p;
		bool* enabled;
		if (std::isnan(value))
			return kAudioUnitErr_InvalidParameter;
		OSStatus status = find(id, scope, element, &p, &enabled);
		if (status == noErr)
		{
			if (p)
				*p = { value, 0, 0 };
			else
				*enabled = value >= 0.5f;
		}
		return status;
	}
	// The events address channels, not elements, so they are kept with the points themselves
	OSStatus ScheduleParameter(const AudioUnitParameterEvent* events, UInt32 count) override
	{
		for (UInt32 i = 0; i < count; i++)
		{
			const AudioUnitParameterEvent& e = events[i];
			Point* p;
			bool* enabled;
			OSStatus status = find(e.parameter, e.scope, e.element, &p, &enabled);
			if (status != noErr)
				return status;
			if (e.eventType == kParameterEvent_Immediate && e.eventValues.immediate.bufferOffset == 0)
				SetParameter(e.parameter, e.scope, e.element, e.eventValues.immediate.value, 0);
			else if (m_events.size() < m_events.capacity())
				m_events.push_back(e);
			else
				return kAudioUnitErr_InvalidPropertyValue;
		}
		return noErr;
	}

	OSStatus SaveState(CFPropertyListRef* out) override
	{
		OSStatus status = MixerUnit::SaveState(out);
		if (status != noErr)
			return status;
		resizeMatrix();
		std::vector<Float32> levels((m_in.size() + 1) * (m_out.size() + 1));
		GetProperty(kAudioUnitProperty_MatrixLevels, kAudioUnitScope_Global, 0, levels.data());
		std::vector<UInt32> swapped = { CFSwapInt32HostToBig(m_in.size()), CFSwapInt32HostToBig(m_out.size()) };
		for (Float32 v : levels)
		{
			UInt32 bits;
			memcpy(&bits, &v, 4);
			swapped.push_back(CFSwapInt32HostToBig(bits));
		}
		for (const std::vector<Channel>* list : { &m_in, &m_out })
			for (const Channel& c : *list)
				swapped.push_back(CFSwapInt32HostToBig(c.enabled));
		CFDataRef data = CFDataCreate(nullptr, (const UInt8*) swapped.data(), swapped.size() * 4);
		CFDictionarySetValue((CFMutableDictionaryRef) *out, CFSTR("matrix levels"), data);
		CFRelease(data);
		return noErr;
	}
	OSStatus RestoreState(CFPropertyListRef in) override
	{
		OSStatus status = MixerUnit::RestoreState(in);
		if (status != noErr)
			return status;
		CFDataRef data = (CFDataRef) CFDictionaryGetValue((CFDictionaryRef) in, CFSTR("matrix levels"));
		if (!data)
			return noErr;
		resizeMatrix();
		if (CFGetTypeID(data) != CFDataGetTypeID() || size_t(CFDataGetLength(data)) != 4 * (2 + (m_in.size() + 1) * (m_out.size() + 1) + m_in.size() + m_out.size()))
			return kAudioUnitErr_InvalidPropertyValue;	// made for other dimensions
		const UInt32* words = (const UInt32*) CFDataGetBytePtr(data);
		if (CFSwapInt32BigToHost(words[0]) != m_in.size() || CFSwapInt32BigToHost(words[1]) != m_out.size())
			return kAudioUnitErr_InvalidPropertyValue;
		words += 2;
		std::vector<Float32> levels((m_in.size() + 1) * (m_out.size() + 1));
		for (Float32& v : levels)
		{
			const UInt32 bits = CFSwapInt32BigToHost(*words++);
			memcpy(&v, &bits, 4);
		}
		SetProperty(kAudioUnitProperty_MatrixLevels, kAudioUnitScope_Global, 0, levels.data(), levels.size() * 4);
		for (std::vector<Channel>* list : { &m_in, &m_out })
			for (Channel& c : *list)
				c.enabled = *words++ != 0;
		return noErr;
	}

	OSStatus GetParameterList(AudioUnitScope scope, AudioUnitParameterID* list, UInt32& count) override
	{
		count = params(scope).size();
		for (UInt32 i = 0; list && i < count; i++)
			list[i] = params(scope)[i].id;
		if (metered(scope))
		{
			for (int i = 0; list && i < 4; i++)
				list[count + i] = kMeterPreAverage * (i + 1);
			count += 4;
		}
		return noErr;
	}
protected:
	struct Point { Float32 value, step; UInt32 rampFrames; };
	struct Channel { Point volume = { 1, 0, 0 }; bool enabled = true; };

	const std::vector<ParamSpec>& params(AudioUnitScope scope) override { return scope == kAudioUnitScope_Global ? kVolumeOnly : kMatrixChannel; }

	OSStatus find(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, Point** point, bool** enabled)
	{
		if (!IsInitialized())
			resizeMatrix();
		*point = nullptr;
		*enabled = nullptr;
		if (id != kMatrixMixerParam_Volume && id != kMatrixMixerParam_Enable)
			return kAudioUnitErr_InvalidParameter;
		Channel* channel;
		switch (scope)
		{
			case kAudioUnitScope_Input:
			case kAudioUnitScope_Output:
			{
				std::vector<Channel>& list = scope == kAudioUnitScope_Input ? m_in : m_out;
				if (element >= list.size())
					return kAudioUnitErr_InvalidElement;
				channel = &list[element];
				break;
			}
			case kAudioUnitScope_Global:
				if (id != kMatrixMixerParam_Volume)
					return kAudioUnitErr_InvalidParameter;
				if (element == 0xffffffff)
				{
					channel = &m_master;
					break;
				}
				if ((element >> 16) >= m_in.size() || (element & 0xffff) >= m_out.size())
					return kAudioUnitErr_InvalidElement;
				*point = &m_levels[(element >> 16) * m_out.size() + (element & 0xffff)];
				return noErr;
			default:
				return kAudioUnitErr_InvalidScope;
		}
		if (id == kMatrixMixerParam_Volume)
			*point = &channel->volume;
		else
			*enabled = &channel->enabled;
		return noErr;
	}

	// Keeps what was set for channels that remain
	void resizeMatrix()
	{
		size_t in = 0, out = 0;
		for (UInt32 i = 0; i < Inputs().GetNumberOfElements(); i++)
			in += GetStreamFormat(kAudioUnitScope_Input, i).mChannelsPerFrame;
		for (UInt32 i = 0; i < Outputs().GetNumberOfElements(); i++)
			out += GetStreamFormat(kAudioUnitScope_Output, i).mChannelsPerFrame;
		if (in == m_in.size() && out == m_out.size())
			return;
		std::vector<Point> levels(in * out, Point { 0, 0, 0 });
		for (size_t i = 0; i < std::min(in, m_in.size()); i++)
			for (size_t o = 0; o < std::min(out, m_out.size()); o++)
				levels[i * out + o] = m_levels[i * m_out.size() + o];
		m_levels.swap(levels);
		m_in.resize(in);
		m_out.resize(out);
		m_events.reserve(1024);
	}

	OSStatus mix(UInt32, UInt32 frames) override
	{
		// split at the events, which are few
		UInt32 at = 0;
		while (at < frames)
		{
			UInt32 next = frames;
			for (size_t e = 0; e < m_events.size();)
			{
				const AudioUnitParameterEvent& event = m_events[e];
				const bool ramp = event.eventType == kParameterEvent_Ramped;
				const SInt32 start = ramp ? event.eventValues.ramp.startBufferOffset : event.eventValues.immediate.bufferOffset;
				if (start > SInt32(at))
				{
					next = std::min<UInt32>(next, start);
					e++;
					continue;
				}
				Point* p;
				bool* enabled;
				if (find(event.parameter, event.scope, event.element, &p, &enabled) == noErr)
				{
					if (!ramp)
						SetParameter(event.parameter, event.scope, event.element, event.eventValues.immediate.value, 0);
					else if (!p)
						*enabled = event.eventValues.ramp.endValue >= 0.5f;
					else if (start + SInt32(event.eventValues.ramp.durationInFrames) <= SInt32(at))
						*p = { event.eventValues.ramp.endValue, 0, 0 };
					else
					{
						const Float32 step = (event.eventValues.ramp.endValue - event.eventValues.ramp.startValue) / event.eventValues.ramp.durationInFrames;
						*p = { event.eventValues.ramp.startValue + step * (SInt32(at) - start), step, UInt32(start + event.eventValues.ramp.durationInFrames - at) };
					}
				}
				m_events.erase(m_events.begin() + e);
			}
			forEachPoint([&](Point& p) {
				if (p.rampFrames)
					next = std::min(next, at + p.rampFrames);
			});
			mixPart(at, next - at);
			const UInt32 done = next - at;
			forEachPoint([&](Point& p) {
				if (!p.rampFrames)
					return;
				p.value += p.step * done;
				if (!(p.rampFrames -= std::min(done, p.rampFrames)))
					p.step = 0;
			});
			at = next;
		}
		// a ramp only covers the slice it was scheduled for
		forEachPoint([](Point& p) { p.step = 0; p.rampFrames = 0; });
		return noErr;
	}
	template <typename F> void forEachPoint(F f)
	{
		f(m_master.volume);
		for (Channel& c : m_in)
			f(c.volume);
		for (Channel& c : m_out)
			f(c.volume);
		for (Point& p : m_levels)
			f(p);
	}
	void mixPart(UInt32 start, UInt32 frames)
	{
		size_t in = 0;
		for (Port& port : m_ports)
			for (UInt32 c = 0; c < port.channels; c++, in++)
			{
				if (!port.active || !m_in[in].enabled)
					continue;
				const Float32* from = port.data[c] + start;
				for (size_t o = 0; o < m_out.size(); o++)
				{
					const Point &level = m_levels[in * m_out.size() + o], &source = m_in[in].volume, &sink = m_out[o].volume, &master = m_master.volume;
					if (!m_out[o].enabled || (!level.value && !level.step))
						continue;
					Float32* to = m_outputs[o] + start;
					if (!level.step && !source.step && !sink.step && !master.step)
					{
						const Float32 g = level.value * source.value * sink.value * master.value;
						for (UInt32 n = 0; n < frames; n++)
							to[n] += from[n] * g;
					}
					else
						for (UInt32 n = 0; n < frames; n++)
							to[n] += from[n] * (level.value + level.step * n) * (source.value + source.step * n) * (sink.value + sink.step * n) * (master.value + master.step * n);
				}
			}
	}
	OSStatus meterValue(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, AudioUnitParameterValue& value) override
	{
		if (!metered(scope))
			return kAudioUnitErr_InvalidParameter;
		// the element is a channel here as well
		for (UInt32 e = 0; e < GetScope(scope).GetNumberOfElements(); e++)
		{
			const UInt32 channels = GetStreamFormat(scope, e).mChannelsPerFrame;
			if (element < channels)
			{
				OSStatus status = readMeter(id, meters(scope, e), element, value);
				const UInt32 kind = id / 1000 - (id >= 5000 ? 4 : 0);
				if (status == noErr && scope == kAudioUnitScope_Input && kind >= 3)
				{
					Float32 volume = 1;
					GetParameter(kMatrixMixerParam_Volume, scope, element, volume);
					value = id >= 5000 ? value * volume : std::max(-120.0f, value + toDB(volume));
				}
				return status;
			}
			element -= channels;
		}
		return kAudioUnitErr_InvalidElement;
	}
private:
	std::vector<Channel> m_in, m_out;
	Channel m_master;	// only its volume
	std::vector<Point> m_levels;
	std::vector<AudioUnitParameterEvent> m_events;
};

// MARK: Merger and splitters

// The channels of two inputs, one after the other, are those of the output
class MergerUnit : public MixerUnit
{
public:
	MergerUnit(AudioComponentInstance instance) : MixerUnit(instance, 2, 1)
	{
		CAStreamBasicDescription mono;
		mono.SetAUCanonical(1, false);
		mono.mSampleRate = kAUDefaultSampleRate;
		for (UInt32 i = 0; i < 2; i++)
			GetInput(i)->SetStreamFormat(mono);
	}
	OSStatus Initialize() override
	{
		if (GetStreamFormat(kAudioUnitScope_Input, 0).mChannelsPerFrame + GetStreamFormat(kAudioUnitScope_Input, 1).mChannelsPerFrame
			!= GetStreamFormat(kAudioUnitScope_Output, 0).mChannelsPerFrame)
			return kAudioUnitErr_FormatNotSupported;
		return MixerUnit::Initialize();
	}
	UInt32 SupportedNumChannels(const AUChannelInfo** info) override
	{
		static const AUChannelInfo kAny[] = { { -1, -2 } };
		if (info)
			*info = kAny;
		return 1;
	}
protected:
	const std::vector<ParamSpec>& params(AudioUnitScope) override { return kNothing; }
	bool metered(AudioUnitScope) override { return false; }
	OSStatus mix(UInt32 start, UInt32 frames) override
	{
		size_t o = 0;
		for (Port& port : m_ports)
			for (UInt32 c = 0; c < port.channels; c++, o++)
				if (port.active)
					memcpy(m_outputs[o] + start, port.data[c] + start, frames * 4);
		return noErr;
	}
};

// Every output gets the same
class SplitterUnit : public AUBase
{
public:
	SplitterUnit(AudioComponentInstance instance, bool multi = false) : AUBase(instance, 1, 2), m_multi(multi) { CreateElements(); }
	OSStatus Version() override { return 0x10600; }
	bool CanScheduleParameters() const override { return false; }
	bool StreamFormatWritable(AudioUnitScope, AudioUnitElement) override { return !IsInitialized(); }
	bool BusCountWritable(AudioUnitScope scope) override { return m_multi && scope == kAudioUnitScope_Output; }
	// what comes in is what goes out, so there is only one format
	OSStatus ChangeStreamFormat(AudioUnitScope, AudioUnitElement, const CAStreamBasicDescription&, const CAStreamBasicDescription& format) override
	{
		OSStatus status = GetInput(0)->SetStreamFormat(format);
		for (UInt32 o = 0; o < Outputs().GetNumberOfElements() && status == noErr; o++)
			status = GetOutput(o)->SetStreamFormat(format);
		PropertyChanged(kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0);
		for (UInt32 o = 0; o < Outputs().GetNumberOfElements(); o++)
			PropertyChanged(kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, o);
		return status;
	}
	OSStatus SetBusCount(AudioUnitScope scope, UInt32 count) override
	{
		if (!count)
			return kAudioUnitErr_InvalidPropertyValue;
		OSStatus status = AUBase::SetBusCount(scope, count);
		for (UInt32 o = 0; o < Outputs().GetNumberOfElements() && status == noErr; o++)
			status = GetOutput(o)->SetStreamFormat(GetStreamFormat(kAudioUnitScope_Input, 0));
		return status;
	}
	OSStatus Initialize() override
	{
		const CAStreamBasicDescription& in = GetStreamFormat(kAudioUnitScope_Input, 0);
		for (UInt32 o = 0; o < Outputs().GetNumberOfElements(); o++)
			if (!GetStreamFormat(kAudioUnitScope_Output, o).IsEqual(in, false))
				return kAudioUnitErr_FormatNotSupported;
		return noErr;
	}
	OSStatus RenderBus(AudioUnitRenderActionFlags& flags, const AudioTimeStamp& ts, UInt32 bus, UInt32 frames) override
	{
		if (!HasInput(0))
			return kAudioUnitErr_NoConnection;
		if (NeedsToRender(ts))
		{
			AudioUnitRenderActionFlags sourceFlags = 0;
			m_status = PullInput(0, sourceFlags, ts, frames);
			m_silent = sourceFlags & kAudioUnitRenderAction_OutputIsSilence;
			m_rendered = frames;
		}
		if (m_status != noErr)
			return m_status;
		if (frames > m_rendered)
			return kAudio_ParamError;
		GetInput(0)->CopyBufferContentsTo(GetOutput(bus)->GetBufferList());
		flags |= m_silent;
		return noErr;
	}
private:
	const bool m_multi;
	OSStatus m_status = noErr;
	AudioUnitRenderActionFlags m_silent = 0;
	UInt32 m_rendered = 0;
};
class MultiSplitterUnit : public SplitterUnit
{
public:
	MultiSplitterUnit(AudioComponentInstance instance) : SplitterUnit(instance, true) {}
};

#pragma GCC visibility pop
#pragma GCC visibility push(default)
AUDIOCOMPONENT_ENTRY(AUBaseFactory, StereoMixerUnit)
AUDIOCOMPONENT_ENTRY(AUBaseFactory, MultiChannelMixerUnit)
AUDIOCOMPONENT_ENTRY(AUBaseFactory, MatrixMixerUnit)
AUDIOCOMPONENT_ENTRY(AUBaseFactory, MergerUnit)
AUDIOCOMPONENT_ENTRY(AUBaseFactory, SplitterUnit)
AUDIOCOMPONENT_ENTRY(AUBaseFactory, MultiSplitterUnit)
#pragma GCC visibility pop
