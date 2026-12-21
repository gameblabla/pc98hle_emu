#include "pc98/hdi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

static u16 rd16(const u8*p){return (u16)(p[0]|(p[1]<<8));}
static u32 rd32(const u8*p){return (u32)p[0]|((u32)p[1]<<8)|((u32)p[2]<<16)|((u32)p[3]<<24);} 

static int name_eq(const char*a,const char*b){
    while(*a&&*b){
        char ca=*a++, cb=*b++;
        if(ca=='/')ca='\\'; if(cb=='/')cb='\\';
        ca=(char)toupper((unsigned char)ca); cb=(char)toupper((unsigned char)cb);
        if(ca!=cb)return 0;
    }
    return *a==0&&*b==0;
}

static int hdi_read_at(HDI*h,u32 off,u8*dst,u32 len){
    if(!h->fp) return 0;
    if((u64)off + len > (u64)h->image_size) return 0;
    if(fseek(h->fp,(long)off,SEEK_SET)!=0) return 0;
    return fread(dst,1,len,h->fp)==len;
}

static void dos83(char *out,const u8*e){
    char n[9],x[4]; memcpy(n,e,8); n[8]=0; memcpy(x,e+8,3); x[3]=0;
    for(int i=7;i>=0&&n[i]==' ';i--)n[i]=0;
    for(int i=2;i>=0&&x[i]==' ';i--)x[i]=0;
    if(x[0]) snprintf(out,13,"%s.%s",n,x); else snprintf(out,13,"%s",n);
}

static u16 next_cluster(HDI*h,u16 c){
    if(!h->fat) return 0xffffu;
    if(h->fat12){
        u32 o=c+c/2;
        if(o+1>=h->fat_size) return 0xfffu;
        u16 v=(u16)(h->fat[o]|(h->fat[o+1]<<8));
        return (c&1)?(v>>4):(v&0xfff);
    }
    u32 o=(u32)c*2u;
    if(o+1>=h->fat_size) return 0xffffu;
    return rd16(h->fat+o);
}

int hdi_read_file(HDI*h,const HDIFile*f,u32 pos,u8*dst,u32 len){
    if(!f || !dst) return -1;
    if(pos>=f->size || len==0) return 0;
    if(pos+len>f->size) len=f->size-pos;
    if(f->data){ memcpy(dst,f->data+pos,len); return (int)len; }
    if(!h || !h->fp || f->cluster<2) return -1;

    u32 cluster_bytes=(u32)h->bps*h->spc;
    if(!cluster_bytes) return -1;
    u32 skip=pos/cluster_bytes;
    u32 in_cluster=pos%cluster_bytes;
    u16 cl=f->cluster;
    for(u32 i=0;i<skip;i++){
        cl=next_cluster(h,cl);
        if(cl<2 || cl>=(h->fat12?0xff8:0xfff8)) return 0;
    }
    u32 done=0;
    while(done<len && cl>=2 && cl<(h->fat12?0xff8:0xfff8)){
        u32 take=cluster_bytes-in_cluster;
        if(take>len-done) take=len-done;
        u32 off=h->data_off+(u32)(cl-2)*cluster_bytes+in_cluster;
        if(!hdi_read_at(h,off,dst+done,take)) break;
        done+=take;
        in_cluster=0;
        if(done<len) cl=next_cluster(h,cl);
    }
    return (int)done;
}

int hdi_read_file_all(HDI*h,const HDIFile*f,u8**out,u32*out_len){
    if(!out || !f) return 0;
    *out=NULL; if(out_len) *out_len=0;
    u32 size=f->size;
    u8*buf=(u8*)malloc(size?size:1);
    if(!buf) return 0;
    int got=hdi_read_file(h,f,0,buf,size);
    if(got<0){ free(buf); return 0; }
    *out=buf; if(out_len) *out_len=(u32)got;
    return 1;
}

static int read_chain_buf(HDI*h,u16 cl,u8**out,u32 size_limit){
    u32 cluster_bytes=(u32)h->bps*h->spc;
    u32 cap=size_limit?size_limit:cluster_bytes;
    u8*buf=(u8*)malloc(cap?cap:1); if(!buf)return 0;
    u32 n=0; int guard=0;
    while(cl>=2 && cl<(h->fat12?0xff8:0xfff8) && guard++<65536){
        if(n+cluster_bytes>cap){
            cap=n+cluster_bytes;
            u8*nb=(u8*)realloc(buf,cap); if(!nb){free(buf);return 0;} buf=nb;
        }
        u32 off=h->data_off+(u32)(cl-2)*cluster_bytes;
        if(!hdi_read_at(h,off,buf+n,cluster_bytes)) break;
        n+=cluster_bytes;
        if(size_limit && n>=size_limit){ n=size_limit; break; }
        cl=next_cluster(h,cl);
    }
    *out=buf; return (int)n;
}

