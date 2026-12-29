/* SPDX-License-Identifier: MIT */
/* tdb_text.c - the tables as JSON Lines, and back (RFC-0074 section 19). */

#include "proven_internal_tdb.h"
#include "proven/encode.h"
#include "proven/float_format.h"
#include "proven/float_parse.h"
#include "proven/utf.h"
#include "../../platform/proven_sys_mem.h"

#define TEXT_CHUNK ((proven_size_t)64u << 10)

static const char *const KINDS[] = { "", "bool", "i64", "f64", "text", "blob" }; /* by proven_tdb_kind_t */

/* ---- writing ------------------------------------------------------------------------------- */

typedef struct {
    proven_tdb_mem_t      buf;
    proven_size_t         n;
    proven_tdb_write_fn_t write;
    void                 *ctx;
    proven_err_t          err;
} proven_tdb_text_t;

static void flush(proven_tdb_text_t *w) {
    if (PROVEN_IS_OK(w->err) && w->n) w->err = w->write(w->ctx, (proven_mem_view_t){ .ptr = w->buf.p, .size = w->n });
    w->n = 0;
}
static void put(proven_tdb_text_t *w, const void *p, proven_size_t n) {
    const proven_byte_t *b = p;
    while (n && PROVEN_IS_OK(w->err)) {
        if (w->n == TEXT_CHUNK) flush(w);
        const proven_size_t room = TEXT_CHUNK - w->n, k = n < room ? n : room;
        proven_sys_mem_copy(w->buf.p + w->n, b, k);
        w->n += k;
        b += k;
        n -= k;
    }
}
static void put_z(proven_tdb_text_t *w, const char *s) {
    proven_size_t n = 0;
    while (s[n]) ++n;
    put(w, s, n);
}
static void put_u64(proven_tdb_text_t *w, proven_u64 v) {
    char b[20];
    proven_size_t at = sizeof b;
    do b[--at] = (char)('0' + v % 10);
    while (v /= 10);
    put(w, b + at, sizeof b - at);
}
static void put_string(proven_tdb_text_t *w, proven_mem_view_t s) {
    static const char HEX[] = "0123456789abcdef";
    put_z(w, "\"");
    proven_size_t from = 0;
    for (proven_size_t i = 0; i < s.size; ++i) {
        const proven_byte_t c = s.ptr[i];
        if (c >= 0x20 && c != '"' && c != '\\') continue;
        put(w, s.ptr + from, i - from);
        from = i + 1;
        char b[6] = { '\\', (char)c };
        proven_size_t n = 2;
        if (c == '\n') b[1] = 'n';
        else if (c == '\t') b[1] = 't';
        else if (c == '\r') b[1] = 'r';
        else if (c < 0x20) {
            b[1] = 'u';
            b[2] = b[3] = '0';
            b[4] = HEX[c >> 4];
            b[5] = HEX[c & 15];
            n = 6;
        }
        put(w, b, n);
    }
    if (from < s.size) put(w, s.ptr + from, s.size - from);
    put_z(w, "\"");
}
static void put_blob(proven_tdb_text_t *w, proven_mem_view_t s) {
    proven_byte_t b[1024];
    put_z(w, "\"");
    for (proven_size_t at = 0; at < s.size && PROVEN_IS_OK(w->err);) {
        const proven_size_t left = s.size - at, k = left < 768 ? left : 768; /* a multiple of 3, but for the last */
        proven_size_t n = 0;
        w->err = proven_base64_encode((proven_mem_view_t){ .ptr = s.ptr + at, .size = k }, b, sizeof b, &n);
        put(w, b, n);
        at += k;
    }
    put_z(w, "\"");
}
static void put_double(proven_tdb_text_t *w, double d) {
    if (d - d != 0) { /* an infinity; there are no NaN here */
        put_z(w, d < 0 ? "\"-inf\"" : "\"inf\"");
        return;
    }
    char b[64];
    proven_size_t n = 0;
    const proven_err_t e = proven_float_format_f64_policy(b, sizeof b, d, PROVEN_FLOAT_FORMAT_POLICY_RYU, proven_float_format_options_shortest(), &n);
    if (PROVEN_IS_OK(w->err)) w->err = e;
    put(w, b, n);
    bool point = false;
    for (proven_size_t i = 0; i < n; ++i) point |= b[i] == '.' || b[i] == 'e';
    if (!point) put_z(w, ".0"); /* many programs read "-0" and "5" as integers, and lose the sign of the first */
}
static void put_cell(proven_tdb_text_t *w, const proven_tdb_col_t *c, proven_u32 pos) {
    const proven_u64 v = tdb_words(&c->cells)[pos];
    if (tdb_is_null(c, pos)) put_z(w, "null");
    else if (c->kind == PROVEN_TDB_BOOL) put_z(w, v ? "true" : "false");
    else if (c->kind == PROVEN_TDB_TEXT) put_string(w, tdb_cell_bytes(c, pos));
    else if (c->kind == PROVEN_TDB_BLOB) put_blob(w, tdb_cell_bytes(c, pos));
    else if (c->kind == PROVEN_TDB_F64) {
        double d;
        proven_sys_mem_copy(&d, &v, sizeof d);
        put_double(w, d);
    } else {
        const bool minus = v >> 63;
        if (minus) put_z(w, "-");
        put_u64(w, minus ? 0 - v : v);
    }
}
static void put_table(proven_tdb_text_t *w, const proven_tdb_table_t *t) {
    put_z(w, "{\"table\":");
    put_string(w, (proven_mem_view_t){ .ptr = t->name.p, .size = t->name_len });
    put_z(w, ",\"id\":");
    put_u64(w, t->id);
    put_z(w, ",\"next_row\":");
    put_u64(w, t->next_row);
    put_z(w, ",\"columns\":[");
    for (proven_u32 i = 0; i < t->ncols; ++i) {
        const proven_tdb_col_t *c = &tdb_cols(t)[i];
        put_z(w, i ? ",{\"name\":" : "{\"name\":");
        put_string(w, (proven_mem_view_t){ .ptr = c->name.p, .size = c->name_len });
        put_z(w, ",\"kind\":\"");
        put_z(w, KINDS[c->kind]);
        put_z(w, "\"");
        if (c->flags & PROVEN_TDB_NULLABLE) put_z(w, ",\"nullable\":true");
        if (c->flags & PROVEN_TDB_UNIQUE) put_z(w, ",\"unique\":true");
        else if (c->flags & PROVEN_TDB_HASH) put_z(w, ",\"hash\":true");
        put_z(w, "}");
    }
    put_z(w, "]}\n");
    for (proven_u32 pos = 0; pos < t->nrows && PROVEN_IS_OK(w->err); ++pos) {
        if (tdb_bit(&t->dead, pos)) continue;
        put_z(w, "[");
        put_u64(w, tdb_words(&t->row_ids)[pos]);
        for (proven_u32 i = 0; i < t->ncols; ++i) {
            put_z(w, ",");
            put_cell(w, &tdb_cols(t)[i], pos);
        }
        put_z(w, "]\n");
    }
}

