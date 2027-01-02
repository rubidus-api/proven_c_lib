/* SPDX-License-Identifier: MIT */
/* test_unit_tdb_file.c - the files of proven_db: keeping, recovery, checkpoints (RFC-0074 phase 2).
 *
 * The main evidence is a disk of the test's own under the engine. It remembers what was synced and
 * what was not, for bytes and for names. When its power goes, each 512-byte piece written since is
 * there, not there or half there, in any mix, and so is each name. Random transactions run on it;
 * the power goes, the process ends or a call fails at a random call, also in the middle of a
 * recovery; then the database is opened again. So it is under a server with its second thread. It must hold exactly the first k transactions, k
 * no less than those that were answered PROVEN_OK. Then a log cut at every length, every bit of
 * both files turned, rubbish after the log, contents changed under right checksums, and on the
 * system's own files: a process killed while it writes, and opening twice. */

#include "proven.h"
#include "proven/proc.h"
#include "proven/tdb.h"
#include "proven/tdb_server.h"
#include "proven/thread.h"
#include "proven/time.h"
#include "../db/src/proven_internal_tdb.h"
#include "proven_test.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static proven_u64 g_rnd = 0x9E3779B97F4A7C15u;
static proven_u64 rnd(void) {
    g_rnd ^= g_rnd << 13;
    g_rnd ^= g_rnd >> 7;
    g_rnd ^= g_rnd << 17;
    return g_rnd;
}
static unsigned below(unsigned n) { return (unsigned)(rnd() % n); }

#define OK(e) PROVEN_TEST_ASSERT(PROVEN_IS_OK(e), "works: " #e, "")
#define IS(e, code) PROVEN_TEST_ASSERT((e) == (code), #e " is " #code, "")
#define TRUE(c) PROVEN_TEST_ASSERT((c), #c, "")

static proven_u8str_view_t sv(const char *s) { return (proven_u8str_view_t){ (const proven_byte_t *)s, strlen(s) }; }

/* ---- an allocator that counts and can fail ------------------------------------------------- */

static proven_allocator_t g_heap;
static long               g_live;
static unsigned           g_one_in;
static size_t             g_most; /* the largest request */
static proven_result_mem_mut_t t_alloc(void *c, proven_size_t n, proven_size_t a) {
    (void)c;
    if (n > g_most) g_most = n;
    if (g_one_in && below(g_one_in) == 0) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    proven_result_mem_mut_t r = g_heap.alloc_fn(g_heap.ctx, n, a);
    if (PROVEN_IS_OK(r.err)) {
        ++g_live;
        memset(r.value.ptr, 0xA5, n);
    }
    return r;
}
static void t_free(void *c, void *p) {
    (void)c;
    if (p) --g_live;
    g_heap.free_fn(g_heap.ctx, p);
}
static proven_result_mem_mut_t t_realloc(void *c, void *p, proven_size_t old, proven_size_t n, proven_size_t a) {
    proven_result_mem_mut_t r = t_alloc(c, n, a);
    if (!PROVEN_IS_OK(r.err)) return r;
    memcpy(r.value.ptr, p, old < n ? old : n);
    t_free(c, p);
    return r;
}
static proven_allocator_t counting(void) { return (proven_allocator_t){ .alloc_fn = t_alloc, .realloc_fn = t_realloc, .free_fn = t_free }; }

/* ---- the disk ------------------------------------------------------------------------------- */

#define FILES 64
#define NAMES 16
#define PENDS 512

typedef struct { /* an unsynced write; with no bytes, a new size */
    size_t at, n, size; /* `size`: the file's after it */
    unsigned char *bytes;
} pend_t;
typedef struct {
    bool used;
    unsigned char *now, *safe;
    size_t n, nsafe;
    pend_t pend[PENDS];
    int npend, opened;
} file_t;
typedef struct { char name[72]; int file; } name_t;
typedef struct { char kind, name[72], to[72]; int file; } nameop_t; /* c create, m rename, r remove */

static struct {
    file_t   f[FILES];
    name_t   now[NAMES], safe[NAMES];
    int      nnow, nsafe;
    nameop_t op[NAMES * 4];
    int      nop;
    long     until_dead, until_fail; /* calls; -1 never */
    bool     dead, locked, failed;
} g_d;

static void *grown(void *p, size_t n) {
    void *q = realloc(p, n ? n : 1);
    TRUE(q != NULL);
    return q;
}
static void to_size(unsigned char **p, size_t *n, size_t want) {
    *p = grown(*p, want);
    if (want > *n) memset(*p + *n, 0, want - *n);
    *n = want;
}
static void forget(file_t *f) {
    for (int i = 0; i < f->npend; ++i) free(f->pend[i].bytes);
    f->npend = 0;
}
static void free_file(file_t *f) {
    forget(f);
    free(f->now);
    free(f->safe);
    *f = (file_t){ 0 };
}
static int look(const name_t *a, int n, const char *name) {
    for (int i = 0; i < n; ++i)
        if (!strcmp(a[i].name, name)) return i;
    return -1;
}
static void put_name(name_t *a, int *n, const char *name, int file) {
    int i = look(a, *n, name);
    if (i < 0) {
        TRUE(*n < NAMES);
        i = (*n)++;
        snprintf(a[i].name, sizeof a[i].name, "%s", name);
    }
    a[i].file = file;
}
static void drop_name(name_t *a, int *n, const char *name) {
    const int i = look(a, *n, name);
    if (i >= 0) a[i] = a[--*n];
}
static void do_name(name_t *a, int *n, const nameop_t *o) {
    if (o->kind == 'c') put_name(a, n, o->name, o->file);
    if (o->kind == 'r') drop_name(a, n, o->name);
    if (o->kind == 'm') {
        drop_name(a, n, o->name);
        put_name(a, n, o->to, o->file);
    }
}
static void name_op(char kind, const char *name, const char *to, int file) {
    TRUE(g_d.nop < NAMES * 4);
    nameop_t *o = &g_d.op[g_d.nop++];
    *o = (nameop_t){ .kind = kind, .file = file };
    snprintf(o->name, sizeof o->name, "%s", name);
    snprintf(o->to, sizeof o->to, "%s", to);
    do_name(g_d.now, &g_d.nnow, o);
}
static void sweep(void) { /* files no name leads to, now or after a loss of power */
    for (int i = 0; i < FILES; ++i) {
        bool wanted = !g_d.f[i].used || g_d.f[i].opened;
        for (int k = 0; k < g_d.nnow; ++k) wanted |= g_d.now[k].file == i;
        for (int k = 0; k < g_d.nsafe; ++k) wanted |= g_d.safe[k].file == i;
        for (int k = 0; k < g_d.nop; ++k) wanted |= g_d.op[k].file == i;
        if (!wanted) free_file(&g_d.f[i]);
    }
}

/* Every call comes through here. */
static bool stops(bool *fails) {
    if (g_d.until_dead == 0) g_d.dead = true;
    if (g_d.until_dead > 0) --g_d.until_dead;
    *fails = !g_d.dead && g_d.until_fail == 0;
    if (*fails) g_d.failed = true;
    if (g_d.until_fail >= 0) --g_d.until_fail;
    return g_d.dead;
}
#define CALL() bool fails; if (stops(&fails)) return PROVEN_ERR_IO
static const char *str(proven_u8str_view_t v) {
    static char s[4][80];
    static int  k;
    k = (k + 1) & 3;
    snprintf(s[k], sizeof s[k], "%.*s", (int)v.size, (const char *)v.ptr);
    return s[k];
}

