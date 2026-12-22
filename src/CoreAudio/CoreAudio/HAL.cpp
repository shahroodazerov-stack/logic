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
#include <CoreAudio/HostTime.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <unistd.h>
#include <os/workgroup_private.h>

static const std::vector<double> kRates = { 44100, 48000, 88200, 96000, 176400, 192000 };
static const UInt32 kMinFrames = 16, kMaxFrames = 8192;
static const Float32 kMinDecibels = -96;

std::mutex& halLock()
{
	static auto* m = new std::mutex;
	return *m;
}
#define HAL_GUARD std::lock_guard<std::mutex> halGuard(halLock())

static Address global(AudioObjectPropertySelector s)
{
	return { s, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMaster };
}

template <typename T>
static bool read(UInt32 size, const void* data, T* out)
{
	if (size != sizeof(T) || !data)
		return false;
	std::memcpy(out, data, sizeof(T));
	return true;
}

// MARK: Objects

OSStatus Object::get(const Address& a, UInt32, const void*, Value& out)
{
	switch (a.mSelector)
	{
		case kAudioObjectPropertyClass:
			return out.set(m_class);
		case kAudioObjectPropertyBaseClass:
			return out.set(m_base);
		case kAudioObjectPropertyOwner:
			return m_id == kAudioObjectSystemObject ? OSStatus(kAudioHardwareUnknownPropertyError) : out.set(owner());
		case kAudioObjectPropertyName:
			return out.setString(name());
		case kAudioObjectPropertyOwnedObjects:
			return out.set(owned(a.mScope));
	}
	return kAudioHardwareUnknownPropertyError;
}

void Object::show()
{
	HAL_GUARD;
	printf("AudioObjectID: %u\n\tName: %s\n", m_id, name().c_str());
}

// MARK: Registry

struct Registry : public Object
{
	Registry() : Object(kAudioObjectSystemObject, kAudioSystemObjectClassID, kAudioObjectClassID) {}

	std::string name() const override { return "Audio System Object"; }
	std::vector<AudioObjectID> owned(AudioObjectPropertyScope) const override { return devices(); }

	// Devices keep their object, and so their ID, when they go away and return.
	std::map<AudioObjectID, std::unique_ptr<Object>> objects;
	std::vector<Device*> known;
	Device* defaults[2] = {};	// output, input
	Device* duplex = nullptr;
	AudioObjectID nextID = kAudioObjectSystemObject + 1;

	std::vector<AudioObjectID> devices() const
	{
		std::vector<AudioObjectID> ids;
		for (Device* d : known)
			if (d->alive())
				ids.push_back(d->id());
		return ids;
	}
	Device* forUID(const std::string& uid) const
	{
		for (Device* d : known)
			if (d->uid() == uid)
				return d;
		return nullptr;
	}
	Device* add(const std::string& uid, bool aggregate, bool output, bool input);

	OSStatus get(const Address& a, UInt32 qualifierSize, const void* qualifier, Value& out) override;
	bool settable(const Address& a) override
	{
		return a.mSelector == kAudioHardwarePropertyDefaultInputDevice || a.mSelector == kAudioHardwarePropertyDefaultOutputDevice
			|| a.mSelector == kAudioHardwarePropertyDefaultSystemOutputDevice || a.mSelector == kAudioHardwarePropertyRunLoop;
	}
	OSStatus set(const Address& a, UInt32 size, const void* data) override;
};

static Registry& registry()
{
	static auto* r = new Registry;
	return *r;
}

Object* findObject(AudioObjectID id)
{
	Server::shared().waitForDevices();
	if (id == kAudioObjectSystemObject)
		return &registry();
	HAL_GUARD;
	auto it = registry().objects.find(id);
	return it == registry().objects.end() ? nullptr : it->second.get();
}

Device* findDevice(AudioObjectID id)
{
	Object* o = findObject(id);
	return o && (o->objectClass() == kAudioDeviceClassID || o->objectClass() == kAudioAggregateDeviceClassID)
		? static_cast<Device*>(o) : nullptr;
}

Device* Registry::add(const std::string& uid, bool aggregate, bool output, bool input)
{
	const AudioObjectID id = nextID++;
	const AudioObjectID out = output ? nextID++ : AudioObjectID(kAudioObjectUnknown), in = input ? nextID++ : AudioObjectID(kAudioObjectUnknown);
	auto* d = new Device(id, uid, aggregate, out, in);
	objects[id].reset(d);
	if (output)
		objects[out].reset(new Stream(out, d, false));
	if (input)
		objects[in].reset(new Stream(in, d, true));
	known.push_back(d);
	return d;
}

static std::string stringFrom(CFTypeRef value)
{
	if (!value || CFGetTypeID(value) != CFStringGetTypeID())
		return {};
	auto str = static_cast<CFStringRef>(value);
	std::vector<char> buf(CFStringGetMaximumSizeForEncoding(CFStringGetLength(str), kCFStringEncodingUTF8) + 1);
	return CFStringGetCString(str, buf.data(), buf.size(), kCFStringEncodingUTF8) ? std::string(buf.data()) : std::string();
}

