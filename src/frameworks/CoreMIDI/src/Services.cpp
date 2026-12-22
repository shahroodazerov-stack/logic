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
#include <Block.h>
#include <CoreMIDI/MIDIDriver.h>
#include <cstring>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <set>
#include <unistd.h>
#include <vector>

// An input port or a virtual destination of this process.
struct Receiver
{
	MIDIClientRef client = 0;
	MIDIReadProc proc = nullptr;
	void* refCon = nullptr;
	MIDIReadBlock readBlock = nullptr;
	MIDIReceiveBlock receiveBlock = nullptr;
	MIDIProtocolID protocol = kMIDIProtocol_1_0;
	std::map<MIDIEndpointRef, void*> connections;
	std::map<uint32_t, StreamConverter> streams;	// used by the receiving thread only

	~Receiver()
	{
		if (readBlock)
			Block_release(readBlock);
		if (receiveBlock)
			Block_release(receiveBlock);
	}
};

struct Notification
{
	MIDINotificationMessageID message;
	MIDIObjectRef object, parent;
	MIDIObjectType type;
	CFStringRef property;
};

struct Client
{
	MIDINotifyProc proc = nullptr;
	void* refCon = nullptr;
	MIDINotifyBlock block = nullptr;
	dispatch_queue_t queue = nullptr;	// for the block
	CFRunLoopRef runLoop = nullptr;		// for the proc
	CFRunLoopSourceRef source = nullptr;
	std::mutex lock;
	std::deque<Notification> pending;
	bool disposed = false;

	~Client()
	{
		for (auto& n : pending)
			if (n.property)
				CFRelease(n.property);
		if (block)
			Block_release(block);
		if (queue)
			dispatch_release(queue);
		if (source)
			CFRelease(source);
		if (runLoop)
			CFRelease(runLoop);
	}
};

struct Known { SInt32 type; bool mine; };

static struct State
{
	std::mutex lock;
	std::condition_variable idle;
	std::map<uint32_t, std::shared_ptr<Receiver>> receivers;
	std::map<uint32_t, std::shared_ptr<Client>> clients;
	std::map<uint32_t, MIDIClientRef> outputs;		// output ports
	std::map<uint32_t, Known> known;				// objects whose type has been asked for
	std::map<uint32_t, std::pair<void*, void*>> refCons;
	uint32_t calling = 0;							// receiver whose callback is running
	pthread_t receiveThread = nullptr;
}& state = *new State;

// ---------------------------------------------------------------- events

static void deliverNotifications(const std::shared_ptr<Client>& c)
{
	for (;;)
	{
		Notification n;
		{
			std::lock_guard<std::mutex> l(c->lock);
			if (c->pending.empty() || c->disposed)
				return;
			n = c->pending.front();
			c->pending.pop_front();
		}
		union
		{
			MIDINotification plain;
			MIDIObjectAddRemoveNotification object;
			MIDIObjectPropertyChangeNotification property;
		} u = {};
		u.plain = { n.message, sizeof(MIDINotification) };
		if (n.message == kMIDIMsgObjectAdded || n.message == kMIDIMsgObjectRemoved)
		{
			MIDIObjectType parentType = kMIDIObjectType_Other;
			if (n.parent)
				parentType = MIDIObjectType((n.type & 0x10) | ((n.type & 0xF) >= kMIDIObjectType_Source ? kMIDIObjectType_Entity : kMIDIObjectType_Device));
			u.object = { n.message, sizeof(u.object), n.parent, parentType, n.object, n.type };
		}
		else if (n.message == kMIDIMsgPropertyChanged)
			u.property = { n.message, sizeof(u.property), n.object, n.type, n.property };
		if (c->block)
			c->block(&u.plain);
		else
			c->proc(&u.plain, c->refCon);
		if (n.property)
			CFRelease(n.property);
	}
}

static void notificationEvent(const WireMessage& m, const void* payload, size_t size)
{
	std::vector<std::shared_ptr<Client>> clients;
	{
		std::lock_guard<std::mutex> l(state.lock);
		if (m.id == kMIDIMsgObjectRemoved)
		{
			state.known.erase(m.a);
			state.refCons.erase(m.a);
			for (auto& r : state.receivers)
				r.second->connections.erase(m.a);
		}
		for (auto& c : state.clients)
			clients.push_back(c.second);
	}
	for (auto& c : clients)
	{
		Notification n = { MIDINotificationMessageID(m.id), MIDIObjectRef(m.a), MIDIObjectRef(m.c), MIDIObjectType(m.b), nullptr };
		if (size)
			n.property = CFStringCreateWithBytes(nullptr, static_cast<const UInt8*>(payload), size, kCFStringEncodingUTF8, false);
		{
			std::lock_guard<std::mutex> l(c->lock);
			c->pending.push_back(n);
		}
		if (c->block)
		{
			const std::shared_ptr<Client> kept = c;	// blocks capture references as such
			dispatch_async(c->queue, ^{ deliverNotifications(kept); });
		}
		else
		{
			CFRunLoopSourceSignal(c->source);
			CFRunLoopWakeUp(c->runLoop);
		}
	}
}

