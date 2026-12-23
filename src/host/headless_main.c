#include "host/session.h"
#include "host/mcp.h"
#include "host/dbg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Headless front end.  Links the local SDL stub only, so it needs no
   graphics, audio or input libraries at all: every output leaves through
   a file (PNG, Matroska, WAV, memory dump) or through the MCP server. */

#define DEFAULT_SF2 "General_User.sf2"
#define DEFAULT_DISASM_COUNT 16u
#define PNG_PATH_MAX 512

enum { WATCH_MAX = 32, WATCH_STACK_WORDS = 8, WATCH_BYTES = 16 };

typedef struct {
    unsigned frames;
    const char *png;
    const char *png_dir;
    unsigned png_every;
    const char *record;
    int record_audio;
    const char *wav;
    const char *dump_mem;
    u32 dump_addr, dump_len;
    const char *dump_vram;
    const char *cov_out;
    int cov;
    int trace;
    unsigned step;
    const char *disasm;
    const char *asm_text;
    u32 asm_addr;
    int asm_write;
    int mcp;
    unsigned progress;
    const char *keys;          /* "FRAME:KEY,..." press schedule */
    const char *watch;         /* "ADDR,..." execution addresses to log */
    const char *watch_dump;    /* file for the dump range at each first-address hit */
    const char *feed;          /* "FROM:FILE" values and bytes for the program at --watch hits */
} Options;

static u32 g_watch[WATCH_MAX];
static unsigned g_watch_count;
static FILE *g_watch_dump;
static u32 g_watch_dump_addr, g_watch_dump_len;
static FILE *g_feed;
static u32 g_feed_skip;        /* hits of the first address before the file begins */
static u16 g_feed_value[16];   /* for AX at the second address */
static int g_feed_done;        /* the run ends then */
static unsigned g_feed_count, g_feed_hit;  /* none: leave AX alone */

static void usage(const char *argv0){
    fprintf(stderr,
"usage: %s [options] <image.hdi|.fdi|.fdd|program.exe> [drive-B images...]\n"
"\n"
"machine:\n"
"  --disk-b PATH        second floppy/hard disk image as drive B:\n"
"  --cpu-mhz MHZ        CPU clock (default 16)\n"
"  --gdc-clock 2.5|5    uPD7220 dot clock DIP switch (default 2.5)\n"
"  --sf2 PATH           SoundFont for the MIDI device (default %s)\n"
"  --keys F:KEY[*N],... press KEY at frame F for N frames (default 4)\n"
"                       (RETURN, SPACE, ESC, Z, UP, F1, ...)\n"
"  --insn-budget N      instructions per video frame; overrides --cpu-mhz\n"
"  --frames N           frames to run (default 0)\n"
"\n"
"capture:\n"
"  --png PATH           write the final frame as PNG\n"
"  --png-dir DIR        write periodic PNGs into DIR\n"
"  --png-every N        PNG interval in frames (default 50)\n"
"  --record OUT.mkv     record ZMBV video in a Matroska file\n"
"  --record-audio       add a PCM audio track to the recording\n"
"  --wav OUT.wav        write the sound output as a WAV file\n"
"\n"
"inspection:\n"
"  --dump-mem OUT.bin   dump guest RAM after the run\n"
"  --dump-range ADDR:LEN  restrict --dump-mem to a range\n"
"  --dump-vram OUT.bin  dump the planar graphics VRAM\n"
"  --disasm ADDR[:N]    disassemble N instructions (ADDR 'pc' for the PC)\n"
"  --asm \"INSN\"         assemble one instruction\n"
"  --asm-at ADDR        address for --asm (default: the PC)\n"
"  --asm-write          patch the assembled bytes into guest memory\n"
"  --step N             single-step N instructions instead of running frames\n"
"  --trace              disassemble each instruction while stepping\n"
"  --cov                record executed-byte coverage\n"
"  --cov-out OUT.bin    write the coverage bitmap\n"
"  --progress N         log CPU state every N frames\n"
"  --watch ADDR,...     log registers, stack and ES:BX bytes whenever\n"
"                       execution reaches ADDR (linear, or SEG:OFF)\n"
"  --watch-dump OUT.bin append --dump-range whenever the first --watch\n"
"                       address is reached\n"
"  --feed FROM:FILE     the first --watch address, from its hit number FROM on\n"
"                       (0 is the first), takes a line of FILE each time:\n"
"                       VALUE[,VALUE...] ADDRESS=BYTE ... in hex.  The bytes are\n"
"                       written to memory, after --watch-dump; the values go to\n"
"                       AX at the second address, one for each hit until the next\n"
"                       line, then the last two in turn.  The run ends with\n"
"                       the file\n"
"  --mcp                serve the MCP tool protocol on stdin/stdout\n",
        argv0, DEFAULT_SF2);
}

