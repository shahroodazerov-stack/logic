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

#ifndef __MIDIServices_h__
#define __MIDIServices_h__

#include <CoreFoundation/CoreFoundation.h>
#include <stddef.h>

CF_EXTERN_C_BEGIN

#define MIDI_REALTIME_API

/* Result codes. */
CF_ENUM(OSStatus) {
	kMIDIInvalidClient = -10830,
	kMIDIInvalidPort = -10831,
	kMIDIWrongEndpointType = -10832,
	kMIDINoConnection = -10833,
	kMIDIUnknownEndpoint = -10834,
	kMIDIUnknownProperty = -10835,
	kMIDIWrongPropertyType = -10836,
	kMIDINoCurrentSetup = -10837,
	kMIDIMessageSendErr = -10838,
	kMIDIServerStartErr = -10839,
	kMIDISetupFormatErr = -10840,
	kMIDIWrongThread = -10841,
	kMIDIObjectNotFound = -10842,
	kMIDIIDNotUnique = -10843,
	kMIDINotPermitted = -10844,
	kMIDIUnknownError = -10845
};

typedef UInt32 MIDIObjectRef;
typedef MIDIObjectRef MIDIClientRef;
typedef MIDIObjectRef MIDIPortRef;
typedef MIDIObjectRef MIDIDeviceRef;
typedef MIDIObjectRef MIDIEntityRef;
typedef MIDIObjectRef MIDIEndpointRef;

typedef UInt64 MIDITimeStamp;	/* host clock time, as returned by mach_absolute_time() */

typedef CF_ENUM(SInt32, MIDIObjectType) {
	kMIDIObjectType_Other = -1,
	kMIDIObjectType_Device = 0,
	kMIDIObjectType_Entity = 1,
	kMIDIObjectType_Source = 2,
	kMIDIObjectType_Destination = 3,
	kMIDIObjectType_ExternalDevice = 0x10 | kMIDIObjectType_Device,
	kMIDIObjectType_ExternalEntity = 0x10 | kMIDIObjectType_Entity,
	kMIDIObjectType_ExternalSource = 0x10 | kMIDIObjectType_Source,
	kMIDIObjectType_ExternalDestination = 0x10 | kMIDIObjectType_Destination
};
static const MIDIObjectType kMIDIObjectType_ExternalMask = (MIDIObjectType)0x10;

typedef SInt32 MIDIUniqueID;
CF_ENUM(MIDIUniqueID) { kMIDIInvalidUniqueID = 0 };

typedef CF_ENUM(SInt32, MIDIProtocolID) {
	kMIDIProtocol_1_0 = 1,
	kMIDIProtocol_2_0 = 2
};

/* A length-prefixed run of MIDI 1.0 bytes that share a time. A packet holds
 * whole messages, or (part of) one system-exclusive message and nothing else. */
#pragma pack(push, 4)
struct MIDIPacket {
	MIDITimeStamp timeStamp;
	UInt16 length;
	Byte data[256];
};
struct MIDIPacketList {
	UInt32 numPackets;
	struct MIDIPacket packet[1];
};
/* The Universal MIDI Packet counterparts. */
struct MIDIEventPacket {
	MIDITimeStamp timeStamp;
	UInt32 wordCount;
	UInt32 words[64];
};
struct MIDIEventList {
	MIDIProtocolID protocol;
	UInt32 numPackets;
	struct MIDIEventPacket packet[1];
};
#pragma pack(pop)
typedef struct MIDIPacket MIDIPacket;
typedef struct MIDIPacketList MIDIPacketList;
typedef struct MIDIEventPacket MIDIEventPacket;
typedef struct MIDIEventList MIDIEventList;

typedef CF_ENUM(SInt32, MIDINotificationMessageID) {
	kMIDIMsgSetupChanged = 1,
	kMIDIMsgObjectAdded = 2,
	kMIDIMsgObjectRemoved = 3,
	kMIDIMsgPropertyChanged = 4,
	kMIDIMsgThruConnectionsChanged = 5,
	kMIDIMsgSerialPortOwnerChanged = 6,
	kMIDIMsgIOError = 7,
	kMIDIMsgInternalStart = 0x1000
};

