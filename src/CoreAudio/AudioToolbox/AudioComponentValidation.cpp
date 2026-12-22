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

#include "AudioComponentValidation.h"
#include <AudioToolbox/AudioToolbox.h>
#include <CoreFoundation/CoreFoundation.h>
#include <crt_externs.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {

struct Validator
{
	void (*report)(bool, const char*);
	bool failed = false;

	__attribute__((format(printf, 3, 4)))
	bool check(bool passed, const char* format, ...)
	{
		char line[256];
		va_list ap;
		va_start(ap, format);
		vsnprintf(line, sizeof(line), format, ap);
		va_end(ap);
		if (report)
			report(passed, line);
		failed |= !passed;
		return passed;
	}
};

struct Buffers
{
	std::vector<char> list;
	std::vector<std::vector<Float32>> data;

	Buffers(UInt32 channels, UInt32 frames)
	: list(offsetof(AudioBufferList, mBuffers) + channels * sizeof(AudioBuffer)), data(channels, std::vector<Float32>(frames))
	{
		get()->mNumberBuffers = channels;
		for (UInt32 i = 0; i < channels; i++)
			get()->mBuffers[i] = { 1, UInt32(frames * sizeof(Float32)), data[i].data() };
	}
	AudioBufferList* get() { return reinterpret_cast<AudioBufferList*>(list.data()); }
};

}

static OSStatus sineInput(void* phase, AudioUnitRenderActionFlags*, const AudioTimeStamp* time, UInt32, UInt32 frames, AudioBufferList* data)
{
	for (UInt32 b = 0; b < data->mNumberBuffers; b++)
	{
		Float32* out = static_cast<Float32*>(data->mBuffers[b].mData);
		if (!out)
			return kAudio_ParamError;
		for (UInt32 i = 0; i < frames * data->mBuffers[b].mNumberChannels; i++)
			out[i] = 0.25f * sinf(float(fmod(time->mSampleTime + i, 100)) * float(2 * M_PI / 100));
	}
	return noErr;
}

static UInt32 elementCount(AudioUnit unit, AudioUnitScope scope)
{
	UInt32 count = 0, size = sizeof(count);
	return AudioUnitGetProperty(unit, kAudioUnitProperty_ElementCount, scope, 0, &count, &size) == noErr ? count : 0;
}

static void checkParameters(Validator& v, AudioUnit unit)
{
	for (AudioUnitScope scope : { kAudioUnitScope_Global, kAudioUnitScope_Input, kAudioUnitScope_Output })
	{
		UInt32 size = 0;
		if (AudioUnitGetPropertyInfo(unit, kAudioUnitProperty_ParameterList, scope, 0, &size, nullptr) != noErr || !size)
			continue;
		if (scope != kAudioUnitScope_Global && !elementCount(unit, scope))
			continue;

		std::vector<AudioUnitParameterID> ids(size / sizeof(AudioUnitParameterID));
		if (!v.check(AudioUnitGetProperty(unit, kAudioUnitProperty_ParameterList, scope, 0, ids.data(), &size) == noErr, "Parameter list, scope %u", unsigned(scope)))
			continue;

		for (AudioUnitParameterID id : ids)
		{
			AudioUnitParameterInfo info = {};
			size = sizeof(info);
			if (!v.check(AudioUnitGetProperty(unit, kAudioUnitProperty_ParameterInfo, scope, id, &info, &size) == noErr, "Parameter %u info", unsigned(id)))
				continue;
			if ((info.flags & kAudioUnitParameterFlag_HasCFNameString) && (info.flags & kAudioUnitParameterFlag_CFNameRelease) && info.cfNameString)
				CFRelease(info.cfNameString);

			v.check(isfinite(info.minValue) && isfinite(info.maxValue) && info.minValue <= info.maxValue, "Parameter %u range", unsigned(id));
			if (info.flags & kAudioUnitParameterFlag_MeterReadOnly)
				continue;

			AudioUnitParameterValue value = 0;
			if (info.flags & kAudioUnitParameterFlag_IsReadable)
			{
				v.check(info.defaultValue >= info.minValue && info.defaultValue <= info.maxValue, "Parameter %u default value", unsigned(id));
				v.check(AudioUnitGetParameter(unit, id, scope, 0, &value) == noErr && isfinite(value), "Parameter %u is readable", unsigned(id));
			}
			if ((info.flags & kAudioUnitParameterFlag_IsReadable) && (info.flags & kAudioUnitParameterFlag_IsWritable))
				v.check(AudioUnitSetParameter(unit, id, scope, 0, value, 0) == noErr, "Parameter %u is writable", unsigned(id));
		}
	}
}