static int parse_u32(const char *s, u32 *out){
    if(!s || !*s) return 0;
    char *end = NULL;
    unsigned long v = strtoul(s,&end,0);
    if(end == s) return 0;
    *out = (u32)v;
    return 1;
}

static void cov_hook(CPUState *cpu){
    DbgInsn insn;
    dbg_cov_mark(cpu->regs.eip,dbg_disasm(cpu->memory,cpu->memory_size,cpu->regs.eip,DBG_BITS_16,&insn));
}

static void feed_line(CPUState *cpu){
    char line[1024];
    char *p = line;
    if(g_feed_skip){ g_feed_skip--; return; }
    g_feed_count = g_feed_hit = 0;
    if(!fgets(line,sizeof(line),g_feed)){ g_feed_done = 1; return; }
    do g_feed_value[g_feed_count++] = (u16)strtoul(p,&p,16); while(*p++ == ',' && g_feed_count < 16);
    for(;;){
        char *end;
        u32 a = (u32)strtoul(p,&end,16);
        if(end == p || *end != '=') return;
        u8 v = (u8)strtoul(end + 1,&p,16);
        if(a < cpu->memory_size) cpu->memory[a] = v;
    }
}

static u16 feed_value(void){
    unsigned k = g_feed_hit++, n = g_feed_count;
    return g_feed_value[k < n ? k : n < 2 ? 0 : n - 2 + (k - n) % 2];
}

static int start_feed(const char *arg){
    char *file;
    g_feed_skip = (u32)strtoul(arg,&file,0);
    if(*file != ':') return 0;
    g_feed = fopen(file + 1,"r");
    return g_feed != NULL;
}

static void watch_hook(CPUState *cpu){
    unsigned i;
    for(i=0;i<g_watch_count && g_watch[i] != cpu->regs.eip;i++) {}
    if(i == g_watch_count) return;
    const int first = i == 0;
    if(i == 1 && g_feed_count) cpu->regs.eax = (cpu->regs.eax & ~0xFFFFu) | feed_value();
    const CPURegisters *r = &cpu->regs;
    fprintf(stderr,"watch %04X:%04X ax=%04X bx=%04X cx=%04X dx=%04X si=%04X di=%04X bp=%04X ds=%04X es=%04X |",
            r->cs,(unsigned)(r->eip - ((u32)r->cs << 4)) & 0xFFFFu,(unsigned)r->eax & 0xFFFFu,(unsigned)r->ebx & 0xFFFFu,
            (unsigned)r->ecx & 0xFFFFu,(unsigned)r->edx & 0xFFFFu,(unsigned)r->esi & 0xFFFFu,(unsigned)r->edi & 0xFFFFu,
            (unsigned)r->ebp & 0xFFFFu,r->ds,r->es);
    for(i=0;i<WATCH_STACK_WORDS;i++){
        u32 a = ((u32)r->ss << 4) + ((r->esp + 2*i) & 0xFFFFu);
        fprintf(stderr," %04X",a + 1 < cpu->memory_size ? cpu->memory[a] | cpu->memory[a+1] << 8 : 0u);
    }
    fprintf(stderr," | es:bx");
    for(i=0;i<WATCH_BYTES;i++){
        u32 a = ((u32)r->es << 4) + ((r->ebx + i) & 0xFFFFu);
        fprintf(stderr," %02X",a < cpu->memory_size ? cpu->memory[a] : 0u);
    }
    fputc('\n',stderr);

    if(!first) return;
    if(g_watch_dump) fwrite(cpu->memory + g_watch_dump_addr,1,g_watch_dump_len,g_watch_dump);
    if(g_feed) feed_line(cpu);
}

/* Example: --watch 1000:0200 --dump-range 0x20000:256 --watch-dump out.bin
   appends 256 bytes each time 1000:0200 runs. */
static int start_watch_dump(const Options *o){
    if(!o->dump_len || o->dump_addr >= PC98_MEM_SIZE || o->dump_len > PC98_MEM_SIZE - o->dump_addr) return 0;

    g_watch_dump_addr = o->dump_addr;
    g_watch_dump_len = o->dump_len;
    g_watch_dump = fopen(o->watch_dump,"wb");
    return g_watch_dump != NULL;
}

