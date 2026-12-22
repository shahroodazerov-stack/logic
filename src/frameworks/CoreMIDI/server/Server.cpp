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

#include "Server.h"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mach/mach_time.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

// A client this far behind has stopped reading for good.
static const size_t kMaxBacklog = 64 << 20;
// How long an unfinished system exclusive keeps other ports waiting.
static const double kSysexTimeout = 1;
static const double kSaveDelay = 0.5;

// Identifies a driver's device from one run to the next.
#define kDriverKey CFSTR("driverDeviceKey")

Ref<CFNumberRef> number(SInt32 value)
{
	return CFNumberCreate(nullptr, kCFNumberSInt32Type, &value);
}

Ref<CFStringRef> string(const std::string& s)
{
	CFStringRef r = CFStringCreateWithBytes(nullptr, (const UInt8*)s.data(), s.size(), kCFStringEncodingUTF8, false);
	return r ? r : CFStringCreateWithBytes(nullptr, (const UInt8*)s.data(), s.size(), kCFStringEncodingISOLatin1, false);
}

static Ref<CFDataRef> encode(CFPropertyListRef p)
{
	return p ? CFPropertyListCreateData(nullptr, p, kCFPropertyListBinaryFormat_v1_0, 0, nullptr) : nullptr;
}

static Ref<CFPropertyListRef> decode(const void* data, size_t size)
{
	if (!size)
		return nullptr;
	Ref<CFDataRef> d = CFDataCreateWithBytesNoCopy(nullptr, static_cast<const UInt8*>(data), size, kCFAllocatorNull);
	return CFPropertyListCreateWithData(nullptr, d, kCFPropertyListImmutable, nullptr, nullptr);
}

template <typename T>
static T as(CFTypeRef p, CFTypeID type)
{
	return p && CFGetTypeID(p) == type ? static_cast<T>(p) : nullptr;
}
static CFStringRef asString(CFTypeRef p) { return as<CFStringRef>(p, CFStringGetTypeID()); }
static CFNumberRef asNumber(CFTypeRef p) { return as<CFNumberRef>(p, CFNumberGetTypeID()); }
static CFArrayRef asArray(CFTypeRef p) { return as<CFArrayRef>(p, CFArrayGetTypeID()); }
static CFDictionaryRef asDictionary(CFTypeRef p) { return as<CFDictionaryRef>(p, CFDictionaryGetTypeID()); }

uint64_t Server::now() { return mach_absolute_time(); }

static mach_timebase_info_data_t timebase()
{
	static const mach_timebase_info_data_t info = [] { mach_timebase_info_data_t i; mach_timebase_info(&i); return i; }();
	return info;
}

uint64_t Server::ticks(double seconds)
{
	return uint64_t(seconds * 1e9 * timebase().denom / timebase().numer);
}

struct Server::Reply
{
	WireMessage m = {};
	Ref<CFDataRef> data;
};

// MIDI on its way to one receiver, gathered so that simultaneous events
// arrive together.
struct Server::Batch
{
	Object* destination = nullptr;
	uint32_t port = 0;
	ListFormat format = kBytes;
	MIDIProtocolID protocol = kMIDIProtocol_1_0;
	std::unique_ptr<ListBuilder> builder;
};

Server::Server(std::string store) : m_store(std::move(store))
{
	pipe(m_wake);
	fcntl(m_wake[0], F_SETFL, O_NONBLOCK);
	load();
}

Server::~Server()
{
	m_drivers.clear();
	for (auto& s : m_sessions)
	{
		close(s->control.fd);
		close(s->events.fd);
	}
	close(m_wake[0]);
	close(m_wake[1]);
}

// ---------------------------------------------------------------- objects

Object* Server::create(SInt32 type, Object* parent, Session* session)
{
	auto o = std::make_unique<Object>();
	o->id = m_nextID++;
	o->type = type;
	o->parent = parent;
	o->session = session;
	Object* p = o.get();
	if (parent)
		parent->children.push_back(p);
	m_objects[p->id] = std::move(o);
	if (isPublic(p))
	{
		p->properties = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
		CFDictionarySetValue(p->properties, kMIDIPropertyUniqueID, number(newUniqueID()));
	}
	return p;
}

Object* Server::find(uint32_t id)
{
	auto it = m_objects.find(id);
	return it == m_objects.end() ? nullptr : it->second.get();
}

static Object* root(Object* o)
{
	while (o->parent)
		o = o->parent;
	return o;
}

void Server::destroy(Object* o)
{
	const bool wasPublic = isPublic(o) && (isEndpoint(o) && !o->parent ? true : root(o)->installed);
	while (!o->children.empty())
		destroy(o->children.back());
	const uint32_t id = o->id;
	if (o->type == kKindClient)
	{
		std::vector<uint32_t> owned;
		for (auto& i : m_objects)
			if (i.second->client == id)
				owned.push_back(i.first);
		for (uint32_t i : owned)
			if (Object* child = find(i))
				destroy(child);
	}
	if (o->type == kKindInputPort)
	{
		const std::vector<Object*> sources = std::move(o->connections);
		o->connections.clear();
		for (Object* s : sources)
			updateSource(s);
	}
	if (isSource(o))
		for (auto& i : m_objects)
		{
			auto& c = i.second->connections;
			c.erase(std::remove(c.begin(), c.end(), o), c.end());
		}
	if (isDestination(o))
		flushOutput(o);
	if (o->type == kKindOutputPort || o->type == kKindThru)
		for (auto& i : m_objects)
		{
			i.second->streams.erase(id);
			if (i.second->sysexPort == id)
				i.second->sysexPort = 0;
		}
	if (wasPublic)
		notify(kMIDIMsgObjectRemoved, o);
	if (o->parent)
	{
		auto& c = o->parent->children;
		c.erase(std::remove(c.begin(), c.end(), o), c.end());
	}
	const bool thru = o->type == kKindThru;
	m_objects.erase(id);
	if (thru)
	{
		notify(kMIDIMsgThruConnectionsChanged, nullptr);
		for (auto& i : m_objects)
			if (isSource(i.second.get()))
				updateSource(i.second.get());
	}
}

SInt32 Server::newUniqueID()
{
	for (;;)
	{
		const SInt32 id = SInt32(arc4random());
		if (id != kMIDIInvalidUniqueID && !findUnique(id))
			return id;
	}
}

Object* Server::findUnique(SInt32 id)
{
	for (auto& i : m_objects)
		if (i.second->properties)
			if (CFNumberRef n = asNumber(CFDictionaryGetValue(i.second->properties, kMIDIPropertyUniqueID)))
			{
				SInt32 v = 0;
				CFNumberGetValue(n, kCFNumberSInt32Type, &v);
				if (v == id)
					return i.second.get();
			}
	return nullptr;
}

