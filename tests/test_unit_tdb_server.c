/* SPDX-License-Identifier: MIT */
/*
 * One database for many threads (tdb_server.h, RFC-0074 phase 4). The threads' requests must come out as some
 * order of whole transactions in which each thread's own are in the order it gave them; the rest is
 * the edges: no room, a deadline, a request taken back, a server that stops, a call from the wrong thread.
 * Where one thing must happen before another a gate says so, not the clock.
 */
#include "proven.h"
#include "proven/tdb_server.h"
#include "proven/thread.h"
#include "../db/src/proven_internal_tdb.h"
#include "proven_test.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TRUE(x) PROVEN_TEST_ASSERT((x), "see the lines before this check", "Inspect db/src/tdb_server.c.")
#define OK(x) TRUE((x) == PROVEN_OK)
#define IS(x, e) TRUE((x) == (e))
#define TRY(x) do { const proven_err_t e_ = (x); if (e_ != PROVEN_OK) return e_; } while (0)

static proven_allocator_t g_heap;

/* An allocator that counts and, when asked, refuses. Its counters belong to one thread at a time. */
static long g_live, g_until = -1;
static proven_result_mem_mut_t c_alloc(void *c, proven_size_t n, proven_size_t a) {
    (void)c;
    if (g_until == 0) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    if (g_until > 0) --g_until;
    const proven_result_mem_mut_t r = g_heap.alloc_fn(g_heap.ctx, n, a);
    if (r.err == PROVEN_OK) ++g_live;
    return r;
}
static proven_result_mem_mut_t c_realloc(void *c, void *p, proven_size_t was, proven_size_t n, proven_size_t a) {
    if (!p) return c_alloc(c, n, a);
    return g_heap.realloc_fn(g_heap.ctx, p, was, n, a);
}
static void c_free(void *c, void *p) { (void)c; if (p) --g_live; g_heap.free_fn(g_heap.ctx, p); }
static const proven_allocator_t COUNTING = { .alloc_fn = c_alloc, .realloc_fn = c_realloc, .free_fn = c_free };

/* A gate a transaction waits at. */
typedef struct { atomic_bool in, open; } gate_t;
static proven_err_t at_gate(proven_tdb_txn_t *t, void *ctx) {
    (void)t;
    gate_t *g = ctx;
    atomic_store(&g->in, true);
    while (!atomic_load(&g->open)) proven_time_sleep(1);
    return PROVEN_ERR_EXISTS;                       /* an answer to know it by */
}
static void until(const atomic_bool *b) { while (!atomic_load(b)) proven_time_sleep(1); }

static proven_u32 g_table;
static proven_err_t make_table(proven_tdb_txn_t *t, void *ctx) {
    (void)ctx;
    const proven_tdb_column_t c[] = { { PROVEN_LIT("who"), PROVEN_TDB_I64, PROVEN_TDB_HASH }, { PROVEN_LIT("k"), PROVEN_TDB_I64, 0 }, { PROVEN_LIT("text"), PROVEN_TDB_TEXT, 0 } };
    return proven_tdb_create_table(t, PROVEN_LIT("seen"), c, 3, &g_table);
}
static proven_err_t count_rows(proven_tdb_txn_t *t, void *ctx) { return proven_tdb_count(t, g_table, NULL, 0, ctx); }
static proven_u64 rows(proven_tdb_server_t *s) { proven_u64 n = 0; OK(proven_tdb_server_run(s, count_rows, &n, PROVEN_TDB_READ)); return n; }

typedef struct { proven_i64 who, k; proven_err_t answer; proven_u64 row, before; } add_t;
static proven_err_t add(proven_tdb_txn_t *t, void *ctx) {
    add_t *a = ctx;
    char text[32];
    const int n = snprintf(text, sizeof text, "%d of %d", (int)a->k, (int)a->who);
    TRY(proven_tdb_count(t, g_table, NULL, 0, &a->before));
    const proven_tdb_value_t v[] = { proven_tdb_i64(a->who), proven_tdb_i64(a->k), proven_tdb_text((proven_u8str_view_t){ (const proven_byte_t *)text, (proven_size_t)n }) };
    TRY(proven_tdb_insert(t, g_table, v, 3, &a->row));
    return a->answer;
}

