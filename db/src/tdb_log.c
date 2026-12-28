/* SPDX-License-Identifier: MIT */
/* tdb_log.c - the .tdl: a transaction a frame; keeping, replaying, checkpoints (RFC-0074 section 6).
 *
 *   head, 48 bytes: "PVTDBLOG", u32 version, u32 flags (1: PROVEN_TDB_RELAXED), u64 the first frame's
 *                   number, id[16] of the .tdb, u32 0, u32 crc of the 44 bytes before it
 *   each frame:     u32 "TDBF", u32 length of the records, u64 number, records, u32 crc
 *   each record:    u8 operation, u32 table, and by the operation what write_record writes
 *
 * A frame's crc goes on from the crc of the id, so another database's frame does not fit here.
 * Numbers follow one another without a gap. */

#include "proven_internal_tdb.h"
#include "proven/bit.h"
#include "proven/hash.h"
#include "../../platform/proven_sys_mem.h"

#define FRAME_MAGIC 0x46424454u /* "TDBF" */
#define LOG_RELAXED 1u
#define FRAME_KEEP ((proven_size_t)1 << 20) /* a frame's memory above this goes back after use */

static const proven_byte_t LOG_MAGIC[8] = { 'P', 'V', 'T', 'D', 'B', 'L', 'O', 'G' };

static proven_u8str_view_t base_path(const proven_tdb_t *db) { return (proven_u8str_view_t){ .ptr = db->path.p, .size = db->path_len }; }
static proven_u32 id_crc(const proven_tdb_t *db) { return proven_crc32((proven_mem_view_t){ .ptr = db->id, .size = 16 }); }

/* ---- records ------------------------------------------------------------------------------- */

/* Writes at `p`, or with no `p` only counts. */
typedef struct {
    proven_byte_t *p;
    proven_size_t  n;
    bool           too_much;
} proven_tdb_pen_t;

static void pen_bytes(proven_tdb_pen_t *w, const void *src, proven_size_t n) {
    if (w->p && n) proven_sys_mem_copy(w->p + w->n, src, n);
    if (PROVEN_CKD_ADD(&w->n, w->n, n)) w->too_much = true;
}
static void pen_u8(proven_tdb_pen_t *w, proven_u32 v) {
    const proven_byte_t b = (proven_byte_t)v;
    pen_bytes(w, &b, 1);
}
static void pen_u32(proven_tdb_pen_t *w, proven_u32 v) {
    proven_byte_t b[4];
    proven_store_u32_le(b, v);
    pen_bytes(w, b, 4);
}
static void pen_u64(proven_tdb_pen_t *w, proven_u64 v) {
    proven_byte_t b[8];
    proven_store_u64_le(b, v);
    pen_bytes(w, b, 8);
}
static void pen_name(proven_tdb_pen_t *w, proven_u8str_view_t s) {
    pen_u8(w, (proven_u32)s.size);
    pen_bytes(w, s.ptr, s.size);
}
static void pen_value(proven_tdb_pen_t *w, const proven_tdb_value_t *v) {
    pen_u8(w, (proven_u32)v->kind);
    if (v->kind == PROVEN_TDB_NULL) return;
    if (v->kind == PROVEN_TDB_BOOL) {
        pen_u8(w, v->as.boolean ? 1 : 0);
    } else if (tdb_is_bytes(v->kind)) {
        const proven_mem_view_t b = proven_tdb_internal_bytes(v);
        pen_u32(w, (proven_u32)b.size); /* fits: a value is at most max_value, itself at most 32 bits */
        pen_bytes(w, b.ptr, b.size);
    } else {
        pen_u64(w, proven_tdb_internal_number(v));
    }
}

static void write_record(proven_tdb_pen_t *w, const proven_tdb_record_t *r) {
    pen_u8(w, (proven_u32)r->op);
    pen_u32(w, r->table);
    if (r->op == TDB_R_INSERT || r->op == TDB_R_DELETE || r->op == TDB_R_SET || r->op == TDB_R_NEXT) pen_u64(w, r->row);
    if (r->op == TDB_R_INSERT) pen_u32(w, (proven_u32)r->nvalues);
    if (r->op == TDB_R_SET) pen_u32(w, r->column);
    if (r->op == TDB_R_CREATE_TABLE) {
        pen_name(w, r->name);
        pen_u32(w, (proven_u32)r->ncolumns);
    }
    for (proven_size_t i = 0; i < r->ncolumns; ++i) {
        pen_u8(w, (proven_u32)r->columns[i].kind);
        pen_u32(w, r->columns[i].flags);
        pen_name(w, r->columns[i].name);
    }
    for (proven_size_t i = 0; i < r->nvalues; ++i) pen_value(w, &r->values[i]);
}