static bool inherits(CFStringRef name)
{
	return !CFEqual(name, kMIDIPropertyName) && !CFEqual(name, kMIDIPropertyUniqueID) && !CFEqual(name, kMIDIPropertyDisplayName);
}

CFTypeRef Server::property(Object* o, CFStringRef name)
{
	for (; o; o = inherits(name) ? o->parent : nullptr)
		if (CFTypeRef v = o->properties ? CFDictionaryGetValue(o->properties, name) : nullptr)
			return v;
	return nullptr;
}

SInt32 Server::integer(Object* o, CFStringRef name, SInt32 otherwise)
{
	SInt32 v = otherwise;
	if (CFNumberRef n = asNumber(property(o, name)))
		CFNumberGetValue(n, kCFNumberSInt32Type, &v);
	return v;
}

Ref<CFStringRef> Server::displayName(Object* o)
{
	CFStringRef name = asString(property(o, kMIDIPropertyName));
	CFStringRef device = isEndpoint(o) && o->parent ? asString(property(root(o), kMIDIPropertyName)) : nullptr;
	if (!device || !CFStringGetLength(device))
		return Ref<CFStringRef>::retain(name);
	if (!name || !CFStringGetLength(name))
		return Ref<CFStringRef>::retain(device);
	if (CFStringHasPrefix(name, device))
		return Ref<CFStringRef>::retain(name);
	return CFStringCreateWithFormat(nullptr, nullptr, CFSTR("%@ %@"), device, name);
}

void Server::put(Object* o, CFStringRef name, CFTypeRef value)
{
	CFTypeRef old = CFDictionaryGetValue(o->properties, name);
	if (old ? value && CFEqual(old, value) : !value)
		return;
	if (value)
		CFDictionarySetValue(o->properties, name, value);
	else
		CFDictionaryRemoveValue(o->properties, name);
	if (CFEqual(name, kMIDIPropertyAdvanceScheduleTimeMuSec))
		for (auto& i : m_objects)
			if (isDestination(i.second.get()))
				i.second->schedulesItself = integer(i.second.get(), name) > 0;
	if (isEndpoint(o) && !o->parent ? true : root(o)->installed)
		notify(kMIDIMsgPropertyChanged, o, name);
}

OSStatus Server::setProperty(Object* o, CFStringRef name, CFTypeRef value, Session* s)
{
	const bool ownedByOther = o->session && o->session != s;
	if (value && CFEqual(name, kMIDIPropertyUniqueID))
	{
		SInt32 id = 0;
		if (!asNumber(value))
			return kMIDIWrongPropertyType;
		CFNumberGetValue(asNumber(value), kCFNumberSInt32Type, &id);
		if (ownedByOther)
			return kMIDINotPermitted;
		Object* other = findUnique(id);
		if (id == kMIDIInvalidUniqueID || (other && other != o))
			return kMIDIIDNotUnique;
	}
	if (!value && CFEqual(name, kMIDIPropertyUniqueID))
		return kMIDINotPermitted;
	if (CFEqual(name, kMIDIPropertyAdvanceScheduleTimeMuSec) && (ownedByOther || o->driver))
		return kMIDINotPermitted;
	put(o, name, value);
	return noErr;
}

bool Server::listed(Object* o, SInt32 type, Session* viewer)
{
	if (o->type != type)
		return false;
	if (isDevice(o))
		return o->installed;
	if (isEntity(o) || !isEndpoint(o))
		return false;
	if ((o->parent && !root(o)->installed) || (type & kMIDIObjectType_ExternalMask))
		return false;
	return !integer(o, kMIDIPropertyOffline) && (!integer(o, kMIDIPropertyPrivate) || (o->session && o->session == viewer));
}

std::vector<Object*> Server::childrenOf(uint32_t parent, SInt32 type, Session* viewer)
{
	std::vector<Object*> r;
	if (!parent)
	{
		for (auto& i : m_objects)
			if (listed(i.second.get(), type, viewer))
				r.push_back(i.second.get());
	}
	else if (Object* p = find(parent))
		for (Object* c : p->children)
			if ((c->type & ~0x10) == type)
				r.push_back(c);
	return r;
}

// ---------------------------------------------------------------- devices

Object* Server::addEntity(Object* device, CFDictionaryRef properties, int sources, int destinations, SInt32 protocol)
{
	Object* e = create(kMIDIObjectType_Entity | (device->type & 0x10), device, nullptr);
	if (CFStringRef name = asString(CFDictionaryGetValue(properties, kMIDIPropertyName)))
		CFDictionarySetValue(e->properties, kMIDIPropertyName, name);
	if (CFNumberRef embedded = asNumber(CFDictionaryGetValue(properties, kMIDIPropertyIsEmbeddedEntity)))
		CFDictionarySetValue(e->properties, kMIDIPropertyIsEmbeddedEntity, embedded);
	CFDictionarySetValue(e->properties, kMIDIPropertyProtocolID, number(protocol));
	if (device->installed)
		notify(kMIDIMsgObjectAdded, e);
	resizeEntity(e, sources, destinations);
	return e;
}

void Server::resizeEntity(Object* entity, int sources, int destinations)
{
	const int wanted[2] = { sources, destinations };
	for (int k = 0; k < 2; k++)
	{
		std::vector<Object*> have = childrenOf(entity->id, k ? kMIDIObjectType_Destination : kMIDIObjectType_Source, nullptr);
		while (int(have.size()) > wanted[k])
		{
			destroy(have.back());
			have.pop_back();
		}
		while (int(have.size()) < wanted[k])
		{
			Object* p = create((k ? kMIDIObjectType_Destination : kMIDIObjectType_Source) | (entity->type & 0x10), entity, nullptr);
			have.push_back(p);
			if (CFStringRef name = asString(CFDictionaryGetValue(entity->properties, kMIDIPropertyName)))
			{
				Ref<CFStringRef> n = have.size() > 1 ? Ref<CFStringRef>(CFStringCreateWithFormat(nullptr, nullptr, CFSTR("%@ %d"), name, int(have.size())))
					: Ref<CFStringRef>::retain(name);
				CFDictionarySetValue(p->properties, kMIDIPropertyName, n);
			}
			CFDictionarySetValue(p->properties, kMIDIPropertyProtocolID, number(integer(entity, kMIDIPropertyProtocolID, kMIDIProtocol_1_0)));
			if (root(entity)->installed)
				notify(kMIDIMsgObjectAdded, p);
		}
	}
}

