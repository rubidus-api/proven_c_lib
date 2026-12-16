/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include "../src/proven/proven_internal_crc.h"
#include <string.h>

/*
 * Written from the four algorithms' OWN specifications, before proven/hash.c was
 * implemented (TESTING.md section 5.1). Every expected value below is an official
 * known-answer vector - the differential oracle a hash function is judged against - so
 * this test is not "does the code agree with itself" but "does the code agree with the
 * standard the rest of the world implements". That is exactly the case where writing the
 * test first is not a discipline you impose but the natural thing to do: the answers exist
 * before the code does.
 *
 *   FNV-1a 64  - the canonical FNV reference vectors.
 *   SipHash-2-4 - the reference vectors from Aumasson & Bernstein's paper (key = 00..0f,
 *                 message = 00..len-1), read as the little-endian u64 the reference emits.
 *   CRC-32/IEEE - the check value 0xCBF43926 for "123456789" that every CRC-32 shares,
 *                 plus a few more.
 *   SHA-256    - the FIPS 180-4 examples, including the million-'a' vector.
 */

static proven_mem_view_t sv(const char *s) {
    return (proven_mem_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) };
}

static bool hex_eq(const proven_byte_t *bytes, proven_size_t n, const char *hex) {
    if (strlen(hex) != n * 2u) return false;
    static const char *d = "0123456789abcdef";
    for (proven_size_t i = 0; i < n; ++i) {
        char hi = d[bytes[i] >> 4], lo = d[bytes[i] & 0xf];
        if (hex[i * 2] != hi || hex[i * 2 + 1] != lo) return false;
    }
    return true;
}

