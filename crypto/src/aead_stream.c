/* SPDX-License-Identifier: MIT */
#include "proven/aead_stream.h"
#include "proven/hmac.h"
#include <stdint.h>

enum {
    STREAM_IDLE   = 0,
    STREAM_SEAL   = 1,
    STREAM_OPEN   = 2,
    STREAM_DONE   = 3,
    STREAM_FAILED = 4
};

#define TINK_MAX_SEG_NO  ((proven_u64)0xFFFFFFFFu)
#define TINK_HEADER_BYTE ((proven_byte_t)0x28)
#define AGE_INFO         "payload"

static void stream_copy(proven_byte_t *dst, const proven_byte_t *src, proven_size_t n) {
    for (proven_size_t i = 0; i < n; i++) dst[i] = src[i];
}

static void stream_zero(proven_byte_t *dst, proven_size_t n) {
    for (proven_size_t i = 0; i < n; i++) dst[i] = 0;
}

#if SIZE_MAX > 0xFFFFFFFFu
static bool tink_extra_fits(proven_size_t extra) {
    return (proven_u64)extra <= TINK_MAX_SEG_NO;
}
#else
static bool tink_extra_fits(proven_size_t extra) {
    (void)extra;
    return true;
}
#endif

static bool alg_valid(proven_aead_stream_alg_t alg) {
    return alg == PROVEN_AEAD_STREAM_AES256_GCM ||
           alg == PROVEN_AEAD_STREAM_CHACHA20_POLY1305;
}

static bool resolve_segment(proven_aead_stream_alg_t alg, proven_size_t segment, proven_size_t *out) {
    if (!alg_valid(alg)) return false;
    if (alg == PROVEN_AEAD_STREAM_AES256_GCM) {
        proven_size_t seg = (segment == 0) ? PROVEN_AEAD_STREAM_DEFAULT_SEGMENT : segment;
        if (seg < PROVEN_AEAD_STREAM_MIN_SEGMENT || seg > PROVEN_AEAD_STREAM_MAX_SEGMENT) return false;
        *out = seg;
        return true;
    }
    if (segment != 0 && segment != PROVEN_AEAD_STREAM_DEFAULT_SEGMENT) return false;
    *out = PROVEN_AEAD_STREAM_DEFAULT_SEGMENT;
    return true;
}

static bool key_valid(proven_aead_stream_alg_t alg, proven_mem_view_t key) {
    if (!key.ptr) return false;
    if (alg == PROVEN_AEAD_STREAM_AES256_GCM) return key.size == PROVEN_AEAD_STREAM_KEY_SIZE;
    if (alg == PROVEN_AEAD_STREAM_CHACHA20_POLY1305) {
        return key.size == PROVEN_AEAD_STREAM_KEY_SIZE || key.size == PROVEN_AEAD_STREAM_AGE_KEY_SIZE;
    }
    return false;
}

static bool aad_valid(proven_aead_stream_alg_t alg, proven_mem_view_t aad) {
    if (aad.size > 0 && !aad.ptr) return false;
    if (alg == PROVEN_AEAD_STREAM_CHACHA20_POLY1305 && aad.size != 0) return false;
    return true;
}

static bool ranges_overlap(const proven_byte_t *a, proven_size_t alen,
                           const proven_byte_t *b, proven_size_t blen) {
    if (alen == 0 || blen == 0 || !a || !b) return false;
    proven_uintptr_t au = (proven_uintptr_t)a;
    proven_uintptr_t bu = (proven_uintptr_t)b;
    return au < bu + blen && bu < au + alen;
}

static void wipe_secrets(proven_aead_stream_t *s) {
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)&s->aes_gcm, .size = sizeof s->aes_gcm });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = s->chacha_key, .size = sizeof s->chacha_key });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = s->nonce_prefix, .size = sizeof s->nonce_prefix });
}

static void fail_stream(proven_aead_stream_t *s) {
    wipe_secrets(s);
    s->state = STREAM_FAILED;
}