Object* Server::deviceOnline(Driver* driver, const std::string& key, const std::string& name, const std::string& manufacturer,
	const std::string& model, const std::vector<EntityDescription>& entities)
{
	Object* device = nullptr;
	const Ref<CFStringRef> k = string(key);
	for (auto& i : m_objects)
	{
		Object* o = i.second.get();
		CFTypeRef have = o->type == kMIDIObjectType_Device ? CFDictionaryGetValue(o->properties, kDriverKey) : nullptr;
		if (have && CFEqual(have, k))
			device = o;
	}
	const bool isNew = !device;
	if (isNew)
	{
		device = create(kMIDIObjectType_Device, nullptr, nullptr);
		CFDictionarySetValue(device->properties, kDriverKey, k);
		CFDictionarySetValue(device->properties, kMIDIPropertyName, string(name));
		CFDictionarySetValue(device->properties, kMIDIPropertyManufacturer, string(manufacturer));
		CFDictionarySetValue(device->properties, kMIDIPropertyModel, string(model));
		CFDictionarySetValue(device->properties, kMIDIPropertyDriverOwner, CFSTR("org.darlinghq.ALSASequencer"));
	}
	device->driver = driver;
	device->installed = true;
	if (isNew)
		notify(kMIDIMsgObjectAdded, device);
	for (size_t i = 0; i < entities.size() || i < device->children.size(); i++)
	{
		if (i >= entities.size())
		{
			destroy(device->children[i--]);
			continue;
		}
		const EntityDescription& d = entities[i];
		Object* e;
		if (i < device->children.size())
		{
			e = device->children[i];
			resizeEntity(e, d.source, d.destination);
		}
		else
		{
			const void* key = kMIDIPropertyName;
			const Ref<CFStringRef> entityName = string(d.name);
			const void* value = entityName;
			Ref<CFDictionaryRef> p = CFDictionaryCreate(nullptr, &key, &value, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
			e = addEntity(device, p, d.source, d.destination, kMIDIProtocol_1_0);
		}
		for (Object* c : e->children)
		{
			c->driver = driver;
			c->handle[0] = d.handle[0];
			c->handle[1] = d.handle[1];
		}
	}
	put(device, kMIDIPropertyOffline, number(0));
	// Connections made before the device went away work again.
	for (Object* e : device->children)
		for (Object* c : e->children)
			if (isSource(c))
				updateSource(c);
	finishChanges();
	return device;
}

void Server::deviceOffline(Object* device)
{
	for (Object* e : device->children)
		for (Object* c : e->children)
		{
			if (isDestination(c))
				flushOutput(c);
			c->driver = nullptr;
			c->streams.clear();
		}
	device->driver = nullptr;
	put(device, kMIDIPropertyOffline, number(1));
	finishChanges();
}

// Tells the driver whether a source is in use.
void Server::updateSource(Object* source)
{
	if (!source->driver)
		return;
	bool used = false;
	for (auto& i : m_objects)
	{
		Object* o = i.second.get();
		used |= std::find(o->connections.begin(), o->connections.end(), source) != o->connections.end();
		if (o->thru)
			for (UInt32 n = 0; n < o->thru->params()->numSources; n++)
				used |= findUnique(o->thru->params()->sources[n].uniqueID) == source;
	}
	source->driver->enable(source, used);
}

// The property list form of an object, used for MIDIObjectGetProperties, for
// MIDISetups and for the saved state.
Ref<CFMutableDictionaryRef> Server::describe(Object* o, bool deep)
{
	Ref<CFMutableDictionaryRef> d = CFDictionaryCreateMutableCopy(nullptr, 0, o->properties);
	if (!deep || isEndpoint(o))
		return d;
	const auto add = [&](CFStringRef key, SInt32 type) {
		Ref<CFMutableArrayRef> a = CFArrayCreateMutable(nullptr, 0, &kCFTypeArrayCallBacks);
		for (Object* c : o->children)
			if ((c->type & ~0x10) == type)
				CFArrayAppendValue(a, describe(c, true));
		CFDictionarySetValue(d, key, a);
	};
	if (isDevice(o))
		add(CFSTR("entities"), kMIDIObjectType_Entity);
	else
	{
		add(CFSTR("sources"), kMIDIObjectType_Source);
		add(CFSTR("destinations"), kMIDIObjectType_Destination);
	}
	return d;
}

Object* Server::import(CFDictionaryRef d, SInt32 type, Object* parent)
{
	Object* o = create(type, parent, nullptr);
	Ref<CFMutableDictionaryRef> p = CFDictionaryCreateMutableCopy(nullptr, 0, d);
	const auto children = [&](CFStringRef key, SInt32 childType) {
		if (CFArrayRef a = asArray(CFDictionaryGetValue(d, key)))
			for (CFIndex i = 0; i < CFArrayGetCount(a); i++)
				if (CFDictionaryRef c = asDictionary(CFArrayGetValueAtIndex(a, i)))
					import(c, childType | (type & 0x10), o);
		CFDictionaryRemoveValue(p, key);
	};
	if (isDevice(o))
		children(CFSTR("entities"), kMIDIObjectType_Entity);
	else if (isEntity(o))
	{
		children(CFSTR("sources"), kMIDIObjectType_Source);
		children(CFSTR("destinations"), kMIDIObjectType_Destination);
	}
	SInt32 id = 0;
	if (CFNumberRef n = asNumber(CFDictionaryGetValue(p, kMIDIPropertyUniqueID)))
		CFNumberGetValue(n, kCFNumberSInt32Type, &id);
	if (!id || findUnique(id))
		CFDictionarySetValue(p, kMIDIPropertyUniqueID, CFDictionaryGetValue(o->properties, kMIDIPropertyUniqueID));
	CFRelease(o->properties);
	o->properties = p;
	CFRetain(p);
	return o;
}

Ref<CFArrayRef> Server::devices()
{
	Ref<CFMutableArrayRef> a = CFArrayCreateMutable(nullptr, 0, &kCFTypeArrayCallBacks);
	for (auto& i : m_objects)
		if (isDevice(i.second.get()) && i.second->installed)
		{
			Ref<CFMutableDictionaryRef> d = describe(i.second.get(), true);
			CFDictionarySetValue(d, CFSTR("external"), i.second->type == kMIDIObjectType_ExternalDevice ? kCFBooleanTrue : kCFBooleanFalse);
			CFArrayAppendValue(a, d);
		}
	return Ref<CFArrayRef>::retain((CFArrayRef)(CFMutableArrayRef)a);
}

// External devices become those of the setup. Driver-owned ones exist as long
// as their hardware does, so they only take over their properties.
OSStatus Server::installSetup(CFTypeRef setup)
{
	CFArrayRef a = asArray(setup);
	if (!a)
		return kMIDISetupFormatErr;
	for (Object* o : childrenOf(0, kMIDIObjectType_ExternalDevice, nullptr))
		destroy(o);
	for (CFIndex i = 0; i < CFArrayGetCount(a); i++)
	{
		CFDictionaryRef d = asDictionary(CFArrayGetValueAtIndex(a, i));
		if (!d)
			continue;
		Ref<CFMutableDictionaryRef> m = CFDictionaryCreateMutableCopy(nullptr, 0, d);
		CFDictionaryRemoveValue(m, CFSTR("external"));
		if (CFDictionaryGetValue(d, CFSTR("external")) == kCFBooleanTrue)
		{
			Object* o = import(m, kMIDIObjectType_ExternalDevice, nullptr);
			o->installed = true;
			notify(kMIDIMsgObjectAdded, o);
			continue;
		}
		CFNumberRef n = asNumber(CFDictionaryGetValue(d, kMIDIPropertyUniqueID));
		SInt32 id = 0;
		if (n)
			CFNumberGetValue(n, kCFNumberSInt32Type, &id);
		Object* o = findUnique(id);
		if (!o || !isDevice(o))
			continue;
		CFDictionaryRemoveValue(m, CFSTR("entities"));
		CFDictionaryRemoveValue(m, kMIDIPropertyOffline);
		const CFIndex count = CFDictionaryGetCount(m);
		std::vector<const void*> keys(count), values(count);
		CFDictionaryGetKeysAndValues(m, keys.data(), values.data());
		for (CFIndex k = 0; k < count; k++)
			put(o, static_cast<CFStringRef>(keys[k]), values[k]);
	}
	return noErr;
}

void Server::load()
{
	if (m_store.empty())
		return;
	std::vector<uint8_t> bytes;
	const int fd = open(m_store.c_str(), O_RDONLY);
	if (fd < 0)
		return;
	uint8_t block[4096];
	for (ssize_t n; (n = read(fd, block, sizeof(block))) > 0; )
		bytes.insert(bytes.end(), block, block + n);
	close(fd);
	const Ref<CFPropertyListRef> p = decode(bytes.data(), bytes.size());
	CFDictionaryRef saved = asDictionary(p);
	if (!saved)
		return;
	if (CFArrayRef a = asArray(CFDictionaryGetValue(saved, CFSTR("devices"))))
		for (CFIndex i = 0; i < CFArrayGetCount(a); i++)
		{
			CFDictionaryRef d = asDictionary(CFArrayGetValueAtIndex(a, i));
			if (!d)
				continue;
			const bool external = CFDictionaryGetValue(d, CFSTR("external")) == kCFBooleanTrue;
			Object* o = import(d, external ? kMIDIObjectType_ExternalDevice : kMIDIObjectType_Device, nullptr);
			CFDictionaryRemoveValue(o->properties, CFSTR("external"));
			o->installed = true;
			// Until its driver finds it again.
			if (!external)
				CFDictionarySetValue(o->properties, kMIDIPropertyOffline, number(1));
		}
	if (CFArrayRef a = asArray(CFDictionaryGetValue(saved, CFSTR("thru"))))
		for (CFIndex i = 0; i < CFArrayGetCount(a); i++)
		{
			CFArrayRef t = asArray(CFArrayGetValueAtIndex(a, i));
			CFDataRef params = t && CFArrayGetCount(t) == 2 ? as<CFDataRef>(CFArrayGetValueAtIndex(t, 0), CFDataGetTypeID()) : nullptr;
			CFStringRef owner = params ? asString(CFArrayGetValueAtIndex(t, 1)) : nullptr;
			if (!owner || !Thru::valid(CFDataGetBytePtr(params), CFDataGetLength(params)))
				continue;
			Object* o = create(kKindThru, nullptr, nullptr);
			thruSet(o, CFDataGetBytePtr(params), CFDataGetLength(params));
			o->thru->owner = Ref<CFStringRef>::retain(owner);
		}
	m_setupChanged = m_dirty = false;
}

void Server::save()
{
	m_dirty = false;
	m_saveAt = 0;
	if (m_store.empty())
		return;
	Ref<CFMutableDictionaryRef> d = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	CFDictionarySetValue(d, CFSTR("devices"), devices());
	Ref<CFMutableArrayRef> thru = CFArrayCreateMutable(nullptr, 0, &kCFTypeArrayCallBacks);
	for (auto& i : m_objects)
		if (i.second->thru && i.second->thru->owner)
		{
			// References do not outlive this process; the unique IDs do.
			std::vector<Byte> bytes(i.second->thru->size());
			memcpy(bytes.data(), i.second->thru->params(), bytes.size());
			auto* p = reinterpret_cast<MIDIThruConnectionParams*>(bytes.data());
			for (int k = 0; k < kMIDIThruConnection_MaxEndpoints; k++)
				p->sources[k].endpointRef = p->destinations[k].endpointRef = 0;
			const Ref<CFDataRef> params = CFDataCreate(nullptr, bytes.data(), bytes.size());
			const void* pair[2] = { params, i.second->thru->owner };
			CFArrayAppendValue(thru, Ref<CFArrayRef>(CFArrayCreate(nullptr, pair, 2, &kCFTypeArrayCallBacks)));
		}
	CFDictionarySetValue(d, CFSTR("thru"), thru);

	const Ref<CFDataRef> data = encode(d);
	const std::string temporary = m_store + ".new";
	const int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return;
	const bool written = write(fd, CFDataGetBytePtr(data), CFDataGetLength(data)) == CFDataGetLength(data);
	if (close(fd) == 0 && written)
		rename(temporary.c_str(), m_store.c_str());
	else
		unlink(temporary.c_str());
}

// ---------------------------------------------------------------- sessions

void Server::addDriver(std::unique_ptr<Driver> driver)
{
	m_drivers.push_back(std::move(driver));
	m_drivers.back()->scan();
}

void Server::addConnection(int fd)
{
	if (fd >= FD_SETSIZE)
	{
		close(fd);
		return;
	}
	fcntl(fd, F_SETFL, O_NONBLOCK);
	auto s = std::make_unique<Session>();
	s->control.fd = fd;
	m_sessions.push_back(std::move(s));
}

bool Server::flushChannel(Session::Channel& c)
{
	while (c.written < c.out.size())
	{
		const ssize_t n = send(c.fd, c.out.data() + c.written, c.out.size() - c.written, 0);
		if (n < 0)
			return errno == EAGAIN || errno == EINTR;
		c.written += n;
	}
	c.out.clear();
	c.written = 0;
	return true;
}

bool Server::queue(Session::Channel& c, const void* a, size_t an, const void* b, size_t bn)
{
	if (c.out.size() - c.written + an + bn > kMaxBacklog)
		return false;
	if (c.written > (1 << 20))
	{
		c.out.erase(c.out.begin(), c.out.begin() + c.written);
		c.written = 0;
	}
	c.out.insert(c.out.end(), static_cast<const uint8_t*>(a), static_cast<const uint8_t*>(a) + an);
	c.out.insert(c.out.end(), static_cast<const uint8_t*>(b), static_cast<const uint8_t*>(b) + bn);
	return flushChannel(c);
}

void Server::post(Session* s, uint32_t event, uint32_t id, int32_t a, int32_t b, int32_t c, const void* payload, size_t size)
{
	if (s->dead || s->events.fd < 0)
		return;
	const WireMessage m = { uint32_t(sizeof(m) + size), event, id, a, b, c };
	if (!queue(s->events, &m, sizeof(m), payload, size))
		s->dead = true;
}

void Server::notify(MIDINotificationMessageID message, Object* o, CFStringRef property)
{
	const Ref<CFDataRef> name = property ? CFStringCreateExternalRepresentation(nullptr, property, kCFStringEncodingUTF8, 0) : nullptr;
	for (auto& s : m_sessions)
		post(s.get(), kEventNotification, message, o ? o->id : 0, o ? o->type : 0, o && o->parent ? o->parent->id : 0,
			name ? CFDataGetBytePtr(name) : nullptr, name ? CFDataGetLength(name) : 0);
	setupChanged();
}

void Server::finishChanges()
{
	if (!m_setupChanged)
		return;
	for (auto& s : m_sessions)
		post(s.get(), kEventNotification, kMIDIMsgSetupChanged, 0, 0, 0, nullptr, 0);
	m_setupChanged = false;
}

void Server::closeSession(Session* s)
{
	std::vector<uint32_t> owned;
	for (auto& i : m_objects)
		if (i.second->session == s)
			owned.push_back(i.first);
	for (uint32_t id : owned)
		if (Object* o = find(id))
			destroy(o);
	close(s->control.fd);
	close(s->events.fd);
	m_sessions.erase(std::find_if(m_sessions.begin(), m_sessions.end(), [&](auto& p) { return p.get() == s; }));
	finishChanges();
}

bool Server::readChannel(Session* s)
{
	auto& in = s->control.in;
	const size_t had = in.size();
	in.resize(had + (256 << 10));
	const ssize_t n = recv(s->control.fd, in.data() + had, in.size() - had, 0);
	in.resize(had + std::max<ssize_t>(n, 0));
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR))
		return false;

	size_t at = 0;
	while (in.size() - at >= sizeof(WireMessage))
	{
		WireMessage m;
		memcpy(&m, &in[at], sizeof(m));
		if (m.size < sizeof(m) || m.size > kMaxMessage)
			return false;
		if (in.size() - at < m.size)
			break;
		if (m.op == kOpAttachEvents)
		{
			// This connection becomes the event channel of an existing session.
			for (auto& other : m_sessions)
				if (other.get() != s && other->id && other->id == m.id && other->events.fd < 0)
				{
					other->events.fd = s->control.fd;
					s->control.fd = -1;
					break;
				}
			return false;
		}
		// Payloads are copied so that lists are aligned.
		std::vector<UInt32> payload((m.size - sizeof(m) + 3) / 4);
		memcpy(payload.data(), &in[at + sizeof(m)], m.size - sizeof(m));
		handle(s, m, reinterpret_cast<uint8_t*>(payload.data()), m.size - sizeof(m));
		if (s->dead)
			return false;
		at += m.size;
	}
	in.erase(in.begin(), in.begin() + at);
	return true;
}

