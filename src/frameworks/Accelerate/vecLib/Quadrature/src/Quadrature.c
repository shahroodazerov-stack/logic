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

/* Numerical integration. The methods are the published ones the documentation
 * names: Patterson's nested rules (QNG), global adaptive bisection with
 * Gauss-Kronrod pairs (QAG), and the latter accelerated by Wynn's epsilon
 * algorithm (QAGS). */
#include <Quadrature/Quadrature.h>
#include <float.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include "rules.h"

typedef struct {
	const quadrature_integrate_function *f;
	double origin; /* the finite bound, when mapped */
	int mapped; /* 0: finite; +1: (origin, inf); -1: (-inf, origin); 2: the whole line */
	bool bad; /* the integrand returned something that is not finite */
} Integrand;

typedef struct { double a, b, value, error; } Interval;
_Static_assert(sizeof(Interval) == QUADRATURE_INTEGRATE_QAG_WORKSPACE_PER_INTERVAL, "workspace contract");

/* Infinite ranges are mapped to t in (0, 1] by x = origin +- (1 - t) / t. */
static void evaluate(Integrand *g, size_t n, const double *t, double *y)
{
	double x[87], other[87];

	if (!g->mapped) {
		g->f->fun(g->f->fun_arg, n, t, y);
	} else {
		const double sign = g->mapped < 0 ? -1 : 1;
		for (size_t i = 0; i < n; i++)
			x[i] = g->origin + sign * (1 - t[i]) / t[i];
		g->f->fun(g->f->fun_arg, n, x, y);
		if (g->mapped == 2) {
			for (size_t i = 0; i < n; i++)
				x[i] = -x[i];
			g->f->fun(g->f->fun_arg, n, x, other);
			for (size_t i = 0; i < n; i++)
				y[i] += other[i];
		}
		for (size_t i = 0; i < n; i++)
			y[i] /= t[i] * t[i];
	}
	for (size_t i = 0; i < n; i++)
		if (!isfinite(y[i])) {
			g->bad = true;
			y[i] = 0;
		}
}

/* QUADPACK's published estimate: the difference of two rules, sharpened by how
 * smooth the integrand looks, but never below what rounding allows. */
static double estimate(double difference, double magnitude, double variation)
{
	double error = fabs(difference);

	if (variation && error)
		error = variation * fmin(1, pow(200 * error / variation, 1.5));
	if (magnitude > DBL_MIN / (50 * DBL_EPSILON))
		error = fmax(50 * DBL_EPSILON * magnitude, error);
	return error;
}

/* One Gauss-Kronrod pair of n points on the interval. */
static void apply(Integrand *g, size_t n, Interval *s)
{
#define RULE(n) { nodes##n, kronrod##n, gauss##n }
	static const struct { const double *nodes, *kronrod, *gauss; } rules[] = { RULE(15), RULE(21), RULE(31), RULE(41), RULE(51), RULE(61) };
	const typeof(*rules) *r = n == 15 ? &rules[0] : &rules[n / 10 - 1];
	const double centre = (s->a + s->b) / 2, half = (s->b - s->a) / 2;
	const size_t mid = n / 2;
	double x[61], y[61], k = 0, gauss = 0, magnitude = 0, variation = 0;

	for (size_t i = 0; i < n; i++)
		x[i] = i < mid ? centre - half * r->nodes[i] : centre + half * r->nodes[n - 1 - i];
	evaluate(g, n, x, y);
	for (size_t i = 0; i < n; i++) {
		const size_t j = i < mid ? i : n - 1 - i;
		k += r->kronrod[j] * y[i];
		gauss += r->gauss[j] * y[i];
		magnitude += r->kronrod[j] * fabs(y[i]);
	}
	for (size_t i = 0; i < n; i++)
		variation += r->kronrod[i < mid ? i : n - 1 - i] * fabs(y[i] - k / 2);
	s->value = k * half;
	s->error = estimate((k - gauss) * half, magnitude * fabs(half), variation * fabs(half));
}

static double tolerance(const quadrature_integrate_options *o, double value)
{
	return fmax(o->abs_tolerance, o->rel_tolerance * fabs(value));
}

