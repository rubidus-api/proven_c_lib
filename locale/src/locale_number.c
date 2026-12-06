/* SPDX-License-Identifier: MIT */
#include "proven_internal_locale.h"

/* The shape of a number pattern: what stands before and after the number, and its groups. */
typedef struct { proven_u8str_view_t before, after; proven_u8 group[2]; } pattern_t;

static bool in_number(proven_byte_t c) { return c == '#' || c == '0' || c == ',' || c == '.'; }

static pattern_t pattern_read(proven_u8str_view_t p) {
    pattern_t r = { 0 };
    proven_size_t i = 0, end, dot;
    bool quoted = false;
    while (i < p.size && (quoted || !in_number(p.ptr[i]))) { if (p.ptr[i] == '\'') quoted = !quoted; i++; }
    r.before = (proven_u8str_view_t){ .ptr = p.ptr, .size = i };
    for (end = i; end < p.size && in_number(p.ptr[end]); ++end) { }
    r.after = (proven_u8str_view_t){ .ptr = p.ptr + end, .size = p.size - end };
    for (dot = i; dot < end && p.ptr[dot] != '.'; ++dot) { }
    proven_size_t run = 0;
    int k = 0;
    for (proven_size_t j = dot; j > i && k < 2; --j) {
        if (p.ptr[j - 1] == ',') { r.group[k++] = (proven_u8)run; run = 0; } else run++;
    }
    return r;
}

/* The part of a pattern for positive or negative numbers; *minus: a minus is to be put before. */
static proven_u8str_view_t pattern_side(proven_u8str_view_t p, bool negative, bool *minus) {
    proven_size_t i = 0;
    bool quoted = false;
    while (i < p.size && (quoted || p.ptr[i] != ';')) { if (p.ptr[i] == '\'') quoted = !quoted; i++; }
    *minus = negative && i == p.size;
    if (negative && i < p.size) return (proven_u8str_view_t){ .ptr = p.ptr + i + 1, .size = p.size - i - 1 };
    return (proven_u8str_view_t){ .ptr = p.ptr, .size = i };
}

static void set_groups(proven_numfmt_t *f, const pattern_t *p) {
    f->grouping[0] = p->group[0];
    f->grouping[1] = p->group[1] != p->group[0] ? p->group[1] : 0;
}

proven_numfmt_t proven_locale_numfmt(const proven_locale_t *l) {
    if (!l) return proven_numfmt_c;
    proven_numfmt_t f = { .decimal = loc_get(l, LOC_DECIMAL), .group = loc_get(l, LOC_GROUP), .minus = loc_get(l, LOC_MINUS), .digits = loc_get(l, LOC_DIGITS) };
    const pattern_t p = pattern_read(loc_get(l, LOC_NUMBER));
    set_groups(&f, &p);
    const proven_u8str_view_t m = loc_get(l, LOC_MIN_GROUP);
    f.min_grouping = m.size ? (proven_u8)(m.ptr[0] - '0') : 1;
    return f;
}

static void put_affix(loc_out_t *o, proven_u8str_view_t a, const proven_locale_t *l, proven_u8str_view_t currency) {
    bool quoted = false;
    for (proven_size_t i = 0; i < a.size; ++i) {
        if (a.ptr[i] == '\'') { if (i + 1 < a.size && a.ptr[i + 1] == '\'') { loc_put(o, (proven_u8str_view_t){ .ptr = a.ptr + i, .size = 1 }); i++; } else quoted = !quoted; continue; }
        if (!quoted && a.ptr[i] == '%') { loc_put(o, loc_get(l, LOC_PERCENT_SIGN)); continue; }
        if (!quoted && a.ptr[i] == '-') { loc_put(o, loc_get(l, LOC_MINUS)); continue; }
        if (!quoted && a.ptr[i] == '+') { loc_put(o, loc_get(l, LOC_PLUS)); continue; }
        if (a.ptr[i] == 0xc2 && i + 1 < a.size && a.ptr[i + 1] == 0xa4) { loc_put(o, currency); i++; continue; }
        loc_put(o, (proven_u8str_view_t){ .ptr = a.ptr + i, .size = 1 });
    }
}