void Server::handle(Session* s, const WireMessage& m, const uint8_t* payload, size_t size)
{
	if (m.op == kOpSend || m.op == kOpReceived)
	{
		const ListFormat format = m.b ? kEvents : kBytes;
		if (!(format == kBytes ? packetListSize(reinterpret_cast<const MIDIPacketList*>(payload), size)
				: eventListSize(reinterpret_cast<const MIDIEventList*>(payload), size)))
			return;
		Object* o = find(m.id);
		if (!o || o->session != s)
			return;
		if (m.op == kOpReceived && isSource(o))
			distribute(o, format, payload, size);
		else if (m.op == kOpSend && o->type == kKindOutputPort)
		{
			Object* destination = find(m.a);
			if (isDestination(destination))
				schedule(o->id, destination, format, payload);
		}
		return;
	}
	Reply r;
	r.m.op = request(s, m, payload, size, r);
	const size_t extra = r.data ? CFDataGetLength(r.data) : 0;
	r.m.size = uint32_t(sizeof(r.m) + extra);
	if (!queue(s->control, &r.m, sizeof(r.m), r.data ? CFDataGetBytePtr(r.data) : nullptr, extra))
		s->dead = true;
	finishChanges();
}

OSStatus Server::request(Session* s, const WireMessage& m, const uint8_t* payload, size_t size, Reply& r)
{
	Object* const o = find(m.id);
	const auto text = [&]() -> Ref<CFStringRef> {
		return CFStringCreateWithBytes(nullptr, payload, size, kCFStringEncodingUTF8, false);
	};
	const auto newChild = [&](SInt32 kind) {
		Object* c = create(kind, nullptr, s);
		c->client = m.id;
		r.m.id = c->id;
		return c;
	};
	const bool mine = o && o->session == s;
	switch (m.op)
	{
		case kOpHello:
			if (!s->id)
				s->id = arc4random() | 1;
			r.m.id = s->id;
			return noErr;
		case kOpClientCreate:
			newChild(kKindClient)->client = 0;
			return noErr;
		case kOpClientDispose:
			if (!mine || o->type != kKindClient)
				return kMIDIInvalidClient;
			destroy(o);
			return noErr;
		case kOpInputPortCreate:
		case kOpOutputPortCreate:
			if (!mine || o->type != kKindClient)
				return kMIDIInvalidClient;
			newChild(m.op == kOpInputPortCreate ? kKindInputPort : kKindOutputPort);
			return noErr;
		case kOpPortDispose:
			if (!mine || (o->type != kKindInputPort && o->type != kKindOutputPort))
				return kMIDIInvalidPort;
			destroy(o);
			return noErr;
		case kOpConnect:
		case kOpDisconnect:
		{
			if (!mine || o->type != kKindInputPort)
				return kMIDIInvalidPort;
			Object* source = find(m.a);
			if (!isEndpoint(source))
				return kMIDIUnknownEndpoint;
			if (!isSource(source))
				return kMIDIWrongEndpointType;
			auto it = std::find(o->connections.begin(), o->connections.end(), source);
			if (m.op == kOpConnect)
			{
				if (it == o->connections.end())
					o->connections.push_back(source);
			}
			else if (it == o->connections.end())
				return kMIDINoConnection;
			else
				o->connections.erase(it);
			updateSource(source);
			return noErr;
		}
		case kOpEndpointCreate:
		{
			if (!mine || o->type != kKindClient)
				return kMIDIInvalidClient;
			if (m.a != kMIDIObjectType_Source && m.a != kMIDIObjectType_Destination)
				return paramErr;
			Object* e = newChild(m.a);
			if (Ref<CFStringRef> name = text())
				CFDictionarySetValue(e->properties, kMIDIPropertyName, name);
			CFDictionarySetValue(e->properties, kMIDIPropertyProtocolID, number(m.b == kMIDIProtocol_2_0 ? kMIDIProtocol_2_0 : kMIDIProtocol_1_0));
			notify(kMIDIMsgObjectAdded, e);
			return noErr;
		}
		case kOpEndpointDispose:
			if (!isEndpoint(o))
				return kMIDIUnknownEndpoint;
			if (!mine)
				return kMIDINotPermitted;
			destroy(o);
			return noErr;
		case kOpCount:
			r.m.a = int32_t(childrenOf(m.id, m.a, s).size());
			return noErr;
		case kOpGetChild:
		{
			const std::vector<Object*> list = childrenOf(m.id, m.a, s);
			if (m.b < 0 || size_t(m.b) >= list.size())
				return kMIDIObjectNotFound;
			r.m.id = list[m.b]->id;
			return noErr;
		}
		case kOpGetParent:
			if (!isPublic(o))
				return kMIDIObjectNotFound;
			r.m.id = o->parent ? o->parent->id : 0;
			r.m.a = o->type;
			return noErr;
		case kOpGetType:
			if (!isPublic(o))
				return kMIDIObjectNotFound;
			r.m.a = o->type;
			r.m.b = mine;
			return noErr;
		case kOpFind:
		{
			Object* found = findUnique(m.a);
			if (!found)
				return kMIDIObjectNotFound;
			r.m.id = found->id;
			r.m.a = found->type;
			return noErr;
		}
		case kOpFlush:
			if (m.id && !isEndpoint(o))
				return kMIDIUnknownEndpoint;
			if (m.id && !isDestination(o))
				return kMIDIWrongEndpointType;
			flushOutput(o);
			return noErr;
		case kOpRestart:
			for (auto& d : m_drivers)
				d->scan();
			return noErr;
		case kOpDeviceCreate:
		{
			const Ref<CFPropertyListRef> p = decode(payload, size);
			if (!asDictionary(p))
				return paramErr;
			Object* d = import(asDictionary(p), kMIDIObjectType_ExternalDevice, nullptr);
			d->session = s;
			r.m.id = d->id;
			return noErr;
		}
		case kOpThruCreate:
		{
			const Ref<CFPropertyListRef> p = decode(payload, size);
			CFArrayRef a = asArray(p);
			CFDataRef params = a && CFArrayGetCount(a) ? as<CFDataRef>(CFArrayGetValueAtIndex(a, 0), CFDataGetTypeID()) : nullptr;
			if (!params || !Thru::valid(CFDataGetBytePtr(params), CFDataGetLength(params)))
				return paramErr;
			CFStringRef owner = CFArrayGetCount(a) > 1 ? asString(CFArrayGetValueAtIndex(a, 1)) : nullptr;
			Object* t = create(kKindThru, nullptr, owner ? nullptr : s);
			const OSStatus e = thruSet(t, CFDataGetBytePtr(params), CFDataGetLength(params));
			if (e)
			{
				m_objects.erase(t->id);
				return e;
			}
			t->thru->owner = Ref<CFStringRef>::retain(owner);
			r.m.id = t->id;
			return noErr;
		}
		case kOpThruFind:
		{
			const Ref<CFStringRef> owner = text();
			Ref<CFMutableDataRef> list = CFDataCreateMutable(nullptr, 0);
			for (auto& i : m_objects)
				if (i.second->thru && i.second->thru->owner && owner && CFEqual(i.second->thru->owner, owner))
				{
					const MIDIThruConnectionRef id = i.first;
					CFDataAppendBytes(list, reinterpret_cast<const UInt8*>(&id), sizeof(id));
				}
			r.data = Ref<CFDataRef>::retain((CFDataRef)(CFMutableDataRef)list);
			return noErr;
		}
		case kOpSetupGet:
			r.data = encode(devices());
			return noErr;
		case kOpSetupInstall:
			return installSetup(decode(payload, size));
	}

	if (m.op >= kOpThruDispose && m.op <= kOpThruSet)
	{
		if (!o || !o->thru)
			return kMIDIObjectNotFound;
		if (m.op == kOpThruDispose)
			destroy(o);
		else if (m.op == kOpThruSet)
			return Thru::valid(payload, size) ? thruSet(o, payload, size) : OSStatus(paramErr);
		else
		{
			MIDIThruConnectionParams* p = o->thru->params();
			for (auto* e : { p->sources, p->destinations })
				for (UInt32 i = 0; i < (e == p->sources ? p->numSources : p->numDestinations); i++)
				{
					Object* found = findUnique(e[i].uniqueID);
					e[i].endpointRef = found ? found->id : 0;
				}
			r.data = CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(p), o->thru->size());
		}
		return noErr;
	}

	// The rest is about devices, entities and endpoints.
	if (!isPublic(o))
		return kMIDIObjectNotFound;
	switch (m.op)
	{
		case kOpGetProperty:
		{
			const Ref<CFStringRef> name = text();
			if (!name)
				return paramErr;
			if (CFEqual(name, kMIDIPropertyDisplayName) && !property(o, name))
			{
				r.data = encode(displayName(o));
				return r.data ? noErr : kMIDIUnknownProperty;
			}
			r.data = encode(property(o, name));
			return r.data ? noErr : kMIDIUnknownProperty;
		}
		case kOpSetProperty:
		{
			const Ref<CFPropertyListRef> p = decode(payload, size);
			CFArrayRef a = asArray(p);
			if (!a || CFArrayGetCount(a) != 2 || !asString(CFArrayGetValueAtIndex(a, 0)))
				return paramErr;
			return setProperty(o, asString(CFArrayGetValueAtIndex(a, 0)), CFArrayGetValueAtIndex(a, 1), s);
		}
		case kOpRemoveProperty:
		{
			const Ref<CFStringRef> name = text();
			if (!name || !CFDictionaryContainsKey(o->properties, name))
				return kMIDIUnknownProperty;
			return setProperty(o, name, nullptr, s);
		}
		case kOpGetProperties:
			r.data = encode(describe(o, m.a));
			return noErr;
		case kOpDeviceDispose:
			if (!isDevice(o))
				return kMIDIObjectNotFound;
			if (!mine || o->installed)
				return kMIDINotPermitted;
			destroy(o);
			return noErr;
		case kOpDeviceInstall:
			if (o->type != kMIDIObjectType_ExternalDevice)
				return isDevice(o) ? OSStatus(kMIDINotPermitted) : OSStatus(kMIDIObjectNotFound);
			if (!o->installed)
			{
				o->installed = true;
				o->session = nullptr;
				notify(kMIDIMsgObjectAdded, o);
			}
			return noErr;
		case kOpDeviceRemove:
			if (!isDevice(o) || !o->installed || o->type != m.a)
				return kMIDIObjectNotFound;
			if (o->driver)
				return kMIDINotPermitted;	// its hardware is there
			destroy(o);
			return noErr;
		case kOpEntityCreate:
		{
			const Ref<CFPropertyListRef> p = decode(payload, size);
			if (!isDevice(o) || !asDictionary(p) || m.a < 0 || m.b < 0 || m.a > 1024 || m.b > 1024)
				return paramErr;
			if (o->type != kMIDIObjectType_ExternalDevice)
				return kMIDINotPermitted;
			r.m.id = addEntity(o, asDictionary(p), m.a, m.b, m.c == kMIDIProtocol_2_0 ? kMIDIProtocol_2_0 : kMIDIProtocol_1_0)->id;
			return noErr;
		}
		case kOpEntityRemove:
		{
			Object* e = find(m.a);
			if (!isEntity(e) || e->parent != o)
				return kMIDIObjectNotFound;
			if (o->type != kMIDIObjectType_ExternalDevice)
				return kMIDINotPermitted;
			destroy(e);
			return noErr;
		}
		case kOpEntityResize:
			if (!isEntity(o) || m.a < 0 || m.b < 0 || m.a > 1024 || m.b > 1024)
				return paramErr;
			if (o->type != kMIDIObjectType_ExternalEntity)
				return kMIDINotPermitted;
			resizeEntity(o, m.a, m.b);
			return noErr;
	}
	return paramErr;
}

