#include "example.h"
#include <string.h>

/*
 * 흔한 실수 네 가지가 없는 처리기: 오래 걸리는 일은 일꾼이 하고, 요청의 기록은 스트림과 일꾼
 * 둘 다보다 오래 살고, 빌려준 본문은 `on_done` 뒤에만 해제하며, 스트림 호출이 오류를 돌려준
 * 뒤에는 아무것도 쓰지 않는다.
 *
 * 루프 하나에 요청 둘: 클라이언트는 첫째를 기다리고, 둘째는 일꾼이 아직 바쁠 때 포기한다.
 */

typedef struct { proven_loop_t *loop; proven_job_sys_t *workers; int records, done; } ex_app_t;

/* 요청 하나. 두 쪽이 쥘 수 있다: on_done까지는 서버가, 결과가 루프의 스레드로 돌아올 때까지는
 * 일꾼이. 마지막에 놓는 쪽이 해제한다. */
typedef struct { ex_app_t *app; proven_http_stream_t *stream; bool working; proven_byte_t *body; proven_size_t size; } ex_record_t;

static void let_go(ex_record_t *rec) {
    if (rec->stream || rec->working) return;
    proven_allocator_t heap = proven_heap_allocator();
    if (rec->body) heap.free_fn(heap.ctx, rec->body);
    rec->app->records--;
    heap.free_fn(heap.ctx, rec);
}

static void on_result(void *ctx) {                 /* 다시 루프의 스레드에서 */
    ex_record_t *rec = ctx;
    rec->working = false;
    if (!rec->stream || !rec->body) {              /* 실수 1: 일꾼이 바쁜 동안 on_done이 왔다 */
        if (rec->stream) (void)proven_http_stream_respond(rec->stream, 503, NULL, 0, (proven_mem_view_t){ 0 });
        else let_go(rec);
        return;
    }
    /* 실수 2와 3: 본문은 on_done까지 서버가 읽으며, on_done은 바로 이 호출 안에서 올 수도 있다.
     * 그래서 여기서 본문을 해제하지 않고, 호출 뒤에는 `rec`을 건드리지 않는다. */
    (void)proven_http_stream_respond_borrowed(rec->stream, 200, NULL, 0, (proven_mem_view_t){ rec->body, rec->size });
}

static void slow_work(void *ctx) {                 /* 일꾼의 스레드에서: `rec->body`만 보고 스트림은 보지 않는다 */
    ex_record_t *rec = ctx;
    proven_time_sleep(50);                         /* 파일, 데이터베이스 */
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
    rec->working = true;                           /* 실수 4: 기다리는 것은 처리기가 아니라 일꾼이다 */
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
    rec->stream = NULL;                            /* 여기부터 스트림은 없다 */
    let_go(rec);                                   /* 빌려준 본문은 빨라야 여기서 해제된다 */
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
        if (app.records == 2 && !aborted) { aborted = true; proven_http_event_request_abort(given_up); }   /* 이제 둘 다 일꾼에게 있다 */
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
