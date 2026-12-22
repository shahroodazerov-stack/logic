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
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <dispatch/dispatch.h>
#include <memory>
#include <mutex>
#include <numeric>
#include <pthread.h>
#include <vector>

// Reading: an encoded file is decoded, packet by packet, to 64-bit PCM at the
// file's rate, so that every frame has a known position; a second converter
// then makes the client's format from it. Linear files go straight to that
// second step. Writing uses one converter from the client's format to the file's.

namespace {

typedef std::vector<uint8_t> Data;

struct BufferList
{
	explicit BufferList(UInt32 n) : storage(sizeof(AudioBufferList) + n * sizeof(AudioBuffer)) { get()->mNumberBuffers = n; }
	AudioBufferList* get() { return reinterpret_cast<AudioBufferList*>(storage.data()); }
	Data storage;
};

UInt32 bufferCount(const AudioStreamBasicDescription& f) { return f.mFormatFlags & kAudioFormatFlagIsNonInterleaved ? f.mChannelsPerFrame : 1; }

const OSStatus kPaused = 'wait';	// our converter callbacks have no more to give for now

// Many decoders need to have seen what comes before a packet.
SInt64 packetsBefore(UInt32 format)
{
	switch (format)
	{
		case kAudioFormatAppleLossless: case kAudioFormatFLAC: return 0;
		case kAudioFormatAppleIMA4: return 1;
		case kAudioFormatMPEGLayer3: return 10;			// the bit reservoir reaches back 511 bytes
		case kAudioFormatOpus: return 32;				// 80 ms in the shortest packets
		default: return 3;
	}
}

// One producer that must never wait, one consumer thread.
struct AsyncWriter
{
	pthread_t thread;
	std::vector<Data> ring;							// one per client buffer
	UInt32 capacity = 0, frameBytes = 0;			// frames, and bytes per frame in one buffer
	std::atomic<uint64_t> written{ 0 }, taken{ 0 };
	std::atomic<bool> stop{ false };
	std::atomic<OSStatus> error{ noErr };
	dispatch_semaphore_t more = dispatch_semaphore_create(0), idle = dispatch_semaphore_create(0);
	~AsyncWriter() { dispatch_release(more); dispatch_release(idle); }
};

}

struct OpaqueExtAudioFile
{
	AudioFileID file = nullptr;
	bool ownsFile = false, writing = false;
	std::recursive_mutex lock;

	AudioStreamBasicDescription fileFormat = {}, client = {};
	bool clientSet = false;
	Data fileLayout, clientLayout;
	UInt32 manufacturer = 0;
	AudioConverterRef converter = nullptr;		// between the client's format and linear sound or the file's format

	Data ownBuffer;
	void* buffer = nullptr;
	UInt32 bufferSize = 32768;

	// Reading. Positions count from the first valid frame, in the file's rate.
	AudioConverterRef decoder = nullptr;
	AudioStreamBasicDescription source = {};	// what the converter is given
	SInt64 length = 0, priming = 0;
	SInt64 seekedTo = 0, delivered = 0;			// file frames, and client frames since then
	SInt64 sourceAt = 0;
	UInt32 skip = 0;							// client frames that only warmed up the resampler
	std::vector<double> decoded;
	SInt64 decodedAt = -1;						// stored frame, that is, counting the priming
	SInt64 nextPacket = 0;
	std::vector<AudioStreamPacketDescription> descriptions;
	SInt64 batchAt = 0;
	UInt32 batchCount = 0;
	Data provided;

	// Writing.
	SInt64 packetsWritten = 0, clientFrames = 0;
	bool tableSet = false;
	const AudioBufferList* pending = nullptr;
	UInt32 pendingFrames = 0, pendingAt = 0;
	bool ending = false;
	OSStatus writeError = noErr;
	std::unique_ptr<AsyncWriter> async;

	~OpaqueExtAudioFile()
	{
		if (converter)
			AudioConverterDispose(converter);
		if (decoder)
			AudioConverterDispose(decoder);
	}

	bool linear() const { return fileFormat.mFramesPerPacket == 1 && fileFormat.mBytesPerPacket; }
	bool same() const { return !converter && (!clientSet || !memcmp(&client, &fileFormat, sizeof client)); }

	OSStatus attach();
	OSStatus setClient(const AudioStreamBasicDescription& f);
	void setMap();
	OSStatus seek(SInt64 frame);
	OSStatus decodePacket(bool wanted);
	OSStatus readSource(SInt64 at, UInt32* frames, void* to);
	OSStatus read(UInt32* frames, AudioBufferList* list);
	OSStatus readOnce(UInt32* frames, AudioBufferList* list);
	OSStatus write(UInt32 frames, const AudioBufferList* list);
	OSStatus encodePending();
	OSStatus writeAsync(UInt32 frames, const AudioBufferList* list);
	OSStatus startAsync();
	void runAsync();
	void drainAsync();
	OSStatus finish();
	void* io() { if (!buffer) { ownBuffer.resize(bufferSize); buffer = ownBuffer.data(); } return buffer; }
};
typedef OpaqueExtAudioFile Ext;
typedef std::lock_guard<std::recursive_mutex> Lock;

// ---------------------------------------------------------------- reading

static bool fileProperty(AudioFileID f, UInt32 id, Data* out)
{
	UInt32 size = 0, writable;
	if (AudioFileGetPropertyInfo(f, id, &size, &writable) || !size)
		return false;
	out->resize(size);
	const OSStatus err = AudioFileGetProperty(f, id, &size, out->data());
	out->resize(err ? 0 : size);
	return !err;
}

