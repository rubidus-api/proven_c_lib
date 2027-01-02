/* SPDX-License-Identifier: MIT */
/* tdb_store.c - rows, columns, hash indexes and undo (RFC-0074; the rules in proven_internal_tdb.h). */

#include "proven_internal_tdb.h"
#include "proven/hash.h"
#include "proven/utf.h"
#include "../../platform/proven_sys_mem.h"

#define TDB_COMPACT_MIN 64u          /* fewer dead rows than this are left where they are */
#define TDB_HEAP_GARBAGE_MIN 4096u   /* and fewer unused heap bytes than this */

/* ---- memory -------------------------------------------------------------------------------- */

proven_err_t proven_tdb_internal_reserve(proven_tdb_t *db, proven_tdb_mem_t *m, proven_size_t need, bool zero) {
    if (need <= m->cap) return PROVEN_OK;
    proven_size_t cap = m->cap + m->cap / 2;
    if (cap < m->cap || cap < need) cap = need;
    if (cap < 64) cap = 64;
    if (cap > PROVEN_SIZE_MAX - 7) return PROVEN_ERR_NOMEM;
    cap = (cap + 7) & ~(proven_size_t)7;
    proven_result_mem_mut_t r = m->p ? db->alloc.realloc_fn(db->alloc.ctx, m->p, m->cap, cap, alignof(max_align_t))
                                     : db->alloc.alloc_fn(db->alloc.ctx, cap, alignof(max_align_t));
    if (!PROVEN_IS_OK(r.err)) return r.err;
    m->p = r.value.ptr;
    if (zero) proven_sys_mem_zero(m->p + m->cap, cap - m->cap);
    m->cap = cap;
    return PROVEN_OK;
}

void proven_tdb_internal_release(proven_tdb_t *db, proven_tdb_mem_t *m) {
    if (m->p) db->alloc.free_fn(db->alloc.ctx, m->p);
    *m = (proven_tdb_mem_t){ 0 };
}

/* n * size bytes for n entries of an array. */
static proven_err_t reserve_n(proven_tdb_t *db, proven_tdb_mem_t *m, proven_size_t n, proven_size_t size, bool zero) {
    proven_size_t need;
    if (PROVEN_CKD_MUL(&need, n, size)) return PROVEN_ERR_NOMEM;
    return proven_tdb_internal_reserve(db, m, need, zero);
}

static proven_err_t reserve_bits(proven_tdb_t *db, proven_tdb_mem_t *m, proven_size_t n) {
    return reserve_n(db, m, n / 64 + 1, sizeof(proven_u64), true);
}

static void free_col(proven_tdb_t *db, proven_tdb_col_t *c) {
    proven_tdb_internal_release(db, &c->name);
    proven_tdb_internal_release(db, &c->cells);
    proven_tdb_internal_release(db, &c->nulls);
    proven_tdb_internal_release(db, &c->heap);
    proven_tdb_internal_release(db, &c->moved);
    proven_tdb_internal_release(db, &c->links);
    if (c->entries) db->alloc.free_fn(db->alloc.ctx, c->entries);
    *c = (proven_tdb_col_t){ 0 };
}

void proven_tdb_internal_free_table(proven_tdb_t *db, proven_tdb_table_t *t) {
    for (proven_u32 i = 0; i < t->ncols; ++i) free_col(db, &tdb_cols(t)[i]);
    proven_tdb_internal_release(db, &t->name);
    proven_tdb_internal_release(db, &t->cols);
    proven_tdb_internal_release(db, &t->row_ids);
    proven_tdb_internal_release(db, &t->dead);
    db->alloc.free_fn(db->alloc.ctx, t);
}

/* ---- values -------------------------------------------------------------------------------- */

proven_u64 proven_tdb_internal_number(const proven_tdb_value_t *v) {
    switch (v->kind) {
        case PROVEN_TDB_BOOL: return v->as.boolean ? 1 : 0;
        case PROVEN_TDB_I64: return (proven_u64)v->as.i64;
        case PROVEN_TDB_F64: {
            proven_u64 b;
            proven_sys_mem_copy(&b, &v->as.f64, sizeof b);
            return b;
        }
        default: return 0;
    }
}

proven_mem_view_t proven_tdb_internal_bytes(const proven_tdb_value_t *v) {
    if (v->kind == PROVEN_TDB_TEXT) return (proven_mem_view_t){ .ptr = v->as.text.ptr, .size = v->as.text.size };
    if (v->kind == PROVEN_TDB_BLOB) return v->as.blob;
    return (proven_mem_view_t){ 0 };
}

int proven_tdb_internal_compare(proven_mem_view_t a, proven_mem_view_t b) {
    const proven_size_t n = a.size < b.size ? a.size : b.size;
    const int c = n ? proven_sys_mem_cmp(a.ptr, b.ptr, n) : 0;
    return c ? c : (a.size > b.size) - (a.size < b.size);
}

proven_err_t proven_tdb_internal_check_text(proven_mem_view_t b) {
    if (!b.size) return PROVEN_OK;
    if (!PROVEN_IS_OK(proven_utf8_validate((proven_u8str_view_t){ .ptr = b.ptr, .size = b.size }, NULL))) return PROVEN_ERR_INVALID_ENCODING;
    return proven_sys_mem_chr(b.ptr, 0, b.size) ? PROVEN_ERR_INVALID_ENCODING : PROVEN_OK;
}

/* May this value be stored in the column? */
static proven_err_t check_value(const proven_tdb_t *db, const proven_tdb_col_t *c, const proven_tdb_value_t *v) {
    if (v->kind == PROVEN_TDB_NULL) return c->flags & PROVEN_TDB_NULLABLE ? PROVEN_OK : PROVEN_ERR_INVALID_ARG;
    if (v->kind != c->kind) return PROVEN_ERR_INVALID_ARG;
    if (v->kind == PROVEN_TDB_F64) return v->as.f64 != v->as.f64 ? PROVEN_ERR_INVALID_ARG : PROVEN_OK;
    if (!tdb_is_bytes(v->kind)) return PROVEN_OK;
    const proven_mem_view_t b = proven_tdb_internal_bytes(v);
    if (b.size && !b.ptr) return PROVEN_ERR_INVALID_ARG;
    if (b.size > db->max_value) return PROVEN_ERR_LIMIT;
    return v->kind == PROVEN_TDB_TEXT ? proven_tdb_internal_check_text(b) : PROVEN_OK;
}

static void cell_value(const proven_tdb_col_t *c, proven_u32 pos, proven_tdb_value_t *out) {
    if (tdb_is_null(c, pos)) {
        *out = proven_tdb_null();
        return;
    }
    const proven_u64 v = tdb_words(&c->cells)[pos];
    switch (c->kind) {
        case PROVEN_TDB_BOOL: *out = proven_tdb_bool(v != 0); return;
        case PROVEN_TDB_I64: *out = proven_tdb_i64((proven_i64)v); return;
        case PROVEN_TDB_F64: {
            double d;
            proven_sys_mem_copy(&d, &v, sizeof d);
            *out = proven_tdb_f64(d);
            return;
        }
        case PROVEN_TDB_TEXT: {
            const proven_mem_view_t b = tdb_cell_bytes(c, pos);
            *out = proven_tdb_text((proven_u8str_view_t){ .ptr = b.ptr, .size = b.size });
            return;
        }
        default: *out = proven_tdb_blob(tdb_cell_bytes(c, pos)); return;
    }
}

/* ---- hash index ---------------------------------------------------------------------------- */

static inline proven_tdb_link_t *links(const proven_tdb_col_t *c) { return (proven_tdb_link_t *)(void *)c->links.p; }
static inline bool hashed(const proven_tdb_col_t *c) { return (c->flags & PROVEN_TDB_HASH) != 0; }
static inline bool linked(const proven_tdb_col_t *c) { return (c->flags & (PROVEN_TDB_HASH | PROVEN_TDB_UNIQUE)) == PROVEN_TDB_HASH; }

