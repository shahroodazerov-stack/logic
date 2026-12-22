/* What the Audio Unit tests share */
#ifndef LINUX_GATE_AUHELPERS_H
#define LINUX_GATE_AUHELPERS_H
#include "check.h"
#include <AudioToolbox/AudioToolbox.h>
#include <AudioToolbox/AudioUnit.h>
#include <CoreFoundation/CoreFoundation.h>
#include <functional>
#include <vector>

inline AudioUnit makeApple(OSType type, OSType subtype)
{
	AudioComponentDescription desc = { type, subtype, kAudioUnitManufacturer_Apple, 0, 0 };
	AudioComponent c = AudioComponentFindNext(NULL, &desc);
	AudioUnit unit = NULL;
	const char code[] = { char(subtype >> 24), char(subtype >> 16), char(subtype >> 8), char(subtype), 0 };
	CHECK(c != NULL, "no component '%s'", code);
	CHECK_EQ(AudioComponentInstanceNew(c, &unit), noErr);
	return unit;
}

template <typename T> OSStatus setProperty(AudioUnit u, AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element, const T& value)
{
	return AudioUnitSetProperty(u, id, scope, element, &value, sizeof(T));
}
template <typename T> T property(AudioUnit u, AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element = 0)
{
	T value = T();
	UInt32 size = sizeof(T);
	CHECK_EQ(AudioUnitGetProperty(u, id, scope, element, &value, &size), noErr);
	CHECK_EQ(size, sizeof(T));
	return value;
}
inline Float32 parameter(AudioUnit u, AudioUnitParameterID id, AudioUnitScope scope = kAudioUnitScope_Global, AudioUnitElement element = 0)
{
	Float32 value = NAN;
	CHECK_EQ(AudioUnitGetParameter(u, id, scope, element, &value), noErr);
	return value;
}
inline OSStatus setParameter(AudioUnit u, AudioUnitParameterID id, Float32 value, AudioUnitScope scope = kAudioUnitScope_Global, AudioUnitElement element = 0)
{
	return AudioUnitSetParameter(u, id, scope, element, value, 0);
}

inline AudioStreamBasicDescription floatFormat(Float64 rate, UInt32 channels, bool interleaved = false)
{
	AudioStreamBasicDescription f = {};
	f.mSampleRate = rate;
	f.mFormatID = kAudioFormatLinearPCM;
	f.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked | (interleaved ? 0 : kAudioFormatFlagIsNonInterleaved);
	f.mBitsPerChannel = 32;
	f.mChannelsPerFrame = channels;
	f.mFramesPerPacket = 1;
	f.mBytesPerFrame = f.mBytesPerPacket = interleaved ? 4 * channels : 4;
	return f;
}

/* Channels of Float32, and an AudioBufferList for them */
struct Buffers
{
	std::vector<std::vector<Float32>> data;
	std::vector<char> storage;
	Buffers(UInt32 channels, UInt32 frames) : data(channels, std::vector<Float32>(frames)), storage(sizeof(AudioBufferList) + channels * sizeof(AudioBuffer)) {}
	AudioBufferList* list(UInt32 offset = 0, UInt32 frames = 0)
	{
		AudioBufferList* l = (AudioBufferList*) storage.data();
		l->mNumberBuffers = data.size();
		for (size_t i = 0; i < data.size(); i++)
			l->mBuffers[i] = { 1, UInt32(4 * (frames ? frames : data[i].size() - offset)), data[i].data() + offset };
		return l;
	}
	std::vector<Float32>& operator[](size_t c) { return data[c]; }
};

/* A render callback that computes sample(channel, absolute frame) from the time stamp */
struct Source
{
	std::function<Float32(UInt32, Float64)> sample;
	std::vector<std::pair<Float64, UInt32>> requests;
	OSStatus result = noErr;
	AURenderCallbackStruct callback() { return { proc, this }; }
	static OSStatus proc(void* user, AudioUnitRenderActionFlags*, const AudioTimeStamp* ts, UInt32, UInt32 frames, AudioBufferList* list)
	{
		Source* self = (Source*) user;
		if (self->requests.size() < self->requests.capacity())
			self->requests.push_back({ ts->mSampleTime, frames });
		UInt32 channel = 0;
		for (UInt32 b = 0; b < list->mNumberBuffers; b++)
			for (UInt32 c = 0; c < list->mBuffers[b].mNumberChannels; c++, channel++)
				for (UInt32 i = 0; i < frames; i++)
					((Float32*) list->mBuffers[b].mData)[i * list->mBuffers[b].mNumberChannels + c] = self->sample(channel, ts->mSampleTime + i);
		return self->result;
	}
};

/* Renders in slices, with advancing time stamps, from element 0 */
inline OSStatus renderAll(AudioUnit u, Buffers& out, UInt32 slice, Float64 start = 0, UInt32 bus = 0)
{
	const UInt32 total = out[0].size();
	for (UInt32 at = 0; at < total; at += slice)
	{
		const UInt32 frames = std::min(slice, total - at);
		AudioTimeStamp ts = {};
		ts.mFlags = kAudioTimeStampSampleTimeValid;
		ts.mSampleTime = start + at;
		AudioUnitRenderActionFlags flags = 0;
		OSStatus status = AudioUnitRender(u, &flags, &ts, bus, frames, out.list(at, frames));
		if (status)
			return status;
	}
	return noErr;
}

inline double rms(const std::vector<Float32>& v, size_t from = 0, size_t to = 0)
{
	double sum = 0;
	if (!to) to = v.size();
	for (size_t i = from; i < to; i++) sum += double(v[i]) * v[i];
	return sqrt(sum / (to - from));
}
/* Amplitude of one frequency */
inline double tone(const std::vector<Float32>& v, double frequency, double rate, size_t from = 0, size_t to = 0)
{
	double re = 0, im = 0, w = 0;
	if (!to) to = v.size();
	for (size_t i = from; i < to; i++)
	{
		const double window = 0.5 - 0.5 * cos(2 * M_PI * (i - from) / (to - from)), a = 2 * M_PI * frequency * i / rate;
		re += v[i] * window * cos(a); im += v[i] * window * sin(a); w += window;
	}
	return 2 * sqrt(re * re + im * im) / w;
}
#endif
