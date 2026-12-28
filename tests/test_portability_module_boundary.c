/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * RFC-0045: beside proven_net (RFC-0043, test_portability_net_boundary) the tree holds two more
 * libraries on the base - proven_crypto (crypto/include/proven, crypto/src, crypto/platform) and
 * proven_codec (codec/...). This gate holds their lines:
 *
 *   - a crypto file includes the base library's public headers, crypto's own public, private and
 *     platform headers, and the umbrellas proven.h and proven_crypto.h - nothing of the codec or
 *     network libraries, nothing private to the base;
 *   - a codec file likewise with codec's own;
 *   - a base file includes nothing of either: no public header, no private one, no platform one.
 *     proven.h's optional includes of proven_crypto.h and proven_codec.h are the one exception.
 */

#define MAX_NAMES 256
typedef struct { char name[MAX_NAMES][300]; int n; } names_t;
static names_t g_fs, g_fs_own, g_fs_pal, g_io, g_fmt, g_float, g_io_own, g_fmt_own, g_float_own;
static names_t g_proc_public, g_proc_own, g_proc_pal;
static names_t g_db_public, g_db_own;
static names_t g_base_public, g_crypto_public, g_crypto_own, g_crypto_pal, g_codec_public, g_codec_own, g_codec_pal, g_math_public, g_math_own, g_math_pal, g_locale_public, g_locale_own, g_locale_pal, g_regex_public, g_regex_own, g_regex_pal;

static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    char *buf = malloc((size_t)n + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    buf[got] = 0;
    return buf;
}

static bool ends_with(const char *s, const char *suffix) {
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && strcmp(s + a - b, suffix) == 0;
}

static bool is(const char *name, size_t len, const char *lit) { return strlen(lit) == len && memcmp(name, lit, len) == 0; }

static bool listed(const char *name, size_t len, const names_t *l) {
    for (int i = 0; i < l->n; ++i) if (is(name, len, l->name[i])) return true;
    return false;
}

/* The header names of a directory, with a prefix. */
static void names_of(const char *dir, const char *prefix, names_t *l) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && l->n < MAX_NAMES) {
        if (!ends_with(e->d_name, ".h")) continue;
        snprintf(l->name[l->n], 300, "%s%s", prefix, e->d_name);
        ++l->n;
    }
    closedir(d);
}

/* The platform headers of a module as its sources name them ("../platform/x.h") and as its
 * platform files name them ("x.h"). */
static bool pal_of(const char *name, size_t len, const names_t *pal) {
    if (len > 12 && memcmp(name, "../platform/", 12) == 0) return listed(name + 12, len - 12, pal);
    return listed(name, len, pal);
}

typedef bool (*allow_fn)(const char *name, size_t len, const char *file);

static bool module_may_include(const char *name, size_t len, const names_t *pub, const names_t *own, const names_t *pal, const char *umbrella) {
    if (listed(name, len, &g_base_public) || listed(name, len, pub)) return true;
    if (listed(name, len, own) || pal_of(name, len, pal)) return true;
    return is(name, len, "proven.h") || is(name, len, umbrella);
}

static bool crypto_may_include(const char *name, size_t len, const char *file) {
    (void)file;
    return module_may_include(name, len, &g_crypto_public, &g_crypto_own, &g_crypto_pal, "proven_crypto.h");
}

static bool codec_may_include(const char *name, size_t len, const char *file) {
    (void)file;
    return module_may_include(name, len, &g_codec_public, &g_codec_own, &g_codec_pal, "proven_codec.h");
}

static bool math_may_include(const char *name, size_t len, const char *file) {
    (void)file;
    return module_may_include(name, len, &g_math_public, &g_math_own, &g_math_pal, "proven_math.h");
}

static bool locale_may_include(const char *name, size_t len, const char *file) {
    /* Collation reads the base's normalization tables (D-78): one private header, in one file. */
    if (!strcmp(file, "locale/src/collation.c") && is(name, len, "../../src/proven/proven_internal_unicode.h")) return true;
    return is(name, len, "proven/numfmt.h") || is(name, len, "proven/fmt.h") || module_may_include(name, len, &g_locale_public, &g_locale_own, &g_locale_pal, "proven_locale.h");
}

static bool regex_may_include(const char *name, size_t len, const char *file) {
    (void)file;
    return module_may_include(name, len, &g_regex_public, &g_regex_own, &g_regex_pal, "proven_regex.h");
}

