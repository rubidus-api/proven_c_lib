/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_PKCS12_H
#define PROVEN_PKCS12_H

#include "proven/types.h"
#include "proven/error.h"
#include "proven/memory.h"
#include "proven/allocator.h"
#include "proven/buffer.h"
#include "proven/u8str.h"
#include "proven/random.h"

/**
 * @file pkcs12.h
 * @brief PKCS #12 key stores (RFC 7292), the ".p12" / ".pfx" files keytool and OpenSSL write:
 *        read into the PEM proven_tls_options_t takes, and written in keytool's form. (Windows'
 *        AES-256 export uses the same algorithms; no Windows-made store has been run yet.)
 *
 * Read:
 * - PBES2 (RFC 8018): PBKDF2 with HMAC-SHA1 (the default when the field is absent), -SHA256,
 *   -SHA384 or -SHA512, then AES-128/192/256-CBC. Key bags shrouded so, or plain inside the store.
 * - The MAC of RFC 7292 appendix B with SHA-1, SHA-256, SHA-384 or SHA-512, checked first and in
 *   constant time: a wrong password is found before anything is decrypted.
 * - BER as well as DER (indefinite lengths, constructed OCTET STRINGs), at every level.
 * - Refused: the old PKCS #12 PBE forms (3DES, RC2, RC4 - OpenSSL 1.x's default and Windows'
 *   "TripleDES-SHA1" export: re-export with AES), the RFC 9579 PBMAC1 MAC, stores protected by a
 *   public key, and (unless allow_no_mac) stores with no MAC.
 *
 * The password is UTF-8. The MAC's key derivation takes it as BMPString (UTF-16BE) with two zero
 * bytes added; PBKDF2 takes the UTF-8 bytes. keytool refuses a password that is not ASCII, so its
 * stores never have one. An empty password is tried both ways tools write it for the MAC.
 *
 * Bounds for a file nobody vouches for: each iteration count at most max_iterations, all of them
 * together at most max_work, at most 256 bags, max_certs certificates; the derived keys, the
 * password's BMP form and every decrypted byte are wiped before they are freed.
 *
 * Nothing in the certificates or the key is parsed beyond its outer SEQUENCE: what comes out goes
 * to proven_tls_options_t or proven_pkey_parse, which check them.
 *
 * Pure computation with an allocator; part of the freestanding profile.
 */

/** @brief The default cap on one iteration count (keytool writes 10,000, OpenSSL 3 2,048). */
#define PROVEN_PKCS12_DEFAULT_MAX_ITERATIONS ((proven_u32)2000000u)
/** @brief The default cap on all iteration counts of one read together. */
#define PROVEN_PKCS12_DEFAULT_MAX_WORK ((proven_u64)8000000u)
/** @brief The default cap on certificates in a store, and the most a write takes. */
#define PROVEN_PKCS12_DEFAULT_MAX_CERTS ((proven_size_t)64u)

/** @brief Why a read or a write failed, finer than the error code. */
typedef enum {
    PROVEN_PKCS12_WHY_NONE = 0,
    PROVEN_PKCS12_WHY_NOT_PKCS12,            /**< INVALID_FORMAT: not a version-3 PFX, or a part of the wrong shape */
    PROVEN_PKCS12_WHY_WRONG_PASSWORD,        /**< UNTRUSTED: the MAC (or, without one, the padding) does not match */
    PROVEN_PKCS12_WHY_PUBLIC_KEY_PROTECTED,  /**< UNSUPPORTED: authSafe as SignedData or EnvelopedData */
    PROVEN_PKCS12_WHY_OLD_PBE,               /**< UNSUPPORTED: 3DES, RC2, RC4: re-export with AES */
    PROVEN_PKCS12_WHY_ALGORITHM,             /**< UNSUPPORTED: another KDF, PRF, cipher or MAC digest */
    PROVEN_PKCS12_WHY_PBMAC1,                /**< UNSUPPORTED: the RFC 9579 MAC */
    PROVEN_PKCS12_WHY_NO_MAC,                /**< UNSUPPORTED: no MacData, and allow_no_mac is false */
    PROVEN_PKCS12_WHY_SEVERAL_KEYS,          /**< UNSUPPORTED: two or more keys (with that alias) */
    PROVEN_PKCS12_WHY_ALIAS_NOT_FOUND,       /**< NOT_FOUND: no key bag has that friendlyName */
    PROVEN_PKCS12_WHY_NO_KEY,                /**< INVALID_FORMAT: no key bag */
    PROVEN_PKCS12_WHY_NO_CERT,               /**< INVALID_FORMAT: no certificate */
    PROVEN_PKCS12_WHY_LIMIT                  /**< LIMIT: an iteration count, the total work, certificates or bags */
} proven_pkcs12_why_t;