proven_err_t proven_tdb_internal_record(proven_tdb_t *db, const proven_tdb_record_t *r) {
    db->record_end = db->frame_len;
    if (!db->filed) return PROVEN_OK;
    proven_tdb_pen_t w = { 0 };
    write_record(&w, r);
    /* Room is kept for the crc, so that keeping the transaction needs no memory. */
    if (w.too_much || w.n > db->max_txn - (db->frame_len - TDB_FRAME_HEAD)) return PROVEN_ERR_LIMIT;
    const proven_err_t e = proven_tdb_internal_reserve(db, &db->frame, db->frame_len + w.n + 4, false);
    if (!PROVEN_IS_OK(e)) return e;
    w = (proven_tdb_pen_t){ .p = db->frame.p + db->frame_len };
    write_record(&w, r);
    db->record_end = db->frame_len + w.n;
    return PROVEN_OK;
}

/* ---- keeping a transaction ------------------------------------------------------------------ */

proven_err_t proven_tdb_internal_log_commit(proven_tdb_t *db) {
    const proven_size_t n = db->frame_len;
    proven_byte_t *p = db->frame.p;
    proven_store_u32_le(p, FRAME_MAGIC);
    proven_store_u32_le(p + 4, (proven_u32)(n - TDB_FRAME_HEAD));
    proven_store_u64_le(p + 8, db->seq + 1);
    proven_store_u32_le(p + n, proven_crc32_update(id_crc(db), (proven_mem_view_t){ .ptr = p, .size = n }));
    proven_err_t e = db->io->write(db->io_ctx, db->log, db->log_end, (proven_mem_view_t){ .ptr = p, .size = n + 4 });
    if (PROVEN_IS_OK(e) && !db->log_relaxed) e = db->io->sync(db->io_ctx, db->log);
    if (!PROVEN_IS_OK(e)) {
        db->failure = e;
        return PROVEN_ERR_IO;
    }
    ++db->seq;
    db->log_end += n + 4;
    db->frame_len = TDB_FRAME_HEAD;
    if (db->frame.cap > FRAME_KEEP) proven_tdb_internal_release(db, &db->frame);
    return PROVEN_OK;
}

/* ---- a new log ------------------------------------------------------------------------------ */

static proven_err_t open_log(proven_tdb_t *db) {
    proven_tdb_mem_t m = { 0 };
    proven_u8str_view_t path;
    proven_err_t e = proven_tdb_internal_path(db, &m, base_path(db), ".tdl", &path);
    if (PROVEN_IS_OK(e)) e = db->io->open(db->io_ctx, db->alloc, path, (proven_fs_mode_t)(PROVEN_FS_READ | PROVEN_FS_WRITE), &db->log);
    db->log_open = PROVEN_IS_OK(e);
    proven_tdb_internal_release(db, &m);
    return e;
}

/* An empty log that begins after db->seq, in place of the one there is. Until the old one is
 * closed an error changes nothing; after that it is db->failure. */
static proven_err_t new_log(proven_tdb_t *db) {
    proven_byte_t h[TDB_LOG_HEAD] = { 0 };
    proven_sys_mem_copy(h, LOG_MAGIC, 8);
    proven_store_u32_le(h + 8, 1);
    proven_store_u32_le(h + 12, db->relaxed ? LOG_RELAXED : 0);
    proven_store_u64_le(h + 16, db->seq + 1);
    proven_sys_mem_copy(h + 24, db->id, 16);
    proven_store_u32_le(h + 44, proven_crc32((proven_mem_view_t){ .ptr = h, .size = 44 }));
    proven_tdb_out_t o;
    proven_tdb_internal_out_begin(&o, db, base_path(db), ".tdl");
    proven_tdb_internal_out_bytes(&o, h, sizeof h);
    proven_tdb_internal_out_seal(&o);
    const bool swap = PROVEN_IS_OK(o.err);
    if (swap && db->log_open) { /* Windows replaces no file that is open */
        db->log_open = false;
        (void)db->io->close(db->io_ctx, db->log); /* all it held is in the .tdb, on the disk */
    }
    proven_err_t e = proven_tdb_internal_out_end(&o);
    if (PROVEN_IS_OK(e)) e = open_log(db);
    if (!PROVEN_IS_OK(e)) {
        if (swap) db->failure = e;
        return e;
    }
    db->log_base = db->seq + 1;
    db->log_end = TDB_LOG_HEAD;
    db->log_relaxed = db->relaxed;
    return PROVEN_OK;
}

