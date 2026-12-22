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
#include "Codec.h"
#include "PCM.h"
#include <algorithm>
#include <cmath>
#include <cstring>

// Containers: Microsoft WAVE and RF64 (EBU Tech 3306), AIFF/AIFC, Apple Core
// Audio Format, NeXT/Sun, MPEG-4 (ISO/IEC 14496-12, -14), ADTS (13818-7),
// MPEG-1/2 audio (11172-3) and FLAC (RFC 9639).

enum { kPage = 4096 };
static const UInt32 Packed = kAudioFormatFlagIsPacked, Signed = kAudioFormatFlagIsSignedInteger, Floating = kAudioFormatFlagIsFloat,
	BigEndian = kAudioFormatFlagIsBigEndian;

static AudioStreamBasicDescription linear(double rate, UInt32 flags, UInt32 channels, UInt32 bits)
{
	const UInt32 frame = (bits + 7) / 8 * channels;
	return { rate, kAudioFormatLinearPCM, flags | (bits % 8 ? kAudioFormatFlagIsAlignedHigh : Packed), frame, 1, frame, channels, bits, 0 };
}

static AudioStreamBasicDescription law(UInt32 id, double rate, UInt32 channels)
{
	return { rate, id, 0, channels, 1, channels, channels, 8, 0 };
}

const std::vector<FileTypeInfo>& fileTypes()
{
	static const std::vector<FileTypeInfo> types = {
		{ kAudioFileWAVEType, "WAVE", true, { "wav", "wave" }, { "com.microsoft.waveform-audio" }, { "audio/wav", "audio/wave", "audio/x-wav", "audio/vnd.wave" },
			{ kAudioFormatLinearPCM, kAudioFormatULaw, kAudioFormatALaw } },
		{ kAudioFileRF64Type, "RF64", true, { "wav" }, { "com.microsoft.waveform-audio" }, { "audio/wav" },
			{ kAudioFormatLinearPCM, kAudioFormatULaw, kAudioFormatALaw } },
		{ kAudioFileAIFFType, "AIFF", true, { "aiff", "aif" }, { "public.aiff-audio" }, { "audio/aiff", "audio/x-aiff" }, { kAudioFormatLinearPCM } },
		{ kAudioFileAIFCType, "AIFC", true, { "aifc", "aiff", "aif" }, { "public.aifc-audio" }, { "audio/aiff", "audio/x-aiff" },
			{ kAudioFormatLinearPCM, kAudioFormatULaw, kAudioFormatALaw, kAudioFormatAppleIMA4 } },
		{ kAudioFileCAFType, "CAF", true, { "caf" }, { "com.apple.coreaudio-format" }, { "audio/x-caf" },
			{ kAudioFormatLinearPCM, kAudioFormatULaw, kAudioFormatALaw, kAudioFormatAppleIMA4, kAudioFormatMPEG4AAC, kAudioFormatMPEG4AAC_HE,
				kAudioFormatAppleLossless, kAudioFormatMPEGLayer3, kAudioFormatFLAC, kAudioFormatOpus } },
		{ kAudioFileNextType, "NeXT/Sun", true, { "au", "snd" }, { "public.au-audio" }, { "audio/basic" }, { kAudioFormatLinearPCM, kAudioFormatULaw, kAudioFormatALaw } },
		{ kAudioFileM4AType, "Apple MPEG-4 Audio", true, { "m4a", "m4r" }, { "com.apple.m4a-audio" }, { "audio/x-m4a", "audio/m4a" }, { kAudioFormatMPEG4AAC, kAudioFormatMPEG4AAC_HE, kAudioFormatAppleLossless } },
		{ kAudioFileM4BType, "Apple MPEG-4 AudioBook", true, { "m4b" }, { "com.apple.protected-mpeg-4-audio-b" }, { "audio/x-m4b" }, { kAudioFormatMPEG4AAC, kAudioFormatAppleLossless } },
		{ kAudioFileMPEG4Type, "MPEG-4 Audio", true, { "mp4", "mpg4" }, { "public.mpeg-4-audio" }, { "audio/mp4", "video/mp4" }, { kAudioFormatMPEG4AAC, kAudioFormatMPEG4AAC_HE } },
		{ kAudioFileAAC_ADTSType, "AAC ADTS", true, { "aac", "adts" }, { "public.aac-audio" }, { "audio/aac", "audio/x-aac" }, { kAudioFormatMPEG4AAC } },
		{ kAudioFileMP3Type, "MPEG Layer 3", false, { "mp3", "mpga" }, { "public.mp3" }, { "audio/mpeg", "audio/mp3" }, { kAudioFormatMPEGLayer3 } },
		{ kAudioFileMP2Type, "MPEG Layer 2", false, { "mp2" }, { "public.mp2" }, { "audio/mpeg" }, { kAudioFormatMPEGLayer2 } },
		{ kAudioFileMP1Type, "MPEG Layer 1", false, { "mp1" }, { "public.mp1" }, { "audio/mpeg" }, { kAudioFormatMPEGLayer1 } },
		{ kAudioFileFLACType, "FLAC", true, { "flac" }, { "org.xiph.flac" }, { "audio/flac", "audio/x-flac" }, { kAudioFormatFLAC } },
	};
	return types;
}

static const FileTypeInfo* typeInfo(AudioFileTypeID type)
{
	for (const FileTypeInfo& t : fileTypes())
		if (t.type == type)
			return &t;
	return nullptr;
}

std::vector<AudioStreamBasicDescription> streamDescriptions(AudioFileTypeID type, UInt32 format)
{
	std::vector<AudioStreamBasicDescription> out;
	const FileTypeInfo* t = typeInfo(type);
	if (!t || std::find(t->formats.begin(), t->formats.end(), format) == t->formats.end())
		return out;
	if (format != kAudioFormatLinearPCM)
	{
		AudioStreamBasicDescription d = {};
		d.mFormatID = format;
		if (format == kAudioFormatULaw || format == kAudioFormatALaw)
			d.mBitsPerChannel = 8, d.mFramesPerPacket = 1;
		else if (const CodecInfo* c = codecForFormat(format))
			d.mFramesPerPacket = c->framesPerPacket;
		return { d };
	}
	const bool wave = type == kAudioFileWAVEType || type == kAudioFileRF64Type, caf = type == kAudioFileCAFType;
	for (UInt32 endian : { 0u, BigEndian })
	{
		if (endian ? wave : !(wave || caf || type == kAudioFileAIFCType))
			continue;
		for (UInt32 bits : { 8u, 16u, 24u, 32u })
			// AIFC spells little-endian only for 16 bits.
			if (type != kAudioFileAIFCType || endian || bits == 16)
				out.push_back(linear(0, endian | (wave && bits == 8 ? 0 : Signed), 0, bits));
		if (type != kAudioFileAIFFType && (type != kAudioFileAIFCType || endian))
			for (UInt32 bits : { 32u, 64u })
				out.push_back(linear(0, endian | Floating, 0, bits));
	}
	return out;
}

bool canStore(AudioFileTypeID type, const AudioStreamBasicDescription& f)
{
	const auto all = streamDescriptions(type, f.mFormatID);
	if (all.empty() || !std::isfinite(f.mSampleRate) || f.mSampleRate <= 0 || !f.mChannelsPerFrame || f.mChannelsPerFrame > 0xffff)
		return false;
	if (f.mFormatID != kAudioFormatLinearPCM)
		return true;
	const PCMFormat pcm(f);
	const UInt32 relevant = Floating | Signed | (f.mBitsPerChannel > 8 ? BigEndian : 0);
	return pcm.valid && pcm.interleaved && pcm.bytes * 8 == int(f.mBitsPerChannel) && !pcm.fraction
		&& std::any_of(all.begin(), all.end(), [&](const AudioStreamBasicDescription& d) {
			return d.mBitsPerChannel == f.mBitsPerChannel && (d.mFormatFlags & (relevant & ~(f.mFormatFlags & Floating ? Signed : 0))) == (f.mFormatFlags & (relevant & ~(f.mFormatFlags & Floating ? Signed : 0))); });
}

void File::addPacket(SInt64 offset, UInt32 size, UInt32 frames)
{
	packets.push_back({ offset, packets.empty() ? 0 : packets.back().frame + packets.back().frames, size, frames });
}

SInt64 File::packetCount() const
{
	return variable ? packets.size() : format.mBytesPerPacket ? dataSize / format.mBytesPerPacket : 0;
}

SInt64 File::frameCount() const
{
	if (hasTable)
		return table.mNumberValidFrames;
	return !variable ? packetCount() * format.mFramesPerPacket : packets.empty() ? 0 : packets.back().frame + packets.back().frames;
}

UInt32 File::maximumPacket() const
{
	UInt32 n = format.mBytesPerPacket;
	if (variable)
		for (const FilePacket& p : packets)
			n = std::max(n, p.size);
	return n;
}

SInt64 File::packetForFrame(SInt64 frame, UInt32* offset) const
{
	*offset = 0;
	if (frame < 0)
		return 0;
	if (!variable)
	{
		*offset = frame % format.mFramesPerPacket;
		return frame / format.mFramesPerPacket;
	}
	auto it = std::upper_bound(packets.begin(), packets.end(), frame, [](SInt64 f, const FilePacket& p) { return f < p.frame; });
	if (it == packets.begin())
		return 0;
	--it;
	*offset = frame - it->frame;
	return it - packets.begin();
}