OSStatus Registry::get(const Address& a, UInt32 qualifierSize, const void* qualifier, Value& out)
{
	const auto idOf = [](Device* d) { return d && d->alive() ? d->id() : AudioObjectID(kAudioObjectUnknown); };
	switch (a.mSelector)
	{
		case kAudioHardwarePropertyDevices:
			return out.set(devices());
		case kAudioHardwarePropertyDefaultInputDevice:
			return out.set(idOf(defaults[1]));
		case kAudioHardwarePropertyDefaultOutputDevice:
		case kAudioHardwarePropertyDefaultSystemOutputDevice:
			return out.set(idOf(defaults[0]));
		case kAudioHardwarePropertyTranslateUIDToDevice:
		{
			CFTypeRef uid;
			if (!read(qualifierSize, qualifier, &uid))
				return kAudioHardwareBadPropertySizeError;
			return out.set(idOf(forUID(stringFrom(uid))));
		}
		case kAudioHardwarePropertyDeviceForUID:
		{
			AudioValueTranslation t = {};
			if (out.inOut)
			{
				if (!read(out.inOutSize, out.inOut, &t) || t.mInputDataSize != sizeof(CFStringRef) || t.mOutputDataSize != sizeof(AudioObjectID)
					|| !t.mInputData || !t.mOutputData)
					return kAudioHardwareBadPropertySizeError;
				*static_cast<AudioObjectID*>(t.mOutputData) = idOf(forUID(stringFrom(*static_cast<CFTypeRef*>(t.mInputData))));
			}
			return out.set(t);
		}
		case kAudioHardwarePropertyPlugInList:
		case kAudioHardwarePropertyTransportManagerList:
		case kAudioHardwarePropertyBoxList:
		case kAudioHardwarePropertyClockDeviceList:
			return out.set(std::vector<AudioObjectID>());
		case kAudioHardwarePropertyRunLoop:	// notifications have a queue of their own
			return out.set(CFRunLoopRef(nullptr));
		case kAudioHardwarePropertyMixStereoToMono:
		case kAudioHardwarePropertyIsInitingOrExiting:
			return out.set(UInt32(0));
		case kAudioHardwarePropertyProcessIsMaster:
		case kAudioHardwarePropertyProcessIsAudible:
		case kAudioHardwarePropertySleepingIsAllowed:
		case kAudioHardwarePropertyUserSessionIsActiveOrHeadless:
			return out.set(UInt32(1));
	}
	return Object::get(a, qualifierSize, qualifier, out);
}

OSStatus Registry::set(const Address& a, UInt32 size, const void* data)
{
	const bool input = a.mSelector == kAudioHardwarePropertyDefaultInputDevice;
	switch (a.mSelector)
	{
		case kAudioHardwarePropertyRunLoop:
			return size == sizeof(CFRunLoopRef) ? OSStatus(noErr) : OSStatus(kAudioHardwareBadPropertySizeError);
		case kAudioHardwarePropertyDefaultInputDevice:
		case kAudioHardwarePropertyDefaultOutputDevice:
		case kAudioHardwarePropertyDefaultSystemOutputDevice:
		{
			AudioObjectID id;
			if (!read(size, data, &id))
				return kAudioHardwareBadPropertySizeError;
			Device* d = findDevice(id);
			if (!d)
				return kAudioHardwareBadDeviceError;
			std::string name;
			{
				HAL_GUARD;
				if (!d->alive())
					return kAudioHardwareBadDeviceError;
				if (d->aggregate() || !d->has(input))
					return kAudioHardwareIllegalOperationError;
				name = d->endpoint(input).name;
			}
			if (OSStatus err = Server::shared().setDefault(input, name))
				return err;
			// The server confirms with a change event too; this makes the new
			// value visible as soon as the setter returns.
			{
				HAL_GUARD;
				if (defaults[input] == d)
					return noErr;
				defaults[input] = d;
			}
			if (input)
				notify(m_id, { global(kAudioHardwarePropertyDefaultInputDevice) });
			else
				notify(m_id, { global(kAudioHardwarePropertyDefaultOutputDevice), global(kAudioHardwarePropertyDefaultSystemOutputDevice) });
			return noErr;
		}
	}
	return kAudioHardwareUnknownPropertyError;
}

void updateDevices(const std::vector<Endpoint>& sinks, const std::vector<Endpoint>& sources,
	const std::string& defaultSink, const std::string& defaultSource)
{
	std::vector<std::pair<AudioObjectID, std::vector<Address>>> changes;
	{
		HAL_GUARD;
		Registry& r = registry();
		const auto before = r.devices();
		Device* const oldDefaults[2] = { r.defaults[0], r.defaults[1] };
		std::map<Device*, bool> wasAlive;
		for (Device* d : r.known)
			wasAlive[d] = d->alive();
		r.defaults[0] = r.defaults[1] = nullptr;

		for (int input = 0; input < 2; input++)
		{
			const auto& endpoints = input ? sources : sinks;
			const std::string prefix = input ? "PulseAudio:Source:" : "PulseAudio:Sink:";
			for (Device* d : r.known)
			{
				if (d->aggregate() || !(input ? d->m_input : d->m_output))
					continue;
				Endpoint& e = *(input ? d->m_input : d->m_output);
				if (std::none_of(endpoints.begin(), endpoints.end(), [&](const Endpoint& n) { return n.name == e.name; }))
					e.present = false;
			}
			for (const Endpoint& n : endpoints)
			{
				Device* d = r.forUID(prefix + n.name);
				if (!d)
				{
					d = r.add(prefix + n.name, false, !input, input);
					(input ? d->m_input : d->m_output) = std::make_shared<Endpoint>();
				}
				Endpoint& e = *(input ? d->m_input : d->m_output);
				const AudioObjectPropertyScope scope = input ? kAudioObjectPropertyScopeInput : kAudioObjectPropertyScopeOutput;
				std::vector<Address> changed;
				if (e.present && !pa_cvolume_equal(&e.volume, &n.volume))
					for (UInt32 c = 0; c <= n.channels; c++)
						for (auto s : { kAudioDevicePropertyVolumeScalar, kAudioDevicePropertyVolumeDecibels })
							changed.push_back({ AudioObjectPropertySelector(s), scope, c });
				if (e.present && e.muted != n.muted)
					changed.push_back({ kAudioDevicePropertyMute, scope, kAudioObjectPropertyElementMaster });
				if (e.present && e.channels != n.channels)
					for (AudioObjectPropertySelector s : { AudioObjectPropertySelector(kAudioDevicePropertyStreamConfiguration), AudioObjectPropertySelector(kAudioDevicePropertyStreamFormat) })
						changed.push_back({ AudioObjectPropertySelector(s), scope, kAudioObjectPropertyElementMaster });
				e = n;
				d->m_name = n.description;
				if (!d->m_rate)
					d->m_rate = std::find(kRates.begin(), kRates.end(), n.rate) != kRates.end() ? n.rate : 48000;
				if (n.name == (input ? defaultSource : defaultSink))
					r.defaults[input] = d;
				if (!changed.empty())
					changes.push_back({ d->id(), changed });
			}
		}

		// One device with both of the server's defaults, for clients that need
		// input and output in the same I/O cycle.
		if (r.defaults[0] && r.defaults[1])
		{
			if (!r.duplex)
			{
				r.duplex = r.add("PulseAudio:Duplex", true, true, true);
				r.duplex->m_name = "PulseAudio Input and Output";
			}
			if (!r.duplex->active())
			{
				r.duplex->m_output = r.defaults[0]->m_output;
				r.duplex->m_input = r.defaults[1]->m_input;
				r.duplex->m_subdevices = { r.defaults[0], r.defaults[1] };
				r.duplex->m_master = r.defaults[0]->uid();
				if (!r.duplex->m_rate)
					r.duplex->m_rate = r.defaults[0]->m_rate;
			}
		}

		for (Device* d : r.known)
			if (wasAlive.count(d) && wasAlive[d] != d->alive())
				changes.push_back({ d->id(), { global(kAudioDevicePropertyDeviceIsAlive) } });
		std::vector<Address> system;
		if (r.devices() != before)
			system.push_back(global(kAudioHardwarePropertyDevices));
		if (r.defaults[0] != oldDefaults[0])
		{
			system.push_back(global(kAudioHardwarePropertyDefaultOutputDevice));
			system.push_back(global(kAudioHardwarePropertyDefaultSystemOutputDevice));
		}
		if (r.defaults[1] != oldDefaults[1])
			system.push_back(global(kAudioHardwarePropertyDefaultInputDevice));
		if (!system.empty())
			changes.push_back({ kAudioObjectSystemObject, system });
	}
	for (const auto& c : changes)
		notify(c.first, c.second);
}

