/* SPDX-License-Identifier: MIT */
#include "proven.h"
#include "proven_test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32) || defined(_WIN64)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

static proven_u8str_view_t sv(const char *s) {
    return (proven_u8str_view_t){ .ptr = (const proven_byte_t *)s, .size = strlen(s) };
}

static bool eq_sv(proven_u8str_view_t v, const char *s) {
    proven_size_t n = strlen(s);
    return v.size == n && (n == 0 || memcmp(v.ptr, s, n) == 0);
}

static void join_path(char *dst, proven_size_t cap, const char *dir, const char *rel) {
    snprintf(dst, cap, "%s/%s", dir, rel);
}

static void write_file_simple(const char *path, const char *data) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    if (data && data[0]) fwrite(data, 1, strlen(data), f);
    fclose(f);
}

static void make_temp_root(char *out, proven_size_t cap, const char *tag) {
    static unsigned seq = 0;
    proven_time_t now = proven_time_monotonic_now();
#if defined(_WIN32) || defined(_WIN64)
    char tmp[MAX_PATH];
    DWORD n = GetTempPathA((DWORD)sizeof tmp, tmp);
    if (n > 0 && (tmp[n - 1] == '\\' || tmp[n - 1] == '/')) tmp[n - 1] = '\0';
    snprintf(out, cap, "%s/proven_watch_%s_%lu_%llu_%u", tmp, tag,
             (unsigned long)GetCurrentProcessId(), (unsigned long long)now, ++seq);
#else
    snprintf(out, cap, "/tmp/proven_watch_%s_%ld_%llu_%u", tag,
             (long)getpid(), (unsigned long long)now, ++seq);
#endif
    proven_allocator_t heap = proven_heap_allocator();
    (void)proven_fs_mkdir(heap, sv(out));
}

static void cleanup_root(const char *dir) {
    proven_allocator_t heap = proven_heap_allocator();
    proven_fs_op_opts_t ro = { .flags = PROVEN_FS_OP_FORCE_READONLY };
    (void)proven_fs_remove_tree(heap, sv(dir), &ro);
}

static bool wait_for_event(proven_fs_watch_t *w, proven_fs_watch_kind_t want_kind,
                           const char *want_path, const char *want_old, proven_u32 timeout_ms) {
    proven_time_t end = proven_time_monotonic_now() + (proven_time_t)timeout_ms * 1000000;
    while (proven_time_monotonic_now() < end) {
        proven_fs_watch_event_t ev;
        proven_err_t e = proven_fs_watch_next(w, &ev);
        if (e == PROVEN_OK) {
            if (ev.kind == want_kind &&
                (!want_path || eq_sv(ev.path, want_path)) &&
                (!want_old || eq_sv(ev.old_path, want_old))) {
                return true;
            }
            continue;
        }
        if (e != PROVEN_ERR_AGAIN) return false;
        proven_err_t we = proven_fs_watch_wait(w, end);
        if (we == PROVEN_ERR_TIMEOUT) return false;
        if (we != PROVEN_OK) return false;
    }
    return false;
}

static bool wait_for_kind(proven_fs_watch_t *w, proven_fs_watch_kind_t want_kind, proven_u32 timeout_ms) {
    return wait_for_event(w, want_kind, NULL, NULL, timeout_ms);
}

typedef struct {
    proven_allocator_t inner;
    proven_size_t count;
    proven_size_t fail_at;
    proven_size_t live;
} fault_alloc_t;

static proven_result_mem_mut_t fa_alloc(void *ctx, proven_size_t size, proven_size_t align) {
    fault_alloc_t *f = (fault_alloc_t *)ctx;
    if (f->count == f->fail_at) {
        f->count++;
        return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    }
    f->count++;
    proven_result_mem_mut_t r = f->inner.alloc_fn(f->inner.ctx, size, align);
    if (PROVEN_IS_OK(r.err)) f->live++;
    return r;
}

static proven_result_mem_mut_t fa_realloc(void *ctx, void *old_ptr, proven_size_t old_size,
                                          proven_size_t new_size, proven_size_t align) {
    fault_alloc_t *f = (fault_alloc_t *)ctx;
    if (f->count == f->fail_at) {
        f->count++;
        return (proven_result_mem_mut_t){ .err = PROVEN_ERR_NOMEM };
    }
    f->count++;
    proven_result_mem_mut_t r = f->inner.realloc_fn(f->inner.ctx, old_ptr, old_size, new_size, align);
    if (!old_ptr && PROVEN_IS_OK(r.err)) f->live++;
    return r;
}

