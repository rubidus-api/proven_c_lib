#include "example.h"
#include <string.h>

/*
 * ASCII 밖의 대소문자: 완전 변환으로 텍스트를, 코드포인트 하나씩, 그리고 식별자.
 */

int main(void) {
    proven_allocator_t heap = proven_heap_allocator();
    proven_u8str_t s = { 0 };

    /* 텍스트에는 완전 변환을 쓴다: 코드포인트 하나가 셋까지 될 수 있다. */
    EXAMPLE_REQUIRE(proven_u8str_append_upper(heap, &s, PROVEN_LIT("stra\xc3\x9f" "e"), PROVEN_CASE_ROOT) == PROVEN_OK &&
                    proven_u8str_view_eq(proven_u8str_as_view(&s), PROVEN_LIT("STRASSE")), "one letter became two");
    EXAMPLE_REQUIRE(proven_cp_to_upper(0xDF) == 0xDF, "the simple mapping leaves it alone");
    EXAMPLE_REQUIRE(proven_u8str_reset(&s) == PROVEN_OK, "empty again");

    /* 누구의 규칙인가: 로케일이 아니라 호출에 넘기는 값이다. */
    EXAMPLE_REQUIRE(proven_u8str_append_lower(heap, &s, PROVEN_LIT("I"), PROVEN_CASE_TURKIC) == PROVEN_OK &&
                    proven_u8str_view_eq(proven_u8str_as_view(&s), PROVEN_LIT("\xc4\xb1")), "a dotless i");
    EXAMPLE_REQUIRE(proven_u8str_reset(&s) == PROVEN_OK, "empty again");

    /* 비교하려면 접는다: 할당 없이, 또는 보관할 키로. 정규화는 하지 않는다. */
    EXAMPLE_REQUIRE(proven_u8str_view_eq_fold(PROVEN_LIT("STRASSE"), PROVEN_LIT("stra\xc3\x9f" "e")), "the same word");
    EXAMPLE_REQUIRE(proven_u8str_append_fold(heap, &s, PROVEN_LIT("\xce\xa3\xce\x91\xce\xa3")) == PROVEN_OK &&
                    proven_u8str_view_eq(proven_u8str_as_view(&s), PROVEN_LIT("\xcf\x83\xce\xb1\xcf\x83")), "a key for a map");
    EXAMPLE_REQUIRE(!proven_u8str_view_eq_fold(PROVEN_LIT("\xea\xb0\x80"), PROVEN_LIT("\xe1\x84\x80\xe1\x85\xa1")), "composed and decomposed Hangul stay different");

    /* UAX #31의 식별자. */
    const proven_u8str_view_t text = PROVEN_LIT("\xeb\xb3\x80\xec\x88\x98" "1 = x");
    proven_size_t pos = 0;
    while (pos < text.size) {
        const proven_utf8_char_t c = proven_utf8_decode_next(text, pos);
        if (c.err != PROVEN_OK || !(pos == 0 ? proven_cp_is_id_start(c.cp) : proven_cp_is_id_continue(c.cp))) break;
        pos += c.len;
    }
    EXAMPLE_REQUIRE(pos == 7, "two letters and a digit");

    /* 코드포인트 하나의 분류. */
    EXAMPLE_REQUIRE(proven_cp_is_alphabetic(0xAC00) && !proven_cp_is_uppercase(0xAC00) && !proven_cp_is_lowercase(0xAC00), "a letter without case");
    EXAMPLE_REQUIRE(proven_cp_is_decimal(0x0967) && proven_cp_is_whitespace(0x3000), "a Devanagari digit, an ideographic space");
    EXAMPLE_REQUIRE(proven_cp_to_title(0x01C6) == 0x01C5 && proven_cp_to_lower(0x0394) == 0x03B4 && proven_cp_fold(0x03C2) == 0x03C3, "simple mappings");

    proven_u8str_destroy(heap, &s);
    return EXAMPLE_OK();
}
