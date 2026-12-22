/*
 This file is part of Darling.

 Copyright (C) 2026 Darling Developers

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

#include "Connection.h"
#include <CoreMIDI/MIDIDriver.h>
#include <vector>

// Setups and device lists exist only in this process.
static struct Local
{
	std::mutex lock;
	uint32_t next = 0x40000000;
	std::map<MIDISetupRef, CFArrayRef> setups;
	MIDISetupRef current = 0;
	std::map<MIDIDeviceListRef, std::vector<MIDIDeviceRef>> lists;
}& local = *new Local;

// ---------------------------------------------------------------- devices

OSStatus MIDIExternalDeviceCreate(CFStringRef name, CFStringRef manufacturer, CFStringRef model, MIDIDeviceRef* outDevice)
{
	if (!outDevice || !name)
		return paramErr;
	CFMutableDictionaryRef d = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	CFDictionarySetValue(d, kMIDIPropertyName, name);
	if (manufacturer)
		CFDictionarySetValue(d, kMIDIPropertyManufacturer, manufacturer);
	if (model)
		CFDictionarySetValue(d, kMIDIPropertyModel, model);
	Reply r;
	const OSStatus e = midiCallPlist(r, kOpDeviceCreate, 0, 0, 0, 0, d);
	CFRelease(d);
	if (!e)
		*outDevice = r.m.id;
	return e;
}

OSStatus MIDIDeviceCreate(MIDIDriverRef owner, CFStringRef name, CFStringRef manufacturer, CFStringRef model, MIDIDeviceRef* outDevice)
{
	// Driver plug-ins would run inside the server, which has its own drivers.
	return owner ? OSStatus(kMIDINotPermitted) : MIDIExternalDeviceCreate(name, manufacturer, model, outDevice);
}

OSStatus MIDIDeviceDispose(MIDIDeviceRef device) { return midiCall(kOpDeviceDispose, device); }

OSStatus MIDIDeviceNewEntity(MIDIDeviceRef device, CFStringRef name, MIDIProtocolID protocol, Boolean embedded, ItemCount numSourceEndpoints, ItemCount numDestinationEndpoints, MIDIEntityRef* newEntity)
{
	if (!name || numSourceEndpoints > 1024 || numDestinationEndpoints > 1024 || (protocol != kMIDIProtocol_1_0 && protocol != kMIDIProtocol_2_0))
		return paramErr;
	const SInt32 e32 = embedded ? 1 : 0;
	CFNumberRef embeddedNumber = CFNumberCreate(nullptr, kCFNumberSInt32Type, &e32);
	const void* keys[2] = { kMIDIPropertyName, kMIDIPropertyIsEmbeddedEntity };
	const void* values[2] = { name, embeddedNumber };
	CFDictionaryRef d = CFDictionaryCreate(nullptr, keys, values, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	Reply r;
	const OSStatus e = midiCallPlist(r, kOpEntityCreate, device, int32_t(numSourceEndpoints), int32_t(numDestinationEndpoints), protocol, d);
	CFRelease(d);
	CFRelease(embeddedNumber);
	if (!e && newEntity)
		*newEntity = r.m.id;
	return e;
}

OSStatus MIDIDeviceAddEntity(MIDIDeviceRef device, CFStringRef name, Boolean embedded, ItemCount numSourceEndpoints, ItemCount numDestinationEndpoints, MIDIEntityRef* newEntity)
{
	return MIDIDeviceNewEntity(device, name, kMIDIProtocol_1_0, embedded, numSourceEndpoints, numDestinationEndpoints, newEntity);
}

OSStatus MIDIDeviceRemoveEntity(MIDIDeviceRef device, MIDIEntityRef entity) { return midiCall(kOpEntityRemove, device, entity); }

OSStatus MIDIEntityAddOrRemoveEndpoints(MIDIEntityRef entity, ItemCount numSourceEndpoints, ItemCount numDestinationEndpoints)
{
	if (numSourceEndpoints > 1024 || numDestinationEndpoints > 1024)
		return paramErr;
	return midiCall(kOpEntityResize, entity, int32_t(numSourceEndpoints), int32_t(numDestinationEndpoints));
}

OSStatus MIDISetupAddDevice(MIDIDeviceRef) { return kMIDINotPermitted; }	// for drivers only
OSStatus MIDISetupRemoveDevice(MIDIDeviceRef device) { return midiCall(kOpDeviceRemove, device, kMIDIObjectType_Device); }
OSStatus MIDISetupAddExternalDevice(MIDIDeviceRef device) { return midiCall(kOpDeviceInstall, device); }
OSStatus MIDISetupRemoveExternalDevice(MIDIDeviceRef device) { return midiCall(kOpDeviceRemove, device, kMIDIObjectType_ExternalDevice); }

// ---------------------------------------------------------------- setups

static MIDISetupRef addSetup(CFArrayRef a)
{
	std::lock_guard<std::mutex> l(local.lock);
	local.setups[local.next] = a;
	return local.next++;
}

static OSStatus takeSetup(MIDISetupRef setup, CFArrayRef* out)
{
	std::lock_guard<std::mutex> l(local.lock);
	auto it = local.setups.find(setup);
	if (it == local.setups.end())
		return kMIDIObjectNotFound;
	if (setup == local.current)
		return kMIDINotPermitted;	// belongs to the system
	*out = it->second;
	local.setups.erase(it);
	return noErr;
}

OSStatus MIDISetupCreate(MIDISetupRef* outSetup)
{
	if (!outSetup)
		return paramErr;
	Reply r;
	if (const OSStatus e = midiCall(r, kOpSetupGet))
		return e;
	CFPropertyListRef p = r.copyPropertyList();
	if (!p)
		return kMIDIUnknownError;
	*outSetup = addSetup(static_cast<CFArrayRef>(p));
	return noErr;
}

OSStatus MIDISetupGetCurrent(MIDISetupRef* outSetup)
{
	MIDISetupRef fresh;
	if (!outSetup)
		return paramErr;
	if (const OSStatus e = MIDISetupCreate(&fresh))
		return e;
	std::lock_guard<std::mutex> l(local.lock);
	// One reference stands for the current setup, whatever it is at the time.
	if (local.current)
	{
		CFRelease(local.setups[local.current]);
		local.setups[local.current] = local.setups[fresh];
		local.setups.erase(fresh);
	}
	else
		local.current = fresh;
	*outSetup = local.current;
	return noErr;
}

OSStatus MIDISetupDispose(MIDISetupRef setup)
{
	CFArrayRef a;
	const OSStatus e = takeSetup(setup, &a);
	if (!e)
		CFRelease(a);
	return e;
}

OSStatus MIDISetupInstall(MIDISetupRef setup)
{
	CFArrayRef a;
	if (const OSStatus e = takeSetup(setup, &a))
		return e;
	Reply r;
	const OSStatus e = midiCallPlist(r, kOpSetupInstall, 0, 0, 0, 0, a);
	CFRelease(a);
	return e;
}

OSStatus MIDISetupToData(MIDISetupRef setup, CFDataRef* outData)
{
	if (!outData)
		return paramErr;
	*outData = nullptr;
	std::lock_guard<std::mutex> l(local.lock);
	auto it = local.setups.find(setup);
	if (it == local.setups.end())
		return kMIDIObjectNotFound;
	*outData = CFPropertyListCreateData(nullptr, it->second, kCFPropertyListXMLFormat_v1_0, 0, nullptr);
	return *outData ? OSStatus(noErr) : OSStatus(kMIDISetupFormatErr);
}

OSStatus MIDISetupFromData(CFDataRef data, MIDISetupRef* outSetup)
{
	if (!data || !outSetup)
		return paramErr;
	CFPropertyListRef p = CFPropertyListCreateWithData(nullptr, data, kCFPropertyListImmutable, nullptr, nullptr);
	if (!p || CFGetTypeID(p) != CFArrayGetTypeID())
	{
		if (p)
			CFRelease(p);
		return kMIDISetupFormatErr;
	}
	*outSetup = addSetup(static_cast<CFArrayRef>(p));
	return noErr;
}

// There are no serial MIDI drivers.
OSStatus MIDIGetSerialPortDrivers(CFArrayRef* outDriverNames)
{
	if (!outDriverNames)
		return paramErr;
	*outDriverNames = CFArrayCreate(nullptr, nullptr, 0, &kCFTypeArrayCallBacks);
	return noErr;
}

OSStatus MIDIGetSerialPortOwner(CFStringRef portName, CFStringRef* outDriverName)
{
	if (!portName || !outDriverName)
		return paramErr;
	*outDriverName = nullptr;
	return noErr;
}

OSStatus MIDISetSerialPortOwner(CFStringRef portName, CFStringRef driverName)
{
	if (!portName)
		return paramErr;
	return driverName ? OSStatus(kMIDIObjectNotFound) : OSStatus(noErr);
}

// ---------------------------------------------------------------- driver device lists

ItemCount MIDIDeviceListGetNumberOfDevices(MIDIDeviceListRef devList)
{
	std::lock_guard<std::mutex> l(local.lock);
	auto it = local.lists.find(devList);
	return it == local.lists.end() ? 0 : it->second.size();
}

MIDIDeviceRef MIDIDeviceListGetDevice(MIDIDeviceListRef devList, ItemCount index0)
{
	std::lock_guard<std::mutex> l(local.lock);
	auto it = local.lists.find(devList);
	return it == local.lists.end() || index0 >= it->second.size() ? 0 : it->second[index0];
}

OSStatus MIDIDeviceListAddDevice(MIDIDeviceListRef devList, MIDIDeviceRef dev)
{
	std::lock_guard<std::mutex> l(local.lock);
	auto it = local.lists.find(devList);
	if (it == local.lists.end())
		return kMIDIObjectNotFound;
	it->second.push_back(dev);
	return noErr;
}

OSStatus MIDIDeviceListDispose(MIDIDeviceListRef devList)
{
	std::lock_guard<std::mutex> l(local.lock);
	return local.lists.erase(devList) ? noErr : kMIDIObjectNotFound;
}

// Driver plug-ins are not hosted, so no driver has devices or an I/O thread.
MIDIDeviceListRef MIDIGetDriverDeviceList(MIDIDriverRef)
{
	std::lock_guard<std::mutex> l(local.lock);
	local.lists[local.next];
	return local.next++;
}
CFRunLoopRef MIDIGetDriverIORunLoop(void) { return nullptr; }
OSStatus MIDIDriverEnableMonitoring(MIDIDriverRef, Boolean) { return kMIDINotPermitted; }

// ---------------------------------------------------------------- thru connections

OSStatus MIDIThruConnectionCreate(CFStringRef inPersistentOwnerID, CFDataRef inConnectionParams, MIDIThruConnectionRef* outConnection)
{
	if (!inConnectionParams || !outConnection)
		return paramErr;
	const void* items[2] = { inConnectionParams, inPersistentOwnerID };
	CFArrayRef a = CFArrayCreate(nullptr, items, inPersistentOwnerID ? 2 : 1, &kCFTypeArrayCallBacks);
	Reply r;
	const OSStatus e = midiCallPlist(r, kOpThruCreate, 0, 0, 0, 0, a);
	CFRelease(a);
	if (!e)
		*outConnection = r.m.id;
	return e;
}

OSStatus MIDIThruConnectionDispose(MIDIThruConnectionRef connection) { return midiCall(kOpThruDispose, connection); }

static OSStatus takeData(OSStatus e, Reply& r, CFDataRef* out)
{
	*out = nullptr;
	if (e)
		return e;
	*out = r.data ? r.data : CFDataCreate(nullptr, nullptr, 0);
	r.data = nullptr;
	return noErr;
}

OSStatus MIDIThruConnectionGetParams(MIDIThruConnectionRef connection, CFDataRef* outConnectionParams)
{
	if (!outConnectionParams)
		return paramErr;
	Reply r;
	return takeData(midiCall(r, kOpThruGet, connection), r, outConnectionParams);
}

OSStatus MIDIThruConnectionSetParams(MIDIThruConnectionRef connection, CFDataRef inConnectionParams)
{
	if (!inConnectionParams)
		return paramErr;
	return midiCall(kOpThruSet, connection, 0, 0, 0, CFDataGetBytePtr(inConnectionParams), CFDataGetLength(inConnectionParams));
}

OSStatus MIDIThruConnectionFind(CFStringRef inPersistentOwnerID, CFDataRef* outConnectionList)
{
	if (!inPersistentOwnerID || !outConnectionList)
		return paramErr;
	Reply r;
	return takeData(midiCallString(r, kOpThruFind, 0, 0, 0, inPersistentOwnerID), r, outConnectionList);
}

// ---------------------------------------------------------------- Bluetooth

// There is no Bluetooth MIDI driver.
OSStatus MIDIBluetoothDriverActivateAllConnections(void) { return kMIDIUnknownError; }
OSStatus MIDIBluetoothDriverDisconnect(CFStringRef uuid) { return uuid ? OSStatus(kMIDIObjectNotFound) : OSStatus(paramErr); }
