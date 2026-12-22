/* LINK: CoreMIDI CoreFoundation cxx */
// CoreMIDI's object model, routing, scheduling, conversion and notifications,
// from Apple's public documentation and the MIDI Association's M2-104-UM.
#include "check.h"
#include <CoreMIDI/CoreMIDI.h>
#include <CoreMIDI/MIDIDriver.h>
#include <algorithm>
#include <functional>
#include <mach/mach_time.h>
#include <mach-o/dyld.h>
#include <mutex>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;
typedef std::vector<Byte> Bytes;
struct Event { MIDITimeStamp time, arrived; Bytes bytes; std::vector<UInt32> words; void* conn; };
struct Sink
{
	std::mutex lock;
	std::vector<Event> events;
	size_t size() { std::lock_guard<std::mutex> l(lock); return events.size(); }
	std::vector<Event> take() { std::lock_guard<std::mutex> l(lock); std::vector<Event> r; r.swap(events); return r; }
};

static mach_timebase_info_data_t tb;
static double seconds(double ticks) { return ticks * tb.numer / tb.denom * 1e-9; }
static uint64_t ticks(double s) { return s * 1e9 * tb.denom / tb.numer; }

static void read(const MIDIPacketList* list, void* refCon, void* conn)
{
	const uint64_t now = mach_absolute_time();
	Sink* s = (Sink*)refCon;
	std::lock_guard<std::mutex> l(s->lock);
	const MIDIPacket* p = list->packet;
	for (UInt32 i = 0; i < list->numPackets; i++, p = MIDIPacketNext(p))
		s->events.push_back({ p->timeStamp, now, Bytes(p->data, p->data + p->length), {}, conn });
}
static MIDIReceiveBlock receive(Sink* s)
{
	return Block_copy(^(const MIDIEventList* list, void* conn) {
		const uint64_t now = mach_absolute_time();
		std::lock_guard<std::mutex> l(s->lock);
		const MIDIEventPacket* p = list->packet;
		for (UInt32 i = 0; i < list->numPackets; i++, p = MIDIEventPacketNext(p))
			s->events.push_back({ p->timeStamp, now, { Byte(list->protocol) }, std::vector<UInt32>(p->words, p->words + p->wordCount), conn });
	});
}

static bool waitFor(std::function<bool()> done, double timeout = 5)
{
	for (const uint64_t end = mach_absolute_time() + ticks(timeout); mach_absolute_time() < end; usleep(500))
		if (done())
			return true;
	return done();
}
static bool runUntil(std::function<bool()> done, double timeout = 5)
{
	for (const uint64_t end = mach_absolute_time() + ticks(timeout); mach_absolute_time() < end; )
	{
		if (done())
			return true;
		CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, true);
	}
	return done();
}

struct List
{
	std::vector<UInt32> storage = std::vector<UInt32>(16384);
	MIDIPacketList* list = (MIDIPacketList*)storage.data();
	MIDIPacket* cur = MIDIPacketListInit(list);
	List& add(MIDITimeStamp t, Bytes b) { cur = MIDIPacketListAdd(list, 65536, cur, t, b.size(), b.data()); return *this; }
	operator const MIDIPacketList*() const { return list; }
};
struct UMP
{
	std::vector<UInt32> storage = std::vector<UInt32>(16384);
	MIDIEventList* list = (MIDIEventList*)storage.data();
	MIDIEventPacket* cur;
	UMP(MIDIProtocolID p) { cur = MIDIEventListInit(list, p); }
	UMP& add(MIDITimeStamp t, std::vector<UInt32> w) { cur = MIDIEventListAdd(list, 65536, cur, t, w.size(), w.data()); return *this; }
	UMP& add(MIDITimeStamp t, MIDIMessage_64 m) { return add(t, std::vector<UInt32>{ m.word0, m.word1 }); }
	operator const MIDIEventList*() const { return list; }
};
static Bytes joined(const std::vector<Event>& e) { Bytes r; for (auto& i : e) r.insert(r.end(), i.bytes.begin(), i.bytes.end()); return r; }
static std::vector<UInt32> words(const std::vector<Event>& e) { std::vector<UInt32> r; for (auto& i : e) r.insert(r.end(), i.words.begin(), i.words.end()); return r; }

static MIDIClientRef client;
static MIDIPortRef out;

static SInt32 integer(MIDIObjectRef o, CFStringRef p) { SInt32 v = -12345; MIDIObjectGetIntegerProperty(o, p, &v); return v; }
static std::string text(MIDIObjectRef o, CFStringRef p)
{
	CFStringRef s = NULL;
	char b[256] = "";
	if (MIDIObjectGetStringProperty(o, p, &s) == noErr && s) { CFStringGetCString(s, b, sizeof(b), kCFStringEncodingUTF8); CFRelease(s); }
	return b;
}
static bool isSource(MIDIEndpointRef e) { for (ItemCount i = 0; i < MIDIGetNumberOfSources(); i++) if (MIDIGetSource(i) == e) return true; return false; }
static bool isDestination(MIDIEndpointRef e) { for (ItemCount i = 0; i < MIDIGetNumberOfDestinations(); i++) if (MIDIGetDestination(i) == e) return true; return false; }

// ---------------------------------------------------------------- lists

static void packet_lists()
{
	CHECK_EQ(offsetof(MIDIPacketList, packet), 4);
	CHECK_EQ(offsetof(MIDIPacket, data), 10);
	CHECK_EQ(offsetof(MIDIEventList, packet), 8);
	CHECK_EQ(offsetof(MIDIEventPacket, words), 12);
	List l;
	MIDIPacket* first = l.cur;
	l.add(10, { 0x90, 60, 100 });
	CHECK(l.cur == first);
	l.add(10, { 0x90, 64, 100 });
	CHECK(l.cur == first, "simultaneous events share a packet");
	CHECK_EQ(first->length, 6);
	l.add(10, { 0xF0, 1, 2, 0xF7 });
	CHECK(l.cur != first, "a system exclusive has its own packet");
	l.add(10, { 0x80, 60, 0 });
	CHECK_EQ(l.list->numPackets, 3);
	l.add(11, { 0x80, 64, 0 });
	CHECK_EQ(l.list->numPackets, 4);
	CHECK(MIDIPacketNext(MIDIPacketNext(MIDIPacketNext(first))) == l.cur);

	UInt32 small[8];
	MIDIPacketList* s = (MIDIPacketList*)small;
	MIDIPacket* p = MIDIPacketListInit(s);
	const Byte note[3] = { 0x90, 1, 2 };
	p = MIDIPacketListAdd(s, 17, p, 1, 3, note);
	CHECK(p != NULL);
	CHECK(MIDIPacketListAdd(s, 17, p, 1, 3, note) == NULL, "no room to extend");
	CHECK(MIDIPacketListAdd(s, 17, p, 2, 3, note) == NULL, "no room for another");
	CHECK_EQ(s->numPackets, 1);

	UMP u(kMIDIProtocol_2_0);
	MIDIEventPacket* f = u.cur;
	u.add(5, MIDI2NoteOn(0, 0, 60, 0, 0, 0x8000)).add(5, MIDI2NoteOn(0, 0, 61, 0, 0, 0x8000));
	CHECK(u.cur == f);
	CHECK_EQ(f->wordCount, 4);
	u.add(6, MIDI2NoteOn(0, 0, 62, 0, 0, 0x8000));
	CHECK_EQ(u.list->numPackets, 2);
	CHECK(MIDIEventPacketNext(f) == u.cur);
	CHECK_EQ(u.list->protocol, kMIDIProtocol_2_0);
}

