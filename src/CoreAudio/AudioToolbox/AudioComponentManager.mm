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

#include <AudioToolbox/AUComponent.h>
#include "AudioComponentManager.h"
#include "AudioUnitV3.h"
#include <CarbonCore/MacErrors.h>
#include <algorithm>
#include <cstdlib>
#include <dirent.h>
#include <pwd.h>
#include <unistd.h>

AudioComponentManager::Slot AudioComponentManager::s_slots[kSlots];

AudioComponentManager* AudioComponentManager::instance()
{
	static AudioComponentManager* inst = new AudioComponentManager;
	return inst;
}

static std::string homeDirectory()
{
	if (const char* home = ::getenv("HOME"))
		return home;
	if (struct passwd* pw = ::getpwuid(::getuid()))
		return pw->pw_dir;
	return std::string();
}

static std::string toString(CFTypeRef value)
{
	if (!value || CFGetTypeID(value) != CFStringGetTypeID())
		return std::string();
	CFStringRef str = (CFStringRef) value;
	std::string rv(CFStringGetMaximumSizeForEncoding(CFStringGetLength(str), kCFStringEncodingUTF8) + 1, '\0');
	if (!CFStringGetCString(str, &rv[0], rv.size(), kCFStringEncodingUTF8))
		return std::string();
	rv.resize(strlen(rv.c_str()));
	return rv;
}

static bool toFourCC(CFTypeRef value, OSType* code)
{
	// Four-character codes are MacRoman bytes; vendors do use the upper half.
	UInt8 c[4];
	CFIndex used = 0;
	if (!value || CFGetTypeID(value) != CFStringGetTypeID() || CFStringGetLength((CFStringRef) value) != 4)
		return false;
	if (CFStringGetBytes((CFStringRef) value, CFRangeMake(0, 4), kCFStringEncodingMacRoman, 0, false, c, 4, &used) != 4)
		return false;
	*code = OSType(c[0]) << 24 | OSType(c[1]) << 16 | OSType(c[2]) << 8 | c[3];
	return true;
}

static bool toFlag(CFTypeRef value)
{
	return value && CFGetTypeID(value) == CFBooleanGetTypeID() && CFBooleanGetValue((CFBooleanRef) value);
}

static bool same(const struct timespec& a, const struct timespec& b)
{
	return a.tv_sec == b.tv_sec && a.tv_nsec == b.tv_nsec;
}

static CFURLRef createURL(const std::string& path)
{
	return CFURLCreateFromFileSystemRepresentation(nullptr, (const UInt8*) path.c_str(), path.size(), true);
}

void AudioComponentManager::scanDirectory(const std::string& dir, const char* extension, Directories& seen, std::vector<std::string>& found)
{
	struct stat st;
	if (::stat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode))
		return;
	seen[dir] = st.st_mtimespec;

	DIR* d = ::opendir(dir.c_str());
	if (!d)
		return;

	std::vector<std::string> names;
	const size_t extLength = strlen(extension);
	while (struct dirent* e = ::readdir(d))
	{
		const std::string name = e->d_name;
		if (name.size() > extLength && name[0] != '.' && name.compare(name.size() - extLength, extLength, extension) == 0)
			names.push_back(name);
	}
	::closedir(d);

	std::sort(names.begin(), names.end());
	for (const std::string& name : names)
		found.push_back(dir + "/" + name);
}

