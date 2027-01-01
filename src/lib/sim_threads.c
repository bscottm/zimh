// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#include <stdio.h>
#include <string.h>

#include "sim_defs.h"
#include "sim_threads.h"
#include "string_compat.h"

/* Platform-specific headers - only include what we need */
#if defined(HAVE_SETTHREADDESCRIPTION)
#    include <processthreadsapi.h>
#elif defined(HAVE_PRCTL_SET_NAME)
#    include <sys/prctl.h>
#elif defined(HAVE_PTHREAD_SETNAME_NP_CURRENT) || defined(HAVE_PTHREAD_SET_NAME_NP) ||                                 \
    defined(HAVE_PTHREAD_SETNAME_NP_GENERIC)
#    include <pthread.h>
#    if defined(HAVE_PTHREAD_SET_NAME_NP)
#        include <pthread_np.h>
#    endif
#endif

#if !defined(_WIN32)
#    include <errno.h>
#    include <fcntl.h>
#    include <sys/file.h>
#    include <sys/stat.h>
#    include <sys/types.h>
#    include <unistd.h>
#endif

#if defined(__APPLE__)
#    include <mach/mach.h>
#    include <mach/thread_policy.h>
#endif

/*~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=
 * Non-inlined thread functions from sim_threads.h:
 *~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=*/

/* Create a new thread.
 *
 * Returns 0 on success, -1 (non-zero)on failure
 */
int sim_thread_create(sim_thread_t *thread_id, sim_thread_fn func, void *arg)
{
#if defined(HAVE_PTHREADS)
    pthread_attr_t attr;
    int retval;

    pthread_attr_init(&attr);
    pthread_attr_setscope(&attr, PTHREAD_SCOPE_SYSTEM);
    retval = pthread_create(thread_id, &attr, func, arg);
    pthread_attr_destroy(&attr);

    return (retval == 0) ? 0 : -1;
#endif
}

/*~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=
 * Set a thread's name:
 *~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=*/

#ifndef THREAD_NAME_MAX
#    define THREAD_NAME_MAX 64
#endif

void sim_set_thread_name(const char *name)
{
    if (name == NULL || *name == '\0')
        return;

#if defined(HAVE_SETTHREADDESCRIPTION)
    wchar_t wname[THREAD_NAME_MAX];
#    if defined(_MSC_VER)
    size_t converted;
    if (mbstowcs_s(&converted, wname, THREAD_NAME_MAX, name, _TRUNCATE) == 0) {
        SetThreadDescription(GetCurrentThread(), wname);
    }
#    else
    if (mbstowcs(wname, name, THREAD_NAME_MAX - 1) != (size_t)-1) {
        wname[THREAD_NAME_MAX - 1] = L'\0';
        SetThreadDescription(GetCurrentThread(), wname);
    }
#    endif

#elif defined(HAVE_PRCTL_SET_NAME)
    char truncated[THREAD_NAME_MAX];
    strlcpy(truncated, name, sizeof(truncated));
    prctl(PR_SET_NAME, truncated, 0, 0, 0);

#elif defined(HAVE_PTHREAD_SETNAME_NP_CURRENT)
    char truncated[THREAD_NAME_MAX];
    strlcpy(truncated, name, sizeof(truncated));
    pthread_setname_np(truncated);

#elif defined(HAVE_PTHREAD_SET_NAME_NP)
    char truncated[THREAD_NAME_MAX];
    strlcpy(truncated, name, sizeof(truncated));
    pthread_set_name_np(pthread_self(), truncated);

#elif defined(HAVE_PTHREAD_SETNAME_NP_NETBSD)
    char truncated[THREAD_NAME_MAX];
    strlcpy(truncated, name, sizeof(truncated));
    pthread_setname_np(pthread_self(), "%s", truncated);

#elif defined(HAVE_PTHREAD_SETNAME_NP_GENERIC)
    char truncated[THREAD_NAME_MAX];
    strlcpy(truncated, name, sizeof(truncated));
    pthread_setname_np(pthread_self(), truncated);

#else
    /* Unsupported platform - silently ignore */
    (void)name;
#endif
}

