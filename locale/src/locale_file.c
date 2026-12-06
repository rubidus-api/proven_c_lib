/* SPDX-License-Identifier: MIT */
#include "proven_internal_locale.h"
#include "proven/utf.h"

/* "PVLOCALE", then little-endian: format (1, or 2 with strings LOC_PLURALS to LOC_RELATIVE), how many locales, how many bytes of them. Each: the tag's length (1
 * byte), its parent's number (2; 0xffff: none), how many strings (2), how many bytes of text (4); the tag, the
 * strings' numbers (1 each, rising), where each begins (2 each), the text, each string ended by 0. A parent comes
 * before its children, so there is no circle. */

struct proven_locale_file { proven_size_t count; proven_locale_t locales[]; };

typedef struct { const proven_byte_t *p; proven_size_t n, i; bool bad; } in_t;

static const proven_byte_t *take(in_t *in, proven_size_t n) {
    if (in->bad || n > in->n - in->i) { in->bad = true; return (void *)0; }
    in->i += n;
    return in->p + in->i - n;
}
static proven_u32 number(in_t *in, int bytes) {
    const proven_byte_t *p = take(in, (proven_size_t)bytes);
    proven_u32 v = 0;
    for (int i = 0; p && i < bytes; ++i) v |= (proven_u32)p[i] << (8 * i);
    return v;
}

typedef struct { proven_u32 tag_n, parent, count, text_n; const proven_byte_t *tag, *ids, *at, *text; } one_t;

static bool read_one(in_t *in, one_t *o) {
    o->tag_n = number(in, 1);
    o->parent = number(in, 2);
    o->count = number(in, 2);
    o->text_n = number(in, 4);
    o->tag = take(in, o->tag_n);
    o->ids = take(in, o->count);
    o->at = take(in, 2 * (proven_size_t)o->count);
    o->text = take(in, o->text_n);
    return !in->bad;
}

static bool one_ok(const one_t *o, proven_u32 before, proven_u32 ids) {
    if (o->tag_n < 2 || o->tag_n > 63 || o->count > ids || o->text_n > 65536) return false;
    if (o->parent != 0xffff && o->parent >= before) return false;
    for (proven_u32 i = 0; i < o->tag_n; ++i) {
        const proven_byte_t c = o->tag[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c == '-' && i > 0))) return false;
    }
    if (o->count == 0) return o->text_n == 0;
    if (o->text_n == 0 || o->text[o->text_n - 1] != 0) return false;
    for (proven_u32 i = 0; i < o->count; ++i) {
        const proven_u32 at = o->at[2 * i] | (proven_u32)o->at[2 * i + 1] << 8;
        if (o->ids[i] >= ids || (i > 0 && o->ids[i] <= o->ids[i - 1]) || at >= o->text_n) return false;
        if (at > 0 && o->text[at - 1] != 0) return false;
    }
    proven_size_t bad = 0;
    return proven_utf8_validate((proven_u8str_view_t){ .ptr = o->text, .size = o->text_n }, &bad) == PROVEN_OK;
}

proven_err_t proven_locale_file_open(proven_allocator_t alloc, proven_mem_view_t bytes, proven_locale_file_t **out) {
    if (out) *out = (void *)0;
    if (!out || !proven_alloc_is_valid(alloc) || (!bytes.ptr && bytes.size)) return PROVEN_ERR_INVALID_ARG;
    static const proven_byte_t magic[8] = { 'P', 'V', 'L', 'O', 'C', 'A', 'L', 'E' };
    in_t in = { .p = bytes.ptr, .n = bytes.size };
    const proven_byte_t *m = take(&in, 8);
    for (int i = 0; m && i < 8; ++i) if (m[i] != magic[i]) in.bad = true;
    const proven_u32 format = number(&in, 4), count = number(&in, 4), size = number(&in, 4);
    if (in.bad) return PROVEN_ERR_INVALID_FORMAT;
    if (format != 1 && format != 2) return PROVEN_ERR_UNSUPPORTED;
    const proven_u32 ids = format == 1 ? LOC_PLURALS : LOC_COUNT;
    if (size != in.n - in.i || count == 0 || count > 0xffff) return PROVEN_ERR_INVALID_FORMAT;
    const proven_size_t from = in.i;
    proven_size_t tags = 0, offsets = 0, text = 0;
    one_t o;
    for (proven_u32 i = 0; i < count; ++i) {
        if (!read_one(&in, &o) || !one_ok(&o, i, ids)) return PROVEN_ERR_INVALID_FORMAT;
        tags += o.tag_n + o.count;
        offsets += o.count;
        text += o.text_n;
    }
    if (in.i != in.n) return PROVEN_ERR_INVALID_FORMAT;
    /* Nothing overflows: each part is no more than the file, but for the locales, 65,535 at most. */
    const proven_size_t head = sizeof(proven_locale_file_t) + count * sizeof(proven_locale_t);
    const proven_result_mem_mut_t mem = alloc.alloc_fn(alloc.ctx, head + 2 * offsets + tags + text, alignof(proven_locale_file_t));
    if (mem.err != PROVEN_OK) return mem.err;
    proven_locale_file_t *f = (proven_locale_file_t *)(void *)mem.value.ptr;
    proven_u16 *at = (proven_u16 *)(void *)(mem.value.ptr + head);
    proven_byte_t *b = mem.value.ptr + head + 2 * offsets;
    f->count = count;
    in.i = from;
    for (proven_u32 i = 0; i < count; ++i) {
        (void)read_one(&in, &o);
        proven_byte_t *tag = b, *ids = tag + o.tag_n, *tx = ids + o.count;
        for (proven_u32 k = 0; k < o.tag_n; ++k) tag[k] = o.tag[k];
        for (proven_u32 k = 0; k < o.count; ++k) { ids[k] = o.ids[k]; at[k] = (proven_u16)(o.at[2 * k] | o.at[2 * k + 1] << 8); }
        for (proven_u32 k = 0; k < o.text_n; ++k) tx[k] = o.text[k];
        f->locales[i] = (proven_locale_t){ .tag = { .ptr = tag, .size = o.tag_n }, .parent = o.parent == 0xffff ? (void *)0 : &f->locales[o.parent],
                                           .calendar = &proven_calendar_gregorian, .ids = ids, .at = at, .text = tx, .count = o.count, .size = o.text_n };
        at += o.count;
        b = tx + o.text_n;
    }
    *out = f;
    return PROVEN_OK;
}

void proven_locale_file_close(proven_allocator_t alloc, proven_locale_file_t *file) { if (file && alloc.free_fn) alloc.free_fn(alloc.ctx, file); }

static const proven_locale_t *file_find(void *ctx, proven_u8str_view_t tag) {
    const proven_locale_file_t *f = ctx;
    for (proven_size_t i = 0; f && i < f->count; ++i) {
        const proven_u8str_view_t t = f->locales[i].tag;
        proven_size_t k = 0;
        while (k < t.size && k < tag.size && t.ptr[k] == tag.ptr[k]) k++;
        if (k == t.size && k == tag.size) return &f->locales[i];
    }
    return (void *)0;
}
proven_locale_source_t proven_locale_source_file(const proven_locale_file_t *file) {
    union { const void *c; void *p; } u = { .c = file };
    return (proven_locale_source_t){ .ctx = u.p, .find = file_find };
}
