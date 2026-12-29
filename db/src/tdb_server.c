/* SPDX-License-Identifier: MIT */
/* tdb_server.c - a database for many threads: its own thread and a queue of transactions (RFC-0074 section 7).
 *
 * One mutex guards everything here but the database, which only the thread touches while the server runs.
 * Tickets are a fixed array: a request needs one from its acceptance until it is done and its ticket
 * was released, so submitting allocates nothing. */

#include "proven_internal_tdb.h"
#include "proven/tdb_server.h"
#include "proven/thread.h"

typedef enum { T_FREE, T_WAITING, T_RUNNING, T_DONE } state_t;

struct proven_tdb_ticket {
    proven_tdb_server_t  *srv;
    proven_tdb_ticket_t  *next, *prev; /* the queue; `next` alone in the free list */
    proven_tdb_request_t  req;
    proven_err_t          answer;
    state_t               state;
    bool                  held; /* the caller has it */
    proven_cond_t         done;
};

struct proven_tdb_server {
    proven_tdb_t        *db;
    proven_allocator_t   alloc;
    proven_thread_t      thread;
    proven_mutex_t       m;
    proven_cond_t        work, room, stopped;
    proven_tdb_ticket_t *first, *last, *free;
    proven_size_t        count;
    bool                 stopping, joining, joined;
    proven_tdb_ticket_t  tickets[];
};

/* Which server's thread this is. */
static _Thread_local const proven_tdb_server_t *t_server;

bool proven_tdb_internal_is_owner(const proven_tdb_t *db) {
    return atomic_load_explicit(&db->owner, memory_order_acquire) == (const void *)t_server;
}

static void enqueue(proven_tdb_server_t *s, proven_tdb_ticket_t *k) {
    k->next = NULL;
    k->prev = s->last;
    if (s->last) s->last->next = k;
    else s->first = k;
    s->last = k;
}

static void dequeue(proven_tdb_server_t *s, proven_tdb_ticket_t *k) {
    if (k->prev) k->prev->next = k->next;
    else s->first = k->next;
    if (k->next) k->next->prev = k->prev;
    else s->last = k->prev;
}

static void give_back(proven_tdb_server_t *s, proven_tdb_ticket_t *k) {
    k->state = T_FREE;
    k->next = s->free;
    s->free = k;
    proven_cond_signal(&s->room);
}

static void finish(proven_tdb_server_t *s, proven_tdb_ticket_t *k, proven_err_t answer) {
    k->answer = answer;
    k->state = T_DONE;
    if (k->held) proven_cond_broadcast(&k->done);
    else give_back(s, k);
}

static void serve(void *ctx) {
    proven_tdb_server_t *s = ctx;
    t_server = s;
    proven_mutex_lock(&s->m);
    for (;;) {
        proven_tdb_ticket_t *k = s->first;
        if (!k) {
            if (s->stopping) break;
            proven_cond_wait(&s->work, &s->m);
            continue;
        }
        dequeue(s, k);
        k->state = T_RUNNING;
        const proven_tdb_request_t r = k->req;
        proven_mutex_unlock(&s->m);
        const proven_err_t answer = proven_tdb_run(s->db, r.fn, r.ctx, r.mode);
        if (r.on_done) r.on_done(r.ctx, answer);
        proven_mutex_lock(&s->m);
        finish(s, k, answer);
    }
    proven_mutex_unlock(&s->m);
}

static void free_all(proven_tdb_server_t *s, proven_size_t conds, int made) {
    for (proven_size_t i = 0; i < conds; ++i) proven_cond_destroy(&s->tickets[i].done);
    if (made > 3) proven_cond_destroy(&s->stopped);
    if (made > 2) proven_cond_destroy(&s->room);
    if (made > 1) proven_cond_destroy(&s->work);
    if (made > 0) proven_mutex_destroy(&s->m);
    const proven_allocator_t alloc = s->alloc;
    alloc.free_fn(alloc.ctx, s);
}

