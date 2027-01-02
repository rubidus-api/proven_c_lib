/* SPDX-License-Identifier: MIT */
/* tdb_query.c - conditions and searches (RFC-0074 4.3, 4.4). */

#include "proven_internal_tdb.h"
#include "proven/algorithm.h"
#include "proven/bit.h"
#include "../../platform/proven_sys_mem.h"

/* A condition made ready. Numbers of every kind are one range of integers, or its outside. */
typedef struct {
    const proven_tdb_col_t   *c;
    proven_tdb_op_t    op;
    bool               bytes, outside;
    proven_i64         lo, hi;
    proven_mem_view_t  v, v2;
    const proven_tdb_value_t *value; /* for the index */
} proven_tdb_ready_t;

#define I64_LOW  ((proven_i64)-0x7fffffffffffffff - 1)
#define I64_HIGH ((proven_i64)0x7fffffffffffffff)

static proven_err_t check_operand(const proven_tdb_col_t *c, const proven_tdb_value_t *v) {
    if (v->kind != c->kind) return PROVEN_ERR_INVALID_ARG;
    if (v->kind == PROVEN_TDB_F64 && v->as.f64 != v->as.f64) return PROVEN_ERR_INVALID_ARG;
    const proven_mem_view_t b = proven_tdb_internal_bytes(v);
    return b.size && !b.ptr ? PROVEN_ERR_INVALID_ARG : PROVEN_OK;
}

static proven_err_t make_ready(const proven_tdb_table_t *t, const proven_tdb_cond_t *d, proven_tdb_ready_t *r) {
    if (d->column >= t->ncols || d->op < PROVEN_TDB_EQ || d->op > PROVEN_TDB_CONTAINS) return PROVEN_ERR_INVALID_ARG;
    const proven_tdb_col_t *c = &tdb_cols(t)[d->column];
    *r = (proven_tdb_ready_t){ .c = c, .op = d->op, .bytes = tdb_is_bytes(c->kind), .value = &d->value };
    if (d->op == PROVEN_TDB_IS_NULL || d->op == PROVEN_TDB_NOT_NULL) return PROVEN_OK;
    if (!PROVEN_IS_OK(check_operand(c, &d->value))) return PROVEN_ERR_INVALID_ARG;
    if (d->op == PROVEN_TDB_BETWEEN && !PROVEN_IS_OK(check_operand(c, &d->value2))) return PROVEN_ERR_INVALID_ARG;
    if (r->bytes) {
        r->v = proven_tdb_internal_bytes(&d->value);
        if (d->op == PROVEN_TDB_BETWEEN) r->v2 = proven_tdb_internal_bytes(&d->value2);
        return PROVEN_OK;
    }
    const proven_i64 k = tdb_order(c->kind, proven_tdb_internal_number(&d->value));
    bool none = false;
    r->lo = I64_LOW;
    r->hi = I64_HIGH;
    switch (d->op) {
        case PROVEN_TDB_EQ: r->lo = r->hi = k; break;
        case PROVEN_TDB_NE: r->lo = r->hi = k; r->outside = true; break;
        case PROVEN_TDB_LE: r->hi = k; break;
        case PROVEN_TDB_GE: r->lo = k; break;
        case PROVEN_TDB_LT: none = k == I64_LOW; r->hi = none ? k : k - 1; break;
        case PROVEN_TDB_GT: none = k == I64_HIGH; r->lo = none ? k : k + 1; break;
        case PROVEN_TDB_BETWEEN:
            r->lo = k;
            r->hi = tdb_order(c->kind, proven_tdb_internal_number(&d->value2));
            break;
        default: return PROVEN_ERR_INVALID_ARG; /* PREFIX, CONTAINS: bytes alone */
    }
    if (none) r->lo = 1, r->hi = 0;
    return PROVEN_OK;
}

static proven_u8str_view_t as_text(proven_mem_view_t b) { return (proven_u8str_view_t){ .ptr = b.ptr, .size = b.size }; }

