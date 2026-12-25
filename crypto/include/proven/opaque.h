/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_OPAQUE_H
#define PROVEN_OPAQUE_H

#include "proven/types.h"
#include "proven/error.h"
#include "proven/memory.h"
#include "proven/allocator.h"
#include "proven/random.h"
#include "proven/argon2.h"

/**
 * @file opaque.h
 * @brief OPAQUE (RFC 9807): a password login in which the server never sees the password -
 *        proven_crypto (RFC-0085).
 *
 * READ THIS FIRST: on the server a login has succeeded only when proven_opaque_login_check returns
 * PROVEN_OK. proven_opaque_login_answer answers everyone, accounts that do not exist included, and
 * its PROVEN_OK says nothing about the password.
 *
 * The configuration is RFC 9807's first recommendation: ristretto255-SHA512 for the OPRF,
 * HKDF-SHA-512, HMAC-SHA-512, SHA-512, and 3DH over ristretto255. The stretching function is the
 * application's (proven_opaque_ksf_t).
 *
 *     registration   client                              server
 *                    register_start   -- request 32 -->  register_answer
 *                    register_finish  <- response 64 --
 *                                     -- record 192 -->  store it with the account
 *
 *     login          login_start      -- KE1 96 ------>  login_answer
 *                    login_finish     <- KE2 320 ------
 *                                     -- KE3 64 ------>  login_check
 *
 * After a login both sides hold the same 64-byte session key, new each time. The client also has
 * an export key of 64 bytes, the same at registration and at each login, that the server never
 * learns: for encrypting what the server is to store without reading.
 *
 * What it does not do:
 *
 * - Someone who takes the server's whole store can still try passwords offline, at the price of
 *   one stretching a guess.
 * - Limiting guesses online is the application's. The client knows from KE2 whether its guess was
 *   right and need not send KE3: count every login_answer without a good login_check as a failure.
 * - Registration must run over a private channel to a server that is known: TLS. It shows a
 *   stranger whether an account exists, if the application lets it be asked.
 * - It is not post-quantum, and this implementation has had no outside audit.
 *
 * Errors. Every function that returns proven_err_t zeroes its outputs on error. A finish or a check
 * ends its state, which is wiped whatever the result: a second try starts from the beginning.
 *
 * Secrets: the password, the states, the server's secrets, the record's masking key and both keys
 * are SECRET, and the code takes the same time whatever they are. Argon2id, by its own design,
 * reads memory at addresses that depend on what it stretches. Lengths are not secret, the
 * password's included: it is never sent.
 *
 * Pure computation: no OS, and no allocation but the stretching function's; part of the
 * freestanding profile. Every `rng` must be a cryptographic generator (proven_chacha_rng_t, seeded
 * by the operating system). What a call writes must not overlap anything else it is given.
 */

#define PROVEN_OPAQUE_REQUEST_SIZE  ((proven_size_t)32)    /**< registration request, client to server */
#define PROVEN_OPAQUE_RESPONSE_SIZE ((proven_size_t)64)    /**< registration response, server to client */
#define PROVEN_OPAQUE_RECORD_SIZE   ((proven_size_t)192)   /**< record, client to server, to be stored */
#define PROVEN_OPAQUE_KE1_SIZE      ((proven_size_t)96)    /**< first login message, client to server */
#define PROVEN_OPAQUE_KE2_SIZE      ((proven_size_t)320)   /**< second, server to client */
#define PROVEN_OPAQUE_KE3_SIZE      ((proven_size_t)64)    /**< third, client to server */
#define PROVEN_OPAQUE_KEY_SIZE      ((proven_size_t)64)    /**< a session key or an export key */
#define PROVEN_OPAQUE_SERVER_SIZE   ((proven_size_t)224)   /**< the server's secrets, encoded */
/** @brief The longest password, identity or context, in bytes. */
#define PROVEN_OPAQUE_INPUT_MAX     ((proven_size_t)65535)

/**
 * @brief The server's long-term secrets, one set for all accounts: fill it with
 *        proven_opaque_server_create or proven_opaque_server_decode. SECRET but for the public keys.
 *
 * Without it no stored record can be used, and it cannot be replaced without registering every
 * account again. Back it up, apart from the records: the two together are what an offline guess needs.
 */
typedef struct {
    proven_byte_t oprf_seed[64];
    proven_byte_t private_key[32];
    proven_byte_t public_key[32];
    proven_byte_t fake_public_key[32];    /* the record that answers for accounts that do not exist */
    proven_byte_t fake_masking_key[64];
} proven_opaque_server_t;

