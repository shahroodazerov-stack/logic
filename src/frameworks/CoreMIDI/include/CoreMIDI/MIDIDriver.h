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

#ifndef __MIDIDriver_h__
#define __MIDIDriver_h__

#include <CoreMIDI/MIDISetup.h>
#include <CoreFoundation/CFPlugInCOM.h>

CF_EXTERN_C_BEGIN

typedef struct MIDIDriverInterface MIDIDriverInterface;
typedef MIDIDriverInterface** MIDIDriverRef;
typedef MIDIObjectRef MIDIDeviceListRef;

struct MIDIDriverInterface {
	IUNKNOWN_C_GUTS;
	OSStatus (*FindDevices)(MIDIDriverRef self, MIDIDeviceListRef devList);
	OSStatus (*Start)(MIDIDriverRef self, MIDIDeviceListRef devList);
	OSStatus (*Stop)(MIDIDriverRef self);
	OSStatus (*Configure)(MIDIDriverRef self, MIDIDeviceRef device);
	OSStatus (*Send)(MIDIDriverRef self, const MIDIPacketList* pktlist, void* destRefCon1, void* destRefCon2);
	OSStatus (*EnableSource)(MIDIDriverRef self, MIDIEndpointRef src, Boolean enabled);
	OSStatus (*Flush)(MIDIDriverRef self, MIDIEndpointRef dest, void* destRefCon1, void* destRefCon2);
	OSStatus (*Monitor)(MIDIDriverRef self, MIDIEndpointRef dest, const MIDIPacketList* pktlist);
	OSStatus (*SendPackets)(MIDIDriverRef self, const MIDIEventList* pktlist, void* destRefCon1, void* destRefCon2);
	OSStatus (*MonitorEvents)(MIDIDriverRef self, MIDIEndpointRef dest, const MIDIEventList* pktlist);
};

extern OSStatus MIDIDeviceCreate(MIDIDriverRef owner, CFStringRef name, CFStringRef manufacturer, CFStringRef model, MIDIDeviceRef* outDevice) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIDeviceDispose(MIDIDeviceRef device) API_AVAILABLE(macos(10.3));
extern ItemCount MIDIDeviceListGetNumberOfDevices(MIDIDeviceListRef devList) API_AVAILABLE(macos(10.0));
extern MIDIDeviceRef MIDIDeviceListGetDevice(MIDIDeviceListRef devList, ItemCount index0) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIDeviceListAddDevice(MIDIDeviceListRef devList, MIDIDeviceRef dev) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIDeviceListDispose(MIDIDeviceListRef devList) API_AVAILABLE(macos(10.1));
extern OSStatus MIDIEndpointSetRefCons(MIDIEndpointRef endpt, void* ref1, void* ref2) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIEndpointGetRefCons(MIDIEndpointRef endpt, void** ref1, void** ref2) API_AVAILABLE(macos(10.0));
extern CFRunLoopRef MIDIGetDriverIORunLoop(void) API_AVAILABLE(macos(10.0));
extern MIDIDeviceListRef MIDIGetDriverDeviceList(MIDIDriverRef driver) API_AVAILABLE(macos(10.1));
extern OSStatus MIDIDriverEnableMonitoring(MIDIDriverRef driver, Boolean enabled) API_AVAILABLE(macos(10.1));

CF_EXTERN_C_END

#endif