void AudioComponentManager::rescan()
{
	const std::string home = homeDirectory();
	bool changed = false;

	{
		std::unique_lock<std::recursive_mutex> l(m_mutex);

		// Adding or removing a bundle changes its parent directory; replacing one in
		// place changes its Info.plist.
		bool stale = !m_scanned;
		for (auto const& [path, modified] : m_directories)
		{
			struct stat st;
			if (::stat(path.c_str(), &st) != 0 || !same(st.st_mtimespec, modified))
				stale = true;
		}
		for (auto const& [path, bundle] : m_bundles)
		{
			struct stat st;
			if (::stat((path + "/Contents/Info.plist").c_str(), &st) != 0 || !same(st.st_mtimespec, bundle.modified) || st.st_size != bundle.size)
				stale = true;
		}
		if (!stale)
			return;

		Directories seen;
		std::vector<std::string> found, applications;

		for (const char* dir : { "/System/Library/Components", "/Library/Components", "/Library/Audio/Plug-Ins/Components" })
			scanDirectory(dir, ".component", seen, found);
		if (!home.empty())
			scanDirectory(home + "/Library/Audio/Plug-Ins/Components", ".component", seen, found);

		// Audio Unit extensions live inside the applications that contain them
		for (const std::string& dir : { std::string("/Applications"), std::string("/System/Applications"), home + "/Applications" })
			scanDirectory(dir, ".app", seen, applications);
		for (const std::string& app : applications)
			scanDirectory(app + "/Contents/PlugIns", ".appex", seen, found);

		// Watch the directories that do not exist yet through their nearest ancestor
		for (std::string dir : { std::string("/Library/Audio/Plug-Ins/Components"), home + "/Library/Audio/Plug-Ins/Components", home + "/Applications" })
		{
			struct stat st;
			while (dir.size() > 1 && ::stat(dir.c_str(), &st) != 0)
			{
				dir.resize(dir.rfind('/') == std::string::npos ? 0 : dir.rfind('/'));
				if (!dir.empty() && ::stat(dir.c_str(), &st) == 0)
				{
					seen[dir] = st.st_mtimespec;
					break;
				}
			}
		}

		m_directories.swap(seen);

		for (auto it = m_bundles.begin(); it != m_bundles.end();)
		{
			struct stat st;
			if (std::find(found.begin(), found.end(), it->first) != found.end()
				&& ::stat((it->first + "/Contents/Info.plist").c_str(), &st) == 0
				&& same(st.st_mtimespec, it->second.modified) && st.st_size == it->second.size)
			{
				++it;
				continue;
			}
			unregister(it->second);
			it = m_bundles.erase(it);
			changed = true;
		}

		for (const std::string& path : found)
		{
			struct stat st;
			if (m_bundles.count(path) || ::stat((path + "/Contents/Info.plist").c_str(), &st) != 0)
				continue;
			Bundle& bundle = m_bundles[path];
			bundle.modified = st.st_mtimespec;
			bundle.size = st.st_size;
			loadBundle(path, bundle);
			changed = true;
		}

		changed = changed && m_scanned; // the first scan is not a change
		m_scanned = true;
	}

	if (changed)
		CFNotificationCenterPostNotification(CFNotificationCenterGetLocalCenter(), kAudioComponentRegistrationsChangedNotification, nullptr, nullptr, true);
}

static CFDictionaryRef copyInfoDictionary(const std::string& path)
{
	// Read the file itself: CFBundle hands out the dictionary it cached for this path
	// even after the bundle on disk was replaced.
	CFURLRef url = createURL(path + "/Contents/Info.plist");
	CFReadStreamRef stream = CFReadStreamCreateWithFile(nullptr, url);
	CFRelease(url);
	if (!stream)
		return nullptr;

	CFPropertyListRef plist = nullptr;
	if (CFReadStreamOpen(stream))
	{
		plist = CFPropertyListCreateWithStream(nullptr, stream, 0, kCFPropertyListImmutable, nullptr, nullptr);
		CFReadStreamClose(stream);
	}
	CFRelease(stream);

	if (plist && CFGetTypeID(plist) != CFDictionaryGetTypeID())
	{
		CFRelease(plist);
		return nullptr;
	}
	return (CFDictionaryRef) plist;
}

template <typename T>
static T typedValue(CFDictionaryRef dict, CFStringRef key, CFTypeID type)
{
	CFTypeRef value = dict ? CFDictionaryGetValue(dict, key) : nullptr;
	return (T) (value && CFGetTypeID(value) == type ? value : nullptr);
}

