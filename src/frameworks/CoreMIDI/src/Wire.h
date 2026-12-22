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

#ifndef COREMIDI_WIRE_H
#define COREMIDI_WIRE_H
#include <CarbonCore/MacErrors.h>
#include <CoreFoundation/CoreFoundation.h>
#include <stdint.h>

// The private protocol between the framework and midiserver.
//
// A process asks the Mach service for the server's socket, which starts the
// server on demand, and opens two stream connections to it. The first carries
// requests in order, some of them answered; the second carries MIDI and
// notifications to the client. Closing them releases everything the process
// owned.

#define kMIDIServerName "org.darlinghq.midiserver"
#define kMIDIServerSocket "/private/var/run/midiserver.socket"

enum : uint32_t { kMaxMessage = 16 << 20 };

struct WireMessage
{
	uint32_t size;		// of the message including this header
	uint32_t op;		// request: Op; reply: OSStatus; event: Event
	uint32_t id;
	int32_t a, b, c;
	// followed by the payload
};

enum Op : uint32_t
{
	// The first message on a connection. Events: id = the session.
	kOpHello = 1,		// reply id = session
	kOpAttachEvents,	// id = session; no reply
	// No reply:
	kOpSend,			// id = port, a = destination, b = ListFormat; payload = list
	kOpReceived,		// id = source, b = ListFormat; payload = list
	kFirstAnsweredOp,
	kOpClientCreate = kFirstAnsweredOp,
	kOpClientDispose,
	kOpInputPortCreate,	// id = client
	kOpOutputPortCreate,// id = client
	kOpPortDispose,
	kOpConnect,			// id = port, a = source
	kOpDisconnect,		// id = port, a = source
	kOpEndpointCreate,	// id = client, a = MIDIObjectType, b = protocol; payload = name
	kOpEndpointDispose,
	kOpCount,			// id = parent or 0, a = child MIDIObjectType
	kOpGetChild,		// id = parent or 0, a = child MIDIObjectType, b = index
	kOpGetParent,
	kOpGetType,
	kOpGetProperty,		// payload = name
	kOpSetProperty,		// payload = [name, value]
	kOpRemoveProperty,	// payload = name
	kOpGetProperties,	// a = deep
	kOpFind,			// a = unique ID
	kOpFlush,			// id = destination or 0
	kOpRestart,
	kOpDeviceCreate,	// payload = property dictionary
	kOpDeviceDispose,
	kOpDeviceInstall,
	kOpDeviceRemove,
	kOpEntityCreate,	// id = device, a = sources, b = destinations, c = protocol; payload = property dictionary
	kOpEntityRemove,	// id = device, a = entity
	kOpEntityResize,	// id = entity, a = sources, b = destinations
	kOpThruCreate,		// payload = [parameters] or [parameters, owner]
	kOpThruDispose,
	kOpThruGet,
	kOpThruSet,			// payload = parameters
	kOpThruFind,		// payload = owner; reply = data with an array of references
	kOpSetupGet,		// reply = array of devices
	kOpSetupInstall,	// payload = array of devices
};

enum Event : uint32_t
{
	kEventMIDI = 1,		// id = port or virtual destination, a = source or 0, b = ListFormat, c = sending port; payload = list
	kEventNotification,	// id = MIDINotificationMessageID, a = object, b = its type, c = parent; payload = property name
};

#endif
