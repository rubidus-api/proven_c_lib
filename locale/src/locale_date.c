/* SPDX-License-Identifier: MIT */
#include "proven_internal_locale.h"

proven_u8str_view_t proven_locale_month_name(const proven_locale_t *l, int month, proven_locale_width_t width, bool alone) {
    if (month < 1 || month > 12 || (unsigned)width > PROVEN_LOCALE_NARROW) return (proven_u8str_view_t){ 0 };
    return loc_get(l, LOC_MONTHS + (alone ? 36 : 0) + 12 * (int)width + month - 1);
}
proven_u8str_view_t proven_locale_weekday_name(const proven_locale_t *l, int weekday, proven_locale_width_t width, bool alone) {
    if (weekday < 0 || weekday > 6 || (unsigned)width > PROVEN_LOCALE_NARROW) return (proven_u8str_view_t){ 0 };
    return loc_get(l, LOC_DAYS + (alone ? 21 : 0) + 7 * (int)width + weekday);
}
int proven_locale_first_weekday(const proven_locale_t *l) {
    const proven_u8str_view_t v = loc_get(l, LOC_FIRST_DAY);
    return v.size && v.ptr[0] >= '0' && v.ptr[0] <= '6' ? v.ptr[0] - '0' : 1;
}
int proven_locale_hours(const proven_locale_t *l) {
    const proven_u8str_view_t v = loc_get(l, LOC_HOURS);
    return v.size && (v.ptr[0] == 'h' || v.ptr[0] == 'K') ? 12 : 24;
}

typedef struct {
    const proven_locale_t *l;
    proven_numfmt_t f;
    proven_calendar_date_t d;
    int weekday;
    const proven_datetime_t *t;
    bool other;                /* the calendar has months of its own */
    bool adar;                 /* a leap year names its seventh month otherwise */
    bool words;                /* and the locale its words */
    bool bad;
} when_t;

static proven_locale_width_t width_of(int n) { return n == 4 ? PROVEN_LOCALE_WIDE : n == 5 ? PROVEN_LOCALE_NARROW : PROVEN_LOCALE_ABBREVIATED; }

/* The k-th of a list whose items are each ended by 1; empty past its end. */
static proven_u8str_view_t entry(proven_u8str_view_t v, int k) {
    proven_size_t from = 0;
    for (proven_size_t i = 0; i < v.size; ++i) {
        if (v.ptr[i] != 1) continue;
        if (k-- == 0) return (proven_u8str_view_t){ .ptr = v.ptr + from, .size = i - from };
        from = i + 1;
    }
    return (proven_u8str_view_t){ 0 };
}

static void put_text(loc_out_t *o, const char *s) {
    proven_size_t n = 0;
    while (s[n]) n++;
    loc_put(o, (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = n });
}

/* The days of a Chinese month have names: the tens by a word of their own. */
static void put_chinese_day(loc_out_t *o, int day) {
    static const char *const unit[] = { "\xe4\xb8\x80", "\xe4\xba\x8c", "\xe4\xb8\x89", "\xe5\x9b\x9b", "\xe4\xba\x94", "\xe5\x85\xad", "\xe4\xb8\x83", "\xe5\x85\xab", "\xe4\xb9\x9d", "\xe5\x8d\x81" };
    if (day == 20) { put_text(o, unit[1]); put_text(o, unit[9]); return; }
    if (day == 30) { put_text(o, unit[2]); put_text(o, unit[9]); return; }
    put_text(o, day <= 10 ? "\xe5\x88\x9d" : day < 20 ? unit[9] : "\xe5\xbb\xbf");
    put_text(o, unit[(day + 9) % 10]);
}

/* Hebrew numerals under a thousand, with their marks; 15 and 16 are 9 and 6, 9 and 7. */
static void put_hebrew(loc_out_t *o, proven_u32 v) {
    static const struct { proven_u16 v; char s[3]; } letter[] = { { 400, "\xd7\xaa" }, { 300, "\xd7\xa9" }, { 200, "\xd7\xa8" }, { 100, "\xd7\xa7" }, { 90, "\xd7\xa6" }, { 80, "\xd7\xa4" }, { 70, "\xd7\xa2" }, { 60, "\xd7\xa1" }, { 50, "\xd7\xa0" }, { 40, "\xd7\x9e" },
        { 30, "\xd7\x9c" }, { 20, "\xd7\x9b" }, { 10, "\xd7\x99" }, { 9, "\xd7\x98" }, { 8, "\xd7\x97" }, { 7, "\xd7\x96" }, { 6, "\xd7\x95" }, { 5, "\xd7\x94" }, { 4, "\xd7\x93" }, { 3, "\xd7\x92" }, { 2, "\xd7\x91" }, { 1, "\xd7\x90" } };
    const char *out[8];
    int n = 0;
    for (proven_size_t i = 0; v && n < 8;) {
        if (v == 15 || v == 16) { out[n++] = "\xd7\x98"; v -= 9; continue; }
        if (letter[i].v <= v) { out[n++] = letter[i].s; v -= letter[i].v; } else i++;
    }
    for (int i = 0; i < n; ++i) {
        if (n > 1 && i == n - 1) put_text(o, "\xd7\xb4");
        put_text(o, out[i]);
    }
    if (n == 1) put_text(o, "\xd7\xb3");
}