static proven_err_t d_open(void *x, proven_allocator_t a, proven_u8str_view_t path, proven_fs_mode_t mode, proven_tdb_handle_t *out) {
    (void)x, (void)a;
    CALL();
    if (fails) return PROVEN_ERR_IO;
    const char *name = str(path);
    int i = look(g_d.now, g_d.nnow, name);
    if (mode & PROVEN_FS_CREATE_NEW) {
        if (i >= 0) return PROVEN_ERR_EXISTS;
        sweep();
        int k = 0;
        while (g_d.f[k].used) TRUE(++k < FILES);
        g_d.f[k].used = true;
        name_op('c', name, "", k);
        i = look(g_d.now, g_d.nnow, name);
    }
    if (i < 0) return PROVEN_ERR_NOT_FOUND;
    out->n = (size_t)g_d.now[i].file;
    ++g_d.f[out->n].opened;
    return PROVEN_OK;
}
static proven_err_t d_close(void *x, proven_tdb_handle_t h) {
    (void)x;
    --g_d.f[h.n].opened; /* also when dead: the system does it */
    CALL();
    return fails ? PROVEN_ERR_IO : PROVEN_OK;
}
static proven_err_t d_size(void *x, proven_tdb_handle_t h, proven_u64 *out) {
    (void)x;
    CALL();
    *out = g_d.f[h.n].n;
    return fails ? PROVEN_ERR_IO : PROVEN_OK;
}
static proven_err_t d_read(void *x, proven_tdb_handle_t h, proven_u64 at, proven_mem_mut_t to) {
    (void)x;
    CALL();
    const file_t *f = &g_d.f[h.n];
    if (fails || at > f->n || to.size > f->n - at) return PROVEN_ERR_IO;
    if (to.size) memcpy(to.ptr, f->now + at, to.size);
    return PROVEN_OK;
}
static void put(file_t *f, size_t at, const unsigned char *p, size_t n) {
    if (!n) return;
    TRUE(f->npend < PENDS);
    if (at + n > f->n) to_size(&f->now, &f->n, at + n);
    memcpy(f->now + at, p, n);
    unsigned char *copy = grown(NULL, n);
    memcpy(copy, p, n);
    f->pend[f->npend++] = (pend_t){ .at = at, .n = n, .size = f->n, .bytes = copy };
}
static proven_err_t d_write(void *x, proven_tdb_handle_t h, proven_u64 at, proven_mem_view_t from) {
    (void)x;
    const bool was_dead = g_d.dead;
    bool       fails;
    const bool dead = stops(&fails);
    if (!was_dead && (dead || fails)) put(&g_d.f[h.n], (size_t)at, from.ptr, below((unsigned)from.size + 1)); /* as far as it came */
    if (dead || fails) return PROVEN_ERR_IO;
    put(&g_d.f[h.n], (size_t)at, from.ptr, from.size);
    return PROVEN_OK;
}
static proven_err_t d_truncate(void *x, proven_tdb_handle_t h, proven_u64 size) {
    (void)x;
    CALL();
    if (fails) return PROVEN_ERR_IO;
    file_t *f = &g_d.f[h.n];
    TRUE(f->npend < PENDS);
    to_size(&f->now, &f->n, (size_t)size);
    f->pend[f->npend++] = (pend_t){ .size = f->n };
    return PROVEN_OK;
}
static proven_err_t d_sync(void *x, proven_tdb_handle_t h) {
    (void)x;
    CALL();
    file_t *f = &g_d.f[h.n];
    if (fails) { /* as Linux may: the pages count as written from now on, and are not */
        if (below(2)) forget(f);
        return PROVEN_ERR_IO;
    }
    /* What a failed sync dropped stays lost, unless it was written again. */
    for (int i = 0; i < f->npend; ++i) {
        const pend_t *p = &f->pend[i];
        if (!p->n || p->at + p->n > f->nsafe) to_size(&f->safe, &f->nsafe, p->n ? p->at + p->n : p->size);
        if (p->n) memcpy(f->safe + p->at, p->bytes, p->n);
    }
    to_size(&f->safe, &f->nsafe, f->n);
    forget(f);
    return PROVEN_OK;
}
static proven_err_t d_rename(void *x, proven_allocator_t a, proven_u8str_view_t from, proven_u8str_view_t to) {
    (void)x, (void)a;
    CALL();
    if (fails) return PROVEN_ERR_IO;
    const int i = look(g_d.now, g_d.nnow, str(from)), k = look(g_d.now, g_d.nnow, str(to));
    if (i < 0) return PROVEN_ERR_NOT_FOUND;
    TRUE(!g_d.f[g_d.now[i].file].opened && (k < 0 || !g_d.f[g_d.now[k].file].opened)); /* Windows would refuse */
    name_op('m', str(from), str(to), g_d.now[i].file);
    return PROVEN_OK;
}
static proven_err_t d_remove(void *x, proven_allocator_t a, proven_u8str_view_t path) {
    (void)x, (void)a;
    CALL();
    if (fails) return PROVEN_ERR_IO;
    if (look(g_d.now, g_d.nnow, str(path)) < 0) return PROVEN_ERR_NOT_FOUND;
    name_op('r', str(path), "", 0);
    return PROVEN_OK;
}
static proven_err_t d_sync_name(void *x, proven_allocator_t a, proven_u8str_view_t path) {
    (void)x, (void)a, (void)path;
    CALL();
    if (fails) return PROVEN_ERR_IO;
    for (int i = 0; i < g_d.nop; ++i) do_name(g_d.safe, &g_d.nsafe, &g_d.op[i]);
    g_d.nop = 0;
    return PROVEN_OK;
}
static proven_err_t d_exists(void *x, proven_allocator_t a, proven_u8str_view_t path) {
    (void)x, (void)a;
    CALL();
    if (fails) return PROVEN_ERR_IO;
    return look(g_d.now, g_d.nnow, str(path)) < 0 ? PROVEN_ERR_NOT_FOUND : PROVEN_OK;
}
static proven_u32 d_remove_temps(void *x, proven_allocator_t a, proven_u8str_view_t path) {
    proven_u32 n = 0;
    for (int i = g_d.nnow; i-- > 0;) /* the last takes a removed one's place */
        if (proven_tdb_internal_is_temp(path, sv(g_d.now[i].name)) && PROVEN_IS_OK(d_remove(x, a, sv(g_d.now[i].name)))) ++n;
    return n;
}
static proven_err_t d_lock(void *x, proven_allocator_t a, proven_u8str_view_t path, proven_fs_mode_t mode, proven_tdb_lock_t *lock) {
    (void)x, (void)a, (void)path, (void)mode, (void)lock;
    CALL();
    if (fails || g_d.locked) return fails ? PROVEN_ERR_IO : PROVEN_ERR_BUSY;
    g_d.locked = true;
    return PROVEN_OK;
}
static void d_unlock(void *x, proven_tdb_lock_t *lock) {
    (void)x, (void)lock;
    g_d.locked = false;
}
static const proven_tdb_io_t DISK = {
    .open = d_open, .close = d_close, .size = d_size, .read = d_read, .write = d_write, .truncate = d_truncate,
    .sync = d_sync, .rename = d_rename, .remove = d_remove, .sync_name = d_sync_name, .exists = d_exists,
    .remove_temps = d_remove_temps, .lock = d_lock, .unlock = d_unlock,
};

/* The power goes and comes back. */
static void power_cut(unsigned how) { /* 0 nothing unsynced stayed, 1 all of it, 2 any mix with the first names, 3 any mix */
    for (int i = 0; i < FILES; ++i) {
        file_t *f = &g_d.f[i];
        if (!f->used) continue;
        size_t size = f->nsafe, most = f->nsafe;
        for (int k = 0; k < f->npend; ++k) {
            const pend_t *p = &f->pend[k];
            if (p->at + p->n > most) most = p->at + p->n;
            if (p->size > most) most = p->size;
            if (how == 1 || (how > 1 && below(2))) size = p->size;
        }
        size_t n = f->nsafe;
        to_size(&f->safe, &n, most);
        for (int k = 0; k < f->npend; ++k) {
            const pend_t *p = &f->pend[k];
            for (size_t at = p->at; at < p->at + p->n;) {
                size_t end = (at / 512 + 1) * 512;
                if (end > p->at + p->n) end = p->at + p->n;
                const unsigned fate = how < 2 ? how : below(3);
                size_t m = fate == 0 ? 0 : fate == 1 ? end - at : below((unsigned)(end - at) + 1);
                memcpy(f->safe + at, p->bytes + (at - p->at), m);
                at = end;
            }
        }
        to_size(&f->safe, &n, size);
        f->nsafe = size;
        forget(f);
        f->opened = 0;
        f->now = grown(f->now, size);
        memcpy(f->now, f->safe, size);
        f->n = size;
    }
    const int kept = how == 0 ? 0 : how == 1 ? g_d.nop : (int)below((unsigned)g_d.nop + 1);
    for (int i = 0; i < g_d.nop; ++i)
        if (how == 3 ? below(2) : i < kept) do_name(g_d.safe, &g_d.nsafe, &g_d.op[i]);
    g_d.nop = 0;
    memcpy(g_d.now, g_d.safe, sizeof g_d.now);
    g_d.nnow = g_d.nsafe;
    sweep();
}
static void alive(void) {
    g_d.dead = g_d.failed = false;
    g_d.until_dead = g_d.until_fail = -1;
}
static void new_disk(void) {
    for (int i = 0; i < FILES; ++i) free_file(&g_d.f[i]);
    memset(&g_d, 0, sizeof g_d);
    alive();
}
static file_t *disk_file(const char *name) {
    const int i = look(g_d.now, g_d.nnow, name);
    TRUE(i >= 0);
    return &g_d.f[g_d.now[i].file];
}
static void set_file(const char *name, const unsigned char *p, size_t n) {
    file_t *f = disk_file(name);
    f->now = grown(f->now, n);
    f->safe = grown(f->safe, n);
    if (n) memcpy(f->now, p, n), memcpy(f->safe, p, n);
    f->n = f->nsafe = n;
    forget(f);
}

static proven_err_t open_disk(const proven_tdb_options_t *o, proven_tdb_open_info_t *info, proven_tdb_t **db) {
    return proven_tdb_internal_open(counting(), &DISK, NULL, sv("db"), o, info, db);
}

/* ---- all a database holds, as one number ---------------------------------------------------- */

static void mix(proven_u64 *h, const void *p, size_t n) {
    for (size_t i = 0; i < n; ++i) *h = (*h ^ ((const unsigned char *)p)[i]) * 0x100000001b3u;
}
static void mix_u64(proven_u64 *h, proven_u64 v) { mix(h, &v, sizeof v); }

static proven_err_t digest(proven_tdb_txn_t *t, void *ctx) {
    proven_u64 h = 0xcbf29ce484222325u;
    proven_u32 v, id = 0;
    const unsigned one_in = g_one_in;
    g_one_in = 0;
    OK(proven_tdb_app_version(t, &v));
    mix_u64(&h, v);
    while (PROVEN_IS_OK(proven_tdb_next_table(t, id, &id))) {
        proven_tdb_table_info_t i;
        OK(proven_tdb_table_info(t, id, &i));
        mix_u64(&h, id);
        mix_u64(&h, i.next_row);
        mix_u64(&h, i.rows);
        mix(&h, i.name.ptr, i.name.size);
        for (proven_u32 c = 0; c < i.columns; ++c) {
            proven_tdb_column_t k;
            OK(proven_tdb_column_info(t, id, c, &k));
            mix_u64(&h, (proven_u64)k.kind << 32 | k.flags);
            mix(&h, k.name.ptr, k.name.size);
        }
        proven_tdb_rows_t rows;
        OK(proven_tdb_find(g_heap, t, id, NULL, 0, NULL, &rows));
        for (size_t r = 0; r < rows.count; ++r) {
            proven_tdb_value_t x[PROVEN_TDB_MAX_COLUMNS];
            OK(proven_tdb_get_row(t, id, rows.ids[r], x, i.columns));
            mix_u64(&h, rows.ids[r]);
            for (proven_u32 c = 0; c < i.columns; ++c) {
                const proven_mem_view_t b = proven_tdb_internal_bytes(&x[c]);
                mix_u64(&h, (proven_u64)x[c].kind);
                mix_u64(&h, tdb_is_bytes(x[c].kind) ? b.size : proven_tdb_internal_number(&x[c]));
                mix(&h, b.ptr, b.size);
                /* The indexes were built again: they must find it. */
                proven_tdb_column_t k;
                OK(proven_tdb_column_info(t, id, c, &k));
                if (!(k.flags & PROVEN_TDB_UNIQUE) || x[c].kind == PROVEN_TDB_NULL) continue;
                proven_u64 found;
                const proven_tdb_cond_t q = { .column = c, .op = PROVEN_TDB_EQ, .value = x[c] };
                TRUE(PROVEN_IS_OK(proven_tdb_find_one(t, id, &q, 1, &found)) && found == rows.ids[r]);
            }
        }
        proven_tdb_rows_destroy(&rows);
    }
    g_one_in = one_in;
    *(proven_u64 *)ctx = h;
    return PROVEN_OK;
}
static proven_u64 digest_of(proven_tdb_t *db) {
    proven_u64 h;
    OK(proven_tdb_run(db, digest, &h, PROVEN_TDB_READ));
    return h;
}

