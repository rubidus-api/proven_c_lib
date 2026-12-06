/* SPDX-License-Identifier: MIT */
#include "proven_internal_collation.h"
#include "proven/utf.h"
#include "collation_tables.h"

/* The Unicode Collation Algorithm (RFC-0067) over CLDR's root collation (collation_tables.h) and a tailoring
 * (coll/). Text is decomposed canonically a segment at a time into a fixed buffer, turned into collation
 * elements (CEs), and compared one level after the other; no allocation. */

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define COLL_BUF 160         /* normalized code points held: a segment, and the lookahead of a contraction */
#define COLL_CES 64          /* CEs of one step: the longest expansion is checked by the generator */
#define COLL_HIST 4          /* code points remembered for a preceding context (Japanese) */
#define COLL_MARKS 30        /* UAX #15's stream-safe bound */

static_assert(COLL_ROOT_MAX_EXPANSION < COLL_CES, "an expansion fits the CE buffer");

// ------------------------------------------------------------------------------------------ the tables

static proven_u32 root_value(proven_u32 cp) {
    const proven_size_t mid = coll_root_top[cp >> 12];
    const proven_u16 leaf = coll_root_mid[mid * 64 + ((cp >> 6) & 63)];
    if (leaf & 0x8000u) {   /* a block whose words step evenly: its first word and the step */
        const proven_u32 *l = coll_root_linear + 2 * (proven_size_t)(leaf & 0x7FFFu);
        return l[0] + (cp & 63) * l[1];
    }
    return coll_root_leaf[(proven_size_t)leaf * 64 + (cp & 63)];
}

static unsigned ccc(proven_u32 cp) {
    const proven_size_t mid = coll_ccc_top[cp >> 12];
    const proven_size_t leaf = coll_ccc_mid[mid * 64 + ((cp >> 6) & 63)];
    return coll_ccc_leaf[leaf * 64 + (cp & 63)];
}

/* Whether cp lies in one of n ranges (first, last), ascending. */
static bool in_ranges(const proven_u32 *r, proven_size_t n, proven_u32 cp) {
    proven_size_t lo = 0, hi = n;
    while (lo < hi) {
        const proven_size_t mid = lo + (hi - lo) / 2;
        if (cp < r[2 * mid]) hi = mid;
        else if (cp > r[2 * mid + 1]) lo = mid + 1;
        else return true;
    }
    return false;
}

/* A decimal digit's value (General_Category Nd: runs of ten from a zero), or -1. */
static int digit_value(proven_u32 cp) {
    proven_size_t lo = 0, hi = COUNT(coll_nd_zeros);
    while (lo < hi) {
        const proven_size_t mid = lo + (hi - lo) / 2;
        if (coll_nd_zeros[mid] <= cp) lo = mid + 1;
        else hi = mid;
    }
    if (lo == 0 || cp - coll_nd_zeros[lo - 1] > 9) return -1;
    return (int)(cp - coll_nd_zeros[lo - 1]);
}

/* UCA 10.1.3: the primary of a code point the table does not list, its two 16-bit weights as one. */
static proven_u32 implicit_primary(proven_u32 cp) {
    for (proven_size_t k = 0; k < COUNT(coll_implicit); k += 4)   /* first, last, base, origin */
        if (cp >= coll_implicit[k] && cp <= coll_implicit[k + 1])
            return coll_implicit[k + 2] << 16 | ((cp - coll_implicit[k + 3]) | 0x8000u);
    proven_u32 base = 0xFBC0u;
    if (in_ranges(coll_unified, COUNT(coll_unified) / 2, cp))
        base = (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0xF900 && cp <= 0xFAFF) ? 0xFB40u : 0xFB80u;
    return (base + (cp >> 15)) << 16 | ((cp & 0x7FFFu) | 0x8000u);
}

/* The full canonical decomposition of cp (Hangul's aside), or NULL. */
static const proven_u32 *decomposition(proven_u32 cp, unsigned *n) {
    proven_size_t lo = 0, hi = COUNT(coll_decomp_keys);
    while (lo < hi) {
        const proven_size_t mid = lo + (hi - lo) / 2;
        if (coll_decomp_keys[mid] < cp) lo = mid + 1;
        else hi = mid;
    }
    if (lo == COUNT(coll_decomp_keys) || coll_decomp_keys[lo] != cp) return NULL;
    *n = coll_decomp_values[lo] & 7u;
    return coll_decomp_pool + (coll_decomp_values[lo] >> 3);
}

