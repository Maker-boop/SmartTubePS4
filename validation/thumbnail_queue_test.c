#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "thumbnail_queue.h"

int main(void)
{
    thumbnail_queue_t queue;
    thumbnail_job_t job;
    char id[12];

    thumbnail_queue_init(&queue);
    assert(thumbnail_queue_count(&queue) == 0);
    assert(thumbnail_queue_push(&queue, "dQw4w9WgXcQ",
        "https://i.ytimg.com/vi/dQw4w9WgXcQ/hqdefault.jpg") == THUMBNAIL_QUEUE_OK);
    assert(thumbnail_queue_push(&queue, "dQw4w9WgXcQ",
        "https://i.ytimg.com/vi/dQw4w9WgXcQ/mqdefault.jpg") == THUMBNAIL_QUEUE_DUPLICATE);
    assert(thumbnail_queue_count(&queue) == 1);

    assert(thumbnail_queue_push(&queue, "bad id",
        "https://i.ytimg.com/vi/abc/hqdefault.jpg") == THUMBNAIL_QUEUE_INVALID);
    assert(thumbnail_queue_push(&queue, "abcdefghijk",
        "http://i.ytimg.com/vi/abcdefghijk/hqdefault.jpg") == THUMBNAIL_QUEUE_INVALID);
    assert(thumbnail_queue_push(&queue, "abcdefghijk",
        "https://attacker.example/thumb.jpg") == THUMBNAIL_QUEUE_INVALID);

    assert(thumbnail_queue_pop(&queue, &job) == 1);
    assert(strcmp(job.video_id, "dQw4w9WgXcQ") == 0);
    assert(strcmp(job.url, "https://i.ytimg.com/vi/dQw4w9WgXcQ/hqdefault.jpg") == 0);
    assert(thumbnail_queue_pop(&queue, &job) == 0);

    for (int i = 0; i < THUMBNAIL_QUEUE_CAPACITY; ++i) {
        snprintf(id, sizeof(id), "abcdefghij%c", "01234567"[i]);
        assert(thumbnail_queue_push(&queue, id,
            "https://i.ytimg.com/vi/abcdefghijk/hqdefault.jpg") == THUMBNAIL_QUEUE_OK);
    }
    assert(thumbnail_queue_count(&queue) == THUMBNAIL_QUEUE_CAPACITY);
    assert(thumbnail_queue_push(&queue, "zzzzzzzzzzz",
        "https://i.ytimg.com/vi/zzzzzzzzzzz/hqdefault.jpg") == THUMBNAIL_QUEUE_FULL);

    for (int i = 0; i < THUMBNAIL_QUEUE_CAPACITY; ++i)
        assert(thumbnail_queue_pop(&queue, &job) == 1);
    assert(thumbnail_queue_count(&queue) == 0);
    assert(thumbnail_queue_pop(&queue, &job) == 0);

    puts("thumbnail queue tests passed");
    return 0;
}
