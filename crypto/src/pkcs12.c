/* SPDX-License-Identifier: MIT */
/*
 * PKCS #12 (RFC 7292) read and written (RFC-0081, D-110). The reader checks the MAC before it
 * decrypts anything, bounds every iteration count and their sum, and keeps every buffer that may
 * hold a secret in one list that is wiped and freed on every way out.
 */
#include "proven/pkcs12.h"
#include "proven/aes.h"
#include "proven/cert.h"
#include "proven/der.h"
#include "proven/encode.h"
#include "proven/hash_legacy.h"
#include "proven/hmac.h"
#include "proven/sha2.h"
#include "proven/utf.h"

/* ---------------------------------------------------------------- object identifiers */

#define P12_OID(name, ...) static const proven_byte_t name[] = { __VA_ARGS__ }
P12_OID(oid_data, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x01);
P12_OID(oid_signed_data, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x02);
P12_OID(oid_enveloped_data, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x03);
P12_OID(oid_encrypted_data, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x06);
P12_OID(oid_key_bag, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x0c, 0x0a, 0x01, 0x01);
P12_OID(oid_shrouded_key_bag, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x0c, 0x0a, 0x01, 0x02);
P12_OID(oid_cert_bag, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x0c, 0x0a, 0x01, 0x03);
P12_OID(oid_x509, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x16, 0x01);
P12_OID(oid_friendly_name, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x14);
P12_OID(oid_local_key_id, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x15);
P12_OID(oid_pkcs5, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x05);              /* prefix: PBES1 forms */
P12_OID(oid_pbkdf2, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x05, 0x0c);
P12_OID(oid_pbes2, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x05, 0x0d);
P12_OID(oid_pbmac1, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x05, 0x0e);
P12_OID(oid_pkcs12_pbe, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x0c, 0x01);   /* prefix: 3DES, RC2, RC4 */
P12_OID(oid_hmac_sha1, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x02, 0x07);
P12_OID(oid_hmac_sha256, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x02, 0x09);
P12_OID(oid_hmac_sha384, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x02, 0x0a);
P12_OID(oid_hmac_sha512, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x02, 0x0b);
P12_OID(oid_aes128_cbc, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x01, 0x02);
P12_OID(oid_aes192_cbc, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x01, 0x16);
P12_OID(oid_aes256_cbc, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x01, 0x2a);
P12_OID(oid_sha1, 0x2b, 0x0e, 0x03, 0x02, 0x1a);
P12_OID(oid_sha256, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01);
P12_OID(oid_sha384, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x02);
P12_OID(oid_sha512, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x03);
#define OV(name) ((proven_mem_view_t){ .ptr = (name), .size = sizeof(name) })

#define P12_BMP_STRING ((proven_u8)0x1e)
#define P12_MAX_BAGS 256u
#define P12_MAX_INFOS 64u
#define P12_MAX_HELD (2u * P12_MAX_INFOS + 8u)
#define P12_MAX_SALT 64u
#define P12_WRITE_ITERATIONS 10000u
#define P12_WRITE_SALT 20u

static bool p12_oid_has_prefix(proven_mem_view_t oid, proven_mem_view_t prefix) {
    if (oid.size <= prefix.size) return false;
    for (proven_size_t i = 0; i < prefix.size; ++i)
        if (oid.ptr[i] != prefix.ptr[i]) return false;
    return true;
}

static bool p12_same(proven_mem_view_t x, proven_mem_view_t y) {
    if (x.size != y.size) return false;
    for (proven_size_t i = 0; i < x.size; ++i)
        if (x.ptr[i] != y.ptr[i]) return false;
    return true;
}

static void p12_copy(proven_byte_t *dst, const proven_byte_t *src, proven_size_t n) {
    for (proven_size_t i = 0; i < n; ++i) dst[i] = src[i];
}

/* ---------------------------------------------------------------- the hashes of appendix B */

typedef enum { P12_SHA1, P12_SHA256, P12_SHA384, P12_SHA512 } p12_hash_t;

static proven_size_t p12_u(p12_hash_t h) { return h == P12_SHA1 ? 20 : h == P12_SHA256 ? 32 : h == P12_SHA384 ? 48 : 64; }
static proven_size_t p12_v(p12_hash_t h) { return h == P12_SHA384 || h == P12_SHA512 ? 128 : 64; }
static proven_hmac_hash_t p12_hmac(p12_hash_t h) {
    return h == P12_SHA1 ? PROVEN_HMAC_SHA1 : h == P12_SHA256 ? PROVEN_HMAC_SHA256 : h == P12_SHA384 ? PROVEN_HMAC_SHA384 : PROVEN_HMAC_SHA512;
}

static void p12_hash_once(p12_hash_t h, proven_mem_view_t data, proven_byte_t out[64]) {
    switch (h) {
    case P12_SHA1: proven_sha1(data, out); break;
    case P12_SHA256: proven_sha256(data, out); break;
    case P12_SHA384: proven_sha384(data, out); break;
    default: proven_sha512(data, out); break;
    }
}

/* RFC 7292 appendix B.2: `id` 1 key, 2 IV, 3 MAC key; `bmp` is the password as BMPString with its
 * terminator (or empty). */
static proven_err_t p12_kdf(proven_allocator_t a, p12_hash_t h, proven_byte_t id, proven_mem_view_t bmp, proven_mem_view_t salt,
                            proven_u32 iterations, proven_byte_t *out, proven_size_t out_n) {
    const proven_size_t u = p12_u(h), v = p12_v(h);
    const proven_size_t s_len = salt.size ? v * ((salt.size + v - 1) / v) : 0;
    proven_size_t p_len = 0, i_len = 0, total = 0;
    if (bmp.size) {
        if (PROVEN_CKD_ADD(&p_len, bmp.size, v - 1)) return PROVEN_ERR_OVERFLOW;
        p_len = v * (p_len / v);
    }
    if (PROVEN_CKD_ADD(&i_len, s_len, p_len) || PROVEN_CKD_ADD(&total, i_len, v)) return PROVEN_ERR_OVERFLOW;
    proven_result_mem_mut_t m = a.alloc_fn(a.ctx, total, 1);
    if (m.err != PROVEN_OK) return PROVEN_ERR_NOMEM;
    proven_byte_t *buf = m.value.ptr, *d = buf, *I = buf + v;
    for (proven_size_t k = 0; k < v; ++k) d[k] = id;
    for (proven_size_t k = 0; k < s_len; ++k) I[k] = salt.ptr[k % salt.size];
    for (proven_size_t k = 0; k < p_len; ++k) I[s_len + k] = bmp.ptr[k % bmp.size];
    proven_byte_t A[64], B[128];
    for (proven_size_t done = 0; done < out_n;) {
        p12_hash_once(h, (proven_mem_view_t){ buf, total }, A);
        for (proven_u32 r = 1; r < iterations; ++r) p12_hash_once(h, (proven_mem_view_t){ A, u }, A);
        const proven_size_t take = out_n - done < u ? out_n - done : u;
        p12_copy(out + done, A, take);
        done += take;
        if (done >= out_n) break;
        for (proven_size_t k = 0; k < v; ++k) B[k] = A[k % u];
        for (proven_size_t j = 0; j < i_len; j += v) {   /* I_j = (I_j + B + 1) mod 2^(8v) */
            unsigned carry = 1;
            for (proven_size_t k = v; k-- > 0;) {
                const unsigned sum = (unsigned)I[j + k] + B[k] + carry;
                I[j + k] = (proven_byte_t)sum;
                carry = sum >> 8;
            }
        }
    }
    proven_mem_wipe((proven_mem_mut_t){ buf, total });
    proven_mem_wipe((proven_mem_mut_t){ A, sizeof A });
    proven_mem_wipe((proven_mem_mut_t){ B, sizeof B });
    a.free_fn(a.ctx, buf);
    return PROVEN_OK;
}

