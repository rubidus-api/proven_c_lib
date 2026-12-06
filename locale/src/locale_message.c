/* SPDX-License-Identifier: MIT */
#include "proven_internal_locale.h"

/* Messages in ICU MessageFormat's form (RFC-0066): one pass over the pattern, every branch read, the chosen one
 * written. Apostrophes as ICU's DOUBLE_OPTIONAL: '' is one, and one before { } | (and # in a plural) quotes. */

#define DEPTH 8

typedef enum { ARG_NONE, ARG_SIMPLE, ARG_PLURAL, ARG_ORDINAL, ARG_SELECT } parent_t;

typedef struct {
    const proven_byte_t *p;
    proven_size_t n, at;
    const proven_locale_t *l;              /* NULL: only checked */
    const proven_locale_msg_arg_t *args;
    proven_size_t nargs;
    loc_out_t out;
    proven_err_t err;                      /* the first; PROVEN_OK until then */
    proven_size_t err_at;
} msg_t;

/* The number a # stands for: its text in ASCII, and its sign apart. */
typedef struct { bool on; proven_u64 whole, frac; int scale; bool minus; } hash_t;

static proven_u8str_view_t view(const proven_byte_t *p, proven_size_t n) { return (proven_u8str_view_t){ .ptr = p, .size = n }; }

static void fail_at(msg_t *m, proven_err_t e, proven_size_t at) {
    if (m->err == PROVEN_OK) { m->err = e; m->err_at = at; }
}
static void fail(msg_t *m, proven_err_t e) { fail_at(m, e, m->at); }
static int peek(const msg_t *m) { return m->at < m->n ? m->p[m->at] : -1; }
static void space(msg_t *m) {
    while (m->at < m->n && (m->p[m->at] == ' ' || m->p[m->at] == '\t' || m->p[m->at] == '\n' || m->p[m->at] == '\r')) m->at++;
}
static bool word_char(int c, bool first) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (!first && ((c >= '0' && c <= '9') || c == '-'));
}
static proven_u8str_view_t word(msg_t *m) {
    const proven_size_t from = m->at;
    if (peek(m) >= '0' && peek(m) <= '9') { while (peek(m) >= '0' && peek(m) <= '9') m->at++; }
    else while (word_char(peek(m), m->at == from)) m->at++;
    return view(m->p + from, m->at - from);
}
static bool is(proven_u8str_view_t v, const char *s) {
    proven_size_t k = 0;
    for (; s[k]; ++k) if (k >= v.size || v.ptr[k] != (proven_byte_t)s[k]) return false;
    return k == v.size;
}
static bool same(proven_u8str_view_t a, proven_u8str_view_t b) {
    if (a.size != b.size) return false;
    for (proven_size_t k = 0; k < a.size; ++k) if (a.ptr[k] != b.ptr[k]) return false;
    return true;
}

static void put(msg_t *m, bool emit, proven_u8str_view_t v) { if (emit && m->l) loc_put(&m->out, v); }

/* --- numbers --- */

static const proven_u64 tens[19] = { 1, 10, 100, 1000, 10000, 100000, 1000000, 10000000, 100000000, 1000000000, 10000000000ull,
    100000000000ull, 1000000000000ull, 10000000000000ull, 100000000000000ull, 1000000000000000ull, 10000000000000000ull,
    100000000000000000ull, 1000000000000000000ull };

static void put_digits(msg_t *m, const proven_numfmt_t *f, proven_u64 v, int width) {
    proven_byte_t d[20];
    int n = 0;
    do { d[n++] = (proven_byte_t)(v % 10); v /= 10; } while (v);
    while (n < width && n < 20) d[n++] = 0;
    const proven_size_t w = f->digits.size / 10;
    while (n > 0) {
        const proven_byte_t k = d[--n], ascii = (proven_byte_t)('0' + k);
        loc_put(&m->out, w ? view(f->digits.ptr + k * w, w) : view(&ascii, 1));
    }
}