void AudioComponentManager::loadBundle(const std::string& path, Bundle& bundle)
{
	CFDictionaryRef info = copyInfoDictionary(path);
	if (!info)
		return;

	if (CFDictionaryRef extension = typedValue<CFDictionaryRef>(info, CFSTR("NSExtension"), CFDictionaryGetTypeID()))
	{
		const std::string point = toString(CFDictionaryGetValue(extension, CFSTR("NSExtensionPointIdentifier")));
		CFDictionaryRef attributes = typedValue<CFDictionaryRef>(extension, CFSTR("NSExtensionAttributes"), CFDictionaryGetTypeID());
		CFArrayRef components = typedValue<CFArrayRef>(attributes, CFSTR("AudioComponents"), CFArrayGetTypeID());
		CFStringRef identifier = typedValue<CFStringRef>(info, kCFBundleIdentifierKey, CFStringGetTypeID());

		if (identifier && (point == "com.apple.AudioUnit" || point == "com.apple.AudioUnit-UI"))
		{
			// An extension may have published a newer list with AudioUnitExtensionSetComponentList
			CFArrayRef published = copyExtensionComponents(identifier);
			bundle.extension = (CFStringRef) CFRetain(identifier);
			if (published || components)
				registerComponents(published ? published : components, path, true,
					toString(CFDictionaryGetValue(extension, CFSTR("NSExtensionPrincipalClass"))), bundle);
			if (published)
				CFRelease(published);
		}
	}
	else if (CFArrayRef components = typedValue<CFArrayRef>(info, CFSTR("AudioComponents"), CFArrayGetTypeID()))
		registerComponents(components, path, false, std::string(), bundle);

	CFRelease(info);
}

void AudioComponentManager::registerComponents(CFArrayRef components, const std::string& path, bool extension, const std::string& principal, Bundle& bundle)
{
	for (CFIndex i = 0; i < CFArrayGetCount(components); i++)
	{
		CFDictionaryRef props = (CFDictionaryRef) CFArrayGetValueAtIndex(components, i);
		if (CFGetTypeID(props) != CFDictionaryGetTypeID())
			continue;

		Registration reg;
		reg.name = toString(CFDictionaryGetValue(props, CFSTR("name")));
		reg.entryPointName = toString(CFDictionaryGetValue(props, CFSTR("factoryFunction")));
		reg.bundlePath = path;

		if (!toFourCC(CFDictionaryGetValue(props, CFSTR("type")), &reg.desc.componentType)
			|| !toFourCC(CFDictionaryGetValue(props, CFSTR("subtype")), &reg.desc.componentSubType)
			|| !toFourCC(CFDictionaryGetValue(props, CFSTR("manufacturer")), &reg.desc.componentManufacturer)
			|| reg.name.empty())
			continue;

		if (extension)
		{
			reg.principalClass = principal;
			reg.extensionIdentifier = toString(bundle.extension);
			if (reg.principalClass.empty())
				continue;
			reg.desc.componentFlags |= kAudioComponentFlag_IsV3AudioUnit | kAudioComponentFlag_RequiresAsyncInstantiation | kAudioComponentFlag_CanLoadInProcess;
		}
		else if (reg.entryPointName.empty())
			continue;

		if (CFNumberRef version = typedValue<CFNumberRef>(props, CFSTR("version"), CFNumberGetTypeID()))
			CFNumberGetValue(version, kCFNumberSInt32Type, &reg.version);
		if (toFlag(CFDictionaryGetValue(props, CFSTR("sandboxSafe"))))
			reg.desc.componentFlags |= kAudioComponentFlag_SandboxSafe;

		bundle.components.push_back(registerComponent(reg));
	}
}

AudioComponent AudioComponentManager::registerComponent(Registration reg)
{
	std::unique_lock<std::recursive_mutex> l(m_mutex);
	const uint32_t id = m_nextComponentId++;
	Component& c = m_components[id];
	c.id = (AudioComponent) uintptr_t(id);
	c.reg = std::move(reg);

	auto it = std::find_if(m_order.begin(), m_order.end(), [&](Component* other) {
		return other->reg.desc.componentType == c.reg.desc.componentType
			&& other->reg.desc.componentSubType == c.reg.desc.componentSubType
			&& other->reg.desc.componentManufacturer == c.reg.desc.componentManufacturer
			&& other->reg.version < c.reg.version;
	});
	m_order.insert(it, &c);
	return c.id;
}

void AudioComponentManager::unregister(Bundle& bundle)
{
	for (AudioComponent id : bundle.components)
	{
		Component* c = getById(id);
		c->registered = false;
		m_order.erase(std::remove(m_order.begin(), m_order.end(), c), m_order.end());
	}
	bundle.components.clear();
	if (bundle.extension)
		CFRelease(bundle.extension);
	bundle.extension = nullptr;
}

