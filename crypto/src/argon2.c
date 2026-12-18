/* SPDX-License-Identifier: MIT */
#include "proven/argon2.h"
#include "proven/blake2.h"
#include "proven/encode.h"

/* Argon2id, RFC 9106 version 0x13, following its section 3 and the reference implementation's
 * order of work (phc-winner-argon2, src/core.c and src/ref.c). Memory is an array of 1 KiB blocks,
 * `lanes` rows of `lane_len` blocks, each row cut into four segments. Slice s is segment s of every
 * lane, and every lane finishes a slice before the next slice starts; here the lanes of a slice
 * are filled one after another. */

#define A2_BLOCK_WORDS  128           /* 1024 bytes */
#define A2_SYNC_POINTS  4
#define A2_VERSION      0x13u
#define A2_TYPE_ID      2u

typedef struct { proven_u64 v[A2_BLOCK_WORDS]; } a2_block_t;

static void a2_store32(proven_byte_t *p, proven_u32 x) {
    p[0] = (proven_byte_t)x; p[1] = (proven_byte_t)(x >> 8); p[2] = (proven_byte_t)(x >> 16); p[3] = (proven_byte_t)(x >> 24);
}

static proven_u64 a2_load64(const proven_byte_t *p) {
    proven_u64 x = 0;
    for (int i = 7; i >= 0; --i) x = (x << 8) | p[i];
    return x;
}

static void a2_store64(proven_byte_t *p, proven_u64 x) {
    for (int i = 0; i < 8; ++i) p[i] = (proven_byte_t)(x >> (8 * i));
}

static void a2_wipe(void *p, proven_size_t n) {
    proven_mem_wipe((proven_mem_mut_t){ .ptr = (proven_byte_t *)p, .size = n });
}

static void a2_b2b_u32(proven_blake2b_t *st, proven_u32 x) {
    proven_byte_t b[4];
    a2_store32(b, x);
    proven_blake2b_update(st, (proven_mem_view_t){ b, 4 });
}

/* H' (RFC 9106 section 3.3): BLAKE2b stretched to `out_len` bytes, over LE32(out_len) || in1 || in2. */
static void a2_hprime(proven_byte_t *out, proven_size_t out_len, proven_mem_view_t in1, proven_mem_view_t in2) {
    proven_blake2b_t st;
    if (out_len <= PROVEN_BLAKE2B_SIZE) {
        proven_byte_t full[PROVEN_BLAKE2B_SIZE];
        (void)proven_blake2b_init(&st, out_len, (proven_mem_view_t){ NULL, 0 });
        a2_b2b_u32(&st, (proven_u32)out_len);
        proven_blake2b_update(&st, in1);
        proven_blake2b_update(&st, in2);
        proven_blake2b_final(&st, full);
        for (proven_size_t i = 0; i < out_len; ++i) out[i] = full[i];
        a2_wipe(full, sizeof full);
        return;
    }
    /* r = ceil(out_len / 32) - 2 blocks of 64 bytes, of which the first 32 bytes are kept, then
     * one last block of out_len - 32 r bytes, kept whole. */
    proven_size_t r = (out_len + 31) / 32 - 2;
    proven_byte_t v[PROVEN_BLAKE2B_SIZE];
    (void)proven_blake2b_init(&st, PROVEN_BLAKE2B_SIZE, (proven_mem_view_t){ NULL, 0 });
    a2_b2b_u32(&st, (proven_u32)out_len);
    proven_blake2b_update(&st, in1);
    proven_blake2b_update(&st, in2);
    proven_blake2b_final(&st, v);
    for (proven_size_t i = 0; i < 32; ++i) out[i] = v[i];
    proven_size_t pos = 32;
    for (proven_size_t k = 2; k <= r; ++k) {
        (void)proven_blake2b(( proven_mem_view_t){ NULL, 0 }, (proven_mem_view_t){ v, sizeof v }, (proven_mem_mut_t){ v, sizeof v });
        for (proven_size_t i = 0; i < 32; ++i) out[pos + i] = v[i];
        pos += 32;
    }
    proven_size_t last = out_len - 32 * r;
    proven_byte_t tail[PROVEN_BLAKE2B_SIZE];
    (void)proven_blake2b((proven_mem_view_t){ NULL, 0 }, (proven_mem_view_t){ v, sizeof v }, (proven_mem_mut_t){ tail, last });
    for (proven_size_t i = 0; i < last; ++i) out[pos + i] = tail[i];
    a2_wipe(v, sizeof v);
    a2_wipe(tail, sizeof tail);
}