proven_err_t proven_tdb_export(proven_tdb_txn_t *t, proven_tdb_write_fn_t write, void *ctx) {
    if (!t || !write) return PROVEN_ERR_INVALID_ARG;
    if (!tdb_live(t)) return PROVEN_ERR_INVALID_STATE;
    proven_tdb_t *db = t->db;
    proven_tdb_text_t w = { .write = write, .ctx = ctx };
    w.err = proven_tdb_internal_reserve(db, &w.buf, TEXT_CHUNK, false);
    if (!PROVEN_IS_OK(w.err)) return w.err;
    put_z(&w, "{\"proven_db\":1,\"app_version\":");
    put_u64(&w, db->app_version);
    put_z(&w, ",\"next_table\":");
    put_u64(&w, db->next_table);
    put_z(&w, "}\n");
    proven_tdb_table_t *const *all = (proven_tdb_table_t *const *)(void *)db->tables.p;
    for (proven_size_t i = 0; i < db->ntables; ++i)
        if (!all[i]->dropped) put_table(&w, all[i]);
    put_z(&w, "{\"end\":true}\n");
    flush(&w);
    proven_tdb_internal_release(db, &w.buf);
    return w.err;
}

/* ---- reading a line ------------------------------------------------------------------------ */

/* The keys of every object, a bit each. */
enum { K_DB = 1, K_VERSION = 2, K_NEXT_TABLE = 4, K_TABLE = 8, K_ID = 16, K_NEXT_ROW = 32, K_COLUMNS = 64, K_END = 128,
       K_NAME = 256, K_KIND = 512, K_NULLABLE = 1024, K_HASH = 2048, K_UNIQUE = 4096 };

