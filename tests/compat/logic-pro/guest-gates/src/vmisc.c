/* LINK: Accelerate */
/* vBasicOps, vBigNum, vectorOps, the fixed-size products and the retired
 * LAPACK xLASD9. */
#include "check.h"
#include <stdlib.h>
#include <Accelerate/Accelerate.h>
#include "bignum_cases.h"

#define SAME(got, want, name) CHECK(!memcmp(&(got), &(want), sizeof(want)), "%s case %zu", name, i)
#define COUNT(a) (sizeof(a) / sizeof *(a))
#define WIDE(bits) do for (size_t i = 0; i < COUNT(cases##bits); i++) { \
	const __typeof__(cases##bits[0]) *c = &cases##bits[i]; const vS##bits *sa = (const void *)&c->a, *sb = (const void *)&c->b; \
	vU##bits r, m; vS##bits *sr = (void *)&r, *sm = (void *)&m; \
	vU##bits##Add(&c->a, &c->b, &r); SAME(r, c->add, "add"); vS##bits##Add(sa, sb, sr); SAME(r, c->add, "s add"); vU##bits##Sub(&c->a, &c->b, &r); SAME(r, c->sub, "sub"); vS##bits##Sub(sa, sb, sr); SAME(r, c->sub, "s sub"); \
	vU##bits##AddS(&c->a, &c->b, &r); SAME(r, c->uaddS, "add sat"); vU##bits##SubS(&c->a, &c->b, &r); SAME(r, c->usubS, "sub sat"); vS##bits##AddS(sa, sb, sr); SAME(r, c->saddS, "s add sat"); vS##bits##SubS(sa, sb, sr); SAME(r, c->ssubS, "s sub sat"); \
	vU##bits##HalfMultiply(&c->a, &c->b, &r); SAME(r, c->mul, "mul"); vS##bits##HalfMultiply(sa, sb, sr); SAME(r, c->mul, "s mul"); vU##bits##Neg(&c->a, &r); SAME(r, c->neg, "neg"); vS##bits##Neg(sa, sr); SAME(r, c->neg, "s neg"); \
	vU##bits##Divide(&c->a, &c->b, &r, &m); SAME(r, c->uq, "div"); SAME(m, c->ur, "rem"); vS##bits##Divide(sa, sb, sr, sm); SAME(r, c->sq, "s div"); SAME(m, c->sr, "s rem"); \
	vU##bits##Divide(&c->a, &c->b, &r, NULL); SAME(r, c->uq, "div, no remainder"); vU##bits##Mod(&c->a, &c->b, &r); SAME(r, c->ur, "mod"); vS##bits##Mod(sa, sb, sr); SAME(r, c->sr, "s mod"); \
	vLL##bits##Shift(&c->a, c->count, &r); SAME(r, c->shl, "shl"); vLR##bits##Shift(&c->a, c->count, &r); SAME(r, c->lshr, "lshr"); vA##bits##Shift(sa, c->count, sr); SAME(r, c->ashr, "ashr"); \
	vL##bits##Rotate(&c->a, c->count, &r); SAME(r, c->rotl, "rotl"); vR##bits##Rotate(&c->rotl, c->count, &r); SAME(r, c->a, "rotr"); vL##bits##Rotate(&c->a, 0, &r); SAME(r, c->a, "rot 0"); vLL##bits##Shift(&c->a, 0, &r); SAME(r, c->a, "shl 0"); \
	r = c->a; vU##bits##Add(&r, &c->b, &r); SAME(r, c->add, "in place"); \
} while (0)
static void wide(void) { WIDE(256); WIDE(512); WIDE(1024); }

#define FULL(bits, twice) do for (size_t i = 0; i < COUNT(full##bits); i++) { vU##twice r; \
	vU##bits##FullMultiply(&full##bits[i].a, &full##bits[i].b, &r); SAME(r, full##bits[i].u, "full"); \
	vS##bits##FullMultiply((const vS##bits *)&full##bits[i].a, (const vS##bits *)&full##bits[i].b, (vS##twice *)&r); SAME(r, full##bits[i].s, "s full"); } while (0)
static void full(void) { FULL(128, 256); FULL(256, 512); FULL(512, 1024); }

