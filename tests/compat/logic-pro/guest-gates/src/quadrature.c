/* LINK: Accelerate */
/* quadrature_integrate against integrals with known closed forms. */
#include "check.h"
#include <stdlib.h>
#include <Accelerate/Accelerate.h>

static size_t evaluated;
typedef double (*Fn)(double);
static void each(void *arg, size_t n, const double *x, double *y) { evaluated += n; for (size_t i = 0; i < n; i++) y[i] = ((Fn)arg)(x[i]); }
static double value(Fn f, double a, double b, quadrature_integrator kind, size_t points, size_t limit, quadrature_status *st, double *err)
{
	const quadrature_integrate_function fn = { each, (void *)f }; const quadrature_integrate_options o = { kind, 1e-10, 1e-10, points, limit };
	evaluated = 0; return quadrature_integrate(&fn, a, b, &o, st, err, 0, NULL);
}
static double bell(double x) { return exp(-x * x); }
static double runge(double x) { return 1 / (1 + 25 * x * x); }
static double root(double x) { return 1 / sqrt(x); }
static double logarithm(double x) { return log(x); }
static double wave(double x) { return sin(60 * x) + 1; }
static double tail(double x) { return exp(-x); }
static double rise(double x) { return exp(x); }
static double lorentz(double x) { return 1 / (1 + x * x); }
static double pole(double x) { return 1 / x; }
static double circle(double x) { return sqrt(12.5 * 12.5 - (x - 12.5) * (x - 12.5)); }
static double cusp(double x) { return pow(fabs(x - 0.3), 0.25); }
#define GOOD(f, a, b, kind, points, want) do { quadrature_status st = 1; double err = -1, got = value(f, a, b, kind, points, 200, &st, &err); CHECK(st == QUADRATURE_SUCCESS, "%s status %d after %zu", #f, st, evaluated); CHECK_NEAR(got, want, 1e-9 * (1 + fabs(want))); CHECK(err >= 0 && err <= 1e-10 * (1 + fabs(want)) && fabs(got - (want)) <= err * 20 + 1e-14, "error estimate %g for %g", err, got - (want)); } while (0)