/* A name in its pattern, "{0}bis". */
static void put_leap(loc_out_t *o, proven_u8str_view_t pattern, proven_u8str_view_t name, const when_t *w, int width) {
    for (proven_size_t i = 0; i < pattern.size; ++i) {
        if (i + 2 < pattern.size && pattern.ptr[i] == '{' && pattern.ptr[i + 1] == '0' && pattern.ptr[i + 2] == '}') {
            if (name.ptr) loc_put(o, name); else loc_put_number(o, &w->f, w->d.number, width);
            i += 2;
        } else loc_put(o, (proven_u8str_view_t){ .ptr = pattern.ptr + i, .size = 1 });
    }
}

static void put_month(loc_out_t *o, when_t *w, bool alone, int n) {
    const bool leap = w->d.leap && loc_get(w->l, LOC_X_LEAP).size > 0;        /* where a leap month has the name of the one before */
    if (n <= 2) {
        if (leap) put_leap(o, loc_get(w->l, LOC_X_LEAP_NUMBER), (proven_u8str_view_t){ 0 }, w, n);
        else loc_put_number(o, &w->f, w->adar ? w->d.month : w->d.number, n);      /* Hebrew numbers are places */
        return;
    }
    if (!w->other) { loc_put(o, proven_locale_month_name(w->l, w->d.month, width_of(n), alone)); return; }
    const int k = w->d.months == 13 && w->adar && w->d.number == 7 ? 13 : w->d.number - 1;
    const proven_u8str_view_t name = k <= 13 ? loc_get(w->l, LOC_X_MONTHS + (alone ? 28 : 0) + (n == 4 ? 0 : 14) + k) : (proven_u8str_view_t){ 0 };
    if (name.size == 0) w->bad = true;
    else if (leap) put_leap(o, loc_get(w->l, LOC_X_LEAP + (n == 4 ? 0 : 1)), name, w, 0);
    else loc_put(o, name);
}

static void put_field(loc_out_t *o, when_t *w, proven_byte_t c, int n) {
    switch (c) {
    case 'y': {
        const proven_u32 y = (proven_u32)w->d.era_year;
        if (n == 2) loc_put_number(o, &w->f, y % 100, 2); else loc_put_number(o, &w->f, y, n);
        break;
    }
    /* Of a Chinese or Korean date CLDR's y is the year of the cycle of sixty; here it is the year itself. */
    case 'r': loc_put_number(o, &w->f, (proven_u32)w->d.year, n); break;
    case 'J': if (w->d.era_year == 1) loc_put(o, (proven_u8str_view_t){ .ptr = (const proven_byte_t *)"\xe5\x85\x83", .size = 3 }); else loc_put_number(o, &w->f, (proven_u32)w->d.era_year, 1); break;
    case 'U': loc_put(o, entry(loc_get(w->l, LOC_X_YEARS), (int)(((proven_u32)w->d.year + 56u) % 60u))); break;
    case 'D': put_chinese_day(o, w->d.day); break;
    case 'A': put_hebrew(o, (proven_u32)w->d.year % 1000u); break;
    case 'I': put_hebrew(o, w->d.day); break;
    case 'M': case 'L': put_month(o, w, c == 'L', n); break;
    case 'R': {                /* a month in Roman numerals: the generator's letter */
        static const char *const roman[] = { "i", "ii", "iii", "iv", "v", "vi", "vii", "viii", "ix", "x", "xi", "xii", "xiii" };
        const char *r = roman[(w->d.month - 1u) % 13u];
        proven_size_t k = 0;
        while (r[k]) k++;
        loc_put(o, (proven_u8str_view_t){ .ptr = (const proven_byte_t *)r, .size = k });
        break;
    }
    case 'd': loc_put_number(o, &w->f, w->d.day, n); break;
    case 'E': loc_put(o, proven_locale_weekday_name(w->l, w->weekday, width_of(n), false)); break;
    case 'c': loc_put(o, proven_locale_weekday_name(w->l, w->weekday, width_of(n), true)); break;
    case 'G':
        if (!w->words) loc_put(o, loc_get(w->l, LOC_ERAS + (n == 4 ? 1 : 3)));
        else if (n == 5) loc_put(o, entry(loc_get(w->l, LOC_X_ERAS_NARROW), w->d.era));
        else loc_put(o, loc_get(w->l, LOC_X_ERAS + (n == 4 ? 0 : 5) + w->d.era));
        break;
    case 'H': loc_put_number(o, &w->f, w->t->hour, n); break;
    case 'h': loc_put_number(o, &w->f, w->t->hour % 12 ? w->t->hour % 12u : 12u, n); break;
    case 'K': loc_put_number(o, &w->f, w->t->hour % 12u, n); break;
    case 'k': loc_put_number(o, &w->f, w->t->hour ? w->t->hour : 24u, n); break;
    case 'm': loc_put_number(o, &w->f, w->t->min, n); break;
    case 's': loc_put_number(o, &w->f, w->t->sec, n); break;
    case 'a': loc_put(o, loc_get(w->l, LOC_AMPM + 2 * (int)width_of(n) + (w->t->hour >= 12))); break;
    case 'B': {
        const proven_u8str_view_t v = loc_get(w->l, LOC_PERIODS);
        if (v.size == 0) w->bad = true; else loc_put(o, entry(v, w->t->hour));
        break;
    }
    default: w->bad = true;
    }
}