/* UTF-8 to BMPString (UTF-16BE), with the two zero bytes when `terminator`. `*out` is NULL for an
 * empty result; the caller wipes and frees it. */
static proven_err_t p12_bmp(proven_allocator_t a, proven_u8str_view_t s, bool terminator, proven_byte_t **out, proven_size_t *n) {
    *out = (void *)0;
    *n = 0;
    proven_size_t cap = 0;
    if (PROVEN_CKD_MUL(&cap, s.size, (proven_size_t)2) || PROVEN_CKD_ADD(&cap, cap, (proven_size_t)2)) return PROVEN_ERR_OVERFLOW;
    if (!s.size && !terminator) return PROVEN_OK;
    proven_result_mem_mut_t m = a.alloc_fn(a.ctx, cap, 1);
    if (m.err != PROVEN_OK) return PROVEN_ERR_NOMEM;
    proven_byte_t *b = m.value.ptr;
    proven_size_t at = 0;
    for (proven_size_t pos = 0; pos < s.size;) {
        const proven_utf8_char_t c = proven_utf8_decode_next(s, pos);
        if (c.err != PROVEN_OK) {
            proven_mem_wipe((proven_mem_mut_t){ b, cap });
            a.free_fn(a.ctx, b);
            return PROVEN_ERR_INVALID_ARG;
        }
        pos += c.len;
        proven_u32 cp = c.cp;
        if (cp >= 0x10000u) {
            cp -= 0x10000u;
            const proven_u32 hi = 0xd800u + (cp >> 10), lo = 0xdc00u + (cp & 0x3ffu);
            b[at++] = (proven_byte_t)(hi >> 8);
            b[at++] = (proven_byte_t)hi;
            b[at++] = (proven_byte_t)(lo >> 8);
            b[at++] = (proven_byte_t)lo;
        } else {
            b[at++] = (proven_byte_t)(cp >> 8);
            b[at++] = (proven_byte_t)cp;
        }
    }
    if (terminator) {
        b[at++] = 0;
        b[at++] = 0;
    }
    *out = b;
    *n = at;
    return PROVEN_OK;
}

static void p12_free_secret(proven_allocator_t a, proven_byte_t *p, proven_size_t n) {
    if (!p) return;
    proven_mem_wipe((proven_mem_mut_t){ p, n });
    a.free_fn(a.ctx, p);
}

/* ---------------------------------------------------------------- PEM */

static proven_size_t p12_pem_size(proven_size_t label_len, proven_size_t der_len) {
    const proven_size_t b64 = proven_base64_encoded_size(der_len), lines = (b64 + 63) / 64;
    return (5 + 6 + label_len + 5 + 1) + b64 + lines + (5 + 4 + label_len + 5 + 1);
}

/* Appends one block; the Base64 goes through a 64-byte stack buffer, wiped at the end. */
static proven_err_t p12_pem_put(proven_u8str_t *s, const char *label, proven_size_t label_len, proven_mem_view_t der) {
    const proven_u8str_view_t dashes = { (const proven_byte_t *)"-----", 5 }, nl = { (const proven_byte_t *)"\n", 1 };
    const proven_u8str_view_t lab = { (const proven_byte_t *)label, label_len };
    proven_err_t e = proven_u8str_append(s, dashes);
    if (e == PROVEN_OK) e = proven_u8str_append(s, (proven_u8str_view_t){ (const proven_byte_t *)"BEGIN ", 6 });
    if (e == PROVEN_OK) e = proven_u8str_append(s, lab);
    if (e == PROVEN_OK) e = proven_u8str_append(s, dashes);
    if (e == PROVEN_OK) e = proven_u8str_append(s, nl);
    proven_byte_t line[64];
    for (proven_size_t at = 0; e == PROVEN_OK && at < der.size; at += 48) {
        const proven_size_t take = der.size - at < 48 ? der.size - at : 48;
        proven_size_t written = 0;
        e = proven_base64_encode((proven_mem_view_t){ der.ptr + at, take }, line, sizeof line, &written);
        if (e == PROVEN_OK) e = proven_u8str_append(s, (proven_u8str_view_t){ line, written });
        if (e == PROVEN_OK) e = proven_u8str_append(s, nl);
    }
    proven_mem_wipe((proven_mem_mut_t){ line, sizeof line });
    if (e == PROVEN_OK) e = proven_u8str_append(s, dashes);
    if (e == PROVEN_OK) e = proven_u8str_append(s, (proven_u8str_view_t){ (const proven_byte_t *)"END ", 4 });
    if (e == PROVEN_OK) e = proven_u8str_append(s, lab);
    if (e == PROVEN_OK) e = proven_u8str_append(s, dashes);
    if (e == PROVEN_OK) e = proven_u8str_append(s, nl);
    return e;
}

/* ---------------------------------------------------------------- reading */

typedef enum { P12_BAG_KEY = 1, P12_BAG_SHROUDED_KEY, P12_BAG_CERT } p12_bag_kind_t;

typedef struct {
    p12_bag_kind_t kind;
    proven_mem_view_t value;    /* PrivateKeyInfo (whole), EncryptedPrivateKeyInfo (content), or the certificate */
    proven_mem_view_t key_id;   /* localKeyID, or empty */
    proven_mem_view_t name;     /* friendlyName's BMPString content, or empty */
} p12_bag_t;

typedef struct {
    proven_allocator_t a;
    proven_u8str_view_t password;
    proven_u32 max_iterations;
    proven_u64 max_work, work;
    proven_size_t max_certs, n_certs, n_seen;
    bool has_mac;
    proven_pkcs12_why_t why;
    p12_bag_t *bags;
    proven_size_t n_bags;
    struct {
        proven_byte_t *p;
        proven_size_t n;
    } held[P12_MAX_HELD];
    proven_size_t n_held;
} p12_reader_t;

static proven_err_t p12_fail(p12_reader_t *r, proven_err_t e, proven_pkcs12_why_t why) {
    if (r->why == PROVEN_PKCS12_WHY_NONE) r->why = why;
    return e;
}
#define P12_NOT(r) p12_fail((r), PROVEN_ERR_INVALID_FORMAT, PROVEN_PKCS12_WHY_NOT_PKCS12)
#define P12_TRY(x)                               \
    do {                                         \
        const proven_err_t e_ = (x);             \
        if (e_ != PROVEN_OK) return e_;          \
    } while (0)

/* A buffer kept until the end of the read, then wiped and freed. */
static proven_err_t p12_hold(p12_reader_t *r, proven_size_t n, proven_byte_t **p) {
    if (r->n_held == P12_MAX_HELD) return p12_fail(r, PROVEN_ERR_LIMIT, PROVEN_PKCS12_WHY_LIMIT);
    proven_result_mem_mut_t m = r->a.alloc_fn(r->a.ctx, n ? n : 1, 1);
    if (m.err != PROVEN_OK) return PROVEN_ERR_NOMEM;
    r->held[r->n_held].p = m.value.ptr;
    r->held[r->n_held].n = n ? n : 1;
    ++r->n_held;
    *p = m.value.ptr;
    return PROVEN_OK;
}

static proven_err_t p12_expect(p12_reader_t *r, proven_mem_view_t *in, proven_u8 tag, proven_mem_view_t *content) {
    return proven_der_expect(in, tag, content) == PROVEN_OK ? PROVEN_OK : P12_NOT(r);
}

/* BER (or DER) in, a held DER copy out. */
static proven_err_t p12_to_der(p12_reader_t *r, proven_mem_view_t ber, proven_mem_view_t *der) {
    proven_size_t n = 0;
    proven_err_t e = proven_der_from_ber(ber, (proven_mem_mut_t){ (void *)0, 0 }, &n);
    if (e != PROVEN_ERR_OUT_OF_BOUNDS && e != PROVEN_OK) return P12_NOT(r);
    if (n == 0) return P12_NOT(r);
    proven_byte_t *p = (void *)0;
    P12_TRY(p12_hold(r, n, &p));
    if (proven_der_from_ber(ber, (proven_mem_mut_t){ p, n }, &n) != PROVEN_OK) return P12_NOT(r);
    *der = (proven_mem_view_t){ p, n };
    return PROVEN_OK;
}

