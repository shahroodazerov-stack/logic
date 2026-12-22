/*
This file is part of Darling.

Copyright (C) 2020 Lubos Dolezel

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

#ifndef _AT_AUDIO_COMPONENT_MANAGER_H
#define _AT_AUDIO_COMPONENT_MANAGER_H
#include <AudioToolbox/AudioComponent.h>
#include <CoreFoundation/CoreFoundation.h>
#include <sys/stat.h>
#include <atomic>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include <stdint.h>

class __attribute__((visibility("hidden"))) AudioComponentManager
{
public:
	struct Registration
	{
		AudioComponentDescription desc = {};
		std::string name;
		uint32_t version = 0;
		AudioComponentFactoryFunction factory = nullptr;

		// Only for components found on disk
		std::string bundlePath, entryPointName, iconName;
		// Audio Unit extensions (version 3) name a principal class instead of a factory
		std::string principalClass, extensionIdentifier;
	};

	static AudioComponentManager* instance();

	// Returns true if it looks like an instance managed by this class.
	// False means it is probably managed by the Carbon Component Manager.
	static bool isOurInstance(const void* handle) { return uint32_t(uintptr_t(handle)) & 0x80000000; }

	AudioComponent registerComponent(Registration reg);

	// Next registered component after `after` (or the first one if null) that matches.
	AudioComponent findNext(AudioComponent after, const AudioComponentDescription* desc);
	uint32_t count(const AudioComponentDescription* desc);
	bool contains(const AudioComponentDescription* desc);

	OSStatus copyRegistration(AudioComponent c, Registration* out);

	OSStatus instantiate(AudioComponent c, AudioComponentInstance* out);
	OSStatus dispose(AudioComponentInstance instance);

	// These two are callable on the render thread: no locks, no allocation.
	static AudioComponentPlugInInterface* instanceInterface(AudioComponentInstance instance);
	static AudioComponent getComponent(AudioComponentInstance instance);

	// Looks for component bundles that appeared, changed or went away.
	void rescan();

	void setExtensionComponents(CFStringRef extension, CFArrayRef components);
	CFArrayRef copyExtensionComponents(CFStringRef extension);

private:
	AudioComponentManager() = default;

	struct Component
	{
		Registration reg;
		AudioComponent id;
		bool registered = true; // false once the bundle is gone; live instances still refer to it
	};
	struct Bundle
	{
		struct timespec modified;
		off_t size;
		std::vector<AudioComponent> components;
		CFStringRef extension = nullptr;
	};
	typedef std::map<std::string, struct timespec> Directories;

	void scanDirectory(const std::string& dir, const char* extension, Directories& seen, std::vector<std::string>& found);
	void loadBundle(const std::string& path, Bundle& bundle);
	void registerComponents(CFArrayRef components, const std::string& path, bool extension, const std::string& principal, Bundle& bundle);
	void unregister(Bundle& bundle);
	Component* getById(AudioComponent component);
	AudioComponentFactoryFunction loadFactory(Component& c);

	std::recursive_mutex m_mutex;
	std::map<uintptr_t, Component> m_components;
	uint32_t m_nextComponentId = 0x80004000;
	// Everything matching goes through this order: registration order, except that
	// versions of the same component come newest first.
	std::vector<Component*> m_order;

	Directories m_directories;
	std::map<std::string, Bundle> m_bundles;
	bool m_scanned = false;

	struct Slot
	{
		std::atomic<uint32_t> id;
		std::atomic<AudioComponentPlugInInterface*> object;
		std::atomic<AudioComponent> component;
	};
	enum { kSlotBits = 16, kSlots = 1 << kSlotBits };
	static Slot s_slots[kSlots];
	static const Slot* slot(AudioComponentInstance instance);

	std::mutex m_slotsMutex;
	uint32_t m_nextSlot = 0, m_generation = 1;
};

#endif
