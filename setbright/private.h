#pragma once

#include <stdint.h>
#include <mach/mach.h>
#include <CoreFoundation/CoreFoundation.h>

typedef mach_port_t io_object_t;
typedef io_object_t io_registry_entry_t;
typedef io_object_t io_service_t;
typedef kern_return_t IOReturn;
typedef uint32_t IOOptionBits;

static constexpr io_object_t IO_OBJECT_NULL = 0;

static constexpr IOReturn kIOReturnSuccess = KERN_SUCCESS;
static constexpr IOReturn kIOReturnError = -0x1ffffd44;
static constexpr IOReturn kIOReturnNoMemory = -0x1ffffd43;

extern const mach_port_t kIOMasterPortDefault;

CFMutableDictionaryRef IOServiceMatching(const char *name);

io_service_t IOServiceGetMatchingService(mach_port_t masterPort, CFDictionaryRef matching);

CFTypeRef IORegistryEntryCreateCFProperty(io_registry_entry_t entry, CFStringRef key,
                                          CFAllocatorRef allocator, IOOptionBits options);

kern_return_t IORegistryEntrySetCFProperties(io_registry_entry_t entry, CFTypeRef properties);

kern_return_t IOObjectRelease(io_object_t object);