void File::setLayoutBitmap(UInt32 mask)
{
	AudioChannelLayout l = {};
	l.mChannelLayoutTag = kAudioChannelLayoutTag_UseChannelBitmap;
	l.mChannelBitmap = mask;
	const auto* p = reinterpret_cast<const uint8_t*>(&l);
	layout.assign(p, p + offsetof(AudioChannelLayout, mChannelDescriptions));
}

UInt32 File::layoutBitmap() const
{
	if (layout.size() < offsetof(AudioChannelLayout, mChannelDescriptions))
		return 0;
	const auto* l = reinterpret_cast<const AudioChannelLayout*>(layout.data());
	switch (l->mChannelLayoutTag)
	{
		case kAudioChannelLayoutTag_UseChannelBitmap: return l->mChannelBitmap;
		case kAudioChannelLayoutTag_Mono: return 0x4;
		case kAudioChannelLayoutTag_Stereo: case kAudioChannelLayoutTag_StereoHeadphones: return 0x3;
		case kAudioChannelLayoutTag_Quadraphonic: return 0x33;
		case kAudioChannelLayoutTag_MPEG_3_0_A: return 0x7;
		case kAudioChannelLayoutTag_MPEG_5_0_A: return 0x37;
		case kAudioChannelLayoutTag_MPEG_5_1_A: return 0x3f;
		case kAudioChannelLayoutTag_MPEG_7_1_A: return 0xff;
		default: return 0;
	}
}

// ---------------------------------------------------------------- reading

OSStatus File::open(AudioFileTypeID hint)
{
	uint8_t head[12] = {};
	UInt32 got = 0;
	if (const OSStatus err = read(0, sizeof head, head, &got))
		return err;
	if (got < 4)
		return kAudioFileInvalidFileError;
	const UInt32 magic = big(head, 4), form = big(head + 8, 4);
	OSStatus status = kAudioFileUnsupportedFileTypeError;
	if ((magic == 'RIFF' || magic == 'RF64' || magic == 'BW64') && form == 'WAVE')
		status = parseWAVE();
	else if (magic == 'FORM' && (form == 'AIFF' || form == 'AIFC'))
		status = parseAIFF();
	else if (magic == 'caff')
		status = parseCAF();
	else if (magic == '.snd')
		status = parseNeXT();
	else if (big(head + 4, 4) == 'ftyp')
		status = parseMPEG4();
	else if (magic == 'fLaC')
		status = parseFLAC();
	else
	{
		const SInt64 at = parseID3();
		status = parseADTS(at);
		if (status)
			status = parseMPEG(at);
	}
	if (status)
		return status;
	if (canWrite)
	{
		if (!typeInfo(type)->writable || variable)
			return kAudioFilePermissionsError;	// only fixed-size packets can be edited in place
		return moveTailToMemory();
	}
	return noErr;
}

// What follows the sound data moves when the data grows, so hold it in memory.
OSStatus File::moveTailToMemory()
{
	const SInt64 end = dataOffset + dataSize;
	for (auto it = chunks.begin(); it != chunks.end(); )
	{
		if (it->offset < end)
		{
			++it;
			continue;
		}
		std::vector<uint8_t> bytes;
		if (!readBytes(it->offset, it->size, &bytes))
			return kAudioFileNotOptimizedError;
		extras.push_back({ it->id, std::move(bytes) });
		it = chunks.erase(it);
	}
	return noErr;
}

static std::string text(const uint8_t* p, size_t n)
{
	while (n && (!p[n - 1] || p[n - 1] == ' '))
		n--;
	return { reinterpret_cast<const char*>(p), n };
}

OSStatus File::parseWAVE()
{
	uint8_t h[12];
	if (!readAll(0, 12, h))
		return kAudioFileInvalidFileError;
	const bool large = big(h, 4) != 'RIFF';
	type = large ? kAudioFileRF64Type : kAudioFileWAVEType;
	const SInt64 end = size();
	SInt64 largeData = -1;
	bool haveFormat = false, haveData = false;
	for (SInt64 at = 12; at + 8 <= end; )
	{
		if (!readAll(at, 8, h))
			break;
		const UInt32 id = big(h, 4);
		SInt64 n = little(h + 4, 4);
		at += 8;
		if (id == 'data')
		{
			if (large && n == 0xffffffff && largeData >= 0)
				n = largeData;
			dataOffset = at;
			dataSize = std::min(n, end - at);
			haveData = true;
		}
		else
		{
			n = std::min(n, end - at);
			chunks.push_back({ id, at, n });
		}
		std::vector<uint8_t> c;
		if (id == 'ds64' && readBytes(at, std::min<SInt64>(n, 28), &c) && c.size() >= 16)
			largeData = little(&c[8], 8);
		else if (id == 'fmt ')
		{
			if (n < 16 || !readBytes(at, std::min<SInt64>(n, 40), &c))
				return kAudioFileInvalidFileError;
			UInt32 tag = little(&c[0], 2);
			const UInt32 channels = little(&c[2], 2), block = little(&c[12], 2), rate = little(&c[4], 4);
			UInt32 bits = little(&c[14], 2);
			if (tag == 0xfffe && c.size() >= 40)
			{
				tag = little(&c[24], 2);
				if (const UInt32 mask = little(&c[20], 4))
					setLayoutBitmap(mask);
			}
			if (!channels || !rate)
				return kAudioFileInvalidFileError;
			if (tag == 1 || tag == 3)
			{
				if (!block || block % channels || !bits || bits > block / channels * 8 || (tag == 3 && bits != 32 && bits != 64) || (tag == 1 && bits > 32))
					return kAudioFileUnsupportedDataFormatError;
				format = linear(rate, tag == 3 ? Floating : bits > 8 ? Signed : 0, channels, bits);
				if (format.mBytesPerFrame != block)
				{
					format.mBytesPerFrame = format.mBytesPerPacket = block;
					format.mFormatFlags = (format.mFormatFlags & ~Packed) | kAudioFormatFlagIsAlignedHigh;
				}
			}
			else if (tag == 6 || tag == 7)
				format = law(tag == 6 ? kAudioFormatALaw : kAudioFormatULaw, rate, channels);
			else
				return kAudioFileUnsupportedDataFormatError;
			haveFormat = true;
		}
		else if (id == 'cue ' && n >= 4 && readBytes(at, n, &c))
		{
			for (size_t i = 0, count = little(&c[0], 4); i < count && 4 + (i + 1) * 24 <= c.size(); i++)
				markers.push_back({ double(little(&c[4 + i * 24 + 20], 4)), {}, SInt32(little(&c[4 + i * 24], 4)), kAudioFileMarkerType_Generic });
		}
		else if (id == 'LIST' && n >= 4 && n < kLargestTail && readBytes(at, n, &c))
		{
			const UInt32 kind = big(&c[0], 4);
			for (size_t p = 4; p + 8 <= c.size(); )
			{
				const UInt32 sub = big(&c[p], 4);
				const size_t m = std::min<size_t>(little(&c[p + 4], 4), c.size() - p - 8);
				const uint8_t* q = c.data() + p + 8;
				if (kind == 'adtl' && sub == 'labl' && m > 4)
				{
					for (FileMarker& k : markers)
						if (k.id == SInt32(little(q, 4)))
							k.name = text(q + 4, m - 4);
				}
				else if (kind == 'INFO')
				{
					static const struct { UInt32 id; const char* key; } keys[] = { { 'INAM', kAFInfoDictionary_Title }, { 'IART', kAFInfoDictionary_Artist },
						{ 'IPRD', kAFInfoDictionary_Album }, { 'ICMT', kAFInfoDictionary_Comments }, { 'ICOP', kAFInfoDictionary_Copyright }, { 'IGNR', kAFInfoDictionary_Genre },
						{ 'ICRD', kAFInfoDictionary_RecordedDate }, { 'ISFT', kAFInfoDictionary_EncodingApplication }, { 'ITRK', kAFInfoDictionary_TrackNumber } };
					for (const auto& k : keys)
						if (k.id == sub)
							info[k.key] = text(q, m);
				}
				p += 8 + m + (m & 1);
			}
		}
		at += n + (n & 1);
	}
	if (!haveFormat || !haveData)
		return kAudioFileInvalidFileError;
	dataSize -= dataSize % format.mBytesPerFrame;
	return noErr;
}

static double extended(const uint8_t* p)
{
	const int exponent = (p[0] & 0x7f) << 8 | p[1];
	return std::ldexp(double(big(p + 2, 8)), exponent - 16383 - 63) * (p[0] & 0x80 ? -1 : 1);
}

static void putExtended(Bytes& b, double v)
{
	int exponent;
	const double m = std::frexp(v, &exponent);
	b.big(exponent - 1 + 16383, 2).big(uint64_t(std::ldexp(m, 64)), 8);
}

static bool layoutFromBig(const std::vector<uint8_t>& c, std::vector<uint8_t>* layout)
{
	if (c.size() < 12)
		return false;
	const size_t count = std::min<size_t>(big(&c[8], 4), (c.size() - 12) / 20);
	layout->clear();
	Bytes b;
	for (size_t i = 0; i < 12; i += 4)
		b.little(i == 8 ? count : big(&c[i], 4), 4);
	for (size_t i = 0; i < count * 5; i++)
		b.little(big(&c[12 + i * 4], 4), 4);
	*layout = b;
	return true;
}

static Bytes layoutToBig(const std::vector<uint8_t>& l)
{
	Bytes b;
	for (size_t i = 0; i + 4 <= l.size(); i += 4)
		b.big(little(&l[i], 4), 4);
	return b;
}