static void checkState(Validator& v, AudioUnit unit, const AudioComponentDescription& desc)
{
	CFPropertyListRef state = nullptr;
	UInt32 size = sizeof(state);
	if (!v.check(AudioUnitGetProperty(unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &state, &size) == noErr && state
			&& CFGetTypeID(state) == CFDictionaryGetTypeID(), "Class info is a dictionary"))
		return;

	const struct { CFStringRef key; OSType code; } keys[] = {
		{ CFSTR(kAUPresetTypeKey), desc.componentType }, { CFSTR(kAUPresetSubtypeKey), desc.componentSubType },
		{ CFSTR(kAUPresetManufacturerKey), desc.componentManufacturer }
	};
	for (auto const& [key, code] : keys)
	{
		CFTypeRef value = CFDictionaryGetValue((CFDictionaryRef) state, key);
		SInt32 number = 0;
		v.check(value && CFGetTypeID(value) == CFNumberGetTypeID() && CFNumberGetValue((CFNumberRef) value, kCFNumberSInt32Type, &number) && OSType(number) == code,
			"Class info %s", CFStringGetCStringPtr(key, kCFStringEncodingUTF8) ?: "key");
	}
	v.check(AudioUnitSetProperty(unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &state, sizeof(state)) == noErr, "Class info can be restored");
	CFRelease(state);
}

static bool renderBus(Validator& v, AudioUnit unit, UInt32 bus, UInt32 frames, Float64 sampleTime)
{
	AudioStreamBasicDescription format = {};
	UInt32 size = sizeof(format);
	if (!v.check(AudioUnitGetProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, bus, &format, &size) == noErr
			&& format.mChannelsPerFrame, "Output %u has a stream format", unsigned(bus)))
		return false;
	if (format.mFormatID != kAudioFormatLinearPCM || !(format.mFormatFlags & kAudioFormatFlagIsFloat) || format.mBitsPerChannel != 32)
		return true;

	const bool interleaved = !(format.mFormatFlags & kAudioFormatFlagIsNonInterleaved);
	Buffers buffers(interleaved ? 1 : format.mChannelsPerFrame, frames * (interleaved ? format.mChannelsPerFrame : 1));
	if (interleaved)
		buffers.get()->mBuffers[0].mNumberChannels = format.mChannelsPerFrame;

	AudioTimeStamp time = {};
	time.mFlags = kAudioTimeStampSampleTimeValid;
	time.mSampleTime = sampleTime;
	AudioUnitRenderActionFlags flags = 0;
	const OSStatus status = AudioUnitRender(unit, &flags, &time, bus, frames, buffers.get());
	if (!v.check(status == noErr, "Render %u frames on output %u (%d)", unsigned(frames), unsigned(bus), int(status)))
		return false;

	bool finite = true;
	for (UInt32 b = 0; b < buffers.get()->mNumberBuffers; b++)
	{
		const AudioBuffer& buffer = buffers.get()->mBuffers[b];
		const Float32* samples = static_cast<const Float32*>(buffer.mData);
		for (UInt32 i = 0; samples && i < buffer.mDataByteSize / sizeof(Float32); i++)
			finite &= isfinite(samples[i]) != 0;
	}
	return v.check(finite, "Output %u is finite", unsigned(bus));
}

