/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_TDB_H
#define PROVEN_TDB_H

/**
 * @file tdb.h
 * @brief Small typed tables held in memory, kept in files, changed only by transactions (RFC-0074).
 *
 * For the tables a program keeps about its own work: accounts, settings, permits, a queue of
 * jobs, a cache. Tens to hundreds of thousands of rows, all of them in memory. No SQL: a table
 * has typed columns, a row has a number, and a search is a list of conditions that must all hold.
 *
 * - **A transaction is a function.** proven_tdb_run calls it; PROVEN_OK keeps everything it
 *   did, any other answer undoes everything. There is no transaction to leave open.
 * - **An operation is whole.** One that fails (no memory, a value of the wrong kind, a second
 *   equal value in a unique column) changes nothing, and the transaction goes on.
 * - **A row's number is never used again** once its transaction is kept, also after the row is
 *   deleted. Numbers start at 1; 0 is no row. A new row's number is above every kept one, so
 *   the order of numbers is the order of insertion.
 * - **One thread at a time.** The database has no lock. Threads that share one hold a lock of
 *   their own around proven_tdb_run, or give it to a server (tdb_server.h), which runs their
 *   transactions on a thread of its own.
 *
 * - **What was kept stays.** proven_tdb_open keeps the tables in files. A transaction is written to
 *   a log, and in PROVEN_TDB_FULL is on the disk before proven_tdb_run gives PROVEN_OK. After a
 *   crash or a power cut the next open finds the transactions kept so far, in order, each whole; the
 *   one under way at that moment is there or not. A file that cannot give that is PROVEN_ERR_CORRUPT
 *   and is left as it was. The promise ends where the disk's does: a drive that reports a write
 *   as done and loses it is not covered, nor, on macOS, is a drive's own cache (fsync does not empty
 *   it there). The checksums find accidents, not somebody's changes.
 *
 * A database of the path "dir/name" is three files: name.tdb (all tables as of a checkpoint), name.tdl
 * (the log since) and name.lck (held while it is open; leave it there). Copy them only while the
 * database is closed, .tdb and .tdl together; while it is open, use proven_tdb_backup.
 *
 * Errors every function may give, not repeated below: PROVEN_ERR_INVALID_ARG for a null
 * pointer, a column number past the last or a value of another kind than the column's;
 * PROVEN_ERR_INVALID_STATE for a transaction handle used after its function returned, a
 * change asked of a PROVEN_TDB_READ transaction, or a database that a server has; PROVEN_ERR_NOT_FOUND for a table or row that is
 * not there; PROVEN_ERR_NOMEM.
 */

#include "proven/types.h"
#include "proven/error.h"
#include "proven/memory.h"
#include "proven/allocator.h"
#include "proven/u8str.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief The most columns of a table, and the most conditions of one search. */
#define PROVEN_TDB_MAX_COLUMNS 256u
#define PROVEN_TDB_MAX_CONDS   16u

typedef struct proven_tdb     proven_tdb_t;
typedef struct proven_tdb_txn proven_tdb_txn_t;

/* ---- values -------------------------------------------------------------------------------- */

typedef enum {
    PROVEN_TDB_NULL = 0, /**< no value; a column cannot be of this kind */
    PROVEN_TDB_BOOL = 1,
    PROVEN_TDB_I64  = 2,
    PROVEN_TDB_F64  = 3, /**< NaN is refused; -0 is kept and equals +0 */
    PROVEN_TDB_TEXT = 4, /**< well-formed UTF-8 without U+0000 (else INVALID_ENCODING); compared byte by byte */
    PROVEN_TDB_BLOB = 5  /**< any bytes, compared as unsigned bytes */
} proven_tdb_kind_t;

typedef struct {
    proven_tdb_kind_t kind;
    union {
        bool                boolean;
        proven_i64          i64;
        double              f64;
        proven_u8str_view_t text;
        proven_mem_view_t   blob;
    } as;
} proven_tdb_value_t;

