#include "thumbnail_queue.h"

#include <stdio.h>
#include <string.h>

#include "innertube.h"

static int valid_video_id(const char *id)
{
    size_t i;
    if (!id || strlen(id) != 11) return 0;
    for (i = 0; i < 11; ++i) {
        unsigned char c = (unsigned char)id[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return 0;
    }
    return 1;
}

void thumbnail_queue_init(thumbnail_queue_t *queue)
{
    if (queue) memset(queue, 0, sizeof(*queue));
}

thumbnail_queue_result_t thumbnail_queue_push(thumbnail_queue_t *queue,
                                                const char *video_id,
                                                const char *url)
{
    size_t i, tail;

    if (!queue || !valid_video_id(video_id) ||
        !innertube_thumbnail_url_is_allowed(url))
        return THUMBNAIL_QUEUE_INVALID;

    /* Avoid wasting a worker slot on a duplicate that is already pending. */
    for (i = 0; i < queue->count; ++i) {
        size_t slot = (queue->head + i) % THUMBNAIL_QUEUE_CAPACITY;
        if (strcmp(queue->jobs[slot].video_id, video_id) == 0)
            return THUMBNAIL_QUEUE_DUPLICATE;
    }
    if (queue->count == THUMBNAIL_QUEUE_CAPACITY)
        return THUMBNAIL_QUEUE_FULL;

    tail = (queue->head + queue->count) % THUMBNAIL_QUEUE_CAPACITY;
    memcpy(queue->jobs[tail].video_id, video_id, 12);
    snprintf(queue->jobs[tail].url, sizeof(queue->jobs[tail].url), "%s", url);
    ++queue->count;
    return THUMBNAIL_QUEUE_OK;
}

int thumbnail_queue_pop(thumbnail_queue_t *queue, thumbnail_job_t *out)
{
    if (!queue || !out || queue->count == 0) return 0;
    *out = queue->jobs[queue->head];
    memset(&queue->jobs[queue->head], 0, sizeof(queue->jobs[queue->head]));
    queue->head = (queue->head + 1) % THUMBNAIL_QUEUE_CAPACITY;
    --queue->count;
    return 1;
}

size_t thumbnail_queue_count(const thumbnail_queue_t *queue)
{
    return queue ? queue->count : 0;
}
