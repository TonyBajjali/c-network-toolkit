#include "thread_pool.h"

#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>

struct queued_job {
    thread_pool_job run;
    void *argument;
    struct queued_job *next;
};

struct thread_pool {
    pthread_mutex_t lock; /* protects every field below except threads */
    pthread_cond_t work_available;
    struct queued_job *head;
    struct queued_job *tail;
    size_t queued;
    size_t queue_limit;
    bool stopping;

    size_t worker_count;
    pthread_t threads[];
};

static struct queued_job *take_job(thread_pool *pool)
{
    struct queued_job *job;

    pthread_mutex_lock(&pool->lock);
    while (pool->head == NULL && !pool->stopping)
        pthread_cond_wait(&pool->work_available, &pool->lock);

    job = pool->head; /* NULL only when stopping with an empty queue */
    if (job != NULL) {
        pool->head = job->next;
        if (pool->head == NULL)
            pool->tail = NULL;
        pool->queued--;
    }
    pthread_mutex_unlock(&pool->lock);
    return job;
}

static void *work(void *argument)
{
    thread_pool *pool = argument;
    struct queued_job *job;

    while ((job = take_job(pool)) != NULL) {
        job->run(job->argument);
        free(job);
    }
    return NULL;
}

thread_pool *thread_pool_create(size_t workers, size_t queue_limit)
{
    if (workers == 0 ||
        workers > (SIZE_MAX - sizeof(thread_pool)) / sizeof(pthread_t))
        return NULL;

    thread_pool *pool = calloc(1, sizeof *pool + workers * sizeof(pthread_t));
    if (pool == NULL)
        return NULL;
    pool->queue_limit = queue_limit;

    if (pthread_mutex_init(&pool->lock, NULL) != 0) {
        free(pool);
        return NULL;
    }
    if (pthread_cond_init(&pool->work_available, NULL) != 0) {
        pthread_mutex_destroy(&pool->lock);
        free(pool);
        return NULL;
    }

    for (; pool->worker_count < workers; pool->worker_count++) {
        if (pthread_create(&pool->threads[pool->worker_count], NULL, work,
                           pool) != 0) {
            thread_pool_destroy(pool);
            return NULL;
        }
    }
    return pool;
}

bool thread_pool_submit(thread_pool *pool, thread_pool_job run, void *argument)
{
    struct queued_job *job = malloc(sizeof *job);

    if (job == NULL)
        return false;
    job->run = run;
    job->argument = argument;
    job->next = NULL;

    pthread_mutex_lock(&pool->lock);
    if (pool->queue_limit != 0 && pool->queued >= pool->queue_limit) {
        pthread_mutex_unlock(&pool->lock);
        free(job);
        return false;
    }
    if (pool->tail == NULL)
        pool->head = job;
    else
        pool->tail->next = job;
    pool->tail = job;
    pool->queued++;
    pthread_cond_signal(&pool->work_available);
    pthread_mutex_unlock(&pool->lock);
    return true;
}

void thread_pool_destroy(thread_pool *pool)
{
    if (pool == NULL)
        return;

    /* The flag changes under the same lock the workers use while checking the
     * queue, so no worker can miss the wake-up and sleep forever. */
    pthread_mutex_lock(&pool->lock);
    pool->stopping = true;
    pthread_cond_broadcast(&pool->work_available);
    pthread_mutex_unlock(&pool->lock);

    for (size_t i = 0; i < pool->worker_count; i++)
        pthread_join(pool->threads[i], NULL);

    pthread_cond_destroy(&pool->work_available);
    pthread_mutex_destroy(&pool->lock);
    free(pool);
}
