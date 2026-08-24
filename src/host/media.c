#include "host/media.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

/* ---- PNG -----------------------------------------------------------
   Single IDAT of zlib-deflated scanlines, each prefixed with filter 0. */

#define PNG_BYTES_PER_PIXEL 3
#define PNG_FILTER_NONE 0

static void put_be32(FILE *f, u32 v){
    fputc((int)(v>>24)&0xff,f); fputc((int)(v>>16)&0xff,f);
    fputc((int)(v>>8)&0xff,f);  fputc((int)v&0xff,f);
}

static void png_chunk(FILE *f, const char *tag, const u8 *data, size_t n){
    put_be32(f,(u32)n);
    fwrite(tag,1,4,f);
    if(n) fwrite(data,1,n,f);
    uLong crc = crc32(0, (const Bytef*)tag, 4);
    if(n) crc = crc32(crc, (const Bytef*)data, (uInt)n);
    put_be32(f,(u32)crc);
}

int media_write_png(const char *path, const u32 *rgb, unsigned w, unsigned h){
    if(!path || !*path || !rgb || !w || !h) return 0;

    size_t raw_len = (size_t)h * (1u + (size_t)w * PNG_BYTES_PER_PIXEL);
    u8 *raw = (u8*)malloc(raw_len);
    if(!raw) return 0;

    size_t o = 0;
    for(unsigned y=0;y<h;y++){
        raw[o++] = PNG_FILTER_NONE;
        const u32 *row = rgb + (size_t)y*w;
        for(unsigned x=0;x<w;x++){
            raw[o++] = (u8)(row[x]>>16);
            raw[o++] = (u8)(row[x]>>8);
            raw[o++] = (u8)row[x];
        }
    }

    uLongf comp_cap = compressBound((uLong)raw_len);
    u8 *comp = (u8*)malloc(comp_cap);
    if(!comp || compress2(comp,&comp_cap,raw,(uLong)raw_len,6)!=Z_OK){
        free(raw); free(comp); return 0;
    }
    free(raw);

    FILE *f = fopen(path,"wb");
    if(!f){ free(comp); return 0; }
    static const u8 sig[8] = {0x89,'P','N','G','\r','\n',0x1a,'\n'};
    fwrite(sig,1,sizeof(sig),f);

    u8 ihdr[13];
    ihdr[0]=(u8)(w>>24); ihdr[1]=(u8)(w>>16); ihdr[2]=(u8)(w>>8); ihdr[3]=(u8)w;
    ihdr[4]=(u8)(h>>24); ihdr[5]=(u8)(h>>16); ihdr[6]=(u8)(h>>8); ihdr[7]=(u8)h;
    ihdr[8]=8;      /* bit depth */
    ihdr[9]=2;      /* truecolour */
    ihdr[10]=0; ihdr[11]=0; ihdr[12]=0;
    png_chunk(f,"IHDR",ihdr,sizeof(ihdr));
    png_chunk(f,"IDAT",comp,comp_cap);
    png_chunk(f,"IEND",NULL,0);

    int ok = ferror(f)==0;
    fclose(f);
    free(comp);
    return ok;
}

/* ---- Matroska / ZMBV -----------------------------------------------
   Every frame is a ZMBV keyframe with its own deflate stream, which keeps
   the writer stateless at the cost of file size.  Timestamps are counted
   in 0.1ms ticks for both tracks. */

#define ZMBV_BLOCK 16u
#define ZMBV_FMT_32BPP 8u
#define ZMBV_KEYFRAME 1u
#define ZMBV_HEADER_BYTES 7u
#define MKV_TIMECODE_SCALE_NS 100000u
#define MKV_TICKS_PER_SECOND (1000000000ull / MKV_TIMECODE_SCALE_NS)
#define MKV_CLUSTER_MAX_TICKS 30000ull
#define MKV_TRACK_VIDEO 1u
#define MKV_TRACK_AUDIO 2u
#define MKV_FLAG_KEYFRAME 0x80u

struct MediaRecorder {
    FILE *f;
    unsigned w, h;
    unsigned audio_rate;
    double fps;
    u64 video_frames;
    u64 audio_frames;
    u64 cluster_ticks;
    int cluster_open;
    u8 *zwork;
    u8 *zcomp;
    size_t zcomp_cap;
    char err[256];
};

static void rec_err(MediaRecorder *r, const char *msg){
    snprintf(r->err,sizeof(r->err),"%s",msg?msg:"recorder error");
}

const char *media_rec_error(const MediaRecorder *r){
    return r && r->err[0] ? r->err : "recorder error";
}

