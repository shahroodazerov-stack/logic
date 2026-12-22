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

#ifndef _vBigNum_H_
#define _vBigNum_H_
#include "vecLibTypes.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Wide integers, least significant word at the lowest address. */
typedef union vU128 {
	vUInt32 v;
	struct { uint32_t LSW, d3, d2; uint32_t MSW; } s;
} vU128;
typedef union vU256 {
	vUInt32 v[2];
	struct { vUInt32 LSV, MSV; } vs;
	struct { uint32_t LSW, d7, d6, d5, d4, d3, d2; uint32_t MSW; } s;
} vU256;
typedef union vU512 {
	vUInt32 v[4];
	struct { vUInt32 LSV, v3, v2, MSV; } vs;
	struct { uint32_t LSW, d15, d14, d13, d12, d11, d10, d9, d8, d7, d6, d5, d4, d3, d2; uint32_t MSW; } s;
} vU512;
typedef union vU1024 {
	vUInt32 v[8];
	struct { vUInt32 LSV, v7, v6, v5, v4, v3, v2, MSV; } vs;
	struct { uint32_t LSW, d31, d30, d29, d28, d27, d26, d25, d24, d23, d22, d21, d20, d19, d18, d17, d16, d15, d14, d13, d12, d11, d10, d9, d8, d7, d6, d5, d4, d3, d2; uint32_t MSW; } s;
} vU1024;
typedef union vS128 {
	vSInt32 v;
	struct { uint32_t LSW, d3, d2; int32_t MSW; } s;
} vS128;
typedef union vS256 {
	vSInt32 v[2];
	struct { vSInt32 LSV, MSV; } vs;
	struct { uint32_t LSW, d7, d6, d5, d4, d3, d2; int32_t MSW; } s;
} vS256;
typedef union vS512 {
	vSInt32 v[4];
	struct { vSInt32 LSV, v3, v2, MSV; } vs;
	struct { uint32_t LSW, d15, d14, d13, d12, d11, d10, d9, d8, d7, d6, d5, d4, d3, d2; int32_t MSW; } s;
} vS512;
typedef union vS1024 {
	vSInt32 v[8];
	struct { vSInt32 LSV, v7, v6, v5, v4, v3, v2, MSV; } vs;
	struct { uint32_t LSW, d31, d30, d29, d28, d27, d26, d25, d24, d23, d22, d21, d20, d19, d18, d17, d16, d15, d14, d13, d12, d11, d10, d9, d8, d7, d6, d5, d4, d3, d2; int32_t MSW; } s;
} vS1024;

