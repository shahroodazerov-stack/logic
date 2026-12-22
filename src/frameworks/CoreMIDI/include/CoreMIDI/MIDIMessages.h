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

#ifndef __MIDIMessages_h__
#define __MIDIMessages_h__

#include <CoreMIDI/MIDIServices.h>
#include <stdbool.h>

CF_EXTERN_C_BEGIN

/* The words of the Universal MIDI Packet format are described by the MIDI
 * Association in M2-104-UM. */

typedef UInt8 MIDIUInteger2;
typedef UInt8 MIDIUInteger4;
typedef UInt8 MIDIUInteger7;
typedef UInt16 MIDIUInteger14;
typedef UInt32 MIDIUInteger28;
typedef MIDIUInteger4 MIDIUMPGroupNumber;
typedef MIDIUInteger4 MIDIChannelNumber;
typedef MIDIUInteger7 MIDIUMPFunctionBlockID;
typedef MIDIUInteger7 MIDICIDeviceID;
typedef MIDIUInteger28 MIDICIMUID;

static const MIDIUInteger2 kMIDIUInteger2Max = 0x3;
static const MIDIUInteger4 kMIDIUInteger4Max = 0xF;
static const MIDIUInteger7 kMIDIUInteger7Max = 0x7F;
static const MIDIUInteger14 kMIDIUInteger14Max = 0x3FFF;
static const MIDIUInteger28 kMIDIUInteger28Max = 0x0FFFFFFF;
static const MIDICIDeviceID kMIDIDeviceIDUMPGroup = 0x7E;
static const MIDICIDeviceID kMIDIDeviceIDFunctionBlock = 0x7F;
static const UInt8 kMIDI1UPMaxSysexSize = 6;

typedef CF_ENUM(unsigned int, MIDIMessageType) {
	kMIDIMessageTypeUtility = 0x0,
	kMIDIMessageTypeSystem = 0x1,
	kMIDIMessageTypeChannelVoice1 = 0x2,
	kMIDIMessageTypeSysEx = 0x3,
	kMIDIMessageTypeChannelVoice2 = 0x4,
	kMIDIMessageTypeData128 = 0x5,
	kMIDIMessageTypeFlexData = 0xD,
	kMIDIMessageTypeUnknownF = 0xF,
	kMIDIMessageTypeStream = 0xF,
	kMIDIMessageTypeInvalid = 0xFF
};

typedef CF_ENUM(unsigned int, MIDICVStatus) {
	kMIDICVStatusRegisteredPNC = 0x0,
	kMIDICVStatusAssignablePNC = 0x1,
	kMIDICVStatusRegisteredControl = 0x2,
	kMIDICVStatusAssignableControl = 0x3,
	kMIDICVStatusRelRegisteredControl = 0x4,
	kMIDICVStatusRelAssignableControl = 0x5,
	kMIDICVStatusPerNotePitchBend = 0x6,
	kMIDICVStatusNoteOff = 0x8,
	kMIDICVStatusNoteOn = 0x9,
	kMIDICVStatusPolyPressure = 0xA,
	kMIDICVStatusControlChange = 0xB,
	kMIDICVStatusProgramChange = 0xC,
	kMIDICVStatusChannelPressure = 0xD,
	kMIDICVStatusPitchBend = 0xE,
	kMIDICVStatusPerNoteMgmt = 0xF
};

typedef CF_ENUM(unsigned int, MIDISystemStatus) {
	kMIDIStatusStartOfExclusive = 0xF0,
	kMIDIStatusMTC = 0xF1,
	kMIDIStatusSongPosPointer = 0xF2,
	kMIDIStatusSongSelect = 0xF3,
	kMIDIStatusTuneRequest = 0xF6,
	kMIDIStatusEndOfExclusive = 0xF7,
	kMIDIStatusTimingClock = 0xF8,
	kMIDIStatusStart = 0xFA,
	kMIDIStatusContinue = 0xFB,
	kMIDIStatusStop = 0xFC,
	kMIDIStatusActiveSending = 0xFE,
	kMIDIStatusActiveSensing = kMIDIStatusActiveSending,
	kMIDIStatusSystemReset = 0xFF
};