proven_err_t proven_tdb_internal_checkpoint(proven_tdb_t *db, bool force) {
    const bool empty = db->log_open && db->log_end == TDB_LOG_HEAD && db->log_base == db->seq + 1 && db->log_relaxed == db->relaxed;
    if (empty && !db->standalone && !force) return db->checkpoint_err = PROVEN_OK;
    proven_err_t e = proven_tdb_internal_snap_write(db, base_path(db), db->id, false, db->relaxed);
    if (PROVEN_IS_OK(e)) {
        db->standalone = false;
        if (!empty) e = new_log(db);
    }
    proven_tdb_internal_release(db, &db->chunk);
    db->checkpoint_err = e;
    db->checkpoint_next = PROVEN_IS_OK(e) ? 0 : db->log_end + db->checkpoint_bytes / 4;
    return e;
}

/* ---- replaying ------------------------------------------------------------------------------ */

typedef struct {
    const proven_byte_t *p;
    proven_size_t        left;
    bool                 bad;
} proven_tdb_eye_t;

static const proven_byte_t *eye_bytes(proven_tdb_eye_t *r, proven_size_t n) {
    static const proven_byte_t none[8] = { 0 }; /* for the numbers, the only ones that read past `bad` */
    if (r->bad || n > r->left) {
        r->bad = true;
        return none;
    }
    const proven_byte_t *p = r->p;
    r->p += n;
    r->left -= n;
    return p;
}
static proven_u32 eye_u8(proven_tdb_eye_t *r) { return *eye_bytes(r, 1); }
static proven_u32 eye_u32(proven_tdb_eye_t *r) { return proven_load_u32_le(eye_bytes(r, 4)); }
static proven_u64 eye_u64(proven_tdb_eye_t *r) { return proven_load_u64_le(eye_bytes(r, 8)); }
static proven_u8str_view_t eye_view(proven_tdb_eye_t *r, proven_size_t n) {
    const proven_byte_t *p = eye_bytes(r, n);
    return r->bad ? (proven_u8str_view_t){ 0 } : (proven_u8str_view_t){ .ptr = p, .size = n };
}
static proven_tdb_value_t eye_value(proven_tdb_eye_t *r) {
    const proven_u32 k = eye_u8(r);
    switch (k) {
        case PROVEN_TDB_NULL: break;
        case PROVEN_TDB_BOOL: {
            const proven_u32 b = eye_u8(r);
            if (b > 1) r->bad = true;
            return proven_tdb_bool(b == 1);
        }
        case PROVEN_TDB_I64: return proven_tdb_i64((proven_i64)eye_u64(r));
        case PROVEN_TDB_F64: {
            const proven_u64 b = eye_u64(r);
            double d;
            proven_sys_mem_copy(&d, &b, sizeof d);
            return proven_tdb_f64(d);
        }
        case PROVEN_TDB_TEXT: return proven_tdb_text(eye_view(r, eye_u32(r)));
        case PROVEN_TDB_BLOB: {
            const proven_u8str_view_t s = eye_view(r, eye_u32(r));
            return proven_tdb_blob((proven_mem_view_t){ .ptr = s.ptr, .size = s.size });
        }
        default: r->bad = true;
    }
    return proven_tdb_null();
}
static proven_tdb_column_t eye_column(proven_tdb_eye_t *r) {
    const proven_u32 kind = eye_u8(r), flags = eye_u32(r);
    if (kind < PROVEN_TDB_BOOL || kind > PROVEN_TDB_BLOB) r->bad = true;
    return (proven_tdb_column_t){ .kind = r->bad ? PROVEN_TDB_BOOL : (proven_tdb_kind_t)kind, .flags = flags, .name = eye_view(r, eye_u8(r)) };
}

