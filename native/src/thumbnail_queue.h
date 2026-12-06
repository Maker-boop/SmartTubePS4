#ifndef SMARTTUBE_THUMBNAIL_QUEUE_H
#define SMARTTUBE_THUMBNAIL_QUEUE_H

#include <stddef.h>

#define THUMBNAIL_QUEUE_CAPACITY 8
#define THUMBNAIL_QUEUE_ID_CAP 12
#define THUMBNAIL_QUEUE_URL_CAP 256

typedef struct {
    char video_id[THUMBNAIL_QUEUE_ID_CAP];
    char url[THUMBNAIL_QUEUE_URL_CAP];
} thumbnail_job_t;

typedef struct {
    thumbnail_job_t jobs[THUMBNAIL_QUEUE_CAPACITY];
    size_t head;
    size_t count;
} thumbnail_queue_t;

typedef enum {
    THUMBNAIL_QUEUE_OK = 0,
    THUMBNAIL_QUEUE_DUPLICATE = 1,
    THUMBNAIL_QUEUE_FULL = -1,
    THUMBNAIL_QUEUE_INVALID = -2
} thumbnail_queue_result_t;

/* Fixed-size, allocation-free queue. Caller provides synchronization if used
 * across threads. Only allowlisted HTTPS YouTube image URLs are accepted.
 */
void thumbnail_queue_init(thumbnail_queue_t *queue);
thumbnail_queue_result_t thumbnail_queue_push(thumbnail_queue_t *queue,
                                                const char *video_id,
                                                const char *url);
int thumbnail_queue_pop(thumbnail_queue_t *queue, thumbnail_job_t *out);
size_t thumbnail_queue_count(const thumbnail_queue_t *queue);

#endif
