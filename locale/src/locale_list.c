/* SPDX-License-Identifier: MIT */
#include "proven_internal_locale.h"

/* Every locale, sorted by tag. An object of its own: only a program that asks for all links them. */
static const proven_locale_t *const loc_all[] = {
#include "locale_list_ready.h"
};

static const proven_locale_t *all_find(void *ctx, proven_u8str_view_t tag) {
    (void)ctx;
    proven_size_t lo = 0, hi = sizeof loc_all / sizeof loc_all[0];
    while (lo < hi) {
        const proven_size_t mid = lo + (hi - lo) / 2;
        const proven_u8str_view_t t = loc_all[mid]->tag;
        int c = 0;
        for (proven_size_t i = 0; c == 0 && i < t.size && i < tag.size; ++i) c = (int)t.ptr[i] - (int)tag.ptr[i];
        if (c == 0) c = t.size < tag.size ? -1 : t.size > tag.size;
        if (c == 0) return loc_all[mid];
        if (c < 0) lo = mid + 1; else hi = mid;
    }
    return (void *)0;
}

proven_locale_source_t proven_locale_source_all(void) { return (proven_locale_source_t){ .find = all_find }; }
