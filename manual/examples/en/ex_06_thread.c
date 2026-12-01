#include "example.h"

/*
 * A bounded queue between two threads: a mutex, two conditions, a join, once and a deadline.
 */

enum { ROOM = 4, ITEMS = 100 };

typedef struct {
    proven_mutex_t lock;              /* guards everything below it */
    proven_cond_t not_full, not_empty;
    int items[ROOM], head, count;
    bool closed;
} ex_queue_t;

static void produce(void *ctx) {
    ex_queue_t *q = ctx;
    for (int i = 1; i <= ITEMS; i++) {
        proven_mutex_lock(&q->lock);
        while (q->count == ROOM) proven_cond_wait(&q->not_full, &q->lock);      /* a loop: a wake may come with nothing changed */
        q->items[(q->head + q->count++) % ROOM] = i;
        proven_cond_signal(&q->not_empty);
        proven_mutex_unlock(&q->lock);
    }
    proven_mutex_lock(&q->lock);
    q->closed = true;
    proven_cond_broadcast(&q->not_empty);
    proven_mutex_unlock(&q->lock);
}

static proven_once_t g_once;
static int g_limit;
static void read_limit(void *ctx) { *(int *)ctx = 5050; }       /* a setting every thread needs */

int main(void) {
    static ex_queue_t q;
    EXAMPLE_REQUIRE(proven_mutex_init(&q.lock) == PROVEN_OK && proven_cond_init(&q.not_full) == PROVEN_OK && proven_cond_init(&q.not_empty) == PROVEN_OK, "a lock and two conditions");
    proven_thread_t producer = { 0 };
    const proven_thread_options_t options = { .name = "producer" };
    EXAMPLE_REQUIRE(proven_thread_create(&producer, &options, produce, &q) == PROVEN_OK, "a thread");

    int sum = 0;
    for (;;) {
        proven_mutex_lock(&q.lock);
        while (q.count == 0 && !q.closed) proven_cond_wait(&q.not_empty, &q.lock);
        if (q.count == 0) { proven_mutex_unlock(&q.lock); break; }
        sum += q.items[q.head];
        q.head = (q.head + 1) % ROOM;
        q.count--;
        proven_cond_signal(&q.not_full);
        proven_mutex_unlock(&q.lock);
    }
    EXAMPLE_REQUIRE(proven_thread_join(&producer) == PROVEN_OK, "every thread is joined");

    /* Once, whoever comes first. */
    proven_once(&g_once, read_limit, &g_limit);
    proven_once(&g_once, read_limit, &g_limit);
    EXAMPLE_REQUIRE(sum == g_limit, "each item was taken once");

    /* A deadline: the thing waited for never comes. */
    proven_mutex_lock(&q.lock);
    const proven_time_t due = proven_time_monotonic_now() + 5 * (proven_time_t)1000000;
    while (proven_cond_wait_until(&q.not_empty, &q.lock, due)) { }
    EXAMPLE_REQUIRE(proven_time_monotonic_now() >= due, "not before its time");
    proven_mutex_unlock(&q.lock);
    EXAMPLE_REQUIRE(proven_mutex_try_lock(&q.lock), "nobody has it");
    proven_mutex_unlock(&q.lock);
    proven_thread_yield();
    EXAMPLE_REQUIRE(proven_thread_hardware_count() >= 1, "at least one processor");

    proven_cond_destroy(&q.not_empty);
    proven_cond_destroy(&q.not_full);
    proven_mutex_destroy(&q.lock);
    return EXAMPLE_OK();
}