typedef struct {
    const proven_byte_t *p, *end;
    proven_tdb_mem_t     text; /* the line's strings, decoded: room for all of them, so that none moves */
    proven_size_t        used;
    proven_err_t         err;  /* the first; the cursor then stands at the end */
} proven_tdb_json_t;

static void fail(proven_tdb_json_t *j, proven_err_t e) {
    if (PROVEN_IS_OK(j->err)) j->err = e;
    j->p = j->end;
}
static void space(proven_tdb_json_t *j) {
    while (j->p < j->end && (*j->p == ' ' || *j->p == '\t' || *j->p == '\r')) ++j->p;
}
/* Is this the next character? Then it is taken. */
static bool take(proven_tdb_json_t *j, char c) {
    space(j);
    if (j->p == j->end || *j->p != (proven_byte_t)c) return false;
    ++j->p;
    return true;
}
static void need(proven_tdb_json_t *j, char c) {
    if (!take(j, c)) fail(j, PROVEN_ERR_INVALID_FORMAT);
}
static bool word(proven_tdb_json_t *j, const char *s, proven_size_t n) {
    space(j);
    if ((proven_size_t)(j->end - j->p) < n || proven_sys_mem_cmp(j->p, s, n) != 0) return false;
    j->p += n;
    return true;
}
static bool is(proven_u8str_view_t s, const char *z) {
    proven_size_t n = 0;
    while (z[n]) ++n;
    return s.size == n && (!n || proven_sys_mem_cmp(s.ptr, z, n) == 0);
}
static bool truth(proven_tdb_json_t *j) {
    if (word(j, "true", 4)) return true;
    if (!word(j, "false", 5)) fail(j, PROVEN_ERR_INVALID_FORMAT);
    return false;
}

