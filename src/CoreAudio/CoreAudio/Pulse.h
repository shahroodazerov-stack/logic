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

#ifndef COREAUDIO_PULSE_H
#define COREAUDIO_PULSE_H
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <pthread.h>
#include <pulse/pulseaudio.h>

// One PulseAudio connection serviced by a thread of its own. libpulse is a
// native library, so its threaded main loop would call back on threads that
// Darwin code cannot run on; this one always uses a Darwin thread.
//
// Call libpulse only from a loop callback or while holding lock().
class PulseConnection : public std::enable_shared_from_this<PulseConnection>
{
public:
	virtual ~PulseConnection();

	// Starts the thread, which keeps this object alive until it ends.
	void run();
	// Asks the thread to end. Safe from the loop thread itself.
	void quit();
	// Waits for the thread to end; returns at once on the loop thread.
	void join();
	bool onLoopThread() const;

	std::unique_lock<std::recursive_mutex> lock() { return std::unique_lock<std::recursive_mutex>(m_mutex); }
	// Wakes the loop after another thread queued requests.
	void wake();
protected:
	// All of these run on the loop thread with the lock held.
	virtual void ready() = 0;
	// Release everything made on m_context. May run more than once.
	virtual void disconnected() = 0;
	// False ends the thread after a disconnect, true reconnects after a delay.
	virtual bool reconnects() const { return false; }
	bool quitting() const { return m_quit; }

	pa_context* m_context = nullptr;
	std::condition_variable_any m_changed;
private:
	void loop();
	void connect();
	void releaseContext();
	static void contextState(pa_context* c, void* self);

	std::recursive_mutex m_mutex;
	pa_mainloop* m_loop = nullptr;
	pthread_t m_thread = nullptr;
	bool m_quit = false, m_ended = true, m_lost = false;
};

#endif
