/* SPDX-License-Identifier: MIT */
/* tdb_snap.c - the .tdb: every table as of one transaction (RFC-0074 section 6.2).
 *
 *   head, 56 bytes: "PVTDBSNP", u32 version, u32 flags, id[16], u64 seq, u32 next table,
 *                   u32 tables, u32 application version, u32 crc
 *   each table:     u32 "TDBT", u64 length of what follows up to the crc,
 *                   u32 id, u64 next row, u32 columns, u64 rows, name,
 *                   each column's kind u8, flags u32, name;
 *                   u64 row number of each row;
 *                   each column: a nullable one's bitmap in u64 words, then its cells: BOOL u8, I64
 *                   and F64 u64, TEXT and BLOB a u32 length each, then all their bytes;
 *                   u32 crc
 *   end:            u32 "TDBE", u64 length of the file, u32 crc
 *
 * Little-endian; a name is a u8 length and its bytes; a NULL cell is written as zero. Every crc is
 * the CRC-32 of all the file before it. The head's 56 bytes and the place of its crc stay in every
 * version, so that a later version is told from damage. */

#include "proven_internal_tdb.h"
#include "proven/bit.h"
#include "proven/hash.h"
#include "proven/random.h"
#include "../../platform/proven_sys_mem.h"

#define SNAP_HEAD 56u
#define SNAP_TABLE 0x54424454u /* "TDBT" */
#define SNAP_END 0x45424454u   /* "TDBE" */
#define SNAP_RELAXED 1u
#define SNAP_STANDALONE 2u
#define CHUNK ((proven_size_t)256u << 10)

static const proven_byte_t SNAP_MAGIC[8] = { 'P', 'V', 'T', 'D', 'B', 'S', 'N', 'P' };

/* ---- writing a file under another name ------------------------------------------------------ */

proven_err_t proven_tdb_internal_path(proven_tdb_t *db, proven_tdb_mem_t *m, proven_u8str_view_t base, const char *ending, proven_u8str_view_t *out) {
    proven_size_t n = 0;
    while (ending[n]) ++n;
    proven_size_t need;
    if (PROVEN_CKD_ADD(&need, base.size, n)) return PROVEN_ERR_INVALID_ARG;
    const proven_err_t e = proven_tdb_internal_reserve(db, m, need, false);
    if (!PROVEN_IS_OK(e)) return e;
    proven_sys_mem_copy(m->p, base.ptr, base.size);
    proven_sys_mem_copy(m->p + base.size, ending, n);
    *out = (proven_u8str_view_t){ .ptr = m->p, .size = need };
    return PROVEN_OK;
}

void proven_tdb_internal_out_begin(proven_tdb_out_t *o, proven_tdb_t *db, proven_u8str_view_t base, const char *ending) {
    *o = (proven_tdb_out_t){ .db = db };
    const proven_size_t n = base.size, name = n + 4, temp = name + 21;
    if (temp < n || name + temp < temp) {
        o->err = PROVEN_ERR_INVALID_ARG;
        return;
    }
    proven_byte_t r[8];
    if (!PROVEN_IS_OK(o->err = proven_tdb_internal_reserve(db, &o->names, name + temp, false)) ||
        !PROVEN_IS_OK(o->err = proven_tdb_internal_reserve(db, &db->chunk, CHUNK, false)))
        return;
    if (!proven_random_bytes(r, sizeof r)) {
        o->err = PROVEN_ERR_IO;
        return;
    }
    proven_byte_t *p = o->names.p;
    proven_sys_mem_copy(p, base.ptr, n);
    proven_sys_mem_copy(p + n, ending, 4);
    proven_sys_mem_copy(p + name, p, name);
    p[name + name] = '.';
    for (int i = 0; i < 16; ++i) p[name + name + 1 + (proven_size_t)i] = (proven_byte_t)"0123456789abcdef"[r[i / 2] >> (i & 1 ? 0 : 4) & 15];
    proven_sys_mem_copy(p + name + name + 17, ".tmp", 4);
    o->name = (proven_u8str_view_t){ .ptr = p, .size = name };
    o->temp = (proven_u8str_view_t){ .ptr = p + name, .size = temp };
    const int mode = PROVEN_FS_WRITE | PROVEN_FS_CREATE_NEW | (db->flags & PROVEN_TDB_OPEN_NOT_PRIVATE ? 0 : PROVEN_FS_OWNER_ONLY);
    o->err = db->io->open(db->io_ctx, db->alloc, o->temp, (proven_fs_mode_t)mode, &o->h);
    o->open = o->there = PROVEN_IS_OK(o->err);
}