/** @brief The client's side of one registration or login. SECRET; its fields are not an interface. */
typedef struct {
    proven_byte_t blind[32];
    proven_byte_t secret[32];
    proven_byte_t ke1[96];
    proven_byte_t stage;
} proven_opaque_client_state_t;

/** @brief The server's side of one login. SECRET; its fields are not an interface. */
typedef struct {
    proven_byte_t expected_ke3[64];
    proven_byte_t session_key[64];
    proven_byte_t stage;
} proven_opaque_server_state_t;

/**
 * @brief Who the two sides are, and what else a login is bound to. Client and server must give the
 *        same bytes, or the login fails as for a wrong password.
 */
typedef struct {
    proven_mem_view_t client_identity;    /**< a user name, say; empty: the client's public key. Fixed at registration. */
    proven_mem_view_t server_identity;    /**< a domain name, say; empty: the server's public key. Fixed at registration. */
    proven_mem_view_t context;            /**< for this login only, ignored at registration. Give it what
                                           *   proven_tls_export returns on both ends of the TLS connection: a
                                           *   login relayed over another connection then fails. */
} proven_opaque_ids_t;

/**
 * @brief The stretching function, which makes each guess at a password expensive. It runs on the
 *        client only, once at registration and once a login.
 *
 * `stretch` turns 64 secret bytes into 64, the same ones each time, and returns PROVEN_OK or an
 * error that the calling function then returns. It is part of the registration: with another
 * function, or other parameters, the password no longer works. There is no default.
 */
typedef struct {
    proven_err_t (*stretch)(void *ctx, const proven_byte_t in[64], proven_byte_t out[64]);
    void *ctx;
} proven_opaque_ksf_t;

/** @brief Argon2id as the stretching function: where its memory comes from, and its costs. */
typedef struct {
    proven_allocator_t alloc;
    proven_argon2_params_t params;
} proven_opaque_argon2id_t;

/**
 * @brief Stretch with Argon2id (salt of 16 zero bytes, 64 bytes out, as RFC 9807 section 7 has it).
 *        `argon2id` must outlive every use of the result.
 *
 * RFC 9807 recommends 2 GiB, 1 pass and 4 lanes; RFC 9106's choice for less memory is 64 MiB, 3
 * passes and 4 lanes. The parameters cannot be changed later without registering again.
 */
[[nodiscard]]
proven_opaque_ksf_t proven_opaque_ksf_argon2id(proven_opaque_argon2id_t *argon2id);

/* ---- the server's secrets ---- */

/** @brief Make the server's secrets, once. @return PROVEN_ERR_INVALID_ARG for a null pointer or an invalid `rng`. */
[[nodiscard]]
proven_err_t proven_opaque_server_create(proven_rng_t rng, proven_opaque_server_t *server);

/** @brief The secrets as bytes, for storing. SECRET. Does nothing for a null pointer. */
void proven_opaque_server_encode(const proven_opaque_server_t *server, proven_byte_t out[PROVEN_OPAQUE_SERVER_SIZE]);

/**
 * @brief The secrets from the bytes proven_opaque_server_encode wrote.
 * @return PROVEN_ERR_INVALID_FORMAT for another length, or when the public keys are not what they
 *         should be: the bytes were damaged. Damage to the OPRF seed cannot be seen.
 *         PROVEN_ERR_INVALID_ARG for a null pointer.
 */
[[nodiscard]]
proven_err_t proven_opaque_server_decode(proven_mem_view_t bytes, proven_opaque_server_t *server);

/* ---- registration ---- */

/**
 * @brief Client: begin a registration. The password is not kept: give it again at the finish.
 * @return PROVEN_ERR_INVALID_ARG for a null pointer, an invalid `rng` or a password longer than
 *         PROVEN_OPAQUE_INPUT_MAX.
 */
[[nodiscard]]
proven_err_t proven_opaque_register_start(proven_rng_t rng, proven_mem_view_t password, proven_opaque_client_state_t *state,
                                          proven_byte_t request[PROVEN_OPAQUE_REQUEST_SIZE]);

/**
 * @brief Server: answer a registration request.
 * @param credential_id names the account, for ever and for it alone: at each login the same bytes.
 *        Not empty; not secret.
 * @return PROVEN_ERR_INVALID_FORMAT for a request that is not one; PROVEN_ERR_INVALID_ARG for a null
 *         pointer or an empty `credential_id`.
 */
[[nodiscard]]
proven_err_t proven_opaque_register_answer(const proven_opaque_server_t *server, proven_mem_view_t credential_id,
                                           const proven_byte_t request[PROVEN_OPAQUE_REQUEST_SIZE],
                                           proven_byte_t response[PROVEN_OPAQUE_RESPONSE_SIZE]);