static void add_file(HDI*h,const char*dir,const u8*e){
    if(h->count>=HDI_MAX_FILES)return;
    char n[16]; dos83(n,e);
    HDIFile*f=&h->files[h->count++]; memset(f,0,sizeof(*f));
    if(dir&&dir[0]) snprintf(f->path,sizeof(f->path),"%s\\%s",dir,n); else snprintf(f->path,sizeof(f->path),"%s",n);
    f->attr=e[11]; f->cluster=rd16(e+26); f->size=rd32(e+28); f->data=NULL;
}

static void scan_dir(HDI*h,const char*dir,u8*buf,u32 len,int depth){
    if(depth>8)return;
    int start=h->count;
    for(u32 o=0;o+32<=len;o+=32){
        u8*e=buf+o;
        if(e[0]==0)break;
        if(e[0]==0xe5 || (e[11]&0x08) || (e[11]&0x0f)==0x0f)continue;
        char n[16]; dos83(n,e);
        if(!strcmp(n,".")||!strcmp(n,".."))continue;
        add_file(h,dir,e);
    }
    for(int i=start;i<h->count;i++){
        HDIFile*f=&h->files[i];
        if((f->attr&0x10)&&f->cluster>=2){
            u8*d=NULL; int got=read_chain_buf(h,f->cluster,&d,0);
            if(got>0){ scan_dir(h,f->path,d,(u32)got,depth+1); free(d); }
        }
    }
}

static int valid_bpb(const u8*s){
    u16 bps=rd16(s+11); u8 spc=s[13]; u16 res=rd16(s+14); u8 fats=s[16]; u16 root=rd16(s+17); u16 spf=rd16(s+22);
    if(!(bps==512||bps==1024||bps==2048||bps==4096)) return 0;
    if(!spc || !res || !fats || !root || !spf) return 0;
    if((spc & (spc-1)) != 0) return 0;
    return 1;
}

/* Virtual98 .FDD (VFD1.00): a table of 12-byte sector records at 0xDC,
   each pointing at its data or carrying a fill byte, ends before the first
   sector's data.  Lay the sectors out in CHS order in a temporary file so
   the FAT code below reads it like any flat image.
     record: +0 track, +1 head, +2 sector, +3 size (128<<n), +4 fill,
             +8 data offset (0xFFFFFFFF: whole sector is the fill byte) */
enum {
    VFD_TABLE_OFF = 0xDC,
    VFD_TABLE_END = 0xC3FC,
    VFD_ENTRY_BYTES = 12,
    VFD_MAX_TRACKS = 85,
    VFD_MAX_HEADS = 2,
    VFD_NO_DATA = 0xffffffffu
};

static FILE *vfd_flatten(FILE *src){
    u8 sig[5];
    if(fread(sig,1,5,src)!=5 || memcmp(sig,"VFD1.",5)!=0) return NULL;

    u8 table[VFD_TABLE_END];
    fseek(src,0,SEEK_SET);
    size_t have=fread(table,1,sizeof(table),src);
    u32 stop=VFD_TABLE_END;
    u32 secsz=0, spt=0, tracks=0;

    /* First pass: geometry from the data sectors (track 0 side 0 is often
       128-byte FM; the rest of the disk decides). */
    for(u32 o=VFD_TABLE_OFF; o+VFD_ENTRY_BYTES<=stop && o+VFD_ENTRY_BYTES<=have; o+=VFD_ENTRY_BYTES){
        const u8 *e=table+o;
        if(e[0]>=VFD_MAX_TRACKS || e[1]>=VFD_MAX_HEADS || e[2]==0) continue;
        u32 doff=rd32(e+8);
        if(doff!=VFD_NO_DATA && doff<stop) stop=doff;
        u32 sz=128u<<(e[3]&7);
        if(sz>secsz) secsz=sz;
        if(e[2]>spt) spt=e[2];
        if(e[0]+1u>tracks) tracks=e[0]+1u;
    }
    if(!secsz || !spt || !tracks) return NULL;

    FILE *out=tmpfile();
    if(!out) return NULL;
    u8 *sec=(u8*)malloc(secsz);
    if(!sec){ fclose(out); return NULL; }

    /* Second pass: place each sector, padded to the disk's sector size. */
    for(u32 o=VFD_TABLE_OFF; o+VFD_ENTRY_BYTES<=stop; o+=VFD_ENTRY_BYTES){
        const u8 *e=table+o;
        if(e[0]>=VFD_MAX_TRACKS || e[1]>=VFD_MAX_HEADS || e[2]==0 || e[2]>spt) continue;
        u32 sz=128u<<(e[3]&7), doff=rd32(e+8);
        memset(sec,0,secsz);
        if(doff==VFD_NO_DATA) memset(sec,e[4],sz);
        else { fseek(src,(long)doff,SEEK_SET); if(fread(sec,1,sz,src)!=sz) continue; }
        u32 lba=((u32)e[0]*VFD_MAX_HEADS+e[1])*spt+(e[2]-1u);
        fseek(out,(long)(lba*secsz),SEEK_SET);
        fwrite(sec,1,secsz,out);
    }
    free(sec);
    fflush(out);
    return out;
}