/* ---- random transactions -------------------------------------------------------------------- */

static proven_tdb_value_t some(proven_tdb_kind_t k, bool nullable, char *space) {
    if (nullable && below(4) == 0) return proven_tdb_null();
    const size_t n = below(8) ? below(12) : below(700);
    switch (k) {
        case PROVEN_TDB_BOOL: return proven_tdb_bool(below(2) != 0);
        case PROVEN_TDB_I64: return proven_tdb_i64((proven_i64)rnd() >> below(64));
        case PROVEN_TDB_F64: return proven_tdb_f64((double)below(1000) / 8 - 40);
        case PROVEN_TDB_TEXT:
            for (size_t i = 0; i < n; ++i) space[i] = (char)('a' + below(26));
            return proven_tdb_text((proven_u8str_view_t){ (const proven_byte_t *)space, n });
        default:
            for (size_t i = 0; i < n; ++i) space[i] = (char)rnd();
            return proven_tdb_blob((proven_mem_view_t){ (const proven_byte_t *)space, n });
    }
}

typedef struct { proven_u64 digest; proven_u32 number; } work_t;

static proven_err_t work(proven_tdb_txn_t *t, void *ctx) {
    static const proven_u32 flags[] = { 0, PROVEN_TDB_NULLABLE, PROVEN_TDB_HASH, PROVEN_TDB_NULLABLE | PROVEN_TDB_HASH, PROVEN_TDB_UNIQUE | PROVEN_TDB_NULLABLE };
    static char space[8][700];
    work_t *w = ctx;
    proven_err_t e = proven_tdb_set_app_version(t, w->number); /* so no two states are equal */
    for (unsigned ops = below(5); PROVEN_IS_OK(e) && ops; --ops) {
        proven_u32 id = 0, last = 0;
        unsigned   tables = 0;
        while (PROVEN_IS_OK(proven_tdb_next_table(t, last, &last)))
            if (below(++tables) == 0) id = last;
        const unsigned what = below(100);
        if (tables < 3 && (!tables || what < 4)) {
            char name[3][16];
            proven_tdb_column_t c[2];
            for (int i = 0; i < 3; ++i) snprintf(name[i], sizeof name[i], "n%u%d", below(100000), i);
            for (int i = 0; i < 2; ++i) c[i] = (proven_tdb_column_t){ sv(name[i]), (proven_tdb_kind_t)(1 + below(5)), flags[below(5)] };
            e = proven_tdb_create_table(t, sv(name[2]), c, 2, &id);
            if (e == PROVEN_ERR_EXISTS) e = PROVEN_OK;
            continue;
        }
        proven_tdb_table_info_t info;
        OK(proven_tdb_table_info(t, id, &info));
        proven_tdb_value_t v[8];
        proven_tdb_column_t col[8];
        for (proven_u32 i = 0; i < info.columns; ++i) {
            OK(proven_tdb_column_info(t, id, i, &col[i]));
            v[i] = some(col[i].kind, col[i].flags & PROVEN_TDB_NULLABLE, space[i]);
        }
        const proven_u32 c = below(info.columns);
        const proven_u64 row = 1 + rnd() % info.next_row;
        const proven_tdb_cond_t low = { .column = c, .op = PROVEN_TDB_LE, .value = some(col[c].kind, false, space[7]) };
        if (what < 6) e = proven_tdb_drop_table(t, id);
        else if (what < 12 && info.columns < 6) {
            char name[12];
            snprintf(name, sizeof name, "m%u", below(100000));
            const proven_tdb_column_t add = { sv(name), (proven_tdb_kind_t)(1 + below(5)), flags[below(5)] };
            e = proven_tdb_add_column(t, id, &add, some(add.kind, add.flags & PROVEN_TDB_NULLABLE, space[6]));
        } else if (what < 60 && info.rows < 40) {
            e = below(5) ? proven_tdb_insert(t, id, v, info.columns, NULL) : proven_tdb_insert_as(t, id, info.next_row + below(9), v, info.columns);
        } else if (what < 80) e = proven_tdb_set(t, id, row, c, v[c]);
        else if (what < 88) e = proven_tdb_delete(t, id, row);
        else if (what < 94) e = proven_tdb_update_where(t, id, &low, 1, c, v[c], NULL);
        else if (info.rows > 20) e = proven_tdb_delete_where(t, id, &low, 1, NULL);
        if (e == PROVEN_ERR_EXISTS || e == PROVEN_ERR_NOT_FOUND) e = PROVEN_OK; /* the operation did nothing */
    }
    if (!PROVEN_IS_OK(e)) return e;
    OK(digest(t, &w->digest));
    return below(12) ? PROVEN_OK : PROVEN_ERR_CANCELLED;
}

/* ---- the disk that loses its power ---------------------------------------------------------- */

#define HISTORY 600
static proven_u64 g_hist[HISTORY]; /* the digest after k transactions */
static unsigned long g_cuts, g_kills, g_fails, g_replayed, g_truncated, g_dropped, g_done, g_unknown, g_checkpoints;

typedef struct {
    proven_u64 disk_low, low, high; /* k is no less on the disk; no less while the power stays; no more */
    bool       made, relaxed;
} bounds_t;

/* As a server does it (tdb_server.c): up to four transactions in one frame, and while it is being synced the
 * tables as they were. One number in the history for all of them. */
static unsigned long g_batches, g_hidden;
static proven_err_t together(proven_tdb_t *db, work_t *w, proven_u64 before) {
    proven_err_t  e = PROVEN_OK, last = PROVEN_OK;
    proven_u64    digest_now = 0, seen;
    unsigned      fine = 0;
    for (unsigned k = 1 + below(4); k; --k) {
        const proven_err_t one = proven_tdb_internal_step(db, work, w);
        TRUE(one == PROVEN_OK || one == PROVEN_ERR_CANCELLED || one == PROVEN_ERR_NOMEM);
        if (PROVEN_IS_OK(one)) ++fine, digest_now = w->digest;
        else last = one;
    }
    TRUE((db->nundo != 0) == (fine != 0));
    if (!fine) return last;
    w->digest = digest_now;
    g_batches += fine > 1;
    e = proven_tdb_internal_log_write(db);
    if (PROVEN_IS_OK(e) && below(2)) {
        ++g_hidden;
        const proven_size_t n = db->nundo;
        proven_tdb_internal_swap(db, true);
        OK(proven_tdb_internal_look(db, digest, &seen));
        TRUE(seen == before && db->nundo == n);
        proven_tdb_internal_swap(db, false);
        OK(proven_tdb_internal_look(db, digest, &seen));
        TRUE(seen == digest_now);
    }
    if (PROVEN_IS_OK(e)) e = db->io->sync(db->io_ctx, db->log);
    return proven_tdb_internal_settle(db, e);
}

static void transactions(proven_tdb_t *db, bounds_t *b, unsigned n) {
    proven_tdb_status_t s;
    for (; n; --n) {
        work_t w = { .number = (proven_u32)b->high + 1 };
        TRUE(b->high + 1 < HISTORY);
        const proven_err_t e = !b->relaxed && below(2) ? together(db, &w, g_hist[b->high]) : proven_tdb_run(db, work, &w, PROVEN_TDB_WRITE);
        OK(proven_tdb_status(db, &s));
        if (PROVEN_IS_OK(e)) {
            g_hist[++b->high] = w.digest;
            b->low = b->high;
            if (!b->relaxed) b->disk_low = b->high;
            ++g_done;
        } else if (e == PROVEN_ERR_IO) {
            TRUE(!PROVEN_IS_OK(s.failure));
            TRUE(digest_of(db) == g_hist[b->high]); /* the tables are as before */
            g_hist[++b->high] = w.digest;           /* and it may be there next time */
            ++g_unknown;
        } else {
            TRUE(e == PROVEN_ERR_CANCELLED || e == PROVEN_ERR_NOMEM);
        }
        if (PROVEN_IS_OK(s.failure) && below(25) == 0 && !PROVEN_IS_OK(proven_tdb_checkpoint(db))) OK(proven_tdb_status(db, &s));
        if (PROVEN_IS_OK(s.failure) && below(25) == 0) {
            const bool to = !b->relaxed;
            if (PROVEN_IS_OK(proven_tdb_set_durability(db, to ? PROVEN_TDB_RELAXED : PROVEN_TDB_FULL))) b->relaxed = to;
        }
        OK(proven_tdb_status(db, &s));
        TRUE((s.durability == PROVEN_TDB_RELAXED) == b->relaxed);
        if (s.log_bytes == TDB_LOG_HEAD && PROVEN_IS_OK(s.failure) && s.kept == b->high) {
            b->disk_low = b->high;
            ++g_checkpoints;
        }
        if (!PROVEN_IS_OK(s.failure)) {
            IS(proven_tdb_run(db, work, &w, PROVEN_TDB_WRITE), PROVEN_ERR_INVALID_STATE);
            IS(proven_tdb_checkpoint(db), PROVEN_ERR_INVALID_STATE);
            return;
        }
    }
}

