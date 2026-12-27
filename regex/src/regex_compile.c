/* SPDX-License-Identifier: MIT */
/* regex_compile.c - a pattern into a program for the Pike VM (RFC-0075).
 *
 * One pass over the pattern, no tree: instructions are written as the pattern is read, a
 * repetition copies the instructions of its atom, and an alternation inserts a SPLIT before its
 * first branch. Jumps are relative, so copied and moved code needs no change. The grammar and
 * meaning are those of the text editor prov (its RFC-0009), with what RFC-0075 adds: classes
 * of code points, inline flags, one-character look-around, \Q...\E and the limits. */

#include "proven_internal_regex.h"
#include "proven/utf.h"
#include "proven/error.h"

#define RX_INF        ((proven_u32)0xffffffffu)
#define RX_MAX_INSTS  ((proven_size_t)65535)
#define RX_MAX_DEPTH  250u
#define RX_MAX_SCRATCH ((proven_size_t)16u * 1024u * 1024u)

typedef struct {
    const proven_byte_t *p;
    proven_size_t        n, i;
    proven_allocator_t   a;
    rx_inst_t           *ins;
    proven_size_t        nins, capins;
    rx_class_t          *cls;
    proven_size_t        ncls, capcls;
    rx_range_t          *rng;
    proven_size_t        nrng, caprng;
    rx_range_t          *tmp; /* the ranges of the class being read */
    proven_size_t        ntmp, captmp;
    proven_size_t        groups;
    proven_u32           max_backref;
    proven_size_t        max_backref_at;
    unsigned             flags; /* in force at this point of the pattern */
    bool                 quote; /* inside \Q...\E */
    bool                 has_ze;
    proven_err_t         err;
    proven_size_t        at;
    const char          *why;
} rxc_t;

static bool fail_at(rxc_t *c, proven_err_t err, proven_size_t at, const char *why) {
    if (PROVEN_IS_OK(c->err)) {
        c->err = err;
        c->at  = at;
        c->why = why;
    }
    return false;
}
static bool fail(rxc_t *c, proven_err_t err, const char *why) { return fail_at(c, err, c->i, why); }

/* Room for `more` elements of `size` bytes in *buf (cap *cap); false and NOMEM when there is none. */
static bool grow(rxc_t *c, void **buf, proven_size_t *cap, proven_size_t have, proven_size_t more, proven_size_t size) {
    if (have + more <= *cap) return true;
    proven_size_t want = *cap ? *cap : 16;
    while (want < have + more) {
        if (want > ((proven_size_t)-1) / 2 / size) return fail(c, PROVEN_ERR_NOMEM, "out of memory");
        want *= 2;
    }
    proven_result_mem_mut_t m = *buf ? c->a.realloc_fn(c->a.ctx, *buf, *cap * size, want * size, 8)
                                     : c->a.alloc_fn(c->a.ctx, want * size, 8);
    if (!PROVEN_IS_OK(m.err) || !m.value.ptr) return fail(c, PROVEN_ERR_NOMEM, "out of memory");
    *buf = m.value.ptr;
    *cap = want;
    return true;
}

static bool room(rxc_t *c, proven_size_t more) {
    if (c->nins + more > RX_MAX_INSTS) return fail(c, PROVEN_ERR_LIMIT, "the pattern makes more than 65,535 instructions");
    return grow(c, (void **)&c->ins, &c->capins, c->nins, more, sizeof(rx_inst_t));
}

static bool emit(rxc_t *c, rx_inst_t in) {
    if (!room(c, 1)) return false;
    c->ins[c->nins++] = in;
    return true;
}

/* One instruction at `at`; those from `at` on move up one (their jumps are relative). */
static bool insert(rxc_t *c, proven_size_t at, rx_inst_t in) {
    if (!room(c, 1)) return false;
    for (proven_size_t k = c->nins; k > at; --k) c->ins[k] = c->ins[k - 1];
    c->ins[at] = in;
    ++c->nins;
    return true;
}

/* The instructions [from, from + len) once more at the end. */
static bool copy(rxc_t *c, proven_size_t from, proven_size_t len) {
    if (!room(c, len)) return false;
    for (proven_size_t k = 0; k < len; ++k) c->ins[c->nins + k] = c->ins[from + k];
    c->nins += len;
    return true;
}

static rx_inst_t op(proven_u8 o, proven_u8 a, proven_i32 x, proven_i32 y) {
    return (rx_inst_t){ .op = o, .a = a, .x = x, .y = y };
}

/* ---- classes ------------------------------------------------------------------------------- */

typedef struct {
    proven_u32    ascii[4];
    proven_size_t base; /* its ranges are c->tmp[base .. c->ntmp) */
} cbuild_t;

static void cb_begin(rxc_t *c, cbuild_t *b) {
    for (int k = 0; k < 4; ++k) b->ascii[k] = 0;
    b->base = c->ntmp;
}

static bool cb_add(rxc_t *c, cbuild_t *b, proven_u32 lo, proven_u32 hi) {
    for (proven_u32 cp = lo; cp <= hi && cp < 128; ++cp) b->ascii[cp >> 5] |= 1u << (cp & 31);
    if (hi < 128) return true;
    if (lo < 128) lo = 128;
    if (!grow(c, (void **)&c->tmp, &c->captmp, c->ntmp, 1, sizeof(rx_range_t))) return false;
    c->tmp[c->ntmp++] = (rx_range_t){ lo, hi };
    return true;
}

