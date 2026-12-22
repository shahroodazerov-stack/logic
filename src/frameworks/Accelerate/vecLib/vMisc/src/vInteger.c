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

/* vBasicOps and vBigNum: integers from 8 to 1024 bits. The wide ones are arrays
 * of 32-bit limbs, least significant first, which is also their memory layout
 * inside a vector register on a little-endian machine. */
#include <libvMisc/libvMisc.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

enum { MAX_LIMBS = 32 };

static bool negative(const uint32_t *a, int n) { return a[n - 1] >> 31; }

/* r = a + (b ^ flip) + carry; returns the carry out. */
static uint32_t add(uint32_t *r, const uint32_t *a, const uint32_t *b, uint32_t flip, uint32_t carry, int n)
{
	for (int i = 0; i < n; i++) {
		uint64_t t = (uint64_t)a[i] + (b[i] ^ flip) + carry;
		r[i] = t;
		carry = t >> 32;
	}
	return carry;
}

static void negate(uint32_t *r, const uint32_t *a, int n)
{
	const uint32_t zero[MAX_LIMBS] = {0};

	add(r, zero, a, ~0u, 1, n);
}

static void fill(uint32_t *r, uint32_t low, uint32_t top, int n)
{
	for (int i = 0; i < n - 1; i++)
		r[i] = low;
	r[n - 1] = top;
}

/* a + b, or a - b when flip is all ones. */
static void sum(uint32_t *r, const uint32_t *a, const uint32_t *b, uint32_t flip, bool isSigned, bool saturate, int n)
{
	const bool sa = negative(a, n), sb = negative(b, n) ^ (flip != 0);
	const uint32_t carry = add(r, a, b, flip, flip != 0, n);

	if (!saturate)
		return;
	if (isSigned) {
		if (sa == sb && negative(r, n) != sa)
			fill(r, sa ? 0 : ~0u, sa ? 0x80000000u : 0x7fffffffu, n);
	} else if (carry != (flip != 0)) {
		fill(r, ~flip, ~flip, n);
	}
}

/* The low m limbs of the product of two n-limb integers. */
static void multiply(uint32_t *r, const uint32_t *a, const uint32_t *b, bool isSigned, int n, int m)
{
	uint32_t p[2 * MAX_LIMBS] = {0};

	for (int i = 0; i < n; i++) {
		uint64_t carry = 0;
		for (int j = 0; j < n; j++) {
			carry += (uint64_t)a[i] * b[j] + p[i + j];
			p[i + j] = carry;
			carry >>= 32;
		}
		p[i + n] = carry;
	}
	if (isSigned && negative(a, n))
		add(p + n, p + n, b, ~0u, 1, n);
	if (isSigned && negative(b, n))
		add(p + n, p + n, a, ~0u, 1, n);
	memcpy(r, p, m * sizeof *r);
}

/* Truncating division; the remainder takes the numerator's sign. The contract
 * leaves a zero divisor undefined: this yields quotient 0 and remainder a. */
static void divide(uint32_t *q, uint32_t *rem, const uint32_t *a, const uint32_t *b, bool isSigned, int n)
{
	const bool na = isSigned && negative(a, n), nb = isSigned && negative(b, n);
	uint32_t num[MAX_LIMBS], den[MAX_LIMBS], r[MAX_LIMBS] = {0}, t[MAX_LIMBS], any = 0;

	memcpy(num, a, n * sizeof *a);
	memcpy(den, b, n * sizeof *b);
	if (na)
		negate(num, num, n);
	if (nb)
		negate(den, den, n);
	for (int i = 0; i < n; i++)
		any |= den[i];
	if (!any) {
		memcpy(r, num, n * sizeof *r);
		memset(num, 0, sizeof num);
	}
	/* Shift the numerator into r, and the quotient into the freed low bits. */
	for (int bit = 0; any && bit < 32 * n; bit++) {
		const uint32_t out = r[n - 1] >> 31;
		for (int i = n - 1; i >= 0; i--)
			r[i] = r[i] << 1 | (i ? r[i - 1] : num[n - 1]) >> 31;
		for (int i = n - 1; i >= 0; i--)
			num[i] = num[i] << 1 | (i ? num[i - 1] >> 31 : 0);
		if (add(t, r, den, ~0u, 1, n) || out) {
			memcpy(r, t, n * sizeof *r);
			num[0] |= 1;
		}
	}
	if (na)
		negate(r, r, n);
	if (na != nb)
		negate(num, num, n);
	if (q)
		memcpy(q, num, n * sizeof *q);
	if (rem)
		memcpy(rem, r, n * sizeof *rem);
}