proven_err_t proven_locale_percent(const proven_locale_t *l, double v, int decimals, proven_mem_mut_t out, proven_size_t *written) {
    if (!l || !written || (!out.ptr && out.size) || decimals < 0 || decimals > 340) return PROVEN_ERR_INVALID_ARG;
    proven_numfmt_t f = proven_locale_numfmt(l);
    proven_byte_t buf[2048];
    proven_size_t n = 0;
    /* The sign is the pattern's to place. */
    union { double d; proven_u64 u; } x = { .d = v * 100 };
    const bool negative = x.u >> 63;
    x.u &= ~((proven_u64)1 << 63);
    bool minus;
    const pattern_t p = pattern_read(pattern_side(loc_get(l, LOC_PERCENT), negative, &minus));
    set_groups(&f, &p);
    const proven_err_t e = proven_numfmt_f64(&f, x.d, decimals, (proven_mem_mut_t){ .ptr = buf, .size = sizeof buf }, &n);
    if (e != PROVEN_OK) return e;
    loc_out_t o = { .p = out.ptr, .cap = out.size };
    if (minus) loc_put(&o, f.minus);
    put_affix(&o, p.before, l, (proven_u8str_view_t){ 0 });
    loc_put(&o, (proven_u8str_view_t){ .ptr = buf, .size = n });
    put_affix(&o, p.after, l, (proven_u8str_view_t){ 0 });
    if (o.over) return PROVEN_ERR_OUT_OF_BOUNDS;
    *written = o.n;
    return PROVEN_OK;
}

proven_u8str_view_t proven_locale_currency(const proven_locale_t *l) { return loc_get(l, LOC_CURRENCY); }

/* The symbol of a code: entries of three letters and the symbol, each ended by 1; the nearest level first. */
static proven_u8str_view_t symbol(const proven_locale_t *l, proven_u8str_view_t code) {
    for (; l; l = l->parent) {
        proven_locale_t alone = *l;
        alone.parent = (void *)0;
        const proven_u8str_view_t v = loc_get(&alone, LOC_SYMBOLS);
        for (proven_size_t i = 0; i + 3 <= v.size;) {
            proven_size_t end = i + 3;
            while (end < v.size && v.ptr[end] != 1) end++;
            if (v.ptr[i] == code.ptr[0] && v.ptr[i + 1] == code.ptr[1] && v.ptr[i + 2] == code.ptr[2]) return (proven_u8str_view_t){ .ptr = v.ptr + i + 3, .size = end - i - 3 };
            i = end + 1;
        }
    }
    return code;
}

/* Whether a character is one that stands apart from digits without a space: a symbol (Unicode S) or a space (Z). */
static bool symbolic(proven_u32 c) {
    if (c < 0x80) return c == '$' || c == '+' || c == '<' || c == '=' || c == '>' || c == '^' || c == '`' || c == '|' || c == '~' || c == ' ';
    return c == 0xa0 || (c >= 0xa2 && c <= 0xa6) || c == 0xa8 || c == 0xa9 || c == 0xac || (c >= 0xae && c <= 0xb1) || c == 0xb4 || c == 0xb8 || c == 0xd7 || c == 0xf7 ||
           (c >= 0x2000 && c <= 0x200a) || c == 0x202f || (c >= 0x20a0 && c <= 0x20cf) || c == 0x58f || c == 0x60b || (c >= 0x7fe && c <= 0x7ff) ||
           c == 0x9f2 || c == 0x9f3 || c == 0x9fb || c == 0xaf1 || c == 0xbf9 || c == 0xe3f || c == 0x17db || c == 0xa838 || c == 0xfdfc || c == 0xfe69 || c == 0xff04 || (c >= 0xffe0 && c <= 0xffe6) ||
           (c >= 0x11fdd && c <= 0x11fe0) || c == 0x1e2ff || c == 0x1ecb0;
}
static proven_u32 decode(const proven_byte_t *p, proven_size_t n) {
    if (n == 1 || p[0] < 0x80) return p[0];
    proven_u32 c = p[0] >= 0xf0 ? p[0] & 7u : p[0] >= 0xe0 ? p[0] & 15u : p[0] & 31u;
    for (proven_size_t i = 1; i < n; ++i) c = c << 6 | (p[i] & 63u);
    return c;
}
static proven_u32 first_char(proven_u8str_view_t v) {
    proven_size_t n = 1;
    while (n < v.size && n < 4 && (v.ptr[n] & 0xc0) == 0x80) n++;
    return v.size ? decode(v.ptr, n) : ' ';
}
static proven_u32 last_char(proven_u8str_view_t v) {
    proven_size_t i = v.size;
    while (i > 0 && v.size - i < 3 && (v.ptr[i - 1] & 0xc0) == 0x80) i--;
    return v.size && i > 0 ? decode(v.ptr + i - 1, v.size - i + 1) : ' ';
}

