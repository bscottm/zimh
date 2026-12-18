// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/* Ethernet packet reader thread with state machine control flow */

#if !defined(USE_READER_THREAD)
#    error "eth_threads.c MUST BE compiled with USE_READER_THREAD defined."
#endif

#include "sim_ether.h"
#include "sim_sock.h"
#include "sim_threads.h"
#include "poll_compat.h"
#include "simevents/sim_events.h"

#include "sim_ether_internal.h"
#include "simnetwork/eth_threads.h"
#include "simnetwork/eth_dispatch.h"

// Default socket read timeout. Note: This can be made longer, which only
// affects how quickly the reader thread exits.
enum {
    ETH_READER_POLL_TMO = 250 /* ms */
};

#if SIM_USE_POLL
#    define POLL_NORMAL_EVENTS (POLLIN)
#    if !defined(_WIN32) && !defined(_WIN64)
#        define POLL_EXTRA_EVENTS (POLLPRI | POLLERR | POLLHUP)
#    else
#        define POLL_EXTRA_EVENTS 0 // Windows rejects POLLPRI, POLLERR, POLLHUP.
#    endif
#endif

/*============================================================================*/
/*                 select()/poll() on a single socket                         */
/*============================================================================*/

static inline int wait_one_socket(SOCKET socket_fd, long timeout_ms)
{
#if SIM_USE_SELECT
    fd_set setl;
    struct timeval timeout;

    FD_ZERO(&setl);
    FD_SET(socket_fd, &setl);
    timeout.tv_sec = 0;
    timeout.tv_usec = timeout_ms * 1000;
    return select(socket_fd + 1, &setl, NULL, NULL, &timeout);
#else
    sim_pollfd_t fds = {.fd = socket_fd, .events = POLL_NORMAL_EVENTS | POLL_EXTRA_EVENTS, .revents = 0};
    return poll(&fds, 1, (sim_polltmo_t)timeout_ms);
#endif
}

/*============================================================================*/
/*                    STATE HANDLER IMPLEMENTATIONS                           */
/*============================================================================*/

static eth_reader_status_t eth_reader_init(ETH_DEV *dev)
{
    sim_set_io_thread_affinity();

    char reader_name[THREAD_NAME_MAX];

    sim_debug(dev->dbit, dev->dptr, "Reader Thread Starting\n");
    if (dev->dptr->name != NULL)
        snprintf(reader_name, sizeof(reader_name), "%s reader", dev->dptr->name);
    else
        snprintf(reader_name, sizeof(reader_name), "r: %s", dev->name);
    sim_set_thread_name(reader_name);

    /* Signal that reader thread is ready */
    sim_mutex_lock(&dev->startup_lock);
    dev->threads_ready++;
    sim_cond_signal(&dev->startup_cond);
    sim_mutex_unlock(&dev->startup_lock);

    return ETH_READER_RUNNING;
}

/*============================================================================*/
/*                    SELECT/WAIT DISPATCH TABLE                              */
/*============================================================================*/

/* Forward declarations of API-specific wait handlers */

/* PCAP wait implementation */
int eth_wait_pcap(eth_backend_t *backend, ETH_DEV *dev, int timeout_ms)
{
    (void) dev;
#if defined(_WIN32)
    /* Windows: Use event-based waiting */
    return (WAIT_OBJECT_0 == WaitForSingleObject(pcap_getevent(backend->state.pcap), timeout_ms) ? 1 : 0);
#else
    return wait_one_socket(pcap_get_selectable_fd(backend->state.pcap), timeout_ms);
#endif
}

/* TAP wait implementation */
int eth_wait_tap(eth_backend_t *backend, ETH_DEV *dev, int timeout_ms)
{
    (void)backend;

#if defined(HAVE_TAP_NETWORK)
    return wait_one_socket(dev->fd_handle, timeout_ms);
#else
    return 1;
#endif
}

/* VDE wait implementation */
int eth_wait_vde(eth_backend_t *backend, ETH_DEV *dev, int timeout_ms)
{
    (void) dev;

#if defined(HAVE_VDE_NETWORK)
    return wait_one_socket(vde_datafd(backend->state.vde), timeout_ms);
#else
    return 1;
#endif
}

