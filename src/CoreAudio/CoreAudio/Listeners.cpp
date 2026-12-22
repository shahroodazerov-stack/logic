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
#include <algorithm>

struct Listener
{
	uint64_t serial;
	AudioObjectID object;
	Address address;
	AudioObjectPropertyListenerProc proc;
	void* clientData;
	dispatch_queue_t queue;
	AudioObjectPropertyListenerBlock block, original;	// our copy, and what the caller passed
};

static std::mutex& listenersLock()
{
	static auto* m = new std::mutex;
	return *m;
}
static std::vector<Listener>& listeners()
{
	static auto* l = new std::vector<Listener>;
	return *l;
}

static bool sameAddress(const Address& a, const Address& b)
{
	return a.mSelector == b.mSelector && a.mScope == b.mScope && a.mElement == b.mElement;
}

static bool matches(const Address& wanted, const Address& changed)
{
	return (wanted.mSelector == changed.mSelector || wanted.mSelector == kAudioObjectPropertySelectorWildcard)
		&& (wanted.mScope == changed.mScope || wanted.mScope == kAudioObjectPropertyScopeWildcard)
		&& (wanted.mElement == changed.mElement || wanted.mElement == kAudioObjectPropertyElementWildcard);
}

static bool registered(uint64_t serial)
{
	std::lock_guard<std::mutex> l(listenersLock());
	return std::any_of(listeners().begin(), listeners().end(), [=](const Listener& x) { return x.serial == serial; });
}

static dispatch_queue_t notificationQueue()
{
	static dispatch_queue_t queue = dispatch_queue_create("com.apple.audio.HALC-notifications", DISPATCH_QUEUE_SERIAL);
	return queue;
}

// Always asynchronous, so a listener never runs inside the setter that caused
// it, on an I/O thread, or with a lock held.
void notify(AudioObjectID object, const std::vector<Address>& changed)
{
	const std::vector<Address> changes = changed;	// a block would capture the reference, not the vector
	dispatch_async(notificationQueue(), ^{
		std::vector<Listener> targets;
		{
			std::lock_guard<std::mutex> l(listenersLock());
			for (const Listener& x : listeners())
				if (x.object == object)
				{
					targets.push_back(x);
					if (x.block)
						Block_copy(x.block);
				}
		}
		for (const Listener& x : targets)
		{
			std::vector<Address> hits;
			for (const Address& c : changes)
				if (matches(x.address, c))
					hits.push_back(c);
			if (!hits.empty() && x.proc && registered(x.serial))
				x.proc(object, hits.size(), hits.data(), x.clientData);
			else if (!hits.empty() && x.block && x.queue)
			{
				const auto block = x.block;
				const auto serial = x.serial;
				dispatch_async(x.queue, ^{
					if (registered(serial))
						block(hits.size(), hits.data());
				});
			}
			else if (!hits.empty() && x.block && registered(x.serial))
				x.block(hits.size(), hits.data());
			if (x.block)
				Block_release(x.block);
		}
	});
}

OSStatus addListener(AudioObjectID object, const Address& a, AudioObjectPropertyListenerProc proc, void* clientData,
	dispatch_queue_t queue, AudioObjectPropertyListenerBlock block)
{
	static uint64_t serial;
	std::lock_guard<std::mutex> l(listenersLock());
	auto& all = listeners();
	// Registering the same procedure and data twice has no further effect.
	if (proc && std::any_of(all.begin(), all.end(), [&](const Listener& x) {
			return x.object == object && sameAddress(x.address, a) && x.proc == proc && x.clientData == clientData; }))
		return noErr;
	if (queue)
		dispatch_retain(queue);
	all.push_back({ ++serial, object, a, proc, clientData, queue, block ? Block_copy(block) : AudioObjectPropertyListenerBlock(), block });
	return noErr;
}

OSStatus removeListener(AudioObjectID object, const Address& a, AudioObjectPropertyListenerProc proc, void* clientData,
	dispatch_queue_t queue, AudioObjectPropertyListenerBlock block)
{
	Listener found = {};
	{
		std::lock_guard<std::mutex> l(listenersLock());
		auto& all = listeners();
		auto it = std::find_if(all.begin(), all.end(), [&](const Listener& x) {
			return x.object == object && sameAddress(x.address, a) && (proc ? x.proc == proc && x.clientData == clientData
				: x.block && (x.block == block || x.original == block) && x.queue == queue); });
		if (it == all.end())
			return noErr;
		found = *it;
		all.erase(it);
	}
	if (found.block)
		Block_release(found.block);
	if (found.queue)
		dispatch_release(found.queue);
	return noErr;
}
