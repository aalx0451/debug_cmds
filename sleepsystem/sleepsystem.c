#include <CoreFoundation/CoreFoundation.h>
#include <ctype.h>
#include <err.h>
#include <errno.h>
#include <getopt.h>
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
    "@(#)PROGRAM:sleepsystem  PROJECT:" PROJECT "-" PROJECT_VERSION "\n";

static constexpr char root_domain_path[] = "IOPower:/IOPowerConnection/IOPMrootDomain";

static void usage(FILE *out)
{
    auto *prog = getprogname();
    fprintf(out,
            "usage: %s [seconds]\n"
            "       %s -v\n"
            "       %s -h | --help\n",
            prog, prog, prog);
}

static bool parse_wake_seconds(const char *s, int32_t *out)
{
    if (!s || !isdigit((unsigned char)s[0]))
        return false;

    errno = 0;
    char *end = nullptr;
    long val = strtol(s, &end, 0);
    if (errno != 0 || end == s || *end != '\0' || val < 0 || val > INT32_MAX)
        return false;

    *out = (int32_t)val;
    return true;
}

int main(int argc, char **argv)
{
    const struct option longopts[] = {
        {"help", no_argument, nullptr, 'h'},
        {},
    };

    for (int ch; (ch = getopt_long(argc, argv, "+hv", longopts, nullptr)) != -1;) {
        switch (ch) {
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

    int32_t wake_secs = 0;
    if (argc == 1 && !parse_wake_seconds(argv[0], &wake_secs))
        errx(EXIT_FAILURE, "invalid wake seconds: %s", argv[0]);

    io_registry_entry_t root_domain =
        IORegistryEntryFromPath(kIOMasterPortDefault, root_domain_path);
    if (root_domain == IO_OBJECT_NULL)
        errx(EXIT_FAILURE, "IOPMrootDomain not found");

    kern_return_t kr =
        IORegistryEntrySetCFProperty(root_domain, CFSTR("System Boot Complete"), kCFBooleanTrue);
    if (kr != KERN_SUCCESS)
        warnx("failed to set System Boot Complete: 0x%x", kr);

    CFNumberRef wake_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &wake_secs);
    if (!wake_num) {
        IOObjectRelease(root_domain);
        errx(EXIT_FAILURE, "failed to allocate CFNumber");
    }

    kr = IORegistryEntrySetCFProperty(root_domain, CFSTR("WakeRelativeToSleep"), wake_num);
    CFRelease(wake_num);
    IOObjectRelease(root_domain);

    if (wake_secs != 0) {
        if (kr != KERN_SUCCESS)
            errx(EXIT_FAILURE, "failed to set WakeRelativeToSleep: 0x%x", kr);
        printf("Waking in %d seconds.\n", wake_secs);
    } else if (kr != KERN_SUCCESS) {
        warnx("failed to clear WakeRelativeToSleep: 0x%x", kr);
    }

    io_connect_t pm = IOPMFindPowerManagement(kIOMasterPortDefault);
    if (pm == MACH_PORT_NULL)
        errx(EXIT_FAILURE, "failed to open power management");

    kr = IOPMSleepSystem(pm);
    IOServiceClose(pm);

    if (kr != KERN_SUCCESS)
        errx(EXIT_FAILURE, "IOPMSleepSystem failed: 0x%x", kr);

    return EXIT_SUCCESS;
}
