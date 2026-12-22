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
#include <cerrno>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <servers/bootstrap.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <unistd.h>
#include <vector>

CFPropertyListRef Reply::copyPropertyList() const
{
	return data ? CFPropertyListCreateWithData(nullptr, data, kCFPropertyListImmutable, nullptr, nullptr) : nullptr;
}

static bool readAll(int fd, void* data, size_t size)
{
	auto* p = static_cast<char*>(data);
	while (size)
	{
		const ssize_t n = recv(fd, p, size, 0);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return false;
		p += n;
		size -= n;
	}
	return true;
}

// Has launchd start the server if need be and waits for its answer.
static bool wakeServer()
{
	mach_port_t service, reply;
	if (bootstrap_look_up(bootstrap_port, kMIDIServerName, &service) != KERN_SUCCESS)
		return false;
	bool ok = false;
	if (mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &reply) == KERN_SUCCESS)
	{
		struct { mach_msg_header_t header; mach_msg_trailer_t trailer; } m = {};
		m.header.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE);
		m.header.msgh_size = sizeof(m.header);
		m.header.msgh_remote_port = service;
		m.header.msgh_local_port = reply;
		ok = mach_msg(&m.header, MACH_SEND_MSG | MACH_RCV_MSG | MACH_RCV_TIMEOUT, sizeof(m.header), sizeof(m), reply, 30000, MACH_PORT_NULL) == KERN_SUCCESS;
		mach_port_mod_refs(mach_task_self(), reply, MACH_PORT_RIGHT_RECEIVE, -1);
	}
	mach_port_deallocate(mach_task_self(), service);
	return ok;
}

static int connectSocket()
{
	const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	sockaddr_un address = {};
	address.sun_family = AF_UNIX;
	strlcpy(address.sun_path, kMIDIServerSocket, sizeof(address.sun_path));
	const int on = 1;
	setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
	if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0)
		return fd;
	close(fd);
	return -1;
}

std::shared_ptr<Connection> Connection::get()
{
	static std::mutex lock;
	static std::shared_ptr<Connection>& current = *new std::shared_ptr<Connection>;
	std::lock_guard<std::mutex> l(lock);
	if (current && current->alive())
		return current;
	auto c = std::make_shared<Connection>();
	if (!c->open())
		return nullptr;
	current = c;
	pthread_t thread;
	if (pthread_create(&thread, nullptr, receive, new std::shared_ptr<Connection>(c)))
	{
		current = nullptr;
		return nullptr;
	}
	pthread_detach(thread);
	return c;
}

Connection::~Connection()
{
	if (m_control >= 0)
		close(m_control);
	if (m_events >= 0)
		close(m_events);
}

bool Connection::open()
{
	if (!wakeServer() || (m_control = connectSocket()) < 0 || (m_events = connectSocket()) < 0)
		return false;
	Reply r;
	if (call(kOpHello, 0, 0, 0, 0, nullptr, 0, r) != noErr)
		return false;
	// The server answers every change after this one with events.
	const WireMessage attach = { sizeof(attach), kOpAttachEvents, r.m.id };
	return ::send(m_events, &attach, sizeof(attach), 0) == sizeof(attach);
}

bool Connection::write(const WireMessage& m, const void* payload)
{
	iovec v[2] = { { const_cast<WireMessage*>(&m), sizeof(m) }, { const_cast<void*>(payload), m.size - sizeof(m) } };
	std::lock_guard<std::mutex> l(m_writeLock);
	int i = 0;
	while (i < 2 && !m_dead)
	{
		if (!v[i].iov_len)
		{
			i++;
			continue;
		}
		ssize_t n = writev(m_control, v + i, 2 - i);
		if (n < 0)
		{
			if (errno == EINTR)
				continue;
			m_dead = true;
			break;
		}
		for (; n; )
		{
			const size_t k = std::min<size_t>(n, v[i].iov_len);
			v[i].iov_base = static_cast<char*>(v[i].iov_base) + k;
			v[i].iov_len -= k;
			n -= k;
			if (!v[i].iov_len && i < 1)
				i++;
		}
	}
	return !m_dead;
}