static bool ends_in_currency(proven_u8str_view_t a) { return a.size >= 2 && a.ptr[a.size - 2] == 0xc2 && a.ptr[a.size - 1] == 0xa4; }
static bool starts_with_currency(proven_u8str_view_t a) { return a.size >= 2 && a.ptr[0] == 0xc2 && a.ptr[1] == 0xa4; }

proven_err_t proven_locale_money(const proven_locale_t *l, proven_i64 minor, proven_u8str_view_t code, proven_locale_money_style_t style, proven_mem_mut_t out, proven_size_t *written) {
    if (!l || !written || (!out.ptr && out.size) || (unsigned)style > PROVEN_LOCALE_MONEY_CODE) return PROVEN_ERR_INVALID_ARG;
    if (code.size == 0) code = proven_locale_currency(l);
    if (!code.ptr || code.size != 3) return PROVEN_ERR_INVALID_ARG;
    for (int i = 0; i < 3; ++i) if (code.ptr[i] < 'A' || code.ptr[i] > 'Z') return PROVEN_ERR_INVALID_ARG;
    const proven_u8str_view_t sym = style == PROVEN_LOCALE_MONEY_CODE ? code : symbol(l, code);
    const bool negative = minor < 0;
    proven_u64 v = negative ? (proven_u64)0 - (proven_u64)minor : (proven_u64)minor;
    const int digits = proven_locale_currency_digits(code);
    proven_u64 unit = 1;
    for (int i = 0; i < digits; ++i) unit *= 10;
    proven_numfmt_t f = proven_locale_numfmt(l);
    bool minus;
    const pattern_t p = pattern_read(pattern_side(loc_get(l, style == PROVEN_LOCALE_MONEY_ACCOUNTING ? LOC_ACCOUNTING : LOC_MONEY), negative, &minus));
    set_groups(&f, &p);
    const proven_u8str_view_t own_decimal = loc_get(l, LOC_MONEY_DECIMAL), own_group = loc_get(l, LOC_MONEY_GROUP);
    if (own_decimal.size) f.decimal = own_decimal;
    if (own_group.size) f.group = own_group;
    proven_byte_t buf[256];
    loc_out_t num = { .p = buf, .cap = sizeof buf };
    const proven_err_t e = proven_numfmt_u64(&f, v / unit, (proven_mem_mut_t){ .ptr = buf, .size = sizeof buf }, &num.n);
    if (e != PROVEN_OK) return e;
    if (digits) { loc_put(&num, f.decimal); loc_put_number(&num, &f, (proven_u32)(v % unit), digits); }
    if (num.over) return PROVEN_ERR_OUT_OF_BOUNDS;
    static const proven_byte_t nbsp[2] = { 0xc2, 0xa0 };
    loc_out_t o = { .p = out.ptr, .cap = out.size };
    if (minus) loc_put(&o, f.minus);
    put_affix(&o, p.before, l, sym);
    if (ends_in_currency(p.before) && !symbolic(last_char(sym))) loc_put(&o, (proven_u8str_view_t){ .ptr = nbsp, .size = 2 });
    loc_put(&o, (proven_u8str_view_t){ .ptr = buf, .size = num.n });
    if (starts_with_currency(p.after) && !symbolic(first_char(sym))) loc_put(&o, (proven_u8str_view_t){ .ptr = nbsp, .size = 2 });
    put_affix(&o, p.after, l, sym);
    if (o.over) return PROVEN_ERR_OUT_OF_BOUNDS;
    *written = o.n;
    return PROVEN_OK;
}