static bool fs_may_include(const char *name, size_t len, const char *file) {
    (void)file;
    if (listed(name, len, &g_base_public) || listed(name, len, &g_fs) || listed(name, len, &g_fs_own) ||
        pal_of(name, len, &g_fs_pal))
        return true;
    if (is(name, len, "../../platform/proven_sys_io.h") || is(name, len, "../../platform/proven_sys_time.h") ||
        is(name, len, "../../platform/proven_sys_mem.h"))
        return true;
    return is(name, len, "proven.h") || is(name, len, "proven_fs.h");
}

/* RFC-0080: proven_proc includes the base library's public headers and its own, nothing else. */
static bool proc_may_include(const char *name, size_t len, const char *file) {
    (void)file;
    return module_may_include(name, len, &g_proc_public, &g_proc_own, &g_proc_pal, "proven_proc.h");
}

/* RFC-0074, D-125: proven_db includes the public headers of the base and of proven_fs, and its own. */
static bool db_may_include(const char *name, size_t len, const char *file) {
    /* Its text alone writes and reads decimal numbers (D-129). */
    if (!strcmp(file, "db/src/tdb_text.c") && (is(name, len, "proven/float_format.h") || is(name, len, "proven/float_parse.h"))) return true;
    return listed(name, len, &g_base_public) || listed(name, len, &g_fs) || listed(name, len, &g_db_public) || listed(name, len, &g_db_own) ||
           is(name, len, "../../platform/proven_sys_mem.h");
}

/* RFC-0076 & RFC-0078. Only the adapters cross the module boundaries. */
static bool text_may_include(const char *name, size_t len, const char *file) {
    if (listed(name, len, &g_base_public) || is(name, len, "../../platform/proven_sys_mem.h")) return true;
    if (!strncmp(file, "io/", 3)) {
        if (listed(name, len, &g_io) || listed(name, len, &g_io_own) ||
            listed(name, len, &g_fs) || is(name, len, "proven_fs.h")) return true;
        if (is(name, len, "../../fs/platform/proven_sys_fs.h") || is(name, len, "../../platform/proven_sys_io.h") ||
            is(name, len, "../../platform/proven_sys_time.h")) return true;
        if (!strcmp(file, "io/src/console_in.c")) return is(name, len, "../../fmt/src/record_internal.h");
        return (!strcmp(file, "io/include/proven/console.h") || !strcmp(file, "io/include/proven/io_fmt.h")) &&
               listed(name, len, &g_fmt);
    }
    if (!strncmp(file, "fmt/", 4)) {
        if (listed(name, len, &g_fmt) || listed(name, len, &g_fmt_own)) return true;
        if (is(name, len, "../../src/proven/proven_internal_memrange.h")) return true;
        if (!strcmp(file,"fmt/src/scan_float.c")) return is(name, len, "../../float/src/float_decimal.h");
        return (!strcmp(file,"fmt/src/fmt_float.c") || !strncmp(file,"fmt/src/number_fp_",18)) &&
               listed(name, len, &g_float);
    }
    return listed(name, len, &g_float) || listed(name, len, &g_float_own);
}

static bool base_may_include(const char *name, size_t len, const char *file) {
    if (listed(name, len, &g_fs) || listed(name, len, &g_fs_own) || pal_of(name, len, &g_fs_pal)) return false;
    if (strstr(name, "fs/") && (size_t)(strstr(name, "fs/") - name) < len) return false;
    if (listed(name, len, &g_io) || listed(name, len, &g_fmt) || listed(name, len, &g_float) ||
        is(name, len, "proven_fs.h") || is(name, len, "proven_io.h") || is(name, len, "proven_fmt.h") || is(name, len, "proven_float.h"))
        return !strcmp(file, "include/proven.h");
    if (listed(name, len, &g_regex_public) || listed(name, len, &g_regex_own)) return false;
    if (strstr(name, "regex/") && (size_t)(strstr(name, "regex/") - name) < len) return false;
    if (is(name, len, "proven_regex.h")) return strcmp(file, "include/proven.h") == 0;
    if (listed(name, len, &g_math_public) || listed(name, len, &g_math_own)) return false;
    if (strstr(name, "math/") && (size_t)(strstr(name, "math/") - name) < len) return false;
    if (listed(name, len, &g_locale_public) || listed(name, len, &g_locale_own)) return false;
    if (strstr(name, "locale/") && (size_t)(strstr(name, "locale/") - name) < len) return false;
    if (is(name, len, "proven_locale.h")) return strcmp(file, "include/proven.h") == 0;
    if (is(name, len, "proven_math.h")) return strcmp(file, "include/proven.h") == 0;
    if (listed(name, len, &g_crypto_public) || listed(name, len, &g_codec_public)) return false;
    if (listed(name, len, &g_crypto_own) || listed(name, len, &g_codec_own)) return false;
    if (pal_of(name, len, &g_crypto_pal) || pal_of(name, len, &g_codec_pal)) return false;
    if (strstr(name, "crypto/") && (size_t)(strstr(name, "crypto/") - name) < len) return false;
    if (strstr(name, "codec/") && (size_t)(strstr(name, "codec/") - name) < len) return false;
    if (is(name, len, "proven_crypto.h") || is(name, len, "proven_codec.h")) return strcmp(file, "include/proven.h") == 0;
    if (listed(name, len, &g_proc_public) || listed(name, len, &g_proc_own) || pal_of(name, len, &g_proc_pal)) return false;
    if (strstr(name, "proc/") && (size_t)(strstr(name, "proc/") - name) < len) return false;
    if (is(name, len, "proven_proc.h")) return strcmp(file, "include/proven.h") == 0;
    if (listed(name, len, &g_db_public) || listed(name, len, &g_db_own)) return false;
    if (is(name, len, "proven_db.h")) return strcmp(file, "include/proven.h") == 0;
    return true;
}

