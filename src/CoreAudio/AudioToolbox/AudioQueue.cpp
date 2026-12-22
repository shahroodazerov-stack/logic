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
#include <CoreAudio/CoreAudio.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <dispatch/dispatch.h>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

// Three threads meet here. The client calls in; a feeder thread per queue
// converts between the client's buffers and a ring of the device's floats; the
// device's I/O thread only moves samples between that ring and the device and
// never waits. Client callbacks run on the client's run loop or dispatch queue,
// or on a serial queue of our own, and never with our lock held.

namespace {

typedef std::vector<uint8_t> Bytes;

const OSStatus kPaused = 'wait';		// our converter callbacks have no more to give for now
const UInt32 kMostChannels = 64;

AudioStreamBasicDescription floats(double rate, UInt32 channels)
{
	return { rate, kAudioFormatLinearPCM, kAudioFormatFlagsNativeFloatPacked, 4 * channels, 1, 4 * channels, channels, 32, 0 };
}

struct ConverterDeleter { void operator()(AudioConverterRef c) const { AudioConverterDispose(c); } };
typedef std::unique_ptr<OpaqueAudioConverter, ConverterDeleter> Converter;

OSStatus makeConverter(const AudioStreamBasicDescription& from, const AudioStreamBasicDescription& to, Converter* out)
{
	AudioConverterRef c = nullptr;
	const OSStatus err = AudioConverterNew(&from, &to, &c);
	out->reset(c);
	return err;
}

// One writer, one reader, interleaved floats.
struct Ring
{
	std::vector<float> data;
	UInt32 channels = 1, frames = 0;
	std::atomic<uint64_t> written{ 0 }, taken{ 0 };
	void reset(UInt32 c, UInt32 f) { channels = c; frames = f; data.assign(size_t(c) * f, 0); written = taken = 0; }
	UInt32 filled() const { return written - taken; }
	float* at(uint64_t frame) { return data.data() + size_t(frame % frames) * channels; }
	UInt32 run(uint64_t frame, UInt32 n) const { return std::min<uint64_t>(n, frames - frame % frames); }		// contiguous
};

struct Buffer
{
	Buffer(UInt32 bytes, UInt32 packetCount) : data(bytes), descriptions(packetCount), shared{ bytes, data.data(), 0, nullptr, packetCount, packetCount ? descriptions.data() : nullptr, 0 } {}
	Bytes data;
	std::vector<AudioStreamPacketDescription> descriptions;
	AudioQueueBuffer shared;		// what the client sees
	bool queued = false;
	UInt32 packets = 0, next = 0;	// output: how many, and which one is decoded next
	SInt64 skip = 0, frames = 0;	// output: frames still to drop, then frames to play
	std::vector<AudioQueueParameterEvent> parameters;
	bool scheduled = false;
	SInt64 start = 0;				// queue time
};

// A parameter's new value, to take effect when the device reaches a ring position.
struct Change { uint64_t at; AudioQueueParameterID id; Float32 value; };

}

struct OpaqueAudioQueueTimeline { UInt32 seen; };

struct OpaqueAudioQueue : std::enable_shared_from_this<OpaqueAudioQueue>
{
	typedef std::unique_lock<std::mutex> Lock;

	bool input = false;
	AudioStreamBasicDescription format = {};
	std::mutex lock;
	std::condition_variable changed;
	std::vector<std::unique_ptr<Buffer>> buffers;
	std::deque<Buffer*> queue;
	std::vector<std::unique_ptr<OpaqueAudioQueueTimeline>> timelines;
	struct Listener { AudioQueuePropertyID id; AudioQueuePropertyListenerProc proc; void* user; };
	std::vector<Listener> listeners;

	// Everything below is used with the lock held, except by the I/O thread.

	// Callbacks.
	std::function<void(AudioQueueBufferRef, const AudioTimeStamp*, UInt32, const AudioStreamPacketDescription*)> client;
	CFRunLoopRef runLoop = nullptr;
	CFStringRef mode = nullptr;
	dispatch_queue_t callbacks = nullptr;
	std::recursive_mutex calling;			// held during each callback, so that disposal can wait for it
	std::atomic<bool> dead{ false };
	std::atomic<pthread_t> returning{ nullptr };		// the thread telling the client of a buffer given back by a reset

	// State. "Running" is what the client is told; "started" is whether the device is wanted.
	bool running = false, started = false, paused = false, ending = false, disposing = false, quit = false, deviceChanged = false;
	std::thread feeder;
	dispatch_semaphore_t cycle = dispatch_semaphore_create(0);

	// The device.
	AudioDeviceID chosen = 0, device = 0;
	AudioDeviceIOProcID proc = nullptr;
	double deviceRate = 0;
	UInt32 deviceChannels = 0, latency = 0;
	Ring ring;
	std::atomic<UInt64> startHost{ 0 };
	std::atomic<uint64_t> cycles{ 0 };		// device frames since the start
	std::atomic<bool> hungry{ false };		// output: there should be sound
	std::atomic<UInt32> discontinuities{ 0 };
	std::atomic<UInt32> clockVersion{ 0 };	// odd while the two below change
	std::atomic<UInt64> clockHost{ 0 };
	std::atomic<uint64_t> clockFrame{ 0 };	// device frames since the start that the client hears at clockHost
	SInt64 base = 0;						// queue time when the device started

	// Output.
	Converter decoder, resampler, offline;
	Bytes cookie, layout;
	OSStatus converterError = noErr;
	std::vector<float> decoded, mixed;
	size_t decodedAt = 0;					// frames of `decoded` already used
	SInt64 made = 0;						// queue time of the next frame to be decoded
	bool draining = false;
	Buffer* finished = nullptr;
	double outRate = 0;
	UInt32 outChannels = 0;
	AudioStreamBasicDescription offlineFormat = {};
	Bytes offlineLayout;
	std::atomic<Float32> parameters[14];
	Change changes[64];
	std::atomic<UInt32> changesWritten{ 0 }, changesTaken{ 0 };
	Float32 volume = 1, volumeTarget = 1, volumeStep = 0, pan = 0;		// the device thread's
	std::atomic<bool> metering{ false };
	std::atomic<Float32> average[kMostChannels] = {}, peak[kMostChannels] = {};

	// Input.
	Converter encoder;
	std::vector<float> captured;
	UInt32 encodedBytes = 0;
	SInt64 encodedFrames = 0, bufferStart = 0;

	OpaqueAudioQueue()
	{
		for (auto& p : parameters)
			p = 0;
		parameters[kAudioQueueParam_Volume] = parameters[kAudioQueueParam_PlayRate] = 1;
	}
	~OpaqueAudioQueue();

	bool described() const { return !format.mBytesPerPacket || !format.mFramesPerPacket; }
	Buffer* find(AudioQueueBufferRef b) { for (auto& p : buffers) if (&p->shared == b) return p.get(); return nullptr; }

	void deliver(std::function<void()> f);
	void giveBack(Buffer* b, bool reset);
	void notify(AudioQueuePropertyID id);
	void setRunning(bool r);

	OSStatus startDevice();
	void stopDevice();
	static OSStatus ioProc(AudioObjectID, const AudioTimeStamp* now, const AudioBufferList* in, const AudioTimeStamp* inTime, AudioBufferList* out, const AudioTimeStamp* outTime, void* self);
	void play(AudioBufferList* out, const AudioTimeStamp* time);
	void record(const AudioBufferList* in, const AudioTimeStamp* time);
	void setClock(const AudioTimeStamp* time, uint64_t frame);
	void apply(const Change& c);
	void feed();
	bool fillRing();
	void drainRing(bool end);
	void deliverInput(bool even);
	void clear(bool reset);
	void discard();

	OSStatus prepareOutput(double rate, UInt32 channels);
	bool decodeSome();
	UInt32 pull(float* out, UInt32 frames);
	void change(AudioQueueParameterID id, Float32 value, uint64_t at);
	bool exhausted() const { return queue.empty() && !finished && decodedAt * format.mChannelsPerFrame >= decoded.size(); }
	SInt64 now(UInt64* host);
	OSStatus enqueue(AudioQueueBufferRef b, UInt32 count, const AudioStreamPacketDescription* d, UInt32 trimStart, UInt32 trimEnd, UInt32 parameterCount,
		const AudioQueueParameterEvent* events, const AudioTimeStamp* start, AudioTimeStamp* actual);
	void finishStop();
};
typedef OpaqueAudioQueue Queue;

