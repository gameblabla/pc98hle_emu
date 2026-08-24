#include "host/dbg.h"
#include "host/media.h"
#include "host/json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check(int ok, const char *what){
    if(ok) return;
    fprintf(stderr,"FAIL: %s\n",what);
    failures++;
}

static void check_disasm(const u8 *code, unsigned len, enum DbgBits bits, const char *expect){
    u8 mem[64];
    memset(mem,0,sizeof(mem));
    memcpy(mem,code,len);

    DbgInsn insn;
    unsigned n = dbg_disasm(mem,sizeof(mem),0,bits,&insn);
    if(n == len && strcmp(insn.text,expect) == 0) return;
    fprintf(stderr,"FAIL: disasm got \"%s\" (%u bytes), want \"%s\" (%u)\n",insn.text,n,expect,len);
    failures++;
}

static void check_asm(const char *line, enum DbgBits bits, const u8 *expect, unsigned len){
    u8 out[16];
    char err[128] = "";
    unsigned n = dbg_asm(line,0,bits,out,sizeof(out),err,sizeof(err));
    if(n == len && memcmp(out,expect,len) == 0) return;
    fprintf(stderr,"FAIL: asm \"%s\" produced %u bytes (%s)\n",line,n,err);
    failures++;
}

static void test_disasm(void){
    check_disasm((const u8[]){0x90},1,DBG_BITS_16,"nop");
    check_disasm((const u8[]){0xCD,0x21},2,DBG_BITS_16,"int 0x21");
    check_disasm((const u8[]){0xB8,0x34,0x12},3,DBG_BITS_16,"mov ax, 0x1234");
    check_disasm((const u8[]){0xB8,0x78,0x56,0x34,0x12},5,DBG_BITS_32,"mov eax, 0x12345678");
    check_disasm((const u8[]){0x8B,0x36,0xB2,0x0C},4,DBG_BITS_16,"mov si, [0xcb2]");
    check_disasm((const u8[]){0x2E,0xFF,0x17},3,DBG_BITS_16,"call cs:[bx]");
    check_disasm((const u8[]){0xD1,0xE3},2,DBG_BITS_16,"shl bx, 1");
    check_disasm((const u8[]){0x13,0x95,0x13,0xE1},4,DBG_BITS_16,"adc dx, [di-0x1eed]");
    check_disasm((const u8[]){0xF3,0xA4},2,DBG_BITS_16,"rep movsb");
    check_disasm((const u8[]){0x0F,0xB6,0xC3},3,DBG_BITS_32,"movzx eax, bl");
    check_disasm((const u8[]){0x66,0xB8,0x34,0x12},4,DBG_BITS_32,"mov ax, 0x1234");
    /* A relative branch resolves against the address after the instruction. */
    check_disasm((const u8[]){0x74,0x0E},2,DBG_BITS_16,"je 0x10");
}

static void test_asm(void){
    check_asm("nop",DBG_BITS_16,(const u8[]){0x90},1);
    check_asm("int 0x21",DBG_BITS_16,(const u8[]){0xCD,0x21},2);
    check_asm("int 3",DBG_BITS_16,(const u8[]){0xCC},1);
    check_asm("mov ax, 0x1234",DBG_BITS_16,(const u8[]){0xB8,0x34,0x12},3);
    check_asm("mov eax, 0x12345678",DBG_BITS_32,(const u8[]){0xB8,0x78,0x56,0x34,0x12},5);
    check_asm("mov al, bl",DBG_BITS_16,(const u8[]){0x88,0xD8},2);
    check_asm("push bp",DBG_BITS_16,(const u8[]){0x55},1);
    check_asm("add ax, 4",DBG_BITS_16,(const u8[]){0x83,0xC0,0x04},3);
    check_asm("db 0x90, 0xcc, 0xf4",DBG_BITS_16,(const u8[]){0x90,0xCC,0xF4},3);

    char err[128] = "";
    u8 out[16];
    check(dbg_asm("xyzzy ax",0,DBG_BITS_16,out,sizeof(out),err,sizeof(err)) == 0,
          "unknown mnemonic is rejected");
    check(err[0] != 0,"rejection reports a reason");
}

/* Assembling then disassembling must land back on the same text. */
static void test_roundtrip(void){
    static const char *LINES[] = {"nop","int 0x21","mov ax, 0x1234","mov al, bl","push bp","cmp bx, 0x1234"};
    for(size_t i=0;i<sizeof(LINES)/sizeof(LINES[0]);i++){
        u8 code[16];
        char err[128] = "";
        unsigned n = dbg_asm(LINES[i],0,DBG_BITS_16,code,sizeof(code),err,sizeof(err));
        if(!n){ fprintf(stderr,"FAIL: could not assemble %s\n",LINES[i]); failures++; continue; }
        check_disasm(code,n,DBG_BITS_16,LINES[i]);
    }
}

static void test_coverage(void){
    check(dbg_cov_enable(1024),"coverage map allocates");
    check(dbg_cov_bytes() == 0,"coverage starts empty");
    dbg_cov_mark(16,4);
    dbg_cov_mark(16,4);            /* re-marking must not double count */
    check(dbg_cov_bytes() == 4,"coverage counts each byte once");
    dbg_cov_mark(1020,16);         /* clipped at the end of the map */
    check(dbg_cov_bytes() == 8,"coverage clips past the map end");
    dbg_cov_disable();
    check(!dbg_cov_active(),"coverage disables");
}

static void test_png(void){
    const unsigned w = 4, h = 2;
    u32 rgb[8];
    for(unsigned i=0;i<w*h;i++) rgb[i] = 0x112233u + i;

    const char *path = "tests/.dbg_test.png";
    check(media_write_png(path,rgb,w,h),"PNG writes");

    FILE *f = fopen(path,"rb");
    check(f != NULL,"PNG file exists");
    if(f){
        u8 sig[8];
        check(fread(sig,1,sizeof(sig),f) == sizeof(sig),"PNG has a header");
        check(memcmp(sig,"\x89PNG\r\n\x1a\n",8) == 0,"PNG signature is correct");
        fclose(f);
    }
    remove(path);
}

static void test_json(void){
    JsonVal *v = json_parse("{\"a\":1,\"b\":\"x\\ny\",\"c\":{\"d\":true},\"e\":[1,2]}");
    check(v != NULL,"JSON parses");
    check(json_num(v,"a",0) == 1,"JSON number");
    check(strcmp(json_str(v,"b",""),"x\ny") == 0,"JSON string escapes");
    check(json_num(json_get(v,"c"),"d",0) == 1,"JSON nested bool");
    check(json_get(v,"e") && json_get(v,"e")->type == JSON_ARR,"JSON array");
    check(json_str(v,"missing",NULL) == NULL,"JSON missing key");
    json_free(v);
}

int main(void){
    test_disasm();
    test_asm();
    test_roundtrip();
    test_coverage();
    test_png();
    test_json();

    if(failures){
        fprintf(stderr,"%d failure(s)\n",failures);
        return 1;
    }
    printf("dbg_test: all checks passed\n");
    return 0;
}