t_stat sim_os_get_process_affinity(sim_cpu_set_t *set)
{
    sim_cpu_set_zero(set);

#if defined(_WIN32)
    DWORD_PTR process_mask, system_mask;
    int cpu;

    if (!GetProcessAffinityMask(GetCurrentProcess(), &process_mask, &system_mask))
        return SCPE_IOERR;
    for (cpu = 0; cpu < SIM_MAX_CPUS; cpu++)
        if (process_mask & ((DWORD_PTR)1 << cpu))
            sim_cpu_set_add(set, cpu);
    return SCPE_OK;

#elif defined(__linux__)
    cpu_set_t cpuset;
    int cpu;

    if (sched_getaffinity(0, sizeof(cpuset), &cpuset) != 0)
        return SCPE_IOERR;
    for (cpu = 0; cpu < SIM_MAX_CPUS; cpu++)
        if (CPU_ISSET(cpu, &cpuset))
            sim_cpu_set_add(set, cpu);
    return SCPE_OK;

#else
    /* No reliable "what am I actually restricted to" query here (macOS
     * has no equivalent -- Darwin doesn't expose or honor hard affinity
     * at all, per sim_os_set_thread_affinity() below). Fall back to the
     * naive full range. */
    {
        int cpu, ncpu = sim_os_get_cpu_count();
        for (cpu = 0; cpu < ncpu; cpu++)
            sim_cpu_set_add(set, cpu);
    }
    return SCPE_OK;
#endif
}

int sim_os_get_cpu_count(void)
{
#if defined(_WIN32)
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return (int)si.dwNumberOfProcessors;
#elif defined(_SC_NPROCESSORS_ONLN)
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return (n > 0) ? (int)n : 0;
#else
    return 0;
#endif
}

t_stat sim_os_set_thread_affinity(const sim_cpu_set_t *set)
{
    if (set == NULL || set->mask == 0)
        return SCPE_ARG;

#if defined(_WIN32)
    return (SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)set->mask) != 0) ? SCPE_OK : SCPE_IOERR;

#elif defined(__linux__)
    cpu_set_t cpuset;
    int cpu;
    CPU_ZERO(&cpuset);
    for (cpu = 0; cpu < SIM_MAX_CPUS; cpu++)
        if (set->mask & ((uint64_t)1 << cpu))
            CPU_SET(cpu, &cpuset);
    return (pthread_setaffinity_np(pthread_self(), sizeof(cpuset), &cpuset) == 0) ? SCPE_OK : SCPE_IOERR;

#elif defined(__FreeBSD__)
    /* cpuset_t/CPU_SET here come from <pthread_np.h>, not <sched.h>. */
    cpuset_t cpuset;
    int cpu;
    CPU_ZERO(&cpuset);
    for (cpu = 0; cpu < SIM_MAX_CPUS; cpu++)
        if (set->mask & ((uint64_t)1 << cpu))
            CPU_SET(cpu, &cpuset);
    return (pthread_setaffinity_np(pthread_self(), sizeof(cpuset), &cpuset) == 0) ? SCPE_OK : SCPE_IOERR;

#elif defined(__APPLE__)
    /* No hard pin on Darwin -- THREAD_AFFINITY_POLICY is an advisory
     * cache-locality hint only, and the P/E-core scheduler on Apple
     * Silicon ignores it regardless. Always report SCPE_NOFNC so
     * callers don't mistake this for a real guarantee. */
    thread_affinity_policy_data_t policy;
    int cpu;
    for (cpu = 0; cpu < SIM_MAX_CPUS && !(set->mask & ((uint64_t)1 << cpu)); cpu++)
        ;
    policy.affinity_tag = cpu + 1;
    thread_policy_set(mach_thread_self(), THREAD_AFFINITY_POLICY, (thread_policy_t)&policy,
                      THREAD_AFFINITY_POLICY_COUNT);
    return SCPE_NOFNC;

#else
    (void)set;
    return SCPE_NOFNC;
#endif
}

/*=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=
 * "Call once" support:
 *=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=*/

#if defined(_WIN32)

typedef INIT_ONCE sim_once_t;
#    define SIM_ONCE_INIT INIT_ONCE_STATIC_INIT

static BOOL CALLBACK sim_once_trampoline(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
    (void)once;
    (void)ctx;
    ((void (*)(void))param)();
    return TRUE;
}

#elif defined(HAVE_PTHREADS)

typedef pthread_once_t sim_once_t;
#    define SIM_ONCE_INIT PTHREAD_ONCE_INIT

#endif