// The client's reference is a plain pointer; this is what keeps it alive. Never
// destroyed, because feeders still run while the process exits.
static std::mutex& s_liveLock = *new std::mutex;
static std::vector<std::shared_ptr<Queue>>& s_live = *new std::vector<std::shared_ptr<Queue>>;
static std::shared_ptr<Queue> live(AudioQueueRef q)
{
	std::lock_guard<std::mutex> l(s_liveLock);
	for (const auto& p : s_live)
		if (p.get() == q)
			return p;
	return nullptr;
}
static void forget(Queue* q)
{
	std::lock_guard<std::mutex> l(s_liveLock);
	s_live.erase(std::remove_if(s_live.begin(), s_live.end(), [&](const auto& p) { return p.get() == q; }), s_live.end());
}

Queue::~OpaqueAudioQueue()
{
	if (runLoop)
		CFRelease(runLoop);
	if (mode)
		CFRelease(mode);
	if (callbacks)
		dispatch_release(callbacks);
	dispatch_release(cycle);
}

// ---------------------------------------------------------------- callbacks

void Queue::deliver(std::function<void()> f)
{
	auto self = shared_from_this();
	void (^block)(void) = ^{
		std::lock_guard<std::recursive_mutex> l(self->calling);
		if (!self->dead)
			f();
	};
	if (runLoop)
	{
		CFRunLoopPerformBlock(runLoop, mode, block);
		CFRunLoopWakeUp(runLoop);
	}
	else
		dispatch_async(callbacks, block);
}

void Queue::giveBack(Buffer* b, bool reset)
{
	b->queued = false;
	AudioQueueBufferRef shared = &b->shared;
	deliver([this, shared, reset] {
		if (reset)
			returning = pthread_self();
		const AudioTimeStamp none = {};
		client(shared, &none, 0, shared->mPacketDescriptions);
		returning = nullptr;
	});
}

void Queue::notify(AudioQueuePropertyID id)
{
	for (const Listener& l : listeners)
		if (l.id == id)
			deliver([this, l] { l.proc(l.user, this, l.id); });
}

void Queue::setRunning(bool r)
{
	if (running == r)
		return;
	running = r;
	notify(kAudioQueueProperty_IsRunning);
}

// ---------------------------------------------------------------- the device

template <typename T> static OSStatus get(AudioObjectID o, UInt32 selector, UInt32 scope, T* v)
{
	const AudioObjectPropertyAddress a = { selector, scope, kAudioObjectPropertyElementMaster };
	UInt32 size = sizeof *v;
	return AudioObjectGetPropertyData(o, &a, 0, nullptr, &size, v);
}

static AudioObjectPropertyAddress defaultAddress(bool input)
{
	return { input ? UInt32(kAudioHardwarePropertyDefaultInputDevice) : UInt32(kAudioHardwarePropertyDefaultOutputDevice), kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMaster };
}

static OSStatus defaultChanged(AudioObjectID, UInt32, const AudioObjectPropertyAddress*, void* p)
{
	if (auto q = live(static_cast<Queue*>(p)))
	{
		Queue::Lock l(q->lock);
		q->deviceChanged = q->proc && !q->chosen;
		q->changed.notify_all();
		dispatch_semaphore_signal(q->cycle);
	}
	return noErr;
}

static UInt32 channelCount(AudioDeviceID d, bool input)
{
	const AudioObjectPropertyAddress a = { kAudioDevicePropertyStreamConfiguration, input ? UInt32(kAudioObjectPropertyScopeInput) : UInt32(kAudioObjectPropertyScopeOutput), kAudioObjectPropertyElementMaster };
	UInt32 size = 0, n = 0;
	if (AudioObjectGetPropertyDataSize(d, &a, 0, nullptr, &size) || size < sizeof(UInt32))
		return 0;
	Bytes b(size);
	if (AudioObjectGetPropertyData(d, &a, 0, nullptr, &size, b.data()))
		return 0;
	const auto* l = reinterpret_cast<const AudioBufferList*>(b.data());
	for (UInt32 i = 0; i < l->mNumberBuffers; i++)
		n += l->mBuffers[i].mNumberChannels;
	return n;
}

OSStatus Queue::startDevice()
{
	device = chosen;
	if (!device && get(kAudioObjectSystemObject, defaultAddress(input).mSelector, kAudioObjectPropertyScopeGlobal, &device))
		device = 0;
	if (!device)
		return kAudioQueueErr_InvalidDevice;
	UInt32 frames = 512;
	if (get(device, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, &deviceRate) || !(deviceRate > 0))
		return kAudioQueueErr_InvalidDevice;
	get(device, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, &frames);
	if (get(device, kAudioDevicePropertyLatency, input ? UInt32(kAudioObjectPropertyScopeInput) : UInt32(kAudioObjectPropertyScopeOutput), &latency))
		latency = 0;
	deviceChannels = std::min(channelCount(device, input), kMostChannels);
	if (!deviceChannels)
		return kAudioQueueErr_InvalidDevice;
	const UInt32 room = std::max<UInt32>(deviceRate / (input ? 1 : 5), frames * 4);
	OSStatus err;
	if (input)
	{
		ring.reset(deviceChannels, room);
		if (!encoder && (err = makeConverter(floats(deviceRate, format.mChannelsPerFrame), format, &encoder)))
			return err;
	}
	else
	{
		// Sound prepared for this same device stays; see AudioQueuePrime.
		if (ring.data.empty() || ring.channels != deviceChannels || outRate != deviceRate || ring.frames != room)
			ring.reset(deviceChannels, room);
		if ((err = prepareOutput(deviceRate, deviceChannels)))
			return err;
		changesTaken = changesWritten.load();
		volume = volumeTarget = parameters[kAudioQueueParam_Volume];
		volumeStep = 0;
		pan = parameters[kAudioQueueParam_Pan];
	}
	cycles = 0;
	clockHost = 0;
	discontinuities++;
	if ((err = AudioDeviceCreateIOProcID(device, ioProc, this, &proc)))
		return err;
	if ((err = AudioDeviceStart(device, proc)))
	{
		AudioDeviceDestroyIOProcID(device, proc);
		proc = nullptr;
		return err;
	}
	return noErr;
}

// After this the I/O thread is out of our code.
void Queue::stopDevice()
{
	if (!proc)
		return;
	base = now(nullptr);
	AudioDeviceStop(device, proc);
	AudioDeviceDestroyIOProcID(device, proc);
	proc = nullptr;
}

OSStatus Queue::ioProc(AudioObjectID, const AudioTimeStamp*, const AudioBufferList* in, const AudioTimeStamp* inTime, AudioBufferList* out, const AudioTimeStamp* outTime, void* p)
{
	auto* q = static_cast<Queue*>(p);
	if (q->input)
		q->record(in, inTime);
	else
		q->play(out, outTime);
	dispatch_semaphore_signal(q->cycle);
	return noErr;
}

void Queue::setClock(const AudioTimeStamp* time, uint64_t frame)
{
	if (!(time->mFlags & kAudioTimeStampHostTimeValid))
		return;
	clockVersion++;
	clockHost = time->mHostTime;
	clockFrame = frame;
	clockVersion++;
}

void Queue::apply(const Change& c)
{
	if (c.id == kAudioQueueParam_Pan)
		pan = c.value;
	else if (c.id == kAudioQueueParam_Volume)
	{
		const Float32 frames = parameters[kAudioQueueParam_VolumeRampTime] * deviceRate;
		volumeTarget = c.value;
		volumeStep = frames >= 1 ? (volumeTarget - volume) / frames : 0;
		if (!volumeStep)
			volume = volumeTarget;
	}
}

static UInt32 bufferFrames(const AudioBufferList* l) { return l && l->mNumberBuffers && l->mBuffers[0].mNumberChannels ? l->mBuffers[0].mDataByteSize / (4 * l->mBuffers[0].mNumberChannels) : 0; }

// How many frames of this cycle come before the requested start.
static UInt32 beforeStart(std::atomic<UInt64>& start, const AudioTimeStamp* time, UInt32 frames, double rate)
{
	const UInt64 s = start;
	if (!s)
		return 0;
	if (!(time->mFlags & kAudioTimeStampHostTimeValid))
		return frames;			// a device's first cycles may not know yet
	if (time->mHostTime < s)
	{
		const double early = std::round(AudioConvertHostTimeToNanos(s - time->mHostTime) * 1e-9 * rate);
		if (early >= frames)
			return frames;
		start = 0;
		return early;
	}
	start = 0;
	return 0;
}

