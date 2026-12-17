/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include "test_unit_blake2s_vectors.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/*
 * blake2.h and the XChaCha20-Poly1305 of aead.h: the primitives WireGuard adds to what the TLS
 * engines use. Published vectors where there are any (RFC 7693 Appendix B and its Appendix E
 * self-test, the BLAKE2 reference keyed KAT file, draft-irtf-cfrg-xchacha-03 section 2.2.1 and
 * A.3.1); the generated cases are marked as such in test_unit_blake2s_vectors.h.
 */

static proven_mem_view_t mv(const void *p, proven_size_t n) { return (proven_mem_view_t){ .ptr = (const proven_byte_t *)p, .size = n }; }
static proven_mem_mut_t mm(void *p, proven_size_t n) { return (proven_mem_mut_t){ .ptr = (proven_byte_t *)p, .size = n }; }

/* Hex into `out`; "-" is empty. Returns the byte count. */
static proven_size_t unhex(const char *s, proven_byte_t *out, proven_size_t cap) {
    if (s[0] == '-') return 0;
    proven_size_t n = strlen(s) / 2;
    if (n > cap) { fprintf(stderr, "vector longer than its buffer\n"); exit(2); }
    for (proven_size_t i = 0; i < n; ++i) {
        char c[3] = { s[2 * i], s[2 * i + 1], 0 };
        out[i] = (proven_byte_t)strtoul(c, NULL, 16);
    }
    return n;
}

/* A case of space-separated fields, each hex. */
#define FIELDS 6
static proven_byte_t g_f[FIELDS][400];
static proven_size_t g_n[FIELDS];
static void split(const char *line) {
    char buf[2000];
    snprintf(buf, sizeof buf, "%s", line);
    int i = 0;
    for (char *tok = strtok(buf, " "); tok && i < FIELDS; tok = strtok(NULL, " "), ++i) g_n[i] = unhex(tok, g_f[i], sizeof g_f[i]);
}

/* RFC 7693 Appendix E. */
static void selftest_seq(proven_byte_t *out, proven_size_t len, proven_u32 seed) {
    proven_u32 a = 0xDEAD4BADu * seed, b = 1;
    for (proven_size_t i = 0; i < len; ++i) {
        proven_u32 t = a + b;
        a = b;
        b = t;
        out[i] = (proven_byte_t)(t >> 24);
    }
}

static bool all_zero(const proven_byte_t *p, proven_size_t n) {
    for (proven_size_t i = 0; i < n; ++i) if (p[i] != 0) return false;
    return true;
}

