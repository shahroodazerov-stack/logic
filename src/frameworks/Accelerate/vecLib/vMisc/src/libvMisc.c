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


#include <libvMisc/libvMisc.h>
#include <stdlib.h>
#include <stdio.h>

static int verbose = 0;

__attribute__((constructor))
static void initme(void) {
    verbose = getenv("STUB_VERBOSE") != NULL;
}

void* __cblas_isamax(void)
{
    if (verbose) puts("STUB: __cblas_isamax called");
    return NULL;
}

void* __cblas_sasum(void)
{
    if (verbose) puts("STUB: __cblas_sasum called");
    return NULL;
}

void* __cblas_saxpy(void)
{
    if (verbose) puts("STUB: __cblas_saxpy called");
    return NULL;
}

void* __cblas_sgemm(void)
{
    if (verbose) puts("STUB: __cblas_sgemm called");
    return NULL;
}

void* __cblas_sgemv(void)
{
    if (verbose) puts("STUB: __cblas_sgemv called");
    return NULL;
}

void* __cblas_srot(void)
{
    if (verbose) puts("STUB: __cblas_srot called");
    return NULL;
}

void* __cblas_sscal(void)
{
    if (verbose) puts("STUB: __cblas_sscal called");
    return NULL;
}

void* __cblas_sswap(void)
{
    if (verbose) puts("STUB: __cblas_sswap called");
    return NULL;
}

void* dMultMatMat_16x16(void)
{
    if (verbose) puts("STUB: dMultMatMat_16x16 called");
    return NULL;
}

void* dMultMatMat_32x32(void)
{
    if (verbose) puts("STUB: dMultMatMat_32x32 called");
    return NULL;
}

void* dMultMatMat_4x4(void)
{
    if (verbose) puts("STUB: dMultMatMat_4x4 called");
    return NULL;
}

void* dMultMatMat_8x8(void)
{
    if (verbose) puts("STUB: dMultMatMat_8x8 called");
    return NULL;
}

void* dMultMatVec_16x16(void)
{
    if (verbose) puts("STUB: dMultMatVec_16x16 called");
    return NULL;
}

void* dMultMatVec_32x32(void)
{
    if (verbose) puts("STUB: dMultMatVec_32x32 called");
    return NULL;
}

void* dMultMatVec_4x4(void)
{
    if (verbose) puts("STUB: dMultMatVec_4x4 called");
    return NULL;
}

void* dMultMatVec_8x8(void)
{
    if (verbose) puts("STUB: dMultMatVec_8x8 called");
    return NULL;
}

void* dMultVecMat_16x16(void)
{
    if (verbose) puts("STUB: dMultVecMat_16x16 called");
    return NULL;
}

void* dMultVecMat_32x32(void)
{
    if (verbose) puts("STUB: dMultVecMat_32x32 called");
    return NULL;
}

void* dMultVecMat_4x4(void)
{
    if (verbose) puts("STUB: dMultVecMat_4x4 called");
    return NULL;
}

void* dMultVecMat_8x8(void)
{
    if (verbose) puts("STUB: dMultVecMat_8x8 called");
    return NULL;
}

void* sMultMatMat_16x16(void)
{
    if (verbose) puts("STUB: sMultMatMat_16x16 called");
    return NULL;
}

void* sMultMatMat_32x32(void)
{
    if (verbose) puts("STUB: sMultMatMat_32x32 called");
    return NULL;
}

void* sMultMatMat_4x4(void)
{
    if (verbose) puts("STUB: sMultMatMat_4x4 called");
    return NULL;
}

void* sMultMatMat_8x8(void)
{
    if (verbose) puts("STUB: sMultMatMat_8x8 called");
    return NULL;
}

void* sMultMatVec_16x16(void)
{
    if (verbose) puts("STUB: sMultMatVec_16x16 called");
    return NULL;
}

void* sMultMatVec_32x32(void)
{
    if (verbose) puts("STUB: sMultMatVec_32x32 called");
    return NULL;
}

void* sMultMatVec_4x4(void)
{
    if (verbose) puts("STUB: sMultMatVec_4x4 called");
    return NULL;
}

void* sMultMatVec_8x8(void)
{
    if (verbose) puts("STUB: sMultMatVec_8x8 called");
    return NULL;
}

