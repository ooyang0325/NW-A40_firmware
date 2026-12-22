#include "dsp_internal.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>

static unsigned int be32(const unsigned char *p) { return ((unsigned int)p[0]<<24)|((unsigned int)p[1]<<16)|((unsigned int)p[2]<<8)|p[3]; }
static unsigned int be24(const unsigned char *p) { return ((unsigned int)p[0]<<16)|((unsigned int)p[1]<<8)|p[2]; }
static unsigned int le32(const unsigned char *p) { return ((unsigned int)p[3]<<24)|((unsigned int)p[2]<<16)|((unsigned int)p[1]<<8)|p[0]; }
static unsigned int sync32(const unsigned char *p) { return ((unsigned int)(p[0]&127)<<21)|((unsigned int)(p[1]&127)<<14)|((unsigned int)(p[2]&127)<<7)|(p[3]&127); }
static int same(const char *a, const char *b) { while (*a && *b) { if (tolower((unsigned char)*a++) != tolower((unsigned char)*b++)) return 0; } return *a == *b; }

static char *copy(const unsigned char *p, size_t n) {
    char *s = (char *)malloc(n+1);
    if (s) { memcpy(s,p,n); s[n] = 0; }
    return s;
}

void dsp_tag_value(dsp_replaygain_tags *tags, const char *key, const char *value) {
    char *end; double v;
    if (!tags || !key || !value) return;
    v = strtod(value,&end);
    if (end == value || !isfinite(v) || v < -100000 || v > 100000) return;
    if (same(key,"REPLAYGAIN_TRACK_GAIN")) { tags->track_gain = v; tags->present |= DSP_TAG_TRACK_GAIN; }
    else if (same(key,"REPLAYGAIN_TRACK_PEAK")) { if (v >= 0) { tags->track_peak = v; tags->present |= DSP_TAG_TRACK_PEAK; } }
    else if (same(key,"REPLAYGAIN_ALBUM_GAIN")) { tags->album_gain = v; tags->present |= DSP_TAG_ALBUM_GAIN; }
    else if (same(key,"REPLAYGAIN_ALBUM_PEAK")) { if (v >= 0) { tags->album_peak = v; tags->present |= DSP_TAG_ALBUM_PEAK; } }
}

static void comment(dsp_replaygain_tags *t, const unsigned char *p, size_t n) {
    size_t i; char *s;
    for (i=0; i<n && p[i]!='='; ++i) {}
    if (i == n) return;
    s = copy(p,n); if (!s) return;
    s[i] = 0; dsp_tag_value(t,s,s+i+1); free(s);
}

static int vorbis(dsp_replaygain_tags *t, const unsigned char *p, size_t n, int ogg) {
    size_t o = 0, count, i, len, start;
    if (n < 4) return 0;
    if (ogg) {
        for (i=0; i+8<=n; ++i) {
            if (p[i]==3 && i+7<=n && memcmp(p+i+1,"vorbis",6)==0) { o=i+7; break; }
            if (i+8<=n && memcmp(p+i,"OpusTags",8)==0) { o=i+8; break; }
        }
        if (i+8>n) {
            if (le32(p)>n-8) return 0;
            o=0;
        }
    }
    if (n-o<4) return 0;
    len=le32(p+o); o+=4;
    if (len>n-o) return 0;
    o+=len;
    if (n-o<4) return 0;
    count=le32(p+o); o+=4;
    if (count>(n-o)/4) return 0;
    for (i=0; i<count; ++i) {
        if (n-o<4) return 0;
        len=le32(p+o); o+=4;
        if (len>n-o) return 0;
        start=o; o+=len; comment(t,p+start,len);
    }
    return 1;
}

static int flac(dsp_replaygain_tags *t, const unsigned char *p, size_t n) {
    size_t o = 4, len; int found = 0;
    if (n<4 || memcmp(p,"fLaC",4)) return 0;
    while (n-o>=4) {
        unsigned int type = p[o]&127, last = p[o]&128;
        len=be24(p+o+1); o+=4;
        if (len>n-o) return found;
        if (type==4) found |= vorbis(t,p+o,len,0);
        o+=len; if (last) break;
    }
    return found;
}

