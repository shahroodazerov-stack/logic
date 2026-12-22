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

/* vForce array functions and the vfp.h single-register functions. Uppercase and
 * underscored names are the Fortran-callable spellings of the same routine. */
#include <libvMisc/libvMisc.h>
#include <math.h>

#define RECIP(x) (1 / (x))
#define RECIPf(x) (1 / (x))
#define RSQRT(x) (1 / sqrt(x))
#define RSQRTf(x) (1 / sqrtf(x))
#define QUOTIENT(y, x) ((y) / (x))
#define QUOTIENTf(y, x) ((y) / (x))
#define POWYX(y, x) pow(x, y)
#define POWYXf(y, x) powf(x, y)

/* Reducing by the period first keeps large arguments and exact zeros accurate. */
static double SINPI(double x)
{
	x = remainder(x, 2);
	if (fabs(x) == 1)
		return copysign(0, x);
	return fabs(x) <= 0.25 ? sin(M_PI * x) : fabs(x) <= 0.75 ? copysign(cos(M_PI * (0.5 - fabs(x))), x) : sin(M_PI * (copysign(1, x) - x));
}
static double COSPI(double x)
{
	x = fabs(remainder(x, 2));
	return x <= 0.25 ? cos(M_PI * x) : x <= 0.75 ? sin(M_PI * (0.5 - x)) : -cos(M_PI * (1 - x));
}
static double TANPI(double x) { return SINPI(x) / COSPI(x); }
static float SINPIf(float x) { return (float)SINPI(x); }
static float COSPIf(float x) { return (float)COSPI(x); }
static float TANPIf(float x) { return (float)TANPI(x); }

