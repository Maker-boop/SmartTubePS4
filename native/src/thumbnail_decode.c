#include "thumbnail_decode.h"

#include <limits.h>
#include <stdlib.h>
#include "boot_log.h"

/* Enforce the dimension ceiling inside stb_image before it allocates the
 * decoded image. The post-decode checks below remain as defense in depth. */
#define STBI_MAX_DIMENSIONS 640
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#define THUMBNAIL_MAX_ENCODED (512u * 1024u)
#define THUMBNAIL_MAX_WIDTH 640
#define THUMBNAIL_MAX_HEIGHT 360

int smarttube_thumbnail_decode_jpeg(const uint8_t *encoded, size_t encoded_size,
                                    uint8_t **pixels, int *width, int *height)
{
    int w = 0, h = 0, channels = 0;
    unsigned char *decoded;

    if (pixels) *pixels = NULL;
    if (width) *width = 0;
    if (height) *height = 0;
    if (!encoded || encoded_size == 0 || encoded_size > THUMBNAIL_MAX_ENCODED ||
        encoded_size > (size_t)INT_MAX || !pixels || !width || !height)
        return -1;

    smarttube_boot_log("[IMAGE] stb_image decode begin bytes=%u",(unsigned)encoded_size);
    decoded = stbi_load_from_memory(encoded, (int)encoded_size,
                                    &w, &h, &channels, 4);
    if (!decoded) {
        smarttube_boot_log("[IMAGE] stb_image decode failed");
        return -2;
    }
    smarttube_boot_log("[IMAGE] stb_image decode produced %dx%d channels=%d",w,h,channels);

    if (w <= 0 || h <= 0 || w > THUMBNAIL_MAX_WIDTH ||
        h > THUMBNAIL_MAX_HEIGHT || (size_t)w > SIZE_MAX / 4u / (size_t)h) {
        stbi_image_free(decoded);
        return -3;
    }

    *pixels = decoded;
    *width = w;
    *height = h;
    return 0;
}

void smarttube_thumbnail_free(uint8_t *pixels)
{
    if (pixels) stbi_image_free(pixels);
}
