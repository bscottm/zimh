// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/* Atomic get/put/add/sub/inc/dec support. Fashioned after the SDL2
 * approach to atomic variables. Uses C11 atomics, falling back to
 * compiler/platform intrinsics when necessary.
 *
 * Types:
 *
 *   sim_atomic_value_t: The wrapper structure that encapsulates the atomic
 *     value.
 *
 *   sim_atomic_type_t: The underlying (largest common) type inside
 *     the sim_atomic_value_t wrapper. `intptr_t` is a reasonable
 *     choice.
 *
 * sim_atomic_init(sim_atomic_value_t *): Initialize an atomic wrapper. The
 *   value is set to 0 and the mutex is initialized (when necessary.)
 *
 * sim_atomic_destroy(sim_atomic_value_t *p): The inverse of sim_atomic_init().
 *   The value is set to 0xcafef00d. When necessary, the mutex is destroyed.
 *
 * sim_atomic_get(sim_atomic_value_t *p): Atomically returns the
 * sim_atomic_type_t value in the wrapper. Uses SEQ_CST ordering.
 *
 * sim_atomic_get_explicit(sim_atomic_value_t *p, int order): Atomically
 * returns the value with explicit memory ordering.
 *
 * sim_atomic_put(sim_atomic_value_t *p, sim_atomic_type_t newval): Atomically
 * stores a new value in the wrapper. Uses SEQ_CST ordering.
 *
 * sim_atomic_put_explicit(sim_atomic_value_t *p, sim_atomic_type_t newval, int order):
 * Atomically stores a new value with explicit memory ordering.
 *
 * sim_atomic_add, sim_atomic_sub(sim_atomic_value_t *p, sim_atomic_type_t x):
 *   Atomically add or subtract a quantity to or from the wrapper's value.
 *   Uses SEQ_CST ordering.
 *
 * sim_atomic_inc, sim_atomic_dec(sim_atomic_value_t *p): Atomically increment or
 *   decrement the wrapper's value, returning the incremented or decremented value.
 *   Uses SEQ_CST ordering.
 *
 * sim_atomic_cas(sim_atomic_value_t *p, sim_atomic_type_t *expected,
 *                sim_atomic_type_t desired): Compare-and-swap operation.
 *   Returns non-zero (true) if the swap occurred, zero (false) otherwise.
 *   If the swap fails, *expected is updated with the current value.
 *   Uses SEQ_CST ordering.
 *
 * sim_atomic_exchange(sim_atomic_value_t *p, sim_atomic_type_t newval):
 *   Atomically exchanges the value, returning the old value.
 *   Uses SEQ_CST ordering.
 *
 * Fixed-width and host-sized wrappers:
 *   sim_atomic_u8_t, sim_atomic_u16_t, sim_atomic_u32_t, sim_atomic_u64_t:
 *     Fixed-size wrappers whose public values and expected pointers use
 *     uint8_t, uint16_t, uint32_t, and uint64_t respectively.
 *
 *   sim_atomic_size_t: A size_t-valued wrapper with the host's size_t width.
 *   sim_atomic_bool_t: A bool-valued wrapper with one-byte storage.
 *
 *   sim_atomic_uN_init/destroy, get/put, add/sub/inc/dec, cas/exchange,
 *   and the get/put/cas/exchange _explicit variants provide the corresponding
 *   operations. add/sub/inc/dec return the new value. fetch_or/fetch_and
 *   return the previous value. The size wrapper provides the integer
 *   operations; the bool wrapper provides init/destroy, get/put, cas, and
 *   exchange, including their _explicit variants. Default operations use
 *   SEQ_CST.
 *
 *   The sim_atomic_uN_storage_t typedefs are implementation details; callers
 *   should use only the wrapper types and their public value types.
 *
 * Memory Ordering Notes:
 * ----------------------
 * The default operations use sequentially consistent (SEQ_CST) ordering,
 * which provides the strongest guarantees but may have performance implications
 * on weakly-ordered architectures (ARM, PowerPC, etc.). For performance-critical
 * code where relaxed ordering is acceptable, use the _explicit variants.
 *
 * Memory order constants (when using _explicit variants):
 *   SIM_ATOMIC_RELAXED  - No synchronization or ordering constraints
 *   SIM_ATOMIC_ACQUIRE  - Prevents reordering of subsequent operations before this load
 *   SIM_ATOMIC_RELEASE  - Prevents reordering of prior operations after this store
 *   SIM_ATOMIC_ACQ_REL  - Combines ACQUIRE and RELEASE (for RMW operations)
 *   SIM_ATOMIC_SEQ_CST  - Full sequential consistency (default)
 */

#if !defined(SIM_ATOMIC_H)
#    define SIM_ATOMIC_H

#    include <stdbool.h>
#    include <stddef.h>
#    include <stdint.h>

#    if !defined(SIM_PLATFORM_H_)
#        include "sim_platform.h"
#    endif