static void put_number(msg_t *m, bool emit, const hash_t *h) {
    if (!emit || !m->l) return;
    const proven_numfmt_t f = proven_locale_numfmt(m->l);
    proven_byte_t b[96];
    proven_size_t n = 0;
    proven_err_t e = proven_numfmt_u64(&f, h->whole, (proven_mem_mut_t){ .ptr = b, .size = sizeof b }, &n);
    if (e != PROVEN_OK) { fail(m, e); return; }
    if (h->minus && (h->whole || h->frac)) loc_put(&m->out, f.minus.size ? f.minus : view((const proven_byte_t *)"-", 1));
    loc_put(&m->out, view(b, n));
    if (h->scale > 0) {
        loc_put(&m->out, f.decimal.size ? f.decimal : view((const proven_byte_t *)".", 1));
        put_digits(m, &f, h->frac, h->scale);
    }
}

/* An argument as a number: whole and fraction, or false for one that is not a number. */
static bool as_number(const proven_locale_msg_arg_t *a, hash_t *h) {
    *h = (hash_t){ .on = true };
    if (a->kind == PROVEN_LOCALE_MSG_INT) {
        h->minus = a->v.i < 0;
        h->whole = h->minus ? (proven_u64)0 - (proven_u64)a->v.i : (proven_u64)a->v.i;
        return true;
    }
    if (a->kind != PROVEN_LOCALE_MSG_DEC || a->v.dec.scale < 0 || a->v.dec.scale > 18) return false;
    const proven_u64 mag = a->v.dec.digits < 0 ? (proven_u64)0 - (proven_u64)a->v.dec.digits : (proven_u64)a->v.dec.digits;
    h->minus = a->v.dec.digits < 0;
    h->scale = a->v.dec.scale;
    h->whole = mag / tens[h->scale];
    h->frac = mag % tens[h->scale];
    return true;
}

/* h less `offset`, keeping its scale; false when it does not fit. */
static bool less(hash_t *h, proven_i64 offset) {
    if (offset == 0) return true;
    /* As a signed count of the smallest unit. */
    const proven_u64 unit = tens[h->scale];
    if (h->whole > (proven_u64)0x7fffffffffffffff / unit) return false;
    const proven_u64 mag = h->whole * unit + h->frac;
    if (mag > (proven_u64)0x7fffffffffffffff) return false;
    proven_i64 v = h->minus ? -(proven_i64)mag : (proven_i64)mag, o;
    if (PROVEN_CKD_MUL(&o, offset, (proven_i64)unit) || PROVEN_CKD_SUB(&v, v, o)) return false;
    h->minus = v < 0;
    const proven_u64 r = h->minus ? (proven_u64)0 - (proven_u64)v : (proven_u64)v;
    h->whole = r / unit;
    h->frac = r % unit;
    return true;
}

/* The number as ASCII for the plural rules: "1.50". */
static proven_size_t number_text(const hash_t *h, proven_byte_t out[48]) {
    proven_byte_t d[20];
    proven_size_t n = 0, k = 0;
    proven_u64 v = h->whole;
    do { d[k++] = (proven_byte_t)('0' + v % 10); v /= 10; } while (v);
    while (k) out[n++] = d[--k];
    if (h->scale > 0) {
        out[n++] = '.';
        v = h->frac;
        for (int i = h->scale; i > 0; --i) { out[n + (proven_size_t)i - 1] = (proven_byte_t)('0' + v % 10); v /= 10; }
        n += (proven_size_t)h->scale;
    }
    return n;
}

/* --- the pattern --- */

static const proven_locale_msg_arg_t *find(msg_t *m, proven_u8str_view_t name) {
    if (!m->l) return (void *)0;
    if (name.size && name.ptr[0] >= '0' && name.ptr[0] <= '9') {
        proven_size_t k = 0;
        for (proven_size_t i = 0; i < name.size; ++i) {
            if (k > m->nargs) return (void *)0;
            k = k * 10 + (proven_size_t)(name.ptr[i] - '0');
        }
        return k < m->nargs ? &m->args[k] : (void *)0;
    }
    for (proven_size_t k = 0; k < m->nargs; ++k) if (same(m->args[k].name, name)) return &m->args[k];
    return (void *)0;
}