void Queue::play(AudioBufferList* out, const AudioTimeStamp* time)
{
	const UInt32 frames = bufferFrames(out), wait = beforeStart(startHost, time, frames, deviceRate);
	for (UInt32 i = 0; out && i < out->mNumberBuffers; i++)
		memset(out->mBuffers[i].mData, 0, out->mBuffers[i].mDataByteSize);
	if (wait == frames)
		return;
	const uint64_t from = ring.taken;
	const UInt32 n = std::min(ring.filled(), frames - wait);
	Float32 sum[kMostChannels] = {}, top[kMostChannels] = {};
	for (UInt32 f = 0; f < n; f++)
	{
		for (UInt32 t = changesTaken; t != changesWritten && changes[t % 64].at <= from + f; changesTaken = ++t)
			apply(changes[t % 64]);
		if (volumeStep)
		{
			volume += volumeStep;
			if (volumeStep > 0 ? volume >= volumeTarget : volume <= volumeTarget)
				volume = volumeTarget, volumeStep = 0;
		}
		const float* in = ring.at(from + f);
		UInt32 c = 0;
		for (UInt32 b = 0; b < out->mNumberBuffers; b++)
		{
			const UInt32 width = out->mBuffers[b].mNumberChannels;
			float* to = static_cast<float*>(out->mBuffers[b].mData) + size_t(wait + f) * width;
			for (UInt32 i = 0; i < width && c < ring.channels; i++, c++)
			{
				const float gain = ring.channels < 2 || c > 1 ? volume : volume * std::min(1.f, c ? 1 + pan : 1 - pan), v = in[c] * gain;
				to[i] = v;
				sum[c] += v * v;
				top[c] = std::max(top[c], std::fabs(v));
			}
		}
	}
	if (!n)
		for (UInt32 t = changesTaken; t != changesWritten; changesTaken = ++t)
			apply(changes[t % 64]);
	ring.taken = from + n;
	if (metering && frames)
		for (UInt32 c = 0; c < ring.channels; c++)
		{
			average[c] = std::sqrt(sum[c] / frames);
			peak[c] = std::max(top[c], peak[c] * std::exp(-Float32(frames) / Float32(deviceRate)));
		}
	setClock(time, cycles - wait);
	if (wait + n < frames && hungry)
		discontinuities++;
	cycles += frames - wait;
}

void Queue::record(const AudioBufferList* in, const AudioTimeStamp* time)
{
	const UInt32 frames = bufferFrames(in), wait = beforeStart(startHost, time, frames, deviceRate);
	if (wait == frames)
		return;
	const uint64_t at = ring.written;
	const UInt32 n = std::min(frames - wait, ring.frames - ring.filled());
	for (UInt32 f = 0; f < n; f++)
	{
		float* to = ring.at(at + f);
		UInt32 c = 0;
		for (UInt32 b = 0; b < in->mNumberBuffers; b++)
		{
			const UInt32 width = in->mBuffers[b].mNumberChannels;
			const float* from = static_cast<const float*>(in->mBuffers[b].mData) + size_t(wait + f) * width;
			for (UInt32 i = 0; i < width && c < ring.channels; i++)
				to[c++] = from[i];
		}
	}
	setClock(time, cycles - wait);
	ring.written = at + n;
	cycles += frames - wait;
	if (n < frames - wait)
		discontinuities++;		// the client did not keep up
}

// Queue time, in the queue's own rate, of what the device is doing right now.
SInt64 Queue::now(UInt64* host)
{
	const UInt64 h = AudioGetCurrentHostTime();
	if (host)
		*host = h;
	if (!proc)
		return base;
	UInt64 clock;
	uint64_t frame;
	UInt32 version;
	do
	{
		version = clockVersion;
		clock = clockHost;
		frame = clockFrame;
	}
	while (version & 1 || version != clockVersion);
	if (!clock)
		return base;
	const double ahead = h >= clock ? double(AudioConvertHostTimeToNanos(h - clock)) : -double(AudioConvertHostTimeToNanos(clock - h));
	const double at = double(frame) + std::min(ahead * 1e-9 * deviceRate, double(ring.frames));
	return base + std::max<SInt64>(0, std::llround(at * format.mSampleRate / deviceRate));
}

// ---------------------------------------------------------------- output

// Everything between the decoder and a client of `rate` and `channels`.
OSStatus Queue::prepareOutput(double rate, UInt32 channels)
{
	if (!decoder)
	{
		if (const OSStatus err = makeConverter(format, floats(format.mSampleRate, format.mChannelsPerFrame), &decoder))
			return err;
		if (!cookie.empty())
			AudioConverterSetProperty(decoder.get(), kAudioConverterDecompressionMagicCookie, cookie.size(), cookie.data());
	}
	if (rate == outRate && channels == outChannels)
		return noErr;
	resampler.reset();
	if (rate != format.mSampleRate)
		if (const OSStatus err = makeConverter(floats(format.mSampleRate, channels), floats(rate, channels), &resampler))
			return err;
	outRate = rate;
	outChannels = channels;
	return noErr;
}

// Which of the source's channels goes where, and how loud.
static std::vector<Float32> mixGains(UInt32 from, UInt32 to, const Bytes& layout)
{
	std::vector<Float32> m(size_t(from) * to);
	if (from > 1 && !layout.empty() && to <= 2)
	{
		AudioChannelLayout target = {};
		target.mChannelLayoutTag = to == 1 ? kAudioChannelLayoutTag_Mono : kAudioChannelLayoutTag_Stereo;
		const void* pair[2] = { layout.data(), &target };
		UInt32 size = m.size() * sizeof(Float32);
		if (!AudioFormatGetProperty(kAudioFormatProperty_MatrixMixMap, sizeof pair, pair, &size, m.data()))
			return m;
	}
	if (from == 1)
		m[0] = m[std::min(to, 2u) - 1] = 1;		// to both sides
	else if (to == 1)
		std::fill(m.begin(), m.end(), 1.f / from);
	else
		for (UInt32 i = 0; i < std::min(from, to); i++)
			m[size_t(i) * to + i] = 1;
	return m;
}

void Queue::change(AudioQueueParameterID id, Float32 value, uint64_t at)
{
	parameters[id] = value;
	const UInt32 w = changesWritten;
	if (!proc)
		return;			// read when the device starts
	if (w - changesTaken >= 64)
		return;			// ponytail: a 65th change within one ring of sound is dropped; enlarge if anyone automates that densely
	changes[w % 64] = { at, id, value };
	changesWritten = w + 1;
}

// Adds sound to `decoded`. False when there is nothing to add for now.
bool Queue::decodeSome()
{
	const UInt32 channels = format.mChannelsPerFrame;
	decoded.erase(decoded.begin(), decoded.begin() + decodedAt * channels);
	decodedAt = 0;
	if (finished)
	{
		// Everything it held has been taken.
		Buffer* b = finished;
		finished = nullptr;
		giveBack(b, false);
	}
	if (queue.empty())
	{
		if (!draining || !decoder)
			return false;
		draining = false;
		AudioConverterReset(decoder.get());
		return false;
	}
	Buffer* b = queue.front();
	if (b->scheduled && b->next == 0 && made < b->start)
	{
		const SInt64 silence = std::min<SInt64>(b->start - made, 4096);
		decoded.resize(silence * channels, 0);
		made += silence;
		return true;
	}
	if (!b->next)
	{
		const uint64_t at = ring.written + std::llround((decoded.size() / channels) * outRate / format.mSampleRate);
		for (const AudioQueueParameterEvent& e : b->parameters)
			change(e.mID, e.mValue, at);
		b->parameters.clear();
	}
	struct Feed { Queue* q; Buffer* b; UInt32 limit; AudioStreamPacketDescription d; } f = { this, b, described() ? 1u : 4096u, {} };
	UInt32 want = format.mFramesPerPacket ? std::max(4096u, format.mFramesPerPacket) : 5760;		// the longest variable packets
	decoded.resize(size_t(want) * channels);
	AudioBufferList list = { 1, { { channels, want * 4 * channels, decoded.data() } } };
	const OSStatus err = AudioConverterFillComplexBuffer(decoder.get(), [](AudioConverterRef, UInt32* packets, AudioBufferList* data, AudioStreamPacketDescription** d, void* user) {
			auto* f = static_cast<Feed*>(user);
			Buffer* b = f->b;
			const UInt32 n = std::min(std::min(*packets, f->limit), b->packets - b->next);
			*packets = n;
			if (!n)
				return kPaused;
			char* bytes = static_cast<char*>(b->shared.mAudioData);
			const UInt32 size = f->q->format.mBytesPerPacket;
			if (b->descriptions.empty() || size)
			{
				data->mBuffers[0].mData = bytes + size_t(b->next) * size;
				data->mBuffers[0].mDataByteSize = n * size;
			}
			else
			{
				f->d = b->descriptions[b->next];
				data->mBuffers[0].mData = bytes + f->d.mStartOffset;
				data->mBuffers[0].mDataByteSize = f->d.mDataByteSize;
				f->d.mStartOffset = 0;
				if (d)
					*d = &f->d;
			}
			b->next += n;
			f->limit = f->limit == 1 ? 0 : f->limit - n;
			return OSStatus(noErr);
		}, &f, &want, &list, nullptr);
	if (err && err != kPaused)
	{
		if (!f.d.mDataByteSize && b->next < b->packets)
			b->next = b->packets;				// it would fail the same way again
		if (converterError != err)
		{
			converterError = err;
			notify(kAudioQueueProperty_ConverterError);
		}
	}
	decoded.resize(size_t(want) * channels);
	const SInt64 drop = std::min<SInt64>(b->skip, want);
	b->skip -= drop;
	decoded.erase(decoded.begin(), decoded.begin() + drop * channels);
	const SInt64 keep = std::min<SInt64>(want - drop, b->frames);
	decoded.resize(keep * channels);
	b->frames -= keep;
	made += keep;
	draining = true;
	if (b->next >= b->packets)
	{
		queue.pop_front();
		finished = b;
	}
	return true;
}