/* One derivation of `v` iterations is about to run: within the caps, or LIMIT before any work. */
static proven_err_t p12_count(p12_reader_t *r, proven_u64 v) {
    if (v > r->max_iterations || v > r->max_work - r->work) return p12_fail(r, PROVEN_ERR_LIMIT, PROVEN_PKCS12_WHY_LIMIT);
    r->work += v;
    return PROVEN_OK;
}

static proven_err_t p12_mac(p12_reader_t *r, proven_mem_view_t mac_data, proven_mem_view_t auth_safe) {
    proven_mem_view_t in = mac_data, digest_info, salt, alg, digest, oid;
    P12_TRY(p12_expect(r, &in, PROVEN_DER_SEQUENCE, &digest_info));
    P12_TRY(p12_expect(r, &in, PROVEN_DER_OCTET_STRING, &salt));
    proven_mem_view_t di = digest_info;
    P12_TRY(p12_expect(r, &di, PROVEN_DER_SEQUENCE, &alg));
    P12_TRY(p12_expect(r, &di, PROVEN_DER_OCTET_STRING, &digest));
    if (di.size) return P12_NOT(r);
    P12_TRY(p12_expect(r, &alg, PROVEN_DER_OID, &oid));
    p12_hash_t h;
    if (proven_der_oid_is(oid, OV(oid_sha256))) h = P12_SHA256;
    else if (proven_der_oid_is(oid, OV(oid_sha1))) h = P12_SHA1;
    else if (proven_der_oid_is(oid, OV(oid_sha384))) h = P12_SHA384;
    else if (proven_der_oid_is(oid, OV(oid_sha512))) h = P12_SHA512;
    else if (proven_der_oid_is(oid, OV(oid_pbmac1))) return p12_fail(r, PROVEN_ERR_UNSUPPORTED, PROVEN_PKCS12_WHY_PBMAC1);
    else return p12_fail(r, PROVEN_ERR_UNSUPPORTED, PROVEN_PKCS12_WHY_ALGORITHM);
    const proven_size_t u = p12_u(h);
    if (digest.size != u || salt.size == 0 || salt.size > P12_MAX_SALT) return P12_NOT(r);
    proven_u64 iterations = 1;   /* DEFAULT 1 */
    if (in.size && (proven_der_read_u64(&in, &iterations) != PROVEN_OK || iterations == 0 || in.size)) return P12_NOT(r);
    P12_TRY(p12_count(r, iterations));
    /* The password with its terminator; an empty one also as no bytes at all. */
    for (int form = 0; form < 2; ++form) {
        if (form == 1) {
            if (r->password.size) break;
            P12_TRY(p12_count(r, iterations));   /* it runs again */
        }
        proven_byte_t *bmp = (void *)0;
        proven_size_t bn = 0;
        if (form == 0) {
            const proven_err_t e = p12_bmp(r->a, r->password, true, &bmp, &bn);
            if (e != PROVEN_OK) return e == PROVEN_ERR_INVALID_ARG ? p12_fail(r, e, PROVEN_PKCS12_WHY_NONE) : e;
        }
        proven_byte_t key[64], mac[PROVEN_HMAC_MAX_SIZE];
        proven_err_t e = p12_kdf(r->a, h, 3, (proven_mem_view_t){ bmp, bn }, salt, (proven_u32)iterations, key, u);
        p12_free_secret(r->a, bmp, bn);
        if (e == PROVEN_OK) e = proven_hmac(p12_hmac(h), (proven_mem_view_t){ key, u }, auth_safe, mac);
        proven_mem_wipe((proven_mem_mut_t){ key, sizeof key });
        if (e != PROVEN_OK) return e == PROVEN_ERR_NOMEM ? e : P12_NOT(r);
        const bool ok = proven_mem_equal_ct((proven_mem_view_t){ mac, u }, digest);
        proven_mem_wipe((proven_mem_mut_t){ mac, sizeof mac });
        if (ok) return PROVEN_OK;
    }
    return p12_fail(r, PROVEN_ERR_UNTRUSTED, PROVEN_PKCS12_WHY_WRONG_PASSWORD);
}

/* An AlgorithmIdentifier's content (the OID and its parameters) and the sealed bytes: the plain
 * bytes, held. */
static proven_err_t p12_decrypt(p12_reader_t *r, proven_mem_view_t alg, proven_mem_view_t sealed, proven_mem_view_t *plain) {
    proven_mem_view_t oid, params, kdf, scheme, kdf_oid, kp, cipher, iv;
    P12_TRY(p12_expect(r, &alg, PROVEN_DER_OID, &oid));
    if (p12_oid_has_prefix(oid, OV(oid_pkcs12_pbe))) return p12_fail(r, PROVEN_ERR_UNSUPPORTED, PROVEN_PKCS12_WHY_OLD_PBE);
    if (!proven_der_oid_is(oid, OV(oid_pbes2))) {
        if (p12_oid_has_prefix(oid, OV(oid_pkcs5))) return p12_fail(r, PROVEN_ERR_UNSUPPORTED, PROVEN_PKCS12_WHY_OLD_PBE);
        return p12_fail(r, PROVEN_ERR_UNSUPPORTED, PROVEN_PKCS12_WHY_ALGORITHM);
    }
    P12_TRY(p12_expect(r, &alg, PROVEN_DER_SEQUENCE, &params));
    P12_TRY(p12_expect(r, &params, PROVEN_DER_SEQUENCE, &kdf));
    P12_TRY(p12_expect(r, &params, PROVEN_DER_SEQUENCE, &scheme));
    if (params.size) return P12_NOT(r);
    P12_TRY(p12_expect(r, &kdf, PROVEN_DER_OID, &kdf_oid));
    if (!proven_der_oid_is(kdf_oid, OV(oid_pbkdf2))) return p12_fail(r, PROVEN_ERR_UNSUPPORTED, PROVEN_PKCS12_WHY_ALGORITHM);
    P12_TRY(p12_expect(r, &kdf, PROVEN_DER_SEQUENCE, &kp));
    if (kdf.size) return P12_NOT(r);
    proven_der_item_t item;
    if (proven_der_read(&kp, &item) != PROVEN_OK) return P12_NOT(r);
    if (item.tag != PROVEN_DER_OCTET_STRING) return p12_fail(r, PROVEN_ERR_UNSUPPORTED, PROVEN_PKCS12_WHY_ALGORITHM);   /* otherSource */
    const proven_mem_view_t salt = item.content;
    if (salt.size == 0 || salt.size > P12_MAX_SALT) return P12_NOT(r);
    /* The iteration count is read now, counted after the rest is known good. */
    proven_u64 iter64 = 0;
    if (proven_der_read_u64(&kp, &iter64) != PROVEN_OK || iter64 == 0) return P12_NOT(r);
    proven_u64 key_len = 0;
    proven_hmac_hash_t prf = PROVEN_HMAC_SHA1;   /* DEFAULT algid-hmacWithSHA1 */
    if (kp.size && kp.ptr[0] == PROVEN_DER_INTEGER) {
        if (proven_der_read_u64(&kp, &key_len) != PROVEN_OK || key_len == 0) return P12_NOT(r);
    }
    if (kp.size) {
        proven_mem_view_t prf_alg, prf_oid;
        P12_TRY(p12_expect(r, &kp, PROVEN_DER_SEQUENCE, &prf_alg));
        P12_TRY(p12_expect(r, &prf_alg, PROVEN_DER_OID, &prf_oid));
        if (proven_der_oid_is(prf_oid, OV(oid_hmac_sha256))) prf = PROVEN_HMAC_SHA256;
        else if (proven_der_oid_is(prf_oid, OV(oid_hmac_sha1))) prf = PROVEN_HMAC_SHA1;
        else if (proven_der_oid_is(prf_oid, OV(oid_hmac_sha384))) prf = PROVEN_HMAC_SHA384;
        else if (proven_der_oid_is(prf_oid, OV(oid_hmac_sha512))) prf = PROVEN_HMAC_SHA512;
        else return p12_fail(r, PROVEN_ERR_UNSUPPORTED, PROVEN_PKCS12_WHY_ALGORITHM);
        if (kp.size) return P12_NOT(r);
    }
    P12_TRY(p12_expect(r, &scheme, PROVEN_DER_OID, &cipher));
    proven_size_t key_n = proven_der_oid_is(cipher, OV(oid_aes256_cbc))   ? 32
                          : proven_der_oid_is(cipher, OV(oid_aes192_cbc)) ? 24
                          : proven_der_oid_is(cipher, OV(oid_aes128_cbc)) ? 16
                                                                          : 0;
    if (!key_n) return p12_fail(r, PROVEN_ERR_UNSUPPORTED, PROVEN_PKCS12_WHY_ALGORITHM);
    P12_TRY(p12_expect(r, &scheme, PROVEN_DER_OCTET_STRING, &iv));
    if (scheme.size || iv.size != 16 || (key_len && key_len != key_n) || sealed.size == 0 || sealed.size % 16) return P12_NOT(r);
    P12_TRY(p12_count(r, iter64));

    proven_byte_t key[32], ivb[16];
    p12_copy(ivb, iv.ptr, 16);
    proven_err_t e = proven_pbkdf2(prf, (proven_mem_view_t){ r->password.ptr, r->password.size }, salt, (proven_u32)iter64,
                                   (proven_mem_mut_t){ key, key_n });
    if (e != PROVEN_OK) {
        proven_mem_wipe((proven_mem_mut_t){ key, sizeof key });
        return e == PROVEN_ERR_NOMEM ? e : P12_NOT(r);
    }
    proven_byte_t *p = (void *)0;
    e = p12_hold(r, sealed.size, &p);
    if (e == PROVEN_OK) {
        p12_copy(p, sealed.ptr, sealed.size);
        e = proven_aes_cbc_decrypt((proven_mem_view_t){ key, key_n }, ivb, (proven_mem_mut_t){ p, sealed.size });
    }
    proven_mem_wipe((proven_mem_mut_t){ key, sizeof key });
    if (e != PROVEN_OK) return e == PROVEN_ERR_NOMEM || e == PROVEN_ERR_LIMIT ? e : P12_NOT(r);
    proven_size_t len = 0;
    if (proven_pkcs7_unpad((proven_mem_view_t){ p, sealed.size }, 16, &len) != PROVEN_OK) {
        /* With a MAC the password was right: the file is bad. Without one this is the only sign. */
        if (!r->has_mac) return p12_fail(r, PROVEN_ERR_UNTRUSTED, PROVEN_PKCS12_WHY_WRONG_PASSWORD);
        return P12_NOT(r);
    }
    *plain = (proven_mem_view_t){ p, len };
    return PROVEN_OK;
}