#    if !defined(__STDC_NO_ATOMICS__) && __STDC_VERSION__ >= 201112L
/* C11 or newer compiler -- use the compiler's support for atomic types. */
#        include <stdatomic.h>
#        define HAVE_STD_ATOMIC 1
#        define SIM_ATOMIC_TYPE(X) _Atomic(X)
#    else
#        define HAVE_STD_ATOMIC 0
#        define SIM_ATOMIC_TYPE(X) X volatile

#        if (defined(_WIN32) || defined(_WIN64)) || (defined(__ATOMIC_ACQ_REL) && defined(__ATOMIC_SEQ_CST) &&         \
                                                     defined(__ATOMIC_ACQUIRE) && defined(__ATOMIC_RELEASE))
/* Atomic operations available! */
#            define HAVE_ATOMIC_PRIMS 1
#        else
#            define HAVE_ATOMIC_PRIMS 0
#        endif
#    endif

#    if !HAVE_STD_ATOMIC && !HAVE_ATOMIC_PRIMS
#        error "Neither C11 atomic types nor atomic intrinsics available on this compiler/platform."
#    endif

/* Largest common type for atomic values. */
#    if (defined(_WIN32) || defined(_WIN64))

#        if !defined(_WINDOWS_)
             /* Ensure windows.h is included. */
#            include <windows.h>
#        endif

typedef LONG sim_atomic_type_t;
#        define PRIsim_atomic "ld"
#    else
typedef long sim_atomic_type_t;
#        define PRIsim_atomic "ld"
#    endif

/* Memory ordering type and constants.
 *
 * On C11: Uses standard memory_order enum
 * On GCC/Clang: Maps to __ATOMIC_* values
 * On Windows: Defines custom enum (values ignored by Interlocked*)
 */
#    if HAVE_STD_ATOMIC
typedef memory_order sim_memory_order_t;

#        define SIM_ATOMIC_RELAXED memory_order_relaxed
#        define SIM_ATOMIC_ACQUIRE memory_order_acquire
#        define SIM_ATOMIC_RELEASE memory_order_release
#        define SIM_ATOMIC_ACQ_REL memory_order_acq_rel
#        define SIM_ATOMIC_SEQ_CST memory_order_seq_cst

#    elif defined(__ATOMIC_ACQUIRE)
typedef enum sim_memory_order_e {
    SIM_ATOMIC_RELAXED = __ATOMIC_RELAXED,
    SIM_ATOMIC_ACQUIRE = __ATOMIC_ACQUIRE,
    SIM_ATOMIC_RELEASE = __ATOMIC_RELEASE,
    SIM_ATOMIC_ACQ_REL = __ATOMIC_ACQ_REL,
    SIM_ATOMIC_SEQ_CST = __ATOMIC_SEQ_CST
} sim_memory_order_t;

#    else
/* Windows Interlocked* don't use memory order parameters,
 * but we define the enum for API consistency */
typedef enum sim_memory_order_e {
    SIM_ATOMIC_RELAXED = 0,
    SIM_ATOMIC_ACQUIRE = 1,
    SIM_ATOMIC_RELEASE = 2,
    SIM_ATOMIC_ACQ_REL = 3,
    SIM_ATOMIC_SEQ_CST = 4
} sim_memory_order_t;
#    endif

/*~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~
 * Value type and wrapper for integral (numeric) atomics:
 *~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~*/

typedef struct sim_atomic_value_s {
    SIM_ATOMIC_TYPE(sim_atomic_type_t) value;
} sim_atomic_value_t;

/*~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~
 * Initialization, destruction:
 *~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=*/

static FORCE_INLINE void sim_atomic_init(sim_atomic_value_t *p)
{
    p->value = 0;
}

static FORCE_INLINE void sim_atomic_destroy(sim_atomic_value_t *p)
{
    p->value = 0xcafef00d;
}

/*~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~
 * Primitives:
 *~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~*/

static FORCE_INLINE sim_atomic_type_t sim_atomic_get_explicit(const sim_atomic_value_t *p, sim_memory_order_t order)
{
    sim_atomic_type_t retval;

#    if HAVE_STD_ATOMIC
    retval = atomic_load_explicit(&p->value, order);
#    elif HAVE_ATOMIC_PRIMS
#        if defined(__ATOMIC_ACQUIRE) && (defined(__GNUC__) || defined(__clang__))
    __atomic_load(&p->value, &retval, order);
#        elif defined(_WIN32) || defined(_WIN64)
    /* Windows Interlocked* functions don't support explicit memory ordering.
     * InterlockedOr with 0 provides a full barrier (acts as SEQ_CST). */
    (void)order; /* Suppress unused parameter warning */
    retval = InterlockedOr((LONG volatile *)&p->value, 0);
#        endif
#    endif

    return retval;
}

static FORCE_INLINE sim_atomic_type_t sim_atomic_get(const sim_atomic_value_t *p)
{
    return sim_atomic_get_explicit(p, SIM_ATOMIC_SEQ_CST);
}

