/* SPDX-License-Identifier: MIT */
/* test_unit_tdb.c - the transactional tables of proven_db (RFC-0074 phase 1).
 *
 * The main evidence is a reference model: arrays of plain rows, searched one by one, copied
 * whole before each transaction. Random operations go to both, with allocations failing at
 * random; an operation that fails must leave the database as the model, which did nothing. After
 * each transaction every cell, every table and every search is compared, and the hash indexes are
 * checked from inside. Then the cases written by hand, and each allocation of a fixed script
 * failing in turn. */

#include "proven.h"
#include "proven/tdb.h"
#include "../db/src/proven_internal_tdb.h"
#include "proven_test.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

/* ---- an allocator that counts and can fail ------------------------------------------------- */

static proven_allocator_t g_heap;
static long               g_live, g_countdown = -1; /* -1: never fail; 0: fail from here on */
static unsigned           g_one_in;                 /* fail one in this many; 0: never */
static proven_u64         g_rnd = 88172645463325252u;

static proven_u64 rnd(void) {
    g_rnd ^= g_rnd << 13;
    g_rnd ^= g_rnd >> 7;
    g_rnd ^= g_rnd << 17;
    return g_rnd;
}
static unsigned below(unsigned n) { return (unsigned)(rnd() % n); }

static bool refuse(void) {
    if (g_one_in && below(g_one_in) == 0) return true;
    if (g_countdown == 0) return true;
    if (g_countdown > 0) --g_countdown;
    return false;
}
static proven_result_mem_mut_t t_alloc(void *c, proven_size_t n, proven_size_t a) {
    (void)c;
    if (refuse()) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    proven_result_mem_mut_t r = g_heap.alloc_fn(g_heap.ctx, n, a);
    if (PROVEN_IS_OK(r.err)) {
        ++g_live;
        memset(r.value.ptr, 0xA5, n);
    }
    return r;
}
static proven_result_mem_mut_t t_realloc(void *c, void *p, proven_size_t old, proven_size_t n, proven_size_t a) {
    /* Always another block, so that a pointer kept into the old one shows. */
    proven_result_mem_mut_t r = t_alloc(c, n, a);
    if (!PROVEN_IS_OK(r.err)) return r;
    memcpy(r.value.ptr, p, old < n ? old : n);
    memset(p, 0x5A, old);
    g_heap.free_fn(g_heap.ctx, p);
    --g_live;
    return r;
}
static void t_free(void *c, void *p) {
    (void)c;
    if (p) --g_live;
    g_heap.free_fn(g_heap.ctx, p);
}
static proven_allocator_t counting(void) { return (proven_allocator_t){ .alloc_fn = t_alloc, .realloc_fn = t_realloc, .free_fn = t_free }; }

static proven_u8str_view_t sv(const char *s) { return (proven_u8str_view_t){ (const proven_byte_t *)s, strlen(s) }; }

#define OK(e) PROVEN_TEST_ASSERT(PROVEN_IS_OK(e), "works: " #e, "")
#define IS(e, code) PROVEN_TEST_ASSERT((e) == (code), #e " is " #code, "")

/* ---- the model ----------------------------------------------------------------------------- */

#define M_ROWS 300
#define M_COLS 9
#define M_TABLES 4
#define M_BYTES 14

typedef struct {
    proven_tdb_kind_t kind;
    proven_i64        i;
    double            f;
    unsigned char     b[M_BYTES];
    size_t            n;
} mval_t;
typedef struct {
    proven_u64 id;
    mval_t     v[M_COLS];
} mrow_t;
typedef struct {
    bool              there;
    char              name[8];
    proven_u32        id, ncols;
    proven_tdb_kind_t kind[M_COLS];
    proven_u32        flags[M_COLS];
    proven_u64        next;
    size_t            n;
    mrow_t            r[M_ROWS];
} mtable_t;
typedef struct {
    mtable_t   t[M_TABLES];
    proven_u32 next_table, version;
} model_t;

static model_t g_m, g_before;

static proven_tdb_value_t give(const mval_t *v) {
    switch (v->kind) {
        case PROVEN_TDB_BOOL: return proven_tdb_bool(v->i != 0);
        case PROVEN_TDB_I64: return proven_tdb_i64(v->i);
        case PROVEN_TDB_F64: return proven_tdb_f64(v->f);
        case PROVEN_TDB_TEXT: return proven_tdb_text((proven_u8str_view_t){ v->n ? v->b : NULL, v->n });
        case PROVEN_TDB_BLOB: return proven_tdb_blob((proven_mem_view_t){ v->n ? v->b : NULL, v->n });
        default: return proven_tdb_null();
    }
}
/* Few different values, so that they meet. */
static mval_t some(proven_tdb_kind_t k, bool nullable) {
    static const proven_i64 ints[] = { 0, 1, -1, 7, INT64_MAX, INT64_MIN, INT64_MAX - 1, INT64_MIN + 1 };
    static const double dbls[] = { 0.0, -0.0, 1.5, -1.5, HUGE_VAL, -HUGE_VAL, 5e-324, -5e-324, 1e300 };
    static const char *const parts[] = { "a", "b", "ab", "\xea\xb0\x80", "\xeb\x82\x98", "z" };
    mval_t v = { .kind = k };
    if (nullable && below(5) == 0) return (mval_t){ .kind = PROVEN_TDB_NULL };
    if (k == PROVEN_TDB_BOOL) v.i = below(2);
    if (k == PROVEN_TDB_I64) v.i = below(3) ? (proven_i64)below(40) : ints[below(8)];
    if (k == PROVEN_TDB_F64) v.f = below(2) ? (double)below(9) - 4 : dbls[below(9)];
    if (k == PROVEN_TDB_TEXT)
        for (unsigned i = below(5); i; --i) {
            const char *p = parts[below(6)];
            memcpy(v.b + v.n, p, strlen(p));
            v.n += strlen(p);
        }
    if (k == PROVEN_TDB_BLOB)
        for (v.n = below(4); (size_t)v.i < v.n; ++v.i) v.b[v.i] = (unsigned char)(below(2) ? 0 : 255);
    if (k == PROVEN_TDB_BLOB) v.i = 0;
    return v;
}
static int mcmp(const mval_t *a, const mval_t *b) {
    if (a->kind == PROVEN_TDB_NULL || b->kind == PROVEN_TDB_NULL) return (a->kind != PROVEN_TDB_NULL) - (b->kind != PROVEN_TDB_NULL);
    if (a->kind == PROVEN_TDB_F64) return (a->f > b->f) - (a->f < b->f);
    if (a->kind == PROVEN_TDB_BOOL || a->kind == PROVEN_TDB_I64) return (a->i > b->i) - (a->i < b->i);
    const size_t n = a->n < b->n ? a->n : b->n;
    const int    c = memcmp(a->b, b->b, n);
    return c ? c : (a->n > b->n) - (a->n < b->n);
}
typedef struct {
    unsigned        col;
    proven_tdb_op_t op;
    mval_t          v, v2;
} mcond_t;

static bool mmeets(const mrow_t *r, const mcond_t *c, unsigned n) {
    for (; n; --n, ++c) {
        const mval_t *x = &r->v[c->col];
        const bool    null = x->kind == PROVEN_TDB_NULL;
        bool          ok = false;
        const int     k = null ? 0 : mcmp(x, &c->v);
        switch (c->op) {
            case PROVEN_TDB_EQ: ok = !null && k == 0; break;
            case PROVEN_TDB_NE: ok = null || k != 0; break;
            case PROVEN_TDB_LT: ok = !null && k < 0; break;
            case PROVEN_TDB_LE: ok = !null && k <= 0; break;
            case PROVEN_TDB_GT: ok = !null && k > 0; break;
            case PROVEN_TDB_GE: ok = !null && k >= 0; break;
            case PROVEN_TDB_BETWEEN: ok = !null && k >= 0 && mcmp(x, &c->v2) <= 0; break;
            case PROVEN_TDB_IS_NULL: ok = null; break;
            case PROVEN_TDB_NOT_NULL: ok = !null; break;
            case PROVEN_TDB_PREFIX: ok = !null && x->n >= c->v.n && memcmp(x->b, c->v.b, c->v.n) == 0; break;
            case PROVEN_TDB_CONTAINS:
                for (size_t i = 0; !null && !ok && i + c->v.n <= x->n; ++i) ok = memcmp(x->b + i, c->v.b, c->v.n) == 0;
                break;
        }
        if (!ok) return false;
    }
    return true;
}
static unsigned some_conds(const mtable_t *t, mcond_t *m, proven_tdb_cond_t *c, unsigned most) {
    const unsigned n = below(most + 1);
    for (unsigned i = 0; i < n; ++i) {
        const unsigned col = below(t->ncols);
        const bool     bytes = t->kind[col] == PROVEN_TDB_TEXT || t->kind[col] == PROVEN_TDB_BLOB;
        m[i] = (mcond_t){ .col = col, .op = (proven_tdb_op_t)(1 + below(bytes ? 11 : 9)), .v = some(t->kind[col], false), .v2 = some(t->kind[col], false) };
        if (below(3) == 0) m[i].op = PROVEN_TDB_EQ;
        if (t->n && below(3)) { /* a value that is there */
            const mval_t *x = &t->r[below((unsigned)t->n)].v[col];
            if (x->kind != PROVEN_TDB_NULL) m[i].v = *x;
        }
        c[i] = (proven_tdb_cond_t){ .column = col, .op = m[i].op, .value = give(&m[i].v), .value2 = give(&m[i].v2) };
    }
    return n;
}

