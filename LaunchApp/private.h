#pragma once

#include <CoreFoundation/CoreFoundation.h>
#include <stdint.h>

extern CFStringRef SBSApplicationLaunchingErrorString(int error);
extern void *SBSApplicationTerminationAssertionCreateWithError(void *unknown,
                                                               CFStringRef displayIdentifier,
                                                               uint8_t reason, uint8_t *outError);
extern CFStringRef SBSApplicationTerminationAssertionErrorString(uint8_t error);
extern CFArrayRef SBSCopyApplicationDisplayIdentifiers(bool runningOnly, bool userOnly);
extern CFStringRef SBSCopyExecutablePathForDisplayIdentifier(CFStringRef displayIdentifier);
extern CFStringRef SBSCopyFrontmostApplicationDisplayIdentifier(void);
extern CFStringRef
SBSCopyLocalizedApplicationNameForDisplayIdentifier(CFStringRef displayIdentifier);
extern int SBSLaunchApplicationForDebuggingWithOptions(
    CFStringRef displayIdentifier, CFURLRef openURL, CFArrayRef arguments,
    CFDictionaryRef environment, CFDictionaryRef annotations, CFDictionaryRef launchOptions,
    CFStringRef stdoutPath, CFStringRef stderrPath, uint32_t flags);
extern Boolean SBSOpenSensitiveURL(CFURLRef url);
extern Boolean SBSProcessIDForDisplayIdentifier(CFStringRef displayIdentifier, pid_t *outPid);
extern CFStringRef SBSApplicationLaunchingErrorString(int error);
extern void *SBSApplicationTerminationAssertionCreateWithError(void *unknown,
                                                               CFStringRef displayIdentifier,
                                                               uint8_t reason, uint8_t *outError);
extern CFStringRef SBSApplicationTerminationAssertionErrorString(uint8_t error);
extern CFArrayRef SBSCopyApplicationDisplayIdentifiers(bool runningOnly, bool userOnly);
extern CFStringRef SBSCopyExecutablePathForDisplayIdentifier(CFStringRef displayIdentifier);
extern CFStringRef SBSCopyFrontmostApplicationDisplayIdentifier(void);
extern CFStringRef
SBSCopyLocalizedApplicationNameForDisplayIdentifier(CFStringRef displayIdentifier);
extern int SBSLaunchApplicationForDebuggingWithOptions(
    CFStringRef displayIdentifier, CFURLRef openURL, CFArrayRef arguments,
    CFDictionaryRef environment, CFDictionaryRef annotations, CFDictionaryRef launchOptions,
    CFStringRef stdoutPath, CFStringRef stderrPath, uint32_t flags);
extern Boolean SBSOpenSensitiveURL(CFURLRef url);
extern Boolean SBSProcessIDForDisplayIdentifier(CFStringRef displayIdentifier, pid_t *outPid);