static inline void sim_call_once(sim_once_t *once, void (*fn)(void))
{
#    if defined(_WIN32)
    InitOnceExecuteOnce(once, sim_once_trampoline, (PVOID)fn, NULL);
#    elif defined(HAVE_PTHREADS)
    pthread_once(once, fn);
#    endif
}

#if !defined(_WIN32)
/* The directory that holds this user's CPU claim files: $XDG_RUNTIME_DIR if
 * set, else /tmp/zimh-<uid>, created private to the user. A shared /tmp is
 * not used directly: Linux refuses to open another user's file there with
 * O_CREAT (fs.protected_regular), and the name could be a planted symlink.
 * Returns false if there is no usable directory. */
static bool make_claim_directory(char *dir, size_t size)
{
    const char *runtime_dir = getenv("XDG_RUNTIME_DIR");
    struct stat st;

    if (runtime_dir != NULL && runtime_dir[0] == '/')
        return snprintf(dir, size, "%s", runtime_dir) < (int)size;

    if (snprintf(dir, size, "/tmp/zimh-%lu", (unsigned long)getuid()) >= (int)size)
        return false;
    if (mkdir(dir, 0700) != 0 && errno != EEXIST)
        return false;
    return lstat(dir, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == getuid();
}
#endif

/* Claim a CPU for the instruction loop, across processes (see the header).
 * A named mutex on Windows, an flock()ed file elsewhere; the handle or
 * descriptor is deliberately kept open until the process exits. */
bool sim_os_claim_cpu(int cpu)
{
    char name[128];

#if defined(_WIN32)
    HANDLE handle;

    snprintf(name, sizeof(name), "Global\\zimh-cpu-claim-%d", cpu);
    if ((handle = CreateMutexA(NULL, FALSE, name)) == NULL)
        return GetLastError() != ERROR_ACCESS_DENIED; /* someone else's */
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(handle);
        return false;
    }
    return true;
#else
    char dir[96];
    int fd;

    if (!make_claim_directory(dir, sizeof(dir)))
        return true;
    snprintf(name, sizeof(name), "%s/zimh-cpu-claim-%d", dir, cpu);
    fd = open(name, O_RDONLY | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0)
        return true;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        const bool held = (errno == EWOULDBLOCK);

        close(fd);
        return !held;
    }
    return true;
#endif
}

void sim_cpu_partition_choose(const sim_cpu_set_t *allowed, unsigned start, bool with_sdl, sim_cpu_claim_fn claim,
                              void *ctx, sim_cpu_set_t *main_set, sim_cpu_set_t *io_set, sim_cpu_set_t *sdl_set)
{
    int cpus[SIM_MAX_CPUS];
    int main_cpu = -1;
    int n = 0;

    sim_cpu_set_zero(sdl_set);
    sim_cpu_set_zero(main_set);
    sim_cpu_set_zero(io_set);

    for (int cpu = 0; cpu < SIM_MAX_CPUS; cpu++)
        if (allowed->mask & ((uint64_t)1 << cpu))
            cpus[n++] = cpu;
    if (n == 0)
        return;

    for (int i = 0; i < n && main_cpu < 0; i++) {
        const int cpu = cpus[(start + (unsigned)i) % (unsigned)n];

        if (claim == NULL || claim(cpu, ctx))
            main_cpu = cpu;
    }

    if (main_cpu < 0) {
        /* Every CPU already hosts another instruction loop: dedicate
         * nothing and let the scheduler place us. */
        *main_set = *allowed;
        *io_set = *allowed;
        if (with_sdl)
            *sdl_set = *allowed;
        return;
    }

    sim_cpu_set_add(main_set, main_cpu);
    if (n == 1) {
        sim_cpu_set_add(io_set, main_cpu);
        if (with_sdl)
            sim_cpu_set_add(sdl_set, main_cpu);
        return;
    }

    if (with_sdl) {
        if (n == 2) {
            /* Not enough CPUs to isolate all three. SDL shares with the
             * instruction loop rather than with I/O: it is idle waiting
             * on the event queue almost all the time, but the loop must
             * never be starved, so SDL is the one that doubles up. */
            sim_cpu_set_add(sdl_set, main_cpu);
        } else {
            /* The lowest CPU that is not the main one */
            const uint64_t others = allowed->mask & ~main_set->mask;

            sdl_set->mask = others & (~others + 1);
        }
    }

    /* The I/O threads mostly wait for I/O, so a few CPUs serve them all.
     * Take them from the ring after the main CPU, so that simulators started
     * together, which start the ring at different places, get different I/O
     * CPUs, and skip the SDL thread's. */
    int main_index = 0;
    int io_count = 0;

    while (cpus[main_index] != main_cpu)
        main_index++;
    for (int k = 1; k < n && io_count < SIM_IO_CPUS_MAX; k++) {
        const int cpu = cpus[(main_index + k) % n];

        if (!(sdl_set->mask & ((uint64_t)1 << cpu))) {
            sim_cpu_set_add(io_set, cpu);
            io_count++;
        }
    }
}
#if defined(_WIN32) || defined(__linux__) || defined(__FreeBSD__)
#    define SIM_CAN_PIN_THREADS 1