OSStatus createAggregate(CFDictionaryRef description, AudioObjectID* outID)
{
	if (!description || !outID || CFGetTypeID(description) != CFDictionaryGetTypeID())
		return kAudioHardwareIllegalOperationError;
	Server::shared().waitForDevices();
	const std::string uid = stringFrom(CFDictionaryGetValue(description, CFSTR(kAudioAggregateDeviceUIDKey)));
	const std::string title = stringFrom(CFDictionaryGetValue(description, CFSTR(kAudioAggregateDeviceNameKey)));
	const std::string master = stringFrom(CFDictionaryGetValue(description, CFSTR(kAudioAggregateDeviceMasterSubDeviceKey)));
	CFTypeRef list = CFDictionaryGetValue(description, CFSTR(kAudioAggregateDeviceSubDeviceListKey));
	if (uid.empty() || !list || CFGetTypeID(list) != CFArrayGetTypeID())
		return kAudioHardwareIllegalOperationError;
	{
		HAL_GUARD;
		Registry& r = registry();
		Device* existing = r.forUID(uid);
		if (existing && (!existing->aggregate() || existing->alive()))
			return kAudioHardwareIllegalOperationError;

		Device *output = nullptr, *input = nullptr;
		std::vector<Device*> subdevices;
		for (CFIndex i = 0; i < CFArrayGetCount(static_cast<CFArrayRef>(list)); i++)
		{
			CFTypeRef entry = CFArrayGetValueAtIndex(static_cast<CFArrayRef>(list), i);
			if (CFGetTypeID(entry) != CFDictionaryGetTypeID())
				return kAudioHardwareIllegalOperationError;
			Device* d = r.forUID(stringFrom(CFDictionaryGetValue(static_cast<CFDictionaryRef>(entry), CFSTR(kAudioSubDeviceUIDKey))));
			if (!d || !d->alive())
				return kAudioHardwareBadDeviceError;
			// ponytail: one output and one input; stacking several needs
			// per-device clocks and resampling in IOEngine.
			if ((d->has(false) && output) || (d->has(true) && input))
				return kAudioHardwareUnsupportedOperationError;
			if (d->has(false))
				output = d;
			if (d->has(true))
				input = d;
			subdevices.push_back(d);
		}
		if (subdevices.empty())
			return kAudioHardwareIllegalOperationError;

		Device* d = r.add(uid, true, output, input);
		d->m_name = title.empty() ? uid : title;
		if (output)
			d->m_output = output->m_output;
		if (input)
			d->m_input = input->m_input;
		d->m_subdevices = subdevices;
		d->m_master = master.empty() ? subdevices[0]->uid() : master;
		d->m_rate = subdevices[0]->m_rate;
		d->m_composition = static_cast<CFDictionaryRef>(CFRetain(description));
		*outID = d->id();
	}
	notify(kAudioObjectSystemObject, { global(kAudioHardwarePropertyDevices) });
	return noErr;
}

OSStatus destroyAggregate(AudioObjectID id)
{
	Device* d = findDevice(id);
	if (!d)
		return kAudioHardwareBadDeviceError;
	{
		HAL_GUARD;
		Registry& r = registry();
		if (!d->aggregate() || d == r.duplex)
			return kAudioHardwareIllegalOperationError;
		if (d->active())
			return kAudioHardwareIllegalOperationError;
		r.known.erase(std::remove(r.known.begin(), r.known.end(), d), r.known.end());
		// Its ID stops resolving. The object itself is left behind because
		// another thread may be inside a call on it.
		for (AudioObjectID s : { d->id(), d->id() + 1, d->id() + 2 })
		{
			auto it = r.objects.find(s);
			Address owner = global(kAudioObjectPropertyOwner);
			Value v;
			if (it == r.objects.end())
				continue;
			if (s != d->id() && (it->second->get(owner, 0, nullptr, v) != noErr
					|| *reinterpret_cast<AudioObjectID*>(v.bytes.data()) != d->id()))
				continue;
			it->second.release();
			r.objects.erase(it);
		}
	}
	notify(kAudioObjectSystemObject, { global(kAudioHardwarePropertyDevices) });
	return noErr;
}

// MARK: Streams

AudioObjectID Stream::owner() const { return m_device->id(); }
std::string Stream::name() const { return m_input ? "Input" : "Output"; }

static std::vector<AudioStreamRangedDescription> availableFormats(const Device& d, bool input)
{
	std::vector<AudioStreamRangedDescription> all;
	for (double rate : kRates)
	{
		AudioStreamRangedDescription r = { d.format(input), { rate, rate } };
		r.mFormat.mSampleRate = rate;
		all.push_back(r);
	}
	return all;
}

