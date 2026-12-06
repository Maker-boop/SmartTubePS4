#include <assert.h>
#include <stdio.h>
#include "innertube.h"

int main(void)
{
    assert(innertube_thumbnail_url_is_allowed("https://i.ytimg.com/vi/abc/hqdefault.jpg"));
    assert(innertube_thumbnail_url_is_allowed("https://img.youtube.com/vi/abc/0.jpg"));
    assert(innertube_thumbnail_url_is_allowed("https://yt3.ggpht.com/a/photo.jpg"));
    assert(!innertube_thumbnail_url_is_allowed(NULL));
    assert(!innertube_thumbnail_url_is_allowed("http://i.ytimg.com/vi/abc/hqdefault.jpg"));
    assert(!innertube_thumbnail_url_is_allowed("https://evil.example/vi/abc.jpg"));
    assert(!innertube_thumbnail_url_is_allowed("https://i.ytimg.com.evil.example/vi/abc.jpg"));
    assert(!innertube_thumbnail_url_is_allowed("https://i.ytimg.com@evil.example/vi/abc.jpg"));
    assert(!innertube_thumbnail_url_is_allowed("https://i.ytimg.com:443/vi/abc.jpg"));
    assert(!innertube_thumbnail_url_is_allowed("https://i.ytimg.com"));
    assert(!innertube_thumbnail_url_is_allowed("https://i.ytimg.com/vi/abc\\\\evil.jpg"));
    assert(!innertube_thumbnail_url_is_allowed("https://i.ytimg.com/vi/abc.jpg#fragment"));
    puts("thumbnail URL allowlist tests passed");
    return 0;
}