static void visitor()
{
	UMP u(kMIDIProtocol_2_0);
	u.add(1, std::vector<UInt32>{ MIDI1UPNoteOn(3, 2, 60, 99) }).add(1, MIDI2NoteOn(1, 4, 61, kMIDINoteAttributePitch, 0x1234, 0xABCD))
		.add(2, MIDI2ProgramChange(0, 1, true, 5, 2, 3)).add(2, MIDI2RegisteredControl(0, 9, 1, 2, 0xDEADBEEF))
		.add(3, MIDI1UPSysEx(0, kMIDISysExStatusComplete, 3, 1, 2, 3, 0, 0, 0)).add(3, std::vector<UInt32>{ MIDI1UPSystemCommon(0, 0xF2, 1, 2) });
	static std::vector<std::pair<MIDITimeStamp, MIDIUniversalMessage>> seen;
	MIDIEventListForEachEvent(u, [](void* c, MIDITimeStamp t, MIDIUniversalMessage m) { CHECK(c == &seen); seen.push_back({ t, m }); }, &seen);
	CHECK_EQ(seen.size(), 6);
	if (seen.size() != 6)
		return;
	CHECK(seen[0].first == 1 && seen[5].first == 3);
	CHECK_EQ(seen[0].second.type, kMIDIMessageTypeChannelVoice1);
	CHECK_EQ(seen[0].second.group, 3);
	CHECK_EQ(seen[0].second.channelVoice1.channel, 2);
	CHECK_EQ(seen[0].second.channelVoice1.status, kMIDICVStatusNoteOn);
	CHECK_EQ(seen[0].second.channelVoice1.note.velocity, 99);
	CHECK_EQ(seen[1].second.channelVoice2.note.number, 61);
	CHECK_EQ(seen[1].second.channelVoice2.note.velocity, 0xABCD);
	CHECK_EQ(seen[1].second.channelVoice2.note.attribute, 0x1234);
	CHECK_EQ(seen[1].second.channelVoice2.note.attributeType, kMIDINoteAttributePitch);
	CHECK_EQ(seen[2].second.channelVoice2.programChange.program, 5);
	CHECK_EQ(seen[2].second.channelVoice2.programChange.bank, 2 << 7 | 3);
	CHECK_EQ(seen[2].second.channelVoice2.programChange.options, kMIDIProgramChangeBankValid);
	CHECK_EQ(seen[3].second.channelVoice2.controller.bank, 1);
	CHECK_EQ(seen[3].second.channelVoice2.controller.index, 2);
	CHECK_EQ(seen[3].second.channelVoice2.controller.data, 0xDEADBEEF);
	CHECK_EQ(seen[4].second.sysEx.channel, 3);
	CHECK_EQ(seen[4].second.sysEx.data[2], 3);
	CHECK_EQ(seen[5].second.system.songPositionPointer, 2 << 7 | 1);
}

// ---------------------------------------------------------------- objects

