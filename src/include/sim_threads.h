// SPDX-FileCopyrightText: 2026 B. Scott Michel
// SPDX-License-Identifier: X11

/*
 * This is a thin wrapper abstraction around the pthreads library that permits additional thread library
 * support, if ever needed.
 *
 * C11 concurrency was an interesting experiment, but should not be considered unless an absolutely bare boned
 * threading implementation is required as a fallback. Consider, though, that features such as thread naming
 * and thread affinity require platform or pthread functionality.
 *
 * Macros:
 *
 * THREAD_FUNC_DECL(FUNC)  Thread function declaration macro. Use it in
 *                         forward declarations.
 * THREAD_FUNC_DEFN(FUNC)  Thread function definition macro. Use it in
 *                         front of the function's body (implementation).
 * THREAD_FUNC_RETURN(VAL) Thread function return value. Notably, this is used as:
 *
 *                             return THREAD_FUNC_RETURN(val);
 *
 *                         pthreads returns a (void *) and the macro handles the casting.
 *
 * Types:
 *
 * sim_thread_fn           Wrapper type for a thread function pointer
 * sim_thread_exit_t       Wrapper type for a thread's exit value
 * sim_thread_t            Wrapper type for a thread identifier (TID)
 * sim_cond_t              Wrapper type for condition variables.
 * sim_mutex_t             Wrapper type for mutexes
 */

#if !defined(SIM_THREADS_H)

#    include <stdio.h>

#    include "sim_platform.h"

#    if defined(HAVE_PTHREADS)
#        include <pthread.h>

#        define THREAD_FUNC_DECL(FUNC) void *FUNC(void *arg)
#        define THREAD_FUNC_DEFN(FUNC) void *FUNC(void *arg)
#        define THREAD_FUNC_RETURN(VAL) ((void *)VAL)

typedef void *(*sim_thread_fn)(void *arg);
typedef void *sim_thread_exit_t;
typedef pthread_t sim_thread_t;
typedef pthread_cond_t sim_cond_t;
typedef pthread_mutex_t sim_mutex_t;
#    else
#        error "No standard threads or pthreads?"
#    endif

static inline int sim_thread_equal(sim_thread_t left, sim_thread_t right)
{
#    if defined(HAVE_PTHREADS)
    return pthread_equal(left, right);
#    endif
}

static inline sim_thread_t sim_thread_self()
{
#    if defined(HAVE_PTHREADS)
    return pthread_self();
#    endif
}

static inline void sim_thread_yield(void)
{
#    if defined(_WIN32) || defined(_WIN64)
    SwitchToThread();
#    elif defined(HAVE_PTHREADS)
    sched_yield();
#    endif
}

static inline int sim_thread_join(sim_thread_t thread_id, sim_thread_exit_t *exit_val)
{
#    if defined(HAVE_PTHREADS)
    return pthread_join(thread_id, exit_val);
#    endif
}

static inline void sim_thread_exit(sim_thread_exit_t exitval)
{
#    if defined(HAVE_PTHREADS)
    pthread_exit(exitval);
#    endif
}

static inline int sim_cond_init(sim_cond_t *cond)
{
#    if defined(HAVE_PTHREADS)
    return pthread_cond_init(cond, NULL);
#    endif
}

static inline void sim_cond_destroy(sim_cond_t *cond)
{
#    if defined(HAVE_PTHREADS)
    pthread_cond_destroy(cond);
#    endif
}

static inline int sim_cond_signal(sim_cond_t *cond)
{
#    if defined(HAVE_PTHREADS)
    return pthread_cond_signal(cond);
#    endif
}

static inline int sim_cond_broadcast(sim_cond_t *cond)
{
#    if defined(HAVE_PTHREADS)
    return pthread_cond_broadcast(cond);
#    endif
}

static inline int sim_cond_wait(sim_cond_t *cond, sim_mutex_t *mtx)
{
#    if defined(HAVE_PTHREADS)
    return pthread_cond_wait(cond, mtx);
#    endif
}

static inline int sim_cond_timedwait(sim_cond_t *cond, sim_mutex_t *mtx, const struct timespec *tmo)
{
#    if defined(HAVE_PTHREADS)
    return pthread_cond_timedwait(cond, mtx, tmo);
#    endif
}

static inline int sim_mutex_init(sim_mutex_t *mtx)
{
#    if defined(HAVE_PTHREADS)
    return pthread_mutex_init(mtx, NULL);
#    endif
}

static inline int sim_mutex_recursive(sim_mutex_t *mtx)
{
#    if defined(HAVE_PTHREADS)
    pthread_mutexattr_t recursive;
    int retval;

    pthread_mutexattr_init(&recursive);
    pthread_mutexattr_settype(&recursive, PTHREAD_MUTEX_RECURSIVE);
    retval = pthread_mutex_init(mtx, &recursive);
    pthread_mutexattr_destroy(&recursive);
    return retval;
#    endif
}

static inline void sim_mutex_lock(sim_mutex_t *mtx)
{
#    if defined(HAVE_PTHREADS)
    pthread_mutex_lock(mtx);
#    endif
}

static inline void sim_mutex_unlock(sim_mutex_t *mtx)
{
#    if defined(HAVE_PTHREADS)
    pthread_mutex_unlock(mtx);
#    endif
}

