#ifndef SMARTTUBE_THUMBNAIL_WORKER_H
#define SMARTTUBE_THUMBNAIL_WORKER_H

#include <stdint.h>

typedef struct {
    char video_id[12];
    uint8_t *pixels;
    int width;
    int height;
} thumbnail_image_t;

/* Starts one background worker. Requires the feed transport to have
 * initialized the PS4 HTTP subsystem before jobs are submitted. */
int thumbnail_worker_init(void);
void thumbnail_worker_begin_generation(void);
int thumbnail_worker_submit(const char *video_id, const char *url);
/* Transfers ownership of one decoded image to the caller; returns 1 if ready. */
int thumbnail_worker_poll(thumbnail_image_t *out);
void thumbnail_worker_shutdown(void);

#endif
