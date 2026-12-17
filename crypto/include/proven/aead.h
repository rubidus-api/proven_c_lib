/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_AEAD_H
#define PROVEN_AEAD_H

#include "proven/types.h"
#include "proven/error.h"
#include "proven/memory.h"

/**
 * @file aead.h
 * @brief Authenticated encryption: AES-GCM (NIST SP 800-38D, 96-bit nonces) and
 *        ChaCha20-Poly1305 (RFC 8439); the raw ChaCha20 stream and one AES block, which QUIC's
 *        header protection needs (RFC 9001 section 5.4). Since v0.111.0; the code is the one the
 *        TLS and QUIC engines encrypt their records with.
 *
 * An AEAD encrypts and authenticates in one step: open refuses any ciphertext, tag, nonce or
 * associated data that was changed, and gives out nothing in that case. A nonce must never be
 * used twice under one key - doing so gives away the authentication key (GCM) or the XOR of two
 * plaintexts (both). Protocols derive nonces from a sequence number for this reason.
 *
 * Secrets: keys, contexts and plaintexts are SECRET. No time here depends on them: AES uses the
 * processor's AES and carry-less multiply instructions where it has them (chosen at run time),
 * otherwise a bitsliced cipher with no table look-ups; ChaCha20 and Poly1305 are arithmetic
 * only. Tags are compared in constant time. Wipe a context with proven_mem_wipe when done.
 *
 * Pure computation: no allocation, no OS; part of the freestanding profile (the portable AES
 * there).
 */

#define PROVEN_AEAD_NONCE_SIZE ((proven_size_t)12)
#define PROVEN_AEAD_TAG_SIZE   ((proven_size_t)16)

/**
 * @brief The most one call may encrypt or decrypt: the algorithms' 32-bit block counters (SP 800-38D:
 *        2^32 - 2 blocks of 16 bytes; RFC 8439: 2^32 - 1 blocks of 64 bytes). Past it the counter would
 *        come round to the block that protects the tag and the key stream would repeat. A seal asked
 *        for more calls proven_panic; an open returns PROVEN_ERR_INVALID_ARG. Since
 *        v0.130.0. A message this large is encrypted in pieces, each under its own nonce.
 */
#define PROVEN_AES_GCM_MAX_BYTES           ((proven_u64)0xFFFFFFFEu * 16u)
#define PROVEN_CHACHA20_POLY1305_MAX_BYTES ((proven_u64)0xFFFFFFFFu * 64u)

/** @brief An AES-GCM key, prepared: round keys and the GHASH key. The fields are private. */
typedef struct {
    int rounds;
    bool hw;
    bool one_pass;
    proven_byte_t rk[240];
    proven_byte_t h[16];
    proven_byte_t hpow[112];
} proven_aes_gcm_t;

/** @brief An AES key for the block cipher alone (no GHASH key). The fields are private. */
typedef struct {
    int rounds;
    bool hw;
    proven_byte_t rk[240];
} proven_aes_t;

/** @brief Prepare an AES-GCM key of 16 or 32 bytes. PROVEN_ERR_INVALID_ARG otherwise. */
[[nodiscard]]
proven_err_t proven_aes_gcm_init(proven_aes_gcm_t *ctx, proven_mem_view_t key);

/**
 * @brief Encrypt `plain` into `out` (plain.size bytes; `out` may be `plain.ptr`) and write the
 *        16-byte tag over it and `aad`.
 */
void proven_aes_gcm_seal(const proven_aes_gcm_t *ctx, const proven_byte_t nonce[12], proven_mem_view_t aad,
                         proven_mem_view_t plain, proven_byte_t *out, proven_byte_t tag[16]);

/**
 * @brief Check the tag and decrypt `cipher` into `out` (cipher.size bytes; may be `cipher.ptr`).
 * @return PROVEN_OK; PROVEN_ERR_UNTRUSTED when the tag does not match - `out` is then zeroed,
 *         never left holding unauthenticated text.
 */
[[nodiscard]]
proven_err_t proven_aes_gcm_open(const proven_aes_gcm_t *ctx, const proven_byte_t nonce[12], proven_mem_view_t aad,
                                 proven_mem_view_t cipher, const proven_byte_t tag[16], proven_byte_t *out);

/** @brief ChaCha20-Poly1305 sealing (RFC 8439 section 2.8), as proven_aes_gcm_seal. */
void proven_chacha20_poly1305_seal(const proven_byte_t key[32], const proven_byte_t nonce[12], proven_mem_view_t aad,
                                   proven_mem_view_t plain, proven_byte_t *out, proven_byte_t tag[16]);

/** @brief ChaCha20-Poly1305 opening, as proven_aes_gcm_open. */
[[nodiscard]]
proven_err_t proven_chacha20_poly1305_open(const proven_byte_t key[32], const proven_byte_t nonce[12], proven_mem_view_t aad,
                                           proven_mem_view_t cipher, const proven_byte_t tag[16], proven_byte_t *out);

/**
 * @brief XChaCha20-Poly1305 sealing (draft-irtf-cfrg-xchacha-03 section 2.3): ChaCha20-Poly1305
 *        under a subkey HChaCha20(key, nonce[0..16]) with the nonce 0x00000000 | nonce[16..24].
 *
 * The 24-byte nonce is long enough to be drawn at random for every message under one key,
 * which a 12-byte nonce is not. Otherwise as proven_chacha20_poly1305_seal, with the same
 * limit on one call.
 */
void proven_xchacha20_poly1305_seal(const proven_byte_t key[32], const proven_byte_t nonce[24], proven_mem_view_t aad,
                                    proven_mem_view_t plain, proven_byte_t *out, proven_byte_t tag[16]);

/** @brief XChaCha20-Poly1305 opening, as proven_chacha20_poly1305_open. */
[[nodiscard]]
proven_err_t proven_xchacha20_poly1305_open(const proven_byte_t key[32], const proven_byte_t nonce[24], proven_mem_view_t aad,
                                            proven_mem_view_t cipher, const proven_byte_t tag[16], proven_byte_t *out);

/**
 * @brief HChaCha20 (draft-irtf-cfrg-xchacha-03 section 2.2): a 32-byte subkey from a key and a
 *        16-byte input. The step XChaCha20 is made of; for other extended-nonce constructions.
 */
void proven_hchacha20(const proven_byte_t key[32], const proven_byte_t in[16], proven_byte_t out[32]);

/**
 * @brief XOR `len` bytes of ChaCha20 keystream (RFC 8439 section 2.4) into `out` from `in` (they
 *        may be the same), starting at block `counter`. Not authenticated: for QUIC's header
 *        protection and other constructions that authenticate elsewhere. Asked for blocks past
 *        2^32 - 1 (the counter would wrap), it calls proven_panic.
 */
void proven_chacha20(const proven_byte_t key[32], proven_u32 counter, const proven_byte_t nonce[12],
                     const proven_byte_t *in, proven_byte_t *out, proven_size_t len);

/** @brief Prepare an AES key of 16 or 32 bytes for proven_aes_encrypt_block. */
[[nodiscard]]
proven_err_t proven_aes_init(proven_aes_t *ctx, proven_mem_view_t key);

/** @brief Encrypt one 16-byte block (FIPS 197); `in` and `out` may be the same. */
void proven_aes_encrypt_block(const proven_aes_t *ctx, const proven_byte_t in[16], proven_byte_t out[16]);

/** @brief Whether a key prepared now uses the processor's AES instructions. */
[[nodiscard]]
bool proven_aes_hw_available(void);

#endif /* PROVEN_AEAD_H */
