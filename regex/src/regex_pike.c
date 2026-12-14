/* SPDX-License-Identifier: MIT */
/* regex_pike.c - running a program: the Pike VM and executor dispatch (RFC-0075).
 *
 * Every way the pattern can match is a thread; all of them step over the text together, one
 * character at a time. A list keeps them in priority order, and a thread that reaches an
 * instruction another one already reached at this place dies: the one before it has priority
 * and the same future. That bounds the work by the text's length times the program's size, and
 * it is also what ends empty loops: no path passes the same instruction twice at one position
 * (RFC-0075 3.5). The engine of the text editor prov, with an explicit stack instead of recursion
 * (as Pinax's), the work memory the caller's, and characters instead of bytes. */

#include "proven_internal_regex.h"
#include "proven/utf.h"
#include "proven/error.h"

#define RX_RESTORE ((proven_size_t)1 << (sizeof(proven_size_t) * 8 - 1))

typedef struct {
    proven_size_t  n;
    proven_u32    *pc;
    proven_size_t *sl;
} rx_list_t;

typedef struct {
    const proven_regex_t *re;
    const proven_byte_t  *s;
    proven_size_t         len;
    proven_u32           *mark;
    proven_u32            gen;
    proven_size_t        *stack; /* pairs */
    proven_u64            steps, max;
    bool                  over;
} rx_run_t;

/* ---- characters ------------------------------------------------------------------------------ */

/* The character at sp < len and its length; a malformed sequence is U+FFFD. */
proven_u32 proven_internal_regex_unit_at(const proven_byte_t *s, proven_size_t len, proven_size_t sp, proven_size_t *ulen) {
    proven_byte_t b = s[sp];
    if (b < 0x80) {
        *ulen = 1;
        return b;
    }
    proven_utf8_char_t c = proven_utf8_decode_next((proven_u8str_view_t){ s, len }, sp);
    *ulen = c.len ? c.len : 1;
    return PROVEN_IS_OK(c.err) ? c.cp : 0xFFFD;
}

/* Whether position p of s starts a character as forward decoding from 0 divides the text. A
 * byte that is no continuation byte always starts one; a continuation byte does unless the
 * nearest such byte before it, within three, begins a sequence that covers it. */
bool proven_internal_regex_is_boundary(const proven_byte_t *s, proven_size_t len, proven_size_t p) {
    if (p == 0 || p >= len || (s[p] & 0xC0) != 0x80) return true;
    for (proven_size_t k = 1; k <= 3 && k <= p; ++k) {
        proven_byte_t b = s[p - k];
        if ((b & 0xC0) != 0x80) {
            proven_utf8_char_t c = proven_utf8_decode_next((proven_u8str_view_t){ s, len }, p - k);
            proven_size_t      l = c.len ? c.len : 1;
            return p - k + l <= p;
        }
    }
    return true;
}

/* The character that ends at sp > 0, as forward decoding divides the text. */
proven_u32 proven_internal_regex_unit_before(const proven_byte_t *s, proven_size_t len, proven_size_t sp) {
    for (proven_size_t k = 1; k <= 4 && k <= sp; ++k) {
        proven_byte_t b = s[sp - k];
        if ((b & 0xC0) != 0x80) {
            if (b < 0x80) return k == 1 ? b : 0xFFFD;
            proven_utf8_char_t c = proven_utf8_decode_next((proven_u8str_view_t){ s, len }, sp - k);
            proven_size_t      l = c.len ? c.len : 1;
            if (sp - k + l == sp) return PROVEN_IS_OK(c.err) ? c.cp : 0xFFFD;
            break; /* the bytes after that sequence stand alone */
        }
    }
    proven_byte_t b = s[sp - 1];
    return b < 0x80 ? b : 0xFFFD;
}

static bool is_word(proven_u32 cp) {
    return (cp >= '0' && cp <= '9') || ((cp | 0x20) >= 'a' && (cp | 0x20) <= 'z') || cp == '_';
}

static bool is_uline(proven_u32 cp) {
    return cp == '\n' || cp == '\r' || cp == 0x0085u || cp == 0x2028u || cp == 0x2029u;
}

