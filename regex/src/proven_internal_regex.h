/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_INTERNAL_REGEX_H
#define PROVEN_INTERNAL_REGEX_H

/* What the compiler (regex_compile.c) leaves for the executors (regex_pike.c, regex_back.c). Not public.
 *
 * The program: instructions whose jumps are relative (x and y count from the instruction itself),
 * so a piece of it can be copied for a counted repetition without change - the layout of the
 * Pinax rex, which grew from prov's engine. Classes hold code points: an ASCII bitmap and
 * a sorted run of ranges above 127. */

#include "proven/regex.h"

enum {
    RXO_CHAR,    /* x: one code point */
    RXO_CLASS,   /* x: a class */
    RXO_ANY,     /* any character; a = 0 not '\n', 1 any, 2 not Unicode line end */
    RXO_SPLIT,   /* go on at +x first, then at +y */
    RXO_JMP,     /* +x */
    RXO_SAVE,    /* x: the slot that takes the position */
    RXO_ASSERT,  /* a: RXA_*; x: the class of a look-around */
    RXO_BACKREF, /* a: 1 if ASCII icase; x: group 1..9 */
    RXO_MATCH
};

enum {
    RXA_BOL,     /* the text's start */
    RXA_EOL,     /* the text's end */
    RXA_MBOL,    /* the start or after '\n' */
    RXA_MEOL,    /* the end or before '\n' */
    RXA_UEOL,    /* the end, or before one trailing Unicode line end */
    RXA_UMBOL,   /* the start (when non-empty), or after a Unicode line end (not at end) */
    RXA_UMEOL,   /* the end, or before a Unicode line end */
    RXA_WORD,    /* \b */
    RXA_NWORD,   /* \B */
    RXA_AHEAD,   /* the next character is in class x */
    RXA_NAHEAD,  /* it is not, or there is none */
    RXA_BEHIND,  /* the character before is in class x */
    RXA_NBEHIND, /* it is not, or there is none */
    RXA_COUNT
};

typedef struct {
    proven_u8  op, a, pad[2];
    proven_i32 x, y;
} rx_inst_t;

typedef struct {
    proven_u32 ascii[4];   /* bit c: code point c (0..127) is in */
    proven_u32 first, n;   /* ranges[first .. first + n): code points above 127 that are in */
    bool       negated;    /* then the class is what is not in the above (and U+FFFD for a malformed unit) */
} rx_class_t;

typedef struct {
    proven_u32 lo, hi;
} rx_range_t;

struct proven_regex {
    proven_allocator_t alloc;
    rx_inst_t         *insts;
    proven_size_t      ninsts;
    rx_class_t        *classes;
    proven_size_t      nclasses;
    rx_range_t        *ranges;
    proven_size_t      nranges;
    proven_size_t      groups;
    proven_size_t      slots;         /* 2 * (groups + 1), then one: where the run began */
    proven_size_t      scratch_bytes; /* initial scratch size */
    bool               has_ze;        /* \ze can leave span 0's end to the program */
    bool               has_backref;   /* uses the bounded backtracking executor */
};

struct proven_regex_scratch {
    proven_allocator_t alloc;
    proven_size_t      max;
    void              *mem;
    proven_size_t      cap;
};

typedef enum { RX_RUN_FIND, RX_RUN_AT, RX_RUN_WHOLE } rx_run_mode_t;

/* The scratch a program needs for Pike VM; 0 when it does not fit a proven_size_t. */
proven_size_t proven_internal_regex_scratch_need(proven_size_t ninsts, proven_size_t slots);

/* The initial scratch a program needs for the backtracking executor; 0 on overflow. */
proven_size_t proven_internal_regex_back_scratch_need(proven_size_t ninsts, proven_size_t slots, proven_size_t groups);

/* Whether code point `cp` is in class `c` of `re`. */
bool proven_internal_regex_in_class(const proven_regex_t *re, const rx_class_t *c, proven_u32 cp);

/* Character and predicate helpers shared between Pike VM and backtracker. */
proven_u32 proven_internal_regex_unit_at(const proven_byte_t *s, proven_size_t len, proven_size_t sp, proven_size_t *ulen);
proven_u32 proven_internal_regex_unit_before(const proven_byte_t *s, proven_size_t len, proven_size_t sp);
bool proven_internal_regex_is_boundary(const proven_byte_t *s, proven_size_t len, proven_size_t p);
bool proven_internal_regex_holds(const proven_regex_t *re, const proven_byte_t *s, proven_size_t len, const rx_inst_t *in, proven_size_t sp);
bool proven_internal_regex_takes(const proven_regex_t *re, const rx_inst_t *in, proven_u32 cp);

proven_err_t proven_internal_regex_scratch_ready(proven_regex_scratch_t *s, proven_size_t need);
proven_u64 proven_internal_regex_sat_mul(proven_u64 a, proven_u64 b);

proven_err_t proven_internal_regex_run_pike(const proven_regex_t *re, proven_regex_scratch_t *s, proven_u8str_view_t hay,
                                            proven_size_t from, rx_run_mode_t mode, proven_u64 max_steps, bool *found,
                                            proven_size_t **best_out, proven_size_t *end);
proven_err_t proven_internal_regex_run_back(const proven_regex_t *re, proven_regex_scratch_t *s, proven_u8str_view_t hay,
                                            proven_size_t from, rx_run_mode_t mode, proven_u64 max_steps, bool *found,
                                            proven_size_t **best_out, proven_size_t *end);

#endif /* PROVEN_INTERNAL_REGEX_H */