static FORCE_INLINE void sim_atomic_put_explicit(sim_atomic_value_t *p, sim_atomic_type_t newval, sim_memory_order_t order)
{
#    if HAVE_STD_ATOMIC
    atomic_store_explicit(&p->value, newval, order);
#    elif HAVE_ATOMIC_PRIMS
#        if defined(__ATOMIC_RELEASE) && (defined(__GNUC__) || defined(__clang__))
    __atomic_store(&p->value, &newval, order);
#        elif defined(_WIN32) || defined(_WIN64)
    /* InterlockedExchange provides full barrier (SEQ_CST) */
    (void)order; /* Suppress unused parameter warning */
    InterlockedExchange(&p->value, newval);
#        endif
#    endif
}

static FORCE_INLINE void sim_atomic_put(sim_atomic_value_t *p, sim_atomic_type_t newval)
{
    sim_atomic_put_explicit(p, newval, SIM_ATOMIC_SEQ_CST);
}

static FORCE_INLINE sim_atomic_type_t sim_atomic_add(sim_atomic_value_t *p, sim_atomic_type_t x)
{
    sim_atomic_type_t retval;

#    if HAVE_STD_ATOMIC
    /* atomic_fetch_add returns the old p->value value. */
    retval = atomic_fetch_add_explicit(&p->value, x, SIM_ATOMIC_SEQ_CST) + x;
#    elif HAVE_ATOMIC_PRIMS
#        if defined(__ATOMIC_SEQ_CST)
#            if (defined(__GNUC__) || defined(__clang__))
    retval = __atomic_add_fetch(&p->value, x, __ATOMIC_SEQ_CST);
#            else
#                error "sim_atomic_add: No atomic add intrinsic?"
#            endif
#        elif defined(_WIN32) || defined(_WIN64)
#            if defined(InterlockedAdd)
    retval = InterlockedAdd(&p->value, x);
#            else
    /* Older Windows InterlockedExchangeAdd, which returns the original value in p->value. */
    retval = InterlockedExchangeAdd(&p->value, x) + x;
#            endif
#        endif
#    endif

    return retval;
}

static FORCE_INLINE sim_atomic_type_t sim_atomic_sub(sim_atomic_value_t *p, sim_atomic_type_t x)
{
    sim_atomic_type_t retval;

#    if HAVE_STD_ATOMIC
    /* atomic_fetch_sub returns the old p->value value. */
    retval = atomic_fetch_sub_explicit(&p->value, x, SIM_ATOMIC_SEQ_CST) - x;
#    elif HAVE_ATOMIC_PRIMS
#        if defined(__ATOMIC_SEQ_CST)
#            if defined(__GNUC__) || defined(__clang__)
    retval = __atomic_sub_fetch(&p->value, x, __ATOMIC_SEQ_CST);
#            else
#                error "sim_atomic_sub: No atomic sub intrinsic?"
#            endif
#        elif defined(_WIN32) || defined(_WIN64)
    /* There isn't a InterlockedSub function. Revert to basic math(s). */
#            if defined(InterlockedAdd)
    retval = InterlockedAdd(&p->value, -x);
#            else
    /* Older Windows InterlockedExchangeAdd, which returns the original value in p->value. */
    retval = InterlockedExchangeAdd(&p->value, -x) - x;
#            endif
#        endif
#    endif

    return retval;
}

static FORCE_INLINE sim_atomic_type_t sim_atomic_inc(sim_atomic_value_t *p)
{
    sim_atomic_type_t retval;

#    if HAVE_STD_ATOMIC
    retval = sim_atomic_add(p, 1);
#    elif HAVE_ATOMIC_PRIMS
#        if !defined(_WIN32) && !defined(_WIN64)
    retval = sim_atomic_add(p, 1);
#        elif defined(_WIN32) || defined(_WIN64)
    retval = InterlockedIncrement(&p->value);
#        endif
#    endif

    return retval;
}

static FORCE_INLINE sim_atomic_type_t sim_atomic_dec(sim_atomic_value_t *p)
{
    sim_atomic_type_t retval;

#    if HAVE_STD_ATOMIC
    retval = sim_atomic_sub(p, 1);
#    elif HAVE_ATOMIC_PRIMS
#        if !defined(_WIN32) && !defined(_WIN64)
    retval = sim_atomic_sub(p, 1);
#        elif defined(_WIN32) || defined(_WIN64)
    retval = InterlockedDecrement(&p->value);
#        endif
#    endif

    return retval;
}

/*~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~
 * Compare-and-swap (CAS) and exchange operations:
 *~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~=~*/

/* Compare-and-swap: Atomically compares the value at p with *expected.
 * If they match, stores desired and returns non-zero (true).
 * If they don't match, stores the current value in *expected and returns zero (false).
 * Uses SEQ_CST ordering for both success and failure.
 */
