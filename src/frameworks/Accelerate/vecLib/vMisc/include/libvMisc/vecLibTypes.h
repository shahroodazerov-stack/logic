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

#ifndef __VECLIBTYPES__
#define __VECLIBTYPES__
#include <stdint.h>
typedef unsigned char vUInt8 __attribute__((__vector_size__(16)));
typedef signed char vSInt8 __attribute__((__vector_size__(16)));
typedef unsigned short vUInt16 __attribute__((__vector_size__(16)));
typedef signed short vSInt16 __attribute__((__vector_size__(16)));
typedef unsigned int vUInt32 __attribute__((__vector_size__(16)));
typedef signed int vSInt32 __attribute__((__vector_size__(16)));
typedef float vFloat __attribute__((__vector_size__(16)));
typedef double vDouble __attribute__((__vector_size__(16)));
typedef unsigned int vBool32 __attribute__((__vector_size__(16)));
#endif