static void out_flush(proven_tdb_out_t *o) {
    if (!o->fill || !PROVEN_IS_OK(o->err)) return;
    const proven_mem_view_t v = { .ptr = o->db->chunk.p, .size = o->fill };
    o->crc = proven_crc32_update(o->crc, v);
    o->err = o->db->io->write(o->db->io_ctx, o->h, o->at, v);
    o->at += o->fill;
    o->fill = 0;
}

void proven_tdb_internal_out_bytes(proven_tdb_out_t *o, const void *src, proven_size_t n) {
    const proven_byte_t *p = src;
    while (n && PROVEN_IS_OK(o->err)) {
        if (o->fill == CHUNK) out_flush(o);
        const proven_size_t k = n < CHUNK - o->fill ? n : CHUNK - o->fill;
        proven_sys_mem_copy(o->db->chunk.p + o->fill, p, k);
        o->fill += k;
        p += k;
        n -= k;
    }
}
static void out_u8(proven_tdb_out_t *o, proven_u32 v) {
    const proven_byte_t b = (proven_byte_t)v;
    proven_tdb_internal_out_bytes(o, &b, 1);
}
static void out_u32(proven_tdb_out_t *o, proven_u32 v) {
    proven_byte_t b[4];
    proven_store_u32_le(b, v);
    proven_tdb_internal_out_bytes(o, b, 4);
}
static void out_u64(proven_tdb_out_t *o, proven_u64 v) {
    proven_byte_t b[8];
    proven_store_u64_le(b, v);
    proven_tdb_internal_out_bytes(o, b, 8);
}
static void out_crc(proven_tdb_out_t *o) {
    out_flush(o);
    out_u32(o, o->crc);
}

void proven_tdb_internal_out_seal(proven_tdb_out_t *o) {
    if (!o->open) return;
    out_flush(o);
    if (PROVEN_IS_OK(o->err)) o->err = o->db->io->sync(o->db->io_ctx, o->h);
    const proven_err_t c = o->db->io->close(o->db->io_ctx, o->h);
    if (PROVEN_IS_OK(o->err)) o->err = c;
    o->open = false;
}

proven_err_t proven_tdb_internal_out_end(proven_tdb_out_t *o) {
    proven_tdb_t *db = o->db;
    proven_tdb_internal_out_seal(o);
    if (PROVEN_IS_OK(o->err)) {
        o->err = db->io->rename(db->io_ctx, db->alloc, o->temp, o->name);
        if (PROVEN_IS_OK(o->err)) {
            o->there = false;
            o->err = db->io->sync_name(db->io_ctx, db->alloc, o->name);
        }
    }
    if (o->there) (void)db->io->remove(db->io_ctx, db->alloc, o->temp);
    proven_tdb_internal_release(db, &o->names);
    return o->err;
}

/* ---- the tables, out ------------------------------------------------------------------------ */

static proven_size_t fixed_size(proven_tdb_kind_t k) { return k == PROVEN_TDB_BOOL ? 1 : tdb_is_bytes(k) ? 4 : 8; }

static void out_name(proven_tdb_out_t *o, const proven_tdb_mem_t *name, proven_size_t n) {
    out_u8(o, (proven_u32)n);
    proven_tdb_internal_out_bytes(o, name->p, n);
}

