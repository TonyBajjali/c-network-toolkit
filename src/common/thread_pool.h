/* A fixed group of worker threads that share one first-in, first-out queue. */
#ifndef THREAD_POOL_H
#define THREAD_POOL_H

#include <stdbool.h>
#include <stddef.h>

typedef struct thread_pool thread_pool;
typedef void (*thread_pool_job)(void *argument);

/* queue_limit is the number of jobs that may wait; 0 means no limit.
 * Returns NULL when a thread or memory cannot be obtained. */
thread_pool *thread_pool_create(size_t workers, size_t queue_limit);

/* Adds a job. Returns false when the queue is full or memory ran out; the
 * caller then still owns the argument. */
bool thread_pool_submit(thread_pool *pool, thread_pool_job run, void *argument);

/* Finishes every accepted job, joins the workers and frees the pool.
 * No other thread may use the pool once this has been called. */
void thread_pool_destroy(thread_pool *pool);

#endif