OSStatus Ext::attach()
{
	UInt32 size = sizeof fileFormat;
	if (const OSStatus err = AudioFileGetProperty(file, kAudioFilePropertyDataFormat, &size, &fileFormat))
		return err;
	client = fileFormat;
	fileProperty(file, kAudioFilePropertyChannelLayout, &fileLayout);
	if (writing)
		return noErr;

	AudioFilePacketTableInfo table;
	size = sizeof table;
	if (!AudioFileGetProperty(file, kAudioFilePropertyPacketTableInfo, &size, &table))
	{
		length = std::max<SInt64>(0, table.mNumberValidFrames);
		priming = std::max<SInt32>(0, table.mPrimingFrames);
	}
	else
	{
		SInt64 packets = 0;
		size = sizeof packets;
		if (const OSStatus err = AudioFileGetProperty(file, kAudioFilePropertyAudioDataPacketCount, &size, &packets))
			return err;
		if (fileFormat.mFramesPerPacket)
			length = packets * fileFormat.mFramesPerPacket;
		else if (packets)
		{
			// The start of the last packet, and its own length.
			AudioFramePacketTranslation t = { 0, packets - 1, 0 };
			size = sizeof t;
			if (const OSStatus err = AudioFileGetProperty(file, kAudioFilePropertyPacketToFrame, &size, &t))
				return err;
			AudioStreamPacketDescription d = {};
			UInt32 n = 1, bytes = 0;
			if (const OSStatus err = AudioFileReadPackets(file, false, &bytes, &d, packets - 1, &n, nullptr))
				return err;
			length = t.mFrame + d.mVariableFramesInPacket;
		}
	}
	return noErr;
}

// Decodes the next packet onto the end of `decoded`. A packet that fails counts
// as silence unless somebody wants to hear it.
OSStatus Ext::decodePacket(bool wanted)
{
	if (nextPacket < batchAt || nextPacket >= batchAt + batchCount)
	{
		if (descriptions.empty())
			descriptions.resize(64);
		UInt32 bytes = bufferSize, n = descriptions.size();
		if (const OSStatus err = AudioFileReadPacketData(file, false, &bytes, descriptions.data(), nextPacket, &n, io()))
			if (err != kAudioFileEndOfFileError)
				return err;
		batchAt = nextPacket;
		batchCount = n;
		if (!n)
		{
			// Either the file ends or one packet is larger than the buffer.
			SInt64 packets = 0;
			UInt32 size = sizeof packets;
			AudioFileGetProperty(file, kAudioFilePropertyAudioDataPacketCount, &size, &packets);
			return nextPacket < packets ? OSStatus(kExtAudioFileError_MaxPacketSizeUnknown) : OSStatus(kAudioFileEndOfFileError);
		}
	}
	struct Feed { AudioStreamPacketDescription d; const char* data; bool given; } feed = { descriptions[nextPacket - batchAt], static_cast<const char*>(io()), false };
	const UInt32 channels = source.mChannelsPerFrame, frames = fileFormat.mFramesPerPacket ? fileFormat.mFramesPerPacket : feed.d.mVariableFramesInPacket;
	feed.data += feed.d.mStartOffset;
	feed.d.mStartOffset = 0;
	const size_t at = decoded.size();
	decoded.resize(at + size_t(frames) * channels);
	UInt32 got = 0;
	OSStatus err = noErr;
	while (!err && got < frames)
	{
		UInt32 n = frames - got;
		AudioBufferList list = { 1, { { channels, UInt32(n * source.mBytesPerFrame), decoded.data() + at + size_t(got) * channels } } };
		err = AudioConverterFillComplexBuffer(decoder, [](AudioConverterRef, UInt32* packets, AudioBufferList* data, AudioStreamPacketDescription** d, void* user) {
				auto* f = static_cast<Feed*>(user);
				if (f->given)
					return *packets = 0, kPaused;
				f->given = true;
				*packets = 1;
				data->mBuffers[0].mData = const_cast<char*>(f->data);
				data->mBuffers[0].mDataByteSize = f->d.mDataByteSize;
				if (d)
					*d = &f->d;
				return OSStatus(noErr);
			}, &feed, &n, &list, nullptr);
		got += n;
	}
	nextPacket++;
	return err && err != kPaused && wanted ? err : OSStatus(noErr);
}

// Linear sound from the file, at the file's rate. Short only at the end.
OSStatus Ext::readSource(SInt64 at, UInt32* frames, void* to)
{
	const UInt32 want = std::max<SInt64>(0, std::min<SInt64>(*frames, length - at));
	*frames = 0;
	if (!want)
		return noErr;
	if (linear())
	{
		UInt32 bytes = want * fileFormat.mBytesPerPacket, n = want;
		const OSStatus err = AudioFileReadPacketData(file, false, &bytes, nullptr, at + priming, &n, to);
		*frames = n;
		return err == kAudioFileEndOfFileError ? OSStatus(noErr) : err;
	}
	const UInt32 channels = source.mChannelsPerFrame;
	const SInt64 stored = at + priming;
	if (decodedAt < 0 || stored < decodedAt || stored > decodedAt + SInt64(decoded.size() / channels))
	{
		AudioFramePacketTranslation t = { stored, 0, 0 };
		UInt32 size = sizeof t;
		if (const OSStatus err = AudioFileGetProperty(file, kAudioFilePropertyFrameToPacket, &size, &t))
			return err;
		nextPacket = std::max<SInt64>(0, t.mPacket - packetsBefore(fileFormat.mFormatID));
		AudioConverterReset(decoder);
		decodedAt = -1;
		while (nextPacket < t.mPacket)
		{
			decoded.clear();
			if (const OSStatus err = decodePacket(false))
				return err;
		}
		decoded.clear();
		decodedAt = stored - t.mFrameOffsetInPacket;
	}
	auto* out = static_cast<double*>(to);
	while (*frames < want)
	{
		const SInt64 offset = stored + *frames - decodedAt, have = SInt64(decoded.size() / channels) - offset;
		if (have > 0)
		{
			const UInt32 n = std::min<SInt64>(have, want - *frames);
			std::copy_n(decoded.data() + offset * channels, size_t(n) * channels, out + size_t(*frames) * channels);
			*frames += n;
			continue;
		}
		decodedAt += decoded.size() / channels;
		decoded.clear();
		if (const OSStatus err = decodePacket(true))
		{
			decodedAt = -1;
			return err == kAudioFileEndOfFileError ? OSStatus(noErr) : err;
		}
	}
	return noErr;
}