/* ADDR is linear, or SEG:OFF in hex. */
static int parse_watch(const char *list){
    char buf[256];
    snprintf(buf,sizeof(buf),"%s",list);
    for(char *t = strtok(buf,","); t; t = strtok(NULL,",")){
        char *colon = strchr(t,':');
        u32 a;
        if(colon){
            *colon = 0;
            a = (u32)(strtoul(t,NULL,16) << 4) + (u32)strtoul(colon+1,NULL,16);
        }
        else if(!parse_u32(t,&a)) return 0;
        if(g_watch_count == WATCH_MAX) return 0;
        g_watch[g_watch_count++] = a;
    }
    return 1;
}

static void run_disasm(Session *s, const char *spec){
    u32 addr = session_pc(s);
    unsigned count = DEFAULT_DISASM_COUNT;

    char buf[64];
    snprintf(buf,sizeof(buf),"%s",spec);
    char *colon = strchr(buf,':');
    if(colon){
        *colon = 0;
        u32 n;
        if(parse_u32(colon+1,&n) && n) count = n;
    }
    if(strcmp(buf,"pc") != 0) parse_u32(buf,&addr);

    for(unsigned i=0;i<count;i++){
        DbgInsn insn;
        unsigned len = dbg_disasm(s->m.mem,PC98_MEM_SIZE,addr,session_bits(s),&insn);
        char hex[40] = "";
        for(unsigned b=0;b<len && b<8;b++) snprintf(hex+strlen(hex),sizeof(hex)-strlen(hex),"%02x",insn.bytes[b]);
        printf("%08x  %-16s %s\n",addr,hex,insn.text);
        addr += len;
    }
}

static void run_asm(Session *s, const Options *o){
    u32 addr = o->asm_addr ? o->asm_addr : session_pc(s);
    u8 bytes[16];
    char err[128] = "";

    unsigned n = dbg_asm(o->asm_text,addr,session_bits(s),bytes,sizeof(bytes),err,sizeof(err));
    if(!n){ fprintf(stderr,"asm: %s\n",err); return; }

    printf("%08x ",addr);
    for(unsigned i=0;i<n;i++) printf("%02x",bytes[i]);
    printf("  %s\n",o->asm_text);

    if(!o->asm_write) return;
    if(addr + n > PC98_MEM_SIZE){ fprintf(stderr,"asm: patch address out of range\n"); return; }
    memcpy(s->m.mem + addr,bytes,n);
    printf("patched %u bytes at %08x\n",n,addr);
}

static void run_trace(Session *s, unsigned insns){
    for(unsigned i=0;i<insns && !s->m.cpu.halted;i++){
        u32 pc = session_pc(s);
        DbgInsn insn;
        dbg_disasm(s->m.mem,PC98_MEM_SIZE,pc,session_bits(s),&insn);
        printf("%08x  %s\n",pc,insn.text);
        session_step(s,1);
    }
}

/* Frames are advanced one at a time so periodic PNG dumps and progress
   logging can interleave with the session's own capture sinks. */
enum { KEY_HOLD_FRAMES = 4, KEY_NAME_MAX = 16 };

/* Applies the --keys schedule for the frame about to run: a key goes down
   at its frame and up KEY_HOLD_FRAMES later, or as many as "*N" says.
   Example: "300:RETURN,420:Z,500:RIGHT*120". */
static void apply_keys(Session *s, const char *keys, unsigned frame){
    for(const char *p = keys; p && *p; ){
        char *end = NULL;
        unsigned at = (unsigned)strtoul(p,&end,0);
        if(!end || *end != ':') return;
        const char *name = end + 1;
        size_t n = strcspn(name,",");
        char key[KEY_NAME_MAX];
        const size_t len = strcspn(name,"*,");
        snprintf(key,sizeof(key),"%.*s",(int)len,name);
        const unsigned hold = name[len] == '*' ? (unsigned)strtoul(name + len + 1,NULL,0) : KEY_HOLD_FRAMES;

        if(frame == at && !session_key_event(s,key,PC98_KEY_DOWN)) fprintf(stderr,"unknown key %s\n",key);
        if(frame == at + hold) session_key_event(s,key,PC98_KEY_UP);

        p = name + n;
        if(*p == ',') p++;
    }
}

