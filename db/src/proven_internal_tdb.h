/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_INTERNAL_TDB_H
#define PROVEN_INTERNAL_TDB_H

/* proven_internal_tdb.h - what the files of proven_db share (RFC-0074).
 *
 * A row sits at a position; positions rise with row numbers. A deleted row keeps its position,
 * marked dead, until a commit closes the gaps. Every column is an array of 8-byte cells by
 * position; a TEXT or BLOB cell is a place in the column's byte heap, to which writes only append.
 *
 * Nothing here undoes itself on failure: an operation first reserves all the memory it needs
 * (which may fail and changes no table), then changes the tables (which cannot fail), leaving
 * undo records. Undoing takes them back in reverse and needs no memory. */

#include "proven/tdb.h"
#include "proven/fs.h"
#include <stdatomic.h>

#define TDB_MAX_ROWS 0xfffffffeu /* a position + 1 fits 32 bits, 0 left for "none" */

/* A block that grows; bytes past what is used are not looked at unless `zero` was asked for. */
typedef struct {
    proven_byte_t *p;
    proven_size_t  cap;
} proven_tdb_mem_t;

/* One hash index entry stands for one distinct value: its first row, the others linked. */
typedef struct {
    proven_u32 hash, head; /* head: position + 1; 0 is an empty entry */
} proven_tdb_entry_t;
typedef struct {
    proven_u32 next, prev; /* position + 1; 0 is none */
} proven_tdb_link_t;

typedef struct {
    proven_tdb_mem_t         name;
    proven_size_t     name_len;
    proven_tdb_kind_t kind;
    proven_u32        flags;
    proven_tdb_mem_t         cells; /* proven_u64: a bool, an integer, a double's bits, or offset | length << 32 */
    proven_tdb_mem_t         nulls; /* proven_u64 bitmap, only when nullable */
    proven_tdb_mem_t         heap;
    proven_size_t     heap_len;   /* at most 2^32 - 1 */
    proven_size_t     live_bytes; /* of the heap, those of cells of rows that are there */
    proven_tdb_mem_t         moved;  /* proven_u64 bitmap: the cells whose place in the heap does not rise with their positions;
                                      * the places of all others do. Only zeros while `nmoved` is 0, and then maybe short */
    proven_u32        nmoved;
    proven_tdb_entry_t      *entries;    /* only with PROVEN_TDB_HASH; a power of two, or none */
    proven_size_t     nentries, used;
    proven_tdb_mem_t         links;      /* proven_tdb_link_t by position; only when hashed and not unique */
} proven_tdb_col_t;

typedef struct {
    proven_tdb_mem_t     name;
    proven_size_t name_len;
    proven_u32    id;
    proven_u32    ncols;
    proven_tdb_mem_t     cols;    /* proven_tdb_col_t */
    proven_tdb_mem_t     row_ids; /* proven_u64, rising */
    proven_tdb_mem_t     dead;    /* proven_u64 bitmap */
    proven_u32    nrows;   /* positions in use */
    proven_u32    live;    /* rows that are there */
    proven_u64    next_row;
    bool          dropped; /* in this transaction; freed when it is kept */
} proven_tdb_table_t;

typedef enum { TDB_U_INSERT, TDB_U_DELETE, TDB_U_SET, TDB_U_CREATE, TDB_U_DROP, TDB_U_ADD_COLUMN, TDB_U_VERSION, TDB_U_NEXT } proven_tdb_undo_op_t;

typedef struct {
    proven_tdb_undo_op_t op;
    proven_u32    table, col, pos;
    proven_u64    cell; /* SET: the old cell. INSERT: the old next_row. VERSION, CREATE, NEXT: the old number */
    proven_size_t heap_len;
    bool          null, moved;
    proven_size_t frame_len; /* of the log frame, before this operation */
} proven_tdb_undo_t;

/* ---- files ---- */

/* The file calls the engine makes. A test puts a disk of its own here, one that can lose its power. */
typedef union {
    proven_file_t file;
    proven_size_t n;
} proven_tdb_handle_t;

typedef struct proven_tdb_lock {
    proven_file_t           file;
    unsigned long long      dev, ino;
    struct proven_tdb_lock *next; /* every lock this process holds */
} proven_tdb_lock_t;

