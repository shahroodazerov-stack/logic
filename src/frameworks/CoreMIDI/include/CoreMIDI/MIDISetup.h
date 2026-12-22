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

#ifndef __MIDISetup_h__
#define __MIDISetup_h__

#include <CoreMIDI/MIDIServices.h>

CF_EXTERN_C_BEGIN

typedef MIDIObjectRef MIDISetupRef;

extern OSStatus MIDIDeviceNewEntity(MIDIDeviceRef device, CFStringRef name, MIDIProtocolID protocol, Boolean embedded, ItemCount numSourceEndpoints, ItemCount numDestinationEndpoints, MIDIEntityRef* newEntity) API_AVAILABLE(macos(11.0));
extern OSStatus MIDIDeviceAddEntity(MIDIDeviceRef device, CFStringRef name, Boolean embedded, ItemCount numSourceEndpoints, ItemCount numDestinationEndpoints, MIDIEntityRef* newEntity) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIDeviceRemoveEntity(MIDIDeviceRef device, MIDIEntityRef entity) API_AVAILABLE(macos(10.1));
extern OSStatus MIDIEntityAddOrRemoveEndpoints(MIDIEntityRef entity, ItemCount numSourceEndpoints, ItemCount numDestinationEndpoints) API_AVAILABLE(macos(10.2));
extern OSStatus MIDISetupAddDevice(MIDIDeviceRef device) API_AVAILABLE(macos(10.1));
extern OSStatus MIDISetupRemoveDevice(MIDIDeviceRef device) API_AVAILABLE(macos(10.1));
extern OSStatus MIDISetupAddExternalDevice(MIDIDeviceRef device) API_AVAILABLE(macos(10.1));
extern OSStatus MIDISetupRemoveExternalDevice(MIDIDeviceRef device) API_AVAILABLE(macos(10.1));
extern OSStatus MIDIExternalDeviceCreate(CFStringRef name, CFStringRef manufacturer, CFStringRef model, MIDIDeviceRef* outDevice) API_AVAILABLE(macos(10.1));

/* Deprecated since the server keeps one persistent setup by itself. */
extern OSStatus MIDISetupCreate(MIDISetupRef* outSetup) API_DEPRECATED("No longer needed", macos(10.0, 10.6));
extern OSStatus MIDISetupDispose(MIDISetupRef setup) API_DEPRECATED("No longer needed", macos(10.0, 10.6));
extern OSStatus MIDISetupInstall(MIDISetupRef setup) API_DEPRECATED("No longer needed", macos(10.0, 10.6));
extern OSStatus MIDISetupGetCurrent(MIDISetupRef* outSetup) API_DEPRECATED("No longer needed", macos(10.0, 10.6));
extern OSStatus MIDISetupToData(MIDISetupRef setup, CFDataRef* outData) API_DEPRECATED("No longer needed", macos(10.0, 10.6));
extern OSStatus MIDISetupFromData(CFDataRef data, MIDISetupRef* outSetup) API_DEPRECATED("No longer needed", macos(10.0, 10.6));
extern OSStatus MIDIGetSerialPortOwner(CFStringRef portName, CFStringRef* outDriverName) API_DEPRECATED("No longer needed", macos(10.1, 10.6));
extern OSStatus MIDISetSerialPortOwner(CFStringRef portName, CFStringRef driverName) API_DEPRECATED("No longer needed", macos(10.1, 10.6));
extern OSStatus MIDIGetSerialPortDrivers(CFArrayRef* outDriverNames) API_DEPRECATED("No longer needed", macos(10.1, 10.6));

CF_EXTERN_C_END

#endif
