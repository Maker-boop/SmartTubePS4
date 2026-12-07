#include "update_package.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct memory_stream {
    const unsigned char *data;
    size_t size;
    size_t offset;
} memory_stream_t;
typedef struct memory_sink {
    unsigned char data[32];
    size_t size;
    int committed;
    int aborted;
    int fail_write;
    int fail_commit;
} memory_sink_t;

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
static int memory_write(void *context, const unsigned char *data, size_t size) {
    memory_sink_t *s = (memory_sink_t *)context;
    if (s->fail_write || size > sizeof(s->data) - s->size) return -1;
    memcpy(s->data + s->size, data, size);
    s->size += size;
    return 0;
}
static int memory_commit(void *context) {
    memory_sink_t *s = (memory_sink_t *)context;
    if (s->fail_commit) return -1;
    s->committed = 1;
    return 0;
}
static void memory_abort(void *context) {
    ((memory_sink_t *)context)->aborted = 1;
}
static void run_case(const unsigned char *data, size_t data_size,
                     uint64_t expected_size, const char *digest, int expected) {
    memory_stream_t stream = {data, data_size, 0};
    memory_sink_t output = {{0}, 0, 0, 0, 0, 0};
    st_update_sink_t sink = {memory_write, memory_commit, memory_abort, &output};
    int rc = st_update_download_verified(memory_read, &stream, &sink,
                                         expected_size, digest, NULL, NULL);
    assert(rc == expected);
    if (expected == 1) {
        assert(output.committed == 1 && output.aborted == 0);
        assert(output.size == expected_size);
        assert(memcmp(output.data, data, output.size) == 0);
    } else {
        assert(output.committed == 0 && output.aborted == 1);
    }
}
int main(void) {
    static const unsigned char abc[] = "abc";
    static const char abc_sha[] =
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    run_case(abc, 3, 3, abc_sha, 1);
    run_case(abc, 3, 4, abc_sha, 0); /* short stream */
    run_case(abc, 3, 2, abc_sha, 0); /* extra byte */
    run_case(abc, 3, 3,
        "0000000000000000000000000000000000000000000000000000000000000000", 0);
    {
        memory_stream_t stream = {abc, 3, 0};
        memory_sink_t output = {{0}, 0, 0, 0, 1, 0};
        st_update_sink_t sink = {memory_write, memory_commit, memory_abort, &output};
        assert(st_update_download_verified(memory_read, &stream, &sink, 3,
                                           abc_sha, NULL, NULL) == -1);
        assert(output.aborted == 1 && output.committed == 0);
    }
    {
        memory_stream_t stream = {abc, 3, 0};
        memory_sink_t output = {{0}, 0, 0, 0, 0, 1};
        st_update_sink_t sink = {memory_write, memory_commit, memory_abort, &output};
        assert(st_update_download_verified(memory_read, &stream, &sink, 3,
                                           abc_sha, NULL, NULL) == -1);
        assert(output.aborted == 1 && output.committed == 0);
    }
    puts("verified update download pipeline tests passed");
    return 0;
}