static bool is_syllable(proven_u32 cp) { return cp >= 0xAC00 && cp <= 0xD7A3; }

static unsigned first_ccc(proven_u32 cp) {
    unsigned n;
    if (is_syllable(cp)) return 0;
    const proven_u32 *d = decomposition(cp, &n);
    return ccc(d ? d[0] : cp);
}

static coll_ce_t from_compact(proven_u32 w, proven_u32 low) {
    const proven_u32 p = (w >> 14) & 0xFFFFu, s = (w >> 5) & 0x1FFu, t = w & 0x1Fu;
    if (!p && !s && !t) return 0;
    const proven_u32 upper = (0x20001F00u >> t) & 1u;   /* tertiaries 08..0C and 1D: upper case */
    return COLL_CE(p << 16 | low, s << COLL_SEC_SHIFT, t << COLL_TER_SHIFT, p && upper ? 2u : 0u);
}

// ------------------------------------------------------------------------------------- the walk of CEs

typedef struct {
    const proven_collation_t *t;
    proven_u32 settings;
    proven_u8str_view_t s;
    proven_size_t pos;                    /* the next byte to decode */
    proven_u32 cp[COLL_BUF];
    unsigned at, len;                     /* normalized code points not taken: cp[at..len), whole segments */
    proven_u32 hist[COLL_HIST];           /* code points taken, the newest last */
    unsigned hist_n;
    coll_ce_t ce[COLL_CES];
    unsigned ce_at, ce_n;
    unsigned max_suffix;
    proven_u32 number_left;               /* digits of a number (numeric) still to give */
    bool after_variable;
} coll_iter_t;

static void iter_init(coll_iter_t *it, const proven_collator_t *c, proven_u8str_view_t s) {
    it->t = c->tailoring_;
    it->settings = c->settings_;
    it->s = s;
    it->pos = 0;
    it->at = it->len = it->hist_n = it->ce_at = it->ce_n = 0;
    it->number_left = 0;
    it->after_variable = false;
    it->max_suffix = COLL_ROOT_MAX_SUFFIX;
    if (it->t && it->t->max_suffix > it->max_suffix) it->max_suffix = it->t->max_suffix;
}

static proven_u32 decode(const coll_iter_t *it, proven_size_t pos, proven_size_t *len) {
    const proven_utf8_char_t c = proven_utf8_decode_next(it->s, pos);
    *len = c.len ? c.len : 1;
    return c.err == PROVEN_OK ? c.cp : 0xFFFDu;
}

static void put(coll_iter_t *it, proven_u32 cp) {
    if (it->len >= COLL_BUF) return;   /* not reached: fill keeps room for a segment */
    it->cp[it->len++] = cp;
}

static void put_decomposed(coll_iter_t *it, proven_u32 cp) {
    unsigned n;
    if (is_syllable(cp)) {
        const proven_u32 s = cp - 0xAC00u;
        put(it, 0x1100u + s / 588);
        put(it, 0x1161u + (s % 588) / 28);
        if (s % 28) put(it, 0x11A7u + s % 28);
        return;
    }
    const proven_u32 *d = decomposition(cp, &n);
    if (!d) {
        put(it, cp);
        return;
    }
    for (unsigned k = 0; k < n; ++k) put(it, d[k]);
}

/* Append the next segment of the text, decomposed and in canonical order: a character and the non-starters
 * after it, at most COLL_MARKS of them. False at the end of the text. */
static bool fill(coll_iter_t *it) {
    if (it->pos >= it->s.size) return false;
    if (it->at > 0 && it->len + 48 > COLL_BUF) {
        for (unsigned k = it->at; k < it->len; ++k) it->cp[k - it->at] = it->cp[k];
        it->len -= it->at;
        it->at = 0;
    }
    if (it->len + 48 > COLL_BUF) return false;
    const unsigned start = it->len;
    proven_size_t l;
    proven_u32 cp = decode(it, it->pos, &l);
    it->pos += l;
    put_decomposed(it, cp);
    unsigned marks = 0;
    for (unsigned k = start; k < it->len; ++k) marks = ccc(it->cp[k]) ? marks + 1 : 0;
    while (it->pos < it->s.size && marks < COLL_MARKS) {
        cp = decode(it, it->pos, &l);
        if (first_ccc(cp) == 0) break;
        it->pos += l;
        const unsigned before = it->len;
        put_decomposed(it, cp);
        for (unsigned k = before; k < it->len; ++k) marks = ccc(it->cp[k]) ? marks + 1 : 0;
    }
    /* Canonical ordering: each run of non-starters, stably by class. */
    for (unsigned k = start + 1; k < it->len; ++k) {
        const proven_u32 x = it->cp[k];
        const unsigned cx = ccc(x);
        if (!cx) continue;
        unsigned j = k;
        while (j > start && ccc(it->cp[j - 1]) > cx) {
            it->cp[j] = it->cp[j - 1];
            --j;
        }
        it->cp[j] = x;
    }
    return true;
}