OSStatus File::parseAIFF()
{
	uint8_t h[12];
	if (!readAll(0, 12, h))
		return kAudioFileInvalidFileError;
	const bool compressed = big(h + 8, 4) == 'AIFC';
	type = compressed ? kAudioFileAIFCType : kAudioFileAIFFType;
	const SInt64 end = size();
	bool haveFormat = false, haveData = false;
	for (SInt64 at = 12; at + 8 <= end; )
	{
		if (!readAll(at, 8, h))
			break;
		const UInt32 id = big(h, 4);
		SInt64 n = big(h + 4, 4);
		at += 8;
		std::vector<uint8_t> c;
		if (id == 'SSND')
		{
			if (!readAll(at, 8, h))
				return kAudioFileInvalidFileError;
			dataOffset = at + 8 + big(h, 4);
			dataSize = std::max<SInt64>(0, std::min(n - 8 - SInt64(big(h, 4)), end - dataOffset));
			haveData = true;
		}
		else
		{
			n = std::min(n, end - at);
			chunks.push_back({ id, at, n });
		}
		if (id == 'COMM')
		{
			if (n < 18 || !readBytes(at, n, &c))
				return kAudioFileInvalidFileError;
			const UInt32 channels = big(&c[0], 2), bits = big(&c[6], 2), kind = compressed && n >= 22 ? big(&c[18], 4) : 'NONE';
			const double rate = extended(&c[8]);
			if (!channels || !(rate > 0) || !std::isfinite(rate))
				return kAudioFileInvalidFileError;
			switch (kind)
			{
				case 'NONE': case 'twos': case 'in24': case 'in32': case 'sowt':
					if (!bits || bits > 32)
						return kAudioFileUnsupportedDataFormatError;
					format = linear(rate, (kind == 'sowt' ? 0 : BigEndian) | Signed, channels, bits);
					break;
				case 'fl32': case 'FL32': format = linear(rate, BigEndian | Floating, channels, 32); break;
				case 'fl64': case 'FL64': format = linear(rate, BigEndian | Floating, channels, 64); break;
				case 'ulaw': case 'ULAW': format = law(kAudioFormatULaw, rate, channels); break;
				case 'alaw': case 'ALAW': format = law(kAudioFormatALaw, rate, channels); break;
				case 'ima4': format = { rate, kAudioFormatAppleIMA4, 0, 34 * channels, 64, 0, channels, 0, 0 }; break;
				default: return kAudioFileUnsupportedDataFormatError;
			}
			haveFormat = true;
		}
		else if (id == 'MARK' && n >= 2 && readBytes(at, n, &c))
		{
			size_t p = 2;
			for (UInt32 i = big(&c[0], 2); i-- && p + 7 <= c.size(); )
			{
				const size_t length = c[p + 6];
				if (p + 7 + length > c.size())
					break;
				markers.push_back({ double(big(&c[p + 2], 4)), text(&c[p] + 7, length), SInt32(big(&c[p], 2)), kAudioFileMarkerType_Generic });
				p += 7 + length + !(length & 1);
			}
		}
		else if (id == 'CHAN' && readBytes(at, n, &c))
			layoutFromBig(c, &layout);
		else if ((id == 'NAME' || id == 'AUTH' || id == '(c) ' || id == 'ANNO') && n < 65536 && readBytes(at, n, &c))
			info[id == 'NAME' ? kAFInfoDictionary_Title : id == 'AUTH' ? kAFInfoDictionary_Artist : id == 'ANNO' ? kAFInfoDictionary_Comments : kAFInfoDictionary_Copyright] = text(c.data(), n);
		at += n + (n & 1);
	}
	if (!haveFormat)
		return kAudioFileInvalidFileError;
	if (!haveData)
		dataOffset = end;		// legal when there are no frames
	dataSize -= dataSize % format.mBytesPerPacket;
	return noErr;
}

static bool readVariable(const std::vector<uint8_t>& c, size_t* p, uint64_t* v)
{
	*v = 0;
	for (int i = 0; i < 9 && *p < c.size(); i++)
	{
		const uint8_t b = c[(*p)++];
		*v = *v << 7 | (b & 0x7f);
		if (!(b & 0x80))
			return true;
	}
	return false;
}

static void putVariable(Bytes& b, uint64_t v)
{
	int digits = 1;
	while (v >> (7 * digits))
		digits++;
	while (digits--)
		b.push_back((v >> (7 * digits) & 0x7f) | (digits ? 0x80 : 0));
}

OSStatus File::parseCAF()
{
	type = kAudioFileCAFType;
	const SInt64 end = size();
	std::vector<uint8_t> pakt, strings, marks;
	bool haveData = false;
	uint8_t h[32];
	for (SInt64 at = 8; at + 12 <= end; )
	{
		if (!readAll(at, 12, h))
			break;
		const UInt32 id = big(h, 4);
		SInt64 n = big(h + 4, 8);
		at += 12;
		if (id == 'data')
		{
			if (n < 0 || n > end - at)
				n = end - at;		// unknown or stale: it runs to the end
			if (n < 4)
				return kAudioFileInvalidFileError;
			dataOffset = at + 4;
			dataSize = n - 4;
			haveData = true;
			at += n;
			continue;
		}
		if (n < 0)
			return kAudioFileInvalidChunkError;
		n = std::min(n, end - at);
		chunks.push_back({ id, at, n });
		std::vector<uint8_t> c;
		if (id == 'desc')
		{
			if (n < 32 || !readAll(at, 32, h))
				return kAudioFileInvalidFileError;
			const uint64_t rate = big(h, 8);
			memcpy(&format.mSampleRate, &rate, 8);
			format.mFormatID = big(h + 8, 4);
			format.mFormatFlags = big(h + 12, 4);
			format.mBytesPerPacket = big(h + 16, 4);
			format.mFramesPerPacket = big(h + 20, 4);
			format.mChannelsPerFrame = big(h + 24, 4);
			format.mBitsPerChannel = big(h + 28, 4);
			if (!(format.mSampleRate > 0) || !std::isfinite(format.mSampleRate) || !format.mChannelsPerFrame)
				return kAudioFileInvalidFileError;
			if (format.mFormatID == kAudioFormatLinearPCM)
			{
				const UInt32 flags = format.mFormatFlags, perSample = format.mBytesPerPacket / format.mChannelsPerFrame;
				if (!perSample || format.mBytesPerPacket % format.mChannelsPerFrame)
					return kAudioFileInvalidFileError;
				format.mFormatFlags = (flags & 1 ? Floating : Signed) | (flags & 2 ? 0 : BigEndian)
					| (perSample * 8 == format.mBitsPerChannel ? Packed : kAudioFormatFlagIsAlignedHigh);
				format.mBytesPerFrame = format.mBytesPerPacket;
				format.mFramesPerPacket = 1;
				if (!PCMFormat(format).valid)
					return kAudioFileUnsupportedDataFormatError;
			}
			else if (format.mFramesPerPacket == 1)
				format.mBytesPerFrame = format.mBytesPerPacket;
		}
		else if (id == 'pakt')
			readBytes(at, n, &pakt);
		else if (id == 'kuki')
			readBytes(at, n, &cookie);
		else if (id == 'chan' && readBytes(at, n, &c))
			layoutFromBig(c, &layout);
		else if (id == 'strg')
			readBytes(at, n, &strings);
		else if (id == 'mark')
			readBytes(at, n, &marks);
		else if (id == 'info' && n >= 4 && n < kLargestTail && readBytes(at, n, &c))
		{
			c.push_back(0);
			for (size_t p = 4; p + 1 < c.size(); )
			{
				const std::string key = reinterpret_cast<const char*>(&c[p]);
				p += key.size() + 1;
				if (p >= c.size())
					break;
				info[key] = reinterpret_cast<const char*>(&c[p]);
				p += info[key].size() + 1;
			}
		}
		at += n;
	}
	if (!haveData || !format.mFormatID)
		return kAudioFileInvalidFileError;

	if (marks.size() >= 8)
		for (size_t i = 0, count = big(&marks[4], 4); i < count && 8 + (i + 1) * 28 <= marks.size(); i++)
		{
			const uint8_t* m = &marks[8 + i * 28];
			const uint64_t raw = big(m + 4, 8);
			FileMarker k = { 0, {}, SInt32(big(m + 12, 4)), UInt32(big(m, 4)) };
			memcpy(&k.frame, &raw, 8);
			// Names are in the strings chunk, by the marker's number.
			if (strings.size() >= 4)
			{
				const size_t entries = big(&strings[0], 4), base = 4 + entries * 12;
				for (size_t s = 0; s < entries && base <= strings.size(); s++)
				{
					const uint8_t* e = &strings[4 + s * 12];
					const uint64_t offset = big(e + 4, 8);
					if (SInt32(big(e, 4)) == k.id && offset < strings.size() - base)
						k.name.assign(reinterpret_cast<const char*>(&strings[base + offset]), strnlen(reinterpret_cast<const char*>(&strings[base + offset]), strings.size() - base - offset));
				}
			}
			markers.push_back(k);
		}
	if (pakt.size() >= 24)
	{
		table = { SInt64(big(&pakt[8], 8)), SInt32(big(&pakt[16], 4)), SInt32(big(&pakt[20], 4)) };
		hasTable = true;
	}
	variable = !format.mBytesPerPacket || !format.mFramesPerPacket;
	if (variable)
	{
		if (pakt.size() < 24)
			return kAudioFileInvalidFileError;
		SInt64 offset = 0;
		size_t p = 24;
		for (SInt64 i = big(&pakt[0], 8); i-- > 0; )
		{
			uint64_t bytes = format.mBytesPerPacket, frames = format.mFramesPerPacket;
			if ((!format.mBytesPerPacket && !readVariable(pakt, &p, &bytes)) || (!format.mFramesPerPacket && !readVariable(pakt, &p, &frames)))
				return kAudioFileInvalidFileError;
			if (bytes > uint64_t(dataSize - offset))
				break;			// the recording was cut short; keep what is whole
			addPacket(dataOffset + offset, bytes, frames);
			offset += bytes;
		}
	}
	else
		dataSize -= dataSize % format.mBytesPerPacket;
	return noErr;
}