struct MIDINotification {
	MIDINotificationMessageID messageID;
	UInt32 messageSize;
};
typedef struct MIDINotification MIDINotification;

struct MIDIObjectAddRemoveNotification {
	MIDINotificationMessageID messageID;
	UInt32 messageSize;
	MIDIObjectRef parent;
	MIDIObjectType parentType;
	MIDIObjectRef child;
	MIDIObjectType childType;
};
typedef struct MIDIObjectAddRemoveNotification MIDIObjectAddRemoveNotification;

struct MIDIObjectPropertyChangeNotification {
	MIDINotificationMessageID messageID;
	UInt32 messageSize;
	MIDIObjectRef object;
	MIDIObjectType objectType;
	CFStringRef propertyName;
};
typedef struct MIDIObjectPropertyChangeNotification MIDIObjectPropertyChangeNotification;

struct MIDIIOErrorNotification {
	MIDINotificationMessageID messageID;
	UInt32 messageSize;
	MIDIDeviceRef driverDevice;
	OSStatus errorCode;
};
typedef struct MIDIIOErrorNotification MIDIIOErrorNotification;

typedef void (*MIDINotifyProc)(const MIDINotification* message, void* refCon);
typedef void (*MIDIReadProc)(const MIDIPacketList* pktlist, void* readProcRefCon, void* srcConnRefCon);
#ifdef __BLOCKS__
typedef void (^MIDINotifyBlock)(const MIDINotification* message);
typedef void (^MIDIReadBlock)(const MIDIPacketList* pktlist, void* srcConnRefCon);
typedef void (^MIDIReceiveBlock)(const MIDIEventList* evtlist, void* srcConnRefCon);
#endif

struct MIDISysexSendRequest;
struct MIDISysexSendRequestUMP;
typedef void (*MIDICompletionProc)(struct MIDISysexSendRequest* request);
typedef void (*MIDICompletionProcUMP)(struct MIDISysexSendRequestUMP* request);

struct MIDISysexSendRequest {
	MIDIEndpointRef destination;
	const Byte* data;
	UInt32 bytesToSend;
	Boolean complete;
	Byte reserved[3];
	MIDICompletionProc completionProc;
	void* completionRefCon;
};
typedef struct MIDISysexSendRequest MIDISysexSendRequest;

struct MIDISysexSendRequestUMP {
	MIDIEndpointRef destination;
	UInt32* words;
	UInt32 wordsToSend;
	Boolean complete;
	MIDICompletionProcUMP completionProc;
	void* completionRefCon;
};
typedef struct MIDISysexSendRequestUMP MIDISysexSendRequestUMP;