// ---------------------------------------------------------------- MIDI

OSStatus Server::thruSet(Object* o, const void* params, size_t size)
{
	auto t = std::make_shared<Thru>(params, size);
	MIDIThruConnectionParams* p = t->params();
	for (auto* e : { p->sources, p->destinations })
		for (UInt32 i = 0; i < (e == p->sources ? p->numSources : p->numDestinations); i++)
		{
			if (e[i].uniqueID)
				continue;
			Object* found = find(e[i].endpointRef);
			if (!isEndpoint(found))
				return kMIDIUnknownEndpoint;
			if (e == p->sources ? !isSource(found) : !isDestination(found))
				return kMIDIWrongEndpointType;
			e[i].uniqueID = integer(found, kMIDIPropertyUniqueID);
		}
	if (o->thru)
		t->owner = o->thru->owner;
	o->thru = t;
	for (auto& i : m_objects)
		if (isSource(i.second.get()))
			updateSource(i.second.get());
	notify(kMIDIMsgThruConnectionsChanged, nullptr);
	return noErr;
}

void Server::received(Object* source, const Byte* data, size_t length)
{
	ListBuilder builder(kBytes, kMIDIProtocol_1_0, [&](const void* list, size_t size) { distribute(source, kBytes, list, size); });
	builder.bytes(now(), data, length);
}

