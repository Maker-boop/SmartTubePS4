#ifndef SMARTTUBE_UPDATE_PACKAGE_H
#define SMARTTUBE_UPDATE_PACKAGE_H

#include <stddef.h>
#include <stdint.h>

typedef int (*st_update_stream_read_fn)(void *context, uint8_t *buffer,
                                        size_t capacity, size_t *read_size);
typedef int (*st_update_sink_write_fn)(void *context, const uint8_t *buffer,
                                       size_t size);
typedef int (*st_update_sink_finish_fn)(void *context);
typedef void (*st_update_sink_abort_fn)(void *context);
typedef void (*st_update_progress_fn)(void *context, uint64_t received,
                                      uint64_t expected);

typedef struct st_update_sink {
    st_update_sink_write_fn write;
    st_update_sink_finish_fn commit;
    st_update_sink_abort_fn abort;
    void *context;
} st_update_sink_t;

/* Streams exactly expected_size bytes to a temporary sink, hashes while
   streaming, rejects short/extra data, and commits only after digest success.
   Any failure calls abort when supplied. Returns 1 on committed success,
   0 on size/digest mismatch, and -1 on I/O or argument failure. */
int st_update_download_verified(st_update_stream_read_fn read_fn,
                                void *read_context,
                                const st_update_sink_t *sink,
                                uint64_t expected_size,
                                const char expected_sha256[65],
                                st_update_progress_fn progress_fn,
                                void *progress_context);

#endif