typedef CF_ENUM(unsigned int, MIDISysExStatus) {
	kMIDISysExStatusComplete = 0x0,
	kMIDISysExStatusStart = 0x1,
	kMIDISysExStatusContinue = 0x2,
	kMIDISysExStatusEnd = 0x3,
	kMIDISysExStatusMixedDataSetHeader = 0x8,
	kMIDISysExStatusMixedDataSetPayload = 0x9
};

typedef CF_ENUM(unsigned int, MIDIUtilityStatus) {
	kMIDIUtilityStatusNOOP = 0x0,
	kMIDIUtilityStatusJitterReductionClock = 0x1,
	kMIDIUtilityStatusJitterReductionTimestamp = 0x2,
	kMIDIUtilityStatusDeltaClockstampTicksPerQuarterNote = 0x3,
	kMIDIUtilityStatusTicksSinceLastEvent = 0x4
};

typedef CF_ENUM(unsigned int, UMPStreamMessageStatus) {
	kUMPStreamMessageStatusEndpointDiscovery = 0x00,
	kUMPStreamMessageStatusEndpointInfoNotification = 0x01,
	kUMPStreamMessageStatusDeviceIdentityNotification = 0x02,
	kUMPStreamMessageStatusEndpointNameNotification = 0x03,
	kUMPStreamMessageStatusProductInstanceIDNotification = 0x04,
	kUMPStreamMessageStatusStreamConfigurationRequest = 0x05,
	kUMPStreamMessageStatusStreamConfigurationNotification = 0x06,
	kUMPStreamMessageStatusFunctionBlockDiscovery = 0x10,
	kUMPStreamMessageStatusFunctionBlockInfoNotification = 0x11,
	kUMPStreamMessageStatusFunctionBlockNameNotification = 0x12,
	kUMPStreamMessageStatusStartOfClip = 0x20,
	kUMPStreamMessageStatusEndOfClip = 0x21
};

typedef CF_ENUM(UInt8, UMPStreamMessageFormat) {
	kUMPStreamMessageFormatComplete = 0x0,
	kUMPStreamMessageFormatStart = 0x1,
	kUMPStreamMessageFormatContinuing = 0x2,
	kUMPStreamMessageFormatEnd = 0x3
};

typedef CF_ENUM(UInt8, MIDINoteAttribute) {
	kMIDINoteAttributeNone = 0x0,
	kMIDINoteAttributeManufacturerSpecific = 0x1,
	kMIDINoteAttributeProfileSpecific = 0x2,
	kMIDINoteAttributePitch = 0x3
};

typedef CF_OPTIONS(UInt8, MIDIProgramChangeOptions) {
	kMIDIProgramChangeBankValid = 0x1
};

typedef CF_OPTIONS(UInt8, MIDIPerNoteManagementOptions) {
	kMIDIPerNoteManagementReset = 0x1,
	kMIDIPerNoteManagementDetach = 0x2
};

typedef CF_ENUM(SInt32, MIDIUMPFunctionBlockMIDI1Info) {
	kMIDIUMPFunctionBlockMIDI1InfoNotMIDI1 = 0,
	kMIDIUMPFunctionBlockMIDI1InfoUnrestrictedBandwidth = 1,
	kMIDIUMPFunctionBlockMIDI1InfoRestrictedBandwidth = 2
};

typedef CF_ENUM(SInt32, MIDIUMPFunctionBlockUIHint) {
	kMIDIUMPFunctionBlockUIHintUnknown = 0,
	kMIDIUMPFunctionBlockUIHintReceiver = 1,
	kMIDIUMPFunctionBlockUIHintSender = 2,
	kMIDIUMPFunctionBlockUIHintSenderReceiver = 3
};

