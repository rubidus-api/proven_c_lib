/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_STOP_H
#define PROVEN_STOP_H

#include "proven/types.h"
#include "proven/error.h"
#include "proven/loop.h"

/**
 * @file stop.h
 * @brief Being asked to stop - Ctrl-C, SIGTERM, a closed console - as a call on the loop's thread
 *        (RFC-0062).
 *
 * The one thing in the library that changes the process and not a value: a signal has one taker in a
 * process. It happens only between create and destroy, one watch at a time, and what was there before
 * is put back. Hosted only; `PROVEN_NO_NET` leaves it out.
 */

/** @brief What asked. */
typedef enum {
    PROVEN_STOP_INTERRUPT = 1,     /**< Ctrl-C: SIGINT; CTRL_C_EVENT */
    PROVEN_STOP_TERMINATE = 2,     /**< SIGTERM; CTRL_BREAK_EVENT */
    PROVEN_STOP_HANGUP = 4         /**< the terminal or console is going: SIGHUP; CTRL_CLOSE, _LOGOFF and _SHUTDOWN */
} proven_stop_kind_t;

/** @brief A watch. Opaque. */
typedef struct proven_stop_watch proven_stop_watch_t;

/** @brief Told on the loop's thread, once for each request; several that come before the loop turns
 *         may be told of as fewer, at least one of each kind. */
typedef void (*proven_stop_fn)(void *ctx, proven_stop_kind_t kind);

/**
 * @brief Until the watch is destroyed, the requests in `kinds` (added together) call `fn(ctx, kind)` on
 *        the loop's thread and do not end the process.
 *
 * POSIX: a signal that was ignored when the watch was made stays ignored (nohup; a shell's background
 * job). System calls the signal interrupts are restarted. A child made by fork and not exec does not
 * reach this loop with its signals.
 * Windows: after HANGUP the process ends when the watch is destroyed, or when the time Windows gives is
 * over (some five seconds): finish, then destroy it.
 *
 * Destroy it before the loop. From the loop's thread, or before it starts.
 * @return PROVEN_ERR_BUSY when there is a watch already, or one destroyed whose loop has not turned
 *         since; PROVEN_ERR_INVALID_ARG; PROVEN_ERR_IO, PROVEN_ERR_NOMEM.
 */
[[nodiscard]]
proven_err_t proven_stop_watch_create(proven_loop_t *loop, unsigned kinds, proven_stop_fn fn, void *ctx, proven_stop_watch_t **out);

/** @brief Give the signals back; `fn` is not called again. Allowed from inside `fn`. NULL is accepted. */
void proven_stop_watch_destroy(proven_stop_watch_t *watch);

#endif /* PROVEN_STOP_H */
