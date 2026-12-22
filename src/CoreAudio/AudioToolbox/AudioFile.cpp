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
#include "AudioFileObject.h"
#include <AudioToolbox/AudioFormat.h>
#include <CoreServices/CoreServices.h>
#include <algorithm>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <set>
#include <sys/stat.h>
#include <unistd.h>

// ---------------------------------------------------------------- storage

static OSStatus errorFromErrno()
{
	switch (errno)
	{
		case ENOENT: return kAudioFileFileNotFoundError;
		case EACCES: case EPERM: case EROFS: return kAudioFilePermissionsError;
		case ENOSPC: case EDQUOT: return dskFulErr;
		case EFBIG: return kAudioFilePositionError;
		default: return kPOSIXErrorBase + errno;
	}
}

OpaqueAudioFileID::~OpaqueAudioFileID()
{
	if (fd >= 0)
		::close(fd);
}

SInt64 File::size() const
{
	if (fd < 0)
		return getSize(client);
	struct stat st;
	return fstat(fd, &st) ? 0 : st.st_size;
}

OSStatus File::truncate(SInt64 n)
{
	if (fd < 0)
		return setSize ? setSize(client, n) : OSStatus(noErr);
	return ftruncate(fd, n) ? errorFromErrno() : OSStatus(noErr);
}

OSStatus File::read(SInt64 at, UInt32 n, void* to, UInt32* got) const
{
	*got = 0;
	while (*got < n)
	{
		UInt32 step = 0;
		if (fd < 0)
		{
			const OSStatus err = readProc(client, at + *got, n - *got, static_cast<char*>(to) + *got, &step);
			if (err && err != kAudioFileEndOfFileError)
				return err;
		}
		else
		{
			const ssize_t r = pread(fd, static_cast<char*>(to) + *got, n - *got, at + *got);
			if (r < 0 && errno == EINTR)
				continue;
			if (r < 0)
				return errorFromErrno();
			step = r;
		}
		if (!step)
			break;
		*got += step;
	}
	return noErr;
}

OSStatus File::write(SInt64 at, const void* from, size_t n)
{
	const char* p = static_cast<const char*>(from);
	while (n)
	{
		size_t step = 0;
		if (fd < 0)
		{
			UInt32 done = 0;
			if (const OSStatus err = writeProc(client, at, std::min<size_t>(n, 1 << 30), p, &done))
				return err;
			step = done;
		}
		else
		{
			const ssize_t r = pwrite(fd, p, n, at);
			if (r < 0 && errno == EINTR)
				continue;
			if (r < 0)
				return errorFromErrno();
			step = r;
		}
		if (!step)
			return dskFulErr;
		p += step, at += step, n -= step;
	}
	return noErr;
}

bool File::readAll(SInt64 at, size_t n, void* to) const
{
	UInt32 got;
	return !read(at, n, to, &got) && got == n;
}

bool File::readBytes(SInt64 at, SInt64 n, std::vector<uint8_t>* to) const
{
	if (n < 0 || n > SInt64(1) << 30)
		return false;
	to->resize(n);
	if (readAll(at, n, to->data()))
		return true;
	to->clear();
	return false;
}

// ---------------------------------------------------------------- opening

typedef std::lock_guard<std::recursive_mutex> Lock;

static OSStatus openPath(const char* path, SInt8 permissions, bool create, bool erase, File* f)
{
	f->canRead = permissions & kAudioFileReadPermission;
	f->canWrite = permissions & kAudioFileWritePermission;
	if (!f->canRead && !f->canWrite)
		return kAudio_ParamError;
	// Even a write-only client needs the headers read.
	f->fd = ::open(path, (f->canWrite ? O_RDWR : O_RDONLY) | O_CLOEXEC | (create ? O_CREAT | (erase ? 0 : O_EXCL) : 0), 0666);
	if (f->fd < 0)
		return create && errno == EEXIST ? OSStatus(kAudioFilePermissionsError) : errorFromErrno();
	struct stat st;
	if (fstat(f->fd, &st) || !S_ISREG(st.st_mode))
		return kAudioFileUnspecifiedError;
	return noErr;
}

static OSStatus pathOf(CFURLRef url, char (&path)[PATH_MAX])
{
	return url && CFURLGetFileSystemRepresentation(url, true, reinterpret_cast<UInt8*>(path), sizeof path) ? OSStatus(noErr) : OSStatus(kAudio_ParamError);
}

static OSStatus openFile(const char* path, SInt8 permissions, AudioFileTypeID hint, AudioFileID* out)
{
	auto f = std::make_unique<File>();
	OSStatus err = openPath(path, permissions, false, false, f.get());
	if (!err)
		err = f->open(hint);
	if (!err)
		*out = f.release();
	return err;
}

static OSStatus createFile(const char* path, AudioFileTypeID type, const AudioStreamBasicDescription* format, AudioFileFlags flags, AudioFileID* out)
{
	auto f = std::make_unique<File>();
	// Checked before anything on disk is touched.
	if (!canStore(type, *format))
		return streamDescriptions(type, format->mFormatID).empty() && std::none_of(fileTypes().begin(), fileTypes().end(), [&](const FileTypeInfo& t) { return t.type == type; })
			? kAudioFileUnsupportedFileTypeError : kAudioFileUnsupportedDataFormatError;
	OSStatus err = openPath(path, kAudioFileReadWritePermission, true, flags & kAudioFileFlags_EraseFile, f.get());
	if (!err)
		err = f->create(type, *format, !(flags & kAudioFileFlags_DontPageAlignAudioData));
	if (!err)
		*out = f.release();
	return err;
}