OSStatus Stream::get(const Address& a, UInt32 qualifierSize, const void* qualifier, Value& out)
{
	const Endpoint& e = m_device->endpoint(m_input);
	switch (a.mSelector)
	{
		case kAudioStreamPropertyIsActive:
			return out.set(UInt32(1));
		case kAudioStreamPropertyDirection:
			return out.set(UInt32(m_input));
		case kAudioStreamPropertyTerminalType:
			return out.set(UInt32(m_input ? (e.form == "microphone" || e.form == "internal" ? kAudioStreamTerminalTypeMicrophone : kAudioStreamTerminalTypeLine)
				: (e.form == "speaker" || e.form == "internal" ? kAudioStreamTerminalTypeSpeaker : kAudioStreamTerminalTypeLine)));
		case kAudioStreamPropertyStartingChannel:
			return out.set(UInt32(1));
		case kAudioStreamPropertyLatency:
			return out.set(UInt32(0));
		case kAudioStreamPropertyVirtualFormat:
		case kAudioStreamPropertyPhysicalFormat:
			return out.set(m_device->format(m_input));
		case kAudioStreamPropertyAvailableVirtualFormats:
		case kAudioStreamPropertyAvailablePhysicalFormats:
			return out.set(availableFormats(*m_device, m_input));
	}
	return Object::get(a, qualifierSize, qualifier, out);
}

bool Stream::settable(const Address& a)
{
	return a.mSelector == kAudioStreamPropertyVirtualFormat || a.mSelector == kAudioStreamPropertyPhysicalFormat;
}

OSStatus Stream::set(const Address& a, UInt32 size, const void* data)
{
	if (!settable(a))
		return kAudioHardwareUnsupportedOperationError;
	const Address device = { kAudioDevicePropertyStreamFormat, AudioObjectPropertyScope(m_input ? kAudioObjectPropertyScopeInput : kAudioObjectPropertyScopeOutput),
		kAudioObjectPropertyElementMaster };
	return m_device->set(device, size, data);
}

// MARK: Devices

Device::Device(AudioObjectID id, const std::string& uid, bool aggregate, AudioObjectID outputStream, AudioObjectID inputStream)
: Object(id, aggregate ? kAudioAggregateDeviceClassID : kAudioDeviceClassID, aggregate ? kAudioDeviceClassID : kAudioObjectClassID),
  m_uid(uid), m_streams{ outputStream, inputStream }
{
}

Device::~Device()
{
	if (m_workgroup)
		os_release(m_workgroup);
}

// With the object lock held
os_workgroup_interval_t Device::workgroup()
{
	if (!m_workgroup)
	{
		os_workgroup_attr_s attr = OS_WORKGROUP_ATTR_INITIALIZER_DEFAULT;
		os_workgroup_attr_set_interval_type(&attr, OS_WORKGROUP_INTERVAL_TYPE_COREAUDIO);
		m_workgroup = os_workgroup_interval_create("com.apple.coreaudio.io", OS_CLOCK_MACH_ABSOLUTE_TIME, &attr);
	}
	return m_workgroup;
}

bool Device::alive() const
{
	return (m_output || m_input) && (!m_output || m_output->present) && (!m_input || m_input->present);
}

bool Device::running() const
{
	return std::any_of(m_procs.begin(), m_procs.end(), [](const auto& p) { return p.second.running; });
}

// Global scope means the input side only on a device without output.
bool Device::inputScope(const Address& a) const
{
	return a.mScope == kAudioObjectPropertyScopeInput || (a.mScope != kAudioObjectPropertyScopeOutput && !m_output);
}

AudioStreamBasicDescription Device::format(bool input) const
{
	AudioStreamBasicDescription f = {};
	f.mSampleRate = m_rate;
	f.mFormatID = kAudioFormatLinearPCM;
	f.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagsNativeEndian | kAudioFormatFlagIsPacked;
	f.mChannelsPerFrame = endpoint(input).channels;
	f.mBitsPerChannel = 8 * sizeof(Float32);
	f.mBytesPerFrame = f.mBytesPerPacket = f.mChannelsPerFrame * sizeof(Float32);
	f.mFramesPerPacket = 1;
	return f;
}

std::vector<AudioObjectID> Device::owned(AudioObjectPropertyScope scope) const
{
	std::vector<AudioObjectID> ids;
	if (m_streams[0] && scope != kAudioObjectPropertyScopeInput)
		ids.push_back(m_streams[0]);
	if (m_streams[1] && scope != kAudioObjectPropertyScopeOutput)
		ids.push_back(m_streams[1]);
	return ids;
}

static AudioChannelLabel labelFor(pa_channel_position_t p, UInt32 index)
{
	switch (p)
	{
		case PA_CHANNEL_POSITION_FRONT_LEFT: return kAudioChannelLabel_Left;
		case PA_CHANNEL_POSITION_FRONT_RIGHT: return kAudioChannelLabel_Right;
		case PA_CHANNEL_POSITION_MONO:
		case PA_CHANNEL_POSITION_FRONT_CENTER: return kAudioChannelLabel_Center;
		case PA_CHANNEL_POSITION_LFE: return kAudioChannelLabel_LFEScreen;
		case PA_CHANNEL_POSITION_REAR_LEFT: return kAudioChannelLabel_LeftSurround;
		case PA_CHANNEL_POSITION_REAR_RIGHT: return kAudioChannelLabel_RightSurround;
		case PA_CHANNEL_POSITION_REAR_CENTER: return kAudioChannelLabel_CenterSurround;
		case PA_CHANNEL_POSITION_FRONT_LEFT_OF_CENTER: return kAudioChannelLabel_LeftCenter;
		case PA_CHANNEL_POSITION_FRONT_RIGHT_OF_CENTER: return kAudioChannelLabel_RightCenter;
		case PA_CHANNEL_POSITION_SIDE_LEFT: return kAudioChannelLabel_LeftSurroundDirect;
		case PA_CHANNEL_POSITION_SIDE_RIGHT: return kAudioChannelLabel_RightSurroundDirect;
		default: return kAudioChannelLabel_Discrete_0 | index;
	}
}

static Float32 decibels(pa_volume_t v)
{
	return std::max<double>(kMinDecibels, pa_sw_volume_to_dB(std::min<pa_volume_t>(v, PA_VOLUME_NORM)));
}

