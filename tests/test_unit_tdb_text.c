/* SPDX-License-Identifier: MIT */
/*
 * proven_db as text (RFC-0074 phase 3): what proven_tdb_export writes, byte for byte, and what
 * proven_tdb_import makes of it, of a text a person changed, and of a damaged one. Whatever the text,
 * an import that fails leaves the tables as they were - compared by exporting them again.
 */
#include "proven.h"
#include "proven/tdb.h"
#include "proven_test.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TRUE(x) PROVEN_TEST_ASSERT((x), "see the lines before this check", "Inspect db/src/tdb_text.c.")
#define OK(x) TRUE(PROVEN_IS_OK(x))

static proven_allocator_t g_heap;
static unsigned long long g_s = 20261228;
static unsigned rnd(unsigned n) {
    g_s ^= g_s << 13;
    g_s ^= g_s >> 7;
    g_s ^= g_s << 17;
    return (unsigned)(g_s >> 20) % n;
}
static proven_u8str_view_t sv(const char *s) { return proven_u8str_view_from_cstr(s); }

/* ---- an allocator that counts and, when asked, refuses ---- */
static long g_live, g_until = -1;
static proven_result_mem_mut_t c_alloc(void *c, proven_size_t n, proven_size_t a) {
    (void)c;
    if (g_until == 0) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    if (g_until > 0) --g_until;
    const proven_result_mem_mut_t r = g_heap.alloc_fn(g_heap.ctx, n, a);
    if (PROVEN_IS_OK(r.err)) ++g_live;
    return r;
}
static proven_result_mem_mut_t c_realloc(void *c, void *p, proven_size_t was, proven_size_t n, proven_size_t a) {
    if (!p) return c_alloc(c, n, a);
    if (g_until == 0) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    if (g_until > 0) --g_until;
    return g_heap.realloc_fn(g_heap.ctx, p, was, n, a);
}
static void c_free(void *c, void *p) {
    (void)c;
    if (p) --g_live;
    g_heap.free_fn(g_heap.ctx, p);
}
static const proven_allocator_t COUNTING = { .alloc_fn = c_alloc, .realloc_fn = c_realloc, .free_fn = c_free };

/* ---- one call, one transaction ---- */
typedef struct { char *p; size_t n, cap, limit; } text_t;
static proven_err_t collect(void *ctx, proven_mem_view_t b) {
    text_t *t = ctx;
    if (t->limit && t->n + b.size > t->limit) return PROVEN_ERR_NO_SPACE;
    if (t->n + b.size + 1 > t->cap) {
        t->cap = 2 * (t->n + b.size + 1);
        t->p = realloc(t->p, t->cap);
        TRUE(t->p);
    }
    memcpy(t->p + t->n, b.ptr, b.size);
    t->p[t->n += b.size] = 0;
    return PROVEN_OK;
}
static proven_err_t do_export(proven_tdb_txn_t *t, void *ctx) { return proven_tdb_export(t, collect, ctx); }
static text_t text_of(proven_tdb_t *db) {
    text_t t = { 0 };
    OK(proven_tdb_run(db, do_export, &t, PROVEN_TDB_READ));
    return t;
}
static bool same(text_t a, text_t b) { return a.n == b.n && !memcmp(a.p, b.p, a.n); }

typedef struct { proven_u8str_view_t text; proven_tdb_import_mode_t mode; proven_tdb_import_info_t info; proven_err_t got; bool go_on; } in_t;
static proven_err_t do_import(proven_tdb_txn_t *t, void *ctx) {
    in_t *in = ctx;
    in->got = proven_tdb_import(t, in->text, in->mode, &in->info);
    return in->go_on ? PROVEN_OK : in->got; /* kept all the same: an import that failed must have left nothing */
}
static proven_err_t import(proven_tdb_t *db, const char *s, size_t n, proven_tdb_import_mode_t mode, proven_tdb_import_info_t *info) {
    in_t in = { .text = { (const proven_byte_t *)s, n }, .mode = mode, .go_on = true };
    OK(proven_tdb_run(db, do_import, &in, PROVEN_TDB_WRITE));
    if (info) *info = in.info;
    return in.got;
}
static proven_tdb_t *memory(void) {
    proven_tdb_t *db;
    OK(proven_tdb_open_memory(COUNTING, NULL, &db));
    return db;
}

/* ---- what is written ---- */
static const char FIXED[] =
    "{\"proven_db\":1,\"app_version\":3,\"next_table\":4}\n"
    "{\"table\":\"p\\\"q\\\\\",\"id\":1,\"next_row\":5,\"columns\":[{\"name\":\"name\",\"kind\":\"text\",\"unique\":true},{\"name\":\"n\",\"kind\":\"i64\",\"nullable\":true,\"hash\":true},"
    "{\"name\":\"f\",\"kind\":\"f64\"},{\"name\":\"b\",\"kind\":\"bool\"},{\"name\":\"d\",\"kind\":\"blob\",\"nullable\":true}]}\n"
    "[1,\"\\u0001\\n\\t\\r\\u001f\\\"/\\\\\x7f\xed\x95\x9c\",-9223372036854775808,0.1,true,\"AP8Q\"]\n"
    "[2,\"\",9223372036854775807,\"-inf\",false,\"\"]\n"
    "[4,\"x\",null,\"inf\",true,null]\n"
    "{\"table\":\"empty\",\"id\":3,\"next_row\":1,\"columns\":[{\"name\":\"a\",\"kind\":\"bool\"}]}\n"
    "{\"end\":true}\n";