static bool cb_has_ascii(const cbuild_t *b, proven_u32 cp) { return (b->ascii[cp >> 5] >> (cp & 31)) & 1u; }

enum { PRED_D = 'd', PRED_W = 'w', PRED_S = 's' };

static bool pred_has(int which, proven_u32 cp) {
    switch (which) {
    case PRED_D: return cp >= '0' && cp <= '9';
    case PRED_W: return (cp >= '0' && cp <= '9') || ((cp | 0x20) >= 'a' && (cp | 0x20) <= 'z') || cp == '_';
    default:     return cp == ' ' || (cp >= '\t' && cp <= '\r');
    }
}

/* \d \w \s into the class, or (`neg`) everything but them. */
static bool cb_pred(rxc_t *c, cbuild_t *b, int which, bool neg) {
    for (proven_u32 cp = 0; cp < 128; ++cp)
        if (pred_has(which, cp) != neg) b->ascii[cp >> 5] |= 1u << (cp & 31);
    return neg ? cb_add(c, b, 128, 0x10FFFF) : true;
}

/* r[i] down to its place in the heap of the first n, largest `lo` on top. */
static void range_sift(rx_range_t *r, proven_size_t i, proven_size_t n) {
    const rx_range_t v = r[i];
    for (proven_size_t k; (k = 2 * i + 1) < n; i = k) {
        if (k + 1 < n && r[k + 1].lo > r[k].lo) ++k;
        if (r[k].lo <= v.lo) break;
        r[i] = r[k];
    }
    r[i] = v;
}

/* By lo. A short class by insertion; a long one, whose order the pattern's writer chooses, by heap. */
static void range_sort(rx_range_t *r, proven_size_t n) {
    if (n > 32) {
        for (proven_size_t i = n / 2; i-- > 0;) range_sift(r, i, n);
        for (proven_size_t end = n - 1; end > 0; --end) {
            const rx_range_t t = r[0];
            r[0] = r[end];
            r[end] = t;
            range_sift(r, 0, end);
        }
        return;
    }
    for (proven_size_t k = 1; k < n; ++k) {
        const rx_range_t v = r[k];
        proven_size_t j = k;
        while (j > 0 && r[j - 1].lo > v.lo) { r[j] = r[j - 1]; --j; }
        r[j] = v;
    }
}

/* The class as built (ASCII letters folded when case is ignored), stored; its number in *out. */
static bool cb_end(rxc_t *c, cbuild_t *b, bool negated, proven_u32 *out) {
    if (c->flags & PROVEN_REGEX_ICASE) {
        for (proven_u32 cp = 'a'; cp <= 'z'; ++cp) {
            if (cb_has_ascii(b, cp) || cb_has_ascii(b, cp - 32)) {
                b->ascii[cp >> 5] |= 1u << (cp & 31);
                b->ascii[(cp - 32) >> 5] |= 1u << ((cp - 32) & 31);
            }
        }
    }
    proven_size_t n = c->ntmp - b->base;
    rx_range_t   *r = n ? c->tmp + b->base : NULL;
    range_sort(r, n);
    proven_size_t m = 0;
    for (proven_size_t k = 0; k < n; ++k) {
        if (m > 0 && r[k].lo <= r[m - 1].hi + 1) {
            if (r[k].hi > r[m - 1].hi) r[m - 1].hi = r[k].hi;
        } else {
            r[m++] = r[k];
        }
    }
    if (!grow(c, (void **)&c->rng, &c->caprng, c->nrng, m, sizeof(rx_range_t))) return false;
    if (!grow(c, (void **)&c->cls, &c->capcls, c->ncls, 1, sizeof(rx_class_t))) return false;
    rx_class_t cl = { .first = (proven_u32)c->nrng, .n = (proven_u32)m, .negated = negated };
    for (int k = 0; k < 4; ++k) cl.ascii[k] = b->ascii[k];
    for (proven_size_t k = 0; k < m; ++k) c->rng[c->nrng++] = r[k];
    c->ntmp = b->base;
    *out = (proven_u32)c->ncls;
    c->cls[c->ncls++] = cl;
    return true;
}

/* ---- characters and escapes ------------------------------------------------------------------ */

/* The code point at c->i, stepped over. */
static bool next_cp(rxc_t *c, proven_u32 *cp) {
    proven_utf8_char_t ch = proven_utf8_decode_next((proven_u8str_view_t){ c->p, c->n }, c->i);
    if (!PROVEN_IS_OK(ch.err)) return fail(c, PROVEN_ERR_INVALID_ENCODING, "the pattern is not well-formed UTF-8");
    *cp = ch.cp;
    c->i += ch.len;
    return true;
}

static int hexval(proven_byte_t b) {
    if (b >= '0' && b <= '9') return b - '0';
    b |= 0x20;
    return b >= 'a' && b <= 'f' ? b - 'a' + 10 : -1;
}