static void fa_free(void *ctx, void *ptr) {
    fault_alloc_t *f = (fault_alloc_t *)ctx;
    if (!ptr) return;
    if (f->live > 0) f->live--;
    f->inner.free_fn(f->inner.ctx, ptr);
}

#ifndef PROVEN_NO_NET
#include "../net/src/proven_internal_loop.h"
typedef struct {
    proven_loop_t *loop;
    proven_loop_fs_watch_t slot;
    proven_fs_watch_t *watch;
    int ready_calls;
    int closed_calls;
    bool saw_target;
    bool close_in_ready;
    bool in_call;
    char target[128];
} loop_ctx_t;

static void lw_ready(void *ctx) {
    loop_ctx_t *c = (loop_ctx_t *)ctx;
    PROVEN_TEST_ASSERT(!c->in_call, "ready is not delivered re-entrantly", c->target);
    c->ready_calls++;
    for (;;) {
        proven_fs_watch_event_t ev;
        proven_err_t e = proven_fs_watch_next(c->watch, &ev);
        if (e != PROVEN_OK) break;
        if (c->target[0] && eq_sv(ev.path, c->target)) c->saw_target = true;
    }
    if (c->close_in_ready && c->saw_target) {
        c->in_call = true;
        proven_loop_fs_watch_close(c->loop, &c->slot);
        c->in_call = false;
    }
}

static void lw_closed(void *ctx) {
    loop_ctx_t *c = (loop_ctx_t *)ctx;
    PROVEN_TEST_ASSERT(!c->in_call, "closed is not delivered re-entrantly", c->target);
    c->closed_calls++;
    if (c->watch) {
        proven_fs_watch_close(c->watch);
        c->watch = NULL;
    }
    proven_loop_stop(c->loop);
}

static const proven_loop_fs_watch_fns_t g_lw_fns = {
    .ready = lw_ready,
    .closed = lw_closed,
};

typedef struct {
    char path[512];
} timer_touch_t;

static void timer_create_file(void *ctx) {
    timer_touch_t *tt = (timer_touch_t *)ctx;
    write_file_simple(tt->path, "from-timer");
}

