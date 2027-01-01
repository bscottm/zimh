# Display Atomic Widths

## Finding

The original display implementation used:

- `_Atomic uint32_t` for per-pixel stamps;
- `_Atomic uint8_t` for per-tile dirty flags.

`sim_atomic_value_t` contains `sim_atomic_type_t`, a machine-sized
`long` or `LONG`. Using it for those arrays changes their storage size:
on LP64, each element becomes eight bytes. The checked-in display
documentation describes per-tile dirty flags, not a bit-packed bitmap.

## Implementation

`sim_atomic.h` now provides fixed-width unsigned wrappers for `uint8_t`,
`uint16_t`, `uint32_t`, and `uint64_t`. Their public values and CAS
expected pointers use the corresponding unsigned fixed-width types.
It also provides `sim_atomic_size_t` for host-sized `size_t` values and
`sim_atomic_bool_t` for boolean values with one-byte storage. Size
assertions keep the wrapper representations fixed-width.

C11 atomics are used where available. GCC and Clang have an intrinsic
fallback, while MSVC uses its signed Interlocked storage types inside
the wrapper. The existing machine-word `sim_atomic_value_t` API remains
for users whose signed or machine-width semantics require it.

The display uses `sim_atomic_u32_t` for stamps and the step clock, and
`sim_atomic_u8_t` for dirty flags. `tile_dirty` remains one flag per
tile; it is not a packed bitmap. The AIO `sim_idle_wait` flag now uses
`sim_atomic_bool_t`.

Tailq indices remain on the legacy signed machine-word wrapper: its
full-queue calculation relies on signed wraparound. Replacing them with
unsigned `size_t` atomics would require a separate queue algorithm
change, not a mechanical type substitution.

## Windows capability notes

Recent Windows SDKs expose conditional 8-, 16-, and 64-bit Interlocked
variants, but availability is operation- and toolset-dependent. The
requested VS2026 configuration provides the operations used here,
including the u8 `_InterlockedCompareExchange8` CAS intrinsic. Older
MSVC toolsets may need a feature-checked packed-word or locking
fallback; they are not silently assigned a wider representation.

The wrapper keeps conversions to signed Windows storage types inside
the implementation and does not assume a universal `ULONGLONG` pointer
type.

## Open design choice

A packed dirty bitmap would reduce memory further, but it requires
atomic read-modify-write set/clear operations on shared words and
separate concurrent set/clear tests. It should be treated as a new
optimization, not inferred from the existing flag-array design.

## Validation

The new `zimh-unit-sim-atomic` test covers all four widths, the
`size_t` and boolean wrappers, layout, CAS expected-value updates,
arithmetic, bit operations, and high-bit values. The display tests cover
the wrapper migration and threaded stress behavior. The AIO tests cover
the boolean idle-wait migration. GCC C11 and GCC intrinsic standalone
checks also pass for all wrapper widths.
