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

/* vectorOps, and the fixed-size matrix products that cblas.h declares. */
#include <libvMisc/libvMisc.h>
#include <math.h>
#include <stdbool.h>

/* The register type may alias float. */
#define F(v) ((float *)(v))
#define CF(v) ((const float *)(v))
#define EACH(n) for (int i = 0; i < (n); i++)

#define FIND(name, key, better) \
	int32_t name(int32_t n, const vFloat *v) \
	{ \
		const float *x = CF(v); \
		int best = 0; \
		EACH(n) if (key(x[i]) better key(x[best])) best = i; \
		return best; \
	}
#define PLAIN(x) (x)
FIND(vIsamax, fabsf, >)
FIND(vIsamin, fabsf, <)
FIND(vIsmax, PLAIN, >)
FIND(vIsmin, PLAIN, <)

float vSasum(int32_t n, const vFloat *x) { float s = 0; EACH(n) s += fabsf(CF(x)[i]); return s; }
float vSsum(int32_t n, const vFloat *x) { float s = 0; EACH(n) s += CF(x)[i]; return s; }
float vSdot(int32_t n, const vFloat *x, const vFloat *y) { float s = 0; EACH(n) s += CF(x)[i] * CF(y)[i]; return s; }
float vSnorm2(int32_t n, const vFloat *x) { return sqrtf(vSdot(n, x, x)); }
/* Double has the range that single precision would need scaling for. */
float vSnrm2(int32_t n, const vFloat *x) { double s = 0; EACH(n) s += (double)CF(x)[i] * CF(x)[i]; return sqrt(s); }

void vSaxpy(int32_t n, float a, const vFloat *x, vFloat *y) { EACH(n) F(y)[i] += a * CF(x)[i]; }
void vSzaxpy(int32_t n, float a, const vFloat *x, const vFloat *y, vFloat *z) { EACH(n) F(z)[i] = a * CF(x)[i] + CF(y)[i]; }
void vSyax(int32_t n, float a, const vFloat *x, vFloat *y) { EACH(n) F(y)[i] = a * CF(x)[i]; }
void vSscal(int32_t n, float a, vFloat *x) { vSyax(n, a, x, x); }
void vScopy(int32_t n, const vFloat *x, vFloat *y) { EACH(n) F(y)[i] = CF(x)[i]; }
void vSswap(int32_t n, vFloat *x, vFloat *y) { EACH(n) { const float t = F(x)[i]; F(x)[i] = F(y)[i]; F(y)[i] = t; } }
void vSrot(int32_t n, vFloat *x, vFloat *y, float c, float s)
{
	EACH(n) {
		const float a = F(x)[i], b = F(y)[i];
		F(x)[i] = c * a + s * b;
		F(y)[i] = c * b - s * a;
	}
}

void vSnaxpy(int32_t n, int32_t m, const vFloat *a, const vFloat *x, vFloat *y)
{
	for (int k = 0; k < n; k++)
		vSaxpy(m, CF(a)[k], x, y);
}

void vSndot(int32_t n, int32_t m, float *s, int32_t isw, const vFloat *x, const vFloat *y)
{
	EACH(n) {
		const float dot = vSdot(m, x + i * m / 4, y + i * m / 4);
		const float value = isw == 2 || isw == 4 ? -dot : dot;
		s[i] = isw >= 3 ? s[i] + value : value;
	}
}

static bool transposed(char form) { return form == 'T' || form == 't'; }

/* Element (r, c) of a matrix with the given shape after its transpose, if any. */
static float at(const vFloat *a, bool t, int rows, int cols, int r, int c)
{
	return CF(a)[t ? c * rows + r : r * cols + c];
}

void vSgemm(int32_t l, int32_t m, int32_t n, const vFloat *a, char forma, const vFloat *b, char formb, vFloat *c, float alpha, float beta, vFloat *matrix)
{
	const bool ta = transposed(forma), tb = transposed(formb);

	EACH(l) for (int j = 0; j < n; j++) {
		float s = 0;
		for (int k = 0; k < m; k++)
			s += at(a, ta, l, m, i, k) * at(b, tb, m, n, k, j);
		F(matrix)[i * n + j] = alpha * s + (beta ? beta * F(c)[i * n + j] : 0);
	}
}

