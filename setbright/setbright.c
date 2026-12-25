#include <CoreFoundation/CoreFoundation.h>
#include <ctype.h>
#include <err.h>
#include <errno.h>
#include <getopt.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "private.h"

#ifndef PROJECT
    #define PROJECT
#endif
#ifndef PROJECT_VERSION
    #define PROJECT_VERSION
#endif

[[gnu::used]] static const char version_string[] =
    "@(#)PROGRAM:setbright  PROJECT:" PROJECT "-" PROJECT_VERSION "\n";

static constexpr double fixed_scale = 65536.0;

static void usage(FILE *out)
{
    auto *prog = getprogname();
    fprintf(out,
            "usage: %s [-mAmps <value>] [<value>]\n"
            "       %s -v\n"
            "       %s -h | --help\n",
            prog, prog, prog);
}

static bool parse_nonneg_double(const char *s, double *out)
{
    if (!s || s[0] == '\0' || isspace((unsigned char)s[0]))
        return false;

    errno = 0;
    char *end = nullptr;
    double val = strtod(s, &end);
    if (errno != 0 || end == s || *end != '\0' || !isfinite(val) || val < 0.0)
        return false;

    *out = val;
    return true;
}

static io_service_t open_backlight_service(void)
{
    CFStringRef match_key = CFSTR("backlight-control");
    CFDictionaryRef inner = CFDictionaryCreate(
        kCFAllocatorDefault, (const void **)&match_key, (const void **)&kCFBooleanTrue, 1,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (!inner)
        errx(EXIT_FAILURE, "failed to allocate matching dictionary");

    CFStringRef outer_key = CFSTR("IOPropertyMatch");
    CFDictionaryRef matching =
        CFDictionaryCreate(kCFAllocatorDefault, (const void **)&outer_key, (const void **)&inner, 1,
                           &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFRelease(inner);
    if (!matching)
        errx(EXIT_FAILURE, "failed to allocate matching dictionary");

    io_service_t service = IOServiceGetMatchingService(kIOMasterPortDefault, matching);
    if (service == IO_OBJECT_NULL)
        errx(EXIT_FAILURE, "backlight service not found");

    return service;
}

static bool read_fixed(CFDictionaryRef dict, CFStringRef key, int32_t *out)
{
    CFTypeRef val = CFDictionaryGetValue(dict, key);
    if (!val || CFGetTypeID(val) != CFNumberGetTypeID())
        return false;

    return CFNumberGetValue((CFNumberRef)val, kCFNumberSInt32Type, out);
}

static bool print_brightness(io_service_t service)
{
    CFTypeRef params = IORegistryEntryCreateCFProperty(service, CFSTR("IODisplayParameters"),
                                                       kCFAllocatorDefault, 0);
    if (!params || CFGetTypeID(params) != CFDictionaryGetTypeID()) {
        if (params)
            CFRelease(params);
        warnx("failed to read display parameters");
        return false;
    }

    bool ok = false;
    CFTypeRef brightness = CFDictionaryGetValue((CFDictionaryRef)params, CFSTR("brightness"));
    if (!brightness || CFGetTypeID(brightness) != CFDictionaryGetTypeID()) {
        warnx("brightness property not found");
        goto out;
    }

    int32_t val = 0, min = 0, max = 0;
    if (!read_fixed((CFDictionaryRef)brightness, CFSTR("value"), &val) ||
        !read_fixed((CFDictionaryRef)brightness, CFSTR("min"), &min) ||
        !read_fixed((CFDictionaryRef)brightness, CFSTR("max"), &max)) {
        warnx("failed to read brightness values");
        goto out;
    }

    printf("Current: %.6f [%.2f, %.2f]\n", val / fixed_scale, min / fixed_scale, max / fixed_scale);
    ok = true;

out:
    CFRelease(params);
    return ok;
}

static bool set_fixed_property(io_service_t service, CFStringRef key, double val)
{
    double scaled = val * fixed_scale;
    if (!isfinite(scaled) || scaled < 0.0 || scaled > (double)INT32_MAX) {
        warnx("value out of range: %g", val);
        return false;
    }

    int32_t fixed = (int32_t)scaled;
    CFNumberRef num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &fixed);
    if (!num) {
        warnx("failed to allocate CFNumber");
        return false;
    }

    CFDictionaryRef dict =
        CFDictionaryCreate(kCFAllocatorDefault, (const void **)&key, (const void **)&num, 1,
                           &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFRelease(num);
    if (!dict) {
        warnx("failed to allocate property dictionary");
        return false;
    }

    kern_return_t kr = IORegistryEntrySetCFProperties(service, dict);
    CFRelease(dict);
    if (kr != kIOReturnSuccess) {
        warnx("IORegistryEntrySetCFProperties failed: 0x%x", kr);
        return false;
    }

    return true;
}

int main(int argc, char **argv)
{
    bool has_mamps = false;
    double mamps = 0.0;
    const struct option longopts[] = {
        {"mAmps", required_argument, nullptr, 'm'},
        {"help", no_argument, nullptr, 'h'},
        {},
    };

    for (int ch; (ch = getopt_long_only(argc, argv, "hv", longopts, nullptr)) != -1;) {
        switch (ch) {
        case 'm':
            if (!parse_nonneg_double(optarg, &mamps) || mamps * fixed_scale > (double)INT32_MAX)
                errx(EXIT_FAILURE, "invalid mAmps value: %s", optarg);
            has_mamps = true;
            break;
        case 'v':
            fputs(version_string, stdout);
            return EXIT_SUCCESS;
        case 'h':
            usage(stdout);
            return EXIT_SUCCESS;
        default:
            usage(stderr);
            return EXIT_FAILURE;
        }
    }

    argc -= optind;
    argv += optind;

    if (argc > 1) {
        usage(stderr);
        return EXIT_FAILURE;
    }

    bool has_brightness = (argc == 1);
    double brightness = 0.0;
    if (has_brightness) {
        if (!parse_nonneg_double(argv[0], &brightness))
            errx(EXIT_FAILURE, "invalid brightness value: %s", argv[0]);
        if (brightness > 1.0)
            brightness = 1.0;
    }

    io_service_t service = open_backlight_service();
    bool ok = true;

    if (!has_mamps && !has_brightness) {
        ok = print_brightness(service);
    } else {
        if (has_brightness) {
            printf("Setting: %.6f\n", brightness);
            ok &= set_fixed_property(service, CFSTR("brightness"), brightness);
        }
        if (has_mamps) {
            puts("Setting mAmps");
            ok &= set_fixed_property(service, CFSTR("DisplayBrightnessMilliAmps"), mamps);
        }
    }

    IOObjectRelease(service);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
