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

#ifndef MIDISERVER_SERVER_H
#define MIDISERVER_SERVER_H
#include "../src/Conversion.h"
#include "../src/Wire.h"
#include <CoreFoundation/CoreFoundation.h>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

class Server;
class Thru;
struct Object;

// Owns a CoreFoundation reference.
template <typename T>
class Ref
{
public:
	Ref(T p = nullptr) : m_p(p) {}
	Ref(const Ref& r) : m_p(r.m_p) { if (m_p) CFRetain(m_p); }
	Ref(Ref&& r) : m_p(r.m_p) { r.m_p = nullptr; }
	Ref& operator=(Ref r) { std::swap(m_p, r.m_p); return *this; }
	~Ref() { if (m_p) CFRelease(m_p); }
	static Ref retain(T p) { if (p) CFRetain(p); return Ref(p); }
	operator T() const { return m_p; }
private:
	T m_p;
};

Ref<CFNumberRef> number(SInt32 value);
Ref<CFStringRef> string(const std::string& s);

// A connection to MIDI hardware. All calls come from the server's thread.
class Driver
{
public:
	virtual ~Driver() = default;
	// Announces the devices that are present; again after MIDIRestart().
	virtual void scan() = 0;
	// Descriptors to watch, and what to do once one is ready.
	virtual void addDescriptors(std::vector<int>& read, std::vector<int>& write) = 0;
	virtual void service() = 0;
	virtual void send(Object* destination, const Byte* data, size_t length) = 0;
	// A flushed destination drops what the driver still holds for it.
	virtual void flush(Object* destination) = 0;
	// Whether anyone listens to a source.
	virtual void enable(Object* source, bool enabled) = 0;
};

// One process, or a connection that has not said hello yet.
struct Session
{
	struct Channel
	{
		int fd = -1;
		std::vector<uint8_t> in;
		std::vector<uint8_t> out;
		size_t written = 0;
	};
	uint32_t id = 0;
	Channel control, events;
	bool dead = false;
};

enum { kKindClient = 100, kKindInputPort, kKindOutputPort, kKindThru };

struct Object
{
	~Object() { if (properties) CFRelease(properties); }
	uint32_t id = 0;
	SInt32 type = kMIDIObjectType_Other;	// a MIDIObjectType or a kKind
	Object* parent = nullptr;
	std::vector<Object*> children;
	CFMutableDictionaryRef properties = nullptr;
	Session* session = nullptr;		// owner of clients, ports, virtual endpoints and devices not yet installed
	bool installed = false;			// devices
	Driver* driver = nullptr;		// devices that are present, and their endpoints
	int handle[2] = { 0, 0 };		// the driver's own address
	uint32_t client = 0;			// owner of ports, virtual endpoints and thru connections
	std::vector<Object*> connections;	// input port: sources
	std::shared_ptr<Thru> thru;

	// Destinations
	bool schedulesItself = false;
	uint32_t sysexPort = 0;			// whose system exclusive is under way
	MIDITimeStamp sysexDeadline = 0;
	std::map<uint32_t, StreamConverter> streams;	// by sending port, for drivers
};

struct EntityDescription
{
	std::string name;
	int handle[2];
	bool source, destination;
};

class Server
{
public:
	// `store` is where the setup is kept; empty for nowhere.
	explicit Server(std::string store);
	~Server();

	void addDriver(std::unique_ptr<Driver> driver);
	void addConnection(int fd);
	// Waits for something to happen, at most until the timeout, and handles it.
	void runOnce(double timeout);
	void save();

	// For drivers
	Object* deviceOnline(Driver* driver, const std::string& key, const std::string& name, const std::string& manufacturer,
		const std::string& model, const std::vector<EntityDescription>& entities);
	void deviceOffline(Object* device);
	void received(Object* source, const Byte* data, size_t length);

	Object* find(uint32_t id);
	void setupChanged() { m_setupChanged = m_dirty = true; }
	static uint64_t now();
	static uint64_t ticks(double seconds);
	int wakeDescriptor() const { return m_wake[1]; }	// a new connection's descriptor may be written here

private:
	struct Pending
	{
		Object* destination;
		uint32_t port;
		ListFormat format;
		MIDIProtocolID protocol;
		MIDITimeStamp time;
		std::vector<UInt32> data;	// bytes or words
		size_t length;
	};
	struct Batch;
	struct Reply;

	Object* create(SInt32 type, Object* parent, Session* session);
	void destroy(Object* o);
	void notify(MIDINotificationMessageID message, Object* o, CFStringRef property = nullptr);
	void finishChanges();
	void post(Session* s, uint32_t event, uint32_t id, int32_t a, int32_t b, int32_t c, const void* payload, size_t size);
	bool queue(Session::Channel& c, const void* a, size_t an, const void* b, size_t bn);
	bool flushChannel(Session::Channel& c);
	bool readChannel(Session* s);
	void closeSession(Session* s);
	void handle(Session* s, const WireMessage& m, const uint8_t* payload, size_t size);
	OSStatus request(Session* s, const WireMessage& m, const uint8_t* payload, size_t size, Reply& r);

