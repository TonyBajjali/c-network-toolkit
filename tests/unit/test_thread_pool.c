#include "check.h"
#include "thread_pool.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>

static atomic_int finished;

static void count(void *argument)
{
    (void)argument;
    atomic_fetch_add(&finished, 1);
}

/* A gate keeps a worker busy until the test opens it. */
struct gate {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    int waiting;
    int needed;
    bool open;
};

static void gate_init(struct gate *gate, int needed)
{
    pthread_mutex_init(&gate->lock, NULL);
    pthread_cond_init(&gate->changed, NULL);
    gate->waiting = 0;
    gate->needed = needed;
    gate->open = false;
}

static void gate_destroy(struct gate *gate)
{
    pthread_cond_destroy(&gate->changed);
    pthread_mutex_destroy(&gate->lock);
}

static void wait_at_gate(void *argument)
{
    struct gate *gate = argument;

    pthread_mutex_lock(&gate->lock);
    gate->waiting++;
    pthread_cond_broadcast(&gate->changed);
    while (!gate->open)
        pthread_cond_wait(&gate->changed, &gate->lock);
    pthread_mutex_unlock(&gate->lock);
}

/* Returns once the needed number of workers is held at the gate. */
static void gate_wait_full(struct gate *gate)
{
    pthread_mutex_lock(&gate->lock);
    while (gate->waiting < gate->needed)
        pthread_cond_wait(&gate->changed, &gate->lock);
    pthread_mutex_unlock(&gate->lock);
}

static void gate_open(struct gate *gate)
{
    pthread_mutex_lock(&gate->lock);
    gate->open = true;
    pthread_cond_broadcast(&gate->changed);
    pthread_mutex_unlock(&gate->lock);
}

static void test_invalid_size(void)
{
    CHECK(thread_pool_create(0, 0) == NULL);
    CHECK(thread_pool_create((size_t)-1, 0) == NULL);
    thread_pool_destroy(NULL);
}

static void test_every_job_runs_before_destroy_returns(void)
{
    thread_pool *pool = thread_pool_create(4, 0);

    atomic_store(&finished, 0);
    CHECK(pool != NULL);
    for (int i = 0; i < 5000; i++)
        CHECK(thread_pool_submit(pool, count, NULL));
    thread_pool_destroy(pool);
    CHECK(atomic_load(&finished) == 5000);
}

/* If the workers did not run in parallel, this would never return. */
static void test_workers_run_in_parallel(void)
{
    struct gate gate;
    thread_pool *pool = thread_pool_create(8, 0);

    gate_init(&gate, 8);
    for (int i = 0; i < 8; i++)
        CHECK(thread_pool_submit(pool, wait_at_gate, &gate));
    gate_wait_full(&gate);
    gate_open(&gate);
    thread_pool_destroy(pool);
    gate_destroy(&gate);
}

static void test_full_queue_refuses_jobs(void)
{
    struct gate gate;
    thread_pool *pool = thread_pool_create(1, 2);

    atomic_store(&finished, 0);
    gate_init(&gate, 1);
    CHECK(thread_pool_submit(pool, wait_at_gate, &gate));
    gate_wait_full(&gate);
    CHECK(thread_pool_submit(pool, count, NULL));
    CHECK(thread_pool_submit(pool, count, NULL));
    CHECK(!thread_pool_submit(pool, count, NULL));
    gate_open(&gate);
    thread_pool_destroy(pool);
    CHECK(atomic_load(&finished) == 2);
    gate_destroy(&gate);
}

static int order[100];
static int order_length;

static void remember(void *argument)
{
    order[order_length++] = *(int *)argument;
}

static void test_single_worker_keeps_order(void)
{
    int numbers[100];
    bool sorted = true;
    thread_pool *pool = thread_pool_create(1, 0);

    for (int i = 0; i < 100; i++) {
        numbers[i] = i;
        CHECK(thread_pool_submit(pool, remember, &numbers[i]));
    }
    thread_pool_destroy(pool);
    for (int i = 0; i < 100; i++)
        sorted = sorted && order[i] == i;
    CHECK(order_length == 100 && sorted);
}

/* Destroying a pool while its workers fall asleep must never hang. */
static void test_repeated_shutdown(void)
{
    atomic_store(&finished, 0);
    for (int i = 0; i < 500; i++) {
        thread_pool *pool = thread_pool_create(4, 0);
        thread_pool_submit(pool, count, NULL);
        thread_pool_destroy(pool);
    }
    CHECK(atomic_load(&finished) == 500);
}

int main(void)
{
    test_invalid_size();
    test_every_job_runs_before_destroy_returns();
    test_workers_run_in_parallel();
    test_full_queue_refuses_jobs();
    test_single_worker_keeps_order();
    test_repeated_shutdown();
    return check_report("thread pool");
}
