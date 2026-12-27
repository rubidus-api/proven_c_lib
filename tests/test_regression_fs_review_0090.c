/* SPDX-License-Identifier: MIT */
/* The faults of fs/ that the review of 2026-12 found (RFC-0090), each as a check that the code before
 * it fails. Most need a FIFO, a descriptor limit or a link, so they are POSIX's; the rest run everywhere. */
#if !defined(_WIN32) && !defined(_WIN64)
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#endif
#include "proven.h"
#include "proven/fs_watch.h"
#include "proven_test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32) && !defined(_WIN64)
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

static proven_allocator_t g_heap;
static char g_root[512];

static proven_u8str_view_t sv(const char *s) { return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) }; }
static proven_u8str_view_t at(char *buf, const char *rel) {
    snprintf(buf, 1024, "%s/%s", g_root, rel);
    return sv(buf);
}
static bool holds(const char *rel, const char *text) {
    char p[1024], got[64];
    const proven_result_file_t f = proven_fs_open(g_heap, at(p, rel), PROVEN_FS_READ);
    if (f.err != PROVEN_OK) return false;
    const proven_result_size_t n = proven_fs_read(f.value, (proven_mem_mut_t){ .ptr = (proven_byte_t *)got, .size = sizeof got });
    const proven_size_t have = n.err == PROVEN_OK ? n.value : 0;      /* EOF: empty */
    return proven_fs_close(f.value) == PROVEN_OK && have == strlen(text) && memcmp(got, text, have) == 0;
}

/* The heap, refusing from its g_left-th call on. */
static int g_left;
static proven_result_mem_mut_t few_alloc(void *c, proven_size_t n, proven_size_t al) {
    if (g_left-- <= 0) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    return g_heap.alloc_fn(c, n, al);
}
static proven_result_mem_mut_t few_realloc(void *c, void *p, proven_size_t o, proven_size_t n, proven_size_t al) {
    if (g_left-- <= 0) return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    return g_heap.realloc_fn(c, p, o, n, al);
}
static void few_free(void *c, void *p) { g_heap.free_fn(c, p); }

