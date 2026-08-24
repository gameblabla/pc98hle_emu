#include "host/mcp.h"
#include "host/json.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MCP_PROTOCOL_VERSION "2024-11-05"
#define MCP_SERVER_NAME "pc98_hle"
#define MCP_SERVER_VERSION "1.0.0"
#define MCP_LINE_MAX (1u << 20)
#define MCP_DISASM_MAX 256u
#define MCP_MEM_READ_MAX 4096u

/* JSON-RPC error codes we can emit. */
#define RPC_INVALID_PARAMS (-32602)
#define RPC_METHOD_NOT_FOUND (-32601)

typedef struct {
    char *p;
    size_t len, cap;
} Out;

static void out_free(Out *o){ free(o->p); o->p = NULL; o->len = o->cap = 0; }
static void put(Out *o, const char *s){ json_append(&o->p,&o->len,&o->cap,s); }
static void put_quoted(Out *o, const char *s){ json_escape(&o->p,&o->len,&o->cap,s); }

static void put_fmt(Out *o, const char *fmt, ...){
    char buf[512];
    va_list ap;
    va_start(ap,fmt);
    vsnprintf(buf,sizeof(buf),fmt,ap);
    va_end(ap);
    put(o,buf);
}

/* The request id is echoed verbatim; JSON-RPC allows strings or numbers. */
static void put_id(Out *o, const JsonVal *req){
    const JsonVal *id = json_get(req,"id");
    if(!id){ put(o,"null"); return; }
    if(id->type == JSON_STR){ put_quoted(o,id->str); return; }
    put_fmt(o,"%lld",(long long)id->num);
}

static void send_line(const Out *o){
    fwrite(o->p ? o->p : "",1,o->len,stdout);
    fputc('\n',stdout);
    fflush(stdout);
}

static void reply_error(const JsonVal *req, int code, const char *message){
    Out o = {0};
    put(&o,"{\"jsonrpc\":\"2.0\",\"id\":");
    put_id(&o,req);
    put_fmt(&o,",\"error\":{\"code\":%d,\"message\":",code);
    put_quoted(&o,message);
    put(&o,"}}");
    send_line(&o);
    out_free(&o);
}

/* Every tool answers with one text content block. */
static void reply_text(const JsonVal *req, const char *text, int is_error){
    Out o = {0};
    put(&o,"{\"jsonrpc\":\"2.0\",\"id\":");
    put_id(&o,req);
    put(&o,",\"result\":{\"content\":[{\"type\":\"text\",\"text\":");
    put_quoted(&o,text);
    put(&o,"}]");
    put(&o,is_error ? ",\"isError\":true}}" : "}}");
    send_line(&o);
    out_free(&o);
}

static void reply_raw(const JsonVal *req, const char *result_json){
    Out o = {0};
    put(&o,"{\"jsonrpc\":\"2.0\",\"id\":");
    put_id(&o,req);
    put(&o,",\"result\":");
    put(&o,result_json);
    put(&o,"}");
    send_line(&o);
    out_free(&o);
}

/* ---- tool catalogue ---- */

typedef struct {
    const char *name;
    const char *description;
    const char *schema;   /* JSON Schema for the tool arguments */
} McpTool;

static const McpTool TOOLS[] = {
    {"emu_run","Run the machine for N video frames.",
     "{\"type\":\"object\",\"properties\":{\"frames\":{\"type\":\"integer\",\"description\":\"video frames to advance\"}}}"},
    {"emu_step","Execute N single CPU instructions.",
     "{\"type\":\"object\",\"properties\":{\"count\":{\"type\":\"integer\"}}}"},
    {"emu_key","Press a named PC-98 key for the next frame (RETURN, SPACE, Z, X, KP4...).",
     "{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"}},\"required\":[\"name\"]}"},
    {"cpu_regs","Read the CPU register file and flags.",
     "{\"type\":\"object\",\"properties\":{}}"},
    {"disasm","Disassemble instructions at a linear address (default: current PC).",
     "{\"type\":\"object\",\"properties\":{\"addr\":{\"type\":\"integer\"},\"count\":{\"type\":\"integer\"},\"bits\":{\"type\":\"integer\",\"enum\":[16,32]}}}"},
    {"reasm","Assemble one instruction, optionally writing it into guest memory.",
     "{\"type\":\"object\",\"properties\":{\"addr\":{\"type\":\"integer\"},\"text\":{\"type\":\"string\"},\"bits\":{\"type\":\"integer\",\"enum\":[16,32]},\"write\":{\"type\":\"boolean\"}},\"required\":[\"text\"]}"},
    {"mem_read","Read guest memory as hex.",
     "{\"type\":\"object\",\"properties\":{\"addr\":{\"type\":\"integer\"},\"len\":{\"type\":\"integer\"}},\"required\":[\"addr\"]}"},
    {"mem_write","Write hex bytes into guest memory.",
     "{\"type\":\"object\",\"properties\":{\"addr\":{\"type\":\"integer\"},\"hex\":{\"type\":\"string\"}},\"required\":[\"addr\",\"hex\"]}"},
    {"mem_dump","Dump a guest memory range to a host file.",
     "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"addr\":{\"type\":\"integer\"},\"len\":{\"type\":\"integer\"}},\"required\":[\"path\"]}"},
    {"screenshot","Write the current frame to a PNG file.",
     "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"]}"},
    {"record_start","Start ZMBV/Matroska recording to a file.",
     "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"audio\":{\"type\":\"boolean\"}},\"required\":[\"path\"]}"},
    {"record_stop","Stop the active recording.",
     "{\"type\":\"object\",\"properties\":{}}"},
    {"cov_enable","Start recording executed-byte coverage.",
     "{\"type\":\"object\",\"properties\":{}}"},
    {"cov_stats","Report how many guest bytes have executed.",
     "{\"type\":\"object\",\"properties\":{}}"},
    {"cov_save","Write the coverage bitmap (one bit per guest byte) to a file.",
     "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"]}"},
};

