/* SPDX-License-Identifier: MIT */
#include "proven_internal_locale.h"

/* Plural rules (RFC-0066): a program per language, made by scripts/generate_locale_data.py from CLDR's rules.
 * For each form but other: its letter (zotfm), a condition, ';'. A condition is relations joined by '&', and those
 * joined by '|'; a relation is an operand (nivwfte), '%' and a modulus if any, '=' or '!', and values and ranges
 * (a~b) joined by ','. The program may come from a file, so anything not of this shape ends it: the form is OTHER. */

static const char loc_forms[] = "zotfmx";

/* CLDR's operands of a number as written: i its whole part, v and f the digits after the point, w and t the same
 * without trailing zeros, e the exponent. n is the value: it equals a whole number only when t is 0. */
typedef struct { proven_u64 i, f, t; proven_u64 v, w, e; } ops_t;

typedef struct { const proven_byte_t *p; proven_size_t n, at; bool bad; } prog_t;

static int peek(const prog_t *g) { return g->at < g->n ? g->p[g->at] : -1; }
static bool eat(prog_t *g, int c) {
    if (peek(g) != c) return false;
    g->at++;
    return true;
}
static proven_u64 value(prog_t *g) {
    proven_u64 v = 0;
    proven_size_t k = 0;
    while (peek(g) >= '0' && peek(g) <= '9') {
        if (++k > 18) g->bad = true;
        v = v * 10 + (proven_u64)(g->p[g->at++] - '0');
    }
    if (k == 0) g->bad = true;
    return v;
}

static bool relation(prog_t *g, const ops_t *o) {
    const int c = peek(g);
    proven_u64 x;
    switch (c) {
    case 'n': case 'i': x = o->i; break;
    case 'v': x = o->v; break;
    case 'w': x = o->w; break;
    case 'f': x = o->f; break;
    case 't': x = o->t; break;
    case 'e': x = o->e; break;
    default: g->bad = true; return false;
    }
    g->at++;
    if (eat(g, '%')) {
        const proven_u64 m = value(g);
        if (m == 0) { g->bad = true; return false; }
        x %= m;
    }
    const bool whole = c != 'n' || o->t == 0;
    bool is;
    if (eat(g, '=')) is = true;
    else if (eat(g, '!')) is = false;
    else { g->bad = true; return false; }
    bool hit = false;
    do {
        const proven_u64 a = value(g), b = eat(g, '~') ? value(g) : a;
        if (whole && x >= a && x <= b) hit = true;
    } while (!g->bad && eat(g, ','));
    return hit == is;
}

static bool condition(prog_t *g, const ops_t *o) {
    bool any = false;
    do {
        bool all = true;
        do all = relation(g, o) && all; while (!g->bad && eat(g, '&'));
        any = any || all;
    } while (!g->bad && eat(g, '|'));
    return any;
}

static proven_locale_plural_t run(proven_u8str_view_t program, const ops_t *o) {
    prog_t g = { .p = program.ptr, .n = program.size };
    while (g.at < g.n && !g.bad) {
        const proven_byte_t letter = g.p[g.at++];
        int form = -1;
        for (int k = 0; k < 5; ++k) if (letter == (proven_byte_t)loc_forms[k]) form = k;
        if (form < 0) break;
        const bool yes = condition(&g, o);
        if (g.bad || !eat(&g, ';')) break;
        if (yes) return (proven_locale_plural_t)form;
    }
    return PROVEN_LOCALE_PLURAL_OTHER;
}

static proven_u8str_view_t program(const proven_locale_t *l, bool ordinal) { return loc_field(loc_get(l, LOC_PLURALS), ordinal ? 1 : 0); }

