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

#ifndef _vectorOps_H_
#define _vectorOps_H_
#include "vecLibTypes.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Element counts are multiples of 4; matrices are row-major and contiguous. */
int32_t vIsamax(int32_t count, const vFloat *x);
int32_t vIsamin(int32_t count, const vFloat *x);
int32_t vIsmax(int32_t count, const vFloat *x);
int32_t vIsmin(int32_t count, const vFloat *x);
float vSasum(int32_t count, const vFloat *x);
float vSsum(int32_t count, const vFloat *x);
void vSaxpy(int32_t n, float alpha, const vFloat *x, vFloat *y);
void vSnaxpy(int32_t n, int32_t m, const vFloat *a, const vFloat *x, vFloat *y);
void vScopy(int32_t n, const vFloat *x, vFloat *y);
float vSdot(int32_t n, const vFloat *x, const vFloat *y);
void vSndot(int32_t n, int32_t m, float *s, int32_t isw, const vFloat *x, const vFloat *y);
float vSnrm2(int32_t count, const vFloat *x);
float vSnorm2(int32_t count, const vFloat *x);
void vSrot(int32_t n, vFloat *x, vFloat *y, float c, float s);
void vSscal(int32_t n, float alpha, vFloat *x);
void vSswap(int32_t n, vFloat *x, vFloat *y);
void vSyax(int32_t n, float alpha, const vFloat *x, vFloat *y);
void vSzaxpy(int32_t n, float alpha, const vFloat *x, const vFloat *y, vFloat *z);
void vSgemv(char forma, int32_t m, int32_t n, float alpha, const vFloat *a, const vFloat *x, float beta, vFloat *y);
void vSgemx(int32_t m, int32_t n, float alpha, const vFloat *a, const vFloat *x, vFloat *y);
void vSgemtx(int32_t m, int32_t n, float alpha, const vFloat *a, const vFloat *x, vFloat *y);
void vSgeadd(int32_t height, int32_t width, const vFloat *a, char forma, const vFloat *b, char formb, vFloat *c);
void vSgesub(int32_t height, int32_t width, const vFloat *a, char forma, const vFloat *b, char formb, vFloat *c);
void vSgemul(int32_t l, int32_t m, int32_t n, const vFloat *a, char forma, const vFloat *b, char formb, vFloat *matrix);
void vSgemm(int32_t l, int32_t m, int32_t n, const vFloat *a, char forma, const vFloat *b, char formb, vFloat *c, float alpha, float beta, vFloat *matrix);
void vSgetmi(int32_t size, vFloat *x);
void vSgetmo(int32_t height, int32_t width, const vFloat *x, vFloat *y);
void vSgevv(int32_t l, int32_t n, const vFloat *A, const vFloat *B, vFloat *M);

#ifdef __cplusplus
}
#endif

#endif
