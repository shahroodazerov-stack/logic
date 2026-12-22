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

#include <os/workgroup.h>
#include "AUHAL.h"
#include <algorithm>
#include <mutex>
#include <set>

#pragma GCC visibility push(default)
AUDIOCOMPONENT_ENTRY(AUOutputBaseFactory, AUHAL);
AUDIOCOMPONENT_ENTRY(AUOutputBaseFactory, DefaultOutputAU);
AUDIOCOMPONENT_ENTRY(AUOutputBaseFactory, SystemOutputAU);
#pragma GCC visibility pop

enum { kOutputBus = 0, kInputBus = 1 };

// Configuration calls against device notifications, which come from a thread of their own and
// may still be on their way when a unit goes away. The I/O thread never takes this lock.
static std::recursive_mutex& unitsLock()
{
	static auto* m = new std::recursive_mutex;
	return *m;
}
static std::set<AUHAL*>& liveUnits()
{
	static auto* s = new std::set<AUHAL*>;
	return *s;
}
typedef std::lock_guard<std::recursive_mutex> Guard;

template <typename T>
static OSStatus deviceProperty(AudioObjectID device, AudioObjectPropertySelector selector, bool input, T* value)
{
	const AudioObjectPropertyAddress address = { selector, AudioObjectPropertyScope(input ? kAudioDevicePropertyScopeInput : kAudioDevicePropertyScopeOutput), 0 };
	UInt32 size = sizeof(T);
	return AudioObjectGetPropertyData(device, &address, 0, nullptr, &size, value);
}

static AudioDeviceID namedDevice(AudioObjectPropertySelector selector)
{
	const AudioObjectPropertyAddress address = { selector, kAudioObjectPropertyScopeGlobal, 0 };
	AudioDeviceID device = kAudioObjectUnknown;
	UInt32 size = sizeof(device);
	AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, nullptr, &size, &device);
	return device;
}

AUHAL::AUHAL(AudioComponentInstance inInstance, bool canRecord, AudioObjectPropertySelector follows)
	: AUBase(inInstance, canRecord ? 2 : 1, canRecord ? 2 : 1), m_canRecord(canRecord), m_follows(follows)
{
	CreateElements();
	Globals()->SetParameter(kHALOutputParam_Volume, 1);
	SetMaxFramesPerSlice(4096);

	Guard l(unitsLock());
	liveUnits().insert(this);
	if (m_follows)
	{
		const AudioObjectPropertyAddress address = { m_follows, kAudioObjectPropertyScopeGlobal, 0 };
		AudioObjectAddPropertyListener(kAudioObjectSystemObject, &address, deviceChanged, this);
	}
	setDevice(namedDevice(m_follows ? m_follows : kAudioHardwarePropertyDefaultOutputDevice));
}

AUHAL::~AUHAL()
{
	Guard l(unitsLock());
	liveUnits().erase(this);
	if (m_follows)
	{
		const AudioObjectPropertyAddress address = { m_follows, kAudioObjectPropertyScopeGlobal, 0 };
		AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &address, deviceChanged, this);
	}
	stopDevice();
	listen(false);
	unprepare();
}

// MARK: Device

static const AudioObjectPropertySelector kWatched[] = {
	kAudioDevicePropertyStreamConfiguration, kAudioDevicePropertyNominalSampleRate, kAudioDevicePropertyBufferFrameSize, kAudioDevicePropertyDeviceIsAlive
};

void AUHAL::listen(bool add)
{
	if (m_device == kAudioObjectUnknown)
		return;
	for (AudioObjectPropertySelector selector : kWatched)
	{
		const AudioObjectPropertyAddress address = { selector, kAudioObjectPropertyScopeWildcard, kAudioObjectPropertyElementWildcard };
		(add ? AudioObjectAddPropertyListener : AudioObjectRemovePropertyListener)(m_device, &address, deviceChanged, this);
	}
}

OSStatus AUHAL::deviceChanged(AudioObjectID object, UInt32, const AudioObjectPropertyAddress* address, void* user)
{
	Guard l(unitsLock());
	AUHAL* self = static_cast<AUHAL*>(user);
	if (!liveUnits().count(self))
		return noErr;

	const bool wasRunning = self->m_running;
	if (object == kAudioObjectSystemObject)
	{
		const AudioDeviceID device = namedDevice(self->m_follows);
		if (device == self->m_device)
			return noErr;
		self->stopDevice();
		self->setDevice(device);
		self->PropertyChanged(kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0);
	}
	else if (object != self->m_device)
		return noErr;
	else if (address->mSelector == kAudioDevicePropertyDeviceIsAlive)
	{
		self->stopDevice();
		self->setRunning(false);
		return noErr;
	}
	else
	{
		self->stopDevice();
		self->updateDeviceFormats();
	}
	if (!liveUnits().count(self))	// disposed of by a listener
		return noErr;

	if (self->IsInitialized())
	{
		// carry on with what the device does now, if that is possible
		self->unprepare();
		if (self->prepare() != noErr || (wasRunning && self->Start() != noErr))
			self->setRunning(false);
	}
	return noErr;
}

