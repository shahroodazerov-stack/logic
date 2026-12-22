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

/* Glue the vendored CBLAS wrappers expect from Fortran, plus vecLib's additions to the reference interface. */
#include "f2c.h"
#undef abs
#undef min
#undef max
#include "cblas.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- subroutine forms of the BLAS functions, as cblas_f77.h names them ---- */

#define CV2(T) integer *n, T *x, integer *incx
#define HIDDEN __attribute__((visibility("hidden")))
#define DOT(name, fn, T, R) \
extern doublereal fn(integer *, T *, integer *, T *, integer *); \
HIDDEN void name(integer *n, T *x, integer *incx, T *y, integer *incy, R *dot) { *dot = (R)fn(n, x, incx, y, incy); }
DOT(sdotsub_, sdot_, real, real)
DOT(ddotsub_, ddot_, doublereal, doublereal)
DOT(dsdotsub_, dsdot_, real, doublereal)
extern doublereal sdsdot_(integer *, real *, real *, integer *, real *, integer *);
HIDDEN void sdsdotsub_(integer *n, real *sb, real *x, integer *incx, real *y, integer *incy, real *dot) { *dot = (real)sdsdot_(n, sb, x, incx, y, incy); }
#define ZDOT(name, fn, T) \
extern void fn(T *, integer *, T *, integer *, T *, integer *); \
HIDDEN void name(integer *n, T *x, integer *incx, T *y, integer *incy, T *dot) { fn(dot, n, x, incx, y, incy); }
ZDOT(cdotcsub_, cdotc_, complex)
ZDOT(cdotusub_, cdotu_, complex)
ZDOT(zdotcsub_, zdotc_, doublecomplex)
ZDOT(zdotusub_, zdotu_, doublecomplex)
#define NORM(name, fn, T, R) \
extern doublereal fn(CV2(T)); \
HIDDEN void name(CV2(T), R *result) { *result = (R)fn(n, x, incx); }
NORM(snrm2sub_, snrm2_, real, real)
NORM(dnrm2sub_, dnrm2_, doublereal, doublereal)
NORM(scnrm2sub_, scnrm2_, complex, real)
NORM(dznrm2sub_, dznrm2_, doublecomplex, doublereal)
NORM(sasumsub_, sasum_, real, real)
NORM(dasumsub_, dasum_, doublereal, doublereal)
NORM(scasumsub_, scasum_, complex, real)
NORM(dzasumsub_, dzasum_, doublecomplex, doublereal)
#define INDEX(name, fn, T) \
extern integer fn(CV2(T)); \
HIDDEN void name(CV2(T), integer *result) { *result = fn(n, x, incx); }
INDEX(isamaxsub_, isamax_, real)
INDEX(idamaxsub_, idamax_, doublereal)
INDEX(icamaxsub_, icamax_, complex)
INDEX(izamaxsub_, izamax_, doublecomplex)

/* The CBLAS wrappers record their entry point here; nothing reads it back. */
HIDDEN int CBLAS_CallFromC, RowMajorStrg;

/* ---- argument errors ---- */

static BLASParamErrorProc error_proc;
void SetBLASParamErrorProc(BLASParamErrorProc ErrorProc) { error_proc = ErrorProc; }

static void parameter_error(const char *routine, int position)
{
	if (error_proc)
		error_proc(routine, "", &position, &position);
	else
		fprintf(stderr, "** On entry to %s, parameter number %d had an illegal value\n", routine, position);
}
int xerbla_(char *srname, integer *info)
{
	char name[33];
	size_t n = strnlen(srname, sizeof name - 1);
	while (n && srname[n - 1] == ' ')
		n--;
	memcpy(name, srname, n);
	name[n] = 0;
	parameter_error(name, *info);
	return 0;
}
int xerbla_array__(char *srname, integer *length, integer *info)
{
	char name[33] = {0};
	memcpy(name, srname, *length < 0 ? 0 : *length > 32 ? 32 : (size_t)*length);
	return xerbla_(name, info);
}
void cblas_xerbla(CBLAS_INT p, const char *rout, const char *form, ...)
{
	(void)form;
	parameter_error(rout, p);
}
int cblas_errprn(CBLAS_INT ierr, CBLAS_INT info, char *form, ...)
{
	va_list args;
	va_start(args, form);
	vfprintf(stderr, form, args);
	va_end(args);
	return ierr < info ? ierr : info;
}

/* ---- catlas and appleblas ---- */

/* BLAS walks a vector with a negative increment from its far end. */
#define FIRST(n, inc) ((inc) < 0 ? (ptrdiff_t)(1 - (n)) * (inc) : 0)
#define CATLAS(p, T) \
void catlas_##p##axpby(int N, T alpha, const T *X, int incX, T beta, T *Y, int incY) \
{ \
	ptrdiff_t x = FIRST(N, incX), y = FIRST(N, incY); \
	for (int i = 0; i < N; i++, x += incX, y += incY) \
		Y[y] = alpha * X[x] + beta * Y[y]; \
} \
void catlas_##p##set(int N, T alpha, T *X, int incX) \
{ \
	ptrdiff_t x = FIRST(N, incX); \
	for (int i = 0; i < N; i++, x += incX) \
		X[x] = alpha; \
} \
void appleblas_##p##geadd(enum CBLAS_LAYOUT Order, enum CBLAS_TRANSPOSE TransA, enum CBLAS_TRANSPOSE TransB, int M, int N, T alpha, const T *A, int lda, T beta, const T *B, int ldb, T *C, int ldc) \
{ \
	const int outer = Order == CblasRowMajor ? M : N, inner = Order == CblasRowMajor ? N : M; \
	for (ptrdiff_t i = 0; i < outer; i++) \
		for (ptrdiff_t j = 0; j < inner; j++) \
			C[i * ldc + j] = alpha * (TransA == CblasNoTrans ? A[i * lda + j] : A[j * lda + i]) \
				+ beta * (TransB == CblasNoTrans ? B[i * ldb + j] : B[j * ldb + i]); \
}
CATLAS(s, float)
CATLAS(d, double)
#define CATLASZ(p, T) \
void catlas_##p##axpby(int N, const void *alpha, const void *X, int incX, const void *beta, void *Y, int incY) \
{ \
	const T a = *(const T *)alpha, b = *(const T *)beta, *in = X; \
	T *out = Y; \
	ptrdiff_t x = FIRST(N, incX), y = FIRST(N, incY); \
	for (int i = 0; i < N; i++, x += incX, y += incY) { \
		const T u = in[x], v = out[y]; \
		out[y].r = a.r * u.r - a.i * u.i + b.r * v.r - b.i * v.i; \
		out[y].i = a.r * u.i + a.i * u.r + b.r * v.i + b.i * v.r; \
	} \
} \
void catlas_##p##set(int N, const void *alpha, void *X, int incX) \
{ \
	const T a = *(const T *)alpha; \
	ptrdiff_t x = FIRST(N, incX); \
	for (int i = 0; i < N; i++, x += incX) \
		((T *)X)[x] = a; \
}
CATLASZ(c, complex)
CATLASZ(z, doublecomplex)