[[nodiscard]] static inline proven_tdb_value_t proven_tdb_null(void) {
    return (proven_tdb_value_t){ .kind = PROVEN_TDB_NULL };
}
[[nodiscard]] static inline proven_tdb_value_t proven_tdb_bool(bool v) {
    return (proven_tdb_value_t){ .kind = PROVEN_TDB_BOOL, .as = { .boolean = v } };
}
[[nodiscard]] static inline proven_tdb_value_t proven_tdb_i64(proven_i64 v) {
    return (proven_tdb_value_t){ .kind = PROVEN_TDB_I64, .as = { .i64 = v } };
}
[[nodiscard]] static inline proven_tdb_value_t proven_tdb_f64(double v) {
    return (proven_tdb_value_t){ .kind = PROVEN_TDB_F64, .as = { .f64 = v } };
}
[[nodiscard]] static inline proven_tdb_value_t proven_tdb_text(proven_u8str_view_t v) {
    return (proven_tdb_value_t){ .kind = PROVEN_TDB_TEXT, .as = { .text = v } };
}
[[nodiscard]] static inline proven_tdb_value_t proven_tdb_blob(proven_mem_view_t v) {
    return (proven_tdb_value_t){ .kind = PROVEN_TDB_BLOB, .as = { .blob = v } };
}

/* ---- the database -------------------------------------------------------------------------- */

typedef enum {
    /** A kept transaction is on the disk (one sync each; a server, tdb_server.h, may share one among several). */
    PROVEN_TDB_FULL = 0,
    /** A kept transaction is with the operating system: the end of the process does not lose it, the end
     *  of the system may lose the last ones since a checkpoint. What is left is still whole and in order. */
    PROVEN_TDB_RELAXED = 1
} proven_tdb_durability_t;

/** Make the database when neither of its files is there. */
#define PROVEN_TDB_OPEN_CREATE             1u
/** Open a log that is damaged in the middle by cutting it there, giving up what follows. Without this
 *  it is PROVEN_ERR_CORRUPT. proven_tdb_open_info_t says how much was cut. Copy the files first. */
#define PROVEN_TDB_OPEN_TRUNCATE_AT_DAMAGE 2u
/** New files get the usual permissions instead of the owner's alone. */
#define PROVEN_TDB_OPEN_NOT_PRIVATE        4u

typedef struct {
    /** The longest TEXT or BLOB a write may store; 0 is 16 MiB. A longer one is PROVEN_ERR_LIMIT. */
    proven_size_t max_value_bytes;

    /* The rest is for proven_tdb_open alone. */
    proven_u32               flags;            /**< PROVEN_TDB_OPEN_*; 0 opens what is there */
    proven_tdb_durability_t  durability;       /**< of a new database; one that is there keeps its own */
    proven_size_t            max_txn_bytes;    /**< the most one transaction may log; 0 is 64 MiB, at most 1 GiB.
                                                    The operation that would pass it is PROVEN_ERR_LIMIT */
    proven_u64               checkpoint_bytes; /**< a log longer than this is folded into the .tdb; 0 is 64 MiB */
} proven_tdb_options_t;

/**
 * @brief An empty database in memory.
 * @param alloc   Every byte the database holds comes from it, until proven_tdb_close.
 * @param options NULL for the defaults.
 * @return PROVEN_ERR_IO when the system gives no random bytes (the hash indexes' secret).
 */
[[nodiscard]] proven_err_t proven_tdb_open_memory(proven_allocator_t alloc, const proven_tdb_options_t *options,
                                                  proven_tdb_t **out);

/** @brief What opening found and did. A server writes it to its own log. */
typedef struct {
    bool       created;
    proven_u64 replayed;        /**< writes taken from the log: transactions, those a server kept with one sync as one */
    proven_u64 truncated_bytes; /**< cut from the log's end: one write that did not finish, in most cases */
    proven_u64 dropped;         /**< whole writes, counted as above, among those bytes, past a gap (PROVEN_TDB_RELAXED, or
                                     PROVEN_TDB_OPEN_TRUNCATE_AT_DAMAGE) */
    proven_u32 removed_temps;   /**< unfinished files of a checkpoint, removed */
} proven_tdb_open_info_t;