static void out_column(proven_tdb_out_t *o, const proven_tdb_table_t *t, const proven_tdb_col_t *c) {
    if (c->flags & PROVEN_TDB_NULLABLE) {
        proven_u64 word = 0;
        proven_u32 k = 0;
        for (proven_u32 pos = 0; pos < t->nrows; ++pos) {
            if (tdb_bit(&t->dead, pos)) continue;
            word |= (proven_u64)tdb_bit(&c->nulls, pos) << (k & 63);
            if ((++k & 63) == 0) {
                out_u64(o, word);
                word = 0;
            }
        }
        if (k & 63) out_u64(o, word);
    }
    for (proven_u32 pos = 0; pos < t->nrows; ++pos) {
        if (tdb_bit(&t->dead, pos)) continue;
        const proven_u64 v = tdb_is_null(c, pos) ? 0 : tdb_words(&c->cells)[pos];
        if (c->kind == PROVEN_TDB_BOOL) out_u8(o, (proven_u32)v);
        else if (tdb_is_bytes(c->kind)) out_u32(o, (proven_u32)(v >> 32));
        else out_u64(o, v);
    }
    for (proven_u32 pos = 0; tdb_is_bytes(c->kind) && pos < t->nrows; ++pos) {
        if (tdb_bit(&t->dead, pos)) continue;
        const proven_mem_view_t b = tdb_cell_bytes(c, pos);
        proven_tdb_internal_out_bytes(o, b.ptr, b.size);
    }
}

static void out_table(proven_tdb_out_t *o, const proven_tdb_table_t *t) {
    proven_u64 len = 4 + 8 + 4 + 8 + 1 + t->name_len + 8 * (proven_u64)t->live;
    for (proven_u32 i = 0; i < t->ncols; ++i) {
        const proven_tdb_col_t *c = &tdb_cols(t)[i];
        len += 1 + 4 + 1 + c->name_len + (proven_u64)fixed_size(c->kind) * t->live + c->live_bytes;
        if (c->flags & PROVEN_TDB_NULLABLE) len += ((proven_u64)t->live + 63) / 64 * 8;
    }
    out_u32(o, SNAP_TABLE);
    out_u64(o, len);
    out_u32(o, t->id);
    out_u64(o, t->next_row);
    out_u32(o, t->ncols);
    out_u64(o, t->live);
    out_name(o, &t->name, t->name_len);
    for (proven_u32 i = 0; i < t->ncols; ++i) {
        const proven_tdb_col_t *c = &tdb_cols(t)[i];
        out_u8(o, (proven_u32)c->kind);
        out_u32(o, c->flags);
        out_name(o, &c->name, c->name_len);
    }
    for (proven_u32 pos = 0; pos < t->nrows; ++pos)
        if (!tdb_bit(&t->dead, pos)) out_u64(o, tdb_words(&t->row_ids)[pos]);
    for (proven_u32 i = 0; i < t->ncols; ++i) out_column(o, t, &tdb_cols(t)[i]);
    out_crc(o);
}

proven_err_t proven_tdb_internal_snap_write(proven_tdb_t *db, proven_u8str_view_t base, const proven_byte_t id[16], bool standalone, bool relaxed) {
    proven_tdb_out_t o;
    proven_tdb_internal_out_begin(&o, db, base, ".tdb");
    proven_tdb_internal_out_bytes(&o, SNAP_MAGIC, 8);
    out_u32(&o, 1);
    out_u32(&o, (relaxed ? SNAP_RELAXED : 0) | (standalone ? SNAP_STANDALONE : 0));
    proven_tdb_internal_out_bytes(&o, id, 16);
    out_u64(&o, db->seq);
    out_u32(&o, db->next_table);
    out_u32(&o, (proven_u32)db->ntables);
    out_u32(&o, db->app_version);
    out_crc(&o);
    for (proven_size_t i = 0; i < db->ntables; ++i) out_table(&o, ((proven_tdb_table_t *const *)(void *)db->tables.p)[i]);
    out_u32(&o, SNAP_END);
    out_u64(&o, o.at + o.fill + 12); /* itself and the crc */
    out_crc(&o);
    return proven_tdb_internal_out_end(&o);
}

/* ---- the tables, in: nothing in the file is believed ---------------------------------------- */

typedef struct {
    proven_tdb_t       *db;
    proven_tdb_handle_t h;
    proven_u64          at, size; /* of the file: read into the chunk so far, and all */
    proven_size_t       pos, fill;
    proven_u64          left;     /* of the part being read */
    proven_u32          crc;
    proven_err_t        err;
} proven_tdb_in_t;