/* One record, through the calls that made it: they check everything again. */
static proven_err_t replay_record(proven_tdb_t *db, proven_tdb_eye_t *r) {
    proven_tdb_txn_t *t = &db->txn;
    const proven_u32 op = eye_u8(r), table = eye_u32(r);
    switch (op) {
        case TDB_R_INSERT: {
            proven_tdb_value_t v[PROVEN_TDB_MAX_COLUMNS];
            const proven_u64 row = eye_u64(r);
            const proven_u32 n = eye_u32(r);
            if (n > PROVEN_TDB_MAX_COLUMNS) return PROVEN_ERR_CORRUPT;
            for (proven_u32 i = 0; i < n; ++i) v[i] = eye_value(r);
            return r->bad ? PROVEN_ERR_CORRUPT : proven_tdb_insert_as(t, table, row, v, n);
        }
        case TDB_R_DELETE: {
            const proven_u64 row = eye_u64(r);
            return r->bad ? PROVEN_ERR_CORRUPT : proven_tdb_delete(t, table, row);
        }
        case TDB_R_SET: {
            const proven_u64 row = eye_u64(r);
            const proven_u32 column = eye_u32(r);
            const proven_tdb_value_t v = eye_value(r);
            return r->bad ? PROVEN_ERR_CORRUPT : proven_tdb_set(t, table, row, column, v);
        }
        case TDB_R_CREATE_TABLE: {
            proven_tdb_column_t c[PROVEN_TDB_MAX_COLUMNS];
            const proven_u8str_view_t name = eye_view(r, eye_u8(r));
            const proven_u32 n = eye_u32(r);
            if (n > PROVEN_TDB_MAX_COLUMNS || table != db->next_table) return PROVEN_ERR_CORRUPT;
            for (proven_u32 i = 0; i < n; ++i) c[i] = eye_column(r);
            proven_u32 made;
            return r->bad ? PROVEN_ERR_CORRUPT : proven_tdb_create_table(t, name, c, n, &made);
        }
        case TDB_R_DROP_TABLE: return r->bad ? PROVEN_ERR_CORRUPT : proven_tdb_drop_table(t, table);
        case TDB_R_ADD_COLUMN: {
            const proven_tdb_column_t c = eye_column(r);
            const proven_tdb_value_t v = eye_value(r);
            return r->bad ? PROVEN_ERR_CORRUPT : proven_tdb_add_column(t, table, &c, v);
        }
        case TDB_R_APP_VERSION: return r->bad ? PROVEN_ERR_CORRUPT : proven_tdb_set_app_version(t, table);
        case TDB_R_NEXT: {
            const proven_u64 to = eye_u64(r);
            return r->bad ? PROVEN_ERR_CORRUPT : proven_tdb_internal_next(t, table, to);
        }
        default: return PROVEN_ERR_CORRUPT;
    }
}

static proven_err_t replay(proven_tdb_t *db, const proven_byte_t *p, proven_size_t n) {
    proven_tdb_eye_t r = { .p = p, .left = n };
    db->txn.active = db->txn.write = true;
    proven_err_t e = PROVEN_OK;
    while (r.left && PROVEN_IS_OK(e)) e = replay_record(db, &r);
    db->txn.active = false;
    if (!PROVEN_IS_OK(e)) return e == PROVEN_ERR_NOMEM ? e : PROVEN_ERR_CORRUPT;
    proven_tdb_internal_commit(db);
    return PROVEN_OK;
}

/* The length of the whole frame at `p`, or 0 when there is none. */
static proven_size_t frame_at(proven_u32 seed, const proven_byte_t *p, proven_size_t left, proven_u64 *seq) {
    if (left < TDB_FRAME_HEAD + 5 || proven_load_u32_le(p) != FRAME_MAGIC) return 0;
    const proven_size_t n = proven_load_u32_le(p + 4);
    if (n < 1 || n > TDB_MAX_FRAME || n > left - TDB_FRAME_HEAD - 4) return 0;
    const proven_size_t body = TDB_FRAME_HEAD + n;
    if (proven_load_u32_le(p + body) != proven_crc32_update(seed, (proven_mem_view_t){ .ptr = p, .size = body })) return 0;
    *seq = proven_load_u64_le(p + 8);
    return body + 4;
}