/* BlaMka: the BLAKE2b round with each addition a + b replaced by a + b + 2 lo(a) lo(b). */
static proven_u64 a2_rotr(proven_u64 x, int n) { return (x >> n) | (x << (64 - n)); }
static proven_u64 a2_fbla(proven_u64 x, proven_u64 y) {
    return x + y + 2 * ((x & 0xFFFFFFFFull) * (y & 0xFFFFFFFFull));
}

#define A2_GB(a, b, c, d)                                   \
    do {                                                    \
        a = a2_fbla(a, b); d = a2_rotr(d ^ a, 32);          \
        c = a2_fbla(c, d); b = a2_rotr(b ^ c, 24);          \
        a = a2_fbla(a, b); d = a2_rotr(d ^ a, 16);          \
        c = a2_fbla(c, d); b = a2_rotr(b ^ c, 63);          \
    } while (0)

#define A2_ROUND(v0, v1, v2, v3, v4, v5, v6, v7, v8, v9, v10, v11, v12, v13, v14, v15) \
    do {                                \
        A2_GB(v0, v4, v8,  v12);        \
        A2_GB(v1, v5, v9,  v13);        \
        A2_GB(v2, v6, v10, v14);        \
        A2_GB(v3, v7, v11, v15);        \
        A2_GB(v0, v5, v10, v15);        \
        A2_GB(v1, v6, v11, v12);        \
        A2_GB(v2, v7, v8,  v13);        \
        A2_GB(v3, v4, v9,  v14);        \
    } while (0)

/* The compression G (RFC 9106 section 3.5): next = P(prev ^ ref) ^ prev ^ ref, and with
 * `with_xor` (passes after the first, version 0x13) also ^ the old next. */
static void a2_fill_block(const a2_block_t *prev, const a2_block_t *ref, a2_block_t *next, bool with_xor) {
    a2_block_t r, tmp;
    for (int i = 0; i < A2_BLOCK_WORDS; ++i) r.v[i] = ref->v[i] ^ prev->v[i];
    tmp = r;
    if (with_xor)
        for (int i = 0; i < A2_BLOCK_WORDS; ++i) tmp.v[i] ^= next->v[i];
    proven_u64 *v = r.v;
    for (int i = 0; i < 8; ++i) {
        proven_u64 *q = v + 16 * i;
        A2_ROUND(q[0], q[1], q[2], q[3], q[4], q[5], q[6], q[7],
                 q[8], q[9], q[10], q[11], q[12], q[13], q[14], q[15]);
    }
    for (int i = 0; i < 8; ++i) {
        proven_u64 *q = v + 2 * i;
        A2_ROUND(q[0], q[1], q[16], q[17], q[32], q[33], q[48], q[49],
                 q[64], q[65], q[80], q[81], q[96], q[97], q[112], q[113]);
    }
    for (int i = 0; i < A2_BLOCK_WORDS; ++i) next->v[i] = tmp.v[i] ^ r.v[i];
    a2_wipe(&r, sizeof r);
    a2_wipe(&tmp, sizeof tmp);
}

typedef struct {
    a2_block_t *mem;
    proven_u32 lanes, lane_len, seg_len, blocks, passes;
} a2_inst_t;

