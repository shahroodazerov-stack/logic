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

#include "Alsa.h"
#include <algorithm>
#include <cstring>
#include <elfcalls.h>

extern "C" struct elf_calls* _elfcalls;

// From the ALSA sequencer's documented interface.
enum
{
	kOpenDuplex = 3, kNonblock = 1,
	kCapRead = 1 << 0, kCapWrite = 1 << 1, kCapSubsRead = 1 << 5, kCapSubsWrite = 1 << 6, kCapNoExport = 1 << 7,
	kPortTypeMIDIGeneric = 1 << 1, kPortTypeApplication = 1 << 20,
	kEventClientStart = 60, kEventPortChange = 65, kEventSysex = 130, kEventNone = 255,
	kQueueDirect = 253,
	kSystemClient = 0, kSystemAnnounce = 1,
	kLinuxEAGAIN = 11
};
static const size_t kCoderSize = 1024;

const AlsaFunctions* AlsaFunctions::host()
{
	static AlsaFunctions f;
	static const bool ok = [] {
		void* lib = _elfcalls->dlopen("libasound.so.2");
		if (!lib)
			return false;
#define F(ret, name, args) if (!(f.name = reinterpret_cast<ret (*) args>(_elfcalls->dlsym(lib, #name)))) return false;
		ALSA_FUNCTIONS(F)
#undef F
		return true;
	}();
	return ok ? &f : nullptr;
}

AlsaDriver::~AlsaDriver()
{
	for (auto& e : m_encoders)
		m_alsa.snd_midi_event_free(e.second);
	if (m_decoder)
		m_alsa.snd_midi_event_free(m_decoder);
	if (m_seq)
		m_alsa.snd_seq_close(m_seq);
}

bool AlsaDriver::open()
{
	if (m_seq)
		return true;
	if (m_alsa.snd_seq_open(&m_seq, "default", kOpenDuplex, kNonblock) < 0)
	{
		m_seq = nullptr;
		return false;
	}
	m_alsa.snd_seq_set_client_name(m_seq, "Core MIDI");
	m_alsa.snd_seq_set_client_pool_input(m_seq, 2000);
	m_alsa.snd_seq_set_client_pool_output(m_seq, 2000);
	m_port = m_alsa.snd_seq_create_simple_port(m_seq, "Core MIDI", kCapRead | kCapWrite | kCapNoExport, kPortTypeMIDIGeneric | kPortTypeApplication);
	if (m_port < 0 || m_alsa.snd_midi_event_new(kCoderSize, &m_decoder) < 0)
	{
		m_alsa.snd_seq_close(m_seq);
		m_seq = nullptr;
		return false;
	}
	m_alsa.snd_midi_event_no_status(m_decoder, 1);
	m_alsa.snd_seq_connect_from(m_seq, m_port, kSystemClient, kSystemAnnounce);
	return true;
}

void AlsaDriver::scan()
{
	if (!open())
		return;
	struct Client { std::string key, name; std::vector<EntityDescription> ports; };
	std::vector<Client> clients;
	std::map<std::string, int> seen;
	void *client, *port;
	m_alsa.snd_seq_client_info_malloc(&client);
	m_alsa.snd_seq_port_info_malloc(&port);
	m_alsa.snd_seq_client_info_set_client(client, -1);
	while (m_alsa.snd_seq_query_next_client(m_seq, client) >= 0)
	{
		const int id = m_alsa.snd_seq_client_info_get_client(client);
		if (id == kSystemClient || id == m_alsa.snd_seq_client_id(m_seq))
			continue;
		Client c;
		c.name = m_alsa.snd_seq_client_info_get_name(client);
		m_alsa.snd_seq_port_info_set_client(port, id);
		m_alsa.snd_seq_port_info_set_port(port, -1);
		while (m_alsa.snd_seq_query_next_port(m_seq, port) >= 0)
		{
			const unsigned caps = m_alsa.snd_seq_port_info_get_capability(port);
			const bool source = (caps & (kCapRead | kCapSubsRead)) == (kCapRead | kCapSubsRead);
			const bool destination = (caps & (kCapWrite | kCapSubsWrite)) == (kCapWrite | kCapSubsWrite);
			if ((caps & kCapNoExport) || (!source && !destination))
				continue;
			c.ports.push_back({ m_alsa.snd_seq_port_info_get_name(port), { id, m_alsa.snd_seq_port_info_get_port(port) }, source, destination });
		}
		if (c.ports.empty())
			continue;
		// Client numbers change when a device returns; its name does not.
		const int n = ++seen[c.name];
		c.key = n > 1 ? c.name + "#" + std::to_string(n) : c.name;
		clients.push_back(std::move(c));
	}
	m_alsa.snd_seq_port_info_free(port);
	m_alsa.snd_seq_client_info_free(client);

	std::set<Address> present;
	for (const Client& c : clients)
		for (const EntityDescription& p : c.ports)
			present.insert({ p.handle[0], p.handle[1] });
	const auto gone = [&](const Address& a) { return !present.count(a); };
	std::erase_if(m_listening, gone);
	std::erase_if(m_connected, gone);

	m_sources.clear();
	for (auto it = m_devices.begin(); it != m_devices.end(); )
	{
		if (std::any_of(clients.begin(), clients.end(), [&](const Client& c) { return c.key == it->first; }))
		{
			++it;
			continue;
		}
		Object* device = it->second;
		it = m_devices.erase(it);
		m_server.deviceOffline(device);
	}
	for (const Client& c : clients)
	{
		Object* device = m_server.deviceOnline(this, c.key, c.name, "", c.name, c.ports);
		m_devices[c.key] = device;
		for (Object* e : device->children)
			for (Object* p : e->children)
				if (p->type == kMIDIObjectType_Source)
					m_sources[{ p->handle[0], p->handle[1] }] = p;
	}
}

