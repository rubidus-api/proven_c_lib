/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_AEAD_STREAM_H
#define PROVEN_AEAD_STREAM_H

#include "proven/types.h"
#include "proven/error.h"
#include "proven/memory.h"
#include "proven/random.h"
#include "proven/aead.h"

/**
 * @file aead_stream.h
 * @brief Streaming AEAD (RFC-0069, D-51, D-54): authenticated encryption for messages of any
 *        length, using constant memory and releasing each segment only after its tag checks.
 *
 * Implements two published, interoperable STREAM constructions (Hoang, Reyhanitabar, Rogaway,
 * Vizar, CRYPTO 2015) over the existing AEAD primitives in aead.h:
 *
 * - PROVEN_AEAD_STREAM_AES256_GCM: Google Tink AES256-GCM-HKDF-SHA256 streaming format.
 *   40-byte header (`0x28 || salt[32] || nonce_prefix[7]`), per-stream key
 *   `HKDF-SHA256(salt, key[32], aad, 32)`, configurable ciphertext segment size in
 *   [PROVEN_AEAD_STREAM_MIN_SEGMENT, PROVEN_AEAD_STREAM_MAX_SEGMENT] (default 65536).
 *   Segment 0 holds at most `segment - 56` plaintext bytes (`segment - 40` ciphertext bytes);
 *   subsequent segments hold at most `segment - 16` plaintext bytes (`segment` ciphertext
 *   bytes). Nonce is `nonce_prefix[7] || be32(seg_no) || last_flag`; per-segment AAD is empty.
 *   Maximum 2^32 segments per stream (256 TiB at 64 KiB segments).
 *
 * - PROVEN_AEAD_STREAM_CHACHA20_POLY1305: age-encryption.org/v1 STREAM payload format.
 *   16-byte header (random nonce), per-stream key `HKDF-SHA256(nonce, key, "payload", 32)`,
 *   fixed 64 KiB plaintext chunks (65552 ciphertext bytes). Accepts either a 32-byte key
 *   (D-54) or a 16-byte age v1 file key. `aad` must be empty (non-empty returns
 *   PROVEN_ERR_INVALID_ARG). `segment` must be 0 or PROVEN_AEAD_STREAM_DEFAULT_SEGMENT.
 *   Nonce is `0x000000 || be64(seg_no) || last_flag`; per-chunk AAD is empty.
 *
 * Segment rules (strict, both formats):
 * - Every non-final segment must be exact maximum size.
 * - A final segment past index 0 must be non-empty (>= 1 plaintext byte / >= 17 ciphertext
 *   bytes). An empty stream is represented by a single empty segment 0 with `last = true`.
 * - A stream is complete only after a segment with `last = true` succeeds
 *   (proven_aead_stream_done).
 *
 * Secrets: keys, contexts, and plaintexts are SECRET. Tags are checked in constant time; a
 * failed segment leaves zeros in `out` and wipes the stream context. `open_all` wipes any
 * previously decrypted prefix in `out` if a later segment fails. Wipe a context with
 * proven_aead_stream_wipe when done or abandoned early.
 *
 * Pure computation: no allocation, no I/O, no OS; part of the freestanding profile.
 */

#define PROVEN_AEAD_STREAM_KEY_SIZE            ((proven_size_t)32)
#define PROVEN_AEAD_STREAM_AGE_KEY_SIZE        ((proven_size_t)16)
#define PROVEN_AEAD_STREAM_TAG_SIZE            ((proven_size_t)16)
#define PROVEN_AEAD_STREAM_AES256_GCM_HEADER_SIZE ((proven_size_t)40)
#define PROVEN_AEAD_STREAM_CHACHA20_HEADER_SIZE   ((proven_size_t)16)
#define PROVEN_AEAD_STREAM_MAX_HEADER_SIZE     ((proven_size_t)40)
#define PROVEN_AEAD_STREAM_MIN_SEGMENT         ((proven_size_t)4096)
#define PROVEN_AEAD_STREAM_DEFAULT_SEGMENT     ((proven_size_t)65536)
#define PROVEN_AEAD_STREAM_MAX_SEGMENT         ((proven_size_t)16777216)