static void objects()
{
	Sink sink;
	MIDIEndpointRef src = 0, dst = 0;
	const ItemCount sources = MIDIGetNumberOfSources(), destinations = MIDIGetNumberOfDestinations();
	CHECK_EQ(MIDISourceCreate(client, CFSTR("Source \u00e9"), &src), noErr);
	CHECK_EQ(MIDIDestinationCreate(client, CFSTR("Destination"), read, &sink, &dst), noErr);
	CHECK(src && dst && src != dst);
	CHECK_EQ(MIDIGetNumberOfSources(), sources + 1);
	CHECK_EQ(MIDIGetNumberOfDestinations(), destinations + 1);
	CHECK(isSource(src) && !isSource(dst) && isDestination(dst));
	CHECK_EQ(MIDIGetSource(sources + 1), 0);
	CHECK(text(src, kMIDIPropertyName) == "Source \xc3\xa9");
	CHECK(text(src, kMIDIPropertyDisplayName) == "Source \xc3\xa9", "without a device the name is enough");
	CHECK_EQ(integer(src, kMIDIPropertyProtocolID), kMIDIProtocol_1_0);
	MIDIEntityRef entity = 77;
	CHECK_EQ(MIDIEndpointGetEntity(src, &entity), noErr);
	CHECK_EQ(entity, 0);

	// Properties
	SInt32 v;
	CHECK_EQ(MIDIObjectGetIntegerProperty(src, CFSTR("nonsense"), &v), kMIDIUnknownProperty);
	CHECK_EQ(MIDIObjectGetIntegerProperty(src, kMIDIPropertyName, &v), kMIDIWrongPropertyType);
	CHECK_EQ(MIDIObjectGetIntegerProperty(0x7FFFFFFF, kMIDIPropertyUniqueID, &v), kMIDIObjectNotFound);
	CHECK_EQ(MIDIObjectSetIntegerProperty(src, CFSTR("x"), -5), noErr);
	CHECK_EQ(integer(src, CFSTR("x")), -5);
	CHECK_EQ(MIDIObjectSetStringProperty(src, kMIDIPropertyManufacturer, CFSTR("Maker")), noErr);
	CHECK(text(src, kMIDIPropertyManufacturer) == "Maker");
	const UInt8 raw[3] = { 0, 1, 255 };
	CFDataRef data = CFDataCreate(NULL, raw, 3), back = NULL;
	CHECK_EQ(MIDIObjectSetDataProperty(src, CFSTR("d"), data), noErr);
	CHECK_EQ(MIDIObjectGetDataProperty(src, CFSTR("d"), &back), noErr);
	CHECK(back && CFEqual(back, data));
	const void *k = CFSTR("k"), *d = data;
	CFDictionaryRef dict = CFDictionaryCreate(NULL, &k, &d, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks), dictBack = NULL;
	CHECK_EQ(MIDIObjectSetDictionaryProperty(src, CFSTR("dict"), dict), noErr);
	CHECK_EQ(MIDIObjectGetDictionaryProperty(src, CFSTR("dict"), &dictBack), noErr);
	CHECK(dictBack && CFEqual(dict, dictBack));
	CFPropertyListRef all = NULL;
	CHECK_EQ(MIDIObjectGetProperties(src, &all, true), noErr);
	CHECK(all && CFGetTypeID(all) == CFDictionaryGetTypeID() && CFDictionaryContainsKey((CFDictionaryRef)all, kMIDIPropertyUniqueID));
	CHECK_EQ(MIDIObjectRemoveProperty(src, CFSTR("x")), noErr);
	CHECK_EQ(MIDIObjectRemoveProperty(src, CFSTR("x")), kMIDIUnknownProperty);

	// Unique IDs
	const SInt32 id = integer(src, kMIDIPropertyUniqueID);
	CHECK(id != kMIDIInvalidUniqueID && id != integer(dst, kMIDIPropertyUniqueID));
	MIDIObjectRef found = 0;
	MIDIObjectType type = kMIDIObjectType_Other;
	CHECK_EQ(MIDIObjectFindByUniqueID(id, &found, &type), noErr);
	CHECK(found == src && type == kMIDIObjectType_Source);
	CHECK_EQ(MIDIObjectSetIntegerProperty(dst, kMIDIPropertyUniqueID, id), kMIDIIDNotUnique);
	CHECK_EQ(MIDIObjectSetIntegerProperty(src, kMIDIPropertyUniqueID, 0x10203040), noErr);
	CHECK_EQ(MIDIObjectFindByUniqueID(id, &found, &type), kMIDIObjectNotFound);
	CHECK_EQ(found, 0);
	CHECK_EQ(MIDIObjectFindByUniqueID(0x10203040, &found, &type), noErr);

	// Wrong objects
	MIDIPortRef in = 0;
	CHECK_EQ(MIDIInputPortCreate(client, CFSTR("in"), read, &sink, &in), noErr);
	CHECK_EQ(MIDIInputPortCreate(src, CFSTR("in"), read, &sink, &in), kMIDIInvalidClient);
	CHECK_EQ(MIDIOutputPortCreate(0, CFSTR("in"), &in), kMIDIInvalidClient);
	CHECK_EQ(MIDIPortConnectSource(in, dst, NULL), kMIDIWrongEndpointType);
	CHECK_EQ(MIDIPortConnectSource(in, 0x7FFFFFFF, NULL), kMIDIUnknownEndpoint);
	CHECK_EQ(MIDIPortConnectSource(out, src, NULL), kMIDIInvalidPort);
	CHECK_EQ(MIDIPortDisconnectSource(in, src), kMIDINoConnection);
	List note;
	note.add(0, { 0x90, 1, 1 });
	CHECK_EQ(MIDISend(out, src, note), kMIDIWrongEndpointType);
	CHECK_EQ(MIDISend(in, dst, note), kMIDIInvalidPort);
	CHECK_EQ(MIDISend(out, 0x7FFFFFFF, note), kMIDIUnknownEndpoint);
	CHECK_EQ(MIDIReceived(dst, note), kMIDIWrongEndpointType);
	CHECK_EQ(MIDIFlushOutput(src), kMIDIWrongEndpointType);
	CHECK_EQ(MIDIPortDispose(in), noErr);
	CHECK_EQ(MIDIPortDispose(in), kMIDIInvalidPort);

	CHECK_EQ(MIDIEndpointDispose(src), noErr);
	CHECK_EQ(MIDIEndpointDispose(src), kMIDIUnknownEndpoint);
	CHECK_EQ(MIDIEndpointDispose(dst), noErr);
	CHECK(waitFor([&] { return MIDISend(out, dst, note) == kMIDIUnknownEndpoint; }), "a disposed destination is unknown");
	CHECK_EQ(MIDIGetNumberOfSources(), sources);

	// A client takes everything it owns with it.
	MIDIClientRef other;
	CHECK_EQ(MIDIClientCreate(CFSTR("other"), NULL, NULL, &other), noErr);
	CHECK_EQ(MIDISourceCreate(other, CFSTR("gone"), &src), noErr);
	CHECK_EQ(MIDIClientDispose(other), noErr);
	CHECK_EQ(MIDIClientDispose(other), kMIDIInvalidClient);
	CHECK(!isSource(src));
	CFRelease(data); CFRelease(back); CFRelease(dict); CFRelease(dictBack); CFRelease(all);
}