static quadrature_status patterson(Integrand *g, double a, double b, const quadrature_integrate_options *o, double *value, double *error)
{
	static const struct { size_t nodes; const double *weights; } rules[] = { { 5, patterson10 }, { 10, patterson21 }, { 21, patterson43 }, { 43, patterson87 } };
	const double centre = (a + b) / 2, half = (b - a) / 2;
	double x[87], y[87], previous = 0;
	size_t have = 0;

	/* y[0] is the centre, then pairs around it in node order. */
	for (int r = 0; r < 4; r++) {
		const size_t nodes = rules[r].nodes;
		double sum, magnitude, variation;
		if (!r)
			x[0] = centre;
		for (size_t i = have; i < nodes; i++) {
			x[1 + 2 * i] = centre - half * pattersonNodes[i];
			x[2 + 2 * i] = centre + half * pattersonNodes[i];
		}
		if (!r)
			evaluate(g, 1 + 2 * nodes, x, y);
		else
			evaluate(g, 2 * (nodes - have), x + 1 + 2 * have, y + 1 + 2 * have);
		have = nodes;
		const double middle = r ? rules[r].weights[nodes] : 0;
		sum = middle * y[0];
		magnitude = middle * fabs(y[0]);
		for (size_t i = 0; i < nodes; i++) {
			sum += rules[r].weights[i] * (y[1 + 2 * i] + y[2 + 2 * i]);
			magnitude += rules[r].weights[i] * (fabs(y[1 + 2 * i]) + fabs(y[2 + 2 * i]));
		}
		variation = middle * fabs(y[0] - sum / 2);
		for (size_t i = 0; i < nodes; i++)
			variation += rules[r].weights[i] * (fabs(y[1 + 2 * i] - sum / 2) + fabs(y[2 + 2 * i] - sum / 2));
		*value = sum * half;
		*error = estimate((sum - previous) * half, magnitude * fabs(half), variation * fabs(half));
		previous = sum;
		if (g->bad)
			return QUADRATURE_INTEGRATE_BAD_BEHAVIOUR_ERROR;
		if (r && *error <= tolerance(o, *value))
			return QUADRATURE_SUCCESS;
	}
	return QUADRATURE_INTEGRATE_MAX_EVAL_ERROR;
}

/* Wynn's epsilon algorithm. e holds the latest anti-diagonal of the table; its
 * even columns estimate the limit of the sequence of partial results. */
typedef struct { double e[50], last[3]; int n; } Epsilon;

static bool extrapolate(Epsilon *w, double s, double *value, double *error)
{
	double corner = 0; /* one row up, two columns left */
	int j = w->n;

	if (j == sizeof w->e / sizeof *w->e)
		return false;
	for (w->e[j] = s; j > 0; j--) {
		const double above = w->e[j - 1], delta = w->e[j] - above;
		const bool even = (w->n - j) % 2 == 0;
		if (even && fabs(delta) <= DBL_EPSILON * fabs(above)) {
			*value = w->e[j];
			*error = 5 * DBL_EPSILON * fabs(*value);
			return true;
		}
		if (!even && fabs(delta) <= 1e-8 * fabs(above)) {
			/* Terms growing by a constant step have no limit to estimate. */
			w->n = 0;
			return false;
		}
		w->e[j - 1] = corner + 1 / delta;
		corner = above;
	}
	const double best = w->e[w->n % 2];
	const bool ready = w->n >= 3;
	*value = best;
	*error = fabs(best - w->last[0]) + fabs(best - w->last[1]) + fabs(best - w->last[2]) + 5 * DBL_EPSILON * fabs(best);
	w->last[w->n++ % 3] = best;
	return ready;
}