int hdi_mount(HDI*h,const char*path){
    memset(h,0,sizeof(*h));
    h->fp=fopen(path,"rb"); if(!h->fp)return 0;
    FILE *flat=vfd_flatten(h->fp);
    if(flat){ fclose(h->fp); h->fp=flat; }
    fseek(h->fp,0,SEEK_SET);
    snprintf(h->image_path,sizeof(h->image_path),"%s",path);
    fseek(h->fp,0,SEEK_END); h->image_size=(size_t)ftell(h->fp); fseek(h->fp,0,SEEK_SET);

    u8 s[512];
    for(u32 off=0; off+512<h->image_size && off<131072; off+=512){
        if(!hdi_read_at(h,off,s,512)) break;
        if(!valid_bpb(s)) continue;
        u16 bps=rd16(s+11); u8 spc=s[13]; u16 res=rd16(s+14); u8 fats=s[16]; u16 root=rd16(s+17); u16 spf=rd16(s+22);
        u16 total16=rd16(s+19); u32 total=total16?total16:rd32(s+32);
        u32 root_secs=((u32)root*32u+bps-1u)/bps;
        u32 fat_off=off+(u32)res*bps;
        u32 root_off=off+(u32)(res+fats*spf)*bps;
        u32 data_off=root_off+root_secs*bps;
        if(total==0 || data_off>h->image_size || fat_off+(u32)spf*bps>h->image_size) continue;
        u32 data_secs=total-(res+fats*spf+root_secs);
        u32 clusters=data_secs/spc;

        h->base=off; h->bps=bps; h->spc=spc; h->reserved=res; h->fats=fats; h->root_entries=root; h->spf=spf;
        h->fat_off=fat_off; h->fat_size=(u32)spf*bps; h->root_off=root_off; h->data_off=data_off;
        h->total_sectors=total; h->fat12=clusters<4085;
        h->fat=(u8*)malloc(h->fat_size); if(!h->fat){ hdi_unmount(h); return 0; }
        if(!hdi_read_at(h,h->fat_off,h->fat,h->fat_size)){ hdi_unmount(h); return 0; }
        u32 root_len=(u32)root*32u;
        u8*rootbuf=(u8*)malloc(root_len?root_len:1); if(!rootbuf){ hdi_unmount(h); return 0; }
        if(!hdi_read_at(h,h->root_off,rootbuf,root_len)){ free(rootbuf); hdi_unmount(h); return 0; }
        scan_dir(h,"",rootbuf,root_len,0); free(rootbuf);
        return 1;
    }
    hdi_unmount(h); return 0;
}

void hdi_unmount(HDI*h){
    for(int i=0;i<h->count;i++) free(h->files[i].data);
    free(h->fat);
    if(h->fp) fclose(h->fp);
    memset(h,0,sizeof(*h));
}

enum { DOS_BASE_MAX = 8, DOS_EXT_MAX = 3, HDI_ATTR_DIR = 0x10 };

/* DOS parses every path component into an 8.3 FCB name and silently drops
   what does not fit: "GAMEEXE.INI1" opens GAMEEXE.INI, "LONGFILENAME.TXT"
   opens LONGFILE.TXT.  Trailing blanks go too. */
static void dos_canon(char *out, size_t cap, const char *in){
    size_t o=0;
    while(*in && o+1<cap){
        size_t base=0, ext=0; int dot=0;
        for(; *in && *in!='\\' && *in!='/'; in++){
            char c=*in;
            if(c=='.' && !dot && base){ dot=1; if(o+1<cap) out[o++]='.'; continue; }
            if(c==' ') continue;
            if(dot ? ext++>=DOS_EXT_MAX : base++>=DOS_BASE_MAX) continue;
            if(o+1<cap) out[o++]=c;
        }
        if(o && out[o-1]=='.') o--;
        if(*in && o+1<cap){ out[o++]='\\'; in++; }
    }
    out[o]=0;
}

HDIFile*hdi_find(HDI*h,const char*dos_path){
    char tmp[HDI_MAX_PATH]; const char*p=dos_path;
    while(*p=='\\'||*p=='/'||(*p&&p[1]==':')){ if(p[1]==':')p+=2; else p++; }
    dos_canon(tmp,sizeof(tmp),p);
    for(int i=0;i<h->count;i++) if(name_eq(h->files[i].path,tmp)) return &h->files[i];
    return NULL;
}