static void external_devices()
{
	MIDIDeviceRef device = 0;
	MIDIEntityRef entity = 0, same = 0;
	const ItemCount before = MIDIGetNumberOfExternalDevices(), devices = MIDIGetNumberOfDevices(), sources = MIDIGetNumberOfSources();
	CHECK_EQ(MIDIExternalDeviceCreate(CFSTR("Synth"), CFSTR("Maker"), CFSTR("Model"), &device), noErr);
	CHECK_EQ(MIDIGetNumberOfExternalDevices(), before);
	CHECK_EQ(MIDIDeviceNewEntity(device, CFSTR("Port"), kMIDIProtocol_1_0, false, 1, 2, &entity), noErr);
	CHECK_EQ(MIDISetupAddExternalDevice(device), noErr);
	CHECK_EQ(MIDIGetNumberOfExternalDevices(), before + 1);
	CHECK_EQ(MIDIGetNumberOfDevices(), devices);
	CHECK_EQ(MIDIGetNumberOfSources(), sources);	// not reachable directly
	CHECK_EQ(MIDIDeviceGetNumberOfEntities(device), 1);
	CHECK_EQ(MIDIDeviceGetEntity(device, 0), entity);
	CHECK_EQ(MIDIDeviceGetEntity(device, 1), 0);
	CHECK_EQ(MIDIEntityGetNumberOfSources(entity), 1);
	CHECK_EQ(MIDIEntityGetNumberOfDestinations(entity), 2);
	const MIDIEndpointRef endpoint = MIDIEntityGetDestination(entity, 1);
	CHECK_EQ(MIDIEndpointGetEntity(endpoint, &same), noErr);
	CHECK_EQ(same, entity);
	CHECK_EQ(MIDIEntityGetDevice(entity, &same), noErr);
	CHECK_EQ(same, device);
	// Inherited, but not reported as its own.
	CHECK(text(endpoint, kMIDIPropertyManufacturer) == "Maker");
	CFPropertyListRef own = NULL;
	CHECK_EQ(MIDIObjectGetProperties(endpoint, &own, false), noErr);
	CHECK(own && !CFDictionaryContainsKey((CFDictionaryRef)own, kMIDIPropertyManufacturer));
	CHECK(text(MIDIEntityGetSource(entity, 0), kMIDIPropertyDisplayName) == "Synth Port", "%s", text(MIDIEntityGetSource(entity, 0), kMIDIPropertyDisplayName).c_str());
	MIDIObjectType type;
	CHECK_EQ(MIDIObjectFindByUniqueID(integer(endpoint, kMIDIPropertyUniqueID), &same, &type), noErr);
	CHECK_EQ(type, kMIDIObjectType_ExternalDestination);
	CHECK_EQ(MIDIEntityAddOrRemoveEndpoints(entity, 2, 0), noErr);
	CHECK_EQ(MIDIEntityGetNumberOfSources(entity), 2);
	CHECK_EQ(MIDIEntityGetNumberOfDestinations(entity), 0);

	// The setup survives a trip through its XML form.
	const SInt32 id = integer(device, kMIDIPropertyUniqueID);
	MIDISetupRef setup, again;
	CFDataRef xml = NULL;
	CHECK_EQ(MIDISetupCreate(&setup), noErr);
	CHECK_EQ(MIDISetupToData(setup, &xml), noErr);
	CHECK(xml && CFDataGetLength(xml) > 5 && !memcmp(CFDataGetBytePtr(xml), "<?xml", 5));
	CHECK_EQ(MIDISetupDispose(setup), noErr);
	CHECK_EQ(MIDISetupDispose(setup), kMIDIObjectNotFound);
	CHECK_EQ(MIDISetupRemoveExternalDevice(device), noErr);
	CHECK_EQ(MIDIGetNumberOfExternalDevices(), before);
	CHECK_EQ(MIDISetupFromData(xml, &again), noErr);
	CHECK_EQ(MIDISetupInstall(again), noErr);
	CHECK_EQ(MIDIGetNumberOfExternalDevices(), before + 1);
	CHECK_EQ(MIDIObjectFindByUniqueID(id, &same, &type), noErr);
	CHECK_EQ(type, kMIDIObjectType_ExternalDevice);
	CHECK_EQ(MIDIEntityGetNumberOfSources(MIDIDeviceGetEntity(same, 0)), 2);
	CHECK_EQ(MIDISetupRemoveExternalDevice(same), noErr);
	CFDataRef junk = CFDataCreate(NULL, (const UInt8*)"junk!", 5);
	CHECK_EQ(MIDISetupFromData(junk, &again), kMIDISetupFormatErr);
	CHECK_EQ(MIDISetupAddDevice(device), kMIDINotPermitted);

	MIDIDeviceRef unused;
	CHECK_EQ(MIDIDeviceCreate(NULL, CFSTR("a"), CFSTR("b"), CFSTR("c"), &unused), noErr);
	CHECK_EQ(MIDIDeviceDispose(unused), noErr);
	CHECK_EQ(MIDIDeviceDispose(unused), kMIDIObjectNotFound);
	CFRelease(xml); CFRelease(junk); CFRelease(own);
}

static std::vector<MIDIObjectAddRemoveNotification> notes;
static std::vector<std::string> noteProperties;
static int setupChanges, wrongThread;
static pthread_t mainThread;
static void notified(const MIDINotification* n, void* refCon)
{
	if (refCon != &notes || !pthread_equal(pthread_self(), mainThread))
		wrongThread++;
	if (n->messageID == kMIDIMsgSetupChanged)
		setupChanges++;
	if (n->messageID == kMIDIMsgObjectAdded || n->messageID == kMIDIMsgObjectRemoved)
	{
		if (n->messageSize != sizeof(MIDIObjectAddRemoveNotification))
			wrongThread++;
		notes.push_back(*(const MIDIObjectAddRemoveNotification*)n);
	}
	if (n->messageID == kMIDIMsgPropertyChanged)
	{
		char b[128] = "";
		CFStringGetCString(((const MIDIObjectPropertyChangeNotification*)n)->propertyName, b, sizeof(b), kCFStringEncodingUTF8);
		noteProperties.push_back(b);
	}
}

static void notifications()
{
	mainThread = pthread_self();
	MIDIClientRef observer, blockClient;
	static int blockCalls = 0;
	CHECK_EQ(MIDIClientCreate(CFSTR("observer"), notified, &notes, &observer), noErr);
	CHECK_EQ(MIDIClientCreateWithBlock(CFSTR("block"), &blockClient, ^(const MIDINotification*) { __sync_fetch_and_add(&blockCalls, 1); }), noErr);
	runUntil([] { return false; }, 0.1);
	notes.clear(); setupChanges = 0;
	MIDIEndpointRef src;
	MIDISourceCreate(client, CFSTR("S"), &src);
	usleep(50000);
	CHECK_EQ(notes.size(), 0);	// only the run loop delivers
	CHECK(runUntil([] { return notes.size() == 1 && setupChanges == 1; }));
	MIDIObjectSetIntegerProperty(src, CFSTR("mine"), 1);
	CHECK(runUntil([] { return noteProperties.size() == 1 && setupChanges == 2; }));
	CHECK(noteProperties.size() && noteProperties[0] == "mine");
	MIDIEndpointDispose(src);
	CHECK(runUntil([] { return notes.size() == 2 && setupChanges == 3; }));
	if (notes.size() == 2)
	{
		CHECK_EQ(notes[0].messageID, kMIDIMsgObjectAdded);
		CHECK(notes[0].child == src && notes[0].childType == kMIDIObjectType_Source && notes[0].parent == 0);
		CHECK_EQ(notes[1].messageID, kMIDIMsgObjectRemoved);
		CHECK_EQ(notes[1].child, src);
	}
	CHECK_EQ(wrongThread, 0);
	CHECK(waitFor([] { return blockCalls >= 6; }), "%d", blockCalls);
	CHECK_EQ(MIDIClientDispose(observer), noErr);
	CHECK_EQ(MIDIClientDispose(blockClient), noErr);
	const size_t before = notes.size();
	MIDISourceCreate(client, CFSTR("S"), &src);
	runUntil([] { return false; }, 0.1);
	CHECK_EQ(notes.size(), before);
	MIDIEndpointDispose(src);
}

// ---------------------------------------------------------------- MIDI

