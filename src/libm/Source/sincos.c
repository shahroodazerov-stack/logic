#include "math.h"

/* Built with -fno-builtin (see CMakeLists.txt): otherwise the compiler merges
 * the sin/cos pairs below into calls to these very functions. */

struct __float2 __sincosf_stret(float v)
{
	struct __float2 rv = {
		sinf(v), cosf(v)
	};
	return rv;
}

struct __double2 __sincos_stret(double v)
{
	struct __double2 rv = {
		sin(v), cos(v)
	};
	return rv;
}

/* Reducing by the period before scaling by pi keeps multiples of 1/2 exact and
 * large arguments accurate. */
double __sinpi(double x)
{
	const double r = fabs(x = remainder(x, 2));

	if (r == 0 || r == 1)
		return copysign(0, x);
	if (r <= 0.25)
		return sin(M_PI * x);
	return copysign(r <= 0.75 ? cos(M_PI * (0.5 - r)) : sin(M_PI * (1 - r)), x);
}

double __cospi(double x)
{
	const double r = fabs(remainder(x, 2));

	if (r <= 0.25)
		return cos(M_PI * r);
	return r <= 0.75 ? sin(M_PI * (0.5 - r)) : -cos(M_PI * (1 - r));
}

double __tanpi(double x)
{
	return __sinpi(x) / __cospi(x);
}

float __sinpif(float x) { return __sinpi(x); }
float __cospif(float x) { return __cospi(x); }
float __tanpif(float x) { return __tanpi(x); }

struct __float2 __sincospif_stret(float v)
{
	struct __float2 rv = { __sinpi(v), __cospi(v) };
	return rv;
}

struct __double2 __sincospi_stret(double v)
{
	struct __double2 rv = { __sinpi(v), __cospi(v) };
	return rv;
}