static proven_err_t p12_attributes(p12_reader_t *r, proven_mem_view_t attrs, p12_bag_t *bag) {
    while (attrs.size) {
        proven_mem_view_t attr, oid, values;
        P12_TRY(p12_expect(r, &attrs, PROVEN_DER_SEQUENCE, &attr));
        P12_TRY(p12_expect(r, &attr, PROVEN_DER_OID, &oid));
        P12_TRY(p12_expect(r, &attr, PROVEN_DER_SET, &values));
        if (proven_der_oid_is(oid, OV(oid_local_key_id))) {
            P12_TRY(p12_expect(r, &values, PROVEN_DER_OCTET_STRING, &bag->key_id));
        } else if (proven_der_oid_is(oid, OV(oid_friendly_name))) {
            P12_TRY(p12_expect(r, &values, P12_BMP_STRING, &bag->name));
            if (bag->name.size % 2) return P12_NOT(r);
        }
    }
    return PROVEN_OK;
}

static bool p12_one_sequence(proven_mem_view_t v) {
    proven_der_item_t item;
    return proven_der_read(&v, &item) == PROVEN_OK && item.tag == PROVEN_DER_SEQUENCE && v.size == 0;
}

static proven_err_t p12_bags(p12_reader_t *r, proven_mem_view_t der) {
    proven_mem_view_t in = der, bags;
    P12_TRY(p12_expect(r, &in, PROVEN_DER_SEQUENCE, &bags));
    if (in.size) return P12_NOT(r);
    while (bags.size) {
        proven_mem_view_t bag, oid, value, attrs = { 0 };
        P12_TRY(p12_expect(r, &bags, PROVEN_DER_SEQUENCE, &bag));
        if (++r->n_seen > P12_MAX_BAGS) return p12_fail(r, PROVEN_ERR_LIMIT, PROVEN_PKCS12_WHY_LIMIT);
        P12_TRY(p12_expect(r, &bag, PROVEN_DER_OID, &oid));
        P12_TRY(p12_expect(r, &bag, PROVEN_DER_CONTEXT(0), &value));
        if (bag.size) P12_TRY(p12_expect(r, &bag, PROVEN_DER_SET, &attrs));
        if (bag.size) return P12_NOT(r);
        p12_bag_t b = { 0 };
        if (proven_der_oid_is(oid, OV(oid_key_bag)) || proven_der_oid_is(oid, OV(oid_shrouded_key_bag))) {
            const bool shrouded = proven_der_oid_is(oid, OV(oid_shrouded_key_bag));
            proven_der_item_t item;
            if (proven_der_read(&value, &item) != PROVEN_OK || item.tag != PROVEN_DER_SEQUENCE || value.size) return P12_NOT(r);
            b.kind = shrouded ? P12_BAG_SHROUDED_KEY : P12_BAG_KEY;
            b.value = shrouded ? item.content : item.whole;
        } else if (proven_der_oid_is(oid, OV(oid_cert_bag))) {
            proven_mem_view_t cb, type, wrapped, cert;
            P12_TRY(p12_expect(r, &value, PROVEN_DER_SEQUENCE, &cb));
            P12_TRY(p12_expect(r, &cb, PROVEN_DER_OID, &type));
            if (!proven_der_oid_is(type, OV(oid_x509))) continue;   /* SDSI: passed over */
            P12_TRY(p12_expect(r, &cb, PROVEN_DER_CONTEXT(0), &wrapped));
            P12_TRY(p12_expect(r, &wrapped, PROVEN_DER_OCTET_STRING, &cert));
            if (!p12_one_sequence(cert)) return P12_NOT(r);
            if (++r->n_certs > r->max_certs) return p12_fail(r, PROVEN_ERR_LIMIT, PROVEN_PKCS12_WHY_LIMIT);
            b.kind = P12_BAG_CERT;
            b.value = cert;
        } else {
            continue;   /* secret, CRL and nested safe-contents bags: passed over */
        }
        P12_TRY(p12_attributes(r, attrs, &b));
        r->bags[r->n_bags++] = b;
    }
    return PROVEN_OK;
}

