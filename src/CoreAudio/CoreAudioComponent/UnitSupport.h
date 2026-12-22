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

#ifndef CAC_UNITSUPPORT_H
#define CAC_UNITSUPPORT_H
#include "AUBase.h"
#include "AUEffectBase.h"
#include <AudioToolbox/AudioConverter.h>
#include <AudioToolbox/AudioUnitParameters.h>
#include <AudioToolbox/AudioUnitProperties.h>
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <vector>

// What a unit publishes about a parameter
struct ParamSpec
{
	AudioUnitParameterID id;
	const char* name;
	AudioUnitParameterUnit unit;
	Float32 min, max, value;
	AudioUnitParameterOptions flags = 0;		// besides being readable, writable and rampable
	std::initializer_list<const char*> strings = {};	// for indexed parameters
};

enum {
	kNyquist = 0,	// as a maximum: half the sample rate
	kMeter = kAudioUnitParameterFlag_MeterReadOnly,
};

struct PresetSpec
{
	const char* name;
	std::initializer_list<std::pair<AudioUnitParameterID, Float32>> values;
};

inline CFStringRef makeString(const char* text) { return CFStringCreateWithCString(nullptr, text, kCFStringEncodingUTF8); }

// Describes the parameters of a list; false when `id` is not in it
bool describeParameter(const ParamSpec* specs, size_t count, Float64 sampleRate, AudioUnitParameterID id, AudioUnitParameterInfo& info);
CFArrayRef copyParameterStrings(const ParamSpec* specs, size_t count, AudioUnitParameterID id);


// A unit whose global parameters and factory presets come from tables
template <class Base>
class TableUnit : public Base
{
public:
	template <typename... Args>
	TableUnit(const std::vector<ParamSpec>& params, const std::vector<PresetSpec>& presets, Args&&... args)
		: Base(std::forward<Args>(args)...), m_params(params), m_presets(presets), m_presetStorage(presets.size())
	{
		Base::CreateElements();
		for (const ParamSpec& p : m_params)
			Base::Globals()->SetParameter(p.id, p.value);
		for (size_t i = 0; i < m_presetStorage.size(); i++)
			m_presetStorage[i] = { SInt32(i), makeString(m_presets[i].name) };
		if (!m_presetStorage.empty())
			Base::SetAFactoryPresetAsCurrent(m_presetStorage[0]);
	}
	~TableUnit()
	{
		for (AUPreset& p : m_presetStorage)
			CFRelease(p.presetName);
	}

	OSStatus Version() override { return 0x10600; }

	OSStatus GetParameterInfo(AudioUnitScope scope, AudioUnitParameterID id, AudioUnitParameterInfo& info) override
	{
		if (scope != kAudioUnitScope_Global)
			return kAudioUnitErr_InvalidScope;
		return describeParameter(m_params.data(), m_params.size(), Base::GetStreamFormat(kAudioUnitScope_Output, 0).mSampleRate, id, info) ? OSStatus(noErr) : OSStatus(kAudioUnitErr_InvalidParameter);
	}
	OSStatus GetParameterValueStrings(AudioUnitScope scope, AudioUnitParameterID id, CFArrayRef* out) override
	{
		CFArrayRef strings = scope == kAudioUnitScope_Global ? copyParameterStrings(m_params.data(), m_params.size(), id) : nullptr;
		if (!strings)
			return kAudioUnitErr_InvalidProperty;
		if (out)
			*out = strings;
		else
			CFRelease(strings);
		return noErr;
	}
	OSStatus GetPresets(CFArrayRef* out) const override
	{
		if (m_presetStorage.empty())
			return kAudioUnitErr_InvalidProperty;
		if (out)
		{
			CFMutableArrayRef array = CFArrayCreateMutable(nullptr, m_presetStorage.size(), nullptr);
			for (const AUPreset& p : m_presetStorage)
				CFArrayAppendValue(array, &p);
			*out = array;
		}
		return noErr;
	}
	OSStatus NewFactoryPresetSet(const AUPreset& preset) override
	{
		if (preset.presetNumber < 0 || size_t(preset.presetNumber) >= m_presets.size())
			return kAudioUnitErr_InvalidPropertyValue;
		for (const ParamSpec& p : m_params)
			if (!(p.flags & kMeter))
				Base::Globals()->SetParameter(p.id, p.value);
		for (const auto& v : m_presets[preset.presetNumber].values)
			Base::Globals()->SetParameter(v.first, v.second);
		Base::SetAFactoryPresetAsCurrent(m_presetStorage[preset.presetNumber]);
		return noErr;
	}
	// AUBase takes any value for a parameter; there are no others than the published ones here
	OSStatus SetParameter(AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement element, AudioUnitParameterValue value, UInt32 offset) override
	{
		if (scope == kAudioUnitScope_Global)
		{
			const ParamSpec* p = spec(id);
			if (!p || (p->flags & kMeter) || std::isnan(value))
				return kAudioUnitErr_InvalidParameter;
		}
		return Base::SetParameter(id, scope, element, value, offset);
	}
	using Base::SetParameter;

