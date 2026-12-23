/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_MLKEM_H
#define PROVEN_MLKEM_H

#include "proven/types.h"
#include "proven/error.h"
#include "proven/memory.h"
#include "proven/random.h"

/**
 * @file mlkem.h
 * @brief ML-KEM (FIPS 203), the key-encapsulation mechanism that a quantum computer is not known
 *        to break: ML-KEM-512, ML-KEM-768 and ML-KEM-1024 - proven_crypto (RFC-0084).
 *
 * READ THIS FIRST: a changed ciphertext is not an error. proven_mlkem_decaps returns PROVEN_OK
 * for every ciphertext of the right length. When it was not made for this key, or was changed on
 * the way, the secret that comes out is another one, which only the holder of the decapsulation
 * key could compute, and nothing in the result or the time taken says so. Both sides learn
 * whether they agree from what they do next: the first message sealed under a key made from the
 * secret opens or does not.
 *
 * One side makes a key pair and sends the encapsulation key. The other calls proven_mlkem_encaps
 * with it, keeps the secret and sends the ciphertext. The first turns the ciphertext into the
 * same secret with proven_mlkem_decaps. Unlike a Diffie-Hellman exchange (kex.h) the second side
 * can do nothing before it has the first one's key. The 32-byte secret is uniform; derive keys
 * from it with a KDF (proven_hkdf) that also takes in what the two sides said to each other.
 *
 * ML-KEM authenticates nobody: whoever can replace the encapsulation key on its way reads
 * everything. It is also young next to X25519, and this implementation has had no outside audit.
 * Use it beside X25519, both secrets going into one KDF, so that a flaw in either leaves the
 * other's protection; TLS 1.3's group X25519MLKEM768 is made that way.
 *
 * ML-KEM-768 is the usual choice (NIST category 3); 512 is category 1 and 1024 category 5.
 *
 * Secrets: seeds, decapsulation keys and shared secrets are SECRET; the code takes the same time
 * whatever they are, and it divides nowhere. Every input check FIPS 203 asks for is made here.
 *
 * Pure computation: no allocation, no OS; part of the freestanding profile. It uses up to about
 * 12 KiB of stack, for any set.
 */

/** @brief The parameter set. Zero is none of them. */
typedef enum {
    PROVEN_MLKEM_512 = 1,
    PROVEN_MLKEM_768,
    PROVEN_MLKEM_1024
} proven_mlkem_set_t;

/** @brief Bytes in a seed, from which a key pair can be made again: FIPS 203's d, then its z. */
#define PROVEN_MLKEM_SEED_SIZE    ((proven_size_t)64)
/** @brief Bytes in a shared secret, for every set. */
#define PROVEN_MLKEM_SECRET_SIZE  ((proven_size_t)32)

#define PROVEN_MLKEM_512_EK_SIZE  ((proven_size_t)800)    /**< ML-KEM-512's encapsulation key */
#define PROVEN_MLKEM_512_DK_SIZE  ((proven_size_t)1632)   /**< its decapsulation key */
#define PROVEN_MLKEM_512_CT_SIZE  ((proven_size_t)768)    /**< its ciphertext */
#define PROVEN_MLKEM_768_EK_SIZE  ((proven_size_t)1184)   /**< ML-KEM-768's encapsulation key */
#define PROVEN_MLKEM_768_DK_SIZE  ((proven_size_t)2400)   /**< its decapsulation key */
#define PROVEN_MLKEM_768_CT_SIZE  ((proven_size_t)1088)   /**< its ciphertext */
#define PROVEN_MLKEM_1024_EK_SIZE ((proven_size_t)1568)   /**< ML-KEM-1024's encapsulation key */
#define PROVEN_MLKEM_1024_DK_SIZE ((proven_size_t)3168)   /**< its decapsulation key */
#define PROVEN_MLKEM_1024_CT_SIZE ((proven_size_t)1568)   /**< its ciphertext */
#define PROVEN_MLKEM_MAX_EK_SIZE  PROVEN_MLKEM_1024_EK_SIZE   /**< room for any set's encapsulation key */
#define PROVEN_MLKEM_MAX_DK_SIZE  PROVEN_MLKEM_1024_DK_SIZE   /**< for any decapsulation key */
#define PROVEN_MLKEM_MAX_CT_SIZE  PROVEN_MLKEM_1024_CT_SIZE   /**< for any ciphertext */

/**
 * @brief Make a key pair from 64 bytes of `rng`, which must be a cryptographic generator
 *        (proven_chacha_rng_t, seeded by the operating system).
 *
 * `ek` and `dk` hold at least the set's sizes, must not overlap, and only that many bytes are
 * written. `ek` is for the other side; `dk` is SECRET: wipe it when done. Use a pair for one
 * exchange where you can: a stolen `dk` opens everything ever encapsulated to it.
 *
 * @return PROVEN_ERR_INVALID_ARG for an unknown set, an invalid `rng`, a null pointer or buffers
 *         that overlap; PROVEN_ERR_OUT_OF_BOUNDS for a buffer too small. Nothing is written on
 *         error.
 */
[[nodiscard]]
proven_err_t proven_mlkem_keygen(proven_mlkem_set_t set, proven_rng_t rng, proven_mem_mut_t ek, proven_mem_mut_t dk);

/**
 * @brief The key pair of a 64-byte seed: the same one every time. A program that must keep a key
 *        can keep this instead of `dk`. The seed is SECRET and must be random bytes, never a
 *        password or a hash of one.
 * @return As proven_mlkem_keygen.
 */
[[nodiscard]]
proven_err_t proven_mlkem_keygen_from_seed(proven_mlkem_set_t set, const proven_byte_t seed[PROVEN_MLKEM_SEED_SIZE],
                                           proven_mem_mut_t ek, proven_mem_mut_t dk);

/**
 * @brief Make a shared secret and the ciphertext that carries it to the holder of `ek`'s other
 *        half. Draws 32 bytes from `rng`, a cryptographic generator: that holder learns them.
 *
 * `ct` holds at least the set's ciphertext size and must not overlap `ek`.
 *
 * @return PROVEN_ERR_INVALID_FORMAT for an `ek` of another length or with a value out of range
 *         (FIPS 203 section 7.2); PROVEN_ERR_INVALID_ARG for an unknown set, an invalid `rng`, a
 *         null pointer or an overlap; PROVEN_ERR_OUT_OF_BOUNDS for a `ct` too small. On error
 *         `secret` is zeroed and `ct` is not written.
 */
[[nodiscard]]
proven_err_t proven_mlkem_encaps(proven_mlkem_set_t set, proven_rng_t rng, proven_mem_view_t ek, proven_mem_mut_t ct,
                                 proven_byte_t secret[PROVEN_MLKEM_SECRET_SIZE]);

/**
 * @brief The shared secret in a ciphertext. PROVEN_OK does NOT mean the ciphertext was genuine:
 *        see the top of this file.
 * @return PROVEN_ERR_INVALID_FORMAT for a `ct` or `dk` of another length, or a `dk` whose stored
 *         hash does not match its contents (section 7.3: it was damaged, or is no such key);
 *         PROVEN_ERR_INVALID_ARG for an unknown set or a null pointer. On error `secret` is
 *         zeroed.
 */
[[nodiscard]]
proven_err_t proven_mlkem_decaps(proven_mlkem_set_t set, proven_mem_view_t dk, proven_mem_view_t ct,
                                 proven_byte_t secret[PROVEN_MLKEM_SECRET_SIZE]);

#endif /* PROVEN_MLKEM_H */