static void callReceiver(Receiver& r, ListFormat format, const void* list, void* connRefCon)
{
	if (r.proc)
		r.proc(static_cast<const MIDIPacketList*>(list), r.refCon, connRefCon);
	else if (r.readBlock)
		r.readBlock(static_cast<const MIDIPacketList*>(list), connRefCon);
	else if (r.receiveBlock)
		r.receiveBlock(static_cast<const MIDIEventList*>(list), connRefCon);
}

void midiEvent(const WireMessage& m, const void* payload, size_t size)
{
	if (m.op == kEventNotification)
		return notificationEvent(m, payload, size);
	if (m.op != kEventMIDI)
		return;
	std::shared_ptr<Receiver> r;
	void* connRefCon = nullptr;
	{
		std::lock_guard<std::mutex> l(state.lock);
		auto it = state.receivers.find(m.id);
		if (it == state.receivers.end())
			return;
		r = it->second;
		if (m.a)
		{
			auto c = r->connections.find(m.a);
			if (c == r->connections.end())
				return;		// disconnected in the meantime
			connRefCon = c->second;
		}
		state.calling = m.id;
		state.receiveThread = pthread_self();
	}
	const ListFormat from = m.b ? kEvents : kBytes, to = r->receiveBlock ? kEvents : kBytes;
	if (from == kBytes && to == kBytes)
		callReceiver(*r, to, payload, connRefCon);
	else
		r->streams[m.a ? m.a : m.c].convert(from, payload, to, r->protocol, [&](const void* list, size_t) { callReceiver(*r, to, list, connRefCon); });
	std::lock_guard<std::mutex> l(state.lock);
	state.calling = 0;
	state.idle.notify_all();
}

// Forgets a receiver. Its callback is normally not running any more afterwards;
// the wait is bounded because that callback may itself be waiting for a lock
// the caller holds.
static void removeReceiver(uint32_t id, std::unique_lock<std::mutex>& l)
{
	auto it = state.receivers.find(id);
	if (it == state.receivers.end())
		return;
	std::shared_ptr<Receiver> r = it->second;
	state.receivers.erase(it);
	if (state.calling == id && !pthread_equal(state.receiveThread, pthread_self()))
		state.idle.wait_for(l, std::chrono::milliseconds(100), [&] { return state.calling != id; });
	l.unlock();
	r.reset();
	l.lock();
}

// ---------------------------------------------------------------- clients

static OSStatus createClient(std::shared_ptr<Client> c, MIDIClientRef* outClient)
{
	if (!outClient)
		return paramErr;
	Reply r;
	if (const OSStatus e = midiCall(r, kOpClientCreate))
		return e;
	if (c->proc || c->block)
	{
		if (c->proc)
		{
			c->runLoop = static_cast<CFRunLoopRef>(const_cast<void*>(CFRetain(CFRunLoopGetCurrent())));
			CFRunLoopSourceContext context = {};
			context.info = new std::shared_ptr<Client>(c);
			context.perform = [](void* info) { deliverNotifications(std::shared_ptr<Client>(*static_cast<std::shared_ptr<Client>*>(info))); };
			context.release = [](const void* info) { delete static_cast<const std::shared_ptr<Client>*>(info); };
			c->source = CFRunLoopSourceCreate(nullptr, 0, &context);
			CFRunLoopAddSource(c->runLoop, c->source, kCFRunLoopCommonModes);
		}
		else
			c->queue = dispatch_queue_create("com.apple.coremidi.notifications", nullptr);
		std::lock_guard<std::mutex> l(state.lock);
		state.clients[r.m.id] = c;
	}
	*outClient = r.m.id;
	return noErr;
}

OSStatus MIDIClientCreate(CFStringRef name, MIDINotifyProc notifyProc, void* notifyRefCon, MIDIClientRef* outClient)
{
	auto c = std::make_shared<Client>();
	c->proc = notifyProc;
	c->refCon = notifyRefCon;
	return createClient(c, outClient);
}

OSStatus MIDIClientCreateWithBlock(CFStringRef name, MIDIClientRef* outClient, MIDINotifyBlock notifyBlock)
{
	auto c = std::make_shared<Client>();
	c->block = Block_copy(notifyBlock);
	return createClient(c, outClient);
}

