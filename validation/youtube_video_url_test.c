#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "youtube_video_url.h"

int main(void)
{
    char url[128];
    static const char expected[] =
        "https://www.youtube.com/embed/dQw4w9WgXcQ?autoplay=1&fs=1&rel=0";

    assert(smarttube_youtube_video_id_is_valid("dQw4w9WgXcQ"));
    assert(smarttube_youtube_video_id_is_valid("___________"));
    assert(smarttube_youtube_video_id_is_valid("-----------"));
    assert(!smarttube_youtube_video_id_is_valid(NULL));
    assert(!smarttube_youtube_video_id_is_valid(""));
    assert(!smarttube_youtube_video_id_is_valid("short"));
    assert(!smarttube_youtube_video_id_is_valid("dQw4w9WgXcQ0"));
    assert(!smarttube_youtube_video_id_is_valid("dQw4w9WgXc/"));
    assert(!smarttube_youtube_video_id_is_valid("dQw4w9WgXc "));
    assert(!smarttube_youtube_video_id_is_valid("dQw4w9WgXc."));
    assert(smarttube_youtube_embed_url(url, sizeof(url), "dQw4w9WgXcQ") == 0);
    assert(strcmp(url, expected) == 0);
    assert(smarttube_youtube_embed_url(url, 8, "dQw4w9WgXcQ") == -2);
    assert(smarttube_youtube_embed_url(url, sizeof(url), "invalid") == -1);
    puts("YouTube video ID and browser URL tests passed");
    return 0;
}
