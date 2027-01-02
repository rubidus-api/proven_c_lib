/* SPDX-License-Identifier: MIT */
/* tdb.c - opening, closing and running a transaction (RFC-0074). */

#include "proven_internal_tdb.h"
#include "proven/path.h"
#include "proven/random.h"
#include "../../platform/proven_sys_mem.h"

#define TDB_DEFAULT_MAX_VALUE ((proven_size_t)16u << 20)
#define TDB_DEFAULT_MAX_TXN ((proven_size_t)64u << 20)
#define TDB_DEFAULT_CHECKPOINT ((proven_u64)64u << 20)

static proven_err_t make(proven_allocator_t alloc, const proven_tdb_io_t *io, void *io_ctx, const proven_tdb_options_t *o, proven_tdb_t **out) {
    if (!proven_alloc_is_valid(alloc)) return PROVEN_ERR_INVALID_ARG;
    proven_result_mem_mut_t r = alloc.alloc_fn(alloc.ctx, sizeof(proven_tdb_t), alignof(proven_tdb_t));
    if (!PROVEN_IS_OK(r.err)) return r.err;
    proven_tdb_t *db = (proven_tdb_t *)(void *)r.value.ptr;
    *db = (proven_tdb_t){ .alloc = alloc, .next_table = 1, .io = io, .io_ctx = io_ctx, .frame_len = TDB_FRAME_HEAD, .txn_at = TDB_FRAME_HEAD };
    const proven_u64 most = o && o->max_value_bytes ? o->max_value_bytes : TDB_DEFAULT_MAX_VALUE;
    db->max_value = most < 0xffffffffu ? (proven_size_t)most : 0xffffffffu; /* what a cell and a record can say */
    if (!proven_random_bytes(db->key, sizeof db->key)) {
        alloc.free_fn(alloc.ctx, db);
        return PROVEN_ERR_IO;
    }
    db->txn.db = db;
    *out = db;
    return PROVEN_OK;
}

static void destroy(proven_tdb_t *db) {
    if (db->log_open) (void)db->io->close(db->io_ctx, db->log);
    if (db->locked) db->io->unlock(db->io_ctx, &db->lock);
    for (proven_size_t i = 0; i < db->ntables; ++i) proven_tdb_internal_free_table(db, ((proven_tdb_table_t **)(void *)db->tables.p)[i]);
    proven_tdb_internal_release(db, &db->tables);
    proven_tdb_internal_release(db, &db->undo);
    proven_tdb_internal_release(db, &db->hits);
    proven_tdb_internal_release(db, &db->stash);
    proven_tdb_internal_release(db, &db->path);
    proven_tdb_internal_release(db, &db->frame);
    proven_tdb_internal_release(db, &db->chunk);
    const proven_allocator_t alloc = db->alloc;
    alloc.free_fn(alloc.ctx, db);
}

proven_err_t proven_tdb_open_memory(proven_allocator_t alloc, const proven_tdb_options_t *options, proven_tdb_t **out) {
    if (!out) return PROVEN_ERR_INVALID_ARG;
    *out = NULL;
    return make(alloc, &proven_tdb_internal_io, NULL, options, out);
}

static proven_err_t exists(proven_tdb_t *db, proven_u8str_view_t base, const char *ending) {
    proven_tdb_mem_t m = { 0 };
    proven_u8str_view_t path;
    proven_err_t e = proven_tdb_internal_path(db, &m, base, ending, &path);
    if (PROVEN_IS_OK(e)) e = db->io->exists(db->io_ctx, db->alloc, path);
    proven_tdb_internal_release(db, &m);
    return e;
}

static bool path_ok(proven_u8str_view_t path) {
    return path.ptr && path.size && path.size < PROVEN_SIZE_MAX / 4 && !proven_sys_mem_chr(path.ptr, 0, path.size) &&
           !proven_path_is_sep(path.ptr[path.size - 1], PROVEN_PATH_STYLE_HOST);
}