static proven_u32 hash_number(const proven_tdb_t *db, proven_i64 k) {
    return (proven_u32)proven_hash_keyed((proven_mem_view_t){ .ptr = (const proven_byte_t *)&k, .size = sizeof k }, db->key);
}
static proven_u32 hash_cell(const proven_tdb_t *db, const proven_tdb_col_t *c, proven_u32 pos) {
    if (tdb_is_bytes(c->kind)) return (proven_u32)proven_hash_keyed(tdb_cell_bytes(c, pos), db->key);
    return hash_number(db, tdb_order(c->kind, tdb_words(&c->cells)[pos]));
}
static bool same_cell(const proven_tdb_col_t *c, proven_u32 a, proven_u32 b) {
    if (tdb_is_bytes(c->kind)) return proven_tdb_internal_compare(tdb_cell_bytes(c, a), tdb_cell_bytes(c, b)) == 0;
    return tdb_order(c->kind, tdb_words(&c->cells)[a]) == tdb_order(c->kind, tdb_words(&c->cells)[b]);
}

/* Room for one more value; at most three quarters full, so a search always meets an empty entry. */
static proven_err_t index_reserve(proven_tdb_t *db, proven_tdb_col_t *c) {
    if (c->used + 1 <= c->nentries / 4 * 3) return PROVEN_OK;
    const proven_size_t n = c->nentries ? c->nentries * 2 : 16;
    proven_size_t bytes;
    if (PROVEN_CKD_MUL(&bytes, n, sizeof(proven_tdb_entry_t))) return PROVEN_ERR_NOMEM;
    proven_result_mem_mut_t r = db->alloc.alloc_fn(db->alloc.ctx, bytes, alignof(max_align_t));
    if (!PROVEN_IS_OK(r.err)) return r.err;
    proven_tdb_entry_t *e = (proven_tdb_entry_t *)(void *)r.value.ptr;
    proven_sys_mem_zero(e, bytes);
    for (proven_size_t i = 0; i < c->nentries; ++i) {
        if (!c->entries[i].head) continue;
        proven_size_t j = c->entries[i].hash & (n - 1);
        while (e[j].head) j = (j + 1) & (n - 1);
        e[j] = c->entries[i];
    }
    if (c->entries) db->alloc.free_fn(db->alloc.ctx, c->entries);
    c->entries = e;
    c->nentries = n;
    return PROVEN_OK;
}

static void index_put(const proven_tdb_t *db, proven_tdb_col_t *c, proven_u32 pos) {
    if (!hashed(c) || tdb_is_null(c, pos)) return;
    const proven_u32 h = hash_cell(db, c, pos);
    const proven_size_t mask = c->nentries - 1;
    if (linked(c)) links(c)[pos] = (proven_tdb_link_t){ 0 };
    proven_size_t i = h & mask;
    for (; c->entries[i].head; i = (i + 1) & mask) {
        if (c->entries[i].hash != h || !same_cell(c, c->entries[i].head - 1, pos)) continue;
        links(c)[pos].next = c->entries[i].head;
        links(c)[c->entries[i].head - 1].prev = pos + 1;
        c->entries[i].head = pos + 1;
        return;
    }
    c->entries[i] = (proven_tdb_entry_t){ .hash = h, .head = pos + 1 };
    ++c->used;
}

/* The cell must still hold the value it was put with. */
static void index_drop(const proven_tdb_t *db, proven_tdb_col_t *c, proven_u32 pos) {
    if (!hashed(c) || tdb_is_null(c, pos)) return;
    const proven_tdb_link_t l = linked(c) ? links(c)[pos] : (proven_tdb_link_t){ 0 };
    if (l.next) links(c)[l.next - 1].prev = l.prev;
    if (l.prev) { /* not the first of its value: no entry names it */
        links(c)[l.prev - 1].next = l.next;
        return;
    }
    const proven_size_t mask = c->nentries - 1;
    proven_size_t i = hash_cell(db, c, pos) & mask;
    while (c->entries[i].head != pos + 1) i = (i + 1) & mask;
    if (l.next) {
        c->entries[i].head = l.next;
        return;
    }
    /* Close the gap: an entry moves back when its own place is not between the gap and it. */
    for (proven_size_t j = (i + 1) & mask; c->entries[j].head; j = (j + 1) & mask) {
        if (((j - c->entries[j].hash) & mask) < ((j - i) & mask)) continue;
        c->entries[i] = c->entries[j];
        i = j;
    }
    c->entries[i] = (proven_tdb_entry_t){ 0 };
    --c->used;
}

proven_u32 proven_tdb_internal_lookup(const proven_tdb_t *db, const proven_tdb_col_t *c, const proven_tdb_value_t *v) {
    if (!c->used) return 0;
    const bool bytes = tdb_is_bytes(c->kind);
    const proven_mem_view_t b = proven_tdb_internal_bytes(v);
    const proven_i64 k = bytes ? 0 : tdb_order(c->kind, proven_tdb_internal_number(v));
    const proven_u32 h = bytes ? (proven_u32)proven_hash_keyed(b, db->key) : hash_number(db, k);
    const proven_size_t mask = c->nentries - 1;
    for (proven_size_t i = h & mask; c->entries[i].head; i = (i + 1) & mask) {
        if (c->entries[i].hash != h) continue;
        const proven_u32 pos = c->entries[i].head - 1;
        if (bytes ? proven_tdb_internal_compare(tdb_cell_bytes(c, pos), b) == 0 : tdb_order(c->kind, tdb_words(&c->cells)[pos]) == k)
            return pos + 1;
    }
    return 0;
}

/* ---- finding tables and rows --------------------------------------------------------------- */

proven_tdb_table_t *proven_tdb_internal_table(const proven_tdb_t *db, proven_u32 id) {
    proven_tdb_table_t *const *a = (proven_tdb_table_t *const *)(void *)db->tables.p;
    proven_size_t lo = 0, hi = db->ntables;
    while (lo < hi) {
        const proven_size_t m = lo + (hi - lo) / 2;
        if (a[m]->id < id) lo = m + 1;
        else hi = m;
    }
    return lo < db->ntables && a[lo]->id == id && !a[lo]->dropped ? a[lo] : NULL;
}

bool proven_tdb_internal_position(const proven_tdb_table_t *t, proven_u64 row, proven_u32 *pos) {
    const proven_u64 *ids = tdb_words(&t->row_ids);
    if (!t->nrows || row < ids[0] || row > ids[t->nrows - 1]) return false;
    /* Without gaps the row is found at once, and never sits further on than that. */
    const proven_u64 far = row - ids[0];
    proven_size_t lo = 0, hi = far < t->nrows ? (proven_size_t)far + 1 : t->nrows;
    if (ids[hi - 1] == row) lo = hi - 1;
    while (hi - lo > 1) {
        const proven_size_t m = lo + (hi - lo) / 2;
        if (ids[m] <= row) lo = m;
        else hi = m;
    }
    *pos = (proven_u32)lo;
    return ids[lo] == row && !tdb_bit(&t->dead, (proven_u32)lo);
}

/* A transaction that may do this, and its table. */
static proven_err_t enter(proven_tdb_txn_t *t, bool write, proven_u32 table, proven_tdb_table_t **out) {
    if (!t) return PROVEN_ERR_INVALID_ARG;
    if (!tdb_live(t) || (write && !t->write)) return PROVEN_ERR_INVALID_STATE;
    *out = proven_tdb_internal_table(t->db, table);
    return *out ? PROVEN_OK : PROVEN_ERR_NOT_FOUND;
}

/* ---- undo ---------------------------------------------------------------------------------- */

static proven_err_t undo_reserve(proven_tdb_t *db) { return reserve_n(db, &db->undo, db->nundo + 1, sizeof(proven_tdb_undo_t), false); }
/* The change is made: its record, written ahead by proven_tdb_internal_record, now counts. */
static void undo_push(proven_tdb_t *db, proven_tdb_undo_t u) {
    u.frame_len = db->frame_len;
    db->frame_len = db->record_end;
    ((proven_tdb_undo_t *)(void *)db->undo.p)[db->nundo++] = u;
}