static void a_life(unsigned epochs, bool memory_fails) {
    new_disk();
    bounds_t b = { .relaxed = below(2) };
    const proven_tdb_options_t o = { .flags = PROVEN_TDB_OPEN_CREATE, .durability = b.relaxed ? PROVEN_TDB_RELAXED : PROVEN_TDB_FULL,
                                     .checkpoint_bytes = 200 + below(6000) };
    proven_tdb_t *db;
    proven_tdb_open_info_t info;
    OK(open_disk(&o, NULL, &db)); /* one whole start, for the digest of the empty database */
    g_hist[0] = digest_of(db);
    OK(proven_tdb_close(db));
    if (below(2)) new_disk();

    for (unsigned k = 0; k < epochs; ++k) {
        if (below(4)) g_d.until_dead = below(below(3) ? 120 : 25);
        else if (below(2)) g_d.until_fail = below(60);
        g_one_in = memory_fails && below(2) ? 60 : 0;
        const proven_err_t e = open_disk(&o, &info, &db);
        g_one_in = 0;
        if (!PROVEN_IS_OK(e)) {
            if (!g_d.dead && !g_d.failed && e != PROVEN_ERR_NOMEM) printf("[PROVEN][TEST][INFO] open: %s\n", proven_err_name(e));
            TRUE(g_d.dead || g_d.failed || e == PROVEN_ERR_NOMEM); /* never PROVEN_ERR_CORRUPT by itself */
            TRUE(e == PROVEN_ERR_IO || e == PROVEN_ERR_NOMEM);
        } else {
            proven_tdb_status_t s;
            OK(proven_tdb_status(db, &s));
            if (s.kept < b.low || s.kept > b.high)
                printf("[PROVEN][TEST][INFO] kept %llu, wanted %llu to %llu\n", (unsigned long long)s.kept, (unsigned long long)b.low, (unsigned long long)b.high);
            TRUE(s.kept >= b.low && s.kept <= b.high);
            TRUE(digest_of(db) == g_hist[s.kept]);
            b.low = b.high = s.kept;
            b.relaxed = s.durability == PROVEN_TDB_RELAXED;
            if (!b.relaxed || s.log_bytes == TDB_LOG_HEAD) b.disk_low = s.kept;
            g_replayed += info.replayed;
            g_truncated += info.truncated_bytes != 0;
            g_dropped += info.dropped;
            g_one_in = memory_fails && below(2) ? 60 : 0;
            transactions(db, &b, below(25));
            g_one_in = 0;
            const bool clean = below(3) == 0;
            if (!clean) g_d.dead = true; /* the process ends here: nothing more reaches the files */
            const proven_err_t c = proven_tdb_close(db);
            TRUE(PROVEN_IS_OK(c) || g_d.dead || g_d.failed);
        }
        g_fails += g_d.failed;
        if (g_d.dead) {
            if (below(3)) {
                ++g_cuts;
                power_cut(below(4));
                b.low = b.disk_low;
            } else {
                ++g_kills;
            }
        }
        alive();
        for (int i = 0; i < FILES; ++i) TRUE(!g_d.f[i].opened);
        TRUE(!g_d.locked);
        TRUE(g_live == 0);
    }
}

/* A fixed life - made, twelve transactions, two checkpoints, a change of durability - stopped at its
 * c-th call, for every c, or that call failing. Then the power goes; or the process alone, and the
 * power only after the next one has kept two more. */
static proven_err_t one_more(proven_tdb_txn_t *t, void *ctx) {
    proven_u32 v, id;
    OK(proven_tdb_app_version(t, &v));
    const proven_tdb_column_t c = { PROVEN_LIT("n"), PROVEN_TDB_I64, PROVEN_TDB_UNIQUE };
    if (!v) OK(proven_tdb_create_table(t, PROVEN_LIT("t"), &c, 1, &id));
    const proven_tdb_value_t x = proven_tdb_i64((proven_i64)v + 1);
    OK(proven_tdb_insert(t, 1, &x, 1, NULL));
    OK(proven_tdb_set_app_version(t, v + 1));
    *(proven_u32 *)ctx = v + 1;
    return PROVEN_OK;
}
static unsigned rows_whole(proven_tdb_t *db) {
    proven_tdb_status_t s;
    OK(proven_tdb_status(db, &s));
    const proven_tdb_table_t *t = proven_tdb_internal_table(db, 1);
    TRUE(db->app_version == s.kept && (t ? t->live : 0) == s.kept);
    return (unsigned)s.kept;
}
static unsigned fixed_life(void) { /* how many were answered */
    const proven_tdb_options_t o = { .flags = PROVEN_TDB_OPEN_CREATE };
    proven_tdb_t *db;
    proven_u32 v = 0, last = 0;
    if (!PROVEN_IS_OK(open_disk(&o, NULL, &db))) return 0;
    for (unsigned i = 1; i <= 12; ++i) {
        if (PROVEN_IS_OK(proven_tdb_run(db, one_more, &v, PROVEN_TDB_WRITE))) last = v;
        if (i == 4 || i == 9) (void)proven_tdb_checkpoint(db);
        if (i == 6) (void)proven_tdb_set_durability(db, PROVEN_TDB_RELAXED);
        if (i == 7) (void)proven_tdb_set_durability(db, PROVEN_TDB_FULL);
    }
    (void)proven_tdb_close(db);
    return last;
}
static unsigned temps(void) {
    unsigned n = 0;
    for (int i = 0; i < g_d.nnow; ++i) n += proven_tdb_internal_is_temp(sv("db"), sv(g_d.now[i].name));
    return n;
}
static void each_call(void) {
    const proven_tdb_options_t o = { .flags = PROVEN_TDB_OPEN_CREATE };
    long calls = 0;
    for (long c = 0; !calls; ++c) {
        for (unsigned way = 0; way < 6; ++way) { /* dead: 0 to 2 the power, 3 the process; 4, 5 the call fails */
            new_disk();
            *(way < 4 ? &g_d.until_dead : &g_d.until_fail) = c;
            unsigned said = fixed_life();
            if (!g_d.dead && !g_d.failed) calls = c;
            if (way < 3) power_cut(way);
            if (way >= 4) TRUE(temps() == 0); /* it cleaned up behind itself */
            /* Between the changes to PROVEN_TDB_RELAXED and back one answer may be lost with the power. */
            const unsigned least = way < 3 && said == 7 ? 6 : said;
            alive();
            proven_tdb_t *db;
            OK(open_disk(&o, NULL, &db));
            unsigned k = rows_whole(db);
            TRUE(k >= least && k <= said + 1);
            const bool full = !db->log_relaxed;
            for (proven_u32 v, i = 0; i < 2; ++i) OK(proven_tdb_run(db, one_more, &v, PROVEN_TDB_WRITE));
            g_d.dead = true;
            (void)proven_tdb_close(db);
            power_cut(way == 5 ? 3 : 0);
            alive();
            OK(open_disk(&o, NULL, &db));
            TRUE(!full || rows_whole(db) == k + 2);
            OK(proven_tdb_close(db));
            TRUE(temps() == 0 && g_live == 0);
        }
    }
    printf("[PROVEN][TEST][INFO] a fixed life stopped at each of its %ld calls\n", calls);
    TRUE(calls > 80);
}

/* The same disk under a server (tdb_server.h), whose second thread does the syncs. It stops, or a call fails, while
 * transactions and reads of what is kept are waiting. What any of them was told is there at the next opening. */
#define HANDED 24
static unsigned long g_behind, g_lost; /* reads during a sync; writes that were told of a failure */
static proven_err_t slow_sync(void *x, proven_tdb_handle_t h) {
    proven_time_sleep(1); /* the order is not left to it, only how often reads come in between */
    return d_sync(x, h);
}
typedef struct { proven_u32 v; bool write, undone; } handed_t;
static proven_err_t handed(proven_tdb_txn_t *t, void *ctx) {
    handed_t *h = ctx;
    if (h->write) {
        OK(one_more(t, &h->v));
        return h->undone ? PROVEN_ERR_CANCELLED : PROVEN_OK;
    }
    OK(proven_tdb_app_version(t, &h->v));
    g_behind += t->db->pending;
    proven_u64 n = 0;
    if (h->v) OK(proven_tdb_count(t, 1, NULL, 0, &n));
    TRUE(n == h->v); /* whole transactions, also while some are hidden */
    return PROVEN_OK;
}
static void under_a_server(unsigned lives) {
    proven_tdb_io_t slow = DISK;
    slow.sync = slow_sync;
    for (unsigned life = 0; life < lives; ++life) {
        new_disk();
        proven_u32 told = 0, most = 0; /* no fewer are there, no more */
        for (unsigned epoch = 0; epoch < 3; ++epoch) {
            const proven_tdb_options_t o = { .flags = PROVEN_TDB_OPEN_CREATE, .checkpoint_bytes = 300 + below(2000) };
            proven_tdb_t *db;
            handed_t     h[HANDED];
            OK(open_disk(&o, NULL, &db));
            const proven_tdb_table_t *t = proven_tdb_internal_table(db, 1);
            TRUE(db->app_version >= told && db->app_version <= most && (t ? t->live : 0) == db->app_version);
            most = told = db->app_version;
            db->io = &slow;
            /* The disk draws from the same numbers on the server's threads: here all is drawn before they start. */
            proven_tdb_mode_t mode[HANDED];
            for (unsigned i = 0; i < HANDED; ++i) {
                const unsigned what = below(10);
                h[i] = (handed_t){ .write = what < 5, .undone = what == 0 };
                mode[i] = what < 5 ? PROVEN_TDB_WRITE : what < 9 ? PROVEN_TDB_READ_KEPT : PROVEN_TDB_READ;
                most += h[i].write;
            }
            const unsigned way = below(4), cut = below(4);
            if (way < 2) g_d.until_dead = below(40);
            if (way == 2) g_d.until_fail = below(30);
            proven_tdb_server_t *s;
            proven_tdb_ticket_t *k[HANDED];
            OK(proven_tdb_server_start(db, NULL, &s));
            for (unsigned i = 0; i < HANDED; ++i) OK(proven_tdb_submit(s, &(proven_tdb_request_t){ .fn = handed, .ctx = &h[i], .mode = mode[i] }, &k[i]));
            for (unsigned i = 0; i < HANDED; ++i) {
                proven_err_t e = PROVEN_ERR_TIMEOUT;
                OK(proven_tdb_wait(k[i], PROVEN_TDB_NO_DEADLINE, &e));
                proven_tdb_ticket_release(k[i]);
                if (PROVEN_IS_OK(e)) {
                    if (h[i].v > told) told = h[i].v;
                } else {
                    TRUE(h[i].write && (e == PROVEN_ERR_IO || e == PROVEN_ERR_INVALID_STATE || (h[i].undone && e == PROVEN_ERR_CANCELLED)));
                    g_lost += e == PROVEN_ERR_IO;
                }
            }
            OK(proven_tdb_server_destroy(s));
            TRUE(db->app_version >= told && !db->pending);
            const bool stopped = g_d.dead || g_d.failed;
            if (way != 3) g_d.dead = true; /* the process ends here */
            TRUE(PROVEN_IS_OK(proven_tdb_close(db)) || stopped || g_d.dead);
            if (way != 3 && cut < 3) power_cut(cut);
            alive();
            TRUE(g_live == 0);
        }
    }
    printf("[PROVEN][TEST][INFO] under a server: %lu reads during a sync, %lu writes told of a failure\n", g_behind, g_lost);
    TRUE(g_behind > lives / 4 && g_lost > lives / 4);
}