OSStatus MIDIClientDispose(MIDIClientRef client)
{
	if (const OSStatus e = midiCall(kOpClientDispose, client))
		return e;
	std::shared_ptr<Client> c;
	std::unique_lock<std::mutex> l(state.lock);
	auto it = state.clients.find(client);
	if (it != state.clients.end())
	{
		c = it->second;
		state.clients.erase(it);
	}
	std::vector<uint32_t> owned;
	for (auto& r : state.receivers)
		if (r.second->client == client)
			owned.push_back(r.first);
	for (uint32_t id : owned)
		removeReceiver(id, l);
	std::erase_if(state.outputs, [&](auto& o) { return o.second == client; });
	l.unlock();
	if (c)
	{
		{
			std::lock_guard<std::mutex> cl(c->lock);
			c->disposed = true;
		}
		if (c->source)
			CFRunLoopSourceInvalidate(c->source);
	}
	return noErr;
}

// ---------------------------------------------------------------- ports

static OSStatus createReceiver(uint32_t op, MIDIClientRef client, CFStringRef name, MIDIProtocolID protocol, std::shared_ptr<Receiver> r, MIDIObjectRef* out)
{
	if (!out || (!r->proc && !r->readBlock && !r->receiveBlock))
		return paramErr;
	if (protocol != kMIDIProtocol_1_0 && protocol != kMIDIProtocol_2_0)
		return paramErr;
	r->client = client;
	r->protocol = protocol;
	Reply reply;
	// Held so that no event for the new object can arrive before it is known.
	std::unique_lock<std::mutex> l(state.lock);
	const OSStatus e = op == kOpInputPortCreate ? midiCall(reply, op, client) : midiCallString(reply, op, client, kMIDIObjectType_Destination, protocol, name);
	if (e)
		return e;
	state.receivers[reply.m.id] = r;
	*out = reply.m.id;
	return noErr;
}

static std::shared_ptr<Receiver> receiver(MIDIReadProc proc, void* refCon, MIDIReadBlock readBlock, MIDIReceiveBlock receiveBlock)
{
	auto r = std::make_shared<Receiver>();
	r->proc = proc;
	r->refCon = refCon;
	r->readBlock = Block_copy(readBlock);
	r->receiveBlock = Block_copy(receiveBlock);
	return r;
}

OSStatus MIDIInputPortCreate(MIDIClientRef client, CFStringRef portName, MIDIReadProc readProc, void* refCon, MIDIPortRef* outPort)
{
	return createReceiver(kOpInputPortCreate, client, portName, kMIDIProtocol_1_0, receiver(readProc, refCon, nullptr, nullptr), outPort);
}

OSStatus MIDIInputPortCreateWithBlock(MIDIClientRef client, CFStringRef portName, MIDIPortRef* outPort, MIDIReadBlock readBlock)
{
	return createReceiver(kOpInputPortCreate, client, portName, kMIDIProtocol_1_0, receiver(nullptr, nullptr, readBlock, nullptr), outPort);
}

OSStatus MIDIInputPortCreateWithProtocol(MIDIClientRef client, CFStringRef portName, MIDIProtocolID protocol, MIDIPortRef* outPort, MIDIReceiveBlock receiveBlock)
{
	return createReceiver(kOpInputPortCreate, client, portName, protocol, receiver(nullptr, nullptr, nullptr, receiveBlock), outPort);
}

OSStatus MIDIDestinationCreate(MIDIClientRef client, CFStringRef name, MIDIReadProc readProc, void* refCon, MIDIEndpointRef* outDest)
{
	return createReceiver(kOpEndpointCreate, client, name, kMIDIProtocol_1_0, receiver(readProc, refCon, nullptr, nullptr), outDest);
}

OSStatus MIDIDestinationCreateWithBlock(MIDIClientRef client, CFStringRef name, MIDIEndpointRef* outDest, MIDIReadBlock readBlock)
{
	return createReceiver(kOpEndpointCreate, client, name, kMIDIProtocol_1_0, receiver(nullptr, nullptr, readBlock, nullptr), outDest);
}

OSStatus MIDIDestinationCreateWithProtocol(MIDIClientRef client, CFStringRef name, MIDIProtocolID protocol, MIDIEndpointRef* outDest, MIDIReceiveBlock readBlock)
{
	return createReceiver(kOpEndpointCreate, client, name, protocol, receiver(nullptr, nullptr, nullptr, readBlock), outDest);
}

OSStatus MIDIOutputPortCreate(MIDIClientRef client, CFStringRef portName, MIDIPortRef* outPort)
{
	if (!outPort)
		return paramErr;
	Reply r;
	if (const OSStatus e = midiCall(r, kOpOutputPortCreate, client))
		return e;
	std::lock_guard<std::mutex> l(state.lock);
	state.outputs[r.m.id] = client;
	*outPort = r.m.id;
	return noErr;
}

OSStatus MIDIPortDispose(MIDIPortRef port)
{
	if (const OSStatus e = midiCall(kOpPortDispose, port))
		return e;
	std::unique_lock<std::mutex> l(state.lock);
	state.outputs.erase(port);
	removeReceiver(port, l);
	return noErr;
}