/* Shift left by count, right if count is negative; vacated bits copy fill. */
static void shift(uint32_t *r, const uint32_t *a, int count, uint32_t fill, int n)
{
	uint32_t w[3 * MAX_LIMBS];

	for (int i = 0; i < n; i++) {
		w[i] = 0;
		w[n + i] = a[i];
		w[2 * n + i] = fill;
	}
	const int at = 32 * n - count, limb = at >> 5, bits = at & 31;
	for (int i = 0; i < n; i++)
		r[i] = bits ? w[limb + i] >> bits | w[limb + i + 1] << (32 - bits) : w[limb + i];
}

static void rotate(uint32_t *r, const uint32_t *a, int left, int n)
{
	uint32_t w[2 * MAX_LIMBS];
	const int limb = (32 * n - left) >> 5, bits = -left & 31;

	memcpy(w, a, n * sizeof *a);
	memcpy(w + n, a, n * sizeof *a);
	for (int i = 0; i < n; i++)
		r[i] = bits ? w[(limb + i) % n] >> bits | w[(limb + i + 1) % n] << (32 - bits) : w[(limb + i) % n];
}

/* Registers: one 128-bit value or two 64-bit ones. */
#define EACH_LANE(limbs) for (int at = 0; at < 4; at += (limbs))
#define P(v) ((uint32_t *)&(v))
#define CP(v) ((const uint32_t *)&(v))

#define REGISTER_SUM(V, S, isSigned, bits, limbs) \
	V v##S##bits##Add(V a, V b) { V r; EACH_LANE(limbs) sum(P(r) + at, CP(a) + at, CP(b) + at, 0, isSigned, false, limbs); return r; } \
	V v##S##bits##AddS(V a, V b) { V r; EACH_LANE(limbs) sum(P(r) + at, CP(a) + at, CP(b) + at, 0, isSigned, true, limbs); return r; } \
	V v##S##bits##Sub(V a, V b) { V r; EACH_LANE(limbs) sum(P(r) + at, CP(a) + at, CP(b) + at, ~0u, isSigned, false, limbs); return r; } \
	V v##S##bits##SubS(V a, V b) { V r; EACH_LANE(limbs) sum(P(r) + at, CP(a) + at, CP(b) + at, ~0u, isSigned, true, limbs); return r; } \
	V v##S##bits##Neg(V a) { V r; EACH_LANE(limbs) negate(P(r) + at, CP(a) + at, limbs); return r; } \
	V v##S##bits##HalfMultiply(V a, V b) { V r; EACH_LANE(limbs) multiply(P(r) + at, CP(a) + at, CP(b) + at, isSigned, limbs, limbs); return r; } \
	V v##S##bits##Divide(V n, V d, V *remainder) { V q, rem; EACH_LANE(limbs) divide(P(q) + at, P(rem) + at, CP(n) + at, CP(d) + at, isSigned, limbs); if (remainder) *remainder = rem; return q; }
REGISTER_SUM(vUInt32, U, false, 64, 2)
REGISTER_SUM(vSInt32, S, true, 64, 2)
REGISTER_SUM(vUInt32, U, false, 128, 4)
REGISTER_SUM(vSInt32, S, true, 128, 4)