/* ---- looking inside: the indexes ------------------------------------------------------------ */

static void check_inside(const proven_tdb_t *db) {
    for (proven_size_t i = 0; i < db->ntables; ++i) {
        const proven_tdb_table_t *t = ((proven_tdb_table_t *const *)(const void *)db->tables.p)[i];
        proven_u32 live = 0;
        for (proven_u32 p = 0; p < t->nrows; ++p) {
            live += !tdb_bit(&t->dead, p);
            PROVEN_TEST_ASSERT(!p || tdb_words(&t->row_ids)[p] > tdb_words(&t->row_ids)[p - 1], "row numbers rise", "");
        }
        PROVEN_TEST_ASSERT(live == t->live, "the count of rows that are there", "");
        for (proven_u32 k = 0; k < t->ncols; ++k) {
            const proven_tdb_col_t *c = &tdb_cols(t)[k];
            proven_size_t    bytes = 0, inrow = 0, linked = 0, used = 0;
            proven_u32       last = 0, moved = 0, all = 0;
            for (proven_u32 p = 0; p < t->nrows; ++p) {
                const bool bk = tdb_is_bytes(c->kind);
                if (c->nmoved && tdb_bit(&c->moved, p)) ++moved;
                else if (bk) {
                    PROVEN_TEST_ASSERT((proven_u32)tdb_words(&c->cells)[p] >= last, "the places of cells that have not moved rise", "Inspect put_moved's callers.");
                    last = (proven_u32)tdb_words(&c->cells)[p];
                }
                if (tdb_bit(&t->dead, p)) continue;
                if (bk) bytes += tdb_cell_bytes(c, p).size;
                inrow += !tdb_is_null(c, p);
            }
            for (proven_u32 b = 0; b < c->moved.cap * 8; ++b) all += tdb_bit(&c->moved, b);
            PROVEN_TEST_ASSERT(moved == c->nmoved && all == moved && (!moved || c->moved.cap * 8 >= t->nrows), "the moved cells counted, and no bit past the rows", "");
            PROVEN_TEST_ASSERT(bytes == c->live_bytes && bytes <= c->heap_len, "the heap's live bytes", "");
            if (!(c->flags & PROVEN_TDB_HASH)) continue;
            for (proven_size_t e = 0; e < c->nentries; ++e) {
                if (!c->entries[e].head) continue;
                ++used;
                proven_u32 prev = 0;
                for (proven_u32 p = c->entries[e].head; p;) {
                    PROVEN_TEST_ASSERT(p <= t->nrows && !tdb_bit(&t->dead, p - 1) && !tdb_is_null(c, p - 1), "an index names rows that are there", "");
                    ++linked;
                    if (c->flags & PROVEN_TDB_UNIQUE) break;
                    const proven_tdb_link_t l = ((const proven_tdb_link_t *)(const void *)c->links.p)[p - 1];
                    PROVEN_TEST_ASSERT(l.prev == prev, "links go both ways", "");
                    prev = p;
                    p = l.next;
                }
            }
            PROVEN_TEST_ASSERT(linked == inrow && used == c->used, "an index holds every value once", "");
        }
    }
}

/* ---- random transactions -------------------------------------------------------------------- */

typedef struct {
    proven_tdb_t *db;
    unsigned      ops;
    proven_err_t  answer;
} work_t;
static unsigned long g_done, g_nomem, g_exists, g_searches, g_found;

static void compare_all(proven_tdb_txn_t *t) {
    proven_u32 id = 0, seen = 0, want = 0, ver;
    for (unsigned i = 0; i < M_TABLES; ++i) want += g_m.t[i].there;
    while (PROVEN_IS_OK(proven_tdb_next_table(t, id, &id))) ++seen;
    PROVEN_TEST_ASSERT(seen == want, "as many tables as the model", "");
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_tdb_app_version(t, &ver)) && ver == g_m.version, "the application's version", "");
    for (unsigned i = 0; i < M_TABLES; ++i) {
        const mtable_t *m = &g_m.t[i];
        proven_u32 got;
        const proven_err_t e = proven_tdb_table(t, sv(m->name), &got);
        PROVEN_TEST_ASSERT(m->there ? PROVEN_IS_OK(e) && got == m->id : e == PROVEN_ERR_NOT_FOUND, "a table by name", "");
        if (!m->there) continue;
        proven_tdb_table_info_t info;
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_tdb_table_info(t, got, &info)) && info.rows == m->n && info.columns == m->ncols && info.next_row == m->next,
                           "the table's numbers", "");
        for (size_t r = 0; r < m->n; ++r) {
            proven_tdb_value_t v[M_COLS];
            PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_tdb_get_row(t, got, m->r[r].id, v, m->ncols)), "a row of the model is there", "");
            for (unsigned c = 0; c < m->ncols; ++c) {
                const mval_t *x = &m->r[r].v[c];
                bool ok = v[c].kind == x->kind;
                if (ok && x->kind == PROVEN_TDB_BOOL) ok = v[c].as.boolean == (x->i != 0);
                if (ok && x->kind == PROVEN_TDB_I64) ok = v[c].as.i64 == x->i;
                if (ok && x->kind == PROVEN_TDB_F64) ok = memcmp(&v[c].as.f64, &x->f, 8) == 0;
                if (ok && x->kind == PROVEN_TDB_TEXT) ok = v[c].as.text.size == x->n && (!x->n || memcmp(v[c].as.text.ptr, x->b, x->n) == 0);
                if (ok && x->kind == PROVEN_TDB_BLOB) ok = v[c].as.blob.size == x->n && (!x->n || memcmp(v[c].as.blob.ptr, x->b, x->n) == 0);
                PROVEN_TEST_ASSERT(ok, "a cell equals the model's", "Inspect undo_one, change_cell and compact_rows in db/src/tdb_store.c.");
            }
        }
    }
}

static const mtable_t *g_sort_t;
static unsigned        g_sort_c;
static bool            g_sort_d;
static bool sort_before(size_t a, size_t b) { /* rows of the model by index */
    const int k = mcmp(&g_sort_t->r[a].v[g_sort_c], &g_sort_t->r[b].v[g_sort_c]);
    return k ? (g_sort_d ? k > 0 : k < 0) : a < b;
}

static void search(proven_tdb_txn_t *t) {
    const mtable_t *m = &g_m.t[below(M_TABLES)];
    if (!m->there) return;
    mcond_t           mc[4];
    proven_tdb_cond_t c[4];
    const unsigned    n = some_conds(m, mc, c, 3);
    static size_t     want[M_ROWS];
    size_t            nw = 0;
    const bool        sorted = below(3) == 0;
    proven_tdb_find_opts_t o = { 0 };
    if (below(2)) o.limit = 1 + below(6);
    if (below(3) == 0) o.skip = below(5);
    if (!sorted && below(3) == 0) o.after_row = rnd() % (m->next + 1);
    size_t all = 0;
    proven_u64 first = 0;
    for (size_t r = 0; r < m->n; ++r) {
        if (!mmeets(&m->r[r], mc, n)) continue;
        if (!all++) first = m->r[r].id;
        if (m->r[r].id > o.after_row) want[nw++] = r;
    }
    proven_u64 count, one;
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_tdb_count(t, m->id, c, n, &count)) && count == all, "count equals the model's", "Inspect walk_all in db/src/tdb_query.c.");
    const proven_err_t e1 = proven_tdb_find_one(t, m->id, c, n, &one);
    PROVEN_TEST_ASSERT(all ? PROVEN_IS_OK(e1) && one == first : e1 == PROVEN_ERR_NOT_FOUND, "find_one gives the model's first", "");
    proven_tdb_rows_t rows;
    proven_err_t      e;
    if (sorted) {
        g_sort_t = m;
        g_sort_c = below(m->ncols);
        g_sort_d = below(2);
        for (size_t i = 1; i < nw; ++i)
            for (size_t k = i; k && sort_before(want[k], want[k - 1]); --k) {
                const size_t x = want[k];
                want[k] = want[k - 1];
                want[k - 1] = x;
            }
        e = proven_tdb_sorted(counting(), t, m->id, g_sort_c, g_sort_d, c, n, &o, &rows);
    } else e = proven_tdb_find(counting(), t, m->id, c, n, &o, &rows);
    if (e == PROVEN_ERR_NOMEM && g_one_in) {
        PROVEN_TEST_ASSERT(!rows.ids && !rows.count, "a failed search gives nothing", "");
        ++g_nomem;
        return;
    }
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(e), "a search", proven_err_name(e));
    const size_t from = o.skip < nw ? (size_t)o.skip : nw;
    size_t       len = nw - from;
    if (o.limit && o.limit < len) len = (size_t)o.limit;
    PROVEN_TEST_ASSERT(rows.count == len, "as many rows as the model", "");
    for (size_t i = 0; i < len; ++i) PROVEN_TEST_ASSERT(rows.ids[i] == m->r[want[from + i]].id, "the model's rows in the model's order", "");
    proven_tdb_rows_destroy(&rows);
    ++g_searches;
    g_found += len;
}