static void routing()
{
	Sink a, b;
	MIDIPortRef portA, portB;
	MIDIEndpointRef src, src2, dst;
	int tag1, tag2;
	MIDIInputPortCreate(client, CFSTR("a"), read, &a, &portA);
	MIDIInputPortCreate(client, CFSTR("b"), read, &b, &portB);
	MIDISourceCreate(client, CFSTR("1"), &src);
	MIDISourceCreate(client, CFSTR("2"), &src2);
	MIDIDestinationCreate(client, CFSTR("d"), read, &b, &dst);
	CHECK_EQ(MIDIPortConnectSource(portA, src, &tag1), noErr);
	CHECK_EQ(MIDIPortConnectSource(portA, src2, &tag2), noErr);
	List l;
	l.add(0, { 0x90, 60, 1 }).add(77, { 0x90, 61, 2, 0xF8 });
	CHECK_EQ(MIDIReceived(src, l), noErr);
	CHECK(waitFor([&] { return a.size() == 2; }));
	auto e = a.take();
	if (e.size() == 2)
	{
		CHECK(e[0].time == 0 && e[1].time == 77, "MIDIReceived leaves time stamps alone");
		CHECK(e[0].bytes == Bytes({ 0x90, 60, 1 }) && e[1].bytes == Bytes({ 0x90, 61, 2, 0xF8 }));
		CHECK(e[0].conn == &tag1);
	}
	MIDIReceived(src2, l);
	CHECK(waitFor([&] { return a.size() == 2; }));
	e = a.take();
	CHECK(e.size() == 2 && e[0].conn == &tag2);
	CHECK_EQ(b.size(), 0);

	// Zero means now for MIDISend.
	const uint64_t before = mach_absolute_time();
	CHECK_EQ(MIDISend(out, dst, List().add(0, { 0xC1, 5 })), noErr);
	CHECK(waitFor([&] { return b.size() == 1; }));
	e = b.take();
	CHECK(e.size() == 1 && e[0].time >= before && e[0].time <= e[0].arrived && e[0].bytes == Bytes({ 0xC1, 5 }) && !e[0].conn);

	CHECK_EQ(MIDIPortDisconnectSource(portA, src), noErr);
	MIDIReceived(src, l);
	MIDIReceived(src2, l);
	CHECK(waitFor([&] { return a.size() == 2; }));
	usleep(20000);
	CHECK_EQ(a.size(), 2);
	CHECK(a.take()[0].conn == &tag2);
	MIDIPortDispose(portA); MIDIPortDispose(portB);
	MIDIEndpointDispose(src); MIDIEndpointDispose(src2); MIDIEndpointDispose(dst);
}

static void scheduling()
{
	Sink sink;
	MIDIEndpointRef dst;
	MIDIDestinationCreate(client, CFSTR("d"), read, &sink, &dst);
	const uint64_t start = mach_absolute_time() + ticks(0.1);
	// Sent backwards and in pieces; two at each time.
	const int count = 200;
	for (int i = count - 1; i >= 0; i--)
		MIDISend(out, dst, List().add(start + ticks(i * 0.002), { 0xB0, Byte(i & 127), 0 }).add(start + ticks(i * 0.002), { 0xB0, Byte(i & 127), 1 }));
	MIDISend(out, dst, List().add(0, { 0xFE }));
	CHECK(waitFor([&] { return sink.size() == count + 1; }), "%zu", sink.size());
	auto e = sink.take();
	CHECK(e.size() && e[0].bytes == Bytes({ 0xFE }), "an immediate event does not wait for scheduled ones");
	bool ordered = true, early = false;
	std::vector<double> late;
	for (size_t i = 1; i < e.size(); i++)
	{
		ordered &= e[i].time == start + ticks((i - 1) * 0.002) && e[i].bytes == Bytes({ 0xB0, Byte((i - 1) & 127), 0, 0xB0, Byte((i - 1) & 127), 1 });
		early |= e[i].arrived < e[i].time;
		late.push_back(seconds(double(e[i].arrived) - double(e[i].time)));
	}
	std::sort(late.begin(), late.end());
	CHECK(ordered && !early);
	if (late.size() == count)
	{
		printf("  lateness: median %.0f us, 95%% %.0f us, max %.0f us\n", late[count / 2] * 1e6, late[count * 95 / 100] * 1e6, late.back() * 1e6);
		CHECK(late[count / 2] < 0.001, "median lateness %f", late[count / 2]);
	}

	// Late events go out at once and keep their time.
	const uint64_t past = mach_absolute_time() - ticks(1);
	MIDISend(out, dst, List().add(past, { 0xFA }));
	CHECK(waitFor([&] { return sink.size() == 1; }, 1));
	e = sink.take();
	CHECK(e.size() == 1 && e[0].time == past);

	// Flushing
	const uint64_t later = mach_absolute_time() + ticks(0.2);
	MIDISend(out, dst, List().add(later, { 0x90, 1, 1 }));
	CHECK_EQ(MIDIFlushOutput(dst), noErr);
	MIDISend(out, dst, List().add(later, { 0x90, 2, 1 }));
	CHECK(waitFor([&] { return sink.size() == 1; }));
	usleep(50000);
	e = sink.take();
	CHECK(e.size() == 1 && e[0].bytes[1] == 2);
	MIDISend(out, dst, List().add(mach_absolute_time() + ticks(0.05), { 0x90, 1, 1 }));
	CHECK_EQ(MIDIFlushOutput(0), noErr);
	usleep(100000);
	CHECK_EQ(sink.size(), 0);

	// A destination that schedules for itself gets events right away.
	CHECK_EQ(MIDIObjectSetIntegerProperty(dst, kMIDIPropertyAdvanceScheduleTimeMuSec, 1000), noErr);
	const uint64_t future = mach_absolute_time() + ticks(10);
	MIDISend(out, dst, List().add(future, { 0x90, 3, 1 }));
	CHECK(waitFor([&] { return sink.size() == 1; }, 1));
	e = sink.take();
	CHECK(e.size() == 1 && e[0].time == future);
	MIDIEndpointDispose(dst);
}

static void load()
{
	Sink sink;
	MIDIEndpointRef dst;
	MIDIDestinationCreate(client, CFSTR("d"), read, &sink, &dst);
	const int lists = 2000, per = 32;
	for (int i = 0; i < lists; i++)
	{
		List l;
		for (int k = 0; k < per; k++)
		{
			const int n = i * per + k;
			l.add(0, { 0xE0, Byte(n & 127), Byte((n >> 7) & 127) });
		}
		if (MIDISend(out, dst, l) != noErr)
			CHECK(false, "send %d", i);
	}
	size_t bytes = 0;
	bool ordered = true;
	int n = 0;
	waitFor([&] {
		for (auto& e : sink.take())
			for (size_t i = 0; i + 3 <= e.bytes.size(); i += 3, n++, bytes += 3)
				ordered &= e.bytes[i] == 0xE0 && (e.bytes[i + 1] | e.bytes[i + 2] << 7) == (n & 0x3FFF);
		return n >= lists * per;
	}, 20);
	CHECK_EQ(n, lists * per);
	CHECK(ordered);
	MIDIEndpointDispose(dst);
}