/* UDP wait implementation */
int eth_wait_udp(eth_backend_t *backend, ETH_DEV *dev, int timeout_ms)
{
    (void) backend;
    return wait_one_socket(dev->fd_handle, timeout_ms);
}

/* NAT (SLiRP) wait implementation */
int eth_wait_nat(eth_backend_t *backend, ETH_DEV *dev, int timeout_ms)
{
    (void)dev;
#ifdef HAVE_SLIRP_NETWORK
    return sim_slirp_select(backend->state.slirp, timeout_ms);
#else
    return 1;
#endif
}

/* Test API wait implementation */
int eth_wait_test(eth_backend_t *backend, ETH_DEV *dev, int timeout_ms)
{
    /* Test API doesn't wait, always return immediately */
    (void)backend;
    (void)dev;
    (void)timeout_ms;
    return 1;
}

/* None API wait implementation */
int eth_wait_none(eth_backend_t *backend, ETH_DEV *dev, int timeout_ms)
{
    /* No API configured, return immediately */
    (void)backend;
    (void)dev;
    (void)timeout_ms;
    return 1;
}

static bool eth_reader_error_handler(ETH_DEV *dev)
{
    ++dev->receive_packet_errors;
    _eth_error(dev, "_eth_reader");

    /* Attempt to recover if device still attached */

    if (dev->backend.eth_api == ETH_API_PCAP) {
#if defined(HAVE_PCAP_NETWORK)
        if (dev->backend.state.pcap != NULL) {
            return true; /* Retry */
        }
        /* Fall through... */
#endif
    } else {
        /* Not PCAP, retry if socket still valid. */
        /* FIXME: VDE, which doesn't use a socket? */
        if (dev->fd_handle != INVALID_SOCKET) {
            return true;
        }

        /* Fall through... */
    }

    return false; /* Unrecoverable */
}

/*============================================================================*/
/*                    READER THREAD ENTRY POINT                               */
/*============================================================================*/

THREAD_FUNC_DEFN(_eth_reader)
{
    ETH_DEV *dev = (ETH_DEV *)arg;

    /* Starting up... */
    sim_atomic_put(&dev->reader_status, ETH_READER_INIT);

    int start_status = eth_reader_init(dev);

    if (start_status != ETH_READER_RUNNING) {
        goto error_out;
    }

    sim_atomic_put(&dev->reader_status, start_status);
    while ((eth_reader_status_t)sim_atomic_get(&dev->reader_status) == ETH_READER_RUNNING) {
        /* Dispatch to API-specific wait handler */
        eth_backend_t *backend = &dev->backend;
        int status = backend->packet_wait(backend, dev, ETH_READER_POLL_TMO);

        /* Packet available? */
        if (status > 0) {
            /* Have backend deliver it. */
            status = backend->packet_read(backend, dev);
        }

        /* If async I/O is enabled and queue has data, schedule a DEVICE/UNIT poll.
         *
         * Note: libslirp is notorious for putting packets on the read queue even if no packets are
         * actually read from an active socket. Hence the "status >= 0" check, which will succeed and the
         * check for a non-empty read queue. */
        if (status >= 0 && dev->asynch_io && !sim_tailq_empty(dev->read_queue)) {
            sim_debug(dev->dbit, dev->dptr, "Queueing automatic poll\n");
            sim_activate_abs(dev->dptr->units, dev->asynch_io_latency);
        } else if (status < 0 && errno != EINTR && !eth_reader_error_handler(dev)) {
            /* Handle select errors */
            goto error_out;
        }
    }

    sim_atomic_put(&dev->reader_status, (sim_atomic_type_t)ETH_READER_SHUTDOWN);
    return THREAD_FUNC_RETURN(0);

error_out:
    sim_atomic_put(&dev->reader_status, (sim_atomic_type_t)ETH_READER_ERROR);
    return THREAD_FUNC_RETURN(1);
}

/*============================================================================*/
/*                     WRITER THREAD SUPPORT FUNCTIONS                        */
/*============================================================================*/