OSStatus Ext::seek(SInt64 frame)
{
	if (writing)
		return kExtAudioFileError_InvalidSeek;
	if (frame < 0)
		return kExtAudioFileError_InvalidSeek;
	seekedTo = sourceAt = std::min(frame, length);
	delivered = 0;
	skip = 0;
	if (!converter)
		return noErr;
	const SInt64 in = source.mSampleRate, out = client.mSampleRate;
	if (in != out && in == source.mSampleRate && out == client.mSampleRate)
	{
		// Start early, by a whole number of frames in both rates, to fill the filter.
		const SInt64 divisor = std::gcd(in, out), step = in / divisor, enough = std::max<SInt64>(2048, 512 * in / out);
		const SInt64 steps = std::min((enough + step - 1) / step, sourceAt / step);
		sourceAt -= steps * step;
		skip = steps * (out / divisor);
	}
	return AudioConverterReset(converter);
}

OSStatus Ext::readOnce(UInt32* frames, AudioBufferList* list)
{
	if (!converter)
	{
		const OSStatus err = readSource(sourceAt, frames, list->mBuffers[0].mData);
		sourceAt += *frames;
		list->mBuffers[0].mDataByteSize = *frames * fileFormat.mBytesPerFrame;
		return err;
	}
	return AudioConverterFillComplexBuffer(converter, [](AudioConverterRef, UInt32* packets, AudioBufferList* data, AudioStreamPacketDescription**, void* user) {
			Ext* e = static_cast<Ext*>(user);
			*packets = std::min<UInt32>(*packets, std::max<UInt32>(1, e->bufferSize / e->source.mBytesPerFrame));
			e->provided.resize(size_t(*packets) * e->source.mBytesPerFrame);
			const OSStatus err = e->readSource(e->sourceAt, packets, e->provided.data());
			e->sourceAt += *packets;
			data->mBuffers[0].mData = e->provided.data();
			data->mBuffers[0].mDataByteSize = *packets * e->source.mBytesPerFrame;
			// What came before a damaged packet is still good; the error is met again next time.
			return *packets ? OSStatus(noErr) : err;
		}, this, frames, list, nullptr);
}

OSStatus Ext::read(UInt32* frames, AudioBufferList* list)
{
	const UInt32 want = *frames, buffers = bufferCount(client);
	*frames = 0;
	if (writing)
		return kExtAudioFileError_InvalidOperationOrder;
	if (client.mFormatID != kAudioFormatLinearPCM && !same())
		return kExtAudioFileError_NonPCMClientFormat;
	if (!linear() && !converter)
		return kExtAudioFileError_NonPCMClientFormat;
	if (list->mNumberBuffers < buffers)
		return kAudio_ParamError;
	for (UInt32 i = 0; i < buffers; i++)
		if (!list->mBuffers[i].mData || list->mBuffers[i].mDataByteSize < uint64_t(want) * client.mBytesPerFrame)
			return kAudio_ParamError;
	while (skip)
	{
		UInt32 n = std::min<UInt32>(skip, 1024);
		Data scratch(size_t(n) * client.mBytesPerFrame * buffers);
		BufferList l(buffers);
		for (UInt32 i = 0; i < buffers; i++)
			l.get()->mBuffers[i] = { list->mBuffers[i].mNumberChannels, n * client.mBytesPerFrame, scratch.data() + size_t(i) * n * client.mBytesPerFrame };
		const OSStatus err = readOnce(&n, l.get());
		if (err)
			return err;
		if (!n)
			skip = 0;
		skip -= std::min(skip, n);
	}
	UInt32 n = want;
	const OSStatus err = readOnce(&n, list);
	*frames = n;
	delivered += n;
	return n ? OSStatus(noErr) : err;
}

// ---------------------------------------------------------------- formats