int main(void) {
    g_heap = proven_heap_allocator();
    PROVEN_TEST_SUITE("faults of fs/ found by the review of RFC-0090",
        "An open that only looks does not wait on a FIFO; a deny rule holds for a path not there yet; a refused open changes nothing; a failed copy keeps its destination.",
        "Each section names its finding. A test ended by SIGALRM hung in the call of its section.");
    proven_result_u8str_t usual = proven_fs_temp_dir(g_heap);
    PROVEN_TEST_ASSERT(usual.err == PROVEN_OK, "temp base", "");
    proven_result_u8str_t made = proven_fs_temp_dir_create(g_heap, proven_u8str_as_view(&usual.value), sv("fs_review_"));
    proven_u8str_destroy(g_heap, &usual.value);
    PROVEN_TEST_ASSERT(made.err == PROVEN_OK, "temp dir", "");
    const proven_u8str_view_t rv = proven_u8str_as_view(&made.value);
    PROVEN_TEST_ASSERT(rv.size < sizeof g_root, "it fits", "");
    memcpy(g_root, rv.ptr, rv.size);
    g_root[rv.size] = '\0';
    char p1[1024], p2[1024];

    PROVEN_TEST_SECTION("a copy without memory keeps its destination", "F-P2-11: the buffer comes before the truncation.", "");
    {
        PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at(p1, "src"), proven_mem_view_from_u8(sv("new"))) == PROVEN_OK &&
                           proven_fs_write_file(g_heap, at(p1, "dst"), proven_mem_view_from_u8(sv("old"))) == PROVEN_OK, "two files", "");
        const proven_allocator_t few = { .ctx = g_heap.ctx, .alloc_fn = few_alloc, .realloc_fn = few_realloc, .free_fn = few_free };
        bool done = false;
        for (int n = 0; n < 64 && !done; ++n) {
            g_left = n;
            const proven_err_t e = proven_fs_copy(few, at(p1, "src"), at(p2, "dst"));
            if (e == PROVEN_OK) done = true;
            else PROVEN_TEST_ASSERT(e == PROVEN_ERR_NOMEM && holds("dst", "old"), "refused, and the destination as it was", "");
        }
        PROVEN_TEST_ASSERT(done && holds("dst", "new"), "with memory it is copied", "");
    }

    PROVEN_TEST_SECTION("an atomic write of a long name that is not ASCII", "F-P2-12: the staging name is cut between characters.", "");
    {
        char name[300];
        size_t n = 0;
        name[n++] = 'x';
        while (n + 3 <= 250) { memcpy(name + n, "\xEA\xB0\x80", 3); n += 3; }
        name[n] = '\0';
        PROVEN_TEST_ASSERT(proven_fs_write_file_atomic(g_heap, at(p1, name), proven_mem_view_from_u8(sv("long"))) == PROVEN_OK && holds(name, "long"), "written", "");
    }

    PROVEN_TEST_SECTION("a refused open truncates nothing", "F-P2-3: TRUNC after every check.", "");
    {
        PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at(p1, "ws")) == PROVEN_OK && proven_fs_mkdir(g_heap, at(p1, "ws/dir")) == PROVEN_OK &&
                           proven_fs_write_file(g_heap, at(p1, "ws/one"), proven_mem_view_from_u8(sv("kept"))) == PROVEN_OK, "a workspace", "");
        proven_result_scope_t sc = proven_fs_scope_open(g_heap, at(p1, "ws"), proven_fs_policy_strict(PROVEN_FS_ALLOW_ALL));
        PROVEN_TEST_ASSERT(sc.err == PROVEN_OK, "the scope", "");
        proven_fs_deny_reason_t why;
        if (proven_fs_link(g_heap, at(p1, "ws/one"), at(p2, "ws/two")) == PROVEN_OK) {
            const proven_result_file_t f = proven_fs_scope_open_file(&sc.value, sv("two"), PROVEN_FS_WRITE | PROVEN_FS_TRUNC, &why);
            PROVEN_TEST_ASSERT(f.err != PROVEN_OK && holds("ws/one", "kept"), "two names: refused, the bytes kept", "");
            PROVEN_TEST_ASSERT(proven_fs_remove(g_heap, at(p1, "ws/two")) == PROVEN_OK, "one name again", "");
        }
        const proven_result_file_t g = proven_fs_scope_open_file(&sc.value, sv("one"), PROVEN_FS_WRITE | PROVEN_FS_TRUNC, &why);
        PROVEN_TEST_ASSERT(g.err == PROVEN_OK && proven_fs_close(g.value) == PROVEN_OK && holds("ws/one", ""), "allowed: empty", "");
        proven_fs_scope_close(&sc.value);
    }

    PROVEN_TEST_SECTION("through a linked directory", "F-P1-6: with links followed, a name under one is found, at one level and at two.", "");
    if (proven_fs_symlink(g_heap, sv("dir"), at(p1, "ws/way")) == PROVEN_OK) {
        PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at(p1, "ws/dir/sub")) == PROVEN_OK &&
                           proven_fs_write_file(g_heap, at(p1, "ws/dir/in"), proven_mem_view_from_u8(sv("in"))) == PROVEN_OK &&
                           proven_fs_write_file(g_heap, at(p1, "ws/dir/sub/in"), proven_mem_view_from_u8(sv("in"))) == PROVEN_OK, "what it leads to", "");
        proven_fs_policy_t pol = proven_fs_policy_strict(PROVEN_FS_ALLOW_ALL);
        pol.rules &= ~(proven_u32)(PROVEN_FS_RULE_NO_SYMLINKS | PROVEN_FS_RULE_NO_REPARSE_ALL |
                                   PROVEN_FS_RULE_NO_SHORT_8_3 | PROVEN_FS_RULE_EXACT_CASE);   /* a link's name is not its target's */
        proven_result_scope_t sc = proven_fs_scope_open(g_heap, at(p1, "ws"), pol);
        PROVEN_TEST_ASSERT(sc.err == PROVEN_OK, "the scope", "");
        proven_fs_deny_reason_t why;
        static const char *const in[] = { "way/in", "way/sub/in" };
        for (int i = 0; i < 2; ++i) {
            const proven_result_file_t f = proven_fs_scope_open_file(&sc.value, sv(in[i]), PROVEN_FS_READ, &why);
            PROVEN_TEST_ASSERT(f.err == PROVEN_OK && proven_fs_close(f.value) == PROVEN_OK, "opened through the link", "");
        }
        proven_fs_scope_close(&sc.value);
        PROVEN_TEST_ASSERT(proven_fs_remove(g_heap, at(p1, "ws/way")) == PROVEN_OK, "the link removed", "");
    } else {
        PROVEN_TEST_INFO("[SKIP] this system makes no symbolic link here");
    }