OSStatus AudioFileCreateWithURL(CFURLRef url, AudioFileTypeID type, const AudioStreamBasicDescription* format, AudioFileFlags flags, AudioFileID* out)
{
	char path[PATH_MAX];
	if (!format || !out)
		return kAudio_ParamError;
	*out = nullptr;
	const OSStatus err = pathOf(url, path);
	return err ? err : createFile(path, type, format, flags, out);
}

OSStatus AudioFileOpenURL(CFURLRef url, AudioFilePermissions permissions, AudioFileTypeID hint, AudioFileID* out)
{
	char path[PATH_MAX];
	if (!out)
		return kAudio_ParamError;
	*out = nullptr;
	const OSStatus err = pathOf(url, path);
	return err ? err : openFile(path, permissions, hint, out);
}

static std::unique_ptr<File> withCallbacks(void* client, AudioFile_ReadProc read, AudioFile_WriteProc write, AudioFile_GetSizeProc getSize, AudioFile_SetSizeProc setSize)
{
	auto f = std::make_unique<File>();
	f->client = client;
	f->readProc = read;
	f->writeProc = write;
	f->getSize = getSize;
	f->setSize = setSize;
	f->canRead = true;
	f->canWrite = write != nullptr;
	return f;
}

OSStatus AudioFileInitializeWithCallbacks(void* client, AudioFile_ReadProc read, AudioFile_WriteProc write, AudioFile_GetSizeProc getSize, AudioFile_SetSizeProc setSize,
	AudioFileTypeID type, const AudioStreamBasicDescription* format, AudioFileFlags flags, AudioFileID* out)
{
	if (!read || !write || !getSize || !setSize || !format || !out)
		return kAudio_ParamError;
	*out = nullptr;
	auto f = withCallbacks(client, read, write, getSize, setSize);
	const OSStatus err = f->create(type, *format, !(flags & kAudioFileFlags_DontPageAlignAudioData));
	if (!err)
		*out = f.release();
	return err;
}

OSStatus AudioFileOpenWithCallbacks(void* client, AudioFile_ReadProc read, AudioFile_WriteProc write, AudioFile_GetSizeProc getSize, AudioFile_SetSizeProc setSize,
	AudioFileTypeID hint, AudioFileID* out)
{
	if (!read || !getSize || !out)
		return kAudio_ParamError;
	*out = nullptr;
	auto f = withCallbacks(client, read, write, getSize, setSize);
	const OSStatus err = f->open(hint);
	if (!err)
		*out = f.release();
	return err;
}

static OSStatus refPath(const FSRef* ref, char (&path)[PATH_MAX])
{
	return ref ? FSRefMakePath(ref, reinterpret_cast<UInt8*>(path), sizeof path) : OSStatus(kAudio_ParamError);
}

OSStatus AudioFileCreate(const FSRef* parent, CFStringRef name, AudioFileTypeID type, const AudioStreamBasicDescription* format, AudioFileFlags flags, FSRef* outRef, AudioFileID* out)
{
	char path[PATH_MAX], leaf[NAME_MAX + 1];
	if (!name || !format || !out || !CFStringGetFileSystemRepresentation(name, leaf, sizeof leaf) || strchr(leaf, '/'))
		return kAudio_ParamError;
	*out = nullptr;
	OSStatus err = refPath(parent, path);
	if (err)
		return err;
	const std::string full = std::string(path) + "/" + leaf;
	err = createFile(full.c_str(), type, format, flags & ~kAudioFileFlags_EraseFile, out);
	return err || !outRef ? err : FSPathMakeRef(reinterpret_cast<const UInt8*>(full.c_str()), outRef, nullptr);
}

OSStatus AudioFileInitialize(const FSRef* ref, AudioFileTypeID type, const AudioStreamBasicDescription* format, AudioFileFlags flags, AudioFileID* out)
{
	char path[PATH_MAX];
	if (!format || !out)
		return kAudio_ParamError;
	*out = nullptr;
	const OSStatus err = refPath(ref, path);
	return err ? err : createFile(path, type, format, flags | kAudioFileFlags_EraseFile, out);
}

OSStatus AudioFileOpen(const FSRef* ref, AudioFilePermissions permissions, AudioFileTypeID hint, AudioFileID* out)
{
	char path[PATH_MAX];
	if (!out)
		return kAudio_ParamError;
	*out = nullptr;
	const OSStatus err = refPath(ref, path);
	return err ? err : openFile(path, permissions, hint, out);
}

OSStatus AudioFileClose(AudioFileID f)
{
	if (!f)
		return kAudio_ParamError;
	const OSStatus err = f->finish();
	if (f->fd >= 0 && f->canWrite && ::close(f->fd) && !err)
	{
		// Some file systems report a failed write only here.
		f->fd = -1;
		const OSStatus late = errorFromErrno();
		delete f;
		return late;
	}
	if (f->canWrite)
		f->fd = -1;
	delete f;
	return err;
}

OSStatus AudioFileOptimize(AudioFileID f)
{
	if (!f)
		return kAudio_ParamError;
	Lock l(f->lock);
	return f->canWrite ? f->finish() : OSStatus(kAudioFilePermissionsError);
}

// ---------------------------------------------------------------- sound data

OSStatus AudioFileReadBytes(AudioFileID f, Boolean, SInt64 at, UInt32* n, void* to)
{
	if (!f || !n || !to || at < 0)
		return kAudio_ParamError;
	Lock l(f->lock);
	const UInt32 want = *n;
	*n = 0;
	if (!f->canRead)
		return kAudioFilePermissionsError;
	if (at >= f->dataSize)
		return kAudioFileEndOfFileError;
	const UInt32 have = std::min<SInt64>(want, f->dataSize - at);
	const OSStatus err = f->read(f->dataOffset + at, have, to, n);
	return err ? err : *n < want ? OSStatus(kAudioFileEndOfFileError) : OSStatus(noErr);
}

