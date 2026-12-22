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
#include "PCM.h"
#include <algorithm>
#include <cmath>
#include <cstring>

PCMFormat::PCMFormat(const AudioStreamBasicDescription& f)
{
	const UInt32 flags = f.mFormatFlags;
	law = f.mFormatID == kAudioFormatULaw || f.mFormatID == kAudioFormatALaw ? f.mFormatID : 0;
	if ((f.mFormatID != kAudioFormatLinearPCM && !law) || !f.mChannelsPerFrame || f.mChannelsPerFrame > 1024)
		return;
	channels = f.mChannelsPerFrame;
	interleaved = law || !(flags & kAudioFormatFlagIsNonInterleaved);
	isFloat = !law && flags & kAudioFormatFlagIsFloat;
	isSigned = flags & kAudioFormatFlagIsSignedInteger;
	bigEndian = flags & kAudioFormatFlagIsBigEndian;
	alignedHigh = flags & kAudioFormatFlagIsAlignedHigh;
	fraction = isFloat ? 0 : (flags & kLinearPCMFormatFlagsSampleFractionMask) >> kLinearPCMFormatFlagsSampleFractionShift;
	bits = law ? 8 : f.mBitsPerChannel;
	const UInt32 perFrame = interleaved ? channels : 1;
	if (law)
		bytes = 1;
	else if (f.mBytesPerFrame % perFrame)
		return;
	else
		bytes = f.mBytesPerFrame / perFrame;
	valid = f.mFramesPerPacket <= 1 && bits > 0 && bits <= bytes * 8 && bytes <= 8 && fraction < bits
		&& (isFloat ? (bits == 32 || bits == 64) && bytes * 8 == bits : bits <= 32 && bytes <= 4);
}

// ITU-T G.711, expressed on 14-bit (mu) and 13-bit (A) magnitudes.
static double decodeLaw(uint8_t code, bool mu)
{
	code ^= mu ? 0xff : 0x55;
	const int exponent = code >> 4 & 7, mantissa = code & 15;
	int magnitude;
	if (mu)
		magnitude = ((mantissa * 2 + 33) << exponent) - 33;
	else
		magnitude = exponent ? (mantissa * 2 + 33) << (exponent - 1) : mantissa * 2 + 1;
	const double value = magnitude / (mu ? 8192.0 : 4096.0);
	// A set sign bit means negative in mu-law (after inversion), positive in A-law.
	return bool(code & 0x80) == mu ? -value : value;
}

static uint8_t encodeLaw(double x, bool mu)
{
	const bool negative = std::signbit(x);
	int exponent = 0, mantissa;
	if (mu)
	{
		const int m = std::min(8158, int(std::min(std::fabs(x), 1.0) * 8192 + 0.5)) + 33;
		while (exponent < 7 && m >> (exponent + 6))
			exponent++;
		mantissa = m >> (exponent + 1) & 15;
	}
	else
	{
		const int m = std::min(4095, int(std::min(std::fabs(x), 1.0) * 4096));
		while (exponent < 7 && m >> (exponent + 5))
			exponent++;
		mantissa = m >> std::max(exponent, 1) & 15;
	}
	const uint8_t code = exponent << 4 | mantissa | (negative == mu ? 0x80 : 0);
	return code ^ (mu ? 0xff : 0x55);
}

static uint64_t load(const uint8_t* p, int bytes, bool big)
{
	uint64_t v = 0;
	for (int i = 0; i < bytes; i++)
		v |= uint64_t(p[big ? bytes - 1 - i : i]) << (8 * i);
	return v;
}

static void store(uint8_t* p, uint64_t v, int bytes, bool big)
{
	for (int i = 0; i < bytes; i++)
		p[big ? bytes - 1 - i : i] = v >> (8 * i);
}

void PCMFormat::read(const uint8_t* p, size_t stride, double* to, UInt32 frames) const
{
	if (law)
	{
		for (UInt32 i = 0; i < frames; i++, p += stride)
			to[i] = decodeLaw(*p, law == kAudioFormatULaw);
	}
	else if (isFloat && bits == 32)
	{
		for (UInt32 i = 0; i < frames; i++, p += stride)
		{
			float v;
			const uint32_t raw = load(p, 4, bigEndian);
			memcpy(&v, &raw, 4);
			to[i] = v;
		}
	}
	else if (isFloat)
	{
		for (UInt32 i = 0; i < frames; i++, p += stride)
		{
			const uint64_t raw = load(p, 8, bigEndian);
			memcpy(to + i, &raw, 8);
		}
	}
	else
	{
		const double scale = 1.0 / (uint64_t(1) << (fraction ? fraction : bits - 1));
		// Move the significant bits to the top of 32, then sign-extend down.
		const int up = 32 - (alignedHigh ? bytes * 8 : bits);
		for (UInt32 i = 0; i < frames; i++, p += stride)
		{
			uint32_t raw = uint32_t(load(p, bytes, bigEndian)) << up;
			if (!isSigned)
				raw ^= 0x80000000u;
			to[i] = (int32_t(raw) >> (32 - bits)) * scale;
		}
	}
}

void PCMFormat::write(const double* from, uint8_t* p, size_t stride, UInt32 frames) const
{
	if (law)
	{
		for (UInt32 i = 0; i < frames; i++, p += stride)
			*p = encodeLaw(from[i], law == kAudioFormatULaw);
	}
	else if (isFloat && bits == 32)
	{
		for (UInt32 i = 0; i < frames; i++, p += stride)
		{
			const float v = from[i];
			uint32_t raw;
			memcpy(&raw, &v, 4);
			store(p, raw, 4, bigEndian);
		}
	}
	else if (isFloat)
	{
		for (UInt32 i = 0; i < frames; i++, p += stride)
		{
			uint64_t raw;
			memcpy(&raw, from + i, 8);
			store(p, raw, 8, bigEndian);
		}
	}
	else
	{
		const double scale = uint64_t(1) << (fraction ? fraction : bits - 1);
		const double top = double(uint64_t(1) << (bits - 1)) - 1, bottom = -top - 1;
		const int shift = alignedHigh ? bytes * 8 - bits : 0;
		for (UInt32 i = 0; i < frames; i++, p += stride)
		{
			// Written so that NaN becomes silence.
			const double x = std::isnan(from[i]) ? 0 : std::min(top, std::max(bottom, std::rint(from[i] * scale)));
			int64_t v = int64_t(x);
			if (!isSigned)
				v += int64_t(1) << (bits - 1);
			store(p, uint64_t(v) << shift, bytes, bigEndian);
		}
	}
}

void PCMFormat::read(const AudioBufferList& list, UInt32 first, UInt32 channel, double* to, UInt32 frames) const
{
	const AudioBuffer& b = list.mBuffers[interleaved ? 0 : channel];
	read(static_cast<const uint8_t*>(b.mData) + size_t(first) * frameBytes() + (interleaved ? channel * bytes : 0), frameBytes(), to, frames);
}

void PCMFormat::write(const double* from, AudioBufferList& list, UInt32 first, UInt32 channel, UInt32 frames) const
{
	const AudioBuffer& b = list.mBuffers[interleaved ? 0 : channel];
	write(from, static_cast<uint8_t*>(b.mData) + size_t(first) * frameBytes() + (interleaved ? channel * bytes : 0), frameBytes(), frames);
}
