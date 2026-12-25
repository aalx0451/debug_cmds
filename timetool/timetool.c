#include <CoreFoundation/CoreFoundation.h>
#include <ctype.h>
#include <dispatch/dispatch.h>
#include <err.h>
#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include "private.h"

#ifndef PROJECT
    #define PROJECT
#endif
#ifndef PROJECT_VERSION
    #define PROJECT_VERSION
#endif

[[gnu::used]] static const char version_string[] =
    "@(#)PROGRAM:timetool  PROJECT:" PROJECT "-" PROJECT_VERSION "\n";

static double parse_double(const char *s, const char *label)
{
    if (!s || s[0] == '\0' || isspace((unsigned char)s[0]))
        errx(EXIT_FAILURE, "invalid %s: %s", label, s ? s : "(null)");

    errno = 0;
    char *end = nullptr;
    double val = strtod(s, &end);
    if (errno != 0 || end == s || *end != '\0' || !isfinite(val))
        errx(EXIT_FAILURE, "invalid %s: %s", label, s);

    return val;
}

static int parse_int(const char *s, const char *label)
{
    if (!s || s[0] == '\0' || isspace((unsigned char)s[0]))
        errx(EXIT_FAILURE, "invalid %s: %s", label, s ? s : "(null)");

    errno = 0;
    char *end = nullptr;
    long val = strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || val < INT_MIN || val > INT_MAX)
        errx(EXIT_FAILURE, "invalid %s: %s", label, s);

    return (int)val;
}

static bool parse_bool_str(const char *s, Boolean *out)
{
    if (!s)
        return false;

    if (strcmp(s, "1") == 0 || strcasecmp(s, "true") == 0 || strcasecmp(s, "yes") == 0 ||
        strcasecmp(s, "t") == 0 || strcasecmp(s, "y") == 0) {
        *out = true;
        return true;
    }

    if (strcmp(s, "0") == 0 || strcasecmp(s, "false") == 0 || strcasecmp(s, "no") == 0 ||
        strcasecmp(s, "f") == 0 || strcasecmp(s, "n") == 0) {
        *out = false;
        return true;
    }

    return false;
}

static Boolean parse_bool(const char *s, const char *label)
{
    Boolean val = false;
    if (!parse_bool_str(s, &val))
        errx(EXIT_FAILURE, "invalid %s: %s", label, s ? s : "(null)");
    return val;
}

static bool is_quiet(void)
{
    const char *v = getenv("TIMETOOL_QUIET");
    Boolean quiet = false;
    return parse_bool_str(v, &quiet) && quiet;
}

static CFStringRef make_cfstr(const char *s)
{
    CFStringRef str = CFStringCreateWithCString(kCFAllocatorDefault, s, kCFStringEncodingUTF8);
    if (!str)
        errx(EXIT_FAILURE, "invalid UTF-8 string: %s", s);
    return str;
}

static char *cfstr_to_cstr(CFStringRef s)
{
    if (!s)
        return nullptr;

    CFIndex cap =
        CFStringGetMaximumSizeForEncoding(CFStringGetLength(s), kCFStringEncodingUTF8) + 1;
    char *buf = malloc((size_t)cap);
    if (!buf)
        err(EXIT_FAILURE, "malloc");

    if (!CFStringGetCString(s, buf, cap, kCFStringEncodingUTF8)) {
        free(buf);
        return nullptr;
    }
    return buf;
}

static void fmt_time(CFAbsoluteTime t, char buf[static 32])
{
    if (!isfinite(t)) {
        snprintf(buf, 32, "%.0f", t);
        return;
    }

    double unix_sec = floor(t) + kCFAbsoluteTimeIntervalSince1970;
    if (unix_sec < (double)INT64_MIN || unix_sec >= 0x1p63) {
        snprintf(buf, 32, "%.0f", t);
        return;
    }

    time_t tt = (time_t)unix_sec;
    struct tm utc;
    if (!gmtime_r(&tt, &utc)) {
        snprintf(buf, 32, "%.0f", t);
        return;
    }

    strftime(buf, 32, "%Y-%m-%d %H:%M:%S +0000", &utc);
}

static void print_cf(CFTypeRef obj)
{
    if (!obj) {
        puts("(null)");
        return;
    }

    CFStringRef s = (CFGetTypeID(obj) == CFStringGetTypeID()) ? (CFStringRef)CFRetain(obj)
                                                              : CFCopyDescription(obj);
    if (!s) {
        puts("(null)");
        return;
    }

    const char *fast = CFStringGetCStringPtr(s, kCFStringEncodingUTF8);
    if (fast) {
        puts(fast);
        CFRelease(s);
        return;
    }

    char *buf = cfstr_to_cstr(s);
    puts(buf ? buf : "(invalid UTF-8)");
    free(buf);
    CFRelease(s);
}