/* Element 0 is the one at the lowest address, as in a vector literal. */
#define FULL_MULTIPLY(V, S, isSigned, T, T2, half, twice) \
	V v##S##half##FullMulEven(V a, V b) { V r; for (int i = 0; i < 128 / half; i += 2) ((T2 *)&r)[i / 2] = (T2)((T *)&a)[i] * ((T *)&b)[i]; return r; } \
	V v##S##half##FullMulOdd(V a, V b) { V r; for (int i = 0; i < 128 / half; i += 2) ((T2 *)&r)[i / 2] = (T2)((T *)&a)[i + 1] * ((T *)&b)[i + 1]; return r; }
FULL_MULTIPLY(vUInt32, U, false, uint32_t, uint64_t, 32, 64)
FULL_MULTIPLY(vSInt32, S, true, int32_t, int64_t, 32, 64)
vUInt32 vU64FullMulEven(vUInt32 a, vUInt32 b) { vUInt32 r; multiply(P(r), CP(a), CP(b), false, 2, 4); return r; }
vUInt32 vU64FullMulOdd(vUInt32 a, vUInt32 b) { vUInt32 r; multiply(P(r), CP(a) + 2, CP(b) + 2, false, 2, 4); return r; }
vSInt32 vS64FullMulEven(vSInt32 a, vSInt32 b) { vSInt32 r; multiply(P(r), CP(a), CP(b), true, 2, 4); return r; }
vSInt32 vS64FullMulOdd(vSInt32 a, vSInt32 b) { vSInt32 r; multiply(P(r), CP(a) + 2, CP(b) + 2, true, 2, 4); return r; }

/* Narrow lanes. Signed products and the one overflowing signed quotient wrap. */
#define NARROW(V, T, WIDE, bits, S) \
	V v##S##bits##HalfMultiply(V a, V b) { V r; for (int i = 0; i < 128 / bits; i++) r[i] = (T)((WIDE)a[i] * b[i]); return r; } \
	V v##S##bits##Divide(V n, V d, V *remainder) { V q, m; for (int i = 0; i < 128 / bits; i++) { const WIDE a = n[i], b = d[i]; q[i] = b ? (T)(a / b) : 0; m[i] = b ? (T)(a % b) : (T)a; } if (remainder) *remainder = m; return q; }
NARROW(vUInt8, uint8_t, uint32_t, 8, U)
NARROW(vSInt8, int8_t, int32_t, 8, S)
NARROW(vUInt16, uint16_t, uint32_t, 16, U)
NARROW(vSInt16, int16_t, int32_t, 16, S)
NARROW(vUInt32, uint32_t, uint64_t, 32, U)
NARROW(vSInt32, int32_t, int64_t, 32, S)

#define REGISTER_SHIFT(bits, suffix, limbs, second) \
	vUInt32 vLL##bits##Shift##suffix(vUInt32 a, vUInt8 f) { vUInt32 r; EACH_LANE(limbs) shift(P(r) + at, CP(a) + at, f[at ? second : 0] % bits, 0, limbs); return r; } \
	vUInt32 vLR##bits##Shift##suffix(vUInt32 a, vUInt8 f) { vUInt32 r; EACH_LANE(limbs) shift(P(r) + at, CP(a) + at, -(f[at ? second : 0] % bits), 0, limbs); return r; } \
	vUInt32 vA##bits##Shift##suffix(vUInt32 a, vUInt8 f) { vUInt32 r; EACH_LANE(limbs) shift(P(r) + at, CP(a) + at, -(f[at ? second : 0] % bits), -(a[at + limbs - 1] >> 31), limbs); return r; } \
	vUInt32 vL##bits##Rotate##suffix(vUInt32 a, vUInt8 f) { vUInt32 r; EACH_LANE(limbs) rotate(P(r) + at, CP(a) + at, f[at ? second : 0] % bits, limbs); return r; } \
	vUInt32 vR##bits##Rotate##suffix(vUInt32 a, vUInt8 f) { vUInt32 r; EACH_LANE(limbs) rotate(P(r) + at, CP(a) + at, -f[at ? second : 0] & (bits - 1), limbs); return r; }