static proven_u32 hex4(proven_tdb_json_t *j) {
    if (j->end - j->p < 4) {
        fail(j, PROVEN_ERR_INVALID_FORMAT);
        return 0;
    }
    proven_u32 v = 0;
    for (int i = 0; i < 4; ++i) {
        const proven_u32 c = *j->p++, low = c | 0x20;
        const proven_u32 d = c >= '0' && c <= '9' ? c - '0' : low >= 'a' && low <= 'f' ? low - 'a' + 10 : 16;
        if (d == 16) {
            fail(j, PROVEN_ERR_INVALID_FORMAT);
            return 0;
        }
        v = v << 4 | d;
    }
    return v;
}
/* After "\u": one character, its other half included. */
static proven_size_t escaped(proven_tdb_json_t *j, proven_byte_t *out) {
    proven_u32 c = hex4(j);
    if (c >= 0xd800 && c < 0xdc00) {
        const bool more = j->end - j->p >= 2 && j->p[0] == '\\' && j->p[1] == 'u';
        if (more) j->p += 2;
        const proven_u32 low = more ? hex4(j) : 0;
        c = low >= 0xdc00 && low < 0xe000 ? 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00) : 0xd800;
    }
    if (c >= 0xd800 && c < 0xe000) {
        fail(j, PROVEN_ERR_INVALID_ENCODING);
        return 0;
    }
    if (c < 0x80) {
        out[0] = (proven_byte_t)c;
        return 1;
    }
    const proven_size_t n = c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
    for (proven_size_t i = n - 1; i; --i, c >>= 6) out[i] = (proven_byte_t)(0x80 | (c & 0x3f));
    out[0] = (proven_byte_t)((n == 2 ? 0xc0 : n == 3 ? 0xe0 : 0xf0) | c);
    return n;
}
/* No longer than it was in the line. Whether it is UTF-8 is looked at by whoever stores it. */
static proven_u8str_view_t string(proven_tdb_json_t *j) {
    need(j, '"');
    proven_byte_t *out = j->text.p + j->used;
    proven_size_t n = 0;
    for (;;) {
        if (j->p == j->end || *j->p < 0x20) {
            fail(j, PROVEN_ERR_INVALID_FORMAT);
            return (proven_u8str_view_t){ 0 };
        }
        const proven_byte_t c = *j->p++;
        if (c == '"') break;
        if (c != '\\') {
            out[n++] = c;
            continue;
        }
        const proven_byte_t x = j->p < j->end ? *j->p++ : 0;
        switch (x) {
            case '"': case '\\': case '/': out[n++] = x; break;
            case 'b': out[n++] = '\b'; break;
            case 'f': out[n++] = '\f'; break;
            case 'n': out[n++] = '\n'; break;
            case 'r': out[n++] = '\r'; break;
            case 't': out[n++] = '\t'; break;
            case 'u': n += escaped(j, out + n); break;
            default: fail(j, PROVEN_ERR_INVALID_FORMAT);
        }
    }
    j->used += n;
    return (proven_u8str_view_t){ .ptr = out, .size = n };
}

/* A number as JSON writes it; `*whole` when it has no point and no exponent. */
static proven_u8str_view_t number(proven_tdb_json_t *j, bool *whole) {
    space(j);
    const proven_byte_t *p = j->p, *const end = j->end;
#define DIGIT(q) ((q) < end && *(q) >= '0' && *(q) <= '9')
    bool good = true;
    *whole = true;
    if (p < end && *p == '-') ++p;
    good = DIGIT(p);
    if (good && *p == '0') ++p;
    else while (DIGIT(p)) ++p;
    if (good && p < end && *p == '.') {
        *whole = false;
        good = DIGIT(p + 1);
        for (++p; DIGIT(p);) ++p;
    }
    if (good && p < end && (*p | 0x20) == 'e') {
        *whole = false;
        if (++p < end && (*p == '+' || *p == '-')) ++p;
        good = DIGIT(p);
        while (DIGIT(p)) ++p;
    }
#undef DIGIT
    if (!good) {
        fail(j, PROVEN_ERR_INVALID_FORMAT);
        return (proven_u8str_view_t){ 0 };
    }
    const proven_u8str_view_t s = { .ptr = j->p, .size = (proven_size_t)(p - j->p) };
    j->p = p;
    return s;
}
/* An integer of at most `most`, or down to -`least`. */
static proven_u64 integer(proven_tdb_json_t *j, proven_u64 most, proven_u64 least) {
    bool whole;
    const proven_u8str_view_t s = number(j, &whole);
    const bool minus = s.size && s.ptr[0] == '-';
    proven_u64 v = 0;
    if (!whole) fail(j, PROVEN_ERR_INVALID_FORMAT);
    for (proven_size_t i = minus; whole && i < s.size; ++i) {
        const proven_u64 d = (proven_u64)(s.ptr[i] - '0'), max = minus ? least : most;
        if (v > (max - (d < max ? d : max)) / 10 || (d > max)) {
            fail(j, PROVEN_ERR_INVALID_FORMAT);
            return 0;
        }
        v = v * 10 + d;
    }
    return minus ? 0 - v : v;
}