OSStatus File::parseNeXT()
{
	uint8_t h[24];
	if (!readAll(0, 24, h))
		return kAudioFileInvalidFileError;
	type = kAudioFileNextType;
	const UInt32 rate = big(h + 16, 4), channels = big(h + 20, 4), n = big(h + 8, 4);
	if (!rate || !channels || channels > 0xffff)
		return kAudioFileInvalidFileError;
	switch (big(h + 12, 4))
	{
		case 1: format = law(kAudioFormatULaw, rate, channels); break;
		case 2: case 3: case 4: case 5: format = linear(rate, BigEndian | Signed, channels, (big(h + 12, 4) - 1) * 8); break;
		case 6: format = linear(rate, BigEndian | Floating, channels, 32); break;
		case 7: format = linear(rate, BigEndian | Floating, channels, 64); break;
		case 27: format = law(kAudioFormatALaw, rate, channels); break;
		default: return kAudioFileUnsupportedDataFormatError;
	}
	dataOffset = big(h + 4, 4);
	if (dataOffset < 24 || dataOffset > size())
		return kAudioFileInvalidFileError;
	dataSize = std::min<SInt64>(n == 0xffffffff ? SInt64(1) << 62 : n, size() - dataOffset);
	dataSize -= dataSize % format.mBytesPerFrame;
	return noErr;
}

static std::string utf8FromUTF16(const uint8_t* p, size_t n, bool bigEndian)
{
	CFStringRef s = CFStringCreateWithBytes(nullptr, p, n & ~size_t(1), bigEndian ? kCFStringEncodingUTF16BE : kCFStringEncodingUTF16LE, false);
	if (!s)
		return {};
	std::string out(CFStringGetMaximumSizeForEncoding(CFStringGetLength(s), kCFStringEncodingUTF8) + 1, 0);
	CFStringGetCString(s, &out[0], out.size(), kCFStringEncodingUTF8);
	CFRelease(s);
	out.resize(strlen(out.c_str()));
	return out;
}

// Returns where the audio starts, after an ID3v2 tag if there is one.
SInt64 File::parseID3()
{
	uint8_t h[10];
	if (!readAll(0, 10, h) || memcmp(h, "ID3", 3))
		return 0;
	const auto safe = [](const uint8_t* p) { return SInt64(p[0] & 0x7f) << 21 | (p[1] & 0x7f) << 14 | (p[2] & 0x7f) << 7 | (p[3] & 0x7f); };
	const SInt64 length = safe(h + 6), after = 10 + length + (h[5] & 0x10 ? 10 : 0);
	std::vector<uint8_t> c;
	if (h[3] < 3 || length > kLargestTail || !readBytes(10, std::min(length, size() - 10), &c))
		return after;
	size_t p = 0;
	if (h[5] & 0x40 && c.size() >= 4)
		p = h[3] == 3 ? big(&c[0], 4) + 4 : safe(&c[0]);
	while (p + 10 <= c.size() && c[p])
	{
		const UInt32 id = big(&c[p], 4);
		const size_t n = h[3] == 3 ? big(&c[p + 4], 4) : safe(&c[p + 4]);
		p += 10;
		if (n > c.size() - p)
			break;
		static const struct { UInt32 id; const char* key; } keys[] = { { 'TIT2', kAFInfoDictionary_Title }, { 'TPE1', kAFInfoDictionary_Artist }, { 'TALB', kAFInfoDictionary_Album },
			{ 'TCOM', kAFInfoDictionary_Composer }, { 'TCON', kAFInfoDictionary_Genre }, { 'TRCK', kAFInfoDictionary_TrackNumber }, { 'TYER', kAFInfoDictionary_Year },
			{ 'TDRC', kAFInfoDictionary_Year }, { 'TBPM', kAFInfoDictionary_Tempo }, { 'TKEY', kAFInfoDictionary_KeySignature }, { 'TCOP', kAFInfoDictionary_Copyright },
			{ 'TSRC', kAFInfoDictionary_ISRC }, { 'TSSE', kAFInfoDictionary_EncodingApplication } };
		for (const auto& k : keys)
			if (k.id == id && n > 1)
			{
				const uint8_t* q = &c[p];
				if (q[0] == 0)
				{
					CFStringRef s = CFStringCreateWithBytes(nullptr, q + 1, n - 1, kCFStringEncodingISOLatin1, false);
					char out[1024];
					if (s && CFStringGetCString(s, out, sizeof out, kCFStringEncodingUTF8))
						info[k.key] = out;
					if (s)
						CFRelease(s);
				}
				else if (q[0] == 3)
					info[k.key] = text(q + 1, n - 1);
				else if (q[0] == 1 && n >= 3)
					info[k.key] = utf8FromUTF16(q + 3, n - 3, q[1] == 0xfe);
				else if (q[0] == 2)
					info[k.key] = utf8FromUTF16(q + 1, n - 1, true);
			}
		p += n;
	}
	return after;
}

static const UInt32 kAACRates[] = { 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350 };

OSStatus File::parseADTS(SInt64 at)
{
	const SInt64 end = size(), start = at;
	uint8_t h[7];
	while (at + 7 <= end && readAll(at, 7, h))
	{
		const UInt32 rate = h[2] >> 2 & 15, channels = (h[2] & 1) << 2 | h[3] >> 6, length = (h[3] & 3) << 11 | h[4] << 3 | h[5] >> 5, header = h[1] & 1 ? 7 : 9;
		if (h[0] != 0xff || (h[1] & 0xf6) != 0xf0 || rate >= 13 || length <= header || at + length > end)
			break;
		if (packets.empty())
		{
			const uint8_t object = (h[2] >> 6) + 1;
			format = { double(kAACRates[rate]), kAudioFormatMPEG4AAC, object, 0, 1024, 0, channels == 7 ? 8u : channels ? channels : 2u, 0, 0 };
			const uint8_t config[2] = { uint8_t(object << 3 | rate >> 1), uint8_t(rate << 7 | channels << 3) };
			cookie.resize(esdsFromConfig(config, 2, 0, nullptr, 0));
			esdsFromConfig(config, 2, 0, cookie.data(), cookie.size());
		}
		addPacket(at + header, length - header, 1024 * ((h[6] & 3) + 1));
		at += length;
	}
	if (packets.empty() || (packets.size() == 1 && at + 7 <= end))
	{
		packets.clear();
		cookie.clear();
		return kAudioFileUnsupportedFileTypeError;
	}
	type = kAudioFileAAC_ADTSType;
	variable = true;
	dataOffset = start;
	dataSize = at - start;
	return noErr;
}

struct MPEGHeader { UInt32 layer, rate, channels, length, frames, sideInfo; };
static bool parseMPEGHeader(const uint8_t* h, MPEGHeader* m)
{
	static const UInt16 rates[2][3][15] = {
		{ { 0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448 }, { 0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384 },
			{ 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 } },
		{ { 0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256 }, { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 },
			{ 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 } } };
	static const UInt32 sampleRates[] = { 44100, 48000, 32000 };
	const int version = h[1] >> 3 & 3, layer = 4 - (h[1] >> 1 & 3), bitrate = h[2] >> 4, rate = h[2] >> 2 & 3, padding = h[2] >> 1 & 1;
	if (h[0] != 0xff || (h[1] & 0xe0) != 0xe0 || version == 1 || layer == 4 || !bitrate || bitrate == 15 || rate == 3)
		return false;
	const bool low = version != 3;
	m->layer = layer;
	m->rate = sampleRates[rate] >> (version == 3 ? 0 : version == 2 ? 1 : 2);
	m->channels = h[3] >> 6 == 3 ? 1 : 2;
	m->frames = layer == 1 ? 384 : layer == 3 && low ? 576 : 1152;
	const UInt32 bits = rates[low][layer - 1][bitrate] * 1000;
	m->length = layer == 1 ? (12 * bits / m->rate + padding) * 4 : m->frames / 8 * bits / m->rate + padding;
	m->sideInfo = low ? (m->channels == 1 ? 9 : 17) : (m->channels == 1 ? 17 : 32);
	return true;
}

