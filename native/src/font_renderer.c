#include "font_renderer.h"
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FONT_ASCII_FIRST 32
#define FONT_ASCII_COUNT 95
#define FONT_SIZE_COUNT 4

typedef struct {
    unsigned char *bitmap;
    int width,height,xoff,yoff,advance;
} font_glyph_t;

static const int g_font_sizes[FONT_SIZE_COUNT]={16,21,34,44};
static font_glyph_t g_glyphs[FONT_SIZE_COUNT][FONT_ASCII_COUNT];
static float g_scales[FONT_SIZE_COUNT];
static int g_baselines[FONT_SIZE_COUNT];
static stbtt_fontinfo g_font;
static unsigned char *g_font_data;
static int g_font_ready;

static int size_slot(int px) {
    int i,best=0,best_delta=0x7fffffff;
    for(i=0;i<FONT_SIZE_COUNT;i++) {
        int d=g_font_sizes[i]-px;
        if(d<0)d=-d;
        if(d<best_delta){best=i;best_delta=d;}
    }
    return best;
}
static int glyph_slot(int codepoint) {
    if(codepoint<FONT_ASCII_FIRST || codepoint>=FONT_ASCII_FIRST+FONT_ASCII_COUNT)
        codepoint='?';
    return codepoint-FONT_ASCII_FIRST;
}
void font_renderer_shutdown(void) {
    int s,g;
    for(s=0;s<FONT_SIZE_COUNT;s++) for(g=0;g<FONT_ASCII_COUNT;g++) {
        if(g_glyphs[s][g].bitmap) {
            stbtt_FreeBitmap(g_glyphs[s][g].bitmap,NULL);
            g_glyphs[s][g].bitmap=NULL;
        }
    }
    free(g_font_data);
    g_font_data=NULL;
    memset(&g_font,0,sizeof(g_font));
    memset(g_glyphs,0,sizeof(g_glyphs));
    g_font_ready=0;
}
int font_renderer_init(const char *path) {
    FILE *fp;
    long file_size;
    int ascent=0,descent=0,line_gap=0,s,g;
    if(g_font_ready)return 0;
    if(!path || !path[0])return -1;
    fp=fopen(path,"rb");
    if(!fp)return -1;
    if(fseek(fp,0,SEEK_END)!=0){fclose(fp);return -1;}
    file_size=ftell(fp);
    if(file_size<=0 || file_size>8*1024*1024){fclose(fp);return -1;}
    if(fseek(fp,0,SEEK_SET)!=0){fclose(fp);return -1;}
    g_font_data=(unsigned char *)malloc((size_t)file_size);
    if(!g_font_data){fclose(fp);return -1;}
    if(fread(g_font_data,1,(size_t)file_size,fp)!=(size_t)file_size) {
        fclose(fp);font_renderer_shutdown();return -1;
    }
    fclose(fp);
    {
        int font_offset=stbtt_GetFontOffsetForIndex(g_font_data,0);
        if(font_offset<0 || !stbtt_InitFont(&g_font,g_font_data,font_offset)) {
            font_renderer_shutdown();return -1;
        }
    }
    stbtt_GetFontVMetrics(&g_font,&ascent,&descent,&line_gap);
    (void)descent;(void)line_gap;
    for(s=0;s<FONT_SIZE_COUNT;s++) {
        g_scales[s]=stbtt_ScaleForPixelHeight(&g_font,(float)g_font_sizes[s]);
        g_baselines[s]=(int)((float)ascent*g_scales[s]+0.5f);
        for(g=0;g<FONT_ASCII_COUNT;g++) {
            int cp=FONT_ASCII_FIRST+g,advance=0,lsb=0;
            font_glyph_t *glyph=&g_glyphs[s][g];
            glyph->bitmap=stbtt_GetCodepointBitmap(&g_font,0.0f,g_scales[s],cp,
                                                   &glyph->width,&glyph->height,
                                                   &glyph->xoff,&glyph->yoff);
            stbtt_GetCodepointHMetrics(&g_font,cp,&advance,&lsb);
            glyph->advance=advance;
            (void)lsb;
            if(glyph->width<0 || glyph->height<0 ||
               (glyph->width>0 && glyph->height>0 && !glyph->bitmap)) {
                font_renderer_shutdown();return -1;
            }
        }
    }
    g_font_ready=1;
    return 0;
}
int font_renderer_ready(void){return g_font_ready;}
int font_renderer_measure(const char *text,int pixel_height) {
    int slot,pen=0,previous=0;
    const unsigned char *p=(const unsigned char *)(text?text:"");
    if(!g_font_ready || !text)return 0;
    slot=size_slot(pixel_height);
    while(*p) {
        int cp=*p++;
        int advance=0,lsb=0;
        if(cp<32 || cp>126)cp='?';
        if(previous)pen+=(int)(stbtt_GetCodepointKernAdvance(&g_font,previous,cp)*g_scales[slot]+0.5f);
        stbtt_GetCodepointHMetrics(&g_font,cp,&advance,&lsb);
        pen+=(int)(advance*g_scales[slot]+0.5f);
        previous=cp;
        (void)lsb;
    }
    return pen;
}
static void blend_coverage(uint32_t *fb,int width,int height,int x,int y,
                           uint32_t color,unsigned int alpha) {
    uint32_t dst;
    unsigned int inv,sr,sg,sb,dr,dg,db;
    if(x<0 || y<0 || x>=width || y>=height || alpha==0)return;
    dst=fb[(size_t)y*(size_t)width+(size_t)x];
    inv=255u-alpha;
    sr=(color>>16)&255u;sg=(color>>8)&255u;sb=color&255u;
    dr=(dst>>16)&255u;dg=(dst>>8)&255u;db=dst&255u;
    fb[(size_t)y*(size_t)width+(size_t)x]=0x80000000u|
        (((sr*alpha+dr*inv+127u)/255u)<<16)|
        (((sg*alpha+dg*inv+127u)/255u)<<8)|
        ((sb*alpha+db*inv+127u)/255u);
}
int font_renderer_draw(uint32_t *fb,int width,int height,int x,int y,
                       const char *text,int pixel_height,uint32_t color,int clip_right) {
    int slot,pen=0,previous=0,start=x;
    const unsigned char *p=(const unsigned char *)(text?text:"");
    if(!g_font_ready || !fb || !text || width<=0 || height<=0)return 0;
    slot=size_slot(pixel_height);
    if(clip_right>width)clip_right=width;
    while(*p) {
        int cp=*p++;
        font_glyph_t *glyph;
        int gx,gy;
        if(cp<32 || cp>126)cp='?';
        if(previous)pen+=(int)(stbtt_GetCodepointKernAdvance(&g_font,previous,cp)*g_scales[slot]+0.5f);
        glyph=&g_glyphs[slot][glyph_slot(cp)];
        if(glyph->bitmap && glyph->width>0 && glyph->height>0) {
            int origin_x=x+pen+glyph->xoff;
            int origin_y=y+g_baselines[slot]+glyph->yoff;
            for(gy=0;gy<glyph->height;gy++) {
                int py=origin_y+gy;
                if(py<0 || py>=height)continue;
                for(gx=0;gx<glyph->width;gx++) {
                    int px=origin_x+gx;
                    unsigned int alpha=(unsigned int)glyph->bitmap[(size_t)gy*(size_t)glyph->width+(size_t)gx];
                    if(px>=0 && px<clip_right && alpha)
                        blend_coverage(fb,width,height,px,py,color,alpha);
                }
            }
        }
        pen+=(int)(glyph->advance*g_scales[slot]+0.5f);
        previous=cp;
    }
    return x+pen-start;
}