static void make_nonce(const proven_aead_stream_t *s, bool last, proven_byte_t nonce[12]) {
    if (s->alg == PROVEN_AEAD_STREAM_AES256_GCM) {
        stream_copy(nonce, s->nonce_prefix, 7);
        proven_u32 c = (proven_u32)s->seg_no;
        nonce[7]  = (proven_byte_t)(c >> 24);
        nonce[8]  = (proven_byte_t)(c >> 16);
        nonce[9]  = (proven_byte_t)(c >> 8);
        nonce[10] = (proven_byte_t)c;
        nonce[11] = last ? 1u : 0u;
    } else {
        nonce[0] = 0;
        nonce[1] = 0;
        nonce[2] = 0;
        proven_u64 c = s->seg_no;
        nonce[3]  = (proven_byte_t)(c >> 56);
        nonce[4]  = (proven_byte_t)(c >> 48);
        nonce[5]  = (proven_byte_t)(c >> 40);
        nonce[6]  = (proven_byte_t)(c >> 32);
        nonce[7]  = (proven_byte_t)(c >> 24);
        nonce[8]  = (proven_byte_t)(c >> 16);
        nonce[9]  = (proven_byte_t)(c >> 8);
        nonce[10] = (proven_byte_t)c;
        nonce[11] = last ? 1u : 0u;
    }
}

static proven_size_t seg_plain_max_for(proven_aead_stream_alg_t alg, proven_size_t segment, proven_u64 seg_no) {
    if (alg == PROVEN_AEAD_STREAM_AES256_GCM) {
        if (seg_no == 0) return segment - PROVEN_AEAD_STREAM_AES256_GCM_HEADER_SIZE - PROVEN_AEAD_STREAM_TAG_SIZE;
        return segment - PROVEN_AEAD_STREAM_TAG_SIZE;
    }
    return PROVEN_AEAD_STREAM_DEFAULT_SEGMENT;
}

static proven_size_t seg_cipher_max_for(proven_aead_stream_alg_t alg, proven_size_t segment, proven_u64 seg_no) {
    if (alg == PROVEN_AEAD_STREAM_AES256_GCM) {
        if (seg_no == 0) return segment - PROVEN_AEAD_STREAM_AES256_GCM_HEADER_SIZE;
        return segment;
    }
    return PROVEN_AEAD_STREAM_DEFAULT_SEGMENT + PROVEN_AEAD_STREAM_TAG_SIZE;
}

proven_size_t proven_aead_stream_header_size(proven_aead_stream_alg_t alg) {
    if (alg == PROVEN_AEAD_STREAM_AES256_GCM) return PROVEN_AEAD_STREAM_AES256_GCM_HEADER_SIZE;
    if (alg == PROVEN_AEAD_STREAM_CHACHA20_POLY1305) return PROVEN_AEAD_STREAM_CHACHA20_HEADER_SIZE;
    return 0;
}

proven_size_t proven_aead_stream_segment_plain_max(const proven_aead_stream_t *s) {
    if (!s || (s->state != STREAM_SEAL && s->state != STREAM_OPEN)) return 0;
    return seg_plain_max_for(s->alg, s->segment, s->seg_no);
}

proven_size_t proven_aead_stream_segment_cipher_max(const proven_aead_stream_t *s) {
    if (!s || (s->state != STREAM_SEAL && s->state != STREAM_OPEN)) return 0;
    return seg_cipher_max_for(s->alg, s->segment, s->seg_no);
}

