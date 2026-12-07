#ifndef SMARTTUBE_SHA256_H
#define SMARTTUBE_SHA256_H

#include <stddef.h>
#include <stdint.h>

typedef struct smarttube_sha256 {
    uint32_t state[8];
    uint64_t bit_count;
    uint8_t block[64];
    size_t block_size;
} smarttube_sha256_t;

void smarttube_sha256_init(smarttube_sha256_t *ctx);
void smarttube_sha256_update(smarttube_sha256_t *ctx, const void *data, size_t size);
void smarttube_sha256_final(smarttube_sha256_t *ctx, uint8_t digest[32]);
void smarttube_sha256_hex(const uint8_t digest[32], char out[65]);

#endif