OSStatus AudioFileWriteBytes(AudioFileID f, Boolean, SInt64 at, UInt32* n, const void* from)
{
	if (!f || !n || !from || at < 0)
		return kAudio_ParamError;
	Lock l(f->lock);
	const UInt32 want = *n;
	*n = 0;
	if (!f->canWrite)
		return kAudioFilePermissionsError;
	if (f->variable)
		return kAudioFileOperationNotSupportedError;
	if (at > f->dataSize)
		return kAudioFilePositionError;
	const SInt64 end = at + want;
	const bool small = f->type == kAudioFileWAVEType || f->type == kAudioFileAIFFType || f->type == kAudioFileAIFCType;
	if (small && f->dataOffset + end > 0xfffffff0ll)
		return kAudioFileDoesNotAllow64BitDataSizeError;
	f->dirty = true;
	if (const OSStatus err = f->write(f->dataOffset + at, from, want))
		return err;
	*n = want;
	if (end > f->dataSize)
	{
		f->dataSize = end;
		if (!f->deferSizes)
			return f->updateSizes();
	}
	return noErr;
}

static OSStatus readPackets(File* f, UInt32* bytes, AudioStreamPacketDescription* d, SInt64 first, UInt32* packets, void* to, UInt32 capacity)
{
	const UInt32 want = *packets;
	*bytes = *packets = 0;
	if (!f->canRead)
		return kAudioFilePermissionsError;
	const SInt64 count = f->packetCount();
	if (first >= count)
		return kAudioFileEndOfFileError;
	UInt32 n = std::min<SInt64>(want, count - first), total = 0;
	const bool atEnd = n < want;
	if (!f->variable)
	{
		n = std::min(n, capacity / f->format.mBytesPerPacket);
		total = n * f->format.mBytesPerPacket;
		UInt32 got;
		if (const OSStatus err = f->read(f->dataOffset + first * f->format.mBytesPerPacket, total, to, &got))
			return err;
		*packets = got / f->format.mBytesPerPacket;
		*bytes = *packets * f->format.mBytesPerPacket;
		if (d)
			for (UInt32 i = 0; i < *packets; i++)
				d[i] = { SInt64(i) * f->format.mBytesPerPacket, 0, f->format.mBytesPerPacket };
		return atEnd || got < total ? OSStatus(kAudioFileEndOfFileError) : OSStatus(noErr);
	}
	UInt32 i = 0;
	while (i < n)
	{
		// Adjacent packets are read in one go.
		UInt32 j = i, run = 0;
		while (j < n && f->packets[first + j].offset == f->packets[first + i].offset + run && f->packets[first + j].size <= capacity - total - run)
			run += f->packets[first + j++].size;
		if (j == i)
			break;
		if (to && !f->readAll(f->packets[first + i].offset, run, static_cast<char*>(to) + total))
			return kAudioFileInvalidFileError;
		for (; i < j; i++)
		{
			const FilePacket& p = f->packets[first + i];
			if (d)
				d[i] = { SInt64(total), f->format.mFramesPerPacket ? 0 : p.frames, p.size };
			total += p.size;
		}
	}
	*bytes = total;
	*packets = i;
	return atEnd && i == n ? OSStatus(kAudioFileEndOfFileError) : OSStatus(noErr);
}

OSStatus AudioFileReadPacketData(AudioFileID f, Boolean, UInt32* bytes, AudioStreamPacketDescription* d, SInt64 first, UInt32* packets, void* to)
{
	if (!f || !bytes || !packets || !*packets || !to || first < 0 || (f->variable && !d))
		return kAudio_ParamError;
	Lock l(f->lock);
	return readPackets(f, bytes, d, first, packets, to, *bytes);
}

OSStatus AudioFileReadPackets(AudioFileID f, Boolean, UInt32* bytes, AudioStreamPacketDescription* d, SInt64 first, UInt32* packets, void* to)
{
	// Here the client promises room for the largest possible packets.
	if (!f || !bytes || !packets || !*packets || first < 0 || (!to && !f->variable) || (f->variable && !d))
		return kAudio_ParamError;
	Lock l(f->lock);
	return readPackets(f, bytes, d, first, packets, to, UINT32_MAX);
}