typedef CF_ENUM(SInt32, MIDIUMPFunctionBlockDirection) {
	kMIDIUMPFunctionBlockDirectionUnknown = 0,
	kMIDIUMPFunctionBlockDirectionInput = 1,
	kMIDIUMPFunctionBlockDirectionOutput = 2,
	kMIDIUMPFunctionBlockDirectionBidirectional = 3
};

typedef UInt32 MIDIMessage_32;
typedef struct MIDIMessage_64 { UInt32 word0, word1; } MIDIMessage_64;
typedef struct MIDIMessage_96 { UInt32 word0, word1, word2; } MIDIMessage_96;
typedef struct MIDIMessage_128 { UInt32 word0, word1, word2, word3; } MIDIMessage_128;

CF_INLINE MIDIMessageType MIDIMessageTypeForUPWord(const UInt32 word)
{
	const UInt32 type = word >> 28;
	return (type <= kMIDIMessageTypeData128 || type == kMIDIMessageTypeFlexData || type == kMIDIMessageTypeStream)
		? (MIDIMessageType)type : kMIDIMessageTypeInvalid;
}

/* MIDI 1.0 protocol */
CF_INLINE MIDIMessage_32 MIDI1UPChannelVoiceMessage(UInt8 group, UInt8 status, UInt8 channel, UInt8 data1, UInt8 data2)
{
	return 0x20000000 | (group & 0xFu) << 24 | (status & 0xFu) << 20 | (channel & 0xFu) << 16 | (data1 & 0x7Fu) << 8 | (data2 & 0x7Fu);
}
CF_INLINE MIDIMessage_32 MIDI1UPNoteOff(UInt8 group, UInt8 channel, UInt8 noteNumber, UInt8 velocity)
{ return MIDI1UPChannelVoiceMessage(group, kMIDICVStatusNoteOff, channel, noteNumber, velocity); }
CF_INLINE MIDIMessage_32 MIDI1UPNoteOn(UInt8 group, UInt8 channel, UInt8 noteNumber, UInt8 velocity)
{ return MIDI1UPChannelVoiceMessage(group, kMIDICVStatusNoteOn, channel, noteNumber, velocity); }
CF_INLINE MIDIMessage_32 MIDI1UPPolyPressure(UInt8 group, UInt8 channel, UInt8 noteNumber, UInt8 pressure)
{ return MIDI1UPChannelVoiceMessage(group, kMIDICVStatusPolyPressure, channel, noteNumber, pressure); }
CF_INLINE MIDIMessage_32 MIDI1UPControlChange(UInt8 group, UInt8 channel, UInt8 index, UInt8 data)
{ return MIDI1UPChannelVoiceMessage(group, kMIDICVStatusControlChange, channel, index, data); }
CF_INLINE MIDIMessage_32 MIDI1UPProgramChange(UInt8 group, UInt8 channel, UInt8 program)
{ return MIDI1UPChannelVoiceMessage(group, kMIDICVStatusProgramChange, channel, program, 0); }
CF_INLINE MIDIMessage_32 MIDI1UPChannelPressure(UInt8 group, UInt8 channel, UInt8 value)
{ return MIDI1UPChannelVoiceMessage(group, kMIDICVStatusChannelPressure, channel, value, 0); }
CF_INLINE MIDIMessage_32 MIDI1UPPitchBend(UInt8 group, UInt8 channel, UInt8 lsb, UInt8 msb)
{ return MIDI1UPChannelVoiceMessage(group, kMIDICVStatusPitchBend, channel, lsb, msb); }
CF_INLINE MIDIMessage_32 MIDI1UPSystemCommon(UInt8 group, UInt8 status, UInt8 byte1, UInt8 byte2)
{
	return 0x10000000 | (group & 0xFu) << 24 | (UInt32)status << 16 | (byte1 & 0x7Fu) << 8 | (byte2 & 0x7Fu);
}
CF_INLINE MIDIMessage_64 MIDI1UPSysEx(UInt8 group, UInt8 status, UInt8 bytesUsed, UInt8 byte1, UInt8 byte2, UInt8 byte3, UInt8 byte4, UInt8 byte5, UInt8 byte6)
{
	MIDIMessage_64 m = {
		0x30000000 | (group & 0xFu) << 24 | (status & 0xFu) << 20 | (bytesUsed & 0xFu) << 16 | (byte1 & 0x7Fu) << 8 | (byte2 & 0x7Fu),
		(byte3 & 0x7Fu) << 24 | (byte4 & 0x7Fu) << 16 | (byte5 & 0x7Fu) << 8 | (byte6 & 0x7Fu)
	};
	return m;
}
CF_INLINE MIDIMessage_64 MIDI1UPSysExArray(UInt8 group, UInt8 status, const Byte* begin, const Byte* end)
{
	Byte b[6] = { 0 };
	UInt8 n = 0;
	while (begin < end && n < 6)
		b[n++] = *begin++;
	return MIDI1UPSysEx(group, status, n, b[0], b[1], b[2], b[3], b[4], b[5]);
}

