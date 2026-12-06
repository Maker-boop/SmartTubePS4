#include "thumbnail_worker.h"

#include <orbis/libkernel.h>
#include <stdlib.h>
#include <string.h>

#include "ps4_http_transport.h"
#include "thumbnail_decode.h"
#include "thumbnail_queue.h"

#define THUMBNAIL_ENCODED_CAP (512u * 1024u)

static thumbnail_queue_t g_queue;
static OrbisPthread g_thread;
static OrbisPthreadMutex g_mutex;
static OrbisPthreadCond g_cond;
static int g_initialized;
static int g_running;
static int g_stop;
static unsigned g_generation;
static int g_result_ready;
static unsigned g_result_generation;
static thumbnail_image_t g_result;

static void release_result(void)
{
    if (g_result.pixels) smarttube_thumbnail_free(g_result.pixels);
    memset(&g_result, 0, sizeof(g_result));
    g_result_ready = 0;
}

static void *thumbnail_worker_main(void *unused)
{
    (void)unused;
    for (;;) {
        thumbnail_job_t job;
        unsigned generation;
        uint8_t *encoded;
        size_t encoded_size = 0;
        uint8_t *pixels = NULL;
        int width = 0, height = 0;
        int rc;

        (void)scePthreadMutexLock(&g_mutex);
        while (!g_stop && thumbnail_queue_count(&g_queue) == 0)
            (void)scePthreadCondWait(&g_cond, &g_mutex);
        if (g_stop) {
            (void)scePthreadMutexUnlock(&g_mutex);
            break;
        }
        if (!thumbnail_queue_pop(&g_queue, &job)) {
            (void)scePthreadMutexUnlock(&g_mutex);
            continue;
        }
        generation = g_generation;
        (void)scePthreadMutexUnlock(&g_mutex);

        encoded = (uint8_t *)malloc(THUMBNAIL_ENCODED_CAP);
        if (!encoded) continue;
        rc = smarttube_thumbnail_http_get(job.url, encoded,
                                          THUMBNAIL_ENCODED_CAP, &encoded_size);
        if (rc == 0)
            (void)smarttube_thumbnail_decode_jpeg(encoded, encoded_size,
                                                  &pixels, &width, &height);
        free(encoded);
        if (!pixels) continue;

        (void)scePthreadMutexLock(&g_mutex);
        /* A feed/search change invalidates any in-flight thumbnail. */
        while (g_result_ready && !g_stop && generation == g_generation)
            (void)scePthreadCondWait(&g_cond, &g_mutex);
        if (g_stop || generation != g_generation) {
            (void)scePthreadMutexUnlock(&g_mutex);
            smarttube_thumbnail_free(pixels);
            continue;
        }
        memcpy(g_result.video_id, job.video_id, sizeof(g_result.video_id));
        g_result.pixels = pixels;
        g_result.width = width;
        g_result.height = height;
        g_result_generation = generation;
        g_result_ready = 1;
        (void)scePthreadCondBroadcast(&g_cond);
        (void)scePthreadMutexUnlock(&g_mutex);
    }
    return NULL;
}

int thumbnail_worker_init(void)
{
    int rc;
    if (g_initialized) return 0;
    thumbnail_queue_init(&g_queue);
    memset(&g_result, 0, sizeof(g_result));
    g_stop = 0;
    g_generation = 1;
    rc = scePthreadMutexInit(&g_mutex, NULL, "st_thumb_mutex");
    if (rc != 0) return -1;
    rc = scePthreadCondInit(&g_cond, NULL, "st_thumb_cond");
    if (rc != 0) {
        (void)scePthreadMutexDestroy(&g_mutex);
        return -2;
    }
    rc = scePthreadCreate(&g_thread, NULL, thumbnail_worker_main, NULL,
                          "st_thumb_worker");
    if (rc != 0) {
        (void)scePthreadCondDestroy(&g_cond);
        (void)scePthreadMutexDestroy(&g_mutex);
        return -3;
    }
    g_running = 1;
    g_initialized = 1;
    return 0;
}

void thumbnail_worker_begin_generation(void)
{
    if (!g_initialized) return;
    (void)scePthreadMutexLock(&g_mutex);
    ++g_generation;
    thumbnail_queue_init(&g_queue);
    release_result();
    (void)scePthreadCondBroadcast(&g_cond);
    (void)scePthreadMutexUnlock(&g_mutex);
}

int thumbnail_worker_submit(const char *video_id, const char *url)
{
    thumbnail_queue_result_t rc;
    if (!g_initialized || !video_id || !url) return -1;
    (void)scePthreadMutexLock(&g_mutex);
    rc = thumbnail_queue_push(&g_queue, video_id, url);
    if (rc == THUMBNAIL_QUEUE_OK) (void)scePthreadCondSignal(&g_cond);
    (void)scePthreadMutexUnlock(&g_mutex);
    return rc == THUMBNAIL_QUEUE_OK || rc == THUMBNAIL_QUEUE_DUPLICATE ? 0 : -1;
}

int thumbnail_worker_poll(thumbnail_image_t *out)
{
    int ready = 0;
    if (!g_initialized || !out) return 0;
    memset(out, 0, sizeof(*out));
    (void)scePthreadMutexLock(&g_mutex);
    if (g_result_ready && g_result_generation == g_generation) {
        *out = g_result;
        memset(&g_result, 0, sizeof(g_result));
        g_result_ready = 0;
        ready = 1;
        (void)scePthreadCondBroadcast(&g_cond);
    }
    (void)scePthreadMutexUnlock(&g_mutex);
    return ready;
}

void thumbnail_worker_shutdown(void)
{
    if (!g_initialized) return;
    (void)scePthreadMutexLock(&g_mutex);
    g_stop = 1;
    (void)scePthreadCondBroadcast(&g_cond);
    (void)scePthreadMutexUnlock(&g_mutex);
    if (g_running) (void)scePthreadJoin(g_thread, NULL);
    (void)scePthreadMutexLock(&g_mutex);
    release_result();
    (void)scePthreadMutexUnlock(&g_mutex);
    (void)scePthreadCondDestroy(&g_cond);
    (void)scePthreadMutexDestroy(&g_mutex);
    g_initialized = 0;
    g_running = 0;
}
