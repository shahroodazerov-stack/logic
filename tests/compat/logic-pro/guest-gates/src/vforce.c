/* LINK: Accelerate */
#include "check.h"
#include <stdlib.h>
#include <Accelerate/Accelerate.h>

enum { N = 37 };
static const int n = N;
#define UNARY(name, lo, hi, expr) do { \
	double x[N], y[N]; float xf[N], yf[N]; \
	for (int i = 0; i < N; i++) { x[i] = (lo) + ((hi) - (lo)) * i / (N - 1.0) + 0.0137; xf[i] = (float)x[i]; } \
	name(y, x, &n); name##f(yf, xf, &n); \
	for (int i = 0; i < N; i++) { { double v = x[i], want = (expr); CHECK_NEAR(y[i], want, 1e-13 * (1 + fabs(want))); } { double v = xf[i], want = (expr); CHECK_NEAR(yf[i], want, 1e-6 * (1 + fabs(want))); } } \
	name##f_(yf, yf, &n); \
} while (0)
#define BINARY(name, expr) do { \
	double x[N], y[N], z[N]; float xf[N], yf[N], zf[N]; \
	for (int i = 0; i < N; i++) { x[i] = xf[i] = 0.5f + i * 0.25f; y[i] = yf[i] = (i % 7) - 2.5f; } \
	name(z, y, x, &n); name##f(zf, yf, xf, &n); \
	for (int i = 0; i < N; i++) { double v = x[i], u = y[i], want = (expr); CHECK_NEAR(z[i], want, 1e-13 * (1 + fabs(want))); CHECK_NEAR(zf[i], want, 1e-6 * (1 + fabs(want))); } \
} while (0)

static void unary(void)
{
	UNARY(vvacos, -0.9, 0.9, acos(v)); UNARY(vvacosh, 1, 9, acosh(v)); UNARY(vvasin, -0.9, 0.9, asin(v)); UNARY(vvasinh, -5, 5, asinh(v));
	UNARY(vvatan, -5, 5, atan(v)); UNARY(vvatanh, -0.9, 0.9, atanh(v)); UNARY(vvcbrt, -5, 5, cbrt(v)); UNARY(vvceil, -5, 5, ceil(v));
	UNARY(vvcos, -9, 9, cos(v)); UNARY(vvcosh, -3, 3, cosh(v)); UNARY(vvexp, -3, 3, exp(v)); UNARY(vvexp2, -3, 3, pow(2, v)); UNARY(vvexpm1, -2, 2, exp(v) - 1);
	UNARY(vvfabs, -5, 5, fabs(v)); UNARY(vvfloor, -5, 5, floor(v)); UNARY(vvint, -5, 5, trunc(v)); UNARY(vvnint, -5, 5, floor(v + 0.5));
	UNARY(vvlog, 0.1, 9, log(v)); UNARY(vvlog10, 0.1, 9, log10(v)); UNARY(vvlog1p, 0.1, 9, log(1 + v)); UNARY(vvlog2, 0.1, 9, log(v) / M_LN2); UNARY(vvlogb, 0.1, 90, floor(log2(v)));
	UNARY(vvrec, 0.1, 9, 1 / v); UNARY(vvrsqrt, 0.1, 9, 1 / sqrt(v)); UNARY(vvsqrt, 0.1, 9, sqrt(v)); UNARY(vvsin, -9, 9, sin(v)); UNARY(vvsinh, -3, 3, sinh(v));
	UNARY(vvtan, -1.2, 1.2, tan(v)); UNARY(vvtanh, -3, 3, tanh(v)); UNARY(vvsinpi, -2, 2, sin(M_PI * v)); UNARY(vvcospi, -2, 2, cos(M_PI * v)); UNARY(vvtanpi, -0.4, 0.4, tan(M_PI * v));
	const double at[4] = {1, 2.5, -0.5, 1e15 + 1}; double y[4]; const int four = 4; vvsinpi(y, at, &four); CHECK(y[0] == 0 && y[1] == 1 && y[2] == -1 && y[3] == 0);
}
static void binary(void)
{
	/* The first input is the exponent / numerator / ordinate. */
	BINARY(vvpow, pow(v, u)); BINARY(vvdiv, u / v); BINARY(vvatan2, atan2(u, v)); BINARY(vvfmod, fmod(u, v)); BINARY(vvremainder, remainder(u, v)); BINARY(vvcopysign, copysign(u, v));
	const double e = 3, x[2] = {2, -2}; double z[2]; const int two = 2, none = 0; vvpows(z, &e, x, &two); CHECK(z[0] == 8 && z[1] == -8);
	z[0] = 77; vvexp(z, x, &none); CHECK(z[0] == 77);
	const double one = 1, up = 2; vvnextafter(z, &one, &up, (const int[]){1}); CHECK(z[0] > 1 && z[0] < 1 + 1e-15);
}
static void pairs(void)
{
	float x[N], s[N], c[N]; float _Complex cs[N]; for (int i = 0; i < N; i++) x[i] = i * 0.3f - 4;
	vvsincosf(s, c, x, &n); vvcosisinf(cs, x, &n);
	for (int i = 0; i < N; i++) { CHECK_NEAR(s[i], sin(x[i]), 1e-6); CHECK_NEAR(c[i], cos(x[i]), 1e-6); CHECK(__real__ cs[i] == c[i] && __imag__ cs[i] == s[i]); }
}
static void registers(void)
{
	vFloat x = {0.5f, 1, 2, 3}, y = {2, 3, 0.5f, -1}, r = vpowf(x, y); CHECK(r[0] == 0.25f && r[1] == 1 && fabsf(r[2] - sqrtf(2)) < 1e-6f && fabsf(r[3] - 1 / 3.0f) < 1e-7f);
	r = vsqrtf(x); CHECK(r[1] == 1 && fabsf(r[3] - sqrtf(3)) < 1e-6f); r = vdivf(y, x); CHECK(r[0] == 4 && r[2] == 0.25f); vFloat c, s = vsincosf(x, &c); CHECK(fabsf(s[1] - sinf(1)) < 1e-6f && fabsf(c[2] - cosf(2)) < 1e-6f);
	CHECK(vsignbitf(y)[3] == 1 && vsignbitf(y)[0] == 0);
}
int main(void) { CASE(unary); CASE(binary); CASE(pairs); CASE(registers); return CHECK_DONE(); }
