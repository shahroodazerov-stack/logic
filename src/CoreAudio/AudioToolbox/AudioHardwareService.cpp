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
#include <AudioToolbox/AudioHardwareService.h>

// These add one thing to the HAL: a master volume and balance for devices
// that only have controls for individual channels.
enum { kVirtualMasterVolume = 'vmvc', kVirtualMasterBalance = 'vmbc' };

static AudioObjectPropertyAddress channelVolume(const AudioObjectPropertyAddress* a, UInt32 channel)
{
	return { kAudioDevicePropertyVolumeScalar, a->mScope, channel };
}

static bool isVirtual(const AudioObjectPropertyAddress* a)
{
	return a && (a->mSelector == kVirtualMasterVolume || a->mSelector == kVirtualMasterBalance);
}

// The left and right volumes; false if the device has none.
static bool channelVolumes(AudioObjectID object, const AudioObjectPropertyAddress* a, Float32 v[2])
{
	for (UInt32 c = 0; c < 2; c++)
	{
		const AudioObjectPropertyAddress address = channelVolume(a, c + 1);
		UInt32 size = sizeof(Float32);
		if (AudioObjectGetPropertyData(object, &address, 0, nullptr, &size, v + c) != noErr)
		{
			if (!c)
				return false;
			v[1] = v[0];
		}
	}
	return true;
}

OSStatus AudioHardwareServiceGetPropertyData(AudioObjectID object, const AudioObjectPropertyAddress* a, UInt32 qualifierSize, const void* qualifier, UInt32* size, void* data)
{
	if (!isVirtual(a))
		return AudioObjectGetPropertyData(object, a, qualifierSize, qualifier, size, data);
	Float32 v[2];
	if (!channelVolumes(object, a, v))
		return kAudioHardwareUnknownPropertyError;
	if (!size || !data)
		return kAudioHardwareIllegalOperationError;
	if (*size < sizeof(Float32))
		return kAudioHardwareBadPropertySizeError;
	const Float32 loudest = v[0] > v[1] ? v[0] : v[1];
	*size = sizeof(Float32);
	*static_cast<Float32*>(data) = a->mSelector == kVirtualMasterVolume ? loudest
		: loudest <= 0 ? 0.5f : v[0] > v[1] ? v[1] / v[0] / 2 : 1 - v[0] / v[1] / 2;
	return noErr;
}

Boolean AudioHardwareServiceHasProperty(AudioObjectID object, const AudioObjectPropertyAddress* a)
{
	Float32 v[2];
	return isVirtual(a) ? channelVolumes(object, a, v) : AudioObjectHasProperty(object, a);
}

OSStatus AudioHardwareServiceIsPropertySettable(AudioObjectID object, const AudioObjectPropertyAddress* a, Boolean* settable)
{
	if (!isVirtual(a))
		return AudioObjectIsPropertySettable(object, a, settable);
	const AudioObjectPropertyAddress first = channelVolume(a, 1);
	return AudioObjectIsPropertySettable(object, &first, settable);
}

OSStatus AudioHardwareServiceSetPropertyData(AudioObjectID object, const AudioObjectPropertyAddress* a, UInt32 qualifierSize, const void* qualifier, UInt32 size, const void* data)
{
	if (!isVirtual(a))
		return AudioObjectSetPropertyData(object, a, qualifierSize, qualifier, size, data);
	Float32 v[2];
	if (!channelVolumes(object, a, v))
		return kAudioHardwareUnknownPropertyError;
	if (size != sizeof(Float32) || !data)
		return kAudioHardwareBadPropertySizeError;
	const Float32 value = *static_cast<const Float32*>(data);
	if (!(value >= 0 && value <= 1))
		return kAudioHardwareIllegalOperationError;
	const Float32 loudest = v[0] > v[1] ? v[0] : v[1];
	Float32 next[2];
	for (int c = 0; c < 2; c++)
		next[c] = a->mSelector == kVirtualMasterVolume ? (loudest > 0 ? value * v[c] / loudest : value)
			: loudest * (c ? (value < 0.5f ? value * 2 : 1) : (value > 0.5f ? (1 - value) * 2 : 1));
	for (UInt32 c = 0; c < 2; c++)
	{
		const AudioObjectPropertyAddress address = channelVolume(a, c + 1);
		if (AudioObjectHasProperty(object, &address))
			if (const OSStatus err = AudioObjectSetPropertyData(object, &address, 0, nullptr, sizeof(Float32), next + c))
				return err;
	}
	return noErr;
}