/* MIDI 2.0 protocol */
CF_INLINE MIDIMessage_64 MIDI2ChannelVoiceMessage(UInt8 group, UInt8 status, UInt8 channel, UInt16 index, UInt32 value)
{
	MIDIMessage_64 m = { 0x40000000 | (group & 0xFu) << 24 | (status & 0xFu) << 20 | (channel & 0xFu) << 16 | index, value };
	return m;
}
CF_INLINE MIDIMessage_64 MIDI2NoteOn(UInt8 group, UInt8 channel, UInt8 noteNumber, UInt8 attributeType, UInt16 attributeData, UInt16 velocity)
{ return MIDI2ChannelVoiceMessage(group, kMIDICVStatusNoteOn, channel, (UInt16)((noteNumber & 0x7F) << 8 | attributeType), (UInt32)velocity << 16 | attributeData); }
CF_INLINE MIDIMessage_64 MIDI2NoteOff(UInt8 group, UInt8 channel, UInt8 noteNumber, UInt8 attributeType, UInt16 attributeData, UInt16 velocity)
{ return MIDI2ChannelVoiceMessage(group, kMIDICVStatusNoteOff, channel, (UInt16)((noteNumber & 0x7F) << 8 | attributeType), (UInt32)velocity << 16 | attributeData); }
CF_INLINE MIDIMessage_64 MIDI2PolyPressure(UInt8 group, UInt8 channel, UInt8 noteNumber, UInt32 value)
{ return MIDI2ChannelVoiceMessage(group, kMIDICVStatusPolyPressure, channel, (UInt16)((noteNumber & 0x7F) << 8), value); }
CF_INLINE MIDIMessage_64 MIDI2RegisteredPNC(UInt8 group, UInt8 channel, UInt8 noteNumber, UInt8 index, UInt32 value)
{ return MIDI2ChannelVoiceMessage(group, kMIDICVStatusRegisteredPNC, channel, (UInt16)((noteNumber & 0x7F) << 8 | index), value); }
CF_INLINE MIDIMessage_64 MIDI2AssignablePNC(UInt8 group, UInt8 channel, UInt8 noteNumber, UInt8 index, UInt32 value)
{ return MIDI2ChannelVoiceMessage(group, kMIDICVStatusAssignablePNC, channel, (UInt16)((noteNumber & 0x7F) << 8 | index), value); }
CF_INLINE MIDIMessage_64 MIDI2PerNoteManagment(UInt8 group, UInt8 channel, UInt8 noteNumber, bool detachPNCs, bool resetPNCsToDefault)
{
	return MIDI2ChannelVoiceMessage(group, kMIDICVStatusPerNoteMgmt, channel, (UInt16)((noteNumber & 0x7F) << 8
		| (detachPNCs ? kMIDIPerNoteManagementDetach : 0) | (resetPNCsToDefault ? kMIDIPerNoteManagementReset : 0)), 0);
}
CF_INLINE MIDIMessage_64 MIDI2ControlChange(UInt8 group, UInt8 channel, UInt8 index, UInt32 value)
{ return MIDI2ChannelVoiceMessage(group, kMIDICVStatusControlChange, channel, (UInt16)((index & 0x7F) << 8), value); }
CF_INLINE MIDIMessage_64 MIDI2RegisteredControl(UInt8 group, UInt8 channel, UInt8 bank, UInt8 index, UInt32 value)
{ return MIDI2ChannelVoiceMessage(group, kMIDICVStatusRegisteredControl, channel, (UInt16)((bank & 0x7F) << 8 | (index & 0x7F)), value); }
CF_INLINE MIDIMessage_64 MIDI2AssignableControl(UInt8 group, UInt8 channel, UInt8 bank, UInt8 index, UInt32 value)
{ return MIDI2ChannelVoiceMessage(group, kMIDICVStatusAssignableControl, channel, (UInt16)((bank & 0x7F) << 8 | (index & 0x7F)), value); }
CF_INLINE MIDIMessage_64 MIDI2RelRegisteredControl(UInt8 group, UInt8 channel, UInt8 bank, UInt8 index, UInt32 value)
{ return MIDI2ChannelVoiceMessage(group, kMIDICVStatusRelRegisteredControl, channel, (UInt16)((bank & 0x7F) << 8 | (index & 0x7F)), value); }
CF_INLINE MIDIMessage_64 MIDI2RelAssignableControl(UInt8 group, UInt8 channel, UInt8 bank, UInt8 index, UInt32 value)
{ return MIDI2ChannelVoiceMessage(group, kMIDICVStatusRelAssignableControl, channel, (UInt16)((bank & 0x7F) << 8 | (index & 0x7F)), value); }
CF_INLINE MIDIMessage_64 MIDI2ProgramChange(UInt8 group, UInt8 channel, bool bankIsValid, UInt8 program, UInt8 bank_msb, UInt8 bank_lsb)
{
	return MIDI2ChannelVoiceMessage(group, kMIDICVStatusProgramChange, channel, bankIsValid ? kMIDIProgramChangeBankValid : 0,
		(program & 0x7Fu) << 24 | (bankIsValid ? (bank_msb & 0x7Fu) << 8 | (bank_lsb & 0x7Fu) : 0));
}
CF_INLINE MIDIMessage_64 MIDI2ChannelPressure(UInt8 group, UInt8 channel, UInt32 value)
{ return MIDI2ChannelVoiceMessage(group, kMIDICVStatusChannelPressure, channel, 0, value); }
CF_INLINE MIDIMessage_64 MIDI2PitchBend(UInt8 group, UInt8 channel, UInt32 value)
{ return MIDI2ChannelVoiceMessage(group, kMIDICVStatusPitchBend, channel, 0, value); }
CF_INLINE MIDIMessage_64 MIDI2PerNotePitchBend(UInt8 group, UInt8 channel, UInt8 noteNumber, UInt32 value)
{ return MIDI2ChannelVoiceMessage(group, kMIDICVStatusPerNotePitchBend, channel, (UInt16)((noteNumber & 0x7F) << 8), value); }

