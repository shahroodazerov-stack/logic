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

#include <CoreMIDI/CoreMIDI.h>

// Symbols that older versions of the framework export without documenting
// them. They exist so that programs referring to them load; as nothing is
// known about what they should do, they report failure.
#define UNAVAILABLE(name) OSStatus name(void) { return kMIDINotPermitted; }
UNAVAILABLE(MIDIConfigCheckVirginState)
UNAVAILABLE(MIDIConfigDelete)
UNAVAILABLE(MIDIConfigDuplicate)
UNAVAILABLE(MIDIConfigExists)
UNAVAILABLE(MIDIConfigGetCurrent)
UNAVAILABLE(MIDIConfigGetList)
UNAVAILABLE(MIDIConfigInstall)
UNAVAILABLE(MIDIConfigNew)
UNAVAILABLE(MIDIConfigRename)
UNAVAILABLE(MIDIDeviceDBGetManufModelProperties)
UNAVAILABLE(MIDIDeviceDBGetManufacturers)
UNAVAILABLE(MIDIDeviceDBGetModels)
UNAVAILABLE(MIDIGet32BitOnlyDrivers)
UNAVAILABLE(MIDIServerRun)
UNAVAILABLE(MIDISetNotificationRunLoop)
UNAVAILABLE(MIDITimerTaskCreate)
UNAVAILABLE(MIDITimerTaskDispose)
UNAVAILABLE(MIDITimerTaskSetNextWakeTime)
#undef UNAVAILABLE

Boolean MIDIServerIs32Bit(void) { return false; }