/* "1", "-2", "1.50", "1.2e6": at most 18 digits each side of the point, and after the exponent's shift. */
static bool operands(proven_u8str_view_t s, ops_t *o) {
    *o = (ops_t){ 0 };
    proven_size_t k = 0;
    if (k < s.size && (s.ptr[k] == '-' || s.ptr[k] == '+')) k++;
    proven_byte_t whole[40], frac[40];
    proven_size_t nw = 0, nf = 0;
    while (k < s.size && s.ptr[k] >= '0' && s.ptr[k] <= '9') { if (nw == 18) return false; whole[nw++] = s.ptr[k++]; }
    if (nw == 0) return false;
    if (k < s.size && s.ptr[k] == '.') {
        k++;
        while (k < s.size && s.ptr[k] >= '0' && s.ptr[k] <= '9') { if (nf == 18) return false; frac[nf++] = s.ptr[k++]; }
        if (nf == 0) return false;
    }
    if (k < s.size && (s.ptr[k] == 'e' || s.ptr[k] == 'E' || s.ptr[k] == 'c')) {
        k++;
        proven_size_t d = 0;
        while (k < s.size && s.ptr[k] >= '0' && s.ptr[k] <= '9') { if (++d > 2) return false; o->e = o->e * 10 + (proven_u64)(s.ptr[k++] - '0'); }
        if (d == 0 || o->e > 18) return false;
    }
    if (k != s.size) return false;
    /* The exponent moves digits from after the point to before it, and zeros when there are none. */
    for (proven_u64 m = 0; m < o->e; ++m) {
        if (nw == 18) return false;
        if (nf) { whole[nw++] = frac[0]; for (proven_size_t j = 1; j < nf; ++j) frac[j - 1] = frac[j]; nf--; }
        else whole[nw++] = '0';
    }
    for (proven_size_t j = 0; j < nw; ++j) o->i = o->i * 10 + (proven_u64)(whole[j] - '0');
    for (proven_size_t j = 0; j < nf; ++j) o->f = o->f * 10 + (proven_u64)(frac[j] - '0');
    o->v = nf;
    proven_size_t w = nf;
    while (w && frac[w - 1] == '0') w--;
    o->w = w;
    o->t = o->f;
    for (proven_size_t j = w; j < nf; ++j) o->t /= 10;
    return true;
}

proven_err_t proven_locale_plural(const proven_locale_t *l, proven_u8str_view_t number, bool ordinal, proven_locale_plural_t *out) {
    if (!l || !out || (!number.ptr && number.size)) return PROVEN_ERR_INVALID_ARG;
    ops_t o;
    if (!operands(number, &o)) return PROVEN_ERR_INVALID_ARG;
    if (!loc_get(l, LOC_PLURALS).size) return PROVEN_ERR_UNSUPPORTED;
    *out = run(program(l, ordinal), &o);
    return PROVEN_OK;
}

proven_locale_plural_t proven_locale_plural_int(const proven_locale_t *l, proven_i64 n, bool ordinal) {
    if (!l) return PROVEN_LOCALE_PLURAL_OTHER;
    const ops_t o = { .i = n < 0 ? (proven_u64)0 - (proven_u64)n : (proven_u64)n };
    return run(program(l, ordinal), &o);
}

proven_locale_plural_t proven_locale_plural_range(const proven_locale_t *l, proven_locale_plural_t start, proven_locale_plural_t end) {
    /* A pair CLDR does not list is OTHER, as ICU has it. */
    if (!l || (unsigned)start > PROVEN_LOCALE_PLURAL_OTHER || (unsigned)end > PROVEN_LOCALE_PLURAL_OTHER) return PROVEN_LOCALE_PLURAL_OTHER;
    const proven_u8str_view_t r = loc_field(loc_get(l, LOC_PLURALS), 2);
    for (proven_size_t k = 0; k + 3 <= r.size; k += 3) {
        if (r.ptr[k] != (proven_byte_t)loc_forms[start] || r.ptr[k + 1] != (proven_byte_t)loc_forms[end]) continue;
        for (int f = 0; f < 6; ++f) if (r.ptr[k + 2] == (proven_byte_t)loc_forms[f]) return (proven_locale_plural_t)f;
    }
    return PROVEN_LOCALE_PLURAL_OTHER;
}

unsigned proven_locale_plural_forms(const proven_locale_t *l, bool ordinal) {
    unsigned bits = 1u << PROVEN_LOCALE_PLURAL_OTHER;
    if (!l) return bits;
    const proven_u8str_view_t p = program(l, ordinal);
    /* A form's letter begins the program or follows a ';'. */
    for (proven_size_t k = 0; k < p.size; ++k) {
        if (k > 0 && p.ptr[k - 1] != ';') continue;
        for (int f = 0; f < 5; ++f) if (p.ptr[k] == (proven_byte_t)loc_forms[f]) bits |= 1u << f;
    }
    return bits;
}
