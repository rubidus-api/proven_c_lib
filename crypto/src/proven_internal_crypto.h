/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_INTERNAL_CRYPTO_H
#define PROVEN_INTERNAL_CRYPTO_H

/* The cryptographic primitives under the TLS unit. Internal: nothing here is public API, and
 * the names may change between releases. Tests reach it by path.
 *
 * Rules every function here keeps for data marked SECRET in its comment: no branch on it, no
 * memory index from it, no early exit that depends on it. */

#include "proven/types.h"
#include "proven/memory.h"
#include "proven/aead.h"
#include "proven/mlkem.h"

/* Where secret-derived data becomes public on purpose - a tag that matched, a signature, the
 * fact that a key is in range - the code says so with this. It does nothing in any build of
 * the library; the private constant-time check defines PROVEN_CT_CHECK and then it tells
 * Valgrind that the bytes may be branched on from here. Every use is a claim to review. */
#ifdef PROVEN_CT_CHECK
#include <valgrind/memcheck.h>
#define PROVEN_CT_PUBLIC(p, n) ((void)VALGRIND_MAKE_MEM_DEFINED((p), (n)))
#else
#define PROVEN_CT_PUBLIC(p, n) ((void)(p), (void)(n))
#endif

/* RFC-0068 A-5: a value the compiler cannot see through. Given a mask it can tell is 0 or all ones
 * (made from one secret bit), clang at -O2 turned a selection by it into a choice of address
 * (cmov on two pointers, then a load) - a memory access that depends on the secret. A mask passed
 * through this keeps its AND and OR as written. Every mask made from SECRET data goes through it. */
#if (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__i386__) || defined(__aarch64__) || defined(__arm__) || defined(__riscv))
static inline proven_u64 proven_ct_opaque64_(proven_u64 x) { __asm__("" : "+r"(x)); return x; }
static inline proven_u32 proven_ct_opaque32_(proven_u32 x) { __asm__("" : "+r"(x)); return x; }
#else
static inline proven_u64 proven_ct_opaque64_(proven_u64 x) { volatile proven_u64 v = x; return v; }
static inline proven_u32 proven_ct_opaque32_(proven_u32 x) { volatile proven_u32 v = x; return v; }
#endif
#define PROVEN_CT_OPAQUE(x) _Generic((x), proven_u64: proven_ct_opaque64_, default: proven_ct_opaque32_)(x)

#define PROVEN_CRYPTO_AEAD_KEY_MAX 32
#define PROVEN_CRYPTO_AEAD_NONCE   12
#define PROVEN_CRYPTO_AEAD_TAG     16

/* Tests: true makes P-256 use the general field code instead of its own (the results are the
 * same values); false gives it its own back. */
void proven_crypto_ec_force_general_(bool on);
/* Tests: true makes P-256 use its C code where it would use the assembly (proven_sys_field.h),
 * false gives it the assembly back. Returns whether the build and the processor have it. */
bool proven_crypto_ec_force_c_(bool on);

/* ---- ChaCha20 and Poly1305 (RFC 8439) ---- */

/* XOR `len` bytes of keystream into `out` from `in` (they may be the same), starting at block
 * `counter`. SECRET: key, in. */
void proven_crypto_chacha20(const proven_byte_t key[32], proven_u32 counter, const proven_byte_t nonce[12],
                            const proven_byte_t *in, proven_byte_t *out, proven_size_t len);

/* Tests: 0 forces the portable ChaCha20, 4 or 8 at most that many blocks a call on the vector
 * path (never more than the processor has), -1 the processor's widest again. The width in use. */
int proven_crypto_chacha_force_width(int width);

/* Poly1305's state: three limbs of 44, 44 and 42 bits where the compiler has 128-bit products,
 * five of 26 bits elsewhere - and in the build with 32-bit limbs (PROVEN_CRYPTO_MP_LIMB_BITS=32),
 * so that its gates run the 26-bit code on a 64-bit machine too. */
#if defined(__SIZEOF_INT128__) && !(defined(PROVEN_CRYPTO_MP_LIMB_BITS) && PROVEN_CRYPTO_MP_LIMB_BITS == 32)
#define PROVEN_CRYPTO_POLY1305_64 1
typedef struct {
    proven_u64 r[3];
    proven_u64 h[3];
    proven_u64 pad[2];
    proven_byte_t buf[16];
    proven_size_t buf_len;
} proven_crypto_poly1305_t;
#else
typedef struct {
    proven_u32 r[5];
    proven_u32 h[5];
    proven_u32 pad[4];
    proven_byte_t buf[16];
    proven_size_t buf_len;
} proven_crypto_poly1305_t;
#endif

void proven_crypto_poly1305_init(proven_crypto_poly1305_t *st, const proven_byte_t key[32]);
void proven_crypto_poly1305_update(proven_crypto_poly1305_t *st, const proven_byte_t *m, proven_size_t len);
void proven_crypto_poly1305_final(proven_crypto_poly1305_t *st, proven_byte_t tag[16]);