static void ensure(coll_iter_t *it, unsigned n) {
    while (it->len - it->at < n && fill(it)) {}
}

static void remember(coll_iter_t *it, proven_u32 cp) {
    if (it->hist_n == COLL_HIST) {
        for (unsigned k = 1; k < COLL_HIST; ++k) it->hist[k - 1] = it->hist[k];
        it->hist_n--;
    }
    it->hist[it->hist_n++] = cp;
}

static proven_u32 reorder(const proven_collation_t *t, proven_u32 p) {
    proven_size_t lo = 0, hi = t->reorder_count;
    while (lo < hi) {
        const proven_size_t mid = lo + (hi - lo) / 2;
        const proven_u32 *r = t->reorder + 3 * mid;
        if (p < r[0]) hi = mid;
        else if (p > r[1]) lo = mid + 1;
        else return p - r[0] + r[2];
    }
    return p;
}

static void push(coll_iter_t *it, coll_ce_t ce) {
    if (!ce || it->ce_n >= COLL_CES) return;
    proven_u32 p = COLL_P(ce);
    if (it->settings & COLL_SET_SHIFTED) {
        /* UCA "shifted" without a fourth level: a variable CE, and what weighs nothing at the first level
         * after one, are passed over. */
        if (p >= COLL_ROOT_VARIABLE_FIRST && p <= COLL_ROOT_VARIABLE_TOP) {
            it->after_variable = true;
            return;
        }
        if (!p && it->after_variable) return;
        if (p) it->after_variable = false;
    }
    if (p && it->t && it->t->reorder_count) {
        p = reorder(it->t, p);
        ce = (ce & 0xFFFFFFFFu) | (coll_ce_t)p << 32;
    }
    it->ce[it->ce_n++] = ce;
}

typedef struct {
    proven_u32 v;
    const proven_collation_t *src;        /* whose pools the value refers to; NULL: the root's */
} coll_val_t;

static coll_val_t lookup(const proven_collation_t *t, proven_u32 cp) {
    if (t && t->count && cp >= t->keys[0] && cp <= t->keys[t->count - 1]) {
        proven_size_t lo = 0, hi = t->count;
        while (lo < hi) {
            const proven_size_t mid = lo + (hi - lo) / 2;
            if (t->keys[mid] < cp) lo = mid + 1;
            else hi = mid;
        }
        if (lo < t->count && t->keys[lo] == cp) return (coll_val_t){ t->values[lo], t };
    }
    return (coll_val_t){ root_value(cp), NULL };
}

static const proven_u32 *data_of(const proven_collation_t *src) { return src ? src->data : coll_root_data; }

static void emit(coll_iter_t *it, proven_u32 v, const proven_collation_t *src, proven_u32 cp) {
    if (!(v & COLL_SPECIAL)) {
        push(it, from_compact(v, 0));
        return;
    }
    const proven_u32 pay = COLL_PAYLOAD(v);
    switch (COLL_KIND(v)) {
    case COLL_K_EXP_COMPACT: {
        const proven_u32 *pool = (src ? src->compact : coll_root_compact) + (pay >> 8);
        const unsigned n = pay & 255u;
        for (unsigned k = 0; k < n; ++k) {
            if ((pool[k] & (1u << 30)) && k + 1 < n) {
                push(it, from_compact(pool[k] & ~(1u << 30), (pool[k + 1] >> 14) & 0xFFFFu));
                ++k;
            } else {
                push(it, from_compact(pool[k], 0));
            }
        }
        return;
    }
    case COLL_K_EXP_WIDE:
        for (unsigned k = 0; k < (pay & 255u); ++k) push(it, src->wide[(pay >> 8) + k]);
        return;
    case COLL_K_PRIMARY:
        push(it, COLL_CE(src->primary_base + pay, COLL_COMMON_SEC, COLL_COMMON_TER, 0));
        return;
    case COLL_K_HANGUL2: {
        const proven_u32 s = pay >> 7, k = pay & 127u;
        proven_u32 j[3] = { 0x1100u + s / 588, 0x1161u + (s % 588) / 28, s % 28 ? 0x11A7u + s % 28 : 0 };
        const unsigned n = j[2] ? 3 : 2;
        for (unsigned i = 0; i < n; ++i) {
            coll_ce_t ce = from_compact(root_value(j[i]), 0);
            if (i + 1 == n) ce = (ce & ~((coll_ce_t)0xFFFFu << 16)) | (coll_ce_t)(COLL_COMMON_SEC + k) << 16;
            push(it, ce);
        }
        return;
    }
    default:   /* COLL_K_IMPLICIT */
        push(it, COLL_CE(implicit_primary(cp), COLL_COMMON_SEC, COLL_COMMON_TER, 0));
        return;
    }
}

