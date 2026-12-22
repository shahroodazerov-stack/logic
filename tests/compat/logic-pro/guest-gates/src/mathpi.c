/* LINK: system */
/* The Darwin math.h extensions, and the paired entry points the compiler emits
 * for adjacent sin/cos calls. */
#include "check.h"
#include <math.h>

static void paired(void)
{
	for (int i = -40; i <= 40; i++) {
		volatile double x = i * 0.37;
		struct __double2 p = __sincos_stret(x);
		CHECK_NEAR(p.__sinval, sin(x), 1e-15);
		CHECK_NEAR(p.__cosval, cos(x), 1e-15);
		struct __float2 f = __sincosf_stret(x);
		CHECK_NEAR(f.__sinval, sin((float)x), 1e-7);
		CHECK_NEAR(f.__cosval, cos((float)x), 1e-7);
		p = __sincospi_stret(x / 8);
		CHECK_NEAR(p.__sinval, sin(M_PI * x / 8), 1e-14);
		CHECK_NEAR(p.__cosval, cos(M_PI * x / 8), 1e-14);
	}
}

/* math.h: exact at multiples of 1/2, unlike sin(M_PI * x). */
static void exact(void)
{
	static const double sines[4] = {0, 1, 0, -1};
	for (int i = -9; i <= 9; i++) {
		double x = i / 2.0, s = sines[i & 3], c = sines[(i + 1) & 3];
		CHECK(__sinpi(x) == s && __sinpif(x) == s, "x=%g", x);
		CHECK(__cospi(x) == c && __cospif(x) == c, "x=%g", x);
		CHECK(__sincospi_stret(x).__sinval == s && __sincospif_stret(x).__cosval == c, "x=%g", x);
	}
	CHECK(__sinpi(1e15 + 1) == 0 && __cospi(1e15 + 1) == -1);
	CHECK(isinf(__tanpi(0.5)) && isinf(__tanpif(0.5f)));
	CHECK_NEAR(__tanpi(0.25), 1, 1e-15);
	CHECK(signbit(__sinpi(-0.0)) && !signbit(__sinpi(0.0)));
	CHECK(isnan(__sinpi(NAN)) && isnan(__cospi(INFINITY)) && isnan(__sinpif(INFINITY)));
}
static void powers_of_ten(void)
{
	/* volatile: not to be computed by the compiler */
	volatile double x = 0;
	volatile float f = 0;
	for (x = -20; x <= 20; x++)
		CHECK_NEAR(__exp10(x) / pow(10, x), 1, 1e-15);
	x = 3; CHECK_NEAR(__exp10(x), 1000, 0);
	x = 0.5; CHECK_NEAR(__exp10(x), 3.1622776601683795, 1e-15);
	x = 400; CHECK(isinf(__exp10(x)));
	f = -1; CHECK_NEAR(__exp10f(f), 0.1f, 1e-8);
}

int main(void) { CASE(paired); CASE(exact); CASE(powers_of_ten); return CHECK_DONE(); }