static bool taken(const mtable_t *m, unsigned col, const mval_t *v, const mrow_t *but) {
    if (!(m->flags[col] & PROVEN_TDB_UNIQUE) || v->kind == PROVEN_TDB_NULL) return false;
    for (size_t r = 0; r < m->n; ++r)
        if (&m->r[r] != but && m->r[r].v[col].kind != PROVEN_TDB_NULL && mcmp(&m->r[r].v[col], v) == 0) return true;
    return false;
}
/* What the database answered must be what the model expects, or NOMEM while memory fails. True: apply it. */
static bool agreed(proven_err_t got, proven_err_t want) {
    ++g_done;
    if (got == PROVEN_ERR_NOMEM && g_one_in) {
        ++g_nomem;
        return false;
    }
    g_exists += want == PROVEN_ERR_EXISTS;
    PROVEN_TEST_ASSERT(got == want, "an operation answers as the model", proven_err_name(got));
    return want == PROVEN_OK;
}

static void one_op(proven_tdb_txn_t *t) {
    mtable_t *m = &g_m.t[below(M_TABLES)];
    unsigned  what = below(100);
    if (!m->there || (what < 1 && m->n > 100)) {
        if (m->there) {
            if (agreed(proven_tdb_drop_table(t, m->id), PROVEN_OK)) m->there = false;
            return;
        }
        proven_tdb_column_t d[M_COLS];
        static const char *const names[] = { "c0", "c1", "c2", "c3", "c4" };
        mtable_t *x = m;
        const unsigned n = 2 + below(4);
        proven_tdb_kind_t kind[M_COLS];
        proven_u32 flags[M_COLS], id = 0;
        for (unsigned i = 0; i < n; ++i) {
            kind[i] = (proven_tdb_kind_t)(1 + below(5));
            flags[i] = (below(2) ? PROVEN_TDB_NULLABLE : 0) | (below(3) == 0 ? PROVEN_TDB_HASH : 0);
            if (below(4) == 0 && kind[i] != PROVEN_TDB_BOOL) flags[i] |= PROVEN_TDB_UNIQUE;
            d[i] = (proven_tdb_column_t){ sv(names[i]), kind[i], flags[i] };
        }
        if (!agreed(proven_tdb_create_table(t, sv(m->name), d, n, &id), PROVEN_OK)) return;
        PROVEN_TEST_ASSERT(id == g_m.next_table, "table numbers go up by one", "");
        x->there = true;
        x->id = g_m.next_table++;
        x->ncols = n;
        x->n = 0;
        x->next = 1;
        memcpy(x->kind, kind, sizeof kind);
        memcpy(x->flags, flags, sizeof flags);
        return;
    }
    if (what < 50) {
        if (m->n == M_ROWS) return;
        mrow_t             r = { .id = m->next };
        proven_tdb_value_t v[M_COLS];
        unsigned           n = m->ncols;
        while (n && (m->flags[n - 1] & PROVEN_TDB_NULLABLE) && below(4) == 0) --n;
        proven_err_t want = PROVEN_OK;
        for (unsigned c = 0; c < m->ncols; ++c) {
            r.v[c] = c < n ? some(m->kind[c], m->flags[c] & PROVEN_TDB_NULLABLE) : (mval_t){ .kind = PROVEN_TDB_NULL };
            v[c] = give(&r.v[c]);
            if (taken(m, c, &r.v[c], NULL)) want = PROVEN_ERR_EXISTS;
        }
        proven_u64 id = 0;
        if (below(6) == 0) { /* under a number of the caller's */
            id = m->next + below(4);
            if (m->next > 1) IS(proven_tdb_insert_as(t, m->id, m->next - 1, v, n), PROVEN_ERR_EXISTS);
            if (!agreed(proven_tdb_insert_as(t, m->id, id, v, n), want)) return;
            r.id = id;
        } else {
            if (!agreed(proven_tdb_insert(t, m->id, v, n, &id), want)) return;
            PROVEN_TEST_ASSERT(id == m->next, "the next row number", "");
        }
        m->next = id + 1;
        m->r[m->n++] = r;
    } else if (what < 70) {
        const unsigned c = below(m->ncols);
        const mval_t   v = some(m->kind[c], m->flags[c] & PROVEN_TDB_NULLABLE);
        if (!m->n || below(20) == 0) {
            (void)agreed(proven_tdb_set(t, m->id, m->next, c, give(&v)), PROVEN_ERR_NOT_FOUND);
            return;
        }
        mrow_t *r = &m->r[below((unsigned)m->n)];
        if (agreed(proven_tdb_set(t, m->id, r->id, c, give(&v)), taken(m, c, &v, r) ? PROVEN_ERR_EXISTS : PROVEN_OK)) {
            /* A value equal to the old one is not written again: -0 and +0 differ in bits and are. */
            r->v[c] = v;
        }
    } else if (what < 85) {
        if (!m->n) return;
        const unsigned r = below((unsigned)m->n);
        if (!agreed(proven_tdb_delete(t, m->id, m->r[r].id), PROVEN_OK)) return;
        memmove(&m->r[r], &m->r[r + 1], (m->n - r - 1) * sizeof(mrow_t));
        --m->n;
    } else if (what < 95) {
        mcond_t           mc[4];
        proven_tdb_cond_t c[4];
        const unsigned    n = some_conds(m, mc, c, 2);
        const bool        del = below(3) == 0 && n;
        const unsigned    col = below(m->ncols);
        const mval_t      v = some(m->kind[col], m->flags[col] & PROVEN_TDB_NULLABLE);
        proven_u64        hit = 0, got = 0;
        bool              clash = false;
        for (size_t r = 0; r < m->n; ++r) hit += mmeets(&m->r[r], mc, n);
        for (size_t r = 0; r < m->n; ++r) /* a holder that is itself to be set does not save the others */
            if (!del && mmeets(&m->r[r], mc, n) && (taken(m, col, &v, &m->r[r]) || (hit > 1 && (m->flags[col] & PROVEN_TDB_UNIQUE) && v.kind != PROVEN_TDB_NULL))) clash = true;
        const proven_err_t e = del ? proven_tdb_delete_where(t, m->id, c, n, &got) : proven_tdb_update_where(t, m->id, c, n, col, give(&v), &got);
        if (!agreed(e, clash ? PROVEN_ERR_EXISTS : PROVEN_OK)) return;
        PROVEN_TEST_ASSERT(got == hit, "how many rows met the conditions", "");
        size_t to = 0;
        for (size_t r = 0; r < m->n; ++r) {
            const bool in = mmeets(&m->r[r], mc, n);
            if (in && del) continue;
            if (in) m->r[r].v[col] = v;
            if (to != r) m->r[to] = m->r[r];
            ++to;
        }
        m->n = to;
    } else if (what < 97) {
        if (m->ncols == M_COLS) return;
        char name[16];
        snprintf(name, sizeof name, "c%u", (unsigned)m->ncols);
        const proven_tdb_kind_t kind = (proven_tdb_kind_t)(1 + below(5));
        const proven_u32 flags = (below(2) ? PROVEN_TDB_NULLABLE : 0) | (below(2) ? PROVEN_TDB_HASH : 0) | (below(3) == 0 ? PROVEN_TDB_UNIQUE : 0);
        const mval_t v = some(kind, flags & PROVEN_TDB_NULLABLE);
        const proven_tdb_column_t d = { sv(name), kind, flags };
        const bool clash = (flags & PROVEN_TDB_UNIQUE) && v.kind != PROVEN_TDB_NULL && m->n > 1;
        if (!agreed(proven_tdb_add_column(t, m->id, &d, give(&v)), clash ? PROVEN_ERR_EXISTS : PROVEN_OK)) return;
        m->kind[m->ncols] = kind;
        m->flags[m->ncols] = flags;
        for (size_t r = 0; r < m->n; ++r) m->r[r].v[m->ncols] = v;
        ++m->ncols;
    } else if (agreed(proven_tdb_set_app_version(t, g_m.version + 3), PROVEN_OK)) g_m.version += 3;
}

static proven_err_t random_work(proven_tdb_txn_t *t, void *ctx) {
    work_t *w = (work_t *)ctx;
    for (unsigned i = 0; i < w->ops; ++i) {
        one_op(t);
        if (below(3) == 0) search(t);
    }
    if (below(8) == 0) compare_all(t);
    return w->answer;
}
static proven_err_t look(proven_tdb_txn_t *t, void *ctx) {
    (void)ctx;
    compare_all(t);
    for (int i = 0; i < 4; ++i) search(t);
    return PROVEN_OK;
}