static bool meets_bytes(const proven_tdb_ready_t *r, proven_u32 pos) {
    const proven_mem_view_t b = tdb_cell_bytes(r->c, pos);
    switch (r->op) {
        case PROVEN_TDB_EQ: return b.size == r->v.size && proven_tdb_internal_compare(b, r->v) == 0;
        case PROVEN_TDB_NE: return b.size != r->v.size || proven_tdb_internal_compare(b, r->v) != 0;
        case PROVEN_TDB_LT: return proven_tdb_internal_compare(b, r->v) < 0;
        case PROVEN_TDB_LE: return proven_tdb_internal_compare(b, r->v) <= 0;
        case PROVEN_TDB_GT: return proven_tdb_internal_compare(b, r->v) > 0;
        case PROVEN_TDB_GE: return proven_tdb_internal_compare(b, r->v) >= 0;
        case PROVEN_TDB_BETWEEN: return proven_tdb_internal_compare(b, r->v) >= 0 && proven_tdb_internal_compare(b, r->v2) <= 0;
        case PROVEN_TDB_PREFIX: return !r->v.size || (b.size >= r->v.size && proven_sys_mem_cmp(b.ptr, r->v.ptr, r->v.size) == 0);
        case PROVEN_TDB_CONTAINS:
            return !r->v.size || (b.size >= r->v.size && proven_u8str_view_find(as_text(b), 0, as_text(r->v)) != PROVEN_INDEX_NOT_FOUND);
        default: return false;
    }
}

static inline bool meets(const proven_tdb_ready_t *r, proven_u32 pos) {
    if (r->op == PROVEN_TDB_IS_NULL) return tdb_is_null(r->c, pos);
    if (tdb_is_null(r->c, pos)) return r->op == PROVEN_TDB_NE;
    if (r->op == PROVEN_TDB_NOT_NULL) return true;
    if (r->bytes) return meets_bytes(r, pos);
    const proven_i64 k = tdb_order(r->c->kind, tdb_words(&r->c->cells)[pos]);
    return (r->lo <= k && k <= r->hi) != r->outside;
}

/* ---- walking ------------------------------------------------------------------------------- */

typedef struct proven_tdb_walk proven_tdb_walk_t;
struct proven_tdb_walk {
    const proven_tdb_t *db;
    const proven_tdb_table_t  *t;
    proven_tdb_ready_t             c[PROVEN_TDB_MAX_CONDS];
    proven_size_t       n;
    proven_u32          from;   /* the first position to look at */
    bool                rising; /* set before the first take: positions come in rising order */
    bool (*take)(proven_tdb_walk_t *w, proven_u32 pos); /* false: enough */
    /* what `take` keeps */
    proven_tdb_t *into;
    proven_u64    count, enough; /* enough: 0 is no limit */
    proven_u32    first;         /* lowest position + 1 */
    void         *order;         /* by_cell's */
    proven_err_t  err;
};

/* A row at `pos` that is there and meets every condition but number `but`. */
static bool offer(proven_tdb_walk_t *w, proven_u32 pos, proven_size_t but) {
    if (pos < w->from || tdb_bit(&w->t->dead, pos)) return true;
    for (proven_size_t i = 0; i < w->n; ++i)
        if (i != but && !meets(&w->c[i], pos)) return true;
    return w->take(w, pos);
}

/* The first position from `pos` whose cell has moved in the heap, or has not; `end` if none before it. */
static proven_u32 next_cell(const proven_tdb_col_t *c, proven_u32 pos, proven_u32 end, bool moved) {
    if (!c->nmoved) return moved ? end : pos;
    const proven_u64 *words = tdb_words(&c->moved);
    for (proven_u64 p = pos; p < end; p = (p | 63) + 1) {
        const proven_u64 w = words[p >> 6], rest = (moved ? w : ~w) >> (p & 63);
        if (!rest) continue;
        p += proven_bit_trailing_zeros_u64(rest);
        return p < end ? (proven_u32)p : end;
    }
    return end;
}

/* Offer the moved cells from `*from` up to `to`, each compared by itself. */
static bool walk_moved(proven_tdb_walk_t *w, proven_u32 *from, proven_u32 to) {
    const proven_tdb_col_t *c = w->c[0].c;
    for (proven_u32 pos = next_cell(c, *from, to, true); pos < to; pos = next_cell(c, pos + 1, to, true))
        if (!offer(w, pos, PROVEN_TDB_MAX_CONDS)) return false;
    *from = to;
    return true;
}