static bool matches(const AudioComponentDescription& have, const AudioComponentDescription& want)
{
	if (want.componentType && want.componentType != have.componentType)
		return false;
	if (want.componentSubType && want.componentSubType != have.componentSubType)
		return false;
	if (want.componentManufacturer && want.componentManufacturer != have.componentManufacturer)
		return false;
	if ((want.componentFlags & want.componentFlagsMask) != (have.componentFlags & want.componentFlagsMask))
		return false;
	// Unsearchable components are only found by asking for exactly them
	return !(have.componentFlags & kAudioComponentFlag_Unsearchable)
		|| (want.componentType && want.componentSubType && want.componentManufacturer);
}

AudioComponent AudioComponentManager::findNext(AudioComponent after, const AudioComponentDescription* desc)
{
	std::unique_lock<std::recursive_mutex> l(m_mutex);
	auto it = m_order.begin();
	if (after)
	{
		it = std::find_if(m_order.begin(), m_order.end(), [=](Component* c) { return c->id == after; });
		if (it == m_order.end())
			return nullptr;
		++it;
	}
	it = std::find_if(it, m_order.end(), [=](Component* c) { return matches(c->reg.desc, *desc); });
	return it == m_order.end() ? nullptr : (*it)->id;
}

uint32_t AudioComponentManager::count(const AudioComponentDescription* desc)
{
	std::unique_lock<std::recursive_mutex> l(m_mutex);
	return std::count_if(m_order.begin(), m_order.end(), [=](Component* c) { return matches(c->reg.desc, *desc); });
}

bool AudioComponentManager::contains(const AudioComponentDescription* desc)
{
	AudioComponentDescription exact = *desc;
	exact.componentFlags = exact.componentFlagsMask = 0;
	return findNext(nullptr, &exact) != nullptr;
}

AudioComponentManager::Component* AudioComponentManager::getById(AudioComponent component)
{
	auto it = m_components.find(uintptr_t(component));
	return it == m_components.end() ? nullptr : &it->second;
}

OSStatus AudioComponentManager::copyRegistration(AudioComponent c, Registration* out)
{
	std::unique_lock<std::recursive_mutex> l(m_mutex);
	Component* component = getById(c);
	if (!component)
		return invalidComponentID;
	*out = component->reg;
	return noErr;
}

AudioComponentFactoryFunction AudioComponentManager::loadFactory(Component& c)
{
	if (c.reg.factory || !c.registered)
		return c.reg.factory;

	CFURLRef url = createURL(c.reg.bundlePath);
	CFBundleRef bundle = CFBundleCreate(nullptr, url);
	CFRelease(url);
	if (!bundle)
		return nullptr;

	// The bundle stays loaded: Objective-C classes and views it registered cannot be
	// taken back once the last instance goes away.
	if (!c.reg.principalClass.empty())
		c.reg.factory = AudioUnitV3FactoryForExtension(bundle, c.reg.principalClass.c_str(), &c.reg.desc) ? AudioUnitV3BridgeFactory : nullptr;
	else
	{
		CFStringRef name = CFStringCreateWithCString(nullptr, c.reg.entryPointName.c_str(), kCFStringEncodingUTF8);
		c.reg.factory = (AudioComponentFactoryFunction) CFBundleGetFunctionPointerForName(bundle, name);
		CFRelease(name);
	}

	if (!c.reg.factory)
		CFRelease(bundle);
	return c.reg.factory;
}

