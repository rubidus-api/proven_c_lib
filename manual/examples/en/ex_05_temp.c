#include "example.h"
#include <string.h>

/*
 * Temporary files: one that becomes another file, and one that is thrown away.
 */

static proven_err_t write_settings(proven_allocator_t heap, proven_u8str_view_t dir, proven_u8str_view_t target, proven_u8str_view_t text) {
    proven_result_fs_temp_t t = proven_fs_temp_create(heap, dir, PROVEN_LIT("settings-"));
    if (t.err != PROVEN_OK) return t.err;
    proven_result_size_t w = proven_fs_write(t.value.file, proven_mem_view_from_u8(text));
    proven_err_t e = w.err == PROVEN_OK && w.value != text.size ? PROVEN_ERR_IO : w.err;
    if (e == PROVEN_OK) e = proven_fs_temp_keep(&t.value);              /* closed, and what the close said */
    if (e == PROVEN_OK) e = proven_fs_rename(heap, proven_u8str_as_view(&t.value.path), target);
    if (e == PROVEN_OK) proven_fs_temp_forget(heap, &t.value);          /* it has another name now */
    else (void)proven_fs_temp_discard(heap, &t.value);                  /* every way out but one */
    return e;
}

int main(void) {
    proven_allocator_t heap = proven_heap_allocator();
    proven_result_u8str_t usual = proven_fs_temp_dir(heap);
    EXAMPLE_REQUIRE(usual.err == PROVEN_OK, "the usual place");
    proven_result_u8str_t dir = proven_fs_temp_dir_create(heap, proven_u8str_as_view(&usual.value), PROVEN_LIT("ex-"));
    EXAMPLE_REQUIRE(dir.err == PROVEN_OK, "a directory of our own in it");
    const proven_u8str_view_t d = proven_u8str_as_view(&dir.value);

    proven_result_u8str_t target = proven_u8str_create_from_view(heap, d);
    EXAMPLE_REQUIRE(target.err == PROVEN_OK && proven_u8str_append_grow(heap, &target.value, PROVEN_LIT("/settings")) == PROVEN_OK, "a name");
    EXAMPLE_REQUIRE(write_settings(heap, d, proven_u8str_as_view(&target.value), PROVEN_LIT("volume=3\n")) == PROVEN_OK, "written beside it and renamed");

    /* thrown away */
    proven_result_fs_temp_t t = proven_fs_temp_create(heap, d, PROVEN_LIT(""));
    EXAMPLE_REQUIRE(t.err == PROVEN_OK, "a file");
    EXAMPLE_REQUIRE(proven_fs_temp_discard(heap, &t.value) == PROVEN_OK, "and gone");

    /* a file nobody will look for: no name, gone with the close */
    proven_result_file_t spill = proven_fs_temp_unnamed(heap, d);
    EXAMPLE_REQUIRE(spill.err == PROVEN_OK, "a file without a name");
    EXAMPLE_REQUIRE(proven_fs_write(spill.value, proven_mem_view_from_u8(PROVEN_LIT("later"))).value == 5, "written");
    EXAMPLE_REQUIRE(proven_fs_close(spill.value) == PROVEN_OK, "and gone");

    /* modified_at is whole seconds, modified_ns the rest */
    proven_fs_stat_t st;
    EXAMPLE_REQUIRE(proven_fs_stat(heap, proven_u8str_as_view(&target.value), &st) == PROVEN_OK && st.modified_ns < 1000000000u, "its time");

    EXAMPLE_REQUIRE(proven_fs_remove(heap, proven_u8str_as_view(&target.value)) == PROVEN_OK && proven_fs_rmdir(heap, d) == PROVEN_OK, "nothing else was left");
    proven_u8str_destroy(heap, &target.value);
    proven_u8str_destroy(heap, &dir.value);
    proven_u8str_destroy(heap, &usual.value);
    return EXAMPLE_OK();
}
