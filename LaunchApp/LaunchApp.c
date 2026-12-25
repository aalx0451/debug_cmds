#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <err.h>
#include <errno.h>
#include <getopt.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "private.h"

#ifndef PROJECT
    #define PROJECT
#endif
#ifndef PROJECT_VERSION
    #define PROJECT_VERSION
#endif

[[gnu::used]] static const char version_string[] =
    "@(#)PROGRAM:LaunchApp  PROJECT:" PROJECT "-" PROJECT_VERSION "\n";

extern char **environ;

enum : uint32_t {
    LAUNCH_FLAG_SUSPENDED = 0x1U,
    LAUNCH_FLAG_WAIT_FOR_DEBUGGER = 0x2U,
    LAUNCH_FLAG_UNLOCK = 0x4U,
    LAUNCH_FLAG_ON_NEXT_LAUNCH = 0x400U,
};

enum {
    OPT_WAIT_FOR_DEBUGGER = 128,
    OPT_UNLOCK,
    OPT_SUSPENDED,
    OPT_ON_NEXT_LAUNCH,
    OPT_STDOUT,
    OPT_STDERR,
    OPT_URL,
    OPT_ENV,
    OPT_LIST,
    OPT_RUNNING,
    OPT_USER,
    OPT_LOCK,
    OPT_ANN,
    OPT_OPTS,
};

static void usage(FILE *out)
{
    auto *prog = getprogname();
    fprintf(out,
            "usage: %s [-waitForDebugger] [-unlock] [-suspended] [-onNextLaunch]\n"
            "          [-stdout path] [-stderr path] [-url url] [-env var[=value]]\n"
            "          [-ann json] [-opts json] <displayId> [arg ...]\n"
            "       %s -lock <displayId>\n"
            "       %s -url <url>\n"
            "       %s -list [-running] [-user]\n"
            "       %s -v\n"
            "       %s -h | --help\n",
            prog, prog, prog, prog, prog, prog);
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

static void print_cfstr_or_null(FILE *out, CFStringRef s)
{
    if (!s) {
        fputs("(null)", out);
        return;
    }

    const char *fast = CFStringGetCStringPtr(s, kCFStringEncodingUTF8);
    if (fast) {
        fputs(fast, out);
        return;
    }

    char *buf = cfstr_to_cstr(s);
    fputs(buf ? buf : "(invalid UTF-8)", out);
    free(buf);
}

struct json_buf {
    char *data;
    size_t len;
    size_t cap;
};

static bool jbuf_push(struct json_buf *b, char ch)
{
    if (b->len >= b->cap) {
        size_t new_cap = b->cap ? b->cap * 2U : 64U;
        if (new_cap < b->cap)
            return false;
        char *tmp = realloc(b->data, new_cap);
        if (!tmp)
            return false;
        b->data = tmp;
        b->cap = new_cap;
    }
    b->data[b->len++] = ch;
    return true;
}

static bool jbuf_push_utf8(struct json_buf *b, uint32_t cp)
{
    if (cp <= 0x7fU)
        return jbuf_push(b, (char)cp);
    if (cp <= 0x7ffU)
        return jbuf_push(b, (char)(0xc0U | (cp >> 6))) &&
               jbuf_push(b, (char)(0x80U | (cp & 0x3fU)));
    if (cp <= 0xffffU)
        return jbuf_push(b, (char)(0xe0U | (cp >> 12))) &&
               jbuf_push(b, (char)(0x80U | ((cp >> 6) & 0x3fU))) &&
               jbuf_push(b, (char)(0x80U | (cp & 0x3fU)));
    if (cp <= 0x10ffffU)
        return jbuf_push(b, (char)(0xf0U | (cp >> 18))) &&
               jbuf_push(b, (char)(0x80U | ((cp >> 12) & 0x3fU))) &&
               jbuf_push(b, (char)(0x80U | ((cp >> 6) & 0x3fU))) &&
               jbuf_push(b, (char)(0x80U | (cp & 0x3fU)));
    return false;
}

static void json_skip_ws(const char **p)
{
    while (**p == ' ' || **p == '\t' || **p == '\n' || **p == '\r')
        (*p)++;
}

static bool json_hex4(const char **p, uint32_t *out)
{
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        unsigned char ch = (unsigned char)(*p)[i];
        v <<= 4;
        if (ch >= '0' && ch <= '9')
            v |= (uint32_t)(ch - '0');
        else if (ch >= 'a' && ch <= 'f')
            v |= (uint32_t)(ch - 'a' + 10);
        else if (ch >= 'A' && ch <= 'F')
            v |= (uint32_t)(ch - 'A' + 10);
        else
            return false;
    }
    *p += 4;
    *out = v;
    return true;
}

