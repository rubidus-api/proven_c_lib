/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_TDB_SERVER_H
#define PROVEN_TDB_SERVER_H

/**
 * @file tdb_server.h
 * @brief One database for many threads: a thread that owns it and a queue of transactions (RFC-0074).
 *
 * proven_tdb_server_start gives a database (tdb.h) to a thread of its own. Any thread then hands it
 * transactions, which run there one at a time, in the order they came; only a PROVEN_TDB_READ_KEPT may go
 * ahead. A caller waits for the answer (proven_tdb_server_run), or takes a ticket and asks later, or is called back.
 *
 * - **A program with one thread does not need this**, nor one whose threads can hold a lock around
 *   proven_tdb_run. This is for a caller that must not wait for the disk (an event loop), and for one
 *   place where the order of the transactions is decided.
 * - **The database belongs to the server** from start to stop. A call on it from any other thread
 *   is PROVEN_ERR_INVALID_STATE; proven_tdb_checkpoint and proven_tdb_set_durability wait until it is stopped
 *   (the log is still folded by itself).
 * - **The answer goes through `ctx`.** The transaction runs on the server's thread, so what it finds is
 *   copied into `ctx`, with an allocator that both threads may call. A borrowed TEXT or BLOB is gone when the
 *   transaction ends. The database's own allocator is called by the server's thread alone: give it no other
 *   user while the server runs, or one that allows it (the heap's does).
 * - **With PROVEN_TDB_FULL a transaction that writes waits for the disk.** Those that write and wait one right
 *   behind another share one sync. If it fails, each of them is told PROVEN_ERR_IO and none is kept in the tables.
 * - **A PROVEN_TDB_READ_KEPT does not wait for that sync.** It is answered meanwhile, from the tables as they are
 *   on the disk, so it never shows what a loss of power could still undo. It sees every transaction that was
 *   answered before it was handed in. It may miss one that was handed in before it and has no answer yet, the same
 *   thread's too; a PROVEN_TDB_READ never does. It still waits for a `fn` that is running, while the log is folded
 *   (`checkpoint_bytes`), and behind transactions of more than about 4000 changes.
 * - **A second thread** does the syncs from the first PROVEN_TDB_READ_KEPT on. If the system gives none, these
 *   reads wait like the others.
 * - **What was accepted is run**, also after proven_tdb_server_stop was called; only proven_tdb_cancel
 *   takes a request back, before it has begun.
 *
 * Every function may be called from any thread, except where the server's own thread - a transaction or an
 * `on_done` - is refused with PROVEN_ERR_INVALID_STATE, because it would wait for itself.
 */

#include "proven/tdb.h"
#include "proven/time.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct proven_tdb_server proven_tdb_server_t;
typedef struct proven_tdb_ticket proven_tdb_ticket_t;

/** @brief As a deadline: none. (Deadlines are on proven_time_monotonic_now's clock; one that has passed asks
 *         without waiting.) */
#define PROVEN_TDB_NO_DEADLINE ((proven_time_t)0x7fffffffffffffff)

/** @brief The most requests a server can be made to hold. */
#define PROVEN_TDB_SERVER_MAX_REQUESTS 65536u

typedef struct {
    proven_size_t requests;    /**< the most accepted at once: waiting, running, or done with their ticket not
                                    released. 0 is 64; at most PROVEN_TDB_SERVER_MAX_REQUESTS (else INVALID_ARG) */
    proven_size_t stack_bytes; /**< of the thread; 0 is the system's */
} proven_tdb_server_options_t;

/**
 * @brief Start a thread that owns `db`.
 * @param options NULL for the defaults.
 * @return PROVEN_ERR_INVALID_STATE inside a transaction of `db`, or when a server has it already;
 *         PROVEN_ERR_NOMEM also when the system gives no thread. On an error `db` is the caller's as before.
 */
[[nodiscard]] proven_err_t proven_tdb_server_start(proven_tdb_t *db, const proven_tdb_server_options_t *options, proven_tdb_server_t **out);