bool proven_internal_regex_holds(const proven_regex_t *re, const proven_byte_t *s, proven_size_t len,
                                 const rx_inst_t *in, proven_size_t sp) {
    proven_size_t ul;
    switch (in->a) {
    case RXA_BOL: return sp == 0;
    case RXA_EOL: return sp == len;
    case RXA_MBOL: return sp == 0 || s[sp - 1] == '\n';
    case RXA_MEOL: return sp == len || s[sp] == '\n';
    case RXA_UEOL: {
        if (sp == len) return true;
        if (s[sp] == '\n' && sp > 0 && s[sp - 1] == '\r') return false;
        proven_u32 cp = proven_internal_regex_unit_at(s, len, sp, &ul);
        if (cp == '\r' && sp + 1 < len && s[sp + 1] == '\n') return sp + 2 == len;
        return is_uline(cp) && sp + ul == len;
    }
    case RXA_UMBOL: {
        if (sp >= len) return false;
        if (sp == 0) return true;
        proven_u32 prev = proven_internal_regex_unit_before(s, len, sp);
        if (prev == '\r' && s[sp] == '\n') return false;
        return is_uline(prev);
    }
    case RXA_UMEOL: {
        if (sp == len) return true;
        if (s[sp] == '\n' && sp > 0 && s[sp - 1] == '\r') return false;
        return is_uline(proven_internal_regex_unit_at(s, len, sp, &ul));
    }
    case RXA_WORD:
    case RXA_NWORD: {
        bool before = sp > 0 && is_word(proven_internal_regex_unit_before(s, len, sp));
        bool after  = sp < len && is_word(proven_internal_regex_unit_at(s, len, sp, &ul));
        return (before != after) == (in->a == RXA_WORD);
    }
    case RXA_AHEAD:
    case RXA_NAHEAD: {
        bool in_ = sp < len && proven_internal_regex_in_class(re, &re->classes[in->x],
                                                              proven_internal_regex_unit_at(s, len, sp, &ul));
        return in_ == (in->a == RXA_AHEAD);
    }
    default: { /* BEHIND, NBEHIND */
        bool in_ = sp > 0 && proven_internal_regex_in_class(re, &re->classes[in->x],
                                                             proven_internal_regex_unit_before(s, len, sp));
        return in_ == (in->a == RXA_BEHIND);
    }
    }
}

/* ---- threads --------------------------------------------------------------------------------- */

/* The thread at `pc` with `slots`, and every one its jumps, splits, saves and assertions lead to
 * at sp, added to l in priority order; each instruction once per generation. */
static void add(rx_run_t *r, rx_list_t *l, proven_size_t pc0, proven_size_t *slots, proven_size_t sp) {
    const proven_regex_t *re  = r->re;
    const proven_size_t   ns  = re->slots;
    proven_size_t        *st  = r->stack;
    proven_size_t         top = 0;
    st[0] = pc0;
    st[1] = 0;
    top   = 1;
    while (top) {
        --top;
        proven_size_t e = st[2 * top], v = st[2 * top + 1];
        if (e & RX_RESTORE) {
            slots[e & ~RX_RESTORE] = v;
            continue;
        }
        proven_size_t pc = e;
        if (r->mark[pc] == r->gen) continue;
        r->mark[pc] = r->gen;
        if (++r->steps > r->max) {
            r->over = true;
            return;
        }
        const rx_inst_t *in = &re->insts[pc];
        switch (in->op) {
        case RXO_JMP:
            st[2 * top] = (proven_size_t)((long long)pc + in->x);
            st[2 * top + 1] = 0;
            ++top;
            break;
        case RXO_SPLIT:
            st[2 * top] = (proven_size_t)((long long)pc + in->y);
            st[2 * top + 1] = 0;
            ++top;
            st[2 * top] = (proven_size_t)((long long)pc + in->x);
            st[2 * top + 1] = 0;
            ++top;
            break;
        case RXO_SAVE:
            st[2 * top] = RX_RESTORE | (proven_size_t)in->x;
            st[2 * top + 1] = slots[in->x];
            ++top;
            slots[in->x] = sp;
            st[2 * top] = pc + 1;
            st[2 * top + 1] = 0;
            ++top;
            break;
        case RXO_ASSERT:
            if (proven_internal_regex_holds(re, r->s, r->len, in, sp)) {
                st[2 * top] = pc + 1;
                st[2 * top + 1] = 0;
                ++top;
            }
            break;
        default: { /* CHAR, CLASS, ANY wait for a character; MATCH waits to be seen */
            proven_size_t k = l->n++;
            l->pc[k] = (proven_u32)pc;
            proven_size_t *d = &l->sl[k * ns];
            for (proven_size_t j = 0; j < ns; ++j) d[j] = slots[j];
            break;
        }
        }
    }
}