OSStatus AudioFileWritePackets(AudioFileID f, Boolean cache, UInt32 bytes, const AudioStreamPacketDescription* d, SInt64 first, UInt32* packets, const void* from)
{
	if (!f || !packets || !from || first < 0)
		return kAudio_ParamError;
	Lock l(f->lock);
	const UInt32 want = *packets;
	*packets = 0;
	if (!f->variable)
	{
		const uint64_t size = uint64_t(want) * f->format.mBytesPerPacket;
		if (size > bytes)
			return kAudio_ParamError;
		UInt32 n = size;
		const OSStatus err = first > f->packetCount() ? OSStatus(kAudioFileInvalidPacketOffsetError) : AudioFileWriteBytes(f, cache, first * f->format.mBytesPerPacket, &n, from);
		*packets = n / f->format.mBytesPerPacket;
		return err;
	}
	if (!f->canWrite)
		return kAudioFilePermissionsError;
	if (!d)
		return kAudio_ParamError;
	if (first != f->packetCount())
		return kAudioFileInvalidPacketOffsetError;
	for (UInt32 i = 0; i < want; i++)
		if (d[i].mStartOffset < 0 || d[i].mStartOffset > bytes || d[i].mDataByteSize > bytes - d[i].mStartOffset || (!f->format.mFramesPerPacket && !d[i].mVariableFramesInPacket))
			return kAudio_ParamError;
	f->dirty = true;
	const bool adts = f->type == kAudioFileAAC_ADTSType;
	Bytes out;
	if (adts)
	{
		static const UInt32 rates[] = { 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350 };
		const UInt32 rate = std::find(rates, rates + 13, UInt32(f->format.mSampleRate)) - rates, channels = f->format.mChannelsPerFrame == 8 ? 7 : f->format.mChannelsPerFrame;
		if (rate == 13 || channels > 7)
			return kAudioFileUnsupportedDataFormatError;
		for (UInt32 i = 0; i < want; i++)
		{
			const UInt32 n = d[i].mDataByteSize + 7;
			if (n > 0x1fff)
				return kAudio_ParamError;
			out.big(0xfff1, 2).big(1 << 6 | rate << 2 | channels >> 2, 1).big((channels & 3) << 6 | n >> 11, 1).big(n >> 3, 1).big((n & 7) << 5 | 0x1f, 1).big(0xfc, 1);
			out.put(static_cast<const char*>(from) + d[i].mStartOffset, d[i].mDataByteSize);
		}
	}
	else
		for (UInt32 i = 0; i < want; i++)
			out.put(static_cast<const char*>(from) + d[i].mStartOffset, d[i].mDataByteSize);
	if (const OSStatus err = f->write(f->dataOffset + f->dataSize, out))
		return err;		// nothing is recorded as written
	SInt64 at = f->dataOffset + f->dataSize;
	for (UInt32 i = 0; i < want; i++)
	{
		at += adts ? 7 : 0;
		const UInt32 frames = d[i].mVariableFramesInPacket ? d[i].mVariableFramesInPacket : f->format.mFramesPerPacket;
		const SInt64 frame = f->packets.empty() ? 0 : f->packets.back().frame + f->packets.back().frames;
		f->packets.push_back({ at, frame, d[i].mDataByteSize, frames });
		at += d[i].mDataByteSize;
	}
	f->dataSize += out.size();
	*packets = want;
	return f->deferSizes ? OSStatus(noErr) : f->updateSizes();
}

// ---------------------------------------------------------------- user data

static OSStatus findUserData(File* f, UInt32 id, UInt32 index, File::Chunk** chunk, File::Extra** extra)
{
	*chunk = nullptr;
	*extra = nullptr;
	for (File::Chunk& c : f->chunks)
		if (c.id == id && !index--)
			return *chunk = &c, noErr;
	for (File::Extra& e : f->extras)
		if (e.id == id && !index--)
			return *extra = &e, noErr;
	return kAudioFileInvalidChunkError;
}

OSStatus AudioFileCountUserData(AudioFileID f, UInt32 id, UInt32* n)
{
	if (!f || !n)
		return kAudio_ParamError;
	Lock l(f->lock);
	*n = std::count_if(f->chunks.begin(), f->chunks.end(), [=](const File::Chunk& c) { return c.id == id; })
		+ std::count_if(f->extras.begin(), f->extras.end(), [=](const File::Extra& e) { return e.id == id; });
	return noErr;
}

OSStatus AudioFileGetUserDataSize(AudioFileID f, UInt32 id, UInt32 index, UInt32* size)
{
	if (!f || !size)
		return kAudio_ParamError;
	Lock l(f->lock);
	File::Chunk* c;
	File::Extra* e;
	const OSStatus err = findUserData(f, id, index, &c, &e);
	if (!err)
		*size = c ? c->size : e->bytes.size();
	return err;
}

OSStatus AudioFileGetUserData(AudioFileID f, UInt32 id, UInt32 index, UInt32* size, void* data)
{
	if (!f || !size || !data)
		return kAudio_ParamError;
	Lock l(f->lock);
	File::Chunk* c;
	File::Extra* e;
	if (const OSStatus err = findUserData(f, id, index, &c, &e))
		return err;
	*size = std::min<SInt64>(*size, c ? c->size : e->bytes.size());
	if (e)
		memcpy(data, e->bytes.data(), *size);
	return c && !f->readAll(c->offset, *size, data) ? OSStatus(kAudioFileInvalidFileError) : OSStatus(noErr);
}

static bool holdsUserData(const File* f)
{
	return f->type == kAudioFileWAVEType || f->type == kAudioFileRF64Type || f->type == kAudioFileAIFFType || f->type == kAudioFileAIFCType || f->type == kAudioFileCAFType;
}

// Chunks the file itself depends on.
static bool isStructural(UInt32 id)
{
	return id == 'fmt ' || id == 'data' || id == 'ds64' || id == 'fact' || id == 'COMM' || id == 'SSND' || id == 'FVER' || id == 'desc' || id == 'pakt';
}

OSStatus AudioFileSetUserData(AudioFileID f, UInt32 id, UInt32 index, UInt32 size, const void* data)
{
	if (!f || (!data && size))
		return kAudio_ParamError;
	Lock l(f->lock);
	if (!f->canWrite)
		return kAudioFilePermissionsError;
	if (!holdsUserData(f) || isStructural(id))
		return kAudioFileOperationNotSupportedError;
	const auto* bytes = static_cast<const uint8_t*>(data);
	File::Chunk* c;
	File::Extra* e;
	f->dirty = true;
	if (findUserData(f, id, index, &c, &e))
		f->extras.push_back({ id, { bytes, bytes + size } });
	else if (e)
		e->bytes.assign(bytes, bytes + size);
	else if (c->size == size)
		return f->write(c->offset, data, size);
	else
	{
		// No room before the sound data: blank the old one and write it after.
		const bool caf = f->type == kAudioFileCAFType;
		const UInt32 filler = caf ? 'free' : 'FLLR';
		if (const OSStatus err = f->write(c->offset - (caf ? 12 : 8), Bytes().id(filler)))
			return err;
		c->id = filler;
		f->extras.push_back({ id, { bytes, bytes + size } });
	}
	return noErr;
}

