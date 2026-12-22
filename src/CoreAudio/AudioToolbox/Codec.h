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
#ifndef AT_CODEC_H
#define AT_CODEC_H
#include <CoreAudio/CoreAudioTypes.h>
extern "C" {
#include <libavcodec/avcodec.h>
}

#define AT_NEW_CHANNEL_LAYOUT (LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(59, 37, 100))

// Compressed formats and how many frames one packet holds (0 varies).
struct CodecInfo
{
	AudioFormatID format;
	AVCodecID id;
	UInt32 framesPerPacket;
};
extern const CodecInfo kCodecs[];
extern const size_t kCodecCount;
const CodecInfo* codecForFormat(AudioFormatID format);

inline int avChannels(const AVCodecContext* c)
{
#if AT_NEW_CHANNEL_LAYOUT
	return c->ch_layout.nb_channels;
#else
	return c->channels;
#endif
}

// 'esds' contents <-> the MPEG-4 AudioSpecificConfig inside. Both return the
// number of bytes needed and write at most `capacity`.
size_t esdsFromConfig(const uint8_t* config, size_t size, uint32_t bitRate, uint8_t* out, size_t capacity);
bool configFromEsds(const uint8_t* esds, size_t size, const uint8_t** config, size_t* configSize);
#endif