/* Heap bytes in use: an undone transaction gives back all it took. */
static proven_size_t heap_bytes(const proven_tdb_t *db) {
    proven_size_t n = 0;
    for (proven_size_t i = 0; i < db->ntables; ++i) {
        const proven_tdb_table_t *t = ((proven_tdb_table_t *const *)(const void *)db->tables.p)[i];
        for (proven_u32 k = 0; k < t->ncols; ++k) n += tdb_cols(t)[k].heap_len;
    }
    return n;
}

/* Several transactions before one decision, and their changes hidden in between: as a server does it while the disk
 * is at work. Hidden, the tables are as before all of them, and from inside as well; shown again, as after. */
static unsigned g_hidden[2];
static void hidden(work_t *w, proven_size_t bytes) {
    static model_t start, now;
    start = g_m;
    for (unsigned k = 1 + below(3); k; --k) {
        w->ops = 1 + below(below(6) ? 12 : 60);
        w->answer = below(4) ? PROVEN_OK : PROVEN_ERR_CANCELLED;
        g_before = g_m;
        PROVEN_TEST_ASSERT(proven_tdb_internal_step(w->db, random_work, w) == w->answer, "a step gives the function's answer", "");
        if (w->answer != PROVEN_OK) g_m = g_before;
    }
    now = g_m;
    const proven_size_t after = heap_bytes(w->db);
    for (unsigned k = 1 + below(2); k; --k) {
        proven_tdb_internal_swap(w->db, true);
        g_m = start;
        PROVEN_TEST_ASSERT(heap_bytes(w->db) == bytes, "hidden, the heaps end where they did", "Inspect swap_one.");
        check_inside(w->db);
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_tdb_internal_look(w->db, look, NULL)), "a look at what was before", "");
        proven_tdb_internal_swap(w->db, false);
        g_m = now;
        PROVEN_TEST_ASSERT(heap_bytes(w->db) == after, "shown again, they end where they did", "Inspect swap_one.");
        check_inside(w->db);
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_tdb_internal_look(w->db, look, NULL)), "a look at what is now", "");
    }
    const bool fails = below(4) == 0;
    ++g_hidden[fails];
    PROVEN_TEST_ASSERT(proven_tdb_internal_settle(w->db, fails ? PROVEN_ERR_NO_SPACE : PROVEN_OK) == (fails ? PROVEN_ERR_IO : PROVEN_OK), "settled", "");
    if (!fails) return;
    g_m = start;
    PROVEN_TEST_ASSERT(w->db->failure == PROVEN_ERR_NO_SPACE && heap_bytes(w->db) == bytes, "undone together", "");
    w->db->failure = PROVEN_OK;
}

static void against_the_model(unsigned txns, unsigned one_in) {
    memset(&g_m, 0, sizeof g_m);
    g_m.next_table = 1;
    for (unsigned i = 0; i < M_TABLES; ++i) snprintf(g_m.t[i].name, sizeof g_m.t[i].name, "t%u", i);
    work_t w = { 0 };
    const long live = g_live;
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_tdb_open_memory(counting(), NULL, &w.db)), "a database", "");
    g_one_in = one_in;
    for (unsigned i = 0; i < txns; ++i) {
        w.ops = 1 + below(below(6) ? 12 : 120);
        w.answer = below(4) ? PROVEN_OK : PROVEN_ERR_CANCELLED;
        g_before = g_m;
        const proven_size_t bytes = heap_bytes(w.db);
        if (i % 3 == 2) {
            hidden(&w, bytes);
            check_inside(w.db);
            PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_tdb_run(w.db, look, NULL, PROVEN_TDB_READ_KEPT)), "a look", "");
            continue;
        }
        PROVEN_TEST_ASSERT(proven_tdb_run(w.db, random_work, &w, PROVEN_TDB_WRITE) == w.answer, "run gives the function's answer", "");
        if (w.answer != PROVEN_OK) {
            g_m = g_before;
            PROVEN_TEST_ASSERT(heap_bytes(w.db) == bytes, "an undone transaction gives its bytes back", "Inspect undo_one.");
        }
        check_inside(w.db);
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_tdb_run(w.db, look, NULL, PROVEN_TDB_READ)), "a look", "");
    }
    g_one_in = 0;
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(proven_tdb_close(w.db)) && g_live == live, "nothing left allocated", "");
}

/* ---- by hand ------------------------------------------------------------------------------- */


static proven_tdb_value_t T(const char *s) { return proven_tdb_text(sv(s)); }

typedef struct {
    proven_tdb_t *db;
    proven_tdb_txn_t *kept;
    proven_u32 t;
} hand_t;

static proven_err_t nested(proven_tdb_txn_t *t, void *ctx) {
    (void)t, (void)ctx;
    return PROVEN_OK;
}

static proven_err_t rules(proven_tdb_txn_t *t, void *ctx) {
    hand_t *h = (hand_t *)ctx;
    h->kept = t;
    IS(proven_tdb_run(h->db, nested, NULL, PROVEN_TDB_READ), PROVEN_ERR_INVALID_STATE);
    IS(proven_tdb_close(h->db), PROVEN_ERR_INVALID_STATE);
    const proven_tdb_column_t d[] = { { PROVEN_LIT("name"), PROVEN_TDB_TEXT, PROVEN_TDB_UNIQUE }, { PROVEN_LIT("n"), PROVEN_TDB_F64, PROVEN_TDB_NULLABLE } };
    proven_tdb_column_t bad = d[0];
    IS(proven_tdb_create_table(t, PROVEN_LIT(""), d, 2, &h->t), PROVEN_ERR_INVALID_ARG);
    IS(proven_tdb_create_table(t, PROVEN_LIT("u"), d, 0, &h->t), PROVEN_ERR_INVALID_ARG);
    bad.kind = PROVEN_TDB_NULL;
    IS(proven_tdb_create_table(t, PROVEN_LIT("u"), &bad, 1, &h->t), PROVEN_ERR_INVALID_ARG);
    bad = d[0];
    bad.flags = 8;
    IS(proven_tdb_create_table(t, PROVEN_LIT("u"), &bad, 1, &h->t), PROVEN_ERR_INVALID_ARG);
    const proven_tdb_column_t twice[] = { d[0], d[0] };
    IS(proven_tdb_create_table(t, PROVEN_LIT("u"), twice, 2, &h->t), PROVEN_ERR_EXISTS);
    OK(proven_tdb_create_table(t, PROVEN_LIT("u"), d, 2, &h->t));
    proven_u32 again, col;
    IS(proven_tdb_create_table(t, PROVEN_LIT("u"), d, 2, &again), PROVEN_ERR_EXISTS);
    OK(proven_tdb_column(t, h->t, PROVEN_LIT("n"), &col));
    PROVEN_TEST_ASSERT(col == 1, "a column by name", "");
    IS(proven_tdb_column(t, h->t, PROVEN_LIT("m"), &col), PROVEN_ERR_NOT_FOUND);
    proven_tdb_column_t info;
    OK(proven_tdb_column_info(t, h->t, 0, &info));
    PROVEN_TEST_ASSERT(info.flags == (PROVEN_TDB_UNIQUE | PROVEN_TDB_HASH) && info.kind == PROVEN_TDB_TEXT, "unique brings hash", "");

    proven_u64 row;
    proven_tdb_value_t v[2] = { T("kim"), proven_tdb_null() };
    OK(proven_tdb_insert(t, h->t, v, 2, &row));
    PROVEN_TEST_ASSERT(row == 1, "the first row is 1", "");
    IS(proven_tdb_insert(t, h->t, v, 2, &row), PROVEN_ERR_EXISTS);
    IS(proven_tdb_insert(t, h->t, v, 0, &row), PROVEN_ERR_INVALID_ARG); /* name may not be NULL */
    v[0] = proven_tdb_i64(3);
    IS(proven_tdb_insert(t, h->t, v, 1, &row), PROVEN_ERR_INVALID_ARG);
    v[0] = T("\xff");
    IS(proven_tdb_insert(t, h->t, v, 1, &row), PROVEN_ERR_INVALID_ENCODING);
    v[0] = proven_tdb_text((proven_u8str_view_t){ (const proven_byte_t *)"a\0b", 3 });
    IS(proven_tdb_insert(t, h->t, v, 1, &row), PROVEN_ERR_INVALID_ENCODING);
    v[0] = T("12345678901");
    IS(proven_tdb_insert(t, h->t, v, 1, &row), PROVEN_ERR_LIMIT); /* the option was 10 */
    v[0] = T("lee");
    v[1] = proven_tdb_f64((double)NAN);
    IS(proven_tdb_insert(t, h->t, v, 2, &row), PROVEN_ERR_INVALID_ARG);
    IS(proven_tdb_set(t, h->t, 1, 0, proven_tdb_null()), PROVEN_ERR_INVALID_ARG);
    IS(proven_tdb_set(t, h->t, 1, 2, v[0]), PROVEN_ERR_INVALID_ARG);
    IS(proven_tdb_set(t, h->t, 0, 0, v[0]), PROVEN_ERR_NOT_FOUND);
    IS(proven_tdb_set(t, h->t + 1, 1, 0, v[0]), PROVEN_ERR_NOT_FOUND);
    OK(proven_tdb_set(t, h->t, 1, 0, T("kim"))); /* its own value again */
    proven_tdb_cond_t c = { .column = 1, .op = PROVEN_TDB_EQ, .value = proven_tdb_null() };
    IS(proven_tdb_find_one(t, h->t, &c, 1, &row), PROVEN_ERR_INVALID_ARG);
    c.value = proven_tdb_f64(1);
    c.op = PROVEN_TDB_CONTAINS;
    IS(proven_tdb_find_one(t, h->t, &c, 1, &row), PROVEN_ERR_INVALID_ARG);
    proven_tdb_cond_t many[PROVEN_TDB_MAX_CONDS + 1];
    for (unsigned i = 0; i <= PROVEN_TDB_MAX_CONDS; ++i) many[i] = (proven_tdb_cond_t){ .column = 1, .op = PROVEN_TDB_IS_NULL };
    OK(proven_tdb_find_one(t, h->t, many, PROVEN_TDB_MAX_CONDS, &row));
    IS(proven_tdb_find_one(t, h->t, many, PROVEN_TDB_MAX_CONDS + 1, &row), PROVEN_ERR_INVALID_ARG);
    proven_tdb_rows_t rows;
    const proven_tdb_find_opts_t after = { .after_row = 1 };
    IS(proven_tdb_sorted(counting(), t, h->t, 0, false, NULL, 0, &after, &rows), PROVEN_ERR_INVALID_ARG);
    /* A row deleted in the transaction that made it, and its value free again. */
    v[1] = proven_tdb_f64(-0.0);
    OK(proven_tdb_insert(t, h->t, v, 2, &row));
    c = (proven_tdb_cond_t){ .column = 1, .op = PROVEN_TDB_EQ, .value = proven_tdb_f64(0.0) };
    OK(proven_tdb_find_one(t, h->t, &c, 1, &row));
    OK(proven_tdb_delete(t, h->t, row));
    IS(proven_tdb_delete(t, h->t, row), PROVEN_ERR_NOT_FOUND);
    v[1] = proven_tdb_null();
    OK(proven_tdb_insert(t, h->t, v, 2, &row));
    PROVEN_TEST_ASSERT(row == 3, "the deleted row's number is not used again", "");
    v[0] = T("park");
    IS(proven_tdb_insert_as(t, h->t, 0, v, 2), PROVEN_ERR_INVALID_ARG);
    IS(proven_tdb_insert_as(t, h->t, UINT64_MAX, v, 2), PROVEN_ERR_OVERFLOW);
    OK(proven_tdb_insert_as(t, h->t, UINT64_MAX - 1, v, 2));
    v[0] = T("choi");
    IS(proven_tdb_insert(t, h->t, v, 2, &row), PROVEN_ERR_OVERFLOW);
    OK(proven_tdb_get(t, h->t, UINT64_MAX - 1, 0, &v[0]));
    return PROVEN_OK;
}

