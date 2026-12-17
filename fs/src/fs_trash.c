/* SPDX-License-Identifier: MIT */
/*
 * The OS trash for proven/fs_ops.h (RFC-0078 phase 4; its own translation unit, D-101 Q5-a).
 *
 * Windows: the shell's Recycle Bin through IFileOperation, loaded at run time (fs/platform); an item
 * the shell would delete for good instead is refused and left in place (D-103).
 * Elsewhere: the freedesktop.org Trash Specification 1.0 home trash, $XDG_DATA_HOME/Trash:
 *   - the `info/<name>.trashinfo` is created first with CREATE_NEW, which reserves the name;
 *   - then the item is renamed into `files/<name>` (never copied: another file system is refused);
 *   - Path= is the absolute original path, escaped as in URLs (RFC 2396 section 2);
 *   - DeletionDate= is local time, YYYY-MM-DDThh:mm:ss.
 * Trash directories at other mount points ($topdir/.Trash, .Trash-$uid) are not used: the spec
 * lets an implementation refuse there, and a refusal is PROVEN_ERR_UNSUPPORTED with the item left
 * where it was. The optional `directorysizes` cache is not written.
 */
#include "fs_ops_internal.h"
#include "fs_scope_internal.h"
#include "proven/env.h"

#define TRASH_INFO_EXT ".trashinfo"
#define TRASH_INFO_EXT_LEN 10u
#define TRASH_TRIES 1000u

#if defined(_WIN32) || defined(_WIN64)

static proven_err_t trash_has(proven_allocator_t a, proven_u8str_view_t path, bool *out) {
    char *p = NULL;
    proven_err_t err = proven_internal_ops_cstr(a, path, &p);
    if (!proven_is_ok(err)) return err;
    err = proven_internal_ops_err(proven_sys_fs_trash_supported(p, out));
    proven_internal_ops_cstr_free(a, p);
    return err;
}

/* One item; `trash_path` is left empty (the shell does not say where it went). */
static proven_err_t trash_one(proven_allocator_t a, proven_u8str_view_t path, proven_u8str_t *trash_path) {
    (void)trash_path;
    proven_u8str_view_t dir, name;
    proven_err_t err = proven_internal_ops_split(path, &dir, &name);
    if (!proven_is_ok(err)) return err;
    bool has = false;
    err = trash_has(a, path, &has);
    if (!proven_is_ok(err)) return err;
    if (!has) return PROVEN_ERR_UNSUPPORTED;
    char *p = NULL;
    err = proven_internal_ops_cstr(a, path, &p);
    if (!proven_is_ok(err)) return err;
    err = proven_internal_ops_err(proven_sys_fs_trash_path(p));
    proven_internal_ops_cstr_free(a, p);
    return err;
}

#else /* freedesktop.org */

/* The home trash directory: $XDG_DATA_HOME/Trash, or $HOME/.local/share/Trash. */
static proven_err_t trash_dir(proven_allocator_t a, proven_u8str_t *out) {
    proven_result_u8str_t x = proven_env_get(a, PROVEN_LIT("XDG_DATA_HOME"));
    if (proven_is_ok(x.err)) {
        proven_u8str_view_t v = proven_u8str_as_view(&x.value);
        if (v.size > 0 && v.ptr[0] == '/') {   /* a relative value is invalid (Base Directory spec) */
            proven_err_t err = proven_internal_ops_join(a, v, PROVEN_LIT("Trash"), out);
            proven_u8str_destroy(a, &x.value);
            return err;
        }
        proven_u8str_destroy(a, &x.value);
    } else if (x.err != PROVEN_ERR_NOT_FOUND) {
        return x.err;
    }
    proven_result_u8str_t h = proven_env_get(a, PROVEN_LIT("HOME"));
    if (!proven_is_ok(h.err)) return h.err == PROVEN_ERR_NOT_FOUND ? PROVEN_ERR_UNSUPPORTED : h.err;
    proven_u8str_view_t hv = proven_u8str_as_view(&h.value);
    proven_err_t err = (hv.size > 0 && hv.ptr[0] == '/')
        ? proven_internal_ops_join(a, hv, PROVEN_LIT(".local/share/Trash"), out)
        : PROVEN_ERR_UNSUPPORTED;
    proven_u8str_destroy(a, &h.value);
    return err;
}