static int eth_writer_init(ETH_DEV *dev)
{
    sim_set_io_thread_affinity();

    char writer_name[THREAD_NAME_MAX];

    sim_debug(dev->dbit, dev->dptr, "Writer Thread Starting\n");
    if (dev->dptr->name != NULL)
        snprintf(writer_name, sizeof(writer_name), "%s writer", dev->dptr->name);
    else
        snprintf(writer_name, sizeof(writer_name), "w: %s", dev->name);
    sim_set_thread_name(writer_name);

    /* Signal that writer thread is ready */
    sim_mutex_lock(&dev->startup_lock);
    dev->threads_ready++;
    sim_cond_signal(&dev->startup_cond);
    sim_mutex_unlock(&dev->startup_lock);

    return ETH_WRITER_RUNNING;
}

/*============================================================================*/
/*                    WRITER THREAD ENTRY POINT                               */
/*============================================================================*/

THREAD_FUNC_DEFN(_eth_writer)
{
    ETH_DEV *dev = (ETH_DEV *)arg;
    eth_backend_t *backend = &dev->backend;
    ETH_WRITE_REQUEST *local_freelist = NULL; /* Local accumulator for freed buffers */

    sim_atomic_put(&dev->writer_status, (sim_atomic_type_t)ETH_WRITER_INIT);

    int start_status = eth_writer_init(dev);

    if (start_status != ETH_WRITER_RUNNING) {
        goto error_out;
    }

    sim_atomic_put(&dev->writer_status, start_status);

    while ((eth_writer_state_t)sim_atomic_get(&dev->writer_status) == ETH_WRITER_RUNNING) {
        while (sim_tailq_empty(dev->write_requests)) {
            /* Check for shutdown before waiting */
            if ((eth_writer_state_t)sim_atomic_get(&dev->writer_status) != ETH_WRITER_RUNNING) {
                goto writer_done;
            }

            sim_mutex_lock(&dev->writer_lock);
            sim_cond_wait(&dev->writer_cond, &dev->writer_lock);
            sim_mutex_unlock(&dev->writer_lock);
        }

        /* Before write housekeeping... */
        if (backend->before_packet_write != NULL && !backend->before_packet_write(backend, dev)) {
            goto error_out;
        }

        /* Dequeue and process outbound packets: */
        ETH_WRITE_REQUEST *outbound = (ETH_WRITE_REQUEST *)sim_tailq_dequeue(dev->write_requests);

        while (outbound != NULL && (eth_writer_state_t)sim_atomic_get(&dev->writer_status) == ETH_WRITER_RUNNING) {
            /* Check if throttling is enabled */
            if (dev->throttle_delay != ETH_THROT_DISABLED_DELAY) {
                uint32_t packet_delta_time = sim_os_msec() - dev->throttle_packet_time;

                /* Update throttle history */
                dev->throttle_events <<= 1;
                dev->throttle_events += (packet_delta_time < dev->throttle_time) ? 1 : 0;

                /* Check if we need to throttle */
                if ((dev->throttle_events & dev->throttle_mask) == dev->throttle_mask) {
                    /* Sleep to throttle transmission rate */
                    sim_os_ms_sleep(dev->throttle_delay);
                    ++dev->throttle_count;
                    dev->throttle_packet_time = sim_os_msec();
                }
            }

            /* Send the outbound packet */
            dev->write_status = _eth_write(dev, &outbound->packet, NULL);

            /* Add to local freelist (no lock needed) */
            outbound->next = local_freelist;
            local_freelist = outbound;

            /* Check for more work without blocking */
            outbound = (ETH_WRITE_REQUEST *)sim_tailq_dequeue(dev->write_requests);
        }

        /* After write housekeeping... */
        if (backend->after_packet_write != NULL && !backend->after_packet_write(backend, dev)) {
            goto error_out;
        }

        /* Batch return buffers to global freelist - ONE lock for entire batch */
        if (local_freelist != NULL) {
            /* Find end of local freelist */
            ETH_WRITE_REQUEST *tail = local_freelist;
            while (tail->next != NULL) {
                tail = tail->next;
            }

            /* Prepend entire local freelist to global freelist */
            sim_mutex_lock(&dev->writer_lock);
            tail->next = dev->write_buffers;
            dev->write_buffers = local_freelist;
            sim_mutex_unlock(&dev->writer_lock);

            local_freelist = NULL;
        }
    }

writer_done:
    sim_mutex_lock(&dev->writer_lock);

    /* Return any local freelist buffers */
    if (local_freelist != NULL) {
        ETH_WRITE_REQUEST *tail = local_freelist;
        while (tail->next != NULL) {
            tail = tail->next;
        }

        tail->next = dev->write_buffers;
        dev->write_buffers = local_freelist;
    }

    /* If we exited with requests in queue, avoid leaking by putting them on free list */
    while (!sim_tailq_empty(dev->write_requests)) {
        ETH_WRITE_REQUEST *outbound = (ETH_WRITE_REQUEST *)sim_tailq_dequeue(dev->write_requests);
        outbound->next = dev->write_buffers;
        dev->write_buffers = outbound;
    }

    sim_mutex_unlock(&dev->writer_lock);

    sim_atomic_put(&dev->writer_status, (sim_atomic_type_t)ETH_WRITER_SHUTDOWN);
    sim_debug(dev->dbit, dev->dptr, "Writer Thread Exiting\n");

error_out:
    return THREAD_FUNC_RETURN(0);
}

