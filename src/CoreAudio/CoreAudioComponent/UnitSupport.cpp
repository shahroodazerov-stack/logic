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

#include "UnitSupport.h"
#include <cstring>

const std::vector<PresetSpec> kNoPresets;

bool describeParameter(const ParamSpec* specs, size_t count, Float64 sampleRate, AudioUnitParameterID id, AudioUnitParameterInfo& info)
{
	const ParamSpec* p = std::find_if(specs, specs + count, [=](const ParamSpec& s) { return s.id == id; });
	if (p == specs + count)
		return false;
	info = {};
	CFStringRef name = makeString(p->name);
	info.cfNameString = name;
	info.flags = p->flags | kAudioUnitParameterFlag_HasCFNameString | kAudioUnitParameterFlag_CFNameRelease | kAudioUnitParameterFlag_IsReadable;
	CFStringGetCString(name, info.name, sizeof(info.name), kCFStringEncodingUTF8);
	if (!(p->flags & kMeter))
	{
		info.flags |= kAudioUnitParameterFlag_IsWritable;
		if (p->unit != kAudioUnitParameterUnit_Indexed && p->unit != kAudioUnitParameterUnit_Boolean)
			info.flags |= kAudioUnitParameterFlag_CanRamp | kAudioUnitParameterFlag_IsHighResolution;
	}
	if (p->strings.size())
		info.flags |= kAudioUnitParameterFlag_ValuesHaveStrings;
	info.unit = p->unit;
	info.minValue = p->min;
	info.maxValue = p->max == kNyquist && p->unit == kAudioUnitParameterUnit_Hertz ? sampleRate / 2 : p->max;
	info.defaultValue = std::min(p->value, info.maxValue);
	return true;
}

CFArrayRef copyParameterStrings(const ParamSpec* specs, size_t count, AudioUnitParameterID id)
{
	const ParamSpec* p = std::find_if(specs, specs + count, [=](const ParamSpec& s) { return s.id == id; });
	if (p == specs + count || !p->strings.size())
		return nullptr;
	CFMutableArrayRef array = CFArrayCreateMutable(nullptr, 0, &kCFTypeArrayCallBacks);
	for (const char* s : p->strings)
	{
		CFStringRef string = makeString(s);
		CFArrayAppendValue(array, string);
		CFRelease(string);
	}
	return array;
}

void Meter::process(const Float32* in, UInt32 frames, UInt32 stride, Float64 sampleRate)
{
	// 300 ms for the average, and a peak that falls by 20 dB in 1.5 s
	Float32 sum = 0, top = 0;
	for (UInt32 i = 0; i < frames; i++)
	{
		const Float32 v = std::fabs(in[i * stride]);
		sum += v * v;
		top = std::max(top, v);
	}
	if (!frames)
		return;
	const Float32 k = 1 - std::exp(-Float32(frames / (0.3 * sampleRate)));
	average = std::sqrt(average * average + k * (sum / frames - average * average));
	peak = std::max(top, peak * std::pow(0.1f, Float32(frames / (1.5 * sampleRate))));
}

bool isCanonicalFormat(const CAStreamBasicDescription& f)
{
	return f.mFormatID == kAudioFormatLinearPCM && f.mBitsPerChannel == 32 && (f.mFormatFlags & kAudioFormatFlagIsFloat)
		&& !(f.mFormatFlags & kAudioFormatFlagIsBigEndian) && f.mBytesPerFrame == 4 && !f.IsInterleaved();
}

bool isConvertibleFormat(const CAStreamBasicDescription& format)
{
	if (format.mFormatID != kAudioFormatLinearPCM || !format.mChannelsPerFrame || !(format.mSampleRate > 0))
		return false;
	CAStreamBasicDescription canonical;
	canonical.SetAUCanonical(format.mChannelsPerFrame, false);
	canonical.mSampleRate = format.mSampleRate;
	AudioConverterRef converter;
	if (AudioConverterNew(&format, &canonical, &converter) != noErr)
		return false;
	AudioConverterDispose(converter);
	return true;
}

// MARK: PullConverter