static void message(msg_t *m, int depth, bool emit, parent_t parent, const hash_t *hash);

/* A branch: '{' message '}'. */
static void branch(msg_t *m, int depth, bool emit, parent_t parent, const hash_t *hash) {
    space(m);
    if (peek(m) != '{') { fail(m, PROVEN_ERR_INVALID_FORMAT); return; }
    m->at++;
    message(m, depth + 1, emit, parent, hash);
    if (m->err != PROVEN_OK) return;
    if (peek(m) != '}') { fail(m, PROVEN_ERR_INVALID_FORMAT); return; }
    m->at++;
}

/* plural, selectordinal or select, after its type's comma; ends at the argument's '}'. */
static void choose(msg_t *m, int depth, bool emit, parent_t kind, const proven_locale_msg_arg_t *a) {
    hash_t h = { 0 };
    proven_i64 offset = 0;
    proven_locale_plural_t form = PROVEN_LOCALE_PLURAL_OTHER;
    proven_u8str_view_t text = { 0 };
    const bool live = emit && m->l;
    space(m);
    if (kind != ARG_SELECT && m->n - m->at >= 7 && is(view(m->p + m->at, 7), "offset:")) {
        m->at += 7;
        space(m);
        const proven_size_t was = m->at;
        const proven_u8str_view_t w = word(m);
        if (!w.size || w.ptr[0] < '0' || w.ptr[0] > '9' || w.size > 15) { fail_at(m, PROVEN_ERR_INVALID_FORMAT, was); return; }
        for (proven_size_t i = 0; i < w.size; ++i) offset = offset * 10 + (w.ptr[i] - '0');
    }
    if (live) {
        if (kind == ARG_SELECT) {
            if (a->kind != PROVEN_LOCALE_MSG_TEXT) { fail(m, PROVEN_ERR_INVALID_ARG); return; }
            text = a->v.text;
        } else {
            if (!as_number(a, &h)) { fail(m, PROVEN_ERR_INVALID_ARG); return; }
        }
    }
    hash_t shown = h;
    if (live && kind != ARG_SELECT) {
        if (!less(&shown, offset)) { fail(m, PROVEN_ERR_INVALID_ARG); return; }
        proven_byte_t t[48];
        const proven_size_t tn = number_text(&shown, t);
        if (proven_locale_plural(m->l, view(t, tn), kind == ARG_ORDINAL, &form) != PROVEN_OK) form = PROVEN_LOCALE_PLURAL_OTHER;
    }
    /* Two passes over the branches: an exact one (=n) wins over a form. Read once, remembering where each is. */
    const proven_size_t from = m->at;
    int pick = -1, pick_form = -1, other = -1, count = 0;
    for (;;) {
        space(m);
        if (peek(m) == '}') break;
        if (peek(m) < 0) { fail(m, PROVEN_ERR_INVALID_FORMAT); return; }
        bool exact = false;
        proven_u8str_view_t sel;
        const proven_size_t was = m->at;
        if (kind != ARG_SELECT && peek(m) == '=') {
            m->at++;
            const bool neg = peek(m) == '-';
            if (neg) m->at++;
            sel = word(m);
            if (!sel.size || sel.ptr[0] < '0' || sel.ptr[0] > '9') { fail_at(m, PROVEN_ERR_INVALID_FORMAT, was + 1 + neg); return; }
            /* =n with a fraction: "=1.5" */
            proven_u64 whole = 0, frac = 0;
            int scale = 0;
            for (proven_size_t i = 0; i < sel.size; ++i) { if (whole > 99999999999999999ull) { fail(m, PROVEN_ERR_INVALID_FORMAT); return; } whole = whole * 10 + (sel.ptr[i] - '0'); }
            if (peek(m) == '.') {
                m->at++;
                const proven_u8str_view_t fr = word(m);
                if (!fr.size || fr.size > 18 || fr.ptr[0] < '0' || fr.ptr[0] > '9') { fail(m, PROVEN_ERR_INVALID_FORMAT); return; }
                for (proven_size_t i = 0; i < fr.size; ++i) frac = frac * 10 + (fr.ptr[i] - '0');
                scale = (int)fr.size;
            }
            if (live && pick < 0) {
                /* the value before the offset, compared as numbers: =1 matches 1.0 */
                hash_t x = h;
                int s = x.scale > scale ? x.scale : scale;
                const proven_u64 a1 = x.frac * tens[s - x.scale], b1 = frac * tens[s - scale];
                const bool zero = whole == 0 && frac == 0 && x.whole == 0 && x.frac == 0;
                if ((zero || neg == x.minus) && x.whole == whole && a1 == b1) pick = count;
            }
            exact = true;
        } else {
            sel = word(m);
            if (!sel.size || (sel.ptr[0] >= '0' && sel.ptr[0] <= '9')) { fail_at(m, PROVEN_ERR_INVALID_FORMAT, was); return; }
        }
        if (!exact) {
            if (is(sel, "other")) { if (other < 0) other = count; }
            else if (kind == ARG_SELECT) { if (live && pick_form < 0 && same(sel, text)) pick_form = count; }
            else {
                static const char *const names[5] = { "zero", "one", "two", "few", "many" };
                int f = -1;
                for (int k = 0; k < 5; ++k) if (is(sel, names[k])) f = k;
                if (f < 0) { fail_at(m, PROVEN_ERR_INVALID_FORMAT, was); return; }
                if (live && pick_form < 0 && f == (int)form) pick_form = count;
            }
        }
        branch(m, depth, false, kind, (void *)0);
        if (m->err != PROVEN_OK) return;
        count++;
    }
    if (other < 0 || count == 0) { fail(m, PROVEN_ERR_INVALID_FORMAT); return; }
    if (!live) return;
    const int chosen = pick >= 0 ? pick : pick_form >= 0 ? pick_form : other;
    /* Again from the first, writing the chosen one. */
    const proven_size_t end = m->at;
    m->at = from;
    for (int k = 0; k <= chosen; ++k) {
        space(m);
        if (peek(m) == '=') m->at++;
        if (peek(m) == '-') m->at++;
        (void)word(m);
        if (peek(m) == '.') { m->at++; (void)word(m); }
        if (k < chosen) branch(m, depth, false, kind, (void *)0);
        else branch(m, depth, true, kind, &shown);
    }
    m->at = end;
}