static proven_err_t open_files(proven_tdb_t *db, proven_u8str_view_t path, const proven_tdb_options_t *o, proven_tdb_open_info_t *info) {
    proven_u8str_view_t base, lck;
    proven_tdb_mem_t m = { 0 };
    proven_err_t e = proven_tdb_internal_path(db, &db->path, path, "", &base);
    if (!PROVEN_IS_OK(e)) return e;
    db->path_len = path.size;

    /* A database that is not there is told before a .lck is made for it. */
    if (!(db->flags & PROVEN_TDB_OPEN_CREATE) && exists(db, base, ".tdb") == PROVEN_ERR_NOT_FOUND) {
        e = exists(db, base, ".tdl");
        return PROVEN_IS_OK(e) ? PROVEN_ERR_CORRUPT : e;
    }
    e = proven_tdb_internal_path(db, &m, base, ".lck", &lck);
    const int mode = PROVEN_FS_READ | PROVEN_FS_WRITE | PROVEN_FS_CREATE | (db->flags & PROVEN_TDB_OPEN_NOT_PRIVATE ? 0 : PROVEN_FS_OWNER_ONLY);
    if (PROVEN_IS_OK(e)) e = db->io->lock(db->io_ctx, db->alloc, lck, (proven_fs_mode_t)mode, &db->lock);
    db->locked = PROVEN_IS_OK(e);
    proven_tdb_internal_release(db, &m);
    if (!PROVEN_IS_OK(e)) return e;

    info->removed_temps = db->io->remove_temps(db->io_ctx, db->alloc, base);
    e = exists(db, base, ".tdb");
    if (e == PROVEN_ERR_NOT_FOUND) {
        e = exists(db, base, ".tdl"); /* the .tdb is made first and only ever replaced: somebody took it */
        if (e != PROVEN_ERR_NOT_FOUND) return PROVEN_IS_OK(e) ? PROVEN_ERR_CORRUPT : e;
        if (!(db->flags & PROVEN_TDB_OPEN_CREATE)) return e;
        if (!proven_random_bytes(db->id, sizeof db->id)) return PROVEN_ERR_IO;
        e = proven_tdb_internal_snap_write(db, base, db->id, true, o && o->durability == PROVEN_TDB_RELAXED);
        info->created = PROVEN_IS_OK(e);
    }
    if (PROVEN_IS_OK(e)) e = proven_tdb_internal_snap_read(db);
    /* The log was written under other limits, perhaps. */
    const proven_size_t max_value = db->max_value;
    db->max_value = 0xffffffffu;
    if (PROVEN_IS_OK(e)) e = proven_tdb_internal_recover(db, info);
    db->max_value = max_value;
    proven_tdb_internal_release(db, &db->chunk);
    if (!PROVEN_IS_OK(e)) return e;
    db->filed = true;
    return PROVEN_OK;
}

proven_err_t proven_tdb_internal_open(proven_allocator_t alloc, const proven_tdb_io_t *io, void *io_ctx, proven_u8str_view_t path,
                                      const proven_tdb_options_t *options, proven_tdb_open_info_t *info, proven_tdb_t **out) {
    proven_tdb_open_info_t mine;
    if (!info) info = &mine;
    *info = (proven_tdb_open_info_t){ 0 };
    if (!out) return PROVEN_ERR_INVALID_ARG;
    *out = NULL;
    if (!path_ok(path)) return PROVEN_ERR_INVALID_ARG;
    if (options && ((options->flags & ~(PROVEN_TDB_OPEN_CREATE | PROVEN_TDB_OPEN_TRUNCATE_AT_DAMAGE | PROVEN_TDB_OPEN_NOT_PRIVATE)) ||
                    (options->durability != PROVEN_TDB_FULL && options->durability != PROVEN_TDB_RELAXED) || options->max_txn_bytes > TDB_MAX_FRAME))
        return PROVEN_ERR_INVALID_ARG;
    proven_tdb_t *db;
    proven_err_t e = make(alloc, io, io_ctx, options, &db);
    if (!PROVEN_IS_OK(e)) return e;
    db->flags = options ? options->flags : 0;
    db->max_txn = options && options->max_txn_bytes ? options->max_txn_bytes : TDB_DEFAULT_MAX_TXN;
    db->checkpoint_bytes = options && options->checkpoint_bytes ? options->checkpoint_bytes : TDB_DEFAULT_CHECKPOINT;
    e = open_files(db, path, options, info);
    if (PROVEN_IS_OK(e)) *out = db;
    else destroy(db);
    return e;
}

proven_err_t proven_tdb_open(proven_allocator_t alloc, proven_u8str_view_t path, const proven_tdb_options_t *options,
                             proven_tdb_open_info_t *info, proven_tdb_t **out) {
    return proven_tdb_internal_open(alloc, &proven_tdb_internal_io, NULL, path, options, info, out);
}

proven_err_t proven_tdb_close(proven_tdb_t *db) {
    if (!db) return PROVEN_OK;
    if (!tdb_mine(db) || db->txn.active || db->pending) return PROVEN_ERR_INVALID_STATE;
    const bool sync = db->log_open && db->log_relaxed && PROVEN_IS_OK(db->failure);
    const proven_err_t e = sync ? db->io->sync(db->io_ctx, db->log) : PROVEN_OK;
    destroy(db);
    return e;
}

/* The transaction is kept already: what goes wrong here is for proven_tdb_status to tell. */
static void checkpoint_if_long(proven_tdb_t *db) {
    if (db->log_end <= db->checkpoint_bytes || db->log_end < db->checkpoint_next) return;
    const proven_err_t e = proven_tdb_internal_checkpoint(db, false);
    if (!PROVEN_IS_OK(e) && PROVEN_IS_OK(db->failure) && db->log_end / 2 > db->checkpoint_bytes) db->failure = e;
}

proven_err_t proven_tdb_internal_look(proven_tdb_t *db, proven_tdb_fn_t fn, void *ctx) {
    db->txn.active = true;
    db->txn.write = false;
    const proven_err_t e = fn(&db->txn, ctx);
    db->txn.active = false;
    return e;
}