static FORCE_INLINE int sim_atomic_cas(sim_atomic_value_t *p, sim_atomic_type_t *expected, sim_atomic_type_t desired)
{
    int result;

#    if HAVE_STD_ATOMIC
    result =
        atomic_compare_exchange_strong_explicit(&p->value, expected, desired, SIM_ATOMIC_SEQ_CST, SIM_ATOMIC_SEQ_CST);
#    elif HAVE_ATOMIC_PRIMS
#        if defined(__ATOMIC_SEQ_CST) && (defined(__GNUC__) || defined(__clang__))
    result = __atomic_compare_exchange(&p->value, expected, &desired, 0, /* strong CAS */
                                       __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
#        elif defined(_WIN32) || defined(_WIN64)
    {
        sim_atomic_type_t old_val = InterlockedCompareExchange(&p->value, desired, *expected);
        result = (old_val == *expected);
        if (!result) {
            *expected = old_val;
        }
    }
#        endif
#    endif

    return result;
}

/* Weak CAS variant: May spuriously fail even when values match.
 * Useful in loops where retry is acceptable. Generally faster on some architectures.
 */
static FORCE_INLINE int sim_atomic_cas_weak(sim_atomic_value_t *p, sim_atomic_type_t *expected, sim_atomic_type_t desired)
{
    int result;

#    if HAVE_STD_ATOMIC
    result =
        atomic_compare_exchange_weak_explicit(&p->value, expected, desired, SIM_ATOMIC_SEQ_CST, SIM_ATOMIC_SEQ_CST);
#    elif HAVE_ATOMIC_PRIMS
#        if defined(__ATOMIC_SEQ_CST) && (defined(__GNUC__) || defined(__clang__))
    result = __atomic_compare_exchange(&p->value, expected, &desired, 1, /* weak CAS */
                                       __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
#        elif defined(_WIN32) || defined(_WIN64)
    /* Windows doesn't have a weak CAS, so fall back to strong */
    result = sim_atomic_cas(p, expected, desired);
#        endif
#    endif

    return result;
}

/* Atomic exchange: Atomically replaces the value with newval and returns the old value.
 * Uses SEQ_CST ordering.
 */
static FORCE_INLINE sim_atomic_type_t sim_atomic_exchange(sim_atomic_value_t *p, sim_atomic_type_t newval)
{
    sim_atomic_type_t retval;

#    if HAVE_STD_ATOMIC
    retval = atomic_exchange_explicit(&p->value, newval, SIM_ATOMIC_SEQ_CST);
#    elif HAVE_ATOMIC_PRIMS
#        if defined(__ATOMIC_SEQ_CST) && (defined(__GNUC__) || defined(__clang__))
    retval = __atomic_exchange_n(&p->value, newval, __ATOMIC_SEQ_CST);
#        elif defined(_WIN32) || defined(_WIN64)
    retval = InterlockedExchange(&p->value, newval);
#        endif
#    endif

    return retval;
}

/* Fixed-width unsigned atomic wrappers.  The public API uses uintN_t
 * values while the storage type is selected for the host compiler.  This
 * keeps fixed-width objects fixed-width on LP64 and avoids exposing
 * Windows Interlocked types to users of the wrapper.
 */
#if HAVE_STD_ATOMIC
typedef uint8_t sim_atomic_u8_storage_t;
typedef uint16_t sim_atomic_u16_storage_t;
typedef uint32_t sim_atomic_u32_storage_t;
typedef uint64_t sim_atomic_u64_storage_t;
#elif defined(_MSC_VER)
typedef CHAR sim_atomic_u8_storage_t;
typedef SHORT sim_atomic_u16_storage_t;
typedef LONG sim_atomic_u32_storage_t;
typedef LONG64 sim_atomic_u64_storage_t;
#else
typedef uint8_t sim_atomic_u8_storage_t;
typedef uint16_t sim_atomic_u16_storage_t;
typedef uint32_t sim_atomic_u32_storage_t;
typedef uint64_t sim_atomic_u64_storage_t;
#endif

/* Boolean and host-sized wrappers use the corresponding fixed-width
 * storage. Public values remain bool and size_t respectively.
 */
typedef sim_atomic_u8_storage_t sim_atomic_bool_storage_t;

#if SIZE_MAX == UINT32_MAX
typedef sim_atomic_u32_storage_t sim_atomic_size_storage_t;
#elif SIZE_MAX == UINT64_MAX
typedef sim_atomic_u64_storage_t sim_atomic_size_storage_t;
#else
#    error "sim_atomic_size_t requires a 32-bit or 64-bit size_t"
#endif

typedef struct sim_atomic_u8_s {
    SIM_ATOMIC_TYPE(sim_atomic_u8_storage_t) value;
} sim_atomic_u8_t;

typedef struct sim_atomic_u16_s {
    SIM_ATOMIC_TYPE(sim_atomic_u16_storage_t) value;
} sim_atomic_u16_t;

typedef struct sim_atomic_u32_s {
    SIM_ATOMIC_TYPE(sim_atomic_u32_storage_t) value;
} sim_atomic_u32_t;

typedef struct sim_atomic_u64_s {
    SIM_ATOMIC_TYPE(sim_atomic_u64_storage_t) value;
} sim_atomic_u64_t;

typedef struct sim_atomic_bool_s {
    SIM_ATOMIC_TYPE(sim_atomic_bool_storage_t) value;
} sim_atomic_bool_t;

typedef struct sim_atomic_size_s {
    SIM_ATOMIC_TYPE(sim_atomic_size_storage_t) value;
} sim_atomic_size_t;

_Static_assert(sizeof(sim_atomic_bool_t) == sizeof(uint8_t),
               "sim_atomic_bool_t must remain one byte");
_Static_assert(sizeof(sim_atomic_size_t) == sizeof(size_t),
               "sim_atomic_size_t must match size_t");
_Static_assert(sizeof(sim_atomic_u8_t) == sizeof(uint8_t),
               "sim_atomic_u8_t must remain one byte");
_Static_assert(sizeof(sim_atomic_u16_t) == sizeof(uint16_t),
               "sim_atomic_u16_t must remain two bytes");
_Static_assert(sizeof(sim_atomic_u32_t) == sizeof(uint32_t),
               "sim_atomic_u32_t must remain four bytes");
_Static_assert(sizeof(sim_atomic_u64_t) == sizeof(uint64_t),
               "sim_atomic_u64_t must remain eight bytes");

#if defined(_MSC_VER)
#    include <intrin.h>
#endif

/* Operations used by the fixed-width function generator below.  The
 * extra operation arguments are ignored by the C11 and GCC/Clang paths.
 */
#if HAVE_STD_ATOMIC
#    define SIM_ATOMIC_FIXED_LOAD(TYPE, STORAGE, P, ORDER, RETVAL, ...)       \
        do {                                                                 \
            (RETVAL) = atomic_load_explicit(&(P)->value, (ORDER));            \
        } while (0)

#    define SIM_ATOMIC_FIXED_STORE(TYPE, STORAGE, P, VALUE, ORDER, ...)       \
        do {                                                                 \
            atomic_store_explicit(&(P)->value, (VALUE), (ORDER));             \
        } while (0)

#    define SIM_ATOMIC_FIXED_CAS(TYPE, STORAGE, P, EXPECTED, DESIRED,         \
                                 SUCCESS, FAILURE, RESULT, ...)                \
        do {                                                                 \
            *(RESULT) = atomic_compare_exchange_strong_explicit(              \
                &(P)->value, (EXPECTED), *(DESIRED), (SUCCESS), (FAILURE));    \
        } while (0)

#    define SIM_ATOMIC_FIXED_EXCHANGE(TYPE, STORAGE, P, VALUE, ORDER, ...)    \
        atomic_exchange_explicit(&(P)->value, (VALUE), (ORDER))

#elif defined(_MSC_VER)
#    define SIM_ATOMIC_FIXED_LOAD(TYPE, STORAGE, P, ORDER, RETVAL,            \
                                  EXCHANGE_OP, CAS_OP)                        \
        do {                                                                 \
            (void)(ORDER);                                                   \
            (RETVAL) = (TYPE)CAS_OP((STORAGE volatile *)&(P)->value, 0, 0);   \
        } while (0)

