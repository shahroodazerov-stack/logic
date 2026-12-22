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

#include <AudioToolbox/AudioComponent.h>
#include <AudioToolbox/AudioUnit.h>
#include <CarbonCore/Components.h>
#include <CarbonCore/Resources.h>
#include <CarbonCore/MacErrors.h>
#include <CarbonCore/MacMemory.h>
#include <dispatch/dispatch.h>
#include "AudioComponentManager.h"
#include "AudioComponentValidation.h"

AudioComponent AudioComponentRegister(const AudioComponentDescription *inDesc, CFStringRef inName,
	UInt32 inVersion, AudioComponentFactoryFunction inFactory)
{
	if (!inDesc || !inName || !inFactory)
		return nullptr;

	AudioComponentManager::Registration reg;
	reg.desc = *inDesc;
	reg.desc.componentFlagsMask = 0;
	reg.name.resize(CFStringGetMaximumSizeForEncoding(CFStringGetLength(inName), kCFStringEncodingUTF8) + 1);
	if (!CFStringGetCString(inName, &reg.name[0], reg.name.size(), kCFStringEncodingUTF8))
		return nullptr;
	reg.name.resize(strlen(reg.name.c_str()));
	reg.version = inVersion;
	reg.factory = inFactory;
	return AudioComponentManager::instance()->registerComponent(reg);
}

// Component Manager components that have no AudioComponent registration of their own.
static Component nextCarbonComponent(Component after, const AudioComponentDescription* desc)
{
	while ((after = ::FindNextComponent(after, (ComponentDescription*) desc)) != nullptr)
	{
		AudioComponentDescription cd;
		if (::GetComponentInfo(after, (ComponentDescription*) &cd, nullptr, nullptr, nullptr) == noErr
			&& !AudioComponentManager::instance()->contains(&cd))
			break;
	}
	return after;
}

AudioComponent AudioComponentFindNext(AudioComponent inComponent, const AudioComponentDescription* desc)
{
	if (!desc)
		return nullptr;

	AudioComponentManager* manager = AudioComponentManager::instance();
	Component carbon = nullptr;

	if (!inComponent || manager->isOurInstance(inComponent))
	{
		if (!inComponent)
			manager->rescan();
		if (AudioComponent next = manager->findNext(inComponent, desc))
			return next;
	}
	else
		carbon = Component(inComponent);

	return (AudioComponent) nextCarbonComponent(carbon, desc);
}

UInt32 AudioComponentCount(const AudioComponentDescription* desc)
{
	if (!desc)
		return 0;

	AudioComponentManager::instance()->rescan();
	UInt32 count = AudioComponentManager::instance()->count(desc);
	for (Component c = nullptr; (c = nextCarbonComponent(c, desc)) != nullptr;)
		count++;
	return count;
}

OSStatus AudioComponentCopyName(AudioComponent component, CFStringRef* outName)
{
	if (!outName)
		return kAudio_ParamError;
	*outName = nullptr;

	if (AudioComponentManager::isOurInstance(component))
	{
		AudioComponentManager::Registration reg;
		OSStatus status = AudioComponentManager::instance()->copyRegistration(component, &reg);
		if (status == noErr)
			*outName = CFStringCreateWithCString(nullptr, reg.name.c_str(), kCFStringEncodingUTF8);
		return status;
	}

	Handle handle = ::NewEmptyHandle();
	OSStatus status = ::GetComponentInfo(Component(component), nullptr, handle, nullptr, nullptr);
	if (status == noErr)
		*outName = ::CFStringCreateWithPascalString(nullptr, ConstStr255Param(*handle), kCFStringEncodingMacRoman);
	::DisposeHandle(handle);
	return status;
}

OSStatus AudioComponentGetDescription(AudioComponent component, AudioComponentDescription* outDesc)
{
	if (!outDesc)
		return kAudio_ParamError;
	if (!AudioComponentManager::isOurInstance(component))
		return ::GetComponentInfo(Component(component), (ComponentDescription*) outDesc, nullptr, nullptr, nullptr);

	AudioComponentManager::Registration reg;
	OSStatus status = AudioComponentManager::instance()->copyRegistration(component, &reg);
	if (status == noErr)
		*outDesc = reg.desc;
	return status;
}