// Up to `frames` of the finished sound, less only if the buffers run out.
UInt32 Queue::pull(float* out, UInt32 frames)
{
	const UInt32 channels = format.mChannelsPerFrame;
	const std::vector<Float32> gains = mixGains(channels, outChannels, layout);
	const auto source = [&](float* to, UInt32 n) {
		UInt32 done = 0;
		while (done < n)
		{
			const UInt32 have = decoded.size() / channels - decodedAt;
			if (!have)
			{
				if (!decodeSome())
					break;
				continue;
			}
			const UInt32 k = std::min(have, n - done);
			const float* in = decoded.data() + decodedAt * channels;
			std::fill_n(to, size_t(k) * outChannels, 0.f);
			for (UInt32 f = 0; f < k; f++, in += channels, to += outChannels)
				for (UInt32 i = 0; i < channels; i++)
					for (UInt32 o = 0; o < outChannels; o++)
						to[o] += in[i] * gains[size_t(i) * outChannels + o];
			decodedAt += k;
			done += k;
		}
		return done;
	};
	UInt32 n = 0;
	if (!resampler)
		n = source(out, frames);
	else
	{
		struct Feed { const std::function<UInt32(float*, UInt32)> source; std::vector<float>& mixed; UInt32 channels; bool end; } f = { source, mixed, outChannels, ending };
		AudioBufferList list = { 1, { { outChannels, frames * 4 * outChannels, out } } };
		n = frames;
		AudioConverterFillComplexBuffer(resampler.get(), [](AudioConverterRef, UInt32* packets, AudioBufferList* data, AudioStreamPacketDescription**, void* user) {
				auto* f = static_cast<Feed*>(user);
				f->mixed.resize(size_t(*packets) * f->channels);
				*packets = f->source(f->mixed.data(), *packets);
				data->mBuffers[0].mData = f->mixed.data();
				data->mBuffers[0].mDataByteSize = *packets * 4 * f->channels;
				return *packets || f->end ? OSStatus(noErr) : kPaused;
			}, &f, &n, &list, nullptr);
	}
	// The last buffer goes back as soon as nothing of it is left here.
	if (finished && decodedAt * channels >= decoded.size())
	{
		Buffer* b = finished;
		finished = nullptr;
		giveBack(b, false);
	}
	return n;
}

// True if there may be more to do right away.
bool Queue::fillRing()
{
	// What the device played as silence for want of sound still passed.
	bool any = false;
	for (;;)
	{
		const UInt32 room = ring.frames - ring.filled();
		if (!room)
			return any;
		if (proc && !ring.filled() && !exhausted())
			made = std::max<SInt64>(made, base + std::llround(cycles * format.mSampleRate / deviceRate));
		const uint64_t at = ring.written;
		const UInt32 n = ring.run(at, room), got = pull(ring.at(at), n);
		ring.written = at + got;
		any |= got;
		if (got < n)
			return any;
	}
}

// ---------------------------------------------------------------- input

void Queue::deliverInput(bool even)
{
	if (queue.empty() || (!encodedBytes && !even))
		return;
	Buffer* b = queue.front();
	queue.pop_front();
	b->queued = false;
	b->shared.mAudioDataByteSize = encodedBytes;
	const UInt32 packets = b->packets, described = this->described() ? packets : 0;
	b->shared.mPacketDescriptionCount = b->shared.mPacketDescriptionCapacity ? described : 0;
	AudioTimeStamp t = {};
	t.mSampleTime = bufferStart;
	t.mFlags = kAudioTimeStampSampleTimeValid;
	if (const UInt64 clock = clockHost)
	{
		const double ns = ((bufferStart - base) / format.mSampleRate - clockFrame / deviceRate) * 1e9;
		t.mHostTime = ns < 0 ? clock - AudioConvertNanosToHostTime(-ns) : clock + AudioConvertNanosToHostTime(ns);
		t.mFlags |= kAudioTimeStampHostTimeValid;
	}
	encodedBytes = 0;
	bufferStart = base + encodedFrames;
	AudioQueueBufferRef shared = &b->shared;
	const AudioStreamPacketDescription* d = described ? b->descriptions.data() : nullptr;
	deliver([this, shared, t, packets, d] { client(shared, &t, packets, d); });
}

// Converts what was recorded into the client's buffers.
void Queue::drainRing(bool end)
{
	UInt32 largest = format.mBytesPerPacket, size = sizeof largest;
	if (!largest)
		AudioConverterGetProperty(encoder.get(), kAudioConverterPropertyMaximumOutputPacketSize, &size, &largest);
	struct Feed { Queue* q; bool end; } feed = { this, end };
	while (!queue.empty())
	{
		Buffer* b = queue.front();
		if (!encodedBytes)
			b->packets = 0;
		UInt32 room = (b->shared.mAudioDataBytesCapacity - encodedBytes) / largest;
		if (described())
			room = std::min<UInt32>(room, b->descriptions.size() - b->packets);
		if (!room)
		{
			deliverInput(true);
			continue;
		}
		UInt32 n = room;
		AudioBufferList list = { 1, { { format.mChannelsPerFrame, b->shared.mAudioDataBytesCapacity - encodedBytes, static_cast<char*>(b->shared.mAudioData) + encodedBytes } } };
		const OSStatus err = AudioConverterFillComplexBuffer(encoder.get(), [](AudioConverterRef, UInt32* packets, AudioBufferList* data, AudioStreamPacketDescription**, void* user) {
				auto* f = static_cast<Feed*>(user);
				Queue* q = f->q;
				const UInt32 to = q->format.mChannelsPerFrame, from = q->ring.channels, n = std::min(*packets, q->ring.filled());
				*packets = n;
				if (!n)
					return f->end ? OSStatus(noErr) : kPaused;
				q->captured.assign(size_t(n) * to, 0);
				const uint64_t at = q->ring.taken;
				for (UInt32 i = 0; i < n; i++)
				{
					const float* in = q->ring.at(at + i);
					for (UInt32 c = 0; c < to; c++)
						q->captured[size_t(i) * to + c] = from == 1 ? in[0] : c < from ? in[c] : 0;
				}
				q->ring.taken = at + n;
				data->mBuffers[0].mData = q->captured.data();
				data->mBuffers[0].mDataByteSize = n * 4 * to;
				return OSStatus(noErr);
			}, &feed, &n, &list, described() ? b->descriptions.data() + b->packets : nullptr);
		if (described())
			for (UInt32 i = 0; i < n; i++)
			{
				AudioStreamPacketDescription& d = b->descriptions[b->packets + i];
				d.mStartOffset += encodedBytes;
				encodedFrames += format.mFramesPerPacket ? format.mFramesPerPacket : d.mVariableFramesInPacket;
			}
		else
			encodedFrames += SInt64(n) * format.mFramesPerPacket;
		b->packets += n;
		encodedBytes += n ? list.mBuffers[0].mDataByteSize : 0;
		if (n == room)
		{
			deliverInput(true);
			continue;
		}
		if (err && err != kPaused && converterError != err)
		{
			converterError = err;
			notify(kAudioQueueProperty_ConverterError);
		}
		return;
	}
}

// ---------------------------------------------------------------- the feeder

// Drops sound that was made but not heard.
void Queue::discard()
{
	decoded.clear();
	decodedAt = 0;
	draining = false;
	if (decoder)
		AudioConverterReset(decoder.get());
	if (resampler)
		AudioConverterReset(resampler.get());
	if (offline)
		AudioConverterReset(offline.get());
	if (!proc)
		ring.taken = ring.written.load();
}

// Gives every buffer back.
void Queue::clear(bool reset)
{
	if (finished)
		giveBack(finished, reset);
	finished = nullptr;
	while (!queue.empty())
	{
		Buffer* b = queue.front();
		queue.pop_front();
		if (input)
			b->shared.mAudioDataByteSize = 0;
		giveBack(b, reset);
	}
}