/* Look for the text in the whole heap at once, and only then for whose text it is. The cells that
 * have not moved are found by their rising places; the moved ones take their turn between them. */
static void walk_heap(proven_tdb_walk_t *w) {
    const proven_tdb_col_t    *c = w->c[0].c;
    const proven_u8str_view_t heap = { .ptr = c->heap.p, .size = c->heap_len }, what = as_text(w->c[0].v);
    const proven_u64   *cells = tdb_words(&c->cells);
    const proven_u32    nrows = w->t->nrows;
    proven_u32          moved = w->from, pos = next_cell(c, w->from, nrows, false);
    proven_size_t       at = pos < nrows ? (proven_u32)cells[pos] : heap.size;
    while (at < heap.size) {
        at = proven_u8str_view_find(heap, at, what);
        if (at == PROVEN_INDEX_NOT_FOUND) break;
        proven_u32 hi = nrows; /* the last cell that begins at or before the place holds it */
        while (hi - pos > 1) {
            const proven_u32 m = pos + (hi - pos) / 2, k = next_cell(c, m, hi, false);
            if (k < hi && (proven_u32)cells[k] <= at) pos = k;
            else hi = m;
        }
        const proven_size_t end = (proven_size_t)(proven_u32)cells[pos] + (proven_size_t)(cells[pos] >> 32);
        if (at < end) {
            if (at + what.size > end) { /* it runs on into the next row's text */
                ++at;
                continue;
            }
            if (!walk_moved(w, &moved, pos) || !offer(w, pos, 0)) return;
        } /* else bytes of no row, or of a moved one: on to the next row's */
        pos = next_cell(c, pos + 1, nrows, false);
        if (pos >= nrows) break;
        at = (proven_u32)cells[pos];
    }
    (void)walk_moved(w, &moved, nrows);
}

/* In one sweep, unless a transaction has left more unused bytes in the heap than used ones. */
static bool sweeps(const proven_tdb_col_t *c) { return !c->nmoved || c->heap_len - c->live_bytes <= c->heap_len / 2; }

static void walk_all(proven_tdb_walk_t *w) {
    const proven_u32 nrows = w->t->nrows;
    w->rising = true;
    for (proven_size_t i = 0; i < w->n; ++i) {
        const proven_tdb_ready_t *r = &w->c[i];
        if (r->op != PROVEN_TDB_EQ || !(r->c->flags & PROVEN_TDB_HASH)) continue;
        proven_u32 p = proven_tdb_internal_lookup(w->db, r->c, r->value);
        const proven_tdb_link_t *l = r->c->flags & PROVEN_TDB_UNIQUE ? NULL : (const proven_tdb_link_t *)(void *)r->c->links.p;
        w->rising = !p || !l || !l[p - 1].next;
        for (; p; p = l ? l[p - 1].next : 0)
            if (!offer(w, p - 1, i)) return;
        return;
    }
    if (w->n && w->c[0].op == PROVEN_TDB_CONTAINS && w->c[0].v.size && sweeps(w->c[0].c)) {
        walk_heap(w);
        return;
    }
    if (w->n && !w->c[0].bytes && w->c[0].op <= PROVEN_TDB_BETWEEN && !w->c[0].outside && !(w->c[0].c->flags & PROVEN_TDB_NULLABLE)) {
        /* One range of one column, most rows failing it: nothing else in the loop. */
        const proven_u64 *cells = tdb_words(&w->c[0].c->cells);
        const proven_tdb_kind_t kind = w->c[0].c->kind;
        const proven_i64 lo = w->c[0].lo, hi = w->c[0].hi;
        for (proven_u32 pos = w->from; pos < nrows; ++pos) {
            const proven_i64 k = tdb_order(kind, cells[pos]);
            if (lo <= k && k <= hi && !offer(w, pos, 0)) return;
        }
        return;
    }
    for (proven_u32 pos = w->from; pos < nrows; ++pos)
        if (!offer(w, pos, PROVEN_TDB_MAX_CONDS)) return;
}

