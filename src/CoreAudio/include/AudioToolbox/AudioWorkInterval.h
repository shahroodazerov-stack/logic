#ifndef AudioToolbox_AudioWorkInterval_h
#define AudioToolbox_AudioWorkInterval_h

#include <os/workgroup.h>

__BEGIN_DECLS

// A workgroup for realtime threads that render audio towards a deadline of
// their own, rather than that of a device. The caller releases it.
OS_WORKGROUP_RETURNS_RETAINED
os_workgroup_interval_t _Nullable AudioWorkIntervalCreate(const char* _Nonnull name, os_clockid_t clock, os_workgroup_attr_t _Nullable attr);

__END_DECLS

#endif