static proven_err_t reading_only(proven_tdb_txn_t *t, void *ctx) {
    hand_t *h = (hand_t *)ctx;
    proven_tdb_value_t v = T("x");
    IS(proven_tdb_insert(t, h->t, &v, 1, NULL), PROVEN_ERR_INVALID_STATE);
    IS(proven_tdb_set(t, h->t, 1, 0, v), PROVEN_ERR_INVALID_STATE);
    IS(proven_tdb_delete(t, h->t, 1), PROVEN_ERR_INVALID_STATE);
    IS(proven_tdb_drop_table(t, h->t), PROVEN_ERR_INVALID_STATE);
    IS(proven_tdb_set_app_version(t, 1), PROVEN_ERR_INVALID_STATE);
    IS(proven_tdb_delete_where(t, h->t, NULL, 0, NULL), PROVEN_ERR_INVALID_STATE);
    return PROVEN_OK;
}

/* Values borrowed from the table that is being changed, through many moves of its heap. */
static proven_err_t borrowed(proven_tdb_txn_t *t, void *ctx) {
    (void)ctx;
    const proven_tdb_column_t d[] = { { PROVEN_LIT("a"), PROVEN_TDB_TEXT, 0 }, { PROVEN_LIT("b"), PROVEN_TDB_TEXT, PROVEN_TDB_HASH } };
    proven_u32 tab;
    proven_u64 row;
    OK(proven_tdb_create_table(t, PROVEN_LIT("b"), d, 2, &tab));
    proven_tdb_value_t v[2] = { T("first value"), T("second value") };
    OK(proven_tdb_insert(t, tab, v, 2, &row));
    for (int i = 0; i < 200; ++i) {
        proven_tdb_value_t g[2];
        OK(proven_tdb_get_row(t, tab, row, g, 2));
        const proven_tdb_value_t crossed[2] = { g[1], g[0] };
        OK(proven_tdb_insert(t, tab, crossed, 2, &row));
    }
    proven_u64 n;
    const proven_tdb_cond_t c = { .column = 0, .op = PROVEN_TDB_EQ, .value = T("second value") };
    OK(proven_tdb_count(t, tab, &c, 1, &n));
    PROVEN_TEST_ASSERT(n == 100, "every other row has them crossed", "");
    proven_tdb_value_t g;
    OK(proven_tdb_get(t, tab, 1, 1, &g));
    OK(proven_tdb_update_where(t, tab, NULL, 0, 1, g, &n));
    PROVEN_TEST_ASSERT(n == 201, "all rows matched", "");
    const proven_tdb_cond_t c2 = { .column = 1, .op = PROVEN_TDB_EQ, .value = T("second value") };
    OK(proven_tdb_count(t, tab, &c2, 1, &n));
    PROVEN_TEST_ASSERT(n == 201, "a borrowed value reaches every row", "Inspect proven_tdb_update_where.");
    return PROVEN_OK;
}

/* Text found in the whole heap at once, with deleted rows, empty texts and matches that only
 * exist across two rows; the same after a change takes a cell out of the heap's order, and after
 * the heap is written again. */
typedef struct {
    proven_u32 t;
    int        step;
    unsigned   seen;
    const proven_tdb_t *db;
} text_t;

static proven_err_t texts(proven_tdb_txn_t *t, void *ctx) {
    text_t *x = (text_t *)ctx;
    static char buf[64];
    if (x->step == 0) {
        const proven_tdb_column_t d = { PROVEN_LIT("s"), PROVEN_TDB_TEXT, PROVEN_TDB_NULLABLE };
        OK(proven_tdb_create_table(t, PROVEN_LIT("s"), &d, 1, &x->t));
        for (int i = 0; i < 3000; ++i) { /* "...ab" before "ba...": "abba" lies across rows only */
            snprintf(buf, sizeof buf, i % 3 == 0 ? "ba row %d end ab" : i % 3 == 1 ? "ba %d needle %d ab" : "", i, i);
            proven_tdb_value_t v = i % 6 == 5 ? proven_tdb_null() : T(buf);
            OK(proven_tdb_insert(t, x->t, &v, 1, NULL));
        }
    }
    if (x->step == 1) /* 600 rows go: too few for compaction, so their texts stay in the heap */
        for (proven_u64 r = 1; r <= 600; ++r) OK(proven_tdb_delete(t, x->t, r));
    if (x->step == 2) OK(proven_tdb_set(t, x->t, 700, 0, T("a needle put in")));
    if (x->step == 3) {
        for (int i = 0; i < 3; ++i)
            OK(proven_tdb_update_where(t, x->t, &(proven_tdb_cond_t){ .column = 0, .op = PROVEN_TDB_PREFIX, .value = T(i ? "x" : "ba") }, 1, 0,
                                       T(i % 2 ? "xy needle" : "xx needle"), NULL));
    }
    proven_u64 n;
    const proven_tdb_cond_t across = { .column = 0, .op = PROVEN_TDB_CONTAINS, .value = T("abba") }, needle = { .column = 0, .op = PROVEN_TDB_CONTAINS, .value = T("needle") };
    OK(proven_tdb_count(t, x->t, &across, 1, &n));
    PROVEN_TEST_ASSERT(n == 0, "no match across two rows", "Inspect walk_heap in db/src/tdb_query.c.");
    OK(proven_tdb_count(t, x->t, &needle, 1, &n));
    x->seen = (unsigned)n;
    return PROVEN_OK;
}

static proven_u32 moved(const text_t *x) { return tdb_cols(proven_tdb_internal_table(x->db, x->t))[0].nmoved; }