static CFStringRef json_parse_string(const char **p)
{
    if (**p != '"')
        return nullptr;
    (*p)++;

    struct json_buf b = {};
    while (**p != '\0' && **p != '"') {
        unsigned char ch = (unsigned char)*(*p)++;
        if (ch < 0x20U)
            goto fail;
        if (ch != '\\') {
            if (!jbuf_push(&b, (char)ch))
                goto fail;
            continue;
        }

        char esc = *(*p)++;
        switch (esc) {
        case '"':
        case '\\':
        case '/':
            if (!jbuf_push(&b, esc))
                goto fail;
            break;
        case 'b':
            if (!jbuf_push(&b, '\b'))
                goto fail;
            break;
        case 'f':
            if (!jbuf_push(&b, '\f'))
                goto fail;
            break;
        case 'n':
            if (!jbuf_push(&b, '\n'))
                goto fail;
            break;
        case 'r':
            if (!jbuf_push(&b, '\r'))
                goto fail;
            break;
        case 't':
            if (!jbuf_push(&b, '\t'))
                goto fail;
            break;
        case 'u': {
            uint32_t cp = 0;
            if (!json_hex4(p, &cp))
                goto fail;
            if (cp >= 0xd800U && cp <= 0xdbffU) {
                if ((*p)[0] != '\\' || (*p)[1] != 'u')
                    goto fail;
                *p += 2;
                uint32_t low = 0;
                if (!json_hex4(p, &low) || low < 0xdc00U || low > 0xdfffU)
                    goto fail;
                cp = 0x10000U + (((cp - 0xd800U) << 10) | (low - 0xdc00U));
            } else if (cp >= 0xdc00U && cp <= 0xdfffU) {
                goto fail;
            }
            if (!jbuf_push_utf8(&b, cp))
                goto fail;
            break;
        }
        default:
            goto fail;
        }
    }

    if (**p != '"')
        goto fail;
    (*p)++;

    CFStringRef str = CFStringCreateWithBytes(kCFAllocatorDefault, (const UInt8 *)b.data,
                                              (CFIndex)b.len, kCFStringEncodingUTF8, false);
    free(b.data);
    return str;

fail:
    free(b.data);
    return nullptr;
}

static CFNumberRef json_parse_number(const char **p)
{
    const char *start = *p;
    const char *s = start;

    if (*s == '-')
        s++;
    if (*s == '0') {
        s++;
    } else if (*s >= '1' && *s <= '9') {
        while (*s >= '0' && *s <= '9')
            s++;
    } else {
        return nullptr;
    }

    bool is_float = false;
    if (*s == '.') {
        is_float = true;
        s++;
        if (*s < '0' || *s > '9')
            return nullptr;
        while (*s >= '0' && *s <= '9')
            s++;
    }
    if (*s == 'e' || *s == 'E') {
        is_float = true;
        s++;
        if (*s == '+' || *s == '-')
            s++;
        if (*s < '0' || *s > '9')
            return nullptr;
        while (*s >= '0' && *s <= '9')
            s++;
    }

    *p = s;

    if (!is_float) {
        errno = 0;
        char *end = nullptr;
        long long iv = strtoll(start, &end, 10);
        if (errno == 0 && end == s)
            return CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &iv);
    }

    errno = 0;
    char *end = nullptr;
    double dv = strtod(start, &end);
    if (errno != 0 || end != s || !isfinite(dv))
        return nullptr;

    return CFNumberCreate(kCFAllocatorDefault, kCFNumberDoubleType, &dv);
}

static CFTypeRef json_parse_value(const char **p);

static CFArrayRef json_parse_array(const char **p)
{
    (*p)++;
    json_skip_ws(p);

    CFMutableArrayRef arr = CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks);
    if (!arr)
        return nullptr;

    if (**p == ']') {
        (*p)++;
        return arr;
    }

    for (;;) {
        json_skip_ws(p);
        CFTypeRef val = json_parse_value(p);
        if (!val)
            goto fail;
        CFArrayAppendValue(arr, val);
        CFRelease(val);

        json_skip_ws(p);
        if (**p == ',') {
            (*p)++;
            continue;
        }
        if (**p == ']') {
            (*p)++;
            return arr;
        }
        goto fail;
    }

fail:
    CFRelease(arr);
    return nullptr;
}