/* The index within the reference lane (RFC 9106 section 3.4.1.2, the reference's index_alpha).
 * `index` is the block's place in its segment. */
static proven_u32 a2_index_alpha(const a2_inst_t *in, proven_u32 pass, proven_u32 slice, proven_u32 index,
                                 proven_u32 j1, bool same_lane) {
    proven_u32 area;
    if (pass == 0) {
        if (slice == 0) area = index - 1;
        else if (same_lane) area = slice * in->seg_len + index - 1;
        else area = slice * in->seg_len + (index == 0 ? (proven_u32)-1 : 0);
    } else {
        if (same_lane) area = in->lane_len - in->seg_len + index - 1;
        else area = in->lane_len - in->seg_len + (index == 0 ? (proven_u32)-1 : 0);
    }
    proven_u64 rel = j1;
    rel = (rel * rel) >> 32;
    rel = area - 1 - (((proven_u64)area * rel) >> 32);
    proven_u32 start = 0;
    if (pass != 0) start = (slice == A2_SYNC_POINTS - 1) ? 0 : (slice + 1) * in->seg_len;
    return (proven_u32)((start + rel) % in->lane_len);
}

static void a2_next_addresses(a2_block_t *address, a2_block_t *input, const a2_block_t *zero) {
    input->v[6]++;
    a2_fill_block(zero, input, address, false);
    a2_fill_block(zero, address, address, false);
}

static void a2_fill_segment(const a2_inst_t *in, proven_u32 pass, proven_u32 lane, proven_u32 slice) {
    bool independent = pass == 0 && slice < A2_SYNC_POINTS / 2;
    a2_block_t zero, input, address;
    if (independent) {
        for (int i = 0; i < A2_BLOCK_WORDS; ++i) zero.v[i] = input.v[i] = address.v[i] = 0;
        input.v[0] = pass;
        input.v[1] = lane;
        input.v[2] = slice;
        input.v[3] = in->blocks;
        input.v[4] = in->passes;
        input.v[5] = A2_TYPE_ID;
    }
    proven_u32 first = 0;
    if (pass == 0 && slice == 0) {
        first = 2;                                /* blocks 0 and 1 come from H0 */
        if (independent) a2_next_addresses(&address, &input, &zero);
    }
    proven_u32 cur = lane * in->lane_len + slice * in->seg_len + first;
    proven_u32 prev = (cur % in->lane_len == 0) ? cur + in->lane_len - 1 : cur - 1;
    for (proven_u32 i = first; i < in->seg_len; ++i, ++cur, ++prev) {
        if (cur % in->lane_len == 1) prev = cur - 1;
        proven_u64 rnd;
        if (independent) {
            if (i % A2_BLOCK_WORDS == 0) a2_next_addresses(&address, &input, &zero);
            rnd = address.v[i % A2_BLOCK_WORDS];
        } else {
            rnd = in->mem[prev].v[0];
        }
        proven_u32 ref_lane = (proven_u32)((rnd >> 32) % in->lanes);
        if (pass == 0 && slice == 0) ref_lane = lane;
        proven_u32 ref_index = a2_index_alpha(in, pass, slice, i, (proven_u32)rnd, ref_lane == lane);
        a2_fill_block(&in->mem[prev], &in->mem[(proven_size_t)in->lane_len * ref_lane + ref_index], &in->mem[cur], pass != 0);
    }
    if (independent) {
        a2_wipe(&input, sizeof input);
        a2_wipe(&address, sizeof address);
    }
}

static bool a2_view_ok(proven_mem_view_t v) {
    if (v.size > 0 && !v.ptr) return false;
#if SIZE_MAX > 0xFFFFFFFFu
    if (v.size > 0xFFFFFFFFu) return false;
#endif
    return true;
}

