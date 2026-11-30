#include "example.h"
#include <string.h>

/*
 * A handler without the four common mistakes: work that takes time is done by a worker, the
 * record of a request outlives both the stream and the worker, a lent body is freed in
 * `on_done` and nowhere else, and nothing is used after a stream call has returned an error.
 *
 * Two requests on one loop: the client waits for the first and gives up on the second while
 * its worker is still busy.
 */

typedef struct { proven_loop_t *loop; proven_job_sys_t *workers; int records, done; } ex_app_t;

/* One request. Two sides may hold it: the server, until on_done, and a worker, until its
 * result is back on the loop's thread. Whoever lets go last frees it. */
typedef struct { ex_app_t *app; proven_http_stream_t *stream; bool working; proven_byte_t *body; proven_size_t size; } ex_record_t;

static void let_go(ex_record_t *rec) {
    if (rec->stream || rec->working) return;
    proven_allocator_t heap = proven_heap_allocator();
    if (rec->body) heap.free_fn(heap.ctx, rec->body);
    rec->app->records--;
    heap.free_fn(heap.ctx, rec);
}

static void on_result(void *ctx) {                 /* on the loop's thread again */
    ex_record_t *rec = ctx;
    rec->working = false;
    if (!rec->stream || !rec->body) {              /* mistake 1: on_done came while the worker was busy */
        if (rec->stream) (void)proven_http_stream_respond(rec->stream, 503, NULL, 0, (proven_mem_view_t){ 0 });
        else let_go(rec);
        return;
    }
    /* Mistakes 2 and 3: the body is the server's to read until on_done, which may come inside
     * this very call. So the body is not freed here, and `rec` is not touched after the call. */
    (void)proven_http_stream_respond_borrowed(rec->stream, 200, NULL, 0, (proven_mem_view_t){ rec->body, rec->size });
}

static void slow_work(void *ctx) {                 /* on a worker's thread: it sees `rec->body`, never the stream */
    ex_record_t *rec = ctx;
    proven_time_sleep(50);                         /* a file, a database */
    proven_allocator_t heap = proven_heap_allocator();
    proven_result_mem_mut_t m = heap.alloc_fn(heap.ctx, 100000, 1);
    if (m.err == PROVEN_OK) {
        rec->body = m.value.ptr;
        rec->size = 100000;
        memset(rec->body, 'x', rec->size);
    }
    (void)proven_loop_post(rec->app->loop, on_result, rec);
}

static void on_request(void *ctx, proven_http_stream_t *stream, const proven_http_request_t *head) {
    (void)head;
    ex_app_t *app = ctx;
    proven_allocator_t heap = proven_heap_allocator();
    proven_result_mem_mut_t m = heap.alloc_fn(heap.ctx, sizeof(ex_record_t), alignof(ex_record_t));
    if (m.err != PROVEN_OK) { (void)proven_http_stream_respond(stream, 503, NULL, 0, (proven_mem_view_t){ 0 }); return; }
    ex_record_t *rec = (ex_record_t *)(void *)m.value.ptr;
    *rec = (ex_record_t){ .app = app, .stream = stream };
    app->records++;
    proven_http_stream_set_user(stream, rec);
    rec->working = true;                           /* mistake 4: the handler does not wait, a worker does */
    if (!proven_job_submit(app->workers, slow_work, rec)) {
        rec->working = false;
        (void)proven_http_stream_respond(stream, 503, NULL, 0, (proven_mem_view_t){ 0 });
    }
}

static void on_done(void *ctx, proven_http_stream_t *stream, proven_err_t why) {
    (void)why;
    ex_app_t *app = ctx;
    ex_record_t *rec = proven_http_stream_user(stream);
    app->done++;
    if (!rec) return;
    rec->stream = NULL;                            /* from here on there is no stream */
    let_go(rec);                                   /* and here, at the earliest, the lent body is freed */
}

typedef struct { proven_size_t got; bool done; proven_err_t why; } ex_seen_t;
static void cl_body(void *ctx, proven_http_event_request_t *r, proven_mem_view_t piece, bool last) { (void)r; (void)last; ((ex_seen_t *)ctx)->got += piece.size; }
static void cl_done(void *ctx, proven_http_event_request_t *r, proven_err_t why) { (void)r; ((ex_seen_t *)ctx)->done = true; ((ex_seen_t *)ctx)->why = why; }

int main(void) {
    proven_allocator_t heap = proven_heap_allocator();
    ex_app_t app = { 0 };
    EXAMPLE_REQUIRE(proven_loop_create(heap, &app.loop) == PROVEN_OK && proven_job_system_init(heap, 1, 8, &app.workers) == PROVEN_OK, "a loop and a worker");
    proven_http_event_server_config_t server_config = { .on = { .on_request = on_request, .on_done = on_done }, .ctx = &app, .http2 = true };
    proven_http_event_server_t *server = NULL;
    proven_net_addr_t at;
    EXAMPLE_REQUIRE(proven_http_event_server_create(app.loop, &server_config, &server) == PROVEN_OK &&
                    proven_http_event_server_listen(server, proven_net_addr_loopback(PROVEN_NET_FAMILY_IPV4, 0), &at) == PROVEN_OK, "a server");
    proven_http_event_client_config_t client_config = { .alloc = heap, .http2_cleartext = true };
    proven_http_event_client_t *client = NULL;
    EXAMPLE_REQUIRE(proven_http_event_client_create(app.loop, &client_config, &client) == PROVEN_OK, "a client");

    ex_seen_t first = { 0 }, second = { 0 };
    proven_http_event_request_t *given_up = NULL;
    proven_http_event_request_options_t request = { .url = PROVEN_LIT("http://localhost/"), .address = &at, .on = { .on_body = cl_body, .on_done = cl_done }, .ctx = &first };
    EXAMPLE_REQUIRE(proven_http_event_client_start(client, &request, NULL) == PROVEN_OK, "the first request");
    request.ctx = &second;
    EXAMPLE_REQUIRE(proven_http_event_client_start(client, &request, &given_up) == PROVEN_OK, "the second");

    const proven_net_deadline_t until = proven_net_deadline_in(10000);
    bool aborted = false;
    while ((app.done < 2 || app.records > 0 || !first.done) && proven_time_monotonic_now() < until) {
        EXAMPLE_REQUIRE(proven_loop_poll(app.loop, proven_net_deadline_in(10)) == PROVEN_OK, "a round of the loop");
        if (app.records == 2 && !aborted) { aborted = true; proven_http_event_request_abort(given_up); }   /* both are with the worker now */
    }
    EXAMPLE_REQUIRE(first.done && first.why == PROVEN_OK && first.got == 100000, "the first has its answer, from a body that was lent");
    EXAMPLE_REQUIRE(aborted && second.done && second.got == 0, "the second was given up while its worker was busy");
    EXAMPLE_REQUIRE(app.done == 2 && app.records == 0, "and both records are freed, each once, by whoever let go last");

    proven_http_event_client_destroy(client);
    proven_http_event_server_destroy(server);
    proven_job_system_close(app.workers);
    proven_job_system_destroy(app.workers);
    proven_loop_destroy(app.loop);
    return EXAMPLE_OK();
}
