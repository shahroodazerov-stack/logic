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
#include <csignal>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <servers/bootstrap.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

static int s_wake;
static volatile sig_atomic_t s_quit;

static void terminate(int)
{
	s_quit = 1;
	const int none = -1;
	write(s_wake, &none, sizeof(none));
}

// Hands accepted connections to the server's thread.
static void* acceptConnections(void* arg)
{
	const int listener = int(intptr_t(arg));
	for (;;)
	{
		const int fd = accept(listener, nullptr, nullptr);
		if (fd >= 0)
			write(s_wake, &fd, sizeof(fd));
		else if (errno != EINTR && errno != ECONNABORTED)
			usleep(100000);
	}
}

// Clients look the service up to start the server. An answer means that its
// socket is ready.
static void* answerClients(void* arg)
{
	const mach_port_t service = mach_port_t(uintptr_t(arg));
	for (;;)
	{
		struct { mach_msg_header_t header; mach_msg_trailer_t trailer; } m = {};
		if (mach_msg(&m.header, MACH_RCV_MSG, 0, sizeof(m), service, MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL) != KERN_SUCCESS)
			continue;
		m.header.msgh_bits = MACH_MSGH_BITS(MACH_MSGH_BITS_REMOTE(m.header.msgh_bits), 0);
		m.header.msgh_size = sizeof(m.header);
		m.header.msgh_local_port = MACH_PORT_NULL;
		if (mach_msg(&m.header, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof(m.header), 0, MACH_PORT_NULL, 1000, MACH_PORT_NULL) != KERN_SUCCESS)
			mach_msg_destroy(&m.header);
	}
}

int main()
{
	mach_port_t service;
	if (bootstrap_check_in(bootstrap_port, kMIDIServerName, &service) != KERN_SUCCESS)
		return 1;

	const int listener = socket(AF_UNIX, SOCK_STREAM, 0);
	sockaddr_un address = {};
	address.sun_family = AF_UNIX;
	strlcpy(address.sun_path, kMIDIServerSocket, sizeof(address.sun_path));
	unlink(address.sun_path);
	if (bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) || chmod(address.sun_path, 0666) || listen(listener, 64))
		return 1;

	Server server("/Library/Preferences/org.darlinghq.midiserver.plist");
	s_wake = server.wakeDescriptor();
	signal(SIGPIPE, SIG_IGN);
	signal(SIGTERM, terminate);
	signal(SIGINT, terminate);
	if (const AlsaFunctions* alsa = AlsaFunctions::host())
		server.addDriver(std::make_unique<AlsaDriver>(server, *alsa));

	pthread_t thread;
	pthread_create(&thread, nullptr, acceptConnections, reinterpret_cast<void*>(intptr_t(listener)));
	pthread_create(&thread, nullptr, answerClients, reinterpret_cast<void*>(uintptr_t(service)));

	thread_time_constraint_policy_data_t policy = { uint32_t(Server::ticks(0.001)), uint32_t(Server::ticks(0.0002)), uint32_t(Server::ticks(0.001)), 1 };
	thread_policy_set(mach_thread_self(), THREAD_TIME_CONSTRAINT_POLICY, reinterpret_cast<thread_policy_t>(&policy), THREAD_TIME_CONSTRAINT_POLICY_COUNT);

	while (!s_quit)
		server.runOnce(3600);
	server.save();
	return 0;
}
