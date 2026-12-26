#pragma once

#include <CoreFoundation/CoreFoundation.h>
#include <mach/mach.h>

#if __has_include(<IOKit/IOKitLib.h>)
    #include <IOKit/IOKitLib.h>
#else
typedef mach_port_t io_object_t;
typedef io_object_t io_connect_t;
typedef io_object_t io_registry_entry_t;
typedef kern_return_t IOReturn;

    #ifndef IO_OBJECT_NULL
        #define IO_OBJECT_NULL ((io_object_t)0)
    #endif

extern const mach_port_t kIOMasterPortDefault;

extern io_registry_entry_t IORegistryEntryFromPath(mach_port_t masterPort, const char *path);
extern kern_return_t IORegistryEntrySetCFProperty(io_registry_entry_t entry,
                                                  CFStringRef propertyName, CFTypeRef property);
extern kern_return_t IOObjectRelease(io_object_t object);
extern kern_return_t IOServiceClose(io_connect_t connect);
#endif

#if __has_include(<IOKit/pwr_mgt/IOPMLib.h>)
    #include <IOKit/pwr_mgt/IOPMLib.h>
#else
extern io_connect_t IOPMFindPowerManagement(mach_port_t master_device_port);
extern IOReturn IOPMSleepSystem(io_connect_t fb);
#endif