bool proven_internal_regex_takes(const proven_regex_t *re, const rx_inst_t *in, proven_u32 cp) {
    switch (in->op) {
    case RXO_CHAR: return cp == (proven_u32)in->x;
    case RXO_CLASS: return proven_internal_regex_in_class(re, &re->classes[in->x], cp);
    case RXO_ANY:
        if (in->a == 1) return true;
        if (in->a == 2) return !is_uline(cp);
        return cp != '\n';
    default: return false;
    }
}

/* ---- a run --------------------------------------------------------------------------------- */

proven_err_t proven_internal_regex_scratch_ready(proven_regex_scratch_t *s, proven_size_t need) {
    if (s->cap >= need) return PROVEN_OK;
    if (need > s->max) return PROVEN_ERR_LIMIT;
    proven_result_mem_mut_t m = s->alloc.alloc_fn(s->alloc.ctx, need, 8);
    if (!PROVEN_IS_OK(m.err) || !m.value.ptr) return PROVEN_ERR_NOMEM;
    if (s->mem) s->alloc.free_fn(s->alloc.ctx, s->mem);
    s->mem = m.value.ptr;
    s->cap = need;
    return PROVEN_OK;
}

proven_u64 proven_internal_regex_sat_mul(proven_u64 a, proven_u64 b) {
    if (a && b > ~(proven_u64)0 / a) return ~(proven_u64)0;
    return a * b;
}

/* found: *found and, when true, the best thread's slots in best[] and where it matched in *end. */
proven_err_t proven_internal_regex_run_pike(const proven_regex_t *re, proven_regex_scratch_t *s, proven_u8str_view_t hay,
                                            proven_size_t from, rx_run_mode_t mode, proven_u64 max_steps, bool *found,
                                            proven_size_t **best_out, proven_size_t *end) {
    proven_err_t err = proven_internal_regex_scratch_ready(s, re->scratch_bytes);
    if (!PROVEN_IS_OK(err)) return err;
    const proven_size_t n = re->ninsts, ns = re->slots, z = sizeof(proven_size_t);
    unsigned char      *w = s->mem;
    rx_run_t            r = { .re = re, .s = hay.ptr, .len = hay.size };
    rx_list_t           a, b;
    a.sl = (proven_size_t *)(void *)w;  w += n * ns * z;
    b.sl = (proven_size_t *)(void *)w;  w += n * ns * z;
    r.stack = (proven_size_t *)(void *)w; w += (2 * n + 2) * 2 * z;
    proven_size_t *fresh = (proven_size_t *)(void *)w; w += ns * z;
    proven_size_t *best  = (proven_size_t *)(void *)w; w += ns * z;
    r.mark = (proven_u32 *)(void *)w;   w += n * 4;
    a.pc = (proven_u32 *)(void *)w;     w += n * 4;
    b.pc = (proven_u32 *)(void *)w;
    for (proven_size_t k = 0; k < n; ++k) r.mark[k] = 0;
    r.gen = 1;
    r.max = max_steps ? max_steps : proven_internal_regex_sat_mul((proven_u64)hay.size + 1, 2 * (proven_u64)n + 2);
    a.n = b.n = 0;
    rx_list_t *now = &a, *next = &b;
    bool       matched = false;
    proven_size_t sp = from;
    for (;;) {
        if (!matched && (mode == RX_RUN_FIND || sp == from)) { /* a new start here, after all the others */
            for (proven_size_t j = 0; j < ns; ++j) fresh[j] = PROVEN_REGEX_UNSET;
            fresh[ns - 1] = sp;
            add(&r, now, 0, fresh, sp);
            if (r.over) return PROVEN_ERR_LIMIT;
        }
        if (now->n == 0 && (matched || sp >= hay.size || mode != RX_RUN_FIND)) break;
        proven_size_t ul = 0;
        proven_u32    cp = sp < hay.size ? proven_internal_regex_unit_at(r.s, r.len, sp, &ul) : 0;
        if (r.gen == 0xFFFFFFFFu) { /* a long text: start the marks again */
            for (proven_size_t k = 0; k < n; ++k) r.mark[k] = 0;
            r.gen = 1;
        }
        ++r.gen;
        next->n = 0;
        for (proven_size_t t = 0; t < now->n; ++t) {
            const rx_inst_t *in = &re->insts[now->pc[t]];
            proven_size_t   *ts = &now->sl[t * ns];
            if (in->op == RXO_MATCH) {
                if (mode == RX_RUN_WHOLE && sp != hay.size) continue; /* not at the end: this one dies */
                for (proven_size_t j = 0; j < ns; ++j) best[j] = ts[j];
                *end    = sp;
                matched = true;
                break; /* the threads after it have lower priority */
            }
            if (++r.steps > r.max) return PROVEN_ERR_LIMIT;
            if (sp < hay.size && proven_internal_regex_takes(re, in, cp)) {
                add(&r, next, now->pc[t] + 1, ts, sp + ul);
                if (r.over) return PROVEN_ERR_LIMIT;
            }
        }
        rx_list_t *swap = now;
        now  = next;
        next = swap;
        if (sp >= hay.size) break; /* nothing steps past the end */
        sp += ul;
    }
    *found    = matched;
    *best_out = best;
    return PROVEN_OK;
}