static proven_err_t walk_begin(proven_tdb_walk_t *w, const proven_tdb_t *db, const proven_tdb_table_t *t, const proven_tdb_cond_t *conds, proven_size_t n) {
    if (n > PROVEN_TDB_MAX_CONDS || (n && !conds)) return PROVEN_ERR_INVALID_ARG;
    w->db = db;
    w->t = t;
    w->n = n;
    for (proven_size_t i = 0; i < n; ++i) {
        const proven_err_t e = make_ready(t, &conds[i], &w->c[i]);
        if (!PROVEN_IS_OK(e)) return e;
    }
    return PROVEN_OK;
}

static proven_u32 *hits(const proven_tdb_t *db) { return (proven_u32 *)(void *)db->hits.p; }

static bool take_hit(proven_tdb_walk_t *w, proven_u32 pos) {
    proven_tdb_t *db = w->into; /* at most 2^32 rows of 4 bytes; on a 32-bit system memory ends first */
    w->err = db->nhits >= PROVEN_SIZE_MAX / sizeof(proven_u32) - 1 ? PROVEN_ERR_NOMEM
                                                                   : proven_tdb_internal_reserve(db, &db->hits, (db->nhits + 1) * sizeof(proven_u32), false);
    if (!PROVEN_IS_OK(w->err)) return false;
    hits(db)[db->nhits++] = pos;
    return !(w->rising && w->enough && db->nhits >= w->enough);
}
static bool take_count(proven_tdb_walk_t *w, proven_u32 pos) {
    (void)pos;
    ++w->count;
    return true;
}
static bool take_first(proven_tdb_walk_t *w, proven_u32 pos) {
    if (!w->first || pos + 1 < w->first) w->first = pos + 1;
    return !w->rising;
}

static int by_position(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const proven_u32 x = *(const proven_u32 *)a, y = *(const proven_u32 *)b;
    return (x > y) - (x < y);
}

static proven_err_t sort_hits(proven_tdb_t *db, proven_compare_ctx_fn_t cmp, void *ctx) {
    if (db->nhits < 2) return PROVEN_OK;
    return proven_sort_stable((proven_mem_mut_t){ .ptr = db->hits.p, .size = db->nhits * sizeof(proven_u32) }, sizeof(proven_u32), cmp, ctx, db->alloc);
}

/* Into db->hits, rising; with `enough`, at least that many if there are. */
static proven_err_t collect(proven_tdb_walk_t *w, proven_tdb_t *db, proven_u64 enough) {
    w->into = db;
    w->enough = enough;
    w->take = take_hit;
    w->err = PROVEN_OK;
    db->nhits = 0;
    walk_all(w);
    if (!PROVEN_IS_OK(w->err)) return w->err;
    return w->rising ? PROVEN_OK : sort_hits(db, by_position, NULL);
}

proven_err_t proven_tdb_internal_select(proven_tdb_t *db, const proven_tdb_table_t *t, const proven_tdb_cond_t *conds, proven_size_t n) {
    proven_tdb_walk_t w = { 0 };
    const proven_err_t e = walk_begin(&w, db, t, conds, n);
    return PROVEN_IS_OK(e) ? collect(&w, db, 0) : e;
}

typedef struct {
    const proven_tdb_col_t *c;
    bool                    greatest_first;
} proven_tdb_by_length_t;

static int by_length(const void *a, const void *b, void *ctx) {
    const proven_tdb_by_length_t *o = (const proven_tdb_by_length_t *)ctx;
    const proven_mem_view_t x = tdb_cell_bytes(o->c, *(const proven_u32 *)a), y = tdb_cell_bytes(o->c, *(const proven_u32 *)b);
    const int r = x.size != y.size ? (x.size > y.size) - (x.size < y.size) : proven_tdb_internal_compare(x, y);
    return o->greatest_first ? (r < 0) - (r > 0) : r;
}

proven_err_t proven_tdb_internal_hits_by_length(proven_tdb_t *db, const proven_tdb_col_t *c, bool greatest_first) {
    proven_tdb_by_length_t o = { .c = c, .greatest_first = greatest_first };
    return sort_hits(db, by_length, &o);
}

/* ---- the searches -------------------------------------------------------------------------- */

static proven_err_t enter_read(const proven_tdb_txn_t *x, proven_u32 table, const proven_tdb_table_t **t) {
    if (!x) return PROVEN_ERR_INVALID_ARG;
    if (!tdb_live(x)) return PROVEN_ERR_INVALID_STATE;
    *t = proven_tdb_internal_table(x->db, table);
    return *t ? PROVEN_OK : PROVEN_ERR_NOT_FOUND;
}