static proven_tdb_value_t value(proven_tdb_json_t *j, proven_tdb_kind_t kind) {
    if (word(j, "null", 4)) return proven_tdb_null();
    switch (kind) {
        case PROVEN_TDB_BOOL: return proven_tdb_bool(truth(j));
        case PROVEN_TDB_I64: return proven_tdb_i64((proven_i64)integer(j, 0x7fffffffffffffffu, 0x8000000000000000u));
        case PROVEN_TDB_TEXT: return proven_tdb_text(string(j));
        case PROVEN_TDB_BLOB: {
            const proven_u8str_view_t s = string(j);
            proven_byte_t *out = j->text.p + j->used;
            proven_size_t n = 0;
            if (s.size && !PROVEN_IS_OK(proven_base64_decode((proven_mem_view_t){ .ptr = s.ptr, .size = s.size }, out, j->text.cap - j->used, &n)))
                fail(j, PROVEN_ERR_INVALID_FORMAT);
            j->used += n;
            return proven_tdb_blob((proven_mem_view_t){ .ptr = out, .size = n });
        }
        default: break;
    }
    space(j);
    if (j->p < j->end && *j->p == '"') {
        const proven_u8str_view_t s = string(j);
        const proven_parse_f64_result_t inf = proven_parse_f64_ascii(s);
        if (!is(s, "inf") && !is(s, "-inf")) fail(j, PROVEN_ERR_INVALID_FORMAT);
        return proven_tdb_f64(inf.val);
    }
    bool whole;
    const proven_u8str_view_t s = number(j, &whole);
    const proven_parse_f64_result_t r = proven_parse_f64_ascii(s);
    if (!PROVEN_IS_OK(r.err) || r.consumed != s.size) fail(j, PROVEN_ERR_INVALID_FORMAT); /* past every double, too */
    return proven_tdb_f64(r.val);
}

/* ---- reading the text ---------------------------------------------------------------------- */

typedef struct {
    proven_tdb_txn_t         *t;
    proven_tdb_import_mode_t  mode;
    proven_tdb_import_info_t  info;
    proven_tdb_json_t         j;
    bool                      whole; /* the database was new: it takes the text's numbers */
    proven_u32                table; /* the one whose rows come; 0 before the first */
    proven_u32                n;     /* the text's columns of it, */
    proven_u32                to[PROVEN_TDB_MAX_COLUMNS]; /* each one's number in the table, */
    proven_tdb_kind_t         kind[PROVEN_TDB_MAX_COLUMNS]; /* and its kind */
    proven_u64                last, next_row;
    bool                      unnumbered;
    proven_tdb_column_t       columns[PROVEN_TDB_MAX_COLUMNS];
    proven_tdb_value_t        values[PROVEN_TDB_MAX_COLUMNS];
} proven_tdb_import_t;

typedef struct {
    unsigned            seen;
    proven_u64          number[3]; /* version, or id; next_table, or next_row; "proven_db" */
    proven_u8str_view_t name;
    proven_size_t       ncolumns;
} proven_tdb_line_t;

static unsigned key(proven_tdb_json_t *j, unsigned allowed, unsigned *seen) {
    static const char *const KEYS[] = { "proven_db", "app_version", "next_table", "table", "id", "next_row", "columns", "end",
                                        "name", "kind", "nullable", "hash", "unique" };
    const proven_u8str_view_t s = string(j);
    for (unsigned i = 0; i < sizeof KEYS / sizeof *KEYS; ++i) {
        const unsigned bit = 1u << i;
        if (!is(s, KEYS[i]) || !(allowed & bit) || (*seen & bit)) continue;
        *seen |= bit;
        need(j, ':');
        return bit;
    }
    fail(j, PROVEN_ERR_INVALID_FORMAT); /* unknown, out of place or given twice */
    return 0;
}

