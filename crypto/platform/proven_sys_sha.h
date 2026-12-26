/* SPDX-License-Identifier: MIT */
#ifndef PROVEN_SYS_SHA_H
#define PROVEN_SYS_SHA_H

/* The processor's SHA-256 instructions, where it has them: x86, 64-bit and 32-bit (the SHA
 * extensions), and AArch64 (the ARMv8 cryptography extension). Detection is at run time.
 * Everything else, and every freestanding build, reports "none" and is never called. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* True when the call below may be used on this processor. It asks the processor each time: the
 * caller keeps the answer. */
bool proven_sys_sha256_available(void);

/* SHA-256's compression (FIPS 180-4 section 6.2.2) over `blocks` blocks of 64 bytes at `data`.
 * `k` is the standard's 64 constants. No branch and no address depends on the data. */
void proven_sys_sha256_blocks(uint32_t state[8], const uint8_t *data, size_t blocks, const uint32_t k[64]);

#endif