/* Take the row at `pos` out of the indexes and the counts, or put it back. */
static void row_leaves(proven_tdb_t *db, proven_tdb_table_t *t, proven_u32 pos) {
    for (proven_u32 i = 0; i < t->ncols; ++i) {
        proven_tdb_col_t *c = &tdb_cols(t)[i];
        index_drop(db, c, pos);
        if (tdb_is_bytes(c->kind)) c->live_bytes -= tdb_cell_bytes(c, pos).size;
    }
    --t->live;
}
static void row_comes(proven_tdb_t *db, proven_tdb_table_t *t, proven_u32 pos) {
    for (proven_u32 i = 0; i < t->ncols; ++i) {
        proven_tdb_col_t *c = &tdb_cols(t)[i];
        index_put(db, c, pos);
        if (tdb_is_bytes(c->kind)) c->live_bytes += tdb_cell_bytes(c, pos).size;
    }
    ++t->live;
}

static bool is_moved(const proven_tdb_col_t *c, proven_u32 pos) { return c->nmoved && tdb_bit(&c->moved, pos); }
static void put_moved(proven_tdb_col_t *c, proven_u32 pos, bool on) {
    if (is_moved(c, pos) == on) return;
    tdb_bit_put(&c->moved, pos, on);
    if (on) ++c->nmoved;
    else --c->nmoved;
}

/* Put a cell in place of another: the indexes and counts follow. */
static void change_cell(proven_tdb_t *db, proven_tdb_col_t *c, proven_u32 pos, proven_u64 cell, bool null) {
    index_drop(db, c, pos);
    if (tdb_is_bytes(c->kind)) c->live_bytes -= tdb_cell_bytes(c, pos).size;
    tdb_words(&c->cells)[pos] = cell;
    if (c->flags & PROVEN_TDB_NULLABLE) tdb_bit_put(&c->nulls, pos, null);
    if (tdb_is_bytes(c->kind)) c->live_bytes += tdb_cell_bytes(c, pos).size;
    index_put(db, c, pos);
}

static void undo_one(proven_tdb_t *db, const proven_tdb_undo_t *u) {
    if (u->op == TDB_U_VERSION) {
        db->app_version = (proven_u32)u->cell;
        return;
    }
    proven_tdb_table_t **all = (proven_tdb_table_t **)(void *)db->tables.p;
    if (u->op == TDB_U_NEXT && !u->table) {
        db->next_table = (proven_u32)u->cell;
        return;
    }
    if (u->op == TDB_U_CREATE) { /* the newest table is the last */
        proven_tdb_internal_free_table(db, all[--db->ntables]);
        db->next_table = (proven_u32)u->cell;
        return;
    }
    if (u->op == TDB_U_DROP) {
        for (proven_size_t i = 0; i < db->ntables; ++i)
            if (all[i]->id == u->table) all[i]->dropped = false;
        return;
    }
    proven_tdb_table_t *t = proven_tdb_internal_table(db, u->table);
    if (!t) return; /* cannot be: its drop was undone before this */
    switch (u->op) {
        case TDB_U_INSERT:
            row_leaves(db, t, u->pos);
            for (proven_u32 i = 0; i < t->ncols; ++i) /* every byte cell notes where the heap ended before it */
                if (tdb_is_bytes(tdb_cols(t)[i].kind)) tdb_cols(t)[i].heap_len = (proven_u32)tdb_words(&tdb_cols(t)[i].cells)[u->pos];
            t->next_row = u->cell;
            t->nrows = u->pos;
            break;
        case TDB_U_DELETE:
            tdb_bit_put(&t->dead, u->pos, false);
            row_comes(db, t, u->pos);
            break;
        case TDB_U_SET: {
            proven_tdb_col_t *c = &tdb_cols(t)[u->col];
            change_cell(db, c, u->pos, u->cell, u->null);
            c->heap_len = u->heap_len;
            put_moved(c, u->pos, u->moved);
            break;
        }
        case TDB_U_NEXT: t->next_row = u->cell; break;
        case TDB_U_ADD_COLUMN: free_col(db, &tdb_cols(t)[--t->ncols]); break;
        default: break;
    }
}

void proven_tdb_internal_undo_to(proven_tdb_t *db, proven_size_t mark) {
    while (db->nundo > mark) {
        const proven_tdb_undo_t *u = &((proven_tdb_undo_t *)(void *)db->undo.p)[--db->nundo];
        undo_one(db, u);
        db->frame_len = u->frame_len;
    }
}

/* ---- what is not on the disk yet, hidden and shown ------------------------------------------ */

static void swap_u64(proven_u64 *a, proven_u64 *b) {
    const proven_u64 was = *a;
    *a = *b;
    *b = was;
}
static void swap_u32(proven_u32 *a, proven_u64 *b) { /* a number that fits both */
    const proven_u32 was = *a;
    *a = (proven_u32)*b;
    *b = was;
}

/* What undo_one takes away, a row, a table, a column, stays where it was, behind the last one: nothing is
 * added while it is away, and the bytes it names stay in the heap. */
static void swap_one(proven_tdb_t *db, proven_tdb_undo_t *u, bool back) {
    if (u->op == TDB_U_VERSION) {
        swap_u32(&db->app_version, &u->cell);
        return;
    }
    if (u->op == TDB_U_CREATE || (u->op == TDB_U_NEXT && !u->table)) {
        if (u->op == TDB_U_CREATE) db->ntables = back ? db->ntables - 1 : db->ntables + 1;
        swap_u32(&db->next_table, &u->cell);
        return;
    }
    if (u->op == TDB_U_DROP) {
        for (proven_size_t i = 0; i < db->ntables; ++i) {
            proven_tdb_table_t *d = ((proven_tdb_table_t **)(void *)db->tables.p)[i];
            if (d->id == u->table) d->dropped = !back;
        }
        return;
    }
    proven_tdb_table_t *t = proven_tdb_internal_table(db, u->table);
    if (!t) return; /* cannot be, as in undo_one */
    switch (u->op) {
        case TDB_U_INSERT:
            if (back) row_leaves(db, t, u->pos);
            for (proven_u32 i = 0; i < t->ncols; ++i) {
                proven_tdb_col_t *c = &tdb_cols(t)[i];
                if (!tdb_is_bytes(c->kind)) continue;
                const proven_u64 cell = tdb_words(&c->cells)[u->pos];
                c->heap_len = (proven_size_t)(proven_u32)cell + (back ? 0 : (proven_size_t)(cell >> 32));
            }
            swap_u64(&t->next_row, &u->cell);
            t->nrows = back ? u->pos : u->pos + 1;
            if (!back) row_comes(db, t, u->pos);
            break;
        case TDB_U_DELETE:
            if (!back) row_leaves(db, t, u->pos);
            tdb_bit_put(&t->dead, u->pos, !back);
            if (back) row_comes(db, t, u->pos);
            break;
        case TDB_U_SET: {
            proven_tdb_col_t *c = &tdb_cols(t)[u->col];
            const proven_tdb_undo_t to = *u;
            u->cell = tdb_words(&c->cells)[u->pos];
            u->null = tdb_is_null(c, u->pos);
            u->moved = is_moved(c, u->pos);
            u->heap_len = c->heap_len;
            change_cell(db, c, to.pos, to.cell, to.null);
            c->heap_len = to.heap_len;
            put_moved(c, to.pos, to.moved);
            break;
        }
        case TDB_U_NEXT: swap_u64(&t->next_row, &u->cell); break;
        case TDB_U_ADD_COLUMN: t->ncols = back ? t->ncols - 1 : t->ncols + 1; break;
        default: break;
    }
}

void proven_tdb_internal_swap(proven_tdb_t *db, bool back) {
    proven_tdb_undo_t *u = (proven_tdb_undo_t *)(void *)db->undo.p;
    for (proven_size_t i = 0; i < db->nundo; ++i) swap_one(db, &u[back ? db->nundo - 1 - i : i], back);
}

/* ---- keeping a transaction ----------------------------------------------------------------- */