OSStatus AudioFileRemoveUserData(AudioFileID f, UInt32 id, UInt32 index)
{
	if (!f)
		return kAudio_ParamError;
	Lock l(f->lock);
	if (!f->canWrite)
		return kAudioFilePermissionsError;
	if (!holdsUserData(f) || isStructural(id))
		return kAudioFileOperationNotSupportedError;
	File::Chunk* c;
	File::Extra* e;
	if (const OSStatus err = findUserData(f, id, index, &c, &e))
		return err;
	f->dirty = true;
	if (e)
	{
		f->extras.erase(f->extras.begin() + (e - f->extras.data()));
		return noErr;
	}
	const bool caf = f->type == kAudioFileCAFType;
	c->id = caf ? 'free' : 'FLLR';
	return f->write(c->offset - (caf ? 12 : 8), Bytes().id(c->id));
}

// ---------------------------------------------------------------- properties

static OSStatus propertyInfo(const File* f, AudioFilePropertyID id, UInt32* size, bool* writable)
{
	*writable = false;
	switch (id)
	{
		case kAudioFilePropertyFileFormat: case kAudioFilePropertyIsOptimized: case kAudioFilePropertyMaximumPacketSize: case kAudioFilePropertyPacketSizeUpperBound:
		case kAudioFilePropertyBitRate: case kAudioFilePropertyAudioTrackCount:
			*size = 4;
			return noErr;
		case kAudioFilePropertySourceBitDepth:
			*size = 4;
			return f->format.mFormatID == kAudioFormatLinearPCM || f->format.mFormatID == kAudioFormatAppleLossless || f->format.mFormatID == kAudioFormatFLAC ? OSStatus(noErr) : OSStatus(kAudioFileUnsupportedPropertyError);
		case kAudioFilePropertyDeferSizeUpdates:
			*size = 4;
			*writable = f->canWrite;
			return noErr;
		case kAudioFilePropertyReserveDuration:
			*size = 8;
			*writable = f->canWrite;
			return noErr;
		case kAudioFilePropertyDataFormat:
			*size = sizeof(AudioStreamBasicDescription);
			return noErr;
		case kAudioFilePropertyFormatList:
			*size = sizeof(AudioFormatListItem);
			return noErr;
		case kAudioFilePropertyAudioDataByteCount: case kAudioFilePropertyAudioDataPacketCount: case kAudioFilePropertyDataOffset: case kAudioFilePropertyEstimatedDuration:
			*size = 8;
			return noErr;
		case kAudioFilePropertyMagicCookieData:
			*size = f->cookie.size();
			*writable = f->canWrite && f->variable;
			return *size || *writable ? OSStatus(noErr) : OSStatus(kAudioFileUnsupportedPropertyError);
		case kAudioFilePropertyChannelLayout:
			*size = f->layout.size();
			*writable = f->canWrite && holdsUserData(f);
			return *size || *writable ? OSStatus(noErr) : OSStatus(kAudioFileUnsupportedPropertyError);
		case kAudioFilePropertyMarkerList:
			*size = NumAudioFileMarkersToNumBytes(f->markers.size());
			*writable = f->canWrite && holdsUserData(f);
			return f->markers.size() || holdsUserData(f) ? OSStatus(noErr) : OSStatus(kAudioFileUnsupportedPropertyError);
		case kAudioFilePropertyPacketToFrame: case kAudioFilePropertyFrameToPacket:
			*size = sizeof(AudioFramePacketTranslation);
			return noErr;
		case kAudioFilePropertyPacketToByte: case kAudioFilePropertyByteToPacket:
			*size = sizeof(AudioBytePacketTranslation);
			return noErr;
		case kAudioFilePropertyPacketTableInfo:
			*size = sizeof(AudioFilePacketTableInfo);
			*writable = f->canWrite && (f->type == kAudioFileCAFType || f->variable);
			return f->hasTable || *writable ? OSStatus(noErr) : OSStatus(kAudioFileUnsupportedPropertyError);
		case kAudioFilePropertyChunkIDs:
			*size = (f->chunks.size() + f->extras.size()) * 4;
			return holdsUserData(f) ? OSStatus(noErr) : OSStatus(kAudioFileUnsupportedPropertyError);
		case kAudioFilePropertyInfoDictionary:
			*size = sizeof(CFDictionaryRef);
			*writable = f->canWrite;
			return noErr;
		case kAudioFilePropertyDataFormatName:
			*size = sizeof(CFStringRef);
			return noErr;
	}
	return kAudioFileUnsupportedPropertyError;
}

OSStatus AudioFileGetPropertyInfo(AudioFileID f, AudioFilePropertyID id, UInt32* size, UInt32* writable)
{
	if (!f)
		return kAudio_ParamError;
	Lock l(f->lock);
	UInt32 n = 0;
	bool w;
	const OSStatus err = propertyInfo(f, id, &n, &w);
	if (size)
		*size = err ? 0 : n;
	if (writable)
		*writable = !err && w;
	return err;
}

static CFStringRef makeString(const std::string& s)
{
	CFStringRef r = CFStringCreateWithCString(nullptr, s.c_str(), kCFStringEncodingUTF8);
	return r ? r : CFStringCreateWithCString(nullptr, s.c_str(), kCFStringEncodingISOLatin1);
}

static bool getString(CFTypeRef v, std::string* out)
{
	CFStringRef s = v && CFGetTypeID(v) == CFStringGetTypeID() ? CFStringRef(CFRetain(v)) : v && CFGetTypeID(v) == CFNumberGetTypeID()
		? CFStringCreateWithFormat(nullptr, nullptr, CFSTR("%@"), v) : nullptr;
	if (!s)
		return false;
	std::vector<char> b(CFStringGetMaximumSizeForEncoding(CFStringGetLength(s), kCFStringEncodingUTF8) + 1);
	const bool ok = CFStringGetCString(s, b.data(), b.size(), kCFStringEncodingUTF8);
	CFRelease(s);
	if (ok)
		*out = b.data();
	return ok;
}

