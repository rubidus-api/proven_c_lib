/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include "test_unit_blake2b_vectors.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/*
 * BLAKE2b (blake2.h) and Argon2id (argon2.h). Published vectors where there are any: RFC 7693
 * Appendix A and its Appendix E self-test, the BLAKE2 reference keyed KAT file, RFC 9106 section
 * 5.3, and the Argon2id cases of the reference implementation's src/test.c (phc-winner-argon2),
 * raw and (all but the 256 MiB one) as PHC strings. The OpenSSL-generated cases are marked as such in
 * test_unit_blake2b_vectors.h.
 */

static proven_mem_view_t mv(const void *p, proven_size_t n) { return (proven_mem_view_t){ .ptr = (const proven_byte_t *)p, .size = n }; }
static proven_mem_mut_t mm(void *p, proven_size_t n) { return (proven_mem_mut_t){ .ptr = (proven_byte_t *)p, .size = n }; }
static proven_mem_view_t sv(const char *s) { return mv(s, strlen(s)); }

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

static bool all_zero(const proven_byte_t *p, proven_size_t n) {
    for (proven_size_t i = 0; i < n; ++i) if (p[i] != 0) return false;
    return true;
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

/* An allocator over the heap that can refuse, remembers what it was asked for, and checks at
 * each free that the block it hands back was wiped. */
typedef struct {
    proven_allocator_t heap;
    bool refuse;
    proven_size_t asked, live_size;
    void *live;
    int allocs, frees, unwiped;
} track_t;

static proven_result_mem_mut_t tr_alloc(void *ctx, proven_size_t size, proven_size_t align) {
    track_t *t = ctx;
    t->asked = size;
    if (t->refuse) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    proven_result_mem_mut_t r = t->heap.alloc_fn(t->heap.ctx, size, align);
    if (r.err == PROVEN_OK) { t->allocs++; t->live = r.value.ptr; t->live_size = size; }
    return r;
}
static proven_result_mem_mut_t tr_realloc(void *ctx, void *old, proven_size_t os, proven_size_t ns, proven_size_t align) {
    track_t *t = ctx;
    return t->heap.realloc_fn(t->heap.ctx, old, os, ns, align);
}
static void tr_free(void *ctx, void *p) {
    track_t *t = ctx;
    if (p && p == t->live && !all_zero(p, t->live_size)) t->unwiped++;
    t->frees++;
    t->heap.free_fn(t->heap.ctx, p);
}
static proven_allocator_t tr_make(track_t *t) {
    memset(t, 0, sizeof *t);
    t->heap = proven_heap_allocator();
    return (proven_allocator_t){ .ctx = t, .alloc_fn = tr_alloc, .realloc_fn = tr_realloc, .free_fn = tr_free };
}

static proven_argon2_params_t P(proven_u32 m, proven_u32 t, proven_u32 p) {
    return (proven_argon2_params_t){ .memory_kib = m, .passes = t, .lanes = p };
}

int main(void) {
    PROVEN_TEST_SUITE("blake2.h BLAKE2b and argon2.h",
        "Run RFC 7693's BLAKE2b vector and self-test, the BLAKE2b keyed KAT file, RFC 9106's Argon2id vector, the reference implementation's Argon2id cases (raw and PHC) and OpenSSL-generated cases through the public functions, with the limits, the allocator contract and malformed PHC strings.",
        "Inspect crypto/src/blake2b.c and crypto/src/argon2.c.");
    proven_allocator_t heap = proven_heap_allocator();
    proven_mem_view_t none = mv(NULL, 0);

    PROVEN_TEST_SECTION("BLAKE2b", "RFC 7693 A and the E self-test match; all 256 keyed KAT cases match one-shot and split at every boundary; bad lengths are PROVEN_ERR_INVALID_ARG.",
        "Check proven_blake2b_init/update/final in crypto/src/blake2b.c: the held-back last block, the counter and the parameter word.");
    {
        static const proven_byte_t abc_want[64] = {
            0xBA, 0x80, 0xA5, 0x3F, 0x98, 0x1C, 0x4D, 0x0D, 0x6A, 0x27, 0x97, 0xB6, 0x9F, 0x12, 0xF6, 0xE9,
            0x4C, 0x21, 0x2F, 0x14, 0x68, 0x5A, 0xC4, 0xB7, 0x4B, 0x12, 0xBB, 0x6F, 0xDB, 0xFF, 0xA2, 0xD1,
            0x7D, 0x87, 0xC5, 0x39, 0x2A, 0xAB, 0x79, 0x2D, 0xC2, 0x52, 0xD5, 0xDE, 0x45, 0x33, 0xCC, 0x95,
            0x18, 0xD3, 0x8A, 0xA8, 0xDB, 0xF1, 0x92, 0x5A, 0xB9, 0x23, 0x86, 0xED, 0xD4, 0x00, 0x99, 0x23,
        };
        proven_byte_t md[64];
        PROVEN_TEST_ASSERT(proven_blake2b(none, mv("abc", 3), mm(md, 64)) == PROVEN_OK && memcmp(md, abc_want, 64) == 0,
                           "BLAKE2b-512(\"abc\") is RFC 7693 Appendix A's", "");

        static const proven_byte_t grand_want[32] = {
            0xC2, 0x3A, 0x78, 0x00, 0xD9, 0x81, 0x23, 0xBD, 0x10, 0xF5, 0x06, 0xC6, 0x1E, 0x29, 0xDA, 0x56,
            0x03, 0xD7, 0x63, 0xB8, 0xBB, 0xAD, 0x2E, 0x73, 0x7F, 0x5E, 0x76, 0x5A, 0x7B, 0xCC, 0xD4, 0x75,
        };
        static const proven_size_t md_len[4] = { 20, 32, 48, 64 };
        static const proven_size_t in_len[6] = { 0, 3, 128, 129, 255, 1024 };
        static proven_byte_t in[1024];
        proven_byte_t key[64];
        proven_blake2b_t grand;
        bool ok = proven_blake2b_init(&grand, 32, none) == PROVEN_OK;
        for (int i = 0; i < 4 && ok; ++i) {
            for (int j = 0; j < 6 && ok; ++j) {
                selftest_seq(in, in_len[j], (proven_u32)in_len[j]);
                ok = proven_blake2b(none, mv(in, in_len[j]), mm(md, md_len[i])) == PROVEN_OK;
                proven_blake2b_update(&grand, mv(md, md_len[i]));
                selftest_seq(key, md_len[i], (proven_u32)md_len[i]);
                ok = ok && proven_blake2b(mv(key, md_len[i]), mv(in, in_len[j]), mm(md, md_len[i])) == PROVEN_OK;
                proven_blake2b_update(&grand, mv(md, md_len[i]));
            }
        }
        proven_byte_t g[64];
        proven_blake2b_final(&grand, g);
        PROVEN_TEST_ASSERT(ok && memcmp(g, grand_want, 32) == 0, "RFC 7693 Appendix E's BLAKE2b self-test grand hash matches", "");

        proven_byte_t msg[256], want[64];
        for (int i = 0; i < 64; ++i) key[i] = (proven_byte_t)i;
        for (int i = 0; i < 256; ++i) msg[i] = (proven_byte_t)i;
        int one = 0, split = 0, splits = 0;
        for (int i = 0; i < 256; ++i) {
            unhex(B2B_KAT[i], want, sizeof want);
            if (proven_blake2b(mv(key, 64), mv(msg, (proven_size_t)i), mm(md, 64)) == PROVEN_OK && memcmp(md, want, 64) == 0) one++;
            for (int cut = 0; cut <= i; ++cut) {
                proven_blake2b_t st;
                splits++;
                if (proven_blake2b_init(&st, 64, mv(key, 64)) != PROVEN_OK) continue;
                proven_blake2b_update(&st, mv(msg, (proven_size_t)cut));
                proven_blake2b_update(&st, mv(msg + cut, (proven_size_t)(i - cut)));
                proven_blake2b_final(&st, md);
                if (memcmp(md, want, 64) == 0) split++;
            }
        }
        PROVEN_TEST_ASSERT(one == 256, "all 256 keyed KAT cases match one-shot", "a KAT case differs");
        PROVEN_TEST_ASSERT(split == splits, "every two-piece split of every KAT case matches", "a split differs: the held-back block");

        proven_blake2b_t st;
        proven_byte_t k65[65] = { 0 };
        PROVEN_TEST_ASSERT(proven_blake2b_init(&st, 0, none) == PROVEN_ERR_INVALID_ARG &&
                           proven_blake2b_init(&st, 65, none) == PROVEN_ERR_INVALID_ARG &&
                           proven_blake2b_init(&st, 64, mv(k65, 65)) == PROVEN_ERR_INVALID_ARG &&
                           proven_blake2b_init(&st, 64, mv(NULL, 3)) == PROVEN_ERR_INVALID_ARG &&
                           proven_blake2b_init(NULL, 64, none) == PROVEN_ERR_INVALID_ARG &&
                           proven_blake2b(none, mv(NULL, 1), mm(md, 64)) == PROVEN_ERR_INVALID_ARG &&
                           proven_blake2b(none, none, mm(NULL, 64)) == PROVEN_ERR_INVALID_ARG,
                           "bad lengths and null pointers are PROVEN_ERR_INVALID_ARG", "");
    }

    PROVEN_TEST_SECTION("Argon2id, published", "RFC 9106 5.3 and the reference implementation's eight Argon2id cases match raw; all but the 256 MiB one also as PHC strings, written and verified.",
        "Check a2_compute in crypto/src/argon2.c: H0's fields, H', the addressing of the first half pass, index_alpha.");
    {
        proven_byte_t pw[32], salt[16], sec[8], ad[12], tag[32];
        memset(pw, 1, sizeof pw); memset(salt, 2, sizeof salt); memset(sec, 3, sizeof sec); memset(ad, 4, sizeof ad);
        static const proven_byte_t rfc_tag[32] = {
            0x0d, 0x64, 0x0d, 0xf5, 0x8d, 0x78, 0x76, 0x6c, 0x08, 0xc0, 0x37, 0xa3, 0x4a, 0x8b, 0x53, 0xc9,
            0xd0, 0x1e, 0xf0, 0x45, 0x2d, 0x75, 0xb6, 0x5e, 0xb5, 0x25, 0x20, 0xe9, 0x6b, 0x01, 0xe6, 0x59,
        };
        PROVEN_TEST_ASSERT(proven_argon2id(heap, mv(pw, 32), mv(salt, 16), mv(sec, 8), mv(ad, 12), P(32, 3, 4), mm(tag, 32)) == PROVEN_OK &&
                           memcmp(tag, rfc_tag, 32) == 0, "RFC 9106 5.3's Argon2id tag (4 lanes, secret and associated data)", "");

        /* phc-winner-argon2 src/test.c: t, log2 m, p, password, salt, hex, PHC. */
        static const struct { proven_u32 t, mlog, p; const char *pw, *salt, *hex, *phc; } ref[] = {
            { 2, 16, 1, "password", "somesalt", "09316115d5cf24ed5a15a31a3ba326e5cf32edc24702987c02b6566f61913cf7",
              "$argon2id$v=19$m=65536,t=2,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc" },
            { 2, 18, 1, "password", "somesalt", "78fe1ec91fb3aa5657d72e710854e4c3d9b9198c742f9616c2f085bed95b2e8c",
              "$argon2id$v=19$m=262144,t=2,p=1$c29tZXNhbHQ$eP4eyR+zqlZX1y5xCFTkw9m5GYx0L5YWwvCFvtlbLow" },
            { 2, 8, 1, "password", "somesalt", "9dfeb910e80bad0311fee20f9c0e2b12c17987b4cac90c2ef54d5b3021c68bfe",
              "$argon2id$v=19$m=256,t=2,p=1$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4" },
            { 2, 8, 2, "password", "somesalt", "6d093c501fd5999645e0ea3bf620d7b8be7fd2db59c20d9fff9539da2bf57037",
              "$argon2id$v=19$m=256,t=2,p=2$c29tZXNhbHQ$bQk8UB/VmZZF4Oo79iDXuL5/0ttZwg2f/5U52iv1cDc" },
            { 1, 16, 1, "password", "somesalt", "f6a5adc1ba723dddef9b5ac1d464e180fcd9dffc9d1cbf76cca2fed795d9ca98",
              "$argon2id$v=19$m=65536,t=1,p=1$c29tZXNhbHQ$9qWtwbpyPd3vm1rB1GThgPzZ3/ydHL92zKL+15XZypg" },
            { 4, 16, 1, "password", "somesalt", "9025d48e68ef7395cca9079da4c4ec3affb3c8911fe4f86d1a2520856f63172c",
              "$argon2id$v=19$m=65536,t=4,p=1$c29tZXNhbHQ$kCXUjmjvc5XMqQedpMTsOv+zyJEf5PhtGiUghW9jFyw" },
            { 2, 16, 1, "differentpassword", "somesalt", "0b84d652cf6b0c4beaef0dfe278ba6a80df6696281d7e0d2891b817d8c458fde",
              "$argon2id$v=19$m=65536,t=2,p=1$c29tZXNhbHQ$C4TWUs9rDEvq7w3+J4umqA32aWKB1+DSiRuBfYxFj94" },
            { 2, 16, 1, "password", "diffsalt", "bdf32b05ccc42eb15d58fd19b1f856b113da1e9a5874fdcc544308565aa8141c",
              "$argon2id$v=19$m=65536,t=2,p=1$ZGlmZnNhbHQ$vfMrBczELrFdWP0ZsfhWsRPaHppYdP3MVEMIVlqoFBw" },
        };
        int raw = 0, phc = 0, ver = 0, wrong = 0;
        const int nref = (int)(sizeof ref / sizeof ref[0]);
        for (int i = 0; i < nref; ++i) {
            proven_byte_t want[32];
            unhex(ref[i].hex, want, sizeof want);
            proven_argon2_params_t pp = P(1u << ref[i].mlog, ref[i].t, ref[i].p);
            if (proven_argon2id(heap, sv(ref[i].pw), sv(ref[i].salt), none, none, pp, mm(tag, 32)) == PROVEN_OK && memcmp(tag, want, 32) == 0) raw++;
            /* Each computation of the 64 and 256 MiB cases costs seconds without optimisation:
             * the 256 MiB one is checked raw only, a wrong password on the small ones. */
            if (ref[i].mlog > 16) continue;
            char text[PROVEN_ARGON2_PHC_MAX];
            proven_size_t n = 0;
            if (proven_argon2id_phc_hash(heap, sv(ref[i].pw), sv(ref[i].salt), none, pp, 32, mm(text, sizeof text), &n) == PROVEN_OK &&
                n == strlen(ref[i].phc) && strcmp(text, ref[i].phc) == 0) phc++;
            if (proven_argon2id_phc_verify(heap, sv(ref[i].pw), none, sv(ref[i].phc), NULL) == PROVEN_OK) ver++;
            if (ref[i].mlog <= 8 && proven_argon2id_phc_verify(heap, sv("passwore"), none, sv(ref[i].phc), NULL) == PROVEN_ERR_UNTRUSTED) wrong++;
        }
        PROVEN_TEST_ASSERT(raw == nref, "the reference's eight Argon2id hashes match", "a reference case differs");
        PROVEN_TEST_ASSERT(phc == nref - 1, "the PHC strings written are the reference's, byte for byte (all but the 256 MiB case)", "a PHC string differs");
        PROVEN_TEST_ASSERT(ver == nref - 1, "the reference's PHC strings verify (all but the 256 MiB case)", "");
        PROVEN_TEST_ASSERT(wrong == 2, "a wrong password is PROVEN_ERR_UNTRUSTED (the two 256 KiB cases)", "");
    }

    PROVEN_TEST_SECTION("Argon2id, generated", "The OpenSSL-generated cases match: minimum memory and output, uneven memory, 5 and 16 lanes, both paths of H', 1024 bytes out.",
        "Check a2_hprime (outputs over 64 bytes) and the rounding of memory to 4 x lanes in crypto/src/argon2.c.");
    {
        int good = 0;
        const int cases = (int)(sizeof A2_GEN / sizeof A2_GEN[0]);
        for (int i = 0; i < cases; ++i) {
            char buf[4096];
            snprintf(buf, sizeof buf, "%s", A2_GEN[i]);
            char *f[8];
            int k = 0;
            for (char *tok = strtok(buf, " "); tok && k < 8; tok = strtok(NULL, " ")) f[k++] = tok;
            if (k != 8) continue;
            static proven_byte_t pw[128], salt[128], sec[128], ad[128], want[1024], got[1024];
            proven_size_t pn = unhex(f[3], pw, sizeof pw), sn = unhex(f[4], salt, sizeof salt);
            proven_size_t kn = unhex(f[5], sec, sizeof sec), an = unhex(f[6], ad, sizeof ad);
            proven_size_t tn = unhex(f[7], want, sizeof want);
            proven_argon2_params_t pp = P((proven_u32)atoi(f[0]), (proven_u32)atoi(f[1]), (proven_u32)atoi(f[2]));
            if (proven_argon2id(heap, mv(pw, pn), mv(salt, sn), mv(sec, kn), mv(ad, an), pp, mm(got, tn)) == PROVEN_OK &&
                memcmp(got, want, tn) == 0) good++;
            else fprintf(stderr, "generated case %d differs\n", i);
        }
        PROVEN_TEST_ASSERT(good == cases, "every OpenSSL-generated Argon2id case matches", "a generated case differs");
    }

    PROVEN_TEST_SECTION("Argon2id, limits and memory", "Values outside the documented limits are PROVEN_ERR_INVALID_ARG with the output zeroed; a refusing allocator is PROVEN_ERR_NOMEM; memory is m' KiB from the caller's allocator, wiped before it is freed.",
        "Check a2_check and a2_compute's allocation in crypto/src/argon2.c.");
    {
        proven_byte_t out[64];
        proven_byte_t salt[16] = { 7 };
        struct { proven_argon2_params_t p; proven_size_t out_n, salt_n; } bad[] = {
            { P(64, 1, 0), 32, 16 }, { P(512, 1, 17), 32, 16 }, { P(64, 0, 1), 32, 16 }, { P(64, 1025, 1), 32, 16 },
            { P(7, 1, 1), 32, 16 }, { P(31, 1, 4), 32, 16 }, { P(PROVEN_ARGON2_MEMORY_MAX_KIB + 1, 1, 1), 32, 16 },
            { P(64, 1, 1), 3, 16 }, { P(64, 1, 1), 32, 7 },
        };
        int refused = 0;
        const int nbad = (int)(sizeof bad / sizeof bad[0]);
        for (int i = 0; i < nbad; ++i) {
            memset(out, 0x55, sizeof out);
            if (proven_argon2id(heap, sv("pw"), mv(salt, bad[i].salt_n), none, none, bad[i].p, mm(out, bad[i].out_n)) == PROVEN_ERR_INVALID_ARG &&
                all_zero(out, bad[i].out_n)) refused++;
        }
        PROVEN_TEST_ASSERT(refused == nbad, "lanes 0/17, passes 0/1025, memory under 8 x lanes or over 4 GiB, output 3, salt 7: INVALID_ARG, output zeroed", "");
        static proven_byte_t big[1025];
        PROVEN_TEST_ASSERT(proven_argon2id(heap, sv("pw"), mv(salt, 16), none, none, P(8, 1, 1), mm(big, 1025)) == PROVEN_ERR_INVALID_ARG &&
                           proven_argon2id(heap, mv(NULL, 1), mv(salt, 16), none, none, P(8, 1, 1), mm(out, 32)) == PROVEN_ERR_INVALID_ARG &&
                           proven_argon2id(heap, sv("pw"), mv(salt, 16), mv(NULL, 2), none, P(8, 1, 1), mm(out, 32)) == PROVEN_ERR_INVALID_ARG &&
                           proven_argon2id(heap, sv("pw"), mv(salt, 16), none, none, P(8, 1, 1), mm(NULL, 32)) == PROVEN_ERR_INVALID_ARG &&
                           proven_argon2id((proven_allocator_t){ 0 }, sv("pw"), mv(salt, 16), none, none, P(8, 1, 1), mm(out, 32)) == PROVEN_ERR_INVALID_ARG,
                           "an output of 1025 bytes, null pointers with a size, and an empty allocator are INVALID_ARG", "");

        /* In place: the key derived into the password's own buffer, and into the salt's. */
        proven_byte_t pwbuf[32], sbuf[16], sep[32];
        memset(pwbuf, 0x31, sizeof pwbuf);
        bool inplace = proven_argon2id(heap, mv(pwbuf, 32), mv(salt, 16), none, none, P(64, 2, 2), mm(sep, 32)) == PROVEN_OK &&
                       proven_argon2id(heap, mv(pwbuf, 32), mv(salt, 16), none, none, P(64, 2, 2), mm(pwbuf, 32)) == PROVEN_OK &&
                       memcmp(pwbuf, sep, 32) == 0;
        memset(pwbuf, 0x31, sizeof pwbuf);
        memcpy(sbuf, salt, 16);
        inplace = inplace && proven_argon2id(heap, mv(pwbuf, 32), mv(sbuf, 16), none, none, P(64, 2, 2), mm(sbuf, 16)) == PROVEN_OK &&
                  memcmp(sbuf, sep, 16) != 0;
        proven_byte_t sep16[16];
        inplace = inplace && proven_argon2id(heap, mv(pwbuf, 32), mv(salt, 16), none, none, P(64, 2, 2), mm(sep16, 16)) == PROVEN_OK &&
                  memcmp(sbuf, sep16, 16) == 0;
        PROVEN_TEST_ASSERT(inplace, "a key derived into the password's or the salt's own buffer equals one derived into another buffer", "out was written before the inputs were read");

        track_t t;
        proven_allocator_t ta = tr_make(&t);
        PROVEN_TEST_ASSERT(proven_argon2id(ta, sv("pw"), mv(salt, 16), none, none, P(103, 2, 3), mm(out, 32)) == PROVEN_OK &&
                           t.allocs == 1 && t.frees == 1 && t.asked == 96u * 1024u && t.unwiped == 0,
                           "103 KiB over 3 lanes asks for 96 KiB once, and frees it wiped", "");
        t.refuse = true;
        memset(out, 0x55, sizeof out);
        PROVEN_TEST_ASSERT(proven_argon2id(ta, sv("pw"), mv(salt, 16), none, none, P(64, 1, 1), mm(out, 32)) == PROVEN_ERR_NOMEM && all_zero(out, 32),
                           "a refusing allocator is PROVEN_ERR_NOMEM, output zeroed", "");
        t.asked = 0;
        proven_err_t e = proven_argon2id(ta, sv("pw"), mv(salt, 16), none, none, P(PROVEN_ARGON2_MEMORY_MAX_KIB, 1, 1), mm(out, 32));
        if (sizeof(proven_size_t) > 4)
            PROVEN_TEST_ASSERT(e == PROVEN_ERR_NOMEM && t.asked == (proven_size_t)4 << 30, "the 4 GiB limit is accepted and asked for whole (refused here)", "");
        else
            PROVEN_TEST_ASSERT(e == PROVEN_ERR_OVERFLOW && t.asked == 0, "on a 32-bit build 4 GiB is PROVEN_ERR_OVERFLOW, nothing asked", "");
    }

    PROVEN_TEST_SECTION("Argon2id, PHC strings", "Malformed, other-variant and out-of-limit strings are refused with the documented codes; a secret is needed again; a short buffer is PROVEN_ERR_OUT_OF_BOUNDS.",
        "Check proven_argon2id_phc_verify's parser and a2_unb64 in crypto/src/argon2.c.");
    {
        const char *good = "$argon2id$v=19$m=256,t=2,p=1$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4";
        PROVEN_TEST_ASSERT(proven_argon2id_phc_verify(heap, sv("password"), none, sv(good), NULL) == PROVEN_OK,
                           "the base case verifies", "");
        static const char *const malformed[] = {
            "",
            "$argon2i$v=19$m=256,t=2,p=1$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4",
            "$argon2d$v=19$m=256,t=2,p=1$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4",
            "$argon2id$v=16$m=256,t=2,p=1$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4",
            "$argon2id$m=256,t=2,p=1$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4",
            "$argon2id$v=19$m=0256,t=2,p=1$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4",
            "$argon2id$v=19$m=+256,t=2,p=1$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4",
            "$argon2id$v=19$t=2,m=256,p=1$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4",
            "$argon2id$v=19$m=256,t=2,p=1,data=YWQ$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4",
            "$argon2id$v=19$m=4294967296,t=2,p=1$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4",
            "$argon2id$v=19$m=256,t=2,p=1$c29tZXNhbHQ=$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4",
            "$argon2id$v=19$m=256,t=2,p=1$c29tZXNhbHR$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4",
            "$argon2id$v=19$m=256,t=2,p=1$c29tZXNhbHQ$nf65EOgLrQMR_uIPnA4rEsF5h7TKyQwu9U1bMCHGi-4",
            "$argon2id$v=19$m=256,t=2,p=1$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4=",
            "$argon2id$v=19$m=256,t=2,p=1$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4$",
            "$argon2id$v=19$m=256,t=2,p=1$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4 ",
            "$argon2id$v=19$m=256,t=2,p=1$$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4",
            "$argon2id$v=19$m=256,t=2,p=1$c29tZXNhbHQ",
            "$argon2id$v=19$m=256,t=2,p=1$c29tZXNhbHQ$",
            "$argon2id$v=19$m=256,t=2,p=1$c29tZXNhbHQ$n",
        };
        int fmt = 0;
        const int nmal = (int)(sizeof malformed / sizeof malformed[0]);
        for (int i = 0; i < nmal; ++i) {
            if (proven_argon2id_phc_verify(heap, sv("password"), none, sv(malformed[i]), NULL) == PROVEN_ERR_INVALID_FORMAT) fmt++;
            else fprintf(stderr, "malformed string %d not refused as INVALID_FORMAT\n", i);
        }
        PROVEN_TEST_ASSERT(fmt == nmal, "other variants and versions, a missing version, leading zeros, signs, reordered or extra parameters, padding, URL-safe or non-canonical Base64, trailing bytes and missing parts are INVALID_FORMAT", "");

        static const char *const over[] = {
            "$argon2id$v=19$m=256,t=2,p=17$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4",
            "$argon2id$v=19$m=256,t=1025,p=1$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4",
            "$argon2id$v=19$m=4194305,t=2,p=1$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4",
            "$argon2id$v=19$m=7,t=2,p=1$c29tZXNhbHQ$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4",
            "$argon2id$v=19$m=256,t=2,p=1$c29tZXNhbA$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4",
            "$argon2id$v=19$m=256,t=2,p=1$c29tZXNhbHQ$nf65",
        };
        int arg = 0;
        const int nover = (int)(sizeof over / sizeof over[0]);
        for (int i = 0; i < nover; ++i)
            if (proven_argon2id_phc_verify(heap, sv("password"), none, sv(over[i]), NULL) == PROVEN_ERR_INVALID_ARG) arg++;
        /* A salt of 65 bytes, and a hash of 1025. */
        char longs[PROVEN_ARGON2_PHC_MAX * 2];
        snprintf(longs, sizeof longs, "$argon2id$v=19$m=256,t=2,p=1$%.87s$nf65EOgLrQMR/uIPnA4rEsF5h7TKyQwu9U1bMCHGi/4",
                 "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
        if (proven_argon2id_phc_verify(heap, sv("password"), none, sv(longs), NULL) == PROVEN_ERR_INVALID_ARG) arg++;
        int n = snprintf(longs, sizeof longs, "$argon2id$v=19$m=256,t=2,p=1$c29tZXNhbHQ$");
        for (int i = 0; i < 1367; ++i) longs[n + i] = 'A';
        longs[n + 1367] = 0;
        if (proven_argon2id_phc_verify(heap, sv("password"), none, sv(longs), NULL) == PROVEN_ERR_INVALID_ARG) arg++;
        PROVEN_TEST_ASSERT(arg == nover + 2, "17 lanes, 1025 passes, memory over 4 GiB or under 8 KiB, a 7-byte salt, a 3-byte hash, a 65-byte salt and a 1025-byte hash are INVALID_ARG", "");

        /* The caller's cap: within the library's limits, refused before any memory is taken. */
        track_t tc;
        proven_allocator_t tca = tr_make(&tc);
        const char *cost = "$argon2id$v=19$m=256,t=2,p=2$c29tZXNhbHQ$bQk8UB/VmZZF4Oo79iDXuL5/0ttZwg2f/5U52iv1cDc";
        bool capped =
            proven_argon2id_phc_verify(tca, sv("password"), none, sv(cost), &(proven_argon2_params_t){ .memory_kib = 255 }) == PROVEN_ERR_LIMIT &&
            proven_argon2id_phc_verify(tca, sv("password"), none, sv(cost), &(proven_argon2_params_t){ .passes = 1 }) == PROVEN_ERR_LIMIT &&
            proven_argon2id_phc_verify(tca, sv("password"), none, sv(cost), &(proven_argon2_params_t){ .lanes = 1 }) == PROVEN_ERR_LIMIT &&
            tc.allocs == 0 &&
            proven_argon2id_phc_verify(tca, sv("password"), none, sv(cost), &(proven_argon2_params_t){ 256, 2, 2 }) == PROVEN_OK &&
            proven_argon2id_phc_verify(tca, sv("password"), none, sv(cost), &(proven_argon2_params_t){ 0 }) == PROVEN_OK &&
            tc.allocs == 2 &&
            proven_argon2id_phc_verify(tca, sv("password"), none, sv(over[0]), &(proven_argon2_params_t){ .lanes = 1 }) == PROVEN_ERR_INVALID_ARG;
        PROVEN_TEST_ASSERT(capped, "a cost over the caller's memory, passes or lanes is PROVEN_ERR_LIMIT with nothing allocated; at the cap, or with no field set, it verifies; outside the library's limits stays INVALID_ARG", "");

        char text[PROVEN_ARGON2_PHC_MAX];
        proven_size_t w = 99;
        proven_byte_t sec[4] = { 1, 2, 3, 4 };
        PROVEN_TEST_ASSERT(proven_argon2id_phc_hash(heap, sv("pw"), sv("saltsalt"), mv(sec, 4), P(64, 1, 1), 32, mm(text, sizeof text), &w) == PROVEN_OK &&
                           w == strlen(text) &&
                           proven_argon2id_phc_verify(heap, sv("pw"), mv(sec, 4), mv(text, w), NULL) == PROVEN_OK &&
                           proven_argon2id_phc_verify(heap, sv("pw"), none, mv(text, w), NULL) == PROVEN_ERR_UNTRUSTED,
                           "a string hashed with a secret verifies with it, and not without", "");
        proven_size_t need = w;
        PROVEN_TEST_ASSERT(proven_argon2id_phc_hash(heap, sv("pw"), sv("saltsalt"), none, P(64, 1, 1), 32, mm(text, need), &w) == PROVEN_ERR_OUT_OF_BOUNDS &&
                           w == 0 && text[0] == 0 &&
                           proven_argon2id_phc_hash(heap, sv("pw"), sv("saltsalt"), none, P(64, 1, 1), 32, mm(text, need + 1), &w) == PROVEN_OK && w == need,
                           "a buffer without room for the NUL is OUT_OF_BOUNDS and left empty; one byte more is enough", "");
        static proven_byte_t salt65[65];
        PROVEN_TEST_ASSERT(proven_argon2id_phc_hash(heap, sv("pw"), mv(salt65, 65), none, P(64, 1, 1), 32, mm(text, sizeof text), &w) == PROVEN_ERR_INVALID_ARG &&
                           proven_argon2id_phc_hash(heap, sv("pw"), mv(salt65, 64), none, P(8, 1, 1), 1024, mm(text, sizeof text), &w) == PROVEN_OK &&
                           w + 1 <= PROVEN_ARGON2_PHC_MAX &&
                           proven_argon2id_phc_verify(heap, sv("pw"), none, mv(text, w), NULL) == PROVEN_OK,
                           "a 65-byte salt is INVALID_ARG; the longest salt and hash fit PROVEN_ARGON2_PHC_MAX and verify", "");
    }

    PROVEN_TEST_PASS("BLAKE2b and Argon2id behave as documented.");
    return 0;
}
