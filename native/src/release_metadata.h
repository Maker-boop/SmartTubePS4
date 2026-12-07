#ifndef RELEASE_METADATA_H
#define RELEASE_METADATA_H

#include <stddef.h>
#include <stdint.h>

#define ST_RELEASE_VERSION_CAP 32
#define ST_RELEASE_URL_CAP 1024
#define ST_RELEASE_DIGEST_CAP 72
#define ST_RELEASE_ASSET_NAME_CAP 128
#define ST_RELEASE_MAX_ASSET_SIZE (512ULL * 1024ULL * 1024ULL)

typedef struct st_release_metadata {
    char version[ST_RELEASE_VERSION_CAP];
    char asset_name[ST_RELEASE_ASSET_NAME_CAP];
    char download_url[ST_RELEASE_URL_CAP];
    char sha256[65];
    uint64_t asset_size;
} st_release_metadata_t;

/* Parses a GitHub release JSON document. Requires a vMAJOR.MINOR.PATCH tag,
   one exact SmartTubePS4-vVERSION.pkg asset, and a published SHA-256 digest. */
int st_release_metadata_parse(const char *json, size_t json_len,
                              st_release_metadata_t *out);

/* Returns -1 when a<b, 0 when equal, 1 when a>b, or -2 for invalid input. */
int st_release_version_compare(const char *a, const char *b);

/* Validates HTTPS URLs for the one GitHub release asset and its known CDN hosts. */
int st_release_asset_url_allowed(const char *url);

/* Extracts exactly one absolute, allowlisted Location header. */
int st_release_redirect_location(const char *headers, size_t headers_len,
                                 char *out, size_t out_cap);

#endif
