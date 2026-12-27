/* SPDX-License-Identifier: MIT */
#include "proven_fs.h"
#include "proven_test.h"
#include <string.h>

static proven_u8str_view_t sv(const char *s) {
    return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) };
}

static bool veq(proven_u8str_view_t v, const char *s) {
    proven_size_t n = strlen(s);
    if (v.size != n) return false;
    return n == 0 || memcmp(v.ptr, s, n) == 0;
}

int main(void) {
    proven_allocator_t heap = proven_heap_allocator();

    PROVEN_TEST_SUITE("cross-platform path and namespace algebra",
        "POSIX and Microsoft .NET file path namespaces, normalization, safe components, and \\\\?\\ conversion.",
        "Lexical operations only; filesystem symlink/junction checks require hosted proven_fs handles.");

    PROVEN_TEST_SECTION("separators and namespace classification", "Verify style separators and .NET/POSIX kinds.", NULL);
    PROVEN_TEST_ASSERT(proven_path_is_sep((proven_byte_t)'/', PROVEN_PATH_STYLE_POSIX), "posix /", NULL);
    PROVEN_TEST_ASSERT(!proven_path_is_sep((proven_byte_t)'\\', PROVEN_PATH_STYLE_POSIX), "posix \\ literal", NULL);
    PROVEN_TEST_ASSERT(proven_path_is_sep((proven_byte_t)'\\', PROVEN_PATH_STYLE_WINDOWS), "win \\ sep", NULL);
    PROVEN_TEST_ASSERT(proven_path_is_sep((proven_byte_t)'/', PROVEN_PATH_STYLE_WINDOWS), "win / sep", NULL);

    proven_path_parts_t p = proven_path_classify(sv(""), PROVEN_PATH_STYLE_WINDOWS);
    PROVEN_TEST_ASSERT(p.kind == PROVEN_PATH_KIND_INVALID, "empty invalid", NULL);

    const proven_byte_t nul_bytes[] = { 'a', '\0', 'b' };
    p = proven_path_classify((proven_u8str_view_t){ .ptr = nul_bytes, .size = sizeof nul_bytes }, PROVEN_PATH_STYLE_POSIX);
    PROVEN_TEST_ASSERT(p.kind == PROVEN_PATH_KIND_INVALID, "embedded NUL invalid", NULL);

    p = proven_path_classify(sv("/usr/local/bin"), PROVEN_PATH_STYLE_POSIX);
    PROVEN_TEST_ASSERT(p.kind == PROVEN_PATH_KIND_POSIX_ABS && veq(p.root, "/") && veq(p.rest, "usr/local/bin"), "posix abs", NULL);
    PROVEN_TEST_ASSERT(proven_path_is_absolute(sv("/usr/local/bin"), PROVEN_PATH_STYLE_POSIX), "posix is_absolute", NULL);

    p = proven_path_classify(sv("\\temp\\a.txt"), PROVEN_PATH_STYLE_WINDOWS);
    PROVEN_TEST_ASSERT(p.kind == PROVEN_PATH_KIND_WIN_ROOTED && veq(p.root, "\\") && veq(p.rest, "temp\\a.txt"), "win rooted", NULL);
    PROVEN_TEST_ASSERT(!proven_path_is_absolute(sv("\\temp\\a.txt"), PROVEN_PATH_STYLE_WINDOWS), "win rooted not drive-abs", NULL);

    p = proven_path_classify(sv("C:rel\\file.txt"), PROVEN_PATH_STYLE_WINDOWS);
    PROVEN_TEST_ASSERT(p.kind == PROVEN_PATH_KIND_WIN_DRIVE_REL && veq(p.root, "C:") && veq(p.rest, "rel\\file.txt"), "win drive-rel", NULL);
    PROVEN_TEST_ASSERT(!proven_path_is_absolute(sv("C:rel\\file.txt"), PROVEN_PATH_STYLE_WINDOWS), "drive-rel not abs", NULL);

    p = proven_path_classify(sv("c:/data/log.txt:Zone.Identifier"), PROVEN_PATH_STYLE_WINDOWS);
    PROVEN_TEST_ASSERT(p.kind == PROVEN_PATH_KIND_WIN_DRIVE_ABS && veq(p.root, "c:/") &&
                       veq(p.rest, "data/log.txt:Zone.Identifier") && p.has_stream &&
                       veq(p.stream, ":Zone.Identifier"), "drive abs + ADS", NULL);
    PROVEN_TEST_ASSERT(proven_path_is_absolute(sv("c:/data"), PROVEN_PATH_STYLE_WINDOWS), "drive abs is_absolute", NULL);

    p = proven_path_classify(sv("\\\\srv01\\share\\dir\\f.bin"), PROVEN_PATH_STYLE_WINDOWS);
    PROVEN_TEST_ASSERT(p.kind == PROVEN_PATH_KIND_WIN_UNC && veq(p.server, "srv01") &&
                       veq(p.share, "share") && veq(p.rest, "dir\\f.bin"), "win UNC", NULL);
    PROVEN_TEST_ASSERT(proven_path_classify(sv("\\\\srv01\\"), PROVEN_PATH_STYLE_WINDOWS).kind == PROVEN_PATH_KIND_INVALID,
                       "malformed UNC rejected", NULL);

    p = proven_path_classify(sv("\\\\.\\PhysicalDrive0"), PROVEN_PATH_STYLE_WINDOWS);
    PROVEN_TEST_ASSERT(p.kind == PROVEN_PATH_KIND_WIN_DEVICE && veq(p.root, "\\\\.\\") &&
                       veq(p.rest, "PhysicalDrive0"), "win device", NULL);

    p = proven_path_classify(sv("\\\\?\\C:\\dir\\..\\leaf"), PROVEN_PATH_STYLE_WINDOWS);
    PROVEN_TEST_ASSERT(p.kind == PROVEN_PATH_KIND_WIN_EXTENDED && veq(p.root, "\\\\?\\C:\\") &&
                       veq(p.rest, "dir\\..\\leaf"), "win extended", NULL);

    p = proven_path_classify(sv("\\\\?\\UNC\\files\\pub\\x"), PROVEN_PATH_STYLE_WINDOWS);
    PROVEN_TEST_ASSERT(p.kind == PROVEN_PATH_KIND_WIN_EXTENDED_UNC && veq(p.server, "files") &&
                       veq(p.share, "pub") && veq(p.rest, "x"), "win extended UNC", NULL);

    PROVEN_TEST_SECTION("dirname, basename, stem, ext, same_lexical", "Verify lexical slicing and Windows equality.", NULL);
    PROVEN_TEST_ASSERT(veq(proven_path_dirname(sv("/a/b/c.tar.gz"), PROVEN_PATH_STYLE_POSIX), "/a/b"), "posix dirname", NULL);
    PROVEN_TEST_ASSERT(veq(proven_path_dirname(sv("/"), PROVEN_PATH_STYLE_POSIX), "/"), "posix root dirname", NULL);
    PROVEN_TEST_ASSERT(veq(proven_path_dirname(sv("file.txt"), PROVEN_PATH_STYLE_POSIX), ""), "bare file dirname", NULL);
    PROVEN_TEST_ASSERT(veq(proven_path_basename(sv("/a/b/c.tar.gz"), PROVEN_PATH_STYLE_POSIX), "c.tar.gz"), "basename", NULL);
    PROVEN_TEST_ASSERT(veq(proven_path_basename(sv("C:\\"), PROVEN_PATH_STYLE_WINDOWS), ""), "win root basename empty", NULL);
    PROVEN_TEST_ASSERT(veq(proven_path_ext(sv("/a/b/c.tar.gz"), PROVEN_PATH_STYLE_POSIX), ".gz"), "ext", NULL);
    PROVEN_TEST_ASSERT(veq(proven_path_ext(sv("/a/.bashrc"), PROVEN_PATH_STYLE_POSIX), ""), "dotfile ext empty", NULL);
    PROVEN_TEST_ASSERT(veq(proven_path_ext(sv("trailing."), PROVEN_PATH_STYLE_POSIX), ""), "trailing dot ext empty", NULL);
    PROVEN_TEST_ASSERT(veq(proven_path_stem(sv("C:\\dir\\doc.txt"), PROVEN_PATH_STYLE_WINDOWS), "doc"), "stem", NULL);
    PROVEN_TEST_ASSERT(proven_path_same_lexical(sv("C:\\Alpha//Beta\\"), sv("c:/alpha/beta"), PROVEN_PATH_STYLE_WINDOWS),
                       "win lexical eq", NULL);
    PROVEN_TEST_ASSERT(!proven_path_same_lexical(sv("/Alpha/Beta"), sv("/alpha/beta"), PROVEN_PATH_STYLE_POSIX),
                       "posix case sensitive", NULL);

    PROVEN_TEST_SECTION("normalize, join, relative", "Verify collapse, escape rejection, relative-only join, and relative path computation.", NULL);
    proven_u8str_t out = {0};
    PROVEN_TEST_ASSERT(proven_path_normalize(heap, sv("/a/./b/../c//d/"), PROVEN_PATH_STYLE_POSIX,
                                             PROVEN_PATH_NORM_DEFAULT, &out) == PROVEN_OK &&
                       veq(proven_u8str_as_view(&out), "/a/c/d"), "posix normalize", NULL);
    proven_u8str_destroy(heap, &out);

    PROVEN_TEST_ASSERT(proven_path_normalize(heap, sv("a/../../b"), PROVEN_PATH_STYLE_POSIX,
                                             PROVEN_PATH_NORM_REJECT_ESCAPE, &out) == PROVEN_ERR_OUT_OF_BOUNDS,
                       "reject escape", NULL);

    PROVEN_TEST_ASSERT(proven_path_normalize(heap, sv("\\\\?\\C:\\a\\..\\b."), PROVEN_PATH_STYLE_WINDOWS,
                                             PROVEN_PATH_NORM_DEFAULT, &out) == PROVEN_OK &&
                       veq(proven_u8str_as_view(&out), "\\\\?\\C:\\a\\..\\b."), "extended copied verbatim", NULL);
    proven_u8str_destroy(heap, &out);

    PROVEN_TEST_ASSERT(proven_path_join(heap, sv("C:\\base\\dir"), sv("sub\\file.c"), PROVEN_PATH_STYLE_WINDOWS, &out) == PROVEN_OK &&
                       veq(proven_u8str_as_view(&out), "C:\\base\\dir\\sub\\file.c"), "win join backslash", NULL);
    proven_u8str_destroy(heap, &out);

    PROVEN_TEST_ASSERT(proven_path_join(heap, sv("C:/base/dir"), sv("sub/file.c"), PROVEN_PATH_STYLE_WINDOWS, &out) == PROVEN_OK &&
                       veq(proven_u8str_as_view(&out), "C:/base/dir/sub/file.c"), "win join slash", NULL);
    proven_u8str_destroy(heap, &out);

    PROVEN_TEST_ASSERT(proven_path_join(heap, sv("\\\\?\\UNC\\"), sv("server"), PROVEN_PATH_STYLE_WINDOWS, &out) == PROVEN_ERR_INVALID_ARG &&
                       proven_path_join(heap, sv("\\\\?\\"), sv("UNC//x"), PROVEN_PATH_STYLE_WINDOWS, &out) == PROVEN_ERR_INVALID_ARG &&
                       proven_path_join(heap, sv("\\\\?\\UNC\\s\\h"), sv("x"), PROVEN_PATH_STYLE_WINDOWS, &out) == PROVEN_OK && veq(proven_u8str_as_view(&out), "\\\\?\\UNC\\s\\h\\x"),
                       "a join that would be no path (a server without its share) is refused", NULL);
    proven_u8str_destroy(heap, &out);
    PROVEN_TEST_ASSERT(proven_path_join(heap, sv("/base"), sv("/abs"), PROVEN_PATH_STYLE_POSIX, &out) == PROVEN_ERR_INVALID_ARG,
                       "join rejects absolute rhs", NULL);
    PROVEN_TEST_ASSERT(proven_path_join(heap, sv("C:\\base"), sv("D:rel"), PROVEN_PATH_STYLE_WINDOWS, &out) == PROVEN_ERR_INVALID_ARG,
                       "join rejects drive-rel rhs", NULL);

    PROVEN_TEST_ASSERT(proven_path_relative(heap, sv("/usr/local/bin"), sv("/usr/share/doc"), PROVEN_PATH_STYLE_POSIX, &out) == PROVEN_OK &&
                       veq(proven_u8str_as_view(&out), "../../share/doc"), "posix relative", NULL);
    proven_u8str_destroy(heap, &out);

    PROVEN_TEST_ASSERT(proven_path_relative(heap, sv("C:\\a"), sv("D:\\a"), PROVEN_PATH_STYLE_WINDOWS, &out) == PROVEN_ERR_INVALID_ARG,
                       "relative rejects distinct drives", NULL);

    PROVEN_TEST_SECTION("component validation, safe_name, win extended conversion", "Verify DOS devices, trailing dot/space, safe_name, and \\\\?\\ upgrade.", NULL);
    PROVEN_TEST_ASSERT(proven_path_name_ok(sv("report-2026.txt"), PROVEN_PATH_STYLE_WINDOWS), "valid name", NULL);
    PROVEN_TEST_ASSERT(!proven_path_name_ok(sv("CON"), PROVEN_PATH_STYLE_WINDOWS), "DOS CON rejected", NULL);
    PROVEN_TEST_ASSERT(!proven_path_name_ok(sv("con .txt"), PROVEN_PATH_STYLE_WINDOWS), "DOS con space-ext rejected", NULL);
    PROVEN_TEST_ASSERT(!proven_path_name_ok(sv("LPT1.log"), PROVEN_PATH_STYLE_WINDOWS), "DOS LPT1.log rejected", NULL);
    PROVEN_TEST_ASSERT(!proven_path_name_ok(sv("trailing."), PROVEN_PATH_STYLE_WINDOWS), "trailing dot rejected", NULL);
    PROVEN_TEST_ASSERT(!proven_path_name_ok(sv("a:stream"), PROVEN_PATH_STYLE_WINDOWS), "ADS colon rejected", NULL);
    PROVEN_TEST_ASSERT(proven_path_name_ok(sv("a\\b"), PROVEN_PATH_STYLE_POSIX), "posix backslash ok in name", NULL);

    proven_byte_t sbuf[64];
    proven_size_t slen = 0;
    PROVEN_TEST_ASSERT(proven_path_safe_name(sv("CON .txt"), sbuf, sizeof sbuf, &slen) == PROVEN_OK &&
                       slen > 0 && proven_path_name_ok((proven_u8str_view_t){ .ptr = sbuf, .size = slen }, PROVEN_PATH_STYLE_WINDOWS),
                       "safe_name sanitizes CON", NULL);
    PROVEN_TEST_ASSERT(proven_path_safe_name(sv("a/b:c*?.tar.gz"), sbuf, sizeof sbuf, &slen) == PROVEN_OK &&
                       proven_path_name_ok((proven_u8str_view_t){ .ptr = sbuf, .size = slen }, PROVEN_PATH_STYLE_WINDOWS),
                       "safe_name strips wildcards and keeps ext", NULL);

    PROVEN_TEST_ASSERT(!proven_path_win_wants_extended(sv("C:\\short\\ok.txt")), "short normal does not want \\\\?\\", NULL);
    PROVEN_TEST_ASSERT(proven_path_win_wants_extended(sv("C:\\dir\\CON.txt")), "DOS name wants \\\\?\\", NULL);
    PROVEN_TEST_ASSERT(proven_path_win_wants_extended(sv("C:\\dir\\trailing.")), "trailing dot wants \\\\?\\", NULL);
    char long_win[320];
    memcpy(long_win, "C:\\", 3);
    memset(long_win + 3, 'a', 260);
    memcpy(long_win + 263, "\\f.txt", 7);
    PROVEN_TEST_ASSERT(proven_path_win_wants_extended(sv(long_win)), "long path wants \\\\?\\", NULL);

    PROVEN_TEST_ASSERT(proven_path_win_to_extended(heap, sv("c:/a/../b/file.txt"), false, &out) == PROVEN_OK &&
                       veq(proven_u8str_as_view(&out), "\\\\?\\c:\\b\\file.txt"), "win_to_extended drive", NULL);
    proven_u8str_destroy(heap, &out);

    PROVEN_TEST_ASSERT(proven_path_win_to_extended(heap, sv("//files/share/sub/../doc.txt"), false, &out) == PROVEN_OK &&
                       veq(proven_u8str_as_view(&out), "\\\\?\\UNC\\files\\share\\doc.txt"), "win_to_extended UNC", NULL);
    proven_u8str_destroy(heap, &out);

    PROVEN_TEST_ASSERT(proven_path_win_to_extended(heap, sv("C:\\dir\\CON.txt"), false, &out) == PROVEN_ERR_INVALID_ARG,
                       "win_to_extended strict rejects CON", NULL);
    PROVEN_TEST_ASSERT(proven_path_win_to_extended(heap, sv("C:\\dir\\CON.txt"), true, &out) == PROVEN_OK &&
                       veq(proven_u8str_as_view(&out), "\\\\?\\C:\\dir\\CON.txt"), "win_to_extended odd allowed", NULL);
    proven_u8str_destroy(heap, &out);

    PROVEN_TEST_SECTION("a normal form keeps the kind of the path (RFC-0090 F-P2-8, F-P2-9)",
                        "Drop '..' and '.' before names that alone would be a drive or the NT prefix.", "Read seg_needs_dot in fs/src/path.c.");
    static const struct { const char *in, *want; } KIND[] = {
        { "x/../C:/y", "./C:/y" }, { "./C:/y", "./C:/y" }, { "a/../b:c", "./b:c" }, { "../C:/y", "../C:/y" },
        { "/a/../?" "?/C:/x", "/./?" "?/C:/x" }, { "x/../ab/C:/y", "ab/C:/y" },
    };
    for (size_t i = 0; i < sizeof KIND / sizeof KIND[0]; ++i) {
        PROVEN_TEST_ASSERT(proven_path_normalize(heap, sv(KIND[i].in), PROVEN_PATH_STYLE_WINDOWS, 0, &out) == PROVEN_OK &&
                           veq(proven_u8str_as_view(&out), KIND[i].want), KIND[i].in, NULL);
        PROVEN_TEST_ASSERT(proven_path_classify(proven_u8str_as_view(&out), PROVEN_PATH_STYLE_WINDOWS).kind ==
                           proven_path_classify(sv(KIND[i].in), PROVEN_PATH_STYLE_WINDOWS).kind, "the kind is the same", NULL);
        proven_u8str_destroy(heap, &out);
    }
    PROVEN_TEST_ASSERT(proven_path_normalize(heap, sv("x/../C:/y"), PROVEN_PATH_STYLE_POSIX, 0, &out) == PROVEN_OK &&
                       veq(proven_u8str_as_view(&out), "C:/y"), "POSIX has no drives", NULL);
    proven_u8str_destroy(heap, &out);
    static const struct { const char *base, *target, *want; } REL[] = {
        { ".", "a", "a" }, { "a", ".", ".." }, { ".", ".", "." }, { "a/..", "b/c", "b/c" }, { "x", "x/C:/y", "./C:/y" }, { "./C:/a", "./C:/b", "../b" },
    };
    for (size_t i = 0; i < sizeof REL / sizeof REL[0]; ++i) {
        PROVEN_TEST_ASSERT(proven_path_relative(heap, sv(REL[i].base), sv(REL[i].target), PROVEN_PATH_STYLE_WINDOWS, &out) == PROVEN_OK &&
                           veq(proven_u8str_as_view(&out), REL[i].want), REL[i].want, NULL);
        proven_u8str_destroy(heap, &out);
    }

    PROVEN_TEST_SECTION("safe_name: long names, cuts and the rest of the device names (RFC-0090 F-P2-10)",
                        "A cut leaves valid UTF-8 that Windows takes, with its extension.", "Read proven_path_safe_name.");
    static const char *const DEV[] = { "COM\xC2\xB9", "lpt\xC2\xB3.txt", "CONIN$", "conout$.log" };
    for (size_t i = 0; i < sizeof DEV / sizeof DEV[0]; ++i) {
        PROVEN_TEST_ASSERT(!proven_path_name_ok(sv(DEV[i]), PROVEN_PATH_STYLE_WINDOWS), "a device name is refused", NULL);
        PROVEN_TEST_ASSERT(proven_path_safe_name(sv(DEV[i]), sbuf, sizeof sbuf, &slen) == PROVEN_OK && sbuf[0] == '_', "and made safe", NULL);
    }
    char longname[1300];
    size_t ln = 0;
    while (ln < 1200) { memcpy(longname + ln, "\xED\x95\x9C", 3); ln += 3; }
    memcpy(longname + ln, ".txt", 5);
    proven_byte_t big[600];
    for (proven_size_t cap = 16; cap <= sizeof big; ++cap) {
        PROVEN_TEST_ASSERT(proven_path_safe_name(sv(longname), big, cap, &slen) == PROVEN_OK && slen <= cap && slen + 3 > cap &&
                           memcmp(big + slen - 4, ".txt", 4) == 0 &&
                           proven_utf8_validate((proven_u8str_view_t){ .ptr = big, .size = slen }, NULL) == PROVEN_OK, "cut on a character, extension kept", NULL);
    }
    PROVEN_TEST_ASSERT(proven_path_safe_name(sv("aaaaaaaaaaaaaa  bbbbbbbbbbbbbbbbbbbbbbbb"), big, 16, &slen) == PROVEN_OK && slen == 14, "no space at a cut", NULL);
    PROVEN_TEST_ASSERT(proven_path_safe_name(sv("CONxxxxxxxxx.123456789012"), big, 16, &slen) == PROVEN_OK &&
                       proven_path_name_ok((proven_u8str_view_t){ .ptr = big, .size = slen }, PROVEN_PATH_STYLE_WINDOWS), "a cut makes no device name", NULL);
    PROVEN_TEST_ASSERT(proven_path_safe_name(sv("CON:x"), big, 16, &slen) == PROVEN_OK && slen == 5 && memcmp(big, "CON_x", 5) == 0, "CON:x", NULL);

    PROVEN_TEST_PASS("path algebra ok");
    return 0;
}
