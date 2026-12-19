/* Disk layer: Virtual98 .FDD images, DOS 8.3 name truncation, RAM writes. */
#include "pc98/hdi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum {
    SEC = 512, SPT = 8, HEADS = 2, TRACKS = 4,
    SECTORS = SPT * HEADS * TRACKS,
    VFD_TABLE = 0xDC, VFD_ENTRY = 12, VFD_DATA = 0xC3FC
};

static int failures;

#define CHECK(c) do { if(!(c)){ fprintf(stderr,"FAIL %s:%d %s\n",__FILE__,__LINE__,#c); failures++; } } while(0)

static void put16(unsigned char *p, unsigned v){ p[0]=(unsigned char)v; p[1]=(unsigned char)(v>>8); }
static void put32(unsigned char *p, unsigned v){ put16(p,v&0xffff); put16(p+2,v>>16); }

/* FAT12: boot, one FAT, a 16-entry root, then data.  One file, GAMEEXE.INI,
   holding "hello" in cluster 2. */
static void make_fat(unsigned char *img){
    memset(img,0,SECTORS*SEC);
    unsigned char *b=img;
    b[0]=0xEB; b[1]=0x3C; b[2]=0x90;
    put16(b+11,SEC); b[13]=1; put16(b+14,1); b[16]=1; put16(b+17,16);
    put16(b+19,SECTORS); b[21]=0xFE; put16(b+22,1);

    unsigned char *fat=img+SEC;
    fat[0]=0xFE; fat[1]=0xFF; fat[2]=0xFF;
    fat[3]=0xFF; fat[4]=0x0F;                      /* cluster 2: end of chain */

    unsigned char *root=img+2*SEC;
    memcpy(root,"GAMEEXE INI",11); root[11]=0x20;
    put16(root+26,2); put32(root+28,5);

    memcpy(img+3*SEC,"hello",5);                   /* data starts after root */
}

/* Wraps a flat image as VFD1.00: track 0 side 0 sector 2 as a fill record
   (all zero), every other sector with data, in a scrambled order. */
static const char *write_vfd(const unsigned char *img){
    static char path[64];
    snprintf(path,sizeof(path),"/tmp/hdi_test_%d.fdd",(int)getpid());
    FILE *f=fopen(path,"wb");
    if(!f) return NULL;

    unsigned char *hdr=calloc(1,VFD_DATA);
    memcpy(hdr,"VFD1.00",7);
    unsigned data=VFD_DATA;
    for(int i=0;i<SECTORS;i++){
        int lba=(i*5)%SECTORS;                     /* 5 is coprime to 64 */
        unsigned char *e=hdr+VFD_TABLE+i*VFD_ENTRY;
        e[0]=(unsigned char)(lba/(SPT*HEADS));
        e[1]=(unsigned char)((lba/SPT)%HEADS);
        e[2]=(unsigned char)(lba%SPT+1);
        e[3]=2;                                    /* 128 << 2 = 512 */
        int empty=1;
        for(int k=0;k<SEC;k++) if(img[lba*SEC+k]){ empty=0; break; }
        if(empty){ e[4]=0; put32(e+8,0xffffffffu); continue; }
        e[4]=0xFF;
        put32(e+8,data);
        data+=SEC;
    }
    fwrite(hdr,1,VFD_DATA,f);
    for(int i=0;i<SECTORS;i++){
        const unsigned char *e=hdr+VFD_TABLE+i*VFD_ENTRY;
        if(e[4]!=0xFF) continue;
        int lba=(e[0]*HEADS+e[1])*SPT+(e[2]-1);
        fwrite(img+lba*SEC,1,SEC,f);
    }
    free(hdr);
    fclose(f);
    return path;
}

/* FindFirst/FindNext walk only the names matching the pattern: after
   M.EXE, "M.???" must not return MSZ.COM (COMMAND.COM runs what it finds). */
static void test_search(void){
    static HDI h;
    const char *names[]={"V_ANGEL\\KIN.COM","V_ANGEL\\M.EXE","V_ANGEL\\MSZ.COM","V_ANGEL\\M.BAT"};
    memset(&h,0,sizeof(h));
    for(int i=0;i<4;i++) snprintf(h.files[i].path,HDI_MAX_PATH,"%s",names[i]);
    h.count=4;

    int i=hdi_search(&h,"V_ANGEL\\M.???",0);
    CHECK(i==1);
    i=hdi_search(&h,"V_ANGEL\\M.???",i+1);
    CHECK(i==3);
    CHECK(hdi_search(&h,"V_ANGEL\\M.???",i+1)<0);
    CHECK(hdi_search(&h,"*.COM",0)==0);
    CHECK(hdi_search(&h,"*.COM",1)==2);
}

int main(void){
    static unsigned char img[SECTORS*SEC];
    make_fat(img);
    const char *path=write_vfd(img);
    CHECK(path!=NULL);

    static HDI h;
    CHECK(hdi_mount(&h,path));

    /* DOS drops what does not fit 8.3: the game opens "GAMEEXE.INI1". */
    HDIFile *f=hdi_find(&h,"A:GAMEEXE.INI1");
    CHECK(f!=NULL);
    CHECK(hdi_find(&h,"GAMEEXE.INI  ")==f);
    CHECK(hdi_find(&h,"GAMEEXE.IN")==NULL);
    unsigned char buf[8]={0};
    CHECK(f && hdi_read_file(&h,f,0,buf,5)==5 && !memcmp(buf,"hello",5));

    /* A created file reads back what was written; the image is untouched. */
    HDIFile *n=hdi_create(&h,"A:SAVE.DIR1");
    CHECK(n!=NULL);
    CHECK(n && hdi_write_file(&h,n,0,(const unsigned char*)"abc",3)==3);
    CHECK(n && hdi_write_file(&h,n,2,(const unsigned char*)"XYZ",3)==3);
    CHECK(hdi_find(&h,"SAVE.DIR")==n);
    memset(buf,0,sizeof(buf));
    CHECK(n && n->size==5 && hdi_read_file(&h,n,0,buf,5)==5 && !memcmp(buf,"abXYZ",5));

    /* Writing into a file from the image copies it first. */
    CHECK(f && hdi_write_file(&h,f,0,(const unsigned char*)"J",1)==1);
    memset(buf,0,sizeof(buf));
    CHECK(f && hdi_read_file(&h,f,0,buf,5)==5 && !memcmp(buf,"Jello",5));

    hdi_unmount(&h);
    remove(path);
    test_search();
    if(failures){ fprintf(stderr,"hdi_test: %d failures\n",failures); return 1; }
    printf("hdi_test: ok\n");
    return 0;
}