/**
 * @brief Client: finish a registration, with the password it began with. The record goes to the
 *        server over the same private channel, and is stored there; the export key stays.
 * @return PROVEN_ERR_INVALID_FORMAT for a response that is not one; PROVEN_ERR_INVALID_STATE for a
 *         state that proven_opaque_register_start did not make or that was used;
 *         PROVEN_ERR_INVALID_ARG for a null pointer, an invalid `rng`, no stretching function, or a
 *         password or identity longer than PROVEN_OPAQUE_INPUT_MAX; the stretching function's error.
 */
[[nodiscard]]
proven_err_t proven_opaque_register_finish(proven_opaque_ksf_t ksf, proven_rng_t rng, proven_mem_view_t password,
                                           proven_opaque_client_state_t *state,
                                           const proven_byte_t response[PROVEN_OPAQUE_RESPONSE_SIZE],
                                           const proven_opaque_ids_t *ids,
                                           proven_byte_t record[PROVEN_OPAQUE_RECORD_SIZE],
                                           proven_byte_t export_key[PROVEN_OPAQUE_KEY_SIZE]);

/* ---- login ---- */

/** @brief Client: begin a login. The password is not kept. Errors as proven_opaque_register_start. */
[[nodiscard]]
proven_err_t proven_opaque_login_start(proven_rng_t rng, proven_mem_view_t password, proven_opaque_client_state_t *state,
                                       proven_byte_t ke1[PROVEN_OPAQUE_KE1_SIZE]);

/**
 * @brief Server: answer a login. PROVEN_OK does NOT mean the password was right.
 * @param record the account's record, or an empty view when there is no such account: the answer then
 *        looks like any other, and proven_opaque_login_check will fail. Give `credential_id` and `ids`
 *        the values they would have if it existed. Evening out the time of the lookup is the caller's.
 * @return PROVEN_ERR_INVALID_FORMAT for a KE1 that is not one; PROVEN_ERR_INVALID_ARG for a null
 *         pointer, an invalid `rng`, an empty `credential_id`, an identity or context longer than
 *         PROVEN_OPAQUE_INPUT_MAX, or a record of another length or whose public key is not one.
 */
[[nodiscard]]
proven_err_t proven_opaque_login_answer(proven_rng_t rng, const proven_opaque_server_t *server, proven_mem_view_t record,
                                        proven_mem_view_t credential_id, const proven_opaque_ids_t *ids,
                                        const proven_byte_t ke1[PROVEN_OPAQUE_KE1_SIZE], proven_opaque_server_state_t *state,
                                        proven_byte_t ke2[PROVEN_OPAQUE_KE2_SIZE]);

/**
 * @brief Client: finish a login. On PROVEN_OK the password was right and the server is the one of the
 *        registration; send `ke3`. The session key and the export key come out only then.
 * @return PROVEN_ERR_UNTRUSTED for a wrong password, an account that does not exist, a changed
 *         message, other identities or another context: which one is not said.
 *         PROVEN_ERR_INVALID_FORMAT for a KE2 whose elements are none. PROVEN_ERR_INVALID_STATE,
 *         PROVEN_ERR_INVALID_ARG and the stretching function's error as proven_opaque_register_finish.
 */
[[nodiscard]]
proven_err_t proven_opaque_login_finish(proven_opaque_ksf_t ksf, proven_mem_view_t password, proven_opaque_client_state_t *state,
                                        const proven_byte_t ke2[PROVEN_OPAQUE_KE2_SIZE], const proven_opaque_ids_t *ids,
                                        proven_byte_t ke3[PROVEN_OPAQUE_KE3_SIZE],
                                        proven_byte_t session_key[PROVEN_OPAQUE_KEY_SIZE],
                                        proven_byte_t export_key[PROVEN_OPAQUE_KEY_SIZE]);

/**
 * @brief Server: check the client's last message. PROVEN_OK means the client knew the password, and
 *        only then is there a session key.
 * @return PROVEN_ERR_UNTRUSTED when it did not; PROVEN_ERR_INVALID_STATE for a state that
 *         proven_opaque_login_answer did not make or that was used; PROVEN_ERR_INVALID_ARG for a null
 *         pointer.
 */
[[nodiscard]]
proven_err_t proven_opaque_login_check(proven_opaque_server_state_t *state, const proven_byte_t ke3[PROVEN_OPAQUE_KE3_SIZE],
                                       proven_byte_t session_key[PROVEN_OPAQUE_KEY_SIZE]);

#endif /* PROVEN_OPAQUE_H */