static void register128(void)
{
	for (size_t i = 0; i < COUNT(cases128); i++) {
		const vUInt32 a = cases128[i].a.v, b = cases128[i].b.v; const vSInt32 sa = (vSInt32)a, sb = (vSInt32)b; vUInt32 r, m; vSInt32 s, t; vUInt8 count = {cases128[i].count % 128}, none = {0};
		r = vU128Add(a, b); SAME(r, cases128[i].add, "add"); r = vU128Sub(a, b); SAME(r, cases128[i].sub, "sub"); r = vU128AddS(a, b); SAME(r, cases128[i].uaddS, "add sat"); r = vU128SubS(a, b); SAME(r, cases128[i].usubS, "sub sat");
		s = vS128Add(sa, sb); SAME(s, cases128[i].add, "s add"); s = vS128Sub(sa, sb); SAME(s, cases128[i].sub, "s sub"); s = vS128AddS(sa, sb); SAME(s, cases128[i].saddS, "s add sat"); s = vS128SubS(sa, sb); SAME(s, cases128[i].ssubS, "s sub sat");
		r = vU128Divide(a, b, &m); SAME(r, cases128[i].uq, "div"); SAME(m, cases128[i].ur, "rem"); s = vS128Divide(sa, sb, &t); SAME(s, cases128[i].sq, "s div"); SAME(t, cases128[i].sr, "s rem");
		r = vU128HalfMultiply(a, b); SAME(r, cases128[i].mul, "mul"); s = vS128HalfMultiply(sa, sb); SAME(s, cases128[i].mul, "s mul"); r = vU128Neg(a); SAME(r, cases128[i].neg, "neg"); s = vS128Neg(sa); SAME(s, cases128[i].neg, "s neg");
		r = vLL128Shift(a, none); SAME(r, a, "shl 0");
		if (cases128[i].count < 128) { r = vLL128Shift(a, count); SAME(r, cases128[i].shl, "shl"); r = vLR128Shift(a, count); SAME(r, cases128[i].lshr, "lshr"); r = vA128Shift(a, count); SAME(r, cases128[i].ashr, "ashr"); }
		r = vR128Rotate(vL128Rotate(a, count), count); SAME(r, a, "rot"); 
	}
}