static int cmd_rtc(int argc, char **argv)
{
    if (argc > 1)
        return -1;

    double now = TMCommonGetKernelMonotonicClock();
    if (argc == 1)
        printf("Offset from now: %.2fs.\n", parse_double(argv[0], "TMMonotonicTime") - now);
    else
        printf("Current TMMonotonicTime: %f.\n", now);

    return EXIT_SUCCESS;
}

static int cmd_now(int argc, char **argv)
{
    if (argc > 1)
        return -1;

    char d[32];
    if (argc == 1) {
        double t = parse_double(argv[0], "CFAbsoluteTime");
        fmt_time(t, d);
        printf("Specified time: %f (%s).\n", t, d);
    } else {
        CFAbsoluteTime t = CFAbsoluteTimeGetCurrent();
        if (is_quiet()) {
            printf("%f\n", t);
        } else {
            fmt_time(t, d);
            printf("Current time: %f (%s).\n", t, d);
        }
    }

    return EXIT_SUCCESS;
}

static int cmd_tz(int argc, char **argv)
{
    (void)argv;
    if (argc != 0)
        return -1;

    CFTimeZoneRef tz = CFTimeZoneCopySystem();
    if (!tz)
        errx(EXIT_FAILURE, "failed to copy system time zone");

    char *name = cfstr_to_cstr(CFTimeZoneGetName(tz));
    const char *display_name = name ? name : "(unknown)";

    if (is_quiet()) {
        puts(display_name);
    } else {
        CFAbsoluteTime now = CFAbsoluteTimeGetCurrent();
        printf("Currently %+dminutes %d in %s.\n",
               (int)(CFTimeZoneGetSecondsFromGMT(tz, now) / 60.0),
               CFTimeZoneIsDaylightSavingTime(tz, now), display_name);
    }

    free(name);
    CFRelease(tz);
    return EXIT_SUCCESS;
}

static int cmd_ref(int argc, char **argv)
{
    (void)argv;
    if (argc != 0)
        return -1;

    puts("Reference source is:");
    print_cf(_TMGetReferenceSource());
    return EXIT_SUCCESS;
}

static int cmd_sys(int argc, char **argv)
{
    (void)argv;
    if (argc != 0)
        return -1;

    puts("System source is:");
    print_cf(_TMGetSystemSource());
    return EXIT_SUCCESS;
}

static int cmd_set_source_time(int argc, char **argv)
{
    if (argc != 3)
        return -1;

    CFStringRef src = make_cfstr(argv[0]);
    double t = parse_double(argv[1], "time");
    double unc = parse_double(argv[2], "uncertainty");
    char d[32];
    fmt_time(t, d);

    printf("Setting time %f (%s) for source %s with uncertainty: %f.\n", t, d, argv[0], unc);
    TMSetSourceTime(src, t, unc);
    CFRelease(src);
    return EXIT_SUCCESS;
}

static int cmd_set_source_available(int argc, char **argv)
{
    if (argc != 1)
        return -1;

    CFStringRef src = make_cfstr(argv[0]);
    printf("Setting source %s available.\n", argv[0]);
    TMSetSourceAvailable(src);
    CFRelease(src);
    return EXIT_SUCCESS;
}

static int cmd_set_source_unavailable(int argc, char **argv)
{
    if (argc != 1)
        return -1;

    CFStringRef src = make_cfstr(argv[0]);
    printf("Setting source %s unavailable.\n", argv[0]);
    TMSetSourceUnavailable(src);
    CFRelease(src);
    return EXIT_SUCCESS;
}

static int cmd_set_source_tz(int argc, char **argv)
{
    if (argc != 2)
        return -1;

    CFStringRef src = make_cfstr(argv[0]);
    CFStringRef tz = make_cfstr(argv[1]);
    printf("Setting timezone %s for source %s.\n", argv[1], argv[0]);
    TMSetSourceTimeZone(src, tz);
    CFRelease(src);
    CFRelease(tz);
    return EXIT_SUCCESS;
}