/* HChaCha20 (draft-irtf-cfrg-xchacha-03 section 2.2), for XChaCha20. */
void proven_crypto_hchacha20(const proven_byte_t key[32], const proven_byte_t in[16], proven_byte_t out[32]);
/* The AEAD of RFC 8439 section 2.8. `out` receives plain.size bytes and may be `plain.ptr`. */
void proven_crypto_chacha20poly1305_seal(const proven_byte_t key[32], const proven_byte_t nonce[12],
                                         proven_mem_view_t aad, proven_mem_view_t plain,
                                         proven_byte_t *out, proven_byte_t tag[16]);
/* False when the tag does not match; `out` is then zeroed, not left with unauthenticated text. */
[[nodiscard]] bool proven_crypto_chacha20poly1305_open(const proven_byte_t key[32], const proven_byte_t nonce[12],
                                                       proven_mem_view_t aad, proven_mem_view_t cipher,
                                                       const proven_byte_t tag[16], proven_byte_t *out);

/* ---- Multi-precision modular arithmetic (Montgomery form), constant-time ---- */

/* Numbers are arrays of limbs, least significant first, `limbs` long for a modulus of that
 * many limbs. A limb is 64 bits where the target is a 64-bit one and the compiler has a
 * 128-bit integer for the product of two (GCC and Clang there), and 32 bits everywhere else,
 * where the product is a 64-bit word. PROVEN_CRYPTO_MP_LIMB_BITS, defined as 32 by the
 * build, takes the narrower one on any target. Sizes are counted in bytes and limbs derived
 * from them, so that a key or a group holds the same numbers with either limb.
 * Every operation takes the same time for the same modulus size whatever the values are,
 * except where a parameter is marked PUBLIC. */
#if !defined(PROVEN_CRYPTO_MP_LIMB_BITS)
#  if defined(__SIZEOF_INT128__) && defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ >= 8
#    define PROVEN_CRYPTO_MP_LIMB_BITS 64
#  else
#    define PROVEN_CRYPTO_MP_LIMB_BITS 32
#  endif
#endif
#if PROVEN_CRYPTO_MP_LIMB_BITS == 64
#  if !defined(__SIZEOF_INT128__)
#    error "PROVEN_CRYPTO_MP_LIMB_BITS 64 needs a compiler with a 128-bit integer"
#  endif
typedef proven_u64 proven_crypto_limb_t;
#elif PROVEN_CRYPTO_MP_LIMB_BITS == 32
typedef proven_u32 proven_crypto_limb_t;
#else
#  error "PROVEN_CRYPTO_MP_LIMB_BITS is 32 or 64"
#endif

/* The table of multiples of P-256's generator that key pairs, ECDSA signatures and
 * verification use: constant data in a program that uses P-256. The build chooses with
 * -DPROVEN_CRYPTO_P256_TABLE=PROVEN_CRYPTO_P256_TABLE_LARGE, or _SMALL; the results are the same. */
#define PROVEN_CRYPTO_P256_TABLE_SMALL 1         /* 1 KiB: 51 doublings and 52 additions */
#define PROVEN_CRYPTO_P256_TABLE_MEDIUM 2        /* 8 KiB, the default: 10 and 44 */
#define PROVEN_CRYPTO_P256_TABLE_LARGE 3         /* 148 KiB: none and 37 */
#if !defined(PROVEN_CRYPTO_P256_TABLE)
#  define PROVEN_CRYPTO_P256_TABLE PROVEN_CRYPTO_P256_TABLE_MEDIUM
#endif
#if PROVEN_CRYPTO_P256_TABLE != PROVEN_CRYPTO_P256_TABLE_SMALL && PROVEN_CRYPTO_P256_TABLE != PROVEN_CRYPTO_P256_TABLE_MEDIUM && \
    PROVEN_CRYPTO_P256_TABLE != PROVEN_CRYPTO_P256_TABLE_LARGE
#  error "PROVEN_CRYPTO_P256_TABLE is PROVEN_CRYPTO_P256_TABLE_SMALL, _MEDIUM or _LARGE"
#endif

#define PROVEN_CRYPTO_MP_LIMB_BYTES (PROVEN_CRYPTO_MP_LIMB_BITS / 8)
/* The limbs that hold a number of `bytes` bytes. */
#define PROVEN_CRYPTO_MP_LIMBS(bytes) (((bytes) + PROVEN_CRYPTO_MP_LIMB_BYTES - 1) / PROVEN_CRYPTO_MP_LIMB_BYTES)
#define PROVEN_CRYPTO_MP_MAX_BYTES 1024          /* moduli up to 8192 bits */
#define PROVEN_CRYPTO_MP_MAX PROVEN_CRYPTO_MP_LIMBS(PROVEN_CRYPTO_MP_MAX_BYTES)

typedef struct {
    proven_size_t limbs;
    proven_size_t bits;                          /* bit length of the modulus */
    proven_crypto_limb_t n0inv;                  /* -n^-1 mod 2^(limb bits) */
    proven_crypto_limb_t n[PROVEN_CRYPTO_MP_MAX];
    proven_crypto_limb_t rr[PROVEN_CRYPTO_MP_MAX]; /* R^2 mod n, R = 2^(limb bits * limbs) */
} proven_crypto_mp_mod_t;