static void in_bytes(proven_tdb_in_t *in, void *dst, proven_size_t n) {
    proven_byte_t *p = dst;
    if (PROVEN_IS_OK(in->err) && n > in->left) in->err = PROVEN_ERR_CORRUPT;
    if (!PROVEN_IS_OK(in->err)) {
        if (n) proven_sys_mem_zero(p, n);
        return;
    }
    in->left -= n;
    while (n) {
        if (in->pos == in->fill) {
            const proven_u64 rest = in->size - in->at;
            const proven_size_t k = rest < CHUNK ? (proven_size_t)rest : CHUNK;
            in->err = k ? in->db->io->read(in->db->io_ctx, in->h, in->at, (proven_mem_mut_t){ .ptr = in->db->chunk.p, .size = k }) : PROVEN_ERR_CORRUPT;
            if (!PROVEN_IS_OK(in->err)) {
                proven_sys_mem_zero(p, n);
                return;
            }
            in->at += k;
            in->pos = 0;
            in->fill = k;
        }
        const proven_size_t k = n < in->fill - in->pos ? n : in->fill - in->pos;
        proven_sys_mem_copy(p, in->db->chunk.p + in->pos, k);
        in->crc = proven_crc32_update(in->crc, (proven_mem_view_t){ .ptr = p, .size = k });
        in->pos += k;
        p += k;
        n -= k;
    }
}
static proven_u32 in_u8(proven_tdb_in_t *in) {
    proven_byte_t b;
    in_bytes(in, &b, 1);
    return b;
}
static proven_u32 in_u32(proven_tdb_in_t *in) {
    proven_byte_t b[4];
    in_bytes(in, b, 4);
    return proven_load_u32_le(b);
}
static proven_u64 in_u64(proven_tdb_in_t *in) {
    proven_byte_t b[8];
    in_bytes(in, b, 8);
    return proven_load_u64_le(b);
}
static void in_check(proven_tdb_in_t *in, bool ok) {
    if (PROVEN_IS_OK(in->err) && !ok) in->err = PROVEN_ERR_CORRUPT;
}
static void in_crc(proven_tdb_in_t *in) {
    const proven_u32 want = in->crc;
    in->left = 4;
    in_check(in, in_u32(in) == want);
}
static bool in_ok(proven_tdb_in_t *in, proven_err_t e) {
    if (PROVEN_IS_OK(in->err)) in->err = e;
    return PROVEN_IS_OK(in->err);
}

/* `n` cells of `size` bytes, in place: from the end, for a narrow one is widened. */
static void in_cells(proven_tdb_in_t *in, proven_u64 *cells, proven_size_t n, proven_size_t size) {
    proven_byte_t *raw = (proven_byte_t *)(void *)cells;
    in_bytes(in, raw, n * size);
    for (proven_size_t i = n; i-- > 0;) {
        const proven_byte_t *p = raw + i * size;
        cells[i] = size == 1 ? p[0] : size == 4 ? proven_load_u32_le(p) : proven_load_u64_le(p);
    }
}

