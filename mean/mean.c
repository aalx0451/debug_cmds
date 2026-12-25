#include <ctype.h>
#include <err.h>
#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <mach/mach.h>
#include <mach/mach_error.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef PROJECT
    #define PROJECT
#endif
#ifndef PROJECT_VERSION
    #define PROJECT_VERSION
#endif

[[gnu::used]] static const char version_string[] =
    "@(#)PROGRAM:mean  PROJECT:" PROJECT "-" PROJECT_VERSION "\n";

static constexpr integer_t priority_lowest = -100;
static constexpr integer_t priority_normal = 0;

enum action {
    ACTION_LOWER,
    ACTION_NORMAL,
    ACTION_SUSPEND,
    ACTION_RESUME,
};

static void usage(FILE *out)
{
    auto *prog = getprogname();
    fprintf(out,
            "usage: %s [-r | -s | -u] <pid>\n"
            "       %s -v\n"
            "       %s -h | --help\n",
            prog, prog, prog);
}

static bool parse_pid(const char *str, pid_t *out_pid)
{
    if (!str || !isdigit((unsigned char)str[0]))
        return false;

    char *end = nullptr;
    errno = 0;
    long val = strtol(str, &end, 10);
    if (errno != 0 || end == str || *end != '\0')
        return false;
    if (val <= 0 || val > INT_MAX)
        return false;

    *out_pid = (pid_t)val;
    return true;
}

static bool set_task_priority(task_t task, pid_t pid, bool lower)
{
    thread_act_array_t threads = nullptr;
    mach_msg_type_number_t count = 0;

    kern_return_t kr = task_threads(task, &threads, &count);
    if (kr != KERN_SUCCESS) {
        warnx("failed to get thread list: %s (%d)", mach_error_string(kr), kr);
        return false;
    }

    thread_precedence_policy_data_t policy = {
        .importance = lower ? priority_lowest : priority_normal,
    };

    bool ok = true;
    for (mach_msg_type_number_t i = 0; i < count; i++) {
        kr = thread_policy_set(threads[i], THREAD_PRECEDENCE_POLICY, (thread_policy_t)&policy,
                               THREAD_PRECEDENCE_POLICY_COUNT);
        if (kr != KERN_SUCCESS) {
            warnx("failed to set thread priority: %s (%d)", mach_error_string(kr), kr);
            ok = false;
            break;
        }
    }

    for (mach_msg_type_number_t i = 0; i < count; i++)
        mach_port_deallocate(mach_task_self(), threads[i]);

    if (threads && count > 0)
        vm_deallocate(mach_task_self(), (vm_address_t)threads, count * sizeof(*threads));

    if (ok)
        printf("Process %d's threads set to %s priority.\n", pid, lower ? "lowest" : "normal");

    return ok;
}

int main(int argc, char **argv)
{
    enum action act = ACTION_LOWER;
    bool action_set = false;
    const struct option longopts[] = {
        {"help", no_argument, nullptr, 'h'},
        {},
    };

    for (int ch; (ch = getopt_long(argc, argv, "+hrsuv", longopts, nullptr)) != -1;) {
        switch (ch) {
        case 'v':
            fputs(version_string, stdout);
            return EXIT_SUCCESS;
        case 'h':
            usage(stdout);
            return EXIT_SUCCESS;
        case 'r':
        case 's':
        case 'u':
            if (action_set) {
                warnx("options -r, -s, and -u are mutually exclusive");
                usage(stderr);
                return EXIT_FAILURE;
            }
            act = (ch == 'r') ? ACTION_RESUME : (ch == 's') ? ACTION_SUSPEND : ACTION_NORMAL;
            action_set = true;
            break;
        default:
            usage(stderr);
            return EXIT_FAILURE;
        }
    }

    argc -= optind;
    argv += optind;

    if (argc != 1) {
        usage(stderr);
        return EXIT_FAILURE;
    }

    pid_t pid = 0;
    if (!parse_pid(argv[0], &pid))
        errx(EXIT_FAILURE, "invalid PID: %s", argv[0]);

    task_t task = MACH_PORT_NULL;
    kern_return_t kr = task_for_pid(mach_task_self(), pid, &task);
    if (kr != KERN_SUCCESS)
        errx(EXIT_FAILURE, "failed to get task port for PID %d: %s (%d)", pid,
             mach_error_string(kr), kr);

    bool ok = true;
    switch (act) {
    case ACTION_LOWER:
        ok = set_task_priority(task, pid, true);
        break;
    case ACTION_NORMAL:
        ok = set_task_priority(task, pid, false);
        break;
    case ACTION_SUSPEND:
        kr = task_suspend(task);
        if (kr != KERN_SUCCESS) {
            warnx("failed to suspend task: %s (%d)", mach_error_string(kr), kr);
            ok = false;
        } else {
            printf("Process %d suspended.\n", pid);
        }
        break;
    case ACTION_RESUME:
        kr = task_resume(task);
        if (kr != KERN_SUCCESS) {
            warnx("failed to resume task: %s (%d)", mach_error_string(kr), kr);
            ok = false;
        } else {
            printf("Process %d resumed.\n", pid);
        }
        break;
    }

    mach_port_deallocate(mach_task_self(), task);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