void* sMultVecMat_16x16(void)
{
    if (verbose) puts("STUB: sMultVecMat_16x16 called");
    return NULL;
}

void* sMultVecMat_32x32(void)
{
    if (verbose) puts("STUB: sMultVecMat_32x32 called");
    return NULL;
}

void* sMultVecMat_4x4(void)
{
    if (verbose) puts("STUB: sMultVecMat_4x4 called");
    return NULL;
}

void* sMultVecMat_8x8(void)
{
    if (verbose) puts("STUB: sMultVecMat_8x8 called");
    return NULL;
}

void* vA1024Shift(void)
{
    if (verbose) puts("STUB: vA1024Shift called");
    return NULL;
}

void* vA128Shift(void)
{
    if (verbose) puts("STUB: vA128Shift called");
    return NULL;
}

void* vA256Shift(void)
{
    if (verbose) puts("STUB: vA256Shift called");
    return NULL;
}

void* vA512Shift(void)
{
    if (verbose) puts("STUB: vA512Shift called");
    return NULL;
}

void* vA64Shift(void)
{
    if (verbose) puts("STUB: vA64Shift called");
    return NULL;
}

void* vA64Shift2(void)
{
    if (verbose) puts("STUB: vA64Shift2 called");
    return NULL;
}

void* vIsamax(void)
{
    if (verbose) puts("STUB: vIsamax called");
    return NULL;
}

void* vIsamin(void)
{
    if (verbose) puts("STUB: vIsamin called");
    return NULL;
}

void* vIsmax(void)
{
    if (verbose) puts("STUB: vIsmax called");
    return NULL;
}

void* vIsmin(void)
{
    if (verbose) puts("STUB: vIsmin called");
    return NULL;
}

void* vL1024Rotate(void)
{
    if (verbose) puts("STUB: vL1024Rotate called");
    return NULL;
}

void* vL128Rotate(void)
{
    if (verbose) puts("STUB: vL128Rotate called");
    return NULL;
}

void* vL256Rotate(void)
{
    if (verbose) puts("STUB: vL256Rotate called");
    return NULL;
}

void* vL512Rotate(void)
{
    if (verbose) puts("STUB: vL512Rotate called");
    return NULL;
}

void* vL64Rotate(void)
{
    if (verbose) puts("STUB: vL64Rotate called");
    return NULL;
}

void* vL64Rotate2(void)
{
    if (verbose) puts("STUB: vL64Rotate2 called");
    return NULL;
}

void* vLL1024Shift(void)
{
    if (verbose) puts("STUB: vLL1024Shift called");
    return NULL;
}

void* vLL128Shift(void)
{
    if (verbose) puts("STUB: vLL128Shift called");
    return NULL;
}

void* vLL256Shift(void)
{
    if (verbose) puts("STUB: vLL256Shift called");
    return NULL;
}

void* vLL512Shift(void)
{
    if (verbose) puts("STUB: vLL512Shift called");
    return NULL;
}

void* vLL64Shift(void)
{
    if (verbose) puts("STUB: vLL64Shift called");
    return NULL;
}

void* vLL64Shift2(void)
{
    if (verbose) puts("STUB: vLL64Shift2 called");
    return NULL;
}

void* vLR1024Shift(void)
{
    if (verbose) puts("STUB: vLR1024Shift called");
    return NULL;
}

void* vLR128Shift(void)
{
    if (verbose) puts("STUB: vLR128Shift called");
    return NULL;
}

void* vLR256Shift(void)
{
    if (verbose) puts("STUB: vLR256Shift called");
    return NULL;
}

void* vLR512Shift(void)
{
    if (verbose) puts("STUB: vLR512Shift called");
    return NULL;
}

void* vLR64Shift(void)
{
    if (verbose) puts("STUB: vLR64Shift called");
    return NULL;
}

void* vLR64Shift2(void)
{
    if (verbose) puts("STUB: vLR64Shift2 called");
    return NULL;
}

void* vMultMatMat_16x16(void)
{
    if (verbose) puts("STUB: vMultMatMat_16x16 called");
    return NULL;
}

void* vMultMatMat_32x32(void)
{
    if (verbose) puts("STUB: vMultMatMat_32x32 called");
    return NULL;
}

void* vMultMatMat_4x4(void)
{
    if (verbose) puts("STUB: vMultMatMat_4x4 called");
    return NULL;
}