static proven_err_t fixed(proven_tdb_txn_t *t, void *ctx) {
    (void)ctx;
    proven_u32 id;
    const proven_tdb_column_t c[] = { { PROVEN_LIT("name"), PROVEN_TDB_TEXT, PROVEN_TDB_UNIQUE }, { PROVEN_LIT("n"), PROVEN_TDB_I64, PROVEN_TDB_NULLABLE | PROVEN_TDB_HASH },
                                      { PROVEN_LIT("f"), PROVEN_TDB_F64, 0 }, { PROVEN_LIT("b"), PROVEN_TDB_BOOL, 0 }, { PROVEN_LIT("d"), PROVEN_TDB_BLOB, PROVEN_TDB_NULLABLE } };
    const proven_tdb_column_t a = { PROVEN_LIT("a"), PROVEN_TDB_BOOL, 0 };
    static const proven_byte_t B[] = { 0, 255, 16 };
    OK(proven_tdb_create_table(t, PROVEN_LIT("p\"q\\"), c, 5, &id));
    const proven_tdb_value_t r1[] = { proven_tdb_text(PROVEN_LIT("\x01\n\t\r\x1f\"/\\\x7f\xed\x95\x9c")), proven_tdb_i64(INT64_MIN), proven_tdb_f64(0.1), proven_tdb_bool(true), proven_tdb_blob((proven_mem_view_t){ B, 3 }) };
    const proven_tdb_value_t r2[] = { proven_tdb_text(PROVEN_LIT("")), proven_tdb_i64(INT64_MAX), proven_tdb_f64(-(double)INFINITY), proven_tdb_bool(false), proven_tdb_blob((proven_mem_view_t){ B, 0 }) };
    const proven_tdb_value_t r3[] = { proven_tdb_text(PROVEN_LIT("gone")), proven_tdb_null(), proven_tdb_f64(1), proven_tdb_bool(false) };
    const proven_tdb_value_t r4[] = { proven_tdb_text(PROVEN_LIT("x")), proven_tdb_null(), proven_tdb_f64((double)INFINITY), proven_tdb_bool(true) };
    OK(proven_tdb_insert(t, id, r1, 5, NULL));
    OK(proven_tdb_insert(t, id, r2, 5, NULL));
    OK(proven_tdb_insert(t, id, r3, 4, NULL));
    OK(proven_tdb_insert(t, id, r4, 4, NULL));
    OK(proven_tdb_delete(t, id, 3));
    OK(proven_tdb_create_table(t, PROVEN_LIT("dropped"), &a, 1, &id));
    OK(proven_tdb_drop_table(t, id));
    OK(proven_tdb_create_table(t, PROVEN_LIT("empty"), &a, 1, &id));
    OK(proven_tdb_set_app_version(t, 3));
    text_t now = { 0 }; /* inside the transaction, before it is kept: the same */
    OK(proven_tdb_export(t, collect, &now));
    TRUE(now.n == sizeof FIXED - 1 && !memcmp(now.p, FIXED, now.n));
    free(now.p);
    return PROVEN_OK;
}