/* The caller's copy of the hits, as row numbers, after `skip` and up to `limit`. */
static proven_err_t answer(proven_allocator_t alloc, const proven_tdb_t *db, const proven_tdb_table_t *t, proven_u64 skip, proven_u64 limit, proven_tdb_rows_t *out) {
    if (skip >= db->nhits) return PROVEN_OK;
    proven_size_t n = db->nhits - (proven_size_t)skip, bytes;
    if (limit && limit < n) n = (proven_size_t)limit;
    if (PROVEN_CKD_MUL(&bytes, n, sizeof(proven_u64))) return PROVEN_ERR_NOMEM;
    proven_result_mem_mut_t r = alloc.alloc_fn(alloc.ctx, bytes, alignof(proven_u64));
    if (!PROVEN_IS_OK(r.err)) return r.err;
    out->ids = (proven_u64 *)(void *)r.value.ptr;
    out->count = n;
    for (proven_size_t i = 0; i < n; ++i) out->ids[i] = tdb_words(&t->row_ids)[hits(db)[(proven_size_t)skip + i]];
    return PROVEN_OK;
}

proven_err_t proven_tdb_find(proven_allocator_t alloc, proven_tdb_txn_t *x, proven_u32 table, const proven_tdb_cond_t *conds,
                             proven_size_t n, const proven_tdb_find_opts_t *opts, proven_tdb_rows_t *out) {
    if (!out) return PROVEN_ERR_INVALID_ARG;
    *out = (proven_tdb_rows_t){ .alloc = alloc };
    if (!proven_alloc_is_valid(alloc)) return PROVEN_ERR_INVALID_ARG;
    const proven_tdb_find_opts_t o = opts ? *opts : (proven_tdb_find_opts_t){ 0 };
    const proven_tdb_table_t *t;
    proven_tdb_walk_t w = { 0 };
    proven_err_t e = enter_read(x, table, &t);
    if (!PROVEN_IS_OK(e) || !PROVEN_IS_OK(e = walk_begin(&w, x->db, t, conds, n))) return e;
    if (o.after_row && t->nrows) { /* the first position numbered above it */
        proven_u32 lo = 0, hi = t->nrows;
        while (lo < hi) {
            const proven_u32 m = lo + (hi - lo) / 2;
            if (tdb_words(&t->row_ids)[m] <= o.after_row) lo = m + 1;
            else hi = m;
        }
        w.from = lo;
    }
    proven_u64 enough = 0;
    if (o.limit && PROVEN_CKD_ADD(&enough, o.skip, o.limit)) enough = 0;
    e = collect(&w, x->db, enough);
    return PROVEN_IS_OK(e) ? answer(alloc, x->db, t, o.skip, o.limit, out) : e;
}

typedef struct {
    const proven_tdb_col_t *c;
    bool             descending;
} proven_tdb_order_t;

static int by_cell(const void *a, const void *b, void *ctx) {
    const proven_tdb_order_t *o = (const proven_tdb_order_t *)ctx;
    const proven_u32 x = *(const proven_u32 *)a, y = *(const proven_u32 *)b;
    const bool nx = tdb_is_null(o->c, x), ny = tdb_is_null(o->c, y);
    int r;
    if (nx || ny) r = (int)ny - (int)nx;
    else if (tdb_is_bytes(o->c->kind)) r = proven_tdb_internal_compare(tdb_cell_bytes(o->c, x), tdb_cell_bytes(o->c, y));
    else {
        const proven_i64 kx = tdb_order(o->c->kind, tdb_words(&o->c->cells)[x]), ky = tdb_order(o->c->kind, tdb_words(&o->c->cells)[y]);
        r = (kx > ky) - (kx < ky);
    }
    if (!r) return (x > y) - (x < y); /* equal cells: by rising number, in both directions */
    return o->descending ? (r < 0) - (r > 0) : r; /* not -r: the least int has no negative */
}