proven_err_t proven_tdb_server_start(proven_tdb_t *db, const proven_tdb_server_options_t *options, proven_tdb_server_t **out) {
    if (!out) return PROVEN_ERR_INVALID_ARG;
    *out = NULL;
    const proven_size_t n = options && options->requests ? options->requests : 64;
    if (!db || n > PROVEN_TDB_SERVER_MAX_REQUESTS) return PROVEN_ERR_INVALID_ARG;
    if (atomic_load_explicit(&db->owner, memory_order_acquire) || db->txn.active) return PROVEN_ERR_INVALID_STATE;
    const proven_allocator_t alloc = db->alloc;
    proven_result_mem_mut_t r = alloc.alloc_fn(alloc.ctx, sizeof(proven_tdb_server_t) + n * sizeof(proven_tdb_ticket_t), alignof(proven_tdb_server_t));
    if (!PROVEN_IS_OK(r.err)) return r.err;
    proven_tdb_server_t *s = (proven_tdb_server_t *)(void *)r.value.ptr;
    *s = (proven_tdb_server_t){ .db = db, .alloc = alloc, .count = n };
    int made = 0;
    proven_size_t conds = 0;
    proven_err_t e = proven_mutex_init(&s->m);
    proven_cond_t *const own[] = { &s->work, &s->room, &s->stopped };
    for (int i = 0; PROVEN_IS_OK(e); ++i) {
        made++;
        if (i == 3) break;
        e = proven_cond_init(own[i]);
    }
    for (; PROVEN_IS_OK(e) && conds < n; ++conds) {
        proven_tdb_ticket_t *k = &s->tickets[conds];
        *k = (proven_tdb_ticket_t){ .srv = s, .next = s->free };
        e = proven_cond_init(&k->done);
        if (!PROVEN_IS_OK(e)) break;
        s->free = k;
    }
    if (PROVEN_IS_OK(e)) {
        atomic_store_explicit(&db->owner, (const void *)s, memory_order_release);
        const proven_thread_options_t o = { .stack_bytes = options ? options->stack_bytes : 0, .name = "proven_tdb" };
        e = proven_thread_create(&s->thread, &o, serve, s);
        if (!PROVEN_IS_OK(e)) atomic_store_explicit(&db->owner, NULL, memory_order_release);
    }
    if (PROVEN_IS_OK(e)) *out = s;
    else free_all(s, conds, made);
    return e;
}

proven_err_t proven_tdb_server_stop(proven_tdb_server_t *s) {
    if (!s) return PROVEN_ERR_INVALID_ARG;
    if (t_server == s) return PROVEN_ERR_INVALID_STATE;
    proven_mutex_lock(&s->m);
    s->stopping = true;
    proven_cond_broadcast(&s->work);
    proven_cond_broadcast(&s->room);
    if (s->joining) {
        while (!s->joined) proven_cond_wait(&s->stopped, &s->m);
        proven_mutex_unlock(&s->m);
        return PROVEN_OK;
    }
    s->joining = true;
    proven_mutex_unlock(&s->m);
    const proven_err_t e = proven_thread_join(&s->thread);
    atomic_store_explicit(&s->db->owner, NULL, memory_order_release);
    proven_mutex_lock(&s->m);
    s->joined = true;
    proven_cond_broadcast(&s->stopped);
    proven_mutex_unlock(&s->m);
    return e;
}

proven_err_t proven_tdb_server_destroy(proven_tdb_server_t *s) {
    if (!s) return PROVEN_OK;
    const proven_err_t e = proven_tdb_server_stop(s);
    if (PROVEN_IS_OK(e)) free_all(s, s->count, 4);
    return e;
}

