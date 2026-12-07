#include "update_package.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct memory_stream {
    const unsigned char *data;
    size_t size;
    size_t offset;
} memory_stream_t;

static int memory_read(void *context, unsigned char *buffer,
                       size_t capacity, size_t *read_size) {
    memory_stream_t *s = (memory_stream_t *)context;
    size_t n = s->size - s->offset;
    if (n > capacity) n = capacity;
    if (n) memcpy(buffer, s->data + s->offset, n);
    s->offset += n;
    *read_size = n;
    return 0;
}

int main(void) {
    static const unsigned char abc[] = "abc";
    static const char abc_sha[] =
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    memory_stream_t s = {abc, 3, 0};
    assert(st_update_verify_stream(memory_read, &s, 3, abc_sha) == 1);
    s.offset = 0;
    assert(st_update_verify_stream(memory_read, &s, 4, abc_sha) == 0);
    s.offset = 0;
    assert(st_update_verify_stream(memory_read, &s, 2, abc_sha) == 0);
    s.offset = 0;
    assert(st_update_verify_stream(memory_read, &s, 3,
        "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD") == -1);
    puts("update package stream verification tests passed");
    return 0;
}