void Server::distribute(Object* source, ListFormat format, const void* list, size_t size)
{
	std::vector<std::shared_ptr<Thru>> thrus;
	std::vector<uint32_t> ids;
	for (auto& i : m_objects)
	{
		Object* o = i.second.get();
		if (std::find(o->connections.begin(), o->connections.end(), source) != o->connections.end())
			post(o->session, kEventMIDI, o->id, source->id, format, 0, list, size);
		if (o->thru)
		{
			const SInt32 unique = integer(source, kMIDIPropertyUniqueID);
			auto* p = o->thru->params();
			if (std::any_of(p->sources, p->sources + p->numSources, [&](auto& e) { return e.uniqueID == unique; }))
			{
				thrus.push_back(o->thru);
				ids.push_back(o->id);
			}
		}
	}
	for (size_t i = 0; i < thrus.size(); i++)
	{
		const auto forward = [&](ListFormat f, const void* l) {
			auto* p = thrus[i]->params();
			for (UInt32 k = 0; k < p->numDestinations; k++)
			{
				Object* destination = findUnique(p->destinations[k].uniqueID);
				if (isDestination(destination))
					schedule(ids[i], destination, f, l);
			}
		};
		if (thrus[i]->isIdentity())
			forward(format, list);
		else
			thrus[i]->transform(source->id, format, list, [&](const void* l, size_t) { forward(kEvents, l); });
	}
}