OSStatus File::parseMPEG(SInt64 at)
{
	const SInt64 end = size(), searchEnd = std::min(end, at + 65536);
	uint8_t h[4];
	MPEGHeader m, next;
	// Two consecutive agreeing headers are needed to trust the sync word.
	for (; ; at++)
	{
		if (at + 4 > searchEnd || !readAll(at, 4, h))
			return kAudioFileUnsupportedFileTypeError;
		if (parseMPEGHeader(h, &m) && (at + m.length == end || (readAll(at + m.length, 4, h) && parseMPEGHeader(h, &next) && next.layer == m.layer && next.rate == m.rate)))
			break;
	}
	dataOffset = at;
	static const UInt32 types[] = { kAudioFileMP1Type, kAudioFileMP2Type, kAudioFileMP3Type }, ids[] = { kAudioFormatMPEGLayer1, kAudioFormatMPEGLayer2, kAudioFormatMPEGLayer3 };
	type = types[m.layer - 1];
	format = { double(m.rate), ids[m.layer - 1], 0, 0, m.frames, 0, m.channels, 0, 0 };
	variable = true;
	bool first = true;
	while (at + 4 <= end && readAll(at, 4, h) && parseMPEGHeader(h, &next) && next.layer == m.layer && at + next.length <= end)
	{
		uint8_t tag[160];
		if (first && next.length >= 4 + next.sideInfo + sizeof tag && readAll(at + 4 + next.sideInfo, sizeof tag, tag) && (!memcmp(tag, "Xing", 4) || !memcmp(tag, "Info", 4)))
		{
			// Not audio. Its LAME extension says how much silence was added.
			const UInt32 flags = big(tag + 4, 4);
			size_t p = 8 + (flags & 1 ? 4 : 0) + (flags & 2 ? 4 : 0) + (flags & 4 ? 100 : 0) + (flags & 8 ? 4 : 0);
			if (p + 24 <= sizeof tag && tag[p])
			{
				table.mPrimingFrames = (tag[p + 21] << 4 | tag[p + 22] >> 4) + 529;	// plus the decoder's own delay
				table.mRemainderFrames = std::max(0, ((tag[p + 22] & 15) << 8 | tag[p + 23]) - 529);
				hasTable = table.mPrimingFrames > 529;
			}
		}
		else
			addPacket(at, next.length, next.frames);
		first = false;
		at += next.length;
	}
	dataSize = at - dataOffset;
	if (packets.empty())
		return kAudioFileUnsupportedFileTypeError;
	if (hasTable)
		table.mNumberValidFrames = std::max<SInt64>(0, packets.back().frame + packets.back().frames - table.mPrimingFrames - table.mRemainderFrames);
	return noErr;
}

static uint8_t crc8(const uint8_t* p, size_t n)
{
	uint8_t c = 0;
	while (n--)
	{
		c ^= *p++;
		for (int i = 0; i < 8; i++)
			c = c << 1 ^ (c & 0x80 ? 7 : 0);
	}
	return c;
}

// The length of a FLAC frame header at p, or 0. The CRC makes a false match rare.
static size_t flacHeader(const uint8_t* p, size_t n, UInt32* frames)
{
	if (n < 16 || p[0] != 0xff || (p[1] & 0xfe) != 0xf8 || !(p[2] >> 4) || (p[2] & 15) == 15 || p[3] >> 4 > 10 || p[3] & 1)
		return 0;
	size_t at = 4;
	const int extra = p[4] < 0x80 ? 0 : p[4] >= 0xfe ? 6 : p[4] >= 0xfc ? 5 : p[4] >= 0xf8 ? 4 : p[4] >= 0xf0 ? 3 : p[4] >= 0xe0 ? 2 : p[4] >= 0xc0 ? 1 : -1;
	if (extra < 0)
		return 0;
	at += 1 + extra;
	const int block = p[2] >> 4, rate = p[2] & 15;
	*frames = block == 1 ? 192 : block < 6 ? 576 << (block - 2) : block == 6 ? p[at] + 1 : block == 7 ? (p[at] << 8 | p[at + 1]) + 1 : 256 << (block - 8);
	at += (block == 6 ? 1 : block == 7 ? 2 : 0) + (rate == 12 ? 1 : rate > 12 ? 2 : 0);
	return crc8(p, at) == p[at] ? at + 1 : 0;
}

OSStatus File::parseFLAC()
{
	SInt64 at = 4;
	uint8_t h[4];
	bool last = false;
	while (!last)
	{
		if (!readAll(at, 4, h))
			return kAudioFileInvalidFileError;
		last = h[0] & 0x80;
		const UInt32 length = big(h + 1, 3);
		std::vector<uint8_t> c;
		if (!(h[0] & 0x7f))
		{
			if (length < 34 || !readBytes(at + 4, 34, &c))
				return kAudioFileInvalidFileError;
			cookie = c;
		}
		else if ((h[0] & 0x7f) == 4 && readBytes(at + 4, length, &c) && c.size() >= 8)
		{
			size_t p = 4 + size_t(little(&c[0], 4)) + 4;
			while (p + 4 <= c.size())
			{
				const size_t n = little(&c[p], 4);
				p += 4;
				if (n > c.size() - p)
					break;
				const std::string s(reinterpret_cast<const char*>(&c[p]), n);
				const size_t equals = s.find('=');
				static const struct { const char *id, *key; } keys[] = { { "TITLE", kAFInfoDictionary_Title }, { "ARTIST", kAFInfoDictionary_Artist }, { "ALBUM", kAFInfoDictionary_Album },
					{ "GENRE", kAFInfoDictionary_Genre }, { "DATE", kAFInfoDictionary_Year }, { "TRACKNUMBER", kAFInfoDictionary_TrackNumber }, { "COMPOSER", kAFInfoDictionary_Composer } };
				for (const auto& k : keys)
					if (equals != s.npos && !strcasecmp(s.substr(0, equals).c_str(), k.id))
						info[k.key] = s.substr(equals + 1);
				p += n;
			}
		}
		at += 4 + length;
	}
	if (cookie.size() < 34)
		return kAudioFileInvalidFileError;
	type = kAudioFileFLACType;
	const UInt32 rate = big(&cookie[10], 3) >> 4, block = big(&cookie[2], 2), smallest = big(&cookie[0], 2);
	const UInt32 bits = ((cookie[12] & 1) << 4 | cookie[13] >> 4) + 1;
	format = { double(rate), kAudioFormatFLAC, bits <= 16 ? 1u : bits <= 20 ? 2u : bits <= 24 ? 3u : 4u, 0, block == smallest ? block : 0, 0, UInt32(cookie[12] >> 1 & 7) + 1, 0, 0 };
	const SInt64 total = big(&cookie[13], 5) & 0xfffffffffull;
	dataOffset = at;
	variable = true;

	const SInt64 end = size();
	std::vector<uint8_t> buffer(1 << 20);
	SInt64 start = -1;
	UInt32 startFrames = 0;
	while (at < end)
	{
		UInt32 got = 0;
		if (read(at, buffer.size(), buffer.data(), &got) || !got)
			break;
		const bool finalBlock = at + got >= end;
		const size_t usable = finalBlock ? got : got - 16;
		for (size_t i = 0; i < usable; i++)
		{
			UInt32 frames;
			if (buffer[i] == 0xff && flacHeader(&buffer[i], got - i, &frames))
			{
				if (start >= 0)
					addPacket(start, at + i - start, startFrames);
				start = at + i;
				startFrames = frames;
				i += 15;
			}
		}
		at += usable;
	}
	if (start >= 0)
		addPacket(start, end - start, startFrames);
	dataSize = end - dataOffset;
	if (total)
	{
		const SInt64 stored = packets.empty() ? 0 : packets.back().frame + packets.back().frames;
		table = { std::min(total, stored), 0, SInt32(std::max<SInt64>(0, stored - total)) };
		hasTable = true;
	}
	return noErr;
}

// Visits the boxes in [at, end) of a buffer.
template <typename F> static void boxes(const std::vector<uint8_t>& b, size_t at, size_t end, F visit)
{
	while (at + 8 <= end)
	{
		uint64_t n = big(&b[at], 4);
		size_t header = 8;
		if (n == 1 && at + 16 <= end)
			n = big(&b[at + 8], 8), header = 16;
		else if (!n)
			n = end - at;
		if (n < header || n > end - at)
			return;
		visit(UInt32(big(&b[at + 4], 4)), at + header, at + size_t(n));
		at += n;
	}
}