void Queue::finishStop()
{
	stopDevice();
	if (input)
	{
		if (encoder)
		{
			drainRing(true);
			deliverInput(false);
			AudioConverterReset(encoder.get());
		}
		encodedBytes = 0;
	}
	clear(true);
	discard();
	started = paused = ending = false;
	hungry = false;
	base = made = 0;
	encodedFrames = bufferStart = 0;
	for (UInt32 c = 0; c < kMostChannels; c++)
		average[c] = peak[c] = 0;
	setRunning(false);
	changed.notify_all();
}

void Queue::feed()
{
	Lock l(lock);
	while (!quit)
	{
		if (deviceChanged)
		{
			deviceChanged = false;
			if (proc)
			{
				stopDevice();
				if (input)
					drainRing(false), encoder.reset();
				else
					made = base;
				ring.reset(ring.channels, ring.frames);
				if (startDevice())
					finishStop();
			}
		}
		if (proc && input)
			drainRing(false);
		else if (proc)
		{
			fillRing();
			hungry = !exhausted();
			// The device still has to play what it was given last.
			if (ending && exhausted() && !ring.filled() && now(nullptr) >= made + SInt64(std::ceil(latency * format.mSampleRate / deviceRate)))
			{
				finishStop();
				if (disposing)
					break;
			}
		}
		if (!proc)
		{
			changed.wait(l);
			continue;
		}
		l.unlock();
		dispatch_semaphore_wait(cycle, dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC));
		l.lock();
	}
	if (disposing && !quit)
	{
		// Nobody else will: the client's reference ended with AudioQueueDispose.
		l.unlock();
		feeder.detach();
		const AudioObjectPropertyAddress a = defaultAddress(input);
		AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &a, defaultChanged, this);
		forget(this);
	}
}

OSStatus Queue::enqueue(AudioQueueBufferRef shared, UInt32 count, const AudioStreamPacketDescription* d, UInt32 trimStart, UInt32 trimEnd, UInt32 parameterCount,
	const AudioQueueParameterEvent* events, const AudioTimeStamp* start, AudioTimeStamp* actual)
{
	if (returning == pthread_self())
		return kAudioQueueErr_EnqueueDuringReset;
	Lock l(lock);
	if (disposing)
		return kAudioQueueErr_DisposalPending;
	Buffer* b = find(shared);
	if (!b)
		return kAudioQueueErr_InvalidBuffer;
	if (b->queued)
		return kAudioQueueErr_BufferEnqueuedTwice;
	b->parameters.clear();
	b->scheduled = false;
	b->packets = b->next = 0;
	if (input)
	{
		b->queued = true;
		queue.push_back(b);
		dispatch_semaphore_signal(cycle);
		return noErr;
	}
	if (ending)
		return kAudioQueueErr_InvalidRunState;
	const UInt32 bytes = shared->mAudioDataByteSize;
	if (!bytes)
		return kAudioQueueErr_BufferEmpty;
	if (bytes > shared->mAudioDataBytesCapacity || (parameterCount && !events))
		return kAudio_ParamError;
	SInt64 frames = 0;
	if (described())
	{
		// They come as an argument or in the buffer itself.
		if (!d)
			d = shared->mPacketDescriptions, count = count ? count : shared->mPacketDescriptionCount;
		if (!d || !count)
			return kAudio_ParamError;
		for (UInt32 i = 0; i < count; i++)
		{
			if (d[i].mStartOffset < 0 || d[i].mStartOffset > bytes || d[i].mDataByteSize > bytes - d[i].mStartOffset)
				return kAudio_ParamError;
			frames += format.mFramesPerPacket ? format.mFramesPerPacket : d[i].mVariableFramesInPacket;
		}
		if (d != b->descriptions.data())
		{
			if (count > b->descriptions.size() && shared->mPacketDescriptionCapacity)
				return kAudio_ParamError;		// the client holds a pointer to them
			if (count > b->descriptions.size())
				b->descriptions.resize(count);
			std::copy_n(d, count, b->descriptions.begin());
		}
		b->packets = count;
	}
	else
	{
		b->packets = bytes / format.mBytesPerPacket;
		frames = SInt64(b->packets) * format.mFramesPerPacket;
		if (!b->packets)
			return kAudioQueueErr_BufferEmpty;
	}
	for (UInt32 i = 0; i < parameterCount; i++)
	{
		if (events[i].mID >= 14)
			return kAudioQueueErr_InvalidParameter;
		b->parameters.push_back(events[i]);
	}
	b->skip = trimStart;
	b->frames = std::max<SInt64>(0, frames - trimStart - trimEnd);

	// When it will play: after the others, or at the time asked for.
	SInt64 at = queue.empty() ? std::max(made, now(nullptr)) : made;
	for (const Buffer* q : queue)
		at = std::max(at, q->scheduled ? q->start : at) + q->frames;
	if (start && start->mFlags & kAudioTimeStampSampleTimeValid)
	{
		b->scheduled = true;
		b->start = start->mSampleTime;
		at = std::max(at, b->start);
	}
	else if (start && start->mFlags & kAudioTimeStampHostTimeValid && proc)
	{
		UInt64 host;
		const SInt64 t = now(&host);
		b->scheduled = true;
		b->start = t + std::llround((start->mHostTime > host ? AudioConvertHostTimeToNanos(start->mHostTime - host) : 0) * 1e-9 * format.mSampleRate);
		at = std::max(at, b->start);
	}
	if (actual)
	{
		*actual = {};
		actual->mSampleTime = at;
		actual->mFlags = kAudioTimeStampSampleTimeValid;
	}
	b->queued = true;
	queue.push_back(b);
	dispatch_semaphore_signal(cycle);
	return noErr;
}

// ---------------------------------------------------------------- interface

static OSStatus create(bool input, const AudioStreamBasicDescription* format, UInt32 flags, AudioQueueRef* out, std::shared_ptr<Queue>* made)
{
	if (!out)
		return kAudio_ParamError;
	*out = nullptr;
	if (!format || flags || !(format->mSampleRate > 0) || !format->mChannelsPerFrame || format->mChannelsPerFrame > kMostChannels)
		return kAudio_ParamError;
	if (format->mFormatID == kAudioFormatLinearPCM && format->mFormatFlags & kAudioFormatFlagIsNonInterleaved && format->mChannelsPerFrame > 1)
		return kAudioFormatUnsupportedDataFormatError;		// a buffer is one block
	auto q = std::make_shared<Queue>();
	q->input = input;
	q->format = *format;
	// Refuse what cannot be converted now rather than at the start.
	Converter c;
	const AudioStreamBasicDescription f = floats(format->mSampleRate, format->mChannelsPerFrame);
	if (const OSStatus err = input ? makeConverter(f, q->format, &c) : makeConverter(q->format, f, &c))
		return err;
	if (input)
	{
		UInt32 size = sizeof q->format;
		AudioConverterGetProperty(c.get(), kAudioConverterCurrentOutputStreamDescription, &size, &q->format);
	}
	else if (!q->format.mBytesPerPacket || !q->format.mFramesPerPacket)
	{
		UInt32 size = sizeof q->format;
		AudioFormatGetProperty(kAudioFormatProperty_FormatInfo, 0, nullptr, &size, &q->format);
	}
	*made = q;
	return noErr;
}

static void begin(const std::shared_ptr<Queue>& q, AudioQueueRef* out)
{
	{
		std::lock_guard<std::mutex> l(s_liveLock);
		s_live.push_back(q);
	}
	const AudioObjectPropertyAddress a = defaultAddress(q->input);
	AudioObjectAddPropertyListener(kAudioObjectSystemObject, &a, defaultChanged, q.get());
	q->feeder = std::thread([q] { pthread_setname_np("AudioQueue feeder"); q->feed(); });
	*out = q.get();
}

static void setContext(Queue* q, CFRunLoopRef loop, CFStringRef mode)
{
	if (!loop)
	{
		q->callbacks = dispatch_queue_create("AudioQueue callbacks", nullptr);
		return;
	}
	q->runLoop = static_cast<CFRunLoopRef>(const_cast<void*>(CFRetain(loop)));
	q->mode = static_cast<CFStringRef>(CFRetain(mode ? mode : kCFRunLoopCommonModes));
}

OSStatus AudioQueueNewOutput(const AudioStreamBasicDescription* format, AudioQueueOutputCallback proc, void* user, CFRunLoopRef loop, CFStringRef mode, UInt32 flags, AudioQueueRef* out)
{
	std::shared_ptr<Queue> q;
	const OSStatus err = proc ? create(false, format, flags, out, &q) : OSStatus(kAudio_ParamError);
	if (err)
		return err;
	Queue* raw = q.get();
	q->client = [=](AudioQueueBufferRef b, const AudioTimeStamp*, UInt32, const AudioStreamPacketDescription*) { proc(user, raw, b); };
	setContext(raw, loop, mode);
	begin(q, out);
	return noErr;
}