typedef struct {
    proven_err_t (*open)(void *ctx, proven_allocator_t a, proven_u8str_view_t path, proven_fs_mode_t mode, proven_tdb_handle_t *out);
    proven_err_t (*close)(void *ctx, proven_tdb_handle_t h);
    proven_err_t (*size)(void *ctx, proven_tdb_handle_t h, proven_u64 *out);
    proven_err_t (*read)(void *ctx, proven_tdb_handle_t h, proven_u64 at, proven_mem_mut_t to);    /* all of it, or an error */
    proven_err_t (*write)(void *ctx, proven_tdb_handle_t h, proven_u64 at, proven_mem_view_t from); /* all of it, or an error */
    proven_err_t (*truncate)(void *ctx, proven_tdb_handle_t h, proven_u64 size);
    proven_err_t (*sync)(void *ctx, proven_tdb_handle_t h);
    proven_err_t (*rename)(void *ctx, proven_allocator_t a, proven_u8str_view_t from, proven_u8str_view_t to);
    proven_err_t (*remove)(void *ctx, proven_allocator_t a, proven_u8str_view_t path);
    proven_err_t (*sync_name)(void *ctx, proven_allocator_t a, proven_u8str_view_t path); /* that this name is this file */
    proven_err_t (*exists)(void *ctx, proven_allocator_t a, proven_u8str_view_t path);    /* PROVEN_OK, NOT_FOUND or an error */
    proven_u32 (*remove_temps)(void *ctx, proven_allocator_t a, proven_u8str_view_t path);
    proven_err_t (*lock)(void *ctx, proven_allocator_t a, proven_u8str_view_t path, proven_fs_mode_t mode, proven_tdb_lock_t *lock);
    void (*unlock)(void *ctx, proven_tdb_lock_t *lock);
} proven_tdb_io_t;

#define TDB_FRAME_HEAD ((proven_size_t)16)
#define TDB_LOG_HEAD 48u
#define TDB_MAX_FRAME ((proven_size_t)1 << 30)

/* One change as the log has it. */
typedef enum { TDB_R_INSERT = 1, TDB_R_DELETE, TDB_R_SET, TDB_R_CREATE_TABLE, TDB_R_DROP_TABLE, TDB_R_ADD_COLUMN, TDB_R_APP_VERSION, TDB_R_NEXT } proven_tdb_record_op_t;
typedef struct {
    proven_tdb_record_op_t     op;
    proven_u32                 table; /* APP_VERSION: the version */
    proven_u64                 row;   /* NEXT: the number */
    proven_u32                 column;
    proven_u8str_view_t        name;
    const proven_tdb_column_t *columns;
    proven_size_t              ncolumns;
    const proven_tdb_value_t  *values;
    proven_size_t              nvalues;
} proven_tdb_record_t;

struct proven_tdb_txn {
    proven_tdb_t *db;
    bool          active, write;
};

struct proven_tdb {
    proven_allocator_t alloc;
    proven_size_t      max_value;
    proven_byte_t      key[16];
    proven_tdb_mem_t          tables; /* proven_tdb_table_t *, by rising id */
    proven_size_t      ntables;
    proven_u32         next_table;
    proven_u32         app_version;
    proven_tdb_mem_t          undo; /* proven_tdb_undo_t */
    proven_size_t      nundo;
    proven_tdb_mem_t          hits; /* proven_u32 positions: a search's answer, reused */
    proven_size_t      nhits;
    proven_tdb_mem_t          stash; /* bytes of values that were borrowed from a heap about to move; proven_tdb_replace_text's texts */
    proven_tdb_txn_t   txn;
    _Atomic(const void *) owner; /* the server whose thread alone may use this, or NULL (tdb_server.c) */

    const proven_tdb_io_t *io; /* also of a database in memory: for backups */
    void                  *io_ctx;
    bool                   filed;    /* it has files, and changes are recorded */
    bool                   log_open, locked;
    bool                   relaxed;     /* what the .tdb says and the next log will be */
    bool                   log_relaxed; /* what this log is: the rule for its commits and its recovery */
    bool                   standalone;  /* the .tdb needs no log: a new database, or a backup */
    proven_u32             flags;
    proven_tdb_mem_t       path; /* without an ending */
    proven_size_t          path_len;
    proven_tdb_lock_t      lock;
    proven_tdb_handle_t    log;
    proven_byte_t          id[16];
    proven_u64             seq, log_base, log_end;
    proven_u64             checkpoint_bytes, checkpoint_next;
    proven_size_t          max_txn;
    proven_err_t           failure, checkpoint_err;
    proven_tdb_mem_t       frame; /* the transaction's log frame as it grows, its head left open */
    proven_size_t          frame_len, record_end;
    proven_size_t          txn_at;  /* where in the frame this transaction began: a server puts several in one */
    bool                   pending; /* a frame is being synced: the changes of `undo` are neither kept nor undone yet */
    proven_tdb_mem_t       chunk; /* the .tdb passes through it */
};

