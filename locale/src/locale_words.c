/* SPDX-License-Identifier: MIT */
#include "proven_internal_locale.h"

/* Lists and relative times (RFC-0066). */

static proven_u8str_view_t view(const proven_byte_t *p, proven_size_t n) { return (proven_u8str_view_t){ .ptr = p, .size = n }; }

/* A CLDR pattern with {0} and {1}: `''` is an apostrophe, and one before a brace quotes to the next. */
static void put_simple(loc_out_t *o, proven_u8str_view_t pat, const proven_u8str_view_t *args, int nargs) {
    bool quoted = false;
    for (proven_size_t i = 0; i < pat.size; ++i) {
        const proven_byte_t c = pat.ptr[i];
        if (c == '\'') {
            if (i + 1 < pat.size && pat.ptr[i + 1] == '\'') { loc_put(o, view(pat.ptr + i, 1)); i++; continue; }
            if (quoted || (i + 1 < pat.size && (pat.ptr[i + 1] == '{' || pat.ptr[i + 1] == '}'))) { quoted = !quoted; continue; }
        }
        if (!quoted && c == '{' && i + 2 < pat.size && pat.ptr[i + 2] == '}' && pat.ptr[i + 1] >= '0' && pat.ptr[i + 1] < '0' + nargs) {
            loc_put(o, args[pat.ptr[i + 1] - '0']);
            i += 2;
            continue;
        }
        loc_put(o, view(pat.ptr + i, 1));
    }
}

static bool same(proven_u8str_view_t a, const char *s) {
    proven_size_t n = 0;
    while (s[n]) n++;
    if (a.size != n) return false;
    for (proven_size_t i = 0; i < n; ++i) if (a.ptr[i] != (proven_byte_t)s[i]) return false;
    return true;
}
static proven_byte_t low(proven_byte_t c) { return c >= 'A' && c <= 'Z' ? (proven_byte_t)(c + 32) : c; }

/* ICU's rules for Spanish and Hebrew, by the item that follows the word. */
static bool to_e(proven_u8str_view_t t) {
    if (t.size == 0) return false;
    if (low(t.ptr[0]) == 'h' && t.size > 1 && low(t.ptr[1]) == 'i') return t.size == 2 || (low(t.ptr[2]) != 'a' && low(t.ptr[2]) != 'e');
    return low(t.ptr[0]) == 'i';
}
static bool to_u(proven_u8str_view_t t) {
    if (t.size == 0) return false;
    if (low(t.ptr[0]) == 'o' || t.ptr[0] == '8') return true;
    if (low(t.ptr[0]) == 'h' && t.size > 1 && low(t.ptr[1]) == 'o') return true;
    return t.size >= 2 && t.ptr[0] == '1' && t.ptr[1] == '1' && (t.size == 2 || t.ptr[2] == ' ');
}
static bool not_hebrew(proven_u8str_view_t t) {
    if (t.size == 0) return false;
    proven_u32 c = t.ptr[0];
    if (c >= 0xc0 && c < 0xe0 && t.size >= 2) c = (c & 0x1f) << 6 | (t.ptr[1] & 0x3f);
    else if (c >= 0xe0 && c < 0xf0 && t.size >= 3) c = (c & 0x0f) << 12 | (proven_u32)(t.ptr[1] & 0x3f) << 6 | (t.ptr[2] & 0x3f);
    return !((c >= 0x0591 && c <= 0x05f4) || (c >= 0xfb1d && c <= 0xfb4f));
}

static proven_u8str_view_t contextual(const proven_locale_t *l, proven_u8str_view_t pat, proven_u8str_view_t next) {
    const proven_u8str_view_t tag = l->tag;
    const bool es = tag.size >= 2 && tag.ptr[0] == 'e' && tag.ptr[1] == 's' && (tag.size == 2 || tag.ptr[2] == '-');
    const bool he = tag.size >= 2 && tag.ptr[0] == 'h' && tag.ptr[1] == 'e' && (tag.size == 2 || tag.ptr[2] == '-');
    if (es && same(pat, "{0} y {1}") && to_e(next)) return view((const proven_byte_t *)"{0} e {1}", 9);
    if (es && same(pat, "{0} o {1}") && to_u(next)) return view((const proven_byte_t *)"{0} u {1}", 9);
    if (he && same(pat, "{0} \xd7\x95{1}") && not_hebrew(next)) return view((const proven_byte_t *)"{0} \xd7\x95-{1}", 10);
    return pat;
}