void* vMultMatMat_8x8(void)
{
    if (verbose) puts("STUB: vMultMatMat_8x8 called");
    return NULL;
}

void* vMultMatVec_16x16(void)
{
    if (verbose) puts("STUB: vMultMatVec_16x16 called");
    return NULL;
}

void* vMultMatVec_32x32(void)
{
    if (verbose) puts("STUB: vMultMatVec_32x32 called");
    return NULL;
}

void* vMultMatVec_4x4(void)
{
    if (verbose) puts("STUB: vMultMatVec_4x4 called");
    return NULL;
}

void* vMultMatVec_8x8(void)
{
    if (verbose) puts("STUB: vMultMatVec_8x8 called");
    return NULL;
}

void* vMultVecMat_16x16(void)
{
    if (verbose) puts("STUB: vMultVecMat_16x16 called");
    return NULL;
}

void* vMultVecMat_32x32(void)
{
    if (verbose) puts("STUB: vMultVecMat_32x32 called");
    return NULL;
}

void* vMultVecMat_4x4(void)
{
    if (verbose) puts("STUB: vMultVecMat_4x4 called");
    return NULL;
}

void* vMultVecMat_8x8(void)
{
    if (verbose) puts("STUB: vMultVecMat_8x8 called");
    return NULL;
}

void* vR1024Rotate(void)
{
    if (verbose) puts("STUB: vR1024Rotate called");
    return NULL;
}

void* vR128Rotate(void)
{
    if (verbose) puts("STUB: vR128Rotate called");
    return NULL;
}

void* vR256Rotate(void)
{
    if (verbose) puts("STUB: vR256Rotate called");
    return NULL;
}

void* vR512Rotate(void)
{
    if (verbose) puts("STUB: vR512Rotate called");
    return NULL;
}

void* vR64Rotate(void)
{
    if (verbose) puts("STUB: vR64Rotate called");
    return NULL;
}

void* vR64Rotate2(void)
{
    if (verbose) puts("STUB: vR64Rotate2 called");
    return NULL;
}

void* vS1024Add(void)
{
    if (verbose) puts("STUB: vS1024Add called");
    return NULL;
}

void* vS1024AddS(void)
{
    if (verbose) puts("STUB: vS1024AddS called");
    return NULL;
}

void* vS1024Divide(void)
{
    if (verbose) puts("STUB: vS1024Divide called");
    return NULL;
}

void* vS1024HalfMultiply(void)
{
    if (verbose) puts("STUB: vS1024HalfMultiply called");
    return NULL;
}

void* vS1024Mod(void)
{
    if (verbose) puts("STUB: vS1024Mod called");
    return NULL;
}

void* vS1024Neg(void)
{
    if (verbose) puts("STUB: vS1024Neg called");
    return NULL;
}

void* vS1024Sub(void)
{
    if (verbose) puts("STUB: vS1024Sub called");
    return NULL;
}

void* vS1024SubS(void)
{
    if (verbose) puts("STUB: vS1024SubS called");
    return NULL;
}

void* vS128Add(void)
{
    if (verbose) puts("STUB: vS128Add called");
    return NULL;
}

void* vS128AddS(void)
{
    if (verbose) puts("STUB: vS128AddS called");
    return NULL;
}

void* vS128Divide(void)
{
    if (verbose) puts("STUB: vS128Divide called");
    return NULL;
}

void* vS128FullMultiply(void)
{
    if (verbose) puts("STUB: vS128FullMultiply called");
    return NULL;
}

void* vS128HalfMultiply(void)
{
    if (verbose) puts("STUB: vS128HalfMultiply called");
    return NULL;
}

void* vS128Neg(void)
{
    if (verbose) puts("STUB: vS128Neg called");
    return NULL;
}

void* vS128Sub(void)
{
    if (verbose) puts("STUB: vS128Sub called");
    return NULL;
}

void* vS128SubS(void)
{
    if (verbose) puts("STUB: vS128SubS called");
    return NULL;
}

void* vS16Divide(void)
{
    if (verbose) puts("STUB: vS16Divide called");
    return NULL;
}

void* vS16HalfMultiply(void)
{
    if (verbose) puts("STUB: vS16HalfMultiply called");
    return NULL;
}

void* vS256Add(void)
{
    if (verbose) puts("STUB: vS256Add called");
    return NULL;
}