proven_result_size_t proven_aead_stream_sealed_size(proven_aead_stream_alg_t alg,
                                                    proven_size_t segment,
                                                    proven_size_t plain_len) {
    proven_result_size_t res = { .err = PROVEN_ERR_INVALID_ARG, .value = 0 };
    proven_size_t seg = 0;
    if (!resolve_segment(alg, segment, &seg)) return res;

    proven_size_t hdr = proven_aead_stream_header_size(alg);
    proven_size_t n_segs = 1;
    if (alg == PROVEN_AEAD_STREAM_AES256_GCM) {
        proven_size_t seg0_plain = seg - PROVEN_AEAD_STREAM_AES256_GCM_HEADER_SIZE - PROVEN_AEAD_STREAM_TAG_SIZE;
        proven_size_t seg_plain = seg - PROVEN_AEAD_STREAM_TAG_SIZE;
        if (plain_len > seg0_plain) {
            proven_size_t rest = plain_len - seg0_plain;
            proven_size_t extra = (rest - 1) / seg_plain + 1;
            if (!tink_extra_fits(extra)) {
                res.err = PROVEN_ERR_LIMIT;
                return res;
            }
            if (PROVEN_CKD_ADD(&n_segs, extra, 1)) {
                res.err = PROVEN_ERR_OVERFLOW;
                return res;
            }
        }
    } else {
        if (plain_len > 0) {
            n_segs = (plain_len - 1) / PROVEN_AEAD_STREAM_DEFAULT_SEGMENT + 1;
        }
    }

    proven_size_t tags = 0;
    if (PROVEN_CKD_MUL(&tags, n_segs, PROVEN_AEAD_STREAM_TAG_SIZE)) {
        res.err = PROVEN_ERR_OVERFLOW;
        return res;
    }
    proven_size_t total = 0;
    if (PROVEN_CKD_ADD(&total, hdr, plain_len) || PROVEN_CKD_ADD(&total, total, tags)) {
        res.err = PROVEN_ERR_OVERFLOW;
        return res;
    }
    res.err = PROVEN_OK;
    res.value = total;
    return res;
}

proven_result_size_t proven_aead_stream_opened_size(proven_aead_stream_alg_t alg,
                                                    proven_size_t segment,
                                                    proven_size_t cipher_len) {
    proven_result_size_t res = { .err = PROVEN_ERR_INVALID_ARG, .value = 0 };
    proven_size_t seg = 0;
    if (!resolve_segment(alg, segment, &seg)) return res;

    proven_size_t hdr = proven_aead_stream_header_size(alg);
    if (cipher_len < hdr + PROVEN_AEAD_STREAM_TAG_SIZE) {
        res.err = PROVEN_ERR_UNTRUSTED;
        return res;
    }
    proven_size_t body = cipher_len - hdr;
    proven_size_t n_segs = 1;
    if (alg == PROVEN_AEAD_STREAM_AES256_GCM) {
        proven_size_t seg0_cipher = seg - PROVEN_AEAD_STREAM_AES256_GCM_HEADER_SIZE;
        if (body > seg0_cipher) {
            proven_size_t rest = body - seg0_cipher;
            proven_size_t full_extra = rest / seg;
            proven_size_t rem = rest % seg;
            if (rem > 0 && rem <= PROVEN_AEAD_STREAM_TAG_SIZE) {
                res.err = PROVEN_ERR_UNTRUSTED;
                return res;
            }
            proven_size_t extra = full_extra + (rem > 0 ? 1 : 0);
            if (!tink_extra_fits(extra)) {
                res.err = PROVEN_ERR_LIMIT;
                return res;
            }
            n_segs = 1 + extra;
        }
    } else {
        proven_size_t seg_cipher = PROVEN_AEAD_STREAM_DEFAULT_SEGMENT + PROVEN_AEAD_STREAM_TAG_SIZE;
        if (body > seg_cipher) {
            proven_size_t full = body / seg_cipher;
            proven_size_t rem = body % seg_cipher;
            if (rem > 0 && rem <= PROVEN_AEAD_STREAM_TAG_SIZE) {
                res.err = PROVEN_ERR_UNTRUSTED;
                return res;
            }
            n_segs = full + (rem > 0 ? 1 : 0);
        }
    }

    proven_size_t tags = n_segs * PROVEN_AEAD_STREAM_TAG_SIZE;
    res.err = PROVEN_OK;
    res.value = body - tags;
    return res;
}

