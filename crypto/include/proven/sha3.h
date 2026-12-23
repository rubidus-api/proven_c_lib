/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_SHA3_H
#define PROVEN_SHA3_H

#include "proven/types.h"
#include "proven/error.h"
#include "proven/memory.h"

/**
 * @file sha3.h
 * @brief SHA3-224, SHA3-256, SHA3-384, SHA3-512 and the extendable-output functions SHAKE128
 *        and SHAKE256 (FIPS 202) - proven_crypto (RFC-0084).
 *
 * SHA-3 is not a replacement for SHA-2 (sha2.h), which stands: it is a second family built on
 * another principle (the Keccak permutation), used where a protocol names it. ML-KEM is built
 * on it. In software it is slower than SHA-2.
 *
 * SHAKE gives as many bytes as asked for: a shorter output is the beginning of a longer one, so
 * the length separates nothing. SHAKE128 has at most 128 bits of strength and SHAKE256 at most
 * 256, however long the output is.
 *
 * Messages are whole bytes; FIPS 202's messages that end inside a byte are not offered.
 *
 * Pure computation: no allocation, no OS; part of the freestanding profile. No branch or index
 * depends on the data.
 */

/** @brief Bytes in a SHA3-224 digest. */
#define PROVEN_SHA3_224_SIZE ((proven_size_t)28)
/** @brief Bytes in a SHA3-256 digest. */
#define PROVEN_SHA3_256_SIZE ((proven_size_t)32)
/** @brief Bytes in a SHA3-384 digest. */
#define PROVEN_SHA3_384_SIZE ((proven_size_t)48)
/** @brief Bytes in a SHA3-512 digest, the longest of the four. */
#define PROVEN_SHA3_512_SIZE ((proven_size_t)64)

/** @brief One-shot SHA3-224 of a single buffer (wipes its temporary state on return). */
void proven_sha3_224(proven_mem_view_t data, proven_byte_t out[PROVEN_SHA3_224_SIZE]);
/** @brief One-shot SHA3-256. */
void proven_sha3_256(proven_mem_view_t data, proven_byte_t out[PROVEN_SHA3_256_SIZE]);
/** @brief One-shot SHA3-384. */
void proven_sha3_384(proven_mem_view_t data, proven_byte_t out[PROVEN_SHA3_384_SIZE]);
/** @brief One-shot SHA3-512. */
void proven_sha3_512(proven_mem_view_t data, proven_byte_t out[PROVEN_SHA3_512_SIZE]);

/**
 * @brief A running SHA-3 digest of any of the four lengths. Caller-owned state; it allocates
 *        nothing. The fields are not part of the contract.
 */
typedef struct {
    proven_u64 a[25];                /* the 1600-bit state */
    proven_size_t rate;              /* bytes absorbed between permutations: 200 - 2 x out_len */
    proven_size_t pos;               /* bytes absorbed since the last one */
    proven_size_t out_len;
    bool ready;
} proven_sha3_t;

/**
 * @brief Begin a digest of `out_len` bytes: 28, 32, 48 or 64, which names the function.
 * @return PROVEN_ERR_INVALID_ARG for a null state or any other length.
 */
[[nodiscard]]
proven_err_t proven_sha3_init(proven_sha3_t *st, proven_size_t out_len);

/** @brief Feed more of the message. The result depends only on the bytes, not on how they were
 *         split. Ignored on a state that was not successfully begun. */
void proven_sha3_update(proven_sha3_t *st, proven_mem_view_t data);

/** @brief Finish: write the `out_len` bytes given to proven_sha3_init to `out`, which holds that
 *         many, and wipe the state. Nothing is written for a state that was not successfully begun. */
void proven_sha3_final(proven_sha3_t *st, proven_byte_t *out);

/**
 * @brief A running SHAKE128 or SHAKE256: the message in any number of pieces, then the output
 *        in any number of pieces. Caller-owned state; it allocates nothing. The fields are not
 *        part of the contract. There is no last call, so wipe it with proven_mem_wipe when the
 *        message or the output is secret.
 */
typedef struct {
    proven_u64 a[25];
    proven_size_t rate;              /* 168 for SHAKE128, 136 for SHAKE256 */
    proven_size_t pos;
    proven_byte_t phase;             /* absorbing or squeezing; anything else: not begun */
} proven_shake_t;

/** @brief Begin SHAKE128. A null state is ignored. */
void proven_shake128_init(proven_shake_t *st);
/** @brief Begin SHAKE256. A null state is ignored. */
void proven_shake256_init(proven_shake_t *st);

/**
 * @brief Feed more of the message.
 * @return PROVEN_ERR_INVALID_STATE after the first proven_shake_squeeze, which ends the message,
 *         or on a state not begun; PROVEN_ERR_INVALID_ARG for a null state or a null pointer
 *         with a size. The state is unchanged on error.
 */
[[nodiscard]]
proven_err_t proven_shake_update(proven_shake_t *st, proven_mem_view_t data);

/**
 * @brief Write the next `out.size` bytes of output. Pieces of any size join up to what one call
 *        for all of it gives.
 * @return PROVEN_ERR_INVALID_STATE on a state not begun; PROVEN_ERR_INVALID_ARG for a null state
 *         or a null pointer with a size. Nothing is written on error.
 */
[[nodiscard]]
proven_err_t proven_shake_squeeze(proven_shake_t *st, proven_mem_mut_t out);

/**
 * @brief One-shot SHAKE128 of `data` into `out.size` bytes (wipes its temporary state on return).
 *        `out` may overlap `data`.
 * @return PROVEN_ERR_INVALID_ARG for a null pointer with a size. Nothing is written on error.
 */
[[nodiscard]]
proven_err_t proven_shake128(proven_mem_view_t data, proven_mem_mut_t out);
/** @brief One-shot SHAKE256, likewise. */
[[nodiscard]]
proven_err_t proven_shake256(proven_mem_view_t data, proven_mem_mut_t out);

#endif /* PROVEN_SHA3_H */
