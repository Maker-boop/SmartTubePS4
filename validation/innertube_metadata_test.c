#include "innertube.h"

#include <assert.h>
#include <string.h>

int main(void)
{
    static const char json[] =
        "{\\"contents\\":{\\"compactVideoRenderer\\":{"
        "\\"videoId\\":\\"abcdefghijk\\","
        "\\"title\\":{\\"simpleText\\":\\"Example video\\"},"
        "\\"shortBylineText\\":{\\"runs\\":[{\\"text\\":\\"Example Channel\\"}]},"
        "\\"viewCountText\\":{\\"simpleText\\":\\"1.2M views\\"},"
        "\\"publishedTimeText\\":{\\"simpleText\\":\\"2 days ago\\"},"
        "\\"lengthText\\":{\\"simpleText\\":\\"12:34\\"},"
        "\\"thumbnail\\":{\\"thumbnails\\":[{\\"url\\":\\"https://i.ytimg.com/vi/abcdefghijk/hqdefault.jpg\\"}]}"
        "},\\"compactVideoRenderer\\":{"
        "\\"videoId\\":\\"zyxwvutsrqp\\","
        "\\"title\\":{\\"simpleText\\":\\"Metadata-free video\\"}"
        "}}}";
    innertube_result_t result = {0};

    assert(innertube_parse_search(json, sizeof(json) - 1, &result) == 2);
    assert(result.count == 2);

    assert(strcmp(result.items[0].video_id, "abcdefghijk") == 0);
    assert(strcmp(result.items[0].title, "Example video") == 0);
    assert(strcmp(result.items[0].channel, "Example Channel") == 0);
    assert(strcmp(result.items[0].view_count, "1.2M views") == 0);
    assert(strcmp(result.items[0].published_time, "2 days ago") == 0);
    assert(strcmp(result.items[0].duration, "12:34") == 0);
    assert(strcmp(result.items[0].thumbnail_url, "https://i.ytimg.com/vi/abcdefghijk/hqdefault.jpg") == 0);

    assert(strcmp(result.items[1].video_id, "zyxwvutsrqp") == 0);
    assert(result.items[1].channel[0] == '\\0');
    assert(result.items[1].view_count[0] == '\\0');
    assert(result.items[1].published_time[0] == '\\0');
    assert(result.items[1].duration[0] == '\\0');
    assert(result.items[1].thumbnail_url[0] == '\\0');
    return 0;
}