static void test_loop_backend(proven_allocator_t heap, proven_loop_t *loop, const char *label) {
    char root[256], p1[320], p2[320];
    make_temp_root(root, sizeof root, label);
    join_path(p1, sizeof p1, root, "before.txt");
    join_path(p2, sizeof p2, root, "live.txt");

    /* 1. Mutate between open and attach -> zero loss, double-attach refused, wait returns BUSY. */
    proven_result_fs_watch_t rw = proven_fs_watch_open(heap, sv(root), true);
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(rw.err), "loop watch open", label);
    write_file_simple(p1, "early");

    loop_ctx_t lc = { .loop = loop, .watch = rw.value, .close_in_ready = false };
    strcpy(lc.target, "before.txt");

    proven_loop_fs_watch_t extra_slot = { 0 };
    lc.in_call = true;
    proven_err_t ae = proven_loop_fs_watch_attach(loop, &lc.slot, rw.value, &g_lw_fns, &lc);
    lc.in_call = false;
    PROVEN_TEST_ASSERT(ae == PROVEN_OK, "loop watch attach", label);
    PROVEN_TEST_ASSERT(proven_loop_fs_watch_attach(loop, &extra_slot, rw.value, &g_lw_fns, &lc) == PROVEN_ERR_BUSY,
                       "double attach refused with BUSY", label);
    PROVEN_TEST_ASSERT(proven_fs_watch_wait(rw.value, proven_time_monotonic_now()) == PROVEN_ERR_BUSY,
                       "wait returns BUSY while attached", label);

    proven_time_t end = proven_time_monotonic_now() + 3000LL * 1000000;
    while (!lc.saw_target && proven_time_monotonic_now() < end) {
        PROVEN_TEST_ASSERT(proven_loop_poll(loop, proven_time_monotonic_now() + 50LL * 1000000) == PROVEN_OK,
                           "poll waiting for pre-attach event", label);
    }
    PROVEN_TEST_ASSERT(lc.saw_target, "event created before attach is delivered", label);

    /* 2. Live event from timer, closed from inside ready callback. */
    lc.saw_target = false;
    lc.close_in_ready = true;
    strcpy(lc.target, "live.txt");
    timer_touch_t tt;
    strcpy(tt.path, p2);
    proven_loop_timer_t tm = { 0 };
    proven_loop_timer_set(loop, &tm, 30, timer_create_file, &tt);

    end = proven_time_monotonic_now() + 5000LL * 1000000;
    while (lc.closed_calls == 0 && proven_time_monotonic_now() < end) {
        PROVEN_TEST_ASSERT(proven_loop_poll(loop, proven_time_monotonic_now() + 50LL * 1000000) == PROVEN_OK,
                           "poll waiting for live event and close", label);
    }
    PROVEN_TEST_ASSERT(lc.saw_target && lc.closed_calls == 1 && lc.watch == NULL,
                       "live event delivered and close inside ready completed cleanly", label);

    /* 3. Close OUTSIDE ready while an OS wait is actively in flight. */
    proven_result_fs_watch_t rw2 = proven_fs_watch_open(heap, sv(root), true);
    PROVEN_TEST_ASSERT(PROVEN_IS_OK(rw2.err), "open watch for outside close", label);
    loop_ctx_t lc2 = { .loop = loop, .watch = rw2.value, .close_in_ready = false };
    strcpy(lc2.target, "outside");
    lc2.in_call = true;
    ae = proven_loop_fs_watch_attach(loop, &lc2.slot, rw2.value, &g_lw_fns, &lc2);
    lc2.in_call = false;
    PROVEN_TEST_ASSERT(ae == PROVEN_OK, "attach watch for outside close", label);
    PROVEN_TEST_ASSERT(proven_loop_poll(loop, proven_time_monotonic_now() + 15LL * 1000000) == PROVEN_OK,
                       "poll idle with watch armed", label);
    lc2.in_call = true;
    proven_loop_fs_watch_close(loop, &lc2.slot);
    lc2.in_call = false;
    end = proven_time_monotonic_now() + 3000LL * 1000000;
    while (lc2.closed_calls == 0 && proven_time_monotonic_now() < end) {
        PROVEN_TEST_ASSERT(proven_loop_poll(loop, proven_time_monotonic_now() + 50LL * 1000000) == PROVEN_OK,
                           "poll waiting for outside close", label);
    }
    PROVEN_TEST_ASSERT(lc2.closed_calls == 1 && lc2.watch == NULL,
                       "close outside ready completes cleanly", label);

    cleanup_root(root);
}
#endif