void Server::schedule(uint32_t port, Object* destination, ListFormat format, const void* list)
{
	const uint64_t t = now();
	const auto add = [&](MIDITimeStamp time, MIDIProtocolID protocol, const void* data, size_t length) {
		if (!length)
			return;
		Pending p = { destination, port, format, protocol, time ? time : t, std::vector<UInt32>((length + 3) / 4), length };
		memcpy(p.data.data(), data, length);
		const uint64_t due = destination->schedulesItself ? t : std::max(p.time, t);
		m_pending.emplace(due, std::move(p));
	};
	if (format == kBytes)
	{
		auto* l = static_cast<const MIDIPacketList*>(list);
		const MIDIPacket* p = l->packet;
		for (UInt32 i = 0; i < l->numPackets; i++, p = MIDIPacketNext(p))
			add(p->timeStamp, kMIDIProtocol_1_0, p->data, p->length);
	}
	else
	{
		auto* l = static_cast<const MIDIEventList*>(list);
		const MIDIEventPacket* p = l->packet;
		for (UInt32 i = 0; i < l->numPackets; i++, p = MIDIEventPacketNext(p))
			add(p->timeStamp, l->protocol, p->words, p->wordCount * sizeof(UInt32));
	}
	deliverDue(t);
}

// Whether the data is only realtime messages, which may interrupt a system
// exclusive, and whether it leaves a system exclusive unfinished.
static void inspect(ListFormat format, const void* data, size_t length, bool& realtime, bool& open)
{
	realtime = true;
	if (format == kBytes)
	{
		auto* b = static_cast<const Byte*>(data);
		for (size_t i = 0; i < length; i++)
		{
			if (b[i] >= 0xF8)
				continue;
			realtime = false;
			if (b[i] & 0x80)
				open = b[i] == 0xF0;
		}
		return;
	}
	auto* w = static_cast<const UInt32*>(data);
	for (size_t i = 0; i < length / 4; i += umpWords(w[i]))
	{
		const unsigned type = w[i] >> 28, status = (w[i] >> 20) & 0xF;
		if (type == kMIDIMessageTypeUtility || (type == kMIDIMessageTypeSystem && ((w[i] >> 16) & 0xFF) >= 0xF8))
			continue;
		realtime = false;
		open = type == kMIDIMessageTypeSysEx && (status == kMIDISysExStatusStart || status == kMIDISysExStatusContinue);
	}
}

