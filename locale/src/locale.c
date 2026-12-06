/* SPDX-License-Identifier: MIT */
#include "proven_internal_locale.h"
#include "proven/align.h"
#include "locale_tables.h"

static bool same(proven_u8str_view_t a, proven_u8str_view_t b) {
    if (a.size != b.size) return false;
    for (proven_size_t i = 0; i < a.size; ++i) if (a.ptr[i] != b.ptr[i]) return false;
    return true;
}
static proven_u8str_view_t lit(const char *s) {
    proven_size_t n = 0;
    while (s[n]) n++;
    return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = n };
}
static proven_u8str_view_t text_at(const proven_locale_t *l, proven_u32 at) {
    proven_size_t n = 0;
    while (at + n < l->size && l->text[at + n] != 0) n++;
    return (proven_u8str_view_t){ .ptr = l->text + at, .size = n };
}

/* Its own, without the parents': false when it has none. */
static bool own(const proven_locale_t *l, int id, proven_u8str_view_t *out) {
    proven_u32 lo = 0, hi = l->count;
    while (lo < hi) {
        const proven_u32 mid = lo + (hi - lo) / 2;
        if (l->ids[mid] == id) { *out = text_at(l, l->at[mid]); return true; }
        if (l->ids[mid] < id) lo = mid + 1; else hi = mid;
    }
    return false;
}

proven_u8str_view_t loc_get(const proven_locale_t *l, int id) {
    proven_u8str_view_t v = { 0 };
    for (; l; l = l->parent) if (own(l, id, &v)) break;
    return v;
}

void loc_put(loc_out_t *o, proven_u8str_view_t v) {
    if (o->over || v.size > o->cap - o->n) { o->over = true; return; }
    for (proven_size_t i = 0; i < v.size; ++i) o->p[o->n + i] = v.ptr[i];
    o->n += v.size;
}

proven_u8str_view_t loc_field(proven_u8str_view_t s, proven_size_t k) {
    proven_size_t i = 0;
    for (; k && i < s.size; ++i) if (s.ptr[i] == 1) k--;
    proven_size_t e = i;
    while (e < s.size && s.ptr[e] != 1) e++;
    if (k || e == s.size) return (proven_u8str_view_t){ 0 };
    return (proven_u8str_view_t){ .ptr = s.ptr + i, .size = e - i };
}

proven_err_t loc_done(const loc_out_t *o, proven_size_t *written) {
    if (o->over) return PROVEN_ERR_OUT_OF_BOUNDS;
    if (written) *written = o->n;
    return PROVEN_OK;
}

void loc_put_number(loc_out_t *o, const proven_numfmt_t *f, proven_u32 v, int width) {
    proven_byte_t d[10];
    int n = 0;
    do { d[n++] = (proven_byte_t)(v % 10); v /= 10; } while (v);
    while (n < width && n < 10) d[n++] = 0;
    const proven_size_t w = f->digits.size / 10;
    while (n > 0) {
        const proven_byte_t k = d[--n];
        const proven_byte_t ascii = (proven_byte_t)('0' + k);
        loc_put(o, w ? (proven_u8str_view_t){ .ptr = f->digits.ptr + k * w, .size = w } : (proven_u8str_view_t){ .ptr = &ascii, .size = 1 });
    }
}

// -----------------------------------------------------------------------------
// Sources
// -----------------------------------------------------------------------------

static const proven_locale_t *list_find(void *ctx, proven_u8str_view_t tag) {
    const proven_locale_list_t *l = ctx;
    for (proven_size_t i = 0; l && i < l->count; ++i) if (l->locales[i] && same(l->locales[i]->tag, tag)) return l->locales[i];
    return (void *)0;
}
proven_locale_source_t proven_locale_source_list(const proven_locale_list_t *list) {
    union { const void *c; void *p; } u = { .c = list };
    return (proven_locale_source_t){ .ctx = u.p, .find = list_find };
}

static const proven_locale_t *chain_find(void *ctx, proven_u8str_view_t tag) {
    const proven_locale_chain_t *c = ctx;
    const proven_locale_t *l = c && c->first.find ? c->first.find(c->first.ctx, tag) : (void *)0;
    return !l && c && c->second.find ? c->second.find(c->second.ctx, tag) : l;
}
proven_locale_source_t proven_locale_source_chain(const proven_locale_chain_t *chain) {
    union { const void *c; void *p; } u = { .c = chain };
    return (proven_locale_source_t){ .ctx = u.p, .find = chain_find };
}

// -----------------------------------------------------------------------------
// Tags
// -----------------------------------------------------------------------------

#define TAG_MAX 63