static inline void sim_mutex_destroy(sim_mutex_t *mtx)
{
#    if defined(HAVE_PTHREADS)
    pthread_mutex_destroy(mtx);
#    endif
}

/*=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=
 * Extern interface function declarations:
 *=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=*/

extern int sim_thread_create(sim_thread_t *thread_id, sim_thread_fn func, void *arg);

#    if !defined(THREAD_NAME_MAX)
#        define THREAD_NAME_MAX 64
#    endif

extern void sim_set_thread_name(const char *);

/*=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=
 * Thread affinity:
 *=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=*/

#    define SIM_MAX_CPUS 64

typedef struct {
    uint64_t mask;
} sim_cpu_set_t;

static inline void sim_cpu_set_zero(sim_cpu_set_t *s)
{
    s->mask = 0;
}

static inline void sim_cpu_set_add(sim_cpu_set_t *s, int cpu)
{
    if (cpu >= 0 && cpu < SIM_MAX_CPUS)
        s->mask |= ((uint64_t)1 << cpu);
}

static inline int sim_cpu_set_empty(const sim_cpu_set_t *s)
{
    return s->mask == 0;
}

/* Lower-level CPU affinity functions */
extern int sim_os_get_cpu_count(void);
extern t_stat sim_os_get_process_affinity(sim_cpu_set_t *set);
extern t_stat sim_os_set_thread_affinity(const sim_cpu_set_t *set);
extern t_stat sim_os_get_cpu_partition(sim_cpu_set_t *main_set, sim_cpu_set_t *io_set, sim_cpu_set_t *sdl_set);

/* Claim `cpu` for this process's instruction loop, across processes: the
 * first process to ask wins and holds the claim until it exits (the OS drops
 * it even if the process dies). Returns false if another process (or an
 * earlier claim by this one) holds it. Fails open: if the claim cannot be
 * made at all, the CPU is reported as available. On POSIX the claim is a
 * locked file in $XDG_RUNTIME_DIR or the private directory /tmp/zimh-<uid>,
 * so only one user's processes see each other's claims. The process
 * partition makes claims only where threads can really be pinned. */
extern bool sim_os_claim_cpu(int cpu);

/* Callback for sim_cpu_partition_choose: try to claim `cpu`. */
typedef bool (*sim_cpu_claim_fn)(int cpu, void *ctx);

/* The most CPUs the I/O threads are given. They mostly wait for I/O, so a few
 * serve them all, and the rest are left to the instruction loops of other
 * simulators and the host. */
#    define SIM_IO_CPUS_MAX 4

/* Divide the `allowed` CPUs between the instruction loop (main), the I/O
 * threads and, if `with_sdl`, the SDL thread. The main CPU is the first one
 * that `claim` accepts, trying the allowed CPUs in order from the `start`th
 * (so simulators started together spread out instead of all taking the
 * lowest). The SDL thread gets the lowest other CPU (or shares the main one if
 * there are only two). The I/O threads get up to SIM_IO_CPUS_MAX of the CPUs
 * that follow the main one in that order, never the main or SDL ones, unless
 * the main CPU is the only one. If every CPU is already claimed there is
 * nothing to be dedicated, and all three sets are the whole allowed set.
 * Unused sets are left empty. */
extern void sim_cpu_partition_choose(const sim_cpu_set_t *allowed, unsigned start, bool with_sdl,
                                     sim_cpu_claim_fn claim, void *ctx, sim_cpu_set_t *main_set,
                                     sim_cpu_set_t *io_set, sim_cpu_set_t *sdl_set);

/* Can this host pin a thread to CPUs? Where it cannot (macOS only hints), the
 * partition makes no claims and the sets are advisory. */
extern bool sim_os_can_pin_threads(void);

/* Write `set` to `buf` as a CPU list: "none", "2", "0-3,6". The result is always
 * terminated, truncated if it does not fit. Returns its length. */
extern size_t sim_cpu_set_format(const sim_cpu_set_t *set, char *buf, size_t size);

/* Print the CPU affinity for SHOW VERSION: the host's CPUs, whether threads can
 * be pinned, and the CPUs chosen for the main thread, the I/O threads and (if
 * any) the SDL thread. Each line starts with a newline and eight spaces and
 * the last has no newline, as the other SHOW VERSION lines. These are the
 * assigned CPUs, not a readback from the OS. */
extern void sim_fprint_cpu_affinity(FILE *st);

/* The same, for the given values. sim_fprint_cpu_affinity passes it the host's. */
extern void sim_fprint_cpu_partition(FILE *st, int cpu_count, bool can_pin, const sim_cpu_set_t *allowed,
                                     const sim_cpu_set_t *main_set, const sim_cpu_set_t *io_set,
                                     const sim_cpu_set_t *sdl_set);

/* The calling thread's stack size in bytes (on Windows, its reservation).
 * Returns false, leaving *size alone, where the host cannot tell. */
extern bool sim_os_thread_stack_size(size_t *size);

/* Print the calling thread's stack size for SHOW VERSION, as one line that
 * starts with a newline and eight spaces. */
extern void sim_fprint_thread_stack(FILE *st);

/* Upper-level CPU affinity functions */
extern void sim_set_io_thread_affinity(void);
extern void sim_set_main_thread_affinity(void);
extern void sim_set_sdl_thread_affinity(void);

#    define SIM_THREADS_H
#endif
