/* SPDX-License-Identifier: MIT */
/* regex_back.c - running a program with back references: bounded backtracking (RFC-0075 phase 2).
 *
 * Explicit stack inside the caller's scratch area, bounded by both `max_steps` and the scratch
 * byte limit `s->max`. Without back references this executor produces the same answer as the Pike
 * VM: alternatives are tried in leftmost-first priority order, empty loops are broken by
 * rejecting a second visit to (pc, sp) along the active path (marks restored when backtracking),
 * and group start slots are staged in pending slots until the group closes so a self-reference
 * inside a loop reads the previous completed capture. */

#include "proven_internal_regex.h"
#include "proven/utf.h"
#include "proven/error.h"

enum {
    RXF_CHOICE    = 0u << 30,
    RXF_UNDO_SLOT = 1u << 30,
    RXF_UNDO_MARK = 2u << 30,
    RXF_KIND_MASK = 3u << 30,
    RXF_IDX_MASK  = 0x3FFFFFFFu
};

typedef struct {
    proven_u32    tag;
    proven_size_t val;
} rx_frame_t;

typedef struct {
    proven_regex_scratch_t *s;
    proven_size_t           header_bytes;
    proven_size_t          *slots;
    proven_size_t          *active_at;
    rx_frame_t             *stack;
    proven_size_t           top;
    proven_size_t           stack_cap;
} rx_back_t;

static bool mul_add_sz(proven_size_t *acc, proven_size_t a, proven_size_t b) {
    if (a && b > ((proven_size_t)-1) / a) return false;
    if (*acc > ((proven_size_t)-1) - a * b) return false;
    *acc += a * b;
    return true;
}

proven_size_t proven_internal_regex_back_scratch_need(proven_size_t ninsts, proven_size_t slots,
                                                      proven_size_t groups) {
    if (groups > ((proven_size_t)-1) - slots - 1) return 0;
    proven_size_t total_slots = slots + groups + 1;
    if (ninsts > ((proven_size_t)-1) - total_slots) return 0;
    proven_size_t need = 0;
    if (!mul_add_sz(&need, total_slots + ninsts, sizeof(proven_size_t))) return 0;
    proven_size_t init_frames = ninsts < 64 ? 64 : ninsts;
    if (!mul_add_sz(&need, init_frames, sizeof(rx_frame_t))) return 0;
    if (!mul_add_sz(&need, 1, 64)) return 0;
    return need;
}

static void back_bind(rx_back_t *b, proven_size_t total_slots) {
    unsigned char *w = (unsigned char *)b->s->mem;
    b->slots     = (proven_size_t *)(void *)w;
    b->active_at = (proven_size_t *)(void *)(w + total_slots * sizeof(proven_size_t));
    b->stack     = (rx_frame_t *)(void *)(w + b->header_bytes);
    b->stack_cap = (b->s->cap - b->header_bytes) / sizeof(rx_frame_t);
}

static proven_err_t back_push(rx_back_t *b, proven_size_t total_slots, proven_u32 tag, proven_size_t val) {
    if (b->top >= b->stack_cap) {
        proven_size_t need = b->header_bytes;
        if (!mul_add_sz(&need, b->top + 1, sizeof(rx_frame_t))) return PROVEN_ERR_LIMIT;
        if (need > b->s->max) return PROVEN_ERR_LIMIT;
        proven_size_t new_cap = b->s->cap;
        if (new_cap <= ((proven_size_t)-1) / 2) new_cap *= 2;
        else new_cap = b->s->max;
        if (new_cap < need) new_cap = need;
        if (new_cap > b->s->max) new_cap = b->s->max;
        proven_result_mem_mut_t m = b->s->alloc.realloc_fn(b->s->alloc.ctx, b->s->mem, b->s->cap, new_cap, 8);
        if (!PROVEN_IS_OK(m.err) || !m.value.ptr) return PROVEN_ERR_NOMEM;
        b->s->mem = m.value.ptr;
        b->s->cap = new_cap;
        back_bind(b, total_slots);
    }
    b->stack[b->top++] = (rx_frame_t){ .tag = tag, .val = val };
    return PROVEN_OK;
}

static proven_byte_t ascii_lower(proven_byte_t b) {
    return (b >= 'A' && b <= 'Z') ? (proven_byte_t)(b + ('a' - 'A')) : b;
}

