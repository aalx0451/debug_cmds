#pragma once

#include <CoreFoundation/CoreFoundation.h>

typedef void (*mobile_install_cb_t)(CFDictionaryRef dict, void *ctx);

extern int MobileInstallationInstall(CFStringRef path, CFDictionaryRef options,
                                     mobile_install_cb_t cb, void *ctx);
extern int MobileInstallationUninstall(CFStringRef identifier, CFDictionaryRef options,
                                       mobile_install_cb_t cb, void *ctx);
extern CFDictionaryRef MobileInstallationLookup(CFDictionaryRef options);
extern int MobileInstallationArchive(CFStringRef identifier, CFDictionaryRef options,
                                     mobile_install_cb_t cb, void *ctx);
extern int MobileInstallationRemoveArchive(CFStringRef identifier, CFDictionaryRef options,
                                           mobile_install_cb_t cb, void *ctx);
extern int _MobileInstallationRebuildMap(CFBooleanRef system, CFBooleanRef internal,
                                         CFBooleanRef user);