static void argument(msg_t *m, int depth, bool emit) {
    m->at++;                                   /* '{' */
    space(m);
    const proven_u8str_view_t name = word(m);
    if (!name.size) { fail(m, PROVEN_ERR_INVALID_FORMAT); return; }
    space(m);
    const proven_locale_msg_arg_t *a = find(m, name);
    const bool live = emit && m->l;
    if (live && !a) { fail(m, PROVEN_ERR_NOT_FOUND); return; }
    proven_u8str_view_t type = { 0 }, style = { 0 };
    if (peek(m) == ',') {
        m->at++;
        space(m);
        type = word(m);
        space(m);
        if (is(type, "plural") || is(type, "selectordinal") || is(type, "select")) {
            if (peek(m) != ',') { fail(m, PROVEN_ERR_INVALID_FORMAT); return; }
            m->at++;
            if (depth >= DEPTH) { fail(m, PROVEN_ERR_INVALID_FORMAT); return; }
            choose(m, depth, emit, is(type, "plural") ? ARG_PLURAL : is(type, "select") ? ARG_SELECT : ARG_ORDINAL, a);
            if (m->err != PROVEN_OK) return;
            m->at++;                           /* '}', which choose stopped at */
            return;
        }
        if (peek(m) == ',') {
            m->at++;
            space(m);
            style = word(m);
            if (!style.size) { fail(m, PROVEN_ERR_INVALID_FORMAT); return; }
            space(m);
        }
    }
    if (peek(m) != '}') { fail(m, PROVEN_ERR_INVALID_FORMAT); return; }
    /* What the type and style may be. */
    enum { T_BAD = -1, T_ANY, T_NUMBER, T_INTEGER, T_PERCENT, T_MONEY, T_DATE, T_TIME };
    int t = T_ANY, len = 2;                    /* date and time: medium unless said */
    if (!type.size) t = T_ANY;
    else if (is(type, "number")) t = !style.size ? T_NUMBER : is(style, "integer") ? T_INTEGER : is(style, "percent") ? T_PERCENT : T_BAD;
    else if (is(type, "money")) t = !style.size ? T_MONEY : T_BAD;
    else if (is(type, "date") || is(type, "time")) {
        static const char *const lens[4] = { "full", "long", "medium", "short" };
        if (style.size) { len = -1; for (int k = 0; k < 4; ++k) if (is(style, lens[k])) len = k; }
        t = is(type, "date") ? T_DATE : T_TIME;
        if (len < 0 || (t == T_TIME && len < 2)) t = T_BAD;
    } else t = T_BAD;
    if (t == T_BAD) { fail(m, PROVEN_ERR_INVALID_FORMAT); return; }
    m->at++;                                   /* '}' */
    if (!live) return;
    proven_byte_t b[512];
    proven_size_t n = 0;
    proven_err_t e = PROVEN_OK;
    const proven_mem_mut_t tmp = { .ptr = b, .size = sizeof b };
    hash_t h;
    switch (t) {
    case T_ANY:
        if (a->kind == PROVEN_LOCALE_MSG_TEXT) { put(m, true, a->v.text); return; }
        if (a->kind == PROVEN_LOCALE_MSG_DATE) { e = proven_locale_datetime(m->l, &a->v.date, PROVEN_LOCALE_DATE_SHORT, PROVEN_LOCALE_TIME_SHORT, tmp, &n); break; }
        if (a->kind == PROVEN_LOCALE_MSG_MONEY) { e = proven_locale_money(m->l, a->v.money.minor, a->v.money.code, PROVEN_LOCALE_MONEY_SYMBOL, tmp, &n); break; }
        [[fallthrough]];
    case T_NUMBER:
        if (!as_number(a, &h)) { fail(m, PROVEN_ERR_INVALID_ARG); return; }
        put_number(m, true, &h);
        return;
    case T_INTEGER:
        if (!as_number(a, &h)) { fail(m, PROVEN_ERR_INVALID_ARG); return; }
        if (h.scale > 0) {
            /* to the nearest, a half to the even one, as ICU */
            const proven_u64 half = tens[h.scale] / 2;
            if (h.frac > half || (h.frac == half && (h.whole & 1))) {
                if (h.whole == (proven_u64)-1) { fail(m, PROVEN_ERR_INVALID_ARG); return; }
                h.whole++;
            }
            h.frac = 0;
            h.scale = 0;
        }
        put_number(m, true, &h);
        return;
    case T_PERCENT:
        if (!as_number(a, &h)) { fail(m, PROVEN_ERR_INVALID_ARG); return; }
        {
            double v = (double)h.whole + (double)h.frac / (double)tens[h.scale];
            e = proven_locale_percent(m->l, h.minus ? -v : v, 0, tmp, &n);
        }
        break;
    case T_MONEY:
        if (a->kind != PROVEN_LOCALE_MSG_MONEY) { fail(m, PROVEN_ERR_INVALID_ARG); return; }
        e = proven_locale_money(m->l, a->v.money.minor, a->v.money.code, PROVEN_LOCALE_MONEY_SYMBOL, tmp, &n);
        break;
    case T_DATE:
        if (a->kind != PROVEN_LOCALE_MSG_DATE) { fail(m, PROVEN_ERR_INVALID_ARG); return; }
        e = proven_locale_date(m->l, &a->v.date, (proven_locale_date_style_t)len, tmp, &n);
        break;
    case T_TIME:
        if (a->kind != PROVEN_LOCALE_MSG_DATE) { fail(m, PROVEN_ERR_INVALID_ARG); return; }
        e = proven_locale_time(m->l, &a->v.date, len == 3 ? PROVEN_LOCALE_TIME_SHORT : PROVEN_LOCALE_TIME_SECONDS, tmp, &n);
        break;
    }
    if (e != PROVEN_OK) { fail(m, e); return; }
    put(m, true, view(b, n));
}