/* An [0] IMPLICIT OCTET STRING: primitive, or (BER kept constructed under a context tag) pieces. */
static proven_err_t p12_encrypted_content(p12_reader_t *r, proven_mem_view_t *eci, proven_mem_view_t *sealed) {
    proven_der_item_t item;
    if (proven_der_read(eci, &item) != PROVEN_OK || eci->size) return P12_NOT(r);
    if (item.tag == PROVEN_DER_CONTEXT_PRIMITIVE(0)) {
        *sealed = item.content;
        return PROVEN_OK;
    }
    if (item.tag != PROVEN_DER_CONTEXT(0)) return P12_NOT(r);
    proven_size_t total = 0;
    for (proven_mem_view_t in = item.content; in.size;) {
        proven_mem_view_t piece;
        P12_TRY(p12_expect(r, &in, PROVEN_DER_OCTET_STRING, &piece));
        total += piece.size;
    }
    proven_byte_t *p = (void *)0;
    P12_TRY(p12_hold(r, total, &p));
    proven_size_t at = 0;
    for (proven_mem_view_t in = item.content; in.size;) {
        proven_mem_view_t piece;
        P12_TRY(p12_expect(r, &in, PROVEN_DER_OCTET_STRING, &piece));
        p12_copy(p + at, piece.ptr, piece.size);
        at += piece.size;
    }
    *sealed = (proven_mem_view_t){ p, total };
    return PROVEN_OK;
}

static proven_err_t p12_read_all(p12_reader_t *r, proven_mem_view_t file, proven_u8str_view_t alias, bool allow_no_mac,
                                 proven_pkcs12_t *out) {
    proven_mem_view_t der, in, pfx, info, oid, wrapped, auth_safe;
    P12_TRY(p12_to_der(r, file, &der));
    in = der;
    P12_TRY(p12_expect(r, &in, PROVEN_DER_SEQUENCE, &pfx));
    if (in.size) return P12_NOT(r);
    proven_u64 version = 0;
    if (proven_der_read_u64(&pfx, &version) != PROVEN_OK || version != 3) return P12_NOT(r);
    P12_TRY(p12_expect(r, &pfx, PROVEN_DER_SEQUENCE, &info));
    P12_TRY(p12_expect(r, &info, PROVEN_DER_OID, &oid));
    if (proven_der_oid_is(oid, OV(oid_signed_data))) return p12_fail(r, PROVEN_ERR_UNSUPPORTED, PROVEN_PKCS12_WHY_PUBLIC_KEY_PROTECTED);
    if (!proven_der_oid_is(oid, OV(oid_data))) return P12_NOT(r);
    P12_TRY(p12_expect(r, &info, PROVEN_DER_CONTEXT(0), &wrapped));
    P12_TRY(p12_expect(r, &wrapped, PROVEN_DER_OCTET_STRING, &auth_safe));
    if (wrapped.size || info.size) return P12_NOT(r);
    if (pfx.size) {
        proven_mem_view_t mac_data;
        P12_TRY(p12_expect(r, &pfx, PROVEN_DER_SEQUENCE, &mac_data));
        if (pfx.size) return P12_NOT(r);
        P12_TRY(p12_mac(r, mac_data, auth_safe));
        r->has_mac = true;
    } else if (!allow_no_mac) {
        return p12_fail(r, PROVEN_ERR_UNSUPPORTED, PROVEN_PKCS12_WHY_NO_MAC);
    }

    proven_mem_view_t safe, infos;
    P12_TRY(p12_to_der(r, auth_safe, &safe));
    P12_TRY(p12_expect(r, &safe, PROVEN_DER_SEQUENCE, &infos));
    for (proven_size_t n_infos = 0; infos.size; ++n_infos) {
        if (n_infos == P12_MAX_INFOS) return p12_fail(r, PROVEN_ERR_LIMIT, PROVEN_PKCS12_WHY_LIMIT);
        proven_mem_view_t ci, ct, content, sc;
        P12_TRY(p12_expect(r, &infos, PROVEN_DER_SEQUENCE, &ci));
        P12_TRY(p12_expect(r, &ci, PROVEN_DER_OID, &ct));
        P12_TRY(p12_expect(r, &ci, PROVEN_DER_CONTEXT(0), &content));
        if (ci.size) return P12_NOT(r);
        if (proven_der_oid_is(ct, OV(oid_data))) {
            proven_mem_view_t octets;
            P12_TRY(p12_expect(r, &content, PROVEN_DER_OCTET_STRING, &octets));
            if (content.size) return P12_NOT(r);
            P12_TRY(p12_to_der(r, octets, &sc));
        } else if (proven_der_oid_is(ct, OV(oid_encrypted_data))) {
            proven_mem_view_t ed, eci, inner_type, alg, sealed, plain;
            P12_TRY(p12_expect(r, &content, PROVEN_DER_SEQUENCE, &ed));
            if (content.size) return P12_NOT(r);
            proven_u64 v = 0;
            if (proven_der_read_u64(&ed, &v) != PROVEN_OK) return P12_NOT(r);
            P12_TRY(p12_expect(r, &ed, PROVEN_DER_SEQUENCE, &eci));
            P12_TRY(p12_expect(r, &eci, PROVEN_DER_OID, &inner_type));
            P12_TRY(p12_expect(r, &eci, PROVEN_DER_SEQUENCE, &alg));
            P12_TRY(p12_encrypted_content(r, &eci, &sealed));
            P12_TRY(p12_decrypt(r, alg, sealed, &plain));
            P12_TRY(p12_to_der(r, plain, &sc));
        } else if (proven_der_oid_is(ct, OV(oid_enveloped_data))) {
            return p12_fail(r, PROVEN_ERR_UNSUPPORTED, PROVEN_PKCS12_WHY_PUBLIC_KEY_PROTECTED);
        } else {
            return P12_NOT(r);
        }
        P12_TRY(p12_bags(r, sc));
    }

    /* The key. */
    proven_byte_t *alias_bmp = (void *)0;
    proven_size_t alias_n = 0;
    if (alias.size) {
        const proven_err_t e = p12_bmp(r->a, alias, false, &alias_bmp, &alias_n);
        if (e != PROVEN_OK) return e == PROVEN_ERR_INVALID_ARG ? p12_fail(r, e, PROVEN_PKCS12_WHY_NONE) : e;
    }
    const p12_bag_t *key = (void *)0;
    proven_size_t n_keys = 0, n_named = 0;
    for (proven_size_t i = 0; i < r->n_bags; ++i) {
        const p12_bag_t *b = &r->bags[i];
        if (b->kind == P12_BAG_CERT) continue;
        ++n_keys;
        if (alias.size && !p12_same(b->name, (proven_mem_view_t){ alias_bmp, alias_n })) continue;
        ++n_named;
        if (!key) key = b;
    }
    p12_free_secret(r->a, alias_bmp, alias_n);
    if (n_keys == 0) return p12_fail(r, PROVEN_ERR_INVALID_FORMAT, PROVEN_PKCS12_WHY_NO_KEY);
    if (n_named == 0) return p12_fail(r, PROVEN_ERR_NOT_FOUND, PROVEN_PKCS12_WHY_ALIAS_NOT_FOUND);
    if (n_named > 1) return p12_fail(r, PROVEN_ERR_UNSUPPORTED, PROVEN_PKCS12_WHY_SEVERAL_KEYS);
    if (r->n_certs == 0) return p12_fail(r, PROVEN_ERR_INVALID_FORMAT, PROVEN_PKCS12_WHY_NO_CERT);
    proven_mem_view_t key_der = key->value;
    if (key->kind == P12_BAG_SHROUDED_KEY) {
        proven_mem_view_t epki = key->value, alg, sealed;
        P12_TRY(p12_expect(r, &epki, PROVEN_DER_SEQUENCE, &alg));
        P12_TRY(p12_expect(r, &epki, PROVEN_DER_OCTET_STRING, &sealed));
        if (epki.size) return P12_NOT(r);
        P12_TRY(p12_decrypt(r, alg, sealed, &key_der));
    }
    if (!p12_one_sequence(key_der)) return r->has_mac ? P12_NOT(r) : p12_fail(r, PROVEN_ERR_UNTRUSTED, PROVEN_PKCS12_WHY_WRONG_PASSWORD);

    /* The certificates: the key's own first. */
    proven_size_t own = r->n_bags;
    for (proven_size_t i = 0; i < r->n_bags && own == r->n_bags; ++i)
        if (r->bags[i].kind == P12_BAG_CERT && key->key_id.size && p12_same(r->bags[i].key_id, key->key_id)) own = i;
    out->key_cert_matched = own < r->n_bags;
    if (own == r->n_bags)
        for (proven_size_t i = 0; i < r->n_bags && own == r->n_bags; ++i)
            if (r->bags[i].kind == P12_BAG_CERT) own = i;
    proven_size_t cert_size = 0;
    for (proven_size_t i = 0; i < r->n_bags; ++i)
        if (r->bags[i].kind == P12_BAG_CERT && PROVEN_CKD_ADD(&cert_size, cert_size, p12_pem_size(11, r->bags[i].value.size)))
            return PROVEN_ERR_OVERFLOW;
    proven_result_u8str_t cs = proven_u8str_create(r->a, cert_size);
    if (cs.err != PROVEN_OK) return cs.err;
    out->cert_pem = cs.value;
    proven_result_u8str_t ks = proven_u8str_create(r->a, p12_pem_size(11, key_der.size));
    if (ks.err != PROVEN_OK) return ks.err;
    out->key_pem = ks.value;
    P12_TRY(p12_pem_put(&out->cert_pem, "CERTIFICATE", 11, r->bags[own].value));
    for (proven_size_t i = 0; i < r->n_bags; ++i)
        if (i != own && r->bags[i].kind == P12_BAG_CERT) P12_TRY(p12_pem_put(&out->cert_pem, "CERTIFICATE", 11, r->bags[i].value));
    P12_TRY(p12_pem_put(&out->key_pem, "PRIVATE KEY", 11, key_der));
    out->certs = r->n_certs;
    return PROVEN_OK;
}