OSStatus MIDIPortConnectSource(MIDIPortRef port, MIDIEndpointRef source, void* connRefCon)
{
	// Held so that the first events find the connection.
	std::lock_guard<std::mutex> l(state.lock);
	const OSStatus e = midiCall(kOpConnect, port, source);
	auto it = state.receivers.find(port);
	if (!e && it != state.receivers.end())
		it->second->connections[source] = connRefCon;
	return e;
}

OSStatus MIDIPortDisconnectSource(MIDIPortRef port, MIDIEndpointRef source)
{
	const OSStatus e = midiCall(kOpDisconnect, port, source);
	std::lock_guard<std::mutex> l(state.lock);
	auto it = state.receivers.find(port);
	if (!e && it != state.receivers.end())
		it->second->connections.erase(source);
	return e;
}

OSStatus MIDISourceCreateWithProtocol(MIDIClientRef client, CFStringRef name, MIDIProtocolID protocol, MIDIEndpointRef* outSrc)
{
	if (!outSrc || (protocol != kMIDIProtocol_1_0 && protocol != kMIDIProtocol_2_0))
		return paramErr;
	Reply r;
	const OSStatus e = midiCallString(r, kOpEndpointCreate, client, kMIDIObjectType_Source, protocol, name);
	if (!e)
		*outSrc = r.m.id;
	return e;
}

OSStatus MIDISourceCreate(MIDIClientRef client, CFStringRef name, MIDIEndpointRef* outSrc)
{
	return MIDISourceCreateWithProtocol(client, name, kMIDIProtocol_1_0, outSrc);
}

OSStatus MIDIEndpointDispose(MIDIEndpointRef endpt)
{
	if (const OSStatus e = midiCall(kOpEndpointDispose, endpt))
		return e;
	std::unique_lock<std::mutex> l(state.lock);
	state.known.erase(endpt);
	removeReceiver(endpt, l);
	return noErr;
}

// ---------------------------------------------------------------- devices, entities, endpoints

static ItemCount count(MIDIObjectRef parent, MIDIObjectType type)
{
	Reply r;
	return midiCall(r, kOpCount, parent, type) ? 0 : r.m.a;
}

static MIDIObjectRef child(MIDIObjectRef parent, MIDIObjectType type, ItemCount index)
{
	Reply r;
	return index > INT32_MAX || midiCall(r, kOpGetChild, parent, type, int32_t(index)) ? 0 : r.m.id;
}

ItemCount MIDIGetNumberOfDevices(void) { return count(0, kMIDIObjectType_Device); }
MIDIDeviceRef MIDIGetDevice(ItemCount i) { return child(0, kMIDIObjectType_Device, i); }
ItemCount MIDIGetNumberOfExternalDevices(void) { return count(0, kMIDIObjectType_ExternalDevice); }
MIDIDeviceRef MIDIGetExternalDevice(ItemCount i) { return child(0, kMIDIObjectType_ExternalDevice, i); }
ItemCount MIDIGetNumberOfSources(void) { return count(0, kMIDIObjectType_Source); }
MIDIEndpointRef MIDIGetSource(ItemCount i) { return child(0, kMIDIObjectType_Source, i); }
ItemCount MIDIGetNumberOfDestinations(void) { return count(0, kMIDIObjectType_Destination); }
MIDIEndpointRef MIDIGetDestination(ItemCount i) { return child(0, kMIDIObjectType_Destination, i); }
ItemCount MIDIDeviceGetNumberOfEntities(MIDIDeviceRef d) { return d ? count(d, kMIDIObjectType_Entity) : 0; }
MIDIEntityRef MIDIDeviceGetEntity(MIDIDeviceRef d, ItemCount i) { return d ? child(d, kMIDIObjectType_Entity, i) : 0; }
ItemCount MIDIEntityGetNumberOfSources(MIDIEntityRef e) { return e ? count(e, kMIDIObjectType_Source) : 0; }
MIDIEndpointRef MIDIEntityGetSource(MIDIEntityRef e, ItemCount i) { return e ? child(e, kMIDIObjectType_Source, i) : 0; }
ItemCount MIDIEntityGetNumberOfDestinations(MIDIEntityRef e) { return e ? count(e, kMIDIObjectType_Destination) : 0; }
MIDIEndpointRef MIDIEntityGetDestination(MIDIEntityRef e, ItemCount i) { return e ? child(e, kMIDIObjectType_Destination, i) : 0; }

OSStatus MIDIEntityGetDevice(MIDIEntityRef inEntity, MIDIDeviceRef* outDevice)
{
	if (!outDevice)
		return paramErr;
	*outDevice = 0;
	Reply r;
	if (const OSStatus e = midiCall(r, kOpGetParent, inEntity))
		return e;
	if ((r.m.a & ~0x10) != kMIDIObjectType_Entity)
		return kMIDIObjectNotFound;
	*outDevice = r.m.id;
	return noErr;
}