	bool isDevice(const Object* o) const { return o && (o->type & ~0x10) == kMIDIObjectType_Device; }
	bool isEntity(const Object* o) const { return o && (o->type & ~0x10) == kMIDIObjectType_Entity; }
	bool isEndpoint(const Object* o) const { return o && ((o->type & ~0x10) == kMIDIObjectType_Source || (o->type & ~0x10) == kMIDIObjectType_Destination); }
	bool isSource(const Object* o) const { return o && o->type == kMIDIObjectType_Source; }
	bool isDestination(const Object* o) const { return o && o->type == kMIDIObjectType_Destination; }
	bool isPublic(const Object* o) const { return o && o->type >= 0 && o->type < kKindClient; }
	bool listed(Object* o, SInt32 type, Session* viewer);
	std::vector<Object*> childrenOf(uint32_t parent, SInt32 type, Session* viewer);

	CFTypeRef property(Object* o, CFStringRef name);	// follows inheritance; not retained
	SInt32 integer(Object* o, CFStringRef name, SInt32 otherwise = 0);
	Ref<CFStringRef> displayName(Object* o);
	OSStatus setProperty(Object* o, CFStringRef name, CFTypeRef value, Session* s);
	void put(Object* o, CFStringRef name, CFTypeRef value);
	SInt32 newUniqueID();
	Object* findUnique(SInt32 id);
	Ref<CFMutableDictionaryRef> describe(Object* o, bool deep);
	Object* import(CFDictionaryRef d, SInt32 type, Object* parent);
	Object* addEntity(Object* device, CFDictionaryRef properties, int sources, int destinations, SInt32 protocol);
	void resizeEntity(Object* entity, int sources, int destinations);
	Ref<CFArrayRef> devices();
	OSStatus installSetup(CFTypeRef setup);
	void load();
	void updateSource(Object* source);

	OSStatus thruSet(Object* o, const void* params, size_t size);
	void distribute(Object* source, ListFormat format, const void* list, size_t size);
	void schedule(uint32_t port, Object* destination, ListFormat format, const void* list);
	void deliverDue(uint64_t now);
	void deliver(Pending& p, Batch& batch, uint64_t now);
	void sendBatch(Batch& batch);
	void releaseHeld(uint64_t now, Batch& batch);
	void flushOutput(Object* destination);
	friend class Thru;

	std::string m_store;
	std::map<uint32_t, std::unique_ptr<Object>> m_objects;
	uint32_t m_nextID = 0x100;
	std::vector<std::unique_ptr<Session>> m_sessions;
	std::vector<std::unique_ptr<Driver>> m_drivers;
	std::multimap<uint64_t, Pending> m_pending;
	std::deque<Pending> m_held;		// waiting for another port's system exclusive to end
	bool m_setupChanged = false, m_dirty = false;
	uint64_t m_saveAt = 0;
	int m_wake[2];
};

// The routing and transformation of a thru connection.
class Thru
{
public:
	Thru(const void* params, size_t size) : m_params(static_cast<const Byte*>(params), static_cast<const Byte*>(params) + size) {}
	static bool valid(const void* params, size_t size);

	const MIDIThruConnectionParams* params() const { return reinterpret_cast<const MIDIThruConnectionParams*>(m_params.data()); }
	MIDIThruConnectionParams* params() { return reinterpret_cast<MIDIThruConnectionParams*>(m_params.data()); }
	size_t size() const { return m_params.size(); }
	bool isIdentity() const;
	void transform(uint32_t source, ListFormat format, const void* list, const ListBuilder::Sink& sink);

	Ref<CFStringRef> owner;
private:
	typedef StreamConverter::Words Words;
	struct Stream
	{
		StreamConverter converter;
		struct Channel
		{
			int number[2] = { 0x7F, 0x7F };
			bool registered = true;
			int msb[32] = {};
			int dataMSB = 0;
		} channels[16];
	};
	const MIDIControlTransform* controls() const { return reinterpret_cast<const MIDIControlTransform*>(params() + 1); }
	bool apply(MIDITransformType type, SInt16 param, int& value, int bits, int shift = 0) const;
	void message(Stream& s, UInt32 m, const Words& out);
	void control(Stream& s, unsigned group, unsigned channel, unsigned index, unsigned value, const Words& out);
	bool transformControl(unsigned group, unsigned channel, int type, unsigned number, int value, const Words& out);

	std::vector<Byte> m_params;
	std::map<uint32_t, Stream> m_streams;	// by source
};

#endif