REGISTER_SHIFT(64, , 2, 0)
REGISTER_SHIFT(64, 2, 2, 8)
REGISTER_SHIFT(128, , 4, 0)

#define WIDE_SUM(S, isSigned, bits) \
	void v##S##bits##Add(const v##S##bits *a, const v##S##bits *b, v##S##bits *r) { sum(P(*r), CP(*a), CP(*b), 0, isSigned, false, bits / 32); } \
	void v##S##bits##AddS(const v##S##bits *a, const v##S##bits *b, v##S##bits *r) { sum(P(*r), CP(*a), CP(*b), 0, isSigned, true, bits / 32); } \
	void v##S##bits##Sub(const v##S##bits *a, const v##S##bits *b, v##S##bits *r) { sum(P(*r), CP(*a), CP(*b), ~0u, isSigned, false, bits / 32); } \
	void v##S##bits##SubS(const v##S##bits *a, const v##S##bits *b, v##S##bits *r) { sum(P(*r), CP(*a), CP(*b), ~0u, isSigned, true, bits / 32); } \
	void v##S##bits##Neg(const v##S##bits *a, v##S##bits *r) { negate(P(*r), CP(*a), bits / 32); } \
	void v##S##bits##HalfMultiply(const v##S##bits *a, const v##S##bits *b, v##S##bits *r) { multiply(P(*r), CP(*a), CP(*b), isSigned, bits / 32, bits / 32); } \
	void v##S##bits##Divide(const v##S##bits *n, const v##S##bits *d, v##S##bits *q, v##S##bits *r) { divide((uint32_t *)q, (uint32_t *)r, CP(*n), CP(*d), isSigned, bits / 32); } \
	void v##S##bits##Mod(const v##S##bits *n, const v##S##bits *d, v##S##bits *r) { divide(NULL, P(*r), CP(*n), CP(*d), isSigned, bits / 32); }
#define WIDE_SHIFT(bits) \
	void vLL##bits##Shift(const vU##bits *a, uint32_t n, vU##bits *r) { shift(P(*r), CP(*a), n % bits, 0, bits / 32); } \
	void vLR##bits##Shift(const vU##bits *a, uint32_t n, vU##bits *r) { shift(P(*r), CP(*a), -(int)(n % bits), 0, bits / 32); } \
	void vA##bits##Shift(const vS##bits *a, uint32_t n, vS##bits *r) { shift(P(*r), CP(*a), -(int)(n % bits), a->s.MSW >> 31, bits / 32); } \
	void vL##bits##Rotate(const vU##bits *a, uint32_t n, vU##bits *r) { rotate(P(*r), CP(*a), n % bits, bits / 32); } \
	void vR##bits##Rotate(const vU##bits *a, uint32_t n, vU##bits *r) { rotate(P(*r), CP(*a), -n % bits, bits / 32); }
#define WIDE(bits) WIDE_SUM(U, false, bits) WIDE_SUM(S, true, bits) WIDE_SHIFT(bits)
WIDE(256)
WIDE(512)
WIDE(1024)

#define WIDEN(bits, twice) \
	void vU##bits##FullMultiply(const vU##bits *a, const vU##bits *b, vU##twice *r) { multiply(P(*r), CP(*a), CP(*b), false, bits / 32, twice / 32); } \
	void vS##bits##FullMultiply(const vS##bits *a, const vS##bits *b, vS##twice *r) { multiply(P(*r), CP(*a), CP(*b), true, bits / 32, twice / 32); }
WIDEN(128, 256)
WIDEN(256, 512)
WIDEN(512, 1024)