OSStatus File::parseMPEG4()
{
	const SInt64 end = size();
	uint8_t h[16];
	std::vector<uint8_t> m;
	UInt32 brand = 0;
	for (SInt64 at = 0; at + 8 <= end && readAll(at, 8, h); )
	{
		SInt64 n = big(h, 4), header = 8;
		const UInt32 id = big(h + 4, 4);
		if (n == 1 && readAll(at + 8, 8, h + 8))
			n = big(h + 8, 8), header = 16;
		else if (!n)
			n = end - at;
		if (n < header || n > end - at)
			break;
		if (id == 'ftyp' && readAll(at + header, 4, h))
			brand = big(h, 4);
		else if (id == 'mdat' && !dataOffset)
			dataOffset = at + header, dataSize = n - header;
		else if (id == 'moov' && n < kLargestTail)
			readBytes(at + header, n - header, &m);
		at += n;
	}
	if (m.empty())
		return kAudioFileInvalidFileError;
	type = brand == 'M4A ' ? kAudioFileM4AType : brand == 'M4B ' ? kAudioFileM4BType : kAudioFileMPEG4Type;

	const auto u = [&](size_t p, int n) { return p + n <= m.size() ? big(&m[p], n) : 0; };
	uint32_t movieScale = 0;
	bool found = false;
	OSStatus status = noErr;
	std::string gapless;
	boxes(m, 0, m.size(), [&](UInt32 id, size_t a, size_t z) {
		if (id == 'mvhd')
			movieScale = u(a + (m[a] ? 20 : 12), 4);
		else if (id == 'udta')
			boxes(m, a, z, [&](UInt32 id, size_t a, size_t z) {
				if (id != 'meta' || z - a < 4)
					return;
				boxes(m, a + 4, z, [&](UInt32 id, size_t a, size_t z) {
					if (id != 'ilst')
						return;
					boxes(m, a, z, [&](UInt32 item, size_t a, size_t z) {
						std::string name, value;
						boxes(m, a, z, [&](UInt32 id, size_t a, size_t z) {
							if (id == 'name' && z - a > 4)
								name = text(&m[a + 4], z - a - 4);
							else if (id == 'data' && z - a > 8)
								value = text(&m[a + 8], z - a - 8);
						});
						static const struct { UInt32 id; const char* key; } keys[] = { { 0xa96e616d, kAFInfoDictionary_Title }, { 0xa9415254, kAFInfoDictionary_Artist }, { 0xa9616c62, kAFInfoDictionary_Album },
							{ 0xa9777274, kAFInfoDictionary_Composer }, { 0xa967656e, kAFInfoDictionary_Genre }, { 0xa9646179, kAFInfoDictionary_Year }, { 0xa9636d74, kAFInfoDictionary_Comments }, { 0xa9746f6f, kAFInfoDictionary_EncodingApplication } };
						for (const auto& k : keys)
							if (k.id == item && !value.empty())
								info[k.key] = value;
						if (item == '----' && name == "iTunSMPB")
							gapless = value;
					});
				});
			});
		else if (id == 'trak' && !found)
		{
			uint32_t scale = 0, sampleSize = 0, sampleCount = 0;
			uint64_t editDuration = 0;
			SInt64 editStart = -1;
			bool sound = false;
			size_t stsd[2] = {}, stts[2] = {}, stsz[2] = {}, stsc[2] = {}, stco[2] = {};
			int offsetSize = 4;
			boxes(m, a, z, [&](UInt32 id, size_t a, size_t z) {
				if (id == 'edts')
					boxes(m, a, z, [&](UInt32 id, size_t a, size_t) {
						if (id == 'elst' && u(a + 4, 4) >= 1)
						{
							const int w = m[a] ? 8 : 4;
							// An empty edit first only delays the start.
							const size_t e = a + 8 + (u(a + 8 + w, w) == (w == 8 ? ~0ull : 0xffffffffull) ? 2 * w + 4 : 0);
							editDuration = u(e, w);
							editStart = u(e + w, w);
						}
					});
				else if (id == 'mdia')
					boxes(m, a, z, [&](UInt32 id, size_t a, size_t z) {
						if (id == 'mdhd')
							scale = u(a + (m[a] ? 20 : 12), 4);
						else if (id == 'hdlr')
							sound = u(a + 8, 4) == 'soun';
						else if (id == 'minf')
							boxes(m, a, z, [&](UInt32 id, size_t a, size_t z) {
								if (id == 'stbl')
									boxes(m, a, z, [&](UInt32 id, size_t a, size_t z) {
										size_t* to = id == 'stsd' ? stsd : id == 'stts' ? stts : id == 'stsz' ? stsz : id == 'stsc' ? stsc : id == 'stco' || id == 'co64' ? stco : nullptr;
										if (to)
											to[0] = a, to[1] = z;
										if (id == 'co64')
											offsetSize = 8;
									});
							});
					});
			});
			if (!sound || !stsd[0] || !stts[0] || !stsz[0] || !stsc[0] || !stco[0])
				return;
			found = true;
			boxes(m, stsd[0] + 8, stsd[1], [&](UInt32 id, size_t a, size_t z) {
				if (format.mFormatID || z - a < 28)
					return;
				const UInt32 channels = u(a + 16, 2), rate = u(a + 24, 4) >> 16;
				const size_t children = a + 28 + (u(a + 8, 2) == 1 ? 16 : u(a + 8, 2) == 2 ? 36 : 0);
				format.mChannelsPerFrame = channels;
				format.mSampleRate = rate ? rate : scale;
				if (id == 'mp4a')
				{
					format.mFormatID = kAudioFormatMPEG4AAC;
					format.mFramesPerPacket = 1024;
				}
				else if (id == 'alac')
				{
					format.mFormatID = kAudioFormatAppleLossless;
					format.mFramesPerPacket = 4096;
				}
				else
				{
					status = kAudioFileUnsupportedDataFormatError;
					return;
				}
				boxes(m, children, z, [&](UInt32 id, size_t a, size_t z) {
					if (id == 'esds' && z - a > 4)
					{
						cookie.assign(&m[a + 4], &m[0] + z);
						const uint8_t* config;
						size_t n;
						if (configFromEsds(cookie.data(), cookie.size(), &config, &n) && n >= 2)
						{
							format.mFormatFlags = config[0] >> 3;
							const UInt32 index = (config[0] & 7) << 1 | config[1] >> 7, c = config[1] >> 3 & 15;
							if (index < 13)
								format.mSampleRate = kAACRates[index];
							if (c)
								format.mChannelsPerFrame = c == 7 ? 8 : c;
						}
					}
					else if (id == 'alac' && z - a >= 28)
					{
						cookie.assign(&m[a + 4], &m[0] + z);
						format.mFramesPerPacket = big(&cookie[0], 4);
						format.mFormatFlags = cookie[5] <= 16 ? 1 : cookie[5] <= 20 ? 2 : cookie[5] <= 24 ? 3 : 4;
						format.mChannelsPerFrame = cookie[9];
						format.mSampleRate = big(&cookie[20], 4);
					}
				});
			});
			if (status || !format.mFormatID || !scale)
				return;

			sampleSize = u(stsz[0] + 4, 4);
			sampleCount = u(stsz[0] + 8, 4);
			if (!sampleSize && uint64_t(sampleCount) * 4 > stsz[1] - stsz[0] - 12)
			{
				status = kAudioFileInvalidFileError;
				return;
			}
			if (uint64_t(sampleSize) * sampleCount > uint64_t(end))
			{
				status = kAudioFileInvalidFileError;
				return;
			}
			uint32_t runs = u(stts[0] + 4, 4), run = 0, left = 0, duration = 0, sample = 0;
			const uint32_t groups = u(stsc[0] + 4, 4), fileChunks = u(stco[0] + 4, 4);
			for (uint32_t g = 0, chunk = 0; chunk < fileChunks && sample < sampleCount && groups; chunk++)
			{
				while (g + 1 < groups && u(stsc[0] + 8 + (g + 1) * 12, 4) <= chunk + 1)
					g++;
				SInt64 offset = u(stco[0] + 8 + size_t(chunk) * offsetSize, offsetSize);
				if (stco[0] + 8 + size_t(chunk + 1) * offsetSize > stco[1])
					break;
				for (uint32_t i = u(stsc[0] + 8 + g * 12 + 4, 4); i-- && sample < sampleCount; sample++)
				{
					while (!left && run < runs)
						left = u(stts[0] + 8 + run * 8, 4), duration = u(stts[0] + 12 + run++ * 8, 4);
					if (left)
						left--;
					const uint32_t n = sampleSize ? sampleSize : u(stsz[0] + 12 + size_t(sample) * 4, 4);
					if (offset + n > end)
						return;		// truncated
					addPacket(offset, n, scale == format.mSampleRate ? duration : format.mFramesPerPacket);
					offset += n;
				}
			}
			const SInt64 stored = packets.empty() ? 0 : packets.back().frame + packets.back().frames;
			unsigned long long priming, remainder, valid;
			if (gapless.size() && sscanf(gapless.c_str(), " %*x %llx %llx %llx", &priming, &remainder, &valid) == 3)
				table = { SInt64(valid), SInt32(priming), SInt32(remainder) }, hasTable = true;
			else if (editStart >= 0 && movieScale && stored)
			{
				const double toFrames = format.mSampleRate / scale;
				table.mPrimingFrames = std::lround(editStart * toFrames);
				table.mNumberValidFrames = std::min<SInt64>(std::llround(double(editDuration) / movieScale * format.mSampleRate), stored - table.mPrimingFrames);
				table.mRemainderFrames = stored - table.mPrimingFrames - table.mNumberValidFrames;
				hasTable = table.mPrimingFrames || table.mRemainderFrames;
			}
		}
	});
	if (status)
		return status;
	variable = true;
	return format.mFormatID ? noErr : OSStatus(kAudioFileUnsupportedDataFormatError);
}

// ---------------------------------------------------------------- writing

Bytes File::waveFormat() const
{
	Bytes b;
	const bool isLaw = format.mFormatID != kAudioFormatLinearPCM;
	const UInt32 tag = isLaw ? (format.mFormatID == kAudioFormatALaw ? 6 : 7) : format.mFormatFlags & Floating ? 3 : 1;
	const bool extensible = !isLaw && (format.mChannelsPerFrame > 2 || (tag == 1 && format.mBitsPerChannel > 16));
	b.little(extensible ? 0xfffe : tag, 2).little(format.mChannelsPerFrame, 2).little(UInt32(format.mSampleRate), 4)
		.little(uint64_t(format.mSampleRate) * format.mBytesPerFrame, 4).little(format.mBytesPerFrame, 2).little(format.mBitsPerChannel, 2);
	if (extensible)
	{
		static const uint8_t guid[] = { 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71 };
		b.little(22, 2).little(format.mBitsPerChannel, 2).little(layoutBitmap(), 4).little(tag, 2).put(guid, sizeof guid);
	}
	else if (tag != 1)
		b.little(0, 2);
	return b;
}