OSStatus AUHAL::setDevice(AudioDeviceID device)
{
	listen(false);
	m_device = device;
	listen(true);
	updateDeviceFormats();
	return noErr;
}

void AUHAL::updateDeviceFormats()
{
	for (int bus = 0; bus <= (m_canRecord ? 1 : 0); bus++)
	{
		const bool input = bus == kInputBus;
		AudioStreamBasicDescription format = {};
		if (m_device == kAudioObjectUnknown || deviceProperty(m_device, kAudioDevicePropertyStreamFormat, input, &format) != noErr)
			format = {};
		const bool changed = memcmp(&format, &m_deviceFormat[bus], sizeof(format)) != 0;
		m_deviceFormat[bus] = format;
		if (!changed)
			continue;

		// Until the client asks for something else it gets the device's rate, and all
		// the channels that are recorded
		if (!m_clientFormatSet[bus] && format.mSampleRate)
		{
			const AudioUnitScope scope = input ? kAudioUnitScope_Output : kAudioUnitScope_Input;
			CAStreamBasicDescription client;
			client.SetAUCanonical(input ? format.mChannelsPerFrame : 2, false);
			client.mSampleRate = format.mSampleRate;
			GetIOElement(scope, bus)->SetStreamFormat(client);
			PropertyChanged(kAudioUnitProperty_StreamFormat, scope, bus);
		}
		PropertyChanged(kAudioUnitProperty_StreamFormat, input ? kAudioUnitScope_Input : kAudioUnitScope_Output, bus);
	}
	PropertyChanged(kAudioUnitProperty_Latency, kAudioUnitScope_Global, 0);
}

Float64 AUHAL::GetLatency()
{
	UInt32 latency = 0, safety = 0;
	const bool input = !m_enableOutput;
	if (m_device == kAudioObjectUnknown || !m_deviceFormat[input].mSampleRate)
		return 0;
	deviceProperty(m_device, kAudioDevicePropertyLatency, input, &latency);
	deviceProperty(m_device, kAudioDevicePropertySafetyOffset, input, &safety);
	return (latency + safety) / m_deviceFormat[input].mSampleRate;
}

// MARK: Formats

static bool isDeviceSide(AudioUnitScope scope, AudioUnitElement element)
{
	return (scope == kAudioUnitScope_Output && element == kOutputBus) || (scope == kAudioUnitScope_Input && element == kInputBus);
}

bool AUHAL::StreamFormatWritable(AudioUnitScope scope, AudioUnitElement element)
{
	return !IsInitialized() && !isDeviceSide(scope, element);
}

bool AUHAL::ValidFormat(AudioUnitScope, AudioUnitElement, const CAStreamBasicDescription& format)
{
	if (format.mFormatID != kAudioFormatLinearPCM || !format.mChannelsPerFrame || !(format.mSampleRate > 0))
		return false;
	// whatever the converter can deal with
	CAStreamBasicDescription device;
	device.SetAUCanonical(format.mChannelsPerFrame, true);
	device.mSampleRate = format.mSampleRate;
	AudioConverterRef converter;
	if (AudioConverterNew(&format, &device, &converter) != noErr)
		return false;
	AudioConverterDispose(converter);
	return true;
}

const CAStreamBasicDescription& AUHAL::GetStreamFormat(AudioUnitScope scope, AudioUnitElement element)
{
	if (isDeviceSide(scope, element) && element <= (m_canRecord ? 1 : 0))
		return static_cast<const CAStreamBasicDescription&>(m_deviceFormat[element]);
	return AUBase::GetStreamFormat(scope, element);
}

OSStatus AUHAL::ChangeStreamFormat(AudioUnitScope scope, AudioUnitElement element, const CAStreamBasicDescription& previous, const CAStreamBasicDescription& format)
{
	OSStatus status = AUBase::ChangeStreamFormat(scope, element, previous, format);
	if (status == noErr)
		m_clientFormatSet[element] = true;
	return status;
}

// MARK: State

static UInt32 bufferChannels(const CAStreamBasicDescription& f) { return f.IsInterleaved() ? f.mChannelsPerFrame : 1; }

static bool isNativeFloat(const CAStreamBasicDescription& f)
{
	return f.mFormatID == kAudioFormatLinearPCM && f.mBitsPerChannel == 32 && (f.mFormatFlags & kAudioFormatFlagIsFloat)
		&& !(f.mFormatFlags & kAudioFormatFlagIsBigEndian) && f.mBytesPerFrame == 4 * bufferChannels(f);
}