OSStatus AudioComponentManager::instantiate(AudioComponent component, AudioComponentInstance* out)
{
	AudioComponentFactoryFunction factory;
	AudioComponentDescription desc;

	*out = nullptr;
	{
		std::unique_lock<std::recursive_mutex> l(m_mutex);
		Component* c = getById(component);
		if (!c || !(factory = loadFactory(*c)))
			return invalidComponentID;
		desc = c->reg.desc;
	}

	AudioComponentPlugInInterface* object = factory(&desc);
	if (!object)
		return invalidComponentID;

	uint32_t id = 0;
	Slot* slot = nullptr;
	{
		std::unique_lock<std::mutex> l(m_slotsMutex);
		for (uint32_t i = 0; i < kSlots && !slot; i++)
		{
			if (m_nextSlot == kSlots)
			{
				// Handles of a slot differ between generations, so that a handle kept
				// after its instance was disposed of does not reach another instance.
				m_nextSlot = 0;
				m_generation = m_generation % 0x7fff + 1;
			}
			Slot& candidate = s_slots[m_nextSlot];
			if (candidate.id.load(std::memory_order_relaxed) == 0)
			{
				id = 0x80000000 | m_generation << kSlotBits | m_nextSlot;
				slot = &candidate;
				slot->object.store(object, std::memory_order_relaxed);
				slot->component.store(component, std::memory_order_relaxed);
				slot->id.store(id, std::memory_order_release);
			}
			m_nextSlot++;
		}
	}

	AudioComponentInstance instance = (AudioComponentInstance) uintptr_t(id);
	// A plug-in whose Open fails has already released itself; Close must not follow.
	OSStatus status = slot ? object->Open(object, instance) : OSStatus(kAudioComponentErr_TooManyInstances);
	if (status == noErr)
		*out = instance;
	else if (slot)
	{
		slot->object.store(nullptr, std::memory_order_relaxed);
		slot->id.store(0, std::memory_order_release);
	}
	return status;
}

const AudioComponentManager::Slot* AudioComponentManager::slot(AudioComponentInstance instance)
{
	const uint32_t id = uint32_t(uintptr_t(instance));
	const Slot& s = s_slots[id & (kSlots - 1)];
	return s.id.load(std::memory_order_acquire) == id ? &s : nullptr;
}

OSStatus AudioComponentManager::dispose(AudioComponentInstance instance)
{
	const uint32_t id = uint32_t(uintptr_t(instance));
	Slot& s = s_slots[id & (kSlots - 1)];
	AudioComponentPlugInInterface* object;

	{
		std::unique_lock<std::mutex> l(m_slotsMutex);
		if (s.id.load(std::memory_order_relaxed) != id || !(object = s.object.exchange(nullptr)))
			return badComponentInstance;
	}

	// The unit may still ask for its own component while it closes
	OSStatus status = object->Close(object);
	s.id.store(0, std::memory_order_release);
	return status;
}

AudioComponentPlugInInterface* AudioComponentManager::instanceInterface(AudioComponentInstance instance)
{
	const Slot* s = slot(instance);
	return s ? s->object.load(std::memory_order_relaxed) : nullptr;
}

AudioComponent AudioComponentManager::getComponent(AudioComponentInstance instance)
{
	const Slot* s = slot(instance);
	return s ? s->component.load(std::memory_order_relaxed) : nullptr;
}

// Component lists published by Audio Unit extensions are kept in a preference domain so
// that later launches of any host see them.
#define kExtensionsDomain CFSTR("com.apple.audio.AudioComponentExtensions")

void AudioComponentManager::setExtensionComponents(CFStringRef extension, CFArrayRef components)
{
	CFPreferencesSetAppValue(extension, components, kExtensionsDomain);
	CFPreferencesAppSynchronize(kExtensionsDomain);

	bool changed = false;
	{
		std::unique_lock<std::recursive_mutex> l(m_mutex);
		for (auto it = m_bundles.begin(); it != m_bundles.end(); ++it)
		{
			if (it->second.extension && CFEqual(it->second.extension, extension))
			{
				unregister(it->second);
				loadBundle(it->first, it->second);
				changed = true;
			}
		}
	}
	if (changed)
		CFNotificationCenterPostNotification(CFNotificationCenterGetLocalCenter(), kAudioComponentRegistrationsChangedNotification, nullptr, nullptr, true);
}

CFArrayRef AudioComponentManager::copyExtensionComponents(CFStringRef extension)
{
	CFPropertyListRef value = CFPreferencesCopyAppValue(extension, kExtensionsDomain);
	if (value && CFGetTypeID(value) != CFArrayGetTypeID())
	{
		CFRelease(value);
		value = nullptr;
	}
	return (CFArrayRef) value;
}