/**
 * @brief Open the database at `path`, a path without an ending: "data/accounts" is data/accounts.tdb,
 *        .tdl and .lck.
 * @param alloc   As proven_tdb_open_memory's.
 * @param options NULL for the defaults.
 * @param info    May be NULL.
 * @return PROVEN_ERR_NOT_FOUND when it is not there and PROVEN_TDB_OPEN_CREATE is not given;
 *         PROVEN_ERR_BUSY when it is open already, in this process or another; PROVEN_ERR_CORRUPT when a
 *         file is damaged, one of the two is gone, or they do not belong together - nothing was changed;
 *         PROVEN_ERR_INVALID_FORMAT when the .tdb is some other kind of file; PROVEN_ERR_UNSUPPORTED when a
 *         later version wrote it; PROVEN_ERR_PERMISSION, PROVEN_ERR_NO_SPACE or PROVEN_ERR_IO from the
 *         file system.
 */
[[nodiscard]] proven_err_t proven_tdb_open(proven_allocator_t alloc, proven_u8str_view_t path, const proven_tdb_options_t *options,
                                           proven_tdb_open_info_t *info, proven_tdb_t **out);

/**
 * @brief Free the database and let go of its files. NULL is PROVEN_OK. Inside its own transaction:
 *        INVALID_STATE, and nothing is freed. Any other error is the last sync's of a
 *        PROVEN_TDB_RELAXED log: the database is freed all the same.
 */
[[nodiscard]] proven_err_t proven_tdb_close(proven_tdb_t *db);

typedef enum {
    PROVEN_TDB_READ = 0,
    PROVEN_TDB_WRITE = 1,
    /** A PROVEN_TDB_READ that sees what is kept by now. Given to a server (tdb_server.h) it does not wait for the
     *  transactions handed in before it, nor for the disk; without one it is a PROVEN_TDB_READ. */
    PROVEN_TDB_READ_KEPT = 2
} proven_tdb_mode_t;

/** @brief The work of one transaction. PROVEN_OK keeps it; any other code undoes it all. */
typedef proven_err_t (*proven_tdb_fn_t)(proven_tdb_txn_t *t, void *ctx);

/**
 * @brief Run `fn` as one transaction and give back its answer.
 *
 * INVALID_STATE when called from inside a transaction of the same database. Undoing needs no
 * memory and cannot fail.
 *
 * A database in files writes the transaction to its log after `fn` gave PROVEN_OK. If that fails
 * the answer is PROVEN_ERR_IO, the tables are as before, and proven_tdb_status gives the reason. It is
 * then NOT KNOWN whether the transaction will be there at the next open: some of it had been written. From then on
 * PROVEN_TDB_WRITE is INVALID_STATE and `fn` is not called; reading and proven_tdb_backup go on.
 * Close and open again. A request that will be repeated should leave a mark of its own in a table,
 * to be looked for first.
 */
[[nodiscard]] proven_err_t proven_tdb_run(proven_tdb_t *db, proven_tdb_fn_t fn, void *ctx, proven_tdb_mode_t mode);

/* ---- files --------------------------------------------------------------------------------- */

typedef struct {
    bool                    in_files;
    proven_tdb_durability_t durability;
    proven_u64              kept;       /**< writes to the log since the database was made: transactions, those a
                                             server kept with one sync as one */
    proven_u64              log_bytes;  /**< how long the log is */
    proven_err_t            failure;    /**< not PROVEN_OK: why nothing can be written any more; open again */
    proven_err_t            checkpoint; /**< the last checkpoint's answer. One that failed is tried again later,
                                             and loses nothing: the log goes on */
} proven_tdb_status_t;

/** @brief How the database is. Between transactions or inside one. */
[[nodiscard]] proven_err_t proven_tdb_status(const proven_tdb_t *db, proven_tdb_status_t *status);

/**
 * @brief Write all tables to the .tdb and begin an empty log. Happens by itself when the log is longer
 *        than `checkpoint_bytes`; the transaction that made it so waits for it.
 *
 * Between transactions (else INVALID_STATE; also after a failure). In memory: PROVEN_OK, nothing done.
 * On an error the database goes on with the log it had, unless proven_tdb_status names a failure.
 */
[[nodiscard]] proven_err_t proven_tdb_checkpoint(proven_tdb_t *db);

/** @brief Change the durability, by way of a checkpoint and under its rules. An error leaves the old one in
 *         effect; the change may then happen at the next open. */
