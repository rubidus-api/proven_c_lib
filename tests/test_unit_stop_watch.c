/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32) && !defined(_WIN64) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "proven.h"
#include "proven_test.h"
#include "../net/platform/proven_sys_stop.h"
#include "../platform/proven_sys_thread.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32) && !defined(_WIN64)
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

/* RFC-0062: a stop request on the loop's thread. */

static proven_allocator_t g_heap;
static proven_loop_t *g_loop;
static int g_told[8], g_other;
static bool g_destroy_inside;
static proven_stop_watch_t *g_watch;

static void on_stop(void *ctx, proven_stop_kind_t kind) {
    if (ctx != &g_told) g_other++;
    g_told[kind]++;
    if (g_destroy_inside) { proven_stop_watch_destroy(g_watch); g_watch = NULL; }
}

static void spin(int ms) {
    const proven_net_deadline_t until = proven_net_deadline_in((proven_u32)ms);
    while (proven_time_monotonic_now() < until) PROVEN_TEST_ASSERT(proven_loop_poll(g_loop, proven_net_deadline_in(5)) == PROVEN_OK, "a round", "");
    /* Some rounds, however little of the time the machine gave this process. */
    for (int i = 0; i < 3; ++i) PROVEN_TEST_ASSERT(proven_loop_poll(g_loop, PROVEN_NET_DONT_WAIT) == PROVEN_OK, "a round", "");
}
static void until_told(int kind, int n) {
    const proven_net_deadline_t until = proven_net_deadline_in(5000);
    while (g_told[kind] < n && proven_time_monotonic_now() < until) PROVEN_TEST_ASSERT(proven_loop_poll(g_loop, proven_net_deadline_in(5)) == PROVEN_OK, "a round", "");
}
static void *raiser(void *ctx) { (void)proven_sys_stop_test_raise(*(const unsigned *)ctx); return NULL; }

static proven_err_t watch(unsigned kinds) { memset(g_told, 0, sizeof g_told); return proven_stop_watch_create(g_loop, kinds, on_stop, &g_told, &g_watch); }
static void unwatch(void) { proven_stop_watch_destroy(g_watch); g_watch = NULL; spin(20); }