#pragma pack(push, 1)
struct PlatformInfo
{
	uint32_t ComponentFlags;
	uint32_t CodeType;
	uint16_t CodeId;
	uint16_t PlatformType;
};

struct CarbonThng
{
    uint32_t Type;
    uint32_t Subtype;
    uint32_t Manufacturer;
    uint32_t ComponentFlags;
    uint32_t ComponentFlagsMask;
    uint32_t CodeType;
    uint16_t CodeId;
    uint32_t NameType;
    uint16_t NameId;
    uint32_t InfoType;
    uint16_t InfoId;
    uint32_t IconType;
    uint16_t IconId;
    uint32_t ComponentVersion;
    uint32_t RegistrationFlags;
    uint16_t IconFamilyId;

    uint32_t PlatformInfoCount;
    PlatformInfo PlatformInfos[];
};
#pragma pack(pop)
#ifdef __LITTLE_ENDIAN__
#	define SWAP(x) x = _bswap(x)

static inline uint16_t _bswap(uint16_t v) { return __builtin_bswap16(v); }
static inline int16_t _bswap(int16_t v) { return __builtin_bswap16(v); }
static inline uint32_t _bswap(uint32_t v) { return __builtin_bswap32(v); }

#else
#	define SWAP(x)
#endif

OSStatus AudioComponentGetVersion(AudioComponent component, UInt32* outVersion)
{
	if (!outVersion)
		return kAudio_ParamError;
	if (AudioComponentManager::isOurInstance(component))
	{
		AudioComponentManager::Registration reg;
		OSStatus status = AudioComponentManager::instance()->copyRegistration(component, &reg);
		if (status == noErr)
			*outVersion = reg.version;
		return status;
	}
	else
	{
		ResFileRefNum resFile, oldFile;
		AudioComponentDescription desc;
		OSStatus status;
		
		status = ::AudioComponentGetDescription(component, &desc);
		if (status != noErr)
			return status;

		status = ::OpenAComponentResFile(Component(component), &resFile);
		if (status != noErr)
			return status;

		oldFile = ::CurResFile();
		::UseResFile(resFile);

		const ResourceCount count = ::Count1Resources('thng');
		bool found = false;

		for (int i = 1; i <= count; i++)
		{
			Handle handle = ::Get1IndResource('thng', i);
			if (handle && ::GetHandleSize(handle) >= sizeof(CarbonThng))
			{
				CarbonThng thng = *((CarbonThng*) *handle);

				SWAP(thng.Type);
				SWAP(thng.Subtype);
				SWAP(thng.Manufacturer);

				if (thng.Type == desc.componentType && thng.Subtype == desc.componentSubType && thng.Manufacturer == desc.componentManufacturer)
				{
					SWAP(thng.ComponentVersion);
					*outVersion = thng.ComponentVersion;
					found = true;
					break;
				}
			}
		}

		::UseResFile(oldFile);
		::CloseComponentResFile(resFile);

		return found ? noErr : invalidComponentID;
	}
}

#if !TARGET_OS_IPHONE

NSImage* AudioComponentGetIcon(AudioComponent component)
{
	return nullptr;
}

#else

UIImage* AudioComponentGetIcon(AudioComponent component, float desiredPointSize)
{
	return nullptr;
}

#endif

OSStatus AudioComponentInstanceNew(AudioComponent component, AudioComponentInstance* outInstance)
{
	if (!outInstance)
		return kAudio_ParamError;
	if (AudioComponentManager::isOurInstance(component))
		return AudioComponentManager::instance()->instantiate(component, outInstance);
	*outInstance = nullptr;
	return ::OpenAComponent(Component(component), (ComponentInstance*) outInstance);
}

void AudioComponentInstantiate(AudioComponent component, AudioComponentInstantiationOptions opts, void(^handler)(AudioComponentInstance, OSStatus))
{
	// The dispatch queue owns a copy of the handler until it has been called, once.
	dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
		AudioComponentInstance instance = nullptr;
		AudioComponentDescription desc;
		OSStatus status = AudioComponentGetDescription(component, &desc);

		// Version 2 units ignore the request to load out of process; a version 3
		// unit would need an extension host process, which does not exist here.
		if (status == noErr && (opts & kAudioComponentInstantiation_LoadOutOfProcess) && (desc.componentFlags & kAudioComponentFlag_IsV3AudioUnit)
			&& (desc.componentFlags & kAudioComponentFlag_RequiresAsyncInstantiation))
			status = kAudioComponentErr_NotPermitted;
		if (status == noErr)
			status = AudioComponentInstanceNew(component, &instance);
		handler(instance, status);
	});
}

