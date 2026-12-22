/*
 This file is part of Darling.

 Copyright (C) 2019 Lubos Dolezel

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

#ifndef COREAUDIO_HAL_H
#define COREAUDIO_HAL_H
#include "IOEngine.h"
#include <CoreAudio/AudioHardware.h>
#include <CoreFoundation/CoreFoundation.h>
#include <atomic>
#include <map>

// The hardware abstraction layer's objects.
//
// Every object field is guarded by the one object lock. It is only ever held
// for short bookkeeping: never while calling client code, waiting for the
// server or taking an engine's lock (engine locks come first).
std::mutex& halLock();

// A property value on its way to the caller.
struct Value
{
	std::vector<uint8_t> bytes;
	size_t unit = 0;		// element size of an array, which may be returned in part
	void* inOut = nullptr;		// caller's buffer, for properties that also read it
	UInt32 inOutSize = 0;
	void (*release)(CFTypeRef) = CFRelease;
	CFTypeRef object = nullptr;	// owned; handed to the caller, who releases it

	Value() = default;
	Value(const Value&) = delete;
	~Value() { if (object) release(object); }

	template <typename T> OSStatus set(const T& v)
	{
		const auto* p = reinterpret_cast<const uint8_t*>(&v);
		bytes.assign(p, p + sizeof(T));
		return noErr;
	}
	template <typename T> OSStatus set(const std::vector<T>& v)
	{
		const auto* p = reinterpret_cast<const uint8_t*>(v.data());
		bytes.assign(p, p + v.size() * sizeof(T));
		unit = sizeof(T);
		return noErr;
	}
	OSStatus setObject(CFTypeRef owned)
	{
		object = owned;
		return set(owned);
	}
	OSStatus setString(const std::string& s)
	{
		return setObject(CFStringCreateWithBytes(nullptr, reinterpret_cast<const UInt8*>(s.data()), s.size(), kCFStringEncodingUTF8, false));
	}
	OSStatus setCString(const std::string& s)
	{
		bytes.assign(s.c_str(), s.c_str() + s.size() + 1);
		unit = 1;
		return noErr;
	}
};

typedef AudioObjectPropertyAddress Address;

class Object
{
public:
	Object(AudioObjectID id, AudioClassID cls, AudioClassID base) : m_id(id), m_class(cls), m_base(base) {}
	virtual ~Object() = default;

	AudioObjectID id() const { return m_id; }
	AudioClassID objectClass() const { return m_class; }

	// Called with the object lock held.
	virtual OSStatus get(const Address& a, UInt32 qualifierSize, const void* qualifier, Value& out);
	virtual bool settable(const Address& a) { return false; }
	// Called without it.
	virtual OSStatus set(const Address& a, UInt32 size, const void* data) { return kAudioHardwareUnsupportedOperationError; }
	virtual void show();
protected:
	virtual AudioObjectID owner() const { return kAudioObjectSystemObject; }
	virtual std::string name() const = 0;
	virtual std::vector<AudioObjectID> owned(AudioObjectPropertyScope) const { return {}; }
	const AudioObjectID m_id;
	const AudioClassID m_class, m_base;
};

// Announces changed properties of `object` to its listeners, asynchronously.
void notify(AudioObjectID object, const std::vector<Address>& changes);
OSStatus addListener(AudioObjectID object, const Address& a, AudioObjectPropertyListenerProc proc, void* clientData,
	dispatch_queue_t queue, AudioObjectPropertyListenerBlock block);
OSStatus removeListener(AudioObjectID object, const Address& a, AudioObjectPropertyListenerProc proc, void* clientData,
	dispatch_queue_t queue, AudioObjectPropertyListenerBlock block);

// A PulseAudio sink or source.
struct Endpoint
{
	std::string name, description, vendor, bus, form;
	UInt32 channels = 0;
	pa_channel_map map = {};
	double rate = 0;
	pa_cvolume volume = {};
	bool muted = false;
	pa_usec_t latency = 0;
	bool present = false;
};

class Device;

class Stream : public Object
{
public:
	Stream(AudioObjectID id, Device* device, bool input)
	: Object(id, kAudioStreamClassID, kAudioObjectClassID), m_device(device), m_input(input) {}
	OSStatus get(const Address& a, UInt32 qualifierSize, const void* qualifier, Value& out) override;
	bool settable(const Address& a) override;
	OSStatus set(const Address& a, UInt32 size, const void* data) override;
protected:
	AudioObjectID owner() const override;
	std::string name() const override;
private:
	Device* const m_device;
	const bool m_input;
};

class Device : public Object
{
public:
	// An aggregate combines the output of one device with the input of another.
	Device(AudioObjectID id, const std::string& uid, bool aggregate, AudioObjectID outputStream, AudioObjectID inputStream);
	~Device();

	OSStatus get(const Address& a, UInt32 qualifierSize, const void* qualifier, Value& out) override;
	bool settable(const Address& a) override;
	OSStatus set(const Address& a, UInt32 size, const void* data) override;
	void show() override;

	OSStatus createProc(AudioDeviceIOProc proc, void* clientData, AudioDeviceIOBlock block, AudioDeviceIOProcID* outID);
	OSStatus destroyProc(AudioDeviceIOProcID id);
	OSStatus start(AudioDeviceIOProcID id, AudioTimeStamp* when, UInt32 flags);
	OSStatus stop(AudioDeviceIOProcID id);
	OSStatus currentTime(AudioTimeStamp* out);
	OSStatus translate(const AudioTimeStamp* in, AudioTimeStamp* out);
	OSStatus nearestStart(AudioTimeStamp* when, UInt32 flags);

	const std::string& uid() const { return m_uid; }
	bool aggregate() const { return m_class == kAudioAggregateDeviceClassID; }
	// With the object lock held:
	bool alive() const;
	const Endpoint& endpoint(bool input) const { return *(input ? m_input : m_output); }
	bool has(bool input) const { return (input ? m_input : m_output) && (input ? m_input : m_output)->channels; }
	AudioStreamBasicDescription format(bool input) const;
	bool active() const { return m_engine != nullptr; }
	double sampleRate() const { return m_rate; }

	std::shared_ptr<Endpoint> m_output, m_input;
	std::string m_name, m_master;
	std::vector<Device*> m_subdevices;
	CFDictionaryRef m_composition = nullptr;
	double m_rate = 0;
protected:
	std::string name() const override { return m_name; }
	std::vector<AudioObjectID> owned(AudioObjectPropertyScope scope) const override;
private:
	struct Proc
	{
		IOProcEntry entry;
		bool running;
	};
	bool running() const;
	bool inputScope(const Address& a) const;
	OSStatus ensureEngine(std::shared_ptr<IOEngine>* out);
	void publish(const std::shared_ptr<IOEngine>& engine);
	void retire(const std::shared_ptr<IOEngine>& engine);
	OSStatus reconfigure(double rate, UInt32 frames);
	void engineEvent(IOEngine* engine, IOEngine::Event event);

	const std::string m_uid;
	const AudioObjectID m_streams[2];	// output, input
	UInt32 m_frames = 512;
	std::map<AudioDeviceIOProcID, Proc> m_procs;
	uintptr_t m_nextProc = 1;
	std::shared_ptr<IOEngine> m_engine;
	os_workgroup_interval_t m_workgroup = nullptr;	// of the I/O thread, whichever engine runs it
	os_workgroup_interval_t workgroup();
};

// Keeps the device list in step with the PulseAudio server.
class Server : public PulseConnection
{
public:
	static Server& shared();
	// Waits for the first enumeration, or for the server to prove unreachable.
	void waitForDevices();
	OSStatus setDefault(bool input, const std::string& name);
	OSStatus setVolume(bool input, const std::string& name, const pa_cvolume& volume);
	OSStatus setMute(bool input, const std::string& name, bool mute);
private:
	struct Snapshot
	{
		std::vector<Endpoint> sinks, sources;
		std::string defaultSink, defaultSource;
	};
	void ready() override;
	void disconnected() override;
	bool reconnects() const override { return true; }
	void refresh();
	void step(pa_operation* op);
	void finish();
	OSStatus wait(const std::function<pa_operation*(pa_context_success_cb_t, void*)>& start);

	Snapshot m_next;
	bool m_refreshing = false, m_again = false;
	std::atomic<bool> m_enumerated{false};
	bool m_up = false;
};

// Installs a new set of endpoints; null pointers mean the server is gone.
void updateDevices(const std::vector<Endpoint>& sinks, const std::vector<Endpoint>& sources,
	const std::string& defaultSink, const std::string& defaultSource);

// Object lookup, after making sure the device list is current.
Object* findObject(AudioObjectID id);
Device* findDevice(AudioObjectID id);
OSStatus createAggregate(CFDictionaryRef description, AudioObjectID* outID);
OSStatus destroyAggregate(AudioObjectID id);

#endif