/** @brief Streaming AEAD format and cipher selection. */
typedef enum {
    PROVEN_AEAD_STREAM_AES256_GCM = 0,          /**< Tink AES256-GCM-HKDF-SHA256. */
    PROVEN_AEAD_STREAM_CHACHA20_POLY1305 = 1    /**< age v1 STREAM payload (ChaCha20-Poly1305). */
} proven_aead_stream_alg_t;

/** @brief Streaming AEAD context. Holds derived key material; fields are private. */
typedef struct {
    proven_aead_stream_alg_t alg;
    proven_u8 state;                            /* 0 idle, 1 seal, 2 open, 3 done, 4 failed */
    proven_size_t segment;
    proven_u64 seg_no;
    proven_byte_t nonce_prefix[7];
    proven_aes_gcm_t aes_gcm;
    proven_byte_t chacha_key[32];
} proven_aead_stream_t;

/** @brief Header length in bytes for `alg` (40 for Tink AES-256-GCM, 16 for age, 0 otherwise). */
[[nodiscard]]
proven_size_t proven_aead_stream_header_size(proven_aead_stream_alg_t alg);

/** @brief Maximum plaintext bytes accepted for the next segment of an active stream (0 if inactive). */
[[nodiscard]]
proven_size_t proven_aead_stream_segment_plain_max(const proven_aead_stream_t *s);

/** @brief Maximum ciphertext bytes accepted for the next segment of an active stream (0 if inactive). */
[[nodiscard]]
proven_size_t proven_aead_stream_segment_cipher_max(const proven_aead_stream_t *s);

/**
 * @brief Exact ciphertext length (including header and tags) for `plain_len` bytes.
 * @return PROVEN_OK; PROVEN_ERR_INVALID_ARG for bad `alg` or `segment`;
 *         PROVEN_ERR_LIMIT if more than 2^32 Tink segments would be needed;
 *         PROVEN_ERR_OVERFLOW if the size does not fit in proven_size_t.
 */
[[nodiscard]]
proven_result_size_t proven_aead_stream_sealed_size(proven_aead_stream_alg_t alg,
                                                    proven_size_t segment,
                                                    proven_size_t plain_len);

/**
 * @brief Exact plaintext length for a valid `cipher_len`-byte stream (including header and tags).
 * @return PROVEN_OK; PROVEN_ERR_INVALID_ARG for bad `alg` or `segment`;
 *         PROVEN_ERR_UNTRUSTED if `cipher_len` cannot represent a valid stream (truncated header,
 *         truncated segment, or empty trailing segment past index 0);
 *         PROVEN_ERR_LIMIT if more than 2^32 Tink segments would be needed.
 */
[[nodiscard]]
proven_result_size_t proven_aead_stream_opened_size(proven_aead_stream_alg_t alg,
                                                    proven_size_t segment,
                                                    proven_size_t cipher_len);

/**
 * @brief Begin sealing a new stream and write its header (salt/nonce) using `rng`.
 *
 * `segment == 0` selects PROVEN_AEAD_STREAM_DEFAULT_SEGMENT (65536).
 * @return PROVEN_OK; PROVEN_ERR_INVALID_ARG; PROVEN_ERR_OUT_OF_BOUNDS if `header` is too small.
 */
[[nodiscard]]
proven_err_t proven_aead_stream_seal_init(proven_aead_stream_t *s,
                                          proven_aead_stream_alg_t alg,
                                          proven_mem_view_t key,
                                          proven_mem_view_t aad,
                                          proven_size_t segment,
                                          proven_rng_t rng,
                                          proven_mem_mut_t header,
                                          proven_size_t *header_len);