OSStatus AUHAL::prepare()
{
	if (m_device == kAudioObjectUnknown || (!m_enableOutput && !m_enableInput))
		return kAudioUnitErr_FailedInitialization;

	UInt32 deviceFrames = 0;
	deviceProperty(m_device, kAudioDevicePropertyBufferFrameSize, false, &deviceFrames);

	if (m_enableOutput)
	{
		const UInt32 channels = m_deviceFormat[kOutputBus].mChannelsPerFrame;
		if (!channels)
			return kAudioUnitErr_FormatNotSupported;
		const CAStreamBasicDescription& client = GetStreamFormat(kAudioUnitScope_Input, kOutputBus);

		// one source channel for every channel of the device; -1 is silence
		std::vector<SInt32>& map = m_map[kOutputBus];
		map.assign(channels, -1);
		if (!m_channelMap[kOutputBus].empty())
			std::copy_n(m_channelMap[kOutputBus].begin(), std::min<size_t>(channels, m_channelMap[kOutputBus].size()), map.begin());
		else if (client.mChannelsPerFrame == 1)
			std::fill_n(map.begin(), std::min<UInt32>(channels, 2), 0);
		else
			for (UInt32 c = 0; c < channels && c < client.mChannelsPerFrame; c++)
				map[c] = c;

		if (!isNativeFloat(client) || client.mSampleRate != m_deviceFormat[kOutputBus].mSampleRate)
		{
			CAStreamBasicDescription wanted;
			wanted.SetAUCanonical(client.mChannelsPerFrame, true);
			wanted.mSampleRate = m_deviceFormat[kOutputBus].mSampleRate;
			OSStatus status = AudioConverterNew(&client, &wanted, &m_playConverter);
			if (status != noErr)
				return kAudioUnitErr_FormatNotSupported;
			m_playBuffer.assign(size_t(std::max<UInt32>(deviceFrames, 512)) * client.mChannelsPerFrame, 0);
		}
	}

	if (m_enableInput)
	{
		const UInt32 channels = m_deviceFormat[kInputBus].mChannelsPerFrame;
		const CAStreamBasicDescription& client = GetStreamFormat(kAudioUnitScope_Output, kInputBus);
		// The client pulls exactly what one cycle recorded, so there is no room for a
		// change of the sample rate
		if (!channels || client.mSampleRate != m_deviceFormat[kInputBus].mSampleRate)
			return kAudioUnitErr_FormatNotSupported;

		std::vector<SInt32>& map = m_map[kInputBus];
		map.assign(client.mChannelsPerFrame, -1);
		if (!m_channelMap[kInputBus].empty())
			std::copy_n(m_channelMap[kInputBus].begin(), std::min<size_t>(map.size(), m_channelMap[kInputBus].size()), map.begin());
		else
			for (UInt32 c = 0; c < channels && c < map.size(); c++)
				map[c] = c;

		if (!isNativeFloat(client))
		{
			CAStreamBasicDescription from;
			from.SetAUCanonical(client.mChannelsPerFrame, true);
			from.mSampleRate = client.mSampleRate;
			if (AudioConverterNew(&from, &client, &m_recordConverter) != noErr)
				return kAudioUnitErr_FormatNotSupported;
			m_recordBuffer.assign(size_t(GetMaxFramesPerSlice()) * client.mChannelsPerFrame, 0);
		}
	}
	return noErr;
}

void AUHAL::unprepare()
{
	if (m_playConverter)
		AudioConverterDispose(m_playConverter);
	if (m_recordConverter)
		AudioConverterDispose(m_recordConverter);
	m_playConverter = m_recordConverter = nullptr;
}

OSStatus AUHAL::Initialize()
{
	Guard l(unitsLock());
	OSStatus status = prepare();
	if (status != noErr)
		unprepare();
	return status;
}

void AUHAL::Cleanup()
{
	Guard l(unitsLock());
	Stop();
	unprepare();
}

void AUHAL::setRunning(bool running)
{
	if (m_running != running)
	{
		m_running = running;
		PropertyChanged(kAudioOutputUnitProperty_IsRunning, kAudioUnitScope_Global, 0);
	}
}

OSStatus AUHAL::Start()
{
	Guard l(unitsLock());
	if (!IsInitialized())
		return kAudioUnitErr_Uninitialized;
	if (m_procID)
		return noErr;
	if (m_device == kAudioObjectUnknown)
		return kAudioUnitErr_FailedInitialization;

	OSStatus status = AudioDeviceCreateIOProcID(m_device, deviceProc, this, &m_procID);
	if (status != noErr)
	{
		m_procID = nullptr;
		return status;
	}
	if (m_playConverter)
		AudioConverterReset(m_playConverter);
	m_startPending = true;
	m_clientTime = 0;
	if (m_startTime.mTimestamp.mFlags)
		status = AudioDeviceStartAtTime(m_device, m_procID, &m_startTime.mTimestamp, m_startTime.mFlags);
	else
		status = AudioDeviceStart(m_device, m_procID);
	m_startTime = {};
	if (status != noErr)
	{
		stopDevice();
		return status;
	}
	setRunning(true);
	return noErr;
}

