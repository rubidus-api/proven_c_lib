/* SPDX-License-Identifier: MIT */
#include "proven/aead.h"
#include "proven_internal_crypto.h"
#include "proven/panic.h"
#include <stdint.h>

/* aead.h: the AEADs and raw ciphers the TLS and QUIC engines use, given a public face. */

proven_err_t proven_aes_gcm_init(proven_aes_gcm_t *ctx, proven_mem_view_t key) {
    if (!ctx || !key.ptr || (key.size != 16 && key.size != 32)) return PROVEN_ERR_INVALID_ARG;
    return proven_crypto_aes_gcm_init(ctx, key.ptr, key.size) ? PROVEN_OK : PROVEN_ERR_INVALID_ARG;
}

/* RFC-0068 A-1: past these the 32-bit counter wraps onto the tag's block. */
#if SIZE_MAX > 0xFFFFFFFFu
static bool gcm_fits(proven_size_t n) { return (proven_u64)n <= PROVEN_AES_GCM_MAX_BYTES; }
static bool chacha_fits(proven_size_t n) { return (proven_u64)n <= PROVEN_CHACHA20_POLY1305_MAX_BYTES; }
#else
/* A size of 32 bits is always below both limits. */
static bool gcm_fits(proven_size_t n) { (void)n; return true; }
static bool chacha_fits(proven_size_t n) { (void)n; return true; }
#endif

void proven_aes_gcm_seal(const proven_aes_gcm_t *ctx, const proven_byte_t nonce[12], proven_mem_view_t aad,
                         proven_mem_view_t plain, proven_byte_t *out, proven_byte_t tag[16]) {
    if (!gcm_fits(plain.size)) proven_panic("proven_aes_gcm_seal: more than PROVEN_AES_GCM_MAX_BYTES in one call");
    proven_crypto_aes_gcm_seal(ctx, nonce, aad, plain, out, tag);
}

proven_err_t proven_aes_gcm_open(const proven_aes_gcm_t *ctx, const proven_byte_t nonce[12], proven_mem_view_t aad,
                                 proven_mem_view_t cipher, const proven_byte_t tag[16], proven_byte_t *out) {
    if (!gcm_fits(cipher.size)) return PROVEN_ERR_INVALID_ARG;
    return proven_crypto_aes_gcm_open(ctx, nonce, aad, cipher, tag, out) ? PROVEN_OK : PROVEN_ERR_UNTRUSTED;
}

void proven_chacha20_poly1305_seal(const proven_byte_t key[32], const proven_byte_t nonce[12], proven_mem_view_t aad,
                                   proven_mem_view_t plain, proven_byte_t *out, proven_byte_t tag[16]) {
    if (!chacha_fits(plain.size)) proven_panic("proven_chacha20_poly1305_seal: more than PROVEN_CHACHA20_POLY1305_MAX_BYTES in one call");
    proven_crypto_chacha20poly1305_seal(key, nonce, aad, plain, out, tag);
}

proven_err_t proven_chacha20_poly1305_open(const proven_byte_t key[32], const proven_byte_t nonce[12], proven_mem_view_t aad,
                                           proven_mem_view_t cipher, const proven_byte_t tag[16], proven_byte_t *out) {
    if (!chacha_fits(cipher.size)) return PROVEN_ERR_INVALID_ARG;
    return proven_crypto_chacha20poly1305_open(key, nonce, aad, cipher, tag, out) ? PROVEN_OK : PROVEN_ERR_UNTRUSTED;
}

/* The subkey and the inner nonce of XChaCha20 (draft-irtf-cfrg-xchacha-03 section 2.3). */
static void xchacha_subkey(const proven_byte_t key[32], const proven_byte_t nonce[24], proven_byte_t sub[32], proven_byte_t inner[12]) {
    proven_crypto_hchacha20(key, nonce, sub);
    for (int i = 0; i < 4; ++i) inner[i] = 0;
    for (int i = 0; i < 8; ++i) inner[4 + i] = nonce[16 + i];
}

void proven_xchacha20_poly1305_seal(const proven_byte_t key[32], const proven_byte_t nonce[24], proven_mem_view_t aad,
                                    proven_mem_view_t plain, proven_byte_t *out, proven_byte_t tag[16]) {
    if (!chacha_fits(plain.size)) proven_panic("proven_xchacha20_poly1305_seal: more than PROVEN_CHACHA20_POLY1305_MAX_BYTES in one call");
    proven_byte_t sub[32], inner[12];
    xchacha_subkey(key, nonce, sub, inner);
    proven_crypto_chacha20poly1305_seal(sub, inner, aad, plain, out, tag);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = sub, .size = sizeof sub });
}

proven_err_t proven_xchacha20_poly1305_open(const proven_byte_t key[32], const proven_byte_t nonce[24], proven_mem_view_t aad,
                                            proven_mem_view_t cipher, const proven_byte_t tag[16], proven_byte_t *out) {
    if (!chacha_fits(cipher.size)) return PROVEN_ERR_INVALID_ARG;
    proven_byte_t sub[32], inner[12];
    xchacha_subkey(key, nonce, sub, inner);
    const bool ok = proven_crypto_chacha20poly1305_open(sub, inner, aad, cipher, tag, out);
    proven_mem_wipe((proven_mem_mut_t){ .ptr = sub, .size = sizeof sub });
    return ok ? PROVEN_OK : PROVEN_ERR_UNTRUSTED;
}

void proven_hchacha20(const proven_byte_t key[32], const proven_byte_t in[16], proven_byte_t out[32]) {
    proven_crypto_hchacha20(key, in, out);
}

void proven_chacha20(const proven_byte_t key[32], proven_u32 counter, const proven_byte_t nonce[12],
                     const proven_byte_t *in, proven_byte_t *out, proven_size_t len) {
    PROVEN_CT_PUBLIC(&counter, sizeof counter);                    /* a counter is public, as a nonce is */
    const proven_u64 blocks = ((proven_u64)len + 63u) / 64u;
    if (blocks > (proven_u64)0xFFFFFFFFu - counter + 1u) proven_panic("proven_chacha20: the block counter would wrap");
    proven_crypto_chacha20(key, counter, nonce, in, out, len);
}

proven_err_t proven_aes_init(proven_aes_t *ctx, proven_mem_view_t key) {
    if (!ctx || !key.ptr || (key.size != 16 && key.size != 32)) return PROVEN_ERR_INVALID_ARG;
    return proven_crypto_aes_init(ctx, key.ptr, key.size) ? PROVEN_OK : PROVEN_ERR_INVALID_ARG;
}

void proven_aes_encrypt_block(const proven_aes_t *ctx, const proven_byte_t in[16], proven_byte_t out[16]) {
    proven_crypto_aes_block(ctx, in, out);
}

bool proven_aes_hw_available(void) { return proven_crypto_aes_hw_available(); }
