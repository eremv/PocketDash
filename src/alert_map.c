/* Decode the fixed-size, non-interlaced RGB(A) PNG returned by Ubilling.
   Bound memory independently of the remote header. Preserve fine borders
   on downsampling and replace red with diagonal ink in either theme. */
#include "dashboard.h"
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

static unsigned read32(const unsigned char *p) {
    return (unsigned)p[0]<<24 | (unsigned)p[1]<<16 | (unsigned)p[2]<<8 | p[3];
}
static int paeth(int a,int b,int c) {
    int x=b-c, y=a-c, z=x+y;
    if (x<0) x=-x;
    if (y<0) y=-y;
    if (z<0) z=-z;
    return x<=y && x<=z ? a : y<=z ? b : c;
}

AlertMap *pd_decode_map(const unsigned char *png,size_t n) {
    if (!png || n<57 || n>1024*1024 || memcmp(png,"\211PNG\r\n\032\n",8)) return NULL;
    unsigned char *z=calloc(n,1), *raw=NULL;
    AlertMap *map=NULL;
    size_t off=8, used=0;
    int channels=0, end=0, borders=0;
    if (!z) return NULL;
    while (n-off>=12) {
        const unsigned char *tag=png+off+4,*data=tag+4;
        unsigned len=read32(png+off);
        if (len>n-off-12 || crc32(0,tag,len+4)!=read32(data+len)) goto fail;
        off+=len+12;
        if (!channels) {
            if (memcmp(tag,"IHDR",4) || len!=13 || read32(data)!=PD_MAP_W ||
                read32(data+4)!=PD_MAP_H || data[8]!=8 || (data[9]!=2 && data[9]!=6)
                || data[10] || data[11] || data[12]) goto fail;
            channels=data[9]==2 ? 3 : 4;
        } else if (!memcmp(tag,"IDAT",4)) {
            memcpy(z+used,data,len); used+=len;
        } else if (!memcmp(tag,"IEND",4)) {
            end=len==0 && off==n; break;
        } else if (!(tag[0]&32)) goto fail;
    }
    if (!end || !used) goto fail;
    int stride=1+channels*PD_MAP_W;
    unsigned long bytes=(unsigned long)stride*PD_MAP_H;
    raw=calloc(bytes,1);
    if (!raw || uncompress(raw,&bytes,z,used)!=Z_OK || bytes!=(unsigned long)stride*PD_MAP_H) goto fail;
    map=calloc(1,sizeof(*map));
    if (!map) goto fail;
    for (int y=0;y<PD_MAP_H;y++) {
        unsigned char *row=raw+y*stride+1;
        int filter=row[-1];
        if (filter>4) goto fail;
        for (int i=0;filter && i<stride-1;i++) {
            int l=i>=channels ? row[i-channels] : 0;
            int up=y ? row[i-stride] : 0;
            int diag=y && i>=channels ? row[i-stride-channels] : 0;
            row[i]+=filter==1 ? l : filter==2 ? up : filter==3 ? (l+up)/2 : paeth(l,up,diag);
        }
        for (int x=0;x<PD_MAP_W;x++) {
            const unsigned char *p=row+x*channels;
            if (channels==4 && p[3]<128) continue;
            if (p[0]>p[1]+30 && p[0]>p[2]+30) map->pixel[y][x]=1;
            else if (p[0]>150 && p[1]>150 && p[2]>150) { map->pixel[y][x]=2; borders++; }
        }
    }
    if (borders<1000 || borders>PD_MAP_W*PD_MAP_H/4) goto fail;
    free(z); free(raw); return map;
fail:
    free(z); free(raw); free(map); return NULL;
}
int pd_render_map(const AlertMap *map,unsigned char *pixels,int w,int h,int night) {
    if (!map || !pixels || w<=0 || h<=0 || w>PD_MAP_W || h>PD_MAP_H) return 0;
    for (int y=0;y<h;y++) {
        int y0=y*PD_MAP_H/h, y1=(y+1)*PD_MAP_H/h;
        for (int x=0;x<w;x++) {
            int x0=x*PD_MAP_W/w, x1=(x+1)*PD_MAP_W/w;
            int mark=0;
            for (int j=y0;j<y1;j++) for (int i=x0;i<x1;i++)
                if (map->pixel[j][i]>mark) mark=map->pixel[j][i];
            int dark=mark==2 || (mark==1 && (x+y)%8<4);
            pixels[y*w+x]=(dark!=night) ? 0 : 255;
        }
    }
    return 1;
}