/* Utility messages */
CF_INLINE MIDIMessage_32 MIDINoOpMessage(void) { return 0; }
CF_INLINE MIDIMessage_32 MIDIJitterReductionClockMessage(UInt16 senderClockTime)
{ return (UInt32)kMIDIUtilityStatusJitterReductionClock << 20 | senderClockTime; }
CF_INLINE MIDIMessage_32 MIDIJitterReductionTimestampMessage(UInt16 senderClockTimestamp)
{ return (UInt32)kMIDIUtilityStatusJitterReductionTimestamp << 20 | senderClockTimestamp; }
CF_INLINE MIDIMessage_32 MIDIDeltaClockstampTicksPerQuarterNoteMessage(UInt16 ticksPerQuarterNote)
{ return (UInt32)kMIDIUtilityStatusDeltaClockstampTicksPerQuarterNote << 20 | ticksPerQuarterNote; }
CF_INLINE MIDIMessage_32 MIDITicksSinceLastEventMessage(UInt32 ticksSinceLastEvent)
{ return (UInt32)kMIDIUtilityStatusTicksSinceLastEvent << 20 | (ticksSinceLastEvent & 0xFFFFF); }

/* Flex data and UMP stream messages */
CF_INLINE MIDIMessage_128 MIDI2FlexDataMessage(MIDIUInteger4 group, MIDIUInteger2 format, MIDIUInteger2 address, MIDIUInteger4 channel, UInt8 statusBank, UInt8 status, UInt32 data1, UInt32 data2, UInt32 data3)
{
	MIDIMessage_128 m = {
		(UInt32)kMIDIMessageTypeFlexData << 28 | (group & 0xFu) << 24 | (format & 3u) << 22 | (address & 3u) << 20 | (channel & 0xFu) << 16 | (UInt32)statusBank << 8 | status,
		data1, data2, data3
	};
	return m;
}
CF_INLINE MIDIMessage_128 MIDI2StreamMessage(UMPStreamMessageFormat format, UMPStreamMessageStatus status, UInt16 data1, UInt32 data2, UInt32 data3, UInt32 data4)
{
	MIDIMessage_128 m = { (UInt32)kMIDIMessageTypeStream << 28 | (format & 3u) << 26 | (status & 0x3FFu) << 16 | data1, data2, data3, data4 };
	return m;
}
/* Up to fourteen bytes of payload, padded with zeroes. */
CF_INLINE MIDIMessage_128 MIDI2StreamMessageFromData(UMPStreamMessageFormat format, UMPStreamMessageStatus status, const Byte* data, const size_t length)
{
	UInt32 b[14] = { 0 };
	size_t i;
	for (i = 0; i < length && i < 14; i++)
		b[i] = data[i];
	return MIDI2StreamMessage(format, status, (UInt16)(b[0] << 8 | b[1]), b[2] << 24 | b[3] << 16 | b[4] << 8 | b[5],
		b[6] << 24 | b[7] << 16 | b[8] << 8 | b[9], b[10] << 24 | b[11] << 16 | b[12] << 8 | b[13]);
}
CF_INLINE MIDIMessage_128 MIDI2EndpointDiscoveryMessage(UInt8 versionMajor, UInt8 versionMinor, bool endpointInfoRequest, bool deviceIdentityRequest, bool endpointNameRequest, bool productInstanceIDRequest, bool streamConfigurationRequest)
{
	return MIDI2StreamMessage(kUMPStreamMessageFormatComplete, kUMPStreamMessageStatusEndpointDiscovery, (UInt16)(versionMajor << 8 | versionMinor),
		(endpointInfoRequest ? 1 : 0) | (deviceIdentityRequest ? 2 : 0) | (endpointNameRequest ? 4 : 0) | (productInstanceIDRequest ? 8 : 0) | (streamConfigurationRequest ? 16 : 0), 0, 0);
}
CF_INLINE MIDIMessage_128 MIDI2EndpointInfoNotificationMessage(UInt8 versionMajor, UInt8 versionMinor, bool staticFunctionBlocks, UInt8 numberOfFunctionBlocks, bool m1, bool m2, bool receiveJRTimestamp, bool transmitJRTimestamp)
{
	return MIDI2StreamMessage(kUMPStreamMessageFormatComplete, kUMPStreamMessageStatusEndpointInfoNotification, (UInt16)(versionMajor << 8 | versionMinor),
		(staticFunctionBlocks ? 1u << 31 : 0) | (numberOfFunctionBlocks & 0x7Fu) << 24 | (m2 ? 1u << 9 : 0) | (m1 ? 1u << 8 : 0) | (receiveJRTimestamp ? 2 : 0) | (transmitJRTimestamp ? 1 : 0), 0, 0);
}
CF_INLINE MIDIMessage_128 MIDI2EndpointDeviceIdentityNotificationMessage(MIDIUInteger7 deviceManufacturer1, MIDIUInteger7 deviceManufacturer2, MIDIUInteger7 deviceManufacturer3, MIDIUInteger14 deviceFamily, MIDIUInteger14 deviceFamilyModel, MIDIUInteger28 revisionLevel)
{
	return MIDI2StreamMessage(kUMPStreamMessageFormatComplete, kUMPStreamMessageStatusDeviceIdentityNotification, 0,
		(deviceManufacturer1 & 0x7Fu) << 16 | (deviceManufacturer2 & 0x7Fu) << 8 | (deviceManufacturer3 & 0x7Fu),
		(deviceFamily & 0x7Fu) << 24 | ((deviceFamily >> 7) & 0x7Fu) << 16 | (deviceFamilyModel & 0x7Fu) << 8 | ((deviceFamilyModel >> 7) & 0x7Fu),
		(revisionLevel & 0x7Fu) << 24 | ((revisionLevel >> 7) & 0x7Fu) << 16 | ((revisionLevel >> 14) & 0x7Fu) << 8 | ((revisionLevel >> 21) & 0x7Fu));
}
CF_INLINE MIDIMessage_128 MIDI2EndpointNameNotificationMessage(UMPStreamMessageFormat format, const char* data, const size_t length)
{ return MIDI2StreamMessageFromData(format, kUMPStreamMessageStatusEndpointNameNotification, (const Byte*)data, length); }
CF_INLINE MIDIMessage_128 MIDI2EndpointProductInstanceIDNotificationMessage(UMPStreamMessageFormat format, const char* data, const size_t length)
{ return MIDI2StreamMessageFromData(format, kUMPStreamMessageStatusProductInstanceIDNotification, (const Byte*)data, length); }
CF_INLINE MIDIMessage_128 MIDI2StreamConfigurationRequestMessage(UInt8 protocol, bool receiveJRTimestamp, bool transmitJRTimestamp)
{ return MIDI2StreamMessage(kUMPStreamMessageFormatComplete, kUMPStreamMessageStatusStreamConfigurationRequest, (UInt16)(protocol << 8 | (receiveJRTimestamp ? 2 : 0) | (transmitJRTimestamp ? 1 : 0)), 0, 0, 0); }
CF_INLINE MIDIMessage_128 MIDI2StreamConfigurationNotificationMessage(UInt8 protocol, bool receiveJRTimestamp, bool transmitJRTimestamp)
{ return MIDI2StreamMessage(kUMPStreamMessageFormatComplete, kUMPStreamMessageStatusStreamConfigurationNotification, (UInt16)(protocol << 8 | (receiveJRTimestamp ? 2 : 0) | (transmitJRTimestamp ? 1 : 0)), 0, 0, 0); }
CF_INLINE MIDIMessage_128 MIDI2FunctionBlockDiscoveryMessage(UInt8 functionBlockNumber, bool infoRequest, bool nameRequest)
{ return MIDI2StreamMessage(kUMPStreamMessageFormatComplete, kUMPStreamMessageStatusFunctionBlockDiscovery, (UInt16)(functionBlockNumber << 8 | (nameRequest ? 2 : 0) | (infoRequest ? 1 : 0)), 0, 0, 0); }
CF_INLINE MIDIMessage_128 MIDI2FunctionBlockInfoNotificationMessage(bool active, MIDIUInteger7 blockNumber, MIDIUMPFunctionBlockUIHint UIHint, MIDIUMPFunctionBlockMIDI1Info MIDI1, MIDIUMPFunctionBlockDirection direction, UInt8 firstGroup, UInt8 numberOfGroupsSpanned, UInt8 CIVersion, UInt8 maxSysex8Streams)
{
	return MIDI2StreamMessage(kUMPStreamMessageFormatComplete, kUMPStreamMessageStatusFunctionBlockInfoNotification,
		(UInt16)((active ? 0x8000 : 0) | (blockNumber & 0x7F) << 8 | (UIHint & 3) << 4 | (MIDI1 & 3) << 2 | (direction & 3)),
		(UInt32)firstGroup << 24 | (UInt32)numberOfGroupsSpanned << 16 | (UInt32)CIVersion << 8 | maxSysex8Streams, 0, 0);
}
CF_INLINE MIDIMessage_128 MIDI2FunctionBlockNameNotificationMessage(UMPStreamMessageFormat format, UInt8 blockNumber, const char* data, size_t length)
{
	Byte b[14] = { blockNumber };
	size_t i;
	for (i = 0; i < length && i < 13; i++)
		b[i + 1] = (Byte)data[i];
	return MIDI2StreamMessageFromData(format, kUMPStreamMessageStatusFunctionBlockNameNotification, b, 14);
}
CF_INLINE MIDIMessage_128 MIDI2StartOfClipMessage(void)
{ return MIDI2StreamMessage(kUMPStreamMessageFormatComplete, kUMPStreamMessageStatusStartOfClip, 0, 0, 0, 0); }
CF_INLINE MIDIMessage_128 MIDI2EndOfClipMessage(void)
{ return MIDI2StreamMessage(kUMPStreamMessageFormatComplete, kUMPStreamMessageStatusEndOfClip, 0, 0, 0, 0); }

