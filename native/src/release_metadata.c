#include "release_metadata.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

typedef struct json_span { const char *start, *end; } json_span_t;

static const char *ws(const char *p,const char *end) {
    while(p<end && (*p==' '||*p=='\t'||*p=='\r'||*p=='\n')) ++p;
    return p;
}
static const char *string_end(const char *p,const char *end) {
    if(p>=end||*p!='"') return NULL;
    ++p;
    while(p<end) {
        if(*p=='\\') { if(p+1>=end) return NULL; p+=2; continue; }
        if(*p=='"') return p+1;
        if((unsigned char)*p<0x20) return NULL;
        ++p;
    }
    return NULL;
}
static const char *value_end(const char *p,const char *end) {
    char stack[64];
    size_t depth=0;
    p=ws(p,end);
    if(p>=end) return NULL;
    if(*p=='"') return string_end(p,end);
    if(*p=='{'||*p=='[') {
        stack[depth++]=(*p=='{'?'}':']');
        ++p;
        while(p<end) {
            if(*p=='"') { p=string_end(p,end); if(!p)return NULL; continue; }
            if(*p=='{'||*p=='[') {
                if(depth>=sizeof(stack)) return NULL;
                stack[depth++]=(*p=='{'?'}':']');
            } else if(*p=='}'||*p==']') {
                if(depth==0||*p!=stack[depth-1]) return NULL;
                if(--depth==0) return p+1;
            }
            ++p;
        }
        return NULL;
    }
    while(p<end && *p!=',' && *p!='}' && *p!=']' &&
          *p!=' ' && *p!='\t' && *p!='\r' && *p!='\n') ++p;
    return p;
}
static int key_eq(const char *p,const char *end,const char *key) {
    size_t n=strlen(key);
    return p<end && *p=='"' && (size_t)(end-p)==n+2 &&
           memcmp(p+1,key,n)==0 && end[-1]=='"';
}
static int object_member(json_span_t obj,const char *key,json_span_t *out) {
    const char *p=obj.start,*end=obj.end;
    if(!p||p>=end||*p!='{') return 0;
    p=ws(p+1,end);
    while(p<end && *p!='}') {
        const char *ke=string_end(p,end),*v,*ve;
        if(!ke) return 0;
        v=ws(ke,end); if(v>=end||*v!=':') return 0;
        v=ws(v+1,end); ve=value_end(v,end); if(!ve) return 0;
        if(key_eq(p,ke,key)) { out->start=v; out->end=ve; return 1; }
        p=ws(ve,end); if(p<end&&*p==',') p=ws(p+1,end);
        else if(p<end&&*p!='}') return 0;
    }
    return 0;
}
static int decode(const json_span_t *s,char *out,size_t cap) {
    const char *p=s->start+1,*end=s->end-1; size_t n=0;
    if(!s->start||s->start>=s->end||*s->start!='"'||cap==0) return 0;
    while(p<end) {
        unsigned char c=(unsigned char)*p++;
        if(c=='\\') {
            if(p>=end) return 0;
            c=(unsigned char)*p++;
            if(c=='"'||c=='\\'||c=='/') { }
            else if(c=='b') c=' ';
            else if(c=='f'||c=='n'||c=='r'||c=='t') c=' ';
            else return 0; /* Metadata fields do not need Unicode escapes. */
        }
        if(c<0x20||n+1>=cap) return 0;
        out[n++]=(char)c;
    }
    out[n]='\0'; return 1;
}
static int parse_u64(const json_span_t *s,uint64_t *out) {
    const char *p=s->start; uint64_t v=0;
    if(!p||p>=s->end) return 0;
    while(p<s->end) {
        unsigned d;
        if(*p<'0'||*p>'9') return 0;
        d=(unsigned)(*p-'0');
        if(v>(UINT64_MAX-d)/10u) return 0;
        v=v*10u+d; ++p;
    }
    *out=v; return 1;
}
static int valid_version(const char *tag,char *version,size_t cap) {
    const char *p; int part,digits;
    if(!tag||tag[0]!='v') return 0;
    p=tag+1;
    for(part=0;part<3;part++) {
        digits=0;
        while(*p>='0'&&*p<='9') { ++digits; ++p; }
        if(!digits || (digits>1 && p[-digits]=='0')) return 0;
        if(part<2) { if(*p!='.') return 0; ++p; }
    }
    if(*p!='\0'||strlen(tag+1)>=cap) return 0;
    strcpy(version,tag+1); return 1;
}
static int valid_digest(const char *digest,char out[65]) {
    size_t i;
    if(strncmp(digest,"sha256:",7)!=0||strlen(digest)!=71) return 0;
    for(i=0;i<64;i++) {
        char c=digest[i+7];
        if(!((c>='0'&&c<='9')||(c>='a'&&c<='f'))) return 0;
        out[i]=c;
    }
    out[64]='\0'; return 1;
}
static int valid_download_url(const char *url,const char *version) {
    char expected[256];
    int n=snprintf(expected,sizeof(expected),
       "https://github.com/Maker-boop/SmartTubePS4/releases/download/v%s/SmartTubePS4-v%s.pkg",
       version,version);
    return n>0 && (size_t)n<sizeof(expected) && strcmp(url,expected)==0;
}