void* vS256AddS(void)
{
    if (verbose) puts("STUB: vS256AddS called");
    return NULL;
}

void* vS256Divide(void)
{
    if (verbose) puts("STUB: vS256Divide called");
    return NULL;
}

void* vS256FullMultiply(void)
{
    if (verbose) puts("STUB: vS256FullMultiply called");
    return NULL;
}

void* vS256HalfMultiply(void)
{
    if (verbose) puts("STUB: vS256HalfMultiply called");
    return NULL;
}

void* vS256Mod(void)
{
    if (verbose) puts("STUB: vS256Mod called");
    return NULL;
}

void* vS256Neg(void)
{
    if (verbose) puts("STUB: vS256Neg called");
    return NULL;
}

void* vS256Sub(void)
{
    if (verbose) puts("STUB: vS256Sub called");
    return NULL;
}

void* vS256SubS(void)
{
    if (verbose) puts("STUB: vS256SubS called");
    return NULL;
}

void* vS32Divide(void)
{
    if (verbose) puts("STUB: vS32Divide called");
    return NULL;
}

void* vS32FullMulEven(void)
{
    if (verbose) puts("STUB: vS32FullMulEven called");
    return NULL;
}

void* vS32FullMulOdd(void)
{
    if (verbose) puts("STUB: vS32FullMulOdd called");
    return NULL;
}

void* vS32HalfMultiply(void)
{
    if (verbose) puts("STUB: vS32HalfMultiply called");
    return NULL;
}

void* vS512Add(void)
{
    if (verbose) puts("STUB: vS512Add called");
    return NULL;
}

void* vS512AddS(void)
{
    if (verbose) puts("STUB: vS512AddS called");
    return NULL;
}

void* vS512Divide(void)
{
    if (verbose) puts("STUB: vS512Divide called");
    return NULL;
}

void* vS512FullMultiply(void)
{
    if (verbose) puts("STUB: vS512FullMultiply called");
    return NULL;
}

void* vS512HalfMultiply(void)
{
    if (verbose) puts("STUB: vS512HalfMultiply called");
    return NULL;
}

void* vS512Mod(void)
{
    if (verbose) puts("STUB: vS512Mod called");
    return NULL;
}

void* vS512Neg(void)
{
    if (verbose) puts("STUB: vS512Neg called");
    return NULL;
}

void* vS512Sub(void)
{
    if (verbose) puts("STUB: vS512Sub called");
    return NULL;
}

void* vS512SubS(void)
{
    if (verbose) puts("STUB: vS512SubS called");
    return NULL;
}

void* vS64Add(void)
{
    if (verbose) puts("STUB: vS64Add called");
    return NULL;
}

void* vS64AddS(void)
{
    if (verbose) puts("STUB: vS64AddS called");
    return NULL;
}

void* vS64Divide(void)
{
    if (verbose) puts("STUB: vS64Divide called");
    return NULL;
}

void* vS64FullMulEven(void)
{
    if (verbose) puts("STUB: vS64FullMulEven called");
    return NULL;
}

void* vS64FullMulOdd(void)
{
    if (verbose) puts("STUB: vS64FullMulOdd called");
    return NULL;
}

void* vS64HalfMultiply(void)
{
    if (verbose) puts("STUB: vS64HalfMultiply called");
    return NULL;
}

void* vS64Neg(void)
{
    if (verbose) puts("STUB: vS64Neg called");
    return NULL;
}

void* vS64Sub(void)
{
    if (verbose) puts("STUB: vS64Sub called");
    return NULL;
}

void* vS64SubS(void)
{
    if (verbose) puts("STUB: vS64SubS called");
    return NULL;
}

void* vS8Divide(void)
{
    if (verbose) puts("STUB: vS8Divide called");
    return NULL;
}

void* vS8HalfMultiply(void)
{
    if (verbose) puts("STUB: vS8HalfMultiply called");
    return NULL;
}

void* vSasum(void)
{
    if (verbose) puts("STUB: vSasum called");
    return NULL;
}

void* vSaxpy(void)
{
    if (verbose) puts("STUB: vSaxpy called");
    return NULL;
}

void* vScopy(void)
{
    if (verbose) puts("STUB: vScopy called");
    return NULL;
}

