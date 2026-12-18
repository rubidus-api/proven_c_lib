/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_ARGON2_H
#define PROVEN_ARGON2_H

#include "proven/types.h"
#include "proven/error.h"
#include "proven/memory.h"
#include "proven/allocator.h"

/**
 * @file argon2.h
 * @brief Argon2id (RFC 9106, version 0x13): a password hash that costs memory as well as time.
 *
 * For a key made from a password, or a password to store. PBKDF2 (hmac.h) costs only time, which
 * a graphics card or a dedicated chip buys cheaply; Argon2id fills `memory_kib` KiB and reads it
 * back `passes` times, so a guess costs the same memory on any hardware. RFC 9106 section 4
 * suggests 2 GiB with 1 pass, or 64 MiB with 3 passes where memory is short.
 *
 * Argon2i and Argon2d, the other two variants, are not here: Argon2id is the one RFC 9106
 * recommends.
 *
 * Lanes: RFC 9106 lets each of `lanes` rows of memory be filled by its own thread. This library
 * starts no thread: the lanes are filled one after another on the calling thread, which gives the
 * same output (the output depends on `lanes`, not on how they run) and takes `lanes` times as long
 * as `lanes` threads would.
 *
 * Limits. RFC 9106 allows far larger values than a program wants to accept from a file someone
 * else wrote. These are checked, and a value outside them is PROVEN_ERR_INVALID_ARG:
 *
 * | parameter   | allowed                                   | RFC 9106             |
 * |-------------|-------------------------------------------|----------------------|
 * | memory_kib  | 8 x lanes .. PROVEN_ARGON2_MEMORY_MAX_KIB (4 GiB) | 8 x lanes .. 2^32-1 |
 * | passes      | 1 .. PROVEN_ARGON2_PASSES_MAX (1024)      | 1 .. 2^32-1          |
 * | lanes       | 1 .. PROVEN_ARGON2_LANES_MAX (16)         | 1 .. 2^24-1          |
 * | output      | PROVEN_ARGON2_OUT_MIN (4) .. PROVEN_ARGON2_OUT_MAX (1024) bytes | 4 .. 2^32-1 |
 * | salt        | PROVEN_ARGON2_SALT_MIN (8) bytes or more  | 8 .. 2^32-1          |
 *
 * Password, salt, secret and associated data are each at most 2^32-1 bytes, as RFC 9106 has it.
 * Memory that a `proven_size_t` cannot count (more than 4 GiB - 1 KiB on a 32-bit build) is
 * PROVEN_ERR_OVERFLOW.
 *
 * Memory: one block of `memory_kib` KiB (rounded down to a multiple of 4 x lanes) from the
 * caller's allocator, wiped before it is freed, on success and on failure. When the allocator
 * refuses, the call returns PROVEN_ERR_NOMEM and never aborts.
 *
 * The secret (a "pepper", RFC 9106 section 3.1) is a key kept apart from the stored hashes, and
 * the associated data any context to bind in; either may be empty.
 *
 * Side channels: the first half of the first pass reads memory at addresses independent of the
 * password (Argon2i's way); the rest reads at addresses taken from the data (Argon2d's way), as
 * Argon2id is defined. The time taken depends only on the parameters.
 *
 * Pure computation: no OS; allocation only through the allocator passed in.
 */

/** @brief The largest memory accepted, in KiB: 4 GiB. */
#define PROVEN_ARGON2_MEMORY_MAX_KIB ((proven_u32)4194304u)
/** @brief The most passes accepted. */
#define PROVEN_ARGON2_PASSES_MAX     ((proven_u32)1024u)
/** @brief The most lanes accepted. */
#define PROVEN_ARGON2_LANES_MAX      ((proven_u32)16u)
/** @brief The shortest output. */
#define PROVEN_ARGON2_OUT_MIN        ((proven_size_t)4)
/** @brief The longest output. */
#define PROVEN_ARGON2_OUT_MAX        ((proven_size_t)1024)
/** @brief The shortest salt. RFC 9106 recommends 16 bytes, random for each password. */
#define PROVEN_ARGON2_SALT_MIN       ((proven_size_t)8)

/** @brief The costs of one Argon2id computation. All three are part of the output. */
typedef struct {
    proven_u32 memory_kib;   /**< memory, in KiB (RFC 9106's m) */
    proven_u32 passes;       /**< passes over the memory (t) */
    proven_u32 lanes;        /**< lanes (p); 1 unless the other side uses more */
} proven_argon2_params_t;