/* Property names. */
extern const CFStringRef kMIDIPropertyName API_AVAILABLE(macos(10.0));
extern const CFStringRef kMIDIPropertyManufacturer API_AVAILABLE(macos(10.0));
extern const CFStringRef kMIDIPropertyModel API_AVAILABLE(macos(10.0));
extern const CFStringRef kMIDIPropertyUniqueID API_AVAILABLE(macos(10.0));
extern const CFStringRef kMIDIPropertyDeviceID API_AVAILABLE(macos(10.0));
extern const CFStringRef kMIDIPropertyReceiveChannels API_AVAILABLE(macos(10.0));
extern const CFStringRef kMIDIPropertyTransmitChannels API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyMaxSysExSpeed API_AVAILABLE(macos(10.0));
extern const CFStringRef kMIDIPropertyAdvanceScheduleTimeMuSec API_AVAILABLE(macos(10.0));
extern const CFStringRef kMIDIPropertyIsEmbeddedEntity API_AVAILABLE(macos(10.1));
extern const CFStringRef kMIDIPropertyIsBroadcast API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertySingleRealtimeEntity API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyConnectionUniqueID API_AVAILABLE(macos(10.1));
extern const CFStringRef kMIDIPropertyOffline API_AVAILABLE(macos(10.1));
extern const CFStringRef kMIDIPropertyPrivate API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyDriverOwner API_AVAILABLE(macos(10.1));
extern const CFStringRef kMIDIPropertyFactoryPatchNameFile API_AVAILABLE(macos(10.1));
extern const CFStringRef kMIDIPropertyUserPatchNameFile API_AVAILABLE(macos(10.1));
extern const CFStringRef kMIDIPropertyNameConfiguration API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyNameConfigurationDictionary API_AVAILABLE(macos(10.15));
extern const CFStringRef kMIDIPropertyImage API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyDriverVersion API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertySupportsGeneralMIDI API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertySupportsMMC API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyCanRoute API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyReceivesClock API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyReceivesMTC API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyReceivesNotes API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyReceivesProgramChanges API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyReceivesBankSelectMSB API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyReceivesBankSelectLSB API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyTransmitsClock API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyTransmitsMTC API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyTransmitsNotes API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyTransmitsProgramChanges API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyTransmitsBankSelectMSB API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyTransmitsBankSelectLSB API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyPanDisruptsStereo API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyIsSampler API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyIsDrumMachine API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyIsMixer API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyIsEffectUnit API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyMaxReceiveChannels API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyMaxTransmitChannels API_AVAILABLE(macos(10.2));
extern const CFStringRef kMIDIPropertyDriverDeviceEditorApp API_AVAILABLE(macos(10.3));
extern const CFStringRef kMIDIPropertySupportsShowControl API_AVAILABLE(macos(10.4));
extern const CFStringRef kMIDIPropertyDisplayName API_AVAILABLE(macos(10.4));
extern const CFStringRef kMIDIPropertyProtocolID API_AVAILABLE(macos(11.0));
extern const CFStringRef kMIDIPropertyUMPActiveGroupBitmap API_AVAILABLE(macos(14.0));
extern const CFStringRef kMIDIPropertyUMPCanTransmitGroupless API_AVAILABLE(macos(14.0));
extern const CFStringRef kMIDIPropertyUMPEnabled API_AVAILABLE(macos(15.0));
extern const CFStringRef kMIDIPropertyAssociatedEndpoint API_AVAILABLE(macos(15.0));

/* Clients */
#ifdef __BLOCKS__
extern OSStatus MIDIClientCreateWithBlock(CFStringRef name, MIDIClientRef* outClient, MIDINotifyBlock notifyBlock) API_AVAILABLE(macos(10.11));
#endif
extern OSStatus MIDIClientCreate(CFStringRef name, MIDINotifyProc notifyProc, void* notifyRefCon, MIDIClientRef* outClient) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIClientDispose(MIDIClientRef client) API_AVAILABLE(macos(10.0));

/* Ports */
#ifdef __BLOCKS__
extern OSStatus MIDIInputPortCreateWithProtocol(MIDIClientRef client, CFStringRef portName, MIDIProtocolID protocol, MIDIPortRef* outPort, MIDIReceiveBlock receiveBlock) API_AVAILABLE(macos(11.0));
extern OSStatus MIDIInputPortCreateWithBlock(MIDIClientRef client, CFStringRef portName, MIDIPortRef* outPort, MIDIReadBlock readBlock) API_AVAILABLE(macos(10.11));
#endif
extern OSStatus MIDIInputPortCreate(MIDIClientRef client, CFStringRef portName, MIDIReadProc readProc, void* refCon, MIDIPortRef* outPort) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIOutputPortCreate(MIDIClientRef client, CFStringRef portName, MIDIPortRef* outPort) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIPortDispose(MIDIPortRef port) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIPortConnectSource(MIDIPortRef port, MIDIEndpointRef source, void* connRefCon) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIPortDisconnectSource(MIDIPortRef port, MIDIEndpointRef source) API_AVAILABLE(macos(10.0));