	// The value in effect: within the published range
	Float32 param(AudioUnitParameterID id)
	{
		const ParamSpec* p = spec(id);
		const Float32 max = p->max == kNyquist && p->unit == kAudioUnitParameterUnit_Hertz ? Base::GetStreamFormat(kAudioUnitScope_Output, 0).mSampleRate / 2 : p->max;
		Float32 start, end, step;
		Base::Globals()->GetRampSliceStartEnd(id, start, end, step);
		return std::max(p->min, std::min(max, start + step * m_into));
	}
	// Scheduled events: a slice is cut into short pieces while a parameter moves
	OSStatus ProcessScheduledSlice(void* data, UInt32 start, UInt32 frames, UInt32 total) override
	{
		enum { kPiece = 32 };
		bool ramping = false;
		for (const AudioUnitParameterEvent& e : Base::mParamList)
			ramping |= e.eventType == kParameterEvent_Ramped;
		if (!ramping)
			return processPiece(data, start, frames, total);
		OSStatus status = noErr;
		for (UInt32 at = 0; at < frames && status == noErr; at += kPiece)
		{
			m_into = at;
			status = processPiece(data, start + at, std::min<UInt32>(kPiece, frames - at), total);
		}
		m_into = 0;
		return status;
	}
protected:
	virtual OSStatus processPiece(void* data, UInt32 start, UInt32 frames, UInt32 total) { return Base::ProcessScheduledSlice(data, start, frames, total); }
	const ParamSpec* spec(AudioUnitParameterID id) const
	{
		for (const ParamSpec& p : m_params)
			if (p.id == id)
				return &p;
		return nullptr;
	}
	const std::vector<ParamSpec>& m_params;
	const std::vector<PresetSpec>& m_presets;
	std::vector<AUPreset> m_presetStorage;
	UInt32 m_into = 0;	// frames since the start of the slice
};

extern const std::vector<PresetSpec> kNoPresets;

inline Float32 fromDB(Float32 dB) { return std::pow(10.0f, dB * 0.05f); }
inline Float32 toDB(Float32 linear) { return linear > 1e-6f ? 20 * std::log10(linear) : -120; }

// Follows averages and held peaks of a channel, for the metering parameters
struct Meter
{
	Float32 average = 0, peak = 0;
	void process(const Float32* in, UInt32 frames, UInt32 stride, Float64 sampleRate);
	void reset() { average = peak = 0; }
};

// Any linear PCM format an AudioConverter can deal with
bool isConvertibleFormat(const CAStreamBasicDescription& format);
bool isCanonicalFormat(const CAStreamBasicDescription& format);	// native Float32, one buffer per channel

// Pulls an input element of a unit in a format of the unit's choosing. Once set up, nothing is
// allocated. Requests to the source are contiguous in its own sample time, and never larger
// than the unit's maximum slice.
class PullConverter
{
public:
	~PullConverter() { clear(); }
	OSStatus setup(AUBase* unit, AudioUnitElement element, const CAStreamBasicDescription& to);
	void clear();
	void reset();
	// Fills the buffers of `out`, or points them at the source's data if they have none
	OSStatus pull(AudioUnitRenderActionFlags& flags, const AudioTimeStamp& ts, UInt32 frames, AudioBufferList& out);
	OSStatus setQuality(UInt32 quality);	// kAudioConverterQuality_*
private:
	static OSStatus provide(AudioConverterRef, UInt32* packets, AudioBufferList* data, AudioStreamPacketDescription**, void* self);

	AUBase* m_unit = nullptr;
	AudioUnitElement m_element = 0;
	CAStreamBasicDescription m_from, m_to;
	AudioConverterRef m_converter = nullptr;
	Float64 m_ratio = 1, m_expected = NAN, m_sourceTime = 0;
	AudioTimeStamp m_time = {};
	bool m_firstPart = false, m_silent = true;
	OSStatus m_error = noErr;
};

// Channels of samples with an absolute position. Whatever lies outside of what is held is silent.
class SampleFifo
{
public:
	void allocate(UInt32 channels, UInt32 capacity);
	void reset(int64_t position = 0);
	UInt32 channels() const { return m_data.size(); }
	int64_t begin() const { return m_begin; }
	int64_t end() const { return m_end; }
	UInt32 room() const { return m_capacity - UInt32(m_end - m_begin); }
	// Contiguous room for `frames` at the end, one pointer per channel; commit() keeps them
	Float32* writable(UInt32 channel, UInt32 frames);
	void commit(UInt32 frames) { m_end += frames; }
	void discardBefore(int64_t position);
	Float32 at(UInt32 channel, int64_t position) const
	{
		return position < m_begin || position >= m_end ? 0 : m_data[channel][m_offset + (position - m_begin)];
	}
	// Copies [position, position + frames)
	void read(UInt32 channel, int64_t position, UInt32 frames, Float32* out) const;
private:
	std::vector<std::vector<Float32>> m_data;
	UInt32 m_capacity = 0, m_offset = 0;
	int64_t m_begin = 0, m_end = 0;
};

// Band-limited interpolation between samples, by a windowed sinc
class SincReader
{
public:
	enum { kZeroCrossings = 16 };
	// Samples needed on either side when reading `speed` times as fast
	static int64_t reach(double speed) { return int64_t(std::ceil(kZeroCrossings * std::max(1.0, speed))) + 1; }
	static void prepare();	// before reading on a render thread
	// One frame at a fractional position, a sample per channel
	static void read(const SampleFifo& in, double position, double speed, Float32* const* out, UInt32 index);
};
#endif
