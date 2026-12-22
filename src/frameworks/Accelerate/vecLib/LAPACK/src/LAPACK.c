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

/* xLASD9 left LAPACK after release 3.1.1. It is xLASD8 with DIFL and DIFR
 * sharing one leading dimension. */
#include <f2c.h>
#include <clapack.h>

#define LASD9(name, base, T) \
	int name##_(integer *icompq, integer *ldu, integer *k, T *d, T *z, T *vf, T *vl, T *difl, T *difr, T *dsigma, T *work, integer *info) \
	{ \
		return base(icompq, k, d, z, vf, vl, difl, difr, ldu, dsigma, work, info); \
	}
LASD9(slasd9, slasd8_, real)
LASD9(dlasd9, dlasd8_, doublereal)
