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

#ifndef MIDISERVER_ALSA_H
#define MIDISERVER_ALSA_H
#include "Server.h"
#include <poll.h>

// The part of the ALSA sequencer interface the driver uses. libasound is not
// needed at build time and may be missing at run time.
struct AlsaEvent
{
	uint8_t type, flags, tag, queue;
	uint32_t time[2];
	uint8_t source[2], destination[2];	// client, port
	union
	{
		uint8_t raw[12];
		struct __attribute__((packed)) { uint32_t length; void* data; } external;
	};
};

#define ALSA_FUNCTIONS(F) \
	F(int, snd_seq_open, (void** seq, const char* name, int streams, int mode)) \
	F(int, snd_seq_close, (void* seq)) \
	F(int, snd_seq_client_id, (void* seq)) \
	F(int, snd_seq_set_client_name, (void* seq, const char* name)) \
	F(int, snd_seq_set_client_pool_input, (void* seq, size_t events)) \
	F(int, snd_seq_set_client_pool_output, (void* seq, size_t events)) \
	F(int, snd_seq_create_simple_port, (void* seq, const char* name, unsigned caps, unsigned type)) \
	F(int, snd_seq_connect_from, (void* seq, int port, int client, int clientPort)) \
	F(int, snd_seq_disconnect_from, (void* seq, int port, int client, int clientPort)) \
	F(int, snd_seq_connect_to, (void* seq, int port, int client, int clientPort)) \
	F(int, snd_seq_client_info_malloc, (void** info)) \
	F(void, snd_seq_client_info_free, (void* info)) \
	F(void, snd_seq_client_info_set_client, (void* info, int client)) \
	F(int, snd_seq_client_info_get_client, (const void* info)) \
	F(const char*, snd_seq_client_info_get_name, (void* info)) \
	F(int, snd_seq_query_next_client, (void* seq, void* info)) \
	F(int, snd_seq_port_info_malloc, (void** info)) \
	F(void, snd_seq_port_info_free, (void* info)) \
	F(void, snd_seq_port_info_set_client, (void* info, int client)) \
	F(void, snd_seq_port_info_set_port, (void* info, int port)) \
	F(int, snd_seq_port_info_get_port, (const void* info)) \
	F(const char*, snd_seq_port_info_get_name, (const void* info)) \
	F(unsigned, snd_seq_port_info_get_capability, (const void* info)) \
	F(int, snd_seq_query_next_port, (void* seq, void* info)) \
	F(int, snd_seq_poll_descriptors_count, (void* seq, short events)) \
	F(int, snd_seq_poll_descriptors, (void* seq, pollfd* fds, unsigned space, short events)) \
	F(int, snd_seq_event_input, (void* seq, AlsaEvent** event)) \
	F(int, snd_seq_event_output_direct, (void* seq, AlsaEvent* event)) \
	F(int, snd_midi_event_new, (size_t size, void** coder)) \
	F(void, snd_midi_event_free, (void* coder)) \
	F(void, snd_midi_event_no_status, (void* coder, int on)) \
	F(void, snd_midi_event_reset_encode, (void* coder)) \
	F(long, snd_midi_event_encode, (void* coder, const unsigned char* data, long count, AlsaEvent* event)) \
	F(long, snd_midi_event_decode, (void* coder, unsigned char* data, long count, const AlsaEvent* event))

struct AlsaFunctions
{
#define F(ret, name, args) ret (*name) args;
	ALSA_FUNCTIONS(F)
#undef F
	// Returns null if the host has no libasound.
	static const AlsaFunctions* host();
};

// Presents the clients of the host's ALSA sequencer, which are hardware ports
// and other programs, as devices with one entity per port.
class AlsaDriver : public Driver
{
public:
	AlsaDriver(Server& server, const AlsaFunctions& functions) : m_server(server), m_alsa(functions) {}
	~AlsaDriver() override;
	void scan() override;
	void addDescriptors(std::vector<int>& read, std::vector<int>& write) override;
	void service() override;
	void send(Object* destination, const Byte* data, size_t length) override;
	void flush(Object* destination) override;
	void enable(Object* source, bool enabled) override;
private:
	typedef std::pair<int, int> Address;
	struct Outgoing
	{
		AlsaEvent event;
		std::vector<Byte> data;		// of a system exclusive
	};
	bool open();
	void output();

	Server& m_server;
	const AlsaFunctions& m_alsa;
	void* m_seq = nullptr;
	void* m_decoder = nullptr;
	int m_port = -1;
	std::map<std::string, Object*> m_devices;	// present ones, by key
	std::map<Address, Object*> m_sources;
	std::set<Address> m_listening, m_connected;
	std::map<Address, void*> m_encoders;
	std::deque<Outgoing> m_outgoing;			// what did not fit the kernel's pool
};

#endif