OSStatus AudioQueueNewOutputWithDispatchQueue(AudioQueueRef* out, const AudioStreamBasicDescription* format, UInt32 flags, dispatch_queue_t queue, AudioQueueOutputCallbackBlock block)
{
	std::shared_ptr<Queue> q;
	const OSStatus err = queue && block ? create(false, format, flags, out, &q) : OSStatus(kAudio_ParamError);
	if (err)
		return err;
	Queue* raw = q.get();
	q->client = [=](AudioQueueBufferRef b, const AudioTimeStamp*, UInt32, const AudioStreamPacketDescription*) { block(raw, b); };
	dispatch_retain(queue);
	q->callbacks = queue;
	begin(q, out);
	return noErr;
}

OSStatus AudioQueueNewInput(const AudioStreamBasicDescription* format, AudioQueueInputCallback proc, void* user, CFRunLoopRef loop, CFStringRef mode, UInt32 flags, AudioQueueRef* out)
{
	std::shared_ptr<Queue> q;
	const OSStatus err = proc ? create(true, format, flags, out, &q) : OSStatus(kAudio_ParamError);
	if (err)
		return err;
	Queue* raw = q.get();
	q->client = [=](AudioQueueBufferRef b, const AudioTimeStamp* t, UInt32 n, const AudioStreamPacketDescription* d) { proc(user, raw, b, t, n, d); };
	setContext(raw, loop, mode);
	begin(q, out);
	return noErr;
}

OSStatus AudioQueueNewInputWithDispatchQueue(AudioQueueRef* out, const AudioStreamBasicDescription* format, UInt32 flags, dispatch_queue_t queue, AudioQueueInputCallbackBlock block)
{
	std::shared_ptr<Queue> q;
	const OSStatus err = queue && block ? create(true, format, flags, out, &q) : OSStatus(kAudio_ParamError);
	if (err)
		return err;
	Queue* raw = q.get();
	q->client = [=](AudioQueueBufferRef b, const AudioTimeStamp* t, UInt32 n, const AudioStreamPacketDescription* d) { block(raw, b, t, n, d); };
	dispatch_retain(queue);
	q->callbacks = queue;
	begin(q, out);
	return noErr;
}

// Every call starts by making sure that the queue exists and stays.
#define QUEUE(ref) \
	const std::shared_ptr<Queue> q = live(ref); \
	if (!q) \
		return kAudioQueueErr_QueueInvalidated
#define LOCKED(ref) \
	QUEUE(ref); \
	Queue::Lock l(q->lock); \
	if (q->disposing) \
		return kAudioQueueErr_DisposalPending

OSStatus AudioQueueDispose(AudioQueueRef ref, Boolean immediate)
{
	QUEUE(ref);
	{
		Queue::Lock l(q->lock);
		if (q->disposing && !immediate)
			return kAudioQueueErr_DisposalPending;
		q->disposing = true;
		if (!immediate && !q->input && q->proc)
		{
			q->ending = true;		// the feeder does the rest
			return noErr;
		}
		q->dead = true;
		q->finishStop();
		q->quit = true;
		q->changed.notify_all();
		dispatch_semaphore_signal(q->cycle);
	}
	if (q->feeder.joinable())
		q->feeder.join();
	{ std::lock_guard<std::recursive_mutex> l(q->calling); }		// a callback on another thread has ended
	const AudioObjectPropertyAddress a = defaultAddress(q->input);
	AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &a, defaultChanged, ref);
	forget(ref);
	return noErr;
}

OSStatus AudioQueueAllocateBufferWithPacketDescriptions(AudioQueueRef ref, UInt32 bytes, UInt32 packets, AudioQueueBufferRef* out)
{
	if (!out)
		return kAudio_ParamError;
	*out = nullptr;
	LOCKED(ref);
	if (!bytes)
		return kAudio_ParamError;
	q->buffers.push_back(std::make_unique<Buffer>(bytes, packets));
	Buffer* b = q->buffers.back().get();
	if (!packets && q->input && q->described())
		b->descriptions.resize(std::max(16u, bytes / 64));		// for the callback's argument
	*out = &b->shared;
	return noErr;
}

OSStatus AudioQueueAllocateBuffer(AudioQueueRef ref, UInt32 bytes, AudioQueueBufferRef* out)
{
	return AudioQueueAllocateBufferWithPacketDescriptions(ref, bytes, 0, out);
}

OSStatus AudioQueueFreeBuffer(AudioQueueRef ref, AudioQueueBufferRef buffer)
{
	LOCKED(ref);
	const Buffer* b = q->find(buffer);
	if (!b)
		return kAudioQueueErr_InvalidBuffer;
	if (b->queued)
		return kAudioQueueErr_BufferInQueue;
	q->buffers.erase(std::find_if(q->buffers.begin(), q->buffers.end(), [&](const auto& p) { return p.get() == b; }));
	return noErr;
}

OSStatus AudioQueueEnqueueBufferWithParameters(AudioQueueRef ref, AudioQueueBufferRef buffer, UInt32 count, const AudioStreamPacketDescription* d, UInt32 trimStart, UInt32 trimEnd,
	UInt32 parameterCount, const AudioQueueParameterEvent* parameters, const AudioTimeStamp* start, AudioTimeStamp* actual)
{
	QUEUE(ref);
	if (q->input)
		return kAudioQueueErr_InvalidQueueType;
	return buffer ? q->enqueue(buffer, count, d, trimStart, trimEnd, parameterCount, parameters, start, actual) : OSStatus(kAudioQueueErr_InvalidBuffer);
}

OSStatus AudioQueueEnqueueBuffer(AudioQueueRef ref, AudioQueueBufferRef buffer, UInt32 count, const AudioStreamPacketDescription* d)
{
	QUEUE(ref);
	return buffer ? q->enqueue(buffer, count, d, 0, 0, 0, nullptr, nullptr, nullptr) : OSStatus(kAudioQueueErr_InvalidBuffer);
}

OSStatus AudioQueueStart(AudioQueueRef ref, const AudioTimeStamp* start)
{
	LOCKED(ref);
	if (q->ending)
		return kAudioQueueErr_InvalidRunState;
	if (q->proc)
		return noErr;
	if (q->offlineFormat.mFormatID)
	{
		q->started = true;
		q->setRunning(true);
		return noErr;
	}
	UInt64 host = 0;
	if (start && start->mFlags & kAudioTimeStampHostTimeValid)
		host = start->mHostTime;
	else if (start && start->mFlags & kAudioTimeStampSampleTimeValid)
	{
		// A device time; only a running device can place it.
		AudioDeviceID d = q->chosen;
		AudioTimeStamp t = {};
		t.mFlags = kAudioTimeStampHostTimeValid;
		if ((d || !get(kAudioObjectSystemObject, defaultAddress(q->input).mSelector, kAudioObjectPropertyScopeGlobal, &d)) && !AudioDeviceTranslateTime(d, start, &t))
			host = t.mHostTime;
	}
	q->startHost = host;
	if (const OSStatus err = q->startDevice())
		return err;
	q->started = true;
	q->paused = false;
	q->setRunning(true);
	q->changed.notify_all();
	return noErr;
}

OSStatus AudioQueuePrime(AudioQueueRef ref, UInt32 frames, UInt32* prepared)
{
	LOCKED(ref);
	if (q->input)
		return kAudioQueueErr_InvalidQueueType;
	if (!q->proc)
	{
		// The ring is filled for the device that Start would use, which then finds it full.
		AudioDeviceID d = q->chosen;
		double rate = 0;
		UInt32 size = 512;
		if (!d)
			get(kAudioObjectSystemObject, defaultAddress(false).mSelector, kAudioObjectPropertyScopeGlobal, &d);
		if (!d || get(d, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, &rate) || !(rate > 0))
			return kAudioQueueErr_InvalidDevice;
		get(d, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, &size);
		const UInt32 channels = std::min(channelCount(d, false), kMostChannels), room = std::max<UInt32>(rate / 5, size * 4);
		if (!channels)
			return kAudioQueueErr_InvalidDevice;
		if (q->ring.data.empty() || q->ring.channels != channels || q->outRate != rate || q->ring.frames != room)
			q->ring.reset(channels, room);
		q->deviceRate = rate;
		if (const OSStatus err = q->prepareOutput(rate, channels))
			return err;
		q->fillRing();
	}
	if (prepared)
	{
		const UInt32 have = q->ring.filled() * q->format.mSampleRate / q->deviceRate;
		*prepared = frames ? std::min(have, frames) : have;
	}
	return noErr;
}