/* For tests: the portable loops from now on, or the assembly (proven_sys_field.h) again. Whether
 * the build and the processor have it. */
bool proven_crypto_mp_force_portable(bool on);

/* The modulus from big-endian bytes. False when it is even, below 3, or too large. */
[[nodiscard]] bool proven_crypto_mp_mod_init(proven_crypto_mp_mod_t *mod, const proven_byte_t *be, proven_size_t len);
/* The same for a SECRET modulus of exactly `len` bytes (8 or more): nothing but its oddness
 * is examined, and `bits` is len * 8 whatever its leading bits are. */
[[nodiscard]] bool proven_crypto_mp_mod_init_secret(proven_crypto_mp_mod_t *mod, const proven_byte_t *be, proven_size_t len);
/* Load big-endian bytes into `limbs` limbs. False when the value does not fit. */
[[nodiscard]] bool proven_crypto_mp_load_be(proven_crypto_limb_t *out, proven_size_t limbs, const proven_byte_t *be, proven_size_t len);
void proven_crypto_mp_store_be(proven_byte_t *out, proven_size_t len, const proven_crypto_limb_t *a, proven_size_t limbs);
/* out = a + b and out = a - b over `limbs` limbs, plain: the carry or the borrow (0 or 1) is returned. */
proven_crypto_limb_t proven_crypto_mp_add_raw(proven_crypto_limb_t *out, const proven_crypto_limb_t *a, const proven_crypto_limb_t *b, proven_size_t limbs);
proven_crypto_limb_t proven_crypto_mp_sub_raw(proven_crypto_limb_t *out, const proven_crypto_limb_t *a, const proven_crypto_limb_t *b, proven_size_t limbs);
/* All-ones when a < b, zero otherwise. */
proven_crypto_limb_t proven_crypto_mp_lt(const proven_crypto_limb_t *a, const proven_crypto_limb_t *b, proven_size_t limbs);
/* All-ones when a is zero. */
proven_crypto_limb_t proven_crypto_mp_is_zero(const proven_crypto_limb_t *a, proven_size_t limbs);
/* All-ones when a equals b. */
proven_crypto_limb_t proven_crypto_mp_eq(const proven_crypto_limb_t *a, const proven_crypto_limb_t *b, proven_size_t limbs);
/* out = mask ? a : b, for a mask of all ones or zero. */
void proven_crypto_mp_select(proven_crypto_limb_t *out, const proven_crypto_limb_t *a, const proven_crypto_limb_t *b, proven_crypto_limb_t mask, proven_size_t limbs);
/* out = a * b / R mod n. Inputs below n; `out` may be either input. */
void proven_crypto_mp_montmul(const proven_crypto_mp_mod_t *mod, proven_crypto_limb_t *out, const proven_crypto_limb_t *a, const proven_crypto_limb_t *b);
/* out = a * a / R mod n, as montmul(a, a) with about three quarters of its multiplications. */
void proven_crypto_mp_montsqr(const proven_crypto_mp_mod_t *mod, proven_crypto_limb_t *out, const proven_crypto_limb_t *a);
void proven_crypto_mp_to_mont(const proven_crypto_mp_mod_t *mod, proven_crypto_limb_t *out, const proven_crypto_limb_t *a);
void proven_crypto_mp_from_mont(const proven_crypto_mp_mod_t *mod, proven_crypto_limb_t *out, const proven_crypto_limb_t *a);
void proven_crypto_mp_add(const proven_crypto_mp_mod_t *mod, proven_crypto_limb_t *out, const proven_crypto_limb_t *a, const proven_crypto_limb_t *b);
void proven_crypto_mp_sub(const proven_crypto_mp_mod_t *mod, proven_crypto_limb_t *out, const proven_crypto_limb_t *a, const proven_crypto_limb_t *b);
/* out = (big-endian value of any length) mod n, a modulus-sized chunk at a time (constant time
 * for a given length). */
void proven_crypto_mp_reduce_be(const proven_crypto_mp_mod_t *mod, proven_crypto_limb_t *out, const proven_byte_t *be, proven_size_t len);
/* out = base^exp mod n, base and out in Montgomery form. The exponent is PUBLIC: its bits
 * decide which multiplications happen, and its leading zeros cost nothing. */
void proven_crypto_mp_pow(const proven_crypto_mp_mod_t *mod, proven_crypto_limb_t *out, const proven_crypto_limb_t *base,
                          const proven_crypto_limb_t *exp, proven_size_t exp_limbs);
/* The largest modulus that proven_crypto_mp_pow_ct accepts: a prime factor of a 4096-bit RSA
 * key, with room for factors of unequal size. Its table is sized by this. */
#define PROVEN_CRYPTO_MP_CT_MAX_BYTES 264
#define PROVEN_CRYPTO_MP_CT_MAX PROVEN_CRYPTO_MP_LIMBS(PROVEN_CRYPTO_MP_CT_MAX_BYTES)
/* out = base^exp mod n, base and out in Montgomery form, for a SECRET exponent - and the
 * modulus may be secret too. `exp` has exactly as many limbs as the modulus, zero-padded: the
 * number of steps depends on the modulus's size alone, never on the exponent's own length or
 * bits (fixed four-bit windows, every table lookup a masked pass over the whole table).
 * False when the modulus has more than PROVEN_CRYPTO_MP_CT_MAX limbs. */