static proven_err_t a2_check(proven_allocator_t alloc, proven_mem_view_t password, proven_mem_view_t salt,
                             proven_mem_view_t secret, proven_mem_view_t ad, proven_argon2_params_t p,
                             proven_size_t out_len) {
    if (!proven_alloc_is_valid(alloc)) return PROVEN_ERR_INVALID_ARG;
    if (!a2_view_ok(password) || !a2_view_ok(salt) || !a2_view_ok(secret) || !a2_view_ok(ad)) return PROVEN_ERR_INVALID_ARG;
    if (salt.size < PROVEN_ARGON2_SALT_MIN) return PROVEN_ERR_INVALID_ARG;
    if (out_len < PROVEN_ARGON2_OUT_MIN || out_len > PROVEN_ARGON2_OUT_MAX) return PROVEN_ERR_INVALID_ARG;
    if (p.lanes < 1 || p.lanes > PROVEN_ARGON2_LANES_MAX) return PROVEN_ERR_INVALID_ARG;
    if (p.passes < 1 || p.passes > PROVEN_ARGON2_PASSES_MAX) return PROVEN_ERR_INVALID_ARG;
    if (p.memory_kib < 8 * p.lanes || p.memory_kib > PROVEN_ARGON2_MEMORY_MAX_KIB) return PROVEN_ERR_INVALID_ARG;
    return PROVEN_OK;
}

static proven_err_t a2_compute(proven_allocator_t alloc, proven_mem_view_t password, proven_mem_view_t salt,
                               proven_mem_view_t secret, proven_mem_view_t ad, proven_argon2_params_t p,
                               proven_byte_t *out, proven_size_t out_len) {
    proven_u32 blocks = p.memory_kib / (4 * p.lanes) * (4 * p.lanes);      /* m' */
    if ((proven_u64)blocks * sizeof(a2_block_t) > (proven_u64)SIZE_MAX) return PROVEN_ERR_OVERFLOW;
    proven_size_t bytes = (proven_size_t)blocks * sizeof(a2_block_t);

    /* H0 (section 3.2): BLAKE2b-512 over the parameters and every input with its length. */
    proven_byte_t h0[PROVEN_BLAKE2B_SIZE + 8];
    proven_blake2b_t st;
    (void)proven_blake2b_init(&st, PROVEN_BLAKE2B_SIZE, (proven_mem_view_t){ NULL, 0 });
    a2_b2b_u32(&st, p.lanes);
    a2_b2b_u32(&st, (proven_u32)out_len);
    a2_b2b_u32(&st, p.memory_kib);
    a2_b2b_u32(&st, p.passes);
    a2_b2b_u32(&st, A2_VERSION);
    a2_b2b_u32(&st, A2_TYPE_ID);
    a2_b2b_u32(&st, (proven_u32)password.size); proven_blake2b_update(&st, password);
    a2_b2b_u32(&st, (proven_u32)salt.size);     proven_blake2b_update(&st, salt);
    a2_b2b_u32(&st, (proven_u32)secret.size);   proven_blake2b_update(&st, secret);
    a2_b2b_u32(&st, (proven_u32)ad.size);       proven_blake2b_update(&st, ad);
    proven_blake2b_final(&st, h0);

    proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, bytes, 64);
    if (m.err != PROVEN_OK || !m.value.ptr) {
        a2_wipe(h0, sizeof h0);
        return PROVEN_ERR_NOMEM;
    }
    a2_inst_t in = {
        .mem = (a2_block_t *)(void *)m.value.ptr, .lanes = p.lanes, .lane_len = blocks / p.lanes,
        .seg_len = blocks / p.lanes / A2_SYNC_POINTS, .blocks = blocks, .passes = p.passes,
    };

    /* The first two blocks of each lane: H'^1024(H0 || LE32(0 or 1) || LE32(lane)). */
    proven_byte_t bb[sizeof(a2_block_t)];
    for (proven_u32 l = 0; l < p.lanes; ++l) {
        for (proven_u32 k = 0; k < 2; ++k) {
            a2_store32(h0 + PROVEN_BLAKE2B_SIZE, k);
            a2_store32(h0 + PROVEN_BLAKE2B_SIZE + 4, l);
            a2_hprime(bb, sizeof bb, (proven_mem_view_t){ h0, sizeof h0 }, (proven_mem_view_t){ NULL, 0 });
            a2_block_t *b = &in.mem[(proven_size_t)l * in.lane_len + k];
            for (int i = 0; i < A2_BLOCK_WORDS; ++i) b->v[i] = a2_load64(bb + 8 * i);
        }
    }
    a2_wipe(h0, sizeof h0);

    for (proven_u32 pass = 0; pass < p.passes; ++pass)
        for (proven_u32 slice = 0; slice < A2_SYNC_POINTS; ++slice)
            for (proven_u32 l = 0; l < p.lanes; ++l)
                a2_fill_segment(&in, pass, l, slice);

    /* The tag: H'^T of the XOR of each lane's last block. */
    a2_block_t c = in.mem[in.lane_len - 1];
    for (proven_u32 l = 1; l < p.lanes; ++l) {
        const a2_block_t *b = &in.mem[(proven_size_t)l * in.lane_len + in.lane_len - 1];
        for (int i = 0; i < A2_BLOCK_WORDS; ++i) c.v[i] ^= b->v[i];
    }
    for (int i = 0; i < A2_BLOCK_WORDS; ++i) a2_store64(bb + 8 * i, c.v[i]);
    a2_hprime(out, out_len, (proven_mem_view_t){ bb, sizeof bb }, (proven_mem_view_t){ NULL, 0 });

    a2_wipe(bb, sizeof bb);
    a2_wipe(&c, sizeof c);
    a2_wipe(m.value.ptr, bytes);
    alloc.free_fn(alloc.ctx, m.value.ptr);
    return PROVEN_OK;
}