static void in_column(proven_tdb_in_t *in, proven_tdb_col_t *c, proven_u32 n) {
    proven_tdb_t *db = in->db;
    if ((c->flags & PROVEN_TDB_NULLABLE)) {
        const proven_size_t words = ((proven_size_t)n + 63) / 64;
        if (!in_ok(in, proven_tdb_internal_reserve(db, &c->nulls, ((proven_size_t)n / 64 + 1) * 8, true))) return;
        in_cells(in, tdb_words(&c->nulls), words, 8);
        in_check(in, !(n & 63) || !(tdb_words(&c->nulls)[words - 1] >> (n & 63)));
    }
    if (!n || !in_ok(in, proven_tdb_internal_reserve(db, &c->cells, (proven_size_t)n * 8, false))) return; /* n * 8 fits: the row numbers did */
    proven_u64 *cells = tdb_words(&c->cells);
    in_cells(in, cells, n, fixed_size(c->kind));
    if (!PROVEN_IS_OK(in->err)) return;
    proven_u64 total = 0;
    for (proven_u32 i = 0; i < n; ++i) {
        const proven_u64 v = cells[i];
        in_check(in, !v || !tdb_is_null(c, i));
        if (c->kind == PROVEN_TDB_BOOL) in_check(in, v <= 1);
        if (c->kind == PROVEN_TDB_F64) in_check(in, (v & 0x7fffffffffffffffu) <= 0x7ff0000000000000u); /* not a NaN */
        if (!tdb_is_bytes(c->kind)) continue;
        cells[i] = total | v << 32; /* a total past 32 bits is refused below */
        total += v;
        if (total > 0xffffffffu) in_check(in, false);
        if (!PROVEN_IS_OK(in->err)) return;
    }
    if (tdb_is_bytes(c->kind)) {
        in_check(in, total <= in->left);
        if (!PROVEN_IS_OK(in->err)) return;
        if (total && !in_ok(in, proven_tdb_internal_reserve(db, &c->heap, (proven_size_t)total, false))) return;
        in_bytes(in, c->heap.p, (proven_size_t)total);
        c->heap_len = c->live_bytes = (proven_size_t)total;
        for (proven_u32 i = 0; c->kind == PROVEN_TDB_TEXT && i < n && PROVEN_IS_OK(in->err); ++i)
            in_check(in, PROVEN_IS_OK(proven_tdb_internal_check_text(tdb_cell_bytes(c, i))));
    }
    if (!PROVEN_IS_OK(in->err)) return;
    const proven_err_t e = proven_tdb_internal_build_index(db, c, n);
    in->err = e == PROVEN_ERR_EXISTS ? PROVEN_ERR_CORRUPT : e;
}

static proven_u8str_view_t in_name(proven_tdb_in_t *in, proven_byte_t *space) {
    const proven_size_t n = in_u8(in);
    in_bytes(in, space, n);
    return (proven_u8str_view_t){ .ptr = space, .size = n };
}

static void in_table(proven_tdb_in_t *in, proven_u32 after) {
    proven_tdb_t *db = in->db;
    in->left = 12;
    in_check(in, in_u32(in) == SNAP_TABLE);
    const proven_u64 len = in_u64(in);
    in_check(in, len <= in->size - in->at + (in->fill - in->pos));
    in->left = len;
    const proven_u32 id = in_u32(in);
    const proven_u64 next_row = in_u64(in);
    const proven_u32 ncols = in_u32(in);
    const proven_u64 rows = in_u64(in);
    in_check(in, id > after && id < db->next_table && ncols >= 1 && ncols <= PROVEN_TDB_MAX_COLUMNS && rows <= TDB_MAX_ROWS && rows <= in->left / 8);
    if (!PROVEN_IS_OK(in->err)) return;

    /* The names wait in the stash until the table has copies: 257 of at most 255 bytes. */
    if (!in_ok(in, proven_tdb_internal_reserve(db, &db->stash, ((proven_size_t)ncols + 1) * 255, false))) return;
    proven_tdb_column_t cols[PROVEN_TDB_MAX_COLUMNS];
    const proven_u8str_view_t name = in_name(in, db->stash.p);
    for (proven_u32 i = 0; i < ncols; ++i) {
        const proven_u32 kind = in_u8(in);
        in_check(in, kind >= PROVEN_TDB_BOOL && kind <= PROVEN_TDB_BLOB);
        cols[i].kind = PROVEN_IS_OK(in->err) ? (proven_tdb_kind_t)kind : PROVEN_TDB_BOOL;
        cols[i].flags = in_u32(in);
        in_check(in, !(cols[i].flags & PROVEN_TDB_UNIQUE) || (cols[i].flags & PROVEN_TDB_HASH));
        cols[i].name = in_name(in, db->stash.p + ((proven_size_t)i + 1) * 255);
    }
    proven_err_t why;
    if (!PROVEN_IS_OK(in->err)) return;
    in_check(in, proven_tdb_internal_columns_ok(name, cols, ncols, &why));
    for (proven_size_t i = 0; i < db->ntables; ++i) {
        const proven_tdb_table_t *o = ((proven_tdb_table_t *const *)(void *)db->tables.p)[i];
        in_check(in, o->name_len != name.size || proven_sys_mem_cmp(o->name.p, name.ptr, name.size) != 0);
    }
    proven_tdb_table_t *t;
    if (!PROVEN_IS_OK(in->err) || !in_ok(in, proven_tdb_internal_new_table(db, id, name, cols, ncols, &t))) return;
    if (!in_ok(in, proven_tdb_internal_add_table(db, t))) {
        proven_tdb_internal_free_table(db, t);
        return;
    }

    const proven_u32 n = (proven_u32)rows;
    proven_size_t bytes;
    if (PROVEN_CKD_MUL(&bytes, (proven_size_t)n, (proven_size_t)8)) {
        in->err = PROVEN_ERR_NOMEM;
        return;
    }
    if (n && !in_ok(in, proven_tdb_internal_reserve(db, &t->row_ids, bytes, false))) return;
    if (!in_ok(in, proven_tdb_internal_reserve(db, &t->dead, ((proven_size_t)n / 64 + 1) * 8, true))) return;
    if (n) in_cells(in, tdb_words(&t->row_ids), n, 8);
    proven_u64 last = 0;
    for (proven_u32 i = 0; i < n; ++i) {
        in_check(in, tdb_words(&t->row_ids)[i] > last);
        last = tdb_words(&t->row_ids)[i];
    }
    in_check(in, next_row > last);
    if (!PROVEN_IS_OK(in->err)) return;
    t->nrows = t->live = n;
    t->next_row = next_row;
    for (proven_u32 i = 0; i < ncols && PROVEN_IS_OK(in->err); ++i) in_column(in, &tdb_cols(t)[i], n);
    in_check(in, in->left == 0);
    in_crc(in);
}