/* tdb_server.c: this is the thread of the server that has the database. */
[[nodiscard]] bool proven_tdb_internal_is_owner(const proven_tdb_t *db);
/* The calling thread may use the database: no server has it, or this is that server's thread. */
[[nodiscard]] static inline bool tdb_mine(const proven_tdb_t *db) {
    return !atomic_load_explicit(&db->owner, memory_order_acquire) || proven_tdb_internal_is_owner(db);
}
[[nodiscard]] static inline bool tdb_mode_ok(proven_tdb_mode_t m) { return m == PROVEN_TDB_READ || m == PROVEN_TDB_WRITE || m == PROVEN_TDB_READ_KEPT; }
[[nodiscard]] static inline bool tdb_live(const proven_tdb_txn_t *t) { return tdb_mine(t->db) && t->active; }

static inline proven_u64 *tdb_words(const proven_tdb_mem_t *m) { return (proven_u64 *)(void *)m->p; }
static inline proven_tdb_col_t *tdb_cols(const proven_tdb_table_t *t) { return (proven_tdb_col_t *)(void *)t->cols.p; }
static inline bool tdb_bit(const proven_tdb_mem_t *m, proven_u32 i) { return (tdb_words(m)[i >> 6] >> (i & 63)) & 1; }
static inline void tdb_bit_put(proven_tdb_mem_t *m, proven_u32 i, bool on) {
    const proven_u64 b = (proven_u64)1 << (i & 63);
    if (on) tdb_words(m)[i >> 6] |= b;
    else tdb_words(m)[i >> 6] &= ~b;
}
static inline bool tdb_is_bytes(proven_tdb_kind_t k) { return k == PROVEN_TDB_TEXT || k == PROVEN_TDB_BLOB; }
static inline bool tdb_is_null(const proven_tdb_col_t *c, proven_u32 pos) {
    return (c->flags & PROVEN_TDB_NULLABLE) && tdb_bit(&c->nulls, pos);
}
static inline proven_mem_view_t tdb_cell_bytes(const proven_tdb_col_t *c, proven_u32 pos) {
    const proven_u64 v = tdb_words(&c->cells)[pos];
    /* An empty heap has no address, and nothing may be added to a null pointer. */
    return (proven_mem_view_t){ .ptr = c->heap.p ? c->heap.p + (proven_u32)v : NULL, .size = (proven_size_t)(v >> 32) };
}
/* A number whose order is the kind's: BOOL and I64 as they are, a double's bits so that larger
 * doubles are larger integers, -0 and +0 one number. */
static inline proven_i64 tdb_order(proven_tdb_kind_t k, proven_u64 cell) {
    if (k != PROVEN_TDB_F64) return (proven_i64)cell;
    if (cell == 0x8000000000000000u) return 0;
    return (proven_i64)(cell >> 63 ? cell ^ 0x7fffffffffffffffu : cell);
}

/* tdb_store.c: memory, columns, indexes, undo */
[[nodiscard]] proven_err_t proven_tdb_internal_reserve(proven_tdb_t *db, proven_tdb_mem_t *m, proven_size_t need, bool zero);
void proven_tdb_internal_release(proven_tdb_t *db, proven_tdb_mem_t *m);
/* The cell a number, or the double or bool, is stored as; not for TEXT and BLOB. */
[[nodiscard]] proven_u64 proven_tdb_internal_number(const proven_tdb_value_t *v);
[[nodiscard]] proven_mem_view_t proven_tdb_internal_bytes(const proven_tdb_value_t *v);
[[nodiscard]] int proven_tdb_internal_compare(proven_mem_view_t a, proven_mem_view_t b);
/* The first row's position + 1 with that value, or 0. The column is hashed; the value is not NULL. */
[[nodiscard]] proven_u32 proven_tdb_internal_lookup(const proven_tdb_t *db, const proven_tdb_col_t *c, const proven_tdb_value_t *v);
void proven_tdb_internal_free_table(proven_tdb_t *db, proven_tdb_table_t *t);
void proven_tdb_internal_undo_to(proven_tdb_t *db, proven_size_t mark);
void proven_tdb_internal_commit(proven_tdb_t *db);
/* `back`: the tables as they were before the changes of the undo list, which then holds the changes; else
 * forth again. Needs no memory. In between nothing but reading may happen. */
void proven_tdb_internal_swap(proven_tdb_t *db, bool back);
[[nodiscard]] proven_tdb_table_t *proven_tdb_internal_table(const proven_tdb_t *db, proven_u32 id);
/* A row's position, or false. */
[[nodiscard]] bool proven_tdb_internal_position(const proven_tdb_table_t *t, proven_u64 row, proven_u32 *pos);

/* A table not yet among db->tables; its columns empty. */
[[nodiscard]] proven_err_t proven_tdb_internal_new_table(proven_tdb_t *db, proven_u32 id, proven_u8str_view_t name,
                                                         const proven_tdb_column_t *columns, proven_size_t n, proven_tdb_table_t **out);
