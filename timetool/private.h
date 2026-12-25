#pragma once

#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>

extern double TMCommonGetKernelMonotonicClock(void);
extern Boolean TMGetReferenceTime(CFAbsoluteTime *time, CFTimeInterval *uncertainty,
                                  Boolean *reliable);
extern Boolean TMIsAutomaticTimeEnabled(void);
extern Boolean TMIsLocationTimeZoneActive(void);
extern void TMProvideNetworkTimeZone(CFStringRef source, CFAbsoluteTime time, int offset,
                                     Boolean dst, int mcc);
extern void TMSetAutomaticTimeEnabled(Boolean enabled);
extern void TMSetReferenceUnreliable(void);
extern void TMSetSourceAvailable(CFStringRef source);
extern void TMSetSourceTime(CFStringRef source, CFAbsoluteTime time, CFTimeInterval uncertainty);
extern void TMSetSourceTimeZone(CFStringRef source, CFStringRef timeZone);
extern void TMSetSourceUnavailable(CFStringRef source);
extern void TMSetupTime(dispatch_queue_t queue, void (^block)(CFErrorRef error),
                        CFTimeInterval timeout);
extern void TMSetupTimeZone(dispatch_queue_t queue, void (^block)(CFErrorRef error),
                            CFTimeInterval timeout);
extern CFTypeRef _TMGetReferenceSource(void);
extern CFTypeRef _TMGetSystemSource(void);
extern Boolean _TMResetToFirstLaunch(void);