/* Text and arguments up to a '}' that is not its own, or the end. */
static void message(msg_t *m, int depth, bool emit, parent_t parent, const hash_t *hash) {
    const bool plural = parent == ARG_PLURAL || parent == ARG_ORDINAL;
    while (m->at < m->n && m->err == PROVEN_OK) {
        const proven_byte_t c = m->p[m->at];
        if (c == '\'') {
            const int next = m->at + 1 < m->n ? m->p[m->at + 1] : -1;
            if (next == '\'') { put(m, emit, view(m->p + m->at, 1)); m->at += 2; continue; }
            if (next == '{' || next == '}' || next == '|' || (plural && next == '#')) {
                /* quoted to the next lone apostrophe, or the end */
                m->at++;
                while (m->at < m->n) {
                    if (m->p[m->at] == '\'') {
                        if (m->at + 1 < m->n && m->p[m->at + 1] == '\'') { put(m, emit, view(m->p + m->at, 1)); m->at += 2; continue; }
                        m->at++;
                        break;
                    }
                    put(m, emit, view(m->p + m->at, 1));
                    m->at++;
                }
                continue;
            }
            put(m, emit, view(m->p + m->at, 1));
            m->at++;
            continue;
        }
        if (c == '{') { argument(m, depth, emit); continue; }
        if (c == '}') {
            if (depth == 0) fail(m, PROVEN_ERR_INVALID_FORMAT);
            return;
        }
        if (c == '#' && plural) {
            if (emit && hash) put_number(m, emit, hash);
            m->at++;
            continue;
        }
        put(m, emit, view(m->p + m->at, 1));
        m->at++;
    }
    if (depth > 0 && m->err == PROVEN_OK) fail(m, PROVEN_ERR_INVALID_FORMAT);       /* a branch not closed */
}