[[nodiscard]] bool proven_crypto_mp_pow_ct(const proven_crypto_mp_mod_t *mod, proven_crypto_limb_t *out, const proven_crypto_limb_t *base, const proven_crypto_limb_t *exp);
/* base^exp for a SECRET exponent of `exp_limbs` limbs (a PUBLIC count) and a public modulus of
 * up to PROVEN_CRYPTO_MP_DH_MAX limbs: finite-field Diffie-Hellman. Base and result in
 * Montgomery form. Its table is 4 KiB of stack. */
#define PROVEN_CRYPTO_MP_DH_MAX_BYTES 512
#define PROVEN_CRYPTO_MP_DH_MAX PROVEN_CRYPTO_MP_LIMBS(PROVEN_CRYPTO_MP_DH_MAX_BYTES)
[[nodiscard]] bool proven_crypto_mp_pow_ct_short(const proven_crypto_mp_mod_t *mod, proven_crypto_limb_t *out, const proven_crypto_limb_t *base, const proven_crypto_limb_t *exp, proven_size_t exp_limbs);
/* out = a * b, a plain product of alen + blen limbs. `out` may not overlap an input. */
void proven_crypto_mp_mul(proven_crypto_limb_t *out, const proven_crypto_limb_t *a, proven_size_t alen, const proven_crypto_limb_t *b, proven_size_t blen);
/* The remainder of a by a small PUBLIC divisor d (not zero). Not constant-time in d. */
proven_u32 proven_crypto_mp_mod_small(const proven_crypto_limb_t *a, proven_size_t limbs, proven_u32 d);
/* out = (1 + k * a) / e for small k and e, where the division is exact. `out` has
 * limbs + 1 limbs. Neither k nor e is secret. */
void proven_crypto_mp_inverse_from(proven_crypto_limb_t *out, const proven_crypto_limb_t *a, proven_size_t limbs, proven_u32 k, proven_u32 e);
/* out = a^-1 mod n for a prime n (Fermat), in Montgomery form. Zero stays zero. The modulus
 * is PUBLIC here: it is used as the exponent of the public exponentiation. */
void proven_crypto_mp_inv_prime(const proven_crypto_mp_mod_t *mod, proven_crypto_limb_t *out, const proven_crypto_limb_t *a);

/* ---- The NIST prime curves P-256 and P-384 ---- */

typedef enum { PROVEN_CRYPTO_EC_P256, PROVEN_CRYPTO_EC_P384 } proven_crypto_ec_curve_t;

#define PROVEN_CRYPTO_EC_MAX_BYTES 48            /* a coordinate or scalar of the larger curve */

/* Bytes in a coordinate or scalar: 32 or 48; 0 for an unknown curve. */
proven_size_t proven_crypto_ec_size(proven_crypto_ec_curve_t curve);

/* The public point (0x04 | X | Y, 1 + 2 * size bytes) of a private scalar (big-endian, size
 * bytes, SECRET). False when the scalar is zero or not below the group order. */
[[nodiscard]] bool proven_crypto_ec_public(proven_crypto_ec_curve_t curve, const proven_byte_t *priv, proven_byte_t *pub_out);

/* ECDH: the X coordinate of priv * peer. False when `peer` is not a valid point of the curve
 * (wrong form, coordinate out of range, not on the curve) or the scalar is out of range. */
[[nodiscard]] bool proven_crypto_ecdh(proven_crypto_ec_curve_t curve, const proven_byte_t *priv,
                                      proven_mem_view_t peer, proven_byte_t *shared_out);

/* ECDSA over a digest, with the deterministic nonce of RFC 6979 computed with HMAC over
 * `hmac_hash` (the hash that produced the digest). `sig_out` receives r | s, 2 * size bytes. */
[[nodiscard]] bool proven_crypto_ecdsa_sign(proven_crypto_ec_curve_t curve, int hmac_hash, const proven_byte_t *priv,
                                            proven_mem_view_t digest, proven_byte_t *sig_out);

/* True when (r, s), each big-endian of any length, is a valid signature of `digest` under the
 * public point `pub`. Nothing here is secret. */
[[nodiscard]] bool proven_crypto_ecdsa_verify(proven_crypto_ec_curve_t curve, proven_mem_view_t pub, proven_mem_view_t digest,
                                              proven_mem_view_t r, proven_mem_view_t s);

/* The same for a signature in its DER form, SEQUENCE { INTEGER r, INTEGER s }, read strictly:
 * minimal lengths, minimal non-negative integers, nothing after the end. */
[[nodiscard]] bool proven_crypto_ecdsa_verify_der(proven_crypto_ec_curve_t curve, proven_mem_view_t pub, proven_mem_view_t digest,
                                                  proven_mem_view_t sig);

/* ---- Curve25519: X25519 (RFC 7748) and Ed25519 (RFC 8032) ---- */

/* out = scalar * u. SECRET: scalar. False when the result is all zeros (the peer sent a point
 * of small order), which a key exchange must refuse. */