/* A contraction block: the longest suffix that follows, then the non-starters after it that are not
 * blocked (UCA S2.1.1-3), which leave the buffer. Returns how many code points it takes in a row. */
static unsigned contract(coll_iter_t *it, coll_val_t *v) {
    const proven_u32 *d = data_of(v->src) + COLL_PAYLOAD(v->v);
    proven_u32 best = d[0];
    unsigned best_len = 0;
    ensure(it, 1 + it->max_suffix);
    const unsigned avail = it->len - it->at - 1;
    const proven_u32 *r = d + 2;
    for (proven_u32 k = 0; k < d[1]; ++k) {
        const proven_u32 n = r[0];
        if (n > best_len && n <= avail) {
            proven_u32 i = 0;
            while (i < n && r[1 + i] == it->cp[it->at + 1 + i]) ++i;
            if (i == n) {
                best = r[1 + n];
                best_len = n;
            }
        }
        r += n + 2;
    }
    proven_u32 suffix[16];
    unsigned sn = best_len;
    for (unsigned i = 0; i < sn; ++i) suffix[i] = it->cp[it->at + 1 + i];
    unsigned j = it->at + 1 + best_len, skipped = 0;
    while (j < it->len && sn < 16) {
        const unsigned cc = ccc(it->cp[j]);
        if (!cc) break;
        if (cc > skipped) {
            suffix[sn] = it->cp[j];
            r = d + 2;
            bool hit = false;
            for (proven_u32 k = 0; k < d[1] && !hit; ++k) {
                const proven_u32 n = r[0];
                if (n == sn + 1) {
                    proven_u32 i = 0;
                    while (i < n && r[1 + i] == suffix[i]) ++i;
                    if (i == n) {
                        best = r[1 + n];
                        hit = true;
                    }
                }
                r += n + 2;
            }
            if (hit) {
                ++sn;
                remember(it, it->cp[j]);
                for (unsigned m = j + 1; m < it->len; ++m) it->cp[m - 1] = it->cp[m];
                it->len--;
                continue;
            }
            skipped = cc;
        }
        ++j;
    }
    v->v = best;
    return 1 + best_len;
}

static int take_digit(coll_iter_t *it) {
    if (it->at == it->len && !fill(it)) return 0;
    const proven_u32 cp = it->cp[it->at++];
    remember(it, cp);
    const int d = digit_value(cp);
    return d < 0 ? 0 : d;
}

/* Numeric order: a run of decimal digits is one number. Its first CE says how many digits it has after its
 * leading zeros; the next ones carry four digits each. */
static void start_number(coll_iter_t *it) {
    proven_u32 total = 0, zeros = 0;
    bool leading = true;
    unsigned i = it->at;
    for (; i < it->len && total < 0xFFFFu; ++i) {
        const int d = digit_value(it->cp[i]);
        if (d < 0) break;
        if (leading && d == 0) zeros++;
        else leading = false;
        total++;
    }
    if (i == it->len) {
        proven_size_t pos = it->pos, l;
        while (pos < it->s.size && total < 0xFFFFu) {
            const int d = digit_value(decode(it, pos, &l));
            if (d < 0) break;
            if (leading && d == 0) zeros++;
            else leading = false;
            total++;
            pos += l;
        }
    }
    if (zeros == total) zeros = total - 1;
    for (proven_u32 k = 0; k < zeros; ++k) take_digit(it);
    it->number_left = total - zeros;
    push(it, COLL_CE(COLL_ROOT_DIGIT_PRIMARY | it->number_left, COLL_COMMON_SEC, COLL_COMMON_TER, 0));
}