// Afterwards deviceProc is not running, unless it is the caller
void AUHAL::stopDevice()
{
	if (!m_procID)
		return;
	AudioDeviceStop(m_device, m_procID);
	AudioDeviceDestroyIOProcID(m_device, m_procID);
	m_procID = nullptr;
}

OSStatus AUHAL::Stop()
{
	Guard l(unitsLock());
	stopDevice();
	setRunning(false);
	return noErr;
}

// MARK: I/O

OSStatus AUHAL::deviceProc(AudioObjectID, const AudioTimeStamp*, const AudioBufferList* input, const AudioTimeStamp* inputTime,
	AudioBufferList* output, const AudioTimeStamp* outputTime, void* user)
{
	AUHAL* self = static_cast<AUHAL*>(user);
	const bool hasInput = self->m_enableInput && input && input->mNumberBuffers && input->mBuffers[0].mData;
	const bool hasOutput = self->m_enableOutput && output && output->mNumberBuffers && output->mBuffers[0].mData;

	if (self->m_startPending)
	{
		self->m_startPending = false;
		self->m_outputZero = self->m_startAtZero ? outputTime->mSampleTime : 0;
		self->m_inputZero = self->m_startAtZero ? inputTime->mSampleTime : 0;
	}
	if (hasInput)
	{
		AudioTimeStamp ts = *inputTime;
		ts.mSampleTime -= self->m_inputZero;
		self->record(input, ts);
	}
	if (hasOutput)
	{
		AudioTimeStamp ts = *outputTime;
		ts.mSampleTime -= self->m_outputZero;
		self->play(output, ts);
	}
	self->m_input = nullptr;
	return noErr;
}

void AUHAL::record(const AudioBufferList* input, const AudioTimeStamp& ts)
{
	m_input = input;
	m_inputTime = ts;
	m_inputFrames = input->mBuffers[0].mDataByteSize / (4 * input->mBuffers[0].mNumberChannels);
	if (m_inputCallback.inputProc)
	{
		AudioUnitRenderActionFlags flags = 0;
		m_inputCallback.inputProc(m_inputCallback.inputProcRefCon, &flags, &ts, kInputBus, m_inputFrames, nullptr);
	}
}

void AUHAL::notify(AudioUnitRenderActionFlags flags, const AudioTimeStamp& ts, UInt32 bus, UInt32 frames, AudioBufferList* data)
{
	for (NotificationList::iterator it = m_notifications.begin(); it != m_notifications.end(); ++it)
	{
		AudioUnitRenderActionFlags f = flags;
		(*it).proc((*it).refCon, &f, &ts, bus, frames, data);
	}
}

// Another unit or the client pulls what was recorded in the running I/O cycle
OSStatus AUHAL::RenderBus(AudioUnitRenderActionFlags& flags, const AudioTimeStamp& ts, UInt32 bus, UInt32 frames)
{
	if (bus != kInputBus || !m_enableInput)
		return kAudioUnitErr_InvalidElement;
	if (!m_input)
		return kAudioUnitErr_CannotDoInCurrentContext;

	// A cycle may be fetched in parts, by advancing the sample time
	UInt32 offset = 0;
	if ((ts.mFlags & kAudioTimeStampSampleTimeValid) && ts.mSampleTime > m_inputTime.mSampleTime && ts.mSampleTime < m_inputTime.mSampleTime + m_inputFrames)
		offset = UInt32(ts.mSampleTime - m_inputTime.mSampleTime);
	if (frames > m_inputFrames - offset)
		return kAudioUnitErr_TooManyFramesToProcess;

	AUOutputElement* element = GetOutput(kInputBus);
	AudioBufferList& out = element->GetBufferList();
	if (m_hasNotifications)
	{
		m_notifications.update();
		notify(flags | kAudioUnitRenderAction_PreRender, ts, bus, frames, &out);
	}

	const std::vector<SInt32>& map = m_map[kInputBus];
	const UInt32 channels = map.size(), stride = m_input->mBuffers[0].mNumberChannels;
	const bool split = !m_recordConverter && out.mNumberBuffers > 1;
	for (UInt32 c = 0; c < channels; c++)
	{
		Float32* to = m_recordConverter ? m_recordBuffer.data() + c : split ? (Float32*) out.mBuffers[c].mData : (Float32*) out.mBuffers[0].mData + c;
		const UInt32 step = split ? 1 : channels;
		if (map[c] < 0 || UInt32(map[c]) >= stride)
			for (UInt32 i = 0; i < frames; i++)
				to[i * step] = 0;
		else
		{
			const Float32* from = (const Float32*) m_input->mBuffers[0].mData + offset * stride + map[c];
			for (UInt32 i = 0; i < frames; i++)
				to[i * step] = from[i * stride];
		}
	}

	OSStatus status = noErr;
	if (m_recordConverter)
	{
		AudioBufferList in = { 1, { { channels, UInt32(frames * channels * 4), m_recordBuffer.data() } } };
		status = AudioConverterConvertComplexBuffer(m_recordConverter, frames, &in, &out);
	}
	if (m_hasNotifications)
		notify(flags | kAudioUnitRenderAction_PostRender | (status ? kAudioUnitRenderAction_PostRenderError : 0), ts, bus, frames, &out);
	return status;
}