/* ---- any database ---- */
static double any_double(void) {
    static const double D[] = { 0.0, -0.0, 1.0, -1.5, 0.1, 1e300, 5e-324, 1.7976931348623157e308, 2.2250738585072014e-308, 9007199254740993.0, 1e21, 123456789012345680.0 };
    if (rnd(3) == 0) return D[rnd(12)];
    if (rnd(8) == 0) return rnd(2) ? (double)INFINITY : -(double)INFINITY;
    double d;
    do {
        unsigned long long b = (unsigned long long)rnd(1u << 22) << 42 ^ (unsigned long long)rnd(1u << 22) << 21 ^ rnd(1u << 22);
        memcpy(&d, &b, sizeof d);
    } while (isnan(d));
    return d;
}
static proven_err_t random_tables(proven_tdb_txn_t *t, void *ctx) {
    (void)ctx;
    static const char *const BITS[] = { "a", "\"", "\\", "\n", "\x01", "\xed\x95\x9c", "\xf0\x9f\x98\x80", "\xc3\xa9", "/", " ", "\x7f", "\xe2\x80\xa8" };
    static unsigned char blob[90000];
    for (size_t i = 0; i < sizeof blob; ++i) blob[i] = (unsigned char)rnd(256);
    const unsigned tables = rnd(5);
    for (unsigned k = 0; k < tables; ++k) {
        proven_tdb_column_t c[7];
        char name[8][16];
        const unsigned nc = 1 + rnd(7);
        for (unsigned i = 0; i < nc; ++i) {
            snprintf(name[i], sizeof name[i], "c%u%s", i, BITS[rnd(12)]);
            c[i] = (proven_tdb_column_t){ sv(name[i]), (proven_tdb_kind_t)(1 + rnd(5)), rnd(4) };
        }
        snprintf(name[7], sizeof name[7], "t%u%s", k, BITS[rnd(12)]);
        proven_u32 id;
        OK(proven_tdb_create_table(t, sv(name[7]), c, nc, &id));
        const unsigned rows = rnd(40);
        for (unsigned r = 0; r < rows; ++r) {
            proven_tdb_value_t v[7];
            char text[7][64];
            for (unsigned i = 0; i < nc; ++i) {
                text[i][0] = 0;
                for (unsigned b = rnd(9); b; --b) strcat(text[i], BITS[rnd(12)]);
                const size_t at = rnd(100), n = rnd(60) ? rnd(9) : rnd(sizeof blob - 100);
                switch (c[i].kind) {
                    case PROVEN_TDB_BOOL: v[i] = proven_tdb_bool(rnd(2)); break;
                    case PROVEN_TDB_I64: v[i] = proven_tdb_i64((proven_i64)((unsigned long long)rnd(1u << 22) << (rnd(43))) * (rnd(2) ? 1 : -1)); break;
                    case PROVEN_TDB_F64: v[i] = proven_tdb_f64(any_double()); break;
                    case PROVEN_TDB_TEXT: v[i] = proven_tdb_text(sv(text[i])); break;
                    default: v[i] = proven_tdb_blob((proven_mem_view_t){ blob + at, n }); break;
                }
                if ((c[i].flags & PROVEN_TDB_NULLABLE) && !rnd(4)) v[i] = proven_tdb_null();
            }
            proven_tdb_table_info_t in;
            OK(proven_tdb_table_info(t, id, &in));
            OK(proven_tdb_insert_as(t, id, in.next_row + (rnd(5) ? 0 : rnd(1000)), v, nc));
            if (!rnd(60)) OK(proven_tdb_delete_where(t, id, NULL, 0, NULL));
            else if (!rnd(6)) { /* the first row above some number */
                proven_tdb_rows_t some;
                const proven_tdb_find_opts_t o = { .after_row = rnd((unsigned)in.next_row), .limit = 1 };
                OK(proven_tdb_find(g_heap, t, id, NULL, 0, &o, &some));
                if (some.count) OK(proven_tdb_delete(t, id, some.ids[0]));
                proven_tdb_rows_destroy(&some);
            }
        }
        if (!rnd(5)) OK(proven_tdb_drop_table(t, id));
    }
    return proven_tdb_set_app_version(t, rnd(3));
}

static void clean(void) {
    static const char *const F[] = { "test_unit_tdb_text.d/db.tdb", "test_unit_tdb_text.d/db.tdl", "test_unit_tdb_text.d/db.lck" };
    for (int i = 0; i < 3; ++i) remove(F[i]);
    (void)!PROVEN_IS_OK(proven_fs_rmdir(g_heap, PROVEN_LIT("test_unit_tdb_text.d")));
}
static void there_and_back(void) {
    size_t most = 0;
    for (int round = 0; round < 300; ++round) {
        proven_tdb_t *db = memory(), *two = memory();
        OK(proven_tdb_run(db, random_tables, NULL, PROVEN_TDB_WRITE));
        text_t a = text_of(db);
        proven_tdb_import_info_t info;
        OK(import(two, a.p, a.n, (proven_tdb_import_mode_t)rnd(3), &info));
        text_t b = text_of(two);
        TRUE(same(a, b) && !info.replaced && !info.skipped && !info.gone);
        if (a.n > most) most = a.n;
        OK(proven_tdb_close(two));
        if (round % 10 == 0) { /* and through the log, and through the .tdb */
            OK(proven_fs_mkdir(g_heap, PROVEN_LIT("test_unit_tdb_text.d")));
            const proven_tdb_options_t o = { .flags = PROVEN_TDB_OPEN_CREATE, .durability = PROVEN_TDB_RELAXED };
            const proven_u8str_view_t path = PROVEN_LIT("test_unit_tdb_text.d/db");
            OK(proven_tdb_open(COUNTING, path, &o, NULL, &two));
            OK(import(two, a.p, a.n, PROVEN_TDB_IMPORT_STRICT, NULL));
            for (int i = 0; i < 2; ++i) {
                if (i) OK(proven_tdb_checkpoint(two));
                OK(proven_tdb_close(two));
                OK(proven_tdb_open(COUNTING, path, NULL, NULL, &two));
                text_t c = text_of(two);
                TRUE(same(a, c));
                free(c.p);
            }
            OK(proven_tdb_close(two));
            clean();
        }
        OK(proven_tdb_close(db));
        TRUE(g_live == 0);
        free(a.p);
        free(b.p);
    }
    printf("[PROVEN][TEST][INFO] 300 databases there and back; the longest text %zu bytes\n", most);
}

/* ---- merging ---- */
#define HEAD "{\"proven_db\":1}\n"
#define END "{\"end\":true}\n"
#define TABLE_U "{\"table\":\"u\",\"columns\":[{\"name\":\"k\",\"kind\":\"text\",\"unique\":true},{\"name\":\"v\",\"kind\":\"i64\",\"nullable\":true}]}\n"