[[nodiscard]] bool proven_crypto_x25519(proven_byte_t out[32], const proven_byte_t scalar[32], const proven_byte_t u[32]);
/* Tests: true makes X25519 use its C code where it would use the assembly, false gives it the
 * assembly back. Returns whether the build and the processor have it. */
bool proven_crypto_25519_force_c_(bool on);
/* Curve25519's product and square in assembly against the C field, for any a and b of 256 bits, the
 * lowest word first: 1 the same modulo p, 0 not, -1 where there is no assembly. */
[[nodiscard]] int proven_crypto_25519_test_asm(const proven_u64 a[4], const proven_u64 b[4]);
void proven_crypto_x25519_public(proven_byte_t out[32], const proven_byte_t scalar[32]);

/* The public key of a 32-byte seed (SECRET). */
void proven_crypto_ed25519_public(proven_byte_t pub[32], const proven_byte_t seed[32]);
void proven_crypto_ed25519_sign(proven_byte_t sig[64], const proven_byte_t seed[32], const proven_byte_t pub[32],
                                proven_mem_view_t msg);
/* Refuses S not below the group order, a public key or R that is not a canonical encoding of a
 * point, and of course a signature that does not verify. */
[[nodiscard]] bool proven_crypto_ed25519_verify(const proven_byte_t pub[32], proven_mem_view_t msg, const proven_byte_t sig[64]);
/* For the suite: the base point's table against the general multiplication, entry by entry;
 * k B by the table and by the general walk; and verification's variable-time s B + k Q against
 * the constant-time code. Scalars below L, 32 bytes little-endian; Q encoded. */
[[nodiscard]] bool proven_crypto_ed25519_test_table(void);
[[nodiscard]] bool proven_crypto_ed25519_test_base_mul(const proven_byte_t k_le[32]);
[[nodiscard]] bool proven_crypto_ed25519_test_mul2(const proven_byte_t s_le[32], const proven_byte_t k_le[32], const proven_byte_t q_enc[32]);

/* ---- ristretto255 (RFC 9496), for OPAQUE (RFC-0085): a group of prime order L ----
 *
 * Elements are their 32-byte encodings, scalars 32 bytes little-endian; two elements are equal
 * when their encodings are. Outputs may be inputs. */

/* An element from 64 uniformly random or hashed bytes (SECRET). */
void proven_crypto_ristretto255_from_uniform(proven_byte_t out[32], const proven_byte_t b[64]);
/* k times the generator, for any 256-bit k (SECRET). A multiple of L gives the identity, 32 zeros. */
void proven_crypto_ristretto255_mul_base(proven_byte_t out[32], const proven_byte_t k[32]);
/* k p, for any 256-bit k (SECRET). False, and zeros, when `p` is not the encoding of an element
 * or the product is the identity: `p` was the identity, or k is a multiple of L. */
[[nodiscard]] bool proven_crypto_ristretto255_mul(proven_byte_t out[32], const proven_byte_t k[32], const proven_byte_t p[32]);
/* 64 bytes modulo L, and 1 / k modulo L (0 for a multiple of L). SECRET. */
void proven_crypto_ristretto255_scalar_reduce(proven_byte_t out[32], const proven_byte_t b[64]);
void proven_crypto_ristretto255_scalar_invert(proven_byte_t out[32], const proven_byte_t k[32]);
/* For the suite: the constants against their definitions; SQRT_RATIO_M1 (r, and whether u / v
 * is a square); every point of the element `s`, scaled by `z` (not zero) too, encodes to `s`. */
[[nodiscard]] bool proven_crypto_ristretto255_test_constants(void);
[[nodiscard]] bool proven_crypto_ristretto255_test_sqrt_ratio(proven_byte_t r[32], const proven_byte_t u[32], const proven_byte_t v[32]);
[[nodiscard]] bool proven_crypto_ristretto255_test_coset(const proven_byte_t s[32], const proven_byte_t z[32]);

/* ---- the OPRF (RFC 9497, mode 0, ristretto255-SHA512), for OPAQUE (RFC-0085) ----
 *
 * The client gets F(key, input) without the server seeing the input or the client the key:
 * client blind, server proven_crypto_ristretto255_mul(evaluated, key, blinded) - the RFC's
 * BlindEvaluate, which refuses what is not an element - and client finalize. False means outputs of
 * zeros. SECRET: input, blind, seed, key and output, but not the lengths. Outputs may be inputs. */
#define PROVEN_CRYPTO_OPRF_MAX ((proven_size_t)65535)      /* bytes of an input or an info */

/* `blind` is a scalar the caller draws: 64 random bytes through scalar_reduce, new each time. False
 * for a longer input, a blind that is zero, and an input whose element is the identity (nobody knows one). */
[[nodiscard]] bool proven_crypto_oprf_blind(proven_byte_t blinded[32], const proven_byte_t blind[32], proven_mem_view_t input);
/* With the same input and blind. False when `evaluated` is not an element or is the identity too. */
[[nodiscard]] bool proven_crypto_oprf_finalize(proven_byte_t out[64], proven_mem_view_t input, const proven_byte_t blind[32],
                                               const proven_byte_t evaluated[32]);