static void checkRender(Validator& v, AudioUnit unit, const AudioComponentDescription& desc)
{
	const UInt32 maxFrames = 1024;
	v.check(AudioUnitSetProperty(unit, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &maxFrames, sizeof(maxFrames)) == noErr, "Maximum frames per slice");

	const UInt32 inputs = elementCount(unit, kAudioUnitScope_Input), outputs = elementCount(unit, kAudioUnitScope_Output);
	AURenderCallbackStruct input = { sineInput, nullptr };
	for (UInt32 i = 0; i < inputs; i++)
		v.check(AudioUnitSetProperty(unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, i, &input, sizeof(input)) == noErr, "Input %u accepts a callback", unsigned(i));

	const OSStatus status = AudioUnitInitialize(unit);
	if (!v.check(status == noErr, "Initialize (%d)", int(status)))
		return;

	const bool music = desc.componentType == kAudioUnitType_MusicDevice || desc.componentType == kAudioUnitType_MusicEffect;
	if (music)
		v.check(MusicDeviceMIDIEvent(unit, 0x90, 60, 100, 0) == noErr, "Note on");

	Float64 sampleTime = 0;
	for (UInt32 frames : { 512u, 64u, 137u, 1u, 1024u })
	{
		for (UInt32 bus = 0; bus < outputs; bus++)
			if (!renderBus(v, unit, bus, frames, sampleTime))
				break;
		sampleTime += frames;
	}

	// More than was agreed on must be refused rather than overrun a buffer
	if (outputs)
	{
		AudioStreamBasicDescription format = {};
		UInt32 size = sizeof(format);
		if (AudioUnitGetProperty(unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, &format, &size) == noErr
			&& (format.mFormatFlags & kAudioFormatFlagIsNonInterleaved) && format.mBytesPerFrame == sizeof(Float32))
		{
			Buffers buffers(format.mChannelsPerFrame, maxFrames + 1);
			AudioTimeStamp time = {};
			time.mFlags = kAudioTimeStampSampleTimeValid;
			time.mSampleTime = sampleTime;
			AudioUnitRenderActionFlags flags = 0;
			v.check(AudioUnitRender(unit, &flags, &time, 0, maxFrames + 1, buffers.get()) != noErr, "Too many frames are refused");
		}
	}

	if (music)
		v.check(MusicDeviceMIDIEvent(unit, 0x80, 60, 0, 0) == noErr, "Note off");
	v.check(AudioUnitReset(unit, kAudioUnitScope_Global, 0) == noErr, "Reset");
	if (outputs)
		renderBus(v, unit, 0, 512, 0);
	v.check(AudioUnitUninitialize(unit) == noErr, "Uninitialize");
}

AudioComponentValidationResult ValidateAudioUnit(AudioComponent component, void (*report)(bool passed, const char* line))
{
	Validator v { report };
	AudioComponentDescription desc = {};

	if (!v.check(AudioComponentGetDescription(component, &desc) == noErr, "Description"))
		return kAudioComponentValidationResult_Failed;

	for (int pass = 0; pass < 3 && !v.failed; pass++)
	{
		AudioUnit unit = nullptr;
		OSStatus status = AudioComponentInstanceNew(component, &unit);
		if (!v.check(status == noErr && unit, "Open (%d)", int(status)))
			return status == kAudioUnitErr_Unauthorized ? kAudioComponentValidationResult_UnauthorizedError_Open : kAudioComponentValidationResult_Failed;

		if (desc.componentType == kAudioUnitType_Output || desc.componentType == kAudioUnitType_OfflineEffect || desc.componentType == kAudioUnitType_Panner)
			v.check(AudioComponentInstanceCanDo(unit, kAudioUnitInitializeSelect), "Can be initialized");
		else
		{
			// Protection schemes report themselves here; that is not a broken plug-in
			status = AudioUnitInitialize(unit);
			if (status == kAudioUnitErr_Unauthorized)
			{
				AudioComponentInstanceDispose(unit);
				return kAudioComponentValidationResult_UnauthorizedError_Init;
			}
			if (status == noErr)
				AudioUnitUninitialize(unit);

			checkParameters(v, unit);
			checkState(v, unit, desc);
			checkRender(v, unit, desc);
		}
		v.check(AudioComponentInstanceDispose(unit) == noErr, "Close");
	}
	return v.failed ? kAudioComponentValidationResult_Failed : kAudioComponentValidationResult_Passed;
}

// Exit statuses of auval: 0 passed, 1 failed, anything else as below
static AudioComponentValidationResult resultForStatus(int status)
{
	if (!WIFEXITED(status))
		return kAudioComponentValidationResult_Failed;
	switch (WEXITSTATUS(status))
	{
		case 0: return kAudioComponentValidationResult_Passed;
		case 2: return kAudioComponentValidationResult_UnauthorizedError_Open;
		case 3: return kAudioComponentValidationResult_UnauthorizedError_Init;
		default: return kAudioComponentValidationResult_Failed;
	}
}

