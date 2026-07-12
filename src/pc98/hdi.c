#include "pc98/hdi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

int hdi_mount(HDI*h,const char*path){
    memset(h,0,sizeof(*h));
    h->fp=fopen(path,"rb"); if(!h->fp)return 0;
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

HDIFile*hdi_find(HDI*h,const char*dos_path){
    char tmp[HDI_MAX_PATH]; const char*p=dos_path;
    while(*p=='\\'||*p=='/'||(*p&&p[1]==':')){ if(p[1]==':')p+=2; else p++; }
    snprintf(tmp,sizeof(tmp),"%s",p);
    for(char*q=tmp;*q;q++)if(*q=='/')*q='\\';
    for(int i=0;i<h->count;i++) if(name_eq(h->files[i].path,tmp)) return &h->files[i];
    return NULL;
}

void hdi_list(HDI*h){
    fprintf(stderr,"HDI FAT mounted: base=%u, %u-byte sectors, %u files, streaming image I/O\n",h->base,h->bps,h->count);
    for(int i=0;i<h->count&&i<32;i++)fprintf(stderr,"  %-40s %8u %s\n",h->files[i].path,h->files[i].size,(h->files[i].attr&0x10)?"<DIR>":"");
}