/* Close the gaps deleted rows left. In place: a row only moves to a lower position. */
static void compact_rows(proven_tdb_t *db, proven_tdb_table_t *t) {
    proven_u32 to = 0;
    for (proven_u32 pos = 0; pos < t->nrows; ++pos) {
        if (tdb_bit(&t->dead, pos)) continue;
        if (to != pos) {
            tdb_words(&t->row_ids)[to] = tdb_words(&t->row_ids)[pos];
            for (proven_u32 i = 0; i < t->ncols; ++i) {
                proven_tdb_col_t *c = &tdb_cols(t)[i];
                tdb_words(&c->cells)[to] = tdb_words(&c->cells)[pos];
                if (c->flags & PROVEN_TDB_NULLABLE) tdb_bit_put(&c->nulls, to, tdb_bit(&c->nulls, pos));
                put_moved(c, to, is_moved(c, pos));
            }
        }
        ++to;
    }
    const proven_u32 before = t->nrows;
    t->nrows = to;
    proven_sys_mem_zero(t->dead.p, t->dead.cap);
    for (proven_u32 i = 0; i < t->ncols; ++i) {
        proven_tdb_col_t *c = &tdb_cols(t)[i];
        for (proven_u32 pos = to; c->nmoved && pos < before; ++pos) put_moved(c, pos, false);
        if (!c->entries) continue;
        proven_sys_mem_zero(c->entries, c->nentries * sizeof(proven_tdb_entry_t));
        c->used = 0;
        for (proven_u32 pos = 0; pos < to; ++pos) index_put(db, c, pos);
    }
}

/* Write the heap again without the bytes no cell names, in the order of the rows. Without memory
 * for it the old heap stays: it is right, only larger. */
static void compact_heap(proven_tdb_t *db, const proven_tdb_table_t *t, proven_tdb_col_t *c) {
    proven_tdb_mem_t heap = { 0 };
    if (c->live_bytes && !PROVEN_IS_OK(proven_tdb_internal_reserve(db, &heap, c->live_bytes, false))) return;
    proven_size_t at = 0;
    for (proven_u32 pos = 0; pos < t->nrows; ++pos) {
        const proven_mem_view_t b = tdb_bit(&t->dead, pos) ? (proven_mem_view_t){ 0 } : tdb_cell_bytes(c, pos);
        if (b.size) proven_sys_mem_copy(heap.p + at, b.ptr, b.size);
        tdb_words(&c->cells)[pos] = (proven_u64)at | (proven_u64)b.size << 32;
        at += b.size;
    }
    proven_tdb_internal_release(db, &c->heap);
    c->heap = heap;
    c->heap_len = at;
    if (c->nmoved) proven_sys_mem_zero(c->moved.p, c->moved.cap);
    c->nmoved = 0;
}

void proven_tdb_internal_commit(proven_tdb_t *db) {
    db->nundo = 0;
    proven_tdb_table_t **all = (proven_tdb_table_t **)(void *)db->tables.p;
    proven_size_t kept = 0;
    for (proven_size_t i = 0; i < db->ntables; ++i) {
        proven_tdb_table_t *t = all[i];
        if (t->dropped) {
            proven_tdb_internal_free_table(db, t);
            continue;
        }
        all[kept++] = t;
        const proven_u32 dead = t->nrows - t->live;
        if (dead >= TDB_COMPACT_MIN && dead > t->nrows / 4) compact_rows(db, t);
        for (proven_u32 k = 0; k < t->ncols; ++k) {
            proven_tdb_col_t *c = &tdb_cols(t)[k];
            const proven_size_t garbage = c->heap_len - c->live_bytes;
            if (garbage >= TDB_HEAP_GARBAGE_MIN && garbage > c->heap_len / 2) compact_heap(db, t, c);
        }
    }
    db->ntables = kept;
}

/* ---- changing rows ------------------------------------------------------------------------- */

/* A value borrowed from this table would be lost when a heap moves: copy all the bytes aside. */
static proven_err_t stash_borrowed(proven_tdb_t *db, const proven_tdb_table_t *t, const proven_tdb_value_t *v, proven_size_t n, bool *stashed) {
    bool borrowed = false;
    proven_size_t total = 0;
    for (proven_size_t i = 0; i < n; ++i) {
        const proven_mem_view_t b = proven_tdb_internal_bytes(&v[i]);
        if (PROVEN_CKD_ADD(&total, total, b.size)) return PROVEN_ERR_OVERFLOW;
        for (proven_u32 k = 0; b.size && k < t->ncols && !borrowed; ++k)
            borrowed = proven_range_contains_ptr(tdb_cols(t)[k].heap.p, tdb_cols(t)[k].heap.cap, b.ptr, b.size, NULL);
    }
    *stashed = borrowed;
    if (!borrowed) return PROVEN_OK;
    const proven_err_t e = proven_tdb_internal_reserve(db, &db->stash, total, false);
    if (!PROVEN_IS_OK(e)) return e;
    for (proven_size_t i = 0, at = 0; i < n; ++i) {
        const proven_mem_view_t b = proven_tdb_internal_bytes(&v[i]);
        if (b.size) proven_sys_mem_copy(db->stash.p + at, b.ptr, b.size);
        at += b.size;
    }
    return PROVEN_OK;
}

static proven_err_t heap_reserve(proven_tdb_t *db, proven_tdb_col_t *c, proven_size_t more) {
    if (more > 0xffffffffu - c->heap_len) return PROVEN_ERR_OVERFLOW;
    return more ? proven_tdb_internal_reserve(db, &c->heap, c->heap_len + more, false) : PROVEN_OK;
}

/* The cell for a value, its bytes appended to the heap. */
static proven_u64 store_cell(proven_tdb_col_t *c, const proven_tdb_value_t *v, const proven_byte_t *bytes) {
    if (!tdb_is_bytes(c->kind)) return proven_tdb_internal_number(v);
    const proven_size_t n = proven_tdb_internal_bytes(v).size, at = c->heap_len;
    if (n) proven_sys_mem_copy(c->heap.p + at, bytes, n);
    c->heap_len += n;
    return (proven_u64)at | (proven_u64)n << 32;
}

/* `*row`: the number wanted, or 0 for the next; then the number it got. */
static proven_err_t insert_row(proven_tdb_txn_t *x, proven_u32 table, const proven_tdb_value_t *values, proven_size_t n, proven_u64 *row) {
    proven_tdb_table_t *t;
    proven_err_t e = enter(x, true, table, &t);
    if (!PROVEN_IS_OK(e)) return e;
    if (!*row) *row = t->next_row;
    if (*row < t->next_row) return PROVEN_ERR_EXISTS;
    if (*row == 0xffffffffffffffffu) return PROVEN_ERR_OVERFLOW; /* the number after it is needed */
    if (n > t->ncols || (n && !values)) return PROVEN_ERR_INVALID_ARG;
    proven_tdb_t *db = x->db;
    const proven_tdb_value_t none = { .kind = PROVEN_TDB_NULL };
    for (proven_u32 i = 0; i < t->ncols; ++i) {
        const proven_tdb_col_t *c = &tdb_cols(t)[i];
        const proven_tdb_value_t *v = i < n ? &values[i] : &none;
        if (!PROVEN_IS_OK(e = check_value(db, c, v))) return e;
        if ((c->flags & PROVEN_TDB_UNIQUE) && v->kind != PROVEN_TDB_NULL && proven_tdb_internal_lookup(db, c, v)) return PROVEN_ERR_EXISTS;
    }
    const proven_u32 pos = t->nrows;
    if (pos >= TDB_MAX_ROWS) return PROVEN_ERR_OVERFLOW;

    bool stashed;
    const proven_tdb_record_t rec = { .op = TDB_R_INSERT, .table = table, .row = *row, .values = values, .nvalues = n };
    if (!PROVEN_IS_OK(e = proven_tdb_internal_record(db, &rec)) || !PROVEN_IS_OK(e = stash_borrowed(db, t, values, n, &stashed)) ||
        !PROVEN_IS_OK(e = undo_reserve(db)) ||
        !PROVEN_IS_OK(e = reserve_n(db, &t->row_ids, (proven_size_t)pos + 1, sizeof(proven_u64), false)) ||
        !PROVEN_IS_OK(e = reserve_bits(db, &t->dead, (proven_size_t)pos + 1)))
        return e;
    for (proven_u32 i = 0; i < t->ncols; ++i) {
        proven_tdb_col_t *c = &tdb_cols(t)[i];
        if (!PROVEN_IS_OK(e = reserve_n(db, &c->cells, (proven_size_t)pos + 1, sizeof(proven_u64), false)) ||
            ((c->flags & PROVEN_TDB_NULLABLE) && !PROVEN_IS_OK(e = reserve_bits(db, &c->nulls, (proven_size_t)pos + 1))) ||
            (c->nmoved && !PROVEN_IS_OK(e = reserve_bits(db, &c->moved, (proven_size_t)pos + 1))) ||
            (linked(c) && !PROVEN_IS_OK(e = reserve_n(db, &c->links, (proven_size_t)pos + 1, sizeof(proven_tdb_link_t), false))) ||
            (hashed(c) && !PROVEN_IS_OK(e = index_reserve(db, c))) ||
            (i < n && !PROVEN_IS_OK(e = heap_reserve(db, c, proven_tdb_internal_bytes(&values[i]).size))))
            return e;
    }

    proven_size_t at = 0;
    for (proven_u32 i = 0; i < t->ncols; ++i) {
        proven_tdb_col_t *c = &tdb_cols(t)[i];
        const proven_tdb_value_t *v = i < n ? &values[i] : &none;
        const proven_mem_view_t b = proven_tdb_internal_bytes(v);
        tdb_words(&c->cells)[pos] = store_cell(c, v, stashed ? db->stash.p + at : b.ptr);
        at += b.size;
        if (c->flags & PROVEN_TDB_NULLABLE) tdb_bit_put(&c->nulls, pos, v->kind == PROVEN_TDB_NULL);
    }
    tdb_words(&t->row_ids)[pos] = *row;
    tdb_bit_put(&t->dead, pos, false);
    t->nrows = pos + 1;
    row_comes(db, t, pos);
    undo_push(db, (proven_tdb_undo_t){ .op = TDB_U_INSERT, .table = table, .pos = pos, .cell = t->next_row });
    t->next_row = *row + 1;
    return PROVEN_OK;
}

