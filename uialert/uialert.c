#include <CoreFoundation/CoreFoundation.h>
#include <err.h>
#include <getopt.h>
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
    "@(#)PROGRAM:uialert  PROJECT:" PROJECT "-" PROJECT_VERSION "\n";

static void usage(FILE *out)
{
    auto *prog = getprogname();
    fprintf(out,
            "usage: %s [-block] [--] <title> [<message>]\n"
            "       %s -v\n"
            "       %s -h | --help\n",
            prog, prog, prog);
}

static CFStringRef utf8_str(const char *s)
{
    return CFStringCreateWithCStringNoCopy(kCFAllocatorDefault, s, kCFStringEncodingUTF8,
                                           kCFAllocatorNull);
}

int main(int argc, char **argv)
{
    int block = 0;
    const struct option longopts[] = {
        {"block", no_argument, &block, 1},
        {"help", no_argument, nullptr, 'h'},
        {},
    };

    for (int ch; (ch = getopt_long_only(argc, argv, "+vh", longopts, nullptr)) != -1;) {
        switch (ch) {
        case 0:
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

    if (argc < 1 || argc > 2) {
        usage(stderr);
        return EXIT_FAILURE;
    }

    CFStringRef title = utf8_str(argv[0]);
    if (!title)
        errx(EXIT_FAILURE, "invalid UTF-8 in title");

    const char *msg = (argc == 2 && argv[1][0] != '\0') ? argv[1] : nullptr;
    CFStringRef message = msg ? utf8_str(msg) : nullptr;
    if (msg && !message) {
        CFRelease(title);
        errx(EXIT_FAILURE, "invalid UTF-8 in message");
    }

    auto status = block
                      ? CFUserNotificationDisplayAlert(0.0, 0, nullptr, nullptr, nullptr, title,
                                                       message, nullptr, nullptr, nullptr, nullptr)
                      : CFUserNotificationDisplayNotice(0.0, 0, nullptr, nullptr, nullptr, title,
                                                        message, nullptr);

    if (message)
        CFRelease(message);

    CFRelease(title);

    if (status != 0)
        errx(EXIT_FAILURE, "failed to display notification (error %d)", (int)status);

    return EXIT_SUCCESS;
}
