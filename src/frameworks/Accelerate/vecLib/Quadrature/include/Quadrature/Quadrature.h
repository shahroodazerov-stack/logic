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

#ifndef _Quadrature_H_
#define _Quadrature_H_

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
	QUADRATURE_INTEGRATE_QNG = 0, /* non-adaptive, 21, 43 or 87 points */
	QUADRATURE_INTEGRATE_QAG = 1, /* globally adaptive */
	QUADRATURE_INTEGRATE_QAGS = 2 /* globally adaptive with extrapolation; infinite bounds allowed */
} quadrature_integrator;

typedef enum {
	QUADRATURE_SUCCESS = 0,
	QUADRATURE_ERROR = -1,
	QUADRATURE_INVALID_ARG_ERROR = -2,
	QUADRATURE_ALLOC_ERROR = -3,
	QUADRATURE_INTERNAL_ERROR = -99,
	QUADRATURE_INTEGRATE_MAX_EVAL_ERROR = -101,
	QUADRATURE_INTEGRATE_BAD_BEHAVIOUR_ERROR = -102
} quadrature_status;

/* y[i] = f(x[i]) for i in 0..<n */
typedef void (*quadrature_function_array)(void *arg, size_t n, const double *x, double *y);

typedef struct {
	quadrature_function_array fun;
	void *fun_arg;
} quadrature_integrate_function;

typedef struct {
	quadrature_integrator integrator;
	double abs_tolerance;
	double rel_tolerance;
	size_t qag_points_per_interval; /* 0 (meaning 21), 15, 21, 31, 41, 51 or 61 */
	size_t max_intervals; /* ignored when a workspace is given */
} quadrature_integrate_options;

/* Workspace bytes per interval */
#define QUADRATURE_INTEGRATE_QAG_WORKSPACE_PER_INTERVAL 32
#define QUADRATURE_INTEGRATE_QAGS_WORKSPACE_PER_INTERVAL 152

/* The integral of f over [a, b]. status, abs_error and workspace may be NULL. */
double quadrature_integrate(const quadrature_integrate_function *f, double a, double b, const quadrature_integrate_options *options, quadrature_status *status, double *abs_error, size_t workspace_size, void *workspace);

#ifdef __cplusplus
}
#endif

#endif