/* ---- damage --------------------------------------------------------------------------------- */

typedef struct { unsigned char *tdb, *tdl; size_t ntdb, ntdl; unsigned n; size_t end[64]; } made_t;

static unsigned char *copy_of(const file_t *f) {
    unsigned char *p = grown(NULL, f->n);
    if (f->n) memcpy(p, f->now, f->n);
    return p;
}
/* A database with a checkpoint after some transactions, and more in its log. */
static made_t make(bool relaxed, unsigned before, unsigned after) {
    new_disk();
    made_t m = { 0 };
    proven_tdb_t *db;
    const proven_tdb_options_t o = { .flags = PROVEN_TDB_OPEN_CREATE, .durability = relaxed ? PROVEN_TDB_RELAXED : PROVEN_TDB_FULL };
    OK(open_disk(&o, NULL, &db));
    g_hist[0] = digest_of(db);
    unsigned k = 0;
    while (k < before + after) {
        work_t w = { .number = k + 1 };
        if (!PROVEN_IS_OK(proven_tdb_run(db, work, &w, PROVEN_TDB_WRITE))) continue;
        g_hist[++k] = w.digest;
        if (k == before) OK(proven_tdb_checkpoint(db));
        proven_tdb_status_t s;
        OK(proven_tdb_status(db, &s));
        if (k >= before) m.end[k - before] = (size_t)s.log_bytes;
    }
    OK(proven_tdb_close(db));
    m.n = after;
    const file_t *a = disk_file("db.tdb"), *b = disk_file("db.tdl");
    m.tdb = copy_of(a), m.ntdb = a->n;
    m.tdl = copy_of(b), m.ntdl = b->n;
    TRUE(m.end[after] == m.ntdl);
    return m;
}
static void unmake(made_t *m) {
    free(m->tdb);
    free(m->tdl);
}
/* Opens what the disk holds; the number of transactions, or -1 and the error. */
static long try_open(proven_u32 flags, proven_tdb_open_info_t *info, proven_err_t *e) {
    proven_tdb_t *db;
    const proven_tdb_options_t o = { .flags = flags };
    *e = open_disk(&o, info, &db);
    if (!PROVEN_IS_OK(*e)) {
        TRUE(g_live == 0);
        return -1;
    }
    proven_tdb_status_t s;
    OK(proven_tdb_status(db, &s));
    TRUE(digest_of(db) == g_hist[s.kept]);
    OK(proven_tdb_close(db));
    TRUE(g_live == 0);
    return (long)s.kept;
}
static void put_back(const made_t *m) {
    set_file("db.tdb", m->tdb, m->ntdb);
    set_file("db.tdl", m->tdl, m->ntdl);
}
static bool untouched(const char *name, const unsigned char *p, size_t n) {
    const file_t *f = disk_file(name);
    return f->n == n && !memcmp(f->now, p, n);
}

static void every_length(bool relaxed) {
    enum { BEFORE = 6, AFTER = 30 };
    made_t m = make(relaxed, BEFORE, AFTER);
    proven_tdb_open_info_t info;
    proven_err_t e;
    unsigned whole = 0;
    for (size_t n = 0; n <= m.ntdl; ++n) {
        put_back(&m);
        set_file("db.tdl", m.tdl, n);
        const long k = try_open(0, &info, &e);
        if (n < TDB_LOG_HEAD) {
            TRUE(k < 0 && e == PROVEN_ERR_CORRUPT);
            continue;
        }
        while (whole < AFTER && m.end[whole + 1] <= n) ++whole;
        TRUE(k == (long)(BEFORE + whole));
        TRUE(info.replayed == whole && info.truncated_bytes == n - m.end[whole] && info.dropped == 0);
        TRUE(disk_file("db.tdl")->n == m.end[whole]);
    }
    unmake(&m);
}

/* Each bit of each byte would take long: one bit of every byte, another one each time. */
static void every_byte(bool relaxed) {
    enum { BEFORE = 6, AFTER = 12 };
    made_t m = make(relaxed, BEFORE, AFTER);
    proven_tdb_open_info_t info;
    proven_err_t e;
    unsigned refused = 0, opened = 0;
    for (size_t i = 0; i < m.ntdl; ++i) {
        put_back(&m);
        disk_file("db.tdl")->now[i] ^= (unsigned char)(1u << below(8));
        const unsigned char bad = disk_file("db.tdl")->now[i];
        const long k = try_open(0, &info, &e);
        unsigned frame = 0;
        while (i >= m.end[frame]) ++frame; /* the frame that holds it; 0 is the head */
        const bool last = frame == AFTER;
        if (frame == 0) TRUE(k < 0 && e == PROVEN_ERR_CORRUPT);
        else if (relaxed || last) TRUE(k == (long)(BEFORE + frame - 1) && info.dropped == AFTER - frame);
        else {
            TRUE(k < 0 && e == PROVEN_ERR_CORRUPT);
            TRUE(disk_file("db.tdl")->n == m.ntdl && disk_file("db.tdl")->now[i] == bad && untouched("db.tdb", m.tdb, m.ntdb));
            ++refused;
            if (i % 7 == 0) { /* the operator's way out */
                TRUE(try_open(PROVEN_TDB_OPEN_TRUNCATE_AT_DAMAGE, &info, &e) == (long)(BEFORE + frame - 1) && info.dropped == AFTER - frame);
                TRUE(try_open(0, &info, &e) == (long)(BEFORE + frame - 1) && info.truncated_bytes == 0);
            }
            continue;
        }
        ++opened;
    }
    for (size_t i = 0; i < m.ntdb; ++i) {
        put_back(&m);
        disk_file("db.tdb")->now[i] ^= (unsigned char)(1u << below(8));
        TRUE(try_open(0, &info, &e) < 0);
        TRUE(e == (i < 8 ? PROVEN_ERR_INVALID_FORMAT : PROVEN_ERR_CORRUPT));
        TRUE(untouched("db.tdl", m.tdl, m.ntdl));
    }
    for (size_t n = 0; n < m.ntdb; ++n) {
        put_back(&m);
        set_file("db.tdb", m.tdb, n);
        TRUE(try_open(0, &info, &e) < 0 && e == PROVEN_ERR_CORRUPT);
    }
    TRUE(relaxed || (refused > 100 && opened));
    unmake(&m);
}

static void rubbish_after(void) {
    enum { BEFORE = 3, AFTER = 8 };
    made_t other = make(false, 0, 9), m = make(false, BEFORE, AFTER); /* g_hist is m's */
    proven_tdb_open_info_t info;
    proven_err_t e;
    unsigned char *p = grown(NULL, m.ntdl + other.ntdl + 4096);
    for (unsigned kind = 0; kind < 40; ++kind) {
        size_t n = m.ntdl, more = 1 + below(3000);
        memcpy(p, m.tdl, n);
        if (kind % 4 == 0) memset(p + n, 0, more);
        else if (kind % 4 == 1) for (size_t i = 0; i < more; ++i) p[n + i] = (unsigned char)rnd();
        else if (kind % 4 == 2) { /* one of its own earlier frames, whole */
            const unsigned f = below(AFTER);
            more = m.end[f + 1] - m.end[f];
            memcpy(p + n, m.tdl + m.end[f], more);
        } else { /* another database's, with numbers that would follow */
            more = other.ntdl - TDB_LOG_HEAD;
            memcpy(p + n, other.tdl + TDB_LOG_HEAD, more);
        }
        put_back(&m);
        set_file("db.tdl", p, n + more);
        TRUE(try_open(0, &info, &e) == BEFORE + AFTER && info.truncated_bytes == more && info.dropped == 0);
    }
    free(p);

    /* Files that do not belong together, or alone. */
    put_back(&m);
    set_file("db.tdl", other.tdl, other.ntdl);
    TRUE(try_open(0, &info, &e) < 0 && e == PROVEN_ERR_CORRUPT);
    put_back(&m);
    name_op('r', "db.tdl", "", 0);
    TRUE(try_open(PROVEN_TDB_OPEN_CREATE, &info, &e) < 0 && e == PROVEN_ERR_CORRUPT);
    unmake(&m);
    m = make(false, BEFORE, AFTER);
    name_op('r', "db.tdb", "", 0);
    TRUE(try_open(0, &info, &e) < 0 && e == PROVEN_ERR_CORRUPT);
    TRUE(try_open(PROVEN_TDB_OPEN_CREATE, &info, &e) < 0 && e == PROVEN_ERR_CORRUPT);
    TRUE(untouched("db.tdl", m.tdl, m.ntdl));
    unmake(&m);
    /* No checkpoint yet, and the log gone: not an empty database. */
    m = make(false, 0, 5);
    name_op('r', "db.tdl", "", 0);
    TRUE(try_open(PROVEN_TDB_OPEN_CREATE, &info, &e) < 0 && e == PROVEN_ERR_CORRUPT);
    unmake(&m);
    unmake(&other);
}

/* The checksums of a .tdb, for as far as the lengths of its parts are still right. */
static void make_right(unsigned char *p, size_t n) {
    proven_store_u32_le(p + 52, proven_crc32((proven_mem_view_t){ p, 52 }));
    for (size_t at = 56; at + 32 <= n;) {
        const proven_u64 len = proven_load_u64_le(p + at + 4);
        if (len > n - at - 32) break;
        at += 12 + (size_t)len;
        proven_store_u32_le(p + at, proven_crc32((proven_mem_view_t){ p, at }));
        at += 4;
    }
    proven_store_u32_le(p + n - 4, proven_crc32((proven_mem_view_t){ p, n - 4 }));
}