static void read_column(proven_tdb_json_t *j, proven_tdb_column_t *c) {
    *c = (proven_tdb_column_t){ 0 };
    unsigned seen = 0;
    need(j, '{');
    do {
        const unsigned k = key(j, K_NAME | K_KIND | K_NULLABLE | K_HASH | K_UNIQUE, &seen);
        if (k == K_NAME) c->name = string(j);
        else if (k == K_KIND) {
            const proven_u8str_view_t s = string(j);
            for (int i = PROVEN_TDB_BOOL; i <= PROVEN_TDB_BLOB; ++i)
                if (is(s, KINDS[i])) c->kind = (proven_tdb_kind_t)i;
        } else if (k && truth(j)) c->flags |= k == K_NULLABLE ? PROVEN_TDB_NULLABLE : k == K_HASH ? PROVEN_TDB_HASH : PROVEN_TDB_UNIQUE;
    } while (take(j, ','));
    need(j, '}');
    if (!(seen & K_NAME) || c->kind == PROVEN_TDB_NULL) fail(j, PROVEN_ERR_INVALID_FORMAT);
}

/* An object: the keys in any order, as a program that sorts them leaves them. */
static proven_tdb_line_t read_object(proven_tdb_import_t *im) {
    proven_tdb_json_t *j = &im->j;
    proven_tdb_line_t l = { 0 };
    do {
        switch (key(j, K_DB | K_VERSION | K_NEXT_TABLE | K_TABLE | K_ID | K_NEXT_ROW | K_COLUMNS | K_END, &l.seen)) {
            case K_DB: l.number[2] = integer(j, 0xffffffffu, 0); break;
            case K_VERSION: l.number[0] = integer(j, 0xffffffffu, 0); break;
            case K_NEXT_TABLE: l.number[1] = integer(j, 0xffffffffu, 0); break;
            case K_TABLE: l.name = string(j); break;
            case K_ID: l.number[0] = integer(j, 0xfffffffeu, 0); break;
            case K_NEXT_ROW: l.number[1] = integer(j, 0xffffffffffffffffu, 0); break;
            case K_COLUMNS:
                need(j, '[');
                do {
                    if (l.ncolumns == PROVEN_TDB_MAX_COLUMNS) fail(j, PROVEN_ERR_INVALID_FORMAT);
                    else read_column(j, &im->columns[l.ncolumns++]);
                } while (take(j, ','));
                need(j, ']');
                break;
            case K_END:
                if (!truth(j)) fail(j, PROVEN_ERR_INVALID_FORMAT);
                break;
            default: break;
        }
    } while (take(j, ','));
    need(j, '}');
    space(j);
    if (j->p != j->end) fail(j, PROVEN_ERR_INVALID_FORMAT);
    return l;
}

/* After the last row of a table: numbers its text had given out stay given out. */
static proven_err_t end_table(proven_tdb_import_t *im) {
    if (!im->table || im->mode == PROVEN_TDB_IMPORT_RENUMBER) return PROVEN_OK;
    const proven_tdb_table_t *t = proven_tdb_internal_table(im->t->db, im->table);
    return im->next_row > t->next_row ? proven_tdb_internal_next(im->t, im->table, im->next_row) : PROVEN_OK;
}

