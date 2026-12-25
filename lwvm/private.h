#pragma once

#include <stdint.h>
#include <sys/ioccom.h>
#include <mach/mach_types.h>
#include <mach/port.h>
#include <CoreFoundation/CoreFoundation.h>

#if !defined(_IOKIT_IOKITLIB_H) && !defined(__IOKIT_IOTYPES_H)
typedef mach_port_t io_object_t;
typedef mach_port_t io_service_t;
typedef io_service_t io_registry_entry_t;
typedef UInt32 IOOptionBits;

static constexpr auto IO_OBJECT_NULL = MACH_PORT_NULL;
#endif

#ifndef _IOKIT_IOKITLIB_H
CFMutableDictionaryRef IOBSDNameMatching(mach_port_t masterPort, uint32_t options,
                                         const char *bsdName);
CFTypeRef IORegistryEntryCreateCFProperty(io_registry_entry_t entry, CFStringRef key,
                                          CFAllocatorRef allocator, IOOptionBits options);
io_service_t IOServiceGetMatchingService(mach_port_t masterPort, CFDictionaryRef matching);
kern_return_t IOObjectRelease(io_object_t object);
#endif

#ifndef _SYS_DISK_H_
typedef struct {
    uint64_t offset;
    uint64_t length;
} dk_extent_t;

typedef struct {
    dk_extent_t *extents;
    uint32_t extentsCount;
    uint32_t options;
} dk_unmap_t;
#endif

#ifndef DKIOCGETBLOCKSIZE
    #define DKIOCGETBLOCKSIZE _IOR('d', 24, uint32_t)
#endif
#ifndef DKIOCGETBLOCKCOUNT
    #define DKIOCGETBLOCKCOUNT _IOR('d', 25, uint64_t)
#endif
#ifndef DKIOCUNMAP
    #define DKIOCUNMAP _IOW('d', 31, dk_unmap_t)
#endif
#ifndef HFSIOC_RESIZE_VOLUME
    #define HFSIOC_RESIZE_VOLUME _IOW('h', 2, uint64_t)
#endif