typedef struct { proven_byte_t s[TAG_MAX + 1]; proven_size_t n, script; } tag_t;      /* script: where it begins; 0: none */

static bool alpha(proven_byte_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static bool digit(proven_byte_t c) { return c >= '0' && c <= '9'; }
static proven_byte_t low(proven_byte_t c) { return c >= 'A' && c <= 'Z' ? (proven_byte_t)(c + 32) : c; }
static proven_byte_t up(proven_byte_t c) { return c >= 'a' && c <= 'z' ? (proven_byte_t)(c - 32) : c; }

/* The next subtag of `in` from *i: false at the end; an empty or long one, or one of other characters, sets *bad. */
static bool subtag(proven_u8str_view_t in, proven_size_t *i, proven_u8str_view_t *out, bool *bad) {
    if (*i > in.size || in.size == 0) return false;
    const proven_size_t from = *i;
    while (*i < in.size && in.ptr[*i] != '-' && in.ptr[*i] != '_') {
        if (!alpha(in.ptr[*i]) && !digit(in.ptr[*i])) *bad = true;
        ++*i;
    }
    *out = (proven_u8str_view_t){ .ptr = in.ptr + from, .size = *i - from };
    ++*i;
    if (out->size == 0 || out->size > 8) *bad = true;
    return true;
}

/* language[-Script][-REGION][-variant...], as the data has it; what follows a single letter is *ext's. */
static bool tag_read(proven_u8str_view_t in, tag_t *t, proven_u8str_view_t *ext) {
    *t = (tag_t){ 0 };
    *ext = (proven_u8str_view_t){ 0 };
    proven_size_t i = 0;
    proven_u8str_view_t s;
    bool bad = false;
    int place = 0;                                         /* 0 language, 1 script, 2 region, 3 variants */
    if (!in.ptr || in.size > 255) return false;
    for (;;) {
        const proven_size_t from = i;
        if (!subtag(in, &i, &s, &bad)) break;
        if (bad) return false;
        if (s.size == 1) {
            if (place == 0) return false;
            *ext = (proven_u8str_view_t){ .ptr = in.ptr + from, .size = in.size - from };
            break;
        }
        bool letters = true;
        for (proven_size_t k = 0; k < s.size; ++k) letters = letters && alpha(s.ptr[k]);
        int kind = 3;
        if (place == 0) { if (!letters || s.size > 3) return false; kind = 0; }
        else if (place <= 1 && letters && s.size == 4) kind = 1;
        else if (place <= 2 && ((letters && s.size == 2) || (!letters && s.size == 3 && digit(s.ptr[0]) && digit(s.ptr[1]) && digit(s.ptr[2])))) kind = 2;
        else if (s.size < 4 || (s.size == 4 && !digit(s.ptr[0]))) return false;
        if (t->n + s.size + 1 > TAG_MAX) return false;
        if (kind != 0) t->s[t->n++] = '-';
        if (kind == 1) t->script = t->n;
        for (proven_size_t k = 0; k < s.size; ++k) t->s[t->n++] = kind == 1 ? (k == 0 ? up(s.ptr[k]) : low(s.ptr[k])) : kind == 2 ? up(s.ptr[k]) : low(s.ptr[k]);
        place = kind == 0 ? 1 : kind == 3 ? 3 : kind + 1;
    }
    /* `root` is called und. */
    return t->n > 0;
}

static proven_u8str_view_t tag_view(const tag_t *t) { return (proven_u8str_view_t){ .ptr = t->s, .size = t->n }; }

/* The locale of a tag, or of what is left when its last subtags are taken off: a region or a variant, unless
 * exact, when only a region the locale is of anyway; a script only when it is the locale's own. */
static const proven_locale_t *tag_search(proven_locale_source_t source, tag_t *t, bool exact) {
    proven_u8str_view_t region = { 0 }, script = { 0 };
    bool lost = false;
    for (;;) {
        const proven_locale_t *l = source.find(source.ctx, tag_view(t));
        if (l && script.size && !same(script, loc_get(l, LOC_SCRIPT))) return (void *)0;
        if (l && (!exact || (!lost && (region.size == 0 || same(region, loc_get(l, LOC_REGION)))))) return l;
        proven_size_t n = t->n;
        while (n > 0 && t->s[n - 1] != '-') n--;
        if (n == 0) return (void *)0;
        const proven_u8str_view_t s = { .ptr = t->s + n, .size = t->n - n };
        if (n == t->script) script = s;
        else if (s.size == 2 || (s.size == 3 && digit(s.ptr[0]))) region = s;
        else lost = true;
        t->n = n - 1;
    }
}

static const proven_locale_t *tag_find(proven_locale_source_t source, tag_t *t, bool exact) {
    /* zh-TW is zh-Hant-TW, and then not zh. */
    for (proven_size_t i = 0; i < sizeof loc_aliases / sizeof loc_aliases[0]; ++i) {
        if (!same(lit(loc_aliases[i][0]), tag_view(t))) continue;
        tag_t full;
        proven_u8str_view_t none;
        const proven_locale_t *l = source.find(source.ctx, lit(loc_aliases[i][1]));
        if (l) return l;
        return tag_read(lit(loc_aliases[i][1]), &full, &none) ? tag_search(source, &full, exact) : (void *)0;
    }
    return tag_search(source, t, exact);
}

// -----------------------------------------------------------------------------
// The factory
// -----------------------------------------------------------------------------

typedef struct {
    proven_u8str_view_t over[LOC_TOTAL];
    bool set[LOC_TOTAL];
    const proven_calendar_t *calendar;
} plan_t;

static void plan_set(plan_t *p, int id, proven_u8str_view_t v) { p->over[id] = v; p->set[id] = true; }

static bool is(proven_u8str_view_t v, const char *s) {
    proven_size_t i = 0;
    for (; i < v.size && s[i]; ++i) if (low(v.ptr[i]) != (proven_byte_t)s[i]) return false;
    return i == v.size && s[i] == 0;
}

static bool code_ok(proven_u8str_view_t c) { return c.ptr && c.size == 3 && up(c.ptr[0]) == c.ptr[0] && up(c.ptr[1]) == c.ptr[1] && up(c.ptr[2]) == c.ptr[2] && alpha(c.ptr[0]) && alpha(c.ptr[1]) && alpha(c.ptr[2]); }

/* What the tag's -u- part asks for. */
static proven_err_t plan_ext(plan_t *p, const proven_locale_t *l, const proven_locale_options_t *o, proven_u8str_view_t ext, proven_byte_t cur[3]) {
    proven_size_t i = 0;
    proven_u8str_view_t s;
    bool bad = false, in_u = false, first = false;
    proven_byte_t key[2] = { 0 };
    /* A value may be of several subtags (islamic-umalqura): they follow one another in the tag. */
    for (bool more = subtag(ext, &i, &s, &bad); more;) {
        if (bad) return PROVEN_ERR_INVALID_ARG;
        if (s.size == 1) { in_u = low(s.ptr[0]) == 'u'; key[0] = 0; if (low(s.ptr[0]) == 'x') return PROVEN_OK; more = subtag(ext, &i, &s, &bad); if (!more) return PROVEN_ERR_INVALID_ARG; continue; }
        if (!in_u) { more = subtag(ext, &i, &s, &bad); continue; }
        if (s.size == 2) { key[0] = low(s.ptr[0]); key[1] = low(s.ptr[1]); first = true; more = subtag(ext, &i, &s, &bad); continue; }
        proven_u8str_view_t v = s;
        while ((more = subtag(ext, &i, &s, &bad)) && !bad && s.size > 2) v.size = (proven_size_t)(s.ptr - v.ptr) + s.size;
        if (!first) continue;
        first = false;
        if (key[0] == 'n' && key[1] == 'u') {
            if (!is(v, "latn")) {
                if (is(v, "native") ) continue;
                return PROVEN_ERR_UNSUPPORTED;
            }
            plan_set(p, LOC_DIGITS, (proven_u8str_view_t){ 0 });
            for (int k = 0; k < 3; ++k) plan_set(p, LOC_DECIMAL + k, loc_get(l, LOC_LATN_DECIMAL + k));
            plan_set(p, LOC_PERCENT_SIGN, loc_get(l, LOC_LATN_PERCENT));
        } else if (key[0] == 'h' && key[1] == 'c') {
            if (is(v, "h12") || is(v, "h11")) plan_set(p, LOC_HOURS, lit("h"));
            else if (is(v, "h23") || is(v, "h24")) plan_set(p, LOC_HOURS, lit("H"));
        } else if (key[0] == 'f' && key[1] == 'w') {
            static const char *const d[] = { "sun", "mon", "tue", "wed", "thu", "fri", "sat" };
            for (int k = 0; k < 7; ++k) if (is(v, d[k])) plan_set(p, LOC_FIRST_DAY, (proven_u8str_view_t){ .ptr = (const proven_byte_t *)"0123456" + k, .size = 1 });
        } else if (key[0] == 'c' && key[1] == 'u') {
            if (v.size != 3) return PROVEN_ERR_INVALID_ARG;
            for (int k = 0; k < 3; ++k) cur[k] = up(v.ptr[k]);
            const proven_u8str_view_t c = { .ptr = cur, .size = 3 };
            if (!code_ok(c)) return PROVEN_ERR_INVALID_ARG;
            plan_set(p, LOC_CURRENCY, c);
        } else if (key[0] == 'c' && key[1] == 'a') {
            if (o->calendar) continue;
            const proven_calendar_t *c = (void *)0;
            for (proven_size_t k = 0; !c && k < o->calendar_count; ++k) {
                const proven_u8str_view_t id = o->calendars[k] ? o->calendars[k]->id : (proven_u8str_view_t){ 0 };
                proven_size_t m = 0;
                while (m < id.size && m < v.size && low(v.ptr[m]) == id.ptr[m]) m++;
                if (id.size == v.size && m == v.size) c = o->calendars[k];
            }
            if (!c) return PROVEN_ERR_UNSUPPORTED;
            p->calendar = c;
        }
    }
    return bad ? PROVEN_ERR_INVALID_ARG : PROVEN_OK;
}

/* The grouping of a number format as CLDR writes a pattern: "#,##,##0". */
static proven_size_t grouping_pattern(const proven_u8 g[4], proven_byte_t out[32]) {
    proven_byte_t r[32];
    proven_size_t n = 0, k = 0;
    const proven_u8 a = g[0], b = g[0] ? g[1] : 0;
    for (proven_u8 i = 0; i < (a ? a : 1) && n < 15; ++i) r[n++] = i == 0 ? '0' : '#';
    if (a) {
        r[n++] = ',';
        if (b) { for (proven_u8 i = 0; i < b && n < 30; ++i) r[n++] = '#'; r[n++] = ','; }
        r[n++] = '#';
    }
    while (n) out[k++] = r[--n];
    return k;
}

static bool numfmt_ok(const proven_numfmt_t *f) {
    const proven_u8str_view_t v[4] = { f->decimal, f->group, f->minus, f->digits };
    for (int i = 0; i < 4; ++i) {
        if (v[i].size && !v[i].ptr) return false;
        if (v[i].size > 256) return false;
        for (proven_size_t k = 0; k < v[i].size; ++k) if (v[i].ptr[k] == 0) return false;
    }
    return f->decimal.size > 0 && f->minus.size > 0 && f->digits.size % 10 == 0 && f->grouping[0] <= 9 && f->grouping[1] <= 9 && f->grouping[2] == 0 && f->min_grouping <= 9;
}

/* islamic's words are islamic-umalqura's. */
static bool of_calendar(proven_u8str_view_t words, proven_u8str_view_t id) {
    if (id.size < words.size || (id.size > words.size && id.ptr[words.size] != '-')) return false;
    return same(words, (proven_u8str_view_t){ .ptr = id.ptr, .size = words.size });
}

proven_err_t proven_locale_create(proven_allocator_t alloc, proven_locale_source_t source, const proven_locale_options_t *options, proven_locale_t **out) {
    if (out) *out = (void *)0;
    if (!out || !options || !source.find || !proven_alloc_is_valid(alloc) || (options->calendar_count && !options->calendars) || (options->name_count && !options->names)) return PROVEN_ERR_INVALID_ARG;
    if (options->first_weekday < 0 || options->first_weekday > 7 || (options->hours != PROVEN_LOCALE_HOURS_DEFAULT && options->hours != PROVEN_LOCALE_HOURS_12 && options->hours != PROVEN_LOCALE_HOURS_24)) return PROVEN_ERR_INVALID_ARG;
    if ((options->currency.size && !code_ok(options->currency)) || (options->number && !numfmt_ok(options->number))) return PROVEN_ERR_INVALID_ARG;
    tag_t tag;
    proven_u8str_view_t ext;
    if (!tag_read(options->tag, &tag, &ext)) return PROVEN_ERR_INVALID_ARG;
    const proven_locale_t *l = tag_find(source, &tag, options->exact);
    if (!l) return PROVEN_ERR_NOT_FOUND;
    plan_t p = { .calendar = options->calendar ? options->calendar : l->calendar };
    proven_byte_t cur[3], pattern[32], group_min;
    const proven_err_t e = plan_ext(&p, l, options, ext, cur);
    if (e != PROVEN_OK) return e;
    if (options->hours) plan_set(&p, LOC_HOURS, lit(options->hours == PROVEN_LOCALE_HOURS_12 ? "h" : "H"));
    if (options->first_weekday) plan_set(&p, LOC_FIRST_DAY, (proven_u8str_view_t){ .ptr = (const proven_byte_t *)"0123456" + options->first_weekday % 7, .size = 1 });
    if (options->currency.size) plan_set(&p, LOC_CURRENCY, options->currency);
    if (options->number) {
        const proven_numfmt_t *f = options->number;
        plan_set(&p, LOC_DECIMAL, f->decimal);
        plan_set(&p, LOC_GROUP, f->group);
        plan_set(&p, LOC_MINUS, f->minus);
        plan_set(&p, LOC_DIGITS, f->digits);
        plan_set(&p, LOC_MONEY_DECIMAL, (proven_u8str_view_t){ 0 });
        plan_set(&p, LOC_MONEY_GROUP, (proven_u8str_view_t){ 0 });
        plan_set(&p, LOC_NUMBER, (proven_u8str_view_t){ .ptr = pattern, .size = grouping_pattern(f->grouping, pattern) });
        group_min = (proven_byte_t)('0' + (f->min_grouping ? f->min_grouping : 1));
        plan_set(&p, LOC_MIN_GROUP, (proven_u8str_view_t){ .ptr = &group_min, .size = 1 });
    }
    for (proven_size_t i = 0; i < options->name_count; ++i) {
        const proven_locale_names_t *w = options->names[i];
        if (!w || !p.calendar || !of_calendar(w->calendar, p.calendar->id)) continue;
        /* Its language's, or the nearest parent's: root has some for every calendar. */
        const proven_locale_t *n = (void *)0;
        for (const proven_locale_t *k = l; k && !n; k = k->parent)
            for (proven_size_t j = 0; j < w->count && !n; ++j) if (same(w->names[j]->tag, k->tag)) n = w->names[j];
        for (int id = LOC_X_MONTHS; n && id < LOC_TOTAL; ++id) plan_set(&p, id, loc_get(n, id));
    }
    /* Measured, and then written: the object, its ids and offsets, the tag and the strings, in one block. */
    proven_size_t text = 0;
    for (int id = 0; id < LOC_TOTAL; ++id) {
        if (id != LOC_SYMBOLS) { text += (p.set[id] ? p.over[id] : loc_get(l, id)).size + 1; continue; }
        /* The symbols of every level, the nearest first: the first that names a code is its. */
        proven_u8str_view_t v;
        for (const proven_locale_t *k = l; k; k = k->parent) if (own(k, id, &v)) text += v.size;
        text += 1;
    }
    if (text > 0xffff) return PROVEN_ERR_OVERFLOW;
    const proven_size_t n = sizeof(proven_locale_t) + LOC_TOTAL * (sizeof(proven_u16) + sizeof(proven_u8)) + l->tag.size + text;
    const proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, n, alignof(proven_locale_t));
    if (m.err != PROVEN_OK) return m.err;
    proven_locale_t *made = (proven_locale_t *)(void *)m.value.ptr;
    proven_u16 *at = (proven_u16 *)(void *)(m.value.ptr + sizeof *made);
    proven_byte_t *ids = m.value.ptr + sizeof *made + LOC_TOTAL * sizeof *at, *tg = ids + LOC_TOTAL, *tx = tg + l->tag.size;
    for (proven_size_t i = 0; i < l->tag.size; ++i) tg[i] = l->tag.ptr[i];
    loc_out_t o = { .p = tx, .cap = text };
    for (int id = 0; id < LOC_TOTAL; ++id) {
        ids[id] = (proven_byte_t)id;
        at[id] = (proven_u16)o.n;
        if (id != LOC_SYMBOLS) loc_put(&o, p.set[id] ? p.over[id] : loc_get(l, id));
        else {
            proven_u8str_view_t v;
            for (const proven_locale_t *k = l; k; k = k->parent) if (own(k, id, &v)) loc_put(&o, v);
        }
        loc_put(&o, (proven_u8str_view_t){ .ptr = (const proven_byte_t *)"", .size = 1 });
    }
    *made = (proven_locale_t){ .tag = { .ptr = tg, .size = l->tag.size }, .calendar = p.calendar, .ids = ids, .at = at, .text = tx, .count = LOC_TOTAL, .size = (proven_u32)text };
    *out = made;
    return PROVEN_OK;
}

void proven_locale_destroy(proven_allocator_t alloc, proven_locale_t *locale) {
    if (locale && alloc.free_fn) alloc.free_fn(alloc.ctx, locale);
}

// -----------------------------------------------------------------------------

int proven_locale_currency_digits(proven_u8str_view_t code) {
    for (proven_size_t i = 0; i < sizeof loc_fractions / sizeof loc_fractions[0]; ++i) if (code.ptr && same(code, lit(loc_fractions[i].code))) return loc_fractions[i].digits;
    return 2;
}