static void run_frames(Session *s, const Options *o){
    for(unsigned i=0;i<o->frames && s->m.running && !g_feed_done;i++){
        apply_keys(s,o->keys,s->frames);
        session_run(s,1);

        if(o->png_dir && (s->frames % o->png_every) == 0){
            char path[PNG_PATH_MAX];
            snprintf(path,sizeof(path),"%s/frame%06u.png",o->png_dir,s->frames);
            if(!session_screenshot(s,path)) fprintf(stderr,"could not write %s\n",path);
        }
        if(o->progress && (s->frames % o->progress) == 0){
            fprintf(stderr,"frame=%u eip=%08x cs=%04x cycles=%llu halted=%d\n",
                    s->frames,s->m.cpu.regs.eip,s->m.cpu.regs.cs,
                    (unsigned long long)s->m.cpu.cycle_count,s->m.cpu.halted);
        }
    }
}

int main(int argc, char **argv){
    SessionConfig cfg;
    memset(&cfg,0,sizeof(cfg));
    cfg.sf2 = DEFAULT_SF2;
    cfg.cpu_mhz = 16.0;
    cfg.gdc_clock = PC98_GDC_CLOCK_2_5MHZ;

    Options o;
    memset(&o,0,sizeof(o));
    o.png_every = 50;

    const char *positional[1 + PC98_DISK_B_MAX] = { NULL };
    unsigned positional_count = 0;

    for(int i=1;i<argc;i++){
        const char *a = argv[i];
        int has_value = i+1 < argc;

        if(strcmp(a,"--help") == 0 || strcmp(a,"-h") == 0){ usage(argv[0]); return 0; }
        else if(strcmp(a,"--disk-b") == 0 && has_value){ if(cfg.disk_b_count < PC98_DISK_B_MAX) cfg.disk_b[cfg.disk_b_count++] = argv[++i]; }
        else if(strcmp(a,"--sf2") == 0 && has_value) cfg.sf2 = argv[++i];
        else if(strcmp(a,"--cpu-mhz") == 0 && has_value) cfg.cpu_mhz = strtod(argv[++i],NULL);
        else if(strcmp(a,"--insn-budget") == 0 && has_value) cfg.insn_budget = (unsigned)strtoul(argv[++i],NULL,0);
        else if(strcmp(a,"--gdc-clock") == 0 && has_value){
            const char *v = argv[++i];
            if(strcmp(v,"5") == 0 || strcmp(v,"5.0") == 0) cfg.gdc_clock = PC98_GDC_CLOCK_5MHZ;
            else if(strcmp(v,"2.5") == 0) cfg.gdc_clock = PC98_GDC_CLOCK_2_5MHZ;
            else { fprintf(stderr,"--gdc-clock expects 2.5 or 5\n"); return 1; }
        }
        else if(strcmp(a,"--frames") == 0 && has_value) o.frames = (unsigned)strtoul(argv[++i],NULL,0);
        else if(strcmp(a,"--png") == 0 && has_value) o.png = argv[++i];
        else if(strcmp(a,"--png-dir") == 0 && has_value) o.png_dir = argv[++i];
        else if(strcmp(a,"--png-every") == 0 && has_value) o.png_every = (unsigned)strtoul(argv[++i],NULL,0);
        else if(strcmp(a,"--record") == 0 && has_value) o.record = argv[++i];
        else if(strcmp(a,"--record-audio") == 0) o.record_audio = 1;
        else if(strcmp(a,"--wav") == 0 && has_value) o.wav = argv[++i];
        else if(strcmp(a,"--dump-mem") == 0 && has_value) o.dump_mem = argv[++i];
        else if(strcmp(a,"--dump-range") == 0 && has_value){
            char spec[64];
            snprintf(spec,sizeof(spec),"%s",argv[++i]);
            char *colon = strchr(spec,':');
            if(!colon){ fprintf(stderr,"--dump-range expects ADDR:LEN\n"); return 1; }
            *colon = 0;
            if(!parse_u32(spec,&o.dump_addr) || !parse_u32(colon+1,&o.dump_len)){
                fprintf(stderr,"--dump-range expects ADDR:LEN\n");
                return 1;
            }
        }
        else if(strcmp(a,"--dump-vram") == 0 && has_value) o.dump_vram = argv[++i];
        else if(strcmp(a,"--disasm") == 0 && has_value) o.disasm = argv[++i];
        else if(strcmp(a,"--asm") == 0 && has_value) o.asm_text = argv[++i];
        else if(strcmp(a,"--asm-at") == 0 && has_value) parse_u32(argv[++i],&o.asm_addr);
        else if(strcmp(a,"--asm-write") == 0) o.asm_write = 1;
        else if(strcmp(a,"--step") == 0 && has_value) o.step = (unsigned)strtoul(argv[++i],NULL,0);
        else if(strcmp(a,"--trace") == 0) o.trace = 1;
        else if(strcmp(a,"--cov") == 0) o.cov = 1;
        else if(strcmp(a,"--cov-out") == 0 && has_value){ o.cov_out = argv[++i]; o.cov = 1; }
        else if(strcmp(a,"--progress") == 0 && has_value) o.progress = (unsigned)strtoul(argv[++i],NULL,0);
        else if(strcmp(a,"--mcp") == 0) o.mcp = 1;
        else if(strcmp(a,"--keys") == 0 && has_value) o.keys = argv[++i];
        else if(strcmp(a,"--watch") == 0 && has_value) o.watch = argv[++i];
        else if(strcmp(a,"--feed") == 0 && has_value) o.feed = argv[++i];
        else if(strcmp(a,"--watch-dump") == 0 && has_value) o.watch_dump = argv[++i];
        else if(a[0] != '-' && positional_count < 1 + PC98_DISK_B_MAX) positional[positional_count++] = a;
        else fprintf(stderr,"ignoring argument: %s\n",a);
    }

    if(!o.png_every) o.png_every = 1;

    /* The first path is a disk image or a bare executable; later ones are
       drive B:'s changer. */
    if(positional[0]){
        if(session_path_is_disk(positional[0])) cfg.disk_a = positional[0];
        else cfg.program = positional[0];
    }
    for(unsigned i=1;i<positional_count && cfg.disk_b_count<PC98_DISK_B_MAX;i++){
        cfg.disk_b[cfg.disk_b_count++] = positional[i];
    }

    Session s;
    if(!session_open(&s,&cfg)) return 1;

    if(o.cov){
        if(!dbg_cov_enable(PC98_MEM_SIZE)){ fprintf(stderr,"could not allocate coverage map\n"); session_close(&s); return 1; }
        pc98_set_exec_hook(cov_hook);
    }
    else if(o.watch){
        if(!parse_watch(o.watch)){ fprintf(stderr,"--watch expects ADDR or SEG:OFF, up to %d\n",WATCH_MAX); session_close(&s); return 1; }
        if(o.watch_dump && !start_watch_dump(&o)){
            fprintf(stderr,"--watch-dump needs a writable file and --dump-range\n");
            session_close(&s);
            return 1;
        }
        if(o.feed && !start_feed(o.feed)){ fprintf(stderr,"--feed expects FROM:FILE\n"); session_close(&s); return 1; }
        pc98_set_exec_hook(watch_hook);
    }
    if(o.wav && !session_wav_start(&s,o.wav)) fprintf(stderr,"could not open %s\n",o.wav);
    if(o.record && !session_record_start(&s,o.record,o.record_audio)){
        fprintf(stderr,"could not open %s\n",o.record);
    }

    if(o.step){
        if(o.trace) run_trace(&s,o.step);
        else session_step(&s,o.step);
    }
    run_frames(&s,&o);

    if(o.disasm) run_disasm(&s,o.disasm);
    if(o.asm_text) run_asm(&s,&o);

    session_record_stop(&s);
    session_wav_stop(&s);

    if(o.png && !session_screenshot(&s,o.png)) fprintf(stderr,"could not write %s\n",o.png);
    if(o.dump_mem && !session_dump_mem(&s,o.dump_mem,o.dump_addr,o.dump_len)){
        fprintf(stderr,"could not write %s\n",o.dump_mem);
    }
    if(o.dump_vram && !session_dump_vram(&s,o.dump_vram)) fprintf(stderr,"could not write %s\n",o.dump_vram);
    if(o.cov){
        fprintf(stderr,"coverage: %llu bytes executed\n",(unsigned long long)dbg_cov_bytes());
        if(o.cov_out && !dbg_cov_save(o.cov_out)) fprintf(stderr,"could not write %s\n",o.cov_out);
    }

    int rc = 0;
    if(o.mcp) rc = mcp_serve(&s);

    pc98_set_exec_hook(NULL);
    dbg_cov_disable();
    session_close(&s);
    return rc;
}