static proven_err_t begin_table(proven_tdb_import_t *im, const proven_tdb_line_t *l) {
    proven_err_t e = end_table(im);
    if (!PROVEN_IS_OK(e)) return e;
    im->n = (proven_u32)l->ncolumns;
    im->last = 0;
    im->unnumbered = false;
    im->next_row = l->number[1];
    e = proven_tdb_table(im->t, l->name, &im->table);
    if (e == PROVEN_ERR_NOT_FOUND) {
        if (l->number[0] > im->t->db->next_table) e = proven_tdb_internal_next(im->t, 0, l->number[0]);
        else e = PROVEN_OK;
        if (PROVEN_IS_OK(e)) e = proven_tdb_create_table(im->t, l->name, im->columns, im->n, &im->table);
        ++im->info.tables;
    }
    unsigned char taken[PROVEN_TDB_MAX_COLUMNS] = { 0 };
    for (proven_u32 i = 0; i < im->n && PROVEN_IS_OK(e); ++i) {
        proven_tdb_column_t c;
        if (!PROVEN_IS_OK(e = proven_tdb_column(im->t, im->table, im->columns[i].name, &im->to[i])) ||
            !PROVEN_IS_OK(e = proven_tdb_column_info(im->t, im->table, im->to[i], &c)))
            break;
        im->kind[i] = c.kind;
        if (c.kind != im->columns[i].kind || taken[im->to[i]]++) e = PROVEN_ERR_INVALID_ARG;
    }
    return e;
}

static proven_err_t read_row(proven_tdb_import_t *im) {
    proven_tdb_json_t *j = &im->j;
    if (!im->table) return PROVEN_ERR_INVALID_FORMAT;
    const proven_tdb_table_t *t = proven_tdb_internal_table(im->t->db, im->table);
    proven_u64 row = 0;
    if (word(j, "null", 4)) im->unnumbered = true;
    else {
        row = integer(j, 0xfffffffffffffffeu, 0);
        if (row <= im->last || im->unnumbered) fail(j, PROVEN_ERR_INVALID_FORMAT);
        im->last = row;
    }
    for (proven_u32 i = 0; i < t->ncols; ++i) im->values[i] = proven_tdb_null();
    for (proven_u32 i = 0; i < im->n; ++i) {
        need(j, ',');
        im->values[im->to[i]] = value(j, im->kind[i]);
    }
    need(j, ']');
    space(j);
    if (j->p != j->end) fail(j, PROVEN_ERR_INVALID_FORMAT);
    if (!PROVEN_IS_OK(j->err)) return j->err;

    if (im->mode == PROVEN_TDB_IMPORT_RENUMBER) row = 0;
    proven_err_t e = PROVEN_OK;
    if (row && row < t->next_row && im->mode != PROVEN_TDB_IMPORT_STRICT) {
        proven_u32 pos;
        if (!proven_tdb_internal_position(t, row, &pos)) ++im->info.gone;
        else if (im->mode == PROVEN_TDB_IMPORT_SKIP) ++im->info.skipped;
        else {
            for (proven_u32 i = 0; i < im->n && PROVEN_IS_OK(e); ++i) e = proven_tdb_set(im->t, im->table, row, im->to[i], im->values[im->to[i]]);
            ++im->info.replaced;
        }
        return e;
    }
    ++im->info.inserted;
    return row ? proven_tdb_insert_as(im->t, im->table, row, im->values, t->ncols) : proven_tdb_insert(im->t, im->table, im->values, t->ncols, NULL);
}