/**
 * @brief Argon2id of `password` and `salt` into `out.size` bytes, with an optional `secret` and
 *        associated data `ad` (either may be empty).
 * @return PROVEN_OK; PROVEN_ERR_INVALID_ARG for an invalid allocator, a null pointer with a
 *         non-zero size, or a parameter, salt or output length outside the limits above;
 *         PROVEN_ERR_OVERFLOW for memory this build cannot count; PROVEN_ERR_NOMEM when the
 *         allocator refuses. On any error `out` is zeroed (when it is not null).
 * @note `out` may overlap `password`, `salt`, `secret` or `ad` - deriving a key into the
 *       password's own buffer, say: it is written only once the inputs have been read.
 */
[[nodiscard]]
proven_err_t proven_argon2id(proven_allocator_t alloc, proven_mem_view_t password, proven_mem_view_t salt,
                             proven_mem_view_t secret, proven_mem_view_t ad, proven_argon2_params_t params,
                             proven_mem_mut_t out);

/*
 * The PHC string format: one text that carries the variant, the version, the parameters, the
 * salt and the hash, for storing a password -
 *
 *     $argon2id$v=19$m=65536,t=3,p=1$<salt>$<hash>
 *
 * - <salt> and <hash> in standard Base64 (`+` `/`) without `=` padding, as the reference
 * implementation and libsodium write them. A secret is not in the text and must be passed again
 * to check it; associated data is not supported in this form.
 */

/** @brief The longest salt the PHC functions take, in bytes. */
#define PROVEN_ARGON2_PHC_SALT_MAX   ((proven_size_t)64)
/** @brief A buffer of this many bytes holds any PHC string these functions write, with its NUL. */
#define PROVEN_ARGON2_PHC_MAX        ((proven_size_t)1536)

/**
 * @brief Hash `password` with `salt` (8..64 bytes; use 16 random bytes) into a PHC string with a
 *        hash of `hash_len` bytes (4..1024; 32 is usual) in `text`, NUL-terminated.
 * @param written_out the string's length without the NUL; may be null.
 * @return As proven_argon2id; PROVEN_ERR_INVALID_ARG also for a salt longer than 64 bytes;
 *         PROVEN_ERR_OUT_OF_BOUNDS when `text` is too short (PROVEN_ARGON2_PHC_MAX is always
 *         enough). On error `text` holds an empty string when it has room for one.
 */
[[nodiscard]]
proven_err_t proven_argon2id_phc_hash(proven_allocator_t alloc, proven_mem_view_t password, proven_mem_view_t salt,
                                      proven_mem_view_t secret, proven_argon2_params_t params, proven_size_t hash_len,
                                      proven_mem_mut_t text, proven_size_t *written_out);

/**
 * @brief Check `password` (and the `secret` it was hashed with, or an empty view) against a PHC
 *        string `text` (without a NUL; a trailing NUL is not part of it).
 *
 * Only `$argon2id$v=19$m=M,t=T,p=P$<salt>$<hash>` is read, the parameters in that order, as
 * decimal numbers without a sign or a leading zero; nothing may follow the hash. The hash is
 * compared in constant time.
 *
 * The cost is the string's, and whoever wrote the string chose it. `limit` caps it below this
 * library's limits: a string asking for more memory, passes or lanes than `limit` is refused
 * before any memory is taken or any work done. NULL means this library's limits alone, and so
 * does a field of 0 (`{ .memory_kib = 256 * 1024 }` caps the memory only).
 * @return PROVEN_OK when the password matches; PROVEN_ERR_UNTRUSTED when it does not;
 *         PROVEN_ERR_INVALID_FORMAT for a text not of that form (another variant or version
 *         included); PROVEN_ERR_INVALID_ARG for parameters, a salt or a hash outside this
 *         library's limits (a salt over 64 bytes too); PROVEN_ERR_LIMIT for parameters within
 *         them but over `limit`; PROVEN_ERR_OVERFLOW and PROVEN_ERR_NOMEM as proven_argon2id.
 */
[[nodiscard]]
proven_err_t proven_argon2id_phc_verify(proven_allocator_t alloc, proven_mem_view_t password,
                                        proven_mem_view_t secret, proven_mem_view_t text,
                                        const proven_argon2_params_t *limit);

#endif /* PROVEN_ARGON2_H */