/* `digits` hex digits (0 = one to six inside braces) at c->i. */
static bool hex_cp(rxc_t *c, proven_size_t at, unsigned digits, proven_u32 *cp) {
    proven_u32 v = 0;
    if (digits == 0) {
        unsigned k = 0;
        while (c->i < c->n && c->p[c->i] != '}') {
            int h = hexval(c->p[c->i]);
            if (h < 0 || ++k > 6) return fail_at(c, PROVEN_ERR_INVALID_FORMAT, at, "\\x{...} holds one to six hex digits");
            v = v * 16 + (proven_u32)h;
            ++c->i;
        }
        if (c->i >= c->n || k == 0) return fail_at(c, PROVEN_ERR_INVALID_FORMAT, at, "\\x{...} holds one to six hex digits");
        ++c->i;
    } else {
        for (unsigned k = 0; k < digits; ++k) {
            int h = c->i < c->n ? hexval(c->p[c->i]) : -1;
            if (h < 0) return fail_at(c, PROVEN_ERR_INVALID_FORMAT, at, digits == 2 ? "\\x is followed by two hex digits" : "\\u is followed by four hex digits");
            v = v * 16 + (proven_u32)h;
            ++c->i;
        }
    }
    if (v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) return fail_at(c, PROVEN_ERR_INVALID_FORMAT, at, "the escape names no Unicode scalar value");
    *cp = v;
    return true;
}

typedef enum { ESC_CHAR, ESC_PRED, ESC_WORDB, ESC_NWORDB, ESC_ZS, ESC_ZE, ESC_QUOTE, ESC_BACKREF } esc_kind_t;

typedef struct {
    esc_kind_t kind;
    proven_u32 cp;   /* ESC_CHAR */
    int        pred; /* ESC_PRED: 'd' 'w' 's' */
    bool       neg;  /* ESC_PRED: \D \W \S */
} esc_t;

/* After a backslash at `at`; c->i is past it. */
static bool escape(rxc_t *c, proven_size_t at, esc_t *e) {
    if (c->i >= c->n) return fail_at(c, PROVEN_ERR_INVALID_FORMAT, at, "the pattern ends with a backslash");
    proven_byte_t b = c->p[c->i];
    if (b >= 0x80) { /* a non-ASCII character escaped: itself */
        e->kind = ESC_CHAR;
        return next_cp(c, &e->cp);
    }
    ++c->i;
    e->kind = ESC_CHAR;
    switch (b) {
    case 'd': case 'w': case 's': case 'D': case 'W': case 'S':
        e->kind = ESC_PRED;
        e->pred = b | 0x20;
        e->neg  = b < 'a';
        return true;
    case 'b': e->kind = ESC_WORDB; return true;
    case 'B': e->kind = ESC_NWORDB; return true;
    case 'Q': e->kind = ESC_QUOTE; return true;
    case 'z':
        if (c->i < c->n && (c->p[c->i] == 's' || c->p[c->i] == 'e')) {
            e->kind = c->p[c->i++] == 's' ? ESC_ZS : ESC_ZE;
            return true;
        }
        return fail_at(c, PROVEN_ERR_INVALID_FORMAT, at, "\\z is followed by s or e (\\zs, \\ze)");
    case 't': e->cp = '\t'; return true;
    case 'n': e->cp = '\n'; return true;
    case 'r': e->cp = '\r'; return true;
    case 'f': e->cp = '\f'; return true;
    case 'v': e->cp = '\v'; return true;
    case 'a': e->cp = 0x07; return true;
    case 'e': e->cp = 0x1B; return true;
    case '0': e->cp = 0; return true;
    case 'x':
        if (c->i < c->n && c->p[c->i] == '{') {
            ++c->i;
            return hex_cp(c, at, 0, &e->cp);
        }
        return hex_cp(c, at, 2, &e->cp);
    case 'u': return hex_cp(c, at, 4, &e->cp);
    default:
        if (b >= '1' && b <= '9') {
            e->kind = ESC_BACKREF;
            e->cp   = (proven_u32)(b - '0');
            return true;
        }
        if ((b >= '0' && b <= '9') || ((b | 0x20) >= 'a' && (b | 0x20) <= 'z'))
            return fail_at(c, PROVEN_ERR_INVALID_FORMAT, at, "an escape not defined here");
        e->cp = b; /* \. \* \\ \( ... : the character itself */
        return true;
    }
}

/* ---- atoms ----------------------------------------------------------------------------------- */

static bool is_ascii_letter(proven_u32 cp) { return (cp | 0x20) >= 'a' && (cp | 0x20) <= 'z'; }

/* One character as an instruction: a class of both cases when case is ignored. */
static bool emit_char(rxc_t *c, proven_u32 cp) {
    if ((c->flags & PROVEN_REGEX_ICASE) && is_ascii_letter(cp)) {
        cbuild_t b;
        cb_begin(c, &b);
        proven_u32 k;
        return cb_add(c, &b, cp, cp) && cb_end(c, &b, false, &k) && emit(c, op(RXO_CLASS, 0, (proven_i32)k, 0));
    }
    return emit(c, op(RXO_CHAR, 0, (proven_i32)cp, 0));
}