OSStatus AudioQueueFlush(AudioQueueRef ref)
{
	// Buffers are decoded to their last frame as they come, so nothing is held back.
	LOCKED(ref);
	dispatch_semaphore_signal(q->cycle);
	return noErr;
}

OSStatus AudioQueueStop(AudioQueueRef ref, Boolean immediate)
{
	LOCKED(ref);
	if (!q->started && !q->paused)
	{
		q->clear(true);
		q->discard();
		q->made = 0;
		return noErr;
	}
	if (immediate || q->input || !q->proc)
		q->finishStop();
	else
	{
		q->ending = true;
		dispatch_semaphore_signal(q->cycle);
	}
	return noErr;
}

OSStatus AudioQueuePause(AudioQueueRef ref)
{
	LOCKED(ref);
	if (q->proc)
	{
		q->stopDevice();
		if (q->input)
			q->drainRing(false);
		q->paused = true;
	}
	return noErr;
}

OSStatus AudioQueueReset(AudioQueueRef ref)
{
	LOCKED(ref);
	const bool wasRunning = q->proc;
	q->stopDevice();
	q->clear(true);
	q->discard();
	q->made = q->base;
	return wasRunning ? q->startDevice() : OSStatus(noErr);
}

OSStatus AudioQueueGetParameter(AudioQueueRef ref, AudioQueueParameterID id, AudioQueueParameterValue* value)
{
	if (!value)
		return kAudio_ParamError;
	LOCKED(ref);
	if (q->input)
		return kAudioQueueErr_InvalidQueueType;
	if (!id || id > kAudioQueueParam_Pan || (id > kAudioQueueParam_VolumeRampTime && id < kAudioQueueParam_Pan))
		return kAudioQueueErr_InvalidParameter;
	*value = q->parameters[id];
	return noErr;
}

OSStatus AudioQueueSetParameter(AudioQueueRef ref, AudioQueueParameterID id, AudioQueueParameterValue value)
{
	LOCKED(ref);
	if (q->input)
		return kAudioQueueErr_InvalidQueueType;
	switch (id)
	{
		case kAudioQueueParam_Volume: value = std::max(0.f, std::min(1.f, value)); break;
		case kAudioQueueParam_Pan: value = std::max(-1.f, std::min(1.f, value)); break;
		case kAudioQueueParam_VolumeRampTime: value = std::max(0.f, value); break;
		// These need the time/pitch unit, which cannot be enabled; see kAudioQueueProperty_EnableTimePitch.
		case kAudioQueueParam_PlayRate: case kAudioQueueParam_Pitch: break;
		default: return kAudioQueueErr_InvalidParameter;
	}
	if (value != value)
		return kAudioQueueErr_InvalidParameter;
	q->change(id, value, 0);
	return noErr;
}

static OSStatus propertySize(Queue* q, AudioQueuePropertyID id, UInt32* size)
{
	switch (id)
	{
		case kAudioQueueProperty_IsRunning: case kAudioQueueDeviceProperty_NumberChannels: case kAudioQueueProperty_EnableLevelMetering: case kAudioQueueProperty_ConverterError: *size = 4; return noErr;
		case kAudioQueueDeviceProperty_SampleRate: *size = sizeof(Float64); return noErr;
		case kAudioQueueProperty_CurrentDevice: *size = sizeof(CFStringRef); return noErr;
		case kAudioQueueProperty_StreamDescription: *size = sizeof(AudioStreamBasicDescription); return noErr;
		case kAudioQueueProperty_CurrentLevelMeter: case kAudioQueueProperty_CurrentLevelMeterDB: *size = q->format.mChannelsPerFrame * sizeof(AudioQueueLevelMeterState); return noErr;
		case kAudioQueueProperty_ChannelLayout: *size = q->layout.size(); return *size ? OSStatus(noErr) : OSStatus(kAudioQueueErr_InvalidProperty);
		case kAudioQueueProperty_EnableTimePitch: *size = 4; return q->input ? OSStatus(kAudioQueueErr_InvalidQueueType) : OSStatus(noErr);
		case kAudioQueueProperty_MaximumOutputPacketSize: *size = 4; return q->input ? OSStatus(noErr) : OSStatus(kAudioQueueErr_InvalidQueueType);
		case kAudioQueueProperty_MagicCookie:
		{
			*size = q->cookie.size();
			if (!q->input)
				return *size ? OSStatus(noErr) : OSStatus(kAudioQueueErr_InvalidProperty);
			Converter c;
			Converter& e = q->encoder ? q->encoder : c;
			if (!e && makeConverter(floats(q->format.mSampleRate, q->format.mChannelsPerFrame), q->format, &c))
				return kAudioQueueErr_InvalidProperty;
			if (AudioConverterGetPropertyInfo(e.get(), kAudioConverterCompressionMagicCookie, size, nullptr) || !*size)
				return kAudioQueueErr_InvalidProperty;
			q->cookie.resize(*size);
			if (AudioConverterGetProperty(e.get(), kAudioConverterCompressionMagicCookie, size, q->cookie.data()))
				return kAudioQueueErr_InvalidProperty;
			return noErr;
		}
	}
	return kAudioQueueErr_InvalidProperty;
}

OSStatus AudioQueueGetPropertySize(AudioQueueRef ref, AudioQueuePropertyID id, UInt32* size)
{
	if (!size)
		return kAudio_ParamError;
	LOCKED(ref);
	return propertySize(q.get(), id, size);
}

OSStatus AudioQueueGetProperty(AudioQueueRef ref, AudioQueuePropertyID id, void* out, UInt32* size)
{
	if (!out || !size)
		return kAudio_ParamError;
	LOCKED(ref);
	UInt32 needed = 0;
	if (const OSStatus err = propertySize(q.get(), id, &needed))
		return err;
	if (*size < needed)
		return kAudioQueueErr_InvalidPropertySize;
	*size = needed;
	const auto put = [&](auto v) { memcpy(out, &v, sizeof v); return OSStatus(noErr); };
	AudioDeviceID d = q->proc ? q->device : q->chosen;
	switch (id)
	{
		case kAudioQueueProperty_IsRunning: return put(UInt32(q->running));
		case kAudioQueueProperty_EnableLevelMetering: return put(UInt32(q->metering));
		case kAudioQueueProperty_EnableTimePitch: return put(UInt32(0));
		case kAudioQueueProperty_ConverterError: return put(UInt32(q->converterError));
		case kAudioQueueProperty_StreamDescription: return put(q->format);
		case kAudioQueueProperty_ChannelLayout: memcpy(out, q->layout.data(), needed); return noErr;
		case kAudioQueueProperty_MagicCookie: memcpy(out, q->cookie.data(), needed); return noErr;
		case kAudioQueueProperty_MaximumOutputPacketSize:
		{
			if (q->format.mBytesPerPacket)
				return put(q->format.mBytesPerPacket);
			Converter c;
			const OSStatus err = makeConverter(floats(q->format.mSampleRate, q->format.mChannelsPerFrame), q->format, &c);
			return err ? err : AudioConverterGetProperty(c.get(), kAudioConverterPropertyMaximumOutputPacketSize, size, out);
		}
		case kAudioQueueProperty_CurrentLevelMeter: case kAudioQueueProperty_CurrentLevelMeterDB:
		{
			if (!q->metering)
				return kAudioQueueErr_InvalidPropertyValue;
			auto* m = static_cast<AudioQueueLevelMeterState*>(out);
			for (UInt32 c = 0; c < q->format.mChannelsPerFrame; c++)
			{
				m[c] = { q->average[c], q->peak[c] };
				if (id == kAudioQueueProperty_CurrentLevelMeterDB)
					m[c] = { std::max(-120.f, 20 * std::log10(m[c].mAveragePower)), std::max(-120.f, 20 * std::log10(m[c].mPeakPower)) };
			}
			return noErr;
		}
	}
	if (!d && get(kAudioObjectSystemObject, defaultAddress(q->input).mSelector, kAudioObjectPropertyScopeGlobal, &d))
		return kAudioQueueErr_InvalidDevice;
	if (id == kAudioQueueProperty_CurrentDevice)
	{
		CFStringRef uid = nullptr;
		const OSStatus err = get(d, kAudioDevicePropertyDeviceUID, kAudioObjectPropertyScopeGlobal, &uid);
		return err ? err : put(uid);
	}
	if (id == kAudioQueueDeviceProperty_NumberChannels)
		return put(channelCount(d, q->input));
	Float64 rate = 0;
	const OSStatus err = get(d, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, &rate);
	return err ? err : put(rate);
}

