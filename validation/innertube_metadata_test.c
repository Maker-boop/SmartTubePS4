#include "innertube.h"

#include <assert.h>
#include <string.h>

int main(void)
{
    static const char json[] =
        "{\"contents\":{\"compactVideoRenderer\":{"
        "\"videoId\":\"abcdefghijk\","
        "\"title\":{\"simpleText\":\"Example video\"},"
        "\"shortBylineText\":{\"runs\":[{\"text\":\"Example Channel\"}]},"
        "\"viewCountText\":{\"simpleText\":\"1.2M views\"},"
        "\"publishedTimeText\":{\"simpleText\":\"2 days ago\"},"
        "\"lengthText\":{\"simpleText\":\"12:34\"},"
        "\"thumbnail\":{\"thumbnails\":[{\"url\":\"https://i.ytimg.com/vi/abcdefghijk/hqdefault.jpg\"}]}"
        "},\"compactVideoRenderer\":{"
        "\"videoId\":\"zyxwvutsrqp\","
        "\"title\":{\"simpleText\":\"Metadata-free video\"},"
        "\"thumbnail\":{\"thumbnails\":[{\"url\":\"http://example.invalid/thumb.jpg\"}]}"
        "}}}";
    innertube_result_t result = {0};

    assert(innertube_parse_search(json, sizeof(json) - 1, &result) == 2);
    assert(result.count == 2);
    assert(strcmp(result.items[0].video_id, "abcdefghijk") == 0);
    assert(strcmp(result.items[0].thumbnail_url, "https://i.ytimg.com/vi/abcdefghijk/hqdefault.jpg") == 0);
    assert(strcmp(result.items[1].video_id, "zyxwvutsrqp") == 0);
    assert(result.items[1].thumbnail_url[0] == '\0');
    return 0;
}
