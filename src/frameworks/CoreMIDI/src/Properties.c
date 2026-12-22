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

#include <CoreMIDI/MIDIServices.h>

const CFStringRef kMIDIPropertyName = CFSTR("name");
const CFStringRef kMIDIPropertyManufacturer = CFSTR("manufacturer");
const CFStringRef kMIDIPropertyModel = CFSTR("model");
const CFStringRef kMIDIPropertyUniqueID = CFSTR("uniqueID");
const CFStringRef kMIDIPropertyDeviceID = CFSTR("deviceID");
const CFStringRef kMIDIPropertyReceiveChannels = CFSTR("receiveChannels");
const CFStringRef kMIDIPropertyTransmitChannels = CFSTR("transmitChannels");
const CFStringRef kMIDIPropertyMaxSysExSpeed = CFSTR("maxSysExSpeed");
const CFStringRef kMIDIPropertyAdvanceScheduleTimeMuSec = CFSTR("scheduleAheadMuSec");
const CFStringRef kMIDIPropertyIsEmbeddedEntity = CFSTR("embedded");
const CFStringRef kMIDIPropertyIsBroadcast = CFSTR("broadcast");
const CFStringRef kMIDIPropertySingleRealtimeEntity = CFSTR("singleRealtimeEntity");
const CFStringRef kMIDIPropertyConnectionUniqueID = CFSTR("connUniqueID");
const CFStringRef kMIDIPropertyOffline = CFSTR("offline");
const CFStringRef kMIDIPropertyPrivate = CFSTR("private");
const CFStringRef kMIDIPropertyDriverOwner = CFSTR("driver");
const CFStringRef kMIDIPropertyFactoryPatchNameFile = CFSTR("factoryPatches");
const CFStringRef kMIDIPropertyUserPatchNameFile = CFSTR("userPatches");
const CFStringRef kMIDIPropertyNameConfiguration = CFSTR("nameConfiguration");
const CFStringRef kMIDIPropertyNameConfigurationDictionary = CFSTR("nameConfigurationDictionary");
const CFStringRef kMIDIPropertyImage = CFSTR("image");
const CFStringRef kMIDIPropertyDriverVersion = CFSTR("driverVersion");
const CFStringRef kMIDIPropertySupportsGeneralMIDI = CFSTR("supportsGeneralMIDI");
const CFStringRef kMIDIPropertySupportsMMC = CFSTR("supportsMMC");
const CFStringRef kMIDIPropertyCanRoute = CFSTR("canRoute");
const CFStringRef kMIDIPropertyReceivesClock = CFSTR("receivesClock");
const CFStringRef kMIDIPropertyReceivesMTC = CFSTR("receivesMTC");
const CFStringRef kMIDIPropertyReceivesNotes = CFSTR("receivesNotes");
const CFStringRef kMIDIPropertyReceivesProgramChanges = CFSTR("receivesProgramChanges");
const CFStringRef kMIDIPropertyReceivesBankSelectMSB = CFSTR("receivesBankSelectMSB");
const CFStringRef kMIDIPropertyReceivesBankSelectLSB = CFSTR("receivesBankSelectLSB");
const CFStringRef kMIDIPropertyTransmitsClock = CFSTR("transmitsClock");
const CFStringRef kMIDIPropertyTransmitsMTC = CFSTR("transmitsMTC");
const CFStringRef kMIDIPropertyTransmitsNotes = CFSTR("transmitsNotes");
const CFStringRef kMIDIPropertyTransmitsProgramChanges = CFSTR("transmitsProgramChanges");
const CFStringRef kMIDIPropertyTransmitsBankSelectMSB = CFSTR("transmitsBankSelectMSB");
const CFStringRef kMIDIPropertyTransmitsBankSelectLSB = CFSTR("transmitsBankSelectLSB");
const CFStringRef kMIDIPropertyPanDisruptsStereo = CFSTR("panDisruptsStereo");
const CFStringRef kMIDIPropertyIsSampler = CFSTR("isSampler");
const CFStringRef kMIDIPropertyIsDrumMachine = CFSTR("isDrumMachine");
const CFStringRef kMIDIPropertyIsMixer = CFSTR("isMixer");
const CFStringRef kMIDIPropertyIsEffectUnit = CFSTR("isEffectUnit");
const CFStringRef kMIDIPropertyMaxReceiveChannels = CFSTR("maxReceiveChannels");
const CFStringRef kMIDIPropertyMaxTransmitChannels = CFSTR("maxTransmitChannels");
const CFStringRef kMIDIPropertyDriverDeviceEditorApp = CFSTR("driverDeviceEditorApp");
const CFStringRef kMIDIPropertySupportsShowControl = CFSTR("supportsShowControl");
const CFStringRef kMIDIPropertyDisplayName = CFSTR("displayName");
const CFStringRef kMIDIPropertyProtocolID = CFSTR("protocol");
const CFStringRef kMIDIPropertyUMPActiveGroupBitmap = CFSTR("umpActiveGroupBitmap");
const CFStringRef kMIDIPropertyUMPCanTransmitGroupless = CFSTR("umpCanTransmitGroupless");
const CFStringRef kMIDIPropertyUMPEnabled = CFSTR("umpEnabled");
const CFStringRef kMIDIPropertyAssociatedEndpoint = CFSTR("associatedEndpoint");