OSStatus AudioQueueSetProperty(AudioQueueRef ref, AudioQueuePropertyID id, const void* data, UInt32 size)
{
	if (!data)
		return kAudio_ParamError;
	LOCKED(ref);
	const auto* bytes = static_cast<const uint8_t*>(data);
	switch (id)
	{
		case kAudioQueueProperty_EnableLevelMetering:
			if (size != 4)
				return kAudioQueueErr_InvalidPropertySize;
			q->metering = *static_cast<const UInt32*>(data);
			return noErr;
		case kAudioQueueProperty_CurrentDevice:
		{
			if (size != sizeof(CFStringRef))
				return kAudioQueueErr_InvalidPropertySize;
			CFStringRef uid = *static_cast<const CFStringRef*>(data);
			AudioDeviceID d = 0;
			if (uid)
			{
				const AudioObjectPropertyAddress a = { kAudioHardwarePropertyTranslateUIDToDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMaster };
				UInt32 n = sizeof d;
				if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, sizeof uid, &uid, &n, &d) || !d || !channelCount(d, q->input))
					return kAudioQueueErr_InvalidDevice;
			}
			q->chosen = d;
			q->deviceChanged = q->proc;
			dispatch_semaphore_signal(q->cycle);
			return noErr;
		}
		case kAudioQueueProperty_MagicCookie:
			if (q->input)
				return kAudioQueueErr_InvalidQueueType;
			q->cookie.assign(bytes, bytes + size);
			if (q->decoder)
				return AudioConverterSetProperty(q->decoder.get(), kAudioConverterDecompressionMagicCookie, size, data);
			return noErr;
		case kAudioQueueProperty_ChannelLayout:
		{
			UInt32 channels = 0, n = sizeof channels;
			if (AudioFormatGetProperty(kAudioFormatProperty_NumberOfChannelsForLayout, size, data, &n, &channels) || channels != q->format.mChannelsPerFrame)
				return kAudioQueueErr_InvalidPropertyValue;
			q->layout.assign(bytes, bytes + size);
			return noErr;
		}
		case kAudioQueueProperty_EnableTimePitch:
			// ponytail: no time/pitch processing; build it on the varispeed and time-pitch units when a client needs it.
			if (size != 4)
				return kAudioQueueErr_InvalidPropertySize;
			return *static_cast<const UInt32*>(data) ? OSStatus(kAudioQueueErr_InvalidPropertyValue) : OSStatus(noErr);
	}
	return kAudioQueueErr_InvalidProperty;
}

OSStatus AudioQueueAddPropertyListener(AudioQueueRef ref, AudioQueuePropertyID id, AudioQueuePropertyListenerProc proc, void* user)
{
	if (!proc)
		return kAudio_ParamError;
	LOCKED(ref);
	q->listeners.push_back({ id, proc, user });
	return noErr;
}

OSStatus AudioQueueRemovePropertyListener(AudioQueueRef ref, AudioQueuePropertyID id, AudioQueuePropertyListenerProc proc, void* user)
{
	LOCKED(ref);
	q->listeners.erase(std::remove_if(q->listeners.begin(), q->listeners.end(), [&](const auto& i) { return i.id == id && i.proc == proc && i.user == user; }), q->listeners.end());
	return noErr;
}

// ---------------------------------------------------------------- offline

OSStatus AudioQueueSetOfflineRenderFormat(AudioQueueRef ref, const AudioStreamBasicDescription* format, const AudioChannelLayout* layout)
{
	LOCKED(ref);
	if (q->input)
		return kAudioQueueErr_InvalidQueueType;
	if (q->started)
		return kAudioQueueErr_InvalidRunState;
	q->offline.reset();
	q->offlineFormat = {};
	if (!format)
		return noErr;
	if (format->mFormatID != kAudioFormatLinearPCM || !(format->mSampleRate > 0) || !format->mChannelsPerFrame || format->mChannelsPerFrame > kMostChannels || (format->mFormatFlags & kAudioFormatFlagIsNonInterleaved && format->mChannelsPerFrame > 1))
		return kAudioFormatUnsupportedDataFormatError;
	OSStatus err = makeConverter(floats(format->mSampleRate, format->mChannelsPerFrame), *format, &q->offline);
	if (!err)
		err = q->prepareOutput(format->mSampleRate, format->mChannelsPerFrame);
	if (!err)
		q->offlineFormat = *format;
	return err;
}

OSStatus AudioQueueOfflineRender(AudioQueueRef ref, const AudioTimeStamp* time, AudioQueueBufferRef buffer, UInt32 frames)
{
	LOCKED(ref);
	if (!q->offlineFormat.mFormatID)
		return kAudioQueueErr_InvalidOfflineMode;
	if (!q->started)
		return kAudioQueueErr_InvalidRunState;
	if (!time || !buffer || !q->find(buffer))
		return buffer ? OSStatus(kAudio_ParamError) : OSStatus(kAudioQueueErr_InvalidBuffer);
	if (uint64_t(frames) * q->offlineFormat.mBytesPerFrame > buffer->mAudioDataBytesCapacity)
		return kAudio_ParamError;
	std::vector<float> sound(size_t(frames) * q->outChannels);
	const UInt32 got = frames ? q->pull(sound.data(), frames) : 0;
	const Float32 volume = q->parameters[kAudioQueueParam_Volume], pan = q->parameters[kAudioQueueParam_Pan];
	for (size_t i = 0; i < size_t(got) * q->outChannels; i++)
		sound[i] *= q->outChannels == 2 ? volume * std::min(1.f, i & 1 ? 1 + pan : 1 - pan) : volume;
	UInt32 bytes = got * q->offlineFormat.mBytesPerFrame;
	const OSStatus err = got ? AudioConverterConvertBuffer(q->offline.get(), got * 4 * q->outChannels, sound.data(), &bytes, buffer->mAudioData) : OSStatus(noErr);
	buffer->mAudioDataByteSize = err ? 0 : bytes;
	if (q->ending && q->exhausted() && got < frames)
		q->finishStop();
	return err;
}

// ---------------------------------------------------------------- time

OSStatus AudioQueueCreateTimeline(AudioQueueRef ref, AudioQueueTimelineRef* out)
{
	if (!out)
		return kAudio_ParamError;
	LOCKED(ref);
	q->timelines.push_back(std::make_unique<OpaqueAudioQueueTimeline>());
	*out = q->timelines.back().get();
	(*out)->seen = q->discontinuities;
	return noErr;
}

OSStatus AudioQueueDisposeTimeline(AudioQueueRef ref, AudioQueueTimelineRef timeline)
{
	LOCKED(ref);
	const auto it = std::find_if(q->timelines.begin(), q->timelines.end(), [&](const auto& p) { return p.get() == timeline; });
	if (it == q->timelines.end())
		return kAudio_ParamError;
	q->timelines.erase(it);
	return noErr;
}

OSStatus AudioQueueGetCurrentTime(AudioQueueRef ref, AudioQueueTimelineRef timeline, AudioTimeStamp* out, Boolean* discontinuity)
{
	LOCKED(ref);
	if (!q->started)
		return kAudioQueueErr_InvalidRunState;
	UInt64 host;
	const SInt64 at = q->now(&host);
	if (out)
	{
		*out = {};
		out->mSampleTime = at;
		out->mHostTime = host;
		out->mFlags = kAudioTimeStampSampleHostTimeValid;
	}
	if (timeline)
	{
		if (std::none_of(q->timelines.begin(), q->timelines.end(), [&](const auto& p) { return p.get() == timeline; }))
			return kAudio_ParamError;
		const UInt32 n = q->discontinuities;
		if (discontinuity)
			*discontinuity = n != timeline->seen;
		timeline->seen = n;
	}
	else if (discontinuity)
		*discontinuity = false;
	return noErr;
}

OSStatus AudioQueueDeviceGetCurrentTime(AudioQueueRef ref, AudioTimeStamp* out)
{
	LOCKED(ref);
	return q->proc ? AudioDeviceGetCurrentTime(q->device, out) : OSStatus(kAudioQueueErr_InvalidRunState);
}

OSStatus AudioQueueDeviceTranslateTime(AudioQueueRef ref, const AudioTimeStamp* in, AudioTimeStamp* out)
{
	LOCKED(ref);
	return q->proc ? AudioDeviceTranslateTime(q->device, in, out) : OSStatus(kAudioQueueErr_InvalidRunState);
}

OSStatus AudioQueueDeviceGetNearestStartTime(AudioQueueRef ref, AudioTimeStamp* time, UInt32 flags)
{
	LOCKED(ref);
	return q->proc ? AudioDeviceGetNearestStartTime(q->device, time, flags) : OSStatus(kAudioQueueErr_InvalidRunState);
}