/* A CLDR pattern: letters in runs are fields, what is quoted is itself. */
static void put_pattern(loc_out_t *o, when_t *w, proven_u8str_view_t p) {
    bool quoted = false;
    const proven_u8str_view_t digits = w->f.digits;
    if (p.size && p.ptr[0] == 2) {                         /* in Chinese digits */
        w->f.digits = (proven_u8str_view_t){ .ptr = (const proven_byte_t *)"\xe3\x80\x87\xe4\xb8\x80\xe4\xba\x8c\xe4\xb8\x89\xe5\x9b\x9b\xe4\xba\x94\xe5\x85\xad\xe4\xb8\x83\xe5\x85\xab\xe4\xb9\x9d", .size = 30 };
        p = (proven_u8str_view_t){ .ptr = p.ptr + 1, .size = p.size - 1 };
    }
    for (proven_size_t i = 0; i < p.size;) {
        const proven_byte_t c = p.ptr[i];
        if (c == '\'') {
            if (i + 1 < p.size && p.ptr[i + 1] == '\'') { loc_put(o, (proven_u8str_view_t){ .ptr = p.ptr + i, .size = 1 }); i += 2; }
            else { quoted = !quoted; i++; }
        } else if (!quoted && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {
            int n = 0;
            while (i < p.size && p.ptr[i] == c) { n++; i++; }
            put_field(o, w, c, n);
        } else { loc_put(o, (proven_u8str_view_t){ .ptr = p.ptr + i, .size = 1 }); i++; }
    }
    w->f.digits = digits;
}

static proven_err_t when_date(when_t *w) {
    const proven_calendar_date_t g = { .year = w->t->year, .month = w->t->month, .day = w->t->day };
    proven_i32 day = 0;
    proven_err_t e = proven_calendar_day(&proven_calendar_gregorian, &g, &day);
    if (e != PROVEN_OK) return e;
    w->weekday = proven_calendar_weekday(day);
    const proven_calendar_t *c = w->l->calendar ? w->l->calendar : &proven_calendar_gregorian;
    e = proven_calendar_date(c, day, &w->d);
    /* Months that are the Gregorian ones have their names. */
    w->other = e == PROVEN_OK && (w->d.month != g.month || w->d.day != g.day || c->new_year != proven_calendar_gregorian.new_year);
    w->words = loc_get(w->l, LOC_X_DATES).size > 0;
    w->adar = loc_get(w->l, LOC_X_MONTHS + 13).size > 0;
    return e;
}

static bool time_ok(const proven_datetime_t *t) { return t->hour <= 23 && t->min <= 59 && t->sec <= 60; }

static proven_u8str_view_t date_pattern(const proven_locale_t *l, proven_locale_date_style_t s) {
    if (s <= PROVEN_LOCALE_DATE_SHORT) {
        const proven_u8str_view_t x = loc_get(l, LOC_X_DATES + (int)s);
        return x.size ? x : loc_get(l, LOC_DATES + (int)s);
    }
    return loc_get(l, LOC_FORMS + (int)s - (int)PROVEN_LOCALE_DATE_YEAR_MONTH);
}

static proven_u8str_view_t time_pattern(const proven_locale_t *l, proven_locale_time_style_t s) {
    const proven_u8str_view_t p = loc_get(l, LOC_TIMES + (s == PROVEN_LOCALE_TIME_SHORT ? 3 : 2));
    /* Asked for the other clock: the pattern of it. */
    bool twelve = false, quoted = false;
    for (proven_size_t i = 0; i < p.size; ++i) {
        if (p.ptr[i] == '\'') quoted = !quoted;
        else if (!quoted && (p.ptr[i] == 'h' || p.ptr[i] == 'K')) twelve = true;
    }
    if (twelve == (proven_locale_hours(l) == 12)) return p;
    return loc_get(l, s == PROVEN_LOCALE_TIME_SHORT ? (twelve ? LOC_FORMS + 7 : LOC_FORMS + 8) : (twelve ? LOC_FORMS + 13 : LOC_FORMS + 12));
}

static proven_err_t finish(const loc_out_t *o, const when_t *w, proven_size_t *written) {
    if (w->bad) return PROVEN_ERR_UNSUPPORTED;
    if (o->over) return PROVEN_ERR_OUT_OF_BOUNDS;
    *written = o->n;
    return PROVEN_OK;
}

proven_err_t proven_locale_date(const proven_locale_t *l, const proven_datetime_t *t, proven_locale_date_style_t style, proven_mem_mut_t out, proven_size_t *written) {
    if (!l || !t || !written || (!out.ptr && out.size) || (unsigned)style > PROVEN_LOCALE_DATE_NUMBERS) return PROVEN_ERR_INVALID_ARG;
    when_t w = { .l = l, .f = proven_locale_numfmt(l), .t = t };
    const proven_err_t e = when_date(&w);
    if (e != PROVEN_OK) return e;
    loc_out_t o = { .p = out.ptr, .cap = out.size };
    put_pattern(&o, &w, date_pattern(l, style));
    return finish(&o, &w, written);
}

proven_err_t proven_locale_time(const proven_locale_t *l, const proven_datetime_t *t, proven_locale_time_style_t style, proven_mem_mut_t out, proven_size_t *written) {
    if (!l || !t || !written || (!out.ptr && out.size) || (unsigned)style > PROVEN_LOCALE_TIME_SECONDS || !time_ok(t)) return PROVEN_ERR_INVALID_ARG;
    when_t w = { .l = l, .f = proven_locale_numfmt(l), .t = t };
    loc_out_t o = { .p = out.ptr, .cap = out.size };
    put_pattern(&o, &w, time_pattern(l, style));
    return finish(&o, &w, written);
}

proven_err_t proven_locale_datetime(const proven_locale_t *l, const proven_datetime_t *t, proven_locale_date_style_t date, proven_locale_time_style_t time, proven_mem_mut_t out, proven_size_t *written) {
    if (!l || !t || !written || (!out.ptr && out.size) || (unsigned)date > PROVEN_LOCALE_DATE_SHORT || (unsigned)time > PROVEN_LOCALE_TIME_SECONDS || !time_ok(t)) return PROVEN_ERR_INVALID_ARG;
    when_t w = { .l = l, .f = proven_locale_numfmt(l), .t = t };
    const proven_err_t e = when_date(&w);
    if (e != PROVEN_OK) return e;
    loc_out_t o = { .p = out.ptr, .cap = out.size };
    /* "{1} 'at' {0}": the date, quoted words, the time. */
    const proven_u8str_view_t p = loc_get(l, LOC_BOTH + (int)date);
    bool quoted = false;
    for (proven_size_t i = 0; i < p.size; ++i) {
        if (p.ptr[i] == '\'') {
            if (i + 1 < p.size && p.ptr[i + 1] == '\'') { loc_put(&o, (proven_u8str_view_t){ .ptr = p.ptr + i, .size = 1 }); i++; }
            else quoted = !quoted;
        } else if (!quoted && i + 2 < p.size && p.ptr[i] == '{' && p.ptr[i + 2] == '}') {
            put_pattern(&o, &w, p.ptr[i + 1] == '1' ? date_pattern(l, date) : time_pattern(l, time));
            i += 2;
        } else loc_put(&o, (proven_u8str_view_t){ .ptr = p.ptr + i, .size = 1 });
    }
    return finish(&o, &w, written);
}