/* Every quoted #include of every .c and .h file in `dir` that `allow` refuses: reported, counted. */
static int stray_in(const char *dir, allow_fn allow, const char *what, int *files) {
    DIR *d = opendir(dir);
    if (!d) { PROVEN_TEST_INFO("cannot open {}", PROVEN_ARG(dir)); return 1; }
    int stray = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!ends_with(e->d_name, ".c") && !ends_with(e->d_name, ".h")) continue;
        char path[512];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        char *text = slurp(path);
        if (!text) continue;
        ++*files;
        for (char *p = strstr(text, "#include \""); p; p = strstr(p + 1, "#include \"")) {
            const char *name = p + 10;
            const char *end = strchr(name, '"');
            if (!end) break;
            const size_t len = (size_t)(end - name);
            if (allow(name, len, path)) continue;
            char shown[600];
            snprintf(shown, sizeof shown, "%s: %.*s", path, (int)len, name);
            PROVEN_TEST_INFO("{} {}", PROVEN_ARG(what), PROVEN_ARG(shown));
            ++stray;
        }
        free(text);
    }
    closedir(d);
    return stray;
}

/* Files in src/proven named like a unit of another library: a move that was missed. */
static int left_in_base(const char *const *prefixes, size_t count, const char *where) {
    DIR *d = opendir("src/proven");
    int left = 0;
    struct dirent *e;
    while (d && (e = readdir(d)) != NULL) {
        const char *n = e->d_name;
        if (!ends_with(n, ".c") && !ends_with(n, ".h")) continue;
        const size_t len = strlen(n) - 2;
        for (size_t k = 0; k < count; ++k) {
            const size_t pl = strlen(prefixes[k]);
            if (len >= pl && memcmp(n, prefixes[k], pl) == 0 && (len == pl || n[pl] == '_')) {
                PROVEN_TEST_INFO("src/proven/{} looks like {} code", PROVEN_ARG(n), PROVEN_ARG(where));
                ++left;
                break;
            }
        }
    }
    if (d) closedir(d);
    return left;
}