/* Table 1 "u": 1 a 10, 3 c 30; 2 deleted, the next is 4. */
static proven_tdb_t *small(void) {
    static const char S[] = "{\"proven_db\":1,\"app_version\":7,\"next_table\":2}\n"
                            "{\"table\":\"u\",\"id\":1,\"next_row\":4,\"columns\":[{\"name\":\"k\",\"kind\":\"text\",\"unique\":true},{\"name\":\"v\",\"kind\":\"i64\",\"nullable\":true}]}\n"
                            "[1,\"a\",10]\n[3,\"c\",30]\n" END;
    proven_tdb_t *db = memory();
    OK(import(db, S, sizeof S - 1, PROVEN_TDB_IMPORT_STRICT, NULL));
    text_t t = text_of(db);
    TRUE(!strcmp(t.p, S));
    free(t.p);
    return db;
}
typedef struct {
    const char              *what, *text;
    proven_tdb_import_mode_t mode;
    proven_err_t             e;
    unsigned                 line, inserted, replaced, skipped, gone, tables;
    const char              *has; /* the table lines of the outcome, its rows */
} merge_t;
static const merge_t MERGES[] = {
    { "new rows go on", HEAD TABLE_U "[4,\"d\",40]\n[9,\"i\",null]\n" END, PROVEN_TDB_IMPORT_STRICT, PROVEN_OK, 5, 2, 0, 0, 0, 0, "\"next_row\":10|[3,\"c\",30]\n[4,\"d\",40]\n[9,\"i\",null]\n" },
    { "a used number", HEAD TABLE_U "[4,\"d\",40]\n" END HEAD, PROVEN_TDB_IMPORT_STRICT, PROVEN_ERR_INVALID_FORMAT, 5, 0, 0, 0, 0, 0, NULL },
    { "a number with a row", HEAD TABLE_U "[3,\"d\",40]\n" END, PROVEN_TDB_IMPORT_STRICT, PROVEN_ERR_EXISTS, 3, 0, 0, 0, 0, 0, NULL },
    { "a deleted row's number", HEAD TABLE_U "[2,\"d\",40]\n" END, PROVEN_TDB_IMPORT_STRICT, PROVEN_ERR_EXISTS, 3, 0, 0, 0, 0, 0, NULL },
    { "skip", HEAD TABLE_U "[1,\"z\",1]\n[2,\"b\",2]\n[4,\"d\",4]\n" END, PROVEN_TDB_IMPORT_SKIP, PROVEN_OK, 6, 1, 0, 1, 1, 0, "[1,\"a\",10]\n[3,\"c\",30]\n[4,\"d\",4]\n" },
    { "replace", HEAD TABLE_U "[1,\"z\",null]\n[2,\"b\",2]\n[4,\"d\",4]\n" END, PROVEN_TDB_IMPORT_REPLACE, PROVEN_OK, 6, 1, 1, 0, 1, 0, "[1,\"z\",null]\n[3,\"c\",30]\n[4,\"d\",4]\n" },
    { "renumber", HEAD TABLE_U "[1,\"z\",1]\n[2,\"b\",2]\n" END, PROVEN_TDB_IMPORT_RENUMBER, PROVEN_OK, 5, 2, 0, 0, 0, 0, "\"next_row\":6|[3,\"c\",30]\n[4,\"z\",1]\n[5,\"b\",2]\n" },
    { "the next number", HEAD TABLE_U "[7,\"z\",1]\n[null,\"b\",2]\n[null,\"d\",2]\n" END, PROVEN_TDB_IMPORT_STRICT, PROVEN_OK, 6, 3, 0, 0, 0, 0, "[7,\"z\",1]\n[8,\"b\",2]\n[9,\"d\",2]\n" },
    { "a number after null", HEAD TABLE_U "[null,\"b\",2]\n[7,\"z\",1]\n" END, PROVEN_TDB_IMPORT_STRICT, PROVEN_ERR_INVALID_FORMAT, 4, 0, 0, 0, 0, 0, NULL },
    { "numbers that fall", HEAD TABLE_U "[8,\"b\",2]\n[7,\"z\",1]\n" END, PROVEN_TDB_IMPORT_SKIP, PROVEN_ERR_INVALID_FORMAT, 4, 0, 0, 0, 0, 0, NULL },
    { "a unique value, skip", HEAD TABLE_U "[4,\"a\",4]\n" END, PROVEN_TDB_IMPORT_SKIP, PROVEN_ERR_EXISTS, 3, 0, 0, 0, 0, 0, NULL },
    { "a unique value, replace", HEAD TABLE_U "[4,\"x\",4]\n[5,\"c\",4]\n" END, PROVEN_TDB_IMPORT_REPLACE, PROVEN_ERR_EXISTS, 4, 0, 0, 0, 0, 0, NULL },
    { "columns by name", HEAD "{\"columns\":[{\"kind\":\"i64\",\"name\":\"v\"},{\"name\":\"k\",\"kind\":\"text\"}],\"table\":\"u\"}\n[4,40,\"d\"]\n" END, PROVEN_TDB_IMPORT_STRICT, PROVEN_OK, 4, 1, 0, 0, 0, 0, "\"kind\":\"text\",\"unique\":true|[4,\"d\",40]\n" },
    { "a column left out, new row", HEAD "{\"table\":\"u\",\"columns\":[{\"name\":\"k\",\"kind\":\"text\"}]}\n[4,\"d\"]\n" END, PROVEN_TDB_IMPORT_STRICT, PROVEN_OK, 4, 1, 0, 0, 0, 0, "[4,\"d\",null]\n" },
    { "a column left out, replaced", HEAD "{\"table\":\"u\",\"columns\":[{\"name\":\"k\",\"kind\":\"text\"}]}\n[3,\"d\"]\n" END, PROVEN_TDB_IMPORT_REPLACE, PROVEN_OK, 4, 0, 1, 0, 0, 0, "[3,\"d\",30]\n" },
    { "a column that is needed", HEAD "{\"table\":\"u\",\"columns\":[{\"name\":\"v\",\"kind\":\"i64\"}]}\n[4,1]\n" END, PROVEN_TDB_IMPORT_STRICT, PROVEN_ERR_INVALID_ARG, 3, 0, 0, 0, 0, 0, NULL },
    { "a column it does not have", HEAD "{\"table\":\"u\",\"columns\":[{\"name\":\"w\",\"kind\":\"i64\"}]}\n" END, PROVEN_TDB_IMPORT_STRICT, PROVEN_ERR_NOT_FOUND, 2, 0, 0, 0, 0, 0, NULL },
    { "a column of another kind", HEAD "{\"table\":\"u\",\"columns\":[{\"name\":\"v\",\"kind\":\"f64\"}]}\n" END, PROVEN_TDB_IMPORT_STRICT, PROVEN_ERR_INVALID_ARG, 2, 0, 0, 0, 0, 0, NULL },
    { "a column twice", HEAD "{\"table\":\"u\",\"columns\":[{\"name\":\"v\",\"kind\":\"i64\"},{\"name\":\"v\",\"kind\":\"i64\"}]}\n" END, PROVEN_TDB_IMPORT_STRICT, PROVEN_ERR_INVALID_ARG, 2, 0, 0, 0, 0, 0, NULL },
    { "a new table, its number used", HEAD "{\"table\":\"w\",\"id\":1,\"next_row\":9,\"columns\":[{\"name\":\"v\",\"kind\":\"i64\"}]}\n[2,5]\n" END, PROVEN_TDB_IMPORT_STRICT, PROVEN_OK, 4, 1, 0, 0, 0, 1, "\"app_version\":7,\"next_table\":3|\"id\":2,\"next_row\":9|[2,5]\n" },
    { "a new table, its number free", "{\"proven_db\":1,\"app_version\":2,\"next_table\":99}\n{\"table\":\"w\",\"id\":5,\"columns\":[{\"name\":\"v\",\"kind\":\"i64\"}]}\n" END, PROVEN_TDB_IMPORT_STRICT, PROVEN_OK, 3, 0, 0, 0, 0, 1, "\"app_version\":7,\"next_table\":6|\"id\":5,\"next_row\":1" },
    { "numbers given out in the text", HEAD "{\"table\":\"u\",\"next_row\":50,\"columns\":[{\"name\":\"k\",\"kind\":\"text\"}]}\n" END, PROVEN_TDB_IMPORT_SKIP, PROVEN_OK, 3, 0, 0, 0, 0, 0, "\"next_row\":50" },
    { "spaces, a mark, blank lines, CR", "\xef\xbb\xbf" HEAD "\r\n  \n" TABLE_U " [ 4 , \"\\u0064\\ud83d\\ude00\\/\" ,\t-0 ] \r\n\n { \"end\" : true } \r\n\n", PROVEN_TDB_IMPORT_STRICT, PROVEN_OK, 8, 1, 0, 0, 0, 0, "[4,\"d\xf0\x9f\x98\x80/\",0]\n" },
    { "columns by name, replaced", HEAD "{\"table\":\"u\",\"columns\":[{\"name\":\"v\",\"kind\":\"i64\"},{\"name\":\"k\",\"kind\":\"text\"}]}\n[3,31,\"cc\"]\n" END, PROVEN_TDB_IMPORT_REPLACE, PROVEN_OK, 4, 0, 1, 0, 0, 0, "[3,\"cc\",31]\n" },
    { "a row after the end", HEAD TABLE_U END "[4,\"d\",40]\n", PROVEN_TDB_IMPORT_STRICT, PROVEN_ERR_INVALID_FORMAT, 4, 0, 0, 0, 0, 0, NULL },
    { "a later line is wrong: the next row's number", HEAD "{\"table\":\"u\",\"next_row\":50,\"columns\":[{\"name\":\"k\",\"kind\":\"text\"}]}\n" "{\"table\":\"x\"}\n", PROVEN_TDB_IMPORT_STRICT, PROVEN_ERR_INVALID_FORMAT, 3, 0, 0, 0, 0, 0, NULL },
    { "the same after a table line", HEAD "{\"table\":\"u\",\"next_row\":50,\"columns\":[{\"name\":\"k\",\"kind\":\"text\"}]}\n" TABLE_U "[1,\"q\",1]\n", PROVEN_TDB_IMPORT_STRICT, PROVEN_ERR_EXISTS, 4, 0, 0, 0, 0, 0, NULL },
    { "a later line is wrong: the next table's number", HEAD "{\"table\":\"w\",\"id\":5,\"columns\":[{\"name\":\"v\",\"kind\":\"i64\"}]}\n[1,true]\n", PROVEN_TDB_IMPORT_STRICT, PROVEN_ERR_INVALID_FORMAT, 3, 0, 0, 0, 0, 0, NULL },
    { "no line feed at the end", HEAD "{\"end\":true}", PROVEN_TDB_IMPORT_STRICT, PROVEN_OK, 2, 0, 0, 0, 0, 0, "" },
    { "a later version", "{\"proven_db\":2,\"new\":1}\n", PROVEN_TDB_IMPORT_STRICT, PROVEN_ERR_UNSUPPORTED, 1, 0, 0, 0, 0, 0, NULL },
};
static void merging(void) {
    for (size_t i = 0; i < sizeof MERGES / sizeof *MERGES; ++i) {
        const merge_t *m = &MERGES[i];
        proven_tdb_t *db = small();
        text_t was = text_of(db);
        proven_tdb_import_info_t in;
        const proven_err_t e = import(db, m->text, strlen(m->text), m->mode, &in);
        text_t now = text_of(db);
        bool good = e == m->e && in.line == m->line && in.inserted == m->inserted && in.replaced == m->replaced && in.skipped == m->skipped && in.gone == m->gone && in.tables == m->tables;
        if (!m->has) good = good && same(was, now);
        else {
            char part[256];
            for (const char *p = m->has; *p;) {
                const size_t n = strcspn(p, "|");
                memcpy(part, p, n);
                part[n] = 0;
                good = good && strstr(now.p, part);
                p += n + (p[n] == '|');
            }
        }
        if (!good) printf("[PROVEN][TEST][INFO] %s: %s, line %llu, %llu %llu %llu %llu %u\n%s", m->what, proven_err_name(e), (unsigned long long)in.line, (unsigned long long)in.inserted,
                          (unsigned long long)in.replaced, (unsigned long long)in.skipped, (unsigned long long)in.gone, (unsigned)in.tables, now.p);
        TRUE(good);
        free(was.p);
        free(now.p);
        OK(proven_tdb_close(db));
        TRUE(g_live == 0);
    }
}