#    define SIM_ATOMIC_FIXED_STORE(TYPE, STORAGE, P, VALUE, ORDER,            \
                                   EXCHANGE_OP, CAS_OP)                       \
        do {                                                                 \
            (void)(ORDER);                                                   \
            (void)EXCHANGE_OP((STORAGE volatile *)&(P)->value,                \
                              (STORAGE)(VALUE));                             \
        } while (0)

#    define SIM_ATOMIC_FIXED_CAS(TYPE, STORAGE, P, EXPECTED, DESIRED,         \
                                 SUCCESS, FAILURE, RESULT, EXCHANGE_OP,       \
                                 CAS_OP)                                     \
        do {                                                                 \
            STORAGE sim_atomic_fixed_old_ =                                   \
                CAS_OP((STORAGE volatile *)&(P)->value, *(DESIRED),           \
                       *(EXPECTED));                                          \
            (void)(SUCCESS);                                                 \
            (void)(FAILURE);                                                 \
            *(RESULT) = (sim_atomic_fixed_old_ == *(EXPECTED));               \
            if (!*(RESULT))                                                  \
                *(EXPECTED) = sim_atomic_fixed_old_;                         \
        } while (0)

#    define SIM_ATOMIC_FIXED_EXCHANGE(TYPE, STORAGE, P, VALUE, ORDER,         \
                                      EXCHANGE_OP, CAS_OP)                    \
        ((void)(ORDER), (TYPE)EXCHANGE_OP(                                   \
                            (STORAGE volatile *)&(P)->value, (STORAGE)(VALUE)))

