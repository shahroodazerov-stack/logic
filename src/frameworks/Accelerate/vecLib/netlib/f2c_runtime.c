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

/* The parts of the f2c runtime that the vendored CLAPACK sources call. BLAS and
 * LAPACK each embed a private copy. */
#include "f2c.h"
#undef abs
#undef min
#undef max
#include <math.h>
#include <string.h>

#pragma GCC visibility push(hidden)

/* ---- f2c intrinsics ---- */

double c_abs(complex *z) { return hypot(z->r, z->i); }
double z_abs(doublecomplex *z) { return hypot(z->r, z->i); }
void c_div(complex *c, complex *a, complex *b)
{
	const double d = (double)b->r * b->r + (double)b->i * b->i;
	const double r = ((double)a->r * b->r + (double)a->i * b->i) / d, i = ((double)a->i * b->r - (double)a->r * b->i) / d;
	c->r = (real)r;
	c->i = (real)i;
}
/* Smith's scaling, so that representable quotients do not overflow. */
void z_div(doublecomplex *c, doublecomplex *a, doublecomplex *b)
{
	double r, i;
	if (fabs(b->r) >= fabs(b->i)) {
		const double t = b->i / b->r, d = b->r + b->i * t;
		r = (a->r + a->i * t) / d;
		i = (a->i - a->r * t) / d;
	} else {
		const double t = b->r / b->i, d = b->r * t + b->i;
		r = (a->r * t + a->i) / d;
		i = (a->i * t - a->r) / d;
	}
	c->r = r;
	c->i = i;
}
void z_exp(doublecomplex *r, doublecomplex *z) { const double e = exp(z->r), i = z->i; r->r = e * cos(i); r->i = e * sin(i); }
void c_exp(complex *r, complex *z) { const double e = exp(z->r), i = z->i; r->r = (real)(e * cos(i)); r->i = (real)(e * sin(i)); }
void z_sqrt(doublecomplex *r, doublecomplex *z)
{
	const double a = z->r, b = z->i, m = hypot(a, b), t = sqrt((m + fabs(a)) / 2);
	if (m == 0)
		r->r = r->i = 0;
	else if (a >= 0) {
		r->r = t;
		r->i = b / (2 * t);
	} else {
		r->r = fabs(b) / (2 * t);
		r->i = copysign(t, b);
	}
}
void c_sqrt(complex *r, complex *z)
{
	doublecomplex a = {z->r, z->i};
	z_sqrt(&a, &a);
	r->r = (real)a.r;
	r->i = (real)a.i;
}
void d_cnjg(doublecomplex *r, doublecomplex *z) { const double i = z->i; r->r = z->r; r->i = -i; }
void r_cnjg(complex *r, complex *z) { const real i = z->i; r->r = z->r; r->i = -i; }
double d_imag(doublecomplex *z) { return z->i; }
double r_imag(complex *z) { return z->i; }
double d_lg10(doublereal *x) { return log10(*x); }
double r_lg10(real *x) { return log10(*x); }
double d_sign(doublereal *a, doublereal *b) { return *b >= 0 ? fabs(*a) : -fabs(*a); }
double r_sign(real *a, real *b) { return *b >= 0 ? fabs(*a) : -fabs(*a); }
integer i_dnnt(doublereal *x) { return (integer)round(*x); }
integer i_nint(real *x) { return (integer)round(*x); }
integer i_len(char *s, ftnlen n) { (void)s; return (integer)n; }

static double power(double x, integer n)
{
	unsigned u = n < 0 ? -(unsigned)n : (unsigned)n;
	double p = 1;
	if (n < 0)
		x = 1 / x;
	for (; u; u >>= 1, x *= x)
		if (u & 1)
			p *= x;
	return p;
}
double pow_dd(doublereal *a, doublereal *b) { return pow(*a, *b); }
double pow_di(doublereal *a, integer *b) { return power(*a, *b); }
double pow_ri(real *a, integer *b) { return power(*a, *b); }
integer pow_ii(integer *a, integer *b)
{
	integer p = 1;
	if (*b < 0)
		return *a == 1 ? 1 : *a == -1 ? (*b & 1 ? -1 : 1) : 0;
	for (integer n = *b; n; n--)
		p *= *a;
	return p;
}
void pow_zi(doublecomplex *p, doublecomplex *a, integer *b)
{
	unsigned u = *b < 0 ? -(unsigned)*b : (unsigned)*b;
	doublecomplex x = *a, r = {1, 0}, one = {1, 0};
	if (*b < 0)
		z_div(&x, &one, &x);
	for (; u; u >>= 1) {
		if (u & 1)
			r = (doublecomplex){r.r * x.r - r.i * x.i, r.r * x.i + r.i * x.r};
		x = (doublecomplex){x.r * x.r - x.i * x.i, 2 * x.r * x.i};
	}
	*p = r;
}
void pow_ci(complex *p, complex *a, integer *b)
{
	doublecomplex x = {a->r, a->i};
	pow_zi(&x, &x, b);
	p->r = (real)x.r;
	p->i = (real)x.i;
}

/* Fortran strings are blank padded and carry explicit lengths. */
void s_copy(char *a, char *b, ftnlen la, ftnlen lb)
{
	const ftnlen n = la < lb ? la : lb;
	memmove(a, b, (size_t)n);
	if (la > n)
		memset(a + n, ' ', (size_t)(la - n));
}
integer s_cmp(char *a, char *b, ftnlen la, ftnlen lb)
{
	for (ftnlen i = 0; i < la || i < lb; i++) {
		const unsigned char x = i < la ? (unsigned char)a[i] : ' ', y = i < lb ? (unsigned char)b[i] : ' ';
		if (x != y)
			return x - y;
	}
	return 0;
}
int s_cat(char *out, char *parts[], integer lengths[], integer *count, ftnlen room)
{
	for (integer i = 0; i < *count; i++)
		for (integer j = 0; j < lengths[i] && room > 0; j++, room--)
			*out++ = parts[i][j];
	memset(out, ' ', (size_t)(room > 0 ? room : 0));
	return 0;
}
/* Only slamch/dlamch write, to report an impossible non-IEEE exponent range. */
integer s_wsfe(cilist *a) { (void)a; return 0; }
integer do_fio(ftnint *n, char *p, ftnlen l) { (void)n; (void)p; (void)l; return 0; }
integer e_wsfe(void) { return 0; }

