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

/* IEEE 754 binary16 conversions in software: the baseline x86-64 target has no
 * instructions for them. */
#ifndef ACCELERATE_HALF_H
#define ACCELERATE_HALF_H
#include <math.h>
#include <stdint.h>
#include <string.h>

static inline float half_to_float(uint16_t h)
{
	const uint32_t exponent = h >> 10 & 31, mantissa = h & 1023;
	uint32_t bits;
	float f;

	if (exponent == 0) /* zero or subnormal */
		return copysignf(mantissa * 0x1p-24f, h & 0x8000 ? -1.0f : 1.0f);
	bits = (uint32_t)(h & 0x8000) << 16 | (exponent == 31 ? 0x7f800000 : (exponent + 112) << 23) | mantissa << 13;
	memcpy(&f, &bits, sizeof f);
	return f;
}

/* Rounds to nearest, ties to even; NaN keeps its high payload bits and is quieted. */
static inline uint16_t float_to_half(float f)
{
	uint32_t bits, sign, magnitude;

	memcpy(&bits, &f, sizeof bits);
	sign = bits >> 16 & 0x8000;
	magnitude = bits & 0x7fffffff;
	if (magnitude > 0x7f800000)
		return sign | 0x7e00 | (magnitude >> 13 & 1023);
	if (magnitude >= 0x477ff000) /* at least 65520 rounds to infinity */
		return sign | 0x7c00;
	if (magnitude < 0x38800000) /* below 2^-14: a multiple of 2^-24 */
		return sign | (uint16_t)lrintf(fabsf(f) * 0x1p24f);
	magnitude -= 112u << 23;
	return sign | ((magnitude + 0xfff + (magnitude >> 13 & 1)) >> 13);
}
#endif
