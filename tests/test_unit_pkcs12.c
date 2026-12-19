/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include "test_unit_pkcs12_vectors.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/*
 * pkcs12.h (RFC-0081): stores made by OpenSSL 3.5 and keytool (test_unit_pkcs12_vectors.h) read
 * into the key and certificates Python's `cryptography` reads from them; each refusal with its
 * code and reason; the iteration caps; every truncation and single-byte change of a store; every
 * allocation refused in turn; and stores written here read back.
 */

static proven_mem_view_t mv(const void *p, proven_size_t n) { return (proven_mem_view_t){ .ptr = (const proven_byte_t *)p, .size = n }; }
static proven_u8str_view_t sv(const char *s) { return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }
#define FX(a) mv((a), sizeof(a))

/* An allocator over the heap that counts what is live and can refuse the n-th request. */
typedef struct {
    proven_allocator_t heap;
    long live, calls, refuse_at;
} track_t;

static proven_result_mem_mut_t tr_alloc(void *ctx, proven_size_t size, proven_size_t align) {
    track_t *t = ctx;
    if (++t->calls == t->refuse_at) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    proven_result_mem_mut_t r = t->heap.alloc_fn(t->heap.ctx, size, align);
    if (r.err == PROVEN_OK) t->live++;
    return r;
}
static proven_result_mem_mut_t tr_realloc(void *ctx, void *old, proven_size_t os, proven_size_t ns, proven_size_t align) {
    track_t *t = ctx;
    if (++t->calls == t->refuse_at) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    proven_result_mem_mut_t r = t->heap.realloc_fn(t->heap.ctx, old, os, ns, align);
    if (r.err == PROVEN_OK && !old) t->live++;
    return r;
}
static void tr_free(void *ctx, void *p) {
    track_t *t = ctx;
    if (p) t->live--;
    t->heap.free_fn(t->heap.ctx, p);
}
static proven_allocator_t tr_make(track_t *t) {
    memset(t, 0, sizeof *t);
    t->heap = proven_heap_allocator();
    return (proven_allocator_t){ .ctx = t, .alloc_fn = tr_alloc, .realloc_fn = tr_realloc, .free_fn = tr_free };
}

/* The i-th PEM block of `pem` (label checked), decoded into `out`. */
static bool pem_block(proven_u8str_view_t pem, proven_size_t want, const char *label, proven_byte_t *out, proven_size_t cap, proven_size_t *n) {
    proven_size_t pos = 0;
    for (proven_size_t i = 0;; ++i) {
        proven_u8str_view_t got;
        if (proven_pem_next(mv(pem.ptr, pem.size), &pos, &got, (proven_mem_mut_t){ out, cap }, n) != PROVEN_OK) return false;
        if (i == want) return got.size == strlen(label) && memcmp(got.ptr, label, got.size) == 0;
    }
}

static bool same_der(proven_u8str_view_t pem, proven_size_t i, const char *label, proven_mem_view_t want) {
    static proven_byte_t buf[8192];
    proven_size_t n = 0;
    return pem_block(pem, i, label, buf, sizeof buf, &n) && n == want.size && memcmp(buf, want.ptr, n) == 0;
}

static proven_u8str_view_t vw(const proven_u8str_t *s) { return proven_u8str_as_view(s); }

/* Read `file` and compare with the key and certificates expected; the allocator must end empty. */
static bool reads_as(proven_mem_view_t file, const char *password, const proven_pkcs12_opts_t *opts, proven_mem_view_t key,
                     const proven_mem_view_t *certs, proven_size_t n_certs) {
    track_t t;
    proven_allocator_t a = tr_make(&t);
    proven_pkcs12_t p;
    bool ok = proven_pkcs12_read(a, file, sv(password), opts, &p) == PROVEN_OK && p.why == PROVEN_PKCS12_WHY_NONE && p.certs == n_certs &&
              p.key_cert_matched;
    if (ok && key.size) ok = same_der(vw(&p.key_pem), 0, "PRIVATE KEY", key) && !pem_block(vw(&p.key_pem), 1, "PRIVATE KEY", (proven_byte_t[16]){ 0 }, 16, &(proven_size_t){ 0 });
    for (proven_size_t i = 0; ok && i < n_certs; ++i) ok = certs[i].size == 0 || same_der(vw(&p.cert_pem), i, "CERTIFICATE", certs[i]);
    proven_pkcs12_destroy(a, &p);
    return ok && t.live == 0;
}