void* vSdot(void)
{
    if (verbose) puts("STUB: vSdot called");
    return NULL;
}

void* vSgeadd(void)
{
    if (verbose) puts("STUB: vSgeadd called");
    return NULL;
}

void* vSgemm(void)
{
    if (verbose) puts("STUB: vSgemm called");
    return NULL;
}

void* vSgemtx(void)
{
    if (verbose) puts("STUB: vSgemtx called");
    return NULL;
}

void* vSgemul(void)
{
    if (verbose) puts("STUB: vSgemul called");
    return NULL;
}

void* vSgemv(void)
{
    if (verbose) puts("STUB: vSgemv called");
    return NULL;
}

void* vSgemx(void)
{
    if (verbose) puts("STUB: vSgemx called");
    return NULL;
}

void* vSgesub(void)
{
    if (verbose) puts("STUB: vSgesub called");
    return NULL;
}

void* vSgetmi(void)
{
    if (verbose) puts("STUB: vSgetmi called");
    return NULL;
}

void* vSgetmo(void)
{
    if (verbose) puts("STUB: vSgetmo called");
    return NULL;
}

void* vSgevv(void)
{
    if (verbose) puts("STUB: vSgevv called");
    return NULL;
}

void* vSnaxpy(void)
{
    if (verbose) puts("STUB: vSnaxpy called");
    return NULL;
}

void* vSndot(void)
{
    if (verbose) puts("STUB: vSndot called");
    return NULL;
}

void* vSnorm2(void)
{
    if (verbose) puts("STUB: vSnorm2 called");
    return NULL;
}

void* vSnrm2(void)
{
    if (verbose) puts("STUB: vSnrm2 called");
    return NULL;
}

void* vSrot(void)
{
    if (verbose) puts("STUB: vSrot called");
    return NULL;
}

void* vSscal(void)
{
    if (verbose) puts("STUB: vSscal called");
    return NULL;
}

void* vSsum(void)
{
    if (verbose) puts("STUB: vSsum called");
    return NULL;
}

void* vSswap(void)
{
    if (verbose) puts("STUB: vSswap called");
    return NULL;
}

void* vSyax(void)
{
    if (verbose) puts("STUB: vSyax called");
    return NULL;
}

void* vSzaxpy(void)
{
    if (verbose) puts("STUB: vSzaxpy called");
    return NULL;
}

void* vU1024Add(void)
{
    if (verbose) puts("STUB: vU1024Add called");
    return NULL;
}

void* vU1024AddS(void)
{
    if (verbose) puts("STUB: vU1024AddS called");
    return NULL;
}

void* vU1024Divide(void)
{
    if (verbose) puts("STUB: vU1024Divide called");
    return NULL;
}

void* vU1024HalfMultiply(void)
{
    if (verbose) puts("STUB: vU1024HalfMultiply called");
    return NULL;
}

void* vU1024Mod(void)
{
    if (verbose) puts("STUB: vU1024Mod called");
    return NULL;
}

void* vU1024Neg(void)
{
    if (verbose) puts("STUB: vU1024Neg called");
    return NULL;
}

void* vU1024Sub(void)
{
    if (verbose) puts("STUB: vU1024Sub called");
    return NULL;
}

void* vU1024SubS(void)
{
    if (verbose) puts("STUB: vU1024SubS called");
    return NULL;
}

void* vU128Add(void)
{
    if (verbose) puts("STUB: vU128Add called");
    return NULL;
}

void* vU128AddS(void)
{
    if (verbose) puts("STUB: vU128AddS called");
    return NULL;
}

void* vU128Divide(void)
{
    if (verbose) puts("STUB: vU128Divide called");
    return NULL;
}

void* vU128FullMultiply(void)
{
    if (verbose) puts("STUB: vU128FullMultiply called");
    return NULL;
}

void* vU128HalfMultiply(void)
{
    if (verbose) puts("STUB: vU128HalfMultiply called");
    return NULL;
}

void* vU128Neg(void)
{
    if (verbose) puts("STUB: vU128Neg called");
    return NULL;
}

void* vU128Sub(void)
{
    if (verbose) puts("STUB: vU128Sub called");
    return NULL;
}

void* vU128SubS(void)
{
    if (verbose) puts("STUB: vU128SubS called");
    return NULL;
}

void* vU16Divide(void)
{
    if (verbose) puts("STUB: vU16Divide called");
    return NULL;
}