OSStatus MIDIEndpointGetEntity(MIDIEndpointRef inEndpoint, MIDIEntityRef* outEntity)
{
	if (!outEntity)
		return paramErr;
	*outEntity = 0;
	Reply r;
	const OSStatus e = midiCall(r, kOpGetParent, inEndpoint);
	if (e == kMIDIObjectNotFound || (!e && (r.m.a & ~0x10) < kMIDIObjectType_Source))
		return kMIDIUnknownEndpoint;
	if (!e)
		*outEntity = r.m.id;
	return e;	// a virtual endpoint has no entity
}

// ---------------------------------------------------------------- properties

static OSStatus getProperty(MIDIObjectRef obj, CFStringRef name, CFTypeID type, CFTypeRef* out)
{
	if (!name || !out)
		return paramErr;
	*out = nullptr;
	Reply r;
	if (const OSStatus e = midiCallString(r, kOpGetProperty, obj, 0, 0, name))
		return e;
	CFPropertyListRef p = r.copyPropertyList();
	if (!p)
		return kMIDIUnknownError;
	if (CFGetTypeID(p) != type)
	{
		CFRelease(p);
		return kMIDIWrongPropertyType;
	}
	*out = p;
	return noErr;
}

static OSStatus setProperty(MIDIObjectRef obj, CFStringRef name, CFTypeRef value)
{
	if (!name || !value)
		return paramErr;
	const void* pair[2] = { name, value };
	CFArrayRef a = CFArrayCreate(nullptr, pair, 2, &kCFTypeArrayCallBacks);
	Reply r;
	const OSStatus e = midiCallPlist(r, kOpSetProperty, obj, 0, 0, 0, a);
	CFRelease(a);
	return e;
}

OSStatus MIDIObjectGetIntegerProperty(MIDIObjectRef obj, CFStringRef propertyID, SInt32* outValue)
{
	if (!outValue)
		return paramErr;
	CFTypeRef n;
	const OSStatus e = getProperty(obj, propertyID, CFNumberGetTypeID(), &n);
	if (!e)
	{
		CFNumberGetValue(static_cast<CFNumberRef>(n), kCFNumberSInt32Type, outValue);
		CFRelease(n);
	}
	return e;
}

OSStatus MIDIObjectSetIntegerProperty(MIDIObjectRef obj, CFStringRef propertyID, SInt32 value)
{
	CFNumberRef n = CFNumberCreate(nullptr, kCFNumberSInt32Type, &value);
	const OSStatus e = setProperty(obj, propertyID, n);
	CFRelease(n);
	return e;
}

OSStatus MIDIObjectGetStringProperty(MIDIObjectRef obj, CFStringRef propertyID, CFStringRef* str)
{
	return getProperty(obj, propertyID, CFStringGetTypeID(), reinterpret_cast<CFTypeRef*>(str));
}
OSStatus MIDIObjectSetStringProperty(MIDIObjectRef obj, CFStringRef propertyID, CFStringRef str) { return setProperty(obj, propertyID, str); }

OSStatus MIDIObjectGetDataProperty(MIDIObjectRef obj, CFStringRef propertyID, CFDataRef* outData)
{
	return getProperty(obj, propertyID, CFDataGetTypeID(), reinterpret_cast<CFTypeRef*>(outData));
}
OSStatus MIDIObjectSetDataProperty(MIDIObjectRef obj, CFStringRef propertyID, CFDataRef data) { return setProperty(obj, propertyID, data); }

OSStatus MIDIObjectGetDictionaryProperty(MIDIObjectRef obj, CFStringRef propertyID, CFDictionaryRef* outDict)
{
	return getProperty(obj, propertyID, CFDictionaryGetTypeID(), reinterpret_cast<CFTypeRef*>(outDict));
}
OSStatus MIDIObjectSetDictionaryProperty(MIDIObjectRef obj, CFStringRef propertyID, CFDictionaryRef dict) { return setProperty(obj, propertyID, dict); }

OSStatus MIDIObjectGetProperties(MIDIObjectRef obj, CFPropertyListRef* outProperties, Boolean deep)
{
	if (!outProperties)
		return paramErr;
	*outProperties = nullptr;
	Reply r;
	const OSStatus e = midiCall(r, kOpGetProperties, obj, deep);
	if (!e)
		*outProperties = r.copyPropertyList();
	return e;
}

OSStatus MIDIObjectRemoveProperty(MIDIObjectRef obj, CFStringRef propertyID)
{
	if (!propertyID)
		return paramErr;
	Reply r;
	return midiCallString(r, kOpRemoveProperty, obj, 0, 0, propertyID);
}

OSStatus MIDIObjectFindByUniqueID(MIDIUniqueID inUniqueID, MIDIObjectRef* outObject, MIDIObjectType* outObjectType)
{
	Reply r;
	const OSStatus e = midiCall(r, kOpFind, 0, inUniqueID);
	if (outObject)
		*outObject = e ? 0 : r.m.id;
	if (outObjectType && !e)
		*outObjectType = MIDIObjectType(r.m.a);
	return e;
}