proven_err_t proven_tdb_internal_step(proven_tdb_t *db, proven_tdb_fn_t fn, void *ctx) {
    if (!PROVEN_IS_OK(db->failure)) return PROVEN_ERR_INVALID_STATE;
    const proven_size_t mark = db->nundo;
    db->txn_at = db->frame_len;
    db->txn.active = db->txn.write = true;
    const proven_err_t e = fn(&db->txn, ctx);
    db->txn.active = false;
    if (!PROVEN_IS_OK(e)) proven_tdb_internal_undo_to(db, mark);
    return e;
}

proven_err_t proven_tdb_internal_settle(proven_tdb_t *db, proven_err_t written) {
    if (!PROVEN_IS_OK(written)) {
        db->failure = written;
        proven_tdb_internal_undo_to(db, 0);
        return PROVEN_ERR_IO;
    }
    if (db->filed) proven_tdb_internal_log_kept(db);
    proven_tdb_internal_commit(db);
    if (db->filed) checkpoint_if_long(db);
    return PROVEN_OK;
}

proven_err_t proven_tdb_run(proven_tdb_t *db, proven_tdb_fn_t fn, void *ctx, proven_tdb_mode_t mode) {
    if (!db || !fn || !tdb_mode_ok(mode)) return PROVEN_ERR_INVALID_ARG;
    if (!tdb_mine(db) || db->txn.active || db->pending) return PROVEN_ERR_INVALID_STATE;
    if (mode != PROVEN_TDB_WRITE) return proven_tdb_internal_look(db, fn, ctx);
    proven_err_t e = proven_tdb_internal_step(db, fn, ctx);
    if (!PROVEN_IS_OK(e) || !db->nundo) return e;
    if (db->filed) e = proven_tdb_internal_log_write(db);
    if (PROVEN_IS_OK(e) && db->filed && !db->log_relaxed) e = db->io->sync(db->io_ctx, db->log);
    return proven_tdb_internal_settle(db, e);
}

/* ---- files, asked for ---------------------------------------------------------------------- */

proven_err_t proven_tdb_status(const proven_tdb_t *db, proven_tdb_status_t *s) {
    if (!db || !s) return PROVEN_ERR_INVALID_ARG;
    if (!tdb_mine(db)) return PROVEN_ERR_INVALID_STATE;
    *s = (proven_tdb_status_t){ .in_files = db->filed, .durability = db->log_relaxed ? PROVEN_TDB_RELAXED : PROVEN_TDB_FULL,
                                .kept = db->seq, .log_bytes = db->log_end, .failure = db->failure, .checkpoint = db->checkpoint_err };
    return PROVEN_OK;
}

proven_err_t proven_tdb_checkpoint(proven_tdb_t *db) {
    if (!db) return PROVEN_ERR_INVALID_ARG;
    if (!tdb_mine(db) || db->txn.active || db->pending || !PROVEN_IS_OK(db->failure)) return PROVEN_ERR_INVALID_STATE;
    return db->filed ? proven_tdb_internal_checkpoint(db, false) : PROVEN_OK;
}

proven_err_t proven_tdb_set_durability(proven_tdb_t *db, proven_tdb_durability_t durability) {
    if (!db || (durability != PROVEN_TDB_FULL && durability != PROVEN_TDB_RELAXED)) return PROVEN_ERR_INVALID_ARG;
    if (!tdb_mine(db) || db->txn.active || db->pending || !PROVEN_IS_OK(db->failure)) return PROVEN_ERR_INVALID_STATE;
    const bool relaxed = durability == PROVEN_TDB_RELAXED, before = db->relaxed;
    if (!db->filed || (relaxed == before && relaxed == db->log_relaxed)) return PROVEN_OK;
    db->relaxed = relaxed;
    const proven_err_t e = proven_tdb_internal_checkpoint(db, true);
    if (!PROVEN_IS_OK(e)) db->relaxed = before;
    return e;
}

proven_err_t proven_tdb_backup(proven_tdb_txn_t *t, proven_u8str_view_t path) {
    if (!t || !path_ok(path)) return PROVEN_ERR_INVALID_ARG;
    if (!tdb_live(t) || t->write) return PROVEN_ERR_INVALID_STATE;
    proven_tdb_t *db = t->db;
    proven_err_t e = exists(db, path, ".tdb");
    if (e == PROVEN_ERR_NOT_FOUND) e = exists(db, path, ".tdl");
    if (e != PROVEN_ERR_NOT_FOUND) return PROVEN_IS_OK(e) ? PROVEN_ERR_EXISTS : e;
    proven_byte_t id[16];
    if (!proven_random_bytes(id, sizeof id)) return PROVEN_ERR_IO;
    e = proven_tdb_internal_snap_write(db, path, id, true, db->relaxed);
    proven_tdb_internal_release(db, &db->chunk);
    return e;
}