void* vU16HalfMultiply(void)
{
    if (verbose) puts("STUB: vU16HalfMultiply called");
    return NULL;
}

void* vU256Add(void)
{
    if (verbose) puts("STUB: vU256Add called");
    return NULL;
}

void* vU256AddS(void)
{
    if (verbose) puts("STUB: vU256AddS called");
    return NULL;
}

void* vU256Divide(void)
{
    if (verbose) puts("STUB: vU256Divide called");
    return NULL;
}

void* vU256FullMultiply(void)
{
    if (verbose) puts("STUB: vU256FullMultiply called");
    return NULL;
}

void* vU256HalfMultiply(void)
{
    if (verbose) puts("STUB: vU256HalfMultiply called");
    return NULL;
}

void* vU256Mod(void)
{
    if (verbose) puts("STUB: vU256Mod called");
    return NULL;
}

void* vU256Neg(void)
{
    if (verbose) puts("STUB: vU256Neg called");
    return NULL;
}

void* vU256Sub(void)
{
    if (verbose) puts("STUB: vU256Sub called");
    return NULL;
}

void* vU256SubS(void)
{
    if (verbose) puts("STUB: vU256SubS called");
    return NULL;
}

void* vU32Divide(void)
{
    if (verbose) puts("STUB: vU32Divide called");
    return NULL;
}

void* vU32FullMulEven(void)
{
    if (verbose) puts("STUB: vU32FullMulEven called");
    return NULL;
}

void* vU32FullMulOdd(void)
{
    if (verbose) puts("STUB: vU32FullMulOdd called");
    return NULL;
}

void* vU32HalfMultiply(void)
{
    if (verbose) puts("STUB: vU32HalfMultiply called");
    return NULL;
}

void* vU512Add(void)
{
    if (verbose) puts("STUB: vU512Add called");
    return NULL;
}

void* vU512AddS(void)
{
    if (verbose) puts("STUB: vU512AddS called");
    return NULL;
}

void* vU512Divide(void)
{
    if (verbose) puts("STUB: vU512Divide called");
    return NULL;
}

void* vU512FullMultiply(void)
{
    if (verbose) puts("STUB: vU512FullMultiply called");
    return NULL;
}

void* vU512HalfMultiply(void)
{
    if (verbose) puts("STUB: vU512HalfMultiply called");
    return NULL;
}

void* vU512Mod(void)
{
    if (verbose) puts("STUB: vU512Mod called");
    return NULL;
}

void* vU512Neg(void)
{
    if (verbose) puts("STUB: vU512Neg called");
    return NULL;
}

void* vU512Sub(void)
{
    if (verbose) puts("STUB: vU512Sub called");
    return NULL;
}

void* vU512SubS(void)
{
    if (verbose) puts("STUB: vU512SubS called");
    return NULL;
}

void* vU64Add(void)
{
    if (verbose) puts("STUB: vU64Add called");
    return NULL;
}

void* vU64AddS(void)
{
    if (verbose) puts("STUB: vU64AddS called");
    return NULL;
}

void* vU64Divide(void)
{
    if (verbose) puts("STUB: vU64Divide called");
    return NULL;
}

void* vU64FullMulEven(void)
{
    if (verbose) puts("STUB: vU64FullMulEven called");
    return NULL;
}

void* vU64FullMulOdd(void)
{
    if (verbose) puts("STUB: vU64FullMulOdd called");
    return NULL;
}

void* vU64HalfMultiply(void)
{
    if (verbose) puts("STUB: vU64HalfMultiply called");
    return NULL;
}

void* vU64Neg(void)
{
    if (verbose) puts("STUB: vU64Neg called");
    return NULL;
}

void* vU64Sub(void)
{
    if (verbose) puts("STUB: vU64Sub called");
    return NULL;
}

void* vU64SubS(void)
{
    if (verbose) puts("STUB: vU64SubS called");
    return NULL;
}

void* vU8Divide(void)
{
    if (verbose) puts("STUB: vU8Divide called");
    return NULL;
}

void* vU8HalfMultiply(void)
{
    if (verbose) puts("STUB: vU8HalfMultiply called");
    return NULL;
}

void* vec_sdot(void)
{
    if (verbose) puts("STUB: vec_sdot called");
    return NULL;
}