OSStatus PullConverter::setup(AUBase* unit, AudioUnitElement element, const CAStreamBasicDescription& to)
{
	clear();
	m_unit = unit;
	m_element = element;
	m_from = unit->GetStreamFormat(kAudioUnitScope_Input, element);
	m_to = to;
	m_ratio = m_from.mSampleRate / m_to.mSampleRate;
	reset();
	if (m_from.IsEqual(m_to, false) || (isCanonicalFormat(m_from) && isCanonicalFormat(m_to) && m_ratio == 1 && m_from.mChannelsPerFrame == m_to.mChannelsPerFrame))
		return noErr;
	return AudioConverterNew(&m_from, &m_to, &m_converter) == noErr ? OSStatus(noErr) : OSStatus(kAudioUnitErr_FormatNotSupported);
}

void PullConverter::clear()
{
	if (m_converter)
		AudioConverterDispose(m_converter);
	m_converter = nullptr;
}

void PullConverter::reset()
{
	if (m_converter)
		AudioConverterReset(m_converter);
	m_expected = NAN;
}

OSStatus PullConverter::setQuality(UInt32 quality)
{
	return m_converter && m_ratio != 1 ? AudioConverterSetProperty(m_converter, kAudioConverterSampleRateConverterQuality, sizeof(quality), &quality) : OSStatus(noErr);
}

OSStatus PullConverter::provide(AudioConverterRef, UInt32* packets, AudioBufferList* data, AudioStreamPacketDescription**, void* user)
{
	PullConverter* self = static_cast<PullConverter*>(user);
	AUInputElement* element = self->m_unit->GetInput(self->m_element);
	const UInt32 frames = std::min(*packets, self->m_unit->GetMaxFramesPerSlice());
	*packets = 0;

	AudioTimeStamp ts = self->m_time;
	ts.mSampleTime = self->m_sourceTime;
	ts.mFlags = self->m_firstPart ? ts.mFlags | kAudioTimeStampSampleTimeValid : AudioTimeStampFlags(kAudioTimeStampSampleTimeValid);
	self->m_firstPart = false;
	AudioUnitRenderActionFlags flags = 0;
	self->m_error = element->PullInput(flags, ts, self->m_element, frames);
	if (self->m_error != noErr)
		return self->m_error;
	self->m_sourceTime += frames;

	const AudioBufferList& in = element->GetBufferList();
	const UInt32 size = frames * self->m_from.mBytesPerFrame;
	for (UInt32 i = 0; i < data->mNumberBuffers && i < in.mNumberBuffers; i++)
	{
		data->mBuffers[i] = in.mBuffers[i];
		data->mBuffers[i].mDataByteSize = size;
		if (flags & kAudioUnitRenderAction_OutputIsSilence)
			memset(data->mBuffers[i].mData, 0, size);
	}
	self->m_silent &= (flags & kAudioUnitRenderAction_OutputIsSilence) != 0;
	*packets = frames;
	return noErr;
}

OSStatus PullConverter::pull(AudioUnitRenderActionFlags& flags, const AudioTimeStamp& ts, UInt32 frames, AudioBufferList& out)
{
	AUInputElement* element = m_unit->GetInput(m_element);
	if (!element->IsActive())
		return kAudioUnitErr_NoConnection;

	if (!m_converter)
	{
		AudioUnitRenderActionFlags sourceFlags = 0;
		OSStatus status = element->PullInput(sourceFlags, ts, m_element, frames);
		if (status != noErr)
			return status;
		const AudioBufferList& in = element->GetBufferList();
		const UInt32 size = frames * m_from.mBytesPerFrame;
		for (UInt32 i = 0; i < out.mNumberBuffers && i < in.mNumberBuffers; i++)
		{
			if (sourceFlags & kAudioUnitRenderAction_OutputIsSilence)
				memset(in.mBuffers[i].mData, 0, size);
			if (!out.mBuffers[i].mData)
				out.mBuffers[i] = in.mBuffers[i];
			else if (out.mBuffers[i].mData != in.mBuffers[i].mData)
				memcpy(out.mBuffers[i].mData, in.mBuffers[i].mData, size);
			out.mBuffers[i].mDataByteSize = size;
		}
		flags |= sourceFlags & kAudioUnitRenderAction_OutputIsSilence;
		return noErr;
	}

	if (!(ts.mSampleTime == m_expected))	// a jump, or the first time
	{
		AudioConverterReset(m_converter);
		m_sourceTime = std::floor(ts.mSampleTime * m_ratio + 0.5);
	}
	m_expected = ts.mSampleTime + frames;
	m_time = ts;
	m_firstPart = m_silent = true;
	m_error = noErr;
	UInt32 produced = frames;
	OSStatus status = AudioConverterFillComplexBuffer(m_converter, provide, this, &produced, &out, nullptr);
	if (m_error != noErr)
		return m_error;
	if (status != noErr)
		return status;
	for (UInt32 i = 0; i < out.mNumberBuffers; i++)
	{
		const UInt32 have = produced * m_to.mBytesPerFrame, want = frames * m_to.mBytesPerFrame;
		memset((char*) out.mBuffers[i].mData + have, 0, want - have);
		out.mBuffers[i].mDataByteSize = want;
	}
	return noErr;
}

