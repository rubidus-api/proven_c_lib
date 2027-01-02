/* SPDX-License-Identifier: MIT */
/* tdb_server.c - a database for many threads: its own thread and a queue of transactions (RFC-0074 section 7).
 *
 * One mutex guards everything here but the database, which only the thread touches while the server runs.
 * Tickets are a fixed array: a request needs one from its acceptance until it is done and its ticket
 * was released, so submitting allocates nothing.
 *
 * With PROVEN_TDB_FULL the transactions that write and wait one behind another are run one after another and put into one frame
 * of the log, for one sync. Their answers wait for it. Once somebody has asked for PROVEN_TDB_READ_KEPT, a second
 * thread does the sync, and meanwhile the first one answers such reads from the tables as they were
 * before that frame: proven_tdb_internal_swap hides its changes. So there are two queues; of their
 * first requests the older one is next. */

#include "proven_internal_tdb.h"
#include "proven/tdb_server.h"
#include "proven/thread.h"

/* A batch ends when its frame is this long or has this many changes. */
#define BATCH_BYTES ((proven_size_t)1 << 20)
/* Hiding changes takes about as long as making them did: with more than this, a read waits for the sync. */
#define HIDE_MAX 4096u

typedef enum { T_FREE, T_WAITING, T_RUNNING, T_DONE } state_t;

struct proven_tdb_ticket {
    proven_tdb_server_t  *srv;
    proven_tdb_ticket_t  *next, *prev; /* the queue; `next` alone in the free list */
    proven_tdb_request_t  req;
    proven_err_t          answer;
    state_t               state;
    bool                  held; /* the caller has it */
    bool                  told_by_sync; /* its answer holds only if the batch's frame is kept */
    proven_u64            number;       /* rises in the order of acceptance */
    proven_cond_t         done;
};

typedef struct { proven_tdb_ticket_t *first, *last; } queue_t;

struct proven_tdb_server {
    proven_tdb_t        *db;
    proven_allocator_t   alloc;
    proven_thread_t      thread;
    proven_mutex_t       m;
    proven_cond_t        work, room, stopped;
    queue_t              queue, kept; /* kept: the PROVEN_TDB_READ_KEPT */
    proven_tdb_ticket_t *free;
    proven_u64           numbers;
    proven_size_t        count;
    bool                 stopping, joining, joined;
    bool                 kept_asked; /* ever */
    /* the second thread; made by the first, when it first needs it */
    proven_thread_t      syncer;
    proven_cond_t        sync_go;
    bool                 has_syncer, syncing, sync_end;
    proven_err_t         sync_answer;
    proven_tdb_ticket_t  tickets[];
};

/* Which server's thread this is. */
static _Thread_local const proven_tdb_server_t *t_server;

bool proven_tdb_internal_is_owner(const proven_tdb_t *db) {
    return atomic_load_explicit(&db->owner, memory_order_acquire) == (const void *)t_server;
}

static queue_t *queue_of(proven_tdb_server_t *s, const proven_tdb_ticket_t *k) { return k->req.mode == PROVEN_TDB_READ_KEPT ? &s->kept : &s->queue; }

static void enqueue(queue_t *q, proven_tdb_ticket_t *k) {
    k->next = NULL;
    k->prev = q->last;
    if (q->last) q->last->next = k;
    else q->first = k;
    q->last = k;
}