#elif defined(__GNUC__) || defined(__clang__)
#    define SIM_ATOMIC_FIXED_LOAD(TYPE, STORAGE, P, ORDER, RETVAL, ...)       \
        do {                                                                 \
            STORAGE sim_atomic_fixed_old_ = (STORAGE)0;                      \
            __atomic_load((STORAGE volatile *)&(P)->value,                   \
                          &sim_atomic_fixed_old_, (ORDER));                  \
            (RETVAL) = (TYPE)sim_atomic_fixed_old_;                          \
        } while (0)

#    define SIM_ATOMIC_FIXED_STORE(TYPE, STORAGE, P, VALUE, ORDER, ...)       \
        do {                                                                 \
            STORAGE sim_atomic_fixed_value_ = (STORAGE)(VALUE);              \
            __atomic_store(&(P)->value, &sim_atomic_fixed_value_, (ORDER));   \
        } while (0)

#    define SIM_ATOMIC_FIXED_CAS(TYPE, STORAGE, P, EXPECTED, DESIRED,         \
                                 SUCCESS, FAILURE, RESULT, ...)                \
        do {                                                                 \
            *(RESULT) = __atomic_compare_exchange(                           \
                &(P)->value, (EXPECTED), (DESIRED), 0, (SUCCESS),             \
                (FAILURE));                                                  \
        } while (0)

#    define SIM_ATOMIC_FIXED_EXCHANGE(TYPE, STORAGE, P, VALUE, ORDER, ...)    \
        __atomic_exchange_n(&(P)->value, (STORAGE)(VALUE), (ORDER))

#else
#    error "Fixed-width atomics require C11, MSVC, or GCC/Clang atomics."
#endif

/* Define one complete fixed-width API.  CAS updates *expected on failure.
 * add/sub return the new value; fetch_or/fetch_and return the old value.
 * RMW operations use CAS loops so their behavior is identical on every host,
 * including hosts where a native fetch-operation is unavailable.  Default
 * RMW operations use SEQ_CST ordering.
 */