// One request to the client, in its own format
OSStatus AUHAL::pull(const AudioTimeStamp& ts, UInt32 frames, AudioUnitRenderActionFlags* flags, const AudioBufferList** out)
{
	AUInputElement* element = GetInput(kOutputBus);
	*flags = 0;
	*out = nullptr;
	if (!element->IsActive())
		return kAudioUnitErr_NoConnection;

	OSStatus status;
	if (m_hasNotifications)
	{
		m_notifications.update();
		notify(kAudioUnitRenderAction_PreRender, ts, kOutputBus, frames, nullptr);
	}
	status = element->PullInput(*flags, ts, kOutputBus, frames);
	AudioBufferList* data = status == noErr ? &element->GetBufferList() : nullptr;
	if (data)
	{
		// whoever claims silence need not have cleared the buffers
		const UInt32 size = frames * GetStreamFormat(kAudioUnitScope_Input, kOutputBus).mBytesPerFrame;
		for (UInt32 i = 0; i < data->mNumberBuffers; i++)
			if (!data->mBuffers[i].mData || data->mBuffers[i].mDataByteSize < size)
				status = kAudio_ParamError;
			else if (*flags & kAudioUnitRenderAction_OutputIsSilence)
				memset(data->mBuffers[i].mData, 0, size);
	}
	if (m_hasNotifications)
		notify(*flags | kAudioUnitRenderAction_PostRender | (status ? kAudioUnitRenderAction_PostRenderError : 0), ts, kOutputBus, frames, data);
	*out = data;
	return SetRenderError(status);
}

OSStatus AUHAL::converterProc(AudioConverterRef, UInt32* packets, AudioBufferList* data, AudioStreamPacketDescription**, void* user)
{
	AUHAL* self = static_cast<AUHAL*>(user);
	const UInt32 frames = std::min(*packets, self->GetMaxFramesPerSlice());
	AudioTimeStamp ts = self->m_cycleTime;
	ts.mSampleTime = self->m_clientTime;
	AudioUnitRenderActionFlags flags;
	const AudioBufferList* in;

	*packets = 0;
	self->m_pullError = self->pull(ts, frames, &flags, &in);
	if (self->m_pullError != noErr)
		return self->m_pullError;
	self->m_clientTime += frames;
	const UInt32 size = frames * self->GetStreamFormat(kAudioUnitScope_Input, kOutputBus).mBytesPerFrame;
	for (UInt32 i = 0; i < data->mNumberBuffers && i < in->mNumberBuffers; i++)
	{
		data->mBuffers[i] = in->mBuffers[i];
		data->mBuffers[i].mDataByteSize = size;
	}
	*packets = frames;
	return noErr;
}

void AUHAL::mix(const AudioBufferList& in, UInt32 inChannels, bool interleaved, UInt32 at, UInt32 frames, AudioBufferList* output)
{
	const UInt32 stride = output->mBuffers[0].mNumberChannels;
	const Float32 gain = Globals()->GetParameter(kHALOutputParam_Volume);
	const std::vector<SInt32>& map = m_map[kOutputBus];
	for (UInt32 c = 0; c < stride && c < map.size(); c++)
	{
		if (map[c] < 0 || UInt32(map[c]) >= inChannels)
			continue;	// stays silent
		const Float32* from = interleaved ? (const Float32*) in.mBuffers[0].mData + map[c] : (const Float32*) in.mBuffers[map[c]].mData;
		const UInt32 step = interleaved ? inChannels : 1;
		Float32* to = (Float32*) output->mBuffers[0].mData + at * stride + c;
		for (UInt32 i = 0; i < frames; i++)
			to[i * stride] = from[i * step] * gain;
	}
}

