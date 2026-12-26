/* SPDX-License-Identifier: MIT */
#include "proven_internal_http_priority.h"

/*
 * The Priority field's value (RFC 9218 section 4): a Structured Fields dictionary, read in one
 * pass with nothing kept. Every type of value has to be read, since a key this side does not
 * know may have any of them and does not spoil the ones it knows.
 */

typedef struct { const proven_byte_t *p; proven_size_t n, at; } sf_t;

typedef enum { SF_OTHER = 0, SF_INTEGER, SF_BOOLEAN } sf_kind_t;
typedef struct { sf_kind_t kind; proven_i64 value; } sf_item_t;

static int sf_peek(const sf_t *s) { return s->at < s->n ? (int)s->p[s->at] : -1; }
static bool sf_take(sf_t *s, char c) { if (sf_peek(s) != (int)c) return false; s->at++; return true; }

static bool sf_digit(int c) { return c >= '0' && c <= '9'; }
static bool sf_lower(int c) { return c >= 'a' && c <= 'z'; }
static bool sf_alpha(int c) { return sf_lower(c) || (c >= 'A' && c <= 'Z'); }
static bool sf_tchar(int c) {
    if (sf_alpha(c) || sf_digit(c)) return true;
    switch (c) {
        case '!': case '#': case '$': case '%': case '&': case '\'': case '*': case '+': case '-': case '.': case '^': case '_': case '`': case '|': case '~': return true;
        default: return false;
    }
}

static void sf_spaces(sf_t *s) { while (sf_peek(s) == ' ') s->at++; }
static void sf_ows(sf_t *s) { while (sf_peek(s) == ' ' || sf_peek(s) == '\t') s->at++; }

/* A key: where it lies. */
static bool sf_key(sf_t *s, proven_size_t *from, proven_size_t *len) {
    if (!sf_lower(sf_peek(s)) && sf_peek(s) != '*') return false;
    *from = s->at;
    for (int c = sf_peek(s); sf_lower(c) || sf_digit(c) || c == '_' || c == '-' || c == '.' || c == '*'; c = sf_peek(s)) s->at++;
    *len = s->at - *from;
    return true;
}

/* An integer of at most 15 digits, or a decimal of at most 12 and 3. */
static bool sf_number(sf_t *s, sf_item_t *out) {
    const bool minus = sf_take(s, '-');
    proven_i64 v = 0;
    int digits = 0;
    if (!sf_digit(sf_peek(s))) return false;
    for (; sf_digit(sf_peek(s)); s->at++) { if (++digits > 15) return false; v = v * 10 + (sf_peek(s) - '0'); }
    if (sf_take(s, '.')) {
        int after = 0;
        if (digits > 12) return false;
        for (; sf_digit(sf_peek(s)); s->at++) if (++after > 3) return false;
        *out = (sf_item_t){ .kind = SF_OTHER };
        return after > 0;
    }
    *out = (sf_item_t){ .kind = SF_INTEGER, .value = minus ? -v : v };
    return true;
}

static bool sf_bare(sf_t *s, sf_item_t *out) {
    *out = (sf_item_t){ .kind = SF_OTHER };
    const int c = sf_peek(s);
    if (c == '-' || sf_digit(c)) return sf_number(s, out);
    if (c == '?') {
        s->at++;
        const int b = sf_peek(s);
        if (b != '0' && b != '1') return false;
        s->at++;
        *out = (sf_item_t){ .kind = SF_BOOLEAN, .value = b - '0' };
        return true;
    }
    if (c == '"') {
        for (s->at++;; s->at++) {
            const int k = sf_peek(s);
            if (k < 0x20 || k > 0x7e) return false;            /* the end of the text too */
            if (k == '"') { s->at++; return true; }
            if (k == '\\') { s->at++; if (sf_peek(s) != '"' && sf_peek(s) != '\\') return false; }
        }
    }
    if (c == ':') {
        for (s->at++; sf_alpha(sf_peek(s)) || sf_digit(sf_peek(s)) || sf_peek(s) == '+' || sf_peek(s) == '/' || sf_peek(s) == '='; ) s->at++;
        return sf_take(s, ':');
    }
    if (sf_alpha(c) || c == '*') {
        while (sf_tchar(sf_peek(s)) || sf_peek(s) == ':' || sf_peek(s) == '/') s->at++;
        return true;
    }
    return false;
}

static bool sf_params(sf_t *s) {
    while (sf_take(s, ';')) {
        proven_size_t from = 0, len = 0;
        sf_item_t skip;
        sf_spaces(s);
        if (!sf_key(s, &from, &len)) return false;
        if (sf_take(s, '=') && !sf_bare(s, &skip)) return false;
    }
    return true;
}

static bool sf_value(sf_t *s, sf_item_t *out) {
    if (!sf_take(s, '(')) return sf_bare(s, out) && sf_params(s);
    /* An inner list: no parameter of ours is one. */
    *out = (sf_item_t){ .kind = SF_OTHER };
    for (;;) {
        sf_item_t skip;
        sf_spaces(s);
        if (sf_take(s, ')')) return sf_params(s);
        if (!sf_bare(s, &skip) || !sf_params(s)) return false;
        if (sf_peek(s) != ' ' && sf_peek(s) != ')') return false;
    }
}

bool proven_http_priority_read_(proven_mem_view_t text, proven_u8 *prio) {
    sf_t s = { .p = text.ptr, .n = text.size };
    proven_u8 out = *prio;
    sf_spaces(&s);
    while (sf_peek(&s) >= 0) {
        proven_size_t from = 0, len = 0;
        sf_item_t v = { .kind = SF_BOOLEAN, .value = 1 };      /* a key with no value is true */
        if (!sf_key(&s, &from, &len)) return false;
        if (sf_take(&s, '=') ? !sf_value(&s, &v) : !sf_params(&s)) return false;
        /* The last of a key is the one that counts, and when it is no value of ours the default does. */
        if (len == 1 && s.p[from] == 'u') {
            const bool ours = v.kind == SF_INTEGER && v.value >= 0 && v.value <= 7;
            out = (proven_u8)((out & PROVEN_HTTP_PRIO_INCREMENTAL) | (ours ? (proven_u8)v.value : PROVEN_HTTP_PRIO_DEFAULT));
        }
        if (len == 1 && s.p[from] == 'i')
            out = (proven_u8)((out & PROVEN_HTTP_PRIO_URGENCY) | (v.kind == SF_BOOLEAN && v.value ? PROVEN_HTTP_PRIO_INCREMENTAL : 0u));
        sf_ows(&s);
        if (sf_peek(&s) < 0) break;
        if (!sf_take(&s, ',')) return false;
        sf_ows(&s);
        if (sf_peek(&s) < 0) return false;                     /* a comma with nothing after it */
    }
    *prio = out;
    return true;
}

proven_u8 proven_http_priority_of_(const proven_http_header_t *fields, proven_size_t count) {
    proven_u8 prio = PROVEN_HTTP_PRIO_DEFAULT;
    for (proven_size_t i = 0; i < count; i++) {
        if (fields[i].name.size != 8 || !proven_u8str_view_eq_ascii_ci(fields[i].name, PROVEN_LIT("priority"))) continue;
        if (!proven_http_priority_read_((proven_mem_view_t){ .ptr = fields[i].value.ptr, .size = fields[i].value.size }, &prio)) return PROVEN_HTTP_PRIO_DEFAULT;
    }
    return prio;
}