static CFDictionaryRef json_parse_object(const char **p)
{
    (*p)++;
    json_skip_ws(p);

    CFMutableDictionaryRef dict = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (!dict)
        return nullptr;

    if (**p == '}') {
        (*p)++;
        return dict;
    }

    for (;;) {
        json_skip_ws(p);
        CFStringRef key = json_parse_string(p);
        if (!key)
            goto fail;

        json_skip_ws(p);
        if (**p != ':') {
            CFRelease(key);
            goto fail;
        }
        (*p)++;

        json_skip_ws(p);
        CFTypeRef val = json_parse_value(p);
        if (!val) {
            CFRelease(key);
            goto fail;
        }

        CFDictionarySetValue(dict, key, val);
        CFRelease(key);
        CFRelease(val);

        json_skip_ws(p);
        if (**p == ',') {
            (*p)++;
            continue;
        }
        if (**p == '}') {
            (*p)++;
            return dict;
        }
        goto fail;
    }

fail:
    CFRelease(dict);
    return nullptr;
}

static CFTypeRef json_parse_value(const char **p)
{
    json_skip_ws(p);
    switch (**p) {
    case '{':
        return json_parse_object(p);
    case '[':
        return json_parse_array(p);
    case '"':
        return json_parse_string(p);
    case 't':
        if (strncmp(*p, "true", 4) == 0) {
            *p += 4;
            return CFRetain(kCFBooleanTrue);
        }
        return nullptr;
    case 'f':
        if (strncmp(*p, "false", 5) == 0) {
            *p += 5;
            return CFRetain(kCFBooleanFalse);
        }
        return nullptr;
    case 'n':
        if (strncmp(*p, "null", 4) == 0) {
            *p += 4;
            return CFRetain(kCFNull);
        }
        return nullptr;
    default:
        if (**p == '-' || (**p >= '0' && **p <= '9'))
            return json_parse_number(p);
        return nullptr;
    }
}

static CFDictionaryRef parse_json_dict(const char *s, const char *label)
{
    const char *p = s;
    CFTypeRef root = json_parse_value(&p);
    json_skip_ws(&p);
    if (!root || *p != '\0' || CFGetTypeID(root) != CFDictionaryGetTypeID()) {
        if (root)
            CFRelease(root);
        errx(EXIT_FAILURE, "invalid JSON object for %s", label);
    }
    return (CFDictionaryRef)root;
}

static CFMutableDictionaryRef build_env(void)
{
    CFMutableDictionaryRef env = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (!env)
        errx(EXIT_FAILURE, "failed to allocate environment dictionary");

    for (char **ep = environ; ep && *ep; ep++) {
        const char *entry = *ep;
        const char *eq = strchr(entry, '=');
        if (!eq || eq == entry)
            continue;

        CFStringRef key =
            CFStringCreateWithBytes(kCFAllocatorDefault, (const UInt8 *)entry,
                                    (CFIndex)(eq - entry), kCFStringEncodingUTF8, false);
        CFStringRef val =
            CFStringCreateWithCString(kCFAllocatorDefault, eq + 1, kCFStringEncodingUTF8);
        if (key && val)
            CFDictionarySetValue(env, key, val);
        if (key)
            CFRelease(key);
        if (val)
            CFRelease(val);
    }

    return env;
}

static void apply_env_arg(CFMutableDictionaryRef env, const char *arg)
{
    const char *eq = strchr(arg, '=');
    if (!eq) {
        CFStringRef key = make_cfstr(arg);
        CFDictionarySetValue(env, key, CFSTR(""));
        CFRelease(key);
        return;
    }
    if (eq == arg)
        errx(EXIT_FAILURE, "invalid environment variable: %s", arg);

    CFStringRef key = CFStringCreateWithBytes(kCFAllocatorDefault, (const UInt8 *)arg,
                                              (CFIndex)(eq - arg), kCFStringEncodingUTF8, false);
    if (!key)
        errx(EXIT_FAILURE, "invalid UTF-8 in environment variable: %s", arg);

    CFStringRef val = make_cfstr(eq + 1);
    CFDictionarySetValue(env, key, val);
    CFRelease(key);
    CFRelease(val);
}