void AlsaDriver::addDescriptors(std::vector<int>& read, std::vector<int>& write)
{
	if (!m_seq)
		return;
	for (short events : { POLLIN, POLLOUT })
	{
		if (events == POLLOUT && m_outgoing.empty())
			continue;
		pollfd fds[4];
		const int n = m_alsa.snd_seq_poll_descriptors(m_seq, fds, 4, events);
		for (int i = 0; i < n; i++)
			(events == POLLIN ? read : write).push_back(fds[i].fd);
	}
}

void AlsaDriver::service()
{
	if (!m_seq)
		return;
	bool changed = false;
	AlsaEvent* e;
	for (int r; (r = m_alsa.snd_seq_event_input(m_seq, &e)) != -kLinuxEAGAIN; )
	{
		if (r < 0 || !e)
		{
			// The kernel's queue overflowed; what it still has is valid.
			if (r == -28)
				continue;
			break;
		}
		if (e->source[0] == kSystemClient && e->type >= kEventClientStart && e->type <= kEventPortChange)
		{
			changed = true;
			continue;
		}
		auto it = m_sources.find({ e->source[0], e->source[1] });
		if (it == m_sources.end())
			continue;
		if (e->type == kEventSysex)
		{
			m_server.received(it->second, static_cast<const Byte*>(e->external.data), e->external.length);
			continue;
		}
		Byte bytes[32];
		const long n = m_alsa.snd_midi_event_decode(m_decoder, bytes, sizeof(bytes), e);
		if (n > 0)
			m_server.received(it->second, bytes, n);
	}
	if (changed)
		scan();
	output();
}

void AlsaDriver::output()
{
	while (!m_outgoing.empty())
	{
		Outgoing& o = m_outgoing.front();
		if (!o.data.empty())
			o.event.external.data = o.data.data();
		if (m_alsa.snd_seq_event_output_direct(m_seq, &o.event) == -kLinuxEAGAIN)
			return;
		m_outgoing.pop_front();
	}
}

void AlsaDriver::send(Object* destination, const Byte* data, size_t length)
{
	if (!m_seq)
		return;
	const Address a(destination->handle[0], destination->handle[1]);
	// Hardware ports are only opened by a subscription.
	if (m_connected.insert(a).second)
		m_alsa.snd_seq_connect_to(m_seq, m_port, a.first, a.second);
	void*& encoder = m_encoders[a];
	if (!encoder && m_alsa.snd_midi_event_new(kCoderSize, &encoder) < 0)
	{
		encoder = nullptr;
		return;
	}
	while (length)
	{
		Outgoing o = {};
		const long n = m_alsa.snd_midi_event_encode(encoder, data, length, &o.event);
		if (n <= 0)
			break;
		data += n;
		length -= n;
		if (o.event.type == kEventNone)
			continue;
		o.event.queue = kQueueDirect;
		o.event.source[1] = m_port;
		o.event.destination[0] = a.first;
		o.event.destination[1] = a.second;
		if (o.event.type == kEventSysex)
		{
			auto* bytes = static_cast<const Byte*>(o.event.external.data);
			o.data.assign(bytes, bytes + o.event.external.length);
		}
		m_outgoing.push_back(std::move(o));
	}
	output();
}

void AlsaDriver::flush(Object* destination)
{
	const Address a(destination->handle[0], destination->handle[1]);
	std::erase_if(m_outgoing, [&](const Outgoing& o) { return o.event.destination[0] == a.first && o.event.destination[1] == a.second; });
	auto it = m_encoders.find(a);
	if (it != m_encoders.end())
		m_alsa.snd_midi_event_reset_encode(it->second);
}

void AlsaDriver::enable(Object* source, bool enabled)
{
	const Address a(source->handle[0], source->handle[1]);
	if (!m_seq || enabled == bool(m_listening.count(a)))
		return;
	if (enabled)
	{
		if (m_alsa.snd_seq_connect_from(m_seq, m_port, a.first, a.second) >= 0)
			m_listening.insert(a);
	}
	else
	{
		m_alsa.snd_seq_disconnect_from(m_seq, m_port, a.first, a.second);
		m_listening.erase(a);
	}
}