static int cmd_set_auto_time(int argc, char **argv)
{
    if (argc != 1)
        return -1;

    Boolean enabled = parse_bool(argv[0], "enabled");
    printf("%s automatic time.\n", enabled ? "Enabling" : "Disabling");
    TMSetAutomaticTimeEnabled(enabled);
    return EXIT_SUCCESS;
}

static int cmd_is_auto_time(int argc, char **argv)
{
    (void)argv;
    if (argc != 0)
        return -1;

    printf("Automatic time is%s enabled.\n", TMIsAutomaticTimeEnabled() ? "" : " not");
    return EXIT_SUCCESS;
}

static int cmd_get_ref_time(int argc, char **argv)
{
    (void)argv;
    if (argc != 0)
        return -1;

    CFAbsoluteTime t = 0.0;
    CFTimeInterval unc = 0.0;
    Boolean reliable = false;
    if (TMGetReferenceTime(&t, &unc, &reliable)) {
        char d[32];
        fmt_time(t, d);
        printf("Reference time %f (%s) \xC2\xB1%f reliability %d.\n", t, d, unc, reliable);
    } else {
        puts("No reference time.");
    }
    return EXIT_SUCCESS;
}

static int cmd_set_ref_unreliable(int argc, char **argv)
{
    (void)argv;
    if (argc != 0)
        return -1;

    TMSetReferenceUnreliable();
    puts("Set reference unreliable.");
    return EXIT_SUCCESS;
}

static int cmd_is_loc_tz_active(int argc, char **argv)
{
    (void)argv;
    if (argc != 0)
        return -1;

    printf("Location based time zone is%s active.\n", TMIsLocationTimeZoneActive() ? "" : " not");
    return EXIT_SUCCESS;
}

static int cmd_provide_network_tz(int argc, char **argv)
{
    if (argc != 5)
        return -1;

    CFStringRef src = make_cfstr(argv[0]);
    double t = parse_double(argv[1], "time");
    int offset = parse_int(argv[2], "offset");
    Boolean dst = parse_bool(argv[3], "dst");
    int mcc = parse_int(argv[4], "mcc");
    char d[32];
    fmt_time(t, d);

    printf("Provide %s time zone: offset %d, dst %d, mcc %d, at %f (%s).\n", argv[0], offset, dst,
           mcc, t, d);
    TMProvideNetworkTimeZone(src, t, offset, dst, mcc);
    CFRelease(src);
    return EXIT_SUCCESS;
}

static int run_setup(const char *label, const char *queue_name,
                     void (*fn)(dispatch_queue_t, void (^)(CFErrorRef), CFTimeInterval),
                     CFTimeInterval timeout)
{
    dispatch_queue_t q = dispatch_queue_create(queue_name, nullptr);
    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    __block bool ok = false;
    __block CFStringRef err_desc = nullptr;

    fn(
        q,
        ^(CFErrorRef error) {
            if (error)
                err_desc = CFErrorCopyDescription(error);
            else
                ok = true;
            dispatch_semaphore_signal(sem);
        },
        timeout);

    dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);
    dispatch_release(sem);
    dispatch_release(q);

    if (!ok) {
        fputs("Error: ", stdout);
        print_cf(err_desc);
        if (err_desc)
            CFRelease(err_desc);
        return EXIT_FAILURE;
    }

    printf("%s setup successfully.\n", label);
    return EXIT_SUCCESS;
}

static int cmd_setup_time(int argc, char **argv)
{
    (void)argv;
    if (argc != 0)
        return -1;

    return run_setup("Time", "setupTime", TMSetupTime, 10.0);
}

static int cmd_setup_tz(int argc, char **argv)
{
    (void)argv;
    if (argc != 0)
        return -1;

    return run_setup("Timezone", "setupTimeZone", TMSetupTimeZone, 30.0);
}