/* The CEs of the next character or contraction into it->ce; false at the end. */
static bool step(coll_iter_t *it) {
    if (it->number_left) {
        proven_u32 v = 0;
        for (unsigned k = 0; k < 4 && it->number_left; ++k, --it->number_left) v = v * 10 + (proven_u32)take_digit(it);
        push(it, COLL_CE(COLL_ROOT_DIGIT_PRIMARY | v, COLL_COMMON_SEC, COLL_COMMON_TER, 0));
        return true;
    }
    if (it->at == it->len && !fill(it)) return false;
    const proven_u32 cp = it->cp[it->at];
    if ((it->settings & COLL_SET_NUMERIC) && digit_value(cp) >= 0) {
        start_number(it);
        return true;
    }
    coll_val_t v = lookup(it->t, cp);
    if ((v.v & COLL_SPECIAL) && COLL_KIND(v.v) == COLL_K_PREFIX) {
        const proven_u32 *d = data_of(v.src) + COLL_PAYLOAD(v.v);
        proven_u32 res = d[0];
        const proven_u32 *r = d + 2;
        for (proven_u32 k = 0; k < d[1]; ++k) {
            const proven_u32 n = r[0];
            if (n <= it->hist_n) {
                proven_u32 i = 0;
                while (i < n && r[1 + i] == it->hist[it->hist_n - 1 - i]) ++i;
                if (i == n) {
                    res = r[1 + n];
                    break;
                }
            }
            r += n + 2;
        }
        v.v = res;
    }
    unsigned take = 1;
    if ((v.v & COLL_SPECIAL) && COLL_KIND(v.v) == COLL_K_CONTRACT) take = contract(it, &v);
    for (unsigned k = 0; k < take; ++k) remember(it, it->cp[it->at + k]);
    it->at += take;
    emit(it, v.v, v.src, cp);
    return true;
}

/* The next CE that weighs anything; 0 at the end. */
static coll_ce_t next_ce(coll_iter_t *it) {
    while (it->ce_at == it->ce_n) {
        it->ce_at = it->ce_n = 0;
        if (!step(it)) return 0;
    }
    return it->ce[it->ce_at++];
}

// --------------------------------------------------------------------------------------------- levels

enum { LEVEL_PRIMARY, LEVEL_CASE, LEVEL_SECONDARY, LEVEL_TERTIARY };

static unsigned strength_of(proven_u32 settings) { return (settings & COLL_SET_STRENGTH) >> 6; }
static unsigned case_first(proven_u32 settings) { return (settings & COLL_SET_CASE_FIRST) >> 3; }

/* The levels a collator compares, in order; their count. */
static unsigned levels_of(proven_u32 settings, int out[4]) {
    unsigned n = 0;
    const unsigned st = strength_of(settings);
    out[n++] = LEVEL_PRIMARY;
    if (st == PROVEN_COLLATE_CASE || ((settings & COLL_SET_CASE_LEVEL) && st != PROVEN_COLLATE_BASE)) out[n++] = LEVEL_CASE;
    if (st == PROVEN_COLLATE_VARIANT || st == PROVEN_COLLATE_ACCENT) out[n++] = LEVEL_SECONDARY;
    if (st == PROVEN_COLLATE_VARIANT) out[n++] = LEVEL_TERTIARY;
    return n;
}

/* A CE's weight at a level; 0 when it has none there. */
static proven_u32 weight(proven_u32 settings, coll_ce_t ce, int level) {
    const proven_u32 p = COLL_P(ce);
    switch (level) {
    case LEVEL_PRIMARY:
        return p;
    case LEVEL_CASE: {
        /* ICU's case level: of the CEs with a primary when only letters count otherwise, of those with a
         * secondary when accents count too. Lower before upper, unless upper first. */
        if (strength_of(settings) == PROVEN_COLLATE_CASE ? !p : !COLL_S(ce)) return 0;
        const proven_u32 c = COLL_CASE(ce);
        return case_first(settings) == 2 ? 3 - c : 1 + c;
    }
    case LEVEL_SECONDARY:
        return COLL_S(ce);
    default: {
        const proven_u32 t = COLL_T(ce);
        if (!t) return 0;
        switch (case_first(settings)) {
        case 1: return COLL_CASE(ce) << 13 | t;
        case 2: return (p ? 3 - COLL_CASE(ce) : 1) << 13 | t;
        default: return t;
        }
    }
    }
}