/* The device of `path` (followed), with NOT_FOUND told apart: proven_fs_stat answers IO for both. */
static proven_err_t trash_stat_dev(proven_allocator_t a, proven_u8str_view_t path, unsigned long long *dev) {
    char *c = NULL;
    proven_err_t err = proven_internal_ops_cstr(a, path, &c);
    if (!proven_is_ok(err)) return err;
    proven_sys_fs_stat_t st = {0};
    proven_sys_fs_stat_result_t r = proven_sys_fs_stat_checked(c, &st);
    proven_internal_ops_cstr_free(a, c);
    if (r == PROVEN_SYS_FS_STAT_NOT_FOUND) return PROVEN_ERR_NOT_FOUND;
    if (r != PROVEN_SYS_FS_STAT_OK) return PROVEN_ERR_IO;
    *dev = st.dev;
    return PROVEN_OK;
}

/* The device of `path`, or of its nearest existing ancestor (the trash may not exist yet). */
static proven_err_t trash_dev(proven_allocator_t a, proven_u8str_view_t path, unsigned long long *dev) {
    proven_size_t end = path.size;
    for (;;) {
        proven_err_t err = trash_stat_dev(a, (proven_u8str_view_t){ .ptr = path.ptr, .size = end }, dev);
        if (err != PROVEN_ERR_NOT_FOUND || end <= 1) return err;
        while (end > 1 && path.ptr[end - 1] != '/') --end;
        while (end > 1 && path.ptr[end - 1] == '/') --end;
    }
}

static proven_err_t trash_has(proven_allocator_t a, proven_u8str_view_t path, bool *out) {
    *out = false;
    proven_u8str_view_t dir, name;
    proven_err_t err = proven_internal_ops_split(path, &dir, &name);
    if (!proven_is_ok(err)) return err;
    proven_u8str_t t = {0};
    err = trash_dir(a, &t);
    if (err == PROVEN_ERR_UNSUPPORTED) return PROVEN_OK;
    if (!proven_is_ok(err)) return err;
    unsigned long long pdev = 0, tdev = 0;
    err = trash_stat_dev(a, dir, &pdev);
    if (proven_is_ok(err)) err = trash_dev(a, proven_u8str_as_view(&t), &tdev);
    if (proven_is_ok(err)) *out = pdev == tdev;
    proven_u8str_destroy(a, &t);
    return err;
}

static bool url_plain(proven_byte_t c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' ||
           c == '-' || c == '_' || c == '.' || c == '!' || c == '~' || c == '*' || c == '\'' || c == '(' || c == ')';
}

static proven_err_t trash_info_text(proven_allocator_t a, proven_u8str_view_t abs_path, proven_u8str_t *out) {
    static const char hx[] = "0123456789ABCDEF";
    char date[20];
    if (!proven_sys_fs_local_time_text(date)) return PROVEN_ERR_IO;
    proven_result_u8str_t r = proven_u8str_create(a, 0);
    if (!proven_is_ok(r.err)) return r.err;
    proven_err_t err = proven_u8str_append_grow(a, &r.value, PROVEN_LIT("[Trash Info]\nPath="));
    for (proven_size_t i = 0; proven_is_ok(err) && i < abs_path.size; ++i) {
        proven_byte_t c = abs_path.ptr[i];
        if (url_plain(c)) {
            err = proven_u8str_append_byte(a, &r.value, c);
        } else {
            proven_byte_t e[3] = { '%', (proven_byte_t)hx[c >> 4], (proven_byte_t)hx[c & 15] };
            err = proven_u8str_append_grow(a, &r.value, (proven_u8str_view_t){ .ptr = e, .size = 3 });
        }
    }
    if (proven_is_ok(err)) err = proven_u8str_append_grow(a, &r.value, PROVEN_LIT("\nDeletionDate="));
    if (proven_is_ok(err)) err = proven_u8str_append_grow(a, &r.value, (proven_u8str_view_t){ .ptr = (const proven_byte_t *)date, .size = 19 });
    if (proven_is_ok(err)) err = proven_u8str_append_byte(a, &r.value, '\n');
    if (!proven_is_ok(err)) { proven_u8str_destroy(a, &r.value); return err; }
    *out = r.value;
    return PROVEN_OK;
}

/* `name` (n == 1) or `name.n`, shortened on a UTF-8 boundary so `<it>.trashinfo` fits NAME_MAX. */
static proven_size_t trash_candidate(proven_u8str_view_t name, unsigned n, proven_byte_t *out) {
    char suf[12];
    int sl = 0;
    if (n > 1) {
        char tmp[10]; int t = 0; unsigned v = n;
        do { tmp[t++] = (char)('0' + v % 10u); v /= 10u; } while (v);
        suf[sl++] = '.';
        while (t) suf[sl++] = tmp[--t];
    }
    proven_size_t room = 255u - TRASH_INFO_EXT_LEN - (proven_size_t)sl;
    proven_size_t keep = name.size;
    if (keep > room) {
        keep = room;
        while (keep > 0 && (name.ptr[keep] & 0xC0u) == 0x80u) --keep;
    }
    proven_size_t k = 0;
    for (proven_size_t i = 0; i < keep; ++i) out[k++] = name.ptr[i];
    for (int i = 0; i < sl; ++i) out[k++] = (proven_byte_t)suf[i];
    return k;
}