static int run_list(bool running_only, bool user_only)
{
    CFArrayRef apps = SBSCopyApplicationDisplayIdentifiers(running_only, user_only);
    CFStringRef frontmost = SBSCopyFrontmostApplicationDisplayIdentifier();

    if (!apps || CFArrayGetCount(apps) == 0) {
        puts("No debuggable running applications found.");
    } else {
        CFIndex count = CFArrayGetCount(apps);
        for (CFIndex i = 0; i < count; i++) {
            CFStringRef display_id = CFArrayGetValueAtIndex(apps, i);
            CFStringRef exec_path = SBSCopyExecutablePathForDisplayIdentifier(display_id);
            CFStringRef local_name =
                SBSCopyLocalizedApplicationNameForDisplayIdentifier(display_id);
            bool is_front = frontmost && display_id && CFEqual(display_id, frontmost);

            print_cfstr_or_null(stdout, display_id);
            puts("\n-------------------");
            printf("is frontmost: %s\n", is_front ? "yes" : "no");

            fputs("executable path: ", stdout);
            print_cfstr_or_null(stdout, exec_path);
            putchar('\n');

            fputs("localized display name: ", stdout);
            print_cfstr_or_null(stdout, local_name);
            fputs("\n\n", stdout);

            if (exec_path)
                CFRelease(exec_path);
            if (local_name)
                CFRelease(local_name);
        }
    }

    if (frontmost)
        CFRelease(frontmost);
    if (apps)
        CFRelease(apps);
    return EXIT_SUCCESS;
}

[[noreturn]] static void run_lock(const char *id_str)
{
    CFStringRef display_id = make_cfstr(id_str);
    uint8_t term_err = 0;

    if (SBSApplicationTerminationAssertionCreateWithError(nullptr, display_id, 0xffU, &term_err))
        dispatch_main();

    CFRelease(display_id);
    CFStringRef err_str = SBSApplicationTerminationAssertionErrorString(term_err);
    char *msg = cfstr_to_cstr(err_str);
    errx(EXIT_FAILURE, "could not acquire lock: %s (%u)", msg ? msg : "unknown error", term_err);
}