static proven_err_t derive_and_init(proven_aead_stream_t *s,
                                    proven_aead_stream_alg_t alg,
                                    proven_mem_view_t key,
                                    proven_mem_view_t aad,
                                    proven_size_t seg,
                                    const proven_byte_t *salt,
                                    proven_size_t salt_len,
                                    const proven_byte_t *prefix,
                                    proven_u8 mode) {
    proven_byte_t dk[32];
    proven_mem_view_t info = aad;
    if (alg == PROVEN_AEAD_STREAM_CHACHA20_POLY1305) {
        info = (proven_mem_view_t){ .ptr = (const proven_byte_t *)AGE_INFO, .size = sizeof(AGE_INFO) - 1 };
    }
    proven_err_t e = proven_hkdf(PROVEN_HMAC_SHA256,
                                 (proven_mem_view_t){ .ptr = salt, .size = salt_len },
                                 key, info,
                                 (proven_mem_mut_t){ .ptr = dk, .size = sizeof dk });
    if (e != PROVEN_OK) {
        proven_mem_wipe((proven_mem_mut_t){ .ptr = dk, .size = sizeof dk });
        return e;
    }

    stream_zero((proven_byte_t *)s, sizeof *s);
    s->alg = alg;
    s->segment = seg;
    s->seg_no = 0;

    if (alg == PROVEN_AEAD_STREAM_AES256_GCM) {
        e = proven_aes_gcm_init(&s->aes_gcm, (proven_mem_view_t){ .ptr = dk, .size = sizeof dk });
        if (e == PROVEN_OK) stream_copy(s->nonce_prefix, prefix, 7);
    } else {
        stream_copy(s->chacha_key, dk, 32);
    }
    proven_mem_wipe((proven_mem_mut_t){ .ptr = dk, .size = sizeof dk });
    if (e != PROVEN_OK) {
        wipe_secrets(s);
        s->state = STREAM_FAILED;
        return e;
    }
    s->state = mode;
    return PROVEN_OK;
}