static quadrature_status adapt(Integrand *g, double a, double b, const quadrature_integrate_options *o, size_t points, bool accelerate, Interval *s, size_t limit, double *value, double *error)
{
	const double span = fabs(b - a);
	double level = span, bestValue = 0, bestError = INFINITY;
	Epsilon w = {0};
	size_t n = 1, seen = 0;

	s[0] = (Interval){ a, b };
	apply(g, points, s);
	*value = s[0].value;
	*error = s[0].error;
	for (;;) {
		if (g->bad)
			return QUADRATURE_INTEGRATE_BAD_BEHAVIOUR_ERROR;
		if (*error <= tolerance(o, *value))
			return QUADRATURE_SUCCESS;

		/* The worst interval, and the worst of those above the current level. */
		size_t worst = 0, large = n;
		double largeError = 0;
		for (size_t i = 0; i < n; i++) {
			if (s[i].error > s[worst].error)
				worst = i;
			if (accelerate && fabs(s[i].b - s[i].a) >= level * 0.75) {
				largeError += s[i].error;
				if (large == n || s[i].error > s[large].error)
					large = i;
			}
		}
		if (accelerate) {
			/* Once every interval that matters is below the level, the sum is
			 * one more term of a sequence that singularities make geometric. */
			if (large == n || largeError <= 0.1 * tolerance(o, *value) || (*error > 0 && largeError < 1e-3 * *error)) {
				double v, e;
				if (n > seen && extrapolate(&w, *value, &v, &e) && e < bestError) {
					bestValue = v;
					bestError = e;
					if (bestError <= tolerance(o, bestValue)) {
						*value = bestValue;
						*error = bestError;
						return QUADRATURE_SUCCESS;
					}
				}
				seen = n;
				level /= 2;
			} else {
				worst = large;
			}
		}
		if (n == limit)
			break;

		Interval left = { s[worst].a, (s[worst].a + s[worst].b) / 2 }, right = { left.b, s[worst].b };
		if (left.b == left.a || left.b == right.b)
			return QUADRATURE_INTEGRATE_BAD_BEHAVIOUR_ERROR;
		apply(g, points, &left);
		apply(g, points, &right);
		s[worst] = left;
		s[n++] = right;
		*value = *error = 0;
		for (size_t i = 0; i < n; i++) {
			*value += s[i].value;
			*error += s[i].error;
		}
	}
	if (bestError < *error) {
		*value = bestValue;
		*error = bestError;
	}
	return QUADRATURE_INTEGRATE_MAX_EVAL_ERROR;
}

double quadrature_integrate(const quadrature_integrate_function *f, double a, double b, const quadrature_integrate_options *o, quadrature_status *status, double *abs_error, size_t workspace_size, void *workspace)
{
	quadrature_status ignored;
	double value = NAN, error = INFINITY, sign = 1;
	Integrand g = { .f = f };

	if (!status)
		status = &ignored;
	*status = QUADRATURE_INVALID_ARG_ERROR;
	if (!f || !f->fun || !o || isnan(a) || isnan(b) || !(o->abs_tolerance >= 0) || !(o->rel_tolerance >= 0))
		goto done;
	if (a > b) {
		const double t = a;
		a = b;
		b = t;
		sign = -1;
	}
	if (isinf(a) || isinf(b)) {
		if (o->integrator != QUADRATURE_INTEGRATE_QAGS || a == b)
			goto done;
		g.mapped = isinf(a) && isinf(b) ? 2 : isinf(b) ? 1 : -1;
		g.origin = g.mapped == 2 ? 0 : g.mapped > 0 ? a : b;
		a = 0;
		b = 1;
	}
	if (o->integrator == QUADRATURE_INTEGRATE_QNG) {
		*status = patterson(&g, a, b, o, &value, &error);
	} else if (o->integrator == QUADRATURE_INTEGRATE_QAG || o->integrator == QUADRATURE_INTEGRATE_QAGS) {
		const bool qags = o->integrator == QUADRATURE_INTEGRATE_QAGS;
		size_t points = qags ? (g.mapped ? 15 : 21) : o->qag_points_per_interval ? o->qag_points_per_interval : 21;
		const size_t limit = workspace ? workspace_size / (qags ? QUADRATURE_INTEGRATE_QAGS_WORKSPACE_PER_INTERVAL : QUADRATURE_INTEGRATE_QAG_WORKSPACE_PER_INTERVAL) : o->max_intervals;
		if (!limit || limit > SIZE_MAX / sizeof(Interval) || (points != 15 && (points > 61 || points < 21 || points % 10 != 1)))
			goto done;
		Interval *s = workspace ? workspace : malloc(limit * sizeof *s);
		if (!s) {
			*status = QUADRATURE_ALLOC_ERROR;
			goto done;
		}
		*status = adapt(&g, a, b, o, points, qags, s, limit, &value, &error);
		if (!workspace)
			free(s);
	}
done:
	if (abs_error)
		*abs_error = error;
	return sign * value;
}
