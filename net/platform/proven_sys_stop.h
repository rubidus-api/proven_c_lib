/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_SYS_STOP_H
#define PROVEN_SYS_STOP_H

#include <stdbool.h>
#include <stdint.h>

/* RFC-0062: the process's stop signals, taken over and given back. One taker at a time. */

#define PROVEN_SYS_STOP_INTERRUPT 1u
#define PROVEN_SYS_STOP_TERMINATE 2u
#define PROVEN_SYS_STOP_HANGUP 4u

/* Whether a request arrives as a byte - its kind - to read from a socket (POSIX), or as a call of the
 * function from a thread of the system's (Windows). */
bool proven_sys_stop_by_socket(void);

typedef enum { PROVEN_SYS_STOP_OK = 0, PROVEN_SYS_STOP_BUSY, PROVEN_SYS_STOP_ERROR } proven_sys_stop_result_t;

/* Take `kinds`. POSIX: *socket is a new descriptor to read from, the caller's to close. Windows: fn(ctx, kind)
 * from another thread, never after proven_sys_stop_end returned; it answers whether the request was taken. */
proven_sys_stop_result_t proven_sys_stop_begin(unsigned kinds, bool (*fn)(void *ctx, unsigned kind), void *ctx, uintptr_t *socket);

/* Give back what was there before. */
void proven_sys_stop_end(void);

/* For tests: a request as the system makes it. False when the kind is not taken. */
bool proven_sys_stop_test_raise(unsigned kind);

#endif /* PROVEN_SYS_STOP_H */