/** @brief How a read is bounded and which key it takes. Zero fields take the defaults. */
typedef struct {
    proven_u32 max_iterations;   /**< 0: PROVEN_PKCS12_DEFAULT_MAX_ITERATIONS, per count */
    proven_u64 max_work;         /**< 0: PROVEN_PKCS12_DEFAULT_MAX_WORK, all counts together */
    proven_size_t max_certs;     /**< 0: PROVEN_PKCS12_DEFAULT_MAX_CERTS */
    proven_u8str_view_t alias;   /**< the key bag's friendlyName; empty: the store must hold one key */
    bool allow_no_mac;           /**< read a store with no MAC; a wrong password then shows only as bad padding */
} proven_pkcs12_opts_t;

/** @brief What a read gives. Free with proven_pkcs12_destroy and the same allocator. */
typedef struct {
    proven_u8str_t cert_pem;     /**< "CERTIFICATE" blocks: the key's own first, then the rest in file order */
    proven_u8str_t key_pem;      /**< one "PRIVATE KEY" block (PKCS #8, not encrypted) */
    proven_size_t certs;         /**< how many blocks cert_pem holds */
    bool key_cert_matched;       /**< the first certificate carries the key's localKeyID; when false
                                  *   it is only the file's first, and the caller may check it */
    proven_pkcs12_why_t why;     /**< set on error too; the rest of *out is then empty */
} proven_pkcs12_t;

/**
 * @brief Read a PKCS #12 store into PEM.
 *
 * With alias empty the store must hold exactly one key; with it, the key bag of that
 * friendlyName. Every certificate goes into cert_pem, the key's own (same localKeyID) first.
 *
 * @param opts may be NULL: every default.
 * @return PROVEN_OK; PROVEN_ERR_INVALID_ARG (a NULL pointer, an invalid allocator, a password that
 *         is not UTF-8); PROVEN_ERR_INVALID_FORMAT; PROVEN_ERR_UNSUPPORTED; PROVEN_ERR_LIMIT;
 *         PROVEN_ERR_UNTRUSTED (a wrong password or a changed file); PROVEN_ERR_NOT_FOUND;
 *         PROVEN_ERR_NOMEM. out->why says which case; on an error the rest of *out is empty and
 *         needs no destroy.
 */
[[nodiscard]]
proven_err_t proven_pkcs12_read(proven_allocator_t alloc, proven_mem_view_t file, proven_u8str_view_t password,
                                const proven_pkcs12_opts_t *opts, proven_pkcs12_t *out);

/** @brief Wipe the key, free both strings, and empty *p. NULL-safe. */
void proven_pkcs12_destroy(proven_allocator_t alloc, proven_pkcs12_t *p);

/** @brief One key and its certificates, to write. */
typedef struct {
    proven_mem_view_t key;       /**< PKCS #8: one "PRIVATE KEY" PEM block, or its DER */
    proven_mem_view_t certs;     /**< "CERTIFICATE" PEM blocks, the key's own first; or one DER certificate */
    proven_u8str_view_t alias;   /**< the entry's friendlyName; empty: none */
    proven_u32 iterations;       /**< 0: 10,000 (keytool's); at most PROVEN_PKCS12_DEFAULT_MAX_ITERATIONS */
} proven_pkcs12_entry_t;

/**
 * @brief Write a PKCS #12 store as keytool does: the key shrouded in a Data, the certificates in
 *        an EncryptedData, PBES2 with PBKDF2-HMAC-SHA256 and AES-256-CBC, the SHA-256 MAC, salts
 *        and IVs from `rng`. DER.
 *
 * The key bag and the first certificate carry localKeyID (the SHA-1 of that certificate) and,
 * with an alias, friendlyName. Inputs are checked for shape only. A password that is not ASCII is
 * written as proven_pkcs12_read reads it, but keytool cannot open such a store.
 *
 * @return PROVEN_OK and *out owning the file (free with proven_buf_destroy); PROVEN_ERR_INVALID_ARG
 *         (NULL pointers, an invalid allocator or rng, an empty or non-UTF-8 password, a key or a
 *         certificate that is not one DER SEQUENCE, no certificate, more than
 *         PROVEN_PKCS12_DEFAULT_MAX_CERTS, iterations over the cap); PROVEN_ERR_UNSUPPORTED (a PEM
 *         key under another label than "PRIVATE KEY"); PROVEN_ERR_NOMEM. Every plain copy of the
 *         key made on the way is wiped.
 */
[[nodiscard]]
proven_err_t proven_pkcs12_write(proven_allocator_t alloc, const proven_pkcs12_entry_t *entry, proven_u8str_view_t password,
                                 proven_rng_t rng, proven_buf_t *out);

#endif /* PROVEN_PKCS12_H */