/* ---- many threads ---- */
#define THREADS 6
typedef struct { proven_tdb_server_t *s; int who, n; proven_thread_t th; long kept, cancelled; proven_u64 last; bool fine; } worker_t;
static void work(void *ctx) {
    worker_t *w = ctx;
    enum { AHEAD = 4 };
    for (int k = 0; k < w->n; ) {
        /* One and waited for; or up to four at once, whose order must be that of the calls. */
        if (k % 3 == 0) {
            add_t a = { .who = w->who, .k = k, .answer = k % 5 == 4 ? PROVEN_ERR_EXISTS : PROVEN_OK };
            const proven_err_t e = proven_tdb_server_run(w->s, add, &a, PROVEN_TDB_WRITE);
            w->fine = w->fine && e == a.answer && a.row > w->last;
            if (e == PROVEN_OK) { w->kept++; w->last = a.row; }
            k++;
            continue;
        }
        add_t a[AHEAD];
        proven_tdb_ticket_t *t[AHEAD];
        int m = 0;
        /* It waits for room only while it holds no ticket: six threads that hold some and wait would wait for ever. */
        for (; m < AHEAD && k + m < w->n; m++) {
            a[m] = (add_t){ .who = w->who, .k = k + m, .answer = PROVEN_OK };
            const proven_err_t e = proven_tdb_submit(w->s, &(proven_tdb_request_t){ .fn = add, .ctx = &a[m], .mode = PROVEN_TDB_WRITE, .wait = m == 0 }, &t[m]);
            if (e == PROVEN_ERR_BUSY && m > 0) break;
            w->fine = w->fine && e == PROVEN_OK;
        }
        for (int i = 0; i < m; i++) {
            proven_err_t answer = PROVEN_ERR_IO;
            w->fine = w->fine && proven_tdb_wait(t[i], PROVEN_TDB_NO_DEADLINE, &answer) == PROVEN_OK && answer == PROVEN_OK && proven_tdb_done(t[i]) && a[i].row > w->last;
            w->last = a[i].row;
            w->kept++;
            proven_tdb_ticket_release(t[i]);
        }
        k += m;
    }
}
/* Rows are numbered as they were kept, so their order is the order of the transactions. */
static proven_err_t check_order(proven_tdb_txn_t *t, void *ctx) {
    const worker_t *w = ctx;
    proven_i64 last[THREADS];
    long n[THREADS] = { 0 };
    for (int i = 0; i < THREADS; i++) last[i] = -1;
    proven_tdb_rows_t all;
    TRY(proven_tdb_find(g_heap, t, g_table, NULL, 0, NULL, &all));
    for (proven_size_t i = 0; i < all.count; i++) {
        proven_tdb_value_t v[3];
        char text[32];
        TRY(proven_tdb_get_row(t, g_table, all.ids[i], v, 3));
        const int who = (int)v[0].as.i64;
        TRUE(who >= 0 && who < THREADS && v[1].as.i64 > last[who]);
        last[who] = v[1].as.i64;
        n[who]++;
        const int len = snprintf(text, sizeof text, "%d of %d", (int)v[1].as.i64, who);
        TRUE(v[2].as.text.size == (proven_size_t)len && memcmp(v[2].as.text.ptr, text, (size_t)len) == 0);
    }
    for (int i = 0; i < THREADS; i++) TRUE(n[i] == w[i].kept);
    proven_tdb_rows_destroy(&all);
    return PROVEN_OK;
}
static void many(proven_tdb_t *db, proven_size_t room, int each) {
    proven_tdb_server_t *s;
    OK(proven_tdb_run(db, make_table, NULL, PROVEN_TDB_WRITE));
    OK(proven_tdb_server_start(db, &(proven_tdb_server_options_t){ .requests = room }, &s));
    static worker_t w[THREADS];
    for (int i = 0; i < THREADS; i++) {
        w[i] = (worker_t){ .s = s, .who = i, .n = each, .fine = true };
        OK(proven_thread_create(&w[i].th, NULL, work, &w[i]));
    }
    for (int i = 0; i < THREADS; i++) { OK(proven_thread_join(&w[i].th)); TRUE(w[i].fine && w[i].kept > 0); }
    OK(proven_tdb_server_run(s, check_order, w, PROVEN_TDB_READ));
    OK(proven_tdb_server_destroy(s));
    OK(proven_tdb_run(db, check_order, w, PROVEN_TDB_READ));        /* the caller's again */
}