/* A key and its public element from a seed and a public `info`. False for a longer info. */
[[nodiscard]] bool proven_crypto_oprf_derive_key_pair(proven_byte_t sk[32], proven_byte_t pk[32], const proven_byte_t seed[32],
                                                      proven_mem_view_t info);

/* The hash block functions tls_legacy.c's constant-time record MAC uses are public since v0.111.0:
 * proven_sha256_compress and proven_sha512_compress (hash.h), proven_sha1_compress and
 * proven_md5_compress (hash_legacy.h). */

/* A test hook: SHA-256 on the portable code from now on (true), or on the processor's instructions
 * where it has them (false). Returns whether it has them. */
bool proven_crypto_sha256_force_portable(bool on);

/* ---- AES-GCM (NIST SP 800-38D), 96-bit nonces ---- */

/* Two implementations behind one interface. The portable one is bitsliced: the S-box is
 * computed (an inversion in GF(2^8)) with boolean operations over bit planes, never looked up,
 * and GHASH multiplies bit by bit under masks. The hardware one (platform/proven_sys_aes.c)
 * uses the AES and carry-less multiply instructions where the processor has them, chosen at
 * run time. There is no table-driven AES here in any configuration. */
/* The contexts are aead.h's public types (since v0.111.0): rounds 10, 12 or 14; hw; one_pass -
 * the hardware path seals and opens in one pass (RFC-0023); rk the round keys as bytes; h the
 * GHASH key; hpow H^2..H^8 in the one-pass code's form, when one_pass, zeros otherwise.
 * proven_crypto_aes_t is the block cipher alone, with no GHASH key: QUIC's header protection. */
typedef proven_aes_gcm_t proven_crypto_aes_gcm_t;
typedef proven_aes_t proven_crypto_aes_t;

/* key_len is 16 or 32. False otherwise. SECRET: key. */
[[nodiscard]] bool proven_crypto_aes_init(proven_crypto_aes_t *ctx, const proven_byte_t *key, proven_size_t key_len);
void proven_crypto_aes_block(const proven_crypto_aes_t *ctx, const proven_byte_t in[16], proven_byte_t out[16]);
/* CTR: XOR `len` bytes with the keystream of nonce || be32(counter), be32(counter + 1), ...
 * (the caller keeps the 32-bit counter from wrapping inside one call); `in` may be `out`. On
 * the processor's instructions where the key was prepared for them, else bitsliced. */
void proven_crypto_aes_ctr(const proven_crypto_aes_t *ctx, const proven_byte_t nonce[12], proven_u32 counter,
                           const proven_byte_t *in, proven_byte_t *out, proven_size_t len);

/* key_len is 16 or 32. False otherwise. SECRET: key. */
[[nodiscard]] bool proven_crypto_aes_gcm_init(proven_crypto_aes_gcm_t *ctx, const proven_byte_t *key, proven_size_t key_len);
void proven_crypto_aes_gcm_seal(const proven_crypto_aes_gcm_t *ctx, const proven_byte_t nonce[12],
                                proven_mem_view_t aad, proven_mem_view_t plain, proven_byte_t *out, proven_byte_t tag[16]);
[[nodiscard]] bool proven_crypto_aes_gcm_open(const proven_crypto_aes_gcm_t *ctx, const proven_byte_t nonce[12],
                                              proven_mem_view_t aad, proven_mem_view_t cipher,
                                              const proven_byte_t tag[16], proven_byte_t *out);
/* One block under the key schedule, for tests against FIPS 197. */
void proven_crypto_aes_encrypt_block(const proven_crypto_aes_gcm_t *ctx, const proven_byte_t in[16], proven_byte_t out[16]);
/* CBC over whole blocks, in place; `len` is a multiple of 16 and `iv` is left holding the last
 * ciphertext block, which is the next call's IV. Encryption uses whichever block cipher the
 * context has, and so does decryption where the platform unit has an inverse path (x86-64);
 * elsewhere decryption is the portable, bitsliced inverse cipher. Neither takes a time that
 * depends on the data. These exist for the legacy TLS suites.
 * SECRET: the key, and the plaintext. */
/* A context for CBC alone: 16-, 24- or 32-byte keys, no GHASH key (aes.h). SECRET: key. */
[[nodiscard]] bool proven_crypto_aes_cbc_init(proven_crypto_aes_gcm_t *ctx, const proven_byte_t *key, proven_size_t key_len);
void proven_crypto_aes_cbc_encrypt(const proven_crypto_aes_gcm_t *ctx, proven_byte_t iv[16], proven_byte_t *data, proven_size_t len);
void proven_crypto_aes_cbc_decrypt(const proven_crypto_aes_gcm_t *ctx, proven_byte_t iv[16], proven_byte_t *data, proven_size_t len);
/* A test hook: when set, contexts initialised afterwards use the portable code even where the
 * hardware path exists. Not for use while other threads initialise contexts. */
void proven_crypto_aes_force_portable(bool on);
/* True when a context initialised now would use the hardware path. */
bool proven_crypto_aes_hw_available(void);

/* ---- RSA signature verification (RFC 8017). A public operation: nothing is secret. ---- */

