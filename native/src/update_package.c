#include "update_package.h"
#include "sha256.h"

#include <string.h>

static int valid_digest(const char *digest) {
    size_t i;
    if (!digest || strlen(digest) != 64) return 0;
    for (i = 0; i < 64; ++i) {
        char c = digest[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
    }
    return 1;
}

int st_update_verify_stream(st_update_stream_read_fn read_fn, void *context,
                            uint64_t expected_size,
                            const char expected_sha256[65]) {
    smarttube_sha256_t hash;
    uint8_t buffer[4096], digest[32], extra;
    char hex[65];
    uint64_t total = 0;
    if (!read_fn || expected_size == 0 || !valid_digest(expected_sha256))
        return -1;
    smarttube_sha256_init(&hash);
    while (total < expected_size) {
        size_t got = 0;
        size_t remaining = expected_size - total > sizeof(buffer)
                         ? sizeof(buffer) : (size_t)(expected_size - total);
        if (read_fn(context, buffer, remaining, &got) != 0) return -1;
        if (got == 0 || got > remaining) return 0;
        smarttube_sha256_update(&hash, buffer, got);
        total += (uint64_t)got;
    }
    {
        size_t got = 0;
        if (read_fn(context, &extra, 1, &got) != 0) return -1;
        if (got != 0) return 0;
    }
    smarttube_sha256_final(&hash, digest);
    smarttube_sha256_hex(digest, hex);
    return strcmp(hex, expected_sha256) == 0 ? 1 : 0;
}