static proven_u32 next_weight(coll_iter_t *it, int level, bool *end) {
    for (;;) {
        const coll_ce_t ce = next_ce(it);
        if (!ce) {
            *end = true;
            return 0;
        }
        const proven_u32 w = weight(it->settings, ce, level);
        if (w) return w;
    }
}

static int compare_level(const proven_collator_t *c, proven_u8str_view_t a, proven_u8str_view_t b, int level) {
    coll_iter_t x, y;
    iter_init(&x, c, a);
    iter_init(&y, c, b);
    for (;;) {
        bool ea = false, eb = false;
        const proven_u32 wa = next_weight(&x, level, &ea), wb = next_weight(&y, level, &eb);
        if (wa != wb) return wa < wb ? -1 : 1;
        if (ea) return 0;
    }
}

/* The secondaries of s numbered from..from+n-1 into out; how many s has in all. */
static proven_size_t secondaries(const proven_collator_t *c, proven_u8str_view_t s, proven_size_t from, proven_size_t n, proven_u32 *out) {
    coll_iter_t it;
    iter_init(&it, c, s);
    proven_size_t k = 0;
    bool end = false;
    for (;;) {
        const proven_u32 w = next_weight(&it, LEVEL_SECONDARY, &end);
        if (end) return k;
        if (k >= from && k < from + n) out[k - from] = w;
        ++k;
    }
}

/* French in Canada: secondaries from the end of the string. Windows of 64 from the end, each found by a walk. */
static int compare_backwards(const proven_collator_t *c, proven_u8str_view_t a, proven_u8str_view_t b) {
    proven_u32 wa[64], wb[64];
    const proven_size_t na = secondaries(c, a, 0, 0, wa), nb = secondaries(c, b, 0, 0, wb);
    proven_size_t done = 0;
    while (done < na && done < nb) {
        proven_size_t w = 64;
        if (w > na - done) w = na - done;
        if (w > nb - done) w = nb - done;
        secondaries(c, a, na - done - w, w, wa);
        secondaries(c, b, nb - done - w, w, wb);
        for (proven_size_t k = w; k-- > 0;)
            if (wa[k] != wb[k]) return wa[k] < wb[k] ? -1 : 1;
        done += w;
    }
    return na == nb ? 0 : (na < nb ? -1 : 1);
}

static bool unsafe_one(const proven_collator_t *c, proven_u32 cp) {
    if (in_ranges(coll_unsafe, COUNT(coll_unsafe) / 2, cp)) return true;
    const proven_collation_t *t = c->tailoring_;
    if (t && in_ranges(t->unsafe, t->unsafe_count, cp)) return true;
    if (c->settings_ & COLL_SET_SHIFTED) {
        /* What weighs nothing at all passes on whether a variable CE came before, and what follows it may
         * be passed over for that: ".", U+0000, U+0301 is "." alone. */
        if (!lookup(t, cp).v) return true;
    }
    return (c->settings_ & COLL_SET_NUMERIC) && digit_value(cp) >= 0;
}

/* The tables list decomposed characters: a precomposed one is unsafe as its decomposition's first is
 * (blo "k" + p-acute is "kp", a contraction, and an acute). */
static bool unsafe(const proven_collator_t *c, proven_u32 cp) {
    if (unsafe_one(c, cp)) return true;
    unsigned n;
    const proven_u32 *d = is_syllable(cp) ? NULL : decomposition(cp, &n);
    const proven_u32 first = is_syllable(cp) ? 0x1100u + (cp - 0xAC00u) / 588 : d ? d[0] : cp;
    return first != cp && unsafe_one(c, first);
}

/* Bytes both strings begin with that can be passed over: the cut is not inside a character, and what comes
 * after it does not join what comes before (a combining mark, the rest of a contraction, a digit of a
 * number, a character with a preceding context). */
static proven_size_t common_prefix(const proven_collator_t *c, proven_u8str_view_t a, proven_u8str_view_t b) {
    const proven_size_t n = a.size < b.size ? a.size : b.size;
    proven_size_t k = 0;
    while (k < n && a.ptr[k] == b.ptr[k]) ++k;
    while (k > 0) {
        bool bad = (k < a.size && (a.ptr[k] & 0xC0) == 0x80) || (k < b.size && (b.ptr[k] & 0xC0) == 0x80);
        if (!bad) {
            if (k < a.size) {
                const proven_utf8_char_t ch = proven_utf8_decode_next(a, k);
                bad = unsafe(c, ch.err == PROVEN_OK ? ch.cp : 0xFFFDu);
            }
            if (!bad && k < b.size) {
                const proven_utf8_char_t ch = proven_utf8_decode_next(b, k);
                bad = unsafe(c, ch.err == PROVEN_OK ? ch.cp : 0xFFFDu);
            }
        }
        if (!bad) break;
        --k;
    }
    return k;
}