static double degree; static double power(double x) { return pow(x, degree) * (degree + 1); }
static void rules(void)
{
	/* An n-point Kronrod rule is exact beyond degree n, so one interval is enough. */
	static const size_t points[] = {15, 21, 31, 41, 51, 61, 0};
	for (int i = 0; i < 7; i++) for (degree = 0; degree <= 22; degree += 2) { quadrature_status st; double got = value(power, -1, 1, QUADRATURE_INTEGRATE_QAG, points[i], 1, &st, NULL); CHECK_NEAR(got, 2, 1e-13); CHECK_EQ(evaluated, points[i] ? points[i] : 21); }
	for (degree = 0; degree <= 18; degree += 3) { quadrature_status st; double got = value(power, 0, 1, QUADRATURE_INTEGRATE_QNG, 0, 0, &st, NULL); CHECK_EQ(st, 0); CHECK_NEAR(got, 1, 1e-13); CHECK_EQ(evaluated, 21); }
}
static void smooth(void)
{
	GOOD(bell, -1, 2, QUADRATURE_INTEGRATE_QNG, 0, 0.88622692545275801 * (erf(1) + erf(2))); GOOD(bell, 2, -1, QUADRATURE_INTEGRATE_QNG, 0, -0.88622692545275801 * (erf(1) + erf(2)));
	for (int p = 15; p <= 61; p += p == 15 ? 6 : 10) { GOOD(runge, -1, 1, QUADRATURE_INTEGRATE_QAG, p, 0.4 * atan(5)); GOOD(wave, 0, 1, QUADRATURE_INTEGRATE_QAG, p, (1 - cos(60)) / 60 + 1); }
	GOOD(runge, -1, 1, QUADRATURE_INTEGRATE_QAGS, 0, 0.4 * atan(5)); GOOD(bell, 3, 3, QUADRATURE_INTEGRATE_QAGS, 0, 0);
}
static void singular(void)
{
	GOOD(root, 0, 1, QUADRATURE_INTEGRATE_QAGS, 0, 2); GOOD(logarithm, 0, 1, QUADRATURE_INTEGRATE_QAGS, 0, -1); GOOD(circle, 0, 25, QUADRATURE_INTEGRATE_QAGS, 0, M_PI * 12.5 * 12.5 / 2); GOOD(cusp, 0, 1, QUADRATURE_INTEGRATE_QAGS, 0, 0.8 * (pow(0.3, 1.25) + pow(0.7, 1.25)));
	quadrature_status st; double err; value(root, 0, 1, QUADRATURE_INTEGRATE_QAGS, 0, 25, &st, &err); CHECK_EQ(st, QUADRATURE_SUCCESS); /* extrapolation, not brute force */
	value(root, 0, 1, QUADRATURE_INTEGRATE_QAG, 21, 25, &st, &err); CHECK_EQ(st, QUADRATURE_INTEGRATE_MAX_EVAL_ERROR); CHECK(err > 1e-10);
}
static void infinite(void)
{
	GOOD(tail, 0, INFINITY, QUADRATURE_INTEGRATE_QAGS, 0, 1); GOOD(rise, -INFINITY, 1, QUADRATURE_INTEGRATE_QAGS, 0, M_E); GOOD(lorentz, -INFINITY, INFINITY, QUADRATURE_INTEGRATE_QAGS, 0, M_PI); GOOD(bell, INFINITY, -INFINITY, QUADRATURE_INTEGRATE_QAGS, 0, -sqrt(M_PI));
	quadrature_status st; value(tail, 0, INFINITY, QUADRATURE_INTEGRATE_QAG, 21, 10, &st, NULL); CHECK_EQ(st, QUADRATURE_INVALID_ARG_ERROR); value(tail, 0, INFINITY, QUADRATURE_INTEGRATE_QNG, 0, 0, &st, NULL); CHECK_EQ(st, QUADRATURE_INVALID_ARG_ERROR);
}
static void errors(void)
{
	quadrature_status st; double err; CHECK(!(value(pole, 0, 1, QUADRATURE_INTEGRATE_QAGS, 0, 100, &st, &err) > 0) || st != 0, "a divergent integral succeeded"); CHECK(st < 0);
	value(pole, -1, 1, QUADRATURE_INTEGRATE_QAG, 21, 10, &st, &err); CHECK_EQ(st, QUADRATURE_INTEGRATE_BAD_BEHAVIOUR_ERROR); value(root, 0, 1, QUADRATURE_INTEGRATE_QNG, 0, 0, &st, &err); CHECK_EQ(st, QUADRATURE_INTEGRATE_MAX_EVAL_ERROR);
	value(bell, 0, 1, QUADRATURE_INTEGRATE_QAG, 20, 10, &st, NULL); CHECK_EQ(st, QUADRATURE_INVALID_ARG_ERROR); value(bell, 0, 1, QUADRATURE_INTEGRATE_QAG, 21, 0, &st, NULL); CHECK_EQ(st, QUADRATURE_INVALID_ARG_ERROR); value(bell, NAN, 1, QUADRATURE_INTEGRATE_QAG, 21, 1, &st, NULL); CHECK_EQ(st, QUADRATURE_INVALID_ARG_ERROR);
	const quadrature_integrate_function fn = { each, bell }, none = {0}; quadrature_integrate_options o = { QUADRATURE_INTEGRATE_QAGS, 1e-12, 0 }; struct { char w[20 * QUADRATURE_INTEGRATE_QAGS_WORKSPACE_PER_INTERVAL]; double guard; } __attribute__((aligned(16))) space = {.guard = 5};
	CHECK_NEAR(quadrature_integrate(&fn, 0, 1, &o, &st, NULL, sizeof space.w, space.w), 0.88622692545275801 * erf(1), 1e-13); CHECK_EQ(st, 0); CHECK(space.guard == 5); quadrature_integrate(&fn, 0, 1, &o, &st, NULL, 8, space.w); CHECK_EQ(st, QUADRATURE_INVALID_ARG_ERROR);
	quadrature_integrate(&none, 0, 1, &o, &st, NULL, sizeof space.w, space.w); CHECK_EQ(st, QUADRATURE_INVALID_ARG_ERROR); quadrature_integrate(&fn, 0, 1, NULL, NULL, NULL, 0, NULL);
}
int main(void) { CASE(rules); CASE(smooth); CASE(singular); CASE(infinite); CASE(errors); return CHECK_DONE(); }
