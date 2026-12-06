/* SPDX-License-Identifier: MIT */
#ifndef TEST_UNIT_SMALL_TABLES_COPY_H
#define TEST_UNIT_SMALL_TABLES_COPY_H

/* The decimal engine and the hashes compiled again with the size switches on, every external name
 * replaced, so that the copies sit next to the library's in one program. */

#undef PROVEN_FLOAT_DECIMAL_SMALL
#define PROVEN_FLOAT_DECIMAL_SMALL 1
#undef PROVEN_CRC32_SMALL
#define PROVEN_CRC32_SMALL 1
#undef PROVEN_CRC64_SMALL
#define PROVEN_CRC64_SMALL 1

#define proven_float_bits_f32 small_float_bits_f32
#define proven_float_bits_f64 small_float_bits_f64
#define proven_float_mul_u64_u64_to_u128 small_float_mul_u64_u64_to_u128
#define proven_float_bigint_divmod_u64 small_float_bigint_divmod_u64
#define proven_float_scaled_round_digits small_float_scaled_round_digits
#define proven_float_scaled_round_sig_digits small_float_scaled_round_sig_digits
#define proven_float_shortest_digits small_float_shortest_digits
#define proven_float_shortest_digits_f32 small_float_shortest_digits_f32
#define proven_float_parse_ascii_token small_float_parse_ascii_token
#define proven_float_convert_decimal small_float_convert_decimal
#define proven_float_convert_decimal_observed small_float_convert_decimal_observed
#define proven_float_normalize_scientific small_float_normalize_scientific
#define proven_crc32 small_crc32
#define proven_crc32_update small_crc32_update
#define proven_crc64 small_crc64
#define proven_crc64_update small_crc64_update
#define proven_crc_force_portable_ small_crc_force_portable_
#define proven_crc_is_hardware_ small_crc_is_hardware_
#define proven_float_from_bits small_float_from_bits
#define proven_hash_bytes small_hash_bytes
#define proven_hash_keyed small_hash_keyed

#include "../src/proven/float_decimal.c"
#include "../src/proven/hash.c"

#undef proven_float_bits_f32
#undef proven_float_bits_f64
#undef proven_float_mul_u64_u64_to_u128
#undef proven_float_bigint_divmod_u64
#undef proven_float_scaled_round_digits
#undef proven_float_scaled_round_sig_digits
#undef proven_float_shortest_digits
#undef proven_float_shortest_digits_f32
#undef proven_float_parse_ascii_token
#undef proven_float_convert_decimal
#undef proven_float_convert_decimal_observed
#undef proven_float_normalize_scientific
#undef proven_crc32
#undef proven_crc32_update
#undef proven_crc64
#undef proven_crc64_update
#undef proven_crc_force_portable_
#undef proven_crc_is_hardware_
#undef proven_float_from_bits
#undef proven_hash_bytes
#undef proven_hash_keyed

#endif