void AUHAL::play(AudioBufferList* output, const AudioTimeStamp& ts)
{
	const UInt32 total = output->mBuffers[0].mDataByteSize / (4 * output->mBuffers[0].mNumberChannels);
	memset(output->mBuffers[0].mData, 0, output->mBuffers[0].mDataByteSize);
	const CAStreamBasicDescription& client = GetStreamFormat(kAudioUnitScope_Input, kOutputBus);
	const UInt32 channels = client.mChannelsPerFrame;

	m_cycleTime = ts;
	for (UInt32 at = 0; at < total;)
	{
		if (m_playConverter)
		{
			const UInt32 wanted = std::min<UInt32>(total - at, m_playBuffer.size() / channels);
			UInt32 frames = wanted;
			AudioBufferList out = { 1, { { channels, UInt32(frames * channels * 4), m_playBuffer.data() } } };
			AudioConverterFillComplexBuffer(m_playConverter, converterProc, this, &frames, &out, nullptr);
			mix(out, channels, true, at, frames, output);
			if (frames < wanted)	// the rest of the cycle stays silent
				return;
			at += frames;
		}
		else
		{
			const UInt32 frames = std::min(total - at, GetMaxFramesPerSlice());
			AudioTimeStamp part = ts;
			part.mSampleTime += at;
			if (at)	// only its sample time is known
				part.mFlags = kAudioTimeStampSampleTimeValid;
			AudioUnitRenderActionFlags flags;
			const AudioBufferList* in;
			if (pull(part, frames, &flags, &in) != noErr)
				return;
			if (!(flags & kAudioUnitRenderAction_OutputIsSilence))
				mix(*in, channels, client.IsInterleaved(), at, frames, output);
			at += frames;
		}
	}
}

OSStatus AUHAL::SetRenderNotification(AURenderCallback proc, void* refCon)
{
	if (!proc)
		return kAudio_ParamError;
	m_notifications.deferred_add({ proc, refCon });
	m_hasNotifications = true;
	return noErr;
}

OSStatus AUHAL::RemoveRenderNotification(AURenderCallback proc, void* refCon)
{
	m_notifications.deferred_remove({ proc, refCon });
	return noErr;
}

// MARK: Properties

// QUIRK: properties of the current device can be used on the unit itself, with the
// element/scope telling the device's direction.
// Not documented. Evidence: independent open source clients rely on it for
// kAudioDevicePropertyBufferFrameSize (tier 4), for example
// https://chromium.googlesource.com/chromium/src/+/main/media/audio/mac/audio_manager_mac.cc
// Test: outputunit deviceProperties
static bool isDeviceProperty(AudioUnitPropertyID id)
{
	return id >= 0x20202020 && id != kAudioDevicePropertyDeviceIsAlive;	// four characters, not a unit's number
}

static AudioObjectPropertyAddress deviceAddress(AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement element)
{
	const bool input = (scope == kAudioUnitScope_Input && element == kInputBus) || (scope == kAudioUnitScope_Output && element == kInputBus);
	return { id, AudioObjectPropertyScope(scope == kAudioUnitScope_Global ? kAudioObjectPropertyScopeGlobal
		: input ? kAudioDevicePropertyScopeInput : kAudioDevicePropertyScopeOutput), 0 };
}

// EnableIO, HasIO and ChannelMap belong to the device's side of an element
static OSStatus busOf(AudioUnitScope scope, AudioUnitElement element, int* bus)
{
	if (element > 1)
		return kAudioUnitErr_InvalidElement;
	if (scope != kAudioUnitScope_Global && !isDeviceSide(scope, element))
		return kAudioUnitErr_InvalidScope;
	*bus = element;
	return noErr;
}

OSStatus AUHAL::GetPropertyInfo(AudioUnitPropertyID inID, AudioUnitScope inScope, AudioUnitElement inElement, UInt32& outDataSize, Boolean& outWritable)
{
	int bus;
	OSStatus status;
	switch (inID)
	{
		case kAudioOutputUnitProperty_CurrentDevice:
			outDataSize = sizeof(AudioDeviceID);
			outWritable = !m_follows;
			return noErr;
		case kAudioOutputUnitProperty_IsRunning:
			outDataSize = sizeof(UInt32);
			outWritable = false;
			return noErr;
		case kAudioOutputUnitProperty_EnableIO:
		case kAudioOutputUnitProperty_HasIO:
			if ((status = busOf(inScope, inElement, &bus)) != noErr)
				return status;
			outDataSize = sizeof(UInt32);
			outWritable = inID == kAudioOutputUnitProperty_EnableIO && m_canRecord && !IsInitialized();
			return noErr;
		case kAudioOutputUnitProperty_ChannelMap:
			// the client's side of the recording element is accepted as well
			if (inScope == kAudioUnitScope_Output && inElement == kInputBus)
				bus = kInputBus;
			else if ((status = busOf(inScope, inElement, &bus)) != noErr)
				return status;
			if (bus == kInputBus && !m_canRecord)
				return kAudioUnitErr_InvalidElement;
			outDataSize = sizeof(SInt32) * (bus == kOutputBus ? m_deviceFormat[kOutputBus].mChannelsPerFrame
				: GetStreamFormat(kAudioUnitScope_Output, kInputBus).mChannelsPerFrame);
			outWritable = true;
			return noErr;
		case kAudioOutputUnitProperty_SetInputCallback:
			if (!m_canRecord)
				return kAudioUnitErr_InvalidProperty;
			outDataSize = sizeof(AURenderCallbackStruct);
			outWritable = true;
			return noErr;
		case kAudioOutputUnitProperty_StartTime:
			outDataSize = sizeof(AudioOutputUnitStartAtTimeParams);
			outWritable = true;
			return noErr;
		case kAudioOutputUnitProperty_StartTimestampsAtZero:
			outDataSize = sizeof(UInt32);
			outWritable = true;
			return noErr;
		case kAudioOutputUnitProperty_OSWorkgroup:
			outDataSize = sizeof(os_workgroup_t);
			outWritable = false;
			return m_device != kAudioObjectUnknown ? noErr : kAudioUnitErr_InvalidPropertyValue;
	}
	if (isDeviceProperty(inID) && m_device != kAudioObjectUnknown)
	{
		const AudioObjectPropertyAddress address = deviceAddress(inID, inScope, inElement);
		if (!AudioObjectHasProperty(m_device, &address))
			return kAudioUnitErr_InvalidProperty;
		if ((status = AudioObjectIsPropertySettable(m_device, &address, &outWritable)) != noErr)
			return status;
		return AudioObjectGetPropertyDataSize(m_device, &address, 0, nullptr, &outDataSize);
	}
	return AUBase::GetPropertyInfo(inID, inScope, inElement, outDataSize, outWritable);
}