static void whole_heap(void) {
    proven_tdb_t *db;
    OK(proven_tdb_open_memory(counting(), NULL, &db));
    text_t x = { .db = db };
    OK(proven_tdb_run(db, texts, &x, PROVEN_TDB_WRITE));
    PROVEN_TEST_ASSERT(x.seen == 1000 && !moved(&x), "every third row", "");
    x.step = 1;
    OK(proven_tdb_run(db, texts, &x, PROVEN_TDB_WRITE));
    PROVEN_TEST_ASSERT(x.seen == 800 && !moved(&x) && proven_tdb_internal_table(db, x.t)->nrows == 3000, "deleted rows' texts are passed over", "");
    x.step = 2;
    OK(proven_tdb_run(db, texts, &x, PROVEN_TDB_WRITE));
    PROVEN_TEST_ASSERT(x.seen == 801 && moved(&x) == 1, "after a change, that row by itself", "");
    x.step = 3;
    OK(proven_tdb_run(db, texts, &x, PROVEN_TDB_WRITE));
    PROVEN_TEST_ASSERT(x.seen == 1600 && !moved(&x), "counted beside the old texts; then the commit wrote the heap again", "");
    x.step = 4; /* the new heap */
    OK(proven_tdb_run(db, texts, &x, PROVEN_TDB_READ));
    PROVEN_TEST_ASSERT(x.seen == 1600, "the same afterwards", "");
    OK(proven_tdb_close(db));
}

/* Some hundreds of rows, more and more of them changed: the sweep with the moved cells between must
 * answer as the comparison row by row, which a condition before it asks for. */
typedef struct {
    proven_u32    t;
    unsigned      ops, swept;
    proven_err_t  answer;
    const proven_tdb_t *db;
} moving_t;

static proven_tdb_value_t some_letters(char *buf) { /* few letters, so that matches are many and run across rows */
    const unsigned n = below(8) ? below(24) : 0;
    for (unsigned i = 0; i < n; ++i) buf[i] = (char)('a' + below(3));
    return proven_tdb_text((proven_u8str_view_t){ .ptr = (const proven_byte_t *)buf, .size = n });
}

static proven_err_t moving(proven_tdb_txn_t *t, void *ctx) {
    moving_t *x = (moving_t *)ctx;
    char buf[32];
    if (!x->t) {
        const proven_tdb_column_t d = { PROVEN_LIT("s"), PROVEN_TDB_TEXT, PROVEN_TDB_NULLABLE };
        OK(proven_tdb_create_table(t, PROVEN_LIT("s"), &d, 1, &x->t));
        for (int i = 0; i < 500; ++i) {
            const proven_tdb_value_t v = some_letters(buf);
            OK(proven_tdb_insert(t, x->t, &v, 1, NULL));
        }
    }
    proven_tdb_table_info_t info;
    for (unsigned i = 0; i < x->ops; ++i) {
        OK(proven_tdb_table_info(t, x->t, &info));
        const proven_u64 row = below(6) ? 1 + rnd() % (info.next_row - 1) : info.next_row - 1;
        const unsigned what = below(20);
        const proven_tdb_value_t v = below(12) ? some_letters(buf) : proven_tdb_null();
        proven_err_t e = PROVEN_OK;
        if (what < 2) e = proven_tdb_insert(t, x->t, &v, 1, NULL);
        else if (what < 4) e = proven_tdb_delete(t, x->t, row);
        else e = proven_tdb_set(t, x->t, row, 0, v);
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(e) || e == PROVEN_ERR_NOT_FOUND, "a change", proven_err_name(e));
    }
    OK(proven_tdb_table_info(t, x->t, &info));
    const proven_tdb_col_t *c = &tdb_cols(proven_tdb_internal_table(x->db, x->t))[0];
    x->swept += c->nmoved && c->heap_len - c->live_bytes <= c->heap_len / 2;
    for (int k = 0; k < 6; ++k) {
        const proven_size_t n = 1 + below(4);
        for (proven_size_t i = 0; i < n; ++i) buf[i] = (char)('a' + below(3));
        const proven_tdb_cond_t holds = { .column = 0, .op = PROVEN_TDB_CONTAINS, .value = proven_tdb_text((proven_u8str_view_t){ .ptr = (const proven_byte_t *)buf, .size = n }) };
        const proven_tdb_cond_t both[2] = { { .column = 0, .op = PROVEN_TDB_NOT_NULL }, holds };
        const proven_tdb_find_opts_t o = { .after_row = below(2) ? rnd() % info.next_row : 0, .limit = below(2) ? 1 + below(9) : 0, .skip = below(3) ? 0 : below(5) };
        proven_tdb_rows_t a, b;
        OK(proven_tdb_find(counting(), t, x->t, &holds, 1, &o, &a));
        OK(proven_tdb_find(counting(), t, x->t, both, 2, &o, &b));
        PROVEN_TEST_ASSERT(a.count == b.count && (!a.count || memcmp(a.ids, b.ids, a.count * sizeof *a.ids) == 0), "the sweep answers as row by row, in the same order", "Inspect walk_heap and walk_moved in db/src/tdb_query.c.");
        proven_u64 na, nb, fa = 0, fb = 0;
        OK(proven_tdb_count(t, x->t, &holds, 1, &na));
        OK(proven_tdb_count(t, x->t, both, 2, &nb));
        const proven_err_t ea = proven_tdb_find_one(t, x->t, &holds, 1, &fa), eb = proven_tdb_find_one(t, x->t, both, 2, &fb);
        PROVEN_TEST_ASSERT(na == nb && ea == eb && fa == fb, "the same count, and the same first row", "");
        proven_tdb_rows_destroy(&a);
        proven_tdb_rows_destroy(&b);
    }
    return x->answer;
}

static void moved_cells(void) {
    unsigned swept = 0, rewritten = 0;
    for (int round = 0; round < 60; ++round) {
        proven_tdb_t *db;
        OK(proven_tdb_open_memory(counting(), NULL, &db));
        moving_t x = { .db = db };
        proven_u32 before = 0;
        for (int i = 0; i < 60; ++i) {
            x.ops = i ? below(below(4) ? 6 : 200) : 0;
            x.answer = i && !below(4) ? PROVEN_ERR_CANCELLED : PROVEN_OK;
            PROVEN_TEST_ASSERT(proven_tdb_run(db, moving, &x, PROVEN_TDB_WRITE) == x.answer, "run gives the function's answer", "");
            const proven_u32 now = tdb_cols(proven_tdb_internal_table(db, x.t))[0].nmoved;
            if (x.answer != PROVEN_OK) PROVEN_TEST_ASSERT(now == before, "an undone transaction moves no cell", "Inspect TDB_U_SET in undo_one.");
            rewritten += before && !now;
            before = now;
            check_inside(db);
        }
        swept += x.swept;
        OK(proven_tdb_close(db));
    }
    PROVEN_TEST_INFO("{} sweeps with moved cells, {} times the heap was written again", PROVEN_ARG(swept), PROVEN_ARG(rewritten));
    PROVEN_TEST_ASSERT(swept > 100 && rewritten > 5, "both ways were taken, and the heap was written again", "");
}

/* ---- replacing within texts ---- */

/* The text with every `what` replaced, byte by byte; gives the number of places. */
static unsigned plainly(const char *in, const char *what, const char *with, char *out) {
    unsigned k = 0;
    while (*in) {
        if (strncmp(in, what, strlen(what)) == 0) {
            memcpy(out, with, strlen(with));
            out += strlen(with);
            in += strlen(what);
            ++k;
        } else *out++ = *in++;
    }
    *out = 0;
    return k;
}

typedef struct { proven_tdb_t *db; unsigned clashes, chains; } replacing_t;

static bool holds_text(proven_tdb_txn_t *t, proven_u32 tab, proven_u64 row, const char *s) {
    proven_tdb_value_t g;
    OK(proven_tdb_get(t, tab, row, 0, &g));
    return g.kind == PROVEN_TDB_TEXT && g.as.text.size == strlen(s) && (!*s || memcmp(g.as.text.ptr, s, strlen(s)) == 0);
}