static void reply_tools(const JsonVal *req){
    Out o = {0};
    put(&o,"{\"tools\":[");
    for(size_t i=0;i<sizeof(TOOLS)/sizeof(TOOLS[0]);i++){
        if(i) put(&o,",");
        put(&o,"{\"name\":");
        put_quoted(&o,TOOLS[i].name);
        put(&o,",\"description\":");
        put_quoted(&o,TOOLS[i].description);
        put(&o,",\"inputSchema\":");
        put(&o,TOOLS[i].schema);
        put(&o,"}");
    }
    put(&o,"]}");
    reply_raw(req,o.p ? o.p : "{\"tools\":[]}");
    out_free(&o);
}

/* ---- coverage hook ---- */

static Session *g_session;

static void cov_hook(CPUState *cpu){
    DbgInsn insn;
    unsigned len = dbg_disasm(cpu->memory,cpu->memory_size,cpu->regs.eip,
                              g_session ? session_bits(g_session) : DBG_BITS_16,&insn);
    dbg_cov_mark(cpu->regs.eip,len);
}

/* ---- tool dispatch ---- */

static enum DbgBits bits_arg(Session *s, const JsonVal *args){
    double b = json_num(args,"bits",0);
    if(b == 16) return DBG_BITS_16;
    if(b == 32) return DBG_BITS_32;
    return session_bits(s);
}

