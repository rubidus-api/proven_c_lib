/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_BLAKE2_H
#define PROVEN_BLAKE2_H

#include "proven/types.h"
#include "proven/error.h"
#include "proven/memory.h"

/**
 * @file blake2.h
 * @brief BLAKE2s and BLAKE2b (RFC 7693): hashes of 1 to 32 and 1 to 64 bytes, unkeyed or keyed
 *        with up to 32 and 64 bytes.
 *
 * BLAKE2s is the 32-bit member of the BLAKE2 family: eight 32-bit words of state, 64-byte
 * blocks, ten rounds. Protocols name it where they want a fast hash on small processors -
 * WireGuard builds its handshake hash, its key derivation (HMAC-BLAKE2s, see hmac.h) and its
 * mac1/mac2 fields from it.
 *
 * The output length and the key are part of the hash, not a truncation or a prefix: BLAKE2s
 * with 16 bytes of output is not the first 16 bytes of BLAKE2s-256, and keyed BLAKE2s is a MAC
 * on its own (RFC 7693 section 2.9) - it needs no HMAC around it. WireGuard's mac1 is keyed
 * BLAKE2s with 16 bytes of output.
 *
 * BLAKE2b (v0.141.0) is the 64-bit member: eight 64-bit words, 128-byte blocks, twelve rounds.
 * Argon2 (argon2.h) is built on it; it is also the faster of the two on a 64-bit processor.
 * Its functions mirror BLAKE2s's.
 *
 * Pure computation: no allocation, no OS; part of the freestanding profile. Additions,
 * rotations and XORs only, with no branch or index on the data or the key.
 */

/** @brief The longest output, and the size of BLAKE2s-256. */
#define PROVEN_BLAKE2S_SIZE     ((proven_size_t)32)
/** @brief The longest key. */
#define PROVEN_BLAKE2S_KEY_MAX  ((proven_size_t)32)
/** @brief The block size, as HMAC needs it. */
#define PROVEN_BLAKE2S_BLOCK    ((proven_size_t)64)

/**
 * @brief A running BLAKE2s. Caller-owned state; it allocates nothing. A keyed state holds
 *        the key until proven_blake2s_final, which wipes it.
 */
typedef struct {
    proven_u32 h[8];
    proven_u32 t[2];                 /* bytes compressed so far, a 64-bit counter */
    proven_byte_t buf[64];           /* the last block is held back until final */
    proven_size_t buf_len;
    proven_size_t out_len;
    bool ready;
} proven_blake2s_t;

/**
 * @brief Begin a hash of `out_len` bytes, keyed with `key` when key.size is not 0.
 * @return PROVEN_ERR_INVALID_ARG for a null state, `out_len` outside 1..32, a key longer than
 *         32 bytes, or a null key with a non-zero size.
 */
[[nodiscard]]
proven_err_t proven_blake2s_init(proven_blake2s_t *st, proven_size_t out_len, proven_mem_view_t key);

/** @brief Feed more of the message. The result depends only on the bytes, not on how they were
 *         split. Ignored on a state that was not successfully begun. */
void proven_blake2s_update(proven_blake2s_t *st, proven_mem_view_t data);

/**
 * @brief Finish: write the `out_len` bytes given to proven_blake2s_init to `out` and wipe the
 *        state. To check a keyed hash you received, compare with proven_mem_equal_ct.
 */
void proven_blake2s_final(proven_blake2s_t *st, proven_byte_t out[PROVEN_BLAKE2S_SIZE]);

/**
 * @brief One-shot BLAKE2s of `data` into `out.size` bytes (1..32), keyed with `key` when
 *        key.size is not 0.
 * @return PROVEN_ERR_INVALID_ARG as proven_blake2s_init, or for a null `out` or data pointer
 *         with a non-zero size. Nothing is written on error.
 */
[[nodiscard]]
proven_err_t proven_blake2s(proven_mem_view_t key, proven_mem_view_t data, proven_mem_mut_t out);

/** @brief The longest BLAKE2b output, and the size of BLAKE2b-512. */
#define PROVEN_BLAKE2B_SIZE     ((proven_size_t)64)
/** @brief The longest BLAKE2b key. */
#define PROVEN_BLAKE2B_KEY_MAX  ((proven_size_t)64)
/** @brief The BLAKE2b block size. */
#define PROVEN_BLAKE2B_BLOCK    ((proven_size_t)128)

/** @brief A running BLAKE2b (v0.141.0), as proven_blake2s_t. */
typedef struct {
    proven_u64 h[8];
    proven_u64 t[2];                 /* bytes compressed so far, a 128-bit counter */
    proven_byte_t buf[128];          /* the last block is held back until final */
    proven_size_t buf_len;
    proven_size_t out_len;
    bool ready;
} proven_blake2b_t;

/**
 * @brief Begin a BLAKE2b hash of `out_len` bytes, keyed with `key` when key.size is not 0.
 * @return PROVEN_ERR_INVALID_ARG for a null state, `out_len` outside 1..64, a key longer than
 *         64 bytes, or a null key with a non-zero size.
 */
[[nodiscard]]
proven_err_t proven_blake2b_init(proven_blake2b_t *st, proven_size_t out_len, proven_mem_view_t key);

/** @brief Feed more of the message, as proven_blake2s_update. */
void proven_blake2b_update(proven_blake2b_t *st, proven_mem_view_t data);

/** @brief Finish: write the `out_len` bytes to `out` and wipe the state, as proven_blake2s_final. */
void proven_blake2b_final(proven_blake2b_t *st, proven_byte_t out[PROVEN_BLAKE2B_SIZE]);

/**
 * @brief One-shot BLAKE2b of `data` into `out.size` bytes (1..64), keyed with `key` when
 *        key.size is not 0.
 * @return PROVEN_ERR_INVALID_ARG as proven_blake2b_init, or for a null `out` or data pointer
 *         with a non-zero size. Nothing is written on error.
 */
[[nodiscard]]
proven_err_t proven_blake2b(proven_mem_view_t key, proven_mem_view_t data, proven_mem_mut_t out);

#endif