OSStatus File::create(AudioFileTypeID t, const AudioStreamBasicDescription& f, bool align)
{
	const FileTypeInfo* ti = typeInfo(t);
	if (!ti || !ti->writable)
		return kAudioFileUnsupportedFileTypeError;
	if (!canStore(t, f))
		return kAudioFileUnsupportedDataFormatError;
	type = t;
	format = f;
	alignData = align;
	if (const CodecInfo* c = codecForFormat(f.mFormatID))
		if (!format.mFramesPerPacket && c->framesPerPacket)
			format.mFramesPerPacket = c->framesPerPacket;
	if (f.mFormatID == kAudioFormatAppleIMA4)
		format.mBytesPerPacket = 34 * f.mChannelsPerFrame, format.mFramesPerPacket = 64;
	if (f.mFormatID == kAudioFormatULaw || f.mFormatID == kAudioFormatALaw)
		format = law(f.mFormatID, f.mSampleRate, f.mChannelsPerFrame);
	variable = !format.mBytesPerPacket || !format.mFramesPerPacket;

	Bytes h;
	const auto pad = [&](UInt32 id, int header, bool bigEndian, int before) {
		// `before` is what must still come between here and the sound data.
		if (!alignData)
			return;
		size_t fill = (kPage - (h.size() + header + before) % kPage) % kPage;
		h.id(id);
		if (bigEndian)
			h.big(fill, header - 4);
		else
			h.little(fill, header - 4);
		h.zero(fill);
	};
	switch (type)
	{
		case kAudioFileWAVEType: case kAudioFileRF64Type:
		{
			const bool large = type == kAudioFileRF64Type;
			h.id(large ? 'RF64' : 'RIFF').little(large ? 0xffffffff : 0, 4).id('WAVE');
			if (large)
				h.id('ds64').little(28, 4).zero(28);
			const Bytes w = waveFormat();
			h.id('fmt ').little(w.size(), 4);
			chunks.push_back({ 'fmt ', SInt64(h.size()), SInt64(w.size()) });
			h.put(w.data(), w.size());
			if (w[0] != 1 || w[1])
				h.id('fact').little(4, 4).zero(4);
			pad('FLLR', 8, false, 8);
			h.id('data').little(large ? 0xffffffff : 0, 4);
			break;
		}
		case kAudioFileAIFFType: case kAudioFileAIFCType:
		{
			const bool c = type == kAudioFileAIFCType;
			h.id('FORM').zero(4).id(c ? 'AIFC' : 'AIFF');
			if (c)
				h.id('FVER').big(4, 4).big(0xa2805140, 4);
			UInt32 kind = 'NONE';
			if (format.mFormatID == kAudioFormatLinearPCM)
				kind = format.mFormatFlags & Floating ? (format.mBitsPerChannel == 64 ? 'fl64' : 'fl32') : format.mBitsPerChannel > 8 && !(format.mFormatFlags & BigEndian) ? 'sowt' : 'NONE';
			else
				kind = format.mFormatID;
			h.id('COMM').big(c ? 24 : 18, 4).big(format.mChannelsPerFrame, 2).zero(4).big(kind == 'ima4' ? 16 : format.mBitsPerChannel, 2);
			putExtended(h, format.mSampleRate);
			if (c)
				h.id(kind).big(0, 2);
			pad('FLLR', 8, true, 16);
			h.id('SSND').big(8, 4).zero(8);
			break;
		}
		case kAudioFileCAFType:
		{
			uint64_t rate;
			memcpy(&rate, &format.mSampleRate, 8);
			UInt32 flags = format.mFormatFlags;
			if (format.mFormatID == kAudioFormatLinearPCM)
				flags = (flags & Floating ? 1 : 0) | (flags & BigEndian ? 0 : 2);
			h.id('caff').big(1, 2).big(0, 2).id('desc').big(32, 8).big(rate, 8).id(format.mFormatID).big(flags, 4)
				.big(format.mBytesPerPacket, 4).big(format.mFramesPerPacket, 4).big(format.mChannelsPerFrame, 4).big(format.mBitsPerChannel, 4);
			pad('free', 12, true, 16);
			h.id('data').big(~0ull, 8).big(0, 4);
			break;
		}
		case kAudioFileNextType:
		{
			const UInt32 code = format.mFormatID == kAudioFormatULaw ? 1 : format.mFormatID == kAudioFormatALaw ? 27
				: format.mFormatFlags & Floating ? (format.mBitsPerChannel == 64 ? 7 : 6) : format.mBitsPerChannel / 8 + 1;
			h.id('.snd').big(28, 4).big(0, 4).big(code, 4).big(UInt32(format.mSampleRate), 4).big(format.mChannelsPerFrame, 4).zero(4);
			break;
		}
		case kAudioFileM4AType: case kAudioFileM4BType: case kAudioFileMPEG4Type:
		{
			const UInt32 brand = type == kAudioFileM4AType ? 'M4A ' : type == kAudioFileM4BType ? 'M4B ' : 'mp42';
			h.big(28, 4).id('ftyp').id(brand).big(0, 4).id(brand).id('mp42').id('isom');
			h.big(1, 4).id('mdat').big(16, 8);
			break;
		}
		case kAudioFileFLACType:
			h.id('fLaC').big(0x80000022, 4).zero(34);
			break;
	}
	dataOffset = h.size();
	dirty = true;
	if (const OSStatus err = truncate(0))
		return err;
	if (const OSStatus err = h.empty() ? noErr : write(0, h))
		return err;
	return updateSizes();
}

OSStatus File::updateSizes()
{
	const SInt64 end = std::max(size(), dataOffset + dataSize + (dataSize & 1));
	Bytes a;
	switch (type)
	{
		case kAudioFileWAVEType: case kAudioFileRF64Type:
		{
			const SInt64 frames = dataSize / format.mBytesPerFrame;
			OSStatus err;
			uint8_t h[4];
			// "fact" sits at a fixed place after "fmt ", if we wrote one.
			const SInt64 fact = chunks.empty() ? 0 : chunks[0].offset + chunks[0].size;
			if (fact && chunks[0].id == 'fmt ' && readAll(fact, 4, h) && big(h, 4) == 'fact')
				if ((err = write(fact + 8, Bytes().little(std::min<SInt64>(frames, 0xffffffff), 4))))
					return err;
			if (type == kAudioFileRF64Type)
			{
				for (const Chunk& c : chunks)
					if (c.id == 'ds64')
						return write(c.offset, Bytes().little(end - 8, 8).little(dataSize, 8).little(frames, 8));
				return write(20, Bytes().little(end - 8, 8).little(dataSize, 8).little(frames, 8));
			}
			if ((err = write(4, a.little(end - 8, 4))))
				return err;
			return write(dataOffset - 4, Bytes().little(dataSize, 4));
		}
		case kAudioFileAIFFType: case kAudioFileAIFCType:
		{
			OSStatus err = write(4, a.big(end - 8, 4));
			SInt64 comm = type == kAudioFileAIFCType ? 32 : 20;
			for (const Chunk& c : chunks)
				if (c.id == 'COMM')
					comm = c.offset;
			if (!err)
				err = write(comm + 2, Bytes().big(packetCount(), 4));
			return err ? err : write(dataOffset - 12, Bytes().big(dataSize + 8, 4));
		}
		case kAudioFileCAFType:
			return write(dataOffset - 12, a.big(dataSize + 4, 8));
		case kAudioFileNextType:
			return write(8, a.big(std::min<SInt64>(dataSize, 0xffffffff), 4));
		case kAudioFileM4AType: case kAudioFileM4BType: case kAudioFileMPEG4Type:
			return write(dataOffset - 8, a.big(dataSize + 16, 8));
	}
	return noErr;
}

Bytes File::cafPacketTable() const
{
	Bytes b;
	const SInt64 stored = !variable ? packetCount() * format.mFramesPerPacket : packets.empty() ? 0 : packets.back().frame + packets.back().frames;
	b.big(packetCount(), 8).big(hasTable ? table.mNumberValidFrames : stored, 8).big(hasTable ? table.mPrimingFrames : 0, 4).big(hasTable ? table.mRemainderFrames : 0, 4);
	if (variable)
		for (const FilePacket& p : packets)
		{
			if (!format.mBytesPerPacket)
				putVariable(b, p.size);
			if (!format.mFramesPerPacket)
				putVariable(b, p.frames);
		}
	return b;
}