#if !defined(_WIN32) && !defined(_WIN64)
    (void)alarm(60);
    PROVEN_TEST_SECTION("made under the owner-only rule", "F-P2-4: 0600 from birth, not refused and left behind.", "");
    {
        const mode_t um = umask(022);
        proven_fs_policy_t pol = proven_fs_policy_strict(PROVEN_FS_ALLOW_ALL);
        pol.rules |= PROVEN_FS_RULE_REQUIRE_OWNER_ONLY;
        proven_result_scope_t sc = proven_fs_scope_open(g_heap, at(p1, "ws"), pol);
        PROVEN_TEST_ASSERT(sc.err == PROVEN_OK, "the scope", "");
        proven_fs_deny_reason_t why;
        const proven_result_file_t f = proven_fs_scope_open_file(&sc.value, sv("mine"), PROVEN_FS_WRITE | PROVEN_FS_CREATE, &why);
        struct stat st;
        PROVEN_TEST_ASSERT(f.err == PROVEN_OK && fstat(f.value.internal.fd, &st) == 0 && (st.st_mode & 0777) == 0600, "made, 0600", "");
        PROVEN_TEST_ASSERT(proven_fs_close(f.value) == PROVEN_OK, "closed", "");
        (void)at(p1, "ws/wide");
        PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, sv(p1), proven_mem_view_from_u8(sv("kept"))) == PROVEN_OK && chmod(p1, 0644) == 0, "another's to read", "");
        const proven_result_file_t t = proven_fs_scope_open_file(&sc.value, sv("wide"), PROVEN_FS_WRITE | PROVEN_FS_TRUNC, &why);
        PROVEN_TEST_ASSERT(t.err != PROVEN_OK && why.kind == PROVEN_FS_DENY_NOT_OWNER_ONLY && holds("ws/wide", "kept"), "F-P2-3: refused, the bytes kept", "");
        proven_fs_scope_close(&sc.value);
        (void)umask(um);
    }

    PROVEN_TEST_SECTION("a FIFO nobody writes to", "F-P2-1: stat, canonical, sandbox and copy look at it without waiting.", "");
    {
        (void)at(p1, "ws/pipe");
        PROVEN_TEST_ASSERT(mkfifo(p1, 0600) == 0, "a FIFO", "");
        proven_result_scope_t sc = proven_fs_scope_open(g_heap, at(p2, "ws"), proven_fs_policy_strict(PROVEN_FS_ALLOW_ALL));
        PROVEN_TEST_ASSERT(sc.err == PROVEN_OK, "the scope", "");
        proven_fs_deny_reason_t why;
        proven_fs_stat_t st;
        PROVEN_TEST_ASSERT(proven_fs_scope_stat(&sc.value, sv("pipe"), &st, &why) == PROVEN_OK && st.type == PROVEN_FS_TYPE_OTHER, "scope stat", "");
        proven_fs_scope_close(&sc.value);
        proven_result_u8str_t c = proven_fs_canonical(g_heap, NULL, sv(p1));
        PROVEN_TEST_ASSERT(c.err == PROVEN_OK, "canonical", "");
        proven_u8str_destroy(g_heap, &c.value);
        PROVEN_TEST_ASSERT(proven_fs_copy_file(g_heap, sv(p1), at(p2, "copy"), NULL) == PROVEN_ERR_INVALID_STATE, "copy_file: not a regular file", "");
        proven_fs_sandbox_t sb;
        proven_size_t idx = 0;
        proven_u8str_t rel = {0};
        PROVEN_TEST_ASSERT(proven_fs_sandbox_init(&sb, g_heap) == PROVEN_OK &&
                           proven_fs_sandbox_allow(&sb, at(p2, "ws"), proven_fs_policy_strict(PROVEN_FS_ALLOW_ALL)) == PROVEN_OK, "a sandbox", "");
        (void)proven_fs_sandbox_resolve(&sb, sv(p1), &idx, &rel, &why);
        proven_u8str_destroy(g_heap, &rel);
        PROVEN_TEST_ASSERT(proven_fs_sandbox_deny(&sb, sv(p1)) == PROVEN_OK, "deny", "");
        PROVEN_TEST_ASSERT(proven_fs_sandbox_resolve(&sb, sv(p1), &idx, &rel, &why) != PROVEN_OK, "and it is denied", "");
        proven_fs_sandbox_destroy(&sb);
    }

    PROVEN_TEST_SECTION("a deny rule for what is not there yet", "F-P2-2: under a linked directory, and relative.", "");
    {
        (void)at(p1, "ws/dir");
        (void)at(p2, "lnk");
        PROVEN_TEST_ASSERT(symlink(p1, p2) == 0, "lnk leads to ws/dir", "");
        proven_fs_sandbox_t sb;
        PROVEN_TEST_ASSERT(proven_fs_sandbox_init(&sb, g_heap) == PROVEN_OK &&
                           proven_fs_sandbox_allow(&sb, at(p1, "ws"), proven_fs_policy_strict(PROVEN_FS_ALLOW_ALL)) == PROVEN_OK, "a sandbox", "");
        PROVEN_TEST_ASSERT(proven_fs_sandbox_deny(&sb, at(p1, "lnk/later")) == PROVEN_OK, "denied by the link's name", "");
        char cwd[1024];
        PROVEN_TEST_ASSERT(getcwd(cwd, sizeof cwd) != NULL && chdir(g_root) == 0, "from the root", "");
        PROVEN_TEST_ASSERT(proven_fs_sandbox_deny(&sb, sv("ws/soon")) == PROVEN_OK, "denied by a relative name", "");
        PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at(p1, "ws/dir/later"), proven_mem_view_from_u8(sv("x"))) == PROVEN_OK &&
                           proven_fs_write_file(g_heap, at(p1, "ws/soon"), proven_mem_view_from_u8(sv("x"))) == PROVEN_OK &&
                           proven_fs_write_file(g_heap, at(p1, "ws/free"), proven_mem_view_from_u8(sv("x"))) == PROVEN_OK, "made since", "");
        proven_size_t idx = 0;
        proven_u8str_t rel = {0};
        proven_fs_deny_reason_t why;
        PROVEN_TEST_ASSERT(proven_fs_sandbox_resolve(&sb, at(p1, "ws/dir/later"), &idx, &rel, &why) != PROVEN_OK && why.kind == PROVEN_FS_DENY_DENY_LIST, "later", "");
        PROVEN_TEST_ASSERT(proven_fs_sandbox_resolve(&sb, at(p1, "ws/soon"), &idx, &rel, &why) != PROVEN_OK && why.kind == PROVEN_FS_DENY_DENY_LIST, "soon", "");
        PROVEN_TEST_ASSERT(proven_fs_sandbox_resolve(&sb, at(p1, "ws/free"), &idx, &rel, &why) == PROVEN_OK, "another is allowed", "");
        proven_u8str_destroy(g_heap, &rel);
        proven_fs_sandbox_destroy(&sb);
        PROVEN_TEST_ASSERT(chdir(cwd) == 0, "back", "");
    }

    PROVEN_TEST_SECTION("what an open leaves behind", "F-P1-2: close-on-exec. F-P2-11: a FIFO's mode is its own.", "");
    {
        const proven_result_file_t f = proven_fs_open(g_heap, at(p1, "src"), PROVEN_FS_READ);
        PROVEN_TEST_ASSERT(f.err == PROVEN_OK && (fcntl(f.value.internal.fd, F_GETFD) & FD_CLOEXEC) != 0, "not inherited", "");
        PROVEN_TEST_ASSERT((fcntl(f.value.internal.fd, F_GETFL) & O_NONBLOCK) == 0, "and blocking", "");
        PROVEN_TEST_ASSERT(proven_fs_close(f.value) == PROVEN_OK, "closed", "");
        (void)at(p1, "sink");
        PROVEN_TEST_ASSERT(mkfifo(p1, 0600) == 0 && chmod(p1, 0666) == 0, "a FIFO with a wide mode", "");
        const int rd = open(p1, O_RDONLY | O_NONBLOCK);
        PROVEN_TEST_ASSERT(rd >= 0 && proven_fs_copy(g_heap, at(p2, "src"), sv(p1)) == PROVEN_OK, "copied into it", "");
        struct stat st;
        PROVEN_TEST_ASSERT(fstat(rd, &st) == 0 && (st.st_mode & 0777) == 0666, "its mode as it was", "");
        (void)close(rd);
    }

    PROVEN_TEST_SECTION("the walk of a root that ends in a separator", "F-P2-14: one separator between.", "");
    {
        proven_result_walk_t w = proven_fs_walk_open(g_heap, at(p1, "ws/"), PROVEN_FS_WALK_UNLIMITED);
        PROVEN_TEST_ASSERT(w.err == PROVEN_OK, "opened", "");
        proven_fs_walk_entry_t e;
        int seen = 0;
        while (proven_fs_walk_next(&w.value, &e) == PROVEN_OK) {
            ++seen;
            PROVEN_TEST_ASSERT(e.path.ptr[strlen(p1)] != '/', "no second separator", "");
        }
        PROVEN_TEST_ASSERT(seen > 0, "entries", "");
        proven_fs_walk_close(&w.value);
    }

