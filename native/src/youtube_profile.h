#ifndef SMARTTUBE_YOUTUBE_PROFILE_H
#define SMARTTUBE_YOUTUBE_PROFILE_H
#define ST_PROFILE_NAME_CAP 128
typedef struct st_profile_snapshot {
    int state; /* 0 idle, 1 loading, 2 ready, negative on error */
    char channel_name[ST_PROFILE_NAME_CAP];
} st_profile_snapshot_t;
int smarttube_profile_start(void);
void smarttube_profile_snapshot(st_profile_snapshot_t *out);
void smarttube_profile_shutdown(void);
#endif