// MARK: SampleFifo

void SampleFifo::allocate(UInt32 channels, UInt32 capacity)
{
	m_capacity = capacity;
	m_data.assign(channels, std::vector<Float32>(capacity * 2));
	reset();
}

void SampleFifo::reset(int64_t position)
{
	m_begin = m_end = position;
	m_offset = 0;
}

Float32* SampleFifo::writable(UInt32 channel, UInt32 frames)
{
	const UInt32 held = UInt32(m_end - m_begin);
	if (m_offset + held + frames > m_capacity * 2)
	{
		for (std::vector<Float32>& d : m_data)
			memmove(d.data(), d.data() + m_offset, held * sizeof(Float32));
		m_offset = 0;
	}
	return m_data[channel].data() + m_offset + held;
}

void SampleFifo::discardBefore(int64_t position)
{
	position = std::min(position, m_end);
	if (position <= m_begin)
		return;
	m_offset += position - m_begin;
	m_begin = position;
}

void SampleFifo::read(UInt32 channel, int64_t position, UInt32 frames, Float32* out) const
{
	const int64_t from = std::max(position, m_begin), to = std::min(position + int64_t(frames), m_end);
	if (from >= to)
	{
		memset(out, 0, frames * sizeof(Float32));
		return;
	}
	memset(out, 0, (from - position) * sizeof(Float32));
	memcpy(out + (from - position), m_data[channel].data() + m_offset + (from - m_begin), (to - from) * sizeof(Float32));
	memset(out + (to - position), 0, (position + frames - to) * sizeof(Float32));
}

// MARK: SincReader

enum { kSteps = 512 };
struct SincTable
{
	Float32 v[SincReader::kZeroCrossings * kSteps + 2];
	SincTable()
	{
		// Kaiser window, beta 9: about 90 dB
		auto bessel = [](double x) {
			double sum = 1, term = 1;
			for (int k = 1; k < 40; k++)
				sum += term *= (x / (2 * k)) * (x / (2 * k));
			return sum;
		};
		const int n = SincReader::kZeroCrossings * kSteps;
		for (int i = 0; i <= n; i++)
		{
			const double x = double(i) / kSteps, r = double(i) / n;
			v[i] = (i ? std::sin(M_PI * x) / (M_PI * x) : 1) * bessel(9 * std::sqrt(1 - r * r)) / bessel(9);
			if (i && i % kSteps == 0)
				v[i] = 0;
		}
		v[n] = v[n + 1] = 0;
	}
};

static const SincTable& sincTable()
{
	static const SincTable table;
	return table;
}

void SincReader::prepare() { sincTable(); }

void SincReader::read(const SampleFifo& in, double position, double speed, Float32* const* out, UInt32 index)
{
	const SincTable& table = sincTable();
	const double cutoff = speed > 1 ? 1 / speed : 1, base = std::floor(position);
	const int64_t center = int64_t(base);
	const double fraction = position - base;
	const UInt32 channels = in.channels();

	if (fraction == 0 && cutoff == 1)
	{
		for (UInt32 c = 0; c < channels; c++)
			out[c][index] = in.at(c, center);
		return;
	}
	const int64_t half = reach(speed);
	Float32 sums[channels];
	std::fill_n(sums, channels, 0.0f);
	for (int64_t k = -half + 1; k <= half; k++)
	{
		const double x = std::fabs(k - fraction) * cutoff * kSteps;
		if (x >= kZeroCrossings * kSteps)
			continue;
		const int i = int(x);
		const Float32 w = table.v[i] + (table.v[i + 1] - table.v[i]) * Float32(x - i);
		for (UInt32 c = 0; c < channels; c++)
			sums[c] += w * in.at(c, center + k);
	}
	for (UInt32 c = 0; c < channels; c++)
		out[c][index] = sums[c] * cutoff;
}