void Server::sendBatch(Batch& b)
{
	b.builder.reset();
	b.destination = nullptr;
}

void Server::deliver(Pending& p, Batch& batch, uint64_t t)
{
	Object* const d = p.destination;
	bool realtime, open = d->sysexPort == p.port;
	inspect(p.format, p.data.data(), p.length, realtime, open);
	if (d->sysexPort && d->sysexPort != p.port && !realtime)
	{
		m_held.push_back(std::move(p));
		return;
	}
	if (!realtime)
	{
		d->sysexPort = open ? p.port : 0;
		if (open)
			d->sysexDeadline = t + ticks(kSysexTimeout);
	}
	if (d->session)
	{
		if (batch.destination != d || batch.port != p.port || batch.format != p.format || batch.protocol != p.protocol)
		{
			sendBatch(batch);
			batch.destination = d;
			batch.port = p.port;
			batch.format = p.format;
			batch.protocol = p.protocol;
			Session* const session = d->session;
			const uint32_t id = d->id, port = p.port;
			const ListFormat format = p.format;
			batch.builder = std::make_unique<ListBuilder>(p.format, p.protocol, [=, this](const void* list, size_t size) {
				post(session, kEventMIDI, id, 0, format, port, list, size);
			});
		}
		if (p.format == kBytes)
			batch.builder->bytes(p.time, reinterpret_cast<const Byte*>(p.data.data()), p.length);
		else
			batch.builder->words(p.time, p.data.data(), p.length / 4);
	}
	else if (d->driver)
	{
		if (p.format == kBytes)
			d->driver->send(d, reinterpret_cast<const Byte*>(p.data.data()), p.length);
		else
			for (size_t i = 0; i < p.length / 4; i += umpWords(p.data[i]))
				d->streams[p.port].toBytes(&p.data[i], [&](const Byte* b, size_t n) { d->driver->send(d, b, n); });
	}
}

void Server::releaseHeld(uint64_t t, Batch& batch)
{
	for (bool again = !m_held.empty(); again; )
	{
		again = false;
		std::deque<Pending> held;
		held.swap(m_held);
		for (Pending& p : held)
		{
			Object* d = p.destination;
			if (d->sysexPort && t >= d->sysexDeadline)
				d->sysexPort = 0;
			// Anything held is not realtime, so only an owner may pass; order per
			// destination stays because the rest is held again.
			const bool free = !d->sysexPort || d->sysexPort == p.port;
			deliver(p, batch, t);
			again |= free && !m_held.empty();
		}
	}
}

void Server::deliverDue(uint64_t t)
{
	Batch batch;
	releaseHeld(t, batch);
	while (!m_pending.empty() && m_pending.begin()->first <= t)
	{
		auto node = m_pending.extract(m_pending.begin());
		Pending& p = node.mapped();
		const uint32_t before = p.destination->sysexPort;
		Object* const d = p.destination;
		deliver(p, batch, t);
		if (before && !d->sysexPort)
			releaseHeld(t, batch);
	}
	sendBatch(batch);
}

void Server::flushOutput(Object* destination)
{
	for (auto it = m_pending.begin(); it != m_pending.end(); )
		it = !destination || it->second.destination == destination ? m_pending.erase(it) : std::next(it);
	m_held.erase(std::remove_if(m_held.begin(), m_held.end(), [&](const Pending& p) { return !destination || p.destination == destination; }), m_held.end());
	for (auto& i : m_objects)
		if (isDestination(i.second.get()) && (!destination || i.second.get() == destination))
		{
			if (i.second->driver)
				i.second->driver->flush(i.second.get());
			i.second->sysexPort = 0;
		}
}

void Server::runOnce(double timeout)
{
	if (m_dirty && !m_saveAt)
		m_saveAt = now() + ticks(kSaveDelay);

	fd_set readable, writable;
	FD_ZERO(&readable);
	FD_ZERO(&writable);
	int top = 0;
	const auto watch = [&](int fd, fd_set& set) {
		if (fd >= 0 && fd < FD_SETSIZE)
		{
			FD_SET(fd, &set);
			top = std::max(top, fd);
		}
	};
	watch(m_wake[0], readable);
	for (auto& s : m_sessions)
	{
		watch(s->control.fd, readable);
		watch(s->events.fd, readable);	// only to notice that it closed
		for (auto* c : { &s->control, &s->events })
			if (!c->out.empty())
				watch(c->fd, writable);
	}
	std::vector<int> r, w;
	for (auto& d : m_drivers)
		d->addDescriptors(r, w);
	for (int fd : r)
		watch(fd, readable);
	for (int fd : w)
		watch(fd, writable);

	uint64_t t = now(), until = t + ticks(timeout);
	if (!m_pending.empty())
		until = std::min(until, m_pending.begin()->first);
	for (const Pending& p : m_held)
		until = std::min<uint64_t>(until, p.destination->sysexDeadline);
	if (m_saveAt)
		until = std::min(until, m_saveAt);
	const uint64_t wait = until > t ? (unsigned __int128)(until - t) * timebase().numer / timebase().denom / 1000 : 0;
	timeval tv = { time_t(wait / 1000000), suseconds_t(wait % 1000000) };
	const int ready = select(top + 1, &readable, &writable, nullptr, &tv);
	deliverDue(now());
	if (ready > 0)
	{
		int fd;
		if (FD_ISSET(m_wake[0], &readable))
			while (read(m_wake[0], &fd, sizeof(fd)) == sizeof(fd))
				if (fd >= 0)
					addConnection(fd);
		std::vector<Session*> sessions;
		for (auto& s : m_sessions)
			sessions.push_back(s.get());
		const auto isSet = [](int fd, const fd_set& set) { return fd >= 0 && FD_ISSET(fd, &set); };
		for (Session* s : sessions)
		{
			for (auto* c : { &s->control, &s->events })
				if (isSet(c->fd, writable) && !flushChannel(*c))
					s->dead = true;
			char byte;
			if (isSet(s->events.fd, readable) && recv(s->events.fd, &byte, 1, 0) == 0)
				s->dead = true;
			if (!s->dead && isSet(s->control.fd, readable) && !readChannel(s))
				s->dead = true;
		}
		for (auto& d : m_drivers)
			d->service();
	}
	for (;;)
	{
		auto it = std::find_if(m_sessions.begin(), m_sessions.end(), [](auto& s) { return s->dead; });
		if (it == m_sessions.end())
			break;
		closeSession(it->get());
	}
	finishChanges();
	if (m_saveAt && now() >= m_saveAt)
		save();
}
