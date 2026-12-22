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
#ifndef AT_AUDIO_FILE_OBJECT_H
#define AT_AUDIO_FILE_OBJECT_H
#include <AudioToolbox/AudioFile.h>
#include <map>
#include <mutex>
#include <string>
#include <vector>

// Big-endian and little-endian byte strings, for building headers.
struct Bytes : std::vector<uint8_t>
{
	Bytes& put(const void* p, size_t n) { insert(end(), (const uint8_t*) p, (const uint8_t*) p + n); return *this; }
	Bytes& big(uint64_t v, int n) { while (n--) push_back(v >> (8 * n)); return *this; }
	Bytes& little(uint64_t v, int n) { for (int i = 0; i < n; i++) push_back(v >> (8 * i)); return *this; }
	Bytes& zero(size_t n) { resize(size() + n); return *this; }
	Bytes& id(UInt32 v) { return big(v, 4); }
};
inline uint64_t big(const uint8_t* p, int n) { uint64_t v = 0; for (int i = 0; i < n; i++) v = v << 8 | p[i]; return v; }
inline uint64_t little(const uint8_t* p, int n) { uint64_t v = 0; for (int i = n; i--; ) v = v << 8 | p[i]; return v; }

// No header or metadata chunk is read whole beyond this size.
static const SInt64 kLargestTail = 256 << 20;

struct FilePacket
{
	SInt64 offset;		// from the start of the file
	SInt64 frame;		// of the packet's first frame
	UInt32 size, frames;
};

struct FileMarker
{
	double frame;
	std::string name;
	SInt32 id;
	UInt32 type;
};

struct OpaqueAudioFileID
{
	OpaqueAudioFileID() = default;
	~OpaqueAudioFileID();
	OpaqueAudioFileID(const OpaqueAudioFileID&) = delete;

	// Storage: a descriptor or the client's callbacks.
	int fd = -1;
	void* client = nullptr;
	AudioFile_ReadProc readProc = nullptr;
	AudioFile_WriteProc writeProc = nullptr;
	AudioFile_GetSizeProc getSize = nullptr;
	AudioFile_SetSizeProc setSize = nullptr;
	bool canRead = false, canWrite = false;

	SInt64 size() const;
	OSStatus truncate(SInt64 size);
	OSStatus read(SInt64 at, UInt32 n, void* to, UInt32* got) const;	// a short read is not an error
	OSStatus write(SInt64 at, const void* from, size_t n);
	OSStatus write(SInt64 at, const Bytes& b) { return write(at, b.data(), b.size()); }
	bool readAll(SInt64 at, size_t n, void* to) const;
	bool readBytes(SInt64 at, SInt64 n, std::vector<uint8_t>* to) const;

	struct Chunk { UInt32 id; SInt64 offset, size; };	// contents, without the chunk header
	struct Extra { UInt32 id; std::vector<uint8_t> bytes; };

	AudioFileTypeID type = 0;
	AudioStreamBasicDescription format = {};
	SInt64 dataOffset = 0, dataSize = 0;
	bool variable = false;								// packets are listed in the table
	std::vector<FilePacket> packets;
	std::vector<uint8_t> cookie, layout;				// layout is an AudioChannelLayout
	bool hasTable = false;
	AudioFilePacketTableInfo table = {};
	std::vector<Chunk> chunks;							// in the file, other than the sound data
	std::vector<Extra> extras;							// written after the sound data
	std::vector<FileMarker> markers;
	std::map<std::string, std::string> info;
	bool alignData = true, deferSizes = false, dirty = false;
	std::recursive_mutex lock;

	OSStatus open(AudioFileTypeID hint);				// recognizes and parses what is there
	OSStatus create(AudioFileTypeID type, const AudioStreamBasicDescription& f, bool align);
	OSStatus updateSizes();								// make the header describe the data so far
	SInt64 parseID3();									// fills `info`; returns where the audio starts
	OSStatus finish();									// and write everything that follows the data

	SInt64 packetCount() const;
	SInt64 frameCount() const;
	UInt32 maximumPacket() const;
	SInt64 packetForFrame(SInt64 frame, UInt32* offset) const;

private:
	OSStatus parseWAVE();
	OSStatus parseAIFF();
	OSStatus parseCAF();
	OSStatus parseNeXT();
	OSStatus parseMPEG4();
	OSStatus parseADTS(SInt64 at);
	OSStatus parseMPEG(SInt64 at);
	OSStatus parseFLAC();
	OSStatus finishMPEG4();
	Bytes waveFormat() const;
	Bytes cafPacketTable() const;
	void addPacket(SInt64 offset, UInt32 size, UInt32 frames);
	OSStatus moveTailToMemory();
	void setLayoutBitmap(UInt32 mask);
	UInt32 layoutBitmap() const;
};
typedef OpaqueAudioFileID File;

struct FileTypeInfo
{
	AudioFileTypeID type;
	const char* name;
	bool writable;
	std::vector<const char*> extensions, utis, mimeTypes;
	std::vector<UInt32> formats;
};
const std::vector<FileTypeInfo>& fileTypes();
// Every description the type can hold for a format (rate and channels left 0).
std::vector<AudioStreamBasicDescription> streamDescriptions(AudioFileTypeID type, UInt32 format);
bool canStore(AudioFileTypeID type, const AudioStreamBasicDescription& f);
#endif