proven_err_t proven_tdb_insert(proven_tdb_txn_t *x, proven_u32 table, const proven_tdb_value_t *values, proven_size_t n, proven_u64 *row) {
    proven_u64 r = 0;
    const proven_err_t e = insert_row(x, table, values, n, &r);
    if (PROVEN_IS_OK(e) && row) *row = r;
    return e;
}

proven_err_t proven_tdb_insert_as(proven_tdb_txn_t *x, proven_u32 table, proven_u64 row, const proven_tdb_value_t *values, proven_size_t n) {
    return row ? insert_row(x, table, values, n, &row) : PROVEN_ERR_INVALID_ARG;
}

/* `v` has been checked. */
static proven_err_t set_at(proven_tdb_t *db, proven_tdb_table_t *t, proven_u32 pos, proven_u32 column, const proven_tdb_value_t *v) {
    proven_tdb_col_t *c = &tdb_cols(t)[column];
    const bool null = v->kind == PROVEN_TDB_NULL, was_null = tdb_is_null(c, pos);
    const proven_mem_view_t b = proven_tdb_internal_bytes(v);
    if (null && was_null) return PROVEN_OK;
    if (!null && !was_null && (tdb_is_bytes(c->kind) ? proven_tdb_internal_compare(b, tdb_cell_bytes(c, pos)) == 0
                                                     : proven_tdb_internal_number(v) == tdb_words(&c->cells)[pos]))
        return PROVEN_OK;
    if (!null && (c->flags & PROVEN_TDB_UNIQUE)) {
        const proven_u32 holder = proven_tdb_internal_lookup(db, c, v);
        if (holder && holder != pos + 1) return PROVEN_ERR_EXISTS;
    }
    /* The last row's new bytes are still after every other row's. */
    const bool was_moved = is_moved(c, pos), moves = tdb_is_bytes(c->kind) && pos + 1 != t->nrows;
    bool stashed;
    proven_err_t e;
    const proven_tdb_record_t rec = { .op = TDB_R_SET, .table = t->id, .row = tdb_words(&t->row_ids)[pos], .column = column, .values = v, .nvalues = 1 };
    if (!PROVEN_IS_OK(e = proven_tdb_internal_record(db, &rec)) || !PROVEN_IS_OK(e = stash_borrowed(db, t, v, 1, &stashed)) || !PROVEN_IS_OK(e = undo_reserve(db)) ||
        (hashed(c) && !PROVEN_IS_OK(e = index_reserve(db, c))) || (moves && !PROVEN_IS_OK(e = reserve_bits(db, &c->moved, t->nrows))) ||
        !PROVEN_IS_OK(e = heap_reserve(db, c, b.size)))
        return e;
    undo_push(db, (proven_tdb_undo_t){ .op = TDB_U_SET, .table = t->id, .col = column, .pos = pos, .cell = tdb_words(&c->cells)[pos],
                                .heap_len = c->heap_len, .null = was_null, .moved = was_moved });
    const proven_u64 cell = store_cell(c, v, stashed ? db->stash.p : b.ptr);
    change_cell(db, c, pos, cell, null);
    if (moves) put_moved(c, pos, true);
    return PROVEN_OK;
}

static proven_err_t delete_at(proven_tdb_t *db, proven_tdb_table_t *t, proven_u32 pos) {
    const proven_tdb_record_t rec = { .op = TDB_R_DELETE, .table = t->id, .row = tdb_words(&t->row_ids)[pos] };
    proven_err_t e;
    if (!PROVEN_IS_OK(e = proven_tdb_internal_record(db, &rec)) || !PROVEN_IS_OK(e = undo_reserve(db))) return e;
    row_leaves(db, t, pos);
    tdb_bit_put(&t->dead, pos, true);
    undo_push(db, (proven_tdb_undo_t){ .op = TDB_U_DELETE, .table = t->id, .pos = pos });
    return PROVEN_OK;
}

proven_err_t proven_tdb_set(proven_tdb_txn_t *x, proven_u32 table, proven_u64 row, proven_u32 column, proven_tdb_value_t value) {
    proven_tdb_table_t *t;
    proven_u32 pos;
    proven_err_t e = enter(x, true, table, &t);
    if (!PROVEN_IS_OK(e)) return e;
    if (column >= t->ncols) return PROVEN_ERR_INVALID_ARG;
    if (!PROVEN_IS_OK(e = check_value(x->db, &tdb_cols(t)[column], &value))) return e;
    if (!proven_tdb_internal_position(t, row, &pos)) return PROVEN_ERR_NOT_FOUND;
    return set_at(x->db, t, pos, column, &value);
}

proven_err_t proven_tdb_delete(proven_tdb_txn_t *x, proven_u32 table, proven_u64 row) {
    proven_tdb_table_t *t;
    proven_u32 pos;
    const proven_err_t e = enter(x, true, table, &t);
    if (!PROVEN_IS_OK(e)) return e;
    if (!proven_tdb_internal_position(t, row, &pos)) return PROVEN_ERR_NOT_FOUND;
    return delete_at(x->db, t, pos);
}

proven_err_t proven_tdb_update_where(proven_tdb_txn_t *x, proven_u32 table, const proven_tdb_cond_t *conds, proven_size_t n,
                                     proven_u32 column, proven_tdb_value_t value, proven_u64 *matched) {
    proven_tdb_table_t *t;
    proven_err_t e = enter(x, true, table, &t);
    if (!PROVEN_IS_OK(e)) return e;
    if (column >= t->ncols) return PROVEN_ERR_INVALID_ARG;
    proven_tdb_t *db = x->db;
    if (!PROVEN_IS_OK(e = check_value(db, &tdb_cols(t)[column], &value))) return e;
    /* A borrowed value must outlive every heap move on the way, so it is found again by its place. */
    proven_size_t at = 0;
    const proven_mem_view_t b = proven_tdb_internal_bytes(&value);
    const proven_tdb_mem_t *own = &tdb_cols(t)[column].heap; /* the one heap this operation can move */
    const bool borrowed = b.size && proven_range_contains_ptr(own->p, own->cap, b.ptr, b.size, &at);
    if (!PROVEN_IS_OK(e = proven_tdb_internal_select(db, t, conds, n))) return e;
    const proven_size_t mark = db->nundo;
    for (proven_size_t i = 0; i < db->nhits; ++i) {
        if (borrowed && value.kind == PROVEN_TDB_TEXT) value.as.text.ptr = own->p + at;
        if (borrowed && value.kind == PROVEN_TDB_BLOB) value.as.blob.ptr = own->p + at;
        if (PROVEN_IS_OK(e = set_at(db, t, ((const proven_u32 *)(void *)db->hits.p)[i], column, &value))) continue;
        proven_tdb_internal_undo_to(db, mark);
        return e;
    }
    if (matched) *matched = db->nhits;
    return PROVEN_OK;
}