/* Devices */
extern ItemCount MIDIGetNumberOfDevices(void) API_AVAILABLE(macos(10.0));
extern MIDIDeviceRef MIDIGetDevice(ItemCount deviceIndex0) API_AVAILABLE(macos(10.0));
extern ItemCount MIDIDeviceGetNumberOfEntities(MIDIDeviceRef device) API_AVAILABLE(macos(10.0));
extern MIDIEntityRef MIDIDeviceGetEntity(MIDIDeviceRef device, ItemCount entityIndex0) API_AVAILABLE(macos(10.0));
extern ItemCount MIDIGetNumberOfExternalDevices(void) API_AVAILABLE(macos(10.1));
extern MIDIDeviceRef MIDIGetExternalDevice(ItemCount deviceIndex0) API_AVAILABLE(macos(10.1));

/* Entities */
extern ItemCount MIDIEntityGetNumberOfSources(MIDIEntityRef entity) API_AVAILABLE(macos(10.0));
extern MIDIEndpointRef MIDIEntityGetSource(MIDIEntityRef entity, ItemCount sourceIndex0) API_AVAILABLE(macos(10.0));
extern ItemCount MIDIEntityGetNumberOfDestinations(MIDIEntityRef entity) API_AVAILABLE(macos(10.0));
extern MIDIEndpointRef MIDIEntityGetDestination(MIDIEntityRef entity, ItemCount destIndex0) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIEntityGetDevice(MIDIEntityRef inEntity, MIDIDeviceRef* outDevice) API_AVAILABLE(macos(10.2));

/* Endpoints */
extern ItemCount MIDIGetNumberOfSources(void) API_AVAILABLE(macos(10.0));
extern MIDIEndpointRef MIDIGetSource(ItemCount sourceIndex0) API_AVAILABLE(macos(10.0));
extern ItemCount MIDIGetNumberOfDestinations(void) API_AVAILABLE(macos(10.0));
extern MIDIEndpointRef MIDIGetDestination(ItemCount destIndex0) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIEndpointGetEntity(MIDIEndpointRef inEndpoint, MIDIEntityRef* outEntity) API_AVAILABLE(macos(10.2));
#ifdef __BLOCKS__
extern OSStatus MIDIDestinationCreateWithProtocol(MIDIClientRef client, CFStringRef name, MIDIProtocolID protocol, MIDIEndpointRef* outDest, MIDIReceiveBlock readBlock) API_AVAILABLE(macos(11.0));
extern OSStatus MIDIDestinationCreateWithBlock(MIDIClientRef client, CFStringRef name, MIDIEndpointRef* outDest, MIDIReadBlock readBlock) API_AVAILABLE(macos(10.11));
#endif
extern OSStatus MIDIDestinationCreate(MIDIClientRef client, CFStringRef name, MIDIReadProc readProc, void* refCon, MIDIEndpointRef* outDest) API_AVAILABLE(macos(10.0));
extern OSStatus MIDISourceCreateWithProtocol(MIDIClientRef client, CFStringRef name, MIDIProtocolID protocol, MIDIEndpointRef* outSrc) API_AVAILABLE(macos(11.0));
extern OSStatus MIDISourceCreate(MIDIClientRef client, CFStringRef name, MIDIEndpointRef* outSrc) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIEndpointDispose(MIDIEndpointRef endpt) API_AVAILABLE(macos(10.0));