static proven_err_t replace_rules(proven_tdb_txn_t *t, void *ctx) {
    (void)ctx;
    const proven_tdb_column_t d[] = { { PROVEN_LIT("s"), PROVEN_TDB_TEXT, PROVEN_TDB_NULLABLE }, { PROVEN_LIT("n"), PROVEN_TDB_I64, 0 }, { PROVEN_LIT("b"), PROVEN_TDB_BLOB, PROVEN_TDB_NULLABLE } };
    proven_u32 tab;
    OK(proven_tdb_create_table(t, PROVEN_LIT("r"), d, 3, &tab));
    static const char *const IN[] = { "aaa", "xaay", "", "none", "aa", "ends aa" };
    for (int i = 0; i < 6; ++i) OK(proven_tdb_insert(t, tab, (proven_tdb_value_t[]){ T(IN[i]), proven_tdb_i64(i) }, 2, NULL));
    OK(proven_tdb_insert(t, tab, (proven_tdb_value_t[]){ proven_tdb_null(), proven_tdb_i64(6) }, 2, NULL));
    proven_u64 n = 77;
    const proven_u8str_view_t aa = PROVEN_LIT("aa"), b = PROVEN_LIT("b"), none = { 0 };
    IS(proven_tdb_replace_text(t, tab, NULL, 0, 0, none, b, &n), PROVEN_ERR_INVALID_ARG);
    IS(proven_tdb_replace_text(t, tab, NULL, 0, 1, aa, b, &n), PROVEN_ERR_INVALID_ARG);
    IS(proven_tdb_replace_text(t, tab, NULL, 0, 2, aa, b, &n), PROVEN_ERR_INVALID_ARG);
    IS(proven_tdb_replace_text(t, tab, NULL, 0, 3, aa, b, &n), PROVEN_ERR_INVALID_ARG);
    IS(proven_tdb_replace_text(t, tab, NULL, 1, 0, aa, b, &n), PROVEN_ERR_INVALID_ARG);
    IS(proven_tdb_replace_text(t, tab + 1, NULL, 0, 0, aa, b, &n), PROVEN_ERR_NOT_FOUND);
    IS(proven_tdb_replace_text(t, tab, NULL, 0, 0, aa, PROVEN_LIT("\xff"), &n), PROVEN_ERR_INVALID_ENCODING);
    IS(proven_tdb_replace_text(t, tab, NULL, 0, 0, PROVEN_LIT("\xff"), b, &n), PROVEN_ERR_INVALID_ENCODING);
    PROVEN_TEST_ASSERT(n == 77, "a refused call leaves the count alone", "");
    /* Row 2 would be too long (the limit is 10): row 1, done before it, is put back. */
    IS(proven_tdb_replace_text(t, tab, NULL, 0, 0, aa, PROVEN_LIT("123456789"), &n), PROVEN_ERR_LIMIT);
    PROVEN_TEST_ASSERT(holds_text(t, tab, 1, "aaa") && holds_text(t, tab, 2, "xaay"), "in all or in none", "");
    /* As many conditions as there may be: none is left for the engine's own. */
    proven_tdb_cond_t full[PROVEN_TDB_MAX_CONDS + 1];
    for (unsigned i = 0; i <= PROVEN_TDB_MAX_CONDS; ++i) full[i] = (proven_tdb_cond_t){ .column = 1, .op = PROVEN_TDB_GE, .value = proven_tdb_i64(5) };
    OK(proven_tdb_replace_text(t, tab, full, PROVEN_TDB_MAX_CONDS, 0, aa, none, &n));
    PROVEN_TEST_ASSERT(n == 1 && holds_text(t, tab, 6, "ends ") && holds_text(t, tab, 5, "aa"), "only where the conditions hold", "");
    IS(proven_tdb_replace_text(t, tab, full, PROVEN_TDB_MAX_CONDS + 1, 0, aa, b, &n), PROVEN_ERR_INVALID_ARG);
    /* Both texts borrowed from the heap that the call itself moves. */
    proven_tdb_value_t g, w;
    OK(proven_tdb_get(t, tab, 5, 0, &g));
    OK(proven_tdb_get(t, tab, 4, 0, &w));
    OK(proven_tdb_replace_text(t, tab, NULL, 0, 0, g.as.text, w.as.text, &n));
    PROVEN_TEST_ASSERT(n == 3 && holds_text(t, tab, 1, "nonea") && holds_text(t, tab, 2, "xnoney") && holds_text(t, tab, 3, "") && holds_text(t, tab, 5, "none"), "from the left, without overlap", "");
    OK(proven_tdb_replace_text(t, tab, NULL, 0, 0, PROVEN_LIT("n"), PROVEN_LIT("nn"), NULL));
    PROVEN_TEST_ASSERT(holds_text(t, tab, 4, "nnonne"), "what was put in is not searched again", "");
    OK(proven_tdb_replace_text(t, tab, NULL, 0, 0, PROVEN_LIT("zz"), b, &n));
    PROVEN_TEST_ASSERT(n == 0, "nowhere is no error", "");
    return PROVEN_OK;
}

/* A unique column of short texts of two letters, so that new texts often equal others' old ones:
 * EXISTS exactly when the end would hold two alike. */
static proven_err_t replace_unique(proven_tdb_txn_t *t, void *ctx) {
    replacing_t *x = (replacing_t *)ctx;
    const proven_tdb_column_t d[] = { { PROVEN_LIT("s"), PROVEN_TDB_TEXT, PROVEN_TDB_UNIQUE }, { PROVEN_LIT("n"), PROVEN_TDB_I64, 0 } };
    proven_u32 tab;
    OK(proven_tdb_create_table(t, PROVEN_LIT("u"), d, 2, &tab));
    char was[6][8], now[6][32], what[4], with[4];
    unsigned rows = 0;
    const unsigned nw = 1 + below(3), nt = below(4), least = below(3) ? 0 : below(5);
    for (unsigned k = 0; k < nw; ++k) what[k] = (char)('a' + below(2));
    for (unsigned k = 0; k < nt; ++k) with[k] = (char)('a' + below(2));
    what[nw] = with[nt] = 0;
    for (int i = 0; i < 6; ++i) {
        const unsigned n = below(6);
        for (unsigned k = 0; k < n; ++k) was[rows][k] = (char)('a' + below(2));
        was[rows][n] = 0;
        if (rows && below(2)) { /* what the row before it will be */
            (void)plainly(was[rows - 1], what, with, now[rows]);
            if (strlen(now[rows]) < sizeof was[rows]) strcpy(was[rows], now[rows]);
        }
        const proven_err_t e = proven_tdb_insert(t, tab, (proven_tdb_value_t[]){ T(was[rows]), proven_tdb_i64(rows) }, 2, NULL);
        if (e == PROVEN_ERR_EXISTS) continue;
        OK(e);
        ++rows;
    }
    unsigned places = 0;
    bool clash = false, chain = false;
    for (unsigned r = 0; r < rows; ++r) {
        if (r >= least) places += plainly(was[r], what, with, now[r]);
        else strcpy(now[r], was[r]);
    }
    for (unsigned r = 0; r < rows; ++r)
        for (unsigned s = 0; s < rows; ++s) {
            clash |= r != s && strcmp(now[r], now[s]) == 0;
            chain |= r < s && strcmp(now[r], was[s]) == 0;
        }
    proven_u64 n = 0;
    const proven_tdb_cond_t c = { .column = 1, .op = PROVEN_TDB_GE, .value = proven_tdb_i64(least) };
    const proven_err_t e = proven_tdb_replace_text(t, tab, &c, 1, 0, sv(what), sv(with), &n);
    PROVEN_TEST_ASSERT(e == (clash ? PROVEN_ERR_EXISTS : PROVEN_OK) && (clash || n == places), "two alike only as the end has them", "Inspect proven_tdb_replace_text in db/src/tdb_store.c.");
    for (unsigned r = 0; r < rows; ++r) {
        PROVEN_TEST_ASSERT(holds_text(t, tab, r + 1, clash ? was[r] : now[r]), "every text as by hand", "");
        proven_u64 row = 0;
        OK(proven_tdb_find_one(t, tab, &(proven_tdb_cond_t){ .column = 0, .op = PROVEN_TDB_EQ, .value = T(clash ? was[r] : now[r]) }, 1, &row));
        PROVEN_TEST_ASSERT(row == r + 1, "and its index finds it", "");
    }
    x->clashes += clash;
    x->chains += chain && !clash;
    return below(2) ? PROVEN_OK : PROVEN_ERR_CANCELLED;
}

/* Long texts, and both arguments borrowed from them: every buffer on the way grows and moves. */
static proven_err_t replace_long(proven_tdb_txn_t *t, void *ctx) {
    (void)ctx;
    const proven_tdb_column_t d = { PROVEN_LIT("s"), PROVEN_TDB_TEXT, 0 };
    proven_u32 tab;
    OK(proven_tdb_create_table(t, PROVEN_LIT("l"), &d, 1, &tab));
    static char in[2048], out[8192];
    OK(proven_tdb_insert(t, tab, (proven_tdb_value_t[]){ T("needle") }, 1, NULL));
    OK(proven_tdb_insert(t, tab, (proven_tdb_value_t[]){ T("something much longer") }, 1, NULL));
    for (int i = 1; i <= 60; ++i) {
        in[0] = 0;
        for (int k = 0; k < i; ++k) strcat(in, k % 2 ? "a needle, " : "hay and hay; ");
        OK(proven_tdb_insert(t, tab, (proven_tdb_value_t[]){ T(in) }, 1, NULL));
    }
    proven_tdb_value_t what, with;
    proven_u64 n = 0, sum = 1;
    OK(proven_tdb_get(t, tab, 1, 0, &what));
    OK(proven_tdb_get(t, tab, 2, 0, &with));
    OK(proven_tdb_replace_text(t, tab, NULL, 0, 0, what.as.text, with.as.text, &n));
    for (int i = 1; i <= 60; ++i) {
        in[0] = 0;
        for (int k = 0; k < i; ++k) strcat(in, k % 2 ? "a needle, " : "hay and hay; ");
        sum += plainly(in, "needle", "something much longer", out);
        PROVEN_TEST_ASSERT(holds_text(t, tab, (proven_u64)i + 2, out), "a long text as by hand", "Inspect the stash in proven_tdb_replace_text.");
    }
    PROVEN_TEST_ASSERT(n == sum && holds_text(t, tab, 1, "something much longer"), "every place counted", "");
    return PROVEN_OK;
}

