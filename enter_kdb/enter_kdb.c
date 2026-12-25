#include <err.h>
#include <getopt.h>
#include <mach/mach.h>
#include <mach/mach_error.h>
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
    "@(#)PROGRAM:enter_kdb  PROJECT:" PROJECT "-" PROJECT_VERSION "\n";

static void usage(FILE *out)
{
    auto *prog = getprogname();
    fprintf(out,
            "usage: %s\n"
            "       %s -v\n"
            "       %s -h | --help\n",
            prog, prog, prog);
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
    if (argc != 0) {
        usage(stderr);
        return EXIT_FAILURE;
    }

    mach_port_t host = mach_host_self();
    kern_return_t kr = host_reboot(host, HOST_REBOOT_DEBUGGER);
    mach_port_deallocate(mach_task_self(), host);

    if (kr != KERN_SUCCESS)
        errx(EXIT_FAILURE, "host_reboot(HOST_REBOOT_DEBUGGER): %s (%d)", mach_error_string(kr), kr);

    return EXIT_SUCCESS;
}