/* One parsed message, whatever its size. */
typedef struct MIDIUniversalMessage {
	MIDIMessageType type;
	UInt8 group;
	UInt8 reserved[3];
	union {
		struct {
			MIDIUtilityStatus status;
			union {
				UInt16 jitterReductionClock;
				UInt16 jitterReductionTimestamp;
			};
		} utility;
		struct {
			MIDISystemStatus status;
			union {
				UInt8 timeCode;
				UInt16 songPositionPointer;
				UInt8 songSelect;
			};
		} system;
		struct {
			MIDICVStatus status;
			UInt8 channel;
			UInt8 reserved[3];
			union {
				struct { UInt8 number; UInt8 velocity; } note;
				struct { UInt8 noteNumber; UInt8 pressure; } polyPressure;
				struct { UInt8 index; UInt8 data; } controlChange;
				UInt8 program;
				UInt8 channelPressure;
				UInt16 pitchBend;
			};
		} channelVoice1;
		struct {
			MIDISysExStatus status;
			UInt8 channel;		/* number of bytes used in data */
			UInt8 data[6];
			UInt8 reserved;
		} sysEx;
		struct {
			MIDICVStatus status;
			UInt8 channel;
			UInt8 reserved[3];
			union {
				struct { UInt8 number; MIDINoteAttribute attributeType; UInt16 velocity; UInt16 attribute; } note;
				struct { UInt8 noteNumber; UInt8 reserved; UInt32 pressure; } polyPressure;
				struct { UInt8 index; UInt8 reserved; UInt32 data; } controlChange;
				struct { MIDIProgramChangeOptions options; UInt8 program; UInt8 reserved[2]; UInt16 bank; } programChange;
				struct { UInt32 data; UInt8 reserved[2]; } channelPressure;
				struct { UInt32 data; UInt8 reserved[2]; } pitchBend;
				struct { UInt8 noteNumber; UInt8 index; UInt32 data; } perNoteController;
				struct { UInt8 bank; UInt8 index; UInt32 data; } controller;
				struct { UInt8 noteNumber; UInt8 reserved; UInt32 bend; } perNotePitchBend;
				struct { UInt8 note; MIDIPerNoteManagementOptions options; UInt8 reserved[4]; } perNoteManagement;
			};
		} channelVoice2;
		struct {
			MIDISysExStatus status;
			union {
				struct { UInt8 byteCount; UInt8 streamID; UInt8 data[13]; UInt8 reserved; } sysex8;
				struct { UInt8 mdsID; UInt8 data[14]; UInt8 reserved; } mixedDataSet;
			};
		} data128;
		struct { UInt32 words[4]; } unknown;
	};
} MIDIUniversalMessage;

typedef void (*MIDIEventVisitor)(void* context, MIDITimeStamp timeStamp, MIDIUniversalMessage message);
extern void MIDIEventListForEachEvent(const MIDIEventList* evtlist, MIDIEventVisitor visitor, void* visitorContext) API_AVAILABLE(macos(12.0));

CF_EXTERN_C_END

#endif