static proven_err_t match_backref(const proven_byte_t *s, proven_size_t len, proven_size_t gs, proven_size_t ge,
                                  proven_size_t sp, bool icase, proven_u64 *steps, proven_u64 max_steps,
                                  bool *ok, proven_size_t *next_sp) {
    proven_size_t gi    = gs;
    proven_size_t si    = sp;
    bool          first = true;
    while (gi < ge) {
        if (!first) {
            if (++(*steps) > max_steps) return PROVEN_ERR_LIMIT;
        }
        first = false;
        if (si >= len) {
            *ok = false;
            return PROVEN_OK;
        }
        proven_byte_t gb = s[gi];
        proven_byte_t sb = s[si];
        if (gb < 0x80 && sb < 0x80) {
            if (gb != sb && (!icase || ascii_lower(gb) != ascii_lower(sb))) {
                *ok = false;
                return PROVEN_OK;
            }
            ++gi;
            ++si;
        } else {
            proven_size_t gl = 1, sl = 1;
            proven_u32    gc = proven_internal_regex_unit_at(s, ge, gi, &gl);
            proven_u32    sc = proven_internal_regex_unit_at(s, len, si, &sl);
            if (gc != sc) {
                *ok = false;
                return PROVEN_OK;
            }
            gi += gl;
            si += sl;
        }
    }
    *ok      = true;
    *next_sp = si;
    return PROVEN_OK;
}

