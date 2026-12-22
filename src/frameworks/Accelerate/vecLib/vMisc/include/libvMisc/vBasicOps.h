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

#ifndef _vBasicOps_H_
#define _vBasicOps_H_
#include "vecLibTypes.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 64- and 128-bit integers occupy a whole register in its natural lane order.
 * Shift and rotate counts are taken from the least significant byte of the
 * factor; the "2" forms take one count from each 64-bit half. */
vUInt32 vLL128Shift(vUInt32 vA, vUInt8 vShiftFactor);
vUInt32 vLR128Shift(vUInt32 vA, vUInt8 vShiftFactor);
vUInt32 vLL64Shift(vUInt32 vA, vUInt8 vShiftFactor);
vUInt32 vLL64Shift2(vUInt32 vA, vUInt8 vShiftFactor);
vUInt32 vLR64Shift(vUInt32 vA, vUInt8 vShiftFactor);
vUInt32 vLR64Shift2(vUInt32 vA, vUInt8 vShiftFactor);
vUInt32 vA64Shift(vUInt32 vA, vUInt8 vShiftFactor);
vUInt32 vA64Shift2(vUInt32 vA, vUInt8 vShiftFactor);
vUInt32 vA128Shift(vUInt32 vA, vUInt8 vShiftFactor);
vUInt32 vL64Rotate(vUInt32 vA, vUInt8 vRotateFactor);
vUInt32 vR64Rotate(vUInt32 vA, vUInt8 vRotateFactor);
vUInt32 vL64Rotate2(vUInt32 vA, vUInt8 vRotateFactor);
vUInt32 vR64Rotate2(vUInt32 vA, vUInt8 vRotateFactor);
vUInt32 vL128Rotate(vUInt32 vA, vUInt8 vRotateFactor);
vUInt32 vR128Rotate(vUInt32 vA, vUInt8 vRotateFactor);
vUInt32 vU64AddS(vUInt32 vA, vUInt32 vB);
vSInt32 vS64AddS(vSInt32 vA, vSInt32 vB);
vUInt32 vU128Add(vUInt32 vA, vUInt32 vB);
vUInt32 vU128AddS(vUInt32 vA, vUInt32 vB);
vSInt32 vS128Add(vSInt32 vA, vSInt32 vB);
vSInt32 vS128AddS(vSInt32 vA, vSInt32 vB);
vUInt32 vU64SubS(vUInt32 vA, vUInt32 vB);
vSInt32 vS64SubS(vSInt32 vA, vSInt32 vB);
vUInt32 vU128Sub(vUInt32 vA, vUInt32 vB);
vUInt32 vU128SubS(vUInt32 vA, vUInt32 vB);
vSInt32 vS128Sub(vSInt32 vA, vSInt32 vB);
vSInt32 vS128SubS(vSInt32 vA, vSInt32 vB);
vUInt8 vU8HalfMultiply(vUInt8 vA, vUInt8 vB);
vSInt8 vS8HalfMultiply(vSInt8 vA, vSInt8 vB);
vUInt32 vU32HalfMultiply(vUInt32 vA, vUInt32 vB);
vSInt32 vS32HalfMultiply(vSInt32 vA, vSInt32 vB);
vUInt32 vU64HalfMultiply(vUInt32 vA, vUInt32 vB);
vSInt32 vS64HalfMultiply(vSInt32 vA, vSInt32 vB);
vUInt32 vU128HalfMultiply(vUInt32 vA, vUInt32 vB);
vSInt32 vS128HalfMultiply(vSInt32 vA, vSInt32 vB);
vUInt32 vU32FullMulEven(vUInt32 vA, vUInt32 vB);
vUInt32 vU32FullMulOdd(vUInt32 vA, vUInt32 vB);
vSInt32 vS32FullMulEven(vSInt32 vA, vSInt32 vB);
vSInt32 vS32FullMulOdd(vSInt32 vA, vSInt32 vB);
vUInt32 vU64FullMulEven(vUInt32 vA, vUInt32 vB);
vUInt32 vU64FullMulOdd(vUInt32 vA, vUInt32 vB);
vSInt32 vS64FullMulEven(vSInt32 vA, vSInt32 vB);
vSInt32 vS64FullMulOdd(vSInt32 vA, vSInt32 vB);
vUInt8 vU8Divide(vUInt8 vN, vUInt8 vD, vUInt8 *vRemainder);
vSInt8 vS8Divide(vSInt8 vN, vSInt8 vD, vSInt8 *vRemainder);
vUInt16 vU16Divide(vUInt16 vN, vUInt16 vD, vUInt16 *vRemainder);
vSInt16 vS16Divide(vSInt16 vN, vSInt16 vD, vSInt16 *vRemainder);
vUInt32 vU32Divide(vUInt32 vN, vUInt32 vD, vUInt32 *vRemainder);
vSInt32 vS32Divide(vSInt32 vN, vSInt32 vD, vSInt32 *vRemainder);
vUInt32 vU64Divide(vUInt32 vN, vUInt32 vD, vUInt32 *vRemainder);
vSInt32 vS64Divide(vSInt32 vN, vSInt32 vD, vSInt32 *vRemainder);
vUInt32 vU128Divide(vUInt32 vN, vUInt32 vD, vUInt32 *vRemainder);
vSInt32 vS128Divide(vSInt32 vN, vSInt32 vD, vSInt32 *vRemainder);
vUInt32 vU64Add(vUInt32 vA, vUInt32 vB);
vSInt32 vS64Add(vSInt32 vA, vSInt32 vB);
vUInt32 vU64Sub(vUInt32 vA, vUInt32 vB);
vSInt32 vS64Sub(vSInt32 vA, vSInt32 vB);
vUInt16 vU16HalfMultiply(vUInt16 vA, vUInt16 vB);
vSInt16 vS16HalfMultiply(vSInt16 vA, vSInt16 vB);

#ifdef __cplusplus
}
#endif

#endif
