#include <CoreFoundation/CoreFoundation.h>
#include <err.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "private.h"

#ifndef PROJECT
    #define PROJECT
#endif
#ifndef PROJECT_VERSION
    #define PROJECT_VERSION
#endif

[[gnu::used]] static const char version_string[] =
    "@(#)PROGRAM:mobile_install  PROJECT:" PROJECT "-" PROJECT_VERSION "\n";

static constexpr uid_t mobile_uid = 501;
static constexpr gid_t mobile_gid = 501;

static void usage(FILE *out)
{
    auto *prog = getprogname();
    fprintf(out,
            "usage: %s install <package>\n"
            "       %s uninstall <identifier>\n"
            "       %s lookup\n"
            "       %s archive <identifier>\n"
            "       %s remove_archive <identifier>\n"
            "       %s rebuild [system] [user] [internal]\n"
            "       %s -v\n"
            "       %s -h | --help\n",
            prog, prog, prog, prog, prog, prog, prog, prog);
}

static void drop_privileges(void)
{
    if (getgid() != mobile_gid || getegid() != mobile_gid) {
        if (setgid(mobile_gid) != 0)
            err(EXIT_FAILURE, "setgid(%u)", (unsigned)mobile_gid);
    }
    if (getuid() != mobile_uid || geteuid() != mobile_uid) {
        if (setuid(mobile_uid) != 0)
            err(EXIT_FAILURE, "setuid(%u)", (unsigned)mobile_uid);
    }
}

static CFStringRef make_cfstr(const char *s)
{
    CFStringRef str = CFStringCreateWithCString(kCFAllocatorDefault, s, kCFStringEncodingUTF8);
    if (!str)
        errx(EXIT_FAILURE, "invalid UTF-8 string: %s", s);
    return str;
}

static void print_cf(FILE *out, CFTypeRef obj)
{
    if (!obj)
        return;

    CFStringRef s = (CFGetTypeID(obj) == CFStringGetTypeID()) ? (CFStringRef)CFRetain(obj)
                                                              : CFCopyDescription(obj);
    if (!s)
        return;

    const char *fast = CFStringGetCStringPtr(s, kCFStringEncodingUTF8);
    if (fast) {
        fputs(fast, out);
        fputc('\n', out);
        CFRelease(s);
        return;
    }

    CFIndex cap =
        CFStringGetMaximumSizeForEncoding(CFStringGetLength(s), kCFStringEncodingUTF8) + 1;
    char *buf = malloc((size_t)cap);
    if (!buf) {
        CFRelease(s);
        err(EXIT_FAILURE, "malloc");
    }

    if (CFStringGetCString(s, buf, cap, kCFStringEncodingUTF8)) {
        fputs(buf, out);
        fputc('\n', out);
    }
    free(buf);
    CFRelease(s);
}

static void status_callback(CFDictionaryRef dict, [[maybe_unused]] void *ctx)
{
    if (!dict)
        return;

    CFTypeRef status = CFDictionaryGetValue(dict, CFSTR("Status"));
    if (status)
        print_cf(stdout, status);

    CFTypeRef error = CFDictionaryGetValue(dict, CFSTR("Error"));
    if (error)
        print_cf(stderr, error);
}

static int cmd_install(int argc, char **argv)
{
    if (argc != 1)
        return -1;

    CFStringRef pkg = make_cfstr(argv[0]);
    int res = MobileInstallationInstall(pkg, nullptr, status_callback, nullptr);
    CFRelease(pkg);
    if (res != 0)
        errx(EXIT_FAILURE, "failed to install %s", argv[0]);

    return EXIT_SUCCESS;
}

static int cmd_uninstall(int argc, char **argv)
{
    if (argc != 1)
        return -1;

    CFStringRef id = make_cfstr(argv[0]);
    int res = MobileInstallationUninstall(id, nullptr, status_callback, nullptr);
    CFRelease(id);
    if (res != 0)
        errx(EXIT_FAILURE, "failed to uninstall %s", argv[0]);

    return EXIT_SUCCESS;
}

static int cmd_lookup(int argc, char **argv)
{
    (void)argv;
    if (argc != 0)
        return -1;

    CFDictionaryRef apps = MobileInstallationLookup(nullptr);
    if (!apps)
        errx(EXIT_FAILURE, "failed to look up installed applications");

    print_cf(stdout, apps);
    CFRelease(apps);
    return EXIT_SUCCESS;
}

static int cmd_archive(int argc, char **argv)
{
    if (argc != 1)
        return -1;

    CFStringRef id = make_cfstr(argv[0]);
    const void *keys[] = {CFSTR("SkipUninstall")};
    const void *vals[] = {kCFBooleanTrue};
    CFDictionaryRef opts =
        CFDictionaryCreate(kCFAllocatorDefault, keys, vals, 1, &kCFTypeDictionaryKeyCallBacks,
                           &kCFTypeDictionaryValueCallBacks);
    if (!opts) {
        CFRelease(id);
        errx(EXIT_FAILURE, "failed to allocate options dictionary");
    }

    int res = MobileInstallationArchive(id, opts, status_callback, nullptr);
    CFRelease(opts);
    CFRelease(id);
    if (res != 0)
        errx(EXIT_FAILURE, "failed to archive %s", argv[0]);

    return EXIT_SUCCESS;
}

static int cmd_remove_archive(int argc, char **argv)
{
    if (argc != 1)
        return -1;

    CFStringRef id = make_cfstr(argv[0]);
    int res = MobileInstallationRemoveArchive(id, nullptr, status_callback, nullptr);
    CFRelease(id);
    if (res != 0)
        errx(EXIT_FAILURE, "failed to remove archive for %s", argv[0]);

    return EXIT_SUCCESS;
}

static int cmd_rebuild(int argc, char **argv)
{
    CFBooleanRef system = kCFBooleanFalse;
    CFBooleanRef internal = kCFBooleanFalse;
    CFBooleanRef user = kCFBooleanFalse;

    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "system") == 0) {
            system = kCFBooleanTrue;
        } else if (strcmp(argv[i], "internal") == 0) {
            internal = kCFBooleanTrue;
        } else if (strcmp(argv[i], "user") == 0) {
            user = kCFBooleanTrue;
        } else {
            warnx("unknown rebuild target: %s", argv[i]);
            return -1;
        }
    }

    if (_MobileInstallationRebuildMap(system, internal, user) != 0)
        errx(EXIT_FAILURE, "failed to rebuild map");

    return EXIT_SUCCESS;
}

static const struct {
    const char *name;
    int (*run)(int argc, char **argv);
} commands[] = {
    {"install", cmd_install}, {"uninstall", cmd_uninstall},           {"lookup", cmd_lookup},
    {"archive", cmd_archive}, {"remove_archive", cmd_remove_archive}, {"rebuild", cmd_rebuild},
};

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

    if (argc < 1) {
        usage(stderr);
        return EXIT_FAILURE;
    }

    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        if (strcmp(commands[i].name, argv[0]) == 0) {
            drop_privileges();
            int rc = commands[i].run(argc - 1, argv + 1);
            if (rc < 0) {
                usage(stderr);
                return EXIT_FAILURE;
            }
            return rc;
        }
    }

    warnx("unknown command: %s", argv[0]);
    usage(stderr);
    return EXIT_FAILURE;
}