static proven_err_t trash_subdir(proven_allocator_t a, proven_fs_dirh_t trash, proven_u8str_view_t name,
                                 proven_fs_dirh_t *out) {
    proven_err_t err = proven_fs_mkdir_owner_only_at(trash, name);
    if (!proven_is_ok(err) && err != PROVEN_ERR_EXISTS) return err;
    (void)a;
    proven_result_dirh_t d = proven_fs_dirh_open_at(trash, name);
    if (proven_is_ok(d.err)) *out = d.value;
    return d.err;
}

/* `name` in the open directory `parent` into the home trash. */
static proven_err_t trash_one_at(proven_allocator_t a, proven_fs_dirh_t parent, proven_u8str_view_t name,
                                 proven_u8str_t *trash_path) {
    /* The home trash only, on the item's file system: checked before the trash is made. */
    proven_u8str_t tpath = {0}, abs = {0}, info = {0};
    proven_err_t err = trash_dir(a, &tpath);
    if (!proven_is_ok(err)) return err;
    {
        proven_fs_stat_t pst0;
        unsigned long long tdev = 0;
        err = proven_fs_dirh_stat(parent, &pst0);
        if (proven_is_ok(err)) err = trash_dev(a, proven_u8str_as_view(&tpath), &tdev);
        if (proven_is_ok(err) && pst0.dev != tdev) err = PROVEN_ERR_UNSUPPORTED;
        if (!proven_is_ok(err)) { proven_u8str_destroy(a, &tpath); return err; }
    }

    proven_fs_dirh_t trash = {0}, files = {0}, infos = {0};
    bool ht = false, hf = false, hi = false;
    if (proven_is_ok(err)) {
        proven_u8str_view_t tv = proven_u8str_as_view(&tpath), tdir, tname;
        err = proven_internal_ops_split(tv, &tdir, &tname);
        if (proven_is_ok(err)) err = proven_fs_mkdir_all(a, tdir);
        if (proven_is_ok(err)) {
            err = proven_fs_mkdir_owner_only(a, tv);
            if (err == PROVEN_ERR_EXISTS) err = PROVEN_OK;
        }
        if (proven_is_ok(err)) {
            proven_result_dirh_t d = proven_fs_dirh_open(a, tv);
            err = d.err;
            if (proven_is_ok(err)) { trash = d.value; ht = true; }
        }
    }
    if (proven_is_ok(err)) { err = trash_subdir(a, trash, PROVEN_LIT("files"), &files); hf = proven_is_ok(err); }
    if (proven_is_ok(err)) { err = trash_subdir(a, trash, PROVEN_LIT("info"), &infos); hi = proven_is_ok(err); }
    proven_fs_stat_t pst, fst, ist;
    bool iexists = false;
    if (proven_is_ok(err)) err = proven_fs_stat_at(parent, name, &ist);   /* there, and not followed */
    (void)iexists;
    if (proven_is_ok(err)) err = proven_fs_dirh_stat(parent, &pst);
    if (proven_is_ok(err)) err = proven_fs_dirh_stat(files, &fst);
    if (proven_is_ok(err) && pst.dev != fst.dev) err = PROVEN_ERR_UNSUPPORTED;
    if (proven_is_ok(err)) {
        proven_result_u8str_t pd = proven_fs_dirh_final_name(a, parent);
        err = pd.err;
        if (proven_is_ok(err)) {
            err = proven_internal_ops_join(a, proven_u8str_as_view(&pd.value), name, &abs);
            proven_u8str_destroy(a, &pd.value);
        }
    }
    if (proven_is_ok(err)) err = trash_info_text(a, proven_u8str_as_view(&abs), &info);

    bool done = false;
    proven_byte_t cand[256];
    proven_byte_t iname[256 + TRASH_INFO_EXT_LEN];
    proven_size_t cl = 0;
    for (unsigned n = 1; proven_is_ok(err) && !done && n <= TRASH_TRIES; ++n) {
        cl = trash_candidate(name, n, cand);
        for (proven_size_t i = 0; i < cl; ++i) iname[i] = cand[i];
        for (proven_size_t i = 0; i < TRASH_INFO_EXT_LEN; ++i) iname[cl + i] = (proven_byte_t)TRASH_INFO_EXT[i];
        proven_u8str_view_t iv = { .ptr = iname, .size = cl + TRASH_INFO_EXT_LEN };
        proven_u8str_view_t cv = { .ptr = cand, .size = cl };
        proven_result_file_t f = proven_fs_open_at(infos, iv,
            (proven_fs_mode_t)(PROVEN_FS_WRITE | PROVEN_FS_CREATE_NEW | PROVEN_FS_OWNER_ONLY));
        if (f.err == PROVEN_ERR_EXISTS || f.err == PROVEN_ERR_IS_LINK) continue;   /* reserved by someone */
        if (!proven_is_ok(f.err)) { err = f.err; break; }
        proven_err_t werr = proven_fs_write_all(f.value, (proven_mem_view_t){ .ptr = proven_u8str_as_view(&info).ptr, .size = proven_u8str_as_view(&info).size });
        proven_err_t cerr = proven_fs_close(f.value);
        if (proven_is_ok(werr)) werr = cerr;
        if (!proven_is_ok(werr)) { (void)proven_fs_remove_at(infos, iv, PROVEN_FS_TYPE_FILE); err = werr; break; }
        proven_fs_stat_t stale;
        if (proven_is_ok(proven_fs_stat_at(files, cv, &stale))) {   /* an item with no info: leave it */
            (void)proven_fs_remove_at(infos, iv, PROVEN_FS_TYPE_FILE);
            continue;
        }
        proven_err_t rerr = proven_fs_rename_at(parent, name, files, cv, false);
        if (proven_is_ok(rerr)) { done = true; break; }
        (void)proven_fs_remove_at(infos, iv, PROVEN_FS_TYPE_FILE);
        if (rerr == PROVEN_ERR_EXISTS) continue;
        err = rerr;
    }
    if (proven_is_ok(err) && !done) err = PROVEN_ERR_LIMIT;
    if (proven_is_ok(err) && trash_path) {
        proven_u8str_t fdir = {0};
        err = proven_internal_ops_join(a, proven_u8str_as_view(&tpath), PROVEN_LIT("files"), &fdir);
        if (proven_is_ok(err)) err = proven_internal_ops_join(a, proven_u8str_as_view(&fdir), (proven_u8str_view_t){ .ptr = cand, .size = cl }, trash_path);
        proven_u8str_destroy(a, &fdir);
        if (!proven_is_ok(err)) err = PROVEN_OK;   /* the item is in the trash; only its receipt path is missing */
    }
    if (hf) proven_fs_dirh_close(files);
    if (hi) proven_fs_dirh_close(infos);
    if (ht) proven_fs_dirh_close(trash);
    proven_u8str_destroy(a, &info);
    proven_u8str_destroy(a, &abs);
    proven_u8str_destroy(a, &tpath);
    return err;
}

