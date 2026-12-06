/*
 * innertube.c - portable InnerTube (ANDROID_VR) search body builder + parser.
 *
 * Hand-rolled scanning, no JSON library, no PS4 headers: compiles under
 * gcc -Wall -Wextra -std=c99 on Linux and drops into main_ps4.c as-is.
 *
 * Two traps this code exists to survive (see research/innertube-findings.md):
 *   1. the live response is pretty-printed, so keys look like `"videoId": "..."`;
 *      every key/value read here skips optional whitespace around ':'.
 *   2. ANDROID_VR returns compactVideoRenderer, not videoRenderer.
 */
#include "innertube.h"

#include <string.h>

static const char k_renderer_key[] = "compactVideoRenderer";

int innertube_thumbnail_url_is_allowed(const char *url)
{
    static const char *const hosts[] = {
        "i.ytimg.com", "img.youtube.com", "yt3.ggpht.com"
    };
    const char *authority, *path;
    size_t host_len, i, url_len;

    if (!url) return 0;
    url_len = strlen(url);
    if (url_len < 12 || url_len >= INNERTUBE_THUMBNAIL_CAP ||
        strncmp(url, "https://", 8) != 0)
        return 0;

    authority = url + 8;
    path = strchr(authority, '/');
    if (!path || path == authority) return 0;
    host_len = (size_t)(path - authority);

    for (i = 0; i < sizeof(hosts) / sizeof(hosts[0]); ++i) {
        if (strlen(hosts[i]) == host_len &&
            memcmp(authority, hosts[i], host_len) == 0)
            break;
    }
    if (i == sizeof(hosts) / sizeof(hosts[0])) return 0;

    /* Reject control bytes, whitespace, backslashes and fragments. */
    for (i = 0; i < url_len; ++i) {
        unsigned char ch = (unsigned char)url[i];
        if (ch <= 0x20 || ch == 0x7f || ch == '\\' || ch == '#')
            return 0;
    }
    return path[1] != '\0';
}

/* ------------------------------------------------------------------ */
/* scanning primitives                                                 */
/* ------------------------------------------------------------------ */

static const char *skip_ws(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
        p++;
    }
    return p;
}

/* p points at the opening quote; returns just past the closing quote, or NULL. */
static const char *skip_string(const char *p, const char *end)
{
    if (p >= end || *p != '"') {
        return NULL;
    }
    p++;
    while (p < end) {
        if (*p == '\\') {
            p += 2;
            continue;
        }
        if (*p == '"') {
            return p + 1;
        }
        p++;
    }
    return NULL;
}

/* `s`..`e` is the raw key text between quotes (keys are never escaped). */
static int key_matches(const char *s, const char *e, const char *key)
{
    size_t klen = strlen(key);
    if ((size_t)(e - s) != klen) {
        return 0;
    }
    return memcmp(s, key, klen) == 0;
}

/* p points at '{'; returns just past the matching '}', or NULL if unbalanced. */
static const char *match_object(const char *p, const char *end)
{
    int depth = 0;

    if (p >= end || *p != '{') {
        return NULL;
    }
    while (p < end) {
        char c = *p;
        if (c == '"') {
            const char *q = skip_string(p, end);
            if (!q) {
                return NULL;
            }
            p = q;
            continue;
        }
        if (c == '{') {
            depth++;
        } else if (c == '}') {
            depth--;
            if (depth == 0) {
                return p + 1;
            }
        }
        p++;
    }
    return NULL;
}

/*
 * Finds a direct (depth-1) member `key` inside the object at `obj` and returns
 * a pointer to the start of its value, or NULL. Nested objects/arrays are
 * skipped, so `videoId` inside navigationEndpoint is not picked up here.
 */