static proven_err_t read_text(proven_tdb_import_t *im, proven_u8str_view_t text) {
    proven_tdb_t *db = im->t->db;
    proven_tdb_json_t *j = &im->j;
    bool begun = false, ended = false;
    proven_u64 next_table = 0;
    const proven_byte_t *p = text.ptr, *const end = text.size ? p + text.size : p;
    if (text.size >= 3 && proven_sys_mem_cmp(p, "\xef\xbb\xbf", 3) == 0) p += 3;
    while (p != end) {
        const proven_byte_t *stop = proven_sys_mem_chr(p, '\n', (proven_size_t)(end - p));
        if (!stop) stop = end;
        ++im->info.line;
        j->p = p;
        j->end = stop;
        j->used = 0;
        const proven_size_t len = (proven_size_t)(stop - p);
        p = stop == end ? end : stop + 1;
        space(j);
        if (j->p == j->end) continue;
        /* Every string decoded, and every blob after its Base64. */
        if (len > PROVEN_SIZE_MAX / 2 - 8) return PROVEN_ERR_NOMEM;
        proven_err_t e = proven_tdb_internal_reserve(db, &j->text, 2 * len + 8, false);
        if (!PROVEN_IS_OK(e)) return e;
        if (ended) return PROVEN_ERR_INVALID_FORMAT;
        if (take(j, '[')) {
            if (!PROVEN_IS_OK(e = read_row(im))) return e;
            continue;
        }
        need(j, '{');
        const proven_tdb_line_t l = read_object(im);
        /* A later version may have keys this one does not know, but says so first. */
        if (!begun && (l.seen & K_DB) && l.number[2] > 1) return PROVEN_ERR_UNSUPPORTED;
        if (!PROVEN_IS_OK(j->err)) return j->err;
        if (!begun) {
            if (!(l.seen & K_DB) || l.number[2] != 1 || (l.seen & ~(unsigned)(K_DB | K_VERSION | K_NEXT_TABLE))) return PROVEN_ERR_INVALID_FORMAT;
            begun = true;
            im->info.app_version = (proven_u32)l.number[0];
            next_table = l.number[1];
        } else if (l.seen & K_TABLE) {
            if ((l.seen & ~(unsigned)(K_TABLE | K_ID | K_NEXT_ROW | K_COLUMNS)) || !(l.seen & K_COLUMNS)) return PROVEN_ERR_INVALID_FORMAT;
            if (!PROVEN_IS_OK(e = begin_table(im, &l))) return e;
        } else if (l.seen == K_END) {
            if (!PROVEN_IS_OK(e = end_table(im))) return e;
            ended = true;
        } else return PROVEN_ERR_INVALID_FORMAT;
    }
    if (!ended) return PROVEN_ERR_INVALID_FORMAT;
    if (!im->whole) return PROVEN_OK;
    if (next_table > db->next_table) {
        const proven_err_t e = proven_tdb_internal_next(im->t, 0, next_table);
        if (!PROVEN_IS_OK(e)) return e;
    }
    return im->info.app_version && !db->app_version ? proven_tdb_set_app_version(im->t, im->info.app_version) : PROVEN_OK;
}

proven_err_t proven_tdb_import(proven_tdb_txn_t *t, proven_u8str_view_t text, proven_tdb_import_mode_t mode, proven_tdb_import_info_t *info) {
    if (info) *info = (proven_tdb_import_info_t){ 0 };
    if (!t || (text.size && !text.ptr) || (int)mode < PROVEN_TDB_IMPORT_STRICT || mode > PROVEN_TDB_IMPORT_RENUMBER) return PROVEN_ERR_INVALID_ARG;
    if (!tdb_live(t) || !t->write) return PROVEN_ERR_INVALID_STATE;
    proven_tdb_t *db = t->db;
    proven_tdb_mem_t m = { 0 };
    proven_err_t e = proven_tdb_internal_reserve(db, &m, sizeof(proven_tdb_import_t), false);
    if (!PROVEN_IS_OK(e)) return e;
    proven_tdb_import_t *im = (proven_tdb_import_t *)(void *)m.p;
    proven_sys_mem_zero(im, sizeof *im);
    im->t = t;
    im->mode = mode;
    proven_u32 first;
    im->whole = proven_tdb_next_table(t, 0, &first) == PROVEN_ERR_NOT_FOUND;
    const proven_size_t mark = db->nundo;
    e = read_text(im, text);
    if (!PROVEN_IS_OK(e)) {
        proven_tdb_internal_undo_to(db, mark);
        im->info = (proven_tdb_import_info_t){ .line = im->info.line };
    }
    if (info) *info = im->info;
    proven_tdb_internal_release(db, &im->j.text);
    proven_tdb_internal_release(db, &m);
    return e;
}