static proven_err_t check(const proven_regex_t *re, proven_regex_scratch_t *s, proven_u8str_view_t hay,
                          proven_size_t from, bool *found, proven_regex_span_t *spans, proven_size_t nspans) {
    if (!re || !s || !found || (!hay.ptr && hay.size) || (nspans && !spans)) return PROVEN_ERR_INVALID_ARG;
    if (from > hay.size) return PROVEN_ERR_OUT_OF_BOUNDS;
    if (!proven_internal_regex_is_boundary(hay.ptr, hay.size, from)) return PROVEN_ERR_INVALID_ARG;
    return PROVEN_OK;
}

static void report(const proven_regex_t *re, const proven_size_t *best, proven_size_t end, proven_regex_span_t *spans,
                   proven_size_t nspans) {
    proven_size_t s0 = best[0], e0 = best[1];
    if (e0 == PROVEN_REGEX_UNSET) e0 = end; /* \ze not reached */
    if (e0 < s0) e0 = s0;                   /* \ze before \zs: empty at \zs */
    for (proven_size_t k = 0; k < nspans && k <= re->groups; ++k) {
        if (k == 0) spans[0] = (proven_regex_span_t){ s0, e0 };
        else {
            proven_size_t gs = best[2 * k], ge = best[2 * k + 1];
            spans[k] = (gs == PROVEN_REGEX_UNSET || ge == PROVEN_REGEX_UNSET) ? (proven_regex_span_t){ PROVEN_REGEX_UNSET, PROVEN_REGEX_UNSET }
                                                                              : (proven_regex_span_t){ gs, ge };
        }
    }
    for (proven_size_t k = re->groups + 1; k < nspans; ++k) spans[k] = (proven_regex_span_t){ PROVEN_REGEX_UNSET, PROVEN_REGEX_UNSET };
}