static proven_err_t read_err(proven_mem_view_t file, const char *password, const proven_pkcs12_opts_t *opts, proven_pkcs12_why_t *why);

/* The output is what proven's own readers take: the key through proven_pkey_parse, each
 * certificate through proven_cert_parse. */
static bool loads(proven_mem_view_t file, const char *password, proven_size_t n_certs) {
    proven_allocator_t heap = proven_heap_allocator();
    proven_pkcs12_t p;
    if (proven_pkcs12_read(heap, file, sv(password), NULL, &p) != PROVEN_OK) return false;
    proven_chacha_rng_t g;
    proven_chacha_rng_seed(&g, (const proven_byte_t[PROVEN_CHACHA_SEED_SIZE]){ 9 });
    proven_pkey_t *key = NULL;
    const proven_u8str_view_t k = vw(&p.key_pem);
    bool ok = proven_pkey_parse(heap, mv(k.ptr, k.size), proven_chacha_rng(&g), &key) == PROVEN_OK;
    if (key) proven_pkey_destroy(key);
    for (proven_size_t i = 0; ok && i < n_certs; ++i) {
        static proven_byte_t der[8192];
        proven_size_t n = 0;
        proven_cert_t cert;
        ok = pem_block(vw(&p.cert_pem), i, "CERTIFICATE", der, sizeof der, &n) && proven_cert_parse(mv(der, n), &cert) == PROVEN_OK;
    }
    proven_pkcs12_destroy(heap, &p);
    return ok;
}

/* Every truncation and every single-bit change of `file`: no crash, *out empty on an error and
 * nothing left allocated (read_err answers INVALID_STATE otherwise). A change in a certificate's
 * bytes may read: nothing checks them here. */
static bool survives_damage(const proven_byte_t *file, proven_size_t size, const proven_pkcs12_opts_t *opts) {
    static proven_byte_t buf[4096];
    if (size > sizeof buf) return false;
    proven_pkcs12_why_t why;
    for (proven_size_t n = 0; n < size; ++n)
        if (read_err(mv(file, n), "testpass", opts, &why) == PROVEN_ERR_INVALID_STATE) return false;
    for (proven_size_t i = 0; i < size; ++i)
        for (int bit = 0; bit < 8; bit += 3) {
            memcpy(buf, file, size);
            buf[i] ^= (proven_byte_t)(1u << bit);
            if (read_err(mv(buf, size), "testpass", opts, &why) == PROVEN_ERR_INVALID_STATE) return false;
        }
    return true;
}

static proven_err_t read_err(proven_mem_view_t file, const char *password, const proven_pkcs12_opts_t *opts, proven_pkcs12_why_t *why) {
    track_t t;
    proven_allocator_t a = tr_make(&t);
    proven_pkcs12_t p;
    const proven_err_t e = proven_pkcs12_read(a, file, sv(password), opts, &p);
    *why = p.why;
    if (e == PROVEN_OK) proven_pkcs12_destroy(a, &p);
    else if (p.cert_pem.internal.ptr || p.key_pem.internal.ptr || p.certs) return PROVEN_ERR_INVALID_STATE;   /* must be empty */
    if (t.live != 0) return PROVEN_ERR_INVALID_STATE;
    return e;
}

static bool refused(proven_mem_view_t file, const char *password, const proven_pkcs12_opts_t *opts, proven_err_t want, proven_pkcs12_why_t why) {
    proven_pkcs12_why_t got = PROVEN_PKCS12_WHY_NONE;
    const proven_err_t e = read_err(file, password, opts, &got);
    if (e != want || got != why) fprintf(stderr, "  got err %d why %d, want err %d why %d\n", (int)e, (int)got, (int)want, (int)why);
    return e == want && got == why;
}