int main(void) {
    PROVEN_TEST_SUITE("directory change watching (RFC-0070 P3 / D-117)",
        "Validation, CREATED/MODIFIED/RENAMED/REMOVED/ATTRIBUTES, subtree watching without following symlinks, forced overflow, standalone wait, OOM fault injection, and loop integration across all available backends.",
        "Inspect fs/src/fs_watch.c, fs/platform/proven_sys_fs_watch.c, net/src/loop_fs_watch.c, and net/src/loop.c.");

    proven_allocator_t heap = proven_heap_allocator();

    PROVEN_TEST_SECTION("validation and argument errors", "Bad allocator, empty/missing/file paths, tiny buffer, NULL outs.", "");
    {
        char root[256], fpath[320];
        make_temp_root(root, sizeof root, "val");
        join_path(fpath, sizeof fpath, root, "file.txt");
        write_file_simple(fpath, "x");

        proven_allocator_t bad_alloc = { 0 };
        PROVEN_TEST_ASSERT(proven_fs_watch_open(bad_alloc, sv(root), false).err == PROVEN_ERR_INVALID_ARG, "invalid alloc refused", "");
        PROVEN_TEST_ASSERT(proven_fs_watch_open(heap, (proven_u8str_view_t){ 0 }, false).err == PROVEN_ERR_INVALID_ARG, "empty dir refused", "");
        PROVEN_TEST_ASSERT(proven_fs_watch_open(heap, sv(fpath), false).err == PROVEN_ERR_INVALID_ARG, "regular file refused", "");

        proven_fs_watch_options_t tiny = { .buffer_bytes = PROVEN_FS_WATCH_MIN_BUFFER - 1 };
        PROVEN_TEST_ASSERT(proven_fs_watch_open_ex(heap, sv(root), &tiny).err == PROVEN_ERR_INVALID_ARG, "buffer below MIN refused", "");

        char missing[320];
        join_path(missing, sizeof missing, root, "no_such_dir");
        PROVEN_TEST_ASSERT(proven_fs_watch_open(heap, sv(missing), false).err == PROVEN_ERR_NOT_FOUND, "missing dir is NOT_FOUND", "");

        proven_fs_watch_event_t ev;
        PROVEN_TEST_ASSERT(proven_fs_watch_next(NULL, &ev) == PROVEN_ERR_INVALID_ARG, "next NULL watch", "");
        PROVEN_TEST_ASSERT(proven_fs_watch_wait(NULL, proven_time_monotonic_now()) == PROVEN_ERR_INVALID_ARG, "wait NULL watch", "");
        proven_fs_watch_close(NULL);

        cleanup_root(root);
    }

    PROVEN_TEST_SECTION("basic events and standalone wait", "Timeout when idle, CREATED, MODIFIED, ATTRIBUTES (Linux) / MODIFIED (Windows), RENAMED pair, REMOVED.", "");
    {
        char root[256], a[320], b[320];
        make_temp_root(root, sizeof root, "basic");
        join_path(a, sizeof a, root, "a.txt");
        join_path(b, sizeof b, root, "b.txt");

        proven_result_fs_watch_t rw = proven_fs_watch_open(heap, sv(root), false);
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(rw.err), "open basic watch", "");
        proven_fs_watch_t *w = rw.value;

        proven_fs_watch_event_t ev;
        PROVEN_TEST_ASSERT(proven_fs_watch_next(w, &ev) == PROVEN_ERR_AGAIN, "empty queue is AGAIN", "");
        PROVEN_TEST_ASSERT(proven_fs_watch_wait(w, proven_time_monotonic_now() + 40LL * 1000000) == PROVEN_ERR_TIMEOUT,
                           "idle wait times out", "");

        write_file_simple(a, "hello");
        PROVEN_TEST_ASSERT(wait_for_event(w, PROVEN_FS_WATCH_CREATED, "a.txt", "", 3000), "CREATED a.txt", "");

        write_file_simple(a, "hello world!");
        PROVEN_TEST_ASSERT(wait_for_event(w, PROVEN_FS_WATCH_MODIFIED, "a.txt", "", 3000), "MODIFIED a.txt", "");

#if defined(__linux__)
        PROVEN_TEST_ASSERT(chmod(a, 0600) == 0, "chmod a.txt", "");
        PROVEN_TEST_ASSERT(wait_for_event(w, PROVEN_FS_WATCH_ATTRIBUTES, "a.txt", "", 3000), "ATTRIBUTES a.txt on Linux", "");
#endif

        PROVEN_TEST_ASSERT(proven_fs_rename(heap, sv(a), sv(b)) == PROVEN_OK, "rename a->b", "");
        PROVEN_TEST_ASSERT(wait_for_event(w, PROVEN_FS_WATCH_RENAMED, "b.txt", "a.txt", 3000), "RENAMED a.txt -> b.txt", "");

#if defined(_WIN32) || defined(_WIN64)
        PROVEN_TEST_ASSERT(SetFileAttributesA(b, FILE_ATTRIBUTE_HIDDEN), "set hidden attr b.txt", "");
        PROVEN_TEST_ASSERT(wait_for_event(w, PROVEN_FS_WATCH_MODIFIED, "b.txt", "", 3000), "attribute change reports MODIFIED on Windows", "");
        PROVEN_TEST_ASSERT(SetFileAttributesA(b, FILE_ATTRIBUTE_NORMAL), "restore normal attr b.txt", "");
#endif

        PROVEN_TEST_ASSERT(proven_fs_remove(heap, sv(b)) == PROVEN_OK, "remove b.txt", "");
        PROVEN_TEST_ASSERT(wait_for_event(w, PROVEN_FS_WATCH_REMOVED, "b.txt", "", 3000), "REMOVED b.txt", "");

        proven_fs_watch_close(w);
        cleanup_root(root);
    }

    PROVEN_TEST_SECTION("subtree, directory rename, and symlink isolation", "New subdir emits events with '/', renamed dir updates path prefix, external symlink target is never watched.", "");
    {
        char root[256], ext[256], sub[320], sub2[320], f1[384], f2[384], extf[320], linkp[320];
        make_temp_root(root, sizeof root, "sub");
        make_temp_root(ext, sizeof ext, "ext");
        join_path(sub, sizeof sub, root, "sub");
        join_path(sub2, sizeof sub2, root, "sub2");
        join_path(f1, sizeof f1, sub, "in.txt");
        join_path(f2, sizeof f2, sub2, "in2.txt");
        join_path(extf, sizeof extf, ext, "outside.txt");
        join_path(linkp, sizeof linkp, root, "link_ext");

        /* Pre-existing symlink to outside dir: must NOT be followed by subtree watch. */
#if defined(__linux__)
        (void)symlink(ext, linkp);
#endif

        proven_result_fs_watch_t rw = proven_fs_watch_open(heap, sv(root), true);
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(rw.err), "open subtree watch", "");
        proven_fs_watch_t *w = rw.value;