int main(void) {
    PROVEN_TEST_SUITE("proven_crypto and proven_codec on the base library's public headers; the base on nothing of either",
        "RFC-0045: the cryptography and compression libraries include the base library's public headers and their own, nothing of each other and nothing private to the base; the base includes nothing of either, so that each can be taken without the others and the base alone.",
        "A failure names the file and the header. Crypto or codec code: use the base library's public API; if it lacks something, the base publishes it first. Base code: the dependency runs the other way - move the code, or the base must not need it.");

    names_of("include/proven", "proven/", &g_base_public);
    names_of("fs/include/proven", "proven/", &g_fs);
    names_of("fs/src", "", &g_fs_own);
    names_of("fs/platform", "", &g_fs_pal);
    names_of("io/include/proven", "proven/", &g_io);
    names_of("fmt/include/proven", "proven/", &g_fmt);
    names_of("float/include/proven", "proven/", &g_float);
    names_of("io/src", "", &g_io_own);
    names_of("fmt/src", "", &g_fmt_own);
    names_of("float/src", "", &g_float_own);
    {
        const char *dirs[] = {"io/src","io/include","io/include/proven","fmt/src","fmt/include","fmt/include/proven",
                              "float/src","float/include","float/include/proven"};
        int files = 0, stray = 0;
        for (size_t i=0; i<sizeof dirs/sizeof *dirs; ++i)
            stray += stray_in(dirs[i], text_may_include, "Unexpected I/O or format dependency", &files);
        PROVEN_TEST_ASSERT(files >= 30 && !stray, "I/O, formatting and decimal dependencies", "Check the adapter boundaries.");
    }
    names_of("crypto/include/proven", "proven/", &g_crypto_public);
    names_of("crypto/src", "", &g_crypto_own);
    names_of("crypto/platform", "", &g_crypto_pal);
    names_of("codec/include/proven", "proven/", &g_codec_public);
    names_of("codec/src", "", &g_codec_own);
    names_of("codec/platform", "", &g_codec_pal);
    names_of("locale/include/proven", "proven/", &g_locale_public);
    names_of("locale/src", "", &g_locale_own);
    names_of("regex/include/proven", "proven/", &g_regex_public);
    names_of("regex/src", "", &g_regex_own);
    names_of("math/include/proven", "proven/", &g_math_public);
    names_of("math/src", "", &g_math_own);
    names_of("math/src/cm", "cm/", &g_math_own);           /* float_math.c's includes of the FPU path */
    names_of("math/src/cm", "", &g_math_own);              /* the FPU path's own includes */
    names_of("proc/include/proven", "proven/", &g_proc_public);
    names_of("proc/src", "", &g_proc_own);
    names_of("proc/platform", "", &g_proc_pal);
    names_of("db/include/proven", "proven/", &g_db_public);
    names_of("db/src", "", &g_db_own);
    PROVEN_TEST_ASSERT(g_base_public.n >= 30 && g_crypto_public.n >= 9 && g_codec_public.n >= 3 && g_crypto_own.n >= 3 && g_codec_own.n >= 4,
        "the three libraries' headers are found", "Run from the repository root.");

    PROVEN_TEST_SECTION("the cryptography library's includes", "crypto/src, crypto/include/proven, crypto/include and crypto/platform.", "Named above.");
    {
        int files = 0;
        const char *what = "crypto code includes what is not its own or the base's public";
        int stray = stray_in("crypto/src", crypto_may_include, what, &files) + stray_in("crypto/include/proven", crypto_may_include, what, &files) +
                    stray_in("crypto/include", crypto_may_include, what, &files) + stray_in("crypto/platform", crypto_may_include, what, &files);
        PROVEN_TEST_ASSERT(files >= 30, "the crypto files are read", "");
        PROVEN_TEST_ASSERT(stray == 0, "no crypto file includes a header of the codec or network libraries or one private to the base", "");
    }

    PROVEN_TEST_SECTION("the compression library's includes", "codec/src, codec/include/proven, codec/include and codec/platform.", "Named above.");
    {
        int files = 0;
        const char *what = "codec code includes what is not its own or the base's public";
        int stray = stray_in("codec/src", codec_may_include, what, &files) + stray_in("codec/include/proven", codec_may_include, what, &files) +
                    stray_in("codec/include", codec_may_include, what, &files) + stray_in("codec/platform", codec_may_include, what, &files);
        PROVEN_TEST_ASSERT(files >= 12, "the codec files are read", "");
        PROVEN_TEST_ASSERT(stray == 0, "no codec file includes a header of the crypto or network libraries or one private to the base", "");
    }

    PROVEN_TEST_SECTION("the base library's includes", "src/proven, include/proven, include and platform.", "Named above.");
    {
        int files = 0;
        const char *what = "the base library includes the crypto or codec library's";
        int stray = stray_in("src/proven", base_may_include, what, &files) + stray_in("include/proven", base_may_include, what, &files) +
                    stray_in("include", base_may_include, what, &files) + stray_in("platform", base_may_include, what, &files);
        PROVEN_TEST_ASSERT(files >= 80, "the base files are read", "");
        PROVEN_TEST_ASSERT(stray == 0, "no base file includes anything of the crypto or codec libraries", "");
    }

    PROVEN_TEST_SECTION("the floating-point library's includes", "math/src, math/src/cm, math/include/proven and math/include.", "Named above.");
    {
        int files = 0;
        const char *what = "math code includes what is not its own or the base's public";
        int stray = stray_in("math/src", math_may_include, what, &files) + stray_in("math/src/cm", math_may_include, what, &files) +
                    stray_in("math/include/proven", math_may_include, what, &files) + stray_in("math/include", math_may_include, what, &files);
        PROVEN_TEST_ASSERT(files >= 4, "the math files are read", "");
        PROVEN_TEST_ASSERT(stray == 0, "no math file includes a header of another library or one private to the base", "");
    }

    PROVEN_TEST_SECTION("the locale library's includes", "locale/src, locale/include/proven and locale/include.", "Named above.");
    {
        int files = 0;
        const char *what = "locale code includes what is not its own or the base's public";
        int stray = stray_in("locale/src", locale_may_include, what, &files) + stray_in("locale/include/proven", locale_may_include, what, &files) +
                    stray_in("locale/include", locale_may_include, what, &files);
        PROVEN_TEST_ASSERT(files >= 8, "the locale files are read", "");
        PROVEN_TEST_ASSERT(stray == 0, "no locale file includes a header of another library or one private to the base", "");
    }

    PROVEN_TEST_SECTION("the regex library's includes", "regex/src, regex/include/proven and regex/include (RFC-0075).", "Named above.");
    {
        int files = 0;
        const char *what = "regex code includes what is not its own or the base's public";
        int stray = stray_in("regex/src", regex_may_include, what, &files) + stray_in("regex/include/proven", regex_may_include, what, &files) +
                    stray_in("regex/include", regex_may_include, what, &files);
        PROVEN_TEST_ASSERT(files >= 4, "the regex files are read", "");
        PROVEN_TEST_ASSERT(stray == 0, "no regex file includes a header of another library or one private to the base", "");
    }

    PROVEN_TEST_SECTION("the filesystem library's includes", "fs/src, fs/include/proven, fs/include and fs/platform (RFC-0078).", "Named above.");
    {
        int files = 0;
        const char *what = "fs code includes what is not its own, its PAL, or the base's";
        int stray = stray_in("fs/src", fs_may_include, what, &files) + stray_in("fs/include/proven", fs_may_include, what, &files) +
                    stray_in("fs/include", fs_may_include, what, &files) + stray_in("fs/platform", fs_may_include, what, &files);
        PROVEN_TEST_ASSERT(files >= 4, "the fs files are read", "");
        PROVEN_TEST_ASSERT(stray == 0, "no fs file includes a header of io, fmt, net, crypto or codec", "");
    }

    PROVEN_TEST_SECTION("the child-process library's includes", "proc/src, proc/include/proven, proc/include and proc/platform (RFC-0080).", "Named above.");
    {
        int files = 0;
        const char *what = "proc code includes what is not its own, its PAL, or the base's public";
        int stray = stray_in("proc/src", proc_may_include, what, &files) + stray_in("proc/include/proven", proc_may_include, what, &files) +
                    stray_in("proc/include", proc_may_include, what, &files) + stray_in("proc/platform", proc_may_include, what, &files);
        PROVEN_TEST_ASSERT(files >= 5, "the proc files are read", "");
        PROVEN_TEST_ASSERT(stray == 0, "no proc file includes a header of another library or one private to the base", "");
    }

    PROVEN_TEST_SECTION("the table library's includes", "db/src, db/include/proven and db/include (RFC-0074).", "Named above.");
    {
        int files = 0;
        const char *what = "db code includes what is not its own or the public of the base and fs, or the float library's outside tdb_text.c";
        int stray = stray_in("db/src", db_may_include, what, &files) + stray_in("db/include/proven", db_may_include, what, &files) +
                    stray_in("db/include", db_may_include, what, &files);
        PROVEN_TEST_ASSERT(files >= 6, "the db files are read", "");
        PROVEN_TEST_ASSERT(stray == 0, "no db file includes a header of another library or one private to the base", "");
    }

    PROVEN_TEST_SECTION("no crypto or codec source left in the base", "A file in src/proven named like one of their units means a move was missed.",
        "Move it under crypto/src or codec/src, or rename it if it belongs to the base.");
    {
        static const char *const crypto[] = { "crypto", "aead", "aes", "kex", "dh", "sign", "der", "cert", "hmac", "hash_legacy", "sha2" };
        static const char *const codec[] = { "deflate", "zstd", "brotli" };
        static const char *const math[] = { "float_ops", "float_math" };
        const int left = left_in_base(crypto, sizeof crypto / sizeof crypto[0], "crypto") + left_in_base(codec, sizeof codec / sizeof codec[0], "codec")
                       + left_in_base(math, sizeof math / sizeof math[0], "math");
        PROVEN_TEST_ASSERT(left == 0, "every crypto and codec source is under its library", "");
    }

    PROVEN_TEST_PASS("proven_crypto and proven_codec stand on the base library's public headers alone, and the base on nothing of either.");
    return 0;
}