static void replacing(void) {
    const proven_tdb_options_t o = { .max_value_bytes = 10 };
    replacing_t x = { 0 };
    OK(proven_tdb_open_memory(counting(), &o, &x.db));
    OK(proven_tdb_run(x.db, replace_rules, NULL, PROVEN_TDB_WRITE));
    check_inside(x.db);
    OK(proven_tdb_close(x.db));
    OK(proven_tdb_open_memory(counting(), NULL, &x.db));
    OK(proven_tdb_run(x.db, replace_long, NULL, PROVEN_TDB_WRITE));
    check_inside(x.db);
    OK(proven_tdb_close(x.db));
    for (int i = 0; i < 4000; ++i) {
        OK(proven_tdb_open_memory(counting(), NULL, &x.db));
        const proven_err_t e = proven_tdb_run(x.db, replace_unique, &x, PROVEN_TDB_WRITE);
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(e) || e == PROVEN_ERR_CANCELLED, "kept or undone", "");
        check_inside(x.db);
        OK(proven_tdb_close(x.db));
    }
    PROVEN_TEST_INFO("{} replacements refused, {} that pass through a text another row still has", PROVEN_ARG(x.clashes), PROVEN_ARG(x.chains));
    PROVEN_TEST_ASSERT(x.clashes > 100 && x.chains > 100, "both were met", "");
}

static void by_hand(void) {
    const long live = g_live;
    hand_t h = { 0 };
    const proven_tdb_options_t o = { .max_value_bytes = 10 };
    IS(proven_tdb_open_memory((proven_allocator_t){ 0 }, &o, &h.db), PROVEN_ERR_INVALID_ARG);
    OK(proven_tdb_close(NULL));
    OK(proven_tdb_open_memory(counting(), &o, &h.db));
    OK(proven_tdb_run(h.db, rules, &h, PROVEN_TDB_WRITE));
    proven_u32 ver;
    IS(proven_tdb_app_version(h.kept, &ver), PROVEN_ERR_INVALID_STATE);
    IS(proven_tdb_insert(h.kept, h.t, NULL, 0, NULL), PROVEN_ERR_INVALID_STATE);
    OK(proven_tdb_run(h.db, reading_only, &h, PROVEN_TDB_READ));
    check_inside(h.db);
    OK(proven_tdb_close(h.db));
    OK(proven_tdb_open_memory(counting(), NULL, &h.db));
    OK(proven_tdb_run(h.db, borrowed, NULL, PROVEN_TDB_WRITE));
    check_inside(h.db);
    OK(proven_tdb_close(h.db));
    whole_heap();
    moved_cells();
    replacing();
    PROVEN_TEST_ASSERT(g_live == live, "nothing left allocated", "");
}

/* ---- each allocation in turn --------------------------------------------------------------- */

static proven_err_t script(proven_tdb_txn_t *t, void *ctx) {
    (void)ctx;
    const proven_tdb_column_t d[] = { { PROVEN_LIT("k"), PROVEN_TDB_TEXT, PROVEN_TDB_UNIQUE }, { PROVEN_LIT("g"), PROVEN_TDB_I64, PROVEN_TDB_HASH | PROVEN_TDB_NULLABLE } };
    const proven_tdb_column_t more = { PROVEN_LIT("m"), PROVEN_TDB_BLOB, PROVEN_TDB_HASH };
    proven_u32 tab;
    proven_err_t e = proven_tdb_create_table(t, PROVEN_LIT("s"), d, 2, &tab);
    char name[24];
    for (int i = 0; i < 90 && PROVEN_IS_OK(e); ++i) {
        snprintf(name, sizeof name, "name %d", i);
        const proven_tdb_value_t v[2] = { T(name), proven_tdb_i64(i % 5) };
        e = proven_tdb_insert(t, tab, v, 2, NULL);
    }
    if (PROVEN_IS_OK(e)) e = proven_tdb_add_column(t, tab, &more, proven_tdb_blob((proven_mem_view_t){ (const proven_byte_t *)"\0\1", 2 }));
    proven_tdb_rows_t rows; /* the first search here: the list it keeps is not there yet */
    if (PROVEN_IS_OK(e)) e = proven_tdb_sorted(counting(), t, tab, 1, true, NULL, 0, &(proven_tdb_find_opts_t){ .skip = 2, .limit = 3 }, &rows);
    if (PROVEN_IS_OK(e)) {
        PROVEN_TEST_ASSERT(rows.count == 3 && rows.ids[0] == 15 && rows.ids[2] == 25, "the third to fifth row of the greatest group", "Inspect take_best in db/src/tdb_query.c.");
        proven_tdb_rows_destroy(&rows);
    }
    if (PROVEN_IS_OK(e)) e = proven_tdb_replace_text(t, tab, NULL, 0, 0, PROVEN_LIT("name"), PROVEN_LIT("a longer name, past what the heap had room for"), NULL);
    const proven_tdb_cond_t c = { .column = 1, .op = PROVEN_TDB_LE, .value = proven_tdb_i64(2) };
    if (PROVEN_IS_OK(e)) e = proven_tdb_update_where(t, tab, &c, 1, 1, proven_tdb_i64(9), NULL);
    if (PROVEN_IS_OK(e)) e = proven_tdb_delete_where(t, tab, &(proven_tdb_cond_t){ .column = 1, .op = PROVEN_TDB_EQ, .value = proven_tdb_i64(9) }, 1, NULL);
    if (PROVEN_IS_OK(e)) e = proven_tdb_sorted(counting(), t, tab, 0, true, NULL, 0, NULL, &rows);
    if (PROVEN_IS_OK(e)) {
        PROVEN_TEST_ASSERT(rows.count == 36, "two groups of five are left", "");
        proven_tdb_rows_destroy(&rows);
    }
    return e;
}

static void each_allocation(void) {
    const long live = g_live;
    int k = 0;
    for (;; ++k) {
        proven_tdb_t *db;
        g_countdown = k;
        proven_err_t e = proven_tdb_open_memory(counting(), NULL, &db);
        if (PROVEN_IS_OK(e)) {
            e = proven_tdb_run(db, script, NULL, PROVEN_TDB_WRITE);
            g_countdown = -1;
            check_inside(db);
            PROVEN_TEST_ASSERT(db->ntables == (PROVEN_IS_OK(e) ? 1u : 0u) && db->nundo == 0, "all or nothing", "");
            if (!PROVEN_IS_OK(e)) OK(proven_tdb_run(db, script, NULL, PROVEN_TDB_WRITE)); /* and it still works */
            OK(proven_tdb_close(db));
        }
        g_countdown = -1;
        PROVEN_TEST_ASSERT(g_live == live, "nothing left allocated", "");
        if (PROVEN_IS_OK(e)) break;
        IS(e, PROVEN_ERR_NOMEM);
        PROVEN_TEST_ASSERT(k < 2000, "the script ends", "");
    }
    PROVEN_TEST_ASSERT(k > 30, "many allocations were made to fail", "");
    PROVEN_TEST_INFO("{} allocations failed in turn", PROVEN_ARG(k));
}

int main(void) {
    PROVEN_TEST_SUITE("tests/test_unit_tdb", "Verify the transactional tables of proven_db (RFC-0074 phase 1).",
                      "Inspect db/src/tdb_store.c (rows, indexes, undo), db/src/tdb_query.c (searches) and db/src/tdb.c.");
    g_heap = proven_heap_allocator();
    PROVEN_TEST_SECTION("the rules", "Refusals, borrowed values, text search over the whole heap.", "The failing call is printed.");
    by_hand();
    PROVEN_TEST_SECTION("the model", "Random transactions, a quarter of them undone.", "Lower the number of transactions to find the first that differs.");
    against_the_model(1500, 0);
    PROVEN_TEST_SECTION("the model, memory failing", "The same with one allocation in 4 refused.", "");
    against_the_model(1500, 4);
    PROVEN_TEST_INFO("{} operations, {} refused for memory, {} for an equal value; {} searches gave {} rows", PROVEN_ARG((proven_u64)g_done),
                     PROVEN_ARG((proven_u64)g_nomem), PROVEN_ARG((proven_u64)g_exists), PROVEN_ARG((proven_u64)g_searches), PROVEN_ARG((proven_u64)g_found));
    PROVEN_TEST_ASSERT(g_done > 20000 && g_nomem > 300 && g_exists > 300 && g_searches > 5000 && g_found > 10000, "every path was taken often", "");
    PROVEN_TEST_SECTION("each allocation in turn", "A fixed script with its k-th allocation and all later ones refused.", "");
    each_allocation();
    PROVEN_TEST_PASS("the tables of proven_db behave as RFC-0074 defines.");
    return 0;
}