#if defined(__linux__)
    PROVEN_TEST_SECTION("a watch of more directories than descriptors", "F-P1-8: every one is watched.", "");
    {
        PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at(p1, "wide")) == PROVEN_OK, "wide", "");
        char name[64];
        for (int i = 0; i < 100; ++i) {
            snprintf(name, sizeof name, "wide/d%03d", i);
            PROVEN_TEST_ASSERT(proven_fs_mkdir(g_heap, at(p1, name)) == PROVEN_OK, "a directory", "");
        }
        struct rlimit was, low;
        PROVEN_TEST_ASSERT(getrlimit(RLIMIT_NOFILE, &was) == 0, "the limit", "");
        low = was;
        low.rlim_cur = 40;
        PROVEN_TEST_ASSERT(setrlimit(RLIMIT_NOFILE, &low) == 0, "lowered", "");
        proven_result_fs_watch_t w = proven_fs_watch_open(g_heap, at(p1, "wide"), true);
        PROVEN_TEST_ASSERT(setrlimit(RLIMIT_NOFILE, &was) == 0, "restored", "");
        if (w.err == PROVEN_ERR_NO_SPACE || w.err == PROVEN_ERR_UNSUPPORTED) {
            PROVEN_TEST_INFO("[SKIP] the system gives no more watches");
        } else {
            PROVEN_TEST_ASSERT(w.err == PROVEN_OK, "opened", "");
            int seen = 0;
            for (int i = 0; i < 100; ++i) {
                snprintf(name, sizeof name, "wide/d%03d/f", i);
                PROVEN_TEST_ASSERT(proven_fs_write_file(g_heap, at(p1, name), proven_mem_view_from_u8(sv("x"))) == PROVEN_OK, "a file", "");
            }
            proven_fs_watch_event_t ev;
            while (proven_fs_watch_next(w.value, &ev) == PROVEN_OK) if (ev.kind == PROVEN_FS_WATCH_CREATED) ++seen;
            PROVEN_TEST_ASSERT(seen == 100, "a report from each", "");
            proven_fs_watch_close(w.value);
        }
    }
#endif
    (void)alarm(0);
#endif

    PROVEN_TEST_ASSERT(proven_fs_remove_tree(g_heap, sv(g_root), NULL) == PROVEN_OK, "cleaned up", "");
    proven_u8str_destroy(g_heap, &made.value);
    PROVEN_TEST_PASS("the faults of RFC-0090 in fs/ stay fixed.");
    return 0;
}
