#ifndef SMARTTUBE_THUMBNAIL_DECODE_H
#define SMARTTUBE_THUMBNAIL_DECODE_H

#include <stddef.h>
#include <stdint.h>

/* Decode a bounded JPEG thumbnail into caller-owned RGBA pixels.
 * Returns 0 on success. The caller must release pixels with
 * smarttube_thumbnail_free(). Dimensions are capped at 640x360.
 */
int smarttube_thumbnail_decode_jpeg(const uint8_t *encoded, size_t encoded_size,
                                    uint8_t **pixels, int *width, int *height);
void smarttube_thumbnail_free(uint8_t *pixels);

#endif