// ---------------------------------------------------------------- MIDI

// Only the first use of an object asks the server.
static bool know(MIDIObjectRef obj, Known& k)
{
	{
		std::lock_guard<std::mutex> l(state.lock);
		auto it = state.known.find(obj);
		if (it != state.known.end())
		{
			k = it->second;
			return true;
		}
	}
	Reply r;
	if (midiCall(r, kOpGetType, obj))
		return false;
	k = { r.m.a, r.m.b != 0 };
	std::lock_guard<std::mutex> l(state.lock);
	state.known[obj] = k;
	return true;
}

static OSStatus sendList(MIDIPortRef port, MIDIEndpointRef dest, ListFormat format, const void* list, size_t size)
{
	{
		std::lock_guard<std::mutex> l(state.lock);
		if (!state.outputs.count(port))
			return kMIDIInvalidPort;
	}
	Known k;
	if (!know(dest, k))
		return kMIDIUnknownEndpoint;
	if (k.type != kMIDIObjectType_Destination)
		return kMIDIWrongEndpointType;
	auto connection = Connection::get();
	return connection ? connection->send(kOpSend, port, dest, format, list, size) : OSStatus(kMIDIMessageSendErr);
}

static OSStatus receivedList(MIDIEndpointRef src, ListFormat format, const void* list, size_t size)
{
	Known k;
	if (!know(src, k))
		return kMIDIUnknownEndpoint;
	if (k.type != kMIDIObjectType_Source)
		return kMIDIWrongEndpointType;
	if (!k.mine)
		return kMIDINotPermitted;
	auto connection = Connection::get();
	return connection ? connection->send(kOpReceived, src, 0, format, list, size) : OSStatus(kMIDIMessageSendErr);
}

OSStatus MIDISend(MIDIPortRef port, MIDIEndpointRef dest, const MIDIPacketList* pktlist)
{
	return pktlist ? sendList(port, dest, kBytes, pktlist, packetListSize(pktlist, SIZE_MAX)) : OSStatus(paramErr);
}

OSStatus MIDISendEventList(MIDIPortRef port, MIDIEndpointRef dest, const MIDIEventList* evtlist)
{
	return evtlist ? sendList(port, dest, kEvents, evtlist, eventListSize(evtlist, SIZE_MAX)) : OSStatus(paramErr);
}

OSStatus MIDIReceived(MIDIEndpointRef src, const MIDIPacketList* pktlist)
{
	return pktlist ? receivedList(src, kBytes, pktlist, packetListSize(pktlist, SIZE_MAX)) : OSStatus(paramErr);
}

OSStatus MIDIReceivedEventList(MIDIEndpointRef src, const MIDIEventList* evtlist)
{
	return evtlist ? receivedList(src, kEvents, evtlist, eventListSize(evtlist, SIZE_MAX)) : OSStatus(paramErr);
}

OSStatus MIDIFlushOutput(MIDIEndpointRef dest) { return midiCall(kOpFlush, dest); }
OSStatus MIDIRestart(void) { return midiCall(kOpRestart); }

// ---------------------------------------------------------------- asynchronous system exclusives

template <typename Request> struct SysexTraits;
template <> struct SysexTraits<MIDISysexSendRequest>
{
	static const Byte* data(MIDISysexSendRequest* r) { return r->data; }
	static size_t left(MIDISysexSendRequest* r) { return r->bytesToSend; }
	static size_t piece(MIDISysexSendRequest* r, size_t bytes) { return std::min<size_t>(r->bytesToSend, bytes); }
	static OSStatus send(MIDISysexSendRequest* r, MIDIPortRef port, size_t n)
	{
		UInt32 storage[(sizeof(MIDIPacketList) + 1024) / 4];
		auto* list = reinterpret_cast<MIDIPacketList*>(storage);
		MIDIPacketListAdd(list, sizeof(storage), MIDIPacketListInit(list), 0, n, r->data);
		return MIDISend(port, r->destination, list);
	}
	static void advance(MIDISysexSendRequest* r, size_t n) { r->data += n; r->bytesToSend -= UInt32(n); }
	static size_t bytes(size_t n) { return n; }
};
template <> struct SysexTraits<MIDISysexSendRequestUMP>
{
	static const UInt32* data(MIDISysexSendRequestUMP* r) { return r->words; }
	static size_t left(MIDISysexSendRequestUMP* r) { return r->wordsToSend; }
	static size_t piece(MIDISysexSendRequestUMP* r, size_t bytes)
	{
		size_t n = 0;
		while (n < r->wordsToSend && (n + umpWords(r->words[n])) * 4 <= std::max<size_t>(bytes, 16))
			n += umpWords(r->words[n]);
		return std::min<size_t>(n, r->wordsToSend);
	}
	static OSStatus send(MIDISysexSendRequestUMP* r, MIDIPortRef port, size_t n)
	{
		UInt32 storage[(sizeof(MIDIEventList) + 1024) / 4];
		auto* list = reinterpret_cast<MIDIEventList*>(storage);
		MIDIEventListAdd(list, sizeof(storage), MIDIEventListInit(list, kMIDIProtocol_1_0), 0, n, r->words);
		return MIDISendEventList(port, r->destination, list);
	}
	static void advance(MIDISysexSendRequestUMP* r, size_t n) { r->words += n; r->wordsToSend -= UInt32(n); }
	static size_t bytes(size_t n) { return n * 4; }
};