[[nodiscard]] proven_err_t proven_tdb_set_durability(proven_tdb_t *db, proven_tdb_durability_t durability);

/**
 * @brief Write the tables, as they are, to `path`.tdb: a database of its own, one file, opened by
 *        proven_tdb_open. The database may be one in memory.
 * @param t A PROVEN_TDB_READ transaction, else INVALID_STATE.
 * @return PROVEN_ERR_EXISTS when `path`.tdb or `path`.tdl is there already.
 *
 * To restore, close the database, move its .tdb and .tdl away and put the backup in the .tdb's place. A
 * log left beside it belongs to another database, and opening the pair is PROVEN_ERR_CORRUPT.
 */
[[nodiscard]] proven_err_t proven_tdb_backup(proven_tdb_txn_t *t, proven_u8str_view_t path);

/* ---- tables -------------------------------------------------------------------------------- */

/** A cell of the column may be NULL. */
#define PROVEN_TDB_NULLABLE 1u
/** Searches for an equal value go through a hash index. It changes speed, not answers. */
#define PROVEN_TDB_HASH     2u
/** No two rows hold equal values: the write that would make it so is PROVEN_ERR_EXISTS. Any number
 *  of rows may hold NULL. Brings PROVEN_TDB_HASH with it. Checked at every operation, not at the
 *  end: two rows exchange their values by way of a third value or NULL. */
#define PROVEN_TDB_UNIQUE   4u

typedef struct {
    proven_u8str_view_t name; /**< 1 to 255 bytes of UTF-8, unlike the table's other columns */
    proven_tdb_kind_t   kind;
    proven_u32          flags;
} proven_tdb_column_t;

typedef struct {
    proven_u8str_view_t name; /**< borrowed until the table is dropped */
    proven_u32          columns;
    proven_u64          rows;
    proven_u64          next_row; /**< the number the next row gets */
} proven_tdb_table_info_t;

/**
 * @brief Make a table of `n` columns. `*table` is its number, never used again for another.
 * @return PROVEN_ERR_EXISTS when the name is taken.
 */
[[nodiscard]] proven_err_t proven_tdb_create_table(proven_tdb_txn_t *t, proven_u8str_view_t name,
                                                   const proven_tdb_column_t *columns, proven_size_t n, proven_u32 *table);
[[nodiscard]] proven_err_t proven_tdb_drop_table(proven_tdb_txn_t *t, proven_u32 table);

/**
 * @brief Add a column after the last. Every row there is gets `fill`; the other columns keep
 *        their numbers.
 * @return PROVEN_ERR_EXISTS when the name is taken, or when a unique column's `fill` is not NULL
 *         and there are two rows or more.
 */
[[nodiscard]] proven_err_t proven_tdb_add_column(proven_tdb_txn_t *t, proven_u32 table, const proven_tdb_column_t *column,
                                                 proven_tdb_value_t fill);

/** @brief The number of the table named `name`. */
[[nodiscard]] proven_err_t proven_tdb_table(proven_tdb_txn_t *t, proven_u8str_view_t name, proven_u32 *table);
/** @brief The first table whose number is above `after` (0 to begin); NOT_FOUND after the last. */
[[nodiscard]] proven_err_t proven_tdb_next_table(proven_tdb_txn_t *t, proven_u32 after, proven_u32 *table);
[[nodiscard]] proven_err_t proven_tdb_table_info(proven_tdb_txn_t *t, proven_u32 table, proven_tdb_table_info_t *info);
/** @brief The number of the column named `name`. */
[[nodiscard]] proven_err_t proven_tdb_column(proven_tdb_txn_t *t, proven_u32 table, proven_u8str_view_t name, proven_u32 *column);
/** @brief A column as it was given, PROVEN_TDB_HASH added to a unique one. */
[[nodiscard]] proven_err_t proven_tdb_column_info(proven_tdb_txn_t *t, proven_u32 table, proven_u32 column,
                                                  proven_tdb_column_t *info);

/** @brief One number the program keeps for itself: which version of its own tables this is.
 *         0 in a new database. */
[[nodiscard]] proven_err_t proven_tdb_app_version(proven_tdb_txn_t *t, proven_u32 *version);
[[nodiscard]] proven_err_t proven_tdb_set_app_version(proven_tdb_txn_t *t, proven_u32 version);