OSStatus Ext::setClient(const AudioStreamBasicDescription& f)
{
	if (f.mFormatID != kAudioFormatLinearPCM)
		return kExtAudioFileError_NonPCMClientFormat;
	if (writing && (clientFrames || async))
		return kExtAudioFileError_InvalidOperationOrder;
	AudioConverterRef c = nullptr, d = nullptr;
	AudioStreamBasicDescription s = fileFormat;
	const bool direct = linear() && !memcmp(&f, &fileFormat, sizeof f);
	if (writing && !direct)
	{
		if (const OSStatus err = AudioConverterNew(&f, &fileFormat, &c))
			return err;
	}
	else if (!writing)
	{
		if (!linear())
		{
			const UInt32 frame = 8 * fileFormat.mChannelsPerFrame;
			s = { fileFormat.mSampleRate, kAudioFormatLinearPCM, kAudioFormatFlagIsFloat | kAudioFormatFlagsNativeEndian | kAudioFormatFlagIsPacked, frame, 1, frame, fileFormat.mChannelsPerFrame, 64, 0 };
			if (const OSStatus err = AudioConverterNew(&fileFormat, &s, &d))
				return err;
			Data cookie;
			if (fileProperty(file, kAudioFilePropertyMagicCookieData, &cookie))
				AudioConverterSetProperty(d, kAudioConverterDecompressionMagicCookie, cookie.size(), cookie.data());
			UInt32 largest = 0, size = sizeof largest;
			AudioFileGetProperty(file, kAudioFilePropertyPacketSizeUpperBound, &size, &largest);
			if (largest > bufferSize && !(buffer && buffer != ownBuffer.data()))
			{
				bufferSize = largest;
				buffer = nullptr;
				batchCount = 0;
			}
		}
		if (!direct)
			if (const OSStatus err = AudioConverterNew(&s, &f, &c))
			{
				if (d)
					AudioConverterDispose(d);
				return err;
			}
	}
	// The old format's position carries over.
	const SInt64 at = writing ? 0 : std::min(length, seekedTo + SInt64(std::llround(delivered * fileFormat.mSampleRate / client.mSampleRate)));
	std::swap(converter, c);
	std::swap(decoder, d);
	if (c)
		AudioConverterDispose(c);
	if (d)
		AudioConverterDispose(d);
	source = s;
	client = f;
	clientSet = true;
	decodedAt = -1;
	setMap();
	if (writing)
	{
		UInt32 size = 0;
		if (converter && !AudioConverterGetPropertyInfo(converter, kAudioConverterCompressionMagicCookie, &size, nullptr))
		{
			Data cookie(size);
			if (!AudioConverterGetProperty(converter, kAudioConverterCompressionMagicCookie, &size, cookie.data()))
				AudioFileSetProperty(file, kAudioFilePropertyMagicCookieData, size, cookie.data());
		}
		return noErr;
	}
	return seek(at);
}

// Channels that both layouts name go where they belong.
void Ext::setMap()
{
	if (!converter || fileLayout.empty() || clientLayout.empty())
		return;
	const auto* f = reinterpret_cast<const AudioChannelLayout*>(fileLayout.data());
	const auto* c = reinterpret_cast<const AudioChannelLayout*>(clientLayout.data());
	const AudioChannelLayout* layouts[2] = { writing ? c : f, writing ? f : c };
	std::vector<SInt32> map(writing ? fileFormat.mChannelsPerFrame : client.mChannelsPerFrame);
	UInt32 size = map.size() * sizeof(SInt32);
	if (!AudioFormatGetProperty(kAudioFormatProperty_ChannelMap, sizeof layouts, layouts, &size, map.data()) && size == map.size() * sizeof(SInt32))
		AudioConverterSetProperty(converter, kAudioConverterChannelMap, size, map.data());
}

static bool fits(const AudioChannelLayout* l, UInt32 size, UInt32 channels)
{
	UInt32 n = 0, s = sizeof n;
	return size >= offsetof(AudioChannelLayout, mChannelDescriptions)
		&& size >= offsetof(AudioChannelLayout, mChannelDescriptions) + uint64_t(l->mNumberChannelDescriptions) * sizeof(AudioChannelDescription)
		&& !AudioFormatGetProperty(kAudioFormatProperty_NumberOfChannelsForLayout, size, l, &s, &n) && n == channels;
}

static UInt32 layoutSize(const AudioChannelLayout* l) { return offsetof(AudioChannelLayout, mChannelDescriptions) + l->mNumberChannelDescriptions * sizeof(AudioChannelDescription); }

// ---------------------------------------------------------------- writing

// Converts and writes until the pending input, and at the end the encoder, is empty.
OSStatus Ext::encodePending()
{
	UInt32 largest = fileFormat.mBytesPerPacket, size = sizeof largest;
	AudioConverterGetProperty(converter, kAudioConverterPropertyMaximumOutputPacketSize, &size, &largest);
	if (largest > bufferSize)
	{
		if (buffer && buffer != ownBuffer.data())
			return kExtAudioFileError_MaxPacketSizeUnknown;
		bufferSize = largest;
		buffer = nullptr;
	}
	if (descriptions.empty())
		descriptions.resize(64);
	const bool described = !fileFormat.mBytesPerPacket || !fileFormat.mFramesPerPacket;
	for (;;)
	{
		UInt32 packets = std::min<UInt32>(bufferSize / largest, described ? descriptions.size() : 0xffffffff);
		AudioBufferList list = { 1, { { fileFormat.mChannelsPerFrame, bufferSize, io() } } };
		const OSStatus err = AudioConverterFillComplexBuffer(converter, [](AudioConverterRef, UInt32* packets, AudioBufferList* data, AudioStreamPacketDescription**, void* user) {
				Ext* e = static_cast<Ext*>(user);
				const UInt32 n = std::min(*packets, e->pendingFrames - e->pendingAt);
				*packets = n;
				if (!n)
					return e->ending ? OSStatus(noErr) : kPaused;
				for (UInt32 i = 0; i < data->mNumberBuffers; i++)
				{
					data->mBuffers[i].mData = static_cast<char*>(e->pending->mBuffers[i].mData) + size_t(e->pendingAt) * e->client.mBytesPerFrame;
					data->mBuffers[i].mDataByteSize = n * e->client.mBytesPerFrame;
				}
				e->pendingAt += n;
				return OSStatus(noErr);
			}, this, &packets, &list, described ? descriptions.data() : nullptr);
		if (packets)
		{
			if (described && !fileFormat.mFramesPerPacket)
				for (UInt32 i = 0; i < packets; i++)
					if (!descriptions[i].mVariableFramesInPacket)
					{
						AudioStreamBasicDescription actual;
						size = sizeof actual;
						AudioConverterGetProperty(converter, kAudioConverterCurrentOutputStreamDescription, &size, &actual);
						descriptions[i].mVariableFramesInPacket = actual.mFramesPerPacket;
					}
			if (const OSStatus e = AudioFileWritePackets(file, false, list.mBuffers[0].mDataByteSize, described ? descriptions.data() : nullptr, packetsWritten, &packets, io()))
				return e;
			packetsWritten += packets;
		}
		if (err == kPaused)
			return noErr;
		if (err)
			return err;
		if (!packets)
			return noErr;
	}
}