int main(void) {
    PROVEN_TEST_SUITE("blake2.h and XChaCha20-Poly1305",
        "Run RFC 7693's BLAKE2s vector and self-test, the BLAKE2 keyed KAT file, generated HMAC-BLAKE2s, WireGuard KDF and mac1 cases, and draft-irtf-cfrg-xchacha-03's HChaCha20 and AEAD vectors through the public functions, with incremental splits and errors.",
        "Inspect crypto/src/blake2s.c, the BLAKE2s branches of crypto/src/hmac.c, proven_crypto_hchacha20 in crypto/src/crypto_chacha.c and the XChaCha functions in crypto/src/aead.c.");

    PROVEN_TEST_SECTION("BLAKE2s", "RFC 7693 B and the E self-test match; all 256 keyed KAT cases match one-shot and split at every boundary; bad lengths are PROVEN_ERR_INVALID_ARG.",
        "Check proven_blake2s_init/update/final in crypto/src/blake2s.c: the held-back last block, the counter and the parameter word.");
    {
        static const proven_byte_t abc_want[32] = {
            0x50, 0x8C, 0x5E, 0x8C, 0x32, 0x7C, 0x14, 0xE2, 0xE1, 0xA7, 0x2B, 0xA3, 0x4E, 0xEB, 0x45, 0x2F,
            0x37, 0x45, 0x8B, 0x20, 0x9E, 0xD6, 0x3A, 0x29, 0x4D, 0x99, 0x9B, 0x4C, 0x86, 0x67, 0x59, 0x82,
        };
        proven_byte_t md[32];
        PROVEN_TEST_ASSERT(proven_blake2s(mv(NULL, 0), mv("abc", 3), mm(md, 32)) == PROVEN_OK && memcmp(md, abc_want, 32) == 0,
                           "BLAKE2s-256(\"abc\") is RFC 7693 Appendix B's", "");

        /* Appendix E: the hash of 48 hashes, unkeyed and keyed, over four lengths and six inputs. */
        static const proven_byte_t grand_want[32] = {
            0x6A, 0x41, 0x1F, 0x08, 0xCE, 0x25, 0xAD, 0xCD, 0xFB, 0x02, 0xAB, 0xA6, 0x41, 0x45, 0x1C, 0xEC,
            0x53, 0xC5, 0x98, 0xB2, 0x4F, 0x4F, 0xC7, 0x87, 0xFB, 0xDC, 0x88, 0x79, 0x7F, 0x4C, 0x1D, 0xFE,
        };
        static const proven_size_t md_len[4] = { 16, 20, 28, 32 };
        static const proven_size_t in_len[6] = { 0, 3, 64, 65, 255, 1024 };
        static proven_byte_t in[1024];
        proven_byte_t key[32];
        proven_blake2s_t grand;
        bool ok = proven_blake2s_init(&grand, 32, mv(NULL, 0)) == PROVEN_OK;
        for (int i = 0; i < 4 && ok; ++i) {
            for (int j = 0; j < 6 && ok; ++j) {
                selftest_seq(in, in_len[j], (proven_u32)in_len[j]);
                ok = proven_blake2s(mv(NULL, 0), mv(in, in_len[j]), mm(md, md_len[i])) == PROVEN_OK;
                proven_blake2s_update(&grand, mv(md, md_len[i]));
                selftest_seq(key, md_len[i], (proven_u32)md_len[i]);
                ok = ok && proven_blake2s(mv(key, md_len[i]), mv(in, in_len[j]), mm(md, md_len[i])) == PROVEN_OK;
                proven_blake2s_update(&grand, mv(md, md_len[i]));
            }
        }
        proven_blake2s_final(&grand, md);
        PROVEN_TEST_ASSERT(ok && memcmp(md, grand_want, 32) == 0, "the RFC 7693 Appendix E self-test gives its grand hash", "");

        /* The keyed KAT, one-shot and split in two at every point of messages up to 255 bytes. */
        static proven_byte_t msg[256];
        for (int i = 0; i < 256; ++i) msg[i] = (proven_byte_t)i;
        for (int i = 0; i < 32; ++i) key[i] = (proven_byte_t)i;
        proven_size_t good = 0, split_bad = 0;
        for (proven_size_t n = 0; n < 256; ++n) {
            proven_byte_t want[32];
            (void)unhex(B2S_KAT[n], want, sizeof want);
            if (proven_blake2s(mv(key, 32), mv(msg, n), mm(md, 32)) == PROVEN_OK && memcmp(md, want, 32) == 0) good++;
            for (proven_size_t cut = 0; cut <= n; ++cut) {
                proven_blake2s_t st;
                if (proven_blake2s_init(&st, 32, mv(key, 32)) != PROVEN_OK) { split_bad++; continue; }
                proven_blake2s_update(&st, mv(msg, cut));
                proven_blake2s_update(&st, mv(msg + cut, n - cut));
                proven_blake2s_final(&st, md);
                if (memcmp(md, want, 32) != 0) split_bad++;
            }
        }
        PROVEN_TEST_ASSERT(good == 256, "all 256 keyed KAT cases match one-shot", "a KAT case differs: the counter or the key block");
        PROVEN_TEST_ASSERT(split_bad == 0, "every two-piece split of every KAT message gives the same hash", "a split differs: the held-back last block");

        /* Byte at a time across several blocks, against one-shot (Appendix E's 1024-byte input). */
        selftest_seq(in, 1024, 1024);
        proven_byte_t whole[32];
        proven_blake2s_t st;
        ok = proven_blake2s(mv(key, 16), mv(in, 1024), mm(whole, 32)) == PROVEN_OK &&
             proven_blake2s_init(&st, 32, mv(key, 16)) == PROVEN_OK;
        for (proven_size_t i = 0; i < 1024; ++i) proven_blake2s_update(&st, mv(in + i, 1));
        proven_blake2s_final(&st, md);
        PROVEN_TEST_ASSERT(ok && memcmp(md, whole, 32) == 0, "a byte at a time equals one-shot", "");

        /* A shorter output is its own hash, not a prefix. */
        proven_byte_t md16[16];
        ok = proven_blake2s(mv(NULL, 0), mv("abc", 3), mm(md16, 16)) == PROVEN_OK;
        PROVEN_TEST_ASSERT(ok && memcmp(md16, abc_want, 16) != 0, "BLAKE2s-128 is not BLAKE2s-256 cut short", "");

        memset(md, 0xAA, sizeof md);
        PROVEN_TEST_ASSERT(proven_blake2s(mv(NULL, 0), mv("a", 1), mm(md, 0)) == PROVEN_ERR_INVALID_ARG &&
                           proven_blake2s(mv(NULL, 0), mv("a", 1), mm(md, 33)) == PROVEN_ERR_INVALID_ARG &&
                           proven_blake2s(mv(in, 33), mv("a", 1), mm(md, 32)) == PROVEN_ERR_INVALID_ARG &&
                           proven_blake2s(mv(NULL, 4), mv("a", 1), mm(md, 32)) == PROVEN_ERR_INVALID_ARG &&
                           proven_blake2s(mv(NULL, 0), mv(NULL, 1), mm(md, 32)) == PROVEN_ERR_INVALID_ARG &&
                           proven_blake2s_init(NULL, 32, mv(NULL, 0)) == PROVEN_ERR_INVALID_ARG,
                           "an output of 0 or 33 bytes, a key of 33, a null key or message with a size, a null state: INVALID_ARG", "");
        bool untouched = true;
        for (int i = 0; i < 32; ++i) untouched = untouched && md[i] == 0xAA;
        PROVEN_TEST_ASSERT(untouched, "nothing is written on error", "");
        ok = proven_blake2s_init(&st, 32, mv(key, 32)) == PROVEN_OK;
        proven_blake2s_final(&st, md);
        PROVEN_TEST_ASSERT(ok && all_zero((const proven_byte_t *)&st, sizeof st), "final wipes the state, key included", "");
    }

    PROVEN_TEST_SECTION("HMAC-BLAKE2s, WireGuard's KDF and mac1", "HMAC over BLAKE2s matches for keys under, at and over a block; proven_hkdf with the chaining key as salt and no info is Kdf1..Kdf3; a keyed 16-byte BLAKE2s is mac1; the signing functions refuse BLAKE2s.",
        "Check the PROVEN_HMAC_BLAKE2S branches in crypto/src/hmac.c and pk_sig_hlen in crypto/src/sign.c.");
    {
        proven_byte_t mac[PROVEN_HMAC_MAX_SIZE];
        proven_size_t good = 0;
        const proven_size_t hcases = sizeof HMAC_GEN / sizeof HMAC_GEN[0];
        for (proven_size_t i = 0; i < hcases; ++i) {
            split(HMAC_GEN[i]);
            if (proven_hmac(PROVEN_HMAC_BLAKE2S, mv(g_f[0], g_n[0]), mv(g_f[1], g_n[1]), mac) == PROVEN_OK &&
                g_n[2] == 32 && memcmp(mac, g_f[2], 32) == 0)
                good++;
        }
        PROVEN_TEST_ASSERT(good == hcases && proven_hmac_size(PROVEN_HMAC_BLAKE2S) == 32, "HMAC-BLAKE2s matches every generated case", "a key length differs: the block size of 64 or the long-key hash");

        good = 0;
        const proven_size_t kcases = sizeof KDF_GEN / sizeof KDF_GEN[0];
        for (proven_size_t i = 0; i < kcases; ++i) {
            split(KDF_GEN[i]);
            proven_byte_t t[96];
            bool all = true;
            for (proven_size_t n = 32; n <= 96; n += 32) {
                memset(t, 0, sizeof t);
                all = all && proven_hkdf(PROVEN_HMAC_BLAKE2S, mv(g_f[0], 32), mv(g_f[1], g_n[1]), mv(NULL, 0), mm(t, n)) == PROVEN_OK &&
                      memcmp(t, g_f[2], n) == 0;
            }
            if (all) good++;
        }
        PROVEN_TEST_ASSERT(good == kcases, "proven_hkdf(BLAKE2S, ck, x, no info) is Kdf1, Kdf2 and Kdf3", "");

        good = 0;
        const proven_size_t mcases = sizeof MAC1_GEN / sizeof MAC1_GEN[0];
        for (proven_size_t i = 0; i < mcases; ++i) {
            split(MAC1_GEN[i]);
            proven_byte_t k[32], m1[16];
            proven_blake2s_t st;
            bool ok = proven_blake2s_init(&st, 32, mv(NULL, 0)) == PROVEN_OK;
            proven_blake2s_update(&st, mv("mac1----", 8));
            proven_blake2s_update(&st, mv(g_f[0], 32));
            proven_blake2s_final(&st, k);
            ok = ok && proven_blake2s(mv(k, 32), mv(g_f[1], g_n[1]), mm(m1, 16)) == PROVEN_OK && memcmp(m1, g_f[2], 16) == 0;
            if (ok) good++;
        }
        PROVEN_TEST_ASSERT(good == mcases, "a keyed 16-byte BLAKE2s over a message is its mac1", "");

        /* A hash for keys and MACs only: no signature names it. */
        proven_byte_t digest[32] = { 1 }, rs[64] = { 0 }, scalar[32] = { 0 };
        scalar[31] = 7;
        proven_byte_t n_[256], e_[3] = { 1, 0, 1 }, sig[256];
        memset(n_, 0xC5, sizeof n_);
        memset(sig, 0x11, sizeof sig);
        PROVEN_TEST_ASSERT(proven_ecdsa_sign_scalar(PROVEN_PKEY_P256, PROVEN_HMAC_BLAKE2S, mv(scalar, 32), mv(digest, 32), rs) == PROVEN_ERR_INVALID_ARG &&
                           proven_verify_rsa(mv(n_, 256), mv(e_, 3), PROVEN_SIGN_RSA_PSS, PROVEN_HMAC_BLAKE2S, 32, mv(digest, 32), mv(sig, 256)) == PROVEN_ERR_INVALID_ARG &&
                           proven_verify_rsa(mv(n_, 256), mv(e_, 3), PROVEN_SIGN_RSA_PKCS1, PROVEN_HMAC_BLAKE2S, 32, mv(digest, 32), mv(sig, 256)) == PROVEN_ERR_INVALID_ARG,
                           "ECDSA's nonce and RSA PSS and PKCS #1 verification refuse BLAKE2s with INVALID_ARG", "");
        {
            /* A key object, and its SubjectPublicKeyInfo: the same digest signs and verifies with SHA-256, not BLAKE2s. */
            proven_allocator_t heap = proven_heap_allocator();
            proven_pkey_t *key = NULL;
            proven_byte_t spki[160], dsig[PROVEN_SIGN_MAX_SIZE];
            proven_size_t spki_len = 0, dlen = 0, blen = 7;
            bool made = proven_pkey_from_ec(heap, PROVEN_PKEY_P256, mv(scalar, 32), &key) == PROVEN_OK &&
                        proven_pkey_spki(key, mm(spki, sizeof spki), &spki_len) == PROVEN_OK;
            PROVEN_TEST_ASSERT(made, "a P-256 key from a scalar, and its SubjectPublicKeyInfo", "");
            PROVEN_TEST_ASSERT(made &&
                               proven_pkey_sign(key, PROVEN_SIGN_ECDSA_RAW, PROVEN_HMAC_BLAKE2S, mv(digest, 32), (proven_rng_t){0},
                                                mm(dsig, sizeof dsig), &blen) == PROVEN_ERR_INVALID_ARG && blen == 0 &&
                               proven_pkey_sign(key, PROVEN_SIGN_ECDSA_RAW, PROVEN_HMAC_SHA256, mv(digest, 32), (proven_rng_t){0},
                                                mm(dsig, sizeof dsig), &dlen) == PROVEN_OK && dlen == 64,
                               "proven_pkey_sign refuses BLAKE2s and signs the same digest with SHA-256", "");
            PROVEN_TEST_ASSERT(made &&
                               proven_verify_spki(mv(spki, spki_len), PROVEN_SIGN_ECDSA_RAW, PROVEN_HMAC_SHA256, mv(digest, 32), mv(dsig, dlen)) == PROVEN_OK &&
                               proven_verify_spki(mv(spki, spki_len), PROVEN_SIGN_ECDSA_RAW, PROVEN_HMAC_BLAKE2S, mv(digest, 32), mv(dsig, dlen)) == PROVEN_ERR_INVALID_ARG,
                               "proven_verify_spki: SHA-256 verifies, BLAKE2s is INVALID_ARG", "");
            proven_pkey_destroy(key);
        }
        proven_byte_t dk[32];
        PROVEN_TEST_ASSERT(proven_pbkdf2(PROVEN_HMAC_BLAKE2S, mv("pw", 2), mv("salt", 4), 2, mm(dk, 32)) == PROVEN_OK,
                           "PBKDF2 takes it, as HKDF does", "");
    }

    PROVEN_TEST_SECTION("HChaCha20 and XChaCha20-Poly1305", "The draft's HChaCha20 and AEAD vectors and the generated cases seal and open; a changed tag or nonce byte (subkey or inner nonce) is PROVEN_ERR_UNTRUSTED with zeros left.",
        "Check proven_crypto_hchacha20 in crypto/src/crypto_chacha.c (no final addition; words 0-3 and 12-15) and xchacha_subkey in crypto/src/aead.c.");
    {
        proven_byte_t key[32], in[16], sub[32], want[32];
        for (int i = 0; i < 32; ++i) key[i] = (proven_byte_t)i;
        (void)unhex("000000090000004a0000000031415927", in, sizeof in);
        (void)unhex("82413b4227b27bfed30e42508a877d73a0f9e4d58a74a853c12ec41326d3ecdc", want, sizeof want);
        proven_hchacha20(key, in, sub);
        PROVEN_TEST_ASSERT(memcmp(sub, want, 32) == 0, "HChaCha20 is the draft's section 2.2.1 vector", "");

        split("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f "
              "404142434445464748494a4b4c4d4e4f5051525354555657 "
              "50515253c0c1c2c3c4c5c6c7 "
              "4c616469657320616e642047656e746c656d656e206f662074686520636c617373206f66202739393a204966204920636f756c64206f6666657220796f75206f6e6c79206f6e652074697020666f7220746865206675747572652c2073756e73637265656e20776f756c642062652069742e "
              "bd6d179d3e83d43b9576579493c0e939572a1700252bfaccbed2902c21396cbb731c7f1b0b4aa6440bf3a82f4eda7e39ae64c6708c54c216cb96b72e1213b4522f8c9ba40db5d945b11b69b982c1bb9e3f3fac2bc369488f76b2383565d3fff921f9664c97637da9768812f615c68b13b52e "
              "c0875924c1c7987947deafd8780acf49");
        proven_byte_t out[400], back[400], tag[16];
        proven_xchacha20_poly1305_seal(g_f[0], g_f[1], mv(g_f[2], g_n[2]), mv(g_f[3], g_n[3]), out, tag);
        bool ok = memcmp(out, g_f[4], g_n[4]) == 0 && memcmp(tag, g_f[5], 16) == 0 &&
                  proven_xchacha20_poly1305_open(g_f[0], g_f[1], mv(g_f[2], g_n[2]), mv(g_f[4], g_n[4]), g_f[5], back) == PROVEN_OK &&
                  memcmp(back, g_f[3], g_n[3]) == 0;
        PROVEN_TEST_ASSERT(ok, "the draft's A.3.1 vector seals to its ciphertext and tag and opens", "");

        proven_size_t good = 0, refused = 0;
        const proven_size_t cases = sizeof XCH_GEN / sizeof XCH_GEN[0];
        for (proven_size_t i = 0; i < cases; ++i) {
            split(XCH_GEN[i]);
            proven_xchacha20_poly1305_seal(g_f[0], g_f[1], mv(g_f[2], g_n[2]), mv(g_f[3], g_n[3]), out, tag);
            if (memcmp(out, g_f[4], g_n[4]) == 0 && memcmp(tag, g_f[5], 16) == 0 &&
                proven_xchacha20_poly1305_open(g_f[0], g_f[1], mv(g_f[2], g_n[2]), mv(g_f[4], g_n[4]), g_f[5], back) == PROVEN_OK &&
                memcmp(back, g_f[3], g_n[3]) == 0)
                good++;
            /* In place, too. */
            memcpy(back, g_f[3], g_n[3]);
            proven_xchacha20_poly1305_seal(g_f[0], g_f[1], mv(g_f[2], g_n[2]), mv(back, g_n[3]), back, tag);
            if (memcmp(back, g_f[4], g_n[4]) != 0) good = 0;
            /* A changed tag, last nonce byte (the inner nonce) or first (the subkey): refused, zeros left. */
            for (int which = 0; which < 3; ++which) {
                proven_byte_t t2[16], n2[24];
                memcpy(t2, g_f[5], 16);
                memcpy(n2, g_f[1], 24);
                if (which == 0) t2[0] ^= 1; else if (which == 1) n2[23] ^= 1; else n2[0] ^= 1;
                memset(back, 0x55, sizeof back);
                if (proven_xchacha20_poly1305_open(g_f[0], n2, mv(g_f[2], g_n[2]), mv(g_f[4], g_n[4]), t2, back) == PROVEN_ERR_UNTRUSTED &&
                    all_zero(back, g_n[4]))
                    refused++;
            }
        }
        PROVEN_TEST_ASSERT(good == cases, "every generated case seals, in place too, and opens", "a generated case differs");
        PROVEN_TEST_ASSERT(refused == 3 * cases, "a changed tag or nonce byte is UNTRUSTED with zeros left", "a forgery opened or left bytes");
    }

    PROVEN_TEST_PASS("BLAKE2s, HChaCha20 and XChaCha20-Poly1305 behave as documented.");
    return 0;
}