/* Into `to`, if it is not NULL, the text with every `what` replaced; the number of places. */
static proven_size_t replaced(proven_mem_view_t text, proven_u8str_view_t what, proven_u8str_view_t with, proven_byte_t *to) {
    const proven_u8str_view_t in = { .ptr = text.ptr, .size = text.size };
    proven_size_t places = 0, from = 0;
    while (in.size - from >= what.size) {
        const proven_size_t at = proven_u8str_view_find(in, from, what);
        if (at == PROVEN_INDEX_NOT_FOUND) break;
        if (to) {
            if (at > from) proven_sys_mem_copy(to, in.ptr + from, at - from);
            to += at - from;
            if (with.size) proven_sys_mem_copy(to, with.ptr, with.size);
            to += with.size;
        }
        from = at + what.size;
        ++places;
    }
    if (to && in.size > from) proven_sys_mem_copy(to, in.ptr + from, in.size - from);
    return places;
}

proven_err_t proven_tdb_replace_text(proven_tdb_txn_t *x, proven_u32 table, const proven_tdb_cond_t *conds, proven_size_t n,
                                     proven_u32 column, proven_u8str_view_t what, proven_u8str_view_t with, proven_u64 *places) {
    proven_tdb_table_t *t;
    proven_err_t e = enter(x, true, table, &t);
    if (!PROVEN_IS_OK(e)) return e;
    if (column >= t->ncols || n > PROVEN_TDB_MAX_CONDS || (n && !conds)) return PROVEN_ERR_INVALID_ARG;
    proven_tdb_t *db = x->db;
    proven_tdb_col_t *c = &tdb_cols(t)[column];
    if (c->kind != PROVEN_TDB_TEXT || !what.size || !what.ptr || (with.size && !with.ptr)) return PROVEN_ERR_INVALID_ARG;
    if (!PROVEN_IS_OK(e = proven_tdb_internal_check_text((proven_mem_view_t){ .ptr = what.ptr, .size = what.size })) ||
        !PROVEN_IS_OK(e = proven_tdb_internal_check_text((proven_mem_view_t){ .ptr = with.ptr, .size = with.size })))
        return e;

    /* First the rows that hold it, in one sweep; with no room for that condition they are sorted out below. */
    proven_tdb_cond_t all[PROVEN_TDB_MAX_CONDS];
    const bool room = n < PROVEN_TDB_MAX_CONDS;
    if (room) {
        all[0] = (proven_tdb_cond_t){ .column = column, .op = PROVEN_TDB_CONTAINS, .value = proven_tdb_text(what) };
        for (proven_size_t i = 0; i < n; ++i) all[i + 1] = conds[i];
    }
    if (!PROVEN_IS_OK(e = proven_tdb_internal_select(db, t, room ? all : conds, n + room))) return e;

    /* A replacement moves a text one way in the order of length, then bytes. Begun from the end they move to,
     * none meets a text that is itself still to change: what EXISTS is left is so at the end as well. */
    if (c->flags & PROVEN_TDB_UNIQUE) {
        const bool up = with.size != what.size ? with.size > what.size
                                               : proven_tdb_internal_compare((proven_mem_view_t){ .ptr = with.ptr, .size = with.size },
                                                                             (proven_mem_view_t){ .ptr = what.ptr, .size = what.size }) > 0;
        if (!PROVEN_IS_OK(e = proven_tdb_internal_hits_by_length(db, c, up))) return e;
    }

    /* The stash holds both texts, which may be borrowed from a heap that moves below, and then the new one. */
    proven_size_t both;
    if (PROVEN_CKD_ADD(&both, what.size, with.size)) return PROVEN_ERR_OVERFLOW;
    if (!PROVEN_IS_OK(e = proven_tdb_internal_reserve(db, &db->stash, both, false))) return e;
    proven_sys_mem_copy(db->stash.p, what.ptr, what.size);
    if (with.size) proven_sys_mem_copy(db->stash.p + what.size, with.ptr, with.size);

    const proven_size_t mark = db->nundo;
    proven_u64 total = 0;
    for (proven_size_t i = 0; i < db->nhits; ++i) {
        const proven_u32 pos = ((const proven_u32 *)(void *)db->hits.p)[i];
        if (tdb_is_null(c, pos)) continue;
        const proven_mem_view_t old = tdb_cell_bytes(c, pos);
        what.ptr = db->stash.p;
        const proven_size_t k = replaced(old, what, with, NULL);
        if (!k) continue;
        proven_size_t put, size, need;
        if (PROVEN_CKD_MUL(&put, k, with.size) || PROVEN_CKD_ADD(&size, old.size - k * what.size, put) || size > db->max_value) e = PROVEN_ERR_LIMIT;
        else if (PROVEN_CKD_ADD(&need, both, size)) e = PROVEN_ERR_OVERFLOW;
        else e = proven_tdb_internal_reserve(db, &db->stash, need, false);
        if (PROVEN_IS_OK(e)) {
            what.ptr = db->stash.p;
            with.ptr = db->stash.p + what.size;
            (void)replaced(old, what, with, db->stash.p + both);
            const proven_tdb_value_t v = proven_tdb_text((proven_u8str_view_t){ .ptr = db->stash.p + both, .size = size });
            e = set_at(db, t, pos, column, &v);
        }
        if (!PROVEN_IS_OK(e)) {
            proven_tdb_internal_undo_to(db, mark);
            return e;
        }
        total += k;
    }
    if (places) *places = total;
    return PROVEN_OK;
}

proven_err_t proven_tdb_delete_where(proven_tdb_txn_t *x, proven_u32 table, const proven_tdb_cond_t *conds, proven_size_t n,
                                     proven_u64 *deleted) {
    proven_tdb_table_t *t;
    proven_err_t e = enter(x, true, table, &t);
    if (!PROVEN_IS_OK(e) || !PROVEN_IS_OK(e = proven_tdb_internal_select(x->db, t, conds, n))) return e;
    proven_tdb_t *db = x->db;
    const proven_size_t mark = db->nundo;
    for (proven_size_t i = 0; i < db->nhits; ++i) {
        if (PROVEN_IS_OK(e = delete_at(db, t, ((const proven_u32 *)(void *)db->hits.p)[i]))) continue;
        proven_tdb_internal_undo_to(db, mark);
        return e;
    }
    if (deleted) *deleted = db->nhits;
    return PROVEN_OK;
}

/* ---- reading rows -------------------------------------------------------------------------- */

proven_err_t proven_tdb_get(proven_tdb_txn_t *x, proven_u32 table, proven_u64 row, proven_u32 column, proven_tdb_value_t *out) {
    proven_tdb_table_t *t;
    proven_u32 pos;
    const proven_err_t e = enter(x, false, table, &t);
    if (!PROVEN_IS_OK(e)) return e;
    if (!out || column >= t->ncols) return PROVEN_ERR_INVALID_ARG;
    if (!proven_tdb_internal_position(t, row, &pos)) return PROVEN_ERR_NOT_FOUND;
    cell_value(&tdb_cols(t)[column], pos, out);
    return PROVEN_OK;
}

proven_err_t proven_tdb_get_row(proven_tdb_txn_t *x, proven_u32 table, proven_u64 row, proven_tdb_value_t *out, proven_size_t n) {
    proven_tdb_table_t *t;
    proven_u32 pos;
    const proven_err_t e = enter(x, false, table, &t);
    if (!PROVEN_IS_OK(e)) return e;
    if ((n && !out) || n > t->ncols) return PROVEN_ERR_INVALID_ARG;
    if (!proven_tdb_internal_position(t, row, &pos)) return PROVEN_ERR_NOT_FOUND;
    for (proven_size_t i = 0; i < n; ++i) cell_value(&tdb_cols(t)[i], pos, &out[i]);
    return PROVEN_OK;
}

/* ---- tables -------------------------------------------------------------------------------- */