static void merging()
{
	Sink sink;
	MIDIEndpointRef dst;
	MIDIPortRef second;
	MIDIOutputPortCreate(client, CFSTR("second"), &second);
	MIDIDestinationCreate(client, CFSTR("d"), read, &sink, &dst);
	MIDISend(out, dst, List().add(0, { 0xF0, 1, 2 }));
	MIDISend(second, dst, List().add(0, { 0x90, 60, 1 }));
	MIDISend(second, dst, List().add(0, { 0xF8 }));
	MIDISend(out, dst, List().add(0, { 3, 4, 0xF7 }));
	CHECK(waitFor([&] { return sink.size() == 4; }));
	CHECK(joined(sink.take()) == Bytes({ 0xF0, 1, 2, 0xF8, 3, 4, 0xF7, 0x90, 60, 1 }), "another port must not cut into a system exclusive");
	// An abandoned one does not block the destination for good.
	MIDISend(out, dst, List().add(0, { 0xF0, 1 }));
	MIDISend(second, dst, List().add(0, { 0x90, 60, 2 }));
	CHECK(waitFor([&] { return sink.size() == 2; }, 3));
	MIDIPortDispose(second);
	MIDIEndpointDispose(dst);
}

static void conversion()
{
	Sink sink;
	MIDIEndpointRef v1, v2, bytes;
	MIDIDestinationCreateWithProtocol(client, CFSTR("1.0"), kMIDIProtocol_1_0, &v1, receive(&sink));
	MIDIDestinationCreateWithProtocol(client, CFSTR("2.0"), kMIDIProtocol_2_0, &v2, receive(&sink));
	MIDIDestinationCreate(client, CFSTR("bytes"), read, &sink, &bytes);
	CHECK_EQ(integer(v2, kMIDIPropertyProtocolID), kMIDIProtocol_2_0);
	auto up = [&](Bytes b, size_t count) {
		MIDISend(out, v2, List().add(1, b));
		waitFor([&] { std::lock_guard<std::mutex> l(sink.lock); return words(sink.events).size() >= count; }, 2);
		auto e = sink.take();
		CHECK(e.size() && e[0].bytes[0] == kMIDIProtocol_2_0);
		return words(e);
	};
	typedef std::vector<UInt32> W;
	// Values of appendix D of M2-104-UM.
	CHECK(up({ 0x92, 60, 1 }, 2) == W({ 0x40923C00, 0x02000000 }));
	CHECK(up({ 0x92, 60, 64 }, 2) == W({ 0x40923C00, 0x80000000 }));
	CHECK(up({ 0x92, 60, 0x57 }, 2) == W({ 0x40923C00, 0xAEBA0000 }));
	CHECK(up({ 0x92, 60, 127 }, 2) == W({ 0x40923C00, 0xFFFF0000 }));
	CHECK(up({ 0x92, 60, 0 }, 2) == W({ 0x40823C00, 0 }));
	CHECK(up({ 0xE0, 0, 64 }, 2) == W({ 0x40E00000, 0x80000000 }));
	CHECK(up({ 0xE0, 127, 127 }, 2) == W({ 0x40E00000, 0xFFFFFFFF }));
	CHECK(up({ 0xC3, 9 }, 2) == W({ 0x40C30000, 0x09000000 }));
	CHECK(up({ 0xB3, 0, 1, 0xB3, 32, 2, 0xC3, 9 }, 2) == W({ 0x40C30001, 0x09000102 }));
	CHECK(up({ 0xB0, 101, 0, 0xB0, 100, 2, 0xB0, 6, 64, 0xB0, 38, 0 }, 2) == W({ 0x40200002, 0x80000000 }));
	CHECK(up({ 0xB0, 99, 5, 0xB0, 98, 6, 0xB0, 6, 0 }, 2) == W({ 0x40300506, 0 }));
	CHECK(up({ 0xB0, 7, 127 }, 2) == W({ 0x40B00700, 0xFFFFFFFF }));
	CHECK(up({ 0xF8 }, 1) == W({ 0x10F80000 }));
	CHECK(up({ 0x90, 60, 64, 61, 64 }, 4) == W({ 0x40903C00, 0x80000000, 0x40903D00, 0x80000000 }), "running status");

	auto down = [&](const MIDIEventList* l, size_t count) {
		MIDISendEventList(out, bytes, l);
		waitFor([&] { std::lock_guard<std::mutex> g(sink.lock); return joined(sink.events).size() >= count; }, 2);
		return joined(sink.take());
	};
	UMP n(kMIDIProtocol_2_0);
	n.add(1, MIDI2NoteOn(0, 2, 60, 0, 0, 0x0100)).add(1, MIDI2PerNotePitchBend(0, 0, 60, 5)).add(1, MIDI2NoteOff(0, 2, 60, 0, 0, 0x8000))
		.add(1, MIDI2ProgramChange(0, 1, true, 7, 3, 4)).add(1, MIDI2RegisteredControl(0, 0, 0, 1, 0x80000000)).add(1, MIDI2PitchBend(0, 0, 0xFFFFFFFF));
	CHECK(down(n, 27) == Bytes({ 0x92, 60, 1, 0x82, 60, 64, 0xB1, 0, 3, 0xB1, 32, 4, 0xC1, 7, 0xB0, 101, 0, 0xB0, 100, 1, 0xB0, 6, 64, 0xB0, 38, 0, 0xE0, 127, 127 }));

	// System exclusives of any length, both ways, across packets.
	Bytes sysex(1, 0xF0);
	for (int i = 0; i < 100; i++)
		sysex.push_back(i);
	sysex.push_back(0xF7);
	MIDISend(out, v1, List().add(1, Bytes(sysex.begin(), sysex.begin() + 50)));
	MIDISend(out, v1, List().add(2, Bytes(sysex.begin() + 50, sysex.end())));
	waitFor([&] { std::lock_guard<std::mutex> l(sink.lock); auto w = words(sink.events); return w.size() && ((w[w.size() - 2] >> 20) & 0xF) == kMIDISysExStatusEnd; });
	auto w = words(sink.take());
	CHECK(w.size() >= 34 && (w[0] >> 20) == 0x301);
	UMP s(kMIDIProtocol_1_0);
	s.add(1, w);
	CHECK(down(s, sysex.size()) == sysex);
	CFDataRef d = NULL;
	CHECK_EQ(MIDIEventPacketSysexBytesForGroup(&s.list->packet[0], 0, &d), noErr);
	CHECK(d && Bytes(CFDataGetBytePtr(d), CFDataGetBytePtr(d) + CFDataGetLength(d)) == sysex);
	if (d) CFRelease(d);
	CHECK(MIDIEventPacketSysexBytesForGroup(&s.list->packet[0], 1, &d) != noErr);

	// 1.0 in, 1.0 out
	MIDISendEventList(out, v1, UMP(kMIDIProtocol_2_0).add(1, MIDI2ControlChange(4, 1, 7, 0xFFFFFFFF)));
	waitFor([&] { return sink.size() == 1; });
	CHECK(words(sink.take()) == W({ MIDI1UPControlChange(4, 1, 7, 127) }));
	MIDIEndpointDispose(v1); MIDIEndpointDispose(v2); MIDIEndpointDispose(bytes);
}