static pa_volume_t volumeFromScalar(Float32 scalar)
{
	return pa_volume_t(std::lround(std::clamp(scalar, 0.0f, 1.0f) * PA_VOLUME_NORM));
}

static pa_volume_t volumeFromDecibels(Float32 dB)
{
	return dB <= kMinDecibels ? pa_volume_t(PA_VOLUME_MUTED) : std::min<pa_volume_t>(pa_sw_volume_from_dB(dB), PA_VOLUME_NORM);
}

OSStatus Device::get(const Address& a, UInt32 qualifierSize, const void* qualifier, Value& out)
{
	const bool input = inputScope(a), present = has(input);
	const std::shared_ptr<Endpoint>& e = input ? m_input : m_output;
	switch (a.mSelector)
	{
		case kAudioDevicePropertyDeviceUID:
			return out.setString(m_uid);
		case kAudioDevicePropertyModelUID:
			return out.setString(aggregate() || !e ? m_uid : e->vendor + ":" + e->description);
		case kAudioObjectPropertyModelName:
			return out.setString(m_name);
		case kAudioDevicePropertyDeviceName:
			return out.setCString(m_name);
		case kAudioObjectPropertyManufacturer:
			return out.setString(e && !e->vendor.empty() ? e->vendor : "PulseAudio");
		case kAudioDevicePropertyDeviceManufacturer:
			return out.setCString(e && !e->vendor.empty() ? e->vendor : "PulseAudio");
		case kAudioDevicePropertyTransportType:
			return out.set(UInt32(aggregate() ? kAudioDeviceTransportTypeAggregate
				: e->bus == "usb" ? kAudioDeviceTransportTypeUSB
				: e->bus == "bluetooth" ? kAudioDeviceTransportTypeBluetooth
				: e->bus == "pci" ? kAudioDeviceTransportTypeBuiltIn : kAudioDeviceTransportTypeVirtual));
		case kAudioDevicePropertyRelatedDevices:
			return out.set(std::vector<AudioObjectID>{ m_id });
		case kAudioDevicePropertyClockDomain:	// unknown
		case kAudioDevicePropertyIsHidden:
		case kAudioDevicePropertyUsesVariableBufferFrameSizes:
			return out.set(UInt32(0));
		case kAudioDevicePropertyDeviceIsAlive:
			return out.set(UInt32(alive()));
		case kAudioDevicePropertyDeviceIsRunning:
		// Other processes' use of a server device is not visible as such.
		case kAudioDevicePropertyDeviceIsRunningSomewhere:
			return out.set(UInt32(m_engine != nullptr && running()));
		case kAudioDevicePropertyDeviceCanBeDefaultDevice:
			return out.set(UInt32(!aggregate() && present));
		case kAudioDevicePropertyDeviceCanBeDefaultSystemDevice:
			return out.set(UInt32(!aggregate() && present && !input));
		case kAudioDevicePropertyHogMode:
			return out.set(pid_t(-1));
		case kAudioDevicePropertyLatency:
			// Device time stamps already are presentation and capture times.
			return out.set(UInt32(0));
		case kAudioDevicePropertySafetyOffset:
			// One more buffer than the client's own waits ahead of the server.
			return out.set(UInt32(present ? m_frames + e->latency * 1e-6 * m_rate : 0));
		case kAudioDevicePropertyStreams:
			return out.set(owned(a.mScope));
		case kAudioObjectPropertyControlList:
			return out.set(std::vector<AudioObjectID>());
		case kAudioDevicePropertySupportsMixing:
			return out.set(UInt32(1));
		case kAudioDevicePropertyNominalSampleRate:
			return out.set(Float64(m_rate));
		case kAudioDevicePropertyActualSampleRate:
			return m_engine ? out.set(Float64(m_rate)) : out.set(Float64(0));
		case kAudioDevicePropertyAvailableNominalSampleRates:
		{
			std::vector<AudioValueRange> ranges;
			for (double r : kRates)
				ranges.push_back({ r, r });
			return out.set(ranges);
		}
		case kAudioDevicePropertyBufferFrameSize:
			return out.set(m_frames);
		case kAudioDevicePropertyBufferFrameSizeRange:
			return out.set(AudioValueRange{ double(kMinFrames), double(kMaxFrames) });
		case kAudioDevicePropertyIOCycleUsage:
			return out.set(Float32(1));
		case kAudioDevicePropertyIOThreadOSWorkgroup:
			if (!workgroup())
				return kAudioHardwareUnspecifiedError;
			out.release = [](CFTypeRef o) { os_release((os_workgroup_t) o); };
			return out.setObject((CFTypeRef) os_retain(m_workgroup));

		case kAudioDevicePropertyStreamConfiguration:
		{
			AudioBufferList list = {};
			if (a.mScope == kAudioObjectPropertyScopeInput ? m_input != nullptr : m_output != nullptr)
			{
				list.mNumberBuffers = 1;
				list.mBuffers[0].mNumberChannels = endpoint(a.mScope == kAudioObjectPropertyScopeInput).channels;
				list.mBuffers[0].mDataByteSize = m_frames * list.mBuffers[0].mNumberChannels * sizeof(Float32);
			}
			return out.set(list);
		}
		case kAudioAggregateDevicePropertyFullSubDeviceList:
		{
			if (!aggregate())
				break;
			CFMutableArrayRef uids = CFArrayCreateMutable(nullptr, 0, &kCFTypeArrayCallBacks);
			for (Device* d : m_subdevices)
			{
				CFStringRef s = CFStringCreateWithCString(nullptr, d->m_uid.c_str(), kCFStringEncodingUTF8);
				CFArrayAppendValue(uids, s);
				CFRelease(s);
			}
			return out.setObject(uids);
		}
		case kAudioAggregateDevicePropertyActiveSubDeviceList:
		{
			if (!aggregate())
				break;
			std::vector<AudioObjectID> ids;
			for (Device* d : m_subdevices)
				if (d->alive())
					ids.push_back(d->id());
			return out.set(ids);
		}
		case kAudioAggregateDevicePropertyMasterSubDevice:
			if (!aggregate())
				break;
			return out.setString(m_master);
		case kAudioAggregateDevicePropertyComposition:
			if (!m_composition)
				break;
			return out.setObject(CFRetain(m_composition));
	}

	if (!present)
		return Object::get(a, qualifierSize, qualifier, out);

	switch (a.mSelector)
	{
		case kAudioDevicePropertyBufferSize:
			return out.set(UInt32(m_frames * e->channels * sizeof(Float32)));
		case kAudioDevicePropertyBufferSizeRange:
			return out.set(AudioValueRange{ double(kMinFrames * e->channels * sizeof(Float32)), double(kMaxFrames * e->channels * sizeof(Float32)) });
		case kAudioDevicePropertyStreamFormat:
			return out.set(format(input));
		case kAudioDevicePropertyStreamFormats:
		{
			std::vector<AudioStreamBasicDescription> formats;
			for (const auto& f : availableFormats(*this, input))
				formats.push_back(f.mFormat);
			return out.set(formats);
		}
		case kAudioDevicePropertyPreferredChannelsForStereo:
			return out.set(std::array<UInt32, 2>{ 1, e->channels > 1 ? 2u : 1u });
		case kAudioDevicePropertyPreferredChannelLayout:
		{
			AudioChannelLayout head = {};
			head.mChannelLayoutTag = kAudioChannelLayoutTag_UseChannelDescriptions;
			head.mNumberChannelDescriptions = e->channels;
			const size_t offset = offsetof(AudioChannelLayout, mChannelDescriptions);
			out.bytes.assign(offset + e->channels * sizeof(AudioChannelDescription), 0);
			std::memcpy(out.bytes.data(), &head, offset);
			for (UInt32 i = 0; i < e->channels; i++)
			{
				AudioChannelDescription c = {};
				c.mChannelLabel = labelFor(e->map.map[i], i);
				std::memcpy(out.bytes.data() + offset + i * sizeof(c), &c, sizeof(c));
			}
			return noErr;
		}
		case kAudioDevicePropertyVolumeScalar:
		case kAudioDevicePropertyVolumeDecibels:
		{
			if (aggregate() || a.mElement > e->channels || !e->volume.channels)
				break;
			const pa_volume_t v = a.mElement ? e->volume.values[a.mElement - 1] : pa_cvolume_max(&e->volume);
			if (a.mSelector == kAudioDevicePropertyVolumeDecibels)
				return out.set(decibels(v));
			return out.set(std::min(1.0f, Float32(v) / PA_VOLUME_NORM));
		}
		case kAudioDevicePropertyVolumeRangeDecibels:
			if (aggregate())
				break;
			return out.set(AudioValueRange{ kMinDecibels, 0 });
		case kAudioDevicePropertyVolumeScalarToDecibels:
		case kAudioDevicePropertyVolumeDecibelsToScalar:
		{
			Float32 v = 0;
			if (out.inOut && !read(out.inOutSize, out.inOut, &v))
				return kAudioHardwareBadPropertySizeError;
			return out.set(a.mSelector == kAudioDevicePropertyVolumeScalarToDecibels ? decibels(volumeFromScalar(v))
				: Float32(volumeFromDecibels(v)) / PA_VOLUME_NORM);
		}
		case kAudioDevicePropertyMute:
			if (aggregate() || a.mElement)
				break;
			return out.set(UInt32(e->muted));
		case kAudioObjectPropertyElementName:
			if (a.mElement > e->channels || !a.mElement)
				break;
			return out.setString(pa_channel_position_to_pretty_string(e->map.map[a.mElement - 1]) ?: "");
	}
	return Object::get(a, qualifierSize, qualifier, out);
}