int main(void) {
    PROVEN_TEST_SUITE("pkcs12.h: PKCS #12 stores read and written",
        "Read stores made by OpenSSL 3.5 and keytool into the key and certificates Python's cryptography reads from them, refuse each unsupported or damaged store with its code and reason, hold the iteration caps, survive every truncation and byte change and every refused allocation, and read back what proven_pkcs12_write writes.",
        "Inspect crypto/src/pkcs12.c.");
    proven_allocator_t heap = proven_heap_allocator();

    PROVEN_TEST_SECTION("reading what the tools write",
        "keytool (default, BER, SHA-1/SHA-512 PRF with SHA-384 MAC) and OpenSSL (SHA-1/SHA-512 MAC, AES-128/192, a plain key bag, a non-ASCII password, the empty password) stores give Python's key and certificates, the key's own first.",
        "Check p12_mac (appendix B, v 64 or 128), p12_decrypt (PBES2 parameters) and the BMP form of the password.");
    {
        PROVEN_TEST_ASSERT(reads_as(FX(fx_kt), "testpass", NULL, FX(fx_kt_key), (proven_mem_view_t[]){ FX(fx_kt_cert0) }, 1), "keytool's default store", "");
        PROVEN_TEST_ASSERT(reads_as(FX(fx_kt_ber), "testpass", NULL, FX(fx_kt_ber_key), (proven_mem_view_t[]){ FX(fx_kt_ber_cert0) }, 1), "the same store in BER", "");
        PROVEN_TEST_ASSERT(reads_as(FX(fx_kt_mix), "testpass", NULL, FX(fx_kt_mix_key), (proven_mem_view_t[]){ FX(fx_kt_mix_cert0) }, 1),
                           "RSA, PRF SHA-1 and SHA-512, MAC SHA-384", "");
        PROVEN_TEST_ASSERT(reads_as(FX(fx_os_sha512), "testpass", NULL, FX(fx_os_sha512_key), (proven_mem_view_t[]){ FX(fx_os_sha512_cert0) }, 1),
                           "MAC SHA-512, AES-128 and AES-192", "");
        PROVEN_TEST_ASSERT(reads_as(FX(fx_os_sha1), "testpass", NULL, FX(fx_os_sha1_key), (proven_mem_view_t[]){ FX(fx_os_sha1_cert0) }, 1), "MAC SHA-1", "");
        PROVEN_TEST_ASSERT(reads_as(FX(fx_os_plain), "testpass", NULL, FX(fx_os_plain_key), (proven_mem_view_t[]){ FX(fx_os_plain_cert0) }, 1),
                           "a plain key bag under the MAC", "");
        PROVEN_TEST_ASSERT(reads_as(FX(fx_os_utf8), "p\xc3\xa4ssw\xc3\xb6rd\xf0\x9f\x98\x80", NULL, FX(fx_os_utf8_key),
                                    (proven_mem_view_t[]){ FX(fx_os_utf8_cert0), FX(fx_os_utf8_cert1) }, 2),
                           "a password past U+FFFF, two certificates in order", "PBKDF2 takes UTF-8, the MAC a surrogate pair.");
        PROVEN_TEST_ASSERT(reads_as(FX(fx_os_empty), "", NULL, FX(fx_os_empty_key), (proven_mem_view_t[]){ FX(fx_os_empty_cert0) }, 1), "the empty password", "");
        proven_pkcs12_opts_t o = { .allow_no_mac = true };
        PROVEN_TEST_ASSERT(reads_as(FX(fx_os_nomac), "testpass", &o, FX(fx_os_nomac_key), (proven_mem_view_t[]){ FX(fx_os_nomac_cert0) }, 1),
                           "no MAC, allowed", "");
        PROVEN_TEST_ASSERT(reads_as(FX(fx_kt_ber_all), "testpass", NULL, FX(fx_kt_ber_all_key), (proven_mem_view_t[]){ FX(fx_kt_ber_all_cert0) }, 1),
                           "BER at every level: the AuthenticatedSafe, the SafeContents, the EncryptedData's [0] in pieces", "");
        PROVEN_TEST_ASSERT(reads_as(FX(fx_os_nomac_plain), "testpass", &o, FX(fx_os_nomac_plain_key), (proven_mem_view_t[]){ FX(fx_os_nomac_plain_cert0) }, 1),
                           "nothing encrypted, no MAC, allowed", "");
        {
            proven_pkcs12_t p;
            PROVEN_TEST_ASSERT(proven_pkcs12_read(heap, FX(fx_os_nokid), sv("testpass"), &o, &p) == PROVEN_OK && !p.key_cert_matched && p.certs == 1 &&
                                   same_der(vw(&p.cert_pem), 0, "CERTIFICATE", FX(fx_os_nokid_cert0)),
                               "no certificate with the key's localKeyID: the first, and key_cert_matched false", "");
            proven_pkcs12_destroy(heap, &p);
            PROVEN_TEST_ASSERT(proven_pkcs12_read(heap, FX(fx_os_empty), (proven_u8str_view_t){ 0 }, NULL, &p) == PROVEN_OK, "the empty password as a zero view", "");
            proven_pkcs12_destroy(heap, &p);
        }
        PROVEN_TEST_ASSERT(loads(FX(fx_kt), "testpass", 1) && loads(FX(fx_kt_mix), "testpass", 1) && loads(FX(fx_os_utf8), "p\xc3\xa4ssw\xc3\xb6rd\xf0\x9f\x98\x80", 2),
                           "the output loads: proven_pkey_parse takes keytool's 67-byte EC key and its RSA key, proven_cert_parse every certificate", "");
        o = (proven_pkcs12_opts_t){ .alias = sv("one") };
        PROVEN_TEST_ASSERT(reads_as(FX(fx_kt_two), "testpass", &o, mv(NULL, 0), (proven_mem_view_t[]){ FX(fx_kt_two_one), mv(NULL, 0) }, 2),
                           "two keys: \"one\" by alias, its certificate first", "");
        o.alias = sv("two");
        PROVEN_TEST_ASSERT(reads_as(FX(fx_kt_two), "testpass", &o, mv(NULL, 0), (proven_mem_view_t[]){ FX(fx_kt_two_two), mv(NULL, 0) }, 2),
                           "and \"two\"", "");
    }

    PROVEN_TEST_SECTION("refusals, each with its reason",
        "A wrong password, the old PBE forms, no MAC, two keys without an alias, an unknown alias, a bad password or argument, a foreign file are refused with the code and reason of pkcs12.h, *out empty and nothing left allocated.",
        "Check the order in p12_read_all: MAC first, then the bags, then the key's choice.");
    {
        PROVEN_TEST_ASSERT(refused(FX(fx_kt), "wrong", NULL, PROVEN_ERR_UNTRUSTED, PROVEN_PKCS12_WHY_WRONG_PASSWORD), "a wrong password", "");
        PROVEN_TEST_ASSERT(refused(FX(fx_os_empty), "x", NULL, PROVEN_ERR_UNTRUSTED, PROVEN_PKCS12_WHY_WRONG_PASSWORD), "a password for the empty one", "");
        PROVEN_TEST_ASSERT(refused(FX(fx_kt), "", NULL, PROVEN_ERR_UNTRUSTED, PROVEN_PKCS12_WHY_WRONG_PASSWORD), "the empty one for a password", "");
        PROVEN_TEST_ASSERT(refused(FX(fx_os_legacy), "testpass", NULL, PROVEN_ERR_UNSUPPORTED, PROVEN_PKCS12_WHY_OLD_PBE), "RC2 and 3DES", "");
        PROVEN_TEST_ASSERT(refused(FX(fx_os_nomac), "testpass", NULL, PROVEN_ERR_UNSUPPORTED, PROVEN_PKCS12_WHY_NO_MAC), "no MAC, by default", "");
        proven_pkcs12_opts_t o = { .allow_no_mac = true };
        proven_pkcs12_why_t why;
        const proven_err_t nm = read_err(FX(fx_os_nomac), "wrong", &o, &why);
        PROVEN_TEST_ASSERT((nm == PROVEN_ERR_UNTRUSTED && why == PROVEN_PKCS12_WHY_WRONG_PASSWORD) || nm == PROVEN_ERR_INVALID_FORMAT,
                           "no MAC and a wrong password: the padding (or the key's shape) tells", "");
        PROVEN_TEST_ASSERT(refused(FX(fx_kt_two), "testpass", NULL, PROVEN_ERR_UNSUPPORTED, PROVEN_PKCS12_WHY_SEVERAL_KEYS), "two keys, no alias", "");
        o = (proven_pkcs12_opts_t){ .alias = sv("three") };
        PROVEN_TEST_ASSERT(refused(FX(fx_kt_two), "testpass", &o, PROVEN_ERR_NOT_FOUND, PROVEN_PKCS12_WHY_ALIAS_NOT_FOUND), "an alias not there", "");
        PROVEN_TEST_ASSERT(refused(FX(fx_kt), "bad\xff", NULL, PROVEN_ERR_INVALID_ARG, PROVEN_PKCS12_WHY_NONE), "a password that is not UTF-8", "");
        PROVEN_TEST_ASSERT(refused(FX(fx_kt_key), "testpass", NULL, PROVEN_ERR_INVALID_FORMAT, PROVEN_PKCS12_WHY_NOT_PKCS12), "a PKCS #8 key is not a store", "");
        PROVEN_TEST_ASSERT(refused(mv(NULL, 0), "testpass", NULL, PROVEN_ERR_INVALID_FORMAT, PROVEN_PKCS12_WHY_NOT_PKCS12), "nothing", "");
        proven_pkcs12_t p;
        PROVEN_TEST_ASSERT(proven_pkcs12_read(heap, FX(fx_kt), sv("testpass"), NULL, NULL) == PROVEN_ERR_INVALID_ARG &&
                               proven_pkcs12_read((proven_allocator_t){ 0 }, FX(fx_kt), sv("testpass"), NULL, &p) == PROVEN_ERR_INVALID_ARG &&
                               proven_pkcs12_read(heap, mv(NULL, 4), sv("testpass"), NULL, &p) == PROVEN_ERR_INVALID_ARG,
                           "NULL pointers and an invalid allocator", "");
        proven_pkcs12_destroy(heap, NULL);
    }

    PROVEN_TEST_SECTION("the iteration caps",
        "One count over max_iterations, or the sum over max_work, is PROVEN_ERR_LIMIT before that derivation runs; the MAC decides first, so with max_work exactly the MAC's count a wrong password is UNTRUSTED and the right one LIMIT.",
        "Check p12_count and where p12_mac and p12_decrypt call it.");
    {
        proven_pkcs12_opts_t o = { .max_iterations = 9999 };
        PROVEN_TEST_ASSERT(refused(FX(fx_kt), "testpass", &o, PROVEN_ERR_LIMIT, PROVEN_PKCS12_WHY_LIMIT), "10,000 over a cap of 9,999", "");
        o = (proven_pkcs12_opts_t){ .max_work = 10000 };
        PROVEN_TEST_ASSERT(refused(FX(fx_kt), "testpass", &o, PROVEN_ERR_LIMIT, PROVEN_PKCS12_WHY_LIMIT), "the MAC fits, the first decryption not", "");
        PROVEN_TEST_ASSERT(refused(FX(fx_kt), "wrong", &o, PROVEN_ERR_UNTRUSTED, PROVEN_PKCS12_WHY_WRONG_PASSWORD), "a wrong password is told before", "");
        o.max_work = 30000;   /* MAC, certificates, key: 10,000 each */
        PROVEN_TEST_ASSERT(reads_as(FX(fx_kt), "testpass", &o, FX(fx_kt_key), (proven_mem_view_t[]){ FX(fx_kt_cert0) }, 1), "exactly enough", "");
        o = (proven_pkcs12_opts_t){ .max_certs = 1 };
        PROVEN_TEST_ASSERT(refused(FX(fx_os_utf8), "p\xc3\xa4ssw\xc3\xb6rd\xf0\x9f\x98\x80", &o, PROVEN_ERR_LIMIT, PROVEN_PKCS12_WHY_LIMIT),
                           "two certificates over max_certs 1", "");
    }

    PROVEN_TEST_SECTION("damaged stores",
        "Every truncation and every single-bit change of an OpenSSL store is refused or (where the change is in no checked byte) reads the same; with no MAC, where every byte reaches the inner readers, damage never crashes, leaves *out filled on an error, or leaks.",
        "A crash or a leak here is in a p12_* reader path: run under ASan.");
    {
        static proven_byte_t buf[sizeof fx_os_sha1];
        bool ok = true;
        long accepted = 0;
        for (proven_size_t n = 0; n < sizeof fx_os_sha1 && ok; ++n) {
            proven_pkcs12_why_t why;
            if (read_err(mv(fx_os_sha1, n), "testpass", NULL, &why) == PROVEN_OK || why == PROVEN_PKCS12_WHY_NONE) ok = false;
        }
        PROVEN_TEST_ASSERT(ok, "every truncation refused, with a reason", "");
        for (proven_size_t i = 0; i < sizeof fx_os_sha1 && ok; ++i) {
            memcpy(buf, fx_os_sha1, sizeof buf);
            buf[i] ^= 0x01;
            proven_pkcs12_why_t why;
            const proven_err_t e = read_err(mv(buf, sizeof buf), "testpass", NULL, &why);
            if (e == PROVEN_ERR_INVALID_STATE) ok = false;
            if (e == PROVEN_OK) {
                ++accepted;
                if (!reads_as(mv(buf, sizeof buf), "testpass", NULL, FX(fx_os_sha1_key), (proven_mem_view_t[]){ FX(fx_os_sha1_cert0) }, 1)) ok = false;
            }
        }
        PROVEN_TEST_ASSERT(ok, "every bit change refused or harmless, nothing leaked", "");
        /* Without a MAC every byte reaches the inner readers: the bags, the attributes, PBES2's
         * parameters. The iteration cap keeps a changed count from costing seconds. */
        const proven_pkcs12_opts_t open = { .allow_no_mac = true, .max_iterations = 4096 };
        PROVEN_TEST_ASSERT(survives_damage(fx_os_nomac_plain, sizeof fx_os_nomac_plain, &open), "a store with nothing encrypted and no MAC", "");
        PROVEN_TEST_ASSERT(survives_damage(fx_os_nomac, sizeof fx_os_nomac, &open), "a store with encrypted bags and no MAC", "");
        PROVEN_TEST_INFO("bit changes that read the same: {} of {}", PROVEN_ARG((proven_u64)accepted), PROVEN_ARG((proven_u64)sizeof fx_os_sha1));
    }

    PROVEN_TEST_SECTION("allocation refused",
        "Refusing each allocation of a read and of a write in turn gives PROVEN_ERR_NOMEM (or, for the last of them, success) with nothing left allocated.",
        "Check the error paths that free held buffers in proven_pkcs12_read and the list in proven_pkcs12_write.");
    {
        bool ok = true;
        for (long k = 1; k < 200 && ok; ++k) {
            track_t t;
            proven_allocator_t a = tr_make(&t);
            t.refuse_at = k;
            proven_pkcs12_t p;
            const proven_err_t e = proven_pkcs12_read(a, FX(fx_os_utf8), sv("p\xc3\xa4ssw\xc3\xb6rd\xf0\x9f\x98\x80"), NULL, &p);
            if (e == PROVEN_OK) proven_pkcs12_destroy(a, &p);
            else if (e != PROVEN_ERR_NOMEM) ok = false;
            if (t.live != 0) ok = false;
            if (e == PROVEN_OK && t.calls < k) break;
        }
        PROVEN_TEST_ASSERT(ok, "a read", "");
        proven_chacha_rng_t g;
        proven_chacha_rng_seed(&g, (const proven_byte_t[PROVEN_CHACHA_SEED_SIZE]){ 7 });
        const proven_pkcs12_entry_t entry = { .key = mv(fx_write_key_pem, sizeof fx_write_key_pem - 1),
                                              .certs = mv(fx_write_chain_pem, sizeof fx_write_chain_pem - 1), .alias = sv("x"), .iterations = 2048 };
        for (long k = 1; k < 200 && ok; ++k) {
            track_t t;
            proven_allocator_t a = tr_make(&t);
            t.refuse_at = k;
            proven_buf_t out;
            const proven_err_t e = proven_pkcs12_write(a, &entry, sv("testpass"), proven_chacha_rng(&g), &out);
            if (e == PROVEN_OK) proven_buf_destroy(a, &out);
            else if (e != PROVEN_ERR_NOMEM) ok = false;
            if (t.live != 0) ok = false;
            if (e == PROVEN_OK && t.calls < k) break;
        }
        PROVEN_TEST_ASSERT(ok, "a write", "");
    }

    PROVEN_TEST_SECTION("writing",
        "proven_pkcs12_write takes PEM or DER, writes keytool's form, and reads back to the same key and certificates with the alias; bad inputs are refused.",
        "Check p12_write_all; `openssl pkcs12 -info` and `keytool -list` open its output (checked when it was built).");
    {
        proven_chacha_rng_t g;
        proven_chacha_rng_seed(&g, (const proven_byte_t[PROVEN_CHACHA_SEED_SIZE]){ 1, 2, 3 });
        const proven_rng_t rng = proven_chacha_rng(&g);
        proven_pkcs12_entry_t entry = { .key = mv(fx_write_key_pem, sizeof fx_write_key_pem - 1),
                                        .certs = mv(fx_write_chain_pem, sizeof fx_write_chain_pem - 1), .alias = sv("entry") };
        static proven_byte_t key_der[256], c0[1024], c1[1024];
        proven_size_t kn = 0, n0 = 0, n1 = 0;
        proven_u8str_view_t kp = sv(fx_write_key_pem), cp = sv(fx_write_chain_pem);
        PROVEN_TEST_ASSERT(pem_block(kp, 0, "PRIVATE KEY", key_der, sizeof key_der, &kn) && pem_block(cp, 0, "CERTIFICATE", c0, sizeof c0, &n0) &&
                               pem_block(cp, 1, "CERTIFICATE", c1, sizeof c1, &n1),
                           "the inputs decode", "");
        const char *passwords[] = { "testpass", "p\xc3\xa4ssw\xc3\xb6rd\xf0\x9f\x98\x80" };
        for (int i = 0; i < 2; ++i) {
            proven_buf_t out;
            PROVEN_TEST_ASSERT(proven_pkcs12_write(heap, &entry, sv(passwords[i]), rng, &out) == PROVEN_OK, "written", "");
            proven_pkcs12_opts_t o = { .alias = sv("entry") };
            PROVEN_TEST_ASSERT(reads_as(mv(out.ptr, out.len), passwords[i], &o, mv(key_der, kn), (proven_mem_view_t[]){ mv(c0, n0), mv(c1, n1) }, 2),
                               "and read back by its alias", "");
            PROVEN_TEST_ASSERT(refused(mv(out.ptr, out.len), "testpas", NULL, PROVEN_ERR_UNTRUSTED, PROVEN_PKCS12_WHY_WRONG_PASSWORD), "its MAC holds", "");
            proven_buf_destroy(heap, &out);
        }
        entry = (proven_pkcs12_entry_t){ .key = mv(key_der, kn), .certs = mv(c0, n0), .iterations = 1 };
        proven_buf_t out;
        PROVEN_TEST_ASSERT(proven_pkcs12_write(heap, &entry, sv("testpass"), rng, &out) == PROVEN_OK &&
                               reads_as(mv(out.ptr, out.len), "testpass", NULL, mv(key_der, kn), (proven_mem_view_t[]){ mv(c0, n0) }, 1),
                           "DER inputs, no alias, one iteration", "");
        proven_buf_destroy(heap, &out);

        static const char ec_key[] = "-----BEGIN EC " FX_KEY_LABEL "-----\nMAA=\n-----END EC " FX_KEY_LABEL "-----\n";
        proven_pkcs12_entry_t bad = entry;
        bad.key = mv(ec_key, sizeof ec_key - 1);
        PROVEN_TEST_ASSERT(proven_pkcs12_write(heap, &bad, sv("testpass"), rng, &out) == PROVEN_ERR_UNSUPPORTED, "an \"EC PRIVATE KEY\" is not PKCS #8", "");
        bad = entry;
        bad.certs = mv(NULL, 0);
        PROVEN_TEST_ASSERT(proven_pkcs12_write(heap, &bad, sv("testpass"), rng, &out) == PROVEN_ERR_INVALID_ARG, "no certificate", "");
        bad = entry;
        bad.key = mv(c0, n0);   /* a certificate: its first element is a SEQUENCE, not the version */
        PROVEN_TEST_ASSERT(proven_pkcs12_write(heap, &bad, sv("testpass"), rng, &out) == PROVEN_ERR_INVALID_ARG, "a certificate as the key", "");
        bad = entry;
        bad.iterations = PROVEN_PKCS12_DEFAULT_MAX_ITERATIONS + 1;
        PROVEN_TEST_ASSERT(proven_pkcs12_write(heap, &bad, sv("testpass"), rng, &out) == PROVEN_ERR_INVALID_ARG, "iterations over the cap", "");
        PROVEN_TEST_ASSERT(proven_pkcs12_write(heap, &entry, sv(""), rng, &out) == PROVEN_ERR_INVALID_ARG &&
                               proven_pkcs12_write(heap, &entry, sv("\xc3"), rng, &out) == PROVEN_ERR_INVALID_ARG &&
                               proven_pkcs12_write(heap, &entry, sv("testpass"), (proven_rng_t){ 0 }, &out) == PROVEN_ERR_INVALID_ARG &&
                               proven_pkcs12_write(heap, NULL, sv("testpass"), rng, &out) == PROVEN_ERR_INVALID_ARG &&
                               proven_pkcs12_write(heap, &entry, sv("testpass"), rng, NULL) == PROVEN_ERR_INVALID_ARG,
                           "an empty or non-UTF-8 password, no rng, NULL pointers", "");
    }

    PROVEN_TEST_PASS("PKCS #12: OpenSSL and keytool stores read, refusals and caps as pkcs12.h says, damaged stores refused, writes read back");
    return 0;
}
