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

#ifndef CAC_AUHAL_H
#define CAC_AUHAL_H
#include "AUBase.h"
#include "CAThreadSafeList.h"
#include <AudioToolbox/AudioConverter.h>
#include <AudioToolbox/AudioUnitParameters.h>
#include <AudioToolbox/AudioUnitProperties.h>
#include <CoreAudio/AudioHardware.h>
#include <atomic>
#include <vector>

// Connects a client to one audio device.
//
// Element 0 plays: the client's format is on its input scope, the device's on its output
// scope. Element 1 records, the other way around. The device always deals in interleaved
// Float32; everything else is converted here, on the device's I/O thread, with buffers that
// were allocated when the unit was initialized.
class AUHAL : public AUBase
{
public:
	// `follows` is the hardware property naming the device to use, or 0 when the client chooses
	AUHAL(AudioComponentInstance inInstance, bool canRecord = true, AudioObjectPropertySelector follows = 0);
	~AUHAL();

	bool CanScheduleParameters() const override { return false; }
	bool StreamFormatWritable(AudioUnitScope scope, AudioUnitElement element) override;
	bool ValidFormat(AudioUnitScope scope, AudioUnitElement element, const CAStreamBasicDescription& format) override;
	const CAStreamBasicDescription& GetStreamFormat(AudioUnitScope scope, AudioUnitElement element) override;
	OSStatus ChangeStreamFormat(AudioUnitScope scope, AudioUnitElement element, const CAStreamBasicDescription& previous, const CAStreamBasicDescription& format) override;
	OSStatus Version() override { return 0x10000; }
	Float64 GetLatency() override;

	OSStatus Initialize() override;
	void Cleanup() override;
	OSStatus Start() override;
	OSStatus Stop() override;

	OSStatus SetProperty(AudioUnitPropertyID inID, AudioUnitScope inScope, AudioUnitElement inElement, const void* inData, UInt32 inDataSize) override;
	OSStatus GetPropertyInfo(AudioUnitPropertyID inID, AudioUnitScope inScope, AudioUnitElement inElement, UInt32& outDataSize, Boolean& outWritable) override;
	OSStatus GetProperty(AudioUnitPropertyID inID, AudioUnitScope inScope, AudioUnitElement inElement, void* outData) override;
	OSStatus GetParameterInfo(AudioUnitScope inScope, AudioUnitParameterID inID, AudioUnitParameterInfo& outInfo) override;

	OSStatus SetRenderNotification(AURenderCallback proc, void* refCon) override;
	OSStatus RemoveRenderNotification(AURenderCallback proc, void* refCon) override;
	OSStatus RenderBus(AudioUnitRenderActionFlags& flags, const AudioTimeStamp& ts, UInt32 bus, UInt32 frames) override;
private:
	struct Notification
	{
		AURenderCallback proc;
		void* refCon;
		bool operator==(const Notification& that) const { return proc == that.proc && refCon == that.refCon; }
	};
	typedef TThreadSafeList<Notification> NotificationList;

	static OSStatus deviceProc(AudioObjectID, const AudioTimeStamp*, const AudioBufferList* input, const AudioTimeStamp* inputTime,
		AudioBufferList* output, const AudioTimeStamp* outputTime, void* self);
	static OSStatus converterProc(AudioConverterRef, UInt32* packets, AudioBufferList* data, AudioStreamPacketDescription**, void* self);
	static OSStatus deviceChanged(AudioObjectID, UInt32, const AudioObjectPropertyAddress*, void* self);

	void record(const AudioBufferList* input, const AudioTimeStamp& ts);
	void play(AudioBufferList* output, const AudioTimeStamp& ts);
	OSStatus pull(const AudioTimeStamp& ts, UInt32 frames, AudioUnitRenderActionFlags* flags, const AudioBufferList** out);
	void mix(const AudioBufferList& in, UInt32 inChannels, bool interleaved, UInt32 at, UInt32 frames, AudioBufferList* output);
	void notify(AudioUnitRenderActionFlags flags, const AudioTimeStamp& ts, UInt32 bus, UInt32 frames, AudioBufferList* data);

	OSStatus setDevice(AudioDeviceID device);
	void updateDeviceFormats();
	void listen(bool add);
	OSStatus prepare();
	void unprepare();
	void stopDevice();
	void setRunning(bool running);
	bool playing() { return m_enableOutput; }

	const bool m_canRecord;
	const AudioObjectPropertySelector m_follows;
	AudioDeviceID m_device = kAudioObjectUnknown;
	AudioDeviceIOProcID m_procID = nullptr;
	bool m_enableOutput = true, m_enableInput = false, m_running = false, m_startAtZero = true;
	bool m_clientFormatSet[2] = {};
	AudioStreamBasicDescription m_deviceFormat[2] = {};	// output, input
	std::vector<SInt32> m_channelMap[2];		// as the client set it: output, input
	AURenderCallbackStruct m_inputCallback = {};
	AudioOutputUnitStartAtTimeParams m_startTime = {};
	NotificationList m_notifications;
	std::atomic<bool> m_hasNotifications { false };

	// set up by prepare(), used on the I/O thread
	std::vector<SInt32> m_map[2];
	AudioConverterRef m_playConverter = nullptr, m_recordConverter = nullptr;
	std::vector<Float32> m_playBuffer, m_recordBuffer;
	std::vector<char> m_inputListStorage;
	bool m_startPending = false;
	Float64 m_outputZero = 0, m_inputZero = 0, m_clientTime = 0;
	AudioTimeStamp m_cycleTime = {}, m_inputTime = {};
	const AudioBufferList* m_input = nullptr;
	UInt32 m_inputFrames = 0;
	UInt32 m_recordOffset = 0;
	OSStatus m_pullError = noErr;
};

class DefaultOutputAU : public AUHAL
{
public:
	DefaultOutputAU(AudioComponentInstance inInstance) : AUHAL(inInstance, false, kAudioHardwarePropertyDefaultOutputDevice) {}
};

class SystemOutputAU : public AUHAL
{
public:
	SystemOutputAU(AudioComponentInstance inInstance) : AUHAL(inInstance, false, kAudioHardwarePropertyDefaultSystemOutputDevice) {}
};

#endif
