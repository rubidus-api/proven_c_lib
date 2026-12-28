/* SPDX-License-Identifier: MIT */
/* tdb_file.c - the file calls of proven_db on the system's files, and who has a database open. */

#include "proven_internal_tdb.h"
#include "proven/path.h"
#include "proven/thread.h"
#include "../../platform/proven_sys_mem.h"

static proven_err_t io_open(void *ctx, proven_allocator_t a, proven_u8str_view_t path, proven_fs_mode_t mode, proven_tdb_handle_t *out) {
    (void)ctx;
    const proven_result_file_t r = proven_fs_open(a, path, mode);
    if (PROVEN_IS_OK(r.err)) out->file = r.value;
    return r.err;
}
static proven_err_t io_close(void *ctx, proven_tdb_handle_t h) {
    (void)ctx;
    return proven_fs_close(h.file);
}
static proven_err_t io_size(void *ctx, proven_tdb_handle_t h, proven_u64 *out) {
    (void)ctx;
    const proven_result_size_t r = proven_fs_size(h.file);
    *out = r.value;
    return r.err;
}
static proven_err_t io_read(void *ctx, proven_tdb_handle_t h, proven_u64 at, proven_mem_mut_t to) {
    (void)ctx;
    while (to.size) {
        const proven_result_size_t r = proven_fs_pread(h.file, to, at);
        if (!PROVEN_IS_OK(r.err)) return r.err;
        if (!r.value) return PROVEN_ERR_IO;
        to.ptr += r.value;
        to.size -= r.value;
        at += r.value;
    }
    return PROVEN_OK;
}
static proven_err_t io_write(void *ctx, proven_tdb_handle_t h, proven_u64 at, proven_mem_view_t from) {
    (void)ctx;
    while (from.size) {
        const proven_result_size_t r = proven_fs_pwrite(h.file, from, at);
        if (!PROVEN_IS_OK(r.err)) return r.err;
        if (!r.value) return PROVEN_ERR_IO;
        from.ptr += r.value;
        from.size -= r.value;
        at += r.value;
    }
    return PROVEN_OK;
}
static proven_err_t io_truncate(void *ctx, proven_tdb_handle_t h, proven_u64 size) {
    (void)ctx;
    return proven_fs_truncate(h.file, size);
}
static proven_err_t io_sync(void *ctx, proven_tdb_handle_t h) {
    (void)ctx;
    return proven_fs_sync(h.file);
}
static proven_err_t io_rename(void *ctx, proven_allocator_t a, proven_u8str_view_t from, proven_u8str_view_t to) {
    (void)ctx;
    return proven_fs_rename(a, from, to);
}
static proven_err_t io_remove(void *ctx, proven_allocator_t a, proven_u8str_view_t path) {
    (void)ctx;
    return proven_fs_remove(a, path);
}

static proven_u8str_view_t directory(proven_u8str_view_t path) {
    const proven_u8str_view_t d = proven_path_dirname(path, PROVEN_PATH_STYLE_HOST);
    return d.size ? d : PROVEN_LIT(".");
}

static proven_err_t io_sync_name(void *ctx, proven_allocator_t a, proven_u8str_view_t path) {
    proven_err_t e = proven_fs_sync_dir(a, directory(path));
    if (e != PROVEN_ERR_UNSUPPORTED) return e;
    /* Windows: a directory cannot be flushed. Flushing a file writes out the file system's journal
     * up to then, and with it the rename that gave the file this name. */
    proven_tdb_handle_t h;
    if (!PROVEN_IS_OK(e = io_open(ctx, a, path, PROVEN_FS_READ | PROVEN_FS_WRITE, &h))) return e;
    e = proven_fs_sync(h.file);
    const proven_err_t c = proven_fs_close(h.file);
    return PROVEN_IS_OK(e) ? c : e;
}

static proven_err_t io_exists(void *ctx, proven_allocator_t a, proven_u8str_view_t path) {
    (void)ctx;
    proven_fs_stat_t st;
    return proven_fs_stat(a, path, &st);
}

/* "<base>.tdb.<16 hex>.tmp" or "<base>.tdl.<16 hex>.tmp" */
bool proven_tdb_internal_is_temp(proven_u8str_view_t base, proven_u8str_view_t name) {
    if (name.size != base.size + 25 || proven_sys_mem_cmp(name.ptr, base.ptr, base.size) != 0) return false;
    const proven_byte_t *p = name.ptr + base.size;
    if (proven_sys_mem_cmp(p, ".tdb.", 5) != 0 && proven_sys_mem_cmp(p, ".tdl.", 5) != 0) return false;
    for (int i = 5; i < 21; ++i)
        if (!((p[i] >= '0' && p[i] <= '9') || (p[i] >= 'a' && p[i] <= 'f'))) return false;
    return proven_sys_mem_cmp(p + 21, ".tmp", 4) == 0;
}