/* ---- one cell or line at a time ---- */
static void lines(void) {
    static const struct { const char *kind, *cell; proven_err_t e; const char *back; } C[] = {
        { "i64", "9223372036854775807", PROVEN_OK, NULL }, { "i64", "-9223372036854775808", PROVEN_OK, NULL }, { "i64", "9223372036854775808", PROVEN_ERR_INVALID_FORMAT, NULL },
        { "i64", "-9223372036854775809", PROVEN_ERR_INVALID_FORMAT, NULL }, { "i64", "99999999999999999999999", PROVEN_ERR_INVALID_FORMAT, NULL }, { "i64", "01", PROVEN_ERR_INVALID_FORMAT, NULL },
        { "i64", "1.0", PROVEN_ERR_INVALID_FORMAT, NULL }, { "i64", "1e3", PROVEN_ERR_INVALID_FORMAT, NULL }, { "i64", "+1", PROVEN_ERR_INVALID_FORMAT, NULL }, { "i64", "\"1\"", PROVEN_ERR_INVALID_FORMAT, NULL },
        { "i64", "-", PROVEN_ERR_INVALID_FORMAT, NULL }, { "i64", "true", PROVEN_ERR_INVALID_FORMAT, NULL }, { "i64", "null", PROVEN_ERR_INVALID_ARG, NULL }, { "i64", "", PROVEN_ERR_INVALID_FORMAT, NULL },
        { "f64", "5", PROVEN_OK, "5.0" }, { "f64", "-0", PROVEN_OK, "-0.0" }, { "f64", "1E+2", PROVEN_OK, "100.0" }, { "f64", "1e999", PROVEN_ERR_INVALID_FORMAT, NULL }, { "f64", "1e-999", PROVEN_OK, "0.0" },
        { "f64", ".5", PROVEN_ERR_INVALID_FORMAT, NULL }, { "f64", "5.", PROVEN_ERR_INVALID_FORMAT, NULL }, { "f64", "0x10", PROVEN_ERR_INVALID_FORMAT, NULL }, { "f64", "\"inf\"", PROVEN_OK, NULL },
        { "f64", "\"nan\"", PROVEN_ERR_INVALID_FORMAT, NULL }, { "f64", "NaN", PROVEN_ERR_INVALID_FORMAT, NULL }, { "f64", "inf", PROVEN_ERR_INVALID_FORMAT, NULL }, { "f64", "\"5\"", PROVEN_ERR_INVALID_FORMAT, NULL },
        { "bool", "true", PROVEN_OK, NULL }, { "bool", "1", PROVEN_ERR_INVALID_FORMAT, NULL }, { "bool", "truex", PROVEN_ERR_INVALID_FORMAT, NULL },
        { "text", "\"\\u00e9\\ud55c\"", PROVEN_OK, "\"\xc3\xa9\xed\x95\x9c\"" }, { "text", "\"\\ud800\"", PROVEN_ERR_INVALID_ENCODING, NULL }, { "text", "\"\\udc00\"", PROVEN_ERR_INVALID_ENCODING, NULL },
        { "text", "\"\\ud800\\u0041\"", PROVEN_ERR_INVALID_ENCODING, NULL }, { "text", "\"\\u0000\"", PROVEN_ERR_INVALID_ENCODING, NULL }, { "text", "\"\xff\"", PROVEN_ERR_INVALID_ENCODING, NULL },
        { "text", "\"\\x41\"", PROVEN_ERR_INVALID_FORMAT, NULL }, { "text", "\"\\u12g4\"", PROVEN_ERR_INVALID_FORMAT, NULL }, { "text", "\"a\tb\"", PROVEN_ERR_INVALID_FORMAT, NULL }, { "text", "\"a", PROVEN_ERR_INVALID_FORMAT, NULL },
        { "text", "\"a\\", PROVEN_ERR_INVALID_FORMAT, NULL }, { "text", "'a'", PROVEN_ERR_INVALID_FORMAT, NULL }, { "text", "\"a\",1", PROVEN_ERR_INVALID_FORMAT, NULL }, { "text", "\"a\"] x [1", PROVEN_ERR_INVALID_FORMAT, NULL },
        { "blob", "\"AP8=\"", PROVEN_OK, NULL }, { "blob", "\"\"", PROVEN_OK, NULL }, { "blob", "\"A\"", PROVEN_ERR_INVALID_FORMAT, NULL }, { "blob", "\"A*8=\"", PROVEN_ERR_INVALID_FORMAT, NULL }, { "blob", "5", PROVEN_ERR_INVALID_FORMAT, NULL },
    };
    char s[512], want[128];
    for (size_t i = 0; i < sizeof C / sizeof *C; ++i) {
        proven_tdb_t *db = memory();
        snprintf(s, sizeof s, HEAD "{\"table\":\"t\",\"columns\":[{\"name\":\"c\",\"kind\":\"%s\"}]}\n[1,%s]\n" END, C[i].kind, C[i].cell);
        proven_tdb_import_info_t in;
        const proven_err_t e = import(db, s, strlen(s), PROVEN_TDB_IMPORT_STRICT, &in);
        text_t t = text_of(db);
        snprintf(want, sizeof want, "\n[1,%s]\n", C[i].back ? C[i].back : C[i].cell);
        const bool good = e == C[i].e && (PROVEN_IS_OK(e) ? strstr(t.p, want) != NULL : in.line == 3 && !strstr(t.p, "\"table\""));
        if (!good) printf("[PROVEN][TEST][INFO] %s %s: %s, line %llu\n%s", C[i].kind, C[i].cell, proven_err_name(e), (unsigned long long)in.line, t.p);
        TRUE(good);
        free(t.p);
        OK(proven_tdb_close(db));
    }
    static const struct { const char *text; unsigned line; } BAD[] = {
        { "", 0 }, { "\n\n", 2 }, { "{\"end\":true}\n", 1 }, { "[1]\n", 1 }, { HEAD, 1 }, { HEAD HEAD, 2 }, { HEAD "[1]\n" END, 2 }, { HEAD "{\"end\":false}\n", 2 }, { HEAD END "[1]\n", 3 },
        { "{\"proven_db\":0}\n" END, 1 }, { "{\"proven_db\":1,\"table\":\"x\"}\n" END, 1 }, { "{\"proven_db\":1,\"proven_db\":1}\n" END, 1 }, { "{}\n" END, 1 }, { "null\n" END, 1 },
        { HEAD "{\"table\":\"x\"}\n" END, 2 }, { HEAD "{\"table\":\"x\",\"columns\":[]}\n" END, 2 }, { HEAD "{\"table\":\"x\",\"columns\":[{\"name\":\"a\"}]}\n" END, 2 },
        { HEAD "{\"table\":\"x\",\"columns\":[{\"kind\":\"i64\"}]}\n" END, 2 }, { HEAD "{\"table\":\"x\",\"columns\":[{\"name\":\"a\",\"kind\":\"int\"}]}\n" END, 2 },
        { HEAD "{\"table\":\"x\",\"columns\":[{\"name\":\"a\",\"kind\":\"i64\",\"unqiue\":true}]}\n" END, 2 }, { HEAD "{\"table\":\"x\",\"columns\":[{\"name\":\"a\",\"kind\":\"i64\"}],\"end\":true}\n" END, 2 },
        { HEAD "{\"table\":\"x\",\"id\":4294967295,\"columns\":[{\"name\":\"a\",\"kind\":\"i64\"}]}\n" END, 2 }, { HEAD "{\"table\":\"x\",\"columns\":[{\"name\":\"a\",\"kind\":\"i64\"}]}\n[0,1]\n" END, 3 },
        { HEAD "{\"table\":\"x\",\"columns\":[{\"name\":\"a\",\"kind\":\"i64\"}]}\n[1]\n" END, 3 }, { HEAD "{\"table\":\"x\",\"columns\":[{\"name\":\"a\",\"kind\":\"i64\"}]}\n[18446744073709551615,1]\n" END, 3 },
    };
    proven_tdb_t *db = small();
    text_t was = text_of(db);
    for (size_t i = 0; i < sizeof BAD / sizeof *BAD; ++i) {
        proven_tdb_import_info_t in;
        const proven_err_t e = import(db, BAD[i].text, strlen(BAD[i].text), PROVEN_TDB_IMPORT_SKIP, &in);
        text_t now = text_of(db);
        if (e != PROVEN_ERR_INVALID_FORMAT || in.line != BAD[i].line) printf("[PROVEN][TEST][INFO] %s: %s, line %llu\n", BAD[i].text, proven_err_name(e), (unsigned long long)in.line);
        TRUE(e == PROVEN_ERR_INVALID_FORMAT && in.line == BAD[i].line && same(was, now));
        free(now.p);
    }
    free(was.p);
    OK(proven_tdb_close(db));
}

