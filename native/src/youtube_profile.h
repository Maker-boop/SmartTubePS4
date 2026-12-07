#ifndef SMARTTUBE_YOUTUBE_PROFILE_H
#define SMARTTUBE_YOUTUBE_PROFILE_H
#include <stdint.h>
#define ST_PROFILE_NAME_CAP 128
typedef struct st_profile_snapshot {
    int state;
    char channel_name[ST_PROFILE_NAME_CAP];
    const uint8_t *avatar_pixels;
    int avatar_width, avatar_height;
} st_profile_snapshot_t;
int smarttube_profile_start(void);
void smarttube_profile_snapshot(st_profile_snapshot_t *out);
void smarttube_profile_shutdown(void);
#endif