static void sysex()
{
	Sink sink;
	MIDIEndpointRef dst;
	MIDIDestinationCreate(client, CFSTR("d"), read, &sink, &dst);
	Bytes big(100000);
	big[0] = 0xF0;
	for (size_t i = 1; i + 1 < big.size(); i++)
		big[i] = i * 7 & 127;
	big.back() = 0xF7;
	static volatile int done;
	MIDISysexSendRequest r = {};
	r.destination = dst;
	r.data = big.data();
	r.bytesToSend = UInt32(big.size());
	r.completionProc = [](MIDISysexSendRequest* q) { if (q->complete && q->completionRefCon == &done) done = 1; };
	r.completionRefCon = (void*)&done;
	CHECK_EQ(MIDISendSysex(&r), noErr);
	CHECK(waitFor([] { return done == 1; }, 20));
	CHECK(r.bytesToSend == 0 && r.data == big.data() + big.size() && r.complete);
	waitFor([&] { std::lock_guard<std::mutex> l(sink.lock); size_t n = 0; for (auto& e : sink.events) n += e.bytes.size(); return n >= big.size(); });
	CHECK(joined(sink.take()) == big);

	// At the destination's speed, until the client gives up.
	MIDIObjectSetIntegerProperty(dst, kMIDIPropertyMaxSysExSpeed, 5000);
	done = 0;
	r.data = big.data(); r.bytesToSend = UInt32(big.size()); r.complete = false;
	CHECK_EQ(MIDISendSysex(&r), noErr);
	usleep(400000);
	r.complete = true;
	CHECK(waitFor([] { return done == 1; }));
	const size_t sent = big.size() - r.bytesToSend;
	CHECK(sent > 500 && sent <= 2600, "%zu bytes in 0.4 s", sent);
	r.destination = 0x7FFFFFFF;
	CHECK_EQ(MIDISendSysex(&r), kMIDIUnknownEndpoint);
	MIDIEndpointDispose(dst);
}

static void thru()
{
	Sink sink;
	MIDIEndpointRef src, dst;
	MIDISourceCreate(client, CFSTR("s"), &src);
	MIDIDestinationCreate(client, CFSTR("d"), read, &sink, &dst);
	struct { MIDIThruConnectionParams p; MIDIControlTransform c[3]; MIDIValueMap m[1]; } t;
	MIDIThruConnectionParamsInitialize(&t.p);
	CHECK_EQ(t.p.channelMap[15], 15);
	CHECK_EQ(t.p.highNote, 127);
	CHECK_EQ(MIDIThruConnectionParamsSize(&t.p), sizeof(t.p));
	t.p.numSources = t.p.numDestinations = 1;
	t.p.sources[0].endpointRef = src;
	t.p.destinations[0].endpointRef = dst;
	auto make = [&] { return CFDataCreate(NULL, (const UInt8*)&t, MIDIThruConnectionParamsSize(&t.p)); };
	CFDataRef d = make(), got = NULL;
	MIDIThruConnectionRef c = 0;
	CHECK_EQ(MIDIThruConnectionCreate(NULL, d, &c), noErr);
	auto pass = [&](Bytes b, size_t n) {
		MIDIReceived(src, List().add(1, b));
		waitFor([&] { std::lock_guard<std::mutex> l(sink.lock); return joined(sink.events).size() >= n; }, n ? 2 : 0.05);
		return joined(sink.take());
	};
	CHECK(pass({ 0x91, 1, 2 }, 3) == Bytes({ 0x91, 1, 2 }));
	CHECK_EQ(MIDIThruConnectionGetParams(c, &got), noErr);
	CHECK(got && ((const MIDIThruConnectionParams*)CFDataGetBytePtr(got))->sources[0].uniqueID == integer(src, kMIDIPropertyUniqueID));
	if (got) CFRelease(got);
	CFRelease(d);

	t.p.channelMap[1] = 5; t.p.channelMap[2] = 0xFF;
	t.p.lowNote = 10; t.p.highVelocity = 100;
	t.p.noteNumber = { kMIDITransform_Add, 12 };
	t.p.velocity = { kMIDITransform_Scale, 0x0800 };
	t.p.programChange = { kMIDITransform_FilterOut, 0 };
	t.p.filterOutBeatClock = 1;
	t.p.filterOutSysEx = 1;
	t.p.numControlTransforms = 3; t.p.numMaps = 1;
	t.c[0] = { kMIDIControlType_7Bit, kMIDIControlType_7Bit, 74, kMIDITransform_MapControl, 71 };
	t.c[1] = { kMIDIControlType_7Bit, kMIDIControlType_7Bit, 7, kMIDITransform_MapValue, 0 };
	t.c[2] = { kMIDIControlType_7Bit, kMIDIControlType_7Bit, 10, kMIDITransform_Add, 10 << 7 };
	for (int i = 0; i < 128; i++) t.m[0].value[i] = 127 - i;
	d = make();
	CHECK_EQ(MIDIThruConnectionSetParams(c, d), noErr);
	CHECK(pass({ 0x91, 60, 100 }, 3) == Bytes({ 0x95, 72, 50 }));
	CHECK(pass({ 0x92, 60, 100, 0x90, 5, 5, 0x90, 60, 101, 0xC0, 1, 0xF8, 0xFE }, 1) == Bytes({ 0xFE }));
	CHECK(pass({ 0xF0, 1, 2, 0xF7 }, 0).empty());
	CHECK(pass({ 0xB0, 74, 3 }, 3) == Bytes({ 0xB0, 71, 3 }));
	CHECK(pass({ 0xB0, 7, 100 }, 3) == Bytes({ 0xB0, 7, 27 }));
	CHECK(pass({ 0xB0, 10, 125 }, 3) == Bytes({ 0xB0, 10, 127 }));
	CHECK(pass({ 0xB0, 11, 5 }, 3) == Bytes({ 0xB0, 11, 5 }));
	CHECK_EQ(MIDIThruConnectionDispose(c), noErr);
	CHECK_EQ(MIDIThruConnectionDispose(c), kMIDIObjectNotFound);
	CHECK(pass({ 0x91, 60, 100 }, 0).empty());

	// Persistent connections are found by their owner.
	CHECK_EQ(MIDIThruConnectionCreate(CFSTR("org.darlinghq.gate"), d, &c), noErr);
	CFRelease(d);
	CHECK_EQ(MIDIThruConnectionFind(CFSTR("org.darlinghq.gate"), &d), noErr);
	CHECK(d && CFDataGetLength(d) >= 4);
	bool found = false;
	for (CFIndex i = 0; d && i < CFDataGetLength(d) / 4; i++)
	{
		const MIDIThruConnectionRef r = ((const MIDIThruConnectionRef*)CFDataGetBytePtr(d))[i];
		found |= r == c;
		MIDIThruConnectionDispose(r);
	}
	CHECK(found);
	if (d) CFRelease(d);
	t.p.version = 1;
	d = make();
	CHECK_EQ(MIDIThruConnectionCreate(NULL, d, &c), -50);
	CFRelease(d);
	MIDIEndpointDispose(src); MIDIEndpointDispose(dst);
}