OSStatus AUHAL::GetProperty(AudioUnitPropertyID inID, AudioUnitScope inScope, AudioUnitElement inElement, void* outData)
{
	int bus = inElement;
	OSStatus status;
	switch (inID)
	{
		case kAudioOutputUnitProperty_CurrentDevice:
			*(AudioDeviceID*) outData = m_device;
			return noErr;
		case kAudioOutputUnitProperty_IsRunning:
			*(UInt32*) outData = m_running;
			return noErr;
		case kAudioOutputUnitProperty_EnableIO:
			*(UInt32*) outData = bus == kOutputBus ? m_enableOutput : m_enableInput;
			return noErr;
		case kAudioOutputUnitProperty_HasIO:
			*(UInt32*) outData = m_deviceFormat[bus].mChannelsPerFrame != 0;
			return noErr;
		case kAudioOutputUnitProperty_ChannelMap:
		{
			UInt32 size;
			Boolean writable;
			if ((status = GetPropertyInfo(inID, inScope, inElement, size, writable)) != noErr)
				return status;
			SInt32* map = (SInt32*) outData;
			const std::vector<SInt32>& set = m_channelMap[bus];
			const UInt32 sources = bus == kOutputBus ? GetStreamFormat(kAudioUnitScope_Input, kOutputBus).mChannelsPerFrame : m_deviceFormat[kInputBus].mChannelsPerFrame;
			for (UInt32 c = 0; c < size / sizeof(SInt32); c++)
				map[c] = !set.empty() ? (c < set.size() ? set[c] : -1) : c < sources ? SInt32(c) : bus == kOutputBus && sources == 1 && c < 2 ? 0 : -1;
			return noErr;
		}
		case kAudioOutputUnitProperty_SetInputCallback:
			*(AURenderCallbackStruct*) outData = m_inputCallback;
			return noErr;
		case kAudioOutputUnitProperty_StartTime:
			*(AudioOutputUnitStartAtTimeParams*) outData = m_startTime;
			return noErr;
		case kAudioOutputUnitProperty_StartTimestampsAtZero:
			*(UInt32*) outData = m_startAtZero;
			return noErr;
		case kAudioOutputUnitProperty_OSWorkgroup:	// the caller releases it
		{
			const AudioObjectPropertyAddress address = { kAudioDevicePropertyIOThreadOSWorkgroup, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMaster };
			UInt32 size = sizeof(os_workgroup_t);
			return AudioObjectGetPropertyData(m_device, &address, 0, nullptr, &size, outData);
		}
	}
	if (isDeviceProperty(inID) && m_device != kAudioObjectUnknown)
	{
		const AudioObjectPropertyAddress address = deviceAddress(inID, inScope, inElement);
		UInt32 size;
		if ((status = AudioObjectGetPropertyDataSize(m_device, &address, 0, nullptr, &size)) != noErr)
			return status;
		return AudioObjectGetPropertyData(m_device, &address, 0, nullptr, &size, outData);
	}
	return AUBase::GetProperty(inID, inScope, inElement, outData);
}

