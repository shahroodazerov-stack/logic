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

#include "Pulse.h"
#include <CoreFoundation/CFBundle.h>
#include <CoreFoundation/CFString.h>
#include <chrono>
#include <cstdlib>
#include <pthread.h>
#include <thread>

static std::string stringFromCF(CFTypeRef value)
{
	if (!value || CFGetTypeID(value) != CFStringGetTypeID())
		return {};
	CFStringRef str = static_cast<CFStringRef>(value);
	std::string out(CFStringGetMaximumSizeForEncoding(CFStringGetLength(str), kCFStringEncodingUTF8) + 1, 0);
	if (!CFStringGetCString(str, &out[0], out.size(), kCFStringEncodingUTF8))
		return {};
	out.resize(strlen(out.c_str()));
	return out;
}

PulseConnection::~PulseConnection() = default;

void PulseConnection::run()
{
	auto self = shared_from_this();
	m_ended = false;
	std::thread([self] {
		pthread_setname_np("com.apple.audio.IOThread.client");
		self->loop();
	}).detach();
}

bool PulseConnection::onLoopThread() const
{
	return m_thread && pthread_equal(m_thread, pthread_self());
}

void PulseConnection::wake()
{
	if (m_loop)
		pa_mainloop_wakeup(m_loop);
}

void PulseConnection::quit()
{
	auto l = lock();
	m_quit = true;
	wake();
}

void PulseConnection::join()
{
	if (onLoopThread())
		return;
	auto l = lock();
	m_changed.wait(l, [this] { return m_ended; });
}

void PulseConnection::connect()
{
	pa_proplist* props = pa_proplist_new();
	std::string name = getprogname() ?: "Darling", id;
	if (CFBundleRef bundle = CFBundleGetMainBundle())
	{
		id = stringFromCF(CFBundleGetIdentifier(bundle));
		std::string title = stringFromCF(CFBundleGetValueForInfoDictionaryKey(bundle, CFSTR("CFBundleDisplayName")));
		if (title.empty())
			title = stringFromCF(CFBundleGetValueForInfoDictionaryKey(bundle, CFSTR("CFBundleName")));
		if (!title.empty())
			name = title;
	}
	pa_proplist_sets(props, PA_PROP_APPLICATION_NAME, name.c_str());
	if (!id.empty())
		pa_proplist_sets(props, PA_PROP_APPLICATION_ID, id.c_str());

	m_lost = false;
	m_context = pa_context_new_with_proplist(pa_mainloop_get_api(m_loop), name.c_str(), props);
	pa_proplist_free(props);
	if (!m_context)
	{
		m_lost = true;
		return;
	}
	pa_context_set_state_callback(m_context, contextState, this);
	if (pa_context_connect(m_context, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0)
		m_lost = true;
}

void PulseConnection::contextState(pa_context* c, void* self)
{
	auto* This = static_cast<PulseConnection*>(self);
	switch (pa_context_get_state(c))
	{
		case PA_CONTEXT_READY:
			This->ready();
			This->m_changed.notify_all();
			break;
		case PA_CONTEXT_FAILED:
		case PA_CONTEXT_TERMINATED:
			This->m_lost = true;
			break;
		default:
			break;
	}
}

void PulseConnection::releaseContext()
{
	if (!m_context)
		return;
	pa_context_set_state_callback(m_context, nullptr, nullptr);
	pa_context_disconnect(m_context);
	pa_context_unref(m_context);
	m_context = nullptr;
}

void PulseConnection::loop()
{
	auto l = lock();
	m_thread = pthread_self();
	m_loop = pa_mainloop_new();
	if (m_loop)
		connect();
	while (m_loop && !m_quit)
	{
		if (m_lost)
		{
			disconnected();
			releaseContext();
			m_changed.notify_all();
			if (!reconnects())
				break;
			m_changed.wait_for(l, std::chrono::seconds(1), [this] { return m_quit; });
			if (!m_quit)
				connect();
			continue;
		}
		if (pa_mainloop_prepare(m_loop, -1) < 0)
			break;
		l.unlock();
		const int polled = pa_mainloop_poll(m_loop);
		l.lock();
		if (polled < 0 || pa_mainloop_dispatch(m_loop) < 0)
			break;
	}
	disconnected();
	releaseContext();
	if (m_loop)
		pa_mainloop_free(m_loop);
	m_loop = nullptr;
	m_ended = true;
	m_changed.notify_all();
}