/* [...] after its '['; the class number in *k. */
static bool bracket(rxc_t *c, proven_size_t open, proven_u32 *k) {
    cbuild_t b;
    cb_begin(c, &b);
    bool negated = false, first = true;
    if (c->i < c->n && c->p[c->i] == '^') {
        negated = true;
        ++c->i;
    }
    while (c->i < c->n && (first || c->p[c->i] != ']')) {
        first = false;
        proven_u32 lo;
        if (c->p[c->i] == '\\') {
            proven_size_t at = c->i++;
            esc_t e;
            if (!escape(c, at, &e)) return false;
            if (e.kind == ESC_PRED) {
                if (!cb_pred(c, &b, e.pred, e.neg)) return false;
                continue;
            }
            if (e.kind != ESC_CHAR) return fail_at(c, PROVEN_ERR_INVALID_FORMAT, at, "only characters and \\d \\w \\s stand in a class");
            lo = e.cp;
        } else if (!next_cp(c, &lo)) {
            return false;
        }
        proven_u32 hi = lo;
        if (c->i + 1 < c->n && c->p[c->i] == '-' && c->p[c->i + 1] != ']') {
            proven_size_t dash = c->i++;
            if (c->p[c->i] == '\\') {
                proven_size_t at = c->i++;
                esc_t e;
                if (!escape(c, at, &e)) return false;
                if (e.kind != ESC_CHAR) return fail_at(c, PROVEN_ERR_INVALID_FORMAT, at, "a range ends with a character");
                hi = e.cp;
            } else if (!next_cp(c, &hi)) {
                return false;
            }
            if (hi < lo) return fail_at(c, PROVEN_ERR_INVALID_FORMAT, dash, "a range goes downwards");
        }
        if (!cb_add(c, &b, lo, hi)) return false;
    }
    if (c->i >= c->n) return fail_at(c, PROVEN_ERR_INVALID_FORMAT, open, "a class is not closed by ]");
    ++c->i;
    return cb_end(c, &b, negated, k);
}

/* One character item for a look-around: a character, an escape for one or a class. */
static bool lookaround_item(rxc_t *c, proven_u32 *k) {
    if (c->i >= c->n) return fail(c, PROVEN_ERR_INVALID_FORMAT, "a look-around holds one character");
    proven_size_t at = c->i;
    proven_byte_t ch = c->p[c->i];
    cbuild_t      b;
    if (ch == '[') {
        ++c->i;
        return bracket(c, at, k);
    }
    cb_begin(c, &b);
    if (ch == '.') {
        ++c->i;
        if (!(c->flags & PROVEN_REGEX_DOTALL)) {
            if (!cb_add(c, &b, '\n', '\n')) return false;
            if (c->flags & PROVEN_REGEX_UNICODE_LINES) {
                if (!cb_add(c, &b, '\r', '\r') || !cb_add(c, &b, 0x0085u, 0x0085u) ||
                    !cb_add(c, &b, 0x2028u, 0x2029u))
                    return false;
            }
        }
        return cb_end(c, &b, true, k); /* everything but what is in */
    }
    if (ch == '(' || ch == ')' || ch == '|' || ch == '*' || ch == '+' || ch == '?' || ch == '^' || ch == '$')
        return fail(c, PROVEN_ERR_INVALID_FORMAT, "a look-around holds one character");
    proven_u32 cp;
    if (ch == '\\') {
        ++c->i;
        esc_t e;
        if (!escape(c, at, &e)) return false;
        if (e.kind == ESC_PRED) return cb_pred(c, &b, e.pred, e.neg) && cb_end(c, &b, false, k);
        if (e.kind != ESC_CHAR) return fail_at(c, PROVEN_ERR_INVALID_FORMAT, at, "a look-around holds one character");
        cp = e.cp;
    } else if (!next_cp(c, &cp)) {
        return false;
    }
    return cb_add(c, &b, cp, cp) && cb_end(c, &b, false, k);
}

static bool alt(rxc_t *c, unsigned depth);

/* Flags letters at c->i up to ':' or ')': (?i) (?-s) (?im-s:...). Applied to *f. */
static bool flag_letters(rxc_t *c, proven_size_t open, unsigned *f) {
    bool off = false, any = false;
    while (c->i < c->n && c->p[c->i] != ':' && c->p[c->i] != ')') {
        proven_byte_t l = c->p[c->i++];
        unsigned bit = l == 'i' ? PROVEN_REGEX_ICASE : l == 'm' ? PROVEN_REGEX_MULTILINE : l == 's' ? PROVEN_REGEX_DOTALL : 0;
        if (l == '-' && !off) {
            off = true;
            continue;
        }
        if (!bit) return fail_at(c, PROVEN_ERR_INVALID_FORMAT, open, "unknown group form: (?: (?= (?! (?<= (?<! or flags i m s");
        *f = off ? (*f & ~bit) : (*f | bit);
        any = true;
    }
    if (c->i >= c->n) return fail_at(c, PROVEN_ERR_INVALID_FORMAT, open, "a group is not closed by )");
    if (!any) return fail_at(c, PROVEN_ERR_INVALID_FORMAT, open, "unknown group form: (?: (?= (?! (?<= (?<! or flags i m s");
    return true;
}

