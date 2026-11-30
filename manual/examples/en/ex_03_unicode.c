#include "example.h"
#include <string.h>

/*
 * Case beyond ASCII: text by the full mappings, one code point at a time, and an identifier.
 */

int main(void) {
    proven_allocator_t heap = proven_heap_allocator();
    proven_u8str_t s = { 0 };

    /* Text takes the full mappings: one code point may become up to three. */
    EXAMPLE_REQUIRE(proven_u8str_append_upper(heap, &s, PROVEN_LIT("stra\xc3\x9f" "e"), PROVEN_CASE_ROOT) == PROVEN_OK &&
                    proven_u8str_view_eq(proven_u8str_as_view(&s), PROVEN_LIT("STRASSE")), "one letter became two");
    EXAMPLE_REQUIRE(proven_cp_to_upper(0xDF) == 0xDF, "the simple mapping leaves it alone");
    EXAMPLE_REQUIRE(proven_u8str_reset(&s) == PROVEN_OK, "empty again");

    /* Whose rules: a value in the call, never a locale. */
    EXAMPLE_REQUIRE(proven_u8str_append_lower(heap, &s, PROVEN_LIT("I"), PROVEN_CASE_TURKIC) == PROVEN_OK &&
                    proven_u8str_view_eq(proven_u8str_as_view(&s), PROVEN_LIT("\xc4\xb1")), "a dotless i");
    EXAMPLE_REQUIRE(proven_u8str_reset(&s) == PROVEN_OK, "empty again");

    /* To compare, fold: no allocation, or a key to keep. Nothing is normalized. */
    EXAMPLE_REQUIRE(proven_u8str_view_eq_fold(PROVEN_LIT("STRASSE"), PROVEN_LIT("stra\xc3\x9f" "e")), "the same word");
    EXAMPLE_REQUIRE(proven_u8str_append_fold(heap, &s, PROVEN_LIT("\xce\xa3\xce\x91\xce\xa3")) == PROVEN_OK &&
                    proven_u8str_view_eq(proven_u8str_as_view(&s), PROVEN_LIT("\xcf\x83\xce\xb1\xcf\x83")), "a key for a map");
    EXAMPLE_REQUIRE(!proven_u8str_view_eq_fold(PROVEN_LIT("\xea\xb0\x80"), PROVEN_LIT("\xe1\x84\x80\xe1\x85\xa1")), "composed and decomposed Hangul stay different");

    /* An identifier, as UAX #31 has it. */
    const proven_u8str_view_t text = PROVEN_LIT("\xeb\xb3\x80\xec\x88\x98" "1 = x");
    proven_size_t pos = 0;
    while (pos < text.size) {
        const proven_utf8_char_t c = proven_utf8_decode_next(text, pos);
        if (c.err != PROVEN_OK || !(pos == 0 ? proven_cp_is_id_start(c.cp) : proven_cp_is_id_continue(c.cp))) break;
        pos += c.len;
    }
    EXAMPLE_REQUIRE(pos == 7, "two letters and a digit");

    /* Classes of one code point. */
    EXAMPLE_REQUIRE(proven_cp_is_alphabetic(0xAC00) && !proven_cp_is_uppercase(0xAC00) && !proven_cp_is_lowercase(0xAC00), "a letter without case");
    EXAMPLE_REQUIRE(proven_cp_is_decimal(0x0967) && proven_cp_is_whitespace(0x3000), "a Devanagari digit, an ideographic space");
    EXAMPLE_REQUIRE(proven_cp_to_title(0x01C6) == 0x01C5 && proven_cp_to_lower(0x0394) == 0x03B4 && proven_cp_fold(0x03C2) == 0x03C3, "simple mappings");

    proven_u8str_destroy(heap, &s);
    return EXAMPLE_OK();
}