#define PROVEN_CRYPTO_RSA_MIN_BITS 2048
#define PROVEN_CRYPTO_RSA_MAX_BITS 8192
/* The smallest modulus verified and encrypted to: PROVEN_CRYPTO_RSA_MIN_BITS, or what a test set
 * with proven_crypto_rsa_test_min_bits (declared by the tests that use it). */
proven_size_t proven_crypto_rsa_min_bits(void);

/* `hash` is a proven_hmac_hash_t naming the digest's hash. `n` and `e` are big-endian. Both
 * refuse a modulus outside 2048..8192 bits, an even or tiny exponent, and a signature that is
 * not exactly the modulus length or not below the modulus. */
[[nodiscard]] bool proven_crypto_rsa_verify_pkcs1(proven_mem_view_t n, proven_mem_view_t e, int hash,
                                                  proven_mem_view_t digest, proven_mem_view_t sig);
/* RSASSA-PSS with MGF1 over the same hash and a salt of `salt_len` bytes. */
[[nodiscard]] bool proven_crypto_rsa_verify_pss(proven_mem_view_t n, proven_mem_view_t e, int hash, proven_size_t salt_len,
                                                proven_mem_view_t digest, proven_mem_view_t sig);

/* For the suite. The generator's table of the curve against the general scalar multiplication,
 * entry by entry; and k * G by the table and by the general walk, for a k below the order
 * (big-endian, the curve's size; zero allowed). */
[[nodiscard]] bool proven_crypto_ec_test_generator_table(proven_crypto_ec_curve_t curve);
[[nodiscard]] bool proven_crypto_ec_test_constants(proven_crypto_ec_curve_t curve);
[[nodiscard]] bool proven_crypto_ec_test_mul(proven_crypto_ec_curve_t curve, const proven_byte_t *k_be, proven_mem_view_t pub);
[[nodiscard]] int proven_crypto_ec_test_p256_order(const proven_u64 a[4], const proven_u64 b[4]);
[[nodiscard]] bool proven_crypto_ec_test_base_mul(proven_crypto_ec_curve_t curve, const proven_byte_t *k_be);
/* Verification's variable-time walk: k1 G + k2 Q against the constant-time code (k1, k2 below
 * the order, Q encoded); and its additions' special cases - P + P, P + (-P), the point at
 * infinity on either side - against the complete formulas, for P = k G with k in [1, n-1]. */
[[nodiscard]] bool proven_crypto_ec_test_mul2(proven_crypto_ec_curve_t curve, const proven_byte_t *k1_be, const proven_byte_t *k2_be, proven_mem_view_t pub);
[[nodiscard]] bool proven_crypto_ec_test_vartime_add(proven_crypto_ec_curve_t curve, const proven_byte_t *k_be);
/* P-256's own reduction of t[0..8) (least significant word first; t / 2^256 mod p for a t whose
 * upper four words are below p) against the general code: 1 the same, 0 not, -1 where the build
 * has no field of P-256's own or t is not such a value. */
[[nodiscard]] int proven_crypto_ec_test_p256_reduce(const proven_u64 t[8]);
/* P-256's assembly against the C code on six numbers below p: the first two multiplied, the first
 * squared, and the six as two points' coordinates, on the curve or not, added and doubled. 1 all the
 * same, 0 not, -1 where there is no assembly or a number is not below p. */
[[nodiscard]] int proven_crypto_ec_test_p256_asm(const proven_u64 v[6][4]);
/* P-256's own modular addition and subtraction of a and b (least significant word first, both
 * below p) against the general code: 1 both the same, 0 not, -1 where the build has no field of
 * P-256's own or a value is not below p. */
[[nodiscard]] int proven_crypto_ec_test_p256_addsub(const proven_u64 a[4], const proven_u64 b[4]);

/* ---- RSA signing (RFC 8017). Everything in a key but n and e is SECRET. ---- */

#define PROVEN_CRYPTO_RSA_SIGN_MAX_BITS 4096
#define PROVEN_CRYPTO_RSA_SIGN_MAX_BYTES (PROVEN_CRYPTO_RSA_SIGN_MAX_BITS / 8)
#define PROVEN_CRYPTO_RSA_PRIME_MAX_BYTES PROVEN_CRYPTO_MP_CT_MAX_BYTES

/* A private key in the form signing uses: the two primes and the CRT values, big-endian.
 * `dp` and `qinv` are p_len bytes, `dq` is q_len bytes, zero-padded on the left. */
typedef struct {
    proven_size_t n_len, e_len, p_len, q_len;
    proven_byte_t n[PROVEN_CRYPTO_RSA_SIGN_MAX_BYTES];
    proven_byte_t e[8];
    proven_byte_t p[PROVEN_CRYPTO_RSA_PRIME_MAX_BYTES], q[PROVEN_CRYPTO_RSA_PRIME_MAX_BYTES];
    proven_byte_t dp[PROVEN_CRYPTO_RSA_PRIME_MAX_BYTES], dq[PROVEN_CRYPTO_RSA_PRIME_MAX_BYTES];
    proven_byte_t qinv[PROVEN_CRYPTO_RSA_PRIME_MAX_BYTES];
    /* The three moduli as the arithmetic wants them, made once when the key is read or
     * generated (`prepared`): making them is a ninth to a sixth of a signature, and they do
     * not change. SECRET like p and q, of which two of them are another form. A key filled
     * in by hand has `prepared` false, and each operation then makes its own. */
    bool prepared;
    proven_crypto_mp_mod_t mod_n, mod_p, mod_q;
} proven_crypto_rsa_key_t;