/* A group after its '(' at `open`. */
static bool group(rxc_t *c, proven_size_t open, unsigned depth) {
    unsigned       saved = c->flags;
    proven_size_t  g     = 0;
    if (c->i < c->n && c->p[c->i] == '?') {
        ++c->i;
        proven_byte_t f = c->i < c->n ? c->p[c->i] : 0;
        if (f == ':') {
            ++c->i;
        } else if (f == '=' || f == '!' || (f == '<' && c->i + 1 < c->n && (c->p[c->i + 1] == '=' || c->p[c->i + 1] == '!'))) {
            bool behind = f == '<';
            if (behind) ++c->i;
            bool     neg = c->p[c->i++] == '!';
            proven_u32 k;
            if (!lookaround_item(c, &k)) return false;
            if (c->i >= c->n || c->p[c->i] != ')') return fail_at(c, PROVEN_ERR_INVALID_FORMAT, open, "a look-around holds one character");
            ++c->i;
            proven_u8 kind = behind ? (neg ? RXA_NBEHIND : RXA_BEHIND) : (neg ? RXA_NAHEAD : RXA_AHEAD);
            return emit(c, op(RXO_ASSERT, kind, (proven_i32)k, 0));
        } else {
            unsigned f2 = c->flags;
            if (!flag_letters(c, open, &f2)) return false;
            if (c->p[c->i] == ')') { /* (?i): for the rest of the enclosing group; handled by concat */
                return fail_at(c, PROVEN_ERR_INVALID_FORMAT, open, "internal: flags group");
            }
            ++c->i; /* ':' */
            c->flags = f2;
        }
    } else {
        if (c->groups >= PROVEN_REGEX_GROUPS_MAX) return fail_at(c, PROVEN_ERR_LIMIT, open, "a pattern has at most 255 groups");
        g = ++c->groups;
    }
    if (g && !emit(c, op(RXO_SAVE, 0, (proven_i32)(2 * g), 0))) return false;
    if (!alt(c, depth + 1)) return false;
    if (c->i >= c->n || c->p[c->i] != ')') return fail_at(c, PROVEN_ERR_INVALID_FORMAT, open, "a group is not closed by )");
    ++c->i;
    c->flags = saved;
    return !g || emit(c, op(RXO_SAVE, 0, (proven_i32)(2 * g + 1), 0));
}

static bool atom(rxc_t *c, unsigned depth) {
    proven_size_t at = c->i;
    proven_byte_t b  = c->p[c->i];
    switch (b) {
    case '(': ++c->i; return group(c, at, depth);
    case '[': {
        ++c->i;
        proven_u32 k;
        return bracket(c, at, &k) && emit(c, op(RXO_CLASS, 0, (proven_i32)k, 0));
    }
    case '.': {
        ++c->i;
        proven_u8 a = (c->flags & PROVEN_REGEX_DOTALL) ? 1 : ((c->flags & PROVEN_REGEX_UNICODE_LINES) ? 2 : 0);
        return emit(c, op(RXO_ANY, a, 0, 0));
    }
    case '^': {
        ++c->i;
        proven_u8 a = (c->flags & PROVEN_REGEX_MULTILINE)
            ? ((c->flags & PROVEN_REGEX_UNICODE_LINES) ? RXA_UMBOL : RXA_MBOL)
            : RXA_BOL;
        return emit(c, op(RXO_ASSERT, a, 0, 0));
    }
    case '$': {
        ++c->i;
        proven_u8 a = (c->flags & PROVEN_REGEX_MULTILINE)
            ? ((c->flags & PROVEN_REGEX_UNICODE_LINES) ? RXA_UMEOL : RXA_MEOL)
            : ((c->flags & PROVEN_REGEX_UNICODE_LINES) ? RXA_UEOL : RXA_EOL);
        return emit(c, op(RXO_ASSERT, a, 0, 0));
    }
    case '*': case '+': case '?': return fail(c, PROVEN_ERR_INVALID_FORMAT, "a repetition follows nothing");
    case ')': return fail(c, PROVEN_ERR_INVALID_FORMAT, "a ) closes no group");
    case '\\': {
        ++c->i;
        esc_t e;
        if (!escape(c, at, &e)) return false;
        switch (e.kind) {
        case ESC_CHAR: return emit_char(c, e.cp);
        case ESC_PRED: {
            cbuild_t   bl;
            proven_u32 k;
            cb_begin(c, &bl);
            return cb_pred(c, &bl, e.pred, false) && cb_end(c, &bl, e.neg, &k) && emit(c, op(RXO_CLASS, 0, (proven_i32)k, 0));
        }
        case ESC_WORDB: return emit(c, op(RXO_ASSERT, RXA_WORD, 0, 0));
        case ESC_NWORDB: return emit(c, op(RXO_ASSERT, RXA_NWORD, 0, 0));
        case ESC_ZS: return emit(c, op(RXO_SAVE, 0, 0, 0));
        case ESC_ZE: c->has_ze = true; return emit(c, op(RXO_SAVE, 0, 1, 0));
        case ESC_QUOTE: return fail_at(c, PROVEN_ERR_INVALID_FORMAT, at, "internal: \\Q");
        case ESC_BACKREF:
            if (e.cp > c->max_backref) {
                c->max_backref    = e.cp;
                c->max_backref_at = at;
            }
            return emit(c, op(RXO_BACKREF, (c->flags & PROVEN_REGEX_ICASE) ? 1 : 0, (proven_i32)e.cp, 0));
        }
        return false;
    }
    default: {
        proven_u32 cp;
        return next_cp(c, &cp) && emit_char(c, cp);
    }
    }
}