/* The first `enough` in the order seen so far, a heap with the last of them on top. */
static bool take_best(proven_tdb_walk_t *w, proven_u32 pos) {
    proven_tdb_t *db = w->into;
    proven_size_t i;
    if (db->nhits < w->enough) {
        i = db->nhits;
        if (!take_hit(w, pos) && !PROVEN_IS_OK(w->err)) return false;
        proven_u32 *h = hits(db);
        for (; i && by_cell(&pos, &h[(i - 1) / 2], w->order) > 0; i = (i - 1) / 2) h[i] = h[(i - 1) / 2];
        h[i] = pos;
        return true;
    }
    proven_u32 *h = hits(db);
    if (by_cell(&pos, &h[0], w->order) > 0) return true;
    for (i = 0;;) {
        proven_size_t k = 2 * i + 1;
        if (k >= db->nhits) break;
        if (k + 1 < db->nhits && by_cell(&h[k + 1], &h[k], w->order) > 0) ++k;
        if (by_cell(&pos, &h[k], w->order) >= 0) break;
        h[i] = h[k];
        i = k;
    }
    h[i] = pos;
    return true;
}

proven_err_t proven_tdb_sorted(proven_allocator_t alloc, proven_tdb_txn_t *x, proven_u32 table, proven_u32 column, bool descending,
                               const proven_tdb_cond_t *conds, proven_size_t n, const proven_tdb_find_opts_t *opts, proven_tdb_rows_t *out) {
    if (!out) return PROVEN_ERR_INVALID_ARG;
    *out = (proven_tdb_rows_t){ .alloc = alloc };
    if (!proven_alloc_is_valid(alloc) || (opts && opts->after_row)) return PROVEN_ERR_INVALID_ARG;
    const proven_tdb_table_t *t;
    proven_err_t e = enter_read(x, table, &t);
    if (!PROVEN_IS_OK(e)) return e;
    if (column >= t->ncols) return PROVEN_ERR_INVALID_ARG;
    proven_tdb_order_t o = { .c = &tdb_cols(t)[column], .descending = descending };
    proven_tdb_walk_t  w = { .take = take_hit, .into = x->db, .order = &o };
    if (!PROVEN_IS_OK(e = walk_begin(&w, x->db, t, conds, n))) return e;
    if (opts && opts->limit && !PROVEN_CKD_ADD(&w.enough, opts->skip, opts->limit) && w.enough < t->nrows / 4) w.take = take_best;
    else w.enough = 0; /* most of the rows: sorting them all is no slower */
    x->db->nhits = 0;
    walk_all(&w);
    if (!PROVEN_IS_OK(w.err)) return w.err;
    if (!PROVEN_IS_OK(e = sort_hits(x->db, by_cell, &o))) return e;
    return answer(alloc, x->db, t, opts ? opts->skip : 0, opts ? opts->limit : 0, out);
}

proven_err_t proven_tdb_find_one(proven_tdb_txn_t *x, proven_u32 table, const proven_tdb_cond_t *conds, proven_size_t n, proven_u64 *row) {
    if (!row) return PROVEN_ERR_INVALID_ARG;
    const proven_tdb_table_t *t;
    proven_tdb_walk_t w = { .take = take_first };
    proven_err_t e = enter_read(x, table, &t);
    if (!PROVEN_IS_OK(e) || !PROVEN_IS_OK(e = walk_begin(&w, x->db, t, conds, n))) return e;
    walk_all(&w);
    if (!w.first) return PROVEN_ERR_NOT_FOUND;
    *row = tdb_words(&t->row_ids)[w.first - 1];
    return PROVEN_OK;
}

proven_err_t proven_tdb_count(proven_tdb_txn_t *x, proven_u32 table, const proven_tdb_cond_t *conds, proven_size_t n, proven_u64 *count) {
    if (!count) return PROVEN_ERR_INVALID_ARG;
    const proven_tdb_table_t *t;
    proven_tdb_walk_t w = { .take = take_count };
    proven_err_t e = enter_read(x, table, &t);
    if (!PROVEN_IS_OK(e) || !PROVEN_IS_OK(e = walk_begin(&w, x->db, t, conds, n))) return e;
    walk_all(&w);
    *count = w.count;
    return PROVEN_OK;
}

void proven_tdb_rows_destroy(proven_tdb_rows_t *rows) {
    if (!rows) return;
    if (rows->ids) rows->alloc.free_fn(rows->alloc.ctx, rows->ids);
    *rows = (proven_tdb_rows_t){ 0 };
}