/* ---- reading ------------------------------------------------------------------------------- */

/**
 * @brief One cell.
 *
 * @warning TEXT and BLOB are borrowed: they last until the transaction's next change or its
 *          end, whichever is first. A borrowed value may be given to that next change.
 */
[[nodiscard]] proven_err_t proven_tdb_get(proven_tdb_txn_t *t, proven_u32 table, proven_u64 row, proven_u32 column,
                                          proven_tdb_value_t *out);
/** @brief The first `n` cells of a row, borrowed as proven_tdb_get's. */
[[nodiscard]] proven_err_t proven_tdb_get_row(proven_tdb_txn_t *t, proven_u32 table, proven_u64 row, proven_tdb_value_t *out,
                                              proven_size_t n);

typedef enum {
    PROVEN_TDB_EQ = 1,
    PROVEN_TDB_NE,
    PROVEN_TDB_LT,
    PROVEN_TDB_LE,
    PROVEN_TDB_GT,
    PROVEN_TDB_GE,
    PROVEN_TDB_BETWEEN,  /**< `value` to `value2`, both included */
    PROVEN_TDB_IS_NULL,  /**< `value` is not read */
    PROVEN_TDB_NOT_NULL, /**< `value` is not read */
    PROVEN_TDB_PREFIX,   /**< TEXT and BLOB: begins with `value` */
    PROVEN_TDB_CONTAINS  /**< TEXT and BLOB: holds `value` somewhere; the empty value is in every cell */
} proven_tdb_op_t;

/**
 * @brief One condition on one column.
 *
 * A NULL cell meets PROVEN_TDB_IS_NULL and PROVEN_TDB_NE and no other. A NULL `value` is
 * INVALID_ARG: ask with IS_NULL. Text is compared by its bytes: no case folding and no Unicode
 * normalization, so a program stores and asks in one form.
 */
typedef struct {
    proven_u32         column;
    proven_tdb_op_t    op;
    proven_tdb_value_t value;
    proven_tdb_value_t value2;
} proven_tdb_cond_t;

typedef struct {
    proven_u64 after_row; /**< only rows numbered above this (proven_tdb_find alone) */
    proven_u64 skip;      /**< leave out this many of the answers */
    proven_u64 limit;     /**< at most this many; 0 is no limit */
} proven_tdb_find_opts_t;

/** @brief Row numbers. Free with proven_tdb_rows_destroy. */
typedef struct {
    proven_allocator_t alloc;
    proven_u64        *ids; /**< NULL when count is 0 */
    proven_size_t      count;
} proven_tdb_rows_t;

/**
 * @brief The rows that meet every condition, by rising number. No condition is every row.
 * @param alloc For the answer alone.
 * @param opts  NULL for all.
 *
 * An EQ condition on a PROVEN_TDB_HASH column is answered from its index. Otherwise every row is
 * looked at, the first condition first: put the one that few rows meet first.
 */
[[nodiscard]] proven_err_t proven_tdb_find(proven_allocator_t alloc, proven_tdb_txn_t *t, proven_u32 table,
                                           const proven_tdb_cond_t *conds, proven_size_t n,
                                           const proven_tdb_find_opts_t *opts, proven_tdb_rows_t *out);
/** @brief The first row that meets every condition; NOT_FOUND for none. Allocates nothing. */
[[nodiscard]] proven_err_t proven_tdb_find_one(proven_tdb_txn_t *t, proven_u32 table, const proven_tdb_cond_t *conds,
                                               proven_size_t n, proven_u64 *row);
/** @brief How many rows meet every condition. Allocates nothing. */
[[nodiscard]] proven_err_t proven_tdb_count(proven_tdb_txn_t *t, proven_u32 table, const proven_tdb_cond_t *conds,
                                            proven_size_t n, proven_u64 *count);
/**
 * @brief As proven_tdb_find, in the order of one column. NULL sorts before every value; rows
 *        with equal cells are by rising number, in both directions. `after_row` must be 0.
 */
[[nodiscard]] proven_err_t proven_tdb_sorted(proven_allocator_t alloc, proven_tdb_txn_t *t, proven_u32 table,
                                             proven_u32 column, bool descending, const proven_tdb_cond_t *conds,
                                             proven_size_t n, const proven_tdb_find_opts_t *opts, proven_tdb_rows_t *out);