proven_err_t proven_aead_stream_seal_init(proven_aead_stream_t *s,
                                          proven_aead_stream_alg_t alg,
                                          proven_mem_view_t key,
                                          proven_mem_view_t aad,
                                          proven_size_t segment,
                                          proven_rng_t rng,
                                          proven_mem_mut_t header,
                                          proven_size_t *header_len) {
    if (header_len) *header_len = 0;
    proven_size_t seg = 0;
    if (!s || !resolve_segment(alg, segment, &seg) || !key_valid(alg, key) ||
        !aad_valid(alg, aad) || !proven_rng_is_valid(rng)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    proven_size_t hdr_len = proven_aead_stream_header_size(alg);
    if (!header.ptr || header.size < hdr_len) return PROVEN_ERR_OUT_OF_BOUNDS;

    proven_byte_t hdr[PROVEN_AEAD_STREAM_MAX_HEADER_SIZE];
    proven_err_t e = PROVEN_OK;
    if (alg == PROVEN_AEAD_STREAM_AES256_GCM) {
        hdr[0] = TINK_HEADER_BYTE;
        proven_rng_fill(rng, hdr + 1, 32 + 7);
        e = derive_and_init(s, alg, key, aad, seg, hdr + 1, 32, hdr + 33, STREAM_SEAL);
    } else {
        proven_rng_fill(rng, hdr, 16);
        e = derive_and_init(s, alg, key, aad, seg, hdr, 16, (void *)0, STREAM_SEAL);
    }
    if (e == PROVEN_OK) {
        stream_copy(header.ptr, hdr, hdr_len);
        if (header_len) *header_len = hdr_len;
    }
    proven_mem_wipe((proven_mem_mut_t){ .ptr = hdr, .size = sizeof hdr });
    return e;
}

proven_err_t proven_aead_stream_seal(proven_aead_stream_t *s,
                                     proven_mem_view_t plain,
                                     bool last,
                                     proven_mem_mut_t out,
                                     proven_size_t *out_len) {
    if (out_len) *out_len = 0;
    if (!s || (plain.size > 0 && !plain.ptr) || !out.ptr) return PROVEN_ERR_INVALID_ARG;
    if (s->state != STREAM_SEAL) return PROVEN_ERR_INVALID_STATE;
    if (plain.size > 0 && out.ptr != plain.ptr && ranges_overlap(out.ptr, out.size, plain.ptr, plain.size)) {
        return PROVEN_ERR_INVALID_ARG;
    }

    proven_size_t max_plain = seg_plain_max_for(s->alg, s->segment, s->seg_no);
    if (!last) {
        if (plain.size != max_plain) return PROVEN_ERR_INVALID_ARG;
        if (s->alg == PROVEN_AEAD_STREAM_AES256_GCM && s->seg_no >= TINK_MAX_SEG_NO) {
            return PROVEN_ERR_LIMIT;
        }
    } else {
        if (plain.size > max_plain) return PROVEN_ERR_INVALID_ARG;
        if (s->seg_no > 0 && plain.size == 0) return PROVEN_ERR_INVALID_ARG;
    }

    proven_size_t need = plain.size + PROVEN_AEAD_STREAM_TAG_SIZE;
    if (out.size < need) return PROVEN_ERR_OUT_OF_BOUNDS;

    proven_byte_t nonce[12];
    make_nonce(s, last, nonce);
    proven_mem_view_t empty_aad = { .ptr = (void *)0, .size = 0 };
    proven_byte_t *tag_dst = out.ptr + plain.size;

    if (s->alg == PROVEN_AEAD_STREAM_AES256_GCM) {
        proven_aes_gcm_seal(&s->aes_gcm, nonce, empty_aad, plain, out.ptr, tag_dst);
    } else {
        proven_chacha20_poly1305_seal(s->chacha_key, nonce, empty_aad, plain, out.ptr, tag_dst);
    }
    proven_mem_wipe((proven_mem_mut_t){ .ptr = nonce, .size = sizeof nonce });

    if (out_len) *out_len = need;
    if (last) {
        wipe_secrets(s);
        s->state = STREAM_DONE;
    } else {
        s->seg_no++;
    }
    return PROVEN_OK;
}

proven_err_t proven_aead_stream_open_init(proven_aead_stream_t *s,
                                          proven_aead_stream_alg_t alg,
                                          proven_mem_view_t key,
                                          proven_mem_view_t aad,
                                          proven_size_t segment,
                                          proven_mem_view_t header) {
    proven_size_t seg = 0;
    if (!s || !resolve_segment(alg, segment, &seg) || !key_valid(alg, key) || !aad_valid(alg, aad)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    proven_size_t hdr_len = proven_aead_stream_header_size(alg);
    if (!header.ptr || header.size != hdr_len) return PROVEN_ERR_UNTRUSTED;

    if (alg == PROVEN_AEAD_STREAM_AES256_GCM) {
        if (header.ptr[0] != TINK_HEADER_BYTE) return PROVEN_ERR_UNTRUSTED;
        return derive_and_init(s, alg, key, aad, seg, header.ptr + 1, 32, header.ptr + 33, STREAM_OPEN);
    }
    return derive_and_init(s, alg, key, aad, seg, header.ptr, 16, (void *)0, STREAM_OPEN);
}

proven_err_t proven_aead_stream_open(proven_aead_stream_t *s,
                                     proven_mem_view_t cipher,
                                     bool last,
                                     proven_mem_mut_t out,
                                     proven_size_t *out_len) {
    if (out_len) *out_len = 0;
    if (!s || (cipher.size > 0 && !cipher.ptr) || (out.size > 0 && !out.ptr)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (s->state != STREAM_OPEN) return PROVEN_ERR_INVALID_STATE;
    if (cipher.size > 0 && out.ptr && out.ptr != cipher.ptr &&
        ranges_overlap(out.ptr, out.size, cipher.ptr, cipher.size)) {
        return PROVEN_ERR_INVALID_ARG;
    }

    proven_size_t max_cipher = seg_cipher_max_for(s->alg, s->segment, s->seg_no);
    if (cipher.size < PROVEN_AEAD_STREAM_TAG_SIZE || cipher.size > max_cipher) {
        if (out.ptr && out.size > 0) proven_mem_wipe((proven_mem_mut_t){ .ptr = out.ptr, .size = out.size });
        fail_stream(s);
        return PROVEN_ERR_UNTRUSTED;
    }
    if (!last) {
        if (cipher.size != max_cipher ||
            (s->alg == PROVEN_AEAD_STREAM_AES256_GCM && s->seg_no >= TINK_MAX_SEG_NO)) {
            if (out.ptr && out.size > 0) proven_mem_wipe((proven_mem_mut_t){ .ptr = out.ptr, .size = out.size });
            fail_stream(s);
            return (s->alg == PROVEN_AEAD_STREAM_AES256_GCM && s->seg_no >= TINK_MAX_SEG_NO &&
                    cipher.size == max_cipher) ? PROVEN_ERR_LIMIT : PROVEN_ERR_UNTRUSTED;
        }
    } else if (s->seg_no > 0 && cipher.size == PROVEN_AEAD_STREAM_TAG_SIZE) {
        if (out.ptr && out.size > 0) proven_mem_wipe((proven_mem_mut_t){ .ptr = out.ptr, .size = out.size });
        fail_stream(s);
        return PROVEN_ERR_UNTRUSTED;
    }

    proven_size_t plain_len = cipher.size - PROVEN_AEAD_STREAM_TAG_SIZE;
    if (out.size < plain_len) return PROVEN_ERR_OUT_OF_BOUNDS;

    proven_byte_t nonce[12];
    proven_byte_t tag[PROVEN_AEAD_STREAM_TAG_SIZE];
    make_nonce(s, last, nonce);
    stream_copy(tag, cipher.ptr + plain_len, PROVEN_AEAD_STREAM_TAG_SIZE);

    proven_mem_view_t empty_aad = { .ptr = (void *)0, .size = 0 };
    proven_mem_view_t body = { .ptr = cipher.ptr, .size = plain_len };
    proven_byte_t dummy = 0;
    proven_byte_t *dst = (plain_len > 0) ? out.ptr : &dummy;

    proven_err_t e;
    if (s->alg == PROVEN_AEAD_STREAM_AES256_GCM) {
        e = proven_aes_gcm_open(&s->aes_gcm, nonce, empty_aad, body, tag, dst);
    } else {
        e = proven_chacha20_poly1305_open(s->chacha_key, nonce, empty_aad, body, tag, dst);
    }
    proven_mem_wipe((proven_mem_mut_t){ .ptr = nonce, .size = sizeof nonce });
    proven_mem_wipe((proven_mem_mut_t){ .ptr = tag, .size = sizeof tag });

    if (e != PROVEN_OK) {
        if (plain_len > 0) proven_mem_wipe((proven_mem_mut_t){ .ptr = out.ptr, .size = plain_len });
        fail_stream(s);
        return PROVEN_ERR_UNTRUSTED;
    }
    if (out_len) *out_len = plain_len;
    if (last) {
        wipe_secrets(s);
        s->state = STREAM_DONE;
    } else {
        s->seg_no++;
    }
    return PROVEN_OK;
}

bool proven_aead_stream_done(const proven_aead_stream_t *s) {
    return s && s->state == STREAM_DONE;
}

void proven_aead_stream_wipe(proven_aead_stream_t *s) {
    if (!s) return;
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)s, .size = sizeof *s });
}