static const char *find_member(const char *obj, const char *end, const char *key)
{
    const char *p;
    int depth = 0;

    if (obj >= end || *obj != '{') {
        return NULL;
    }
    p = obj + 1;
    while (p < end) {
        char c = *p;
        if (c == '"') {
            const char *q = skip_string(p, end);
            if (!q) {
                return NULL;
            }
            if (depth == 0 && key_matches(p + 1, q - 1, key)) {
                const char *v = skip_ws(q, end);
                if (v < end && *v == ':') {
                    v = skip_ws(v + 1, end);
                    return v < end ? v : NULL;
                }
                /* a value string that happens to equal the key: keep scanning */
            }
            p = q;
        } else if (c == '{' || c == '[') {
            depth++;
            p++;
        } else if (c == '}' || c == ']') {
            if (depth == 0) {
                return NULL;
            }
            depth--;
            p++;
        } else {
            p++;
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* string decoding                                                     */
/* ------------------------------------------------------------------ */

static int hex4(const char *p, const char *end, unsigned *out)
{
    unsigned v = 0;
    int i;

    if (end - p < 4) {
        return 0;
    }
    for (i = 0; i < 4; i++) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') {
            v |= (unsigned)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            v |= (unsigned)(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            v |= (unsigned)(c - 'A' + 10);
        } else {
            return 0;
        }
    }
    *out = v;
    return 1;
}

/* Writes `cp` as UTF-8 into out[*o..cap-1]; returns bytes written (0 if no room). */
static size_t utf8_put(unsigned cp, char *out, size_t cap, size_t *o)
{
    char buf[4];
    size_t n;

    if (cp < 0x80) {
        buf[0] = (char)cp;
        n = 1;
    } else if (cp < 0x800) {
        buf[0] = (char)(0xC0 | (cp >> 6));
        buf[1] = (char)(0x80 | (cp & 0x3F));
        n = 2;
    } else if (cp < 0x10000) {
        buf[0] = (char)(0xE0 | (cp >> 12));
        buf[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        buf[2] = (char)(0x80 | (cp & 0x3F));
        n = 3;
    } else {
        buf[0] = (char)(0xF0 | (cp >> 18));
        buf[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        buf[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        buf[3] = (char)(0x80 | (cp & 0x3F));
        n = 4;
    }
    if (cap - *o <= n) {
        return 0;
    }
    memcpy(out + *o, buf, n);
    *o += n;
    return n;
}

/*
 * Decodes the JSON string starting at `p` (which must be '"') into out.
 * Always NUL-terminates on success; truncates rather than overflowing.
 * Returns 1 on success, 0 on a malformed/unterminated string.
 */
static int decode_string(const char *p, const char *end, char *out, size_t cap)
{
    size_t o = 0;

    if (cap == 0) {
        return 0;
    }
    out[0] = '\0';
    if (p >= end || *p != '"') {
        return 0;
    }
    p++;
    while (p < end && *p != '"') {
        unsigned cp;
        if (*p == '\\') {
            if (end - p < 2) {
                return 0;
            }
            switch (p[1]) {
            case '"':  cp = '"';  p += 2; break;
            case '\\': cp = '\\'; p += 2; break;
            case '/':  cp = '/';  p += 2; break;
            case 'b':  cp = '\b'; p += 2; break;
            case 'f':  cp = '\f'; p += 2; break;
            case 'n':  cp = '\n'; p += 2; break;
            case 'r':  cp = '\r'; p += 2; break;
            case 't':  cp = '\t'; p += 2; break;
            case 'u':
                if (!hex4(p + 2, end, &cp)) {
                    return 0;
                }
                p += 6;
                if (cp >= 0xD800 && cp <= 0xDBFF && end - p >= 6 &&
                    p[0] == '\\' && p[1] == 'u') {
                    unsigned lo;
                    if (hex4(p + 2, end, &lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                        p += 6;
                    }
                }
                break;
            default:
                return 0;
            }
        } else {
            /*
             * Raw byte: the JSON body is already UTF-8, so copy it verbatim.
             * Running it through utf8_put() would treat each byte of a
             * multi-byte sequence as its own code point and re-encode it,
             * turning a literal emoji into mojibake ("\xF0\x9F\x8C\xA5"
             * becomes U+00F0 U+009F ...). Only \u escapes need encoding.
             */
            if (cap - o <= 1) {
                break; /* out of room: keep the terminator */
            }
            out[o++] = *p++;
            continue;
        }
        if (utf8_put(cp, out, cap, &o) == 0) {
            break; /* out of room: truncate on a character boundary */
        }
    }
    out[o] = '\0';
    return 1;
}

/* ------------------------------------------------------------------ */
/* request body                                                        */
/* ------------------------------------------------------------------ */

int32_t innertube_build_search_body(const char *query, char *out, size_t out_cap)
{
    static const char prefix[] =
        "{\"context\":{\"client\":{\"clientName\":\"ANDROID_VR\","
        "\"clientVersion\":\"1.60.19\",\"hl\":\"en\",\"gl\":\"US\"}},"
        "\"query\":\"";
    size_t o;
    const char *q;

    if (!query || !out || out_cap < sizeof(prefix) + 2) {
        return -1;
    }

    memcpy(out, prefix, sizeof(prefix) - 1);
    o = sizeof(prefix) - 1;

    for (q = query; *q; q++) {
        unsigned char c = (unsigned char)*q;
        if (c == '"' || c == '\\') {
            if (out_cap - o < 3) {
                return -1;
            }
            out[o++] = '\\';
            out[o++] = (char)c;
        } else if (c < 0x20) {
            static const char hex[] = "0123456789abcdef";
            if (out_cap - o < 7) {
                return -1;
            }
            out[o++] = '\\';
            out[o++] = 'u';
            out[o++] = '0';
            out[o++] = '0';
            out[o++] = hex[(c >> 4) & 0xF];
            out[o++] = hex[c & 0xF];
        } else {
            if (out_cap - o < 2) {
                return -1;
            }
            out[o++] = (char)c;
        }
    }

    if (out_cap - o < 3) { /* room for `"}`, NUL */
        return -1;
    }
    out[o++] = '"';
    out[o++] = '}';
    out[o] = '\0';

    return (int32_t)o;
}

/* ------------------------------------------------------------------ */
/* response parser                                                     */
/* ------------------------------------------------------------------ */

static void copy_title(const char *title_val, const char *obj_end,
                       innertube_video_t *v)
{
    const char *t_end;
    const char *s;
    size_t i;

    if (!title_val || title_val >= obj_end || *title_val != '{') {
        return;
    }
    t_end = match_object(title_val, obj_end);
    if (!t_end) {
        return;
    }

    s = find_member(title_val, t_end, "simpleText");
    if (s && s < t_end && *s == '"') {
        decode_string(s, t_end, v->title, sizeof(v->title));
    } else {
        /* compactVideoRenderer.title.runs[0].text */
        s = find_member(title_val, t_end, "runs");
        if (s && s < t_end && *s == '[') {
            const char *r = skip_ws(s + 1, t_end);
            const char *r_end;
            const char *txt;
            if (r >= t_end || *r != '{') {
                return;
            }
            r_end = match_object(r, t_end);
            if (!r_end) {
                return;
            }
            txt = find_member(r, r_end, "text");
            if (txt && txt < r_end && *txt == '"') {
                decode_string(txt, r_end, v->title, sizeof(v->title));
            }
        }
    }

    /* titles land in a one-line TV list: no embedded newlines/tabs/controls */
    for (i = 0; v->title[i] != '\0'; i++) {
        unsigned char c = (unsigned char)v->title[i];
        if (c < 0x20 || c == 0x7F) {
            v->title[i] = ' ';
        }
    }
}

/*
 * Copies a renderer text field. InnerTube commonly represents these values
 * as {simpleText:"..."}; some channel names use runs:[{text:"..."}].
 * Missing or differently-shaped fields remain empty rather than fabricated.
 */
static void copy_text_field(const char *obj, const char *obj_end,
                            const char *key, char *out, size_t cap)
{
    const char *value;
    const char *field_end;
    const char *text_value;

    if (!out || cap == 0) return;
    out[0] = '\0';
    value = find_member(obj, obj_end, key);
    if (!value || value >= obj_end || *value != '{') return;
    field_end = match_object(value, obj_end);
    if (!field_end) return;

    text_value = find_member(value, field_end, "simpleText");
    if (text_value && text_value < field_end && *text_value == '"') {
        decode_string(text_value, field_end, out, cap);
    } else {
        text_value = find_member(value, field_end, "runs");
        if (text_value && text_value < field_end && *text_value == '[') {
            const char *run = skip_ws(text_value + 1, field_end);
            const char *run_end;
            if (run < field_end && *run == '{') {
                run_end = match_object(run, field_end);
                if (run_end) {
                    text_value = find_member(run, run_end, "text");
                    if (text_value && text_value < run_end && *text_value == '"')
                        decode_string(text_value, run_end, out, cap);
                }
            }
        }
    }

    /* Keep metadata single-line, matching the title display policy. */
    for (size_t i = 0; out[i] != '\0'; ++i) {
        unsigned char c = (unsigned char)out[i];
        if (c < 0x20 || c == 0x7f) out[i] = ' ';
    }
}

/* Extract the first usable thumbnail URL from renderer.thumbnail.thumbnails[].url. */
static void copy_thumbnail_url(const char *obj, const char *obj_end,
                               char *out, size_t cap)
{
    const char *thumbnail, *thumbnail_end, *items, *item, *item_end, *url;
    if (!out || cap == 0) return;
    out[0] = '\0';
    thumbnail = find_member(obj, obj_end, "thumbnail");
    if (!thumbnail || thumbnail >= obj_end || *thumbnail != '{') return;
    thumbnail_end = match_object(thumbnail, obj_end);
    if (!thumbnail_end) return;
    items = find_member(thumbnail, thumbnail_end, "thumbnails");
    if (!items || items >= thumbnail_end || *items != '[') return;
    item = skip_ws(items + 1, thumbnail_end);
    while (item < thumbnail_end && *item == '{') {
        item_end = match_object(item, thumbnail_end);
        if (!item_end) return;
        url = find_member(item, item_end, "url");
        if (url && url < item_end && *url == '"' &&
            decode_string(url, item_end, out, cap) && out[0]) {
            if (innertube_thumbnail_url_is_allowed(out)) return;
            out[0] = '\0';
        }
        item = skip_ws(item_end, thumbnail_end);
        if (item < thumbnail_end && *item == ',')
            item = skip_ws(item + 1, thumbnail_end);
        else
            break;
    }
}

/* Returns 1 if a usable entry was filled in, 0 otherwise. */
static int parse_renderer(const char *obj, const char *obj_end,
                          innertube_video_t *v)
{
    const char *idv;

    v->video_id[0] = '\0';
    v->title[0] = '\0';
    v->channel[0] = '\0';
    v->view_count[0] = '\0';
    v->published_time[0] = '\0';
    v->duration[0] = '\0';
    v->thumbnail_url[0] = '\0';

    idv = find_member(obj, obj_end, "videoId");
    if (!idv || idv >= obj_end || *idv != '"') {
        return 0;
    }
    if (!decode_string(idv, obj_end, v->video_id, sizeof(v->video_id))) {
        return 0;
    }
    if (v->video_id[0] == '\0') {
        return 0;
    }

    copy_title(find_member(obj, obj_end, "title"), obj_end, v);
    copy_text_field(obj, obj_end, "shortBylineText", v->channel, sizeof(v->channel));
    if (v->channel[0] == '\0')
        copy_text_field(obj, obj_end, "longBylineText", v->channel, sizeof(v->channel));
    copy_text_field(obj, obj_end, "viewCountText", v->view_count, sizeof(v->view_count));
    copy_text_field(obj, obj_end, "publishedTimeText", v->published_time, sizeof(v->published_time));
    copy_text_field(obj, obj_end, "lengthText", v->duration, sizeof(v->duration));
    copy_thumbnail_url(obj, obj_end, v->thumbnail_url, sizeof(v->thumbnail_url));
    return 1;
}

int32_t innertube_parse_search(const char *json, size_t len,
                               innertube_result_t *out)
{
    const char *end;
    const char *p;
    size_t klen = sizeof(k_renderer_key) - 1;

    if (!json || !out) {
        return -1;
    }
    out->count = 0;
    out->found = 0;
    end = json + len;

    p = json;
    while (p < end) {
        const char *q = (const char *)memchr(p, '"', (size_t)(end - p));
        const char *v;
        const char *obj_end;

        if (!q) {
            break;
        }
        /* need `"compactVideoRenderer"` with its closing quote */
        if ((size_t)(end - (q + 1)) <= klen ||
            memcmp(q + 1, k_renderer_key, klen) != 0 ||
            q[1 + klen] != '"') {
            p = q + 1;
            continue;
        }

        v = skip_ws(q + 2 + klen, end);
        if (v >= end || *v != ':') {
            p = q + 1;
            continue;
        }
        v = skip_ws(v + 1, end);
        if (v >= end || *v != '{') {
            p = q + 1;
            continue;
        }
        obj_end = match_object(v, end);
        if (!obj_end) {
            break; /* truncated body */
        }

        out->found++;
        if (out->count < INNERTUBE_MAX_VIDEOS) {
            if (parse_renderer(v, obj_end, &out->items[out->count])) {
                out->count++;
            }
        }
        p = obj_end;
    }

    return out->found;
}


/* ------------------------------------------------------------------ */
/* Player response: accept only directly-addressable muxed H.264/AAC. */
/* ------------------------------------------------------------------ */

static int parse_u32_value(const char *p,const char *end,uint32_t *out)
{
    uint32_t value=0;
    int digits=0;
    if(!p || !out || p>=end) return 0;
    while(p<end && (*p==' ' || *p=='\\t' || *p=='\\r' || *p=='\\n')) p++;
    while(p<end && *p>='0' && *p<='9') {
        uint32_t digit=(uint32_t)(*p-'0');
        if(value>(UINT32_MAX-digit)/10u) return 0;
        value=value*10u+digit;
        digits=1;
        p++;
    }
    if(!digits) return 0;
    *out=value;
    return 1;
}

int innertube_video_url_is_allowed(const char *url)
{
    const char *authority,*path,*suffix;
    size_t host_len,url_len,suffix_len;
    size_t i;
    static const char host_suffix[]=".googlevideo.com";
    if(!url || strncmp(url,"https://",8)!=0) return 0;
    url_len=strlen(url);
    if(url_len<32 || url_len>=INNERTUBE_STREAM_URL_CAP) return 0;
    authority=url+8;
    path=strchr(authority,'/');
    if(!path || path==authority || path[1]=='\\0') return 0;
    host_len=(size_t)(path-authority);
    if(memchr(authority,'@',host_len) || memchr(authority,':',host_len)) return 0;
    suffix_len=sizeof(host_suffix)-1;
    if(host_len<=suffix_len) return 0;
    suffix=authority+host_len-suffix_len;
    if(memcmp(suffix,host_suffix,suffix_len)!=0) return 0;
    for(i=0;i<url_len;i++) {
        unsigned char ch=(unsigned char)url[i];
        if(ch<=0x20 || ch>=0x7f || ch=='\\\\' || ch=='#') return 0;
    }
    return 1;
}

int32_t innertube_build_player_body(const char *video_id,char *out,size_t out_cap)
{
    static const char prefix[]=
        "{\\"context\\":{\\"client\\":{\\"clientName\\":\\"ANDROID_VR\\","
        "\\"clientVersion\\":\\"1.60.19\\",\\"hl\\":\\"en\\",\\"gl\\":\\"US\\"}},"
        "\\"videoId\\":\\"";
    static const char suffix[]="\\",\\"contentCheckOk\\":true,\\"racyCheckOk\\":true}";
    size_t id_len,o=0,i;
    if(!video_id || !out) return -1;
    id_len=strlen(video_id);
    if(id_len!=11 || out_cap<sizeof(prefix)+sizeof(suffix)+id_len) return -1;
    for(i=0;i<id_len;i++) {
        unsigned char ch=(unsigned char)video_id[i];
        if(!((ch>='A'&&ch<='Z')||(ch>='a'&&ch<='z')||
             (ch>='0'&&ch<='9')||ch=='_'||ch=='-')) return -1;
    }
    memcpy(out+o,prefix,sizeof(prefix)-1); o+=sizeof(prefix)-1;
    memcpy(out+o,video_id,id_len); o+=id_len;
    memcpy(out+o,suffix,sizeof(suffix)-1); o+=sizeof(suffix)-1;
    out[o]='\\0';
    return (int32_t)o;
}

static int parse_format_object(const char *obj,const char *obj_end,
                               innertube_stream_t *candidate)
{
    const char *mime_value,*url_value,*height_value,*bitrate_value;
    char mime[INNERTUBE_STREAM_MIME_CAP];
    if(!obj || !obj_end || !candidate) return 0;
    mime_value=find_member(obj,obj_end,"mimeType");
    url_value=find_member(obj,obj_end,"url");
    if(!mime_value || !url_value || *mime_value!='"' || *url_value!='"') return 0;
    if(!decode_string(mime_value,obj_end,mime,sizeof(mime))) return 0;
    /* Only muxed MP4. Separate video/audio adaptive tracks are not enough for
       the current AvPlayer single-source path. Never decode signatureCipher. */
    if(!strstr(mime,"video/mp4") || !strstr(mime,"avc1") || !strstr(mime,"mp4a")) return 0;
    if(!decode_string(url_value,obj_end,candidate->url,sizeof(candidate->url)) ||
       !innertube_video_url_is_allowed(candidate->url)) return 0;
    snprintf(candidate->mime_type,sizeof(candidate->mime_type),"%s",mime);
    candidate->height=0;
    candidate->bitrate=0;
    height_value=find_member(obj,obj_end,"height");
    if(height_value) (void)parse_u32_value(height_value,obj_end,&candidate->height);
    bitrate_value=find_member(obj,obj_end,"bitrate");
    if(bitrate_value) (void)parse_u32_value(bitrate_value,obj_end,&candidate->bitrate);
    if(candidate->height>1080u) return 0;
    return 1;
}

int32_t innertube_parse_player_response(const char *json,size_t len,
                                        innertube_stream_t *out)
{
    const char *end,*root_end,*playability,*playability_end,*status_value;
    const char *streaming,*streaming_end,*formats,*p;
    innertube_stream_t best;
    int found=0;
    if(!json || !out || len==0) return -1;
    memset(out,0,sizeof(*out));
    memset(&best,0,sizeof(best));
    end=json+len;
    p=skip_ws(json,end);
    if(p>=end || *p!='{') return -1;
    root_end=match_object(p,end);
    if(!root_end) return -1;
    playability=find_member(p,root_end,"playabilityStatus");
    if(!playability || *playability!='{') return -2;
    playability_end=match_object(playability,root_end);
    if(!playability_end) return -1;
    status_value=find_member(playability,playability_end,"status");
    if(!status_value || *status_value!='"') return -2;
    {
        char status[32];
        if(!decode_string(status_value,playability_end,status,sizeof(status)) ||
           strcmp(status,"OK")!=0) return -2;
    }
    /* A DRM response is not a supported source for this native pipeline. */
    if(find_member(p,root_end,"drmFamilies")) return -3;
    streaming=find_member(p,root_end,"streamingData");
    if(!streaming || *streaming!='{') return -3;
    streaming_end=match_object(streaming,root_end);
    if(!streaming_end) return -1;
    formats=find_member(streaming,streaming_end,"formats");
    if(!formats || *formats!='[') return -3;
    p=skip_ws(formats+1,streaming_end);
    while(p<streaming_end && *p=='{') {
        const char *item_end=match_object(p,streaming_end);
        innertube_stream_t candidate;
        if(!item_end) return -1;
        memset(&candidate,0,sizeof(candidate));
        if(parse_format_object(p,item_end,&candidate)) {
            if(!found || candidate.height>best.height ||
               (candidate.height==best.height && candidate.bitrate>best.bitrate)) {
                best=candidate;
                found=1;
            }
        }
        p=skip_ws(item_end,streaming_end);
        if(p<streaming_end && *p==',') p=skip_ws(p+1,streaming_end);
        else break;
    }
    if(!found) return -3;
    *out=best;
    return 1;
}