/**
 * @brief Seal the next segment into `out` (`plain.size + 16` bytes). Exact in-place is allowed.
 *
 * Non-final segments must be exact maximum size; a final segment past index 0 must be non-empty.
 * On `last == true`, secrets in `s` are wiped immediately on success.
 * @return PROVEN_OK; PROVEN_ERR_INVALID_ARG; PROVEN_ERR_INVALID_STATE;
 *         PROVEN_ERR_OUT_OF_BOUNDS (active state preserved); PROVEN_ERR_LIMIT (past 2^32 Tink segments).
 */
[[nodiscard]]
proven_err_t proven_aead_stream_seal(proven_aead_stream_t *s,
                                     proven_mem_view_t plain,
                                     bool last,
                                     proven_mem_mut_t out,
                                     proven_size_t *out_len);

/**
 * @brief Begin opening a stream from its `header` bytes.
 *
 * @return PROVEN_OK; PROVEN_ERR_INVALID_ARG; PROVEN_ERR_UNTRUSTED if header length or Tink
 *         header byte 0 is invalid.
 */
[[nodiscard]]
proven_err_t proven_aead_stream_open_init(proven_aead_stream_t *s,
                                          proven_aead_stream_alg_t alg,
                                          proven_mem_view_t key,
                                          proven_mem_view_t aad,
                                          proven_size_t segment,
                                          proven_mem_view_t header);

/**
 * @brief Authenticate and decrypt the next segment into `out` (`cipher.size - 16` bytes).
 *        Exact in-place is allowed.
 *
 * @return PROVEN_OK; PROVEN_ERR_UNTRUSTED on tag mismatch or invalid segment length (`out` is
 *         zeroed and `s` is wiped/failed); PROVEN_ERR_OUT_OF_BOUNDS (active state preserved);
 *         PROVEN_ERR_INVALID_ARG; PROVEN_ERR_INVALID_STATE; PROVEN_ERR_LIMIT.
 */
[[nodiscard]]
proven_err_t proven_aead_stream_open(proven_aead_stream_t *s,
                                     proven_mem_view_t cipher,
                                     bool last,
                                     proven_mem_mut_t out,
                                     proven_size_t *out_len);

/** @brief True after a segment with `last == true` succeeded in seal or open. */
[[nodiscard]]
bool proven_aead_stream_done(const proven_aead_stream_t *s);

/** @brief Wipe all key material and state in `s`. NULL is accepted. */
void proven_aead_stream_wipe(proven_aead_stream_t *s);

/**
 * @brief One-shot seal of `plain` into `out` (header + segments). Overlap is refused.
 * @return PROVEN_OK; PROVEN_ERR_INVALID_ARG; PROVEN_ERR_OUT_OF_BOUNDS;
 *         PROVEN_ERR_LIMIT; PROVEN_ERR_OVERFLOW.
 */
[[nodiscard]]
proven_err_t proven_aead_stream_seal_all(proven_aead_stream_alg_t alg,
                                         proven_mem_view_t key,
                                         proven_mem_view_t aad,
                                         proven_size_t segment,
                                         proven_rng_t rng,
                                         proven_mem_view_t plain,
                                         proven_mem_mut_t out,
                                         proven_size_t *out_len);

/**
 * @brief One-shot open of `cipher` (header + segments) into `out`. Overlap is refused.
 *
 * If any segment fails authentication, the entire previously decrypted prefix in `out` is wiped
 * and `*out_len` is set to 0.
 * @return PROVEN_OK; PROVEN_ERR_INVALID_ARG; PROVEN_ERR_OUT_OF_BOUNDS;
 *         PROVEN_ERR_UNTRUSTED; PROVEN_ERR_LIMIT.
 */
[[nodiscard]]
proven_err_t proven_aead_stream_open_all(proven_aead_stream_alg_t alg,
                                         proven_mem_view_t key,
                                         proven_mem_view_t aad,
                                         proven_size_t segment,
                                         proven_mem_view_t cipher,
                                         proven_mem_mut_t out,
                                         proven_size_t *out_len);

#endif /* PROVEN_AEAD_STREAM_H */