/* A blinding pair for one key: r^e mod n and r^-1 mod n, n_len bytes each. SECRET. A
 * signature made with it computes on c * r^e instead of c, so that what the private
 * exponentiation works on is not what the caller - or an attacker - chose. */
typedef struct {
    proven_byte_t factor[PROVEN_CRYPTO_RSA_SIGN_MAX_BYTES];
    proven_byte_t unfactor[PROVEN_CRYPTO_RSA_SIGN_MAX_BYTES];
} proven_crypto_rsa_blind_t;

/* Read an RSAPrivateKey (PKCS #1, DER). False unless it is a two-prime key of 2048 to 4096
 * bits with n = p * q, an odd public exponent of at most 64 bits, and CRT values in range.
 * It does not prove the key is sound - only signing and verifying does (the caller's job). */
[[nodiscard]] bool proven_crypto_rsa_key_parse(proven_mem_view_t der, proven_crypto_rsa_key_t *out);
/* A blinding pair from n_len random bytes. False (try other bytes) when they are not usable. */
[[nodiscard]] bool proven_crypto_rsa_blind_make(const proven_crypto_rsa_key_t *key, const proven_byte_t *random, proven_crypto_rsa_blind_t *out);
/* The next pair: both halves squared, which is again a pair. */
void proven_crypto_rsa_blind_next(const proven_crypto_rsa_key_t *key, proven_crypto_rsa_blind_t *blind);
/* Sign. `sig` receives n_len bytes. `blind` may be null (no blinding). The result is checked
 * with the public key before it is released: false - and nothing in `sig` - when the check
 * fails, as after a fault in one half of the CRT, or when the modulus is too small for the
 * encoding. PKCS #1 v1.5 is deterministic; PSS takes the salt (usually as long as the digest). */
[[nodiscard]] bool proven_crypto_rsa_sign_pkcs1(const proven_crypto_rsa_key_t *key, const proven_crypto_rsa_blind_t *blind, int hash,
                                                proven_mem_view_t digest, proven_byte_t *sig);
[[nodiscard]] bool proven_crypto_rsa_sign_pss(const proven_crypto_rsa_key_t *key, const proven_crypto_rsa_blind_t *blind, int hash,
                                              proven_mem_view_t digest, proven_mem_view_t salt, proven_byte_t *sig);

/* Make a key of `bits` bits (a multiple of 64, 1024 to 4096) with e = 65537, drawing from
 * `random`. `d` receives the private exponent, n_len bytes, for writing the key out.
 *
 * For test identities and self-issued certificates: candidates are random, tested by trial
 * division and Miller-Rabin (5 rounds at 512 bits and above per prime, 8 below). The search
 * itself is not constant-time - how many candidates were tried is visible - which is the usual
 * state of key generation and one more reason long-lived keys come from elsewhere. */
typedef void (*proven_crypto_random_fn)(void *ctx, proven_byte_t *out, proven_size_t len);
/* PKCS #1 v1.5 type 1 over `data` as it stands, with no DigestInfo: the signature of TLS 1.0
 * and 1.1, whose `data` is an MD5 hash followed by a SHA-1 hash. For nothing else. */
[[nodiscard]] bool proven_crypto_rsa_sign_pkcs1_raw(const proven_crypto_rsa_key_t *key, const proven_crypto_rsa_blind_t *blind, proven_mem_view_t data, proven_byte_t *sig);
[[nodiscard]] bool proven_crypto_rsa_verify_pkcs1_raw(proven_mem_view_t n, proven_mem_view_t e, proven_mem_view_t data, proven_mem_view_t sig);
/* PKCS #1 v1.5 encryption (type 2) of `msg` under a public key, for a key exchange. `random`
 * is as many unpredictable bytes as the modulus has. `out` receives the modulus's length. */
[[nodiscard]] bool proven_crypto_rsa_encrypt_pkcs1(proven_mem_view_t n, proven_mem_view_t e, proven_mem_view_t msg, const proven_byte_t *random,
                                                   proven_byte_t *out, proven_size_t *out_len);
[[nodiscard]] bool proven_crypto_rsa_generate(proven_size_t bits, proven_crypto_random_fn random, void *ctx,
                                              proven_crypto_rsa_key_t *out, proven_byte_t *d);

/* ---- ML-KEM (FIPS 203): mlkem.h's encapsulation with its 32 random bytes given ---- */

/* For the published vectors, and for the TLS engine, whose random source can fail. `m` is SECRET
 * and used once: a repeated one repeats the secret. Errors as proven_mlkem_encaps. */
[[nodiscard]] proven_err_t proven_mlkem_encaps_derand_(proven_mlkem_set_t set, const proven_byte_t m[32], proven_mem_view_t ek,
                                                       proven_mem_mut_t ct, proven_byte_t secret[32]);

#endif