/* The log in memory: replay it, and make the file end where the last good frame does. */
static proven_err_t recover_from(proven_tdb_t *db, const proven_byte_t *p, proven_size_t size, proven_tdb_open_info_t *info, proven_u64 *next) {
    if (size < TDB_LOG_HEAD || proven_sys_mem_cmp(p, LOG_MAGIC, 8) != 0 ||
        proven_load_u32_le(p + 44) != proven_crc32((proven_mem_view_t){ .ptr = p, .size = 44 }))
        return PROVEN_ERR_CORRUPT;
    const proven_u32 flags = proven_load_u32_le(p + 12);
    if (proven_load_u32_le(p + 8) != 1 || (flags & ~LOG_RELAXED) || proven_load_u32_le(p + 40)) return PROVEN_ERR_UNSUPPORTED;
    db->log_base = proven_load_u64_le(p + 16);
    db->log_relaxed = (flags & LOG_RELAXED) != 0;
    if (proven_sys_mem_cmp(p + 24, db->id, 16) != 0 || db->log_base < 1 || db->log_base - 1 > db->seq) return PROVEN_ERR_CORRUPT;

    const proven_u32 seed = id_crc(db);
    proven_size_t at = TDB_LOG_HEAD, last = 0, last_size = 0, n;
    proven_u64 want = db->log_base, seq;
    while ((n = frame_at(seed, p + at, size - at, &seq)) != 0 && seq == want) {
        if (seq > db->seq) { /* the .tdb has the ones before */
            const proven_err_t e = replay(db, p + at + TDB_FRAME_HEAD, n - TDB_FRAME_HEAD - 4);
            if (!PROVEN_IS_OK(e)) return e;
            db->seq = seq;
            ++info->replayed;
        }
        last = at;
        last_size = n;
        at += n;
        ++want;
    }
    db->log_end = at;
    *next = want;
    proven_err_t e;
    if (at < size) {
        /* Each frame of a PROVEN_TDB_FULL log was on the disk before the next was begun, so only the
         * last can be unfinished. A good one after a bad one means that a kept one was damaged. */
        for (proven_size_t i = at + 1; i < size;) {
            n = frame_at(seed, p + i, size - i, &seq);
            if (n && seq >= want) ++info->dropped;
            i += n ? n : 1;
        }
        if (info->dropped && !db->log_relaxed && !(db->flags & PROVEN_TDB_OPEN_TRUNCATE_AT_DAMAGE)) return PROVEN_ERR_CORRUPT;
        info->truncated_bytes = size - at;
        if (!PROVEN_IS_OK(e = db->io->truncate(db->io_ctx, db->log, at))) return e;
    }
    /* The last frame may never have reached the disk: its process ended before the sync, or the sync
     * failed and the system now takes the page for written. Its bytes are written once more and
     * synced, before anyone acts on them. */
    if (!db->log_relaxed && last && !PROVEN_IS_OK(e = db->io->write(db->io_ctx, db->log, last, (proven_mem_view_t){ .ptr = p + last, .size = last_size })))
        return e;
    return (at < size || (!db->log_relaxed && last)) ? db->io->sync(db->io_ctx, db->log) : PROVEN_OK;
}

proven_err_t proven_tdb_internal_recover(proven_tdb_t *db, proven_tdb_open_info_t *info) {
    proven_u64 next = db->seq + 1; /* the number the log's next frame must have */
    proven_err_t e = open_log(db);
    if (e == PROVEN_ERR_NOT_FOUND) {
        if (!db->standalone) return PROVEN_ERR_CORRUPT;
        e = new_log(db);
    } else if (PROVEN_IS_OK(e)) {
        proven_u64 size;
        proven_tdb_mem_t all = { 0 };
        e = db->io->size(db->io_ctx, db->log, &size);
        if (PROVEN_IS_OK(e) && size > PROVEN_SIZE_MAX - 64) e = PROVEN_ERR_NOMEM;
        if (PROVEN_IS_OK(e)) e = proven_tdb_internal_reserve(db, &all, (proven_size_t)size + 1, false);
        if (PROVEN_IS_OK(e)) e = db->io->read(db->io_ctx, db->log, 0, (proven_mem_mut_t){ .ptr = all.p, .size = (proven_size_t)size });
        if (PROVEN_IS_OK(e)) e = recover_from(db, all.p, (proven_size_t)size, info, &next);
        proven_tdb_internal_release(db, &all);
        /* The process may have ended between a rename and its sync. */
        proven_tdb_mem_t m = { 0 };
        proven_u8str_view_t path;
        if (PROVEN_IS_OK(e)) e = proven_tdb_internal_path(db, &m, base_path(db), ".tdl", &path);
        if (PROVEN_IS_OK(e)) e = db->io->sync_name(db->io_ctx, db->alloc, path);
        proven_tdb_internal_release(db, &m);
    }
    if (!PROVEN_IS_OK(e)) return e;
    /* Three reasons for a new log at once: the .tdb still says it needs none; this one ends before the
     * .tdb does, and the next frame's number would leave a gap; its rule is not the database's. */
    if (db->standalone || next != db->seq + 1 || db->log_relaxed != db->relaxed) e = proven_tdb_internal_checkpoint(db, true);
    return e;
}