OSStatus AudioComponentInstanceDispose(AudioComponentInstance inst)
{
	if (AudioComponentManager::isOurInstance(inst))
		return AudioComponentManager::instance()->dispose(inst);
	return ::CloseComponent(inst);
}

AudioComponent AudioComponentInstanceGetComponent(AudioComponentInstance inst)
{
	if (AudioComponentManager::isOurInstance(inst))
		return AudioComponentManager::getComponent(inst);
	return (AudioComponent) ::GetComponentIDFromComponentInstance(inst);
}

Boolean AudioComponentInstanceCanDo(AudioComponentInstance inst, SInt16 sel)
{
	if (AudioComponentManager::isOurInstance(inst))
	{
		AudioComponentPlugInInterface* iface = AudioComponentManager::instanceInterface(inst);
		return iface && iface->Lookup(sel) != nullptr;
	}
	return ::CallComponentCanDo(inst, sel) > 0; // errors are negative
}

template <typename T>
static bool unitProperty(AudioUnit unit, AudioUnitPropertyID property, AudioUnitScope scope, T* value)
{
	UInt32 size = sizeof(T);
	return AudioUnitGetProperty(unit, property, scope, 0, value, &size) == noErr && size == sizeof(T);
}

static CFNumberRef createNumber(SInt32 value)
{
	return CFNumberCreate(nullptr, kCFNumberSInt32Type, &value);
}

static void addAndRelease(CFMutableDictionaryRef dict, CFStringRef key, CFTypeRef value)
{
	CFDictionarySetValue(dict, key, value);
	CFRelease(value);
}

static CFMutableArrayRef createArray()
{
	return CFArrayCreateMutable(nullptr, 0, &kCFTypeArrayCallBacks);
}

static void appendAndRelease(CFMutableArrayRef array, CFTypeRef value)
{
	CFArrayAppendValue(array, value);
	CFRelease(value);
}

// Default channel counts of every bus of a scope
static CFArrayRef createBusChannels(AudioUnit unit, AudioUnitScope scope)
{
	CFMutableArrayRef array = createArray();
	UInt32 count = 0;
	unitProperty(unit, kAudioUnitProperty_ElementCount, scope, &count);
	for (UInt32 i = 0; i < count; i++)
	{
		AudioStreamBasicDescription format = {};
		UInt32 size = sizeof(format);
		if (AudioUnitGetProperty(unit, kAudioUnitProperty_StreamFormat, scope, i, &format, &size) != noErr)
			break;
		appendAndRelease(array, createNumber(format.mChannelsPerFrame));
	}
	return array;
}