template <typename Request>
static void* runSysex(void* arg)
{
	typedef SysexTraits<Request> T;
	auto* r = static_cast<Request*>(arg);
	volatile Boolean* const complete = &r->complete;	// the client may set it at any time
	// Its own port, so that the server keeps other streams out of the message.
	MIDIClientRef client = 0;
	MIDIPortRef port = 0;
	SInt32 speed = 0;
	MIDIObjectGetIntegerProperty(r->destination, kMIDIPropertyMaxSysExSpeed, &speed);
	const size_t chunk = speed > 0 ? std::min(std::max(speed / 100, 16), 1024) : 1024;
	if (!MIDIClientCreate(CFSTR("SysEx"), nullptr, nullptr, &client) && !MIDIOutputPortCreate(client, CFSTR("SysEx"), &port))
		while (!*complete && T::left(r))
		{
			const size_t n = T::piece(r, chunk);
			if (T::send(r, port, n))
				break;
			T::advance(r, n);
			if (speed > 0)
				usleep(useconds_t(1e6 * T::bytes(n) / speed));
		}
	if (client)
		MIDIClientDispose(client);
	*complete = true;
	if (r->completionProc)
		r->completionProc(r);
	return nullptr;
}

template <typename Request>
static OSStatus startSysex(Request* r)
{
	if (!r || (!SysexTraits<Request>::data(r) && SysexTraits<Request>::left(r)))
		return paramErr;
	Known k;
	if (!know(r->destination, k))
		return kMIDIUnknownEndpoint;
	if (k.type != kMIDIObjectType_Destination)
		return kMIDIWrongEndpointType;
	r->complete = false;
	pthread_t thread;
	if (pthread_create(&thread, nullptr, runSysex<Request>, r))
		return kMIDIMessageSendErr;
	pthread_detach(thread);
	return noErr;
}

OSStatus MIDISendSysex(MIDISysexSendRequest* request) { return startSysex(request); }

static OSStatus startUMPSysex(MIDISysexSendRequestUMP* r, MIDIMessageType type)
{
	if (!r || !r->words)
		return paramErr;
	for (UInt32 i = 0; i < r->wordsToSend; i += umpWords(r->words[i]))
		if (MIDIMessageTypeForUPWord(r->words[i]) != type || i + umpWords(r->words[i]) > r->wordsToSend)
			return paramErr;
	return startSysex(r);
}

OSStatus MIDISendUMPSysex(MIDISysexSendRequestUMP* r) { return startUMPSysex(r, kMIDIMessageTypeSysEx); }
OSStatus MIDISendUMPSysex8(MIDISysexSendRequestUMP* r) { return startUMPSysex(r, kMIDIMessageTypeData128); }

// ---------------------------------------------------------------- event lists

OSStatus MIDIEventPacketSysexBytesForGroup(const MIDIEventPacket* pkt, UInt8 groupIndex, CFDataRef* outData)
{
	if (!pkt || !outData || groupIndex > 15)
		return paramErr;
	*outData = nullptr;
	CFMutableDataRef d = CFDataCreateMutable(nullptr, 0);
	StreamConverter converter;
	for (UInt32 i = 0; i < pkt->wordCount && i + umpWords(pkt->words[i]) <= pkt->wordCount; i += umpWords(pkt->words[i]))
		if (pkt->words[i] >> 28 == kMIDIMessageTypeSysEx && ((pkt->words[i] >> 24) & 0xF) == groupIndex)
			converter.toBytes(&pkt->words[i], [&](const Byte* b, size_t n) { CFDataAppendBytes(d, b, n); });
	if (!CFDataGetLength(d))
	{
		CFRelease(d);
		return kMIDIUnknownError;
	}
	*outData = d;
	return noErr;
}

