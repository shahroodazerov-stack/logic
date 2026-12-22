/*
 This file is part of Darling.

 Copyright (C) 2019 Lubos Dolezel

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

#include "HAL.h"
#include <algorithm>
#include <cstring>

// The public entry points: argument checks and the size rules that every
// property shares.

static OSStatus getProperty(AudioObjectID id, const Address* a, UInt32 qualifierSize, const void* qualifier, Value& out)
{
	if (!a)
		return kAudioHardwareIllegalOperationError;
	Object* obj = findObject(id);
	if (!obj)
		return kAudioHardwareBadObjectError;
	std::lock_guard<std::mutex> l(halLock());
	return obj->get(*a, qualifierSize, qualifier, out);
}

void AudioObjectShow(AudioObjectID inObjectID)
{
	if (Object* obj = findObject(inObjectID))
		obj->show();
}

Boolean AudioObjectHasProperty(AudioObjectID inObjectID, const AudioObjectPropertyAddress* inAddress)
{
	Value v;
	// A property that needs a qualifier exists even though this lacks one.
	const OSStatus status = getProperty(inObjectID, inAddress, 0, nullptr, v);
	return status == noErr || status == kAudioHardwareBadPropertySizeError;
}

OSStatus AudioObjectIsPropertySettable(AudioObjectID inObjectID, const AudioObjectPropertyAddress* inAddress, Boolean* outIsSettable)
{
	if (!outIsSettable)
		return kAudioHardwareIllegalOperationError;
	if (!findObject(inObjectID))
		return kAudioHardwareBadObjectError;
	if (!AudioObjectHasProperty(inObjectID, inAddress))
		return kAudioHardwareUnknownPropertyError;
	Object* obj = findObject(inObjectID);
	if (!obj)
		return kAudioHardwareBadObjectError;
	*outIsSettable = obj->settable(*inAddress);
	return noErr;
}

OSStatus AudioObjectGetPropertyDataSize(AudioObjectID inObjectID, const AudioObjectPropertyAddress* inAddress,
	UInt32 inQualifierDataSize, const void* inQualifierData, UInt32* outDataSize)
{
	if (!outDataSize)
		return kAudioHardwareIllegalOperationError;
	Value v;
	OSStatus status = getProperty(inObjectID, inAddress, inQualifierDataSize, inQualifierData, v);
	if (status == noErr)
		*outDataSize = v.bytes.size();
	return status;
}

OSStatus AudioObjectGetPropertyData(AudioObjectID inObjectID, const AudioObjectPropertyAddress* inAddress,
	UInt32 inQualifierDataSize, const void* inQualifierData, UInt32* ioDataSize, void* outData)
{
	if (!ioDataSize || !outData)
		return kAudioHardwareIllegalOperationError;
	Value v;
	v.inOut = outData;
	v.inOutSize = *ioDataSize;
	OSStatus status = getProperty(inObjectID, inAddress, inQualifierDataSize, inQualifierData, v);
	if (status != noErr)
		return status;
	size_t size = v.bytes.size();
	if (*ioDataSize < size)
	{
		// An array may be read in part, in whole elements; nothing else may.
		if (!v.unit)
			return kAudioHardwareBadPropertySizeError;
		size = *ioDataSize / v.unit * v.unit;
	}
	std::memcpy(outData, v.bytes.data(), size);
	// A truncated C string still ends.
	if (v.unit == 1 && size && size < v.bytes.size())
		static_cast<char*>(outData)[size - 1] = 0;
	*ioDataSize = size;
	v.object = nullptr;	// the caller owns it now
	return noErr;
}

OSStatus AudioObjectSetPropertyData(AudioObjectID inObjectID, const AudioObjectPropertyAddress* inAddress,
	UInt32 inQualifierDataSize, const void* inQualifierData, UInt32 inDataSize, const void* inData)
{
	if (!inAddress || !inData)
		return kAudioHardwareIllegalOperationError;
	Object* obj = findObject(inObjectID);
	if (!obj)
		return kAudioHardwareBadObjectError;
	if (!AudioObjectHasProperty(inObjectID, inAddress))
		return kAudioHardwareUnknownPropertyError;
	return obj->set(*inAddress, inDataSize, inData);
}

OSStatus AudioObjectAddPropertyListener(AudioObjectID inObjectID, const AudioObjectPropertyAddress* inAddress,
	AudioObjectPropertyListenerProc inListener, void* inClientData)
{
	if (!inAddress || !inListener)
		return kAudioHardwareIllegalOperationError;
	return findObject(inObjectID) ? addListener(inObjectID, *inAddress, inListener, inClientData, nullptr, nullptr)
		: OSStatus(kAudioHardwareBadObjectError);
}

OSStatus AudioObjectRemovePropertyListener(AudioObjectID inObjectID, const AudioObjectPropertyAddress* inAddress,
	AudioObjectPropertyListenerProc inListener, void* inClientData)
{
	if (!inAddress || !inListener)
		return kAudioHardwareIllegalOperationError;
	return removeListener(inObjectID, *inAddress, inListener, inClientData, nullptr, nullptr);
}

OSStatus AudioObjectAddPropertyListenerBlock(AudioObjectID inObjectID, const AudioObjectPropertyAddress* inAddress,
	dispatch_queue_t inDispatchQueue, AudioObjectPropertyListenerBlock inListener)
{
	if (!inAddress || !inListener)
		return kAudioHardwareIllegalOperationError;
	return findObject(inObjectID) ? addListener(inObjectID, *inAddress, nullptr, nullptr, inDispatchQueue, inListener)
		: OSStatus(kAudioHardwareBadObjectError);
}

OSStatus AudioObjectRemovePropertyListenerBlock(AudioObjectID inObjectID, const AudioObjectPropertyAddress* inAddress,
	dispatch_queue_t inDispatchQueue, AudioObjectPropertyListenerBlock inListener)
{
	if (!inAddress || !inListener)
		return kAudioHardwareIllegalOperationError;
	return removeListener(inObjectID, *inAddress, nullptr, nullptr, inDispatchQueue, inListener);
}

OSStatus AudioHardwareUnload(void)
{
	return noErr;
}

OSStatus AudioHardwareCreateAggregateDevice(CFDictionaryRef inDescription, AudioObjectID* outDeviceID)
{
	return createAggregate(inDescription, outDeviceID);
}

OSStatus AudioHardwareDestroyAggregateDevice(AudioObjectID inDeviceID)
{
	return destroyAggregate(inDeviceID);
}

// The deprecated calls name a direction and channel instead of an address.
static Address addressFor(AudioObjectID id, UInt32 channel, Boolean isInput, AudioObjectPropertySelector selector)
{
	return { selector, AudioObjectPropertyScope(id == kAudioObjectSystemObject ? kAudioObjectPropertyScopeGlobal
		: isInput ? kAudioObjectPropertyScopeInput : kAudioObjectPropertyScopeOutput), channel };
}

OSStatus AudioDeviceGetProperty(AudioDeviceID inDevice, UInt32 inChannel, Boolean isInput, AudioDevicePropertyID inPropertyID,
	UInt32* ioPropertyDataSize, void* outPropertyData)
{
	const Address a = addressFor(inDevice, inChannel, isInput, inPropertyID);
	return AudioObjectGetPropertyData(inDevice, &a, 0, nullptr, ioPropertyDataSize, outPropertyData);
}

OSStatus AudioDeviceGetPropertyInfo(AudioDeviceID inDevice, UInt32 inChannel, Boolean isInput, AudioDevicePropertyID inPropertyID,
	UInt32* outSize, Boolean* outWritable)
{
	const Address a = addressFor(inDevice, inChannel, isInput, inPropertyID);
	UInt32 size;
	OSStatus status = AudioObjectGetPropertyDataSize(inDevice, &a, 0, nullptr, &size);
	if (status == noErr && outSize)
		*outSize = size;
	if (status == noErr && outWritable)
		status = AudioObjectIsPropertySettable(inDevice, &a, outWritable);
	return status;
}

OSStatus AudioDeviceSetProperty(AudioDeviceID inDevice, const AudioTimeStamp* inWhen, UInt32 inChannel, Boolean isInput,
	AudioDevicePropertyID inPropertyID, UInt32 inPropertyDataSize, const void* inPropertyData)
{
	const Address a = addressFor(inDevice, inChannel, isInput, inPropertyID);
	return AudioObjectSetPropertyData(inDevice, &a, 0, nullptr, inPropertyDataSize, inPropertyData);
}

OSStatus AudioHardwareGetProperty(AudioHardwarePropertyID inPropId, UInt32* ioPropertyDataSize, void* outPropertyData)
{
	return AudioDeviceGetProperty(kAudioObjectSystemObject, 0, false, inPropId, ioPropertyDataSize, outPropertyData);
}

OSStatus AudioHardwareGetPropertyInfo(AudioHardwarePropertyID inPropertyID, UInt32* outSize, Boolean* outWritable)
{
	return AudioDeviceGetPropertyInfo(kAudioObjectSystemObject, 0, false, inPropertyID, outSize, outWritable);
}

OSStatus AudioHardwareSetProperty(AudioHardwarePropertyID inPropertyID, UInt32 inPropertyDataSize, const void* inPropertyData)
{
	return AudioDeviceSetProperty(kAudioObjectSystemObject, nullptr, 0, false, inPropertyID, inPropertyDataSize, inPropertyData);
}

#define WITH_DEVICE(call) Device* d = findDevice(inDevice); return d ? d->call : OSStatus(kAudioHardwareBadDeviceError)

OSStatus AudioDeviceCreateIOProcID(AudioObjectID inDevice, AudioDeviceIOProc inProc, void* inClientData, AudioDeviceIOProcID* outIOProcID)
{
	if (!outIOProcID)
		return kAudioHardwareIllegalOperationError;
	WITH_DEVICE(createProc(inProc, inClientData, nullptr, outIOProcID));
}

OSStatus AudioDeviceCreateIOProcIDWithBlock(AudioDeviceIOProcID* outIOProcID, AudioObjectID inDevice, dispatch_queue_t inDispatchQueue,
	AudioDeviceIOBlock inIOBlock)
{
	if (!outIOProcID || !inIOBlock)
		return kAudioHardwareIllegalOperationError;
	Device* d = findDevice(inDevice);
	if (!d)
		return kAudioHardwareBadDeviceError;
	if (!inDispatchQueue)
		return d->createProc(nullptr, nullptr, inIOBlock, outIOProcID);
	// The I/O thread waits for the block, so the queue sees one cycle at a time.
	return d->createProc(nullptr, nullptr, ^(const AudioTimeStamp* now, const AudioBufferList* input, const AudioTimeStamp* inputTime,
			AudioBufferList* output, const AudioTimeStamp* outputTime) {
		dispatch_sync(inDispatchQueue, ^{ inIOBlock(now, input, inputTime, output, outputTime); });
	}, outIOProcID);
}

OSStatus AudioDeviceAddIOProc(AudioDeviceID inDevice, AudioDeviceIOProc inProc, void* inClientData)
{
	WITH_DEVICE(createProc(inProc, inClientData, nullptr, nullptr));
}

OSStatus AudioDeviceDestroyIOProcID(AudioObjectID inDevice, AudioDeviceIOProcID inIOProcID)
{
	WITH_DEVICE(destroyProc(inIOProcID));
}

OSStatus AudioDeviceRemoveIOProc(AudioDeviceID inDevice, AudioDeviceIOProc inProc)
{
	WITH_DEVICE(destroyProc(inProc));
}

OSStatus AudioDeviceStart(AudioObjectID inDevice, AudioDeviceIOProcID inProcID)
{
	WITH_DEVICE(start(inProcID, nullptr, 0));
}

OSStatus AudioDeviceStartAtTime(AudioObjectID inDevice, AudioDeviceIOProcID inProcID, AudioTimeStamp* ioRequestedStartTime, UInt32 inFlags)
{
	WITH_DEVICE(start(inProcID, ioRequestedStartTime, inFlags));
}

OSStatus AudioDeviceStop(AudioObjectID inDevice, AudioDeviceIOProcID inProcID)
{
	WITH_DEVICE(stop(inProcID));
}

OSStatus AudioDeviceGetCurrentTime(AudioObjectID inDevice, AudioTimeStamp* outTime)
{
	if (!outTime)
		return kAudioHardwareIllegalOperationError;
	WITH_DEVICE(currentTime(outTime));
}

OSStatus AudioDeviceTranslateTime(AudioObjectID inDevice, const AudioTimeStamp* inTime, AudioTimeStamp* outTime)
{
	if (!inTime || !outTime)
		return kAudioHardwareIllegalOperationError;
	WITH_DEVICE(translate(inTime, outTime));
}

OSStatus AudioDeviceGetNearestStartTime(AudioObjectID inDevice, AudioTimeStamp* ioRequestedStartTime, UInt32 inFlags)
{
	if (!ioRequestedStartTime)
		return kAudioHardwareIllegalOperationError;
	WITH_DEVICE(nearestStart(ioRequestedStartTime, inFlags));
}