proven_err_t proven_tdb_submit(proven_tdb_server_t *s, const proven_tdb_request_t *r, proven_tdb_ticket_t **ticket) {
    if (ticket) *ticket = NULL;
    if (!s || !r || !r->fn || (r->mode != PROVEN_TDB_READ && r->mode != PROVEN_TDB_WRITE)) return PROVEN_ERR_INVALID_ARG;
    if (t_server == s) return PROVEN_ERR_INVALID_STATE;
    proven_mutex_lock(&s->m);
    while (!s->stopping && !s->free && r->wait) proven_cond_wait(&s->room, &s->m);
    proven_err_t e = PROVEN_OK;
    if (s->stopping) e = PROVEN_ERR_CANCELLED;
    else if (!s->free) e = PROVEN_ERR_BUSY;
    else {
        proven_tdb_ticket_t *k = s->free;
        s->free = k->next;
        k->req = *r;
        k->state = T_WAITING;
        k->held = ticket != NULL;
        enqueue(s, k);
        if (ticket) *ticket = k;
        proven_cond_signal(&s->work);
    }
    proven_mutex_unlock(&s->m);
    return e;
}

proven_err_t proven_tdb_wait(proven_tdb_ticket_t *k, proven_time_t deadline, proven_err_t *answer) {
    if (!k) return PROVEN_ERR_INVALID_ARG;
    proven_tdb_server_t *s = k->srv;
    if (t_server == s) return PROVEN_ERR_INVALID_STATE;
    proven_mutex_lock(&s->m);
    bool late = false;
    while (k->state != T_DONE && !late) {
        if (deadline == PROVEN_TDB_NO_DEADLINE) proven_cond_wait(&k->done, &s->m);
        else late = !proven_cond_wait_until(&k->done, &s->m, deadline);
    }
    const bool done = k->state == T_DONE; /* also when both came at once */
    if (done && answer) *answer = k->answer;
    proven_mutex_unlock(&s->m);
    return done ? PROVEN_OK : PROVEN_ERR_TIMEOUT;
}

bool proven_tdb_done(proven_tdb_ticket_t *k) {
    if (!k) return false;
    proven_mutex_lock(&k->srv->m);
    const bool done = k->state == T_DONE;
    proven_mutex_unlock(&k->srv->m);
    return done;
}

proven_err_t proven_tdb_cancel(proven_tdb_ticket_t *k, proven_err_t *answer) {
    if (!k) return PROVEN_ERR_INVALID_ARG;
    proven_tdb_server_t *s = k->srv;
    if (t_server == s) return PROVEN_ERR_INVALID_STATE;
    proven_mutex_lock(&s->m);
    if (k->state == T_WAITING) {
        dequeue(s, k);
        finish(s, k, PROVEN_ERR_CANCELLED);
    }
    while (k->state != T_DONE) proven_cond_wait(&k->done, &s->m);
    if (answer) *answer = k->answer;
    proven_mutex_unlock(&s->m);
    return PROVEN_OK;
}

void proven_tdb_ticket_release(proven_tdb_ticket_t *k) {
    if (!k) return;
    proven_tdb_server_t *s = k->srv;
    proven_mutex_lock(&s->m);
    k->held = false;
    if (k->state == T_DONE) give_back(s, k);
    proven_mutex_unlock(&s->m);
}

proven_err_t proven_tdb_server_run(proven_tdb_server_t *s, proven_tdb_fn_t fn, void *ctx, proven_tdb_mode_t mode) {
    proven_tdb_ticket_t *k;
    proven_err_t answer = PROVEN_OK;
    proven_err_t e = proven_tdb_submit(s, &(proven_tdb_request_t){ .fn = fn, .ctx = ctx, .mode = mode, .wait = true }, &k);
    if (!PROVEN_IS_OK(e)) return e;
    e = proven_tdb_wait(k, PROVEN_TDB_NO_DEADLINE, &answer);
    proven_tdb_ticket_release(k);
    return PROVEN_IS_OK(e) ? answer : e;
}