/**
 * @brief Accept no more requests, run those accepted, and end the thread. `db` is then the caller's
 *        again. The server's object stays: answers can still be read, and a new request is PROVEN_ERR_CANCELLED.
 *        Again, or from a second thread at once: it waits for the same end, PROVEN_OK.
 */
[[nodiscard]] proven_err_t proven_tdb_server_stop(proven_tdb_server_t *srv);

/** @brief Stop, if that was not done, and free the server, its tickets with it. No other thread may be in a call
 *         on it or make one any more. NULL is PROVEN_OK. The database is not closed. */
[[nodiscard]] proven_err_t proven_tdb_server_destroy(proven_tdb_server_t *srv);

typedef struct {
    proven_tdb_fn_t   fn;   /**< the transaction, as proven_tdb_run's */
    void             *ctx;  /**< yours; for `fn` and `on_done` */
    proven_tdb_mode_t mode;
    /** When the server holds all it may: wait for room. false: PROVEN_ERR_BUSY. Room comes when tickets are
     *  released, so a thread does not wait for it while it holds tickets of its own: it might wait for ever. */
    bool              wait;
    /** Optional: called on the server's thread once the transaction is kept or undone, with its answer; never
     *  for a request that was cancelled. It comes before the request counts as done, and it holds up the next one, so
     *  it does little, and does not use the database: proven_loop_post is what an event loop puts here. */
    void (*on_done)(void *ctx, proven_err_t answer);
} proven_tdb_request_t;

/**
 * @brief Hand in a transaction. Allocates nothing.
 * @param ticket Its handle, to be released. NULL: the answer goes to `on_done` or nowhere.
 * @return PROVEN_ERR_BUSY when there is no room and `wait` is false; PROVEN_ERR_CANCELLED when the server is being
 *         stopped, also while waiting for room. On an error nothing was accepted and `ctx` is not used.
 *
 * `ctx` is used until the request is done. A caller that keeps it on its stack does not return
 * before proven_tdb_wait or proven_tdb_cancel gave the answer.
 */
[[nodiscard]] proven_err_t proven_tdb_submit(proven_tdb_server_t *srv, const proven_tdb_request_t *request, proven_tdb_ticket_t **ticket);

/** @brief Hand in a transaction, wait for room and for its end, and give back its answer: what proven_tdb_run
 *         is for a database that is not shared. PROVEN_ERR_CANCELLED: it was not run. */
[[nodiscard]] proven_err_t proven_tdb_server_run(proven_tdb_server_t *srv, proven_tdb_fn_t fn, void *ctx, proven_tdb_mode_t mode);

/**
 * @brief Wait until the request is done, or until `deadline`.
 * @param answer The transaction's answer, as proven_tdb_run would have given it. May be NULL.
 * @return PROVEN_ERR_TIMEOUT when the deadline came first: the request is still waiting or running, and `ctx` in use.
 */
[[nodiscard]] proven_err_t proven_tdb_wait(proven_tdb_ticket_t *ticket, proven_time_t deadline, proven_err_t *answer);

/** @brief Whether the request is done; never waits for the database. */
[[nodiscard]] bool proven_tdb_done(proven_tdb_ticket_t *ticket);

/**
 * @brief Take the request back if it has not begun; otherwise wait for its end. Either way the server does not touch
 *        `ctx` after this returns.
 * @param answer PROVEN_ERR_CANCELLED when it was not run, else its answer. May be NULL.
 */
[[nodiscard]] proven_err_t proven_tdb_cancel(proven_tdb_ticket_t *ticket, proven_err_t *answer);

/** @brief Give the ticket back, once; it is not to be used again. Before the request is done, too: it is still run and
 *         its answer lost. NULL is fine. */
void proven_tdb_ticket_release(proven_tdb_ticket_t *ticket);

#ifdef __cplusplus
}
#endif

#endif /* PROVEN_TDB_SERVER_H */