/* ---- repetition ------------------------------------------------------------------------------ */

static bool read_count(rxc_t *c, proven_u32 *v) {
    proven_size_t start = c->i;
    proven_u32    n = 0;
    while (c->i < c->n && c->p[c->i] >= '0' && c->p[c->i] <= '9') {
        if (n <= 100000u) n = n * 10u + (proven_u32)(c->p[c->i] - '0');
        ++c->i;
    }
    *v = n;
    return c->i > start;
}

/* `{` at c->i: 1 a count (c->i past it), 0 not one (c->i unchanged: '{' is a character). */
static int brace(rxc_t *c, proven_u32 *lo, proven_u32 *hi) {
    proven_size_t save = c->i++;
    if (!read_count(c, lo)) {
        c->i = save;
        return 0;
    }
    *hi = *lo;
    if (c->i < c->n && c->p[c->i] == ',') {
        ++c->i;
        if (!read_count(c, hi)) *hi = RX_INF;
    }
    if (c->i >= c->n || c->p[c->i] != '}') {
        c->i = save;
        return 0;
    }
    ++c->i;
    return 1;
}

/* The atom at [start, end) repeated lo..hi times; lazy prefers fewer. */
static bool repeat(rxc_t *c, proven_size_t start, proven_size_t qat, proven_u32 lo, proven_u32 hi, bool lazy) {
    if (lo > PROVEN_REGEX_COUNT_MAX || (hi != RX_INF && hi > PROVEN_REGEX_COUNT_MAX))
        return fail_at(c, PROVEN_ERR_LIMIT, qat, "a count is at most 1000");
    if (hi != RX_INF && hi < lo) return fail_at(c, PROVEN_ERR_INVALID_FORMAT, qat, "a count goes downwards");
    proven_size_t len = c->nins - start;
    if (len > (proven_size_t)0x7fffffff) return fail_at(c, PROVEN_ERR_LIMIT, qat, "the pattern makes more than 65,535 instructions");
    proven_i32 L = (proven_i32)len;
    if (hi == 0) {
        c->nins = start;
        return true;
    }
    if (lo == 0 && hi == RX_INF) { /* SPLIT body,out ; body ; JMP back */
        if (!insert(c, start, lazy ? op(RXO_SPLIT, 0, L + 2, 1) : op(RXO_SPLIT, 0, 1, L + 2))) return false;
        return emit(c, op(RXO_JMP, 0, -(L + 1), 0));
    }
    for (proven_u32 k = 1; k < lo; ++k)
        if (!copy(c, start, len)) return false;
    if (hi == lo) return true;
    if (hi == RX_INF) {
        if (lo == 1) /* x+: the copy loops, its test after it */
            return emit(c, lazy ? op(RXO_SPLIT, 0, 1, -L) : op(RXO_SPLIT, 0, -L, 1));
        /* x{n,} for n >= 2: n copies and then x*, as prov writes it. The two shapes differ only
         * where x can match empty (RFC-0075 3.5): `(|a){2,}` is not `(|a)(|a)+`. */
        if (!emit(c, lazy ? op(RXO_SPLIT, 0, L + 2, 1) : op(RXO_SPLIT, 0, 1, L + 2)) || !copy(c, start, len)) return false;
        return emit(c, op(RXO_JMP, 0, -(L + 1), 0));
    }
    /* hi - lo optional copies, each "SPLIT body, END ; body", a skip leaving the whole block */
    proven_size_t body  = start;
    proven_size_t first = c->nins; /* where the first optional SPLIT goes */
    if (lo == 0) {
        if (!insert(c, start, op(RXO_SPLIT, 0, 0, 0))) return false;
        body  = start + 1;
        first = start;
    }
    proven_size_t nopt = hi - lo;
    for (proven_size_t k = (lo == 0) ? 1 : 0; k < nopt; ++k) {
        if (!emit(c, op(RXO_SPLIT, 0, 0, 0)) || !copy(c, body, len)) return false;
    }
    proven_size_t end = c->nins;
    for (proven_size_t k = 0; k < nopt; ++k) {
        proven_size_t s   = first + k * (len + 1);
        proven_i32    out = (proven_i32)(end - s);
        c->ins[s] = lazy ? op(RXO_SPLIT, 0, out, 1) : op(RXO_SPLIT, 0, 1, out);
    }
    return true;
}

/* ---- sequence and alternation ---------------------------------------------------------------- */

static bool at_flags_group(rxc_t *c) {
    if (c->i + 2 >= c->n || c->p[c->i] != '(' || c->p[c->i + 1] != '?') return false;
    proven_size_t k = c->i + 2;
    while (k < c->n && (c->p[k] == 'i' || c->p[k] == 'm' || c->p[k] == 's' || c->p[k] == '-')) ++k;
    return k > c->i + 2 && k < c->n && c->p[k] == ')';
}

