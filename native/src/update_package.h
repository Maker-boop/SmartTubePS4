#ifndef SMARTTUBE_UPDATE_PACKAGE_H
#define SMARTTUBE_UPDATE_PACKAGE_H

#include <stddef.h>
#include <stdint.h>

typedef int (*st_update_stream_read_fn)(void *context, uint8_t *buffer,
                                        size_t capacity, size_t *read_size);

/* Reads exactly expected_size bytes, rejects trailing bytes, and verifies the
   lowercase 64-character SHA-256 hex digest. Returns 1 on success, 0 on a
   size/digest mismatch, and -1 on reader or argument error. */
int st_update_verify_stream(st_update_stream_read_fn read_fn, void *context,
                            uint64_t expected_size,
                            const char expected_sha256[65]);

#endif