void proven_pkcs12_destroy(proven_allocator_t alloc, proven_pkcs12_t *p) {
    if (!p) return;
    proven_buf_t *k = &p->key_pem.internal;
    if (k->ptr && k->cap) proven_mem_wipe((proven_mem_mut_t){ k->ptr, k->cap });
    proven_u8str_destroy(alloc, &p->key_pem);
    proven_u8str_destroy(alloc, &p->cert_pem);
    *p = (proven_pkcs12_t){ 0 };
}

proven_err_t proven_pkcs12_read(proven_allocator_t alloc, proven_mem_view_t file, proven_u8str_view_t password,
                                const proven_pkcs12_opts_t *opts, proven_pkcs12_t *out) {
    if (!out) return PROVEN_ERR_INVALID_ARG;
    *out = (proven_pkcs12_t){ 0 };
    if (!proven_alloc_is_valid(alloc) || (file.size && !file.ptr) || (password.size && !password.ptr) ||
        (opts && opts->alias.size && !opts->alias.ptr))
        return PROVEN_ERR_INVALID_ARG;
    if (proven_utf8_validate(password, (void *)0) != PROVEN_OK) return PROVEN_ERR_INVALID_ARG;
    proven_result_mem_mut_t m = alloc.alloc_fn(alloc.ctx, sizeof(p12_reader_t), _Alignof(p12_reader_t));
    if (m.err != PROVEN_OK) return PROVEN_ERR_NOMEM;
    p12_reader_t *r = (p12_reader_t *)(void *)m.value.ptr;
    *r = (p12_reader_t){ .a = alloc, .password = password };
    r->max_iterations = opts && opts->max_iterations ? opts->max_iterations : PROVEN_PKCS12_DEFAULT_MAX_ITERATIONS;
    r->max_work = opts && opts->max_work ? opts->max_work : PROVEN_PKCS12_DEFAULT_MAX_WORK;
    r->max_certs = opts && opts->max_certs ? opts->max_certs : PROVEN_PKCS12_DEFAULT_MAX_CERTS;
    proven_err_t e = PROVEN_OK;
    proven_result_mem_mut_t bm = alloc.alloc_fn(alloc.ctx, P12_MAX_BAGS * sizeof(p12_bag_t), _Alignof(p12_bag_t));
    if (bm.err != PROVEN_OK) e = PROVEN_ERR_NOMEM;
    else {
        r->bags = (p12_bag_t *)(void *)bm.value.ptr;
        e = p12_read_all(r, file, opts ? opts->alias : (proven_u8str_view_t){ 0 }, opts && opts->allow_no_mac, out);
        alloc.free_fn(alloc.ctx, r->bags);
    }
    for (proven_size_t i = 0; i < r->n_held; ++i) p12_free_secret(alloc, r->held[i].p, r->held[i].n);
    const proven_pkcs12_why_t why = r->why;
    proven_mem_wipe((proven_mem_mut_t){ (proven_byte_t *)r, sizeof *r });
    alloc.free_fn(alloc.ctx, r);
    if (e != PROVEN_OK) {
        proven_pkcs12_destroy(alloc, out);
        out->why = why != PROVEN_PKCS12_WHY_NONE ? why : (e == PROVEN_ERR_LIMIT ? PROVEN_PKCS12_WHY_LIMIT : PROVEN_PKCS12_WHY_NONE);
    }
    return e;
}

/* ---------------------------------------------------------------- writing */

typedef struct {
    proven_allocator_t a;
    proven_rng_t rng;
    proven_u8str_view_t password;
    proven_u32 iterations;
    proven_byte_t *bmp;          /* the password's BMP form, with its terminator */
    proven_size_t bmp_n;
} p12_writer_t;

static void p12_put_oid(proven_der_writer_t *w, proven_mem_view_t oid) { proven_der_put(w, PROVEN_DER_OID, oid); }

/* Writes the PBES2 AlgorithmIdentifier into `w` and seals `plain` into `sealed` (plain.size
 * rounded up to the next 16, padding included). */
static proven_err_t p12_seal(p12_writer_t *x, proven_der_writer_t *w, proven_mem_view_t plain, proven_byte_t *sealed, proven_size_t sealed_n) {
    proven_byte_t salt[P12_WRITE_SALT], iv[16], ivw[16], key[32];
    proven_rng_fill(x->rng, salt, sizeof salt);
    proven_rng_fill(x->rng, iv, sizeof iv);
    p12_copy(ivw, iv, 16);
    proven_der_begin(w, PROVEN_DER_SEQUENCE);
    p12_put_oid(w, OV(oid_pbes2));
    proven_der_begin(w, PROVEN_DER_SEQUENCE);
    proven_der_begin(w, PROVEN_DER_SEQUENCE);
    p12_put_oid(w, OV(oid_pbkdf2));
    proven_der_begin(w, PROVEN_DER_SEQUENCE);
    proven_der_put(w, PROVEN_DER_OCTET_STRING, (proven_mem_view_t){ salt, sizeof salt });
    proven_der_put_u64(w, x->iterations);
    proven_der_put_u64(w, 32);
    proven_der_begin(w, PROVEN_DER_SEQUENCE);
    p12_put_oid(w, OV(oid_hmac_sha256));
    proven_der_put(w, PROVEN_DER_NULL, (proven_mem_view_t){ 0 });
    proven_der_end(w);
    proven_der_end(w);
    proven_der_end(w);
    proven_der_begin(w, PROVEN_DER_SEQUENCE);
    p12_put_oid(w, OV(oid_aes256_cbc));
    proven_der_put(w, PROVEN_DER_OCTET_STRING, (proven_mem_view_t){ iv, sizeof iv });
    proven_der_end(w);
    proven_der_end(w);
    proven_der_end(w);
    proven_err_t e = proven_pbkdf2(PROVEN_HMAC_SHA256, (proven_mem_view_t){ x->password.ptr, x->password.size },
                                   (proven_mem_view_t){ salt, sizeof salt }, x->iterations, (proven_mem_mut_t){ key, sizeof key });
    if (e == PROVEN_OK) {
        p12_copy(sealed, plain.ptr, plain.size);
        const proven_byte_t pad = (proven_byte_t)(sealed_n - plain.size);
        for (proven_size_t i = plain.size; i < sealed_n; ++i) sealed[i] = pad;
        e = proven_aes_cbc_encrypt((proven_mem_view_t){ key, sizeof key }, ivw, (proven_mem_mut_t){ sealed, sealed_n });
    }
    proven_mem_wipe((proven_mem_mut_t){ key, sizeof key });
    return e;
}