/* What cannot be removed stays: it is in nobody's way. */
static proven_u32 io_remove_temps(void *ctx, proven_allocator_t a, proven_u8str_view_t path) {
    (void)ctx;
    const proven_u8str_view_t base = proven_path_basename(path, PROVEN_PATH_STYLE_HOST);
    proven_result_dir_t d = proven_fs_dir_open(a, directory(path));
    if (!PROVEN_IS_OK(d.err)) return 0;
    proven_u32 n = 0;
    proven_fs_dir_entry_t f;
    while (PROVEN_IS_OK(proven_fs_dir_next(&d.value, &f))) {
        if (f.type != PROVEN_FS_TYPE_FILE || !proven_tdb_internal_is_temp(base, f.name)) continue;
        /* The path without its own last name, and this one. */
        const proven_size_t head = path.size - base.size;
        const proven_result_mem_mut_t r = a.alloc_fn(a.ctx, head + f.name.size, 1);
        if (!PROVEN_IS_OK(r.err)) break;
        if (head) proven_sys_mem_copy(r.value.ptr, path.ptr, head);
        proven_sys_mem_copy(r.value.ptr + head, f.name.ptr, f.name.size);
        if (PROVEN_IS_OK(proven_fs_remove(a, (proven_u8str_view_t){ .ptr = r.value.ptr, .size = head + f.name.size }))) ++n;
        a.free_fn(a.ctx, r.value.ptr);
    }
    proven_fs_dir_close(&d.value);
    return n;
}

/* ---- one opener ---------------------------------------------------------------------------- */

/* POSIX record locks belong to the process: a second lock from the same process succeeds, and
 * closing ANY handle of the file lets the first one go. So the locks this process holds are
 * listed, and the .lck is looked up there by its identity, without opening it, before it is
 * opened. The mutex covers the look, the opening and the closing. */
static proven_once_t      g_once;
static proven_mutex_t     g_mutex;
static proven_err_t       g_ready = PROVEN_ERR_IO;
static proven_tdb_lock_t *g_locks;

static void lock_init(void *ctx) {
    (void)ctx;
    g_ready = proven_mutex_init(&g_mutex);
}
static bool held_here(const proven_fs_stat_t *st) {
    for (const proven_tdb_lock_t *l = g_locks; l; l = l->next)
        if (l->dev == st->dev && l->ino == st->ino) return true;
    return false;
}

static proven_err_t take(proven_allocator_t a, proven_u8str_view_t path, proven_fs_mode_t mode, proven_tdb_lock_t *lock) {
    proven_fs_stat_t st;
    proven_err_t e = proven_fs_stat(a, path, &st);
    if (PROVEN_IS_OK(e) && held_here(&st)) return PROVEN_ERR_BUSY;
    if (!PROVEN_IS_OK(e) && e != PROVEN_ERR_NOT_FOUND) return e;
    const proven_result_file_t f = proven_fs_open(a, path, mode);
    if (!PROVEN_IS_OK(f.err)) return f.err;
    if (PROVEN_IS_OK(e = proven_fs_lock(f.value, PROVEN_FS_LOCK_EXCLUSIVE, false))) e = proven_fs_fstat(f.value, &st);
    if (!PROVEN_IS_OK(e)) {
        (void)proven_fs_close(f.value);
        return e;
    }
    *lock = (proven_tdb_lock_t){ .file = f.value, .dev = st.dev, .ino = st.ino, .next = g_locks };
    g_locks = lock;
    return PROVEN_OK;
}

static proven_err_t io_lock(void *ctx, proven_allocator_t a, proven_u8str_view_t path, proven_fs_mode_t mode, proven_tdb_lock_t *lock) {
    (void)ctx;
    proven_once(&g_once, lock_init, NULL);
    if (!PROVEN_IS_OK(g_ready)) return g_ready;
    proven_mutex_lock(&g_mutex);
    const proven_err_t e = take(a, path, mode, lock);
    proven_mutex_unlock(&g_mutex);
    return e;
}

static void io_unlock(void *ctx, proven_tdb_lock_t *lock) {
    (void)ctx;
    proven_mutex_lock(&g_mutex);
    for (proven_tdb_lock_t **p = &g_locks; *p; p = &(*p)->next) {
        if (*p != lock) continue;
        *p = lock->next;
        break;
    }
    (void)proven_fs_close(lock->file); /* and with it the lock */
    proven_mutex_unlock(&g_mutex);
}

const proven_tdb_io_t proven_tdb_internal_io = {
    .open = io_open, .close = io_close, .size = io_size, .read = io_read, .write = io_write, .truncate = io_truncate,
    .sync = io_sync, .rename = io_rename, .remove = io_remove, .sync_name = io_sync_name, .exists = io_exists,
    .remove_temps = io_remove_temps, .lock = io_lock, .unlock = io_unlock,
};