[[nodiscard]] proven_err_t proven_tdb_internal_add_table(proven_tdb_t *db, proven_tdb_table_t *t);
[[nodiscard]] bool proven_tdb_internal_columns_ok(proven_u8str_view_t name, const proven_tdb_column_t *columns, proven_size_t n, proven_err_t *why);
[[nodiscard]] proven_err_t proven_tdb_internal_check_text(proven_mem_view_t b);
/* The next row of `table`, or with 0 the next table, gets the number `to`, above the one it would get. */
[[nodiscard]] proven_err_t proven_tdb_internal_next(proven_tdb_txn_t *x, proven_u32 table, proven_u64 to);
/* The index of a column whose `n` cells were written directly. EXISTS: two equal in a unique one. */
[[nodiscard]] proven_err_t proven_tdb_internal_build_index(proven_tdb_t *db, proven_tdb_col_t *c, proven_u32 n);

/* tdb_file.c: the system's files */
extern const proven_tdb_io_t proven_tdb_internal_io;
[[nodiscard]] bool proven_tdb_internal_is_temp(proven_u8str_view_t base, proven_u8str_view_t name);

/* tdb_snap.c: a file written under another name, then given its own */
typedef struct {
    proven_tdb_t       *db;
    proven_tdb_handle_t h;
    proven_tdb_mem_t    names; /* "path.tdb" and "path.tdb.<16 hex>.tmp" */
    proven_u8str_view_t name, temp;
    proven_size_t       fill;
    proven_u64          at;
    proven_u32          crc;
    proven_err_t        err;
    bool                open, there;
} proven_tdb_out_t;
[[nodiscard]] proven_err_t proven_tdb_internal_path(proven_tdb_t *db, proven_tdb_mem_t *m, proven_u8str_view_t base, const char *ending, proven_u8str_view_t *out);
void proven_tdb_internal_out_begin(proven_tdb_out_t *o, proven_tdb_t *db, proven_u8str_view_t base, const char *ending);
void proven_tdb_internal_out_bytes(proven_tdb_out_t *o, const void *p, proven_size_t n);
void proven_tdb_internal_out_seal(proven_tdb_out_t *o);                  /* written, synced, closed */
[[nodiscard]] proven_err_t proven_tdb_internal_out_end(proven_tdb_out_t *o); /* renamed, the name synced; the first error of all */
[[nodiscard]] proven_err_t proven_tdb_internal_snap_write(proven_tdb_t *db, proven_u8str_view_t base, const proven_byte_t id[16], bool standalone, bool relaxed);
[[nodiscard]] proven_err_t proven_tdb_internal_snap_read(proven_tdb_t *db);

/* tdb_log.c */
[[nodiscard]] proven_err_t proven_tdb_internal_record(proven_tdb_t *db, const proven_tdb_record_t *r); /* before the change */
[[nodiscard]] proven_err_t proven_tdb_internal_log_write(proven_tdb_t *db); /* the frame, not synced */
void proven_tdb_internal_log_kept(proven_tdb_t *db);                        /* and now it is as safe as it gets */
[[nodiscard]] proven_err_t proven_tdb_internal_recover(proven_tdb_t *db, proven_tdb_open_info_t *info);
[[nodiscard]] proven_err_t proven_tdb_internal_checkpoint(proven_tdb_t *db, bool force);

/* tdb.c: the parts of a transaction. A step is one function's changes, undone if it fails; several may
 * follow one another before they are settled together: kept, or with an error all undone. */
[[nodiscard]] proven_err_t proven_tdb_internal_step(proven_tdb_t *db, proven_tdb_fn_t fn, void *ctx);
[[nodiscard]] proven_err_t proven_tdb_internal_look(proven_tdb_t *db, proven_tdb_fn_t fn, void *ctx);
[[nodiscard]] proven_err_t proven_tdb_internal_settle(proven_tdb_t *db, proven_err_t written);
/* open with other file calls */
[[nodiscard]] proven_err_t proven_tdb_internal_open(proven_allocator_t alloc, const proven_tdb_io_t *io, void *io_ctx, proven_u8str_view_t path,
                                                    const proven_tdb_options_t *options, proven_tdb_open_info_t *info, proven_tdb_t **out);

/* tdb_query.c: the positions that meet the conditions, rising, into db->hits */
[[nodiscard]] proven_err_t proven_tdb_internal_select(proven_tdb_t *db, const proven_tdb_table_t *t, const proven_tdb_cond_t *conds,
                                                      proven_size_t n);
/* db->hits by the length and then the bytes of their cells in `c`, the least first or the greatest. */
[[nodiscard]] proven_err_t proven_tdb_internal_hits_by_length(proven_tdb_t *db, const proven_tdb_col_t *c, bool greatest_first);

#endif /* PROVEN_INTERNAL_TDB_H */