OSStatus Ext::write(UInt32 frames, const AudioBufferList* list)
{
	if (!writing)
		return kExtAudioFileError_InvalidOperationOrder;
	if (!same() && client.mFormatID != kAudioFormatLinearPCM)
		return kExtAudioFileError_NonPCMClientFormat;
	if (!linear() && !converter)
		return kExtAudioFileError_NonPCMClientFormat;
	if (writeError)
		return writeError;
	const UInt32 buffers = bufferCount(client);
	if (list->mNumberBuffers < buffers)
		return kAudio_ParamError;
	for (UInt32 i = 0; i < buffers; i++)
		if (!list->mBuffers[i].mData || list->mBuffers[i].mDataByteSize < uint64_t(frames) * client.mBytesPerFrame)
			return kAudio_ParamError;
	if (!converter)
	{
		UInt32 n = frames;
		writeError = AudioFileWritePackets(file, false, frames * fileFormat.mBytesPerPacket, nullptr, packetsWritten, &n, list->mBuffers[0].mData);
		packetsWritten += n;
	}
	else
	{
		pending = list;
		pendingFrames = frames;
		pendingAt = 0;
		writeError = encodePending();
	}
	if (!writeError)
		clientFrames += frames;
	return writeError;
}

OSStatus Ext::finish()
{
	if (!writing)
		return noErr;
	if (async)
	{
		async->stop = true;
		dispatch_semaphore_signal(async->more);
		pthread_join(async->thread, nullptr);
		if (!writeError)
			writeError = async->error;
		async.reset();
	}
	if (!converter)
		return writeError;
	if (!writeError)
	{
		pendingFrames = pendingAt = 0;
		ending = true;
		writeError = encodePending();
	}
	if (linear())
		return writeError;

	// The encoder's final configuration, and how much of what it made is real.
	UInt32 size = 0;
	if (!AudioConverterGetPropertyInfo(converter, kAudioConverterCompressionMagicCookie, &size, nullptr))
	{
		Data cookie(size);
		if (!AudioConverterGetProperty(converter, kAudioConverterCompressionMagicCookie, &size, cookie.data()))
			AudioFileSetProperty(file, kAudioFilePropertyMagicCookieData, size, cookie.data());
	}
	if (!tableSet && fileFormat.mFramesPerPacket)
	{
		AudioConverterPrimeInfo prime = {};
		size = sizeof prime;
		AudioConverterGetProperty(converter, kAudioConverterPrimeInfo, &size, &prime);
		const SInt64 stored = packetsWritten * fileFormat.mFramesPerPacket;
		const SInt64 valid = std::max<SInt64>(0, std::min<SInt64>(std::llround(clientFrames * (fileFormat.mSampleRate / client.mSampleRate)), stored - SInt64(prime.leadingFrames)));
		const AudioFilePacketTableInfo table = { valid, SInt32(prime.leadingFrames), SInt32(stored - valid - prime.leadingFrames) };
		AudioFileSetProperty(file, kAudioFilePropertyPacketTableInfo, sizeof table, &table);		// not every type has a place for it
	}
	return writeError;
}

OSStatus Ext::startAsync()
{
	auto a = std::make_unique<AsyncWriter>();
	a->frameBytes = client.mBytesPerFrame;
	a->capacity = std::max<UInt32>(65536, client.mSampleRate * 2);
	a->ring.resize(bufferCount(client));
	for (Data& r : a->ring)
		r.assign(size_t(a->capacity) * a->frameBytes, 0);	// touched now, not on the audio thread
	async = std::move(a);
	const int err = pthread_create(&async->thread, nullptr, [](void* p) -> void* { static_cast<Ext*>(p)->runAsync(); return nullptr; }, this);
	if (err)
		async.reset();
	return err ? OSStatus(kPOSIXErrorBase + err) : OSStatus(noErr);
}

void Ext::runAsync()
{
	AsyncWriter& a = *async;
	BufferList list(a.ring.size());
	for (;;)
	{
		dispatch_semaphore_wait(a.more, DISPATCH_TIME_FOREVER);
		const bool stopping = a.stop;
		uint64_t at = a.taken;
		while (at != a.written)
		{
			const UInt32 offset = at % a.capacity, n = std::min<uint64_t>(std::min<uint64_t>(a.written - at, a.capacity - offset), 8192);
			for (size_t i = 0; i < a.ring.size(); i++)
				list.get()->mBuffers[i] = { UInt32(client.mChannelsPerFrame / a.ring.size()), n * a.frameBytes, a.ring[i].data() + size_t(offset) * a.frameBytes };
			{
				Lock l(lock);
				if (const OSStatus err = write(n, list.get()))
					a.error = err;
			}
			a.taken = at += n;
		}
		dispatch_semaphore_signal(a.idle);
		if (stopping)
			return;
	}
}

// Everything given to WriteAsync so far reaches the file first.
void Ext::drainAsync()
{
	if (async)
		while (async->taken != async->written)
		{
			dispatch_semaphore_signal(async->more);
			dispatch_semaphore_wait(async->idle, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_MSEC));
		}
}

