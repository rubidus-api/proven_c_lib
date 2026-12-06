/* SPDX-License-Identifier: MIT */
#include "proven_internal_locale.h"

#define ROOM 1024

static proven_err_t emit(proven_fmt_sink_t out, proven_err_t e, const proven_byte_t *b, proven_size_t n) {
    return e != PROVEN_OK ? e : proven_fmt_put(out, (proven_u8str_view_t){ .ptr = b, .size = n });
}

proven_err_t proven_locale_money_render(proven_fmt_sink_t out, const void *arg) {
    const proven_locale_money_arg_t *a = arg;
    proven_byte_t b[ROOM];
    proven_size_t n = 0;
    if (!a) return PROVEN_ERR_INVALID_ARG;
    const proven_err_t e = proven_locale_money(a->locale, a->minor, a->code, a->style, (proven_mem_mut_t){ .ptr = b, .size = ROOM }, &n);
    return emit(out, e, b, n);
}
proven_err_t proven_locale_date_render(proven_fmt_sink_t out, const void *arg) {
    const proven_locale_date_arg_t *a = arg;
    proven_byte_t b[ROOM];
    proven_size_t n = 0;
    if (!a) return PROVEN_ERR_INVALID_ARG;
    const proven_err_t e = proven_locale_date(a->locale, a->t, a->style, (proven_mem_mut_t){ .ptr = b, .size = ROOM }, &n);
    return emit(out, e, b, n);
}
proven_err_t proven_locale_time_render(proven_fmt_sink_t out, const void *arg) {
    const proven_locale_time_arg_t *a = arg;
    proven_byte_t b[ROOM];
    proven_size_t n = 0;
    if (!a) return PROVEN_ERR_INVALID_ARG;
    const proven_err_t e = proven_locale_time(a->locale, a->t, a->style, (proven_mem_mut_t){ .ptr = b, .size = ROOM }, &n);
    return emit(out, e, b, n);
}
proven_err_t proven_locale_int_render(proven_fmt_sink_t out, const void *arg) {
    const proven_locale_int_arg_t *a = arg;
    proven_byte_t b[ROOM];
    proven_size_t n = 0;
    if (!a || !a->locale) return PROVEN_ERR_INVALID_ARG;
    const proven_numfmt_t f = proven_locale_numfmt(a->locale);
    const proven_err_t e = proven_numfmt_i64(&f, a->v, (proven_mem_mut_t){ .ptr = b, .size = ROOM }, &n);
    return emit(out, e, b, n);
}