static proven_err_t trash_one(proven_allocator_t a, proven_u8str_view_t path, proven_u8str_t *trash_path) {
    proven_u8str_view_t dir, name;
    proven_err_t err = proven_internal_ops_split(path, &dir, &name);
    if (!proven_is_ok(err)) return err;
    bool has = false;
    err = trash_has(a, path, &has);
    if (!proven_is_ok(err)) return err;
    if (!has) return PROVEN_ERR_UNSUPPORTED;
    proven_result_dirh_t d = proven_fs_dirh_open(a, dir);
    if (!proven_is_ok(d.err)) return d.err;
    err = trash_one_at(a, d.value, name, trash_path);
    proven_fs_dirh_close(d.value);
    return err;
}

#endif

proven_err_t proven_fs_has_trash(proven_allocator_t scratch, proven_u8str_view_t path, bool *out) {
    if (!out || !proven_alloc_is_valid(scratch)) return PROVEN_ERR_INVALID_ARG;
    *out = false;
    proven_u8str_view_t dir, name;
    proven_err_t err = proven_internal_ops_split(path, &dir, &name);
    if (!proven_is_ok(err)) return err;
    return trash_has(scratch, path, out);
}

proven_err_t proven_fs_trash(proven_allocator_t alloc, proven_u8str_view_t path, const proven_fs_op_opts_t *opts) {
    const proven_fs_op_opts_t *o = proven_internal_ops_opts(opts);
    if (!proven_is_ok(proven_internal_ops_check(o)) || !proven_alloc_is_valid(alloc)) return PROVEN_ERR_INVALID_ARG;
    proven_u8str_t where = {0};
    proven_err_t err = trash_one(alloc, path, o->out_rec ? &where : NULL);
    if (o->out_rec) {
        proven_fs_op_record_t rec = { .op = PROVEN_FS_OP_TRASH, .err = err, .src_path = path };
        rec.backup_or_trash_path = proven_u8str_as_view(&where);
        rec.items_affected = proven_is_ok(err) ? 1u : 0u;
        rec.reversible = proven_is_ok(err) && rec.backup_or_trash_path.size > 0;
        rec.inverse_op = rec.reversible ? PROVEN_FS_OP_MOVE : PROVEN_FS_OP_NONE;
        proven_internal_ops_emit(o, &rec);
    }
    proven_u8str_destroy(alloc, &where);
    return err;
}