int main(void) {
    PROVEN_TEST_SUITE("a stop request", "RFC-0062: each kind once on the loop's thread, from any thread, until the watch is destroyed; what was there before is put back.",
                      "Inspect net/src/stop.c and net/platform/proven_sys_stop.c.");
    g_heap = proven_heap_allocator();
#if !defined(_WIN32) && !defined(_WIN64)
    /* Whatever ran this test may ignore some; the test begins from the defaults. */
    signal(SIGINT, SIG_DFL); signal(SIGTERM, SIG_DFL); signal(SIGHUP, SIG_DFL);
#endif
    proven_stop_watch_t *two = NULL;
    for (int backend = 0; backend < 2; ++backend) {
        proven_loop_options_t lo = { .backend = PROVEN_LOOP_BACKEND_AUTO };
        if (backend == 1) {
#if defined(_WIN32) || defined(_WIN64)
            break;
#else
            lo.backend = PROVEN_LOOP_BACKEND_SELECTOR;
#endif
        }
        PROVEN_TEST_ASSERT(proven_loop_create_ex(g_heap, &lo, &g_loop) == PROVEN_OK, "a loop", "");

        PROVEN_TEST_SECTION("told", "Each kind, from this thread and another, and a second watch.", "stop_received, stop_posted.");
        PROVEN_TEST_ASSERT(watch(7) == PROVEN_OK, "a watch of all three", "");
        PROVEN_TEST_ASSERT(proven_stop_watch_create(g_loop, 1, on_stop, NULL, &two) == PROVEN_ERR_BUSY && !two, "a second is BUSY", "");
        spin(20);
        PROVEN_TEST_ASSERT(g_told[1] + g_told[2] + g_told[4] == 0, "nothing yet", "");
        for (unsigned kind = 1; kind <= 2; kind <<= 1) {
            PROVEN_TEST_ASSERT(proven_sys_stop_test_raise(kind), "asked", "");
            PROVEN_TEST_ASSERT(g_told[kind] == 0, "not from where it was asked", "");
            until_told((int)kind, 1);
            spin(20);
            PROVEN_TEST_ASSERT(g_told[kind] == 1, "told once, by the loop", "");
            proven_sys_thread_t t = proven_sys_thread_create(raiser, &kind);
            proven_sys_thread_join(t);
            until_told((int)kind, 2);
            PROVEN_TEST_ASSERT(g_told[kind] == 2, "from another thread", "");
        }
        for (int i = 0; i < 1000; ++i) (void)proven_sys_stop_test_raise(1);
        until_told(1, 3);
        spin(50);
        PROVEN_TEST_ASSERT(g_told[1] >= 3 && g_told[1] <= 1002 && g_other == 0, "a thousand at once: told of at least once, and no more than asked", "");
        PROVEN_TEST_ASSERT(proven_sys_stop_test_raise(4), "a hangup", "");
        until_told(4, 1);
        PROVEN_TEST_ASSERT(g_told[4] == 1, "told", "");
        unwatch();
        PROVEN_TEST_ASSERT(watch(7) == PROVEN_OK, "after it, another watch", "");
        spin(20);
        PROVEN_TEST_ASSERT(g_told[1] + g_told[2] + g_told[4] == 0, "which is told nothing of the one before's", "");

        (void)proven_sys_stop_test_raise(1);
        proven_stop_watch_destroy(g_watch);         /* asked, and destroyed before the loop turned */
        g_watch = NULL;
        spin(20);
        PROVEN_TEST_ASSERT(g_told[1] == 0 && watch(1) == PROVEN_OK, "destroyed with a request waiting", "");
        spin(20);
        PROVEN_TEST_ASSERT(g_told[1] == 0, "which the next watch is not told of", "");
        unwatch();
        PROVEN_TEST_ASSERT(watch(7) == PROVEN_OK, "another", "");

        PROVEN_TEST_SECTION("destroyed inside", "From fn, with more requests waiting.", "stop_tell's `live`.");
        g_destroy_inside = true;
        for (int i = 0; i < 5; ++i) (void)proven_sys_stop_test_raise(1);
        until_told(1, 1);
        spin(50);
        g_destroy_inside = false;
        PROVEN_TEST_ASSERT(g_told[1] == 1 && !g_watch, "told once, and not again", "");
        PROVEN_TEST_ASSERT(watch(2) == PROVEN_OK, "and the next watch is made", "");
        unwatch();

        PROVEN_TEST_SECTION("arguments", "", "");
        PROVEN_TEST_ASSERT(proven_stop_watch_create(NULL, 1, on_stop, NULL, &two) == PROVEN_ERR_INVALID_ARG && proven_stop_watch_create(g_loop, 0, on_stop, NULL, &two) == PROVEN_ERR_INVALID_ARG &&
                           proven_stop_watch_create(g_loop, 8, on_stop, NULL, &two) == PROVEN_ERR_INVALID_ARG && proven_stop_watch_create(g_loop, 1, NULL, NULL, &two) == PROVEN_ERR_INVALID_ARG &&
                           proven_stop_watch_create(g_loop, 1, on_stop, NULL, NULL) == PROVEN_ERR_INVALID_ARG, "NULL, no kind, no such kind", "");
        proven_stop_watch_destroy(NULL);

#if !defined(_WIN32) && !defined(_WIN64)
        PROVEN_TEST_SECTION("put back", "What was there before: the default, a handler, ignored; and what the program put there since.", "proven_sys_stop_begin and _end.");
        struct sigaction a;
        PROVEN_TEST_ASSERT(sigaction(SIGTERM, NULL, &a) == 0 && a.sa_handler == SIG_DFL, "the default again", "");
        signal(SIGTERM, SIG_IGN);
        PROVEN_TEST_ASSERT(watch(2) == PROVEN_OK && raise(SIGTERM) == 0, "over an ignored one", "");
        spin(30);
        PROVEN_TEST_ASSERT(g_told[2] == 0, "which stays ignored", "");
        unwatch();
        PROVEN_TEST_ASSERT(sigaction(SIGTERM, NULL, &a) == 0 && a.sa_handler == SIG_IGN, "and is after it", "");
        void (*mine)(int) = (void (*)(int))signal(SIGTERM, SIG_DFL);
        (void)mine;
        struct sigaction own = { 0 };
        own.sa_handler = (void (*)(int))abort;
        PROVEN_TEST_ASSERT(sigaction(SIGTERM, &own, NULL) == 0 && watch(2) == PROVEN_OK && raise(SIGTERM) == 0, "over the program's own handler", "");
        until_told(2, 1);
        PROVEN_TEST_ASSERT(g_told[2] == 1, "told instead of it", "");
        unwatch();
        PROVEN_TEST_ASSERT(sigaction(SIGTERM, NULL, &a) == 0 && a.sa_handler == own.sa_handler, "and it is back", "");
        signal(SIGTERM, SIG_DFL);
        PROVEN_TEST_ASSERT(watch(2) == PROVEN_OK && signal(SIGTERM, SIG_IGN) != SIG_ERR, "changed by the program meanwhile", "");
        unwatch();
        PROVEN_TEST_ASSERT(sigaction(SIGTERM, NULL, &a) == 0 && a.sa_handler == SIG_IGN, "is left as the program has it", "");
        signal(SIGTERM, SIG_DFL);
        PROVEN_TEST_ASSERT(watch(1) == PROVEN_OK && sigaction(SIGTERM, NULL, &a) == 0 && a.sa_handler == SIG_DFL, "a kind not asked for is not touched", "");
        unwatch();

        PROVEN_TEST_SECTION("a child, a read", "fork's child does not reach this loop; a read goes on.", "g_pid, SA_RESTART.");
        PROVEN_TEST_ASSERT(watch(2) == PROVEN_OK, "a watch", "");
        const pid_t child = fork();
        if (child == 0) { raise(SIGTERM); _exit(0); }
        int status = 0;
        PROVEN_TEST_ASSERT(child > 0 && waitpid(child, &status, 0) == child, "a child asked itself to stop", "");
        spin(30);
        PROVEN_TEST_ASSERT(g_told[2] == 0, "and this loop was told nothing", "");
        int p[2];
        PROVEN_TEST_ASSERT(pipe(p) == 0, "a pipe", "");
        const pid_t other = fork();
        if (other == 0) { usleep(50000); kill(getppid(), SIGTERM); usleep(50000); (void)!write(p[1], "x", 1); _exit(0); }
        char c = 0;
        PROVEN_TEST_ASSERT(read(p[0], &c, 1) == 1 && c == 'x', "a read the signal came into went on", "");
        PROVEN_TEST_ASSERT(waitpid(other, &status, 0) == other, "the child ends", "");
        close(p[0]); close(p[1]);
        until_told(2, 1);
        PROVEN_TEST_ASSERT(g_told[2] == 1, "and the request was told", "");
        unwatch();
#endif
        spin(20);
        proven_loop_destroy(g_loop);
    }
    PROVEN_TEST_PASS("a stop request is a call on the loop's thread, and the process is as it was.");
    return 0;
}