/* One field at a time of a .tdb whose layout is known, its checksums right. */
static proven_err_t three_rows(proven_tdb_txn_t *t, void *ctx) {
    (void)ctx;
    proven_u32 id;
    const proven_tdb_column_t c[] = { { PROVEN_LIT("u"), PROVEN_TDB_I64, PROVEN_TDB_UNIQUE }, { PROVEN_LIT("n"), PROVEN_TDB_I64, PROVEN_TDB_NULLABLE },
                                      { PROVEN_LIT("s"), PROVEN_TDB_TEXT, 0 }, { PROVEN_LIT("b"), PROVEN_TDB_BOOL, 0 }, { PROVEN_LIT("f"), PROVEN_TDB_F64, 0 } };
    OK(proven_tdb_create_table(t, PROVEN_LIT("t"), c, 5, &id));
    for (int i = 0; i < 3; ++i) {
        const proven_tdb_value_t v[] = { proven_tdb_i64(i + 1), i == 1 ? proven_tdb_null() : proven_tdb_i64(5), proven_tdb_text(i ? PROVEN_LIT("c") : PROVEN_LIT("ab")),
                                         proven_tdb_bool(true), proven_tdb_f64(1) };
        OK(proven_tdb_insert(t, id, v, 5, NULL));
    }
    return PROVEN_OK;
}
static void each_field(void) {
    enum { ID = 68, NEXT = 72, NCOLS = 80, ROWS = 84, NAME = 92, COLS = 94, IDS = COLS + 5 * 7, U = IDS + 24, NULLS = U + 24, N = NULLS + 8,
           LENS = N + 24, TEXT = LENS + 12, BOOLS = TEXT + 4, DBL = BOOLS + 3, CRC = DBL + 24, END = CRC + 4 + 16 };
    static const struct { size_t at, n; proven_u64 v; proven_err_t e; const char *what; } F[] = {
        { ID, 4, 1, PROVEN_OK, "nothing changed" },
        { 8, 4, 2, PROVEN_ERR_UNSUPPORTED, "a later version" },
        { 12, 4, 4, PROVEN_ERR_UNSUPPORTED, "an unknown flag" },
        { 32, 8, 0xffffffffffffffffu, PROVEN_ERR_CORRUPT, "no number left for the next transaction" },
        { 40, 4, 0, PROVEN_ERR_CORRUPT, "no next table number" },
        { 40, 4, 1, PROVEN_ERR_CORRUPT, "a table number not below the next" },
        { 44, 4, 0, PROVEN_ERR_CORRUPT, "fewer tables than there are" },
        { 44, 4, 2, PROVEN_ERR_CORRUPT, "more tables" },
        { ID, 4, 0, PROVEN_ERR_CORRUPT, "table 0" },
        { NEXT, 8, 3, PROVEN_ERR_CORRUPT, "the next row's number is a row's" },
        { NCOLS, 4, 0, PROVEN_ERR_CORRUPT, "no columns" },
        { NCOLS, 4, 4, PROVEN_ERR_CORRUPT, "fewer columns" },
        { NCOLS, 4, 257, PROVEN_ERR_CORRUPT, "too many columns" },
        { ROWS, 8, 2, PROVEN_ERR_CORRUPT, "fewer rows" },
        { ROWS, 8, 0x10000000, PROVEN_ERR_CORRUPT, "more rows than bytes" },
        { ROWS, 8, 0xffffffffffffffffu, PROVEN_ERR_CORRUPT, "rows past any number" },
        { NAME, 1, 0, PROVEN_ERR_CORRUPT, "a table without a name" },
        { NAME + 1, 1, 0xff, PROVEN_ERR_CORRUPT, "a name that is no text" },
        { COLS, 1, 0, PROVEN_ERR_CORRUPT, "a column of no kind" },
        { COLS, 1, 6, PROVEN_ERR_CORRUPT, "an unknown kind" },
        { COLS + 1, 4, 4, PROVEN_ERR_CORRUPT, "unique and not hashed" },
        { COLS + 1, 4, 14, PROVEN_ERR_CORRUPT, "an unknown column flag" },
        { COLS + 6, 1, 'n', PROVEN_ERR_CORRUPT, "two columns of one name" },
        { IDS, 8, 0, PROVEN_ERR_CORRUPT, "row 0" },
        { IDS + 8, 8, 1, PROVEN_ERR_CORRUPT, "row numbers that do not rise" },
        { U + 8, 8, 1, PROVEN_ERR_CORRUPT, "two equal in a unique column" },
        { NULLS, 8, 10, PROVEN_ERR_CORRUPT, "NULL past the last row" },
        { N + 8, 8, 1, PROVEN_ERR_CORRUPT, "a NULL that holds something" },
        { LENS, 4, 1, PROVEN_ERR_CORRUPT, "a shorter text" },
        { LENS, 4, 0x7fffffff, PROVEN_ERR_CORRUPT, "a text longer than the file" },
        { TEXT, 1, 0xff, PROVEN_ERR_CORRUPT, "a text that is none" },
        { TEXT, 1, 0, PROVEN_ERR_CORRUPT, "U+0000 in a text" },
        { BOOLS, 1, 2, PROVEN_ERR_CORRUPT, "a bool of 2" },
        { DBL, 8, 0x7ff8000000000000u, PROVEN_ERR_CORRUPT, "a NaN" },
        { DBL, 8, 0x7ff0000000000000u, PROVEN_OK, "infinity" },
        { CRC + 4, 4, 0, PROVEN_ERR_CORRUPT, "no end" },
        { CRC + 8, 8, 1, PROVEN_ERR_CORRUPT, "another file length" },
    };
    new_disk();
    proven_tdb_t *db;
    const proven_tdb_options_t o = { .flags = PROVEN_TDB_OPEN_CREATE };
    OK(open_disk(&o, NULL, &db));
    OK(proven_tdb_run(db, three_rows, NULL, PROVEN_TDB_WRITE));
    OK(proven_tdb_checkpoint(db));
    OK(proven_tdb_close(db));
    unsigned char *was = copy_of(disk_file("db.tdb"));
    TRUE(disk_file("db.tdb")->n == END);
    for (size_t i = 0; i < sizeof F / sizeof *F; ++i) {
        set_file("db.tdb", was, END);
        unsigned char *p = disk_file("db.tdb")->now;
        for (size_t k = 0; k < F[i].n; ++k) p[F[i].at + k] = (unsigned char)(F[i].v >> 8 * k);
        make_right(p, END);
        g_most = 0;
        const proven_err_t e = open_disk(NULL, NULL, &db);
        if (e != F[i].e) printf("[PROVEN][TEST][INFO] %s: %s\n", F[i].what, proven_err_name(e));
        TRUE(e == F[i].e);
        TRUE(g_most < 1u << 20); /* no length in the file is an amount of memory by itself */
        if (PROVEN_IS_OK(e)) OK(proven_tdb_close(db));
        TRUE(g_live == 0);
    }
    free(was);
}

/* Bytes changed and every checksum made right again: whatever it says, it is read without harm. */
static void right_checksums(void) {
    enum { BEFORE = 12, AFTER = 10 };
    made_t m = make(false, BEFORE, AFTER);
    unsigned opened = 0, refused = 0;
    const proven_u32 seed = proven_crc32((proven_mem_view_t){ m.tdl + 24, 16 });
    for (unsigned k = 0; k < 6000; ++k) {
        put_back(&m);
        unsigned char *p;
        if (k & 1) {
            p = disk_file("db.tdl")->now;
            const unsigned f = below(AFTER);
            const size_t at = m.end[f], n = m.end[f + 1] - at - 4;
            for (unsigned c = 1 + below(3); c; --c) p[at + 16 + below((unsigned)n - 16)] = (unsigned char)(below(2) ? rnd() : below(3));
            proven_store_u32_le(p + at + n, proven_crc32_update(seed, (proven_mem_view_t){ p + at, n }));
        } else {
            p = disk_file("db.tdb")->now;
            const bool head = below(8) == 0;
            for (unsigned c = 1 + below(3); c; --c) {
                const size_t i = head ? 32 + below(20) : 56 + below((unsigned)(m.ntdb - 56 - 16));
                p[i] = (unsigned char)(below(2) ? rnd() : below(3));
            }
            make_right(p, m.ntdb);
        }
        proven_tdb_t *db;
        const proven_err_t e = open_disk(NULL, NULL, &db);
        if (PROVEN_IS_OK(e)) {
            (void)digest_of(db);
            work_t w = { .number = 1 };
            (void)proven_tdb_run(db, work, &w, PROVEN_TDB_WRITE);
            OK(proven_tdb_close(db));
            ++opened;
        } else {
            TRUE(e == PROVEN_ERR_CORRUPT || e == PROVEN_ERR_NOMEM);
            ++refused;
        }
        TRUE(g_live == 0);
    }
    printf("[PROVEN][TEST][INFO] contents changed under right checksums: %u opened, %u refused\n", opened, refused);
    TRUE(opened > 200 && refused > 200);
    unmake(&m);
}

/* ---- by hand, on the system's files --------------------------------------------------------- */

static char g_dir[64];
static const char *g_self;
static proven_u8str_view_t in_dir(const char *name) {
    static char s[4][128];
    static int  k;
    k = (k + 1) & 3;
    snprintf(s[k], sizeof s[k], "%s/%s", g_dir, name);
    return sv(s[k]);
}
static void clear_dir(void) {
    proven_result_dir_t d;
    char names[64][64];
    int n = 0;
    d = proven_fs_dir_open(g_heap, sv(g_dir));
    if (PROVEN_IS_OK(d.err)) {
        proven_fs_dir_entry_t f;
        while (n < 64 && PROVEN_IS_OK(proven_fs_dir_next(&d.value, &f))) snprintf(names[n++], 64, "%.*s", (int)f.name.size, (const char *)f.name.ptr);
        proven_fs_dir_close(&d.value);
    }
    for (int i = 0; i < n; ++i) (void)proven_fs_remove(g_heap, in_dir(names[i]));
}

static proven_err_t count_up(proven_tdb_txn_t *t, void *ctx) {
    proven_u32 v;
    (void)ctx;
    proven_err_t e = proven_tdb_app_version(t, &v);
    if (PROVEN_IS_OK(e) && v == 0) {
        proven_u32 id;
        const proven_tdb_column_t c = { PROVEN_LIT("n"), PROVEN_TDB_I64, PROVEN_TDB_UNIQUE };
        e = proven_tdb_create_table(t, PROVEN_LIT("t"), &c, 1, &id);
    }
    const proven_tdb_value_t x = proven_tdb_i64((proven_i64)v + 1);
    if (PROVEN_IS_OK(e)) e = proven_tdb_insert(t, 1, &x, 1, NULL);
    return PROVEN_IS_OK(e) ? proven_tdb_set_app_version(t, v + 1) : e;
}
static proven_err_t count_is(proven_tdb_txn_t *t, void *ctx) {
    proven_u32 v;
    proven_u64 n = 0;
    OK(proven_tdb_app_version(t, &v));
    if (v) OK(proven_tdb_count(t, 1, NULL, 0, &n));
    TRUE(n == v); /* each transaction whole */
    *(proven_u32 *)ctx = v;
    return PROVEN_OK;
}