static proven_err_t search(const proven_regex_t *re, proven_regex_scratch_t *s, proven_u8str_view_t hay, proven_size_t from,
                           rx_run_mode_t mode, proven_u64 max_steps, bool *found, proven_regex_span_t *spans,
                           proven_size_t nspans, proven_size_t *true_start, proven_size_t *true_end) {
    proven_err_t err = check(re, s, hay, from, found, spans, nspans);
    if (!PROVEN_IS_OK(err)) return err;
    proven_size_t *best = NULL, end = 0;
    bool           m    = false;
    err = re->has_backref
              ? proven_internal_regex_run_back(re, s, hay, from, mode, max_steps, &m, &best, &end)
              : proven_internal_regex_run_pike(re, s, hay, from, mode, max_steps, &m, &best, &end);
    if (!PROVEN_IS_OK(err)) return err;
    *found = m;
    if (m) {
        report(re, best, end, spans, nspans);
        if (true_start) *true_start = best[re->slots - 1];
        if (true_end) *true_end = end;
    }
    return PROVEN_OK;
}

proven_err_t proven_regex_find(const proven_regex_t *re, proven_regex_scratch_t *s, proven_u8str_view_t hay,
                               proven_size_t from, proven_u64 max_steps, bool *found,
                               proven_regex_span_t *spans, proven_size_t nspans) {
    return search(re, s, hay, from, RX_RUN_FIND, max_steps, found, spans, nspans, NULL, NULL);
}

proven_err_t proven_regex_at(const proven_regex_t *re, proven_regex_scratch_t *s, proven_u8str_view_t hay,
                             proven_size_t from, proven_u64 max_steps, bool *found,
                             proven_regex_span_t *spans, proven_size_t nspans) {
    return search(re, s, hay, from, RX_RUN_AT, max_steps, found, spans, nspans, NULL, NULL);
}

proven_err_t proven_regex_matches(const proven_regex_t *re, proven_regex_scratch_t *s, proven_u8str_view_t hay,
                                  proven_u64 max_steps, bool *found, proven_regex_span_t *spans,
                                  proven_size_t nspans) {
    return search(re, s, hay, 0, RX_RUN_WHOLE, max_steps, found, spans, nspans, NULL, NULL);
}

proven_err_t proven_regex_next(const proven_regex_t *re, proven_regex_scratch_t *s, proven_u8str_view_t hay,
                               proven_size_t *pos, proven_u64 max_steps, bool *found,
                               proven_regex_span_t *spans, proven_size_t nspans) {
    if (!pos) return PROVEN_ERR_INVALID_ARG;
    if (*pos > hay.size && re && s && found && (hay.ptr || !hay.size) && (!nspans || spans)) {
        *found = false;
        return PROVEN_OK;
    }
    proven_size_t ts = 0, te = 0;
    proven_err_t  err = search(re, s, hay, *pos, RX_RUN_FIND, max_steps, found, spans, nspans, &ts, &te);
    if (!PROVEN_IS_OK(err) || !*found) return err;
    if (te > ts) {
        *pos = te;
    } else if (te < hay.size) {
        proven_size_t ul = 1;
        (void)proven_internal_regex_unit_at(hay.ptr, hay.size, te, &ul);
        *pos = te + ul;
    } else {
        *pos = hay.size + 1;
    }
    return PROVEN_OK;
}

proven_err_t proven_regex_scratch_create(proven_allocator_t alloc, proven_size_t max_bytes, proven_regex_scratch_t **out) {
    if (!out) return PROVEN_ERR_INVALID_ARG;
    *out = NULL;
    if (!proven_alloc_is_valid(alloc)) return PROVEN_ERR_INVALID_ARG;
    proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, sizeof(proven_regex_scratch_t), 8);
    if (!PROVEN_IS_OK(m.err) || !m.value.ptr) return PROVEN_ERR_NOMEM;
    proven_regex_scratch_t *s = (proven_regex_scratch_t *)(void *)m.value.ptr;
    *s = (proven_regex_scratch_t){ .alloc = alloc, .max = max_bytes ? max_bytes : (proven_size_t)64u * 1024u * 1024u };
    *out = s;
    return PROVEN_OK;
}

void proven_regex_scratch_destroy(proven_regex_scratch_t *s) {
    if (!s) return;
    proven_allocator_t a = s->alloc;
    if (s->mem) a.free_fn(a.ctx, s->mem);
    a.free_fn(a.ctx, s);
}