OSStatus Connection::send(uint32_t op, uint32_t id, int32_t a, int32_t b, const void* payload, size_t size)
{
	const WireMessage m = { uint32_t(sizeof(m) + size), op, id, a, b, 0 };
	return write(m, payload) ? noErr : kMIDIMessageSendErr;
}

OSStatus Connection::call(uint32_t op, uint32_t id, int32_t a, int32_t b, int32_t c, const void* payload, size_t size, Reply& reply)
{
	if (size > kMaxMessage - sizeof(WireMessage))
		return paramErr;
	const WireMessage m = { uint32_t(sizeof(m) + size), op, id, a, b, c };
	std::lock_guard<std::mutex> l(m_callLock);
	if (!write(m, payload) || !readAll(m_control, &reply.m, sizeof(reply.m)) || reply.m.size < sizeof(reply.m))
	{
		m_dead = true;
		return kMIDIMessageSendErr;
	}
	if (const size_t extra = reply.m.size - sizeof(reply.m))
	{
		CFMutableDataRef d = CFDataCreateMutable(nullptr, 0);
		CFDataSetLength(d, extra);
		reply.data = d;
		if (!readAll(m_control, CFDataGetMutableBytePtr(d), extra))
		{
			m_dead = true;
			return kMIDIMessageSendErr;
		}
	}
	return OSStatus(reply.m.op);
}

void* Connection::receive(void* arg)
{
	std::unique_ptr<std::shared_ptr<Connection>> self(static_cast<std::shared_ptr<Connection>*>(arg));
	pthread_setname_np("com.apple.coremidi");
	mach_timebase_info_data_t tb;
	mach_timebase_info(&tb);
	const uint32_t ms = uint32_t(1000000ull * tb.denom / tb.numer);
	thread_time_constraint_policy_data_t policy = { ms, ms / 5, ms, 1 };
	thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY, reinterpret_cast<thread_policy_t>(&policy), THREAD_TIME_CONSTRAINT_POLICY_COUNT);

	const int fd = (*self)->m_events;
	std::vector<UInt32> payload;
	WireMessage m;
	while (readAll(fd, &m, sizeof(m)) && m.size >= sizeof(m))
	{
		payload.resize((m.size - sizeof(m) + 3) / 4);
		if (!readAll(fd, payload.data(), m.size - sizeof(m)))
			break;
		midiEvent(m, payload.data(), m.size - sizeof(m));
	}
	(*self)->m_dead = true;
	return nullptr;
}

OSStatus midiCall(Reply& reply, uint32_t op, uint32_t id, int32_t a, int32_t b, int32_t c, const void* payload, size_t size)
{
	auto connection = Connection::get();
	return connection ? connection->call(op, id, a, b, c, payload, size, reply) : OSStatus(kMIDIServerStartErr);
}

OSStatus midiCall(uint32_t op, uint32_t id, int32_t a, int32_t b, int32_t c, const void* payload, size_t size)
{
	Reply reply;
	return midiCall(reply, op, id, a, b, c, payload, size);
}

OSStatus midiCallString(Reply& reply, uint32_t op, uint32_t id, int32_t a, int32_t b, CFStringRef s)
{
	CFDataRef d = s ? CFStringCreateExternalRepresentation(nullptr, s, kCFStringEncodingUTF8, '?') : nullptr;
	const OSStatus e = midiCall(reply, op, id, a, b, 0, d ? CFDataGetBytePtr(d) : nullptr, d ? CFDataGetLength(d) : 0);
	if (d)
		CFRelease(d);
	return e;
}

OSStatus midiCallPlist(Reply& reply, uint32_t op, uint32_t id, int32_t a, int32_t b, int32_t c, CFPropertyListRef p)
{
	CFDataRef d = CFPropertyListCreateData(nullptr, p, kCFPropertyListBinaryFormat_v1_0, 0, nullptr);
	if (!d)
		return paramErr;
	const OSStatus e = midiCall(reply, op, id, a, b, c, CFDataGetBytePtr(d), CFDataGetLength(d));
	CFRelease(d);
	return e;
}