static AudioComponentValidationResult runChild(const AudioComponentDescription& desc, double timeout)
{
	char codes[3][9];
	const OSType values[3] = { desc.componentType, desc.componentSubType, desc.componentManufacturer };
	for (int i = 0; i < 3; i++)
		snprintf(codes[i], sizeof(codes[i]), "%08x", unsigned(values[i]));
	char path[] = "/usr/bin/auval", verb[] = "-x";
	char* argv[] = { path, verb, codes[0], codes[1], codes[2], nullptr };

	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
	posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);

	pid_t pid;
	const int error = posix_spawn(&pid, path, &actions, nullptr, argv, *_NSGetEnviron());
	posix_spawn_file_actions_destroy(&actions);
	if (error)
		return kAudioComponentValidationResult_Unknown;

	// Without a limit from the caller a hung plug-in would still hang its host
	const double limit = timeout > 0 ? timeout : 120;
	const CFAbsoluteTime start = CFAbsoluteTimeGetCurrent();
	for (;;)
	{
		int status;
		const pid_t rv = waitpid(pid, &status, WNOHANG);
		if (rv == pid)
			return resultForStatus(status);
		if (rv < 0 && errno != EINTR)
			return kAudioComponentValidationResult_Unknown;
		if (CFAbsoluteTimeGetCurrent() - start > limit)
		{
			kill(pid, SIGKILL);
			while (waitpid(pid, &status, 0) < 0 && errno == EINTR);
			return kAudioComponentValidationResult_TimedOut;
		}
		usleep(5000);
	}
}

#define kValidationDomain CFSTR("com.apple.audio.AudioUnitValidation")

AudioComponentValidationResult ValidateInChildProcess(const AudioComponentDescription& desc, const std::string& bundlePath, double timeout, bool force)
{
	// The bundle's modification times identify what was validated
	struct stat info = {}, code = {};
	stat((bundlePath + "/Contents/Info.plist").c_str(), &info);
	stat((bundlePath + "/Contents/MacOS").c_str(), &code);
	CFStringRef key = CFStringCreateWithFormat(nullptr, nullptr, CFSTR("%08x-%08x-%08x-%s"), unsigned(desc.componentType),
		unsigned(desc.componentSubType), unsigned(desc.componentManufacturer), bundlePath.c_str());
	CFStringRef version = CFStringCreateWithFormat(nullptr, nullptr, CFSTR("%ld.%ld-%ld.%ld"), long(info.st_mtimespec.tv_sec), long(info.st_mtimespec.tv_nsec),
		long(code.st_mtimespec.tv_sec), long(code.st_mtimespec.tv_nsec));

	AudioComponentValidationResult result = kAudioComponentValidationResult_Unknown;
	if (!force)
	{
		CFPropertyListRef known = CFPreferencesCopyAppValue(key, kValidationDomain);
		if (known && CFGetTypeID(known) == CFArrayGetTypeID() && CFArrayGetCount((CFArrayRef) known) == 2)
		{
			CFTypeRef knownVersion = CFArrayGetValueAtIndex((CFArrayRef) known, 0), value = CFArrayGetValueAtIndex((CFArrayRef) known, 1);
			if (CFEqual(knownVersion, version) && CFGetTypeID(value) == CFNumberGetTypeID())
				CFNumberGetValue((CFNumberRef) value, kCFNumberSInt32Type, &result);
		}
		if (known)
			CFRelease(known);
	}

	if (result == kAudioComponentValidationResult_Unknown)
	{
		result = runChild(desc, timeout);
		// A slow machine is not a property of the plug-in, so time-outs are tried again
		if (result != kAudioComponentValidationResult_Unknown && result != kAudioComponentValidationResult_TimedOut)
		{
			CFNumberRef number = CFNumberCreate(nullptr, kCFNumberSInt32Type, &result);
			CFTypeRef values[] = { version, number };
			CFArrayRef entry = CFArrayCreate(nullptr, values, 2, &kCFTypeArrayCallBacks);
			CFPreferencesSetAppValue(key, entry, kValidationDomain);
			CFPreferencesAppSynchronize(kValidationDomain);
			CFRelease(entry);
			CFRelease(number);
		}
	}
	CFRelease(version);
	CFRelease(key);
	return result;
}