/* --- EBML primitives, straight to the file --- */

static void put_u16be(FILE *f, u16 v){ fputc((v>>8)&0xff,f); fputc(v&0xff,f); }
static void put_u32be(FILE *f, u32 v){ put_u16be(f,(u16)(v>>16)); put_u16be(f,(u16)v); }
static void put_u64be(FILE *f, u64 v){ put_u32be(f,(u32)(v>>32)); put_u32be(f,(u32)v); }

static void ebml_id(FILE *f, u32 id){
    if(id > 0x00ffffffu){ put_u32be(f,id); return; }
    if(id > 0x0000ffffu){ fputc((id>>16)&0xff,f); put_u16be(f,(u16)id); return; }
    if(id > 0x000000ffu){ put_u16be(f,(u16)id); return; }
    fputc((int)id,f);
}

static void ebml_size(FILE *f, u64 n){
    if(n < 0x7full){ fputc((int)(0x80u|n),f); return; }
    if(n < 0x3fffull){ put_u16be(f,(u16)(0x4000u|n)); return; }
    if(n < 0x1fffffull){ fputc((int)(0x20u|(n>>16)),f); put_u16be(f,(u16)n); return; }
    if(n < 0x0fffffffull){ put_u32be(f,(u32)(0x10000000u|n)); return; }
    put_u64be(f, 0x0100000000000000ull | n);
}

/* Segment and Cluster are written with an unknown size so the file stays
   streamable and needs no seek-back fixups. */
static void ebml_unknown_size(FILE *f){
    static const u8 u[8] = {0x01,0xff,0xff,0xff,0xff,0xff,0xff,0xff};
    fwrite(u,1,sizeof(u),f);
}

/* --- EBML primitives into a growable buffer, for nested masters --- */

typedef struct { u8 *p; size_t n, cap; } MemBuf;

static int mb_put(MemBuf *b, const void *p, size_t n){
    if(b->n + n > b->cap){
        size_t cap = b->cap ? b->cap*2 : 256;
        while(cap < b->n+n) cap *= 2;
        u8 *q = (u8*)realloc(b->p,cap);
        if(!q) return 0;
        b->p=q; b->cap=cap;
    }
    memcpy(b->p+b->n,p,n);
    b->n += n;
    return 1;
}
static int mb_u8(MemBuf *b, u8 v){ return mb_put(b,&v,1); }
static int mb_u16le(MemBuf *b, u16 v){ u8 x[2]={(u8)v,(u8)(v>>8)}; return mb_put(b,x,2); }
static int mb_u32le(MemBuf *b, u32 v){ return mb_u16le(b,(u16)v) && mb_u16le(b,(u16)(v>>16)); }
static int mb_u32be(MemBuf *b, u32 v){ u8 x[4]={(u8)(v>>24),(u8)(v>>16),(u8)(v>>8),(u8)v}; return mb_put(b,x,4); }

static int mb_id(MemBuf *b, u32 id){
    if(id > 0x00ffffffu) return mb_u32be(b,id);
    if(id > 0x0000ffffu){ u8 x[3]={(u8)(id>>16),(u8)(id>>8),(u8)id}; return mb_put(b,x,3); }
    if(id > 0x000000ffu){ u8 x[2]={(u8)(id>>8),(u8)id}; return mb_put(b,x,2); }
    return mb_u8(b,(u8)id);
}

static int mb_size(MemBuf *b, u64 n){
    if(n < 0x7full) return mb_u8(b,(u8)(0x80u|n));
    if(n < 0x3fffull){ u16 v=(u16)(0x4000u|n); u8 x[2]={(u8)(v>>8),(u8)v}; return mb_put(b,x,2); }
    if(n < 0x1fffffull){ u8 x[3]={(u8)(0x20u|(n>>16)),(u8)(n>>8),(u8)n}; return mb_put(b,x,3); }
    return mb_u32be(b,(u32)(0x10000000u|n));
}

static int mb_elem(MemBuf *b, u32 id, const void *p, size_t n){
    return mb_id(b,id) && mb_size(b,n) && mb_put(b,p,n);
}

static int mb_uint(MemBuf *b, u32 id, u64 v){
    u8 x[8]; size_t n=1;
    for(int i=0;i<8;i++) x[i]=(u8)(v >> ((7-i)*8));
    while(n<8 && x[8-n-1]!=0) n++;
    return mb_elem(b,id,x+8-n,n);
}