void vSgemul(int32_t l, int32_t m, int32_t n, const vFloat *a, char forma, const vFloat *b, char formb, vFloat *matrix)
{
	vSgemm(l, m, n, a, forma, b, formb, matrix, 1, 0, matrix);
}

void vSgemv(char forma, int32_t m, int32_t n, float alpha, const vFloat *a, const vFloat *x, float beta, vFloat *y)
{
	const bool t = transposed(forma);
	const int rows = t ? n : m, cols = t ? m : n;

	EACH(rows) {
		float s = 0;
		for (int k = 0; k < cols; k++)
			s += at(a, t, rows, cols, i, k) * CF(x)[k];
		F(y)[i] = alpha * s + (beta ? beta * F(y)[i] : 0);
	}
}
void vSgemx(int32_t m, int32_t n, float alpha, const vFloat *a, const vFloat *x, vFloat *y) { vSgemv('N', m, n, alpha, a, x, 1, y); }
void vSgemtx(int32_t m, int32_t n, float alpha, const vFloat *a, const vFloat *x, vFloat *y) { vSgemv('T', m, n, alpha, a, x, 1, y); }

static void combine(int h, int w, const vFloat *a, bool ta, const vFloat *b, bool tb, float sign, vFloat *c)
{
	EACH(h) for (int j = 0; j < w; j++)
		F(c)[i * w + j] = at(a, ta, h, w, i, j) + sign * at(b, tb, h, w, i, j);
}
void vSgeadd(int32_t h, int32_t w, const vFloat *a, char forma, const vFloat *b, char formb, vFloat *c) { combine(h, w, a, transposed(forma), b, transposed(formb), 1, c); }
void vSgesub(int32_t h, int32_t w, const vFloat *a, char forma, const vFloat *b, char formb, vFloat *c) { combine(h, w, a, transposed(forma), b, transposed(formb), -1, c); }

void vSgetmo(int32_t h, int32_t w, const vFloat *x, vFloat *y)
{
	EACH(w) for (int j = 0; j < h; j++)
		F(y)[i * h + j] = CF(x)[j * w + i];
}
void vSgetmi(int32_t n, vFloat *x)
{
	EACH(n) for (int j = 0; j < i; j++) {
		const float t = F(x)[i * n + j];
		F(x)[i * n + j] = F(x)[j * n + i];
		F(x)[j * n + i] = t;
	}
}
void vSgevv(int32_t l, int32_t n, const vFloat *a, const vFloat *b, vFloat *m)
{
	EACH(l) for (int j = 0; j < n; j++)
		F(m)[i * n + j] = CF(a)[i] * CF(b)[j];
}

/* z (rows x cols) = x (rows x inner) * y (inner x cols), all row-major. */
#define PRODUCT(T, P, inner, rows, cols, x, y, z) \
	EACH(rows) for (int j = 0; j < (cols); j++) { \
		T s = 0; \
		for (int k = 0; k < (inner); k++) \
			s += ((const T *)(x))[i * (inner) + k] * ((const T *)(y))[k * (cols) + j]; \
		((T *)(z))[i * (cols) + j] = s; \
	}
#define SMALL(P, T, E, n) \
	void P##MultMatMat_##n##x##n(const T *x, const T *y, T *z) { PRODUCT(E, P, n, n, n, x, y, z) } \
	void P##MultMatVec_##n##x##n(const T *x, const T *y, T *z) { PRODUCT(E, P, n, n, 1, x, y, z) } \
	void P##MultVecMat_##n##x##n(const T *x, const T *y, T *z) { PRODUCT(E, P, n, 1, n, x, y, z) }
#define SIZES(P, T, E) SMALL(P, T, E, 4) SMALL(P, T, E, 8) SMALL(P, T, E, 16) SMALL(P, T, E, 32)
SIZES(v, vFloat, float)
SIZES(s, float, float)
SIZES(d, double, double)