static int hex_digit(char c){
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void tool_disasm(Session *s, const JsonVal *req, const JsonVal *args){
    u32 addr = (u32)json_num(args,"addr",session_pc(s));
    unsigned count = (unsigned)json_num(args,"count",8);
    if(!count) count = 1;
    if(count > MCP_DISASM_MAX) count = MCP_DISASM_MAX;
    enum DbgBits bits = bits_arg(s,args);

    Out o = {0};
    for(unsigned i=0;i<count;i++){
        DbgInsn insn;
        unsigned len = dbg_disasm(s->m.mem,PC98_MEM_SIZE,addr,bits,&insn);
        char line[192], hex[40] = "";
        for(unsigned b=0;b<len && b<8;b++) snprintf(hex+strlen(hex),sizeof(hex)-strlen(hex),"%02x",insn.bytes[b]);
        snprintf(line,sizeof(line),"%08x  %-16s %s\n",addr,hex,insn.text);
        put(&o,line);
        addr += len;
    }
    reply_text(req,o.p ? o.p : "",0);
    out_free(&o);
}

static void tool_reasm(Session *s, const JsonVal *req, const JsonVal *args){
    const char *text = json_str(args,"text",NULL);
    if(!text){ reply_error(req,RPC_INVALID_PARAMS,"reasm needs 'text'"); return; }

    u32 addr = (u32)json_num(args,"addr",session_pc(s));
    int write = json_num(args,"write",0) != 0;
    u8 bytes[16];
    char err[128] = "";

    unsigned n = dbg_asm(text,addr,bits_arg(s,args),bytes,sizeof(bytes),err,sizeof(err));
    if(!n){ reply_text(req,err[0] ? err : "assembly failed",1); return; }

    char msg[256], hex[48] = "";
    for(unsigned i=0;i<n;i++) snprintf(hex+strlen(hex),sizeof(hex)-strlen(hex),"%02x",bytes[i]);
    if(write && addr + n <= PC98_MEM_SIZE) memcpy(s->m.mem + addr,bytes,n);
    snprintf(msg,sizeof(msg),"%08x %s (%u bytes)%s",addr,hex,n,write ? " written" : "");
    reply_text(req,msg,0);
}

static void tool_mem_read(Session *s, const JsonVal *req, const JsonVal *args){
    u32 addr = (u32)json_num(args,"addr",0);
    unsigned len = (unsigned)json_num(args,"len",64);
    if(addr >= PC98_MEM_SIZE){ reply_error(req,RPC_INVALID_PARAMS,"address out of range"); return; }
    if(!len) len = 1;
    if(len > MCP_MEM_READ_MAX) len = MCP_MEM_READ_MAX;
    if(len > PC98_MEM_SIZE - addr) len = PC98_MEM_SIZE - addr;

    char *hex = (char*)malloc((size_t)len*2u + 1u);
    if(!hex){ reply_error(req,RPC_INVALID_PARAMS,"out of memory"); return; }
    for(unsigned i=0;i<len;i++) snprintf(hex + i*2u,3,"%02x",s->m.mem[addr+i]);
    reply_text(req,hex,0);
    free(hex);
}

static void tool_mem_write(Session *s, const JsonVal *req, const JsonVal *args){
    u32 addr = (u32)json_num(args,"addr",0);
    const char *hex = json_str(args,"hex",NULL);
    if(!hex || addr >= PC98_MEM_SIZE){ reply_error(req,RPC_INVALID_PARAMS,"bad address or hex"); return; }

    unsigned n = 0;
    for(const char *p = hex; p[0] && p[1]; p += 2){
        int hi = hex_digit(p[0]), lo = hex_digit(p[1]);
        if(hi < 0 || lo < 0){ reply_text(req,"invalid hex payload",1); return; }
        if(addr + n >= PC98_MEM_SIZE) break;
        s->m.mem[addr + n++] = (u8)((hi<<4) | lo);
    }

    char msg[64];
    snprintf(msg,sizeof(msg),"wrote %u bytes at %08x",n,addr);
    reply_text(req,msg,0);
}

static void tool_regs(Session *s, const JsonVal *req){
    const CPURegisters *r = &s->m.cpu.regs;
    char msg[512];
    snprintf(msg,sizeof(msg),
             "eax=%08x ebx=%08x ecx=%08x edx=%08x\n"
             "esi=%08x edi=%08x ebp=%08x esp=%08x\n"
             "eip=%08x eflags=%08x\n"
             "cs=%04x ds=%04x es=%04x fs=%04x gs=%04x ss=%04x\n"
             "halted=%d cycles=%llu frames=%u\n",
             r->eax,r->ebx,r->ecx,r->edx,r->esi,r->edi,r->ebp,r->esp,
             r->eip,r->eflags,r->cs,r->ds,r->es,r->fs,r->gs,r->ss,
             s->m.cpu.halted,(unsigned long long)s->m.cpu.cycle_count,s->frames);
    reply_text(req,msg,0);
}

static void dispatch_tool(Session *s, const JsonVal *req, const char *name, const JsonVal *args){
    char msg[256];

    if(strcmp(name,"emu_run") == 0){
        unsigned frames = (unsigned)json_num(args,"frames",1);
        session_run(s,frames);
        snprintf(msg,sizeof(msg),"ran %u frames; total=%u eip=%08x halted=%d",
                 frames,s->frames,s->m.cpu.regs.eip,s->m.cpu.halted);
        reply_text(req,msg,0);
        return;
    }
    if(strcmp(name,"emu_step") == 0){
        unsigned count = (unsigned)json_num(args,"count",1);
        session_step(s,count);
        snprintf(msg,sizeof(msg),"stepped %u; eip=%08x halted=%d",count,s->m.cpu.regs.eip,s->m.cpu.halted);
        reply_text(req,msg,0);
        return;
    }
    if(strcmp(name,"emu_key") == 0){
        const char *key = json_str(args,"name",NULL);
        if(!key){ reply_error(req,RPC_INVALID_PARAMS,"emu_key needs 'name'"); return; }
        session_key(s,key);
        snprintf(msg,sizeof(msg),"pressed %s",key);
        reply_text(req,msg,0);
        return;
    }
    if(strcmp(name,"cpu_regs") == 0){ tool_regs(s,req); return; }
    if(strcmp(name,"disasm") == 0){ tool_disasm(s,req,args); return; }
    if(strcmp(name,"reasm") == 0){ tool_reasm(s,req,args); return; }
    if(strcmp(name,"mem_read") == 0){ tool_mem_read(s,req,args); return; }
    if(strcmp(name,"mem_write") == 0){ tool_mem_write(s,req,args); return; }

    if(strcmp(name,"mem_dump") == 0){
        const char *path = json_str(args,"path",NULL);
        u32 addr = (u32)json_num(args,"addr",0);
        u32 len = (u32)json_num(args,"len",0);
        if(!path){ reply_error(req,RPC_INVALID_PARAMS,"mem_dump needs 'path'"); return; }
        int ok = session_dump_mem(s,path,addr,len);
        snprintf(msg,sizeof(msg),"%s %s",ok ? "wrote" : "failed to write",path);
        reply_text(req,msg,!ok);
        return;
    }
    if(strcmp(name,"screenshot") == 0){
        const char *path = json_str(args,"path",NULL);
        if(!path){ reply_error(req,RPC_INVALID_PARAMS,"screenshot needs 'path'"); return; }
        int ok = session_screenshot(s,path);
        snprintf(msg,sizeof(msg),"%s %s (%ux%u)",ok ? "wrote" : "failed to write",path,s->width,s->height);
        reply_text(req,msg,!ok);
        return;
    }
    if(strcmp(name,"record_start") == 0){
        const char *path = json_str(args,"path",NULL);
        if(!path){ reply_error(req,RPC_INVALID_PARAMS,"record_start needs 'path'"); return; }
        int ok = session_record_start(s,path,json_num(args,"audio",1) != 0);
        snprintf(msg,sizeof(msg),"%s %s",ok ? "recording to" : "failed to open",path);
        reply_text(req,msg,!ok);
        return;
    }
    if(strcmp(name,"record_stop") == 0){
        session_record_stop(s);
        reply_text(req,"recording stopped",0);
        return;
    }
    if(strcmp(name,"cov_enable") == 0){
        int ok = dbg_cov_enable(PC98_MEM_SIZE);
        if(ok) pc98_set_exec_hook(cov_hook);
        reply_text(req,ok ? "coverage enabled" : "coverage allocation failed",!ok);
        return;
    }
    if(strcmp(name,"cov_stats") == 0){
        snprintf(msg,sizeof(msg),"coverage %s; %llu bytes executed",
                 dbg_cov_active() ? "on" : "off",(unsigned long long)dbg_cov_bytes());
        reply_text(req,msg,0);
        return;
    }
    if(strcmp(name,"cov_save") == 0){
        const char *path = json_str(args,"path",NULL);
        if(!path){ reply_error(req,RPC_INVALID_PARAMS,"cov_save needs 'path'"); return; }
        int ok = dbg_cov_save(path);
        snprintf(msg,sizeof(msg),"%s %s",ok ? "wrote" : "failed to write",path);
        reply_text(req,msg,!ok);
        return;
    }

    snprintf(msg,sizeof(msg),"unknown tool: %s",name);
    reply_error(req,RPC_METHOD_NOT_FOUND,msg);
}

static void handle_request(Session *s, const JsonVal *req){
    const char *method = json_str(req,"method",NULL);
    if(!method) return;

    /* Notifications carry no id and expect no reply. */
    int is_notification = json_get(req,"id") == NULL;

    if(strcmp(method,"initialize") == 0){
        Out o = {0};
        put(&o,"{\"protocolVersion\":\"" MCP_PROTOCOL_VERSION "\",");
        put(&o,"\"capabilities\":{\"tools\":{}},");
        put(&o,"\"serverInfo\":{\"name\":\"" MCP_SERVER_NAME "\",\"version\":\"" MCP_SERVER_VERSION "\"}}");
        reply_raw(req,o.p);
        out_free(&o);
        return;
    }
    if(strcmp(method,"tools/list") == 0){ reply_tools(req); return; }
    if(strcmp(method,"tools/call") == 0){
        const JsonVal *params = json_get(req,"params");
        const char *name = json_str(params,"name",NULL);
        if(!name){ reply_error(req,RPC_INVALID_PARAMS,"tools/call needs 'name'"); return; }
        dispatch_tool(s,req,name,json_get(params,"arguments"));
        return;
    }
    if(strcmp(method,"ping") == 0){ reply_raw(req,"{}"); return; }
    if(is_notification) return;

    reply_error(req,RPC_METHOD_NOT_FOUND,method);
}

int mcp_serve(Session *s){
    if(!s) return 1;
    g_session = s;

    char *line = (char*)malloc(MCP_LINE_MAX);
    if(!line) return 1;

    while(fgets(line,MCP_LINE_MAX,stdin)){
        JsonVal *req = json_parse(line);
        if(!req){ continue; }
        handle_request(s,req);
        json_free(req);
    }

    free(line);
    g_session = NULL;
    return 0;
}
