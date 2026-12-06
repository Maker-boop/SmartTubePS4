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
    out[0] = '\\0';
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
            /* Only retain HTTPS image URLs; reject data/javascript/other schemes. */
            if (strncmp(out, "https://", 8) == 0) return;
            out[0] = '\\0';
        }
        item = skip_ws(item_end, thumbnail_end);
        if (item < thumbnail_end && *item == ',')
            item = skip_ws(item + 1, thumbnail_end);
        else
            break;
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
            if (strncmp(out, "https://", 8) == 0) return;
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