static int mb_float64(MemBuf *b, u32 id, double d){
    union { double d; u64 u; } u; u.d=d;
    u8 x[8];
    for(int i=0;i<8;i++) x[i]=(u8)(u.u >> ((7-i)*8));
    return mb_elem(b,id,x,sizeof(x));
}

static int mb_str(MemBuf *b, u32 id, const char *s){ return mb_elem(b,id,s,strlen(s)); }
static int mb_master(MemBuf *b, u32 id, const MemBuf *child){
    return mb_id(b,id) && mb_size(b,child->n) && mb_put(b,child->p,child->n);
}

static void file_elem(FILE *f, u32 id, const MemBuf *b){
    ebml_id(f,id); ebml_size(f,b->n); fwrite(b->p,1,b->n,f);
}

static void file_uint(FILE *f, u32 id, u64 v){
    u8 x[8]; size_t n=1;
    for(int i=0;i<8;i++) x[i]=(u8)(v >> ((7-i)*8));
    while(n<8 && x[8-n-1]!=0) n++;
    ebml_id(f,id); ebml_size(f,n); fwrite(x+8-n,1,n,f);
}

static int write_header(MediaRecorder *r){
    MemBuf ebml={0}, info={0}, tracks={0}, te={0}, video={0}, audio={0}, priv={0};
    int ok=0;

    if(!mb_uint(&ebml,0x4286,1) || !mb_uint(&ebml,0x42F7,1) ||
       !mb_uint(&ebml,0x42F2,4) || !mb_uint(&ebml,0x42F3,8) ||
       !mb_str(&ebml,0x4282,"matroska") || !mb_uint(&ebml,0x4287,4) ||
       !mb_uint(&ebml,0x4285,2)) goto done;
    file_elem(r->f,0x1A45DFA3,&ebml);

    ebml_id(r->f,0x18538067); ebml_unknown_size(r->f);   /* Segment */

    if(!mb_uint(&info,0x2AD7B1,MKV_TIMECODE_SCALE_NS) ||
       !mb_str(&info,0x4D80,"pc98_hle") ||
       !mb_str(&info,0x5741,"pc98_hle ZMBV recorder")) goto done;
    file_elem(r->f,0x1549A966,&info);

    /* BITMAPINFOHEADER codec private for V_MS/VFW/FOURCC ZMBV. */
    if(!mb_u32le(&priv,40u) || !mb_u32le(&priv,r->w) || !mb_u32le(&priv,r->h) ||
       !mb_u16le(&priv,1u) || !mb_u16le(&priv,32u) || !mb_put(&priv,"ZMBV",4) ||
       !mb_u32le(&priv,r->w*r->h*4u) || !mb_u32le(&priv,2835u) ||
       !mb_u32le(&priv,2835u) || !mb_u32le(&priv,0u) || !mb_u32le(&priv,0u)) goto done;

    if(!mb_uint(&video,0xB0,r->w) || !mb_uint(&video,0xBA,r->h)) goto done;
    if(!mb_uint(&te,0xD7,MKV_TRACK_VIDEO) || !mb_uint(&te,0x73C5,MKV_TRACK_VIDEO) ||
       !mb_uint(&te,0x83,1) || !mb_str(&te,0x86,"V_MS/VFW/FOURCC") ||
       !mb_elem(&te,0x63A2,priv.p,priv.n) || !mb_master(&te,0xE0,&video)) goto done;
    if(!mb_master(&tracks,0xAE,&te)) goto done;

    if(r->audio_rate){
        free(te.p); te.p=NULL; te.n=te.cap=0;
        if(!mb_float64(&audio,0xB5,(double)r->audio_rate) ||
           !mb_uint(&audio,0x9F,2) || !mb_uint(&audio,0x6264,16)) goto done;
        if(!mb_uint(&te,0xD7,MKV_TRACK_AUDIO) || !mb_uint(&te,0x73C5,MKV_TRACK_AUDIO) ||
           !mb_uint(&te,0x83,2) || !mb_str(&te,0x86,"A_PCM/INT/LIT") ||
           !mb_master(&te,0xE1,&audio)) goto done;
        if(!mb_master(&tracks,0xAE,&te)) goto done;
    }
    file_elem(r->f,0x1654AE6B,&tracks);
    ok = ferror(r->f)==0;

done:
    free(ebml.p); free(info.p); free(tracks.p); free(te.p);
    free(video.p); free(audio.p); free(priv.p);
    return ok;
}