OSStatus AudioComponentCopyConfigurationInfo(AudioComponent component, CFDictionaryRef* outInfo)
{
	if (!outInfo)
		return kAudio_ParamError;
	*outInfo = nullptr;

	AudioUnit unit;
	OSStatus status = AudioComponentInstanceNew(component, &unit);
	if (status != noErr)
		return status;

	CFMutableDictionaryRef info = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	UInt32 size = 0;
	Boolean writable = false;

	const bool customView = AudioUnitGetPropertyInfo(unit, kAudioUnitProperty_CocoaUI, kAudioUnitScope_Global, 0, &size, &writable) == noErr && size > 0;
	CFDictionarySetValue(info, CFSTR(kAudioUnitConfigurationInfo_HasCustomView), customView ? kCFBooleanTrue : kCFBooleanFalse);

	addAndRelease(info, CFSTR(kAudioUnitConfigurationInfo_InitialInputs), createBusChannels(unit, kAudioUnitScope_Input));
	addAndRelease(info, CFSTR(kAudioUnitConfigurationInfo_InitialOutputs), createBusChannels(unit, kAudioUnitScope_Output));

	if (AudioUnitGetPropertyInfo(unit, kAudioUnitProperty_SupportedNumChannels, kAudioUnitScope_Global, 0, &size, &writable) == noErr && size >= sizeof(AUChannelInfo))
	{
		std::vector<AUChannelInfo> channels(size / sizeof(AUChannelInfo));
		size = channels.size() * sizeof(AUChannelInfo);
		if (AudioUnitGetProperty(unit, kAudioUnitProperty_SupportedNumChannels, kAudioUnitScope_Global, 0, channels.data(), &size) == noErr)
		{
			CFMutableArrayRef array = createArray();
			for (const AUChannelInfo& channel : channels)
			{
				CFMutableArrayRef pair = createArray();
				appendAndRelease(pair, createNumber(channel.inChannels));
				appendAndRelease(pair, createNumber(channel.outChannels));
				appendAndRelease(array, pair);
			}
			addAndRelease(info, CFSTR(kAudioUnitConfigurationInfo_ChannelConfigurations), array);
		}
	}

	CFMutableDictionaryRef busCount = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	CFMutableDictionaryRef layouts = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	for (AudioUnitScope scope : { kAudioUnitScope_Input, kAudioUnitScope_Output })
	{
		CFStringRef key = CFStringCreateWithFormat(nullptr, nullptr, CFSTR("%u"), unsigned(scope));
		writable = false;
		AudioUnitGetPropertyInfo(unit, kAudioUnitProperty_ElementCount, scope, 0, &size, &writable);
		CFDictionarySetValue(busCount, key, writable ? kCFBooleanTrue : kCFBooleanFalse);

		if (AudioUnitGetPropertyInfo(unit, kAudioUnitProperty_SupportedChannelLayoutTags, scope, 0, &size, &writable) == noErr && size >= sizeof(AudioChannelLayoutTag))
		{
			std::vector<AudioChannelLayoutTag> tags(size / sizeof(AudioChannelLayoutTag));
			if (AudioUnitGetProperty(unit, kAudioUnitProperty_SupportedChannelLayoutTags, scope, 0, tags.data(), &size) == noErr)
			{
				CFMutableArrayRef array = createArray();
				for (AudioChannelLayoutTag tag : tags)
					appendAndRelease(array, createNumber(tag));
				CFDictionarySetValue(layouts, key, array);
				CFRelease(array);
			}
		}
		CFRelease(key);
	}
	addAndRelease(info, CFSTR(kAudioUnitConfigurationInfo_BusCountWritable), busCount);
	if (CFDictionaryGetCount(layouts))
		CFDictionarySetValue(info, CFSTR(kAudioUnitConfigurationInfo_SupportedChannelLayoutTags), layouts);
	CFRelease(layouts);

	CFURLRef icon = nullptr;
	if (unitProperty(unit, kAudioUnitProperty_IconLocation, kAudioUnitScope_Global, &icon) && icon)
		addAndRelease(info, CFSTR(kAudioUnitConfigurationInfo_IconURL), icon);

	AudioComponentInstanceDispose(unit);
	*outInfo = info;
	return noErr;
}

OSStatus AudioComponentValidate(AudioComponent component, CFDictionaryRef validationParams, AudioComponentValidationResult* result)
{
	if (!result)
		return kAudio_ParamError;
	*result = kAudioComponentValidationResult_Unknown;

	AudioComponentDescription desc;
	OSStatus status = AudioComponentGetDescription(component, &desc);
	if (status != noErr)
		return status;

	Float64 timeout = 0;
	Boolean force = false;
	if (validationParams)
	{
		CFTypeRef value = CFDictionaryGetValue(validationParams, CFSTR(kAudioComponentValidationParameter_TimeOut));
		if (value && CFGetTypeID(value) == CFNumberGetTypeID())
			CFNumberGetValue((CFNumberRef) value, kCFNumberFloat64Type, &timeout);
		value = CFDictionaryGetValue(validationParams, CFSTR(kAudioComponentValidationParameter_ForceValidation));
		force = value && CFGetTypeID(value) == CFBooleanGetTypeID() && CFBooleanGetValue((CFBooleanRef) value);
	}

	AudioComponentManager::Registration reg;
	if (AudioComponentManager::isOurInstance(component))
		AudioComponentManager::instance()->copyRegistration(component, &reg);

	// Code that this process registered itself does not exist anywhere else
	*result = reg.bundlePath.empty() ? ValidateAudioUnit(component, nullptr) : ValidateInChildProcess(desc, reg.bundlePath, timeout, force);
	return noErr;
}