#define SIM_ATOMIC_DEFINE_INTEGER(NAME, TYPE, STORAGE, EXCHANGE_OP, CAS_OP)         \
    static FORCE_INLINE void sim_atomic_##NAME##_init(sim_atomic_##NAME##_t *p)    \
    {                                                                          \
        p->value = (STORAGE)0;                                                 \
    }                                                                          \
    static FORCE_INLINE void sim_atomic_##NAME##_destroy(                        \
        sim_atomic_##NAME##_t *p)                                                \
    {                                                                          \
        p->value = (STORAGE)~(TYPE)0;                                          \
    }                                                                          \
    static FORCE_INLINE TYPE sim_atomic_##NAME##_get_explicit(                   \
        const sim_atomic_##NAME##_t *p, sim_memory_order_t order)                \
    {                                                                          \
        TYPE retval;                                                           \
        SIM_ATOMIC_FIXED_LOAD(TYPE, STORAGE, p, order, retval,                 \
                              EXCHANGE_OP, CAS_OP);                            \
        return retval;                                                         \
    }                                                                          \
    static FORCE_INLINE TYPE sim_atomic_##NAME##_get(                            \
        const sim_atomic_##NAME##_t *p)                                          \
    {                                                                          \
        return sim_atomic_##NAME##_get_explicit(p, SIM_ATOMIC_SEQ_CST);          \
    }                                                                          \
    static FORCE_INLINE void sim_atomic_##NAME##_put_explicit(                   \
        sim_atomic_##NAME##_t *p, TYPE newval, sim_memory_order_t order)         \
    {                                                                          \
        SIM_ATOMIC_FIXED_STORE(TYPE, STORAGE, p, newval, order,                \
                               EXCHANGE_OP, CAS_OP);                           \
    }                                                                          \
    static FORCE_INLINE void sim_atomic_##NAME##_put(                            \
        sim_atomic_##NAME##_t *p, TYPE newval)                                   \
    {                                                                          \
        sim_atomic_##NAME##_put_explicit(p, newval, SIM_ATOMIC_SEQ_CST);         \
    }                                                                          \
    static FORCE_INLINE TYPE sim_atomic_##NAME##_exchange_explicit(              \
        sim_atomic_##NAME##_t *p, TYPE newval, sim_memory_order_t order)         \
    {                                                                          \
        return (TYPE)SIM_ATOMIC_FIXED_EXCHANGE(                                \
            TYPE, STORAGE, p, newval, order, EXCHANGE_OP, CAS_OP);             \
    }                                                                          \
    static FORCE_INLINE TYPE sim_atomic_##NAME##_exchange(                       \
        sim_atomic_##NAME##_t *p, TYPE newval)                                   \
    {                                                                          \
        return sim_atomic_##NAME##_exchange_explicit(p, newval,                  \
                                                   SIM_ATOMIC_SEQ_CST);        \
    }                                                                          \
    static FORCE_INLINE int sim_atomic_##NAME##_cas_explicit(                    \
        sim_atomic_##NAME##_t *p, TYPE *expected, TYPE desired,                  \
        sim_memory_order_t success, sim_memory_order_t failure)                \
    {                                                                          \
        STORAGE expected_value = (STORAGE)*expected;                           \
        STORAGE desired_value = (STORAGE)desired;                              \
        int result;                                                            \
        SIM_ATOMIC_FIXED_CAS(TYPE, STORAGE, p, &expected_value,                \
                             &desired_value, success, failure, &result,        \
                             EXCHANGE_OP, CAS_OP);                             \
        if (!result)                                                           \
            *expected = (TYPE)expected_value;                                  \
        return result;                                                         \
    }                                                                          \
    static FORCE_INLINE int sim_atomic_##NAME##_cas(                             \
        sim_atomic_##NAME##_t *p, TYPE *expected, TYPE desired)                  \
    {                                                                          \
        return sim_atomic_##NAME##_cas_explicit(p, expected, desired,            \
                                              SIM_ATOMIC_SEQ_CST,              \
                                              SIM_ATOMIC_SEQ_CST);             \
    }                                                                          \
    static FORCE_INLINE TYPE sim_atomic_##NAME##_add(                            \
        sim_atomic_##NAME##_t *p, TYPE x)                                        \
    {                                                                          \
        TYPE current = sim_atomic_##NAME##_get(p);                               \
        for (;;) {                                                             \
            TYPE desired = (TYPE)(current + x);                                \
            if (sim_atomic_##NAME##_cas(p, &current, desired))                   \
                return desired;                                                \
        }                                                                      \
    }                                                                          \
    static FORCE_INLINE TYPE sim_atomic_##NAME##_sub(                            \
        sim_atomic_##NAME##_t *p, TYPE x)                                        \
    {                                                                          \
        TYPE current = sim_atomic_##NAME##_get(p);                               \
        for (;;) {                                                             \
            TYPE desired = (TYPE)(current - x);                                \
            if (sim_atomic_##NAME##_cas(p, &current, desired))                   \
                return desired;                                                \
        }                                                                      \
    }                                                                          \
    static FORCE_INLINE TYPE sim_atomic_##NAME##_inc(sim_atomic_##NAME##_t *p)     \
    {                                                                          \
        return sim_atomic_##NAME##_add(p, (TYPE)1);                              \
    }                                                                          \
    static FORCE_INLINE TYPE sim_atomic_##NAME##_dec(sim_atomic_##NAME##_t *p)     \
    {                                                                          \
        return sim_atomic_##NAME##_sub(p, (TYPE)1);                              \
    }                                                                          \
    static FORCE_INLINE TYPE sim_atomic_##NAME##_fetch_or(                       \
        sim_atomic_##NAME##_t *p, TYPE mask)                                     \
    {                                                                          \
        TYPE current = sim_atomic_##NAME##_get(p);                               \
        for (;;) {                                                             \
            TYPE desired = (TYPE)(current | mask);                             \
            TYPE old = current;                                                \
            if (sim_atomic_##NAME##_cas(p, &current, desired))                   \
                return old;                                                    \
        }                                                                      \
    }                                                                          \
    static FORCE_INLINE TYPE sim_atomic_##NAME##_fetch_and(                      \
        sim_atomic_##NAME##_t *p, TYPE mask)                                     \
    {                                                                          \
        TYPE current = sim_atomic_##NAME##_get(p);                               \
        for (;;) {                                                             \
            TYPE desired = (TYPE)(current & mask);                             \
            TYPE old = current;                                                \
            if (sim_atomic_##NAME##_cas(p, &current, desired))                   \
                return old;                                                    \
        }                                                                      \
    }

SIM_ATOMIC_DEFINE_INTEGER(u8, uint8_t, sim_atomic_u8_storage_t,
                          InterlockedExchange8, _InterlockedCompareExchange8)
SIM_ATOMIC_DEFINE_INTEGER(u16, uint16_t, sim_atomic_u16_storage_t,
                          InterlockedExchange16, InterlockedCompareExchange16)
SIM_ATOMIC_DEFINE_INTEGER(u32, uint32_t, sim_atomic_u32_storage_t,
                          InterlockedExchange, InterlockedCompareExchange)
SIM_ATOMIC_DEFINE_INTEGER(u64, uint64_t, sim_atomic_u64_storage_t,
                          InterlockedExchange64, InterlockedCompareExchange64)

#if defined(_MSC_VER) && !HAVE_STD_ATOMIC && !defined(_WIN64)
SIM_ATOMIC_DEFINE_INTEGER(size, size_t, sim_atomic_size_storage_t,
                          InterlockedExchange, InterlockedCompareExchange)
#else
SIM_ATOMIC_DEFINE_INTEGER(size, size_t, sim_atomic_size_storage_t,
                          InterlockedExchange64, InterlockedCompareExchange64)
#endif

static FORCE_INLINE void sim_atomic_bool_init(sim_atomic_bool_t *p)
{
    p->value = (sim_atomic_bool_storage_t)0;
}

static FORCE_INLINE void sim_atomic_bool_destroy(sim_atomic_bool_t *p)
{
    p->value = (sim_atomic_bool_storage_t)1;
}

static FORCE_INLINE bool sim_atomic_bool_get_explicit(
    const sim_atomic_bool_t *p, sim_memory_order_t order)
{
    bool retval;
    SIM_ATOMIC_FIXED_LOAD(bool, sim_atomic_bool_storage_t, p, order, retval,
                          InterlockedExchange8, _InterlockedCompareExchange8);
    return retval;
}

static FORCE_INLINE bool sim_atomic_bool_get(const sim_atomic_bool_t *p)
{
    return sim_atomic_bool_get_explicit(p, SIM_ATOMIC_SEQ_CST);
}

static FORCE_INLINE void sim_atomic_bool_put_explicit(
    sim_atomic_bool_t *p, bool newval, sim_memory_order_t order)
{
    SIM_ATOMIC_FIXED_STORE(bool, sim_atomic_bool_storage_t, p, newval, order,
                           InterlockedExchange8, _InterlockedCompareExchange8);
}

static FORCE_INLINE void sim_atomic_bool_put(sim_atomic_bool_t *p, bool newval)
{
    sim_atomic_bool_put_explicit(p, newval, SIM_ATOMIC_SEQ_CST);
}

static FORCE_INLINE bool sim_atomic_bool_exchange_explicit(
    sim_atomic_bool_t *p, bool newval, sim_memory_order_t order)
{
    return (bool)SIM_ATOMIC_FIXED_EXCHANGE(
        bool, sim_atomic_bool_storage_t, p, newval, order,
        InterlockedExchange8, _InterlockedCompareExchange8);
}

static FORCE_INLINE bool sim_atomic_bool_exchange(sim_atomic_bool_t *p,
                                                   bool newval)
{
    return sim_atomic_bool_exchange_explicit(p, newval, SIM_ATOMIC_SEQ_CST);
}

static FORCE_INLINE int sim_atomic_bool_cas_explicit(
    sim_atomic_bool_t *p, bool *expected, bool desired,
    sim_memory_order_t success, sim_memory_order_t failure)
{
    sim_atomic_bool_storage_t expected_value =
        (sim_atomic_bool_storage_t)*expected;
    sim_atomic_bool_storage_t desired_value =
        (sim_atomic_bool_storage_t)desired;
    int result;

    SIM_ATOMIC_FIXED_CAS(bool, sim_atomic_bool_storage_t, p, &expected_value,
                         &desired_value, success, failure, &result,
                         InterlockedExchange8, _InterlockedCompareExchange8);
    if (!result)
        *expected = (bool)expected_value;
    return result;
}

static FORCE_INLINE int sim_atomic_bool_cas(sim_atomic_bool_t *p,
                                             bool *expected, bool desired)
{
    return sim_atomic_bool_cas_explicit(p, expected, desired,
                                        SIM_ATOMIC_SEQ_CST,
                                        SIM_ATOMIC_SEQ_CST);
}

#undef SIM_ATOMIC_DEFINE_INTEGER
#undef SIM_ATOMIC_FIXED_LOAD
#undef SIM_ATOMIC_FIXED_STORE
#undef SIM_ATOMIC_FIXED_CAS
#undef SIM_ATOMIC_FIXED_EXCHANGE

static FORCE_INLINE void sim_memory_barrier_acquire(void)
{
    /* Prevents subsequent memory operations from being reordered before this point.
     * Used after an ACQUIRE atomic load to ensure following plain loads see the
     * synchronized state. */
#if HAVE_STD_ATOMIC
    atomic_thread_fence(memory_order_acquire);
#elif defined(__ATOMIC_ACQUIRE) && (defined(__GNUC__) || defined(__clang__))
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
#elif defined(_WIN32) || defined(_WIN64)
    /* On Windows, _ReadBarrier() provides compiler+CPU fence for acquire semantics */
    _ReadBarrier();
#else
    /* Fallback: compiler barrier only (prevents compiler reordering) */
    __asm__ __volatile__("" ::: "memory");
#endif
}

static FORCE_INLINE void sim_memory_barrier_release(void)
{
    /* Prevents prior memory operations from being reordered after this point.
     * Used before a RELEASE atomic store to ensure preceding plain stores are
     * visible before the atomic operation. */
#if HAVE_STD_ATOMIC
    atomic_thread_fence(memory_order_release);
#elif defined(__ATOMIC_RELEASE) && (defined(__GNUC__) || defined(__clang__))
    __atomic_thread_fence(__ATOMIC_RELEASE);
#elif defined(_WIN32) || defined(_WIN64)
    /* On Windows, _WriteBarrier() provides compiler+CPU fence for release semantics */
    _WriteBarrier();
#else
    /* Fallback: compiler barrier only */
    __asm__ __volatile__("" ::: "memory");
#endif
}

#endif