static int cmd_reset(int argc, char **argv)
{
    (void)argv;
    if (argc != 0)
        return -1;

    Boolean ok = _TMResetToFirstLaunch();
    puts(ok ? "Reset timed's state." : "Failed to reset timed's state.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}

static int cmd_dst_query(int argc, char **argv, bool show_next)
{
    if (argc < 1 || argc > 2)
        return -1;

    CFStringRef tz_name = make_cfstr(argv[0]);
    CFTimeZoneRef tz = CFTimeZoneCreateWithName(kCFAllocatorDefault, tz_name, true);
    CFRelease(tz_name);
    if (!tz)
        errx(EXIT_FAILURE, "could not find a timezone for: %s", argv[0]);

    char d[32];
    CFAbsoluteTime t = (argc == 2) ? parse_double(argv[1], "date") : CFAbsoluteTimeGetCurrent();
    if (argc == 2) {
        fmt_time(t, d);
        printf("Specified time: %f (%s).\n", t, d);
    } else if (is_quiet()) {
        printf("%f\n", t);
    } else {
        fmt_time(t, d);
        printf("Current time: %f (%s).\n", t, d);
    }

    char *name = cfstr_to_cstr(CFTimeZoneGetName(tz));
    printf("GMT%+dminutes DST:%d in %s.\n", (int)(CFTimeZoneGetSecondsFromGMT(tz, t) / 60.0),
           CFTimeZoneIsDaylightSavingTime(tz, t), name ? name : "(unknown)");
    free(name);

    if (show_next) {
        CFAbsoluteTime next = CFTimeZoneGetNextDaylightSavingTimeTransition(tz, t);
        if (next != 0.0) {
            fmt_time(next, d);
            printf("Next transition after %f: %f (%s)\n", t, next, d);
        } else {
            printf("No transition after %f.\n", t);
        }
    }

    CFRelease(tz);
    return EXIT_SUCCESS;
}

static int cmd_is_dst_for_date(int argc, char **argv)
{
    return cmd_dst_query(argc, argv, false);
}

static int cmd_next_dst_after_date(int argc, char **argv)
{
    return cmd_dst_query(argc, argv, true);
}

static int cmd_known_tzs(int argc, char **argv)
{
    (void)argv;
    if (argc != 0)
        return -1;

    CFArrayRef names = CFTimeZoneCopyKnownNames();
    if (!names)
        errx(EXIT_FAILURE, "failed to get known time zones");

    CFIndex count = CFArrayGetCount(names);
    for (CFIndex i = 0; i < count; i++)
        print_cf(CFArrayGetValueAtIndex(names, i));

    CFRelease(names);
    return EXIT_SUCCESS;
}

static const struct {
    const char *name;
    int (*run)(int argc, char **argv);
    const char *params;
    bool async_xpc;
} commands[] = {
    {"rtc", cmd_rtc, "[TMMonotonicTime]", false},
    {"now", cmd_now, "[CFAbsoluteTime]", false},
    {"tz", cmd_tz, "", false},
    {"ref", cmd_ref, "", false},
    {"sys", cmd_sys, "", false},
    {"setSourceTime", cmd_set_source_time, "<source> <time> <uncertainty>", true},
    {"setSourceAvailable", cmd_set_source_available, "<source>", true},
    {"setSourceUnavailable", cmd_set_source_unavailable, "<source>", true},
    {"setSourceTimeZone", cmd_set_source_tz, "<source> <timeZone>", true},
    {"setAutomaticTimeEnabled", cmd_set_auto_time, "<enabled>", true},
    {"isAutomaticTimeEnabled", cmd_is_auto_time, "", false},
    {"getReferenceTime", cmd_get_ref_time, "", false},
    {"setReferenceUnreliable", cmd_set_ref_unreliable, "", true},
    {"isLocationTimeZoneActive", cmd_is_loc_tz_active, "", false},
    {"provideNetworkTimeZone", cmd_provide_network_tz, "<source> <time> <offset> <dst> <mcc>",
     true},
    {"setupTime", cmd_setup_time, "", false},
    {"setupTimeZone", cmd_setup_tz, "", false},
    {"reset", cmd_reset, "", false},
    {"isDSTForDate", cmd_is_dst_for_date, "<tz> [date]", false},
    {"nextDSTAfterDate", cmd_next_dst_after_date, "<tz> [date]", false},
    {"knownTZs", cmd_known_tzs, "", false},
};

static void usage(FILE *out)
{
    auto *prog = getprogname();
    fprintf(out,
            "usage: %s <command> [arg ...]\n"
            "       %s -v\n"
            "       %s -h | --help\n\n"
            "commands:\n",
            prog, prog, prog);
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++)
        fprintf(out, "  %-28s %s\n", commands[i].name, commands[i].params);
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

    if (argc < 1) {
        usage(stderr);
        return EXIT_FAILURE;
    }

    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        if (strcmp(commands[i].name, argv[0]) == 0) {
            int rc = commands[i].run(argc - 1, argv + 1);
            if (rc < 0) {
                usage(stderr);
                return EXIT_FAILURE;
            }
            if (rc == EXIT_SUCCESS && commands[i].async_xpc)
                sleep(1);
            return rc;
        }
    }

    warnx("unknown command: %s", argv[0]);
    usage(stderr);
    return EXIT_FAILURE;
}