/* ---- a damaged text ---- */
static void damaged(void) {
    const size_t n = sizeof FIXED - 1;
    char *s = malloc(n);
    TRUE(s);
    unsigned taken = 0, refused = 0;
    proven_tdb_t *db = small();
    text_t was = text_of(db);
    for (size_t cut = 0; cut < n - 1; ++cut) { /* without its last line feed it is whole */
        char *exact = malloc(cut ? cut : 1); /* reading past the end is a fault here */
        TRUE(exact);
        memcpy(exact, FIXED, cut);
        TRUE(import(db, exact, cut, PROVEN_TDB_IMPORT_STRICT, NULL) != PROVEN_OK);
        free(exact);
        text_t now = text_of(db);
        TRUE(same(was, now));
        free(now.p);
    }
    for (size_t at = 0; at < n; ++at) {
        for (int k = 0; k < 40; ++k) {
            memcpy(s, FIXED, n);
            s[at] = k < 8 ? (char)(s[at] ^ (1 << k)) : "\"\\,:[]{}0-9eEtfnu\n \xff.x\x80"[(k - 8) % 24];
            const proven_err_t e = import(db, s, n, (proven_tdb_import_mode_t)(k & 3), NULL);
            text_t now = text_of(db);
            if (PROVEN_IS_OK(e)) { /* then it is a text like it: what came of it goes there and back */
                ++taken;
                proven_tdb_t *two = memory();
                OK(import(two, now.p, now.n, PROVEN_TDB_IMPORT_STRICT, NULL));
                text_t again = text_of(two);
                TRUE(same(now, again));
                free(again.p);
                OK(proven_tdb_close(two));
                OK(proven_tdb_close(db));
                db = small();
            } else {
                ++refused;
                TRUE(same(was, now));
            }
            free(now.p);
        }
    }
    free(s);
    free(was.p);
    OK(proven_tdb_close(db));
    printf("[PROVEN][TEST][INFO] one byte changed: %u taken, %u refused with nothing changed\n", taken, refused);
    TRUE(taken > 500 && refused > 5000);
}

