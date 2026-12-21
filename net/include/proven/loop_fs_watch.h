/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_LOOP_FS_WATCH_H
#define PROVEN_LOOP_FS_WATCH_H

#if !defined(PROVEN_FREESTANDING) && !defined(PROVEN_NO_NET)

#include "proven/types.h"
#include "proven/error.h"
#include "proven/loop.h"
#include "proven/fs_watch.h"

/**
 * @file loop_fs_watch.h
 * @brief Attach a proven_fs_watch_t to a proven_loop_t (RFC-0070 P3, D-117).
 *
 * Uses the loop's native wait mechanism with no hidden threads:
 * - Linux: epoll/poll on SELECTOR backend; IORING_OP_POLL_ADD on URING backend.
 * - Windows: ReadDirectoryChangesW bound directly to the loop's I/O completion port.
 *
 * Lifecycle mirrors proven_loop_sock_t:
 * 1. Keep `slot` pinned (do not copy or move it) from attach until `closed` runs.
 * 2. In `ready`, drain events with proven_fs_watch_next until it returns PROVEN_ERR_AGAIN.
 * 3. Call proven_loop_fs_watch_close to detach; free or call proven_fs_watch_close on `watch`
 *    only inside or after `closed` (so no in-flight kernel completion touches freed memory).
 *    After `closed` runs, close the watch with proven_fs_watch_close (re-attaching a previously
 *    attached watch returns PROVEN_ERR_INVALID_STATE on Windows IOCP).
 *
 * Hosted only; omitted under PROVEN_NO_NET.
 */

/** @brief Callbacks delivered on the loop's thread for an attached directory watch. */
typedef struct proven_loop_fs_watch_fns {
    /** Events are available; call proven_fs_watch_next until PROVEN_ERR_AGAIN. */
    void (*ready)(void *ctx);
    /** Detach finished and no OS operation remains in flight; safe to close `watch` and free `slot`. */
    void (*closed)(void *ctx);
} proven_loop_fs_watch_fns_t;

#define PROVEN_LOOP_FS_WATCH_WORDS_ 20

/** @brief Opaque loop attachment slot for one proven_fs_watch_t. Zero-initialise before first use. */
typedef struct proven_loop_fs_watch {
    proven_u64 internal_[PROVEN_LOOP_FS_WATCH_WORDS_];
} proven_loop_fs_watch_t;

/**
 * @brief Attach `watch` to `loop` using `slot`.
 *
 * @return PROVEN_OK; PROVEN_ERR_INVALID_ARG if any required pointer is NULL;
 *         PROVEN_ERR_BUSY if `watch` is already attached to a loop;
 *         PROVEN_ERR_UNSUPPORTED on platforms without directory watch support; or OS error.
 */
[[nodiscard]]
proven_err_t proven_loop_fs_watch_attach(proven_loop_t *loop, proven_loop_fs_watch_t *slot,
                                         proven_fs_watch_t *watch,
                                         const proven_loop_fs_watch_fns_t *fns, void *ctx);

/**
 * @brief Begin detaching `slot` from `loop`.
 *
 * Cancels any pending OS operation; `closed` is delivered on the loop's thread once no
 * operation remains in flight. Harmless when already closing or idle.
 */
void proven_loop_fs_watch_close(proven_loop_t *loop, proven_loop_fs_watch_t *slot);

#endif /* !PROVEN_FREESTANDING && !PROVEN_NO_NET */
#endif /* PROVEN_LOOP_FS_WATCH_H */