proven_err_t proven_argon2id(proven_allocator_t alloc, proven_mem_view_t password, proven_mem_view_t salt,
                             proven_mem_view_t secret, proven_mem_view_t ad, proven_argon2_params_t params,
                             proven_mem_mut_t out) {
    /* `out` is written only at the end, from the tag: it may be the password's or the salt's
     * buffer. It is zeroed on an error, never before the inputs are read. */
    if (!out.ptr) return PROVEN_ERR_INVALID_ARG;
    proven_err_t e = a2_check(alloc, password, salt, secret, ad, params, out.size);
    if (e == PROVEN_OK) e = a2_compute(alloc, password, salt, secret, ad, params, out.ptr, out.size);
    if (e != PROVEN_OK) a2_wipe(out.ptr, out.size);
    return e;
}

/* The PHC string. */

static const char a2_prefix[] = "$argon2id$v=19$m=";

/* Unpadded standard Base64 into `out`; the length written. `out` has room for the padded form. */
static proven_size_t a2_b64(proven_mem_view_t data, proven_byte_t *out, proven_size_t cap) {
    proven_size_t n = 0;
    if (proven_base64_encode(data, out, cap, &n) != PROVEN_OK) return 0;
    while (n > 0 && out[n - 1] == '=') --n;
    return n;
}

static proven_size_t a2_put_u32(proven_byte_t *out, proven_u32 x) {
    proven_byte_t d[10];
    proven_size_t n = 0;
    do { d[n++] = (proven_byte_t)('0' + x % 10); x /= 10; } while (x);
    for (proven_size_t i = 0; i < n; ++i) out[i] = d[n - 1 - i];
    return n;
}