/* A directory exists when the disk lists it or holds a file below it; the
   root always does.  E.g. "NS\\GAME.COM" proves "\\NS". */
int hdi_has_dir(HDI *h, const char *dos_path){
    char dir[HDI_MAX_PATH];
    const char *p=dos_path;
    if(*p && p[1]==':'){
        p+=2;
    }
    while(*p=='\\' || *p=='/'){
        p++;
    }
    dos_canon(dir,sizeof(dir),p);

    size_t len=strlen(dir);
    if(len && dir[len-1]=='\\'){
        dir[--len]=0;
    }
    if(!len){
        return 1;
    }

    for(int i=0;i<h->count;i++){
        const HDIFile *f=&h->files[i];
        if(name_eq(f->path,dir)){
            return (f->attr&HDI_ATTR_DIR)!=0;
        }
        if(strlen(f->path)>len && f->path[len]=='\\' && strncasecmp(f->path,dir,len)==0){
            return 1;
        }
    }
    return 0;
}

/* DOS wildcard match on the last path component ('?' one character, '*' any
   run), as FindFirst compares names: "M.???" matches M.EXE, not MSZ.COM. */
static const char *last_name(const char *p){
    const char *s1=strrchr(p,'\\');
    const char *s2=strrchr(p,'/');
    const char *s=s1>s2?s1:s2;
    return s ? s+1 : p;
}

static int name_match(const char *pat, const char *name){
    const char *p=last_name(pat);
    const char *n=last_name(name);
    const char *star=NULL;
    const char *retry=NULL;
    while(*n){
        if(*p=='?' || toupper((unsigned char)*p)==toupper((unsigned char)*n)){
            p++;
            n++;
            continue;
        }
        if(*p=='*'){
            star=p++;
            retry=n;
            continue;
        }
        if(star){
            p=star+1;
            n=++retry;
            continue;
        }
        return 0;
    }
    while(*p=='*'){
        p++;
    }
    return *p==0;
}

/* The first file at index from or later matching pattern, or -1. */
int hdi_search(HDI *h, const char *pattern, int from){
    for(int i=from<0?0:from;i<h->count;i++){
        if(h->files[i].path[0] && name_match(pattern,h->files[i].path)){
            return i;
        }
    }
    return -1;
}

void hdi_list(HDI*h){
    fprintf(stderr,"HDI FAT mounted: base=%u, %u-byte sectors, %u files, streaming image I/O\n",h->base,h->bps,h->count);
    for(int i=0;i<h->count&&i<32;i++)fprintf(stderr,"  %-40s %8u %s\n",h->files[i].path,h->files[i].size,(h->files[i].attr&0x10)?"<DIR>":"");
}

/* Writes never reach the image: a written file is copied into RAM the first
   time and lives there until the disk is unmounted.  Enough for titles that
   create their save files at startup. */
static int ram_reserve(HDI*h,HDIFile*f,u32 need){
    if(!f->data){
        u32 cap=f->size>need?f->size:need;
        u8*buf=(u8*)calloc(1,cap?cap:1);
        if(!buf) return 0;
        if(f->size && hdi_read_file(h,f,0,buf,f->size)!=(int)f->size){ free(buf); return 0; }
        f->data=buf; f->cap=cap?cap:1;
    }
    if(need<=f->cap) return 1;
    u32 cap=f->cap*2u>need?f->cap*2u:need;
    u8*nb=(u8*)realloc(f->data,cap);
    if(!nb) return 0;
    memset(nb+f->cap,0,cap-f->cap);
    f->data=nb; f->cap=cap;
    return 1;
}

HDIFile*hdi_create(HDI*h,const char*dos_path){
    HDIFile*f=hdi_find(h,dos_path);
    if(f){
        if(!ram_reserve(h,f,1)) return NULL;
        f->size=0;
        return f;
    }
    if(h->count>=HDI_MAX_FILES) return NULL;

    const char*p=dos_path;
    while(*p=='\\'||*p=='/'||(*p&&p[1]==':')){ if(p[1]==':')p+=2; else p++; }
    f=&h->files[h->count++];
    memset(f,0,sizeof(*f));
    dos_canon(f->path,sizeof(f->path),p);
    for(char*q=f->path;*q;q++) *q=(char)toupper((unsigned char)*q);
    f->attr=0x20;
    if(!ram_reserve(h,f,1)){ h->count--; return NULL; }
    return f;
}

int hdi_write_file(HDI*h,HDIFile*f,u32 pos,const u8*src,u32 len){
    if(!f) return -1;
    if(!ram_reserve(h,f,pos+len)) return -1;
    memcpy(f->data+pos,src,len);
    if(pos+len>f->size) f->size=pos+len;
    return (int)len;
}