OSStatus AudioFileGetProperty(AudioFileID f, AudioFilePropertyID id, UInt32* size, void* data)
{
	if (!f || !size || !data)
		return kAudio_ParamError;
	Lock l(f->lock);
	UInt32 needed;
	bool writable;
	if (const OSStatus err = propertyInfo(f, id, &needed, &writable))
		return err;
	const auto put = [&](const void* from) { memcpy(data, from, needed); *size = needed; return OSStatus(noErr); };
	const auto number = [&](UInt32 v) { return put(&v); };
	const auto number64 = [&](SInt64 v) { return put(&v); };
	const double seconds = f->format.mSampleRate ? f->frameCount() / f->format.mSampleRate : 0;
	if (*size < needed)
		return kAudioFileBadPropertySizeError;
	switch (id)
	{
		case kAudioFilePropertyFileFormat: return number(f->type);
		case kAudioFilePropertyDataFormat: return put(&f->format);
		case kAudioFilePropertyIsOptimized: return number(1);
		case kAudioFilePropertyMaximumPacketSize: case kAudioFilePropertyPacketSizeUpperBound: return number(f->maximumPacket());
		case kAudioFilePropertyBitRate:
		{
			SInt64 bytes = f->dataSize;
			if (f->variable)
			{
				bytes = 0;
				for (const FilePacket& p : f->packets)
					bytes += p.size;
			}
			return number(seconds > 0 ? std::llround(bytes * 8 / seconds) : 0);
		}
		case kAudioFilePropertyAudioTrackCount: return number(1);
		case kAudioFilePropertySourceBitDepth:
		{
			static const UInt32 lossless[] = { 0, 16, 20, 24, 32 };
			const SInt32 bits = f->format.mFormatID == kAudioFormatLinearPCM ? f->format.mBitsPerChannel : lossless[std::min<UInt32>(f->format.mFormatFlags, 4)];
			return number(f->format.mFormatID == kAudioFormatLinearPCM && f->format.mFormatFlags & kAudioFormatFlagIsFloat ? -bits : bits);
		}
		case kAudioFilePropertyDeferSizeUpdates: return number(f->deferSizes);
		case kAudioFilePropertyReserveDuration: return number64(0);
		case kAudioFilePropertyFormatList:
		{
			const AudioFormatListItem item = { f->format, f->layout.empty() ? 0 : reinterpret_cast<const AudioChannelLayout*>(f->layout.data())->mChannelLayoutTag };
			return put(&item);
		}
		case kAudioFilePropertyAudioDataByteCount: return number64(f->dataSize);
		case kAudioFilePropertyAudioDataPacketCount: return number64(f->packetCount());
		case kAudioFilePropertyDataOffset: return number64(f->dataOffset);
		case kAudioFilePropertyEstimatedDuration: return put(&seconds);
		case kAudioFilePropertyMagicCookieData: return put(f->cookie.data());
		case kAudioFilePropertyChannelLayout: return needed ? put(f->layout.data()) : OSStatus(kAudioFileUnsupportedPropertyError);
		case kAudioFilePropertyMarkerList:
		{
			auto* list = static_cast<AudioFileMarkerList*>(data);
			memset(list, 0, needed);
			list->mNumberMarkers = f->markers.size();
			for (size_t i = 0; i < f->markers.size(); i++)
			{
				list->mMarkers[i].mFramePosition = f->markers[i].frame;
				list->mMarkers[i].mName = makeString(f->markers[i].name);
				list->mMarkers[i].mMarkerID = f->markers[i].id;
				list->mMarkers[i].mType = f->markers[i].type;
			}
			*size = needed;
			return noErr;
		}
		case kAudioFilePropertyPacketToFrame:
		{
			auto* t = static_cast<AudioFramePacketTranslation*>(data);
			if (t->mPacket < 0 || (f->variable && t->mPacket >= SInt64(f->packets.size())))
				return kAudio_ParamError;
			t->mFrame = f->variable ? f->packets[t->mPacket].frame : t->mPacket * f->format.mFramesPerPacket;
			t->mFrameOffsetInPacket = 0;
			return noErr;
		}
		case kAudioFilePropertyFrameToPacket:
		{
			auto* t = static_cast<AudioFramePacketTranslation*>(data);
			if (t->mFrame < 0)
				return kAudio_ParamError;
			t->mPacket = f->packetForFrame(t->mFrame, &t->mFrameOffsetInPacket);
			return noErr;
		}
		case kAudioFilePropertyPacketToByte:
		{
			auto* t = static_cast<AudioBytePacketTranslation*>(data);
			if (t->mPacket < 0 || (f->variable && t->mPacket >= SInt64(f->packets.size())))
				return kAudio_ParamError;
			t->mByte = f->variable ? f->packets[t->mPacket].offset - f->dataOffset : t->mPacket * f->format.mBytesPerPacket;
			t->mByteOffsetInPacket = 0;
			t->mFlags = 0;
			return noErr;
		}
		case kAudioFilePropertyByteToPacket:
		{
			auto* t = static_cast<AudioBytePacketTranslation*>(data);
			if (t->mByte < 0)
				return kAudio_ParamError;
			t->mFlags = 0;
			if (!f->variable)
			{
				t->mPacket = t->mByte / f->format.mBytesPerPacket;
				t->mByteOffsetInPacket = t->mByte % f->format.mBytesPerPacket;
				return noErr;
			}
			auto it = std::upper_bound(f->packets.begin(), f->packets.end(), t->mByte + f->dataOffset, [](SInt64 b, const FilePacket& p) { return b < p.offset; });
			if (it != f->packets.begin())
				--it;
			t->mPacket = it - f->packets.begin();
			t->mByteOffsetInPacket = f->packets.empty() ? 0 : std::max<SInt64>(0, t->mByte + f->dataOffset - it->offset);
			return noErr;
		}
		case kAudioFilePropertyPacketTableInfo: return f->hasTable ? put(&f->table) : OSStatus(kAudioFileUnsupportedPropertyError);
		case kAudioFilePropertyChunkIDs:
		{
			auto* ids = static_cast<UInt32*>(data);
			for (const File::Chunk& c : f->chunks)
				*ids++ = c.id;
			for (const File::Extra& e : f->extras)
				*ids++ = e.id;
			*size = needed;
			return noErr;
		}
		case kAudioFilePropertyInfoDictionary:
		{
			CFMutableDictionaryRef d = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
			const auto add = [&](const std::string& key, const std::string& value) {
				CFStringRef k = makeString(key), v = makeString(value);
				if (k && v)
					CFDictionarySetValue(d, k, v);
				if (k)
					CFRelease(k);
				if (v)
					CFRelease(v);
			};
			for (const auto& i : f->info)
				add(i.first, i.second);
			char text[32];
			snprintf(text, sizeof text, "%.3f", seconds);
			add(kAFInfoDictionary_ApproximateDurationInSeconds, text);
			return put(&d);
		}
		case kAudioFilePropertyDataFormatName:
		{
			UInt32 n = sizeof(CFStringRef);
			return AudioFormatGetProperty(kAudioFormatProperty_FormatName, sizeof f->format, &f->format, &n, data);
		}
	}
	return kAudioFileUnsupportedPropertyError;
}

