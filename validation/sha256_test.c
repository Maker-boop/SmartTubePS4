#include "sha256.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void check(const char *input,const char *expected) {
    smarttube_sha256_t ctx;
    uint8_t digest[32];
    char hex[65];
    smarttube_sha256_init(&ctx);
    smarttube_sha256_update(&ctx,input,strlen(input));
    smarttube_sha256_final(&ctx,digest);
    smarttube_sha256_hex(digest,hex);
    assert(strcmp(hex,expected)==0);
}
int main(void) {
    check("","e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    check("abc","ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    puts("SHA-256 tests passed");
    return 0;
}