typedef unsigned long long U; typedef long long S;
static void register64(void)
{
	const vUInt8 f = {5, 0, 0, 0, 0, 0, 0, 0, 60};
	for (int i = 0; i < 40; i++) {
		union { vUInt32 v; vSInt32 s; U u[2]; S i[2]; } a, b, r, m;
		for (int j = 0; j < 2; j++) { a.u[j] = 0x9e3779b97f4a7c15ull * (i * 4 + j + 1); b.u[j] = 0xc2b2ae3d27d4eb4full * (i * 7 + j + 3); if (i % 3 == 0) b.u[j] >>= 40; }
#define BOTH(expr, field, want) do { r.field = expr; for (int j = 0; j < 2; j++) { const U x = a.u[j], y = b.u[j]; const S sx = x, sy = y; (void)sx; (void)sy; (void)y; CHECK(r.u[j] == (U)(want), "%s", #expr); } } while (0)
		BOTH(vU64Add(a.v, b.v), v, x + y); BOTH(vS64Add(a.s, b.s), s, x + y); BOTH(vU64Sub(a.v, b.v), v, x - y); BOTH(vS64Sub(a.s, b.s), s, x - y);
		BOTH(vU64AddS(a.v, b.v), v, x + y < x ? ~0ull : x + y); BOTH(vU64SubS(a.v, b.v), v, x < y ? 0 : x - y);
		S t; BOTH(vS64AddS(a.s, b.s), s, __builtin_add_overflow(sx, sy, &t) ? (sx < 0 ? 1ull << 63 : ~0ull >> 1) : (U)t); BOTH(vS64SubS(a.s, b.s), s, __builtin_sub_overflow(sx, sy, &t) ? (sx < 0 ? 1ull << 63 : ~0ull >> 1) : (U)t);
		BOTH(vU64HalfMultiply(a.v, b.v), v, x * y); BOTH(vS64HalfMultiply(a.s, b.s), s, x * y); BOTH(vU64Neg(a.v), v, -x); BOTH(vS64Neg(a.s), s, -x);
		BOTH(vU64Divide(a.v, b.v, &m.v), v, x / y); for (int j = 0; j < 2; j++) CHECK(m.u[j] == a.u[j] % b.u[j]); BOTH(vS64Divide(a.s, b.s, &m.s), s, sx / sy); for (int j = 0; j < 2; j++) CHECK(m.i[j] == a.i[j] % b.i[j]);
		BOTH(vLL64Shift(a.v, f), v, x << 5); BOTH(vLR64Shift(a.v, f), v, x >> 5); BOTH(vA64Shift(a.v, f), v, sx >> 5); BOTH(vL64Rotate(a.v, f), v, x << 5 | x >> 59); BOTH(vR64Rotate(a.v, f), v, x >> 5 | x << 59);
		const int n[2] = {5, 60}; BOTH(vLL64Shift2(a.v, f), v, x << n[j]); BOTH(vLR64Shift2(a.v, f), v, x >> n[j]); BOTH(vA64Shift2(a.v, f), v, sx >> n[j]); BOTH(vL64Rotate2(a.v, f), v, x << n[j] | x >> (64 - n[j])); BOTH(vR64Rotate2(a.v, f), v, x >> n[j] | x << (64 - n[j]));
		unsigned __int128 p; __int128 q; vUInt32 w = vU64FullMulEven(a.v, b.v); p = (unsigned __int128)a.u[0] * b.u[0]; CHECK(!memcmp(&w, &p, 16)); w = vU64FullMulOdd(a.v, b.v); p = (unsigned __int128)a.u[1] * b.u[1]; CHECK(!memcmp(&w, &p, 16));
		vSInt32 z = vS64FullMulEven(a.s, b.s); q = (__int128)a.i[0] * b.i[0]; CHECK(!memcmp(&z, &q, 16)); z = vS64FullMulOdd(a.s, b.s); q = (__int128)a.i[1] * b.i[1]; CHECK(!memcmp(&z, &q, 16));
		r.v = vU32FullMulEven(a.v, b.v); CHECK(r.u[0] == (U)a.v[0] * b.v[0] && r.u[1] == (U)a.v[2] * b.v[2]); r.v = vU32FullMulOdd(a.v, b.v); CHECK(r.u[0] == (U)a.v[1] * b.v[1] && r.u[1] == (U)a.v[3] * b.v[3]);
		r.s = vS32FullMulEven(a.s, b.s); CHECK(r.i[0] == (S)a.s[0] * b.s[0] && r.i[1] == (S)a.s[2] * b.s[2]); r.s = vS32FullMulOdd(a.s, b.s); CHECK(r.i[0] == (S)a.s[1] * b.s[1] && r.i[1] == (S)a.s[3] * b.s[3]);
	}
}