static void dequeue(queue_t *q, proven_tdb_ticket_t *k) {
    if (k->prev) k->prev->next = k->next;
    else q->first = k->next;
    if (k->next) k->next->prev = k->prev;
    else q->last = k->prev;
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

static void sync_thread(void *ctx) {
    proven_tdb_server_t *s = ctx;
    proven_mutex_lock(&s->m);
    for (;;) {
        while (!s->syncing && !s->sync_end) proven_cond_wait(&s->sync_go, &s->m);
        if (!s->syncing) break;
        proven_mutex_unlock(&s->m);
        /* The database's thread leaves the log alone until `syncing` is false. */
        const proven_err_t e = s->db->io->sync(s->db->io_ctx, s->db->log);
        proven_mutex_lock(&s->m);
        s->sync_answer = e;
        s->syncing = false;
        proven_cond_signal(&s->work);
    }
    proven_mutex_unlock(&s->m);
}

/* The functions from here to serve are called with the mutex, and give it up while they work. */

static void answer_one(proven_tdb_server_t *s, proven_tdb_ticket_t *k, proven_err_t answer) {
    const proven_tdb_request_t r = k->req;
    if (r.on_done) {
        proven_mutex_unlock(&s->m);
        r.on_done(r.ctx, answer);
        proven_mutex_lock(&s->m);
    }
    finish(s, k, answer);
}

static proven_tdb_ticket_t *begin(queue_t *q) {
    proven_tdb_ticket_t *k = q->first;
    dequeue(q, k);
    k->state = T_RUNNING;
    return k;
}

static void look(proven_tdb_server_t *s, queue_t *q) {
    proven_tdb_ticket_t *k = begin(q);
    proven_mutex_unlock(&s->m);
    const proven_err_t answer = proven_tdb_internal_look(s->db, k->req.fn, k->req.ctx);
    proven_mutex_lock(&s->m);
    answer_one(s, k, answer);
}

/* The frame is written: sync it here, or there while the reads of what was kept go on. */
static proven_err_t sync_frame(proven_tdb_server_t *s) {
    proven_tdb_t *db = s->db;
    if (s->kept_asked && !s->has_syncer) {
        const proven_thread_options_t o = { .name = "proven_tdb_sync" };
        s->has_syncer = PROVEN_IS_OK(proven_thread_create(&s->syncer, &o, sync_thread, s));
    }
    if (!s->kept_asked || !s->has_syncer || db->nundo > HIDE_MAX) {
        proven_mutex_unlock(&s->m);
        const proven_err_t e = db->io->sync(db->io_ctx, db->log);
        proven_mutex_lock(&s->m);
        return e;
    }
    bool hidden = false;
    db->pending = true;
    s->syncing = true;
    proven_cond_signal(&s->sync_go);
    while (s->syncing) {
        if (!s->kept.first) {
            proven_cond_wait(&s->work, &s->m);
            continue;
        }
        if (!hidden) proven_tdb_internal_swap(db, true);
        hidden = true;
        look(s, &s->kept);
    }
    if (hidden) proven_tdb_internal_swap(db, false);
    db->pending = false;
    return s->sync_answer;
}

/* The first request and those right behind it that write as well, for one frame. */
static void write_batch(proven_tdb_server_t *s) {
    proven_tdb_t *db = s->db;
    /* The last one may add a whole max_txn to the frame, which has a limit of its own. */
    const bool several = db->max_txn <= TDB_MAX_FRAME - BATCH_BYTES;
    queue_t batch = { 0 };
    do {
        proven_tdb_ticket_t *k = begin(&s->queue);
        proven_mutex_unlock(&s->m);
        k->answer = proven_tdb_internal_step(db, k->req.fn, k->req.ctx);
        k->told_by_sync = db->nundo != 0; /* it changed something, or saw what one before it did */
        proven_mutex_lock(&s->m);
        enqueue(&batch, k);
    } while (several && s->queue.first && s->queue.first->req.mode == PROVEN_TDB_WRITE && db->frame_len < BATCH_BYTES && db->nundo < HIDE_MAX);

    proven_err_t e = PROVEN_OK;
    if (db->nundo) {
        proven_mutex_unlock(&s->m);
        e = proven_tdb_internal_log_write(db);
        proven_mutex_lock(&s->m);
        if (PROVEN_IS_OK(e)) e = sync_frame(s);
        proven_mutex_unlock(&s->m);
        e = proven_tdb_internal_settle(db, e);
        proven_mutex_lock(&s->m);
    }
    for (proven_tdb_ticket_t *k; (k = batch.first) != NULL;) {
        dequeue(&batch, k);
        answer_one(s, k, k->told_by_sync && !PROVEN_IS_OK(e) ? e : k->answer);
    }
}

static void serve(void *ctx) {
    proven_tdb_server_t *s = ctx;
    proven_tdb_t *db = s->db;
    t_server = s;
    proven_mutex_lock(&s->m);
    for (;;) {
        proven_tdb_ticket_t *k = s->queue.first, *r = s->kept.first;
        if (r && (!k || r->number < k->number)) look(s, &s->kept);
        else if (k && k->req.mode != PROVEN_TDB_WRITE) look(s, &s->queue);
        else if (k && db->filed && !db->log_relaxed) write_batch(s);
        else if (k) {
            (void)begin(&s->queue);
            proven_mutex_unlock(&s->m);
            const proven_err_t answer = proven_tdb_run(db, k->req.fn, k->req.ctx, PROVEN_TDB_WRITE);
            proven_mutex_lock(&s->m);
            answer_one(s, k, answer);
        } else if (s->stopping) break;
        else proven_cond_wait(&s->work, &s->m);
    }
    s->sync_end = true;
    proven_cond_signal(&s->sync_go);
    proven_mutex_unlock(&s->m);
    if (s->has_syncer) (void)proven_thread_join(&s->syncer);
}

static void free_all(proven_tdb_server_t *s, proven_size_t conds, int made) {
    for (proven_size_t i = 0; i < conds; ++i) proven_cond_destroy(&s->tickets[i].done);
    if (made > 4) proven_cond_destroy(&s->sync_go);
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
    proven_cond_t *const own[] = { &s->work, &s->room, &s->stopped, &s->sync_go };
    for (int i = 0; PROVEN_IS_OK(e); ++i) {
        made++;
        if (i == 4) break;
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
    if (PROVEN_IS_OK(e)) free_all(s, s->count, 5);
    return e;
}

proven_err_t proven_tdb_submit(proven_tdb_server_t *s, const proven_tdb_request_t *r, proven_tdb_ticket_t **ticket) {
    if (ticket) *ticket = NULL;
    if (!s || !r || !r->fn || !tdb_mode_ok(r->mode)) return PROVEN_ERR_INVALID_ARG;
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
        k->number = ++s->numbers;
        if (r->mode == PROVEN_TDB_READ_KEPT) s->kept_asked = true;
        enqueue(queue_of(s, k), k);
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
        dequeue(queue_of(s, k), k);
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
