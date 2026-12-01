#include "example.h"

/*
 * A server that ends when it is asked to: Ctrl-C begins its graceful end.
 */

typedef struct { proven_loop_t *loop; proven_http_event_server_t *server; proven_stop_watch_t *watch; bool over; } ex_app_t;

static void on_request(void *ctx, proven_http_stream_t *stream, const proven_http_request_t *head) {
    (void)ctx; (void)head;
    (void)proven_http_stream_respond(stream, 200, NULL, 0, proven_mem_view_from_u8(PROVEN_LIT("ok")));
}

static void on_drained(void *ctx, proven_err_t why) {
    (void)why;
    ((ex_app_t *)ctx)->over = true;                /* in a program: proven_loop_stop */
}

static void on_stop(void *ctx, proven_stop_kind_t kind) {
    ex_app_t *app = ctx;
    (void)kind;
    /* The second Ctrl-C then does what it always did: ends the process. */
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

    on_stop(&app, PROVEN_STOP_INTERRUPT);          /* what Ctrl-C does, without pressing it */

    const proven_net_deadline_t until = proven_net_deadline_in(10000);
    while (!app.over && proven_time_monotonic_now() < until) EXAMPLE_REQUIRE(proven_loop_poll(app.loop, proven_net_deadline_in(10)) == PROVEN_OK, "a round");
    EXAMPLE_REQUIRE(app.over, "the server has ended, its requests answered");
    proven_http_event_server_destroy(app.server);
    proven_loop_destroy(app.loop);
    return EXAMPLE_OK();
}
