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

#include <CoreAudio/HostTime.h>
#include <mach/mach_time.h>

// Host time is mach_absolute_time(), so it can be compared with timestamps
// from every other Darwin timing API.
static mach_timebase_info_data_t timebase()
{
	static const mach_timebase_info_data_t info = [] {
		mach_timebase_info_data_t i;
		if (mach_timebase_info(&i) != KERN_SUCCESS || !i.numer || !i.denom)
			i = { 1, 1 };
		return i;
	}();
	return info;
}

UInt64 AudioGetCurrentHostTime(void)
{
	return mach_absolute_time();
}

Float64 AudioGetHostClockFrequency(void)
{
	const auto tb = timebase();
	return 1e9 * tb.denom / tb.numer;
}

UInt32 AudioGetHostClockMinimumTimeDelta(void)
{
	return 1;
}

// 128-bit intermediates: a 64-bit product overflows after days of uptime on
// timebases such as 125/3.
UInt64 AudioConvertHostTimeToNanos(UInt64 inHostTime)
{
	const auto tb = timebase();
	return (UInt64)((unsigned __int128) inHostTime * tb.numer / tb.denom);
}

UInt64 AudioConvertNanosToHostTime(UInt64 inNanos)
{
	const auto tb = timebase();
	return (UInt64)((unsigned __int128) inNanos * tb.denom / tb.numer);
}