static int ensure_cluster(MediaRecorder *r, u64 ticks){
    int too_far = ticks < r->cluster_ticks || ticks - r->cluster_ticks > MKV_CLUSTER_MAX_TICKS;
    if(r->cluster_open && !too_far) return ferror(r->f)==0;

    ebml_id(r->f,0x1F43B675); ebml_unknown_size(r->f);
    r->cluster_ticks = ticks;
    file_uint(r->f,0xE7,ticks);
    r->cluster_open = 1;
    return ferror(r->f)==0;
}

static int write_block(MediaRecorder *r, u8 track, u64 ticks, const void *data, size_t bytes){
    if(!ensure_cluster(r,ticks)) return 0;
    i64 rel = (i64)ticks - (i64)r->cluster_ticks;
    if(rel < -32768 || rel > 32767){ rec_err(r,"Matroska timestamp overflow"); return 0; }

    ebml_id(r->f,0xA3);
    ebml_size(r->f,bytes+4u);
    fputc((int)(0x80u|track),r->f);
    put_u16be(r->f,(u16)(i16)rel);
    fputc(MKV_FLAG_KEYFRAME,r->f);
    fwrite(data,1,bytes,r->f);
    return ferror(r->f)==0;
}

MediaRecorder *media_rec_open(const char *path, unsigned w, unsigned h,
                              unsigned audio_rate, double fps){
    if(!path || !*path || !w || !h) return NULL;

    MediaRecorder *r = (MediaRecorder*)calloc(1,sizeof(*r));
    if(!r) return NULL;
    r->w=w; r->h=h;
    r->audio_rate=audio_rate;
    r->fps = fps > 0.0 ? fps : 60.0;

    size_t raw = (size_t)w*h*4u;
    r->zwork = (u8*)malloc(raw);
    r->zcomp_cap = compressBound((uLong)raw);
    r->zcomp = (u8*)malloc(r->zcomp_cap);
    r->f = fopen(path,"wb");
    if(!r->zwork || !r->zcomp || !r->f || !write_header(r)){
        media_rec_close(r);
        return NULL;
    }
    return r;
}

int media_rec_video(MediaRecorder *r, const u32 *rgb){
    if(!r || !rgb) return 0;

    size_t pixels = (size_t)r->w * r->h;
    for(size_t i=0;i<pixels;i++){
        u32 p = rgb[i];
        r->zwork[i*4+0] = (u8)p;          /* ZMBV 32bpp is B,G,R,X */
        r->zwork[i*4+1] = (u8)(p>>8);
        r->zwork[i*4+2] = (u8)(p>>16);
        r->zwork[i*4+3] = 0;
    }

    uLongf comp_len = (uLongf)r->zcomp_cap;
    if(compress2(r->zcomp,&comp_len,r->zwork,(uLong)(pixels*4u),6)!=Z_OK){
        rec_err(r,"ZMBV deflate failed");
        return 0;
    }

    size_t packet_len = ZMBV_HEADER_BYTES + (size_t)comp_len;
    u8 *packet = (u8*)malloc(packet_len);
    if(!packet){ rec_err(r,"out of memory writing frame"); return 0; }
    packet[0]=ZMBV_KEYFRAME;
    packet[1]=0; packet[2]=1;             /* version 0.1 */
    packet[3]=1;                          /* zlib compression */
    packet[4]=ZMBV_FMT_32BPP;
    packet[5]=ZMBV_BLOCK; packet[6]=ZMBV_BLOCK;
    memcpy(packet+ZMBV_HEADER_BYTES,r->zcomp,comp_len);

    u64 ticks = (u64)((double)r->video_frames * (double)MKV_TICKS_PER_SECOND / r->fps);
    int ok = write_block(r,MKV_TRACK_VIDEO,ticks,packet,packet_len);
    free(packet);
    if(!ok) rec_err(r,"failed to write video block");
    else r->video_frames++;
    return ok;
}

int media_rec_audio(MediaRecorder *r, const s16 *interleaved, unsigned frames){
    if(!r || !r->audio_rate) return 1;
    if(!interleaved || !frames) return 1;

    u64 ticks = (r->audio_frames * MKV_TICKS_PER_SECOND) / r->audio_rate;
    if(!write_block(r,MKV_TRACK_AUDIO,ticks,interleaved,(size_t)frames*2u*sizeof(s16))){
        rec_err(r,"failed to write audio block");
        return 0;
    }
    r->audio_frames += frames;
    return 1;
}

void media_rec_close(MediaRecorder *r){
    if(!r) return;
    if(r->f) fclose(r->f);
    free(r->zwork);
    free(r->zcomp);
    free(r);
}