#if defined(__linux__)
        write_file_simple(extf, "nope");
        proven_fs_watch_event_t ev;
        PROVEN_TEST_ASSERT(proven_fs_watch_wait(w, proven_time_monotonic_now() + 80LL * 1000000) == PROVEN_ERR_TIMEOUT &&
                           proven_fs_watch_next(w, &ev) == PROVEN_ERR_AGAIN,
                           "symlink to outside dir is not followed", "");
#endif

        PROVEN_TEST_ASSERT(proven_fs_mkdir(heap, sv(sub)) == PROVEN_OK, "mkdir sub", "");
        PROVEN_TEST_ASSERT(wait_for_event(w, PROVEN_FS_WATCH_CREATED, "sub", "", 3000), "CREATED sub", "");
#if defined(__linux__)
        PROVEN_TEST_ASSERT(wait_for_event(w, PROVEN_FS_WATCH_OVERFLOW, "sub", "", 3000),
                           "Linux queues OVERFLOW for newly created subdir", "");
#endif
        write_file_simple(f1, "inside");
        PROVEN_TEST_ASSERT(wait_for_event(w, PROVEN_FS_WATCH_CREATED, "sub/in.txt", "", 3000),
                           "CREATED sub/in.txt with '/' separator", "");

        PROVEN_TEST_ASSERT(proven_fs_rename(heap, sv(sub), sv(sub2)) == PROVEN_OK, "rename sub->sub2", "");
        PROVEN_TEST_ASSERT(wait_for_event(w, PROVEN_FS_WATCH_RENAMED, "sub2", "sub", 3000),
                           "RENAMED sub -> sub2", "");

        write_file_simple(f2, "after-rename");
        PROVEN_TEST_ASSERT(wait_for_event(w, PROVEN_FS_WATCH_CREATED, "sub2/in2.txt", "", 3000),
                           "child inside renamed dir reports updated prefix sub2/in2.txt", "");

        proven_fs_watch_close(w);
        cleanup_root(root);
        cleanup_root(ext);
        (void)extf; (void)linkp;
    }

    PROVEN_TEST_SECTION("watch limits and forced overflow", "Linux max_watches refusal and Windows small buffer overflow.", "");
    {
        char root[256], s1[320], s2[320];
        make_temp_root(root, sizeof root, "ovf");
        join_path(s1, sizeof s1, root, "d1");
        join_path(s2, sizeof s2, root, "d2");
        PROVEN_TEST_ASSERT(proven_fs_mkdir(heap, sv(s1)) == PROVEN_OK && proven_fs_mkdir(heap, sv(s2)) == PROVEN_OK, "mkdir d1 d2", "");

#if defined(__linux__)
        proven_fs_watch_options_t cap_opts = { .subtree = true, .max_watches = 2 };
        PROVEN_TEST_ASSERT(proven_fs_watch_open_ex(heap, sv(root), &cap_opts).err == PROVEN_ERR_NO_SPACE,
                           "max_watches=2 refuses root+d1+d2 with NO_SPACE", "");
#elif defined(_WIN32) || defined(_WIN64)
        proven_fs_watch_options_t small_opts = { .subtree = true, .buffer_bytes = PROVEN_FS_WATCH_MIN_BUFFER };
        proven_result_fs_watch_t rw = proven_fs_watch_open_ex(heap, sv(root), &small_opts);
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(rw.err), "open small-buffer watch", "");
        char fp[384];
        for (int i = 0; i < 64; ++i) {
            snprintf(fp, sizeof fp, "%s/long_filename_to_overflow_the_watch_buffer_%03d.txt", root, i);
            write_file_simple(fp, "z");
        }
        PROVEN_TEST_ASSERT(wait_for_kind(rw.value, PROVEN_FS_WATCH_OVERFLOW, 5000),
                           "small buffer triggers OVERFLOW under burst", "");
        proven_fs_watch_close(rw.value);