void vLL256Shift(const vU256 *a, uint32_t shiftAmount, vU256 *result);
void vLR256Shift(const vU256 *a, uint32_t shiftAmount, vU256 *result);
void vA256Shift(const vS256 *a, uint32_t shiftAmount, vS256 *result);
void vLL512Shift(const vU512 *a, uint32_t shiftAmount, vU512 *result);
void vLR512Shift(const vU512 *a, uint32_t shiftAmount, vU512 *result);
void vA512Shift(const vS512 *a, uint32_t shiftAmount, vS512 *result);
void vLL1024Shift(const vU1024 *a, uint32_t shiftAmount, vU1024 *result);
void vLR1024Shift(const vU1024 *a, uint32_t shiftAmount, vU1024 *result);
void vA1024Shift(const vS1024 *a, uint32_t shiftAmount, vS1024 *result);
void vL256Rotate(const vU256 *a, uint32_t rotateAmount, vU256 *result);
void vR256Rotate(const vU256 *a, uint32_t rotateAmount, vU256 *result);
void vL512Rotate(const vU512 *a, uint32_t rotateAmount, vU512 *result);
void vR512Rotate(const vU512 *a, uint32_t rotateAmount, vU512 *result);
void vL1024Rotate(const vU1024 *a, uint32_t rotateAmount, vU1024 *result);
void vR1024Rotate(const vU1024 *a, uint32_t rotateAmount, vU1024 *result);
void vU256Add(const vU256 *a, const vU256 *b, vU256 *result);
void vU256AddS(const vU256 *a, const vU256 *b, vU256 *result);
void vS256Add(const vS256 *a, const vS256 *b, vS256 *result);
void vS256AddS(const vS256 *a, const vS256 *b, vS256 *result);
void vU512Add(const vU512 *a, const vU512 *b, vU512 *result);
void vU512AddS(const vU512 *a, const vU512 *b, vU512 *result);
void vS512Add(const vS512 *a, const vS512 *b, vS512 *result);
void vS512AddS(const vS512 *a, const vS512 *b, vS512 *result);
void vU1024Add(const vU1024 *a, const vU1024 *b, vU1024 *result);
void vU1024AddS(const vU1024 *a, const vU1024 *b, vU1024 *result);
void vS1024Add(const vS1024 *a, const vS1024 *b, vS1024 *result);
void vS1024AddS(const vS1024 *a, const vS1024 *b, vS1024 *result);
void vU256Sub(const vU256 *a, const vU256 *b, vU256 *result);
void vU256SubS(const vU256 *a, const vU256 *b, vU256 *result);
void vS256Sub(const vS256 *a, const vS256 *b, vS256 *result);
void vS256SubS(const vS256 *a, const vS256 *b, vS256 *result);
void vU512Sub(const vU512 *a, const vU512 *b, vU512 *result);
void vU512SubS(const vU512 *a, const vU512 *b, vU512 *result);
void vS512Sub(const vS512 *a, const vS512 *b, vS512 *result);
void vS512SubS(const vS512 *a, const vS512 *b, vS512 *result);
void vU1024Sub(const vU1024 *a, const vU1024 *b, vU1024 *result);
void vU1024SubS(const vU1024 *a, const vU1024 *b, vU1024 *result);
void vS1024Sub(const vS1024 *a, const vS1024 *b, vS1024 *result);
void vS1024SubS(const vS1024 *a, const vS1024 *b, vS1024 *result);
void vU256Neg(const vU256 *a, vU256 *result);
void vS256Neg(const vS256 *a, vS256 *result);
void vU512Neg(const vU512 *a, vU512 *result);
void vS512Neg(const vS512 *a, vS512 *result);
void vU1024Neg(const vU1024 *a, vU1024 *result);
void vS1024Neg(const vS1024 *a, vS1024 *result);
void vU256Mod(const vU256 *numerator, const vU256 *divisor, vU256 *remainder);
void vS256Mod(const vS256 *numerator, const vS256 *divisor, vS256 *remainder);
void vU512Mod(const vU512 *numerator, const vU512 *divisor, vU512 *remainder);
void vS512Mod(const vS512 *numerator, const vS512 *divisor, vS512 *remainder);
void vU1024Mod(const vU1024 *numerator, const vU1024 *divisor, vU1024 *remainder);
void vS1024Mod(const vS1024 *numerator, const vS1024 *divisor, vS1024 *remainder);
void vU256HalfMultiply(const vU256 *a, const vU256 *b, vU256 *result);
void vS256HalfMultiply(const vS256 *a, const vS256 *b, vS256 *result);
void vU512HalfMultiply(const vU512 *a, const vU512 *b, vU512 *result);
void vS512HalfMultiply(const vS512 *a, const vS512 *b, vS512 *result);
void vU1024HalfMultiply(const vU1024 *a, const vU1024 *b, vU1024 *result);
void vS1024HalfMultiply(const vS1024 *a, const vS1024 *b, vS1024 *result);
void vU128FullMultiply(const vU128 *a, const vU128 *b, vU256 *result);
void vS128FullMultiply(const vS128 *a, const vS128 *b, vS256 *result);
void vU256FullMultiply(const vU256 *a, const vU256 *b, vU512 *result);
void vS256FullMultiply(const vS256 *a, const vS256 *b, vS512 *result);
void vU512FullMultiply(const vU512 *a, const vU512 *b, vU1024 *result);
void vS512FullMultiply(const vS512 *a, const vS512 *b, vS1024 *result);
void vU256Divide(const vU256 *numerator, const vU256 *divisor, vU256 *result, vU256 *remainder);
void vS256Divide(const vS256 *numerator, const vS256 *divisor, vS256 *result, vS256 *remainder);
void vU512Divide(const vU512 *numerator, const vU512 *divisor, vU512 *result, vU512 *remainder);
void vS512Divide(const vS512 *numerator, const vS512 *divisor, vS512 *result, vS512 *remainder);
void vU1024Divide(const vU1024 *numerator, const vU1024 *divisor, vU1024 *result, vU1024 *remainder);
void vS1024Divide(const vS1024 *numerator, const vS1024 *divisor, vS1024 *result, vS1024 *remainder);
vUInt32 vU64Neg(vUInt32 vA);
vSInt32 vS64Neg(vSInt32 vA);
vUInt32 vU128Neg(vUInt32 vA);
vSInt32 vS128Neg(vSInt32 vA);

#ifdef __cplusplus
}
#endif

#endif