static int id3text(dsp_replaygain_tags *t, const unsigned char *p, size_t n, unsigned int enc) {
    size_t i, j, start, a, b;
    char *s, *v;
    if (enc==0 || enc==3) {
        if (n<2) return 0;
        for (i=0;i<n && p[i];++i) {}
        if (i==n) return 0;
        s=copy(p,i); v=copy(p+i+1,n-i-1);
        if (s && v) dsp_tag_value(t,s,v);
        free(s); free(v); return 1;
    }
    if (enc!=1 && enc!=2) return 0;
    if (n<4) return 0;
    start = 0; a=0; b=0;
    if (enc==1 && n>=2 && ((p[0]==255 && p[1]==254) || (p[0]==254 && p[1]==255))) start=2;
    for (i=start;i+1<n;i+=2) if (!p[i] && !p[i+1]) { a=i; break; }
    if (!a || a+2>=n) return 0;
    s=(char *)malloc(a/2+1); v=(char *)malloc((n-a-2)/2+1); if (!s || !v) { free(s); free(v); return 0; }
    for (i=start,j=0;i<a;i+=2) {
        if (enc==2 || (start && p[0]==254)) s[j++]=(char)p[i+1]; else s[j++]=(char)p[i];
    }
    s[j]=0;
    for (i=a+2,b=0;i+1<n;i+=2) {
        if (enc==2 || (start && p[0]==254)) v[b++]=(char)p[i+1]; else v[b++]=(char)p[i];
    }
    v[b]=0; dsp_tag_value(t,s,v); free(s); free(v); return 1;
}

static int id3(dsp_replaygain_tags *t, const unsigned char *p, size_t n) {
    size_t o=10, end, len; unsigned int ver, flags; int found=0;
    if (n<10 || memcmp(p,"ID3",3)) return 0;
    ver=p[3]; flags=p[5]; end=sync32(p+6);
    if (end>n-10) return 0;
    end+=10;
    if ((flags&0x40) && ver==3) { if (end-o<4) return 0; len=be32(p+o); if (len>end-o-4) return 0; o+=4+len; }
    if ((flags&0x40) && ver==4) { if (end-o<4) return 0; len=sync32(p+o); if (len>end-o) return 0; o+=len; }
    while (end-o>=(ver==2 ? 6u : 10u)) {
        if (!p[o]) break;
        if (ver==2) { len=be24(p+o+3); if (len>end-o-6) break; if (!memcmp(p+o,"TXX",3) && len>1) found |= id3text(t,p+o+7,len-1,p[o+6]); o+=6+len; }
        else { len=ver==4 ? sync32(p+o+4) : be32(p+o+4); if (len>end-o-10) break; if (!memcmp(p+o,"TXXX",4) && len>1) found |= id3text(t,p+o+11,len-1,p[o+10]); o+=10+len; }
    }
    return found;
}

static int atom(dsp_replaygain_tags *t, const unsigned char *p, size_t n, size_t o, size_t end) {
    while (end-o>=8) {
        size_t len=be32(p+o), h=8, payload, x, y;
        if (len==1) { if (end-o<16) break; if (be32(p+o+8)!=0) break; len=be32(p+o+12); h=16; }
        else if (!len) len=end-o;
        if (len<h || len>end-o) break;
        payload=o+h;
        if (end-o>=h+4 && !memcmp(p+o+4,"----",4)) {
            char *name=NULL, *value=NULL;
            x=payload; y=o+len;
            while (y-x>=8) {
                size_t z=be32(p+x), q=8;
                if (z==1) { if (y-x<16 || be32(p+x+8)!=0) break; z=be32(p+x+12); q=16; }
                else if (!z) z=y-x;
                if (z<q || z>y-x) break;
                if (!memcmp(p+x+4,"name",4) && z>q+4) { free(name); name=copy(p+x+q+4,z-q-4); }
                if (!memcmp(p+x+4,"data",4) && z>q+8) { free(value); value=copy(p+x+q+8,z-q-8); }
                x+=z;
            }
            if (name && value) dsp_tag_value(t,name,value);
            free(name); free(value);
        } else if (!memcmp(p+o+4,"moov",4) || !memcmp(p+o+4,"udta",4) || !memcmp(p+o+4,"meta",4) || !memcmp(p+o+4,"ilst",4)) {
            if (!memcmp(p+o+4,"meta",4)) { if (len<h+4) { o+=len; continue; } payload+=4; }
            atom(t,p,n,payload,o+len);
        }
        o+=len;
    }
    return 0;
}