static void p12_put_attributes(proven_der_writer_t *w, proven_mem_view_t name_bmp, proven_mem_view_t key_id) {
    proven_der_begin(w, PROVEN_DER_SET);
    if (name_bmp.size) {
        proven_der_begin(w, PROVEN_DER_SEQUENCE);
        p12_put_oid(w, OV(oid_friendly_name));
        proven_der_begin(w, PROVEN_DER_SET);
        proven_der_put(w, P12_BMP_STRING, name_bmp);
        proven_der_end(w);
        proven_der_end(w);
    }
    proven_der_begin(w, PROVEN_DER_SEQUENCE);
    p12_put_oid(w, OV(oid_local_key_id));
    proven_der_begin(w, PROVEN_DER_SET);
    proven_der_put(w, PROVEN_DER_OCTET_STRING, key_id);
    proven_der_end(w);
    proven_der_end(w);
    proven_der_end_set_of(w);
}

/* Buffers from `a`, wiped and freed at the end of the write. */
typedef struct {
    proven_byte_t *p[8];
    proven_size_t n[8];
    proven_size_t count;
} p12_list_t;

static bool p12_list_add(p12_list_t *l, proven_byte_t *p, proven_size_t n) {
    if (l->count == 8) return false;
    l->p[l->count] = p;
    l->n[l->count] = n;
    ++l->count;
    return true;
}

static proven_byte_t *p12_list_alloc(proven_allocator_t a, p12_list_t *l, proven_size_t n) {
    if (l->count == 8) return (void *)0;
    proven_result_mem_mut_t m = a.alloc_fn(a.ctx, n ? n : 1, 1);
    if (m.err != PROVEN_OK) return (void *)0;
    l->p[l->count] = m.value.ptr;
    l->n[l->count] = n ? n : 1;
    ++l->count;
    return m.value.ptr;
}

/* The PEM blocks of `label` in `text`, or `text` as one DER element, into `items`. */
static proven_err_t p12_input(proven_allocator_t a, p12_list_t *l, proven_mem_view_t text, const char *label, proven_size_t label_len,
                              proven_mem_view_t *items, proven_size_t max, proven_size_t *count, bool *other_label) {
    *count = 0;
    bool pem = false;
    for (proven_size_t i = 0; i + 11 <= text.size && !pem; ++i)
        pem = p12_same((proven_mem_view_t){ text.ptr + i, 11 }, (proven_mem_view_t){ (const proven_byte_t *)"-----BEGIN ", 11 });
    if (!pem) {
        if (!p12_one_sequence(text)) return PROVEN_ERR_INVALID_ARG;
        items[0] = text;
        *count = 1;
        return PROVEN_OK;
    }
    /* All blocks decode into one buffer the size of the text (Base64 only shrinks). */
    proven_byte_t *buf = p12_list_alloc(a, l, text.size);
    if (!buf) return PROVEN_ERR_NOMEM;
    proven_size_t pos = 0, used = 0;
    for (;;) {
        proven_u8str_view_t got;
        proven_size_t written = 0;
        const proven_err_t e = proven_pem_next(text, &pos, &got, (proven_mem_mut_t){ buf + used, text.size - used }, &written);
        if (e == PROVEN_ERR_NOT_FOUND) break;
        if (e != PROVEN_OK) return PROVEN_ERR_INVALID_ARG;
        if (!p12_same((proven_mem_view_t){ got.ptr, got.size }, (proven_mem_view_t){ (const proven_byte_t *)label, label_len })) {
            *other_label = true;
            continue;
        }
        if (*count == max) return PROVEN_ERR_INVALID_ARG;
        items[*count] = (proven_mem_view_t){ buf + used, written };
        if (!p12_one_sequence(items[*count])) return PROVEN_ERR_INVALID_ARG;
        ++*count;
        used += written;
    }
    return PROVEN_OK;
}

static proven_err_t p12_finish(proven_der_writer_t *w, proven_byte_t *buf, proven_mem_view_t *out) {
    proven_size_t n = 0;
    const proven_err_t e = proven_der_writer_finish(w, &n);
    if (e != PROVEN_OK) return e == PROVEN_ERR_OUT_OF_BOUNDS ? PROVEN_ERR_OVERFLOW : e;
    *out = (proven_mem_view_t){ buf, n };
    return PROVEN_OK;
}

