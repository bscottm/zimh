// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#if !defined(SIMEVENTS_SIM_WALLCLOCK_H)
#    define SIMEVENTS_SIM_WALLCLOCK_H

#    include "sim_defs.h"
#    include "sim_atomic.h"

typedef struct sim_event_heap {
    sim_atomic_value_t in_use;  /* In-use (emulated mutex) flag */
    size_t last;                /* Last heap element */
    size_t capacity;            /* Total heap capacity */
    SIM_UNIT_EVENT events[];    /* The actual events (flexible array) */
} SIM_EVENT_HEAP;

/* Wallclock queue initialization. */
void sim_wallclock_init();

/* Wallclock queue shutdown */
void sim_wallclock_shutdown();

/* Show the queues. Note: Can be called if SIM_ASYNCH_CLOCKS isn't defined. */
void sim_show_wallclock_queue(FILE *st, DEVICE *dptr, UNIT *uptr);

/* Start the wallclock thread */
void sim_start_wallclock_thread_start();

/* Schedule (enqueue) a wallclock UNIT event. */
t_stat sim_wallclock_schedule(double usec_delay);

/* Create a new simulator event heap with a given capacity. The capacity is the number of total events, which
   corresponds to the device's number of units */
SIM_EVENT_HEAP *sim_event_heap(size_t capacity);

/* Dispose of the event heap. */
void sim_dispose_event_heap(SIM_EVENT_HEAP *h);
#endif