/* out = pat with {0} the text already in out and {1} the item: the text moves to where {0} is. */
static void wrap(loc_out_t *o, proven_u8str_view_t pat, proven_u8str_view_t item) {
    if (o->over) return;
    /* What comes before {0}, written to a place of its own, then the text after it: a pattern is short. */
    proven_size_t at = 0;
    while (at + 2 < pat.size && !(pat.ptr[at] == '{' && pat.ptr[at + 1] == '0' && pat.ptr[at + 2] == '}')) at++;
    if (at + 2 >= pat.size) { o->over = true; return; }        /* no {0}: not a list pattern; unreachable with CLDR's */
    const proven_u8str_view_t args[2] = { { 0 }, item };      /* {1} may stand before {0} */
    const proven_u8str_view_t before = view(pat.ptr, at);
    /* Measured first, at most: what goes before {0} is written into out ahead of the text, which moves right. */
    proven_size_t need = 0;
    for (proven_size_t i = 0; i < before.size; ++i) {
        if (i + 2 < before.size && before.ptr[i] == '{' && before.ptr[i + 1] == '1' && before.ptr[i + 2] == '}') { need += item.size; i += 2; }
        else need++;
    }
    if (need > o->cap - o->n) { o->over = true; return; }
    for (proven_size_t k = o->n; k > 0; --k) o->p[k - 1 + need] = o->p[k - 1];
    loc_out_t h = { .p = o->p, .cap = need };
    put_simple(&h, before, args, 2);
    if (h.over) { o->over = true; return; }
    /* put_simple may write less than measured (quotes): close the gap. */
    if (h.n < need) {
        for (proven_size_t k = 0; k < o->n; ++k) o->p[h.n + k] = o->p[need + k];
    }
    o->n += h.n;
    put_simple(o, view(pat.ptr + at + 3, pat.size - at - 3), args, 2);
}

proven_err_t proven_locale_list(const proven_locale_t *l, proven_locale_list_kind_t kind, proven_locale_width_t width,
                                const proven_u8str_view_t *items, proven_size_t n, proven_mem_mut_t out, proven_size_t *written) {
    if (!l || !written || (unsigned)kind > PROVEN_LOCALE_LIST_UNIT || (unsigned)width > PROVEN_LOCALE_NARROW || (n && !items) || (!out.ptr && out.size))
        return PROVEN_ERR_INVALID_ARG;
    for (proven_size_t k = 0; k < n; ++k) if (!items[k].ptr && items[k].size) return PROVEN_ERR_INVALID_ARG;
    const proven_u8str_view_t all = loc_get(l, LOC_LISTS);
    if (!all.size) return PROVEN_ERR_UNSUPPORTED;
    const proven_size_t base = 4 * (3 * (proven_size_t)kind + (proven_size_t)width);
    loc_out_t o = { .p = out.ptr, .cap = out.size };
    if (n == 1) loc_put(&o, items[0]);
    else if (n == 2) {
        put_simple(&o, contextual(l, loc_field(all, base + 3), items[1]), items, 2);
    } else if (n > 2) {
        put_simple(&o, contextual(l, loc_field(all, base), items[1]), items, 2);
        for (proven_size_t k = 2; k < n; ++k) {
            const proven_u8str_view_t pat = loc_field(all, base + (k + 1 == n ? 2 : 1));
            wrap(&o, contextual(l, pat, items[k]), items[k]);
        }
    }
    return loc_done(&o, written);
}

proven_err_t proven_locale_relative(const proven_locale_t *l, proven_i64 amount, proven_locale_unit_t unit, bool words,
                                    proven_mem_mut_t out, proven_size_t *written) {
    if (!l || !written || (unsigned)unit > PROVEN_LOCALE_UNIT_SECOND || (!out.ptr && out.size)) return PROVEN_ERR_INVALID_ARG;
    const proven_u8str_view_t all = loc_get(l, LOC_RELATIVE);
    if (!all.size) return PROVEN_ERR_UNSUPPORTED;
    const proven_size_t base = 17 * (proven_size_t)unit;
    loc_out_t o = { .p = out.ptr, .cap = out.size };
    if (words && amount >= -2 && amount <= 2) {
        const proven_u8str_view_t w = loc_field(all, base + (proven_size_t)(amount + 2));
        if (w.size) {
            loc_put(&o, w);
            return loc_done(&o, written);
        }
    }
    const proven_u64 mag = amount < 0 ? (proven_u64)0 - (proven_u64)amount : (proven_u64)amount;
    const proven_locale_plural_t form = proven_locale_plural_int(l, amount, false);
    const proven_size_t side = base + 5 + (amount < 0 ? 6 : 0);
    proven_u8str_view_t pat = loc_field(all, side + (proven_size_t)form);
    if (!pat.size) pat = loc_field(all, side + PROVEN_LOCALE_PLURAL_OTHER);
    proven_byte_t num[96];
    proven_size_t nn = 0;
    const proven_numfmt_t f = proven_locale_numfmt(l);
    const proven_err_t e = proven_numfmt_u64(&f, mag, (proven_mem_mut_t){ .ptr = num, .size = sizeof num }, &nn);
    if (e != PROVEN_OK) return e;
    const proven_u8str_view_t arg = view(num, nn);
    put_simple(&o, pat, &arg, 1);
    return loc_done(&o, written);
}
