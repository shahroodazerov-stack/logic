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

#ifndef __MIDIThruConnection_h__
#define __MIDIThruConnection_h__

#include <CoreMIDI/MIDIServices.h>

CF_EXTERN_C_BEGIN

CF_ENUM(UInt32) { kMIDIThruConnection_MaxEndpoints = 8 };

typedef MIDIObjectRef MIDIThruConnectionRef;

struct MIDIValueMap { UInt8 value[128]; };
typedef struct MIDIValueMap MIDIValueMap;

typedef CF_ENUM(UInt16, MIDITransformType) {
	kMIDITransform_None = 0,
	kMIDITransform_FilterOut = 1,
	kMIDITransform_MapControl = 2,
	kMIDITransform_Add = 8,
	kMIDITransform_Scale = 9,		/* param is 4.12 fixed point */
	kMIDITransform_MinValue = 10,
	kMIDITransform_MaxValue = 11,
	kMIDITransform_MapValue = 12	/* param is an index into the maps */
};

struct MIDITransform {
	MIDITransformType transform;
	SInt16 param;
};
typedef struct MIDITransform MIDITransform;

typedef CF_ENUM(UInt8, MIDITransformControlType) {
	kMIDIControlType_7Bit = 0,
	kMIDIControlType_14Bit = 1,
	kMIDIControlType_7BitRPN = 2,
	kMIDIControlType_14BitRPN = 3,
	kMIDIControlType_7BitNRPN = 4,
	kMIDIControlType_14BitNRPN = 5
};

struct MIDIControlTransform {
	MIDITransformControlType controlType;
	MIDITransformControlType remappedControlType;
	UInt16 controlNumber;
	MIDITransformType transform;
	SInt16 param;
};
typedef struct MIDIControlTransform MIDIControlTransform;

struct MIDIThruConnectionEndpoint {
	MIDIEndpointRef endpointRef;
	MIDIUniqueID uniqueID;
};
typedef struct MIDIThruConnectionEndpoint MIDIThruConnectionEndpoint;

struct MIDIThruConnectionParams {
	UInt32 version;
	UInt32 numSources;
	MIDIThruConnectionEndpoint sources[kMIDIThruConnection_MaxEndpoints];
	UInt32 numDestinations;
	MIDIThruConnectionEndpoint destinations[kMIDIThruConnection_MaxEndpoints];
	UInt8 channelMap[16];			/* 0xFF drops the channel */
	UInt8 lowVelocity, highVelocity, lowNote, highNote;
	MIDITransform noteNumber, velocity, keyPressure, channelPressure, programChange, pitchBend;
	UInt8 filterOutSysEx, filterOutMTC, filterOutBeatClock, filterOutTuneRequest;
	UInt8 reserved2[3];
	UInt8 filterOutAllControls;
	UInt16 numControlTransforms;
	UInt16 numMaps;
	UInt16 reserved3[4];
	/* followed by the MIDIControlTransforms, then the MIDIValueMaps */
};
typedef struct MIDIThruConnectionParams MIDIThruConnectionParams;

CF_INLINE size_t MIDIThruConnectionParamsSize(const MIDIThruConnectionParams* ptr)
{
	return sizeof(MIDIThruConnectionParams) + ptr->numControlTransforms * sizeof(MIDIControlTransform) + ptr->numMaps * sizeof(MIDIValueMap);
}

extern void MIDIThruConnectionParamsInitialize(MIDIThruConnectionParams* inConnectionParams) API_AVAILABLE(macos(10.2));
extern OSStatus MIDIThruConnectionCreate(CFStringRef inPersistentOwnerID, CFDataRef inConnectionParams, MIDIThruConnectionRef* outConnection) API_AVAILABLE(macos(10.2));
extern OSStatus MIDIThruConnectionDispose(MIDIThruConnectionRef connection) API_AVAILABLE(macos(10.2));
extern OSStatus MIDIThruConnectionGetParams(MIDIThruConnectionRef connection, CFDataRef* outConnectionParams) API_AVAILABLE(macos(10.2));
extern OSStatus MIDIThruConnectionSetParams(MIDIThruConnectionRef connection, CFDataRef inConnectionParams) API_AVAILABLE(macos(10.2));
extern OSStatus MIDIThruConnectionFind(CFStringRef inPersistentOwnerID, CFDataRef* outConnectionList) API_AVAILABLE(macos(10.2));

CF_EXTERN_C_END

#endif