static bool name_ok(proven_u8str_view_t s) {
    return s.ptr && s.size >= 1 && s.size <= 255 && PROVEN_IS_OK(proven_utf8_validate(s, NULL)) && !proven_sys_mem_chr(s.ptr, 0, s.size);
}
static bool same_name(const proven_tdb_mem_t *name, proven_size_t len, proven_u8str_view_t s) {
    return len == s.size && proven_sys_mem_cmp(name->p, s.ptr, len) == 0;
}
static bool column_ok(const proven_tdb_column_t *c) {
    return name_ok(c->name) && c->kind >= PROVEN_TDB_BOOL && c->kind <= PROVEN_TDB_BLOB &&
           !(c->flags & ~(PROVEN_TDB_NULLABLE | PROVEN_TDB_HASH | PROVEN_TDB_UNIQUE));
}
static proven_err_t copy_name(proven_tdb_t *db, proven_tdb_mem_t *m, proven_size_t *len, proven_u8str_view_t s) {
    const proven_err_t e = proven_tdb_internal_reserve(db, m, s.size, false);
    if (!PROVEN_IS_OK(e)) return e;
    proven_sys_mem_copy(m->p, s.ptr, s.size);
    *len = s.size;
    return PROVEN_OK;
}

/* An empty column at the end of the table; the table's array has room. */
static proven_err_t begin_column(proven_tdb_t *db, proven_tdb_table_t *t, const proven_tdb_column_t *def) {
    proven_tdb_col_t *c = &tdb_cols(t)[t->ncols];
    *c = (proven_tdb_col_t){ .kind = def->kind, .flags = def->flags | (def->flags & PROVEN_TDB_UNIQUE ? PROVEN_TDB_HASH : 0) };
    return copy_name(db, &c->name, &c->name_len, def->name);
}

bool proven_tdb_internal_columns_ok(proven_u8str_view_t name, const proven_tdb_column_t *columns, proven_size_t n, proven_err_t *why) {
    *why = PROVEN_ERR_INVALID_ARG;
    if (!columns || n < 1 || n > PROVEN_TDB_MAX_COLUMNS || !name_ok(name)) return false;
    for (proven_size_t i = 0; i < n; ++i) {
        if (!column_ok(&columns[i])) return false;
        for (proven_size_t k = 0; k < i; ++k)
            if (columns[k].name.size == columns[i].name.size &&
                proven_sys_mem_cmp(columns[k].name.ptr, columns[i].name.ptr, columns[i].name.size) == 0) {
                *why = PROVEN_ERR_EXISTS;
                return false;
            }
    }
    return true;
}

proven_err_t proven_tdb_internal_new_table(proven_tdb_t *db, proven_u32 id, proven_u8str_view_t name, const proven_tdb_column_t *columns,
                                           proven_size_t n, proven_tdb_table_t **out) {
    proven_result_mem_mut_t r = db->alloc.alloc_fn(db->alloc.ctx, sizeof(proven_tdb_table_t), alignof(proven_tdb_table_t));
    if (!PROVEN_IS_OK(r.err)) return r.err;
    proven_tdb_table_t *t = (proven_tdb_table_t *)(void *)r.value.ptr;
    *t = (proven_tdb_table_t){ .id = id, .next_row = 1 };
    proven_err_t e = copy_name(db, &t->name, &t->name_len, name);
    if (PROVEN_IS_OK(e)) e = reserve_n(db, &t->cols, n, sizeof(proven_tdb_col_t), false);
    for (proven_size_t i = 0; i < n && PROVEN_IS_OK(e); ++i) {
        e = begin_column(db, t, &columns[i]);
        if (PROVEN_IS_OK(e)) ++t->ncols;
    }
    if (PROVEN_IS_OK(e)) *out = t;
    else proven_tdb_internal_free_table(db, t);
    return e;
}

proven_err_t proven_tdb_internal_add_table(proven_tdb_t *db, proven_tdb_table_t *t) {
    const proven_err_t e = reserve_n(db, &db->tables, db->ntables + 1, sizeof(proven_tdb_table_t *), false);
    if (PROVEN_IS_OK(e)) ((proven_tdb_table_t **)(void *)db->tables.p)[db->ntables++] = t;
    return e;
}

proven_err_t proven_tdb_internal_build_index(proven_tdb_t *db, proven_tdb_col_t *c, proven_u32 n) {
    if (!hashed(c) || !n) return PROVEN_OK;
    proven_err_t e;
    if (linked(c) && !PROVEN_IS_OK(e = reserve_n(db, &c->links, n, sizeof(proven_tdb_link_t), false))) return e;
    for (proven_u32 pos = 0; pos < n; ++pos) {
        if (!PROVEN_IS_OK(e = index_reserve(db, c))) return e;
        if ((c->flags & PROVEN_TDB_UNIQUE) && !tdb_is_null(c, pos)) {
            proven_tdb_value_t v;
            cell_value(c, pos, &v);
            if (proven_tdb_internal_lookup(db, c, &v)) return PROVEN_ERR_EXISTS;
        }
        index_put(db, c, pos);
    }
    return PROVEN_OK;
}

proven_err_t proven_tdb_create_table(proven_tdb_txn_t *x, proven_u8str_view_t name, const proven_tdb_column_t *columns,
                                     proven_size_t n, proven_u32 *table) {
    proven_err_t e = PROVEN_OK;
    if (!x || !table) return PROVEN_ERR_INVALID_ARG;
    const bool fine = proven_tdb_internal_columns_ok(name, columns, n, &e);
    if (!fine && e == PROVEN_ERR_INVALID_ARG) return e;
    if (!tdb_live(x) || !x->write) return PROVEN_ERR_INVALID_STATE;
    if (!fine) return e;
    proven_tdb_t *db = x->db;
    proven_u32 taken;
    if (PROVEN_IS_OK(proven_tdb_table(x, name, &taken))) return PROVEN_ERR_EXISTS;
    if (db->next_table == 0xffffffffu) return PROVEN_ERR_OVERFLOW;
    const proven_tdb_record_t rec = { .op = TDB_R_CREATE_TABLE, .table = db->next_table, .name = name, .columns = columns, .ncolumns = n };
    proven_tdb_table_t *t;
    if (!PROVEN_IS_OK(e = proven_tdb_internal_record(db, &rec)) || !PROVEN_IS_OK(e = undo_reserve(db)) ||
        !PROVEN_IS_OK(e = proven_tdb_internal_new_table(db, db->next_table, name, columns, n, &t)))
        return e;
    if (!PROVEN_IS_OK(e = proven_tdb_internal_add_table(db, t))) {
        proven_tdb_internal_free_table(db, t);
        return e;
    }
    undo_push(db, (proven_tdb_undo_t){ .op = TDB_U_CREATE, .table = t->id, .cell = db->next_table });
    *table = db->next_table++;
    return PROVEN_OK;
}

proven_err_t proven_tdb_drop_table(proven_tdb_txn_t *x, proven_u32 table) {
    proven_tdb_table_t *t;
    proven_err_t e = enter(x, true, table, &t);
    const proven_tdb_record_t rec = { .op = TDB_R_DROP_TABLE, .table = table };
    if (!PROVEN_IS_OK(e) || !PROVEN_IS_OK(e = proven_tdb_internal_record(x->db, &rec)) || !PROVEN_IS_OK(e = undo_reserve(x->db))) return e;
    t->dropped = true;
    undo_push(x->db, (proven_tdb_undo_t){ .op = TDB_U_DROP, .table = table });
    return PROVEN_OK;
}

/* The new column's cells: `fill` for every row that is there. */
static proven_err_t fill_column(proven_tdb_t *db, const proven_tdb_table_t *t, proven_tdb_col_t *c, const proven_tdb_value_t *fill, const proven_byte_t *bytes) {
    const proven_size_t n = t->nrows, len = proven_tdb_internal_bytes(fill).size;
    proven_size_t total;
    proven_err_t e;
    if (PROVEN_CKD_MUL(&total, len, (proven_size_t)t->live)) return PROVEN_ERR_OVERFLOW;
    if (!n) return PROVEN_OK;
    if (!PROVEN_IS_OK(e = reserve_n(db, &c->cells, n, sizeof(proven_u64), false)) ||
        ((c->flags & PROVEN_TDB_NULLABLE) && !PROVEN_IS_OK(e = reserve_bits(db, &c->nulls, n))) ||
        (linked(c) && !PROVEN_IS_OK(e = reserve_n(db, &c->links, n, sizeof(proven_tdb_link_t), false))) ||
        (hashed(c) && !PROVEN_IS_OK(e = index_reserve(db, c))) || !PROVEN_IS_OK(e = heap_reserve(db, c, total)))
        return e;
    const proven_tdb_value_t none = { .kind = PROVEN_TDB_NULL };
    for (proven_u32 pos = 0; pos < t->nrows; ++pos) {
        const bool dead = tdb_bit(&t->dead, pos);
        tdb_words(&c->cells)[pos] = store_cell(c, dead ? &none : fill, bytes);
        if (c->flags & PROVEN_TDB_NULLABLE) tdb_bit_put(&c->nulls, pos, dead || fill->kind == PROVEN_TDB_NULL);
        if (!dead) index_put(db, c, pos);
    }
    c->live_bytes = total;
    return PROVEN_OK;
}