proven_err_t proven_aead_stream_seal_all(proven_aead_stream_alg_t alg,
                                         proven_mem_view_t key,
                                         proven_mem_view_t aad,
                                         proven_size_t segment,
                                         proven_rng_t rng,
                                         proven_mem_view_t plain,
                                         proven_mem_mut_t out,
                                         proven_size_t *out_len) {
    if (out_len) *out_len = 0;
    if ((plain.size > 0 && !plain.ptr) || !out.ptr) return PROVEN_ERR_INVALID_ARG;
    if (ranges_overlap(out.ptr, out.size, plain.ptr, plain.size)) return PROVEN_ERR_INVALID_ARG;

    proven_result_size_t need = proven_aead_stream_sealed_size(alg, segment, plain.size);
    if (!PROVEN_IS_OK(need.err)) return need.err;
    if (!key_valid(alg, key) || !aad_valid(alg, aad) || !proven_rng_is_valid(rng)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    if (out.size < need.value) return PROVEN_ERR_OUT_OF_BOUNDS;

    proven_aead_stream_t s;
    proven_size_t written = 0;
    proven_err_t e = proven_aead_stream_seal_init(&s, alg, key, aad, segment, rng, out, &written);
    if (e != PROVEN_OK) {
        proven_aead_stream_wipe(&s);
        return e;
    }

    proven_size_t pos = 0;
    for (;;) {
        proven_size_t max_plain = proven_aead_stream_segment_plain_max(&s);
        proven_size_t rem = plain.size - pos;
        bool last = (rem <= max_plain);
        proven_size_t chunk = last ? rem : max_plain;
        proven_size_t seg_out = 0;
        e = proven_aead_stream_seal(&s,
                                    (proven_mem_view_t){ .ptr = plain.ptr ? plain.ptr + pos : (void *)0, .size = chunk },
                                    last,
                                    (proven_mem_mut_t){ .ptr = out.ptr + written, .size = out.size - written },
                                    &seg_out);
        if (e != PROVEN_OK) {
            proven_mem_wipe((proven_mem_mut_t){ .ptr = out.ptr, .size = written });
            proven_aead_stream_wipe(&s);
            return e;
        }
        pos += chunk;
        written += seg_out;
        if (last) break;
    }
    proven_aead_stream_wipe(&s);
    if (out_len) *out_len = written;
    return PROVEN_OK;
}

proven_err_t proven_aead_stream_open_all(proven_aead_stream_alg_t alg,
                                         proven_mem_view_t key,
                                         proven_mem_view_t aad,
                                         proven_size_t segment,
                                         proven_mem_view_t cipher,
                                         proven_mem_mut_t out,
                                         proven_size_t *out_len) {
    if (out_len) *out_len = 0;
    if ((cipher.size > 0 && !cipher.ptr) || (out.size > 0 && !out.ptr)) return PROVEN_ERR_INVALID_ARG;
    if (ranges_overlap(out.ptr, out.size, cipher.ptr, cipher.size)) return PROVEN_ERR_INVALID_ARG;

    proven_size_t seg = 0;
    if (!resolve_segment(alg, segment, &seg) || !key_valid(alg, key) || !aad_valid(alg, aad)) {
        return PROVEN_ERR_INVALID_ARG;
    }
    proven_result_size_t need = proven_aead_stream_opened_size(alg, segment, cipher.size);
    if (!PROVEN_IS_OK(need.err)) return need.err;
    if (out.size < need.value) return PROVEN_ERR_OUT_OF_BOUNDS;

    proven_size_t hdr_len = proven_aead_stream_header_size(alg);
    proven_aead_stream_t s;
    proven_err_t e = proven_aead_stream_open_init(&s, alg, key, aad, segment,
                                                  (proven_mem_view_t){ .ptr = cipher.ptr, .size = hdr_len });
    if (e != PROVEN_OK) {
        proven_aead_stream_wipe(&s);
        return e;
    }

    proven_size_t pos = hdr_len;
    proven_size_t written = 0;
    for (;;) {
        proven_size_t max_cipher = proven_aead_stream_segment_cipher_max(&s);
        proven_size_t rem = cipher.size - pos;
        bool last = (rem <= max_cipher);
        proven_size_t chunk = last ? rem : max_cipher;
        proven_size_t seg_out = 0;
        e = proven_aead_stream_open(&s,
                                    (proven_mem_view_t){ .ptr = cipher.ptr + pos, .size = chunk },
                                    last,
                                    (proven_mem_mut_t){ .ptr = out.ptr ? out.ptr + written : (void *)0, .size = out.size - written },
                                    &seg_out);
        if (e != PROVEN_OK) {
            if (out.ptr && written > 0) proven_mem_wipe((proven_mem_mut_t){ .ptr = out.ptr, .size = written });
            proven_aead_stream_wipe(&s);
            return e;
        }
        pos += chunk;
        written += seg_out;
        if (last) break;
    }
    proven_aead_stream_wipe(&s);
    if (out_len) *out_len = written;
    return PROVEN_OK;
}