/* The child: commits, and says each number once it was answered PROVEN_OK. */
static int child(const char *mode, const char *path) {
    const proven_tdb_options_t o = { .flags = PROVEN_TDB_OPEN_CREATE, .checkpoint_bytes = 3000,
                                     .durability = !strcmp(mode, "relaxed") ? PROVEN_TDB_RELAXED : PROVEN_TDB_FULL };
    proven_tdb_t *db;
    const proven_err_t e = proven_tdb_open(g_heap, sv(path), &o, NULL, &db);
    if (!strcmp(mode, "busy")) {
        if (PROVEN_IS_OK(e)) (void)proven_tdb_close(db);
        return e == PROVEN_ERR_BUSY ? 7 : PROVEN_IS_OK(e) ? 8 : 9;
    }
    if (!PROVEN_IS_OK(e)) {
        printf("%s\n", proven_err_name(e));
        return 9;
    }
    if (!strcmp(mode, "check")) { /* by hand, after a machine was really stopped */
        proven_u32 v;
        (void)proven_tdb_run(db, count_is, &v, PROVEN_TDB_READ);
        printf("%u\n", v);
        return PROVEN_IS_OK(proven_tdb_close(db)) ? 0 : 9;
    }
    for (;;) {
        if (!PROVEN_IS_OK(proven_tdb_run(db, count_up, NULL, PROVEN_TDB_WRITE))) return 10;
        proven_u32 v;
        (void)proven_tdb_run(db, count_is, &v, PROVEN_TDB_READ);
        printf("%u\n", v);
        fflush(stdout);
    }
}

static void killed(const char *mode, unsigned rounds) {
    clear_dir();
    proven_u32 said = 0, most_more = 0;
    for (unsigned r = 0; r < rounds; ++r) {
        char path[128];
        snprintf(path, sizeof path, "%s/killed", g_dir);
        const char *argv[] = { g_self, "--child", mode, path, NULL };
        const proven_proc_spec_t spec = { .argv = argv, .out = PROVEN_PROC_STDIO_PIPE };
        proven_proc_t *p;
        OK(proven_proc_spawn(g_heap, &spec, &p));
        char text[4096], line[32];
        size_t n = 0;
        const proven_u32 until = said + 1 + below(60);
        bool ended = false;
        /* A disk may take seconds for one sync: then it is killed after two, wherever it is. */
        const proven_time_t late = proven_proc_deadline_in(2000);
        while (!ended) {
            proven_size_t got = 0;
            const proven_err_t e = proven_proc_read(p, (proven_mem_mut_t){ (proven_byte_t *)text, sizeof text }, &got, (proven_mem_mut_t){ 0 }, NULL, late);
            if (e == PROVEN_ERR_EOF) break;
            if (e == PROVEN_ERR_TIMEOUT) got = 0;
            else OK(e);
            for (size_t i = 0; i < got; ++i) {
                if (text[i] != '\n') {
                    if (text[i] != '\r' && n < sizeof line - 1) line[n++] = text[i];
                    continue;
                }
                line[n] = 0;
                n = 0;
                said = (proven_u32)strtoul(line, NULL, 10); /* a whole line: it had been answered */
            }
            if ((said >= until || e == PROVEN_ERR_TIMEOUT) && !ended) {
                OK(proven_proc_kill(p));
                ended = true; /* what the pipe still holds is only more answers: read it too */
                while (PROVEN_IS_OK(proven_proc_read(p, (proven_mem_mut_t){ (proven_byte_t *)text, sizeof text }, &got, (proven_mem_mut_t){ 0 }, NULL, proven_proc_deadline_in(60000))) && got)
                    for (size_t i = 0; i < got; ++i) {
                        if (text[i] != '\n') {
                            if (text[i] != '\r' && n < sizeof line - 1) line[n++] = text[i];
                            continue;
                        }
                        line[n] = 0;
                        n = 0;
                        said = (proven_u32)strtoul(line, NULL, 10);
                    }
            }
        }
        TRUE(ended);
        proven_proc_status_t st;
        OK(proven_proc_wait(p, proven_proc_deadline_in(60000), &st));
        (void)proven_proc_close(p);
        proven_tdb_t *db;
        const proven_tdb_options_t o = { .flags = PROVEN_TDB_OPEN_CREATE };
        OK(proven_tdb_open(g_heap, sv(path), &o, NULL, &db));
        proven_u32 v;
        OK(proven_tdb_run(db, count_is, &v, PROVEN_TDB_READ));
        TRUE(v >= said && v <= said + 1);
        most_more += v - said;
        said = v;
        OK(proven_tdb_close(db));
    }
    printf("[PROVEN][TEST][INFO] killed %u times (%s): %u transactions kept, %u of them unanswered\n", rounds, mode, said, most_more);
}

static int run_child(const char *mode, const char *path) {
    const char *argv[] = { g_self, "--child", mode, path, NULL };
    const proven_proc_spec_t spec = { .argv = argv };
    proven_proc_t *p;
    proven_proc_status_t st;
    OK(proven_proc_spawn(g_heap, &spec, &p));
    OK(proven_proc_wait(p, proven_proc_deadline_in(120000), &st));
    (void)proven_proc_close(p);
    return st.how == PROVEN_PROC_EXITED ? st.code : -1;
}

typedef struct { proven_u8str_view_t path; proven_err_t got; } back_t;
static proven_err_t back_up(proven_tdb_txn_t *t, void *ctx) {
    back_t *b = ctx;
    return b->got = proven_tdb_backup(t, b->path);
}
static proven_err_t big(proven_tdb_txn_t *t, void *ctx) {
    static char s[3000];
    memset(s, 'x', sizeof s);
    proven_u32 id;
    const proven_tdb_column_t c = { PROVEN_LIT("s"), PROVEN_TDB_TEXT, PROVEN_TDB_NULLABLE };
    OK(proven_tdb_create_table(t, PROVEN_LIT("big"), &c, 1, &id));
    const proven_tdb_value_t v = proven_tdb_text((proven_u8str_view_t){ (const proven_byte_t *)s, sizeof s });
    proven_u64 n;
    OK(proven_tdb_insert(t, id, &v, 1, NULL));
    IS(proven_tdb_insert(t, id, &v, 1, NULL), PROVEN_ERR_LIMIT); /* two do not fit into 4,000 bytes */
    IS(proven_tdb_add_column(t, id, &(proven_tdb_column_t){ PROVEN_LIT("more"), PROVEN_TDB_TEXT, 0 }, v), PROVEN_ERR_LIMIT);
    OK(proven_tdb_insert(t, id, NULL, 0, NULL));                 /* and the transaction goes on */
    OK(proven_tdb_count(t, id, NULL, 0, &n));
    TRUE(n == 2);
    *(proven_u32 *)ctx = id;
    return PROVEN_OK;
}