int main(void) {
    PROVEN_TEST_SUITE("hashing, by use case",
        "FNV-1a and SipHash for tables, CRC-32 for corruption, SHA-256 for fingerprinting - each against its own official vectors.",
        "Inspect src/proven/hash.c. A mismatch here means the implementation does not agree with the standard, not merely with itself.");

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("FNV-1a 64: the canonical reference vectors",
        "A fast table hash is only useful if it is the fast table hash everyone means by FNV-1a.",
        "Offset basis 0xcbf29ce484222325, prime 0x100000001b3, xor-then-multiply.");
    // ---------------------------------------------------------------
    PROVEN_TEST_ASSERT(proven_hash_bytes(sv("")) == 0xcbf29ce484222325ull,
        "FNV-1a of the empty input is the offset basis", "");
    PROVEN_TEST_ASSERT(proven_hash_bytes(sv("a")) == 0xaf63dc4c8601ec8cull,
        "FNV-1a of \"a\"", "");
    PROVEN_TEST_ASSERT(proven_hash_bytes(sv("foobar")) == 0x85944171f73967e8ull,
        "FNV-1a of \"foobar\"", "");

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("SipHash-2-4: the reference vectors, and the property that matters",
        "The output must match the paper's vectors, and a change of key must change the output - that is what an attacker cannot get around.",
        "Key = bytes 00..0f; message for length L = bytes 00..L-1; result read as a little-endian u64.");
    // ---------------------------------------------------------------
    {
        proven_byte_t key[16];
        for (int i = 0; i < 16; ++i) key[i] = (proven_byte_t)i;
        proven_byte_t msg[16];
        for (int i = 0; i < 16; ++i) msg[i] = (proven_byte_t)i;

        struct { proven_size_t len; proven_u64 want; } v[] = {
            { 0,  0x726fdb47dd0e0e31ull },
            { 1,  0x74f839c593dc67fdull },
            { 7,  0xab0200f58b01d137ull },
            { 8,  0x93f5f5799a932462ull },
            { 15, 0xa129ca6149be45e5ull },
        };
        for (proven_size_t i = 0; i < sizeof v / sizeof v[0]; ++i) {
            proven_u64 got = proven_hash_keyed((proven_mem_view_t){ .ptr = msg, .size = v[i].len }, key);
            PROVEN_TEST_ASSERT(got == v[i].want,
                "SipHash-2-4 must match the reference vector for this length",
                "A mismatch means the round count, the finalization, or the byte order is wrong.");
        }

        /* The security property, in the small: a different key gives a different hash. */
        proven_byte_t key2[16];
        memcpy(key2, key, 16);
        key2[0] ^= 0xff;
        PROVEN_TEST_ASSERT(proven_hash_keyed(sv("collide me"), key) !=
                           proven_hash_keyed(sv("collide me"), key2),
            "the same input under two different keys must not hash the same",
            "If the key does not affect the output, it is not keyed, and an attacker does not need it.");
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("CRC-32: the check value everyone shares",
        "0xCBF43926 for \"123456789\" is THE CRC-32 sanity value; if it matches, the polynomial, the reflection, and the final xor are all right.",
        "IEEE 802.3 / zlib: poly 0xEDB88320 reflected, init and xor-out 0xFFFFFFFF.");
    // ---------------------------------------------------------------
    PROVEN_TEST_ASSERT(proven_crc32(sv("")) == 0x00000000u,
        "CRC-32 of the empty input is 0", "");
    PROVEN_TEST_ASSERT(proven_crc32(sv("a")) == 0xe8b7be43u,
        "CRC-32 of \"a\"", "");
    PROVEN_TEST_ASSERT(proven_crc32(sv("abc")) == 0x352441c2u,
        "CRC-32 of \"abc\"", "");
    PROVEN_TEST_ASSERT(proven_crc32(sv("123456789")) == 0xcbf43926u,
        "CRC-32 of \"123456789\" is the standard check value 0xCBF43926",
        "Every conforming CRC-32 produces this. If it does not, the implementation is not CRC-32/IEEE.");
    PROVEN_TEST_ASSERT(proven_crc32(sv("The quick brown fox jumps over the lazy dog")) == 0x414fa339u,
        "CRC-32 of the pangram", "");

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("CRC-32 streaming equals CRC-32 over the concatenation",
        "A checksum you can feed a stream to is only correct if splitting the stream does not change the answer.",
        "Start from 0, fold each chunk, and the result must equal the one-shot over the whole.");
    // ---------------------------------------------------------------
    {
        const char *whole = "123456789";
        proven_u32 streamed = proven_crc32_update(0, sv("123"));
        streamed = proven_crc32_update(streamed, sv("456"));
        streamed = proven_crc32_update(streamed, sv("789"));
        PROVEN_TEST_ASSERT(streamed == proven_crc32(sv(whole)),
            "CRC-32 fed in three chunks equals CRC-32 of the whole",
            "If it does not, the running value is not being carried correctly between chunks.");
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("CRC-32 eight bytes at a time agrees with one byte at a time",
        "RFC-0009 P-101: inputs of 8 bytes or more go through the slicing-by-8 loop, the tail and one-byte updates through the single table. Fed one byte per call, every input takes only the single-table path, so the two must agree for every length, alignment and split.",
        "A mismatch at length 8+ is a slice table or its index; one only at some offsets is the byte assembly of the 32-bit word.");
    // ---------------------------------------------------------------
    {
        proven_byte_t buf[1100];
        proven_u64 s = 0x0123456789abcdefull;
        for (size_t i = 0; i < sizeof buf; ++i) {
            s ^= s << 13; s ^= s >> 7; s ^= s << 17;
            buf[i] = (proven_byte_t)s;
        }
        int bad = 0;
        for (size_t off = 0; off < 8; ++off) {
            for (size_t len = 0; off + len <= sizeof buf && len <= 1090; len += (len < 40 ? 1 : 37)) {
                proven_mem_view_t v = { buf + off, len };
                proven_u32 bytewise = 0;
                for (size_t i = 0; i < len; ++i) bytewise = proven_crc32_update(bytewise, (proven_mem_view_t){ buf + off + i, 1 });
                proven_u32 split = proven_crc32_update(proven_crc32_update(0, (proven_mem_view_t){ buf + off, len / 3 }),
                                                       (proven_mem_view_t){ buf + off + len / 3, len - len / 3 });
                if (proven_crc32(v) != bytewise || split != bytewise) ++bad;
            }
        }
        PROVEN_TEST_ASSERT(bad == 0, "every length, offset and split agrees with the bytewise CRC", "");
        /* An outside vector long enough for the eight-byte loop: five slicing steps, then a
         * four-byte tail. */
        PROVEN_TEST_ASSERT(proven_crc32(sv("The quick brown fox jumps over the lazy dog.")) == 0x519025e9u,
            "the 44-byte fox with its period (zlib: 0x519025e9)", "");
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("CRC-32 folded by carry-less multiply agrees with the tables",
        "Where the processor has PCLMULQDQ or PMULL, inputs of 64 bytes or more are folded 16 bytes at a time and the last 16 left to the tables. For every length to 1,100, every offset to 15, and a split, the folded CRC must equal the tables' (the switch keeps them on the tables).",
        "Check the constants CRC32_FOLD and crc32_fold in src/proven/hash.c, and proven_sys_crc_fold in platform/proven_sys_crc.c.");
    // ---------------------------------------------------------------
    {
        static proven_byte_t buf[1120];
        proven_u64 s = 0x9e3779b97f4a7c15ull;
        for (size_t i = 0; i < sizeof buf; ++i) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; buf[i] = (proven_byte_t)(s >> 24); }
        static proven_u32 tables[16][1101];
        proven_crc_force_portable_(true);
        const bool soft_now = !proven_crc_is_hardware_();
        for (size_t off = 0; off < 16; ++off)
            for (size_t len = 0; len <= 1100; ++len) tables[off][len] = proven_crc32_update(0x5a5a5a5au, (proven_mem_view_t){ buf + off, len });
        proven_crc_force_portable_(false);
        const bool hw = proven_crc_is_hardware_();
        int bad = 0;
        for (size_t off = 0; off < 16; ++off) {
            for (size_t len = 0; len <= 1100; ++len) {
                const proven_u32 one = proven_crc32_update(0x5a5a5a5au, (proven_mem_view_t){ buf + off, len });
                const proven_size_t cut = len * 2 / 5;
                const proven_u32 two = proven_crc32_update(proven_crc32_update(0x5a5a5a5au, (proven_mem_view_t){ buf + off, cut }),
                                                           (proven_mem_view_t){ buf + off + cut, len - cut });
                if (one != tables[off][len] || two != tables[off][len]) ++bad;
            }
        }
        PROVEN_TEST_ASSERT(soft_now && bad == 0, hw ? "folded (this processor has the instruction): every length, offset and split agrees with the tables"
                                                    : "no carry-less multiply here: the tables alone, every length, offset and split", "");
#if (defined(__x86_64__) || defined(__i386__)) && (defined(__GNUC__) || defined(__clang__))
        __builtin_cpu_init();
        PROVEN_TEST_ASSERT(hw == (__builtin_cpu_supports("pclmul") != 0),
            "on x86 the folding is taken exactly when the processor has PCLMULQDQ: its self-test passed",
            "False with PCLMULQDQ present: the self-test in crc_clmul found the folding wrong and fell back to the tables.");
#endif
        for (size_t i = 0; i < 1024; ++i) buf[i] = (proven_byte_t)i;
        PROVEN_TEST_ASSERT(proven_crc32((proven_mem_view_t){ buf, 1024 }) == 0xb70b4c26u, "bytes 0 to 255 four times: zlib's answer", "");
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("CRC-64/XZ: the check xz writes",
        "ECMA-182 reflected, register started and ended inverted. The vectors are the ones Python's lzma writes into .xz files (CHECK_CRC64); then streaming, and the tables against the folding for every length to 1,100 and offset to 15.",
        "Check crc64_tables.h, crc64_soft, CRC64_FOLD and crc64_fold in src/proven/hash.c.");
    // ---------------------------------------------------------------
    {
        PROVEN_TEST_ASSERT(proven_crc64(sv("")) == 0, "CRC-64 of the empty input is 0", "");
        PROVEN_TEST_ASSERT(proven_crc64(sv("a")) == 0x330284772e652b05ull, "CRC-64 of \"a\"", "");
        PROVEN_TEST_ASSERT(proven_crc64(sv("123456789")) == 0x995dc9bbdf1939faull, "CRC-64/XZ of \"123456789\" is the check value 0x995DC9BBDF1939FA", "");
        PROVEN_TEST_ASSERT(proven_crc64(sv("The quick brown fox jumps over the lazy dog")) == 0x5b5eb8c2e54aa1c4ull, "CRC-64 of the pangram", "");
        proven_u64 streamed = proven_crc64_update(proven_crc64_update(proven_crc64_update(0, sv("123")), sv("456")), sv("789"));
        PROVEN_TEST_ASSERT(streamed == 0x995dc9bbdf1939faull, "fed in three chunks, the same", "");
        static proven_byte_t buf[1120];
        proven_u64 s = 0x2545f4914f6cdd1dull;
        for (size_t i = 0; i < sizeof buf; ++i) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; buf[i] = (proven_byte_t)(s >> 32); }
        static proven_u64 tables[16][1101];
        proven_crc_force_portable_(true);
        for (size_t off = 0; off < 16; ++off)
            for (size_t len = 0; len <= 1100; ++len) tables[off][len] = proven_crc64_update(0xa5a5a5a55a5a5a5aull, (proven_mem_view_t){ buf + off, len });
        int bad = 0;
        for (size_t off = 0; off < 16; ++off)
            for (size_t len = 0; len <= 1100; ++len) {
                proven_u64 bytewise = 0xa5a5a5a55a5a5a5aull;
                if (len % 97 == 0 || len < 20)
                    for (size_t i = 0; i < len; ++i) bytewise = proven_crc64_update(bytewise, (proven_mem_view_t){ buf + off + i, 1 });
                else bytewise = tables[off][len];
                if (bytewise != tables[off][len]) ++bad;
            }
        proven_crc_force_portable_(false);
        for (size_t off = 0; off < 16; ++off)
            for (size_t len = 0; len <= 1100; ++len) {
                const proven_size_t cut = len / 3;
                const proven_u64 one = proven_crc64_update(0xa5a5a5a55a5a5a5aull, (proven_mem_view_t){ buf + off, len });
                const proven_u64 two = proven_crc64_update(proven_crc64_update(0xa5a5a5a55a5a5a5aull, (proven_mem_view_t){ buf + off, cut }),
                                                           (proven_mem_view_t){ buf + off + cut, len - cut });
                if (one != tables[off][len] || two != tables[off][len]) ++bad;
            }
        PROVEN_TEST_ASSERT(bad == 0, "eight bytes at a time against one, and the folding (where there is one) against the tables: every length, offset and split", "");
        for (size_t i = 0; i < 1024; ++i) buf[i] = (proven_byte_t)i;
        PROVEN_TEST_ASSERT(proven_crc64((proven_mem_view_t){ buf, 1024 }) == 0xd51fb58dc789c400ull, "bytes 0 to 255 four times: lzma's answer", "");
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("SHA-256: the FIPS 180-4 vectors",
        "The digest that is safe to fingerprint content with must be THE SHA-256, bit for bit.",
        "Empty, \"abc\", the 56-byte example, and the million-'a' vector.");
    // ---------------------------------------------------------------
    {
        proven_byte_t d[PROVEN_SHA256_SIZE];

        proven_sha256(sv(""), d);
        PROVEN_TEST_ASSERT(hex_eq(d, sizeof d,
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"),
            "SHA-256 of the empty input", "");

        proven_sha256(sv("abc"), d);
        PROVEN_TEST_ASSERT(hex_eq(d, sizeof d,
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"),
            "SHA-256 of \"abc\"", "");

        proven_sha256(sv("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"), d);
        PROVEN_TEST_ASSERT(hex_eq(d, sizeof d,
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"),
            "SHA-256 of the 56-byte FIPS example (crosses the block/length-padding boundary)", "");

        /* One million 'a', fed in awkward chunks: the digest depends only on the bytes,
         * not on how they were split, and a length that pushes into a second padding block
         * is exactly where a length-counter bug hides. */
        proven_sha256_t ctx;
        proven_sha256_init(&ctx);
        proven_byte_t chunk[997];
        memset(chunk, 'a', sizeof chunk);
        proven_size_t left = 1000000;
        while (left > 0) {
            proven_size_t n = left < sizeof chunk ? left : sizeof chunk;
            proven_sha256_update(&ctx, (proven_mem_view_t){ .ptr = chunk, .size = n });
            left -= n;
        }
        proven_sha256_final(&ctx, d);
        PROVEN_TEST_ASSERT(hex_eq(d, sizeof d,
            "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"),
            "SHA-256 of one million 'a', streamed in 997-byte chunks", "");
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("SHA-256 hex spelling matches sha256sum / git",
        "A fingerprint people paste into logs and filenames is 64 lowercase hex characters.",
        "");
    // ---------------------------------------------------------------
    {
        proven_byte_t d[PROVEN_SHA256_SIZE];
        char hex[65];
        proven_sha256(sv("abc"), d);
        proven_sha256_to_hex(d, hex);
        PROVEN_TEST_ASSERT(strcmp(hex,
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0,
            "the hex spelling of SHA-256(\"abc\") matches what sha256sum prints", "");
        PROVEN_TEST_ASSERT(hex[64] == '\0', "and it is NUL-terminated", "");
    }

    // ---------------------------------------------------------------
    PROVEN_TEST_SECTION("a size>0 view with a NULL pointer is treated as empty, not dereferenced",
        "The mem_view contract says a non-empty view points to valid memory, so this is caller error - but all four functions must handle it the same way rather than three crashing and one not.",
        "SHA-256's update already guarded it; the byte hashes and CRC now do too.");
    // ---------------------------------------------------------------
    {
        proven_mem_view_t nul = { .ptr = NULL, .size = 8 };
        PROVEN_TEST_ASSERT(proven_hash_bytes(nul) == proven_hash_bytes((proven_mem_view_t){NULL, 0}),
            "FNV of a NULL/size-8 view equals FNV of empty", "");
        proven_byte_t key[16] = {0};
        PROVEN_TEST_ASSERT(proven_hash_keyed(nul, key) == proven_hash_keyed((proven_mem_view_t){NULL, 0}, key),
            "SipHash of a NULL/size-8 view equals SipHash of empty", "");
        PROVEN_TEST_ASSERT(proven_crc32(nul) == proven_crc32((proven_mem_view_t){NULL, 0}),
            "CRC-32 of a NULL/size-8 view equals CRC-32 of empty", "");
        proven_byte_t d1[32], d2[32];
        proven_sha256(nul, d1);
        proven_sha256((proven_mem_view_t){NULL, 0}, d2);
        PROVEN_TEST_ASSERT(memcmp(d1, d2, 32) == 0, "SHA-256 likewise", "");
    }

    PROVEN_TEST_SECTION("an empty update mid-block", "{NULL, 0} after a partial block changes nothing (reported by rubrapack's fuzzing, v0.112.0).",
        "proven_sha256_update must return before touching the block for an empty view: under UBSan the old code advanced a NULL pointer.");
    {
        proven_byte_t a[PROVEN_SHA256_SIZE], b[PROVEN_SHA256_SIZE];
        proven_sha256_t c;
        proven_sha256_init(&c);
        proven_sha256_update(&c, (proven_mem_view_t){ (const proven_byte_t *)"abc", 3 });
        proven_sha256_update(&c, (proven_mem_view_t){ NULL, 0 });
        proven_sha256_final(&c, a);
        proven_sha256((proven_mem_view_t){ (const proven_byte_t *)"abc", 3 }, b);
        PROVEN_TEST_ASSERT(memcmp(a, b, sizeof a) == 0, "SHA-256 of \"abc\" with an empty update between", "");
    }

    PROVEN_TEST_SECTION("final wipes the hashing context (D-98)",
        "After *_final returns, no buffered plaintext tail or internal state remains in the context.",
        "Inspect proven_mem_wipe calls in crypto/src/sha2.c.");
    {
        proven_byte_t zero256[sizeof(proven_sha256_t)] = {0};
        proven_sha256_t c256;
        proven_byte_t d256[PROVEN_SHA256_SIZE];
        proven_sha256_init(&c256);
        proven_sha256_update(&c256, sv("secret tail left in block"));
        proven_sha256_final(&c256, d256);
        PROVEN_TEST_ASSERT(memcmp(&c256, zero256, sizeof zero256) == 0, "proven_sha256_final wipes ctx", "");

        proven_byte_t zero512[sizeof(proven_sha512_t)] = {0};
        proven_sha384_t c384;
        proven_byte_t d384[PROVEN_SHA384_SIZE];
        proven_sha384_init(&c384);
        proven_sha384_update(&c384, sv("secret tail left in block"));
        proven_sha384_final(&c384, d384);
        PROVEN_TEST_ASSERT(memcmp(&c384, zero512, sizeof zero512) == 0, "proven_sha384_final wipes ctx", "");

        proven_sha512_t c512;
        proven_byte_t d512[PROVEN_SHA512_SIZE];
        proven_sha512_init(&c512);
        proven_sha512_update(&c512, sv("secret tail left in block"));
        proven_sha512_final(&c512, d512);
        PROVEN_TEST_ASSERT(memcmp(&c512, zero512, sizeof zero512) == 0, "proven_sha512_final wipes ctx", "");
    }

    PROVEN_TEST_PASS("every hash agrees with its own standard's vectors.");
    return 0;
}
