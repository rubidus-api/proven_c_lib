#include "example.h"

/*
 * 그만두라는 요청에 끝나는 서버: Ctrl-C가 깔끔한 종료를 시작한다.
 */

typedef struct { proven_loop_t *loop; proven_http_event_server_t *server; proven_stop_watch_t *watch; bool over; } ex_app_t;

static void on_request(void *ctx, proven_http_stream_t *stream, const proven_http_request_t *head) {
    (void)ctx; (void)head;
    (void)proven_http_stream_respond(stream, 200, NULL, 0, proven_mem_view_from_u8(PROVEN_LIT("ok")));
}

static void on_drained(void *ctx, proven_err_t why) {
    (void)why;
    ((ex_app_t *)ctx)->over = true;                /* 실제 프로그램에서는: proven_loop_stop */
}

static void on_stop(void *ctx, proven_stop_kind_t kind) {
    ex_app_t *app = ctx;
    (void)kind;
    /* 그러면 두 번째 Ctrl-C는 늘 하던 일을 한다: 프로세스를 끝낸다. */
    proven_stop_watch_destroy(app->watch);
    app->watch = NULL;
    (void)proven_http_event_server_shutdown(app->server, 5000, on_drained, app);
}

int main(void) {
    proven_allocator_t heap = proven_heap_allocator();
    ex_app_t app = { 0 };
    EXAMPLE_REQUIRE(proven_loop_create(heap, &app.loop) == PROVEN_OK, "a loop");
    proven_http_event_server_config_t config = { .on = { .on_request = on_request }, .ctx = &app };
    EXAMPLE_REQUIRE(proven_http_event_server_create(app.loop, &config, &app.server) == PROVEN_OK &&
                    proven_http_event_server_listen(app.server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), NULL) == PROVEN_OK, "a server");
    EXAMPLE_REQUIRE(proven_stop_watch_create(app.loop, PROVEN_STOP_INTERRUPT | PROVEN_STOP_TERMINATE, on_stop, &app, &app.watch) == PROVEN_OK, "asked to be told");

    on_stop(&app, PROVEN_STOP_INTERRUPT);          /* 누르지 않고, Ctrl-C가 하는 일 */

    const proven_net_deadline_t until = proven_net_deadline_in(10000);
    while (!app.over && proven_time_monotonic_now() < until) EXAMPLE_REQUIRE(proven_loop_poll(app.loop, proven_net_deadline_in(10)) == PROVEN_OK, "a round");
    EXAMPLE_REQUIRE(app.over, "the server has ended, its requests answered");
    proven_http_event_server_destroy(app.server);
    proven_loop_destroy(app.loop);
    return EXAMPLE_OK();
}
