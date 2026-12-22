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
#include <AudioToolbox/AudioToolbox.h>
#include <Block.h>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

// A system sound is a short file held in memory; each time it is played it
// gets an audio queue of its own, which disposes of itself at the end.

namespace {

struct Sound
{
	AudioStreamBasicDescription format = {};
	std::vector<uint8_t> data;
	UInt32 isUI = 1, completes = 0;
	struct Completion { AudioServicesSystemSoundCompletionProc proc = nullptr; void* user = nullptr; CFRunLoopRef loop = nullptr; CFStringRef mode = nullptr; } completion;
};

// Never destroyed: a sound may end while the process exits.
std::mutex& s_lock = *new std::mutex;
std::map<SystemSoundID, std::shared_ptr<Sound>>& s_sounds = *new std::map<SystemSoundID, std::shared_ptr<Sound>>;
SystemSoundID s_next = 0x1001;		// the ones below are the system's own

std::shared_ptr<Sound> find(SystemSoundID id)
{
	std::lock_guard<std::mutex> l(s_lock);
	const auto it = s_sounds.find(id);
	return it == s_sounds.end() ? nullptr : it->second;
}

struct Playing { SystemSoundID id; std::shared_ptr<Sound> sound; void (^done)(void); };

void finished(Playing* p)
{
	if (p->done)
	{
		p->done();
		Block_release(p->done);
	}
	std::unique_lock<std::mutex> l(s_lock);
	const auto it = s_sounds.find(p->id);
	const Sound::Completion c = it == s_sounds.end() ? Sound::Completion() : it->second->completion;
	if (c.proc)
	{
		const SystemSoundID id = p->id;
		CFRunLoopRef loop = c.loop ? c.loop : CFRunLoopGetMain();
		CFRunLoopPerformBlock(loop, c.mode ? c.mode : kCFRunLoopDefaultMode, ^{ c.proc(id, c.user); });
		CFRunLoopWakeUp(loop);
	}
	l.unlock();
	delete p;
}

void play(SystemSoundID id, void (^done)(void))
{
	auto* p = new Playing{ id, find(id), nullptr };
	if (done)
		p->done = Block_copy(done);
	AudioQueueRef q = nullptr;
	AudioQueueBufferRef b;
	const auto ignore = [](void*, AudioQueueRef, AudioQueueBufferRef) {};
	bool ok = p->sound && !p->sound->data.empty() && !AudioQueueNewOutput(&p->sound->format, ignore, nullptr, nullptr, nullptr, 0, &q);
	if (ok)
	{
		ok = !AudioQueueAllocateBuffer(q, p->sound->data.size(), &b);
		if (ok)
		{
			memcpy(b->mAudioData, p->sound->data.data(), p->sound->data.size());
			b->mAudioDataByteSize = p->sound->data.size();
			ok = !AudioQueueEnqueueBuffer(q, b, 0, nullptr) && !AudioQueueStart(q, nullptr)
				&& !AudioQueueAddPropertyListener(q, kAudioQueueProperty_IsRunning, [](void* user, AudioQueueRef q, AudioQueuePropertyID) {
					UInt32 running = 1, size = sizeof running;
					if (AudioQueueGetProperty(q, kAudioQueueProperty_IsRunning, &running, &size) || running)
						return;
					finished(static_cast<Playing*>(user));
					AudioQueueDispose(q, true);
				}, p)
				&& !AudioQueueStop(q, false);
		}
	}
	if (ok)
		return;
	if (q)
		AudioQueueDispose(q, true);
	// Nothing to hear, but whoever waits for the end must learn of it.
	dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{ finished(p); });
}

}

OSStatus AudioServicesCreateSystemSoundID(CFURLRef url, SystemSoundID* out)
{
	if (!url || !out)
		return kAudio_ParamError;
	*out = 0;
	ExtAudioFileRef file;
	if (const OSStatus err = ExtAudioFileOpenURL(url, &file))
		return err;
	auto sound = std::make_shared<Sound>();
	AudioStreamBasicDescription& f = sound->format;
	UInt32 size = sizeof f;
	OSStatus err = ExtAudioFileGetProperty(file, kExtAudioFileProperty_FileDataFormat, &size, &f);
	const UInt32 frame = 4 * f.mChannelsPerFrame;
	f = { f.mSampleRate, kAudioFormatLinearPCM, kAudioFormatFlagsNativeFloatPacked, frame, 1, frame, f.mChannelsPerFrame, 32, 0 };
	SInt64 length = 0;
	size = sizeof length;
	if (!err)
		err = ExtAudioFileGetProperty(file, kExtAudioFileProperty_FileLengthFrames, &size, &length);
	if (!err && length > 30 * f.mSampleRate)
		err = kAudioServicesSystemSoundExceededMaximumDurationError;		// the documented limit is thirty seconds
	if (!err)
		err = ExtAudioFileSetProperty(file, kExtAudioFileProperty_ClientDataFormat, sizeof f, &f);
	if (!err)
	{
		sound->data.resize(length * frame);
		UInt32 done = 0;
		while (!err && done < length)
		{
			UInt32 n = length - done;
			AudioBufferList l = { 1, { { f.mChannelsPerFrame, n * frame, sound->data.data() + size_t(done) * frame } } };
			err = ExtAudioFileRead(file, &n, &l);
			if (!n)
				break;
			done += n;
		}
		sound->data.resize(size_t(done) * frame);
	}
	ExtAudioFileDispose(file);
	if (err)
		return err;
	std::lock_guard<std::mutex> l(s_lock);
	s_sounds[*out = s_next++] = sound;
	return noErr;
}