OSStatus AudioFileSetProperty(AudioFileID f, AudioFilePropertyID id, UInt32 size, const void* data)
{
	if (!f || !data)
		return kAudio_ParamError;
	Lock l(f->lock);
	UInt32 needed;
	bool writable;
	if (const OSStatus err = propertyInfo(f, id, &needed, &writable))
		return err;
	if (!writable)
		return f->canWrite ? OSStatus(kAudioFileOperationNotSupportedError) : OSStatus(kAudioFilePermissionsError);
	const auto* bytes = static_cast<const uint8_t*>(data);
	switch (id)
	{
		case kAudioFilePropertyDeferSizeUpdates:
			if (size != 4)
				return kAudioFileBadPropertySizeError;
			f->deferSizes = *static_cast<const UInt32*>(data);
			return f->deferSizes ? OSStatus(noErr) : f->updateSizes();
		case kAudioFilePropertyReserveDuration:
			return size == 8 ? OSStatus(noErr) : OSStatus(kAudioFileBadPropertySizeError);		// a hint; headers here never outgrow their place
		case kAudioFilePropertyMagicCookieData:
			f->cookie.assign(bytes, bytes + size);
			break;
		case kAudioFilePropertyChannelLayout:
		{
			const auto* layout = static_cast<const AudioChannelLayout*>(data);
			if (size < offsetof(AudioChannelLayout, mChannelDescriptions) || size < offsetof(AudioChannelLayout, mChannelDescriptions) + uint64_t(layout->mNumberChannelDescriptions) * sizeof(AudioChannelDescription))
				return kAudioFileBadPropertySizeError;
			f->layout.assign(bytes, bytes + offsetof(AudioChannelLayout, mChannelDescriptions) + layout->mNumberChannelDescriptions * sizeof(AudioChannelDescription));
			break;
		}
		case kAudioFilePropertyMarkerList:
		{
			const auto* list = static_cast<const AudioFileMarkerList*>(data);
			if (size < 8 || size < NumAudioFileMarkersToNumBytes(uint64_t(list->mNumberMarkers)))
				return kAudioFileBadPropertySizeError;
			std::vector<FileMarker> markers;
			for (UInt32 i = 0; i < list->mNumberMarkers; i++)
			{
				const AudioFileMarker& m = list->mMarkers[i];
				markers.push_back({ m.mFramePosition, {}, m.mMarkerID, m.mType });
				getString(m.mName, &markers.back().name);
			}
			f->markers.swap(markers);
			break;
		}
		case kAudioFilePropertyPacketTableInfo:
			if (size != sizeof(AudioFilePacketTableInfo))
				return kAudioFileBadPropertySizeError;
			f->table = *static_cast<const AudioFilePacketTableInfo*>(data);
			f->hasTable = true;
			break;
		case kAudioFilePropertyInfoDictionary:
		{
			CFDictionaryRef d = size == sizeof(CFDictionaryRef) ? *static_cast<const CFDictionaryRef*>(data) : nullptr;
			if (!d || CFGetTypeID(d) != CFDictionaryGetTypeID())
				return kAudioFileBadPropertySizeError;
			f->info.clear();
			CFDictionaryApplyFunction(d, [](const void* k, const void* v, void* info) {
				std::string key, value;
				if (getString(k, &key) && getString(v, &value))
					(*static_cast<std::map<std::string, std::string>*>(info))[key] = value;
			}, &f->info);
			break;
		}
	}
	f->dirty = true;
	return noErr;
}

// ---------------------------------------------------------------- global information

static OSStatus putIDs(const std::vector<UInt32>& ids, UInt32* size, void* out)
{
	const UInt32 needed = ids.size() * 4;
	if (out)
	{
		if (*size < needed)
			return kAudioFileBadPropertySizeError;
		memcpy(out, ids.data(), needed);
	}
	*size = needed;
	return noErr;
}

static OSStatus putStrings(const std::set<std::string>& strings, UInt32* size, void* out)
{
	if (out)
	{
		if (*size < sizeof(CFArrayRef))
			return kAudioFileBadPropertySizeError;
		CFMutableArrayRef a = CFArrayCreateMutable(nullptr, 0, &kCFTypeArrayCallBacks);
		for (const std::string& s : strings)
		{
			CFStringRef c = makeString(s);
			CFArrayAppendValue(a, c);
			CFRelease(c);
		}
		*static_cast<CFArrayRef*>(out) = a;
	}
	*size = sizeof(CFArrayRef);
	return noErr;
}

