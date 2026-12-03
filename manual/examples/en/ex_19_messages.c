#include "example.h"
#include "proven/locale.h"
#include "proven/locale_ready.h"

/*
 * Words that follow a number, in each place's way: plurals, messages, lists and times from now.
 */

static void say(const proven_locale_t *l, proven_u8str_view_t pattern, const proven_locale_msg_arg_t *args, proven_size_t n) {
    proven_byte_t buf[256];
    proven_size_t used = 0;
    EXAMPLE_REQUIRE(proven_locale_message(l, pattern, args, n, (proven_mem_mut_t){ .ptr = buf, .size = sizeof buf }, &used) == PROVEN_OK, "a message");
    proven_println("{}", PROVEN_ARG(((proven_u8str_view_t){ .ptr = buf, .size = used })));
}

int main(void) {
    /* The form a number takes depends on the number as it is shown: 1 file, but 1.0 files. */
    proven_locale_plural_t form = PROVEN_LOCALE_PLURAL_OTHER;
    EXAMPLE_REQUIRE(proven_locale_plural(&proven_locale_en, PROVEN_LIT("1"), false, &form) == PROVEN_OK && form == PROVEN_LOCALE_PLURAL_ONE, "1 is one");
    EXAMPLE_REQUIRE(proven_locale_plural(&proven_locale_en, PROVEN_LIT("1.0"), false, &form) == PROVEN_OK && form == PROVEN_LOCALE_PLURAL_OTHER, "1.0 is not");
    EXAMPLE_REQUIRE(proven_locale_plural_int(&proven_locale_ru, 22, false) == PROVEN_LOCALE_PLURAL_FEW, "Russian has more forms");
    EXAMPLE_REQUIRE(proven_locale_plural_int(&proven_locale_en, 3, true) == PROVEN_LOCALE_PLURAL_FEW, "and ordinals: 3rd");
    EXAMPLE_REQUIRE(proven_locale_plural_forms(&proven_locale_ar, false) == 0x3f, "what an Arabic translator must write: all six");
    EXAMPLE_REQUIRE(proven_locale_plural_range(&proven_locale_ru, PROVEN_LOCALE_PLURAL_ONE, PROVEN_LOCALE_PLURAL_FEW) == PROVEN_LOCALE_PLURAL_FEW, "1-3 takes the form of its end in Russian");

    /* A message: the translator writes the whole sentence, forms and order included. */
    const proven_u8str_view_t files = PROVEN_LIT("{count, plural, =0 {No files} one {# file} other {# files}} in {folder}");
    proven_locale_msg_arg_t args[] = {
        { .name = PROVEN_LIT("count"), .kind = PROVEN_LOCALE_MSG_INT, .v.i = 1234 },
        { .name = PROVEN_LIT("folder"), .kind = PROVEN_LOCALE_MSG_TEXT, .v.text = PROVEN_LIT("Documents") },
    };
    say(&proven_locale_en, files, args, 2);
    say(&proven_locale_de, files, args, 2);
    const proven_locale_msg_arg_t place[] = { { .kind = PROVEN_LOCALE_MSG_INT, .v.i = 23 } };
    say(&proven_locale_en, PROVEN_LIT("{0, selectordinal, one {#st} two {#nd} few {#rd} other {#th}} place"), place, 1);

    /* A pattern is checked before it is shipped; where it goes wrong is said. */
    proven_size_t at = 0;
    EXAMPLE_REQUIRE(proven_locale_message_check(PROVEN_LIT("{count, plural, one {# file}}"), &at) == PROVEN_ERR_INVALID_FORMAT && at == 28, "plural needs other");
    EXAMPLE_REQUIRE(proven_locale_message(&proven_locale_en, PROVEN_LIT("{nobody}"), args, 2, (proven_mem_mut_t){ 0 }, &at) == PROVEN_ERR_NOT_FOUND, "an argument not given");

    /* Lists and times from now. */
    const proven_u8str_view_t cities[] = { PROVEN_LIT("Seoul"), PROVEN_LIT("Busan"), PROVEN_LIT("Incheon") };
    proven_byte_t buf[128];
    proven_size_t n = 0;
    const proven_mem_mut_t out = { .ptr = buf, .size = sizeof buf };
    EXAMPLE_REQUIRE(proven_locale_list(&proven_locale_es, PROVEN_LOCALE_LIST_AND, PROVEN_LOCALE_WIDE, cities, 3, out, &n) == PROVEN_OK, "Seoul, Busan e Incheon");
    proven_println("{}", PROVEN_ARG(((proven_u8str_view_t){ .ptr = buf, .size = n })));
    EXAMPLE_REQUIRE(proven_locale_relative(&proven_locale_ko, -1, PROVEN_LOCALE_UNIT_DAY, true, out, &n) == PROVEN_OK, "a word where there is one");
    proven_println("{}", PROVEN_ARG(((proven_u8str_view_t){ .ptr = buf, .size = n })));
    EXAMPLE_REQUIRE(proven_locale_relative(&proven_locale_en, 3, PROVEN_LOCALE_UNIT_HOUR, true, out, &n) == PROVEN_OK, "in 3 hours");
    proven_println("{}", PROVEN_ARG(((proven_u8str_view_t){ .ptr = buf, .size = n })));
    return EXAMPLE_OK();
}