/* The claim function for sim_cpu_partition_choose: claim for real. */
static bool claim_cpu_callback(int cpu, void *ctx)
{
    (void)ctx;
    return sim_os_claim_cpu(cpu);
}
#endif

/* Inner callback function for computing the CPU affinity partitions between the main and the I/O threads. */
static void sim_os_compute_cpu_partition(sim_cpu_set_t *main_set, sim_cpu_set_t *io_set, sim_cpu_set_t *sdl_set)
{
    sim_cpu_set_t allowed;
#if defined(_WIN32)
    const unsigned start = (unsigned)GetCurrentProcessId();
#else
    const unsigned start = (unsigned)getpid();
#endif

    sim_cpu_set_zero(sdl_set);
    sim_cpu_set_zero(main_set);
    sim_cpu_set_zero(io_set);

    if (sim_os_get_process_affinity(&allowed) != SCPE_OK)
        return;

    /* Without SDL there is no SDL thread: sdl_set stays empty and callers
     * must check sim_cpu_set_empty() before using it. Where threads cannot
     * be pinned (sim_os_set_thread_affinity is a no-op or only a hint) a
     * claim would reserve nothing, so none is made. */
#if defined(HAVE_LIBSDL)
    const bool with_sdl = true;
#else
    const bool with_sdl = false;
#endif
#if defined(SIM_CAN_PIN_THREADS)
    sim_cpu_claim_fn claim = claim_cpu_callback;
#else
    sim_cpu_claim_fn claim = NULL;
#endif

    sim_cpu_partition_choose(&allowed, start, with_sdl, claim, NULL, main_set, io_set, sdl_set);
}

/* CPU affinity sets: g_main_cpu_set for the main thread's CPU affinity, g_io_cpu_set for the
 * I/O threads. */
static sim_cpu_set_t g_main_cpu_set;
static sim_cpu_set_t g_io_cpu_set;
static sim_cpu_set_t g_sdl_cpu_set;
static sim_once_t g_cpu_partition_once = SIM_ONCE_INIT;

static void compute_cpu_partition_once(void)
{
    sim_os_compute_cpu_partition(&g_main_cpu_set, &g_io_cpu_set, &g_sdl_cpu_set);
}

t_stat sim_os_get_cpu_partition(sim_cpu_set_t *main_set, sim_cpu_set_t *io_set, sim_cpu_set_t *sdl_set)
{
    sim_call_once(&g_cpu_partition_once, compute_cpu_partition_once);
    if (main_set != NULL)
        *main_set = g_main_cpu_set;
    if (io_set != NULL)
        *io_set = g_io_cpu_set;
    if (sdl_set != NULL)
        *sdl_set = g_sdl_cpu_set;

    return SCPE_OK;
}

bool sim_os_can_pin_threads(void)
{
#if defined(SIM_CAN_PIN_THREADS)
    return true;
#else
    return false;
#endif
}

size_t sim_cpu_set_format(const sim_cpu_set_t *set, char *buf, size_t size)
{
    size_t len = 0;
    int cpu = 0;

    if (size == 0)
        return 0;
    buf[0] = '\0';
    if (sim_cpu_set_empty(set)) {
        len = (size_t)snprintf(buf, size, "none");
        return (len < size) ? len : size - 1;
    }
    while (cpu < SIM_MAX_CPUS) {
        int last;
        int n;

        if (!(set->mask & ((uint64_t)1 << cpu))) {
            cpu++;
            continue;
        }
        for (last = cpu; last + 1 < SIM_MAX_CPUS && (set->mask & ((uint64_t)1 << (last + 1))); last++)
            ;
        if (last == cpu)
            n = snprintf(buf + len, size - len, "%s%d", len ? "," : "", cpu);
        else
            n = snprintf(buf + len, size - len, "%s%d-%d", len ? "," : "", cpu, last);
        if (n < 0 || (size_t)n >= size - len) /* truncated: keep what fits */
            return strlen(buf);
        len += (size_t)n;
        cpu = last + 1;
    }
    return len;
}