static bool concat(rxc_t *c, unsigned depth) {
    while (c->i < c->n) {
        proven_byte_t b = c->p[c->i];
        if (c->quote) {
            if (b == '\\' && c->i + 1 < c->n && c->p[c->i + 1] == 'E') {
                c->i += 2;
                c->quote = false;
                continue;
            }
        } else {
            if (b == '|' || b == ')') break;
            if (b == '\\' && c->i + 1 < c->n && c->p[c->i + 1] == 'Q') {
                c->i += 2;
                c->quote = true;
                continue;
            }
            if (at_flags_group(c)) { /* (?i) and the like: for the rest of the enclosing group */
                proven_size_t open = c->i;
                c->i += 2;
                unsigned f = c->flags;
                if (!flag_letters(c, open, &f)) return false;
                ++c->i;
                c->flags = f;
                continue;
            }
        }
        proven_size_t start = c->nins;
        if (c->quote) {
            proven_u32 cp;
            if (!next_cp(c, &cp) || !emit_char(c, cp)) return false;
            if (c->i + 1 < c->n && c->p[c->i] == '\\' && c->p[c->i + 1] == 'E') { /* \Q*\E+ repeats the '*' */
                c->i += 2;
                c->quote = false;
            }
        } else if (!atom(c, depth)) {
            return false;
        }
        bool repeated = false;
        while (c->i < c->n && !c->quote) {
            proven_size_t qat = c->i;
            proven_byte_t q   = c->p[c->i];
            proven_u32    lo, hi;
            if (q == '*' || q == '+' || q == '?') {
                ++c->i;
                lo = q == '+' ? 1 : 0;
                hi = q == '?' ? 1 : RX_INF;
            } else if (q == '{') {
                if (brace(c, &lo, &hi) == 0) break; /* a '{' that is no count: a character, next */
            } else {
                break;
            }
            if (repeated) return fail_at(c, PROVEN_ERR_INVALID_FORMAT, qat, "a repetition follows a repetition");
            repeated  = true;
            bool lazy = false;
            if (c->i < c->n && c->p[c->i] == '?') {
                lazy = true;
                ++c->i;
            }
            if (!repeat(c, start, qat, lo, hi, lazy)) return false;
        }
    }
    return true;
}

static bool alt(rxc_t *c, unsigned depth) {
    if (depth > RX_MAX_DEPTH) return fail(c, PROVEN_ERR_LIMIT, "groups are nested more than 250 deep");
    /* Each branch but the last becomes "SPLIT branch,rest ; branch ; JMP end". A loop, not
     * recursion: a pattern may have thousands of branches. The JMPs are chained through their y
     * (index + 1 of the one before) until the end is known; code before a branch never moves. */
    proven_size_t start = c->nins, chain = 0;
    if (!concat(c, depth)) return false;
    while (c->i < c->n && c->p[c->i] == '|') {
        ++c->i;
        if (!insert(c, start, op(RXO_SPLIT, 0, 1, 0))) return false;
        proven_size_t jmp = c->nins;
        if (!emit(c, op(RXO_JMP, 0, 0, (proven_i32)chain))) return false;
        chain = jmp + 1;
        c->ins[start].y = (proven_i32)(c->nins - start);
        start = c->nins;
        if (!concat(c, depth)) return false;
    }
    while (chain) {
        proven_size_t jmp = chain - 1;
        chain = (proven_size_t)c->ins[jmp].y;
        c->ins[jmp].x = (proven_i32)(c->nins - jmp);
        c->ins[jmp].y = 0;
    }
    return true;
}

/* ---- the whole --------------------------------------------------------------------------------- */

static bool mul_add(proven_size_t *acc, proven_size_t a, proven_size_t b) {
    if (a && b > ((proven_size_t)-1) / a) return false;
    if (*acc > ((proven_size_t)-1) - a * b) return false;
    *acc += a * b;
    return true;
}

proven_size_t proven_internal_regex_scratch_need(proven_size_t n, proven_size_t slots) {
    /* marks, two thread lists (pc and slots each), the stack of adds (2n + 2 pairs), the fresh
     * and the best slots, and room to align each part */
    proven_size_t need = 0;
    const proven_size_t z = sizeof(proven_size_t);
    if (!mul_add(&need, n, 4) || !mul_add(&need, 2 * n, 4) || n > ((proven_size_t)-1) / 2) return 0;
    if (slots && n > ((proven_size_t)-1) / slots) return 0;
    if (!mul_add(&need, 2 * n * slots, z) || !mul_add(&need, 2 * n + 2, 2 * z) || !mul_add(&need, 2 * slots, z)) return 0;
    if (!mul_add(&need, 1, 128)) return 0;
    return need;
}