proven_err_t proven_locale_message(const proven_locale_t *l, proven_u8str_view_t pattern, const proven_locale_msg_arg_t *args, proven_size_t n,
                                   proven_mem_mut_t out, proven_size_t *written) {
    if (!l || !written || (!pattern.ptr && pattern.size) || (n && !args) || (!out.ptr && out.size)) return PROVEN_ERR_INVALID_ARG;
    /* The whole pattern first: one that is not well formed is that, whatever the arguments. */
    if (proven_locale_message_check(pattern, (void *)0) != PROVEN_OK) return PROVEN_ERR_INVALID_FORMAT;
    msg_t m = { .p = pattern.ptr, .n = pattern.size, .l = l, .args = args, .nargs = n, .out = { .p = out.ptr, .cap = out.size } };
    message(&m, 0, true, ARG_NONE, (void *)0);
    if (m.err != PROVEN_OK) return m.err;
    return loc_done(&m.out, written);
}

proven_err_t proven_locale_message_check(proven_u8str_view_t pattern, proven_size_t *error_at) {
    if (!pattern.ptr && pattern.size) return PROVEN_ERR_INVALID_ARG;
    msg_t m = { .p = pattern.ptr, .n = pattern.size };
    message(&m, 0, false, ARG_NONE, (void *)0);
    if (error_at) *error_at = m.err == PROVEN_OK ? 0 : m.err_at;
    return m.err;
}