/* ---- deadlines and taking back, under load ---- */
typedef struct { atomic_int *ran; int here; } mark_t;
static proven_err_t mark(proven_tdb_txn_t *t, void *ctx) { (void)t; mark_t *m = ctx; m->here++; atomic_fetch_add(m->ran, 1); return PROVEN_OK; }
static atomic_int g_ran;
static void impatient(void *ctx) {
    worker_t *w = ctx;
    for (int k = 0; k < w->n; k++) {
        mark_t m = { &g_ran, 0 };                   /* on the stack: the server must be done with it at the end of the round */
        proven_tdb_ticket_t *t;
        proven_err_t answer = PROVEN_ERR_IO;
        const proven_err_t e = proven_tdb_submit(w->s, &(proven_tdb_request_t){ .fn = mark, .ctx = &m, .wait = k % 2 == 0 }, &t);
        if (e == PROVEN_ERR_BUSY && k % 2 == 1) continue;
        w->fine = w->fine && e == PROVEN_OK;
        if (proven_tdb_wait(t, proven_time_monotonic_now() + (k % 7) * 3000, &answer) == PROVEN_ERR_TIMEOUT) OK(proven_tdb_cancel(t, &answer));
        w->fine = w->fine && (answer == PROVEN_OK || answer == PROVEN_ERR_CANCELLED) && m.here == (answer == PROVEN_OK);
        if (answer == PROVEN_OK) w->kept++;
        else w->cancelled++;
        proven_tdb_ticket_release(t);
    }
}

/* ---- from the wrong thread ---- */
typedef struct { proven_tdb_server_t *s; proven_tdb_t *db; proven_tdb_ticket_t *other; proven_tdb_txn_t *kept; int called; proven_err_t told; } inside_t;
static void refuse_here(inside_t *x) {
    proven_err_t a;
    proven_tdb_ticket_t *t;
    IS(proven_tdb_server_run(x->s, mark, NULL, PROVEN_TDB_READ), PROVEN_ERR_INVALID_STATE);
    IS(proven_tdb_submit(x->s, &(proven_tdb_request_t){ .fn = mark }, &t), PROVEN_ERR_INVALID_STATE);
    TRUE(t == NULL);
    IS(proven_tdb_wait(x->other, 0, &a), PROVEN_ERR_INVALID_STATE);
    IS(proven_tdb_cancel(x->other, &a), PROVEN_ERR_INVALID_STATE);
    TRUE(!proven_tdb_done(x->other));
    IS(proven_tdb_server_stop(x->s), PROVEN_ERR_INVALID_STATE);
    IS(proven_tdb_server_destroy(x->s), PROVEN_ERR_INVALID_STATE);
}
static proven_err_t inside(proven_tdb_txn_t *t, void *ctx) {
    inside_t *x = ctx;
    proven_tdb_status_t st;
    refuse_here(x);
    OK(proven_tdb_status(x->db, &st));
    x->kept = t;
    return PROVEN_ERR_NOT_FOUND;
}
static void told(void *ctx, proven_err_t answer) { inside_t *x = ctx; x->called++; x->told = answer; refuse_here(x); }

typedef struct { proven_tdb_server_t *s; gate_t *g; atomic_bool begun; proven_err_t answer; bool open_then; proven_thread_t th; } waiter_t;
static void wait_for_room(void *ctx) { waiter_t *w = ctx; atomic_store(&w->begun, true); w->answer = proven_tdb_server_run(w->s, count_rows, &(proven_u64){ 0 }, PROVEN_TDB_READ); }
static void stopper(void *ctx) { waiter_t *w = ctx; atomic_store(&w->begun, true); w->answer = proven_tdb_server_stop(w->s); w->open_then = atomic_load(&w->g->open); }