bool proven_internal_regex_in_class(const proven_regex_t *re, const rx_class_t *c, proven_u32 cp) {
    bool in;
    if (cp < 128) {
        in = (c->ascii[cp >> 5] >> (cp & 31)) & 1u;
    } else {
        const rx_range_t *r  = c->n ? re->ranges + c->first : NULL;
        proven_u32        lo = 0, hi = c->n;
        in = false;
        while (lo < hi) {
            proven_u32 mid = lo + (hi - lo) / 2;
            if (cp < r[mid].lo) hi = mid;
            else if (cp > r[mid].hi) lo = mid + 1;
            else { in = true; break; }
        }
    }
    return in != c->negated;
}

static void free_parts(rxc_t *c) {
    if (c->ins) c->a.free_fn(c->a.ctx, c->ins);
    if (c->cls) c->a.free_fn(c->a.ctx, c->cls);
    if (c->rng) c->a.free_fn(c->a.ctx, c->rng);
    if (c->tmp) c->a.free_fn(c->a.ctx, c->tmp);
}

proven_err_t proven_regex_compile(proven_allocator_t alloc, proven_u8str_view_t pattern, unsigned flags,
                                  proven_regex_t **out, proven_regex_diag_t *diag) {
    if (diag) *diag = (proven_regex_diag_t){ 0, NULL };
    if (!out) return PROVEN_ERR_INVALID_ARG;
    *out = NULL;
    if (!proven_alloc_is_valid(alloc) || (!pattern.ptr && pattern.size) ||
        (flags & ~(unsigned)(PROVEN_REGEX_ICASE | PROVEN_REGEX_MULTILINE | PROVEN_REGEX_DOTALL |
                             PROVEN_REGEX_UNICODE_LINES))) {
        if (diag) diag->why = "invalid arguments";
        return PROVEN_ERR_INVALID_ARG;
    }
    rxc_t c = { .p = pattern.ptr, .n = pattern.size, .a = alloc, .flags = flags, .err = PROVEN_OK };
    if (pattern.size > PROVEN_REGEX_PATTERN_MAX) {
        fail_at(&c, PROVEN_ERR_LIMIT, PROVEN_REGEX_PATTERN_MAX, "a pattern is at most 65,536 bytes");
    } else {
        bool ok = emit(&c, op(RXO_SAVE, 0, 0, 0)) && alt(&c, 0);
        if (ok && c.i < c.n) ok = fail(&c, PROVEN_ERR_INVALID_FORMAT, "a ) closes no group");
        if (ok && c.max_backref > c.groups)
            ok = fail_at(&c, PROVEN_ERR_INVALID_FORMAT, c.max_backref_at, "back reference to a group that does not exist");
        if (ok && !c.has_ze) ok = emit(&c, op(RXO_SAVE, 0, 1, 0));
        if (ok) ok = emit(&c, op(RXO_MATCH, 0, 0, 0));
        (void)ok;
    }
    bool has_backref = false;
    if (PROVEN_IS_OK(c.err)) {
        for (proven_size_t k = 0; k < c.nins; ++k) {
            if (c.ins[k].op == RXO_BACKREF) {
                has_backref = true;
                break;
            }
        }
    }
    proven_size_t slots = 2 * (c.groups + 1) + 1;
    proven_size_t need  = 0;
    if (PROVEN_IS_OK(c.err)) {
        need = has_backref ? proven_internal_regex_back_scratch_need(c.nins, slots, c.groups)
                           : proven_internal_regex_scratch_need(c.nins, slots);
        if (need == 0 || need > RX_MAX_SCRATCH) fail_at(&c, PROVEN_ERR_LIMIT, c.n, "the pattern needs more than 16 MiB to run");
    }
    proven_regex_t *re = NULL;
    if (PROVEN_IS_OK(c.err)) {
        proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, sizeof *re, 8);
        if (!PROVEN_IS_OK(m.err) || !m.value.ptr) fail_at(&c, PROVEN_ERR_NOMEM, c.n, "out of memory");
        else re = (proven_regex_t *)(void *)m.value.ptr;
    }
    if (!PROVEN_IS_OK(c.err)) {
        free_parts(&c);
        if (diag) {
            diag->offset = c.at;
            diag->why    = c.why;
        }
        return c.err;
    }
    if (c.tmp) alloc.free_fn(alloc.ctx, c.tmp);
    *re = (proven_regex_t){ .alloc = alloc, .insts = c.ins, .ninsts = c.nins, .classes = c.cls, .nclasses = c.ncls,
                            .ranges = c.rng, .nranges = c.nrng, .groups = c.groups, .slots = slots,
                            .scratch_bytes = need, .has_ze = c.has_ze, .has_backref = has_backref };
    *out = re;
    return PROVEN_OK;
}

void proven_regex_destroy(proven_regex_t *re) {
    if (!re) return;
    proven_allocator_t a = re->alloc;
    if (re->insts) a.free_fn(a.ctx, re->insts);
    if (re->classes) a.free_fn(a.ctx, re->classes);
    if (re->ranges) a.free_fn(a.ctx, re->ranges);
    a.free_fn(a.ctx, re);
}

proven_regex_info_t proven_regex_info(const proven_regex_t *re) {
    if (!re) return (proven_regex_info_t){ 0, 0, 0, false };
    return (proven_regex_info_t){ .groups = re->groups, .insts = re->ninsts, .scratch_bytes = re->scratch_bytes,
                                  .linear = !re->has_backref };
}
