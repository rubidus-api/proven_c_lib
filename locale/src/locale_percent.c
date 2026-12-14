/* SPDX-License-Identifier: MIT */
#include "proven_internal_number.h"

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
