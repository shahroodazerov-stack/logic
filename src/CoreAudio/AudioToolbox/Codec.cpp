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
#include "Codec.h"
#include <cstring>

const CodecInfo kCodecs[] = {
	{ kAudioFormatMPEG4AAC, AV_CODEC_ID_AAC, 1024 },
	{ kAudioFormatMPEG4AAC_HE, AV_CODEC_ID_AAC, 2048 },
	{ kAudioFormatMPEG4AAC_HE_V2, AV_CODEC_ID_AAC, 2048 },
	{ kAudioFormatAppleLossless, AV_CODEC_ID_ALAC, 4096 },
	{ kAudioFormatMPEGLayer3, AV_CODEC_ID_MP3, 1152 },
	{ kAudioFormatMPEGLayer2, AV_CODEC_ID_MP2, 1152 },
	{ kAudioFormatMPEGLayer1, AV_CODEC_ID_MP1, 384 },
	{ kAudioFormatAppleIMA4, AV_CODEC_ID_ADPCM_IMA_QT, 64 },
	{ kAudioFormatFLAC, AV_CODEC_ID_FLAC, 0 },
	{ kAudioFormatOpus, AV_CODEC_ID_OPUS, 0 },
	{ kAudioFormatAC3, AV_CODEC_ID_AC3, 1536 },
	{ kAudioFormatEnhancedAC3, AV_CODEC_ID_EAC3, 0 },
	{ kAudioFormatAMR, AV_CODEC_ID_AMR_NB, 160 },
	{ kAudioFormatMicrosoftGSM, AV_CODEC_ID_GSM_MS, 320 },
};
const size_t kCodecCount = sizeof(kCodecs) / sizeof(kCodecs[0]);

const CodecInfo* codecForFormat(AudioFormatID format)
{
	for (const CodecInfo& c : kCodecs)
		if (c.format == format)
			return &c;
	return nullptr;
}

// ISO/IEC 14496-1 descriptors: tag, length in base-128 digits, contents.
size_t esdsFromConfig(const uint8_t* config, size_t size, uint32_t bitRate, uint8_t* out, size_t capacity)
{
	enum { ES = 3, DecoderConfig = 4, DecoderSpecific = 5, SyncLayer = 6 };
	const size_t header = 5, dcd = 13 + header + size, total = header + 3 + header + dcd + header + 1;
	if (!out || capacity < total || size > 0xfffff)
		return total;
	uint8_t* p = out;
	const auto tag = [&](int id, size_t n) {
		*p++ = id;
		for (int shift = 21; shift >= 0; shift -= 7)
			*p++ = (n >> shift & 0x7f) | (shift ? 0x80 : 0);
	};
	const auto big = [&](uint32_t v, int bytes) {
		while (bytes--)
			*p++ = v >> (8 * bytes);
	};
	tag(ES, total - header);
	big(0, 3);					// ES_ID, flags
	tag(DecoderConfig, dcd);
	big(0x40, 1);				// MPEG-4 audio
	big(0x15, 1);				// audio stream
	big(0x1800, 3);				// decoder buffer size
	big(bitRate, 4);			// maximum
	big(bitRate, 4);			// average
	tag(DecoderSpecific, size);
	memcpy(p, config, size);
	p += size;
	tag(SyncLayer, 1);
	big(2, 1);					// MP4
	return total;
}

bool configFromEsds(const uint8_t* p, size_t size, const uint8_t** config, size_t* configSize)
{
	const uint8_t* end = p + size;
	const auto open = [&](int id) {
		if (p >= end || *p != id)
			return false;
		p++;
		size_t n = 0;
		for (int i = 0; i < 4; i++)
		{
			if (p >= end)
				return false;
			const uint8_t b = *p++;
			n = n << 7 | (b & 0x7f);
			if (!(b & 0x80))
				break;
		}
		if (n > size_t(end - p))
			return false;
		end = p + n;
		return true;
	};
	const auto skip = [&](size_t n) {
		if (size_t(end - p) < n)
			return false;
		p += n;
		return true;
	};
	if (open(3))
	{
		if (end - p < 3)
			return false;
		const uint8_t flags = p[2];
		p += 3;
		if ((flags & 0x80 && !skip(2)) || (flags & 0x40 && (p >= end || !skip(size_t(*p) + 1))) || (flags & 0x20 && !skip(2)))
			return false;
	}
	if (!open(4) || !skip(13) || !open(5) || p == end)
		return false;
	*config = p;
	*configSize = end - p;
	return true;
}