static int parse_version_parts(const char *version, uint32_t parts[3]) {
    const char *p=version;
    int i;
    if(!p||!*p) return 0;
    for(i=0;i<3;i++) {
        const char *component=p;
        uint32_t value=0;
        size_t digits=0;
        while(*p>='0'&&*p<='9') {
            unsigned d=(unsigned)(*p-'0');
            if(value>(UINT32_MAX-d)/10u) return 0;
            value=value*10u+d;
            ++digits;
            ++p;
        }
        if(!digits || (digits>1 && *component=='0')) return 0;
        parts[i]=value;
        if(i<2) {
            if(*p!='.') return 0;
            ++p;
        }
    }
    return *p=='\0';
}

int st_release_version_compare(const char *a, const char *b) {
    uint32_t av[3],bv[3];
    int i;
    if(!parse_version_parts(a,av)||!parse_version_parts(b,bv)) return -2;
    for(i=0;i<3;i++) {
        if(av[i]<bv[i]) return -1;
        if(av[i]>bv[i]) return 1;
    }
    return 0;
}

int st_release_metadata_parse(const char *json,size_t json_len,
                              st_release_metadata_t *out) {
    json_span_t root,tag,assets,asset,name,url,digest,size;
    const char *p,*end;
    char tag_text[ST_RELEASE_VERSION_CAP+1],digest_text[ST_RELEASE_DIGEST_CAP];
    int found=0;
    if(!json||!out||json_len==0) return 0;
    memset(out,0,sizeof(*out));
    root.start=ws(json,json+json_len); root.end=json+json_len;
    end=value_end(root.start,root.end);
    if(!end||ws(end,root.end)!=root.end||*root.start!='{') return 0;
    root.end=end;
    if(!object_member(root,"tag_name",&tag)||
       !decode(&tag,tag_text,sizeof(tag_text))||
       !valid_version(tag_text,out->version,sizeof(out->version))||
       !object_member(root,"assets",&assets)||*assets.start!='[') return 0;
    p=assets.start+1;
    while((p=ws(p,assets.end))<assets.end && *p!=']') {
        const char *ae=value_end(p,assets.end);
        if(!ae||*p!='{') return 0;
        asset.start=p; asset.end=ae;
        if(object_member(asset,"name",&name)&&object_member(asset,"browser_download_url",&url)&&
           object_member(asset,"digest",&digest)&&object_member(asset,"size",&size)) {
            char asset_name[ST_RELEASE_ASSET_NAME_CAP],download[ST_RELEASE_URL_CAP];
            uint64_t asset_size;
            if(!decode(&name,asset_name,sizeof(asset_name))||
               !decode(&url,download,sizeof(download))||
               !decode(&digest,digest_text,sizeof(digest_text))||
               !parse_u64(&size,&asset_size)) return 0;
            {
                char expected[ST_RELEASE_ASSET_NAME_CAP];
                int n=snprintf(expected,sizeof(expected),"SmartTubePS4-v%s.pkg",out->version);
                if(n>0&&(size_t)n<sizeof(expected)&&strcmp(asset_name,expected)==0) {
                    if(found||asset_size==0||asset_size>ST_RELEASE_MAX_ASSET_SIZE||
                       !valid_download_url(download,out->version)||
                       !valid_digest(digest_text,out->sha256)) return 0;
                    strcpy(out->asset_name,asset_name);
                    strcpy(out->download_url,download);
                    out->asset_size=asset_size;
                    found=1;
                }
            }
        }
        p=ws(ae,assets.end);
        if(p<assets.end&&*p==',') ++p;
        else if(p<assets.end&&*p!=']') return 0;
    }
    return found;
}

/* GitHub release assets may redirect to their official content CDN. Keep this
   allowlist exact: no userinfo, custom ports, suffix tricks, or plain HTTP. */
int st_release_asset_url_allowed(const char *url) {
    static const char *const hosts[] = {
        "https://github.com/",
        "https://release-assets.githubusercontent.com/",
        "https://objects.githubusercontent.com/",
        "https://githubusercontent.com/"
    };
    size_t i;
    if (!url || strpbrk(url, "\r\n\\#") != NULL) return 0;
    for (i = 0; i < sizeof(hosts) / sizeof(hosts[0]); ++i) {
        size_t n = strlen(hosts[i]);
        if (strncmp(url, hosts[i], n) == 0 && url[n] != '\0') return 1;
    }
    return 0;
}

int st_release_redirect_location(const char *headers, size_t headers_len,
                                 char *out, size_t out_cap) {
    const char *p, *end;
    size_t found = 0, value_len = 0;
    if (!headers || !out || out_cap < 2 || headers_len == 0) return 0;
    p = headers;
    end = headers + headers_len;
    while (p < end) {
        const char *line = p, *line_end, *colon, *value, *value_end;
        while (p < end && *p != '\r' && *p != '\n') ++p;
        line_end = p;
        while (p < end && (*p == '\r' || *p == '\n')) ++p;
        colon = memchr(line, ':', (size_t)(line_end - line));
        if (!colon || (size_t)(colon - line) != 8 ||
            strncasecmp(line, "Location", 8) != 0) continue;
        if (++found != 1) return 0;
        value = colon + 1;
        while (value < line_end && (*value == ' ' || *value == '\t')) ++value;
        value_end = line_end;
        while (value_end > value &&
               (value_end[-1] == ' ' || value_end[-1] == '\t')) --value_end;
        value_len = (size_t)(value_end - value);
        if (value_len == 0 || value_len >= out_cap) return 0;
        memcpy(out, value, value_len);
        out[value_len] = '\0';
    }
    return found == 1 && st_release_asset_url_allowed(out);
}