bool Device::settable(const Address& a)
{
	switch (a.mSelector)
	{
		case kAudioDevicePropertyNominalSampleRate:
		case kAudioDevicePropertyBufferFrameSize:
		case kAudioDevicePropertyBufferSize:
		case kAudioDevicePropertyStreamFormat:
			return true;
		case kAudioDevicePropertyVolumeScalar:
		case kAudioDevicePropertyVolumeDecibels:
		case kAudioDevicePropertyMute:
			return !aggregate();
	}
	return false;
}

OSStatus Device::set(const Address& a, UInt32 size, const void* data)
{
	std::unique_lock<std::mutex> l(halLock());
	const bool input = inputScope(a);
	if (!alive())
		return kAudioHardwareBadDeviceError;
	if (!has(input))
		return kAudioHardwareUnknownPropertyError;
	const Endpoint e = endpoint(input);
	const double rate = m_rate;
	const UInt32 frames = m_frames;
	const AudioStreamBasicDescription current = format(input);
	l.unlock();

	switch (a.mSelector)
	{
		case kAudioDevicePropertyNominalSampleRate:
		{
			Float64 wanted;
			if (!read(size, data, &wanted))
				return kAudioHardwareBadPropertySizeError;
			if (std::find(kRates.begin(), kRates.end(), wanted) == kRates.end())
				return kAudioDeviceUnsupportedFormatError;
			return reconfigure(wanted, frames);
		}
		case kAudioDevicePropertyBufferFrameSize:
		case kAudioDevicePropertyBufferSize:
		{
			UInt32 wanted;
			if (!read(size, data, &wanted))
				return kAudioHardwareBadPropertySizeError;
			if (a.mSelector == kAudioDevicePropertyBufferSize)
				wanted /= current.mBytesPerFrame;
			// Out-of-range requests get the nearest size; reading it back tells.
			return reconfigure(rate, std::clamp(wanted, kMinFrames, kMaxFrames));
		}
		case kAudioDevicePropertyStreamFormat:
		{
			AudioStreamBasicDescription wanted;
			if (!read(size, data, &wanted))
				return kAudioHardwareBadPropertySizeError;
			const UInt32 meaning = kAudioFormatFlagIsFloat | kAudioFormatFlagIsBigEndian | kAudioFormatFlagIsNonInterleaved;
			if (wanted.mFormatID != current.mFormatID || (wanted.mFormatFlags & meaning) != (current.mFormatFlags & meaning)
				|| wanted.mChannelsPerFrame != current.mChannelsPerFrame || wanted.mBitsPerChannel != current.mBitsPerChannel
				|| wanted.mBytesPerFrame != current.mBytesPerFrame || wanted.mBytesPerPacket != current.mBytesPerPacket
				|| wanted.mFramesPerPacket != 1 || std::find(kRates.begin(), kRates.end(), wanted.mSampleRate) == kRates.end())
				return kAudioDeviceUnsupportedFormatError;
			return reconfigure(wanted.mSampleRate, frames);
		}
		case kAudioDevicePropertyVolumeScalar:
		case kAudioDevicePropertyVolumeDecibels:
		{
			Float32 wanted;
			if (!read(size, data, &wanted) || std::isnan(wanted))
				return kAudioHardwareBadPropertySizeError;
			if (aggregate() || a.mElement > e.channels)
				return kAudioHardwareUnknownPropertyError;
			const pa_volume_t v = a.mSelector == kAudioDevicePropertyVolumeScalar ? volumeFromScalar(wanted) : volumeFromDecibels(wanted);
			pa_cvolume volume = e.volume;
			if (a.mElement)
				volume.values[a.mElement - 1] = v;
			else if (pa_cvolume_max(&volume))
				pa_cvolume_scale(&volume, v);	// keeps the balance
			else
				pa_cvolume_set(&volume, e.channels, v);
			if (OSStatus err = Server::shared().setVolume(input, e.name, volume))
				return err;
			l.lock();
			(input ? m_input : m_output)->volume = volume;
			l.unlock();
			std::vector<Address> changed;
			for (UInt32 c = 0; c <= e.channels; c++)
				for (auto s : { kAudioDevicePropertyVolumeScalar, kAudioDevicePropertyVolumeDecibels })
					changed.push_back({ AudioObjectPropertySelector(s), AudioObjectPropertyScope(input ? kAudioObjectPropertyScopeInput : kAudioObjectPropertyScopeOutput), c });
			notify(m_id, changed);
			return noErr;
		}
		case kAudioDevicePropertyMute:
		{
			UInt32 wanted;
			if (!read(size, data, &wanted))
				return kAudioHardwareBadPropertySizeError;
			if (aggregate() || a.mElement)
				return kAudioHardwareUnknownPropertyError;
			if (OSStatus err = Server::shared().setMute(input, e.name, wanted))
				return err;
			l.lock();
			const bool changed = (input ? m_input : m_output)->muted != bool(wanted);
			(input ? m_input : m_output)->muted = wanted;
			l.unlock();
			if (changed)
				notify(m_id, { { kAudioDevicePropertyMute, AudioObjectPropertyScope(input ? kAudioObjectPropertyScopeInput : kAudioObjectPropertyScopeOutput), 0 } });
			return noErr;
		}
	}
	return settable(a) ? kAudioHardwareUnknownPropertyError : kAudioHardwareUnsupportedOperationError;
}

