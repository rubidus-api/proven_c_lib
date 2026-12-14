/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_INTERNAL_NUMBER_H
#define PROVEN_INTERNAL_NUMBER_H


#include "proven_internal_locale.h"
/* The shape of a number pattern: what stands before and after the number, and its groups. */
typedef struct { proven_u8str_view_t before, after; proven_u8 group[2]; } pattern_t;

static inline bool in_number(proven_byte_t c) { return c == '#' || c == '0' || c == ',' || c == '.'; }

static inline pattern_t pattern_read(proven_u8str_view_t p) {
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
static inline proven_u8str_view_t pattern_side(proven_u8str_view_t p, bool negative, bool *minus) {
    proven_size_t i = 0;
    bool quoted = false;
    while (i < p.size && (quoted || p.ptr[i] != ';')) { if (p.ptr[i] == '\'') quoted = !quoted; i++; }
    *minus = negative && i == p.size;
    if (negative && i < p.size) return (proven_u8str_view_t){ .ptr = p.ptr + i + 1, .size = p.size - i - 1 };
    return (proven_u8str_view_t){ .ptr = p.ptr, .size = i };
}

static inline void set_groups(proven_numfmt_t *f, const pattern_t *p) {
    f->grouping[0] = p->group[0];
    f->grouping[1] = p->group[1] != p->group[0] ? p->group[1] : 0;
}


static inline void put_affix(loc_out_t *o, proven_u8str_view_t a, const proven_locale_t *l, proven_u8str_view_t currency) {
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


#endif /* PROVEN_INTERNAL_NUMBER_H */