OSStatus File::finish()
{
	if (!dirty)
		return noErr;
	if (type == kAudioFileM4AType || type == kAudioFileM4BType || type == kAudioFileMPEG4Type)
		return finishMPEG4();
	if (type == kAudioFileFLACType)
	{
		dirty = false;
		if (cookie.size() < 34)
			return kAudioFileInvalidFileError;
		Bytes b;
		b.put(cookie.data(), 34);
		// Total frames are only known now.
		const uint64_t total = hasTable ? table.mNumberValidFrames : frameCount();
		b[13] = (b[13] & 0xf0) | (total >> 32 & 15);
		for (int i = 0; i < 4; i++)
			b[14 + i] = total >> (24 - 8 * i);
		return write(8, b);
	}
	if (type == kAudioFileAAC_ADTSType)
	{
		dirty = false;
		return noErr;
	}

	// What the properties produced replaces any older chunk of that kind.
	const bool wave = type == kAudioFileWAVEType || type == kAudioFileRF64Type, caf = type == kAudioFileCAFType, aiff = type == kAudioFileAIFFType || type == kAudioFileAIFCType;
	std::vector<Extra> tail = extras;
	const auto replace = [&](UInt32 id, const Bytes& b, UInt32 list = 0) {
		tail.erase(std::remove_if(tail.begin(), tail.end(), [&](const Extra& e) { return e.id == id && (!list || (e.bytes.size() >= 4 && big(e.bytes.data(), 4) == list)); }), tail.end());
		if (!b.empty())
			tail.push_back({ id, b });
	};
	if (caf)
	{
		if (variable || hasTable)
			replace('pakt', cafPacketTable());
		if (!cookie.empty())
			replace('kuki', Bytes().put(cookie.data(), cookie.size()));
		if (!layout.empty())
			replace('chan', layoutToBig(layout));
		if (!info.empty())
		{
			Bytes b;
			b.big(info.size(), 4);
			for (const auto& i : info)
				b.put(i.first.c_str(), i.first.size() + 1).put(i.second.c_str(), i.second.size() + 1);
			replace('info', b);
		}
		if (!markers.empty())
		{
			Bytes m, index, names;
			m.big(0, 4).big(markers.size(), 4);
			index.big(markers.size(), 4);
			for (const FileMarker& k : markers)
			{
				uint64_t raw;
				memcpy(&raw, &k.frame, 8);
				m.big(k.type, 4).big(raw, 8).big(k.id, 4).big(0xffffffff, 4).big(0xffffffff, 4).big(0, 4);	// no SMPTE time
				index.big(k.id, 4).big(names.size(), 8);
				names.put(k.name.c_str(), k.name.size() + 1);
			}
			replace('mark', m);
			replace('strg', index.put(names.data(), names.size()));
		}
	}
	else if (wave)
	{
		if (!markers.empty())
		{
			Bytes cue, labels;
			cue.little(markers.size(), 4);
			labels.id('adtl');
			for (const FileMarker& k : markers)
			{
				cue.little(k.id, 4).little(UInt32(k.frame), 4).id('data').little(0, 4).little(0, 4).little(UInt32(k.frame), 4);
				labels.id('labl').little(4 + k.name.size() + 1, 4).little(k.id, 4).put(k.name.c_str(), k.name.size() + 1);
				if (labels.size() & 1)
					labels.zero(1);
			}
			replace('cue ', cue);
			replace('LIST', labels, 'adtl');
		}
		if (!info.empty())
		{
			static const struct { const char* key; UInt32 id; } keys[] = { { kAFInfoDictionary_Title, 'INAM' }, { kAFInfoDictionary_Artist, 'IART' }, { kAFInfoDictionary_Album, 'IPRD' },
				{ kAFInfoDictionary_Comments, 'ICMT' }, { kAFInfoDictionary_Copyright, 'ICOP' }, { kAFInfoDictionary_Genre, 'IGNR' }, { kAFInfoDictionary_RecordedDate, 'ICRD' },
				{ kAFInfoDictionary_EncodingApplication, 'ISFT' }, { kAFInfoDictionary_TrackNumber, 'ITRK' } };
			Bytes b;
			b.id('INFO');
			for (const auto& k : keys)
				if (info.count(k.key))
				{
					const std::string& v = info.at(k.key);
					b.id(k.id).little(v.size() + 1, 4).put(v.c_str(), v.size() + 1);
					if (b.size() & 1)
						b.zero(1);
				}
			replace('LIST', b.size() > 4 ? b : Bytes(), 'INFO');
		}
		// A channel mask fits in the header already written.
		if (!chunks.empty() && chunks[0].id == 'fmt ' && chunks[0].size == 40 && !layout.empty())
			if (const OSStatus err = write(chunks[0].offset + 20, Bytes().little(layoutBitmap(), 4)))
				return err;
	}
	else if (aiff)
	{
		if (!markers.empty())
		{
			Bytes b;
			b.big(markers.size(), 2);
			for (const FileMarker& k : markers)
			{
				const size_t n = std::min<size_t>(k.name.size(), 255);
				b.big(k.id, 2).big(UInt32(k.frame), 4).big(n, 1).put(k.name.data(), n);
				if (!(n & 1))
					b.zero(1);
			}
			replace('MARK', b);
		}
		if (!layout.empty())
			replace('CHAN', layoutToBig(layout));
		static const struct { const char* key; UInt32 id; } keys[] = { { kAFInfoDictionary_Title, 'NAME' }, { kAFInfoDictionary_Artist, 'AUTH' }, { kAFInfoDictionary_Copyright, '(c) ' }, { kAFInfoDictionary_Comments, 'ANNO' } };
		for (const auto& k : keys)
			if (info.count(k.key))
				replace(k.id, Bytes().put(info[k.key].data(), info[k.key].size()));
	}

	SInt64 at = dataOffset + dataSize;
	Bytes b;
	if (type != kAudioFileNextType)
	{
		if (!caf && at & 1)
			b.zero(1);
		for (const Extra& e : tail)
		{
			b.id(e.id);
			if (wave)
				b.little(e.bytes.size(), 4);
			else
				b.big(e.bytes.size(), caf ? 8 : 4);
			b.put(e.bytes.data(), e.bytes.size());
			if (!caf && e.bytes.size() & 1)
				b.zero(1);
		}
	}
	OSStatus err = b.empty() ? noErr : write(at, b);
	if (!err)
		err = truncate(at + b.size());
	if (!err)
		err = updateSizes();
	if (!err)
		dirty = false;
	return err;
}

OSStatus File::finishMPEG4()
{
	const auto box = [](UInt32 id, const Bytes& contents) { return Bytes().big(contents.size() + 8, 4).id(id).put(contents.data(), contents.size()); };
	const auto join = [](std::initializer_list<Bytes> parts) { Bytes b; for (const Bytes& p : parts) b.put(p.data(), p.size()); return b; };
	const UInt32 rate = format.mSampleRate, movieScale = rate;
	const SInt64 stored = packets.empty() ? 0 : packets.back().frame + packets.back().frames;
	const SInt64 valid = hasTable ? table.mNumberValidFrames : stored, priming = hasTable ? table.mPrimingFrames : 0;
	static const uint32_t matrix[] = { 0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000 };
	Bytes m;
	for (uint32_t v : matrix)
		m.big(v, 4);

	Bytes entry;
	entry.zero(6).big(1, 2).zero(8).big(format.mChannelsPerFrame, 2).big(16, 2).zero(4).big(rate < 65536 ? uint64_t(rate) << 16 : 0, 4);
	const bool alac = format.mFormatID == kAudioFormatAppleLossless;
	const Bytes description = box(alac ? 'alac' : 'esds', Bytes().zero(4).put(cookie.data(), cookie.size()));
	entry.put(description.data(), description.size());

	Bytes stts, stsz;
	UInt32 runs = 0;
	for (size_t i = 0; i < packets.size(); )
	{
		size_t j = i;
		while (j < packets.size() && packets[j].frames == packets[i].frames)
			j++;
		stts.big(j - i, 4).big(packets[i].frames, 4);
		runs++;
		i = j;
	}
	for (const FilePacket& p : packets)
		stsz.big(p.size, 4);
	const Bytes stbl = box('stbl', join({ box('stsd', join({ Bytes().big(0, 4).big(1, 4), box(alac ? 'alac' : 'mp4a', entry) })),
		box('stts', join({ Bytes().big(0, 4).big(runs, 4), stts })),
		box('stsc', Bytes().big(0, 4).big(packets.empty() ? 0 : 1, 4).put(packets.empty() ? Bytes().data() : Bytes().big(1, 4).big(packets.size(), 4).big(1, 4).data(), packets.empty() ? 0 : 12)),
		box('stsz', join({ Bytes().big(0, 4).big(0, 4).big(packets.size(), 4), stsz })),
		box('co64', Bytes().big(0, 4).big(packets.empty() ? 0 : 1, 4).big(dataOffset, packets.empty() ? 0 : 8)) }));
	const Bytes minf = box('minf', join({ box('smhd', Bytes().zero(8)), box('dinf', box('dref', join({ Bytes().big(0, 4).big(1, 4), box('url ', Bytes().big(1, 4)) }))), stbl }));
	const Bytes mdia = box('mdia', join({ box('mdhd', Bytes().big(0x01000000, 4).zero(16).big(rate, 4).big(stored, 8).big(0x55c4, 2).zero(2)),
		box('hdlr', Bytes().zero(8).id('soun').zero(12).put("SoundHandler", 13)), minf }));
	const Bytes edts = priming || valid != stored ? box('edts', box('elst', Bytes().big(0x01000000, 4).big(1, 4).big(valid, 8).big(priming, 8).big(0x10000, 4))) : Bytes();
	const Bytes trak = box('trak', join({ box('tkhd', join({ Bytes().big(0x01000007, 4).zero(16).big(1, 4).zero(4).big(valid, 8).zero(8).big(0, 4).big(0x0100, 2).zero(2), m, Bytes().zero(8) })), edts, mdia }));

	Bytes items;
	static const struct { const char* key; UInt32 id; } keys[] = { { kAFInfoDictionary_Title, 0xa96e616d }, { kAFInfoDictionary_Artist, 0xa9415254 }, { kAFInfoDictionary_Album, 0xa9616c62 },
		{ kAFInfoDictionary_Composer, 0xa9777274 }, { kAFInfoDictionary_Genre, 0xa967656e }, { kAFInfoDictionary_Year, 0xa9646179 }, { kAFInfoDictionary_Comments, 0xa9636d74 }, { kAFInfoDictionary_EncodingApplication, 0xa9746f6f } };
	for (const auto& k : keys)
		if (info.count(k.key))
		{
			const Bytes item = box(k.id, box('data', Bytes().big(1, 4).zero(4).put(info[k.key].data(), info[k.key].size())));
			items.put(item.data(), item.size());
		}
	const Bytes udta = items.empty() ? Bytes() : box('udta', box('meta', join({ Bytes().zero(4), box('hdlr', Bytes().zero(8).id('mdir').id('appl').zero(9)), box('ilst', items) })));
	const Bytes moov = box('moov', join({ box('mvhd', join({ Bytes().big(0x01000000, 4).zero(16).big(movieScale, 4).big(valid, 8).big(0x10000, 4).big(0x0100, 2).zero(10), m, Bytes().zero(24).big(2, 4) })), trak, udta }));
	OSStatus err = write(dataOffset + dataSize, moov);
	if (!err)
		err = truncate(dataOffset + dataSize + moov.size());
	if (!err)
		err = updateSizes();
	if (!err)
		dirty = false;
	return err;
}