proven_err_t proven_tdb_add_column(proven_tdb_txn_t *x, proven_u32 table, const proven_tdb_column_t *column, proven_tdb_value_t fill) {
    proven_tdb_table_t *t;
    proven_err_t e = enter(x, true, table, &t);
    if (!PROVEN_IS_OK(e)) return e;
    if (!column || !column_ok(column) || t->ncols == PROVEN_TDB_MAX_COLUMNS) return PROVEN_ERR_INVALID_ARG;
    for (proven_u32 i = 0; i < t->ncols; ++i)
        if (same_name(&tdb_cols(t)[i].name, tdb_cols(t)[i].name_len, column->name)) return PROVEN_ERR_EXISTS;
    proven_tdb_t *db = x->db;
    const proven_tdb_col_t like = { .kind = column->kind, .flags = column->flags };
    if (!PROVEN_IS_OK(e = check_value(db, &like, &fill))) return e;
    if ((column->flags & PROVEN_TDB_UNIQUE) && fill.kind != PROVEN_TDB_NULL && t->live > 1) return PROVEN_ERR_EXISTS;
    const proven_tdb_record_t rec = { .op = TDB_R_ADD_COLUMN, .table = table, .columns = column, .ncolumns = 1, .values = &fill, .nvalues = 1 };
    if (!PROVEN_IS_OK(e = proven_tdb_internal_record(db, &rec)) || !PROVEN_IS_OK(e = undo_reserve(db)) ||
        !PROVEN_IS_OK(e = reserve_n(db, &t->cols, (proven_size_t)t->ncols + 1, sizeof(proven_tdb_col_t), false)))
        return e;
    proven_tdb_col_t *c = &tdb_cols(t)[t->ncols];
    e = begin_column(db, t, column);
    if (PROVEN_IS_OK(e)) e = fill_column(db, t, c, &fill, proven_tdb_internal_bytes(&fill).ptr);
    if (!PROVEN_IS_OK(e)) {
        free_col(db, c);
        return e;
    }
    ++t->ncols;
    undo_push(db, (proven_tdb_undo_t){ .op = TDB_U_ADD_COLUMN, .table = table });
    return PROVEN_OK;
}

proven_err_t proven_tdb_next_table(proven_tdb_txn_t *x, proven_u32 after, proven_u32 *table) {
    if (!x || !table) return PROVEN_ERR_INVALID_ARG;
    if (!tdb_live(x)) return PROVEN_ERR_INVALID_STATE;
    proven_tdb_table_t *const *all = (proven_tdb_table_t *const *)(void *)x->db->tables.p;
    for (proven_size_t i = 0; i < x->db->ntables; ++i) {
        if (all[i]->id <= after || all[i]->dropped) continue;
        *table = all[i]->id;
        return PROVEN_OK;
    }
    return PROVEN_ERR_NOT_FOUND;
}

proven_err_t proven_tdb_table(proven_tdb_txn_t *x, proven_u8str_view_t name, proven_u32 *table) {
    if (!x || !table || (name.size && !name.ptr)) return PROVEN_ERR_INVALID_ARG;
    if (!tdb_live(x)) return PROVEN_ERR_INVALID_STATE;
    proven_tdb_table_t *const *all = (proven_tdb_table_t *const *)(void *)x->db->tables.p;
    for (proven_size_t i = 0; i < x->db->ntables; ++i) {
        if (all[i]->dropped || !same_name(&all[i]->name, all[i]->name_len, name)) continue;
        *table = all[i]->id;
        return PROVEN_OK;
    }
    return PROVEN_ERR_NOT_FOUND;
}

proven_err_t proven_tdb_table_info(proven_tdb_txn_t *x, proven_u32 table, proven_tdb_table_info_t *info) {
    proven_tdb_table_t *t;
    const proven_err_t e = enter(x, false, table, &t);
    if (!PROVEN_IS_OK(e)) return e;
    if (!info) return PROVEN_ERR_INVALID_ARG;
    *info = (proven_tdb_table_info_t){ .name = { .ptr = t->name.p, .size = t->name_len }, .columns = t->ncols, .rows = t->live, .next_row = t->next_row };
    return PROVEN_OK;
}

proven_err_t proven_tdb_column(proven_tdb_txn_t *x, proven_u32 table, proven_u8str_view_t name, proven_u32 *column) {
    proven_tdb_table_t *t;
    const proven_err_t e = enter(x, false, table, &t);
    if (!PROVEN_IS_OK(e)) return e;
    if (!column || (name.size && !name.ptr)) return PROVEN_ERR_INVALID_ARG;
    for (proven_u32 i = 0; i < t->ncols; ++i) {
        if (!same_name(&tdb_cols(t)[i].name, tdb_cols(t)[i].name_len, name)) continue;
        *column = i;
        return PROVEN_OK;
    }
    return PROVEN_ERR_NOT_FOUND;
}

proven_err_t proven_tdb_column_info(proven_tdb_txn_t *x, proven_u32 table, proven_u32 column, proven_tdb_column_t *info) {
    proven_tdb_table_t *t;
    const proven_err_t e = enter(x, false, table, &t);
    if (!PROVEN_IS_OK(e)) return e;
    if (!info || column >= t->ncols) return PROVEN_ERR_INVALID_ARG;
    const proven_tdb_col_t *c = &tdb_cols(t)[column];
    *info = (proven_tdb_column_t){ .name = { .ptr = c->name.p, .size = c->name_len }, .kind = c->kind, .flags = c->flags };
    return PROVEN_OK;
}

proven_err_t proven_tdb_app_version(proven_tdb_txn_t *x, proven_u32 *version) {
    if (!x || !version) return PROVEN_ERR_INVALID_ARG;
    if (!tdb_live(x)) return PROVEN_ERR_INVALID_STATE;
    *version = x->db->app_version;
    return PROVEN_OK;
}

proven_err_t proven_tdb_set_app_version(proven_tdb_txn_t *x, proven_u32 version) {
    if (!x) return PROVEN_ERR_INVALID_ARG;
    if (!tdb_live(x) || !x->write) return PROVEN_ERR_INVALID_STATE;
    const proven_tdb_record_t rec = { .op = TDB_R_APP_VERSION, .table = version };
    proven_err_t e;
    if (!PROVEN_IS_OK(e = proven_tdb_internal_record(x->db, &rec)) || !PROVEN_IS_OK(e = undo_reserve(x->db))) return e;
    undo_push(x->db, (proven_tdb_undo_t){ .op = TDB_U_VERSION, .cell = x->db->app_version });
    x->db->app_version = version;
    return PROVEN_OK;
}

proven_err_t proven_tdb_internal_next(proven_tdb_txn_t *x, proven_u32 table, proven_u64 to) {
    proven_tdb_table_t *t = NULL;
    proven_err_t e = table ? enter(x, true, table, &t) : PROVEN_OK;
    if (!PROVEN_IS_OK(e)) return e;
    proven_tdb_t *db = x->db;
    const proven_u64 now = t ? t->next_row : db->next_table;
    if (to <= now || (!t && to > 0xffffffffu)) return PROVEN_ERR_INVALID_ARG;
    const proven_tdb_record_t rec = { .op = TDB_R_NEXT, .table = table, .row = to };
    if (!PROVEN_IS_OK(e = proven_tdb_internal_record(db, &rec)) || !PROVEN_IS_OK(e = undo_reserve(db))) return e;
    undo_push(db, (proven_tdb_undo_t){ .op = TDB_U_NEXT, .table = table, .cell = now });
    if (t) t->next_row = to;
    else db->next_table = (proven_u32)to;
    return PROVEN_OK;
}