proven_err_t proven_internal_regex_run_back(const proven_regex_t *re, proven_regex_scratch_t *s, proven_u8str_view_t hay,
                                            proven_size_t from, rx_run_mode_t mode, proven_u64 max_steps, bool *found,
                                            proven_size_t **best_out, proven_size_t *end) {
    proven_size_t need = proven_internal_regex_back_scratch_need(re->ninsts, re->slots, re->groups);
    if (need == 0) return PROVEN_ERR_LIMIT;
    proven_err_t err = proven_internal_regex_scratch_ready(s, need);
    if (!PROVEN_IS_OK(err)) return err;

    const proven_size_t n           = re->ninsts;
    const proven_size_t total_slots = re->slots + re->groups + 1;
    rx_back_t           b           = { .s = s, .header_bytes = (total_slots + n) * sizeof(proven_size_t) };
    back_bind(&b, total_slots);

    for (proven_size_t k = 0; k < n; ++k) b.active_at[k] = PROVEN_REGEX_UNSET;

    const proven_u64 max   = max_steps ? max_steps : proven_internal_regex_sat_mul((proven_u64)hay.size + 1, 1000u);
    proven_u64       steps = 0;
    proven_size_t    start = from;

    for (;;) {
        for (proven_size_t j = 0; j < total_slots; ++j) b.slots[j] = PROVEN_REGEX_UNSET;
        b.slots[re->slots - 1] = start;
        b.top                  = 0;

        proven_size_t pc = 0;
        proven_size_t sp = start;

        for (;;) {
        next_step:
            if (++steps > max) return PROVEN_ERR_LIMIT;
            const rx_inst_t *in = &re->insts[pc];
            switch (in->op) {
            case RXO_CHAR:
            case RXO_CLASS:
            case RXO_ANY: {
                if (sp < hay.size) {
                    proven_size_t ul = 1;
                    proven_u32    cp = proven_internal_regex_unit_at(hay.ptr, hay.size, sp, &ul);
                    if (proven_internal_regex_takes(re, in, cp)) {
                        sp += ul;
                        ++pc;
                        continue;
                    }
                }
                break;
            }
            case RXO_JMP: {
                if (b.active_at[pc] == sp) break;
                err = back_push(&b, total_slots, RXF_UNDO_MARK | (proven_u32)pc, b.active_at[pc]);
                if (!PROVEN_IS_OK(err)) return err;
                b.active_at[pc] = sp;
                pc              = (proven_size_t)((long long)pc + in->x);
                continue;
            }
            case RXO_SPLIT: {
                if (b.active_at[pc] == sp) break;
                err = back_push(&b, total_slots, RXF_UNDO_MARK | (proven_u32)pc, b.active_at[pc]);
                if (!PROVEN_IS_OK(err)) return err;
                b.active_at[pc] = sp;
                err = back_push(&b, total_slots, RXF_CHOICE | (proven_u32)((long long)pc + in->y), sp);
                if (!PROVEN_IS_OK(err)) return err;
                pc = (proven_size_t)((long long)pc + in->x);
                continue;
            }
            case RXO_SAVE: {
                if (b.active_at[pc] == sp) break;
                err = back_push(&b, total_slots, RXF_UNDO_MARK | (proven_u32)pc, b.active_at[pc]);
                if (!PROVEN_IS_OK(err)) return err;
                b.active_at[pc] = sp;

                proven_size_t idx = (proven_size_t)in->x;
                if (idx < 2) {
                    if (b.slots[idx] != sp) {
                        err = back_push(&b, total_slots, RXF_UNDO_SLOT | (proven_u32)idx, b.slots[idx]);
                        if (!PROVEN_IS_OK(err)) return err;
                        b.slots[idx] = sp;
                    }
                } else if ((idx & 1u) == 0) {
                    proven_size_t open_idx = re->slots + (idx >> 1);
                    if (b.slots[open_idx] != sp) {
                        err = back_push(&b, total_slots, RXF_UNDO_SLOT | (proven_u32)open_idx, b.slots[open_idx]);
                        if (!PROVEN_IS_OK(err)) return err;
                        b.slots[open_idx] = sp;
                    }
                } else {
                    proven_size_t g    = idx >> 1;
                    proven_size_t sidx = 2 * g;
                    proven_size_t eidx = 2 * g + 1;
                    proven_size_t snew = b.slots[re->slots + g];
                    if (b.slots[sidx] != snew) {
                        err = back_push(&b, total_slots, RXF_UNDO_SLOT | (proven_u32)sidx, b.slots[sidx]);
                        if (!PROVEN_IS_OK(err)) return err;
                        b.slots[sidx] = snew;
                    }
                    if (b.slots[eidx] != sp) {
                        err = back_push(&b, total_slots, RXF_UNDO_SLOT | (proven_u32)eidx, b.slots[eidx]);
                        if (!PROVEN_IS_OK(err)) return err;
                        b.slots[eidx] = sp;
                    }
                }
                ++pc;
                continue;
            }
            case RXO_ASSERT: {
                if (b.active_at[pc] == sp) break;
                err = back_push(&b, total_slots, RXF_UNDO_MARK | (proven_u32)pc, b.active_at[pc]);
                if (!PROVEN_IS_OK(err)) return err;
                b.active_at[pc] = sp;
                if (proven_internal_regex_holds(re, hay.ptr, hay.size, in, sp)) {
                    ++pc;
                    continue;
                }
                break;
            }
            case RXO_BACKREF: {
                if (b.active_at[pc] == sp) break;
                err = back_push(&b, total_slots, RXF_UNDO_MARK | (proven_u32)pc, b.active_at[pc]);
                if (!PROVEN_IS_OK(err)) return err;
                b.active_at[pc] = sp;

                proven_size_t g  = (proven_size_t)in->x;
                proven_size_t gs = b.slots[2 * g];
                proven_size_t ge = b.slots[2 * g + 1];
                if (gs == PROVEN_REGEX_UNSET || ge == PROVEN_REGEX_UNSET || gs > ge) break;
                bool          ok      = false;
                proven_size_t next_sp = sp;
                err = match_backref(hay.ptr, hay.size, gs, ge, sp, in->a != 0, &steps, max, &ok, &next_sp);
                if (!PROVEN_IS_OK(err)) return err;
                if (ok) {
                    sp = next_sp;
                    ++pc;
                    continue;
                }
                break;
            }
            default: /* RXO_MATCH */
                if (mode == RX_RUN_WHOLE && sp != hay.size) break;
                *found    = true;
                *best_out = b.slots;
                *end      = sp;
                return PROVEN_OK;
            }

            while (b.top > 0) {
                rx_frame_t    f    = b.stack[--b.top];
                proven_u32    kind = f.tag & RXF_KIND_MASK;
                proven_size_t idx  = f.tag & RXF_IDX_MASK;
                if (kind == RXF_CHOICE) {
                    pc = idx;
                    sp = f.val;
                    goto next_step;
                } else if (kind == RXF_UNDO_SLOT) {
                    b.slots[idx] = f.val;
                } else {
                    b.active_at[idx] = f.val;
                }
            }
            break;
        }

        if (mode != RX_RUN_FIND || start >= hay.size) break;
        proven_size_t ul = 1;
        (void)proven_internal_regex_unit_at(hay.ptr, hay.size, start, &ul);
        start += ul;
    }

    *found    = false;
    *best_out = NULL;
    *end      = 0;
    return PROVEN_OK;
}