/** @brief Free an answer and clear it. NULL and an empty answer are fine. */
void proven_tdb_rows_destroy(proven_tdb_rows_t *rows);

/* ---- changing ------------------------------------------------------------------------------ */

/**
 * @brief Add a row. `values` are the first `n` columns in order; the columns after them become
 *        NULL (INVALID_ARG if one may not be).
 * @param row Its number; may be NULL.
 */
[[nodiscard]] proven_err_t proven_tdb_insert(proven_tdb_txn_t *t, proven_u32 table, const proven_tdb_value_t *values,
                                             proven_size_t n, proven_u64 *row);
/**
 * @brief Add a row under a number the caller gives, for rows that come from elsewhere with
 *        numbers of their own. Give them in rising order: `row` must not be below the table's
 *        `next_row` (else PROVEN_ERR_EXISTS), and the next row's number is then `row` + 1.
 */
[[nodiscard]] proven_err_t proven_tdb_insert_as(proven_tdb_txn_t *t, proven_u32 table, proven_u64 row,
                                                const proven_tdb_value_t *values, proven_size_t n);
[[nodiscard]] proven_err_t proven_tdb_set(proven_tdb_txn_t *t, proven_u32 table, proven_u64 row, proven_u32 column,
                                          proven_tdb_value_t value);
[[nodiscard]] proven_err_t proven_tdb_delete(proven_tdb_txn_t *t, proven_u32 table, proven_u64 row);
/**
 * @brief Set one column to one value in every row that meets the conditions; in all or, on an
 *        error, in none.
 * @param matched How many rows met them, those that held the value already included; may be NULL.
 */
[[nodiscard]] proven_err_t proven_tdb_update_where(proven_tdb_txn_t *t, proven_u32 table, const proven_tdb_cond_t *conds,
                                                   proven_size_t n, proven_u32 column, proven_tdb_value_t value,
                                                   proven_u64 *matched);
/**
 * @brief Put `with` in the place of every `what` in one TEXT column, in every row that meets the
 *        conditions; in all or, on an error, in none.
 * @param what  Compared by its bytes, as PROVEN_TDB_CONTAINS does; empty is INVALID_ARG.
 * @param with  May be empty: `what` is then taken out.
 * @param places How many times `what` was replaced, over all rows; may be NULL.
 * @return PROVEN_ERR_LIMIT when a row's new text would be longer than `max_value_bytes`, or the
 *         changes more than `max_txn_bytes`; PROVEN_ERR_EXISTS when two rows of a unique column would
 *         be equal once all is replaced (not when they are so only on the way).
 *
 * From the left, without overlap, and what was put in is not searched again: "aa" to "b" makes "ba" of
 * "aaa". A NULL cell stays. To know the rows beforehand, or to go one place at a time, ask
 * proven_tdb_find for PROVEN_TDB_CONTAINS in the same transaction (manual chapter 20).
 */
[[nodiscard]] proven_err_t proven_tdb_replace_text(proven_tdb_txn_t *t, proven_u32 table, const proven_tdb_cond_t *conds,
                                                   proven_size_t n, proven_u32 column, proven_u8str_view_t what,
                                                   proven_u8str_view_t with, proven_u64 *places);
/** @brief Delete every row that meets the conditions. `deleted` may be NULL. */
[[nodiscard]] proven_err_t proven_tdb_delete_where(proven_tdb_txn_t *t, proven_u32 table, const proven_tdb_cond_t *conds,
                                                   proven_size_t n, proven_u64 *deleted);

/* ---- as text ------------------------------------------------------------------------------- */

/** @brief Takes the next bytes of an export. An answer other than PROVEN_OK ends it and is its answer.
 *         It must not use the database. */
typedef proven_err_t (*proven_tdb_write_fn_t)(void *ctx, proven_mem_view_t bytes);