static proven_tdb_t *memory_db(void) {
    proven_tdb_t *db;
    OK(proven_tdb_open_memory(COUNTING, NULL, &db));
    OK(proven_tdb_run(db, make_table, NULL, PROVEN_TDB_WRITE));
    return db;
}

int main(void) {
    PROVEN_TEST_SUITE("one database for many threads", "Requests from many threads come out as whole transactions in one order; no room, deadlines, requests taken back, stopping, and calls from the wrong thread.", "Inspect db/src/tdb_server.c.");
    g_heap = proven_heap_allocator();

    PROVEN_TEST_SECTION("starting", "What start refuses, and that it leaves nothing behind.", "Check free_all.");
    {
        proven_tdb_t *db = memory_db();
        proven_tdb_server_t *s = (void *)&g_live, *s2;
        IS(proven_tdb_server_start(NULL, NULL, &s), PROVEN_ERR_INVALID_ARG);
        TRUE(s == NULL);
        IS(proven_tdb_server_start(db, NULL, NULL), PROVEN_ERR_INVALID_ARG);
        IS(proven_tdb_server_start(db, &(proven_tdb_server_options_t){ .requests = PROVEN_TDB_SERVER_MAX_REQUESTS + 1 }, &s), PROVEN_ERR_INVALID_ARG);
        const long before = g_live;
        g_until = 0;
        IS(proven_tdb_server_start(db, NULL, &s), PROVEN_ERR_NOMEM);
        g_until = -1;
        TRUE(g_live == before && s == NULL);
        proven_u64 n = 9;
        OK(proven_tdb_run(db, count_rows, &n, PROVEN_TDB_READ));     /* still the caller's */
        OK(proven_tdb_server_start(db, NULL, &s));
        IS(proven_tdb_server_start(db, NULL, &s2), PROVEN_ERR_INVALID_STATE);
        /* The calls of a caller that does not own it any more. */
        proven_tdb_status_t st;
        IS(proven_tdb_run(db, count_rows, &n, PROVEN_TDB_READ), PROVEN_ERR_INVALID_STATE);
        IS(proven_tdb_status(db, &st), PROVEN_ERR_INVALID_STATE);
        IS(proven_tdb_checkpoint(db), PROVEN_ERR_INVALID_STATE);
        IS(proven_tdb_set_durability(db, PROVEN_TDB_RELAXED), PROVEN_ERR_INVALID_STATE);
        IS(proven_tdb_close(db), PROVEN_ERR_INVALID_STATE);
        proven_tdb_ticket_t *t = (void *)&g_live;
        IS(proven_tdb_submit(s, NULL, &t), PROVEN_ERR_INVALID_ARG);
        TRUE(t == NULL);
        IS(proven_tdb_submit(s, &(proven_tdb_request_t){ .ctx = &n }, &t), PROVEN_ERR_INVALID_ARG);
        IS(proven_tdb_submit(s, &(proven_tdb_request_t){ .fn = mark, .mode = (proven_tdb_mode_t)7 }, &t), PROVEN_ERR_INVALID_ARG);
        IS(proven_tdb_submit(NULL, &(proven_tdb_request_t){ .fn = mark }, &t), PROVEN_ERR_INVALID_ARG);
        IS(proven_tdb_wait(NULL, 0, NULL), PROVEN_ERR_INVALID_ARG);
        IS(proven_tdb_cancel(NULL, NULL), PROVEN_ERR_INVALID_ARG);
        TRUE(!proven_tdb_done(NULL));
        proven_tdb_ticket_release(NULL);
        OK(proven_tdb_server_destroy(NULL));
        OK(proven_tdb_server_destroy(s));
        OK(proven_tdb_close(db));
        TRUE(g_live == 0);
    }

    PROVEN_TEST_SECTION("many threads", "Six threads, a server with room for three and one with room for two hundred; in memory, and in files.", "Check enqueue, dequeue and serve: the order.");
    {
        proven_tdb_t *db;
        OK(proven_tdb_open_memory(g_heap, NULL, &db));
        many(db, 3, 600);
        OK(proven_tdb_close(db));
        const proven_u8str_view_t path = PROVEN_LIT("test_tdb_server_db");
        static const char *const ends[] = { "test_tdb_server_db.tdb", "test_tdb_server_db.tdl", "test_tdb_server_db.lck" };
        for (int i = 0; i < 3; i++) (void)remove(ends[i]);
        const proven_tdb_options_t o = { .flags = PROVEN_TDB_OPEN_CREATE, .durability = PROVEN_TDB_RELAXED, .checkpoint_bytes = 20000 };
        OK(proven_tdb_open(g_heap, path, &o, NULL, &db));
        many(db, 200, 600);
        OK(proven_tdb_close(db));
        OK(proven_tdb_open(g_heap, path, NULL, NULL, &db));
        proven_u64 n = 0;
        OK(proven_tdb_run(db, count_rows, &n, PROVEN_TDB_READ));
        TRUE(n > 0);
        OK(proven_tdb_close(db));
        for (int i = 0; i < 3; i++) (void)remove(ends[i]);
    }

    PROVEN_TEST_SECTION("room, deadlines, taking back", "A server with room for three whose first transaction waits at a gate.", "Check give_back, finish and proven_tdb_cancel.");
    {
        proven_tdb_t *db = memory_db();
        proven_tdb_server_t *s;
        OK(proven_tdb_server_start(db, &(proven_tdb_server_options_t){ .requests = 3 }, &s));
        gate_t g = { 0 };
        proven_tdb_ticket_t *t[3], *none;
        add_t a[3] = { { .who = 1 }, { .who = 2 }, { .who = 3 } };
        proven_err_t answer = PROVEN_OK;
        OK(proven_tdb_submit(s, &(proven_tdb_request_t){ .fn = at_gate, .ctx = &g }, &t[0]));
        until(&g.in);
        for (int i = 1; i < 3; i++) OK(proven_tdb_submit(s, &(proven_tdb_request_t){ .fn = add, .ctx = &a[i], .mode = PROVEN_TDB_WRITE }, &t[i]));
        IS(proven_tdb_submit(s, &(proven_tdb_request_t){ .fn = add, .ctx = &a[0], .mode = PROVEN_TDB_WRITE }, &none), PROVEN_ERR_BUSY);
        TRUE(none == NULL && !proven_tdb_done(t[0]) && !proven_tdb_done(t[1]));
        IS(proven_tdb_wait(t[1], 0, &answer), PROVEN_ERR_TIMEOUT);
        const proven_time_t from = proven_time_monotonic_now();
        IS(proven_tdb_wait(t[1], from + 20 * 1000000, &answer), PROVEN_ERR_TIMEOUT);
        TRUE(proven_time_monotonic_now() >= from + 20 * 1000000 && answer == PROVEN_OK);
        OK(proven_tdb_cancel(t[1], &answer));
        TRUE(answer == PROVEN_ERR_CANCELLED && a[1].row == 0 && proven_tdb_done(t[1]));
        OK(proven_tdb_wait(t[1], 0, &answer));
        IS(answer, PROVEN_ERR_CANCELLED);
        /* Its place is taken until its ticket is given back. */
        IS(proven_tdb_submit(s, &(proven_tdb_request_t){ .fn = add, .ctx = &a[0], .mode = PROVEN_TDB_WRITE }, NULL), PROVEN_ERR_BUSY);
        proven_tdb_ticket_release(t[1]);
        OK(proven_tdb_submit(s, &(proven_tdb_request_t){ .fn = add, .ctx = &a[0], .mode = PROVEN_TDB_WRITE }, NULL));
        atomic_store(&g.open, true);
        OK(proven_tdb_cancel(t[0], &answer));       /* begun: it is waited for */
        IS(answer, PROVEN_ERR_EXISTS);
        OK(proven_tdb_wait(t[2], PROVEN_TDB_NO_DEADLINE, NULL));
        proven_tdb_ticket_release(t[0]);
        proven_tdb_ticket_release(t[2]);
        TRUE(rows(s) == 2 && a[2].before == 0 && a[0].before == 1);
        /* Released before it is done: it is run, and its place comes back. */
        for (int round = 0; round < 20; round++) {
            OK(proven_tdb_submit(s, &(proven_tdb_request_t){ .fn = add, .ctx = &a[0], .mode = PROVEN_TDB_WRITE, .wait = true }, &t[0]));
            proven_tdb_ticket_release(t[0]);
        }
        gate_t again = { 0 };
        for (int i = 0; i < 3; i++) {
            OK(proven_tdb_submit(s, &(proven_tdb_request_t){ .fn = at_gate, .ctx = &again, .wait = true }, &t[0]));
            proven_tdb_ticket_release(t[0]);        /* none of the three can be done */
        }
        atomic_store(&again.open, true);
        TRUE(rows(s) == 22);
        /* The database can no longer write: what reads is run, what writes is not. */
        OK(proven_tdb_server_stop(s));
        OK(proven_tdb_server_destroy(s));
        OK(proven_tdb_server_start(db, NULL, &s));
        OK(proven_tdb_server_stop(s));
        db->failure = PROVEN_ERR_IO;
        OK(proven_tdb_server_destroy(s));
        OK(proven_tdb_server_start(db, NULL, &s));
        a[1].row = 0;
        IS(proven_tdb_server_run(s, add, &a[1], PROVEN_TDB_WRITE), PROVEN_ERR_INVALID_STATE);
        TRUE(rows(s) == 22 && a[1].row == 0);
        OK(proven_tdb_server_destroy(s));
        OK(proven_tdb_close(db));
        TRUE(g_live == 0);
    }

    PROVEN_TEST_SECTION("impatient threads", "Six threads that wait some microseconds and then take the request back, its data on their stacks.", "Check proven_tdb_cancel against serve: a request is run or cancelled, never both.");
    {
        proven_tdb_t *db = memory_db();
        proven_tdb_server_t *s;
        OK(proven_tdb_server_start(db, &(proven_tdb_server_options_t){ .requests = 4 }, &s));
        static worker_t w[THREADS];
        long kept = 0;
        for (int i = 0; i < THREADS; i++) {
            w[i] = (worker_t){ .s = s, .who = i, .n = 3000, .fine = true };
            OK(proven_thread_create(&w[i].th, NULL, impatient, &w[i]));
        }
        for (int i = 0; i < THREADS; i++) { OK(proven_thread_join(&w[i].th)); TRUE(w[i].fine); kept += w[i].kept; }
        TRUE(atomic_load(&g_ran) == kept);
        OK(proven_tdb_server_destroy(s));
        OK(proven_tdb_close(db));
        TRUE(g_live == 0);
    }

    PROVEN_TEST_SECTION("the wrong thread", "The server's own thread may not wait for itself, in a transaction or in on_done; another thread may not use a transaction's handle.", "Check t_server and tdb_live.");
    {
        proven_tdb_t *db = memory_db();
        proven_tdb_server_t *s;
        OK(proven_tdb_server_start(db, NULL, &s));
        gate_t first = { 0 }, last = { 0 };
        inside_t x = { .s = s, .db = db };
        proven_tdb_ticket_t *t1, *t2;
        proven_err_t answer;
        OK(proven_tdb_submit(s, &(proven_tdb_request_t){ .fn = at_gate, .ctx = &first }, NULL));
        OK(proven_tdb_submit(s, &(proven_tdb_request_t){ .fn = inside, .ctx = &x, .on_done = told }, &t1));
        OK(proven_tdb_submit(s, &(proven_tdb_request_t){ .fn = at_gate, .ctx = &last, .on_done = NULL }, &t2));
        x.other = t2;
        atomic_store(&first.open, true);
        OK(proven_tdb_wait(t1, PROVEN_TDB_NO_DEADLINE, &answer));
        TRUE(answer == PROVEN_ERR_NOT_FOUND && x.called == 1 && x.told == PROVEN_ERR_NOT_FOUND);     /* before it counted as done */
        until(&last.in);
        proven_u32 version;
        proven_u64 n;
        proven_tdb_value_t v;
        IS(proven_tdb_app_version(x.kept, &version), PROVEN_ERR_INVALID_STATE);  /* a transaction is under way, on the server's thread */
        IS(proven_tdb_count(x.kept, g_table, NULL, 0, &n), PROVEN_ERR_INVALID_STATE);
        IS(proven_tdb_get(x.kept, g_table, 1, 0, &v), PROVEN_ERR_INVALID_STATE);
        IS(proven_tdb_backup(x.kept, PROVEN_LIT("test_tdb_server_never")), PROVEN_ERR_INVALID_STATE);
        /* Cancelled: on_done is not called. */
        proven_tdb_ticket_t *t3;
        OK(proven_tdb_submit(s, &(proven_tdb_request_t){ .fn = inside, .ctx = &x, .on_done = told }, &t3));
        OK(proven_tdb_cancel(t3, &answer));
        TRUE(answer == PROVEN_ERR_CANCELLED && x.called == 1);
        atomic_store(&last.open, true);
        proven_tdb_ticket_release(t1); proven_tdb_ticket_release(t2); proven_tdb_ticket_release(t3);
        OK(proven_tdb_server_destroy(s));
        OK(proven_tdb_close(db));
    }

    PROVEN_TEST_SECTION("stopping", "Requests accepted before are run; a caller waiting for room is told; two threads stop at once.", "Check proven_tdb_server_stop.");
    {
        proven_tdb_t *db = memory_db();
        proven_tdb_server_t *s;
        OK(proven_tdb_server_start(db, &(proven_tdb_server_options_t){ .requests = 3 }, &s));
        gate_t g = { 0 };
        add_t a[2] = { { .who = 1 }, { .who = 2 } };
        proven_tdb_ticket_t *t[2];
        static waiter_t room, stop[2];
        OK(proven_tdb_submit(s, &(proven_tdb_request_t){ .fn = at_gate, .ctx = &g }, NULL));
        until(&g.in);
        for (int i = 0; i < 2; i++) OK(proven_tdb_submit(s, &(proven_tdb_request_t){ .fn = add, .ctx = &a[i], .mode = PROVEN_TDB_WRITE }, &t[i]));
        room = (waiter_t){ .s = s };
        OK(proven_thread_create(&room.th, NULL, wait_for_room, &room));
        until(&room.begun);
        for (int i = 0; i < 2; i++) { stop[i] = (waiter_t){ .s = s, .g = &g }; OK(proven_thread_create(&stop[i].th, NULL, stopper, &stop[i])); until(&stop[i].begun); }
        OK(proven_thread_join(&room.th));           /* it ends while the gate is shut: told, not served */
        IS(room.answer, PROVEN_ERR_CANCELLED);
        TRUE(!proven_tdb_done(t[0]));
        proven_time_sleep(50);                      /* for a stop that would come back too early to do so */
        atomic_store(&g.open, true);
        for (int i = 0; i < 2; i++) { OK(proven_thread_join(&stop[i].th)); OK(stop[i].answer); TRUE(stop[i].open_then); }
        OK(proven_tdb_server_stop(s));
        /* The answers can still be read, and the database is the caller's. */
        for (int i = 0; i < 2; i++) {
            proven_err_t answer = PROVEN_ERR_IO;
            OK(proven_tdb_wait(t[i], 0, &answer));
            OK(answer);
            TRUE(a[i].before == (proven_u64)i);
            proven_tdb_ticket_release(t[i]);
        }
        proven_u64 n = 0;
        OK(proven_tdb_run(db, count_rows, &n, PROVEN_TDB_READ));
        TRUE(n == 2);
        IS(proven_tdb_server_run(s, count_rows, &n, PROVEN_TDB_READ), PROVEN_ERR_CANCELLED);
        OK(proven_tdb_close(db));                   /* before the server's object: it does not need it */
        OK(proven_tdb_server_destroy(s));
        TRUE(g_live == 0);
    }
    PROVEN_TEST_PASS("requests of many threads come out whole, in order, and each caller has its answer");
    return 0;
}