#endif
        cleanup_root(root);
        (void)wait_for_kind;
    }

    PROVEN_TEST_SECTION("OOM fault injection on open", "Every allocation failure returns PROVEN_ERR_NOMEM with 0 leaked allocations.", "");
    {
        char root[256];
        make_temp_root(root, sizeof root, "oom");
        for (proven_size_t fail_at = 0; fail_at < 32; ++fail_at) {
            fault_alloc_t fa = { .inner = heap, .fail_at = fail_at };
            proven_allocator_t a = { .ctx = &fa, .alloc_fn = fa_alloc, .realloc_fn = fa_realloc, .free_fn = fa_free };
            proven_result_fs_watch_t rw = proven_fs_watch_open(a, sv(root), true);
            if (PROVEN_IS_OK(rw.err)) {
                proven_fs_watch_close(rw.value);
                PROVEN_TEST_ASSERT(fa.live == 0, "no leak on success", "");
                break;
            }
            PROVEN_TEST_ASSERT(rw.err == PROVEN_ERR_NOMEM && fa.live == 0, "OOM returns NOMEM and leaks nothing", "");
        }
        cleanup_root(root);
    }

#ifndef PROVEN_NO_NET
    PROVEN_TEST_SECTION("event loop integration across available backends", "open-to-attach retention, live timer event, double-attach BUSY, close in ready, and loop destroy drain.", "");
    {
        proven_loop_t *loop = NULL;
        /* Default backend (io_uring on Linux 6+, epoll on older Linux, IOCP on Windows). */
        PROVEN_TEST_ASSERT(proven_loop_create(heap, &loop) == PROVEN_OK, "create default loop", "");
        test_loop_backend(heap, loop, "auto");
        proven_loop_destroy(loop);

#if defined(__linux__)
        /* Explicit selector (epoll). */
        proven_loop_options_t sel_opts = { .backend = PROVEN_LOOP_BACKEND_SELECTOR };
        PROVEN_TEST_ASSERT(proven_loop_create_ex(heap, &sel_opts, &loop) == PROVEN_OK, "create selector loop", "");
        test_loop_backend(heap, loop, "sel");
        proven_loop_destroy(loop);

        /* Portable poll selector. */
        PROVEN_TEST_ASSERT(proven_loop_create_poll_(heap, &loop) == PROVEN_OK, "create poll loop", "");
        test_loop_backend(heap, loop, "poll");
        proven_loop_destroy(loop);

        /* Explicit io_uring if supported. */
        proven_loop_options_t ur_opts = { .backend = PROVEN_LOOP_BACKEND_URING };
        if (proven_loop_create_ex(heap, &ur_opts, &loop) == PROVEN_OK) {
            test_loop_backend(heap, loop, "uring");
            proven_loop_destroy(loop);
        }
#endif

        /* Loop destroy with an active watch (not closed by caller beforehand). */
        char root[256];
        make_temp_root(root, sizeof root, "dest");
        proven_result_fs_watch_t rw = proven_fs_watch_open(heap, sv(root), true);
        PROVEN_TEST_ASSERT(PROVEN_IS_OK(rw.err) && proven_loop_create(heap, &loop) == PROVEN_OK, "open watch + loop for destroy test", "");
        loop_ctx_t lc = { .loop = loop, .watch = rw.value };
        PROVEN_TEST_ASSERT(proven_loop_fs_watch_attach(loop, &lc.slot, rw.value, &g_lw_fns, &lc) == PROVEN_OK, "attach before destroy", "");
        PROVEN_TEST_ASSERT(proven_loop_poll(loop, proven_time_monotonic_now() + 20LL * 1000000) == PROVEN_OK, "poll once with armed watch", "");
        proven_loop_destroy(loop);
        proven_fs_watch_close(rw.value);
        cleanup_root(root);
    }
#endif

    PROVEN_TEST_PASS("directory watch and loop integration passed.");
    return 0;
}