proven_err_t proven_tdb_internal_snap_read(proven_tdb_t *db) {
    proven_tdb_mem_t m = { 0 };
    proven_u8str_view_t path;
    proven_tdb_in_t in = { .db = db };
    proven_err_t e = proven_tdb_internal_path(db, &m, (proven_u8str_view_t){ .ptr = db->path.p, .size = db->path_len }, ".tdb", &path);
    if (PROVEN_IS_OK(e)) e = proven_tdb_internal_reserve(db, &db->chunk, CHUNK, false);
    if (PROVEN_IS_OK(e)) e = db->io->open(db->io_ctx, db->alloc, path, PROVEN_FS_READ, &in.h);
    proven_tdb_internal_release(db, &m);
    if (!PROVEN_IS_OK(e)) return e;
    in.err = db->io->size(db->io_ctx, in.h, &in.size);

    proven_byte_t magic[8];
    in.left = SNAP_HEAD - 4;
    in_bytes(&in, magic, 8);
    if (PROVEN_IS_OK(in.err) && proven_sys_mem_cmp(magic, SNAP_MAGIC, 8) != 0) in.err = PROVEN_ERR_INVALID_FORMAT;
    const proven_u32 version = in_u32(&in), flags = in_u32(&in);
    in_bytes(&in, db->id, 16);
    db->seq = in_u64(&in);
    db->next_table = in_u32(&in);
    const proven_u32 tables = in_u32(&in);
    db->app_version = in_u32(&in);
    in_crc(&in);
    if (PROVEN_IS_OK(in.err) && (version != 1 || (flags & ~(SNAP_RELAXED | SNAP_STANDALONE)))) in.err = PROVEN_ERR_UNSUPPORTED;
    in_check(&in, db->next_table >= 1 && db->seq >> 63 == 0); /* no program counts that far, and the next must have a number */
    db->relaxed = (flags & SNAP_RELAXED) != 0;
    db->standalone = (flags & SNAP_STANDALONE) != 0;
    for (proven_u32 i = 0; i < tables && PROVEN_IS_OK(in.err); ++i)
        in_table(&in, i ? ((proven_tdb_table_t *const *)(void *)db->tables.p)[db->ntables - 1]->id : 0);
    in.left = 12;
    in_check(&in, in_u32(&in) == SNAP_END);
    in_check(&in, in_u64(&in) == in.size);
    in_crc(&in);
    in_check(&in, in.at == in.size && in.pos == in.fill);
    (void)db->io->close(db->io_ctx, in.h);
    return in.err;
}