void Device::show()
{
	Object::show();
	HAL_GUARD;
	printf("\tUID: %s\n\tRate: %g Hz\n\tOutput channels: %u\n\tInput channels: %u\n", m_uid.c_str(), m_rate,
		m_output ? m_output->channels : 0, m_input ? m_input->channels : 0);
}

// MARK: I/O

OSStatus Device::createProc(AudioDeviceIOProc proc, void* clientData, AudioDeviceIOBlock block, AudioDeviceIOProcID* outID)
{
	if (!proc && !block)
		return kAudioHardwareIllegalOperationError;
	HAL_GUARD;
	// The deprecated interface names a procedure by its own address.
	const auto id = outID ? reinterpret_cast<AudioDeviceIOProcID>(m_nextProc++) : proc;
	if (m_procs.count(id))
		return kAudioHardwareIllegalOperationError;
	m_procs[id] = { { id, proc, clientData, block ? Block_copy(block) : AudioDeviceIOBlock(), -INFINITY }, false };
	if (outID)
		*outID = id;
	return noErr;
}

OSStatus Device::destroyProc(AudioDeviceIOProcID id)
{
	bool wasRunning;
	{
		HAL_GUARD;
		auto it = m_procs.find(id);
		if (!id || it == m_procs.end())
			return kAudioHardwareIllegalOperationError;
		wasRunning = it->second.running;
	}
	if (wasRunning)
		stop(id);
	HAL_GUARD;
	auto it = m_procs.find(id);
	if (it == m_procs.end())
		return kAudioHardwareIllegalOperationError;
	if (it->second.entry.block)
	{
		// A block may destroy itself while it runs, so release it later.
		AudioDeviceIOBlock block = it->second.entry.block;
		dispatch_async_f(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), (void*) block, [](void* b) { _Block_release(b); });
	}
	m_procs.erase(it);
	return noErr;
}

// Gives the engine the procedures that are running now.
void Device::publish(const std::shared_ptr<IOEngine>& engine)
{
	auto l = engine->lock();
	std::vector<IOProcEntry> entries;
	{
		HAL_GUARD;
		for (const auto& p : m_procs)
			if (p.second.running)
				entries.push_back(p.second.entry);
	}
	engine->setProcs(entries);
}

void Device::retire(const std::shared_ptr<IOEngine>& engine)
{
	engine->setProcs({});
	engine->quit();
	engine->join();
}

OSStatus Device::ensureEngine(std::shared_ptr<IOEngine>* out)
{
	std::shared_ptr<IOEngine> engine;
	bool created = false;
	{
		HAL_GUARD;
		if (!alive())
			return kAudioHardwareBadDeviceError;
		if (!m_engine)
		{
			IOConfig c;
			c.device = m_id;
			c.sampleRate = m_rate;
			c.frames = m_frames;
			c.workgroup = workgroup();
			if (m_output)
			{
				c.sink = m_output->name;
				c.outputChannels = m_output->channels;
				c.outputMap = m_output->map;
			}
			if (m_input)
			{
				c.source = m_input->name;
				c.inputChannels = m_input->channels;
				c.inputMap = m_input->map;
			}
			m_engine = std::make_shared<IOEngine>(c, [this](IOEngine* e, IOEngine::Event event) { engineEvent(e, event); });
			created = true;
		}
		engine = m_engine;
	}
	publish(engine);
	const OSStatus err = created ? engine->open() : engine->waitReady();
	if (err)
	{
		HAL_GUARD;
		if (m_engine == engine)
			m_engine.reset();
		return err;
	}
	if (created)
		notify(m_id, { global(kAudioDevicePropertyDeviceIsRunning), global(kAudioDevicePropertyDeviceIsRunningSomewhere) });
	*out = engine;
	return noErr;
}