void vvacos(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = acos(x[i]); }
void vvacos_(double *y, const double *x, const int *n) { vvacos(y, x, n); }
void VVACOS(double *y, const double *x, const int *n) { vvacos(y, x, n); }
void VVACOS_(double *y, const double *x, const int *n) { vvacos(y, x, n); }
void vvacosh(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = acosh(x[i]); }
void vvacosh_(double *y, const double *x, const int *n) { vvacosh(y, x, n); }
void VVACOSH(double *y, const double *x, const int *n) { vvacosh(y, x, n); }
void VVACOSH_(double *y, const double *x, const int *n) { vvacosh(y, x, n); }
void vvasin(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = asin(x[i]); }
void vvasin_(double *y, const double *x, const int *n) { vvasin(y, x, n); }
void VVASIN(double *y, const double *x, const int *n) { vvasin(y, x, n); }
void VVASIN_(double *y, const double *x, const int *n) { vvasin(y, x, n); }
void vvasinh(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = asinh(x[i]); }
void vvasinh_(double *y, const double *x, const int *n) { vvasinh(y, x, n); }
void VVASINH(double *y, const double *x, const int *n) { vvasinh(y, x, n); }
void VVASINH_(double *y, const double *x, const int *n) { vvasinh(y, x, n); }
void vvatan(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = atan(x[i]); }
void vvatan_(double *y, const double *x, const int *n) { vvatan(y, x, n); }
void VVATAN(double *y, const double *x, const int *n) { vvatan(y, x, n); }
void VVATAN_(double *y, const double *x, const int *n) { vvatan(y, x, n); }
void vvatanh(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = atanh(x[i]); }
void vvatanh_(double *y, const double *x, const int *n) { vvatanh(y, x, n); }
void VVATANH(double *y, const double *x, const int *n) { vvatanh(y, x, n); }
void VVATANH_(double *y, const double *x, const int *n) { vvatanh(y, x, n); }
void vvcbrt(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = cbrt(x[i]); }
void vvcbrt_(double *y, const double *x, const int *n) { vvcbrt(y, x, n); }
void VVCBRT(double *y, const double *x, const int *n) { vvcbrt(y, x, n); }
void VVCBRT_(double *y, const double *x, const int *n) { vvcbrt(y, x, n); }
void vvceil(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = ceil(x[i]); }
void vvceil_(double *y, const double *x, const int *n) { vvceil(y, x, n); }
void VVCEIL(double *y, const double *x, const int *n) { vvceil(y, x, n); }
void VVCEIL_(double *y, const double *x, const int *n) { vvceil(y, x, n); }
void vvcos(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = cos(x[i]); }
void vvcos_(double *y, const double *x, const int *n) { vvcos(y, x, n); }
void VVCOS(double *y, const double *x, const int *n) { vvcos(y, x, n); }
void VVCOS_(double *y, const double *x, const int *n) { vvcos(y, x, n); }
void vvcosh(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = cosh(x[i]); }
void vvcosh_(double *y, const double *x, const int *n) { vvcosh(y, x, n); }
void VVCOSH(double *y, const double *x, const int *n) { vvcosh(y, x, n); }
void VVCOSH_(double *y, const double *x, const int *n) { vvcosh(y, x, n); }
void vvexp(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = exp(x[i]); }
void vvexp_(double *y, const double *x, const int *n) { vvexp(y, x, n); }
void VVEXP(double *y, const double *x, const int *n) { vvexp(y, x, n); }
void VVEXP_(double *y, const double *x, const int *n) { vvexp(y, x, n); }
void vvexp2(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = exp2(x[i]); }
void vvexp2_(double *y, const double *x, const int *n) { vvexp2(y, x, n); }
void VVEXP2(double *y, const double *x, const int *n) { vvexp2(y, x, n); }
void VVEXP2_(double *y, const double *x, const int *n) { vvexp2(y, x, n); }
void vvexpm1(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = expm1(x[i]); }
void vvexpm1_(double *y, const double *x, const int *n) { vvexpm1(y, x, n); }
void VVEXPM1(double *y, const double *x, const int *n) { vvexpm1(y, x, n); }
void VVEXPM1_(double *y, const double *x, const int *n) { vvexpm1(y, x, n); }
void vvfabs(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = fabs(x[i]); }
void vvfabs_(double *y, const double *x, const int *n) { vvfabs(y, x, n); }
void VVFABS(double *y, const double *x, const int *n) { vvfabs(y, x, n); }
void VVFABS_(double *y, const double *x, const int *n) { vvfabs(y, x, n); }
void vvfloor(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = floor(x[i]); }
void vvfloor_(double *y, const double *x, const int *n) { vvfloor(y, x, n); }
void VVFLOOR(double *y, const double *x, const int *n) { vvfloor(y, x, n); }
void VVFLOOR_(double *y, const double *x, const int *n) { vvfloor(y, x, n); }
void vvint(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = trunc(x[i]); }
void vvint_(double *y, const double *x, const int *n) { vvint(y, x, n); }
void VVINT(double *y, const double *x, const int *n) { vvint(y, x, n); }
void VVINT_(double *y, const double *x, const int *n) { vvint(y, x, n); }
void vvlog(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = log(x[i]); }
void vvlog_(double *y, const double *x, const int *n) { vvlog(y, x, n); }
void VVLOG(double *y, const double *x, const int *n) { vvlog(y, x, n); }
void VVLOG_(double *y, const double *x, const int *n) { vvlog(y, x, n); }
void vvlog10(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = log10(x[i]); }
void vvlog10_(double *y, const double *x, const int *n) { vvlog10(y, x, n); }
void VVLOG10(double *y, const double *x, const int *n) { vvlog10(y, x, n); }
void VVLOG10_(double *y, const double *x, const int *n) { vvlog10(y, x, n); }
void vvlog1p(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = log1p(x[i]); }
void vvlog1p_(double *y, const double *x, const int *n) { vvlog1p(y, x, n); }
void VVLOG1P(double *y, const double *x, const int *n) { vvlog1p(y, x, n); }
void VVLOG1P_(double *y, const double *x, const int *n) { vvlog1p(y, x, n); }
void vvlog2(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = log2(x[i]); }
void vvlog2_(double *y, const double *x, const int *n) { vvlog2(y, x, n); }
void VVLOG2(double *y, const double *x, const int *n) { vvlog2(y, x, n); }
void VVLOG2_(double *y, const double *x, const int *n) { vvlog2(y, x, n); }
void vvlogb(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = logb(x[i]); }
void vvlogb_(double *y, const double *x, const int *n) { vvlogb(y, x, n); }
void VVLOGB(double *y, const double *x, const int *n) { vvlogb(y, x, n); }
void VVLOGB_(double *y, const double *x, const int *n) { vvlogb(y, x, n); }
void vvnint(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = rint(x[i]); }
void vvnint_(double *y, const double *x, const int *n) { vvnint(y, x, n); }
void VVNINT(double *y, const double *x, const int *n) { vvnint(y, x, n); }
void VVNINT_(double *y, const double *x, const int *n) { vvnint(y, x, n); }
void vvrec(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = RECIP(x[i]); }
void vvrec_(double *y, const double *x, const int *n) { vvrec(y, x, n); }
void VVREC(double *y, const double *x, const int *n) { vvrec(y, x, n); }
void VVREC_(double *y, const double *x, const int *n) { vvrec(y, x, n); }
void vvrsqrt(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = RSQRT(x[i]); }
void vvrsqrt_(double *y, const double *x, const int *n) { vvrsqrt(y, x, n); }
void VVRSQRT(double *y, const double *x, const int *n) { vvrsqrt(y, x, n); }
void VVRSQRT_(double *y, const double *x, const int *n) { vvrsqrt(y, x, n); }
void vvsin(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = sin(x[i]); }
void vvsin_(double *y, const double *x, const int *n) { vvsin(y, x, n); }
void VVSIN(double *y, const double *x, const int *n) { vvsin(y, x, n); }
void VVSIN_(double *y, const double *x, const int *n) { vvsin(y, x, n); }
void vvsinh(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = sinh(x[i]); }
void vvsinh_(double *y, const double *x, const int *n) { vvsinh(y, x, n); }
void VVSINH(double *y, const double *x, const int *n) { vvsinh(y, x, n); }
void VVSINH_(double *y, const double *x, const int *n) { vvsinh(y, x, n); }
void vvsqrt(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = sqrt(x[i]); }
void vvsqrt_(double *y, const double *x, const int *n) { vvsqrt(y, x, n); }
void VVSQRT(double *y, const double *x, const int *n) { vvsqrt(y, x, n); }
void VVSQRT_(double *y, const double *x, const int *n) { vvsqrt(y, x, n); }
void vvtan(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = tan(x[i]); }
void vvtan_(double *y, const double *x, const int *n) { vvtan(y, x, n); }
void VVTAN(double *y, const double *x, const int *n) { vvtan(y, x, n); }
void VVTAN_(double *y, const double *x, const int *n) { vvtan(y, x, n); }
void vvtanh(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = tanh(x[i]); }
void vvtanh_(double *y, const double *x, const int *n) { vvtanh(y, x, n); }
void VVTANH(double *y, const double *x, const int *n) { vvtanh(y, x, n); }
void VVTANH_(double *y, const double *x, const int *n) { vvtanh(y, x, n); }
void vvcospi(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = COSPI(x[i]); }
void vvcospi_(double *y, const double *x, const int *n) { vvcospi(y, x, n); }
void VVCOSPI(double *y, const double *x, const int *n) { vvcospi(y, x, n); }
void VVCOSPI_(double *y, const double *x, const int *n) { vvcospi(y, x, n); }
void vvsinpi(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = SINPI(x[i]); }
void vvsinpi_(double *y, const double *x, const int *n) { vvsinpi(y, x, n); }
void VVSINPI(double *y, const double *x, const int *n) { vvsinpi(y, x, n); }
void VVSINPI_(double *y, const double *x, const int *n) { vvsinpi(y, x, n); }
void vvtanpi(double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = TANPI(x[i]); }
void vvtanpi_(double *y, const double *x, const int *n) { vvtanpi(y, x, n); }
void VVTANPI(double *y, const double *x, const int *n) { vvtanpi(y, x, n); }
void VVTANPI_(double *y, const double *x, const int *n) { vvtanpi(y, x, n); }
void vvatan2(double *z, const double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) z[i] = atan2(y[i], x[i]); }
void vvatan2_(double *z, const double *y, const double *x, const int *n) { vvatan2(z, y, x, n); }
void VVATAN2(double *z, const double *y, const double *x, const int *n) { vvatan2(z, y, x, n); }
void VVATAN2_(double *z, const double *y, const double *x, const int *n) { vvatan2(z, y, x, n); }
void vvcopysign(double *z, const double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) z[i] = copysign(y[i], x[i]); }
void vvcopysign_(double *z, const double *y, const double *x, const int *n) { vvcopysign(z, y, x, n); }
void VVCOPYSIGN(double *z, const double *y, const double *x, const int *n) { vvcopysign(z, y, x, n); }
void VVCOPYSIGN_(double *z, const double *y, const double *x, const int *n) { vvcopysign(z, y, x, n); }
void vvdiv(double *z, const double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) z[i] = QUOTIENT(y[i], x[i]); }
void vvdiv_(double *z, const double *y, const double *x, const int *n) { vvdiv(z, y, x, n); }
void VVDIV(double *z, const double *y, const double *x, const int *n) { vvdiv(z, y, x, n); }
void VVDIV_(double *z, const double *y, const double *x, const int *n) { vvdiv(z, y, x, n); }
void vvfmod(double *z, const double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) z[i] = fmod(y[i], x[i]); }
void vvfmod_(double *z, const double *y, const double *x, const int *n) { vvfmod(z, y, x, n); }
void VVFMOD(double *z, const double *y, const double *x, const int *n) { vvfmod(z, y, x, n); }
void VVFMOD_(double *z, const double *y, const double *x, const int *n) { vvfmod(z, y, x, n); }
void vvnextafter(double *z, const double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) z[i] = nextafter(y[i], x[i]); }
void vvnextafter_(double *z, const double *y, const double *x, const int *n) { vvnextafter(z, y, x, n); }
void VVNEXTAFTER(double *z, const double *y, const double *x, const int *n) { vvnextafter(z, y, x, n); }
void VVNEXTAFTER_(double *z, const double *y, const double *x, const int *n) { vvnextafter(z, y, x, n); }
void vvpow(double *z, const double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) z[i] = POWYX(y[i], x[i]); }
void vvpow_(double *z, const double *y, const double *x, const int *n) { vvpow(z, y, x, n); }
void VVPOW(double *z, const double *y, const double *x, const int *n) { vvpow(z, y, x, n); }
void VVPOW_(double *z, const double *y, const double *x, const int *n) { vvpow(z, y, x, n); }
void vvremainder(double *z, const double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) z[i] = remainder(y[i], x[i]); }
void vvremainder_(double *z, const double *y, const double *x, const int *n) { vvremainder(z, y, x, n); }
void VVREMAINDER(double *z, const double *y, const double *x, const int *n) { vvremainder(z, y, x, n); }
void VVREMAINDER_(double *z, const double *y, const double *x, const int *n) { vvremainder(z, y, x, n); }
void vvpows(double *z, const double *y, const double *x, const int *n) { const double e = *y; for (int i = 0; i < *n; i++) z[i] = pow(x[i], e); }
void vvpows_(double *z, const double *y, const double *x, const int *n) { vvpows(z, y, x, n); }
void VVPOWS(double *z, const double *y, const double *x, const int *n) { vvpows(z, y, x, n); }
void VVPOWS_(double *z, const double *y, const double *x, const int *n) { vvpows(z, y, x, n); }
void vvsincos(double *z, double *y, const double *x, const int *n) { for (int i = 0; i < *n; i++) { const double a = x[i]; z[i] = sin(a); y[i] = cos(a); } }
void vvsincos_(double *z, double *y, const double *x, const int *n) { vvsincos(z, y, x, n); }
void VVSINCOS(double *z, double *y, const double *x, const int *n) { vvsincos(z, y, x, n); }
void VVSINCOS_(double *z, double *y, const double *x, const int *n) { vvsincos(z, y, x, n); }
void vvcosisin(double _Complex *C, const double *x, const int *n) { double *c = (double *)C; for (int i = *n; i-- > 0;) { const double a = x[i]; c[2 * i] = cos(a); c[2 * i + 1] = sin(a); } }
void vvcosisin_(double _Complex *C, const double *x, const int *n) { vvcosisin(C, x, n); }
void VVCOSISIN(double _Complex *C, const double *x, const int *n) { vvcosisin(C, x, n); }
void VVCOSISIN_(double _Complex *C, const double *x, const int *n) { vvcosisin(C, x, n); }
void vvacosf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = acosf(x[i]); }
void vvacosf_(float *y, const float *x, const int *n) { vvacosf(y, x, n); }
void VVACOSF(float *y, const float *x, const int *n) { vvacosf(y, x, n); }
void VVACOSF_(float *y, const float *x, const int *n) { vvacosf(y, x, n); }
void vvacoshf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = acoshf(x[i]); }
void vvacoshf_(float *y, const float *x, const int *n) { vvacoshf(y, x, n); }
void VVACOSHF(float *y, const float *x, const int *n) { vvacoshf(y, x, n); }
void VVACOSHF_(float *y, const float *x, const int *n) { vvacoshf(y, x, n); }
void vvasinf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = asinf(x[i]); }
void vvasinf_(float *y, const float *x, const int *n) { vvasinf(y, x, n); }
void VVASINF(float *y, const float *x, const int *n) { vvasinf(y, x, n); }
void VVASINF_(float *y, const float *x, const int *n) { vvasinf(y, x, n); }
void vvasinhf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = asinhf(x[i]); }
void vvasinhf_(float *y, const float *x, const int *n) { vvasinhf(y, x, n); }
void VVASINHF(float *y, const float *x, const int *n) { vvasinhf(y, x, n); }
void VVASINHF_(float *y, const float *x, const int *n) { vvasinhf(y, x, n); }
void vvatanf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = atanf(x[i]); }
void vvatanf_(float *y, const float *x, const int *n) { vvatanf(y, x, n); }
void VVATANF(float *y, const float *x, const int *n) { vvatanf(y, x, n); }
void VVATANF_(float *y, const float *x, const int *n) { vvatanf(y, x, n); }
void vvatanhf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = atanhf(x[i]); }
void vvatanhf_(float *y, const float *x, const int *n) { vvatanhf(y, x, n); }
void VVATANHF(float *y, const float *x, const int *n) { vvatanhf(y, x, n); }
void VVATANHF_(float *y, const float *x, const int *n) { vvatanhf(y, x, n); }
void vvcbrtf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = cbrtf(x[i]); }
void vvcbrtf_(float *y, const float *x, const int *n) { vvcbrtf(y, x, n); }
void VVCBRTF(float *y, const float *x, const int *n) { vvcbrtf(y, x, n); }
void VVCBRTF_(float *y, const float *x, const int *n) { vvcbrtf(y, x, n); }
void vvceilf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = ceilf(x[i]); }
void vvceilf_(float *y, const float *x, const int *n) { vvceilf(y, x, n); }
void VVCEILF(float *y, const float *x, const int *n) { vvceilf(y, x, n); }
void VVCEILF_(float *y, const float *x, const int *n) { vvceilf(y, x, n); }
void vvcosf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = cosf(x[i]); }
void vvcosf_(float *y, const float *x, const int *n) { vvcosf(y, x, n); }
void VVCOSF(float *y, const float *x, const int *n) { vvcosf(y, x, n); }
void VVCOSF_(float *y, const float *x, const int *n) { vvcosf(y, x, n); }
void vvcoshf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = coshf(x[i]); }
void vvcoshf_(float *y, const float *x, const int *n) { vvcoshf(y, x, n); }
void VVCOSHF(float *y, const float *x, const int *n) { vvcoshf(y, x, n); }
void VVCOSHF_(float *y, const float *x, const int *n) { vvcoshf(y, x, n); }
void vvexpf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = expf(x[i]); }
void vvexpf_(float *y, const float *x, const int *n) { vvexpf(y, x, n); }
void VVEXPF(float *y, const float *x, const int *n) { vvexpf(y, x, n); }
void VVEXPF_(float *y, const float *x, const int *n) { vvexpf(y, x, n); }
void vvexp2f(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = exp2f(x[i]); }
void vvexp2f_(float *y, const float *x, const int *n) { vvexp2f(y, x, n); }
void VVEXP2F(float *y, const float *x, const int *n) { vvexp2f(y, x, n); }
void VVEXP2F_(float *y, const float *x, const int *n) { vvexp2f(y, x, n); }
void vvexpm1f(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = expm1f(x[i]); }
void vvexpm1f_(float *y, const float *x, const int *n) { vvexpm1f(y, x, n); }
void VVEXPM1F(float *y, const float *x, const int *n) { vvexpm1f(y, x, n); }
void VVEXPM1F_(float *y, const float *x, const int *n) { vvexpm1f(y, x, n); }
void vvfabsf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = fabsf(x[i]); }
void vvfabsf_(float *y, const float *x, const int *n) { vvfabsf(y, x, n); }
void VVFABSF(float *y, const float *x, const int *n) { vvfabsf(y, x, n); }
void VVFABSF_(float *y, const float *x, const int *n) { vvfabsf(y, x, n); }
void vvfabf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = fabsf(x[i]); }
void vvfabf_(float *y, const float *x, const int *n) { vvfabf(y, x, n); }
void VVFABF(float *y, const float *x, const int *n) { vvfabf(y, x, n); }
void VVFABF_(float *y, const float *x, const int *n) { vvfabf(y, x, n); }
void vvfloorf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = floorf(x[i]); }
void vvfloorf_(float *y, const float *x, const int *n) { vvfloorf(y, x, n); }
void VVFLOORF(float *y, const float *x, const int *n) { vvfloorf(y, x, n); }
void VVFLOORF_(float *y, const float *x, const int *n) { vvfloorf(y, x, n); }
void vvintf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = truncf(x[i]); }
void vvintf_(float *y, const float *x, const int *n) { vvintf(y, x, n); }
void VVINTF(float *y, const float *x, const int *n) { vvintf(y, x, n); }
void VVINTF_(float *y, const float *x, const int *n) { vvintf(y, x, n); }
void vvlogf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = logf(x[i]); }
void vvlogf_(float *y, const float *x, const int *n) { vvlogf(y, x, n); }
void VVLOGF(float *y, const float *x, const int *n) { vvlogf(y, x, n); }
void VVLOGF_(float *y, const float *x, const int *n) { vvlogf(y, x, n); }
void vvlog10f(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = log10f(x[i]); }
void vvlog10f_(float *y, const float *x, const int *n) { vvlog10f(y, x, n); }
void VVLOG10F(float *y, const float *x, const int *n) { vvlog10f(y, x, n); }
void VVLOG10F_(float *y, const float *x, const int *n) { vvlog10f(y, x, n); }
void vvlog1pf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = log1pf(x[i]); }
void vvlog1pf_(float *y, const float *x, const int *n) { vvlog1pf(y, x, n); }
void VVLOG1PF(float *y, const float *x, const int *n) { vvlog1pf(y, x, n); }
void VVLOG1PF_(float *y, const float *x, const int *n) { vvlog1pf(y, x, n); }
void vvlog2f(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = log2f(x[i]); }
void vvlog2f_(float *y, const float *x, const int *n) { vvlog2f(y, x, n); }
void VVLOG2F(float *y, const float *x, const int *n) { vvlog2f(y, x, n); }
void VVLOG2F_(float *y, const float *x, const int *n) { vvlog2f(y, x, n); }
void vvlogbf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = logbf(x[i]); }
void vvlogbf_(float *y, const float *x, const int *n) { vvlogbf(y, x, n); }
void VVLOGBF(float *y, const float *x, const int *n) { vvlogbf(y, x, n); }
void VVLOGBF_(float *y, const float *x, const int *n) { vvlogbf(y, x, n); }
void vvnintf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = rintf(x[i]); }
void vvnintf_(float *y, const float *x, const int *n) { vvnintf(y, x, n); }
void VVNINTF(float *y, const float *x, const int *n) { vvnintf(y, x, n); }
void VVNINTF_(float *y, const float *x, const int *n) { vvnintf(y, x, n); }
void vvrecf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = RECIPf(x[i]); }
void vvrecf_(float *y, const float *x, const int *n) { vvrecf(y, x, n); }
void VVRECF(float *y, const float *x, const int *n) { vvrecf(y, x, n); }
void VVRECF_(float *y, const float *x, const int *n) { vvrecf(y, x, n); }
void vvrsqrtf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = RSQRTf(x[i]); }
void vvrsqrtf_(float *y, const float *x, const int *n) { vvrsqrtf(y, x, n); }
void VVRSQRTF(float *y, const float *x, const int *n) { vvrsqrtf(y, x, n); }
void VVRSQRTF_(float *y, const float *x, const int *n) { vvrsqrtf(y, x, n); }
void vvsinf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = sinf(x[i]); }
void vvsinf_(float *y, const float *x, const int *n) { vvsinf(y, x, n); }
void VVSINF(float *y, const float *x, const int *n) { vvsinf(y, x, n); }
void VVSINF_(float *y, const float *x, const int *n) { vvsinf(y, x, n); }
void vvsinhf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = sinhf(x[i]); }
void vvsinhf_(float *y, const float *x, const int *n) { vvsinhf(y, x, n); }
void VVSINHF(float *y, const float *x, const int *n) { vvsinhf(y, x, n); }
void VVSINHF_(float *y, const float *x, const int *n) { vvsinhf(y, x, n); }
void vvsqrtf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = sqrtf(x[i]); }
void vvsqrtf_(float *y, const float *x, const int *n) { vvsqrtf(y, x, n); }
void VVSQRTF(float *y, const float *x, const int *n) { vvsqrtf(y, x, n); }
void VVSQRTF_(float *y, const float *x, const int *n) { vvsqrtf(y, x, n); }
void vvtanf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = tanf(x[i]); }
void vvtanf_(float *y, const float *x, const int *n) { vvtanf(y, x, n); }
void VVTANF(float *y, const float *x, const int *n) { vvtanf(y, x, n); }
void VVTANF_(float *y, const float *x, const int *n) { vvtanf(y, x, n); }
void vvtanhf(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = tanhf(x[i]); }
void vvtanhf_(float *y, const float *x, const int *n) { vvtanhf(y, x, n); }
void VVTANHF(float *y, const float *x, const int *n) { vvtanhf(y, x, n); }
void VVTANHF_(float *y, const float *x, const int *n) { vvtanhf(y, x, n); }
void vvcospif(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = COSPIf(x[i]); }
void vvcospif_(float *y, const float *x, const int *n) { vvcospif(y, x, n); }
void VVCOSPIF(float *y, const float *x, const int *n) { vvcospif(y, x, n); }
void VVCOSPIF_(float *y, const float *x, const int *n) { vvcospif(y, x, n); }
void vvsinpif(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = SINPIf(x[i]); }
void vvsinpif_(float *y, const float *x, const int *n) { vvsinpif(y, x, n); }
void VVSINPIF(float *y, const float *x, const int *n) { vvsinpif(y, x, n); }
void VVSINPIF_(float *y, const float *x, const int *n) { vvsinpif(y, x, n); }
void vvtanpif(float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) y[i] = TANPIf(x[i]); }
void vvtanpif_(float *y, const float *x, const int *n) { vvtanpif(y, x, n); }
void VVTANPIF(float *y, const float *x, const int *n) { vvtanpif(y, x, n); }
void VVTANPIF_(float *y, const float *x, const int *n) { vvtanpif(y, x, n); }
void vvatan2f(float *z, const float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) z[i] = atan2f(y[i], x[i]); }
void vvatan2f_(float *z, const float *y, const float *x, const int *n) { vvatan2f(z, y, x, n); }
void VVATAN2F(float *z, const float *y, const float *x, const int *n) { vvatan2f(z, y, x, n); }
void VVATAN2F_(float *z, const float *y, const float *x, const int *n) { vvatan2f(z, y, x, n); }
void vvcopysignf(float *z, const float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) z[i] = copysignf(y[i], x[i]); }
void vvcopysignf_(float *z, const float *y, const float *x, const int *n) { vvcopysignf(z, y, x, n); }
void VVCOPYSIGNF(float *z, const float *y, const float *x, const int *n) { vvcopysignf(z, y, x, n); }
void VVCOPYSIGNF_(float *z, const float *y, const float *x, const int *n) { vvcopysignf(z, y, x, n); }
void vvdivf(float *z, const float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) z[i] = QUOTIENTf(y[i], x[i]); }
void vvdivf_(float *z, const float *y, const float *x, const int *n) { vvdivf(z, y, x, n); }
void VVDIVF(float *z, const float *y, const float *x, const int *n) { vvdivf(z, y, x, n); }
void VVDIVF_(float *z, const float *y, const float *x, const int *n) { vvdivf(z, y, x, n); }
void vvfmodf(float *z, const float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) z[i] = fmodf(y[i], x[i]); }
void vvfmodf_(float *z, const float *y, const float *x, const int *n) { vvfmodf(z, y, x, n); }
void VVFMODF(float *z, const float *y, const float *x, const int *n) { vvfmodf(z, y, x, n); }
void VVFMODF_(float *z, const float *y, const float *x, const int *n) { vvfmodf(z, y, x, n); }
void vvnextafterf(float *z, const float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) z[i] = nextafterf(y[i], x[i]); }
void vvnextafterf_(float *z, const float *y, const float *x, const int *n) { vvnextafterf(z, y, x, n); }
void VVNEXTAFTERF(float *z, const float *y, const float *x, const int *n) { vvnextafterf(z, y, x, n); }
void VVNEXTAFTERF_(float *z, const float *y, const float *x, const int *n) { vvnextafterf(z, y, x, n); }
void vvpowf(float *z, const float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) z[i] = POWYXf(y[i], x[i]); }
void vvpowf_(float *z, const float *y, const float *x, const int *n) { vvpowf(z, y, x, n); }
void VVPOWF(float *z, const float *y, const float *x, const int *n) { vvpowf(z, y, x, n); }
void VVPOWF_(float *z, const float *y, const float *x, const int *n) { vvpowf(z, y, x, n); }
void vvremainderf(float *z, const float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) z[i] = remainderf(y[i], x[i]); }
void vvremainderf_(float *z, const float *y, const float *x, const int *n) { vvremainderf(z, y, x, n); }
void VVREMAINDERF(float *z, const float *y, const float *x, const int *n) { vvremainderf(z, y, x, n); }
void VVREMAINDERF_(float *z, const float *y, const float *x, const int *n) { vvremainderf(z, y, x, n); }
void vvpowsf(float *z, const float *y, const float *x, const int *n) { const float e = *y; for (int i = 0; i < *n; i++) z[i] = powf(x[i], e); }
void vvpowsf_(float *z, const float *y, const float *x, const int *n) { vvpowsf(z, y, x, n); }
void VVPOWSF(float *z, const float *y, const float *x, const int *n) { vvpowsf(z, y, x, n); }
void VVPOWSF_(float *z, const float *y, const float *x, const int *n) { vvpowsf(z, y, x, n); }
void vvsincosf(float *z, float *y, const float *x, const int *n) { for (int i = 0; i < *n; i++) { const float a = x[i]; z[i] = sinf(a); y[i] = cosf(a); } }
void vvsincosf_(float *z, float *y, const float *x, const int *n) { vvsincosf(z, y, x, n); }
void VVSINCOSF(float *z, float *y, const float *x, const int *n) { vvsincosf(z, y, x, n); }
void VVSINCOSF_(float *z, float *y, const float *x, const int *n) { vvsincosf(z, y, x, n); }
void vvcosisinf(float _Complex *C, const float *x, const int *n) { float *c = (float *)C; for (int i = *n; i-- > 0;) { const float a = x[i]; c[2 * i] = cosf(a); c[2 * i + 1] = sinf(a); } }
void vvcosisinf_(float _Complex *C, const float *x, const int *n) { vvcosisinf(C, x, n); }
void VVCOSISINF(float _Complex *C, const float *x, const int *n) { vvcosisinf(C, x, n); }
void VVCOSISINF_(float _Complex *C, const float *x, const int *n) { vvcosisinf(C, x, n); }
vFloat vacosf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = acosf(x[i]); return x; }
vFloat vacoshf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = acoshf(x[i]); return x; }
vFloat vasinf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = asinf(x[i]); return x; }
vFloat vasinhf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = asinhf(x[i]); return x; }
vFloat vatanf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = atanf(x[i]); return x; }
vFloat vatanhf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = atanhf(x[i]); return x; }
vFloat vceilf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = ceilf(x[i]); return x; }
vFloat vcosf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = cosf(x[i]); return x; }
vFloat vcoshf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = coshf(x[i]); return x; }
vFloat vcospif(vFloat x) { for (int i = 0; i < 4; i++) x[i] = COSPIf(x[i]); return x; }
vFloat vexp2f(vFloat x) { for (int i = 0; i < 4; i++) x[i] = exp2f(x[i]); return x; }
vFloat vexpf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = expf(x[i]); return x; }
vFloat vexpm1f(vFloat x) { for (int i = 0; i < 4; i++) x[i] = expm1f(x[i]); return x; }
vFloat vfabf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = fabsf(x[i]); return x; }
vFloat vfabsf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = fabsf(x[i]); return x; }
vFloat vfloorf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = floorf(x[i]); return x; }
vFloat vintf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = truncf(x[i]); return x; }
vFloat vlog10f(vFloat x) { for (int i = 0; i < 4; i++) x[i] = log10f(x[i]); return x; }
vFloat vlog1pf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = log1pf(x[i]); return x; }
vFloat vlog2f(vFloat x) { for (int i = 0; i < 4; i++) x[i] = log2f(x[i]); return x; }
vFloat vlogbf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = logbf(x[i]); return x; }
vFloat vlogf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = logf(x[i]); return x; }
vFloat vnintf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = rintf(x[i]); return x; }
vFloat vrecf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = RECIPf(x[i]); return x; }
vFloat vrsqrtf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = RSQRTf(x[i]); return x; }
vFloat vsinf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = sinf(x[i]); return x; }
vFloat vsinhf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = sinhf(x[i]); return x; }
vFloat vsinpif(vFloat x) { for (int i = 0; i < 4; i++) x[i] = SINPIf(x[i]); return x; }
vFloat vsqrtf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = sqrtf(x[i]); return x; }
vFloat vtanf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = tanf(x[i]); return x; }
vFloat vtanhf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = tanhf(x[i]); return x; }
vFloat vtanpif(vFloat x) { for (int i = 0; i < 4; i++) x[i] = TANPIf(x[i]); return x; }
vFloat vtruncf(vFloat x) { for (int i = 0; i < 4; i++) x[i] = truncf(x[i]); return x; }
vFloat vatan2f(vFloat y, vFloat x) { for (int i = 0; i < 4; i++) y[i] = atan2f(y[i], x[i]); return y; }
vFloat vcopysignf(vFloat y, vFloat x) { for (int i = 0; i < 4; i++) y[i] = copysignf(y[i], x[i]); return y; }
vFloat vdivf(vFloat y, vFloat x) { for (int i = 0; i < 4; i++) y[i] = QUOTIENTf(y[i], x[i]); return y; }
vFloat vfmodf(vFloat y, vFloat x) { for (int i = 0; i < 4; i++) y[i] = fmodf(y[i], x[i]); return y; }
vFloat vnextafterf(vFloat y, vFloat x) { for (int i = 0; i < 4; i++) y[i] = nextafterf(y[i], x[i]); return y; }
vFloat vremainderf(vFloat y, vFloat x) { for (int i = 0; i < 4; i++) y[i] = remainderf(y[i], x[i]); return y; }
vFloat vpowf(vFloat x, vFloat y) { for (int i = 0; i < 4; i++) x[i] = powf(x[i], y[i]); return x; }
vFloat vipowf(vFloat x, vSInt32 y) { for (int i = 0; i < 4; i++) x[i] = powf(x[i], (float)y[i]); return x; }
vFloat vscalbf(vFloat x, vSInt32 n) { for (int i = 0; i < 4; i++) x[i] = scalbnf(x[i], n[i]); return x; }
vFloat vsincosf(vFloat x, vFloat *cosine) { vFloat s; for (int i = 0; i < 4; i++) { s[i] = sinf(x[i]); (*cosine)[i] = cosf(x[i]); } return s; }
vFloat vremquof(vFloat x, vFloat y, vUInt32 *quotient) { for (int i = 0; i < 4; i++) { int q; x[i] = remquof(x[i], y[i], &q); (*quotient)[i] = (unsigned)q; } return x; }
vUInt32 vclassifyf(vFloat x) { vUInt32 r; for (int i = 0; i < 4; i++) r[i] = (unsigned)fpclassify(x[i]); return r; }
vUInt32 vsignbitf(vFloat x) { vUInt32 r; for (int i = 0; i < 4; i++) r[i] = signbit(x[i]) != 0; return r; }
vFloat vtablelookup(vSInt32 index, const float *table) { vFloat r; for (int i = 0; i < 4; i++) r[i] = table[index[i]]; return r; }