proven_err_t proven_argon2id_phc_hash(proven_allocator_t alloc, proven_mem_view_t password, proven_mem_view_t salt,
                                      proven_mem_view_t secret, proven_argon2_params_t params, proven_size_t hash_len,
                                      proven_mem_mut_t text, proven_size_t *written_out) {
    if (written_out) *written_out = 0;
    if (text.ptr && text.size > 0) text.ptr[0] = 0;
    if (!text.ptr) return PROVEN_ERR_INVALID_ARG;
    proven_mem_view_t none = { NULL, 0 };
    proven_err_t e = a2_check(alloc, password, salt, secret, none, params, hash_len);
    if (e != PROVEN_OK) return e;
    if (salt.size > PROVEN_ARGON2_PHC_SALT_MAX) return PROVEN_ERR_INVALID_ARG;

    /* Everything is assembled here first: at most PROVEN_ARGON2_PHC_MAX bytes, then copied. */
    proven_byte_t buf[PROVEN_ARGON2_PHC_MAX + 4];
    proven_byte_t hash[PROVEN_ARGON2_OUT_MAX];
    proven_size_t n = 0;
    for (proven_size_t i = 0; a2_prefix[i]; ++i) buf[n++] = (proven_byte_t)a2_prefix[i];
    n += a2_put_u32(buf + n, params.memory_kib);
    buf[n++] = ','; buf[n++] = 't'; buf[n++] = '=';
    n += a2_put_u32(buf + n, params.passes);
    buf[n++] = ','; buf[n++] = 'p'; buf[n++] = '=';
    n += a2_put_u32(buf + n, params.lanes);
    buf[n++] = '$';
    n += a2_b64(salt, buf + n, sizeof buf - n);
    buf[n++] = '$';

    e = a2_compute(alloc, password, salt, secret, none, params, hash, hash_len);
    if (e != PROVEN_OK) {
        a2_wipe(hash, sizeof hash);
        return e;
    }
    n += a2_b64((proven_mem_view_t){ hash, hash_len }, buf + n, sizeof buf - n);
    a2_wipe(hash, sizeof hash);
    if (n + 1 > text.size) {
        a2_wipe(buf, sizeof buf);
        return PROVEN_ERR_OUT_OF_BOUNDS;
    }
    for (proven_size_t i = 0; i < n; ++i) text.ptr[i] = buf[i];
    text.ptr[n] = 0;
    a2_wipe(buf, sizeof buf);
    if (written_out) *written_out = n;
    return PROVEN_OK;
}

/* A decimal number without a sign or a leading zero that fits in 32 bits. */
static bool a2_get_u32(const proven_byte_t *s, proven_size_t len, proven_size_t *pos, proven_u32 *out) {
    proven_size_t i = *pos;
    if (i >= len || s[i] < '0' || s[i] > '9') return false;
    if (s[i] == '0' && i + 1 < len && s[i + 1] >= '0' && s[i + 1] <= '9') return false;
    proven_u64 x = 0;
    while (i < len && s[i] >= '0' && s[i] <= '9') {
        x = x * 10 + (proven_u64)(s[i] - '0');
        if (x > 0xFFFFFFFFull) return false;
        ++i;
    }
    *pos = i;
    *out = (proven_u32)x;
    return true;
}

static bool a2_lit(const proven_byte_t *s, proven_size_t len, proven_size_t *pos, const char *lit) {
    proven_size_t i = *pos;
    for (proven_size_t k = 0; lit[k]; ++k, ++i)
        if (i >= len || s[i] != (proven_byte_t)lit[k]) return false;
    *pos = i;
    return true;
}

static bool a2_b64_char(proven_byte_t c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/';
}

