#ifndef GOOGLE_OAUTH_H
#define GOOGLE_OAUTH_H
#define ST_OAUTH_TEXT_CAP 160
#define ST_OAUTH_CODE_CAP 32
#define ST_OAUTH_URL_COMPLETE_CAP 256
typedef struct st_oauth_snapshot { int state; char message[ST_OAUTH_TEXT_CAP]; char verification_url[ST_OAUTH_TEXT_CAP]; char verification_url_complete[ST_OAUTH_URL_COMPLETE_CAP]; char user_code[ST_OAUTH_CODE_CAP]; } st_oauth_snapshot_t;
int smarttube_oauth_start(void);
void smarttube_oauth_snapshot(st_oauth_snapshot_t *out);
void smarttube_oauth_shutdown(void);
#endif
