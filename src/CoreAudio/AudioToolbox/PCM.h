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
#ifndef AT_PCM_H
#define AT_PCM_H
#include <CoreAudio/CoreAudioTypes.h>
#include <cstdint>

// One channel's samples in any linear PCM (or G.711) format, to and from
// double. Double holds every 32-bit integer and float exactly, so a round trip
// through a format at least as wide returns the same bits.
struct PCMFormat
{
	bool valid = false;
	bool isFloat, isSigned, bigEndian, alignedHigh;
	AudioFormatID law = 0;		// kAudioFormatULaw, kAudioFormatALaw or 0
	int bits, bytes, fraction;	// significant bits, container bytes, fraction bits
	UInt32 channels;
	bool interleaved;

	PCMFormat() = default;
	explicit PCMFormat(const AudioStreamBasicDescription& f);

	UInt32 buffers() const { return interleaved ? 1 : channels; }
	UInt32 frameBytes() const { return interleaved ? bytes * channels : bytes; }

	void read(const AudioBufferList& from, UInt32 firstFrame, UInt32 channel, double* to, UInt32 frames) const;
	void write(const double* from, AudioBufferList& to, UInt32 firstFrame, UInt32 channel, UInt32 frames) const;
	void write(const double* from, uint8_t* to, size_t stride, UInt32 frames) const;
	void read(const uint8_t* from, size_t stride, double* to, UInt32 frames) const;
};
#endif