// ---------------------------------------------------------------- two processes

enum { kPeerDestination = 0x44001122, kPeerSource = 0x44001123 };

// The other side: echoes what its virtual destination receives through its
// virtual source, 5000 microseconds later.
static MIDIEndpointRef peerSource;
static int peer()
{
	MIDIClientRef c;
	MIDIEndpointRef d, hidden;
	if (MIDIClientCreate(CFSTR("peer"), NULL, NULL, &c) || MIDISourceCreate(c, CFSTR("Peer out"), &peerSource)
		|| MIDIDestinationCreateWithBlock(c, CFSTR("Peer in"), &d, ^(const MIDIPacketList* l, void*) { MIDIReceived(peerSource, l); })
		|| MIDISourceCreate(c, CFSTR("Hidden"), &hidden) || MIDIObjectSetIntegerProperty(hidden, kMIDIPropertyPrivate, 1)
		|| !isSource(hidden)
		|| MIDIObjectSetIntegerProperty(peerSource, kMIDIPropertyUniqueID, kPeerSource)
		|| MIDIObjectSetIntegerProperty(d, kMIDIPropertyUniqueID, kPeerDestination))
		return 1;
	char b;
	while (::read(0, &b, 1) > 0) {}
	return 0;
}

static void two_processes()
{
	char path[1024];
	uint32_t size = sizeof(path);
	_NSGetExecutablePath(path, &size);
	int p[2];
	pipe(p);
	posix_spawn_file_actions_t actions;
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, p[0], 0);
	posix_spawn_file_actions_addclose(&actions, p[1]);
	char arg[] = "peer";
	char* argv[] = { path, arg, NULL };
	pid_t pid = 0;
	CHECK_EQ(posix_spawn(&pid, path, &actions, NULL, argv, environ), 0);
	close(p[0]);

	MIDIObjectRef src = 0, dst = 0;
	MIDIObjectType type;
	CHECK(waitFor([&] { return MIDIObjectFindByUniqueID(kPeerDestination, &dst, &type) == noErr; }, 20), "the peer's destination appears");
	CHECK_EQ(MIDIObjectFindByUniqueID(kPeerSource, &src, &type), noErr);
	CHECK(isSource(src) && isDestination(dst));
	CHECK(text(src, kMIDIPropertyName) == "Peer out");
	for (ItemCount i = 0; i < MIDIGetNumberOfSources(); i++)
		CHECK(text(MIDIGetSource(i), kMIDIPropertyName) != "Hidden");
	List l;
	l.add(0, { 0x90, 60, 1 });
	CHECK_EQ(MIDIReceived(src, l), kMIDINotPermitted);
	CHECK_EQ(MIDIEndpointDispose(src), kMIDINotPermitted);

	Sink sink;
	MIDIPortRef in;
	MIDIInputPortCreate(client, CFSTR("in"), read, &sink, &in);
	CHECK_EQ(MIDIPortConnectSource(in, src, &sink), noErr);
	const uint64_t start = mach_absolute_time() + ticks(0.05);
	const int count = 500;
	for (int i = 0; i < count; i++)
		MIDISend(out, dst, List().add(start + ticks(i * 0.001), { 0xE1, Byte(i & 127), Byte(i >> 7) }));
	CHECK(waitFor([&] { return sink.size() >= count; }), "%zu", sink.size());
	auto e = sink.take();
	CHECK_EQ(e.size(), count);
	bool ordered = true;
	double worst = 0, sum = 0;
	for (size_t i = 0; i < e.size(); i++)
	{
		ordered &= e[i].bytes == Bytes({ 0xE1, Byte(i & 127), Byte(i >> 7) }) && e[i].time == start + ticks(i * 0.001);
		const double late = seconds(double(e[i].arrived) - double(e[i].time));
		worst = std::max(worst, late);
		sum += late;
	}
	CHECK(ordered);
	printf("  round trip through both processes: mean %.0f us, max %.0f us\n", sum / count * 1e6, worst * 1e6);

	// The other process ends: its endpoints go, with a notification.
	MIDIClientRef observer;
	notes.clear();
	mainThread = pthread_self();
	MIDIClientCreate(CFSTR("observer"), notified, &notes, &observer);
	close(p[1]);
	int status = -1;
	waitpid(pid, &status, 0);
	CHECK_EQ(status, 0);
	CHECK(runUntil([&] { return std::any_of(notes.begin(), notes.end(), [&](auto& n) { return n.messageID == kMIDIMsgObjectRemoved && n.child == src; }); }));
	CHECK(!isSource(src) && !isDestination(dst));
	CHECK_EQ(MIDIObjectFindByUniqueID(kPeerSource, &src, &type), kMIDIObjectNotFound);
	CHECK_EQ(MIDIPortDisconnectSource(in, src), kMIDIUnknownEndpoint);
	MIDIClientDispose(observer);
	MIDIPortDispose(in);
}

int main(int argc, char** argv)
{
	mach_timebase_info(&tb);
	if (argc > 1 && !strcmp(argv[1], "peer"))
		return peer();
	CASE(packet_lists);
	CASE(visitor);
	const OSStatus e = MIDIClientCreate(CFSTR("gate"), NULL, NULL, &client);
	if (e || MIDIOutputPortCreate(client, CFSTR("out"), &out))
	{
		printf("no MIDI server: %d\n", (int)e);
		return 1;
	}
	CASE(objects);
	CASE(external_devices);
	CASE(notifications);
	CASE(routing);
	CASE(scheduling);
	CASE(load);
	CASE(merging);
	CASE(conversion);
	CASE(sysex);
	CASE(thru);
	CASE(two_processes);
	return CHECK_DONE();
}