OSStatus Ext::writeAsync(UInt32 frames, const AudioBufferList* list)
{
	if (!writing)
		return kExtAudioFileError_InvalidOperationOrder;
	if (!linear() && !converter)
		return kExtAudioFileError_NonPCMClientFormat;
	if (!async)
		if (const OSStatus err = startAsync())
			return err;
	if (!frames)
		return noErr;
	AsyncWriter& a = *async;
	if (const OSStatus err = a.error)
		return err;
	if (!list || list->mNumberBuffers < a.ring.size())
		return kAudio_ParamError;
	for (size_t i = 0; i < a.ring.size(); i++)
		if (!list->mBuffers[i].mData || list->mBuffers[i].mDataByteSize < uint64_t(frames) * a.frameBytes)
			return kAudio_ParamError;
	if (frames > a.capacity)
		return kExtAudioFileError_AsyncWriteTooLarge;
	const uint64_t at = a.written;
	if (frames > a.capacity - (at - a.taken))
		return kExtAudioFileError_AsyncWriteBufferOverflow;
	const UInt32 offset = at % a.capacity, first = std::min(frames, a.capacity - offset);
	for (size_t i = 0; i < a.ring.size(); i++)
	{
		const char* from = static_cast<const char*>(list->mBuffers[i].mData);
		memcpy(a.ring[i].data() + size_t(offset) * a.frameBytes, from, size_t(first) * a.frameBytes);
		memcpy(a.ring[i].data(), from + size_t(first) * a.frameBytes, size_t(frames - first) * a.frameBytes);
	}
	a.written = at + frames;
	dispatch_semaphore_signal(a.more);
	return noErr;
}

// ---------------------------------------------------------------- interface

static OSStatus wrap(AudioFileID file, bool owns, bool writing, ExtAudioFileRef* out)
{
	auto e = std::make_unique<Ext>();
	e->file = file;
	e->ownsFile = owns;
	e->writing = writing;
	const OSStatus err = e->attach();
	if (!err)
		*out = e.release();
	else if (owns)
		AudioFileClose(file);
	return err;
}

OSStatus ExtAudioFileOpenURL(CFURLRef url, ExtAudioFileRef* out)
{
	if (!out)
		return kAudio_ParamError;
	*out = nullptr;
	AudioFileID f;
	const OSStatus err = AudioFileOpenURL(url, kAudioFileReadPermission, 0, &f);
	return err ? err : wrap(f, true, false, out);
}

OSStatus ExtAudioFileOpen(const FSRef* ref, ExtAudioFileRef* out)
{
	if (!out)
		return kAudio_ParamError;
	*out = nullptr;
	AudioFileID f;
	const OSStatus err = AudioFileOpen(ref, kAudioFileReadPermission, 0, &f);
	return err ? err : wrap(f, true, false, out);
}

OSStatus ExtAudioFileWrapAudioFileID(AudioFileID file, Boolean forWriting, ExtAudioFileRef* out)
{
	if (!file || !out)
		return kAudio_ParamError;
	*out = nullptr;
	return wrap(file, false, forWriting, out);
}

// Clients give only the format, rate and channels of an encoded file; the
// encoder knows the rest.
static OSStatus complete(AudioStreamBasicDescription* f)
{
	if (f->mFormatID == kAudioFormatLinearPCM || f->mFormatID == kAudioFormatULaw || f->mFormatID == kAudioFormatALaw)
		return noErr;
	const UInt32 frame = 4 * f->mChannelsPerFrame;
	const AudioStreamBasicDescription pcm = { f->mSampleRate, kAudioFormatLinearPCM, kAudioFormatFlagsNativeFloatPacked, frame, 1, frame, f->mChannelsPerFrame, 32, 0 };
	AudioConverterRef c;
	if (const OSStatus err = AudioConverterNew(&pcm, f, &c))
		return err;
	UInt32 size = sizeof *f;
	const OSStatus err = AudioConverterGetProperty(c, kAudioConverterCurrentOutputStreamDescription, &size, f);
	AudioConverterDispose(c);
	return err;
}

static OSStatus created(AudioFileID f, const AudioChannelLayout* layout, ExtAudioFileRef* out)
{
	OSStatus err = wrap(f, true, true, out);
	if (!err && layout)
	{
		const auto* p = reinterpret_cast<const uint8_t*>(layout);
		(*out)->fileLayout.assign(p, p + layoutSize(layout));
		err = AudioFileSetProperty(f, kAudioFilePropertyChannelLayout, layoutSize(layout), layout);
		if (err == kAudioFileUnsupportedPropertyError || err == kAudioFileOperationNotSupportedError)
			err = noErr;		// the type cannot store one
	}
	return err;
}

OSStatus ExtAudioFileCreateWithURL(CFURLRef url, AudioFileTypeID type, const AudioStreamBasicDescription* format, const AudioChannelLayout* layout, UInt32 flags, ExtAudioFileRef* out)
{
	if (!url || !format || !out)
		return kAudio_ParamError;
	*out = nullptr;
	if (layout && !fits(layout, layoutSize(layout), format->mChannelsPerFrame))
		return kExtAudioFileError_InvalidChannelMap;
	AudioStreamBasicDescription f = *format;
	AudioFileID file;
	OSStatus err = complete(&f);
	if (!err)
		err = AudioFileCreateWithURL(url, type, &f, flags, &file);
	return err ? err : created(file, layout, out);
}