static MIDIUniversalMessage parseMessage(const UInt32* w)
{
	MIDIUniversalMessage m = {};
	m.type = MIDIMessageTypeForUPWord(w[0]);
	m.group = (w[0] >> 24) & 0xF;
	const UInt8 status = (w[0] >> 20) & 0xF, channel = (w[0] >> 16) & 0xF, b2 = w[0] >> 8, b3 = w[0];
	switch (m.type)
	{
		case kMIDIMessageTypeUtility:
			m.group = 0;	// utility messages belong to no group
			m.utility.status = MIDIUtilityStatus(status);
			m.utility.jitterReductionClock = w[0];
			break;
		case kMIDIMessageTypeSystem:
			m.system.status = MIDISystemStatus((w[0] >> 16) & 0xFF);
			if (m.system.status == kMIDIStatusSongPosPointer)
				m.system.songPositionPointer = (b3 & 0x7F) << 7 | (b2 & 0x7F);
			else
				m.system.timeCode = b2;		// shares its place with songSelect
			break;
		case kMIDIMessageTypeChannelVoice1:
			m.channelVoice1.status = MIDICVStatus(status);
			m.channelVoice1.channel = channel;
			if (status == kMIDICVStatusPitchBend)
				m.channelVoice1.pitchBend = (b3 & 0x7F) << 7 | (b2 & 0x7F);
			else
			{
				m.channelVoice1.note.number = b2;
				m.channelVoice1.note.velocity = b3;
			}
			break;
		case kMIDIMessageTypeSysEx:
			m.sysEx.status = MIDISysExStatus(status);
			m.sysEx.channel = channel;
			for (int i = 0; i < 6; i++)
				m.sysEx.data[i] = i < 2 ? w[0] >> (8 - 8 * i) : w[1] >> (24 - 8 * (i - 2));
			break;
		case kMIDIMessageTypeChannelVoice2:
		{
			auto& v = m.channelVoice2;
			v.status = MIDICVStatus(status);
			v.channel = channel;
			switch (status)
			{
				case kMIDICVStatusNoteOn:
				case kMIDICVStatusNoteOff:
					v.note.number = b2;
					v.note.attributeType = MIDINoteAttribute(b3);
					v.note.velocity = w[1] >> 16;
					v.note.attribute = w[1];
					break;
				case kMIDICVStatusProgramChange:
					v.programChange.options = b3;
					v.programChange.program = w[1] >> 24;
					v.programChange.bank = ((w[1] >> 8) & 0x7F) << 7 | (w[1] & 0x7F);
					break;
				case kMIDICVStatusChannelPressure:
				case kMIDICVStatusPitchBend:
					v.pitchBend.data = w[1];
					break;
				case kMIDICVStatusPerNoteMgmt:
					v.perNoteManagement.note = b2;
					v.perNoteManagement.options = b3;
					break;
				default:	// two index bytes and a 32-bit value
					v.controller.bank = b2;
					v.controller.index = b3;
					v.controller.data = w[1];
			}
			break;
		}
		case kMIDIMessageTypeData128:
		{
			m.data128.status = MIDISysExStatus(status);
			Byte b[14];
			for (int i = 0; i < 14; i++)
				b[i] = w[(i + 2) / 4] >> (24 - 8 * ((i + 2) % 4));
			if (status >= kMIDISysExStatusMixedDataSetHeader)
			{
				m.data128.mixedDataSet.mdsID = channel;
				memcpy(m.data128.mixedDataSet.data, b, 14);
			}
			else
			{
				m.data128.sysex8.byteCount = channel ? channel - 1 : 0;	// the wire counts the stream ID
				m.data128.sysex8.streamID = b[0];
				memcpy(m.data128.sysex8.data, b + 1, 13);
			}
			break;
		}
		default:
			for (unsigned i = 0; i < umpWords(w[0]); i++)
				m.unknown.words[i] = w[i];
	}
	return m;
}

void MIDIEventListForEachEvent(const MIDIEventList* evtlist, MIDIEventVisitor visitor, void* visitorContext)
{
	if (!evtlist || !visitor)
		return;
	const MIDIEventPacket* p = evtlist->packet;
	for (UInt32 i = 0; i < evtlist->numPackets; i++, p = MIDIEventPacketNext(p))
		for (UInt32 w = 0; w < p->wordCount && w + umpWords(p->words[w]) <= p->wordCount; w += umpWords(p->words[w]))
			visitor(visitorContext, p->timeStamp, parseMessage(&p->words[w]));
}

// ---------------------------------------------------------------- driver support

OSStatus MIDIEndpointSetRefCons(MIDIEndpointRef endpt, void* ref1, void* ref2)
{
	Known k;
	if (!know(endpt, k) || (k.type & ~0x10) < kMIDIObjectType_Source)
		return kMIDIUnknownEndpoint;
	std::lock_guard<std::mutex> l(state.lock);
	state.refCons[endpt] = { ref1, ref2 };
	return noErr;
}

OSStatus MIDIEndpointGetRefCons(MIDIEndpointRef endpt, void** ref1, void** ref2)
{
	Known k;
	if (!know(endpt, k) || (k.type & ~0x10) < kMIDIObjectType_Source)
		return kMIDIUnknownEndpoint;
	std::lock_guard<std::mutex> l(state.lock);
	auto it = state.refCons.find(endpt);
	if (ref1)
		*ref1 = it == state.refCons.end() ? nullptr : it->second.first;
	if (ref2)
		*ref2 = it == state.refCons.end() ? nullptr : it->second.second;
	return noErr;
}