int main(int argc, char **argv)
{
    bool wait_for_debugger = false;
    bool unlock = false;
    bool suspended = false;
    bool on_next_launch = false;
    bool list = false;
    bool running_only = false;
    bool user_only = false;

    const char *stdout_arg = nullptr;
    const char *stderr_arg = nullptr;
    const char *url_arg = nullptr;
    const char *lock_arg = nullptr;
    const char *ann_arg = nullptr;
    const char *opts_arg = nullptr;

    CFMutableDictionaryRef env = build_env();

    const struct option longopts[] = {
        {"waitForDebugger", no_argument, nullptr, OPT_WAIT_FOR_DEBUGGER},
        {"unlock", no_argument, nullptr, OPT_UNLOCK},
        {"suspended", no_argument, nullptr, OPT_SUSPENDED},
        {"onNextLaunch", no_argument, nullptr, OPT_ON_NEXT_LAUNCH},
        {"stdout", required_argument, nullptr, OPT_STDOUT},
        {"stderr", required_argument, nullptr, OPT_STDERR},
        {"url", required_argument, nullptr, OPT_URL},
        {"env", required_argument, nullptr, OPT_ENV},
        {"list", no_argument, nullptr, OPT_LIST},
        {"running", no_argument, nullptr, OPT_RUNNING},
        {"user", no_argument, nullptr, OPT_USER},
        {"lock", required_argument, nullptr, OPT_LOCK},
        {"ann", required_argument, nullptr, OPT_ANN},
        {"opts", required_argument, nullptr, OPT_OPTS},
        {"help", no_argument, nullptr, 'h'},
        {},
    };

    for (int ch; (ch = getopt_long_only(argc, argv, "+hv", longopts, nullptr)) != -1;) {
        switch (ch) {
        case OPT_WAIT_FOR_DEBUGGER:
            wait_for_debugger = true;
            break;
        case OPT_UNLOCK:
            unlock = true;
            break;
        case OPT_SUSPENDED:
            suspended = true;
            break;
        case OPT_ON_NEXT_LAUNCH:
            on_next_launch = true;
            break;
        case OPT_STDOUT:
            stdout_arg = optarg;
            break;
        case OPT_STDERR:
            stderr_arg = optarg;
            break;
        case OPT_URL:
            url_arg = optarg;
            break;
        case OPT_ENV:
            apply_env_arg(env, optarg);
            break;
        case OPT_LIST:
            list = true;
            break;
        case OPT_RUNNING:
            running_only = true;
            break;
        case OPT_USER:
            user_only = true;
            break;
        case OPT_LOCK:
            lock_arg = optarg;
            break;
        case OPT_ANN:
            ann_arg = optarg;
            break;
        case OPT_OPTS:
            opts_arg = optarg;
            break;
        case 'v':
            CFRelease(env);
            fputs(version_string, stdout);
            return EXIT_SUCCESS;
        case 'h':
            CFRelease(env);
            usage(stdout);
            return EXIT_SUCCESS;
        default:
            CFRelease(env);
            usage(stderr);
            return EXIT_FAILURE;
        }
    }

    argc -= optind;
    argv += optind;

    if (lock_arg) {
        CFRelease(env);
        if (argc != 0 || list || url_arg) {
            usage(stderr);
            return EXIT_FAILURE;
        }
        run_lock(lock_arg);
    }

    if (list) {
        CFRelease(env);
        if (argc != 0 || url_arg) {
            usage(stderr);
            return EXIT_FAILURE;
        }
        return run_list(running_only, user_only);
    }

    CFURLRef url = nullptr;
    if (url_arg) {
        CFStringRef url_str = make_cfstr(url_arg);
        url = CFURLCreateWithString(kCFAllocatorDefault, url_str, nullptr);
        CFRelease(url_str);
        if (!url) {
            CFRelease(env);
            errx(EXIT_FAILURE, "invalid URL: %s", url_arg);
        }
    }

    if (argc == 0) {
        CFRelease(env);
        if (!url) {
            usage(stderr);
            return EXIT_FAILURE;
        }
        Boolean ok = SBSOpenSensitiveURL(url);
        CFRelease(url);
        if (!ok)
            errx(EXIT_FAILURE, "unable to open URL");
        return EXIT_SUCCESS;
    }

    CFStringRef display_id = make_cfstr(argv[0]);
    CFMutableArrayRef app_args =
        CFArrayCreateMutable(kCFAllocatorDefault, argc - 1, &kCFTypeArrayCallBacks);
    if (!app_args)
        errx(EXIT_FAILURE, "failed to allocate arguments array");

    for (int i = 1; i < argc; i++) {
        CFStringRef s = make_cfstr(argv[i]);
        CFArrayAppendValue(app_args, s);
        CFRelease(s);
    }

    CFDictionaryRef annotations = ann_arg ? parse_json_dict(ann_arg, "-ann") : nullptr;
    CFDictionaryRef launch_options = opts_arg ? parse_json_dict(opts_arg, "-opts") : nullptr;
    CFStringRef stdout_path = stdout_arg ? make_cfstr(stdout_arg) : nullptr;
    CFStringRef stderr_path = stderr_arg ? make_cfstr(stderr_arg) : nullptr;

    uint32_t flags = 0;
    if (suspended)
        flags |= LAUNCH_FLAG_SUSPENDED;
    if (wait_for_debugger)
        flags |= LAUNCH_FLAG_WAIT_FOR_DEBUGGER;
    if (unlock)
        flags |= LAUNCH_FLAG_UNLOCK;
    if (on_next_launch)
        flags |= LAUNCH_FLAG_ON_NEXT_LAUNCH;

    int launch_err = SBSLaunchApplicationForDebuggingWithOptions(display_id, url, app_args, env,
                                                                 annotations, launch_options,
                                                                 stdout_path, stderr_path, flags);

    if (stderr_path)
        CFRelease(stderr_path);
    if (stdout_path)
        CFRelease(stdout_path);
    if (launch_options)
        CFRelease(launch_options);
    if (annotations)
        CFRelease(annotations);
    if (url)
        CFRelease(url);
    CFRelease(app_args);
    CFRelease(env);

    if (launch_err != 0) {
        char *err_msg = cfstr_to_cstr(SBSApplicationLaunchingErrorString(launch_err));
        CFRelease(display_id);
        errx(EXIT_FAILURE, "failed to launch %s: %s (%d)", argv[0],
             err_msg ? err_msg : "unknown error", launch_err);
    }

    if (on_next_launch) {
        CFRelease(display_id);
        printf("Set next launch flags for %s.\n", argv[0]);
        return EXIT_SUCCESS;
    }

    pid_t pid = -1;
    CFAbsoluteTime deadline = CFAbsoluteTimeGetCurrent() + 30.0;
    while (!SBSProcessIDForDisplayIdentifier(display_id, &pid)) {
        if (CFAbsoluteTimeGetCurrent() >= deadline)
            break;
        struct timespec ts = {.tv_nsec = 200000000L};
        nanosleep(&ts, nullptr);
    }

    CFRelease(display_id);

    if (pid <= 0)
        errx(EXIT_FAILURE, "failed to look up process ID of %s", argv[0]);

    printf("Launched %s with process ID %d.\n", argv[0], pid);
    return EXIT_SUCCESS;
}