OSStatus Device::start(AudioDeviceIOProcID id, AudioTimeStamp* when, UInt32 flags)
{
	{
		HAL_GUARD;
		if (!id)	// run the hardware without a procedure
			m_procs.insert({ nullptr, { { nullptr, nullptr, nullptr, nullptr, -INFINITY }, false } });
		auto it = m_procs.find(id);
		if (it == m_procs.end())
			return kAudioHardwareIllegalOperationError;
		if (it->second.running)
			return noErr;
		it->second.running = true;
		it->second.entry.startSample = when ? INFINITY : -INFINITY;
	}
	std::shared_ptr<IOEngine> engine;
	OSStatus err = ensureEngine(&engine);
	if (!err && when)
	{
		err = nearestStart(when, flags);
		HAL_GUARD;
		auto it = m_procs.find(id);
		if (!err && it != m_procs.end())
			it->second.entry.startSample = when->mSampleTime;
	}
	if (err)
	{
		stop(id);
		HAL_GUARD;
		auto it = m_procs.find(id);
		if (it != m_procs.end())
			it->second.running = false;
		return err;
	}
	publish(engine);
	return noErr;
}

OSStatus Device::stop(AudioDeviceIOProcID id)
{
	std::shared_ptr<IOEngine> engine;
	bool last;
	{
		HAL_GUARD;
		auto it = m_procs.find(id);
		if (it == m_procs.end())
			return kAudioHardwareIllegalOperationError;
		if (!it->second.running)
			return kAudioHardwareNotRunningError;
		it->second.running = false;
		engine = m_engine;
		last = !running();
		if (last)
			m_engine.reset();
	}
	if (!engine)
		return noErr;
	if (last)
	{
		retire(engine);
		notify(m_id, { global(kAudioDevicePropertyDeviceIsRunning), global(kAudioDevicePropertyDeviceIsRunningSomewhere) });
	}
	else
		publish(engine);
	return noErr;
}

// Changing the rate or buffer size restarts the streams and the timeline.
OSStatus Device::reconfigure(double rate, UInt32 frames)
{
	std::shared_ptr<IOEngine> old;
	std::vector<Address> changed;
	{
		HAL_GUARD;
		if (rate != m_rate)
		{
			changed.push_back(global(kAudioDevicePropertyNominalSampleRate));
			for (auto scope : { kAudioObjectPropertyScopeOutput, kAudioObjectPropertyScopeInput })
				if (has(scope == kAudioObjectPropertyScopeInput))
					changed.push_back({ kAudioDevicePropertyStreamFormat, AudioObjectPropertyScope(scope), kAudioObjectPropertyElementMaster });
		}
		if (frames != m_frames)
			changed.push_back(global(kAudioDevicePropertyBufferFrameSize));
		if (changed.empty())
			return noErr;
		m_rate = rate;
		m_frames = frames;
		old = std::move(m_engine);
		m_engine.reset();
		for (auto& p : m_procs)
			p.second.entry.startSample = -INFINITY;
	}
	OSStatus err = noErr;
	if (old)
	{
		retire(old);
		bool restart;
		{
			HAL_GUARD;
			restart = running();
		}
		std::shared_ptr<IOEngine> engine;
		if (restart)
			err = ensureEngine(&engine);
	}
	notify(m_id, changed);
	if (changed[0].mSelector == kAudioDevicePropertyNominalSampleRate)
		for (AudioObjectID s : m_streams)
			if (s)
				notify(s, { global(kAudioStreamPropertyVirtualFormat), global(kAudioStreamPropertyPhysicalFormat) });
	return err;
}

void Device::engineEvent(IOEngine* engine, IOEngine::Event event)
{
	if (event == IOEngine::Overload)
	{
		notify(m_id, { global(kAudioDeviceProcessorOverload) });
		return;
	}
	{
		HAL_GUARD;
		if (m_engine.get() != engine)
			return;
		m_engine.reset();
		for (auto& p : m_procs)
			p.second.running = false;
	}
	notify(m_id, { global(kAudioDevicePropertyIOStoppedAbnormally), global(kAudioDevicePropertyDeviceIsRunning),
		global(kAudioDevicePropertyDeviceIsRunningSomewhere) });
}

static std::shared_ptr<IOEngine> current(const std::shared_ptr<IOEngine>& engine)
{
	HAL_GUARD;
	return engine;
}

OSStatus Device::currentTime(AudioTimeStamp* out)
{
	auto engine = current(m_engine);
	return engine && engine->now(out) ? OSStatus(noErr) : OSStatus(kAudioHardwareNotRunningError);
}

OSStatus Device::translate(const AudioTimeStamp* in, AudioTimeStamp* out)
{
	if (!(in->mFlags & kAudioTimeStampSampleHostTimeValid))
		return kAudioHardwareIllegalOperationError;
	auto engine = current(m_engine);
	return engine && engine->translate(in, out) ? OSStatus(noErr) : OSStatus(kAudioHardwareNotRunningError);
}

// The requested time, or the first one that can still be met.
OSStatus Device::nearestStart(AudioTimeStamp* when, UInt32)
{
	if (!(when->mFlags & kAudioTimeStampSampleHostTimeValid))
		return kAudioHardwareIllegalOperationError;
	AudioTimeStamp now, wanted = {};
	if (OSStatus err = currentTime(&now))
		return err;
	wanted.mFlags = kAudioTimeStampSampleHostTimeValid;
	if (OSStatus err = translate(when, &wanted))
		return err;
	const double earliest = now.mSampleTime + 3 * m_frames;
	if (wanted.mSampleTime < earliest)
	{
		AudioTimeStamp sample = {};
		sample.mSampleTime = std::ceil(earliest);
		sample.mFlags = kAudioTimeStampSampleTimeValid;
		wanted.mFlags = kAudioTimeStampSampleHostTimeValid;
		if (OSStatus err = translate(&sample, &wanted))
			return err;
	}
	*when = wanted;
	return noErr;
}