OSStatus ExtAudioFileCreateNew(const FSRef* parent, CFStringRef name, AudioFileTypeID type, const AudioStreamBasicDescription* format, const AudioChannelLayout* layout, ExtAudioFileRef* out)
{
	if (!parent || !name || !format || !out)
		return kAudio_ParamError;
	*out = nullptr;
	if (layout && !fits(layout, layoutSize(layout), format->mChannelsPerFrame))
		return kExtAudioFileError_InvalidChannelMap;
	AudioStreamBasicDescription f = *format;
	AudioFileID file;
	OSStatus err = complete(&f);
	if (!err)
		err = AudioFileCreate(parent, name, type, &f, 0, nullptr, &file);
	return err ? err : created(file, layout, out);
}

OSStatus ExtAudioFileDispose(ExtAudioFileRef e)
{
	if (!e)
		return kAudio_ParamError;
	OSStatus err = e->finish();
	if (e->ownsFile)
	{
		const OSStatus closing = AudioFileClose(e->file);
		err = err ? err : closing;
	}
	delete e;
	return err;
}

OSStatus ExtAudioFileRead(ExtAudioFileRef e, UInt32* frames, AudioBufferList* list)
{
	if (!e || !frames || !list)
		return kAudio_ParamError;
	Lock l(e->lock);
	return e->read(frames, list);
}

OSStatus ExtAudioFileWrite(ExtAudioFileRef e, UInt32 frames, const AudioBufferList* list)
{
	if (!e || !list)
		return kAudio_ParamError;
	e->drainAsync();
	Lock l(e->lock);
	return e->write(frames, list);
}

OSStatus ExtAudioFileWriteAsync(ExtAudioFileRef e, UInt32 frames, const AudioBufferList* list)
{
	return e ? e->writeAsync(frames, list) : OSStatus(kAudio_ParamError);
}

OSStatus ExtAudioFileSeek(ExtAudioFileRef e, SInt64 frame)
{
	if (!e)
		return kAudio_ParamError;
	Lock l(e->lock);
	return e->seek(frame);
}

OSStatus ExtAudioFileTell(ExtAudioFileRef e, SInt64* frame)
{
	if (!e || !frame)
		return kAudio_ParamError;
	e->drainAsync();
	Lock l(e->lock);
	const double ratio = e->fileFormat.mSampleRate / e->client.mSampleRate;
	*frame = e->writing ? std::llround(e->clientFrames * ratio) : std::min(e->length, e->seekedTo + SInt64(std::llround(e->delivered * ratio)));
	return noErr;
}

static OSStatus propertyInfo(const Ext* e, ExtAudioFilePropertyID id, UInt32* size, bool* writable)
{
	*writable = false;
	switch (id)
	{
		case kExtAudioFileProperty_FileDataFormat: *size = sizeof(AudioStreamBasicDescription); return noErr;
		case kExtAudioFileProperty_ClientDataFormat: *size = sizeof(AudioStreamBasicDescription); *writable = true; return noErr;
		case kExtAudioFileProperty_FileChannelLayout: *size = e->fileLayout.size(); *writable = e->writing; return noErr;
		case kExtAudioFileProperty_ClientChannelLayout: *size = e->clientLayout.size(); *writable = true; return noErr;
		case kExtAudioFileProperty_CodecManufacturer: *size = sizeof(UInt32); *writable = true; return noErr;
		case kExtAudioFileProperty_AudioConverter: *size = sizeof(AudioConverterRef); return noErr;
		case kExtAudioFileProperty_AudioFile: *size = sizeof(AudioFileID); return noErr;
		case kExtAudioFileProperty_FileMaxPacketSize: case kExtAudioFileProperty_ClientMaxPacketSize: *size = sizeof(UInt32); return noErr;
		case kExtAudioFileProperty_FileLengthFrames: *size = sizeof(SInt64); return noErr;
		case kExtAudioFileProperty_ConverterConfig: *size = sizeof(CFPropertyListRef); *writable = true; return noErr;
		case kExtAudioFileProperty_IOBufferSizeBytes: *size = sizeof(UInt32); *writable = true; return noErr;
		case kExtAudioFileProperty_IOBuffer: *size = sizeof(void*); *writable = true; return noErr;
		case kExtAudioFileProperty_PacketTable: *size = sizeof(AudioFilePacketTableInfo); *writable = e->writing; return noErr;
	}
	return kExtAudioFileError_InvalidProperty;
}

OSStatus ExtAudioFileGetPropertyInfo(ExtAudioFileRef e, ExtAudioFilePropertyID id, UInt32* size, Boolean* writable)
{
	if (!e)
		return kAudio_ParamError;
	Lock l(e->lock);
	UInt32 n = 0;
	bool w;
	const OSStatus err = propertyInfo(e, id, &n, &w);
	if (size)
		*size = n;
	if (writable)
		*writable = !err && w;
	return err;
}