/* Unpadded standard Base64 of at most `max` bytes, canonical (it encodes back to itself). */
static proven_err_t a2_unb64(proven_mem_view_t t, proven_byte_t *out, proven_size_t max, proven_size_t *got) {
    for (proven_size_t i = 0; i < t.size; ++i)
        if (!a2_b64_char(t.ptr[i])) return PROVEN_ERR_INVALID_FORMAT;
    if (t.size == 0 || t.size % 4 == 1) return PROVEN_ERR_INVALID_FORMAT;
    proven_size_t n = t.size / 4 * 3 + (t.size % 4 ? t.size % 4 - 1 : 0);
    if (n > max) return PROVEN_ERR_INVALID_ARG;
    proven_byte_t tmp[PROVEN_ARGON2_OUT_MAX + 4];
    proven_size_t w = 0;
    if (proven_base64_decode(t, tmp, sizeof tmp, &w) != PROVEN_OK || w != n) return PROVEN_ERR_INVALID_FORMAT;
    proven_byte_t back[PROVEN_ARGON2_PHC_MAX];
    proven_size_t bn = a2_b64((proven_mem_view_t){ tmp, w }, back, sizeof back);
    bool same = bn == t.size;
    for (proven_size_t i = 0; same && i < bn; ++i) same = back[i] == t.ptr[i];
    if (!same) { a2_wipe(tmp, sizeof tmp); return PROVEN_ERR_INVALID_FORMAT; }
    for (proven_size_t i = 0; i < w; ++i) out[i] = tmp[i];
    a2_wipe(tmp, sizeof tmp);
    *got = w;
    return PROVEN_OK;
}

proven_err_t proven_argon2id_phc_verify(proven_allocator_t alloc, proven_mem_view_t password,
                                        proven_mem_view_t secret, proven_mem_view_t text,
                                        const proven_argon2_params_t *limit) {
    if (!text.ptr && text.size > 0) return PROVEN_ERR_INVALID_ARG;
    const proven_byte_t *s = text.ptr;
    proven_size_t len = text.size, pos = 0;
    proven_argon2_params_t p;
    if (!a2_lit(s, len, &pos, a2_prefix) || !a2_get_u32(s, len, &pos, &p.memory_kib) ||
        !a2_lit(s, len, &pos, ",t=") || !a2_get_u32(s, len, &pos, &p.passes) ||
        !a2_lit(s, len, &pos, ",p=") || !a2_get_u32(s, len, &pos, &p.lanes) || !a2_lit(s, len, &pos, "$"))
        return PROVEN_ERR_INVALID_FORMAT;
    proven_size_t salt_at = pos;
    while (pos < len && s[pos] != '$') ++pos;
    if (pos >= len) return PROVEN_ERR_INVALID_FORMAT;
    proven_mem_view_t salt_t = { s + salt_at, pos - salt_at };
    proven_mem_view_t hash_t = { s + pos + 1, len - pos - 1 };

    proven_byte_t salt[PROVEN_ARGON2_PHC_SALT_MAX], want[PROVEN_ARGON2_OUT_MAX], got[PROVEN_ARGON2_OUT_MAX];
    proven_size_t salt_n = 0, want_n = 0;
    proven_err_t e = a2_unb64(salt_t, salt, sizeof salt, &salt_n);
    if (e == PROVEN_OK) e = a2_unb64(hash_t, want, sizeof want, &want_n);
    if (e != PROVEN_OK) return e;
    proven_mem_view_t salt_v = { salt, salt_n }, none = { NULL, 0 };
    e = a2_check(alloc, password, salt_v, secret, none, p, want_n);
    if (e == PROVEN_OK && limit &&
        ((limit->memory_kib && p.memory_kib > limit->memory_kib) || (limit->passes && p.passes > limit->passes) ||
         (limit->lanes && p.lanes > limit->lanes)))
        e = PROVEN_ERR_LIMIT;                     /* the caller's cap, before any memory is taken */
    if (e == PROVEN_OK) e = a2_compute(alloc, password, salt_v, secret, none, p, got, want_n);
    if (e == PROVEN_OK)
        e = proven_mem_equal_ct((proven_mem_view_t){ got, want_n }, (proven_mem_view_t){ want, want_n })
            ? PROVEN_OK : PROVEN_ERR_UNTRUSTED;
    a2_wipe(got, sizeof got);
    a2_wipe(want, sizeof want);
    return e;
}