static void forget(Sound& s)
{
	if (s.completion.loop)
		CFRelease(s.completion.loop);
	if (s.completion.mode)
		CFRelease(s.completion.mode);
	s.completion = {};
}

OSStatus AudioServicesDisposeSystemSoundID(SystemSoundID id)
{
	std::lock_guard<std::mutex> l(s_lock);
	const auto it = s_sounds.find(id);
	if (it == s_sounds.end())
		return kAudioServicesSystemSoundUnspecifiedError;
	forget(*it->second);
	s_sounds.erase(it);
	return noErr;
}

OSStatus AudioServicesAddSystemSoundCompletion(SystemSoundID id, CFRunLoopRef loop, CFStringRef mode, AudioServicesSystemSoundCompletionProc proc, void* user)
{
	if (!proc)
		return kAudio_ParamError;
	std::lock_guard<std::mutex> l(s_lock);
	auto& sound = s_sounds[id];
	if (!sound)
		sound = std::make_shared<Sound>();		// one of the system's own
	forget(*sound);
	sound->completion = { proc, user, loop ? (CFRunLoopRef)CFRetain(loop) : nullptr, mode ? (CFStringRef)CFRetain(mode) : nullptr };
	return noErr;
}

void AudioServicesRemoveSystemSoundCompletion(SystemSoundID id)
{
	std::lock_guard<std::mutex> l(s_lock);
	const auto it = s_sounds.find(id);
	if (it != s_sounds.end())
		forget(*it->second);
}

void AudioServicesPlaySystemSoundWithCompletion(SystemSoundID id, void (^done)(void)) { play(id, done); }
void AudioServicesPlayAlertSoundWithCompletion(SystemSoundID id, void (^done)(void)) { play(id, done); }
void AudioServicesPlaySystemSound(SystemSoundID id) { play(id, nullptr); }
void AudioServicesPlayAlertSound(SystemSoundID id) { play(id, nullptr); }

static OSStatus flag(AudioServicesPropertyID id, UInt32 size, const void* specifier, std::shared_ptr<Sound>* sound, UInt32** value)
{
	if (id != kAudioServicesPropertyIsUISound && id != kAudioServicesPropertyCompletePlaybackIfAppDies)
		return kAudioServicesUnsupportedPropertyError;
	if (size != sizeof(SystemSoundID) || !specifier)
		return kAudioServicesBadSpecifierSizeError;
	if (!(*sound = find(*static_cast<const SystemSoundID*>(specifier))))
		return kAudio_ParamError;
	*value = id == kAudioServicesPropertyIsUISound ? &(*sound)->isUI : &(*sound)->completes;
	return noErr;
}

OSStatus AudioServicesGetPropertyInfo(AudioServicesPropertyID id, UInt32 specifierSize, const void* specifier, UInt32* size, Boolean* writable)
{
	std::shared_ptr<Sound> sound;
	UInt32* value;
	const OSStatus err = flag(id, specifierSize, specifier, &sound, &value);
	if (size)
		*size = err ? 0 : sizeof(UInt32);
	if (writable)
		*writable = !err;
	return err;
}

OSStatus AudioServicesGetProperty(AudioServicesPropertyID id, UInt32 specifierSize, const void* specifier, UInt32* size, void* out)
{
	std::shared_ptr<Sound> sound;
	UInt32* value;
	if (const OSStatus err = flag(id, specifierSize, specifier, &sound, &value))
		return err;
	if (!size || !out || *size < sizeof(UInt32))
		return kAudioServicesBadPropertySizeError;
	*size = sizeof(UInt32);
	std::lock_guard<std::mutex> l(s_lock);
	*static_cast<UInt32*>(out) = *value;
	return noErr;
}

OSStatus AudioServicesSetProperty(AudioServicesPropertyID id, UInt32 specifierSize, const void* specifier, UInt32 size, const void* data)
{
	std::shared_ptr<Sound> sound;
	UInt32* value;
	if (const OSStatus err = flag(id, specifierSize, specifier, &sound, &value))
		return err;
	if (size != sizeof(UInt32) || !data)
		return kAudioServicesBadPropertySizeError;
	std::lock_guard<std::mutex> l(s_lock);
	*value = *static_cast<const UInt32*>(data);
	return noErr;
}