#define NARROW(V, T, name, count) do { V a, b, q, m, p; for (int i = 0; i < count; i++) { a[i] = (T)(i * 7919 - 61); b[i] = (T)(i * 31 + 3); } q = v##name##Divide(a, b, &m); p = v##name##HalfMultiply(a, b); \
	for (int i = 0; i < count; i++) CHECK(b[i] == 0 || (q[i] == (T)(a[i] / b[i]) && m[i] == (T)(a[i] % b[i]) && p[i] == (T)((unsigned)a[i] * (unsigned)b[i])), "%s lane %d", #name, i); \
	CHECK(v##name##Divide(a, b, NULL)[1] == q[1]); } while (0)
static void narrow(void) { NARROW(vUInt8, unsigned char, U8, 16); NARROW(vSInt8, signed char, S8, 16); NARROW(vUInt16, unsigned short, U16, 8); NARROW(vSInt16, short, S16, 8); NARROW(vUInt32, unsigned, U32, 4); NARROW(vSInt32, int, S32, 4); }

enum { N = 16 };
static union { vFloat v[N * N / 4]; float f[N * N]; } A, B, C, D;
static void fill(void) { for (int i = 0; i < N * N; i++) { A.f[i] = (i * 37 % 23) - 11; B.f[i] = (i * 29 % 17) - 7.5f; C.f[i] = i % 5; D.f[i] = 0; } }
static void vectors(void)
{
	union { vFloat v[2]; float f[8]; } x = {.f = {1, -9, 3, 9, 0.5f, -0.25f, 2, 4}}, y = {.f = {1, 2, 3, 4, 5, 6, 7, 8}}, z;
	CHECK_EQ(vIsamax(8, x.v), 1); CHECK_EQ(vIsamin(8, x.v), 5); CHECK_EQ(vIsmax(8, x.v), 3); CHECK_EQ(vIsmin(8, x.v), 1);
	CHECK_NEAR(vSasum(8, x.v), 28.75, 0); CHECK_NEAR(vSsum(8, x.v), 10.25, 0); CHECK_NEAR(vSdot(8, x.v, y.v), 1 - 18 + 9 + 36 + 2.5 - 1.5 + 14 + 32, 0);
	CHECK_NEAR(vSnorm2(8, y.v), sqrt(204), 1e-5); CHECK_NEAR(vSnrm2(8, y.v), sqrt(204), 1e-5);
	union { vFloat v; float f[4]; } big = {.f = {3e30f, 4e30f}}; CHECK_NEAR(vSnrm2(4, &big.v), 5e30, 1e24);
	vSzaxpy(8, 2, x.v, y.v, z.v); CHECK(z.f[1] == -16 && z.f[7] == 16); vSyax(8, -1, y.v, z.v); CHECK(z.f[7] == -8); vSaxpy(8, 1, y.v, z.v); CHECK(z.f[0] == 0 && z.f[7] == 0);
	vScopy(8, y.v, z.v); vSscal(8, 3, z.v); CHECK(z.f[2] == 9); vSswap(8, x.v, z.v); CHECK(x.f[0] == 3 && z.f[0] == 1); vSswap(8, x.v, z.v);
	vSrot(8, x.v, y.v, 0, 1); CHECK(x.f[0] == 1 && x.f[1] == 2 && y.f[1] == 9);
	fill(); float s[4] = {1, 1, 1, 1}, dot[4]; for (int i = 0; i < 4; i++) { dot[i] = 0; for (int j = 0; j < 8; j++) dot[i] += A.f[i * 8 + j] * B.f[i * 8 + j]; }
	static const int sign[5] = {0, 1, -1, 1, -1}; for (int isw = 1; isw <= 4; isw++) { float before[4]; memcpy(before, s, sizeof s); vSndot(4, 8, s, isw, A.v, B.v); for (int i = 0; i < 4; i++) CHECK_NEAR(s[i], sign[isw] * dot[i] + (isw > 2 ? before[i] : 0), 0); }
	vSnaxpy(4, 8, A.v, B.v, D.v); for (int j = 0; j < 8; j++) CHECK_NEAR(D.f[j], (A.f[0] + A.f[1] + A.f[2] + A.f[3]) * B.f[j], 1e-4);
}
static void matrices(void)
{
	enum { L = 4, M = 8, K = 12 };
	for (int t = 0; t < 4; t++) {
		const int ta = t & 1, tb = t >> 1; fill(); vSgemm(L, M, K, A.v, ta ? 'T' : 'N', B.v, tb ? 'T' : 'n', C.v, 2, 3, D.v);
		float g[L * K]; for (int i = 0; i < L; i++) for (int j = 0; j < K; j++) { float s = 0; for (int k = 0; k < M; k++) s += (ta ? A.f[k * L + i] : A.f[i * M + k]) * (tb ? B.f[j * M + k] : B.f[k * K + j]); g[i * K + j] = s; CHECK_NEAR(D.f[i * K + j], 2 * s + 3 * C.f[i * K + j], 1e-3); }
		vSgemul(L, M, K, A.v, ta ? 'T' : 'N', B.v, tb ? 'T' : 'N', D.v); for (int i = 0; i < L * K; i++) CHECK_NEAR(D.f[i], g[i], 1e-3);
		vSgeadd(L, M, A.v, ta ? 'T' : 'N', B.v, tb ? 'T' : 'N', D.v); for (int i = 0; i < L; i++) for (int j = 0; j < M; j++) CHECK_NEAR(D.f[i * M + j], A.f[ta ? j * L + i : i * M + j] + B.f[tb ? j * L + i : i * M + j], 0);
		vSgesub(L, M, A.v, ta ? 'T' : 'N', B.v, tb ? 'T' : 'N', D.v); CHECK_NEAR(D.f[1], A.f[ta ? L : 1] - B.f[tb ? L : 1], 0);
	}
	fill(); vSgemv('N', L, M, 2, A.v, B.v, 0.5f, C.v); for (int i = 0; i < L; i++) { float s = 0; for (int k = 0; k < M; k++) s += A.f[i * M + k] * B.f[k]; CHECK_NEAR(C.f[i], 2 * s + 0.5 * (i % 5), 1e-3); }
	fill(); vSgemtx(L, M, 1, A.v, B.v, C.v); for (int i = 0; i < M; i++) { float s = 0; for (int k = 0; k < L; k++) s += A.f[k * M + i] * B.f[k]; CHECK_NEAR(C.f[i], s + i % 5, 1e-3); }
	fill(); vSgemx(L, M, 1, A.v, B.v, C.v); { float s = 0; for (int k = 0; k < M; k++) s += A.f[M + k] * B.f[k]; CHECK_NEAR(C.f[1], s + 1, 1e-3); }
	vSgetmo(L, M, A.v, D.v); CHECK(D.f[1] == A.f[M] && D.f[L] == A.f[1]); vScopy(64, A.v, D.v); vSgetmi(8, D.v); CHECK(D.f[1] == A.f[8] && D.f[8] == A.f[1] && D.f[63] == A.f[63]); vSgevv(4, 8, A.v, B.v, D.v); CHECK(D.f[2 * 8 + 5] == A.f[2] * B.f[5]);
}
#define SMALL(P, T, n) do { T x[n * n] __attribute__((aligned(16))), y[n * n] __attribute__((aligned(16))), z[n * n] __attribute__((aligned(16))); for (int i = 0; i < n * n; i++) { x[i] = i * 13 % 11 - 5; y[i] = i * 17 % 7 - 3; } \
	P##MultMatMat_##n##x##n((const void *)x, (const void *)y, (void *)z); T w = 0; for (int k = 0; k < n; k++) w += x[2 * n + k] * y[k * n + 3]; CHECK_NEAR(z[2 * n + 3], w, 0); \
	P##MultMatVec_##n##x##n((const void *)x, (const void *)y, (void *)z); w = 0; for (int k = 0; k < n; k++) w += x[n + k] * y[k]; CHECK_NEAR(z[1], w, 0); \
	P##MultVecMat_##n##x##n((const void *)x, (const void *)y, (void *)z); w = 0; for (int k = 0; k < n; k++) w += x[k] * y[k * n + 1]; CHECK_NEAR(z[1], w, 0); } while (0)
#define SIZES(P, T) SMALL(P, T, 4); SMALL(P, T, 8); SMALL(P, T, 16); SMALL(P, T, 32)
static void small(void) { SIZES(v, float); SIZES(s, float); SIZES(d, double); }

extern int dlasd8_(int *, int *, double *, double *, double *, double *, double *, double *, int *, double *, double *, int *), dlasd9_(int *, int *, int *, double *, double *, double *, double *, double *, double *, double *, double *, int *);
static void lasd9(void)
{
	double out[2][30];
	for (int which = 0; which < 2; which++) {
		int icompq = 1, k = 3, ld = 4, info = -1; double d[3] = {0}, z[3] = {0.5, 0.5, 0.7}, vf[3] = {0.1, 0.2, 0.3}, vl[3] = {0.3, 0.2, 0.1}, difl[4] = {0}, difr[8] = {0}, dsigma[3] = {0, 1, 2}, work[9];
		if (which) dlasd9_(&icompq, &ld, &k, d, z, vf, vl, difl, difr, dsigma, work, &info); else dlasd8_(&icompq, &k, d, z, vf, vl, difl, difr, &ld, dsigma, work, &info);
		CHECK_EQ(info, 0); double *p = out[which]; memcpy(p, d, 24); memcpy(p + 3, z, 24); memcpy(p + 6, vf, 24); memcpy(p + 9, difl, 24); memcpy(p + 12, difr, 64);
		CHECK(d[0] > 0 && d[0] < 1 && d[1] > 1 && d[1] < 2 && d[2] > 2);
	}
	CHECK(!memcmp(out[0], out[1], 20 * sizeof(double)));
}
int main(void) { CASE(wide); CASE(full); CASE(register128); CASE(register64); CASE(narrow); CASE(vectors); CASE(matrices); CASE(small); CASE(lasd9); return CHECK_DONE(); }