int proven_collate(const proven_collator_t *c, proven_u8str_view_t a, proven_u8str_view_t b) {
    static const proven_collator_t root;
    if (!c) c = &root;
    if (!a.ptr) a.size = 0;
    if (!b.ptr) b.size = 0;
    if (!(c->settings_ & COLL_SET_BACKWARDS)) {
        const proven_size_t k = common_prefix(c, a, b);
        if (k == a.size && k == b.size) return 0;
        a.ptr += k;
        a.size -= k;
        b.ptr += k;
        b.size -= k;
    }
    int levels[4];
    const unsigned n = levels_of(c->settings_, levels);
    for (unsigned k = 0; k < n; ++k) {
        const int r = levels[k] == LEVEL_SECONDARY && (c->settings_ & COLL_SET_BACKWARDS)
            ? compare_backwards(c, a, b) : compare_level(c, a, b, levels[k]);
        if (r) return r;
    }
    return 0;
}

// ------------------------------------------------------------------------------------------- sort keys

typedef struct { proven_byte_t *p; proven_size_t cap, n; } key_out_t;

static void key_byte(key_out_t *o, unsigned v) {
    if (o->n < o->cap) o->p[o->n] = (proven_byte_t)v;
    o->n++;
}

proven_err_t proven_collate_key(const proven_collator_t *c, proven_u8str_view_t s, proven_mem_mut_t out, proven_size_t *written) {
    if (!c || !written || (!out.ptr && out.size)) return PROVEN_ERR_INVALID_ARG;
    if (!s.ptr) s.size = 0;
    key_out_t o = { out.ptr, out.size, 0 };
    int levels[4];
    const unsigned n = levels_of(c->settings_, levels);
    for (unsigned k = 0; k < n; ++k) {
        if (k) key_byte(&o, 1);
        coll_iter_t it;
        iter_init(&it, c, s);
        const proven_size_t start = o.n;
        bool end = false;
        for (;;) {
            const proven_u32 w = next_weight(&it, levels[k], &end);
            if (end) break;
            switch (levels[k]) {
            case LEVEL_PRIMARY:
                /* Order-keeping and prefix-free: the high half, then 2 when the low half is 0, else 3 and it. */
                key_byte(&o, w >> 24);
                key_byte(&o, (w >> 16) & 0xFFu);
                if (w & 0xFFFFu) {
                    key_byte(&o, 3);
                    key_byte(&o, (w >> 8) & 0xFFu);
                    key_byte(&o, w & 0xFFu);
                } else {
                    key_byte(&o, 2);
                }
                break;
            case LEVEL_CASE:
                key_byte(&o, 1 + w);
                break;
            case LEVEL_SECONDARY:
                key_byte(&o, w >> 8);
                key_byte(&o, w & 0xFFu);
                break;
            default:
                key_byte(&o, (w + 0x200u) >> 8);
                key_byte(&o, (w + 0x200u) & 0xFFu);
                break;
            }
        }
        if (levels[k] == LEVEL_SECONDARY && (c->settings_ & COLL_SET_BACKWARDS) && o.n <= o.cap && o.n - start >= 4) {
            /* From the end: the two-byte weights in reverse. */
            for (proven_size_t i = start, j = o.n - 2; i < j; i += 2, j -= 2) {
                const proven_byte_t x0 = o.p[i], x1 = o.p[i + 1];
                o.p[i] = o.p[j];
                o.p[i + 1] = o.p[j + 1];
                o.p[j] = x0;
                o.p[j + 1] = x1;
            }
        }
    }
    key_byte(&o, 0);
    *written = o.n;
    return o.n > o.cap ? PROVEN_ERR_OUT_OF_BOUNDS : PROVEN_OK;
}

// ------------------------------------------------------------------------------------------ the collator

/* Whether `word` is one of the space-separated words of `list`. */
static bool listed(const char *list, const char *word, proven_size_t n) {
    for (const char *p = list; *p;) {
        proven_size_t k = 0;
        while (p[k] && p[k] != ' ') ++k;
        if (k == n) {
            proven_size_t i = 0;
            while (i < n && p[i] == word[i]) ++i;
            if (i == n) return true;
        }
        p += k;
        while (*p == ' ') ++p;
    }
    return false;
}