static proven_err_t p12_write_all(p12_writer_t *x, p12_list_t *l, const proven_pkcs12_entry_t *entry, proven_buf_t *out) {
    proven_allocator_t a = x->a;
    proven_mem_view_t key[1], certs[PROVEN_PKCS12_DEFAULT_MAX_CERTS];
    proven_size_t n_key = 0, n_certs = 0;
    bool other = false;
    P12_TRY(p12_input(a, l, entry->key, "PRIVATE KEY", 11, key, 1, &n_key, &other));
    if (n_key != 1) return other ? PROVEN_ERR_UNSUPPORTED : PROVEN_ERR_INVALID_ARG;
    {   /* PKCS #8 begins with its version, an INTEGER */
        proven_der_item_t item;
        proven_mem_view_t v = key[0], c;
        if (proven_der_expect(&v, PROVEN_DER_SEQUENCE, &c) != PROVEN_OK || proven_der_read(&c, &item) != PROVEN_OK ||
            item.tag != PROVEN_DER_INTEGER)
            return PROVEN_ERR_INVALID_ARG;
    }
    other = false;
    P12_TRY(p12_input(a, l, entry->certs, "CERTIFICATE", 11, certs, PROVEN_PKCS12_DEFAULT_MAX_CERTS, &n_certs, &other));
    if (n_certs == 0) return PROVEN_ERR_INVALID_ARG;

    proven_byte_t key_id[PROVEN_SHA1_SIZE];
    proven_sha1(certs[0], key_id);
    const proven_mem_view_t kid = { key_id, sizeof key_id };
    proven_byte_t *name = (void *)0;
    proven_size_t name_n = 0;
    if (entry->alias.size) {
        P12_TRY(p12_bmp(a, entry->alias, false, &name, &name_n));
        if (!p12_list_add(l, name, name_n)) {
            p12_free_secret(a, name, name_n);
            return PROVEN_ERR_NOMEM;
        }
    }
    const proven_mem_view_t nm = { name, name_n };

    proven_size_t certs_total = 0;
    for (proven_size_t i = 0; i < n_certs; ++i) certs_total += certs[i].size;
    const proven_size_t cap = 2 * (key[0].size + certs_total) + 64 * n_certs + 4096;

    /* The key's SafeContents (in a Data). */
    const proven_size_t sealed_key_n = (key[0].size / 16 + 1) * 16;
    proven_byte_t *sealed_key = p12_list_alloc(a, l, sealed_key_n), *kbuf = p12_list_alloc(a, l, cap);
    if (!sealed_key || !kbuf) return PROVEN_ERR_NOMEM;
    proven_der_writer_t w;
    proven_der_writer_init(&w, (proven_mem_mut_t){ kbuf, cap });
    proven_der_begin(&w, PROVEN_DER_SEQUENCE);
    proven_der_begin(&w, PROVEN_DER_SEQUENCE);
    p12_put_oid(&w, OV(oid_shrouded_key_bag));
    proven_der_begin(&w, PROVEN_DER_CONTEXT(0));
    proven_der_begin(&w, PROVEN_DER_SEQUENCE);
    P12_TRY(p12_seal(x, &w, key[0], sealed_key, sealed_key_n));
    proven_der_put(&w, PROVEN_DER_OCTET_STRING, (proven_mem_view_t){ sealed_key, sealed_key_n });
    proven_der_end(&w);
    proven_der_end(&w);
    p12_put_attributes(&w, nm, kid);
    proven_der_end(&w);
    proven_der_end(&w);
    proven_mem_view_t key_contents;
    P12_TRY(p12_finish(&w, kbuf, &key_contents));

    /* The certificates' SafeContents, to be sealed. */
    proven_byte_t *cbuf = p12_list_alloc(a, l, cap);
    if (!cbuf) return PROVEN_ERR_NOMEM;
    proven_der_writer_init(&w, (proven_mem_mut_t){ cbuf, cap });
    proven_der_begin(&w, PROVEN_DER_SEQUENCE);
    for (proven_size_t i = 0; i < n_certs; ++i) {
        proven_der_begin(&w, PROVEN_DER_SEQUENCE);
        p12_put_oid(&w, OV(oid_cert_bag));
        proven_der_begin(&w, PROVEN_DER_CONTEXT(0));
        proven_der_begin(&w, PROVEN_DER_SEQUENCE);
        p12_put_oid(&w, OV(oid_x509));
        proven_der_begin(&w, PROVEN_DER_CONTEXT(0));
        proven_der_put(&w, PROVEN_DER_OCTET_STRING, certs[i]);
        proven_der_end(&w);
        proven_der_end(&w);
        proven_der_end(&w);
        if (i == 0) p12_put_attributes(&w, nm, kid);
        proven_der_end(&w);
    }
    proven_der_end(&w);
    proven_mem_view_t cert_contents;
    P12_TRY(p12_finish(&w, cbuf, &cert_contents));

    /* The AuthenticatedSafe: the key's Data, then the certificates' EncryptedData. */
    const proven_size_t sealed_certs_n = (cert_contents.size / 16 + 1) * 16;
    proven_byte_t *sealed_certs = p12_list_alloc(a, l, sealed_certs_n), *sbuf = p12_list_alloc(a, l, cap);
    if (!sealed_certs || !sbuf) return PROVEN_ERR_NOMEM;
    proven_der_writer_init(&w, (proven_mem_mut_t){ sbuf, cap });
    proven_der_begin(&w, PROVEN_DER_SEQUENCE);
    proven_der_begin(&w, PROVEN_DER_SEQUENCE);
    p12_put_oid(&w, OV(oid_data));
    proven_der_begin(&w, PROVEN_DER_CONTEXT(0));
    proven_der_put(&w, PROVEN_DER_OCTET_STRING, key_contents);
    proven_der_end(&w);
    proven_der_end(&w);
    proven_der_begin(&w, PROVEN_DER_SEQUENCE);
    p12_put_oid(&w, OV(oid_encrypted_data));
    proven_der_begin(&w, PROVEN_DER_CONTEXT(0));
    proven_der_begin(&w, PROVEN_DER_SEQUENCE);
    proven_der_put_u64(&w, 0);
    proven_der_begin(&w, PROVEN_DER_SEQUENCE);
    p12_put_oid(&w, OV(oid_data));
    P12_TRY(p12_seal(x, &w, cert_contents, sealed_certs, sealed_certs_n));
    proven_der_put(&w, PROVEN_DER_CONTEXT_PRIMITIVE(0), (proven_mem_view_t){ sealed_certs, sealed_certs_n });
    proven_der_end(&w);
    proven_der_end(&w);
    proven_der_end(&w);
    proven_der_end(&w);
    proven_der_end(&w);
    proven_mem_view_t auth_safe;
    P12_TRY(p12_finish(&w, sbuf, &auth_safe));

    /* The MAC over it. */
    proven_byte_t mac_salt[P12_WRITE_SALT], mac_key[32], mac[PROVEN_HMAC_MAX_SIZE];
    proven_rng_fill(x->rng, mac_salt, sizeof mac_salt);
    proven_err_t e = p12_kdf(a, P12_SHA256, 3, (proven_mem_view_t){ x->bmp, x->bmp_n }, (proven_mem_view_t){ mac_salt, sizeof mac_salt },
                             x->iterations, mac_key, sizeof mac_key);
    if (e == PROVEN_OK) e = proven_hmac(PROVEN_HMAC_SHA256, (proven_mem_view_t){ mac_key, sizeof mac_key }, auth_safe, mac);
    proven_mem_wipe((proven_mem_mut_t){ mac_key, sizeof mac_key });
    if (e != PROVEN_OK) return e;

    const proven_size_t pcap = auth_safe.size + 256;
    proven_result_buf_t ob = proven_buf_create(a, pcap);
    if (ob.err != PROVEN_OK) return ob.err;
    proven_der_writer_init(&w, (proven_mem_mut_t){ ob.value.ptr, pcap });
    proven_der_begin(&w, PROVEN_DER_SEQUENCE);
    proven_der_put_u64(&w, 3);
    proven_der_begin(&w, PROVEN_DER_SEQUENCE);
    p12_put_oid(&w, OV(oid_data));
    proven_der_begin(&w, PROVEN_DER_CONTEXT(0));
    proven_der_put(&w, PROVEN_DER_OCTET_STRING, auth_safe);
    proven_der_end(&w);
    proven_der_end(&w);
    proven_der_begin(&w, PROVEN_DER_SEQUENCE);
    proven_der_begin(&w, PROVEN_DER_SEQUENCE);
    proven_der_begin(&w, PROVEN_DER_SEQUENCE);
    p12_put_oid(&w, OV(oid_sha256));
    proven_der_put(&w, PROVEN_DER_NULL, (proven_mem_view_t){ 0 });
    proven_der_end(&w);
    proven_der_put(&w, PROVEN_DER_OCTET_STRING, (proven_mem_view_t){ mac, 32 });
    proven_der_end(&w);
    proven_der_put(&w, PROVEN_DER_OCTET_STRING, (proven_mem_view_t){ mac_salt, sizeof mac_salt });
    proven_der_put_u64(&w, x->iterations);
    proven_der_end(&w);
    proven_der_end(&w);
    proven_mem_view_t done;
    e = p12_finish(&w, ob.value.ptr, &done);
    if (e != PROVEN_OK) {
        proven_buf_destroy(a, &ob.value);
        return e;
    }
    ob.value.len = done.size;
    *out = ob.value;
    return PROVEN_OK;
}

proven_err_t proven_pkcs12_write(proven_allocator_t alloc, const proven_pkcs12_entry_t *entry, proven_u8str_view_t password,
                                 proven_rng_t rng, proven_buf_t *out) {
    if (!out) return PROVEN_ERR_INVALID_ARG;
    *out = (proven_buf_t){ 0 };
    if (!entry || !proven_alloc_is_valid(alloc) || !proven_rng_is_valid(rng) || password.size == 0 || !password.ptr ||
        (entry->key.size && !entry->key.ptr) || (entry->certs.size && !entry->certs.ptr) ||
        (entry->alias.size && !entry->alias.ptr) || entry->iterations > PROVEN_PKCS12_DEFAULT_MAX_ITERATIONS)
        return PROVEN_ERR_INVALID_ARG;
    if (proven_utf8_validate(password, (void *)0) != PROVEN_OK || proven_utf8_validate(entry->alias, (void *)0) != PROVEN_OK)
        return PROVEN_ERR_INVALID_ARG;
    p12_writer_t x = { .a = alloc, .rng = rng, .password = password,
                       .iterations = entry->iterations ? entry->iterations : P12_WRITE_ITERATIONS };
    proven_err_t e = p12_bmp(alloc, password, true, &x.bmp, &x.bmp_n);
    if (e != PROVEN_OK) return e;
    p12_list_t l = { 0 };
    e = p12_write_all(&x, &l, entry, out);
    for (proven_size_t i = 0; i < l.count; ++i) p12_free_secret(alloc, l.p[i], l.n[i]);
    p12_free_secret(alloc, x.bmp, x.bmp_n);
    return e;
}