void sim_fprint_cpu_partition(FILE *st, int cpu_count, bool can_pin, const sim_cpu_set_t *allowed,
                              const sim_cpu_set_t *main_set, const sim_cpu_set_t *io_set,
                              const sim_cpu_set_t *sdl_set)
{
    char list[256];

    sim_cpu_set_format(allowed, list, sizeof(list));
    fprintf(st, "\n        Host CPUs: %d (this process may use: %s)", cpu_count, list);
    fprintf(st, "\n            Thread pinning: %s",
            can_pin ? "supported" : "not supported on this host (the CPUs below are hints only)");
    sim_cpu_set_format(main_set, list, sizeof(list));
    fprintf(st, "\n            Simulator thread CPU: %s", list);
    sim_cpu_set_format(io_set, list, sizeof(list));
    fprintf(st, "\n            I/O thread CPUs: %s", list);
    if (!sim_cpu_set_empty(sdl_set)) {
        sim_cpu_set_format(sdl_set, list, sizeof(list));
        fprintf(st, "\n            SDL thread CPU: %s", list);
    }
}

void sim_fprint_cpu_affinity(FILE *st)
{
    sim_cpu_set_t allowed, main_set, io_set, sdl_set;

    sim_cpu_set_zero(&allowed);
    if (sim_os_get_process_affinity(&allowed) != SCPE_OK)
        sim_cpu_set_zero(&allowed);
    sim_os_get_cpu_partition(&main_set, &io_set, &sdl_set);
    sim_fprint_cpu_partition(st, sim_os_get_cpu_count(), sim_os_can_pin_threads(), &allowed, &main_set, &io_set,
                             &sdl_set);
}

bool sim_os_thread_stack_size(size_t *size)
{
#if defined(_WIN32)
    ULONG_PTR low, high;

    GetCurrentThreadStackLimits(&low, &high);
    *size = (size_t)(high - low);
    return true;
#elif defined(__APPLE__)
    *size = pthread_get_stacksize_np(pthread_self());
    return *size != 0;
#elif defined(__linux__) || defined(__FreeBSD__) || defined(__NetBSD__)
    pthread_attr_t attr;
    size_t stack_size = 0;
    int err;

#    if defined(__linux__) || defined(__NetBSD__)
    err = pthread_getattr_np(pthread_self(), &attr);
#    else
    if ((err = pthread_attr_init(&attr)) == 0 && (err = pthread_attr_get_np(pthread_self(), &attr)) != 0)
        pthread_attr_destroy(&attr);
#    endif
    if (err != 0)
        return false;
    err = pthread_attr_getstacksize(&attr, &stack_size);
    pthread_attr_destroy(&attr);
    if (err != 0 || stack_size == 0)
        return false;
    *size = stack_size;
    return true;
#else
    (void)size;
    return false;
#endif
}

void sim_fprint_thread_stack(FILE *st)
{
    size_t size;

    if (sim_os_thread_stack_size(&size))
        fprintf(st, "\n        Simulator thread stack size: %zuK", size / 1024);
    else
        fprintf(st, "\n        Simulator thread stack size: unknown on this host");
}

//=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=
// DRY utility functions:
//=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=

void sim_set_io_thread_affinity(void)
{
    sim_cpu_set_t io_set;

    sim_os_get_cpu_partition(NULL, &io_set, NULL);
    if (!sim_cpu_set_empty(&io_set))
        sim_os_set_thread_affinity(&io_set);
}

void sim_set_main_thread_affinity(void)
{
    sim_cpu_set_t main_set;

    sim_os_get_cpu_partition(&main_set, NULL, NULL);
    if (!sim_cpu_set_empty(&main_set))
        sim_os_set_thread_affinity(&main_set);
}

void sim_set_sdl_thread_affinity(void)
{
    sim_cpu_set_t sdl_set;

    sim_os_get_cpu_partition(NULL, NULL, &sdl_set);
    if (!sim_cpu_set_empty(&sdl_set))
        sim_os_set_thread_affinity(&sdl_set);
}
