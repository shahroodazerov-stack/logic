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

#ifndef COREMIDI_CONNECTION_H
#define COREMIDI_CONNECTION_H
#include "Conversion.h"
#include "Wire.h"
#include <atomic>
#include <memory>
#include <mutex>

struct Reply
{
	WireMessage m = {};
	CFDataRef data = nullptr;
	Reply() = default;
	Reply(const Reply&) = delete;
	~Reply() { if (data) CFRelease(data); }
	CFPropertyListRef copyPropertyList() const;
};

// This process's link to midiserver, made when first needed.
class Connection
{
public:
	// Null if the server cannot be reached.
	static std::shared_ptr<Connection> get();
	~Connection();

	// Requests reach the server in the order they are made, sends included.
	OSStatus call(uint32_t op, uint32_t id, int32_t a, int32_t b, int32_t c, const void* payload, size_t size, Reply& reply);
	OSStatus send(uint32_t op, uint32_t id, int32_t a, int32_t b, const void* payload, size_t size);
	bool alive() const { return !m_dead; }

private:
	bool open();
	bool write(const WireMessage& m, const void* payload);
	static void* receive(void* self);

	int m_control = -1, m_events = -1;
	std::mutex m_callLock, m_writeLock;
	std::atomic<bool> m_dead { false };
};

OSStatus midiCall(uint32_t op, uint32_t id = 0, int32_t a = 0, int32_t b = 0, int32_t c = 0, const void* payload = nullptr, size_t size = 0);
OSStatus midiCall(Reply& reply, uint32_t op, uint32_t id = 0, int32_t a = 0, int32_t b = 0, int32_t c = 0, const void* payload = nullptr, size_t size = 0);
OSStatus midiCallString(Reply& reply, uint32_t op, uint32_t id, int32_t a, int32_t b, CFStringRef payload);
OSStatus midiCallPlist(Reply& reply, uint32_t op, uint32_t id, int32_t a, int32_t b, int32_t c, CFPropertyListRef payload);

// What to do with the server's events; called on the receiving thread.
void midiEvent(const WireMessage& m, const void* payload, size_t size);

#endif
