#ifndef COREAUDIOHOSTTIME_H
#define COREAUDIOHOSTTIME_H

#include <MacTypes.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The host clock is the mach_absolute_time() clock. */
UInt64 AudioGetCurrentHostTime(void);
Float64 AudioGetHostClockFrequency(void);
UInt32 AudioGetHostClockMinimumTimeDelta(void);
UInt64 AudioConvertHostTimeToNanos(UInt64 inHostTime);
UInt64 AudioConvertNanosToHostTime(UInt64 inNanos);

#ifdef __cplusplus
}
#endif

#endif /* COREAUDIOHOSTTIME_H */