/*============================================================================*/
/*           THREAD STARTUP - Initialize and start reader/writer threads     */
/*============================================================================*/

t_stat eth_start_threads(ETH_DEV *dev)
{
    int create_status;
    const char *thread_name = "reader";

    if (!dev) {
        return SCPE_ARG;
    }

    /* Threads are already running */
    if (dev->threading_initialized) {
        return SCPE_OK;
    }

    /* Initialize thread synchronization */
    dev->threads_ready = 0;
    dev->threading_initialized = true;

    /* Create reader thread */
    create_status = sim_thread_create(&dev->reader_thread, _eth_reader, (void *)dev);
    if (create_status == 0) {
        thread_name = "writer";
        /* Create writer thread */
        create_status = sim_thread_create(&dev->writer_thread, _eth_writer, (void *)dev);
        if (create_status == 0) {
            /* Wait for both threads to signal ready */
            sim_mutex_lock(&dev->startup_lock);
            while (dev->threads_ready < 2) {
                sim_cond_wait(&dev->startup_cond, &dev->startup_lock);
            }
            sim_mutex_unlock(&dev->startup_lock);
            return SCPE_OK;
        }
    }

    /* Thread creation failed - clean up */
    return sim_messagef(SCPE_OPENERR, "Eth: can't start %s thread: %s\n",
                        thread_name, strerror(create_status));
}

/*
 * Stop any ethernet background threads that were successfully started.  The
 * startup path can fail after creating only the reader thread, so shutdown must
 * use explicit join-ownership flags rather than assuming both threads exist.
 */
void eth_stop_threads(ETH_DEV *dev)
{
    /* Signal reader thread to shutdown by atomically setting its state */
    sim_atomic_put(&dev->reader_status, (sim_atomic_type_t)ETH_READER_SHUTDOWN);

    /* Join reader thread - will exit on next timeout (max 250ms) */
    if (dev->backend.reader_shutdown != NULL) {
        dev->backend.reader_shutdown(&dev->backend, dev);
    }

    sim_thread_join(dev->reader_thread, NULL);

    /* Wake up writer thread if it's waiting on the condition variable */
    /* Signal writer thread to shutdown by atomically setting its state */
    sim_mutex_lock(&dev->writer_lock);
    sim_atomic_put(&dev->writer_status, (sim_atomic_type_t)ETH_WRITER_SHUTDOWN);
    sim_cond_signal(&dev->writer_cond);
    sim_mutex_unlock(&dev->writer_lock);

    /* Join writer thread - will exit when it checks shutdown flag */
    if (dev->backend.writer_shutdown != NULL) {
        dev->backend.writer_shutdown(&dev->backend, dev);
    }

    sim_thread_join(dev->writer_thread, NULL);
}