OSStatus ExtAudioFileGetProperty(ExtAudioFileRef e, ExtAudioFilePropertyID id, UInt32* size, void* data)
{
	if (!e || !size || !data)
		return kAudio_ParamError;
	e->drainAsync();
	Lock l(e->lock);
	UInt32 needed = 0;
	bool writable;
	if (const OSStatus err = propertyInfo(e, id, &needed, &writable))
		return err;
	if (*size < needed)
		return kExtAudioFileError_InvalidPropertySize;
	const auto put = [&](const void* from) { memcpy(data, from, needed); *size = needed; return OSStatus(noErr); };
	switch (id)
	{
		case kExtAudioFileProperty_FileDataFormat: return put(&e->fileFormat);
		case kExtAudioFileProperty_ClientDataFormat: return put(&e->client);
		case kExtAudioFileProperty_FileChannelLayout: return needed ? put(e->fileLayout.data()) : OSStatus(kExtAudioFileError_InvalidProperty);
		case kExtAudioFileProperty_ClientChannelLayout: return needed ? put(e->clientLayout.data()) : OSStatus(kExtAudioFileError_InvalidProperty);
		case kExtAudioFileProperty_CodecManufacturer: return put(&e->manufacturer);
		case kExtAudioFileProperty_AudioConverter: return put(&e->converter);
		case kExtAudioFileProperty_AudioFile: return put(&e->file);
		case kExtAudioFileProperty_FileMaxPacketSize:
		{
			UInt32 n = 0;
			if (e->writing && e->converter)
				return AudioConverterGetProperty(e->converter, kAudioConverterPropertyMaximumOutputPacketSize, size, data);
			const OSStatus err = AudioFileGetProperty(e->file, kAudioFilePropertyPacketSizeUpperBound, size, &n);
			if (!err && !n && e->writing)
				return kExtAudioFileError_MaxPacketSizeUnknown;
			return err ? err : put(&n);
		}
		case kExtAudioFileProperty_ClientMaxPacketSize:
			return e->client.mBytesPerPacket ? put(&e->client.mBytesPerPacket) : OSStatus(kExtAudioFileError_MaxPacketSizeUnknown);
		case kExtAudioFileProperty_FileLengthFrames:
		{
			const SInt64 n = e->writing ? std::llround(e->clientFrames * (e->fileFormat.mSampleRate / e->client.mSampleRate)) : e->length;
			return put(&n);
		}
		case kExtAudioFileProperty_IOBufferSizeBytes: return put(&e->bufferSize);
		case kExtAudioFileProperty_IOBuffer: { void* p = e->io(); return put(&p); }
		case kExtAudioFileProperty_PacketTable:
		{
			const OSStatus err = AudioFileGetProperty(e->file, kAudioFilePropertyPacketTableInfo, size, data);
			return err == kAudioFileUnsupportedPropertyError ? OSStatus(kExtAudioFileError_InvalidProperty) : err;
		}
	}
	return kExtAudioFileError_InvalidProperty;		// a converter's configuration can only be applied
}

OSStatus ExtAudioFileSetProperty(ExtAudioFileRef e, ExtAudioFilePropertyID id, UInt32 size, const void* data)
{
	if (!e || (!data && id != kExtAudioFileProperty_ConverterConfig))
		return kAudio_ParamError;
	e->drainAsync();
	Lock l(e->lock);
	UInt32 needed = 0;
	bool writable;
	if (const OSStatus err = propertyInfo(e, id, &needed, &writable))
		return err;
	if (!writable)
		return kExtAudioFileError_InvalidProperty;
	const auto* bytes = static_cast<const uint8_t*>(data);
	if (id == kExtAudioFileProperty_FileChannelLayout || id == kExtAudioFileProperty_ClientChannelLayout)
	{
		const bool file = id == kExtAudioFileProperty_FileChannelLayout;
		if (size < offsetof(AudioChannelLayout, mChannelDescriptions))
			return kExtAudioFileError_InvalidPropertySize;
		if (!fits(static_cast<const AudioChannelLayout*>(data), size, (file ? e->fileFormat : e->client).mChannelsPerFrame))
			return kExtAudioFileError_InvalidChannelMap;
		if (file)
			if (const OSStatus err = AudioFileSetProperty(e->file, kAudioFilePropertyChannelLayout, size, data))
				return err;
		(file ? e->fileLayout : e->clientLayout).assign(bytes, bytes + size);
		e->setMap();
		return noErr;
	}
	if (size != needed && !(id == kExtAudioFileProperty_ConverterConfig && !data))
		return kExtAudioFileError_InvalidPropertySize;
	switch (id)
	{
		case kExtAudioFileProperty_ClientDataFormat: return e->setClient(*static_cast<const AudioStreamBasicDescription*>(data));
		case kExtAudioFileProperty_CodecManufacturer:
			if (e->clientSet)
				return kExtAudioFileError_InvalidOperationOrder;
			e->manufacturer = *static_cast<const UInt32*>(data);
			return noErr;
		case kExtAudioFileProperty_ConverterConfig:
			// Null means the client has changed the converter itself.
			if (!e->converter)
				return kExtAudioFileError_InvalidOperationOrder;
			if (data && *static_cast<const CFPropertyListRef*>(data))
				return AudioConverterSetProperty(e->converter, kAudioConverterPropertySettings, size, data);
			if (e->writing)
			{
				UInt32 n = 0;
				if (!AudioConverterGetPropertyInfo(e->converter, kAudioConverterCompressionMagicCookie, &n, nullptr))
				{
					Data cookie(n);
					if (!AudioConverterGetProperty(e->converter, kAudioConverterCompressionMagicCookie, &n, cookie.data()))
						AudioFileSetProperty(e->file, kAudioFilePropertyMagicCookieData, n, cookie.data());
				}
			}
			return noErr;
		case kExtAudioFileProperty_IOBufferSizeBytes:
		{
			const UInt32 n = *static_cast<const UInt32*>(data);
			if (!n)
				return kAudio_ParamError;
			e->bufferSize = n;
			e->buffer = nullptr;
			e->batchCount = 0;
			return noErr;
		}
		case kExtAudioFileProperty_IOBuffer:
			e->buffer = *static_cast<void* const*>(data);
			e->batchCount = 0;
			return noErr;
		case kExtAudioFileProperty_PacketTable:
		{
			const OSStatus err = AudioFileSetProperty(e->file, kAudioFilePropertyPacketTableInfo, size, data);
			e->tableSet = !err;
			return err;
		}
	}
	return kExtAudioFileError_InvalidProperty;
}