OSStatus AUHAL::SetProperty(AudioUnitPropertyID inID, AudioUnitScope inScope, AudioUnitElement inElement, const void* inData, UInt32 inDataSize)
{
	int bus = inElement;
	OSStatus status;
	Guard l(unitsLock());
	switch (inID)
	{
		case kAudioOutputUnitProperty_CurrentDevice:
		{
			if (inDataSize != sizeof(AudioDeviceID))
				return kAudioUnitErr_InvalidPropertyValue;
			if (m_follows)
				return kAudioUnitErr_PropertyNotWritable;
			const AudioDeviceID device = *(const AudioDeviceID*) inData;
			UInt32 alive = 0;
			if (deviceProperty(device, kAudioDevicePropertyDeviceIsAlive, false, &alive) != noErr || !alive)
				return kAudioUnitErr_InvalidPropertyValue;
			if (device == m_device)
				return noErr;

			const bool wasRunning = m_running;
			stopDevice();
			setDevice(device);
			status = noErr;
			if (IsInitialized())
			{
				unprepare();
				if ((status = prepare()) == noErr && wasRunning)
					status = Start();
				if (status != noErr)
					setRunning(false);
			}
			PropertyChanged(inID, kAudioUnitScope_Global, 0);
			return status;
		}
		case kAudioOutputUnitProperty_EnableIO:
		{
			if ((status = busOf(inScope, inElement, &bus)) != noErr)
				return status;
			if (inDataSize != sizeof(UInt32))
				return kAudioUnitErr_InvalidPropertyValue;
			bool& enabled = bus == kOutputBus ? m_enableOutput : m_enableInput;
			const bool enable = *(const UInt32*) inData != 0;
			if (enable == enabled)
				return noErr;
			if (!m_canRecord)
				return kAudioUnitErr_PropertyNotWritable;
			if (IsInitialized())
				return kAudioUnitErr_Initialized;
			enabled = enable;
			PropertyChanged(inID, inScope, inElement);
			return noErr;
		}
		case kAudioOutputUnitProperty_ChannelMap:
		{
			UInt32 size;
			Boolean writable;
			if ((status = GetPropertyInfo(inID, inScope, inElement, size, writable)) != noErr)
				return status;
			if (inDataSize % sizeof(SInt32) || (inDataSize && !inData))
				return kAudioUnitErr_InvalidPropertyValue;
			const bool wasRunning = m_running;
			stopDevice();
			m_channelMap[bus].assign((const SInt32*) inData, (const SInt32*) inData + inDataSize / sizeof(SInt32));
			if (IsInitialized())
			{
				unprepare();
				if ((status = prepare()) == noErr && wasRunning)
					status = Start();
			}
			PropertyChanged(inID, inScope, inElement);
			return status;
		}
		case kAudioOutputUnitProperty_SetInputCallback:
		{
			if (!m_canRecord)
				return kAudioUnitErr_InvalidProperty;
			if (inDataSize != sizeof(AURenderCallbackStruct))
				return kAudioUnitErr_InvalidPropertyValue;
			const bool wasRunning = m_running;
			stopDevice();
			m_inputCallback = *(const AURenderCallbackStruct*) inData;
			PropertyChanged(inID, inScope, inElement);
			return wasRunning ? Start() : OSStatus(noErr);
		}
		case kAudioOutputUnitProperty_StartTime:
			if (inDataSize != sizeof(AudioOutputUnitStartAtTimeParams))
				return kAudioUnitErr_InvalidPropertyValue;
			m_startTime = *(const AudioOutputUnitStartAtTimeParams*) inData;
			return noErr;
		case kAudioOutputUnitProperty_StartTimestampsAtZero:
			if (inDataSize != sizeof(UInt32))
				return kAudioUnitErr_InvalidPropertyValue;
			m_startAtZero = *(const UInt32*) inData != 0;
			return noErr;
		case kAudioOutputUnitProperty_HasIO:
		case kAudioOutputUnitProperty_OSWorkgroup:
		case kAudioOutputUnitProperty_IsRunning:
			return kAudioUnitErr_PropertyNotWritable;
		case kAudioUnitProperty_SetRenderCallback:
		case kAudioUnitProperty_MakeConnection:
			if (inElement != kOutputBus)
				return kAudioUnitErr_InvalidElement;
			break;
	}
	if (isDeviceProperty(inID) && m_device != kAudioObjectUnknown)
	{
		const AudioObjectPropertyAddress address = deviceAddress(inID, inScope, inElement);
		return AudioObjectSetPropertyData(m_device, &address, 0, nullptr, inDataSize, inData);
	}
	return AUBase::SetProperty(inID, inScope, inElement, inData, inDataSize);
}

OSStatus AUHAL::GetParameterInfo(AudioUnitScope inScope, AudioUnitParameterID inID, AudioUnitParameterInfo& outInfo)
{
	if (inScope != kAudioUnitScope_Global)
		return kAudioUnitErr_InvalidScope;
	if (inID != kHALOutputParam_Volume)
		return kAudioUnitErr_InvalidParameter;
	outInfo = {};
	outInfo.flags = kAudioUnitParameterFlag_IsReadable | kAudioUnitParameterFlag_IsWritable;
	FillInParameterName(outInfo, CFSTR("Volume"), false);
	outInfo.unit = kAudioUnitParameterUnit_LinearGain;
	outInfo.maxValue = outInfo.defaultValue = 1;
	return noErr;
}