/**
 * @brief Give everything the transaction sees to `write` as text, a piece at a time.
 *
 * JSON Lines: each line is one JSON value, in UTF-8, ending in a line feed.
 *
 *     {"proven_db":1,"app_version":3,"next_table":2}
 *     {"table":"people","id":1,"next_row":4,"columns":[{"name":"name","kind":"text","unique":true},{"name":"age","kind":"i64","nullable":true}]}
 *     [1,"Kim",41]
 *     [3,"Lee",null]
 *     {"end":true}
 *
 * A row is its number and its cells in the order of the columns. BOOL is true or false; I64 an
 * integer; F64 a number with a point or an exponent that reads back as the same double, or "inf"
 * and "-inf"; TEXT a string; BLOB a string of Base64; NULL null. A kind is "bool", "i64", "f64",
 * "text" or "blob"; "nullable", "hash" and "unique" are there when true. Programs that keep numbers
 * as doubles (JavaScript, some versions of jq) change integers beyond 2^53.
 *
 * This is for reading, editing and moving to other programs; a copy to restore from is made
 * faster by proven_tdb_backup.
 */
[[nodiscard]] proven_err_t proven_tdb_export(proven_tdb_txn_t *t, proven_tdb_write_fn_t write, void *ctx);

/** @brief What proven_tdb_import does with a row whose number the table has used already. A number whose
 *         row was deleted is never given out again, so SKIP and REPLACE leave such a row out and count it. */
typedef enum {
    PROVEN_TDB_IMPORT_STRICT = 0, /**< the import is PROVEN_ERR_EXISTS */
    PROVEN_TDB_IMPORT_SKIP,       /**< the row that is there stays */
    PROVEN_TDB_IMPORT_REPLACE,    /**< the row that is there gets the text's cells */
    PROVEN_TDB_IMPORT_RENUMBER    /**< every row of the text is added under a new number; numbers that
                                       other cells hold are not changed with it */
} proven_tdb_import_mode_t;

typedef struct {
    proven_u64 line;        /**< on an error the line it is in, from 1; else the last line read */
    proven_u32 app_version; /**< the text's */
    proven_u32 tables;      /**< tables made */
    proven_u64 inserted;
    proven_u64 replaced;
    proven_u64 skipped; /**< left out: their number has a row */
    proven_u64 gone;    /**< left out: the row of their number was deleted */
} proven_tdb_import_info_t;

/**
 * @brief Add what proven_tdb_export wrote, or a text like it, to the tables: all of it or, on an
 *        error, nothing. The transaction goes on in both cases.
 * @param t    A PROVEN_TDB_WRITE transaction.
 * @param text The whole text.
 * @param info May be NULL.
 * @return PROVEN_ERR_INVALID_FORMAT when it is not such a text, or ends before its {"end":true};
 *         PROVEN_ERR_UNSUPPORTED for a later version of it; PROVEN_ERR_INVALID_ENCODING for text that is no
 *         UTF-8; PROVEN_ERR_EXISTS for a used row number (PROVEN_TDB_IMPORT_STRICT) or, in every mode, a
 *         second equal value in a unique column; PROVEN_ERR_NOT_FOUND for a column the table does not have;
 *         PROVEN_ERR_INVALID_ARG for a column of another kind, or no value for one that needs it;
 *         PROVEN_ERR_LIMIT past `max_value_bytes` or `max_txn_bytes`.
 *
 * Into an empty database it gives the tables back as they were, table and row numbers and the
 * application's version included. A table that is not there is made; its number stays the text's
 * unless that has been used. In a table that is there columns are matched by name, and those the
 * text does not have are NULL in a new row and left alone in a replaced one. The table keeps its own
 * `flags`. The application's version is taken only by a database without tables whose version is 0.
 *
 * For a text written by hand: "app_version", "next_table", "id" and "next_row" may be left out, a
 * row number may be null for the next one (after the table's numbered rows, which must rise), and
 * blank lines, spaces between the parts and a byte order mark are read over.
 *
 * To turn a text of more than `max_txn_bytes` into files, import it into a database of
 * proven_tdb_open_memory and write that with proven_tdb_backup.
 */
[[nodiscard]] proven_err_t proven_tdb_import(proven_tdb_txn_t *t, proven_u8str_view_t text, proven_tdb_import_mode_t mode,
                                             proven_tdb_import_info_t *info);

#ifdef __cplusplus
}
#endif

#endif /* PROVEN_TDB_H */