static void by_hand(void) {
    clear_dir();
    proven_tdb_t *db, *two;
    proven_tdb_open_info_t info;
    proven_tdb_status_t s;
    proven_u32 v;
    char name[128];
    snprintf(name, sizeof name, "%s/db", g_dir);
    const proven_u8str_view_t path = sv(name);
    proven_tdb_options_t o = { 0 };
    IS(proven_tdb_open(counting(), path, NULL, NULL, &db), PROVEN_ERR_NOT_FOUND);
    TRUE(db == NULL);
    IS(proven_fs_stat(g_heap, in_dir("db.lck"), &(proven_fs_stat_t){ 0 }), PROVEN_ERR_NOT_FOUND);
    IS(proven_tdb_open(counting(), sv(""), &o, NULL, &db), PROVEN_ERR_INVALID_ARG);
    IS(proven_tdb_open(counting(), in_dir(""), &o, NULL, &db), PROVEN_ERR_INVALID_ARG);
    IS(proven_tdb_open(counting(), path, NULL, NULL, NULL), PROVEN_ERR_INVALID_ARG);
    o.flags = 0x80;
    IS(proven_tdb_open(counting(), path, &o, NULL, &db), PROVEN_ERR_INVALID_ARG);
    o.flags = PROVEN_TDB_OPEN_CREATE;
    IS(proven_tdb_open(counting(), in_dir("no/db"), &o, NULL, &db), PROVEN_ERR_NOT_FOUND);
    OK(proven_tdb_open(counting(), path, &o, &info, &db));
    TRUE(info.created && info.replayed == 0);
    for (int i = 0; i < 5; ++i) OK(proven_tdb_run(db, count_up, NULL, PROVEN_TDB_WRITE));
    OK(proven_tdb_status(db, &s));
    TRUE(s.in_files && s.kept == 5 && s.durability == PROVEN_TDB_FULL && s.log_bytes > TDB_LOG_HEAD && PROVEN_IS_OK(s.failure));
    /* A share with inherited ACLs gives a new file a wider mode than was asked for: ask it first. */
    bool kept = false, tdb = false, tdl = false;
    const proven_result_file_t probe = proven_fs_open(g_heap, in_dir("probe"), (proven_fs_mode_t)(PROVEN_FS_WRITE | PROVEN_FS_CREATE_NEW | PROVEN_FS_OWNER_ONLY));
    OK(probe.err);
    OK(proven_fs_is_owner_only(probe.value, &kept));
    OK(proven_fs_close(probe.value));
    OK(proven_fs_path_is_owner_only(g_heap, in_dir("db.tdb"), &tdb));
    OK(proven_fs_path_is_owner_only(g_heap, in_dir("db.tdl"), &tdl));
    if (!kept) PROVEN_TEST_INFO("SKIP: this file system does not keep an owner-only mode.");
    TRUE(tdb == kept && tdl == kept);

    /* Opened twice, here and by another process; and a refused one takes nothing from the first. */
    char other_name[128];
    snprintf(other_name, sizeof other_name, "%s/./db", g_dir);
    for (int i = 0; i < 2; ++i) {
        IS(proven_tdb_open(counting(), path, &o, NULL, &two), PROVEN_ERR_BUSY);
        IS(proven_tdb_open(counting(), sv(other_name), &o, NULL, &two), PROVEN_ERR_BUSY);
        TRUE(run_child("busy", name) == 7);
    }

    OK(proven_tdb_close(db));
    TRUE(run_child("busy", name) == 8);

    /* Leftovers of a checkpoint go; other names stay. */
    OK(proven_fs_write_file(g_heap, in_dir("db.tdb.0123456789abcdef.tmp"), (proven_mem_view_t){ (const proven_byte_t *)"x", 1 }));
    OK(proven_fs_write_file(g_heap, in_dir("db.tdl.0123456789abcdeg.tmp"), (proven_mem_view_t){ (const proven_byte_t *)"x", 1 }));
    OK(proven_tdb_open(counting(), path, NULL, &info, &db));
    TRUE(!info.created && info.replayed == 5 && info.removed_temps == 1 && info.truncated_bytes == 0);
    OK(proven_fs_stat(g_heap, in_dir("db.tdl.0123456789abcdeg.tmp"), &(proven_fs_stat_t){ 0 }));

    /* Checkpoints, durability, a transaction that is too large. */
    OK(proven_tdb_checkpoint(db));
    OK(proven_tdb_status(db, &s));
    TRUE(s.log_bytes == TDB_LOG_HEAD && s.kept == 5);
    OK(proven_tdb_set_durability(db, PROVEN_TDB_RELAXED));
    OK(proven_tdb_run(db, count_up, NULL, PROVEN_TDB_WRITE));
    OK(proven_tdb_close(db));
    o.max_txn_bytes = 4000;
    OK(proven_tdb_open(counting(), path, &o, &info, &db));
    OK(proven_tdb_status(db, &s));
    TRUE(s.durability == PROVEN_TDB_RELAXED && info.replayed == 1 && s.kept == 6);
    OK(proven_tdb_run(db, big, &v, PROVEN_TDB_WRITE));

    /* A backup is a database of its own. */
    back_t b = { .path = in_dir("copy") };
    IS(proven_tdb_run(db, back_up, &b, PROVEN_TDB_WRITE), PROVEN_ERR_INVALID_STATE);
    OK(proven_tdb_run(db, back_up, &b, PROVEN_TDB_READ));
    IS(proven_tdb_run(db, back_up, &b, PROVEN_TDB_READ), PROVEN_ERR_EXISTS);
    b.path = path;
    IS(proven_tdb_run(db, back_up, &b, PROVEN_TDB_READ), PROVEN_ERR_EXISTS);
    const proven_u64 then = digest_of(db);
    OK(proven_tdb_run(db, count_up, NULL, PROVEN_TDB_WRITE));
    OK(proven_tdb_open(counting(), in_dir("copy"), NULL, &info, &two));
    TRUE(digest_of(two) == then && !info.created);
    OK(proven_tdb_run(two, count_up, NULL, PROVEN_TDB_WRITE));
    OK(proven_tdb_close(two));
    OK(proven_tdb_open(counting(), in_dir("copy"), NULL, &info, &two));
    TRUE(info.replayed == 1);
    OK(proven_tdb_run(two, count_is, &v, PROVEN_TDB_READ));
    TRUE(v == 7);
    OK(proven_tdb_close(two));
    /* Put back beside the old log it is refused; alone it is taken. */
    OK(proven_tdb_run(db, back_up, &(back_t){ .path = in_dir("again") }, PROVEN_TDB_READ));
    OK(proven_tdb_close(db));
    OK(proven_fs_rename(g_heap, in_dir("again.tdb"), in_dir("db.tdb")));
    IS(proven_tdb_open(counting(), path, NULL, NULL, &db), PROVEN_ERR_CORRUPT);
    OK(proven_fs_remove(g_heap, in_dir("db.tdl")));
    OK(proven_tdb_open(counting(), path, NULL, NULL, &db));
    OK(proven_tdb_run(db, count_is, &v, PROVEN_TDB_READ));
    TRUE(v == 7);
    OK(proven_tdb_close(db));

    /* From memory to a file. */
    OK(proven_tdb_open_memory(counting(), NULL, &db));
    OK(proven_tdb_run(db, count_up, NULL, PROVEN_TDB_WRITE));
    OK(proven_tdb_checkpoint(db));
    OK(proven_tdb_run(db, back_up, &(back_t){ .path = in_dir("mem") }, PROVEN_TDB_READ));
    OK(proven_tdb_close(db));
    OK(proven_tdb_open(counting(), in_dir("mem"), NULL, NULL, &db));
    OK(proven_tdb_run(db, count_is, &v, PROVEN_TDB_READ));
    TRUE(v == 1);
    OK(proven_tdb_close(db));

    /* Some other file. */
    OK(proven_fs_write_file(g_heap, in_dir("txt.tdb"), ((proven_mem_view_t){ (const proven_byte_t *)"hello, world", 12 })));
    IS(proven_tdb_open(counting(), in_dir("txt"), &o, NULL, &db), PROVEN_ERR_INVALID_FORMAT);
    TRUE(g_live == 0);
    clear_dir();
}

/* Threads that open one database over and over: one at a time has it, and the others hear BUSY. */
static atomic_int g_inside, g_got, g_busy, g_wrong;
static void opener(void *ctx) {
    const proven_u8str_view_t *path = ctx;
    const proven_time_t late = proven_proc_deadline_in(3000);
    for (int i = 0; i < 60 && proven_proc_deadline_in(0) < late; ++i) {
        proven_tdb_t *db;
        const proven_err_t e = proven_tdb_open(g_heap, *path, NULL, NULL, &db);
        if (e == PROVEN_ERR_BUSY) {
            atomic_fetch_add(&g_busy, 1);
            proven_thread_yield();
            continue;
        }
        if (!PROVEN_IS_OK(e) || atomic_fetch_add(&g_inside, 1) != 0) {
            atomic_fetch_add(&g_wrong, 1);
            return;
        }
        if (!PROVEN_IS_OK(proven_tdb_run(db, count_up, NULL, PROVEN_TDB_WRITE))) atomic_fetch_add(&g_wrong, 1);
        atomic_fetch_add(&g_got, 1);
        atomic_fetch_sub(&g_inside, 1);
        if (!PROVEN_IS_OK(proven_tdb_close(db))) atomic_fetch_add(&g_wrong, 1);
    }
}
static void many_openers(void) {
    clear_dir();
    char name[128];
    snprintf(name, sizeof name, "%s/shared", g_dir);
    proven_u8str_view_t path = sv(name);
    proven_tdb_t *db;
    const proven_tdb_options_t o = { .flags = PROVEN_TDB_OPEN_CREATE };
    OK(proven_tdb_open(g_heap, path, &o, NULL, &db));
    OK(proven_tdb_close(db));
    proven_thread_t t[4] = { 0 };
    for (int i = 0; i < 4; ++i) OK(proven_thread_create(&t[i], NULL, opener, &path));
    for (int i = 0; i < 4; ++i) OK(proven_thread_join(&t[i]));
    OK(proven_tdb_open(g_heap, path, NULL, NULL, &db));
    proven_u32 v;
    OK(proven_tdb_run(db, count_is, &v, PROVEN_TDB_READ));
    OK(proven_tdb_close(db));
    TRUE(atomic_load(&g_wrong) == 0 && v > 0 && v == (proven_u32)atomic_load(&g_got));
    printf("[PROVEN][TEST][INFO] four threads: opened %d times, busy %d times\n", atomic_load(&g_got), atomic_load(&g_busy));
}

int main(int argc, char **argv) {
    g_heap = proven_heap_allocator();
    if (argc == 4 && !strcmp(argv[1], "--child")) return child(argv[2], argv[3]);
    g_self = argv[0];
    PROVEN_TEST_SUITE("the files of proven_db", "Whatever stops it, the next open finds the first k transactions, whole and in order, and none that was answered is missing.",
        "Inspect db/src/tdb_log.c (frames, recovery, checkpoints), db/src/tdb_snap.c (the .tdb) and db/src/tdb.c (opening). The random sequence is fixed.");

    PROVEN_TEST_SECTION("a disk that loses its power", "Random transactions, checkpoints and changes of durability; the power, the process or a call fails at any call.", "The bounds printed say how many transactions were found and how many had to be.");
    for (int i = 0; i < 900; ++i) a_life(14, i % 3 == 0);
    each_call();
    under_a_server(400);
    new_disk();
    printf("[PROVEN][TEST][INFO] %lu transactions; %lu power cuts, %lu ends of the process, %lu failed calls\n", g_done, g_cuts, g_kills, g_fails);
    printf("[PROVEN][TEST][INFO] %lu replayed, %lu logs cut, %lu whole ones past a gap, %lu answers unknown, %lu states after a checkpoint\n", g_replayed, g_truncated, g_dropped, g_unknown, g_checkpoints);
    printf("[PROVEN][TEST][INFO] %lu frames of several transactions, %lu times hidden\n", g_batches, g_hidden);
    TRUE(g_batches > 300 && g_hidden > 300);
    TRUE(g_cuts > 1000 && g_kills > 500 && g_fails > 100 && g_truncated > 100 && g_dropped > 10 && g_unknown > 50 && g_checkpoints > 500);

    PROVEN_TEST_SECTION("damage", "The log at every length, one bit of every byte, rubbish, the wrong files, contents changed under right checksums.", "Inspect recover_from and proven_tdb_internal_snap_read.");
    every_length(false);
    every_length(true);
    every_byte(false);
    every_byte(true);
    rubbish_after();
    each_field();
    right_checksums();
    new_disk();

    PROVEN_TEST_SECTION("the system's files", "Opening twice, leftovers, backups, limits; a process killed while it writes.", "Inspect db/src/tdb_file.c.");
    snprintf(g_dir, sizeof g_dir, "test_unit_tdb_file.d");
    const proven_err_t made = proven_fs_mkdir(g_heap, sv(g_dir));
    TRUE(PROVEN_IS_OK(made) || made == PROVEN_ERR_EXISTS);
    by_hand();
    many_openers();
    killed("full", 12);
    killed("relaxed", 12);
    clear_dir();
    (void)proven_fs_rmdir(g_heap, sv(g_dir));
    PROVEN_TEST_PASS("the files of proven_db keep what RFC-0074 promises.");
    return 0;
}