static int ogg(dsp_replaygain_tags *t, const unsigned char *p, size_t n) {
    size_t o=0, used=0, cap=0;
    unsigned char *packet=NULL;
    int found=0;
    while (o+27<=n) {
        unsigned int seg=p[o+26], i, len=0; size_t pos=o+27, start, q;
        if (memcmp(p+o,"OggS",4) || pos+seg>n) break;
        for (i=0;i<seg;++i) len+=p[pos+i];
        start=pos+seg; if (start+len>n) break;
        q=start;
        for (i=0;i<seg;++i) {
            size_t z=p[pos+i];
            if (used+z>cap) {
                size_t nc=(used+z+4095)&~(size_t)4095; unsigned char *tmp;
                if (nc>1024*1024) { free(packet); return found; }
                tmp=(unsigned char *)realloc(packet,nc); if (!tmp) { free(packet); return found; }
                packet=tmp; cap=nc;
            }
            if (z) memcpy(packet+used,p+q,z);
            used+=z; q+=z;
            if (z<255) { if (used) found|=vorbis(t,packet,used,1); used=0; }
        }
        o=start+len;
    }
    if (used) found|=vorbis(t,packet,used,1);
    free(packet); return found;
}

int dsp_parse_tags(dsp_replaygain_tags *tags, const unsigned char *data, size_t length, const char *format) {
    int found=0;
    if (!tags) return DSP_ERROR;
    memset(tags,0,sizeof(*tags));
    if (!data || !length) return DSP_ERROR;
    if (format && same(format,"flac")) found=flac(tags,data,length);
    else if (format && (same(format,"mp3") || same(format,"id3"))) found=id3(tags,data,length);
    else if (format && (same(format,"ogg") || same(format,"opus") || same(format,"vorbis"))) found=length>=4 && !memcmp(data,"OggS",4) ? ogg(tags,data,length) : vorbis(tags,data,length,1);
    else if (format && (same(format,"m4a") || same(format,"alac") || same(format,"mp4"))) { atom(tags,data,length,0,length); found=tags->present!=0; }
    else if (length>=4 && !memcmp(data,"fLaC",4)) found=flac(tags,data,length);
    else if (length>=3 && !memcmp(data,"ID3",3)) found=id3(tags,data,length);
    else if (length>=4 && !memcmp(data,"OggS",4)) found=ogg(tags,data,length);
    else if (length>=8) { atom(tags,data,length,0,length); found=tags->present!=0; }
    return found && tags->present ? DSP_OK : DSP_ERROR;
}

int dsp_parse_tags_file(dsp_replaygain_tags *tags, const char *path) {
    FILE *f; unsigned char *p; long n; const char *ext; int r;
    if (!tags || !path) return DSP_ERROR;
    f=fopen(path,"rb"); if (!f) return DSP_ERROR;
    if (fseek(f,0,SEEK_END) || (n=ftell(f))<0 || n>32*1024*1024 || fseek(f,0,SEEK_SET)) { fclose(f); return DSP_ERROR; }
    p=(unsigned char *)malloc((size_t)n+1); if (!p) { fclose(f); return DSP_ERROR; }
    if (fread(p,1,(size_t)n,f)!=(size_t)n) { free(p); fclose(f); return DSP_ERROR; }
    fclose(f); ext=strrchr(path,'.'); r=dsp_parse_tags(tags,p,(size_t)n,ext ? ext+1 : NULL); free(p); return r;
}

double dsp_replaygain_gain(const dsp_replaygain_config *config, const dsp_replaygain_tags *tags) {
    double db=0, peak=0; unsigned int gainbit=0, peakbit=0;
    if (!config || config->mode==DSP_RG_OFF) return 1.0;
    if (config->mode==DSP_RG_TRACK) { gainbit=DSP_TAG_TRACK_GAIN; peakbit=DSP_TAG_TRACK_PEAK; }
    else if (config->mode==DSP_RG_ALBUM) { gainbit=DSP_TAG_ALBUM_GAIN; peakbit=DSP_TAG_ALBUM_PEAK; }
    else return 1.0;
    if (tags && (tags->present&gainbit)) {
        db=gainbit==DSP_TAG_TRACK_GAIN ? tags->track_gain : tags->album_gain;
    } else db=config->fallback_db;
    if (tags && (tags->present&peakbit)) peak=peakbit==DSP_TAG_TRACK_PEAK ? tags->track_peak : tags->album_peak;
    if (config->prevent_clipping && peak>0) { double ceiling=-dsp_linear_to_db(peak); if (db>ceiling) db=ceiling; }
    if (db>60) db=60;
    if (db < -60) db=-60;
    return dsp_db_to_linear(db);
}