static OSStatus globalInfo(AudioFilePropertyID id, UInt32 specifierSize, const void* specifier, UInt32* size, void* out)
{
	std::vector<UInt32> ids;
	std::set<std::string> strings;
	const auto listOf = [&](const FileTypeInfo& t) -> const std::vector<const char*>& {
		switch (id)
		{
			case kAudioFileGlobalInfo_AllExtensions: case kAudioFileGlobalInfo_ExtensionsForType: case kAudioFileGlobalInfo_TypesForExtension: return t.extensions;
			case kAudioFileGlobalInfo_AllUTIs: case kAudioFileGlobalInfo_UTIsForType: case kAudioFileGlobalInfo_TypesForUTI: return t.utis;
			default: return t.mimeTypes;
		}
	};
	const auto type = [&]() -> const FileTypeInfo* {
		for (const FileTypeInfo& t : fileTypes())
			if (specifier && specifierSize == 4 && t.type == *static_cast<const UInt32*>(specifier))
				return &t;
		return nullptr;
	};
	switch (id)
	{
		case kAudioFileGlobalInfo_ReadableTypes: case kAudioFileGlobalInfo_WritableTypes:
			for (const FileTypeInfo& t : fileTypes())
				if (t.writable || id == kAudioFileGlobalInfo_ReadableTypes)
					ids.push_back(t.type);
			return putIDs(ids, size, out);
		case kAudioFileGlobalInfo_FileTypeName:
			if (specifierSize != 4)
				return kAudioFileBadPropertySizeError;
			if (!type())
				return kAudioFileUnsupportedFileTypeError;
			if (out && *size < sizeof(CFStringRef))
				return kAudioFileBadPropertySizeError;
			if (out)
				*static_cast<CFStringRef*>(out) = makeString(type()->name);
			*size = sizeof(CFStringRef);
			return noErr;
		case kAudioFileGlobalInfo_AvailableFormatIDs:
			if (specifierSize != 4)
				return kAudioFileBadPropertySizeError;
			return type() ? putIDs(type()->formats, size, out) : OSStatus(kAudioFileUnsupportedFileTypeError);
		case kAudioFileGlobalInfo_AvailableStreamDescriptionsForFormat:
		{
			if (specifierSize != sizeof(AudioFileTypeAndFormatID) || !specifier)
				return kAudioFileBadPropertySizeError;
			const auto* s = static_cast<const AudioFileTypeAndFormatID*>(specifier);
			const auto all = streamDescriptions(s->mFileType, s->mFormatID);
			if (all.empty())
				return kAudioFileUnsupportedDataFormatError;
			const UInt32 needed = all.size() * sizeof all[0];
			if (out && *size < needed)
				return kAudioFileBadPropertySizeError;
			if (out)
				memcpy(out, all.data(), needed);
			*size = needed;
			return noErr;
		}
		case kAudioFileGlobalInfo_AllHFSTypeCodes:
			for (const FileTypeInfo& t : fileTypes())
				ids.push_back(t.type);
			return putIDs(ids, size, out);
		case kAudioFileGlobalInfo_HFSTypeCodesForType: case kAudioFileGlobalInfo_TypesForHFSTypeCode:
			if (specifierSize != 4)
				return kAudioFileBadPropertySizeError;
			if (type())
				ids.push_back(type()->type);
			return putIDs(ids, size, out);
		case kAudioFileGlobalInfo_AllExtensions: case kAudioFileGlobalInfo_AllUTIs: case kAudioFileGlobalInfo_AllMIMETypes:
			for (const FileTypeInfo& t : fileTypes())
				strings.insert(listOf(t).begin(), listOf(t).end());
			return putStrings(strings, size, out);
		case kAudioFileGlobalInfo_ExtensionsForType: case kAudioFileGlobalInfo_UTIsForType: case kAudioFileGlobalInfo_MIMETypesForType:
			if (specifierSize != 4)
				return kAudioFileBadPropertySizeError;
			if (!type())
				return kAudioFileUnsupportedFileTypeError;
			strings.insert(listOf(*type()).begin(), listOf(*type()).end());
			return putStrings(strings, size, out);
		case kAudioFileGlobalInfo_TypesForMIMEType: case kAudioFileGlobalInfo_TypesForUTI: case kAudioFileGlobalInfo_TypesForExtension:
		{
			std::string wanted;
			// The specifier is the address of a CFStringRef.
			if (specifierSize != sizeof(CFStringRef) || !specifier || !getString(*static_cast<const CFTypeRef*>(specifier), &wanted))
				return kAudioFileBadPropertySizeError;
			for (const FileTypeInfo& t : fileTypes())
				if (std::any_of(listOf(t).begin(), listOf(t).end(), [&](const char* s) { return !strcasecmp(s, wanted.c_str()); }))
					ids.push_back(t.type);
			return putIDs(ids, size, out);
		}
	}
	return kAudioFileUnsupportedPropertyError;
}

OSStatus AudioFileGetGlobalInfoSize(AudioFilePropertyID id, UInt32 specifierSize, void* specifier, UInt32* size)
{
	return size ? globalInfo(id, specifierSize, specifier, size, nullptr) : OSStatus(kAudio_ParamError);
}

OSStatus AudioFileGetGlobalInfo(AudioFilePropertyID id, UInt32 specifierSize, void* specifier, UInt32* size, void* out)
{
	return size && out ? globalInfo(id, specifierSize, specifier, size, out) : OSStatus(kAudio_ParamError);
}