static void refusals(void) {
    long steps = 0;
    for (long at = 0;; ++at) { /* each allocation in turn */
        proven_tdb_t *db = small();
        text_t was = text_of(db);
        g_until = at;
        const proven_err_t e = import(db, FIXED, sizeof FIXED - 1, PROVEN_TDB_IMPORT_STRICT, NULL);
        g_until = -1;
        text_t now = text_of(db);
        TRUE(PROVEN_IS_OK(e) || (e == PROVEN_ERR_NOMEM && same(was, now)));
        g_until = 0;
        text_t none = { 0 };
        TRUE(proven_tdb_run(db, do_export, &none, PROVEN_TDB_READ) == PROVEN_ERR_NOMEM && !none.n);
        g_until = -1;
        none.limit = 10; /* the writer's own answer comes back */
        TRUE(proven_tdb_run(db, do_export, &none, PROVEN_TDB_READ) == PROVEN_ERR_NO_SPACE);
        free(none.p);
        free(was.p);
        free(now.p);
        OK(proven_tdb_close(db));
        TRUE(g_live == 0);
        steps = at;
        if (PROVEN_IS_OK(e)) break;
    }
    printf("[PROVEN][TEST][INFO] an import with each of its %ld allocations refused\n", steps);
    TRUE(steps > 10);

    proven_tdb_t *db = small();
    in_t in = { .text = sv(FIXED) };
    TRUE(proven_tdb_run(db, do_import, &in, PROVEN_TDB_READ) == PROVEN_ERR_INVALID_STATE);
    in.mode = (proven_tdb_import_mode_t)9;
    TRUE(proven_tdb_run(db, do_import, &in, PROVEN_TDB_WRITE) == PROVEN_ERR_INVALID_ARG);
    TRUE(proven_tdb_import(NULL, in.text, PROVEN_TDB_IMPORT_SKIP, NULL) == PROVEN_ERR_INVALID_ARG && proven_tdb_export(NULL, collect, NULL) == PROVEN_ERR_INVALID_ARG);
    OK(proven_tdb_close(db));
}

int main(void) {
    g_heap = proven_heap_allocator();
    PROVEN_TEST_SUITE("proven_db as text",
        "Export the tables as JSON Lines and import them: exact bytes, there and back, merging, damaged texts, refused memory.",
        "Inspect db/src/tdb_text.c; the numbers given out are proven_tdb_internal_next in db/src/tdb_store.c.");
    clean(); /* what a run that was stopped left */
    proven_tdb_t *db = memory();
    OK(proven_tdb_run(db, fixed, NULL, PROVEN_TDB_WRITE));
    text_t t = text_of(db);
    TRUE(!strcmp(t.p, FIXED));
    free(t.p);
    OK(proven_tdb_close(db));
    there_and_back();
    merging();
    lines();
    damaged();
    refusals();
    TRUE(g_live == 0);
    PROVEN_TEST_PASS("what is written comes back, and what cannot come back changes nothing.");
    return 0;
}