static bool same_tag(const char *t, const char *word, proven_size_t n) {
    proven_size_t i = 0;
    while (i < n && t[i] == word[i]) ++i;
    return i == n && t[n] == 0;
}

/* The collation parent of a tag that truncation does not give (nb: no), into tag; its length, 0 for none. */
static proven_size_t explicit_parent(char *tag, proven_size_t n) {
    for (const char *p = coll_parents; *p;) {
        proven_size_t k = 0;
        while (p[k] && p[k] != '=') ++k;
        proven_size_t v = k + 1;
        while (p[v] && p[v] != ' ') ++v;
        if (k == n) {
            proven_size_t i = 0;
            while (i < n && p[i] == tag[i]) ++i;
            if (i == n) {
                proven_size_t m = 0;
                for (proven_size_t j = k + 1; j < v; ++j) tag[m++] = p[j];
                return m;
            }
        }
        p += v;
        while (*p == ' ') ++p;
    }
    return 0;
}

proven_err_t proven_collator_init(proven_collator_t *c, const proven_locale_t *l, const proven_collator_options_t *options) {
    static const proven_collator_options_t zero;
    if (!c) return PROVEN_ERR_INVALID_ARG;
    if (!options) options = &zero;
    if ((unsigned)options->strength > PROVEN_COLLATE_BASE || (unsigned)options->punctuation > PROVEN_COLLATE_PUNCTUATION_IGNORE
        || (unsigned)options->case_first > PROVEN_COLLATE_LOWER_FIRST || (!options->tailorings && options->tailoring_count))
        return PROVEN_ERR_INVALID_ARG;
    for (proven_size_t k = 0; k < options->tailoring_count; ++k)
        if (!options->tailorings[k]) return PROVEN_ERR_INVALID_ARG;
    const proven_collation_t *t = NULL;
    if (l && l->tag.ptr && l->tag.size) {
        /* The tag in CLDR's spelling, up to its extensions: "zh-Hant-TW-u-co-..." is zh_Hant_TW. */
        char tag[48];
        proven_size_t n = 0;
        for (proven_size_t k = 0; k < l->tag.size && n < sizeof tag - 1;) {
            proven_size_t e = k;
            while (e < l->tag.size && l->tag.ptr[e] != '-' && l->tag.ptr[e] != '_') ++e;
            if (k && e - k == 1) break;
            if (n + (e - k) + 1 >= sizeof tag) break;
            if (n) tag[n++] = '_';
            for (proven_size_t i = k; i < e; ++i) tag[n++] = (char)l->tag.ptr[i];
            k = e + 1;
        }
        while (n) {
            for (proven_size_t k = 0; k < options->tailoring_count && !t; ++k)
                if (same_tag(options->tailorings[k]->tag, tag, n)) t = options->tailorings[k];
            if (t) break;
            if (listed(coll_tags, tag, n)) return PROVEN_ERR_NOT_FOUND;
            const proven_size_t m = explicit_parent(tag, n);
            if (m) {
                n = m;
                continue;
            }
            while (n && tag[n - 1] != '_') --n;
            if (n) --n;
        }
    }
    proven_u32 set = t ? t->settings & (COLL_SET_BACKWARDS | COLL_SET_CASE_LEVEL | COLL_SET_SHIFTED | COLL_SET_CASE_FIRST) : 0;
    if (options->punctuation == PROVEN_COLLATE_PUNCTUATION_COMPARE) set &= ~(proven_u32)COLL_SET_SHIFTED;
    if (options->punctuation == PROVEN_COLLATE_PUNCTUATION_IGNORE) set |= COLL_SET_SHIFTED;
    if (options->case_first != PROVEN_COLLATE_CASE_FIRST_LANGUAGE) {
        set &= ~(proven_u32)COLL_SET_CASE_FIRST;
        if (options->case_first == PROVEN_COLLATE_LOWER_FIRST) set |= 1u << 3;
        if (options->case_first == PROVEN_COLLATE_UPPER_FIRST) set |= 2u << 3;
    }
    if (options->numeric) set |= COLL_SET_NUMERIC;
    set |= (proven_u32)options->strength << 6;
    c->tailoring_ = t;
    c->settings_ = set;
    return PROVEN_OK;
}
