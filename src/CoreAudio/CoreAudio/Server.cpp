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

#include "HAL.h"
#include <chrono>
#include <cstring>

Server& Server::shared()
{
	// Never destroyed: its thread can outlive static destructors.
	static auto* server = [] {
		auto* s = new std::shared_ptr<Server>(new Server);
		(*s)->run();
		return s;
	}();
	return **server;
}

void Server::waitForDevices()
{
	if (m_enumerated)
		return;
	auto l = lock();
	m_changed.wait_for(l, std::chrono::seconds(5), [this] { return m_enumerated.load(); });
}

void Server::ready()
{
	m_up = true;
	pa_context_set_subscribe_callback(m_context, [](pa_context*, pa_subscription_event_type_t, uint32_t, void* self) {
		static_cast<Server*>(self)->refresh();
	}, this);
	if (pa_operation* op = pa_context_subscribe(m_context, pa_subscription_mask_t(PA_SUBSCRIPTION_MASK_SINK
			| PA_SUBSCRIPTION_MASK_SOURCE | PA_SUBSCRIPTION_MASK_SERVER), nullptr, nullptr))
		pa_operation_unref(op);
	refresh();
}

void Server::disconnected()
{
	m_up = m_refreshing = m_again = false;
	m_enumerated = true;
	updateDevices({}, {}, {}, {});
}

static std::string property(const pa_proplist* p, const char* key)
{
	const char* v = pa_proplist_gets(p, key);
	return v ? v : "";
}

template <typename Info>
static Endpoint endpointFrom(const Info* i)
{
	Endpoint e;
	e.name = i->name;
	e.description = i->description ?: i->name;
	e.vendor = property(i->proplist, PA_PROP_DEVICE_VENDOR_NAME);
	e.bus = property(i->proplist, PA_PROP_DEVICE_BUS);
	e.form = property(i->proplist, PA_PROP_DEVICE_FORM_FACTOR);
	e.channels = i->sample_spec.channels;
	e.map = i->channel_map;
	e.rate = i->sample_spec.rate;
	e.volume = i->volume;
	e.muted = i->mute;
	e.latency = i->configured_latency;
	e.present = true;
	return e;
}

// Server info, then sinks, then sources; any change meanwhile starts over.
void Server::refresh()
{
	if (m_refreshing)
	{
		m_again = true;
		return;
	}
	m_refreshing = true;
	m_next = {};
	step(pa_context_get_server_info(m_context, [](pa_context* c, const pa_server_info* i, void* p) {
		auto* self = static_cast<Server*>(p);
		if (i)
		{
			self->m_next.defaultSink = i->default_sink_name ?: "";
			self->m_next.defaultSource = i->default_source_name ?: "";
		}
		self->step(pa_context_get_sink_info_list(c, [](pa_context* c, const pa_sink_info* i, int eol, void* p) {
			auto* self = static_cast<Server*>(p);
			if (!eol)
				self->m_next.sinks.push_back(endpointFrom(i));
			else
				self->step(pa_context_get_source_info_list(c, [](pa_context*, const pa_source_info* i, int eol, void* p) {
					auto* self = static_cast<Server*>(p);
					if (eol)
						self->finish();
					// A sink's monitor is not an input device.
					else if (i->monitor_of_sink == PA_INVALID_INDEX)
						self->m_next.sources.push_back(endpointFrom(i));
				}, self));
		}, self));
	}, this));
}

void Server::step(pa_operation* op)
{
	if (op)
		pa_operation_unref(op);
	else
		m_refreshing = false;
}

void Server::finish()
{
	m_refreshing = false;
	if (m_again)
	{
		m_again = false;
		refresh();
		return;
	}
	updateDevices(m_next.sinks, m_next.sources, m_next.defaultSink, m_next.defaultSource);
	m_enumerated = true;
	m_changed.notify_all();
}

OSStatus Server::wait(const std::function<pa_operation*(pa_context_success_cb_t, void*)>& start)
{
	struct Reply { Server* server; bool done, ok; };
	auto l = lock();
	if (!m_up)
		return kAudioHardwareNotRunningError;
	if (onLoopThread())
		return kAudioHardwareIllegalOperationError;
	// The reply is owned by the callback if this gives up waiting for it.
	auto* reply = new std::shared_ptr<Reply>(new Reply{ this, false, false });
	auto mine = *reply;
	pa_operation* op = start([](pa_context*, int success, void* p) {
		auto* r = static_cast<std::shared_ptr<Reply>*>(p);
		(*r)->done = true;
		(*r)->ok = success;
		(*r)->server->m_changed.notify_all();
		delete r;
	}, reply);
	if (!op)
	{
		delete reply;
		return kAudioHardwareUnspecifiedError;
	}
	wake();
	m_changed.wait_for(l, std::chrono::seconds(5), [&] { return mine->done || !m_up; });
	pa_operation_unref(op);
	return mine->ok ? OSStatus(noErr) : OSStatus(kAudioHardwareUnspecifiedError);
}

OSStatus Server::setDefault(bool input, const std::string& name)
{
	return wait([&](pa_context_success_cb_t cb, void* p) {
		return (input ? pa_context_set_default_source : pa_context_set_default_sink)(m_context, name.c_str(), cb, p);
	});
}

OSStatus Server::setVolume(bool input, const std::string& name, const pa_cvolume& volume)
{
	return wait([&](pa_context_success_cb_t cb, void* p) {
		return (input ? pa_context_set_source_volume_by_name : pa_context_set_sink_volume_by_name)(m_context, name.c_str(), &volume, cb, p);
	});
}

OSStatus Server::setMute(bool input, const std::string& name, bool mute)
{
	return wait([&](pa_context_success_cb_t cb, void* p) {
		return (input ? pa_context_set_source_mute_by_name : pa_context_set_sink_mute_by_name)(m_context, name.c_str(), mute, cb, p);
	});
}