proven_err_t proven_fs_trash_many(proven_allocator_t alloc, const proven_u8str_view_t *paths, proven_size_t count,
                                  const proven_fs_op_opts_t *opts, proven_size_t *out_done) {
    const proven_fs_op_opts_t *o = proven_internal_ops_opts(opts);
    if (out_done) *out_done = 0;
    if (!proven_is_ok(proven_internal_ops_check(o)) || !proven_alloc_is_valid(alloc) || (count > 0 && !paths))
        return PROVEN_ERR_INVALID_ARG;
    proven_err_t err = PROVEN_OK;
    proven_size_t done = 0;
    for (; done < count; ++done) {
        err = trash_one(alloc, paths[done], NULL);
        if (!proven_is_ok(err)) break;
    }
    if (out_done) *out_done = done;
    if (o->out_rec) {
        proven_fs_op_record_t rec = { .op = PROVEN_FS_OP_TRASH, .err = err, .items_affected = done };
        if (!proven_is_ok(err) && done < count) rec.src_path = paths[done];
        proven_internal_ops_emit(o, &rec);
    }
    return err;
}

proven_err_t proven_fs_scope_trash(proven_allocator_t alloc, const proven_fs_scope_t *scope, proven_u8str_view_t rel,
                                   const proven_fs_op_opts_t *opts, proven_fs_deny_reason_t *deny) {
    if (deny) *deny = (proven_fs_deny_reason_t){ .kind = PROVEN_FS_DENY_NONE, .err = PROVEN_OK };
    const proven_fs_op_opts_t *o = proven_internal_ops_opts(opts);
    if (!proven_is_ok(proven_internal_ops_check(o)) || !proven_alloc_is_valid(alloc)) {
        if (deny) deny->err = PROVEN_ERR_INVALID_ARG;
        return PROVEN_ERR_INVALID_ARG;
    }
    proven_fs_dirh_t parent = {0};
    proven_byte_t leaf[PROVEN_FS_NAME_MAX + 1];
    proven_size_t len = 0;
    proven_u8str_t where = {0};
    proven_err_t err = proven_internal_scope_parent(scope, rel, PROVEN_FS_ALLOW_DELETE, &parent, leaf, &len, deny);
    if (proven_is_ok(err)) {
        proven_u8str_view_t name = { .ptr = leaf, .size = len };
        proven_fs_stat_t st;
        err = proven_fs_stat_at(parent, name, &st);   /* there, not followed */
#if defined(_WIN32) || defined(_WIN64)
        /* The shell takes a path: the on-disk name of the opened parent and the last name. */
        proven_u8str_t full = {0};
        if (proven_is_ok(err)) {
            proven_result_u8str_t dp = proven_fs_dirh_final_name(alloc, parent);
            err = dp.err;
            if (proven_is_ok(err)) {
                err = proven_internal_ops_join(alloc, proven_u8str_as_view(&dp.value), name, &full);
                proven_u8str_destroy(alloc, &dp.value);
            }
        }
        if (proven_is_ok(err)) err = trash_one(alloc, proven_u8str_as_view(&full), NULL);
        proven_u8str_destroy(alloc, &full);
#else
        if (proven_is_ok(err)) err = trash_one_at(alloc, parent, name, o->out_rec ? &where : NULL);
#endif
        proven_fs_dirh_close(parent);
    }
    if (deny && !proven_is_ok(err) && proven_is_ok(deny->err)) deny->err = err;
    if (o->out_rec) {
        proven_fs_op_record_t rec = { .op = PROVEN_FS_OP_TRASH, .err = err, .src_path = rel };
        rec.backup_or_trash_path = proven_u8str_as_view(&where);
        rec.items_affected = proven_is_ok(err) ? 1u : 0u;
        rec.reversible = proven_is_ok(err) && rec.backup_or_trash_path.size > 0;
        rec.inverse_op = rec.reversible ? PROVEN_FS_OP_MOVE : PROVEN_FS_OP_NONE;
        proven_internal_ops_emit(o, &rec);
    }
    proven_u8str_destroy(alloc, &where);
    return err;
}