/* Objects and their properties */
extern OSStatus MIDIObjectGetIntegerProperty(MIDIObjectRef obj, CFStringRef propertyID, SInt32* outValue) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIObjectSetIntegerProperty(MIDIObjectRef obj, CFStringRef propertyID, SInt32 value) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIObjectGetStringProperty(MIDIObjectRef obj, CFStringRef propertyID, CFStringRef* str) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIObjectSetStringProperty(MIDIObjectRef obj, CFStringRef propertyID, CFStringRef str) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIObjectGetDataProperty(MIDIObjectRef obj, CFStringRef propertyID, CFDataRef* outData) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIObjectSetDataProperty(MIDIObjectRef obj, CFStringRef propertyID, CFDataRef data) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIObjectGetDictionaryProperty(MIDIObjectRef obj, CFStringRef propertyID, CFDictionaryRef* outDict) API_AVAILABLE(macos(10.2));
extern OSStatus MIDIObjectSetDictionaryProperty(MIDIObjectRef obj, CFStringRef propertyID, CFDictionaryRef dict) API_AVAILABLE(macos(10.2));
extern OSStatus MIDIObjectGetProperties(MIDIObjectRef obj, CFPropertyListRef* outProperties, Boolean deep) API_AVAILABLE(macos(10.1));
extern OSStatus MIDIObjectRemoveProperty(MIDIObjectRef obj, CFStringRef propertyID) API_AVAILABLE(macos(10.2));
extern OSStatus MIDIObjectFindByUniqueID(MIDIUniqueID inUniqueID, MIDIObjectRef* outObject, MIDIObjectType* outObjectType) API_AVAILABLE(macos(10.2));

/* MIDI I/O */
extern OSStatus MIDISendEventList(MIDIPortRef port, MIDIEndpointRef dest, const MIDIEventList* evtlist) API_AVAILABLE(macos(11.0));
extern OSStatus MIDISend(MIDIPortRef port, MIDIEndpointRef dest, const MIDIPacketList* pktlist) API_AVAILABLE(macos(10.0));
extern OSStatus MIDISendSysex(MIDISysexSendRequest* request) API_AVAILABLE(macos(10.0));
extern OSStatus MIDISendUMPSysex(MIDISysexSendRequestUMP* umpRequest) API_AVAILABLE(macos(14.0));
extern OSStatus MIDISendUMPSysex8(MIDISysexSendRequestUMP* umpRequest) API_AVAILABLE(macos(14.0));
extern OSStatus MIDIEventPacketSysexBytesForGroup(const MIDIEventPacket* pkt, UInt8 groupIndex, CFDataRef* outData) API_AVAILABLE(macos(14.0));
extern OSStatus MIDIReceivedEventList(MIDIEndpointRef src, const MIDIEventList* evtlist) API_AVAILABLE(macos(11.0));
extern OSStatus MIDIReceived(MIDIEndpointRef src, const MIDIPacketList* pktlist) API_AVAILABLE(macos(10.0));
extern OSStatus MIDIFlushOutput(MIDIEndpointRef dest) API_AVAILABLE(macos(10.1));
extern OSStatus MIDIRestart(void) API_AVAILABLE(macos(10.1));

/* Packet lists */
CF_INLINE MIDIPacket* MIDIPacketNext(const MIDIPacket* pkt)
{
#if TARGET_CPU_ARM || TARGET_CPU_ARM64
	/* Packets are word-aligned on ARM only. */
	return (MIDIPacket*)(((uintptr_t)(&pkt->data[pkt->length]) + 3) & ~(uintptr_t)3);
#else
	return (MIDIPacket*)&pkt->data[pkt->length];
#endif
}
CF_INLINE MIDIEventPacket* MIDIEventPacketNext(const MIDIEventPacket* pkt)
{
	return (MIDIEventPacket*)&pkt->words[pkt->wordCount];
}
extern MIDIPacket* MIDIPacketListInit(MIDIPacketList* pktlist) API_AVAILABLE(macos(10.0));
extern MIDIPacket* MIDIPacketListAdd(MIDIPacketList* pktlist, ByteCount listSize, MIDIPacket* curPacket, MIDITimeStamp time, ByteCount nData, const Byte* data) API_AVAILABLE(macos(10.0));
extern MIDIEventPacket* MIDIEventListInit(MIDIEventList* evtlist, MIDIProtocolID protocol) API_AVAILABLE(macos(11.0));
extern MIDIEventPacket* MIDIEventListAdd(MIDIEventList* evtlist, ByteCount listSize, MIDIEventPacket* curPacket, MIDITimeStamp time, ByteCount wordCount, const UInt32* words) API_AVAILABLE(macos(11.0));

CF_EXTERN_C_END

#endif
