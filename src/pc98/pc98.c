#include "pc98/pc98.h"
#include "pc98/cgrom.h"
#include "cpu/fpu.h"
#include "cpu/native_x86.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include <ctype.h>
#include <math.h>

static PC98 *g_machine;

/* Files are handed around as bare HDIFile pointers, so recover which mounted
   image a file came from by looking at which file table it lives in. */
static HDI *hdi_owner(PC98 *m, const HDIFile *f){
    if(m->hdib_mounted && f >= m->hdib.files && f < m->hdib.files + HDI_MAX_FILES)
        return &m->hdib;
    return &m->hdi;
}

static int disk_b_insert(PC98 *m, int idx){
    if(m->hdib_mounted) hdi_unmount(&m->hdib);
    m->hdib_mounted = hdi_mount(&m->hdib,m->hdib_paths[idx]);
    m->hdib_cur = idx;
    return m->hdib_mounted;
}

/* A file missing from every inserted disk: look through the other drive B
   images and leave inserted the one that has it, as a user answering the
   title's "insert disk" prompt would.  Open handles on B: must be closed
   first; a guest that keeps one open across a swap would lose it. */
static HDIFile *disk_b_seek(PC98 *m, const char *path){
    if(m->hdib_count < 2) return NULL;
    for(int i=0;i<16;i++){
        if(m->dos_handles[i].used && hdi_owner(m,m->dos_handles[i].file)==&m->hdib) return NULL;
    }

    int start = m->hdib_cur;
    for(int k=1;k<m->hdib_count;k++){
        int idx = (start+k) % m->hdib_count;
        if(!disk_b_insert(m,idx)) continue;
        HDIFile *f = hdi_find(&m->hdib,path);
        if(f){
            fprintf(stderr,"drive B: inserted %s for %s\n",m->hdib_paths[idx],path);
            return f;
        }
    }
    disk_b_insert(m,start);
    return NULL;
}

/* Resolve a DOS path across both drives: an explicit B: goes to the second
   image, anything else tries A: first and falls back to B:. */
static HDIFile *hdi_find_any(PC98 *m, const char *path){
    HDIFile *f;
    int b_first = (path[0] && path[1]==':' && toupper((unsigned char)path[0])=='B');
    if(b_first){
        if(m->hdib_mounted && (f=hdi_find(&m->hdib,path))) return f;
        if(m->hdi_mounted && (f=hdi_find(&m->hdi,path))) return f;
        return NULL;
    }
    if(m->hdi_mounted && (f=hdi_find(&m->hdi,path))) return f;
    if(m->hdib_mounted && (f=hdi_find(&m->hdib,path))) return f;
    return disk_b_seek(m,path);
}

enum {
    /* PC-9801-86 PCM and board ID (pcm86.h). */
    PCM86_PORT_ID = 0xA460,
    PCM86_PORT_STATUS = 0xA466,
    PCM86_PORT_FIFO = 0xA468,
    PCM86_PORT_DAC = 0xA46A,
    PCM86_PORT_DATA = 0xA46C,
    PC98_INT_STUB_SEG = 0xF000,
    PC98_INT_STUB_OFF = 0x0100,
    /* Each vector's BIOS entry: F000:0400 + 4n holds "INT n; IRET".  A
       handler that chains to the vector it replaced (pushf; call far
       old) runs the HLE service through it instead of a bare IRET. */
    PC98_INT_ENTRY_OFF = 0x0400,                         /* past the DOS info block at 0200 */
    PC98_INT_ENTRY_SIZE = 4,
    PC98_IRQ_VECTOR_FIRST = 0x08,
    PC98_IRQ_VECTOR_SLAVE = 0x10,    /* the slave PIC's first */
    PC98_IRQ_VECTOR_LAST = 0x17,
    PIC_EOI = 0x20,                  /* OCW2, non-specific */
    PC98_DOS_INFO_SEG = 0xF000,
    PC98_DOS_INFO_OFF = 0x0200,
    PC98_DOS_DBCS_OFF = 0x0220,
    PC98_DOS_CASE_OFF = 0x0230,
    PC98_DOS_COUNTRY_JAPAN = 81,
    PC98_DOS_FIRST_MCB_SEG = 0x0060,
    PC98_DOS_SYSTEM_OWNER = 0x0008,
    PC98_PSP_NEXT_SEG_OFF = 0x0002,
    PC98_PSP_ENV_SEG_OFF = 0x002C,
    PC98_ENV_BYTES = 0x0100,
    PC98_ENV_PARAS = PC98_ENV_BYTES / 16,
    /* Lowest PSP whose environment and two MCBs stay above the BIOS work
       area at 0400h-05FFh. */
    PC98_FIRST_PSP_SEG = 0x0060 + PC98_ENV_PARAS + 2,
    PC98_ENV_PATH_OFF = 0x0004,
    PC98_PIC_CRT_IRQ = 0x04,
    PC98_PIC_KEY_IRQ = 0x02,
    PC98_PIC_VSYNC_IRQ = 0x04,
    PC98_PIC_MOUSE_IRQ = 0x20,
    PC98_PIC_CASCADE_IRQ = 0x80,
    PC98_INT_KEYBOARD_IRQ = 0x09,
    PC98_INT_MOUSE_IRQ = 0x15,
    PC98_MCB_OWNER_OFF = 0x01,
    PC98_MCB_SIZE_OFF = 0x03,
    MPU_DATA_C0 = 0xC0D0,
    MPU_STATUS_C0 = 0xC0D2,
    MPU_DATA_E0 = 0xE0D0,
    MPU_STATUS_E0 = 0xE0D2,
    PC98_COM_BLOCK_PARAS = 0x1000,     /* a .COM's 64 KiB segment */
    DOS_EXIT_NORMAL = 0,
    DOS_EXIT_TSR = 3,
    PC98_DOS_VERSION_620 = 0x1406,
    PC98_DOS_CODEPAGE_SJIS = 932,
    PC98_DOS_INT = 0x21,
    PC98_FLAG_CARRY = 0x01,
    PC98_DOS_ERR_FUNCTION = 1,
    PC98_DOS_ERR_PATH = 3,
    PC98_DOS_CLASS_NOT_FOUND = 8,
    PC98_DOS_ACTION_USER = 3,       /* ask the user for other input */
    PC98_DOS_LOCUS_DISK = 2,
    PC98_EXTMEM_COPY = 0x90,
    PC98_EXTMEM_SRC_OFF = 0x12,
    PC98_EXTMEM_SRC_HIGH_OFF = 0x17,
    PC98_EXTMEM_DST_OFF = 0x1A,
    PC98_EXTMEM_DST_HIGH_OFF = 0x1F,
    PC98_PSP_PARENT_OFF = 0x16,
    PC98_PSP_FILES_OFF = 0x18,
    PC98_PSP_FILE_COUNT = 20,
    PC98_PSP_MAX_FILES_OFF = 0x32,
    PC98_PSP_FILE_TABLE_OFF = 0x34,
    PC98_PSP_SERVICE_OFF = 0x50,
};

static void dos_path_from_guest(PC98*m, char *out, size_t cap, u16 seg, u16 off);
static int alloc_handle(PC98*m, HDIFile*f);
static void set_cf(CPUState*c,int on);
static u16 get_dx(CPUState*c); static u16 get_cx(CPUState*c); static u16 get_bx(CPUState*c);
static void set_ax(CPUState*c,u16 v);
static u16 get_ds(CPUState*c);
static void resolve_exec_name(PC98*m,const char*in,char*out,size_t cap);
static void fill_dta(PC98*m, HDIFile*f);
static int load_hdi_program_file(PC98*m,const char*name,HDIFile*f);
static int pc98_mount_host_dir_for_program(PC98*m,const char*program_path);
static void setup_psp_fcb(PC98 *m, const char *tail);
static u8 parse_fcb(PC98 *m, CPUState *cpu);
static HDIFile *config_shell(HDI *h, char *tail, size_t tail_size);
static int dos_exec(PC98 *m, CPUState *cpu, HDIFile *file, const char *path, const char *tail, int is_com);
static void dos_resume(PC98 *m, CPUState *cpu, u8 code, u16 keep);
static void install_case_fn(PC98 *m);
static void read_exec_tail(PC98 *m, CPUState *cpu, char *tail, size_t size);
static u16 find_dos_version(PC98 *m, HDIFile *file);


static void pc98_dos_mem_reset(PC98 *m, u16 start, u16 limit){
    if(limit <= start + 1) limit = (u16)(start + 1);
    m->dos_alloc_next = start;
    m->dos_mem_limit = limit;
    m->dos_mem_block_count = 1;
    m->dos_mem_blocks[0].seg = start;
    m->dos_mem_blocks[0].paras = (u16)(limit - start);
    m->dos_mem_blocks[0].used = 0;
}

static void pc98_dos_mem_delete_block(PC98 *m, unsigned idx){
    if(idx >= m->dos_mem_block_count) return;
    for(unsigned i = idx + 1; i < m->dos_mem_block_count; i++)
        m->dos_mem_blocks[i - 1] = m->dos_mem_blocks[i];
    if(m->dos_mem_block_count) m->dos_mem_block_count--;
}

static int pc98_dos_mem_insert_block(PC98 *m, unsigned idx, u16 seg, u16 paras, u8 used){
    if(!paras) return 1;
    if(m->dos_mem_block_count >= PC98_DOS_MEM_BLOCKS) return 0;
    if(idx > m->dos_mem_block_count) idx = m->dos_mem_block_count;
    for(unsigned i = m->dos_mem_block_count; i > idx; i--)
        m->dos_mem_blocks[i] = m->dos_mem_blocks[i - 1];
    m->dos_mem_blocks[idx].seg = seg;
    m->dos_mem_blocks[idx].paras = paras;
    m->dos_mem_blocks[idx].used = used;
    m->dos_mem_block_count++;
    return 1;
}

static void pc98_dos_mem_coalesce(PC98 *m){
    for(unsigned i = 0; i + 1 < m->dos_mem_block_count; ){
        u32 end = (u32)m->dos_mem_blocks[i].seg + m->dos_mem_blocks[i].paras;
        if(!m->dos_mem_blocks[i].used && !m->dos_mem_blocks[i + 1].used &&
           end == m->dos_mem_blocks[i + 1].seg){
            m->dos_mem_blocks[i].paras = (u16)(m->dos_mem_blocks[i].paras + m->dos_mem_blocks[i + 1].paras);
            pc98_dos_mem_delete_block(m, i + 1);
        } else {
            i++;
        }
    }
}

static int pc98_dos_mem_is_tracked_used(const PC98 *m, u16 seg){
    for(unsigned i = 0; i < m->dos_mem_block_count; i++)
        if(m->dos_mem_blocks[i].seg == seg && m->dos_mem_blocks[i].used) return 1;
    return 0;
}

static u16 pc98_dos_mem_largest_free(const PC98 *m){
    u16 best = 0;
    for(unsigned i = 0; i < m->dos_mem_block_count; i++){
        if(!m->dos_mem_blocks[i].used){
            u16 usable = m->dos_mem_blocks[i].paras > 1 ? (u16)(m->dos_mem_blocks[i].paras - 1) : 0;
            if(usable > best) best = usable;
        }
    }
    return best;
}

enum DosFit { DOS_FIT_FIRST = 0, DOS_FIT_BEST = 1, DOS_FIT_LAST = 2 };

/* 8253 interval timer, channel 0 on IRQ 0. */
enum {
    PIT_CH0_PORT = 0x71,
    PIT_CTRL_PORT = 0x77,
    PIT_SELECT_MASK = 0xC0,
    PIT_SELECT_CH0 = 0x00,
    PIT_ACCESS_SHIFT = 4,
    PIT_ACCESS_LATCH = 0,
    PIT_ACCESS_LSB = 1,
    PIT_ACCESS_MSB = 2,
    PIT_MODE_SHIFT = 1,
    PIT_MODE_ONESHOT = 0,
    PIT_COUNT_WRAP = 0x10000,
    PIT_MAX_LAG = 8,
    PIT_IRQ_VECTOR = 0x08,
    HALT_IDLE_CYCLES = 64,
    PIC_IRQ0_BIT = 0x01,
    BIOS_EXTMEM_SIZE = 0x0401,                           /* 128 KiB units above 1 MiB */
    EXTMEM_UNITS = 8,
    BIOS_FLAG_501 = 0x0501,
    BIOS_8MHZ_FAMILY = 0x80,
};
#define PIT_HZ_5MHZ 2457600.0
#define PIT_HZ_8MHZ 1996800.0

/* Last fit: the highest free block large enough, carved from its top end,
   so a loader can park data above the programs it is about to EXEC. */
static int pc98_dos_mem_alloc_last(PC98 *m, u32 need, u16 *seg_out){
    for(unsigned i = m->dos_mem_block_count; i-- > 0; ){
        if(m->dos_mem_blocks[i].used || m->dos_mem_blocks[i].paras < need) continue;
        u16 old_paras = m->dos_mem_blocks[i].paras;
        if(old_paras == need){
            m->dos_mem_blocks[i].used = 1;
            *seg_out = m->dos_mem_blocks[i].seg;
            return 1;
        }
        u16 seg = (u16)(m->dos_mem_blocks[i].seg + old_paras - need);
        if(!pc98_dos_mem_insert_block(m, i + 1, seg, (u16)need, 1)) return 0;
        m->dos_mem_blocks[i].paras = (u16)(old_paras - need);
        *seg_out = seg;
        return 1;
    }
    return 0;
}

static int pc98_dos_mem_alloc(PC98 *m, u16 requested, u16 *seg_out, u16 *max_out){
    if(!requested) requested = 1;
    u32 need = (u32)requested + 1u; /* keep the old emulator's one-paragraph MCB-style gap */
    if((m->dos_alloc_strategy & 3u) == DOS_FIT_LAST){
        u16 seg = 0;
        int ok = pc98_dos_mem_alloc_last(m, need, &seg);
        if(ok && seg_out) *seg_out = seg;
        if(max_out) *max_out = pc98_dos_mem_largest_free(m);
        return ok;
    }
    for(unsigned i = 0; i < m->dos_mem_block_count; i++){
        if(m->dos_mem_blocks[i].used || m->dos_mem_blocks[i].paras < need) continue;
        u16 seg = m->dos_mem_blocks[i].seg;
        u16 old_paras = m->dos_mem_blocks[i].paras;
        m->dos_mem_blocks[i].used = 1;
        m->dos_mem_blocks[i].paras = (u16)need;
        if(old_paras > need){
            if(!pc98_dos_mem_insert_block(m, i + 1, (u16)(seg + need), (u16)(old_paras - need), 0)){
                m->dos_mem_blocks[i].used = 0;
                m->dos_mem_blocks[i].paras = old_paras;
                if(max_out) *max_out = pc98_dos_mem_largest_free(m);
                return 0;
            }
        }
        m->dos_alloc_next = (u16)(seg + need);
        if(seg_out) *seg_out = seg;
        if(max_out) *max_out = pc98_dos_mem_largest_free(m);
        return 1;
    }
    if(max_out) *max_out = pc98_dos_mem_largest_free(m);
    return 0;
}

/* The program block below the heap shrank to end at start: the gap up to
   the first heap block becomes free. */
static void dos_mem_release_below(PC98 *m, u16 start){
    if(!m->dos_mem_block_count || start >= m->dos_mem_blocks[0].seg){
        return;
    }
    u16 paras = (u16)(m->dos_mem_blocks[0].seg - start);
    if(pc98_dos_mem_insert_block(m, 0, start, paras, 0)){
        pc98_dos_mem_coalesce(m);
    }
}

static int pc98_dos_mem_free(PC98 *m, u16 seg){
    for(unsigned i = 0; i < m->dos_mem_block_count; i++){
        if(m->dos_mem_blocks[i].seg == seg && m->dos_mem_blocks[i].used){
            m->dos_mem_blocks[i].used = 0;
            pc98_dos_mem_coalesce(m);
            return 1;
        }
    }
    return 0;
}

static int pc98_dos_mem_resize(PC98 *m, u16 seg, u16 requested, u16 *max_out){
    if(!requested) requested = 1;
    u32 need = (u32)requested + 1u;
    for(unsigned i = 0; i < m->dos_mem_block_count; i++){
        if(m->dos_mem_blocks[i].seg != seg || !m->dos_mem_blocks[i].used) continue;
        u16 cur = m->dos_mem_blocks[i].paras;
        if(cur == need){ if(max_out) *max_out = requested; return 1; }
        if(cur > need){
            u16 tail_seg = (u16)(seg + need);
            u16 tail_paras = (u16)(cur - need);
            m->dos_mem_blocks[i].paras = (u16)need;
            if(tail_paras){
                if(i + 1 < m->dos_mem_block_count && !m->dos_mem_blocks[i + 1].used &&
                   m->dos_mem_blocks[i + 1].seg == tail_seg){
                    m->dos_mem_blocks[i + 1].seg = tail_seg;
                    m->dos_mem_blocks[i + 1].paras = (u16)(m->dos_mem_blocks[i + 1].paras + tail_paras);
                } else {
                    pc98_dos_mem_insert_block(m, i + 1, tail_seg, tail_paras, 0);
                }
            }
            pc98_dos_mem_coalesce(m);
            if(max_out) *max_out = pc98_dos_mem_largest_free(m);
            return 1;
        }
        u32 have = cur;
        if(i + 1 < m->dos_mem_block_count && !m->dos_mem_blocks[i + 1].used &&
           (u32)m->dos_mem_blocks[i].seg + m->dos_mem_blocks[i].paras == m->dos_mem_blocks[i + 1].seg){
            have += m->dos_mem_blocks[i + 1].paras;
        }
        if(have >= need){
            if(i + 1 < m->dos_mem_block_count && !m->dos_mem_blocks[i + 1].used)
                pc98_dos_mem_delete_block(m, i + 1);
            m->dos_mem_blocks[i].paras = (u16)need;
            if(have > need)
                pc98_dos_mem_insert_block(m, i + 1, (u16)(seg + need), (u16)(have - need), 0);
            if(max_out) *max_out = pc98_dos_mem_largest_free(m);
            return 1;
        }
        if(max_out) *max_out = have > 1 ? (u16)(have - 1) : 0;
        return 0;
    }
    if(max_out) *max_out = pc98_dos_mem_largest_free(m);
    return 0;
}
static const u8 default_pal[16][3] = {
    {0,0,0},{0,0,15},{15,0,0},{15,0,15},{0,15,0},{0,15,15},{15,15,0},{15,15,15},
    {7,7,7},{0,0,8},{8,0,0},{8,0,8},{0,8,0},{0,8,8},{8,8,0},{15,15,15}
};


#define VOP_ACCESS 0
#define VOP_EGC    1
#define VOP_GRCG   2
#define VOP_ANALOG 4

#define VRAMOP_GRCG_ACTIVE(m) (((m)->vramop & 0x08u) != 0)
#define VRAMOP_GRCG_RMW(m)    (((m)->vramop & 0x04u) != 0)
#define VRAMOP_EGC_ACTIVE(m)  (((m)->vramop & 0x0Au) == 0x0Au)

static int pc98_vram_decode(u32 addr, unsigned *plane, u32 *off){
    addr &= 0xFFFFFu;
    if(addr >= 0xA8000u && addr < 0xB0000u){ *plane=0; *off=addr-0xA8000u; return 1; }
    if(addr >= 0xB0000u && addr < 0xB8000u){ *plane=1; *off=addr-0xB0000u; return 1; }
    if(addr >= 0xB8000u && addr < 0xC0000u){ *plane=2; *off=addr-0xB8000u; return 1; }
    if(addr >= 0xE0000u && addr < 0xE8000u){ *plane=3; *off=addr-0xE0000u; return 1; }
    return 0;
}

static u32 pc98_vram_phys(unsigned plane, u32 off){
    static const u32 base[4] = {0xA8000u,0xB0000u,0xB8000u,0xE0000u};
    return base[plane & 3] + (off & 0x7FFFu);
}

static u8 pc98_vram_get8(PC98 *m, unsigned plane, u32 off){
    off &= (PC98_GFX_PLANE_STRIDE - 1u);
    return m->gfx_vram[m->access_page & 1u][plane & 3u][off];
}
static void pc98_vram_put8(PC98 *m, unsigned plane, u32 off, u8 v){
    off &= (PC98_GFX_PLANE_STRIDE - 1u);
    m->gfx_vram[m->access_page & 1u][plane & 3u][off] = v;
    /* Keep the conventional physical aliases coherent for diagnostics and
       for any code path that inspects the flat guest-memory image. */
    if((m->access_page & 1u) == 0u) m->mem[pc98_vram_phys(plane,off) & 0xFFFFFu] = v;
}
static u16 pc98_vram_get16(PC98 *m, unsigned plane, u32 off){ return (u16)(pc98_vram_get8(m,plane,off) | (pc98_vram_get8(m,plane,off+1) << 8)); }
static void pc98_vram_put16(PC98 *m, unsigned plane, u32 off, u16 v){ pc98_vram_put8(m,plane,off,(u8)v); pc98_vram_put8(m,plane,off+1,(u8)(v>>8)); }

static u16 pc98_tile_word(PC98 *m, unsigned plane, int odd, unsigned size){
    u8 t = m->grcg_tiles[plane & 3][0];
    if(size == 1) return odd ? m->grcg_tiles[plane & 3][1] : t;
    return (u16)(t | (t << 8));
}

static void pc98_egc_color_to_planes(u16 out[4], u8 color){
    for(unsigned p=0;p<4;p++) out[p] = (color & (1u<<p)) ? 0xFFFFu : 0x0000u;
}

static void pc98_egc_shift_reinit(PC98 *m);

static void pc98_egc_reset(PC98 *m){
    m->egc_access = 0;
    m->egc_fgc = 0;
    m->egc_lead_plane = 0;
    m->egc_compare_lead = 0;
    m->egc_lightsource = 0;
    m->egc_shiftinput = 0;
    m->egc_regload = 0;
    m->egc_rop = 0xF0;
    m->egc_mask = 0xFFFFu;
    m->egc_srcmask = 0xFFFFu;
    m->egc_maskef = 0xFFFFu;
    m->egc_shift_descend = 0;
    m->egc_shift_destbit = 0;
    m->egc_shift_srcbit = 0;
    m->egc_shift_length = 0x000Fu;
    m->egc_shift_remaining = 0x0010u;
    memset(m->egc_src,0,sizeof(m->egc_src));
    memset(m->egc_last_vram,0,sizeof(m->egc_last_vram));
    memset(m->egc_data,0,sizeof(m->egc_data));
    pc98_egc_color_to_planes(m->egc_fgcm, 0);
    pc98_egc_color_to_planes(m->egc_bgcm, 0);
    memset(m->egc_shift_buffer,0,sizeof(m->egc_shift_buffer));
    pc98_egc_shift_reinit(m);
}

static void pc98_egc_set_mask_part(PC98 *m, unsigned size, unsigned odd, u16 val){
    if(size == 2){
        m->egc_srcmask = val;
    } else if(odd){
        m->egc_srcmask = (u16)((m->egc_srcmask & 0x00FFu) | ((val & 0x00FFu) << 8));
    } else {
        m->egc_srcmask = (u16)((m->egc_srcmask & 0xFF00u) | (val & 0x00FFu));
    }
}

static void pc98_egc_set_word_part(u16 *dst, unsigned size, unsigned odd, u16 val){
    if(size == 2){
        *dst = val;
    } else if(odd){
        *dst = (u16)((*dst & 0x00FFu) | ((val & 0x00FFu) << 8));
    } else {
        *dst = (u16)((*dst & 0xFF00u) | (val & 0x00FFu));
    }
}

static u16 pc98_egc_get_word_part(u16 src, unsigned size, unsigned odd){
    if(size == 2) return src;
    return odd ? (u16)((src >> 8) & 0xFFu) : (u16)(src & 0xFFu);
}

static void pc98_egc_shift_reinit(PC98 *m){
    m->egc_shift_remaining = (u16)((m->egc_shift_length & 0x0FFFu) + 1u);
    m->egc_shift_srcbit_cur = m->egc_shift_srcbit & 0x0Fu;
    m->egc_shift_dstbit_cur = m->egc_shift_destbit & 0x0Fu;
    m->egc_shift_srcbit_orig = m->egc_shift_srcbit_cur & 7u;
    m->egc_shift_dstbit_orig = m->egc_shift_dstbit_cur & 7u;
    m->egc_shift_bufi = m->egc_shift_bufo = m->egc_shift_descend ? (u16)(sizeof(m->egc_shift_buffer) + 3u - 16u) : 0u;
    if((m->egc_shift_srcbit_orig) < (m->egc_shift_dstbit_orig)){
        m->egc_shift_right = (u8)(m->egc_shift_dstbit_orig - m->egc_shift_srcbit_orig);
        m->egc_shift_left = (u8)(8u - m->egc_shift_right);
    } else if((m->egc_shift_srcbit_orig) > (m->egc_shift_dstbit_orig)){
        m->egc_shift_left = (u8)(m->egc_shift_srcbit_orig - m->egc_shift_dstbit_orig);
        m->egc_shift_right = (u8)(8u - m->egc_shift_left);
    } else {
        m->egc_shift_right = 0;
        m->egc_shift_left = 0;
    }
    m->egc_shift_load = 0;
}

static void pc98_egc_buf_write(PC98 *m, u16 ofs, u16 val, unsigned size){
    unsigned ip = (m->egc_shift_bufi + ofs) & (sizeof(m->egc_shift_buffer) - 1u);
    m->egc_shift_buffer[ip] = (u8)val;
    if(size == 2){
        ip = (ip + 1u) & (sizeof(m->egc_shift_buffer) - 1u);
        m->egc_shift_buffer[ip] = (u8)(val >> 8);
    }
}

static u16 pc98_egc_buf_read(PC98 *m, u16 ofs, unsigned size){
    unsigned op = (m->egc_shift_bufo + ofs) & (sizeof(m->egc_shift_buffer) - 1u);
    u16 ret = m->egc_shift_buffer[op];
    if(size == 2){
        op = (op + 1u) & (sizeof(m->egc_shift_buffer) - 1u);
        ret |= (u16)m->egc_shift_buffer[op] << 8;
    }
    return ret;
}

static void pc98_egc_bufi_adv(PC98 *m, unsigned size){
    unsigned delta = size ? size : 1u;
    if(m->egc_shift_descend) m->egc_shift_bufi = (u16)((m->egc_shift_bufi + sizeof(m->egc_shift_buffer) - delta) & (sizeof(m->egc_shift_buffer) - 1u));
    else m->egc_shift_bufi = (u16)((m->egc_shift_bufi + delta) & (sizeof(m->egc_shift_buffer) - 1u));
}

static void pc98_egc_bufo_adv(PC98 *m, unsigned size){
    unsigned delta = size ? size : 1u;
    if(m->egc_shift_descend) m->egc_shift_bufo = (u16)((m->egc_shift_bufo + sizeof(m->egc_shift_buffer) - delta) & (sizeof(m->egc_shift_buffer) - 1u));
    else m->egc_shift_bufo = (u16)((m->egc_shift_bufo + delta) & (sizeof(m->egc_shift_buffer) - 1u));
}

static void pc98_egc_shift_input(PC98 *m, const u16 in[4], unsigned size, unsigned odd){
    (void)odd;
    u16 base = (u16)(m->egc_shift_descend ? (sizeof(m->egc_shift_buffer) + 1u - size) : 0u);
    pc98_egc_buf_write(m, (u16)(base + 0u),  in[0], size);
    pc98_egc_buf_write(m, (u16)(base + 4u),  in[1], size);
    pc98_egc_buf_write(m, (u16)(base + 8u),  in[2], size);
    pc98_egc_buf_write(m, (u16)(base + 12u), in[3], size);
    if(m->egc_shift_load <= 16u){
        pc98_egc_bufi_adv(m, size);
        if(size == 2){
            if(m->egc_shift_srcbit_cur >= 8u) pc98_egc_bufo_adv(m, 1);
            m->egc_shift_load = (u8)(m->egc_shift_load + (16u - m->egc_shift_srcbit_cur));
            m->egc_shift_srcbit_cur = 0;
        } else {
            if(m->egc_shift_srcbit_cur >= 8u) m->egc_shift_srcbit_cur -= 8u;
            else {
                m->egc_shift_load = (u8)(m->egc_shift_load + (8u - m->egc_shift_srcbit_cur));
                m->egc_shift_srcbit_cur = 0;
            }
        }
    }
    pc98_egc_set_mask_part(m, size, odd, size == 2 ? 0xFFFFu : 0x00FFu);
}

static u8 pc98_egc_dstbit_mask(PC98 *m){
    u8 mb;
    if(m->egc_shift_remaining >= 8u) mb = 0xFFu;
    else if(!m->egc_shift_descend) mb = (u8)(0xFFu << (8u - m->egc_shift_remaining));
    else mb = (u8)(0xFFu >> (8u - m->egc_shift_remaining));
    if(!m->egc_shift_descend) return (u8)(mb >> (m->egc_shift_dstbit_cur & 7u));
    return (u8)(mb << (m->egc_shift_dstbit_cur & 7u));
}

static void pc98_egc_shift_output_byte(PC98 *m, u16 out[4], unsigned odd, int recursive){
    if(!recursive){
        if(m->egc_shift_load < (8u - m->egc_shift_dstbit_cur)){
            pc98_egc_set_mask_part(m,1,odd,0);
            return;
        }
        m->egc_shift_load = (u8)(m->egc_shift_load - (8u - m->egc_shift_dstbit_cur));
    }
    if(m->egc_shift_dstbit_cur >= 8u){
        m->egc_shift_dstbit_cur -= 8u;
        pc98_egc_set_mask_part(m,1,odd,0);
        return;
    }
    pc98_egc_set_mask_part(m,1,odd,pc98_egc_dstbit_mask(m));
    if(m->egc_shift_dstbit_cur > 0u){
        unsigned bc = 8u - m->egc_shift_dstbit_cur;
        m->egc_shift_remaining = (m->egc_shift_remaining >= bc) ? (u16)(m->egc_shift_remaining - bc) : 0;
    } else {
        m->egc_shift_remaining = (m->egc_shift_remaining >= 8u) ? (u16)(m->egc_shift_remaining - 8u) : 0;
    }

    int do_adv_after = 0;
    if(m->egc_shift_srcbit_orig < m->egc_shift_dstbit_orig){
        if(m->egc_shift_dstbit_cur != 0u){
            for(unsigned p=0;p<4;p++){
                u16 v = m->egc_shift_descend ? (u16)(pc98_egc_buf_read(m,(u16)(p*4u),1) << m->egc_shift_right)
                                               : (u16)(pc98_egc_buf_read(m,(u16)(p*4u),1) >> m->egc_shift_right);
                pc98_egc_set_word_part(&out[p],1,odd,v);
            }
            m->egc_shift_dstbit_cur = 0;
        } else {
            if(m->egc_shift_descend) pc98_egc_bufo_adv(m,1);
            for(unsigned p=0;p<4;p++){
                u16 v;
                if(m->egc_shift_descend)
                    v = (u16)((pc98_egc_buf_read(m,(u16)(p*4u+1u),1) >> m->egc_shift_left) | (pc98_egc_buf_read(m,(u16)(p*4u),1) << m->egc_shift_right));
                else
                    v = (u16)((pc98_egc_buf_read(m,(u16)(p*4u),1) << m->egc_shift_left) | (pc98_egc_buf_read(m,(u16)(p*4u+1u),1) >> m->egc_shift_right));
                pc98_egc_set_word_part(&out[p],1,odd,v);
            }
            if(!m->egc_shift_descend) do_adv_after = 1;
        }
    } else if(m->egc_shift_srcbit_orig > m->egc_shift_dstbit_orig){
        m->egc_shift_dstbit_cur = 0;
        if(m->egc_shift_descend) pc98_egc_bufo_adv(m,1);
        for(unsigned p=0;p<4;p++){
            u16 v;
            if(m->egc_shift_descend)
                v = (u16)((pc98_egc_buf_read(m,(u16)(p*4u+1u),1) >> m->egc_shift_left) | (pc98_egc_buf_read(m,(u16)(p*4u),1) << m->egc_shift_right));
            else
                v = (u16)((pc98_egc_buf_read(m,(u16)(p*4u),1) << m->egc_shift_left) | (pc98_egc_buf_read(m,(u16)(p*4u+1u),1) >> m->egc_shift_right));
            pc98_egc_set_word_part(&out[p],1,odd,v);
        }
        if(!m->egc_shift_descend) do_adv_after = 1;
    } else {
        m->egc_shift_dstbit_cur = 0;
        for(unsigned p=0;p<4;p++) pc98_egc_set_word_part(&out[p],1,odd,pc98_egc_buf_read(m,(u16)(p*4u),1));
        do_adv_after = 1;
    }
    if(do_adv_after) pc98_egc_bufo_adv(m,1);
    if(!recursive && m->egc_shift_remaining == 0) pc98_egc_shift_reinit(m);
}

static void pc98_egc_shift_output(PC98 *m, u16 out[4], unsigned size, unsigned odd){
    if(size == 2){
        if(m->egc_shift_load < (16u - m->egc_shift_dstbit_cur)){
            pc98_egc_set_mask_part(m,2,odd,0);
            return;
        }
        m->egc_shift_load = (u8)(m->egc_shift_load - (16u - m->egc_shift_dstbit_cur));
        if(m->egc_shift_descend){
            pc98_egc_shift_output_byte(m,out,1,1);
            if(m->egc_shift_remaining != 0) pc98_egc_shift_output_byte(m,out,0,1);
            else pc98_egc_set_mask_part(m,1,0,0);
        } else {
            pc98_egc_shift_output_byte(m,out,0,1);
            if(m->egc_shift_remaining != 0) pc98_egc_shift_output_byte(m,out,1,1);
            else pc98_egc_set_mask_part(m,1,1,0);
        }
        if(m->egc_shift_remaining == 0) pc98_egc_shift_reinit(m);
        return;
    }
    pc98_egc_shift_output_byte(m,out,odd,0);
}

/* PC-98 BIOS data area and DIP switch reporting for the GDC dot clock.
   Bit 2 of 0:054Dh is the current clock, bit 5 the power-on setting; the
   8255 system port A reports the power-on setting inverted in bit 7. */
#define PC98_BIOS_DA_GDC_FLAGS 0x054Du
#define PC98_BIOS_DA_GDC_5MHZ  0x04u
#define PC98_BIOS_DA_GDC_BOOT5 0x20u
#define PC98_DIPSW2_BASE       0x63u
/* Port 6Ah commands 82h/83h and 84h/85h; the GDC runs at 5MHz only with both. */
#define PC98_GDC_CLOCK_BIT_1   0x01u
#define PC98_GDC_CLOCK_BIT_2   0x02u
#define PC98_GDC_CLOCK_BITS_5MHZ (PC98_GDC_CLOCK_BIT_1 | PC98_GDC_CLOCK_BIT_2)

/* Publish the current clock in the BIOS data area.  The guest's own clock
   bits are left alone: only the power-on entry point below seeds them. */
static void pc98_publish_gdc_clock(PC98 *m){
    if(!m->mem) return;
    u8 flags = m->mem[PC98_BIOS_DA_GDC_FLAGS];
    flags &= (u8)~(PC98_BIOS_DA_GDC_5MHZ | PC98_BIOS_DA_GDC_BOOT5);
    if(m->gdc_5mhz) flags |= PC98_BIOS_DA_GDC_5MHZ | PC98_BIOS_DA_GDC_BOOT5;
    m->mem[PC98_BIOS_DA_GDC_FLAGS] = flags;
}

/* Re-publish the clock flags after a load wipes the BIOS data area. */
static void pc98_reapply_gdc_clock(PC98 *m){
    pc98_publish_gdc_clock(m);
}

void pc98_set_gdc_clock(PC98 *m, enum PC98GdcClock clock){
    m->gdc_5mhz = (clock == PC98_GDC_CLOCK_5MHZ);
    m->gdc_clock_bits = m->gdc_5mhz ? PC98_GDC_CLOCK_BITS_5MHZ : 0u;
    pc98_publish_gdc_clock(m);
}

static void pc98_gdc_reset_draw(PC98 *m){
    m->gdc_dc = 0;
    m->gdc_d = 8;
    m->gdc_d2 = 8;
    m->gdc_d1 = 0xFFFFu;
    m->gdc_dm = 0xFFFFu;
}

static void pc98_gdc_init(PC98 *m){
    m->gdc_cmd = 0;
    m->gdc_mode1 = PC98_GDC_MODE1_BIOS;
    m->gdc_step = 0;
    m->gdc_param_wptr = 0;
    memset(m->gdc_param_tmp,0,sizeof(m->gdc_param_tmp));
    memset(m->gdc_param_ram,0,sizeof(m->gdc_param_ram));
    memset(m->gdc_display_param_ram,0,sizeof(m->gdc_display_param_ram));
    /* DOSBox-X models the PC-98 graphics GDC with a default display
       partition covering the screen: SAD=0, LEN=0x3ff.  Initializing our
       small PRAM subset the same way avoids a transient all-zero PRAM state
       being mistaken for a mode override before VG2 programs its own
       transition partitions. */
    m->gdc_param_ram[0] = 0x00;
    m->gdc_param_ram[1] = 0x00;
    m->gdc_param_ram[2] = 0xF0;
    m->gdc_param_ram[3] = 0x3F;
    memcpy(m->gdc_display_param_ram,m->gdc_param_ram,sizeof(m->gdc_display_param_ram));
    memset(m->gdc_tx,0xFF,sizeof(m->gdc_tx));
    m->gdc_pitch = 40;
    m->gdc_display_pitch = 40;
    m->gdc_active_display_lines = 400;
    m->gdc_active_display_words = 80;
    m->gdc_vertical_front_porch = 7;
    m->gdc_vertical_sync_width = 8;
    m->gdc_vertical_back_porch = 25;
    m->gdc_row_height = 1;
    m->gdc_doublescan = 0;
    m->gdc_display_active_lines = 400;
    m->gdc_display_active_words = 40;
    m->gdc_display_vertical_front_porch = 7;
    m->gdc_display_vertical_sync_width = 8;
    m->gdc_display_vertical_back_porch = 25;
    m->gdc_display_row_height = 1;
    m->gdc_display_doublescan = 0;
    m->display_page = 0;
    m->display_page_latched = 0;
    m->access_page = 0;
    m->gdc_zoom = 0;
    m->gdc_mode = 0;
    m->gdc_ope = 0;
    m->gdc_dir = 0;
    m->gdc_dad = 0;
    m->gdc_ead = 0;
    m->gdc_frame_start_cycle = 0;
    m->gdc_frame_cycles = 20000u;
    m->scanout_lines_done = 0;
    m->scanout_valid = 0;
    m->scanout_active = 0;
    pc98_gdc_reset_draw(m);
}

static const struct { int x,y,x2,y2; } pc98_gdc_vectdir[16] = {
    { 0, 1, 1, 0 }, { 1, 1, 1,-1 }, { 1, 0, 0,-1 }, { 1,-1,-1,-1 },
    { 0,-1,-1, 0 }, {-1,-1,-1, 1 }, {-1, 0, 0, 1 }, {-1, 1, 1, 1 },
    { 0, 1, 1, 1 }, { 1, 1, 1, 0 }, { 1, 0, 1,-1 }, { 1,-1, 0,-1 },
    { 0,-1,-1,-1 }, {-1,-1,-1, 0 }, {-1, 0,-1, 1 }, {-1, 1, 0, 1 }
};

static u32 pc98_gdc_base(PC98 *m){
    (void)m;
    static const u32 base[4] = {0xE0000u,0xA8000u,0xB0000u,0xB8000u};
    return base[(m->gdc_ead >> 14u) & 3u];
}

static void pc98_gdc_prepare(PC98 *m, u16 *x, u16 *y, u16 *pat){
    *pat = (u16)(((u16)m->gdc_tx[1] << 8) | m->gdc_tx[0]);
    *x = (u16)((((m->gdc_ead & 0x3FFFu) % 40u) << 4) + m->gdc_dad);
    *y = (u16)((m->gdc_ead & 0x3FFFu) / 40u);
}

static void pc98_gdc_write_dot(PC98 *m, u16 x, u16 y, u16 *pattern){
    u16 dot = (u16)(*pattern & 1u);
    *pattern = (u16)((*pattern >> 1u) | (dot << 15u));
    u32 dpitch = m->gdc_pitch ? m->gdc_pitch : 40u;
    u32 word = (u32)(x >> 4);
    u8 bit = (u8)((x ^ 8u) & 15u);
    if(word >= dpitch || y >= PC98_GFX_H) return;
    u32 off = (word + (u32)y * dpitch) * 2u;
    if(off >= PC98_GFX_PLANE_STRIDE) return;
    u32 addr = pc98_gdc_base(m) + off;
    u16 mask = (u16)(0x8000u >> bit);
    if(((m->vramop & 0x0Eu) == 0x0Au) || ((m->vramop & 0x0Cu) == 0x0Cu)){
        if(dot && (m->gdc_mode == 0 || m->gdc_mode == 1 || m->gdc_mode == 3)){
            (void)pc98_mmio_read(addr,2);
            pc98_mmio_write(addr,mask,2);
        }
        return;
    }
    u16 old = (u16)pc98_mmio_read(addr,2);
    u16 nv = old;
    if(!dot){
        if(m->gdc_mode == 0) nv = (u16)(old & ~mask);
    } else {
        if(m->gdc_mode == 0 || m->gdc_mode == 3) nv = (u16)(old | mask);
        else if(m->gdc_mode == 1) nv = (u16)(old ^ mask);
        else nv = (u16)(old & ~mask);
    }
    if(nv != old) pc98_mmio_write(addr,nv,2);
}

static void pc98_gdc_pset(PC98 *m){ u16 x,y,pat; pc98_gdc_prepare(m,&x,&y,&pat); pc98_gdc_write_dot(m,x,y,&pat); }

static void pc98_gdc_line(PC98 *m){
    u16 x,y,pat; pc98_gdc_prepare(m,&x,&y,&pat);
    if(m->gdc_dc == 0){ pc98_gdc_write_dot(m,x,y,&pat); return; }
    for(u16 i=0;i<=m->gdc_dc;i++){
        u16 xx=x, yy=y;
        switch(m->gdc_dir & 7){
        case 0: xx=(u16)(x + ((((u32)m->gdc_d1*i)/m->gdc_dc + 1u)>>1)); yy=(u16)(y+i); break;
        case 1: xx=(u16)(x+i); yy=(u16)(y + ((((u32)m->gdc_d1*i)/m->gdc_dc + 1u)>>1)); break;
        case 2: xx=(u16)(x+i); yy=(u16)(y - ((((u32)m->gdc_d1*i)/m->gdc_dc + 1u)>>1)); break;
        case 3: xx=(u16)(x + ((((u32)m->gdc_d1*i)/m->gdc_dc + 1u)>>1)); yy=(u16)(y-i); break;
        case 4: xx=(u16)(x - ((((u32)m->gdc_d1*i)/m->gdc_dc + 1u)>>1)); yy=(u16)(y-i); break;
        case 5: xx=(u16)(x-i); yy=(u16)(y - ((((u32)m->gdc_d1*i)/m->gdc_dc + 1u)>>1)); break;
        case 6: xx=(u16)(x-i); yy=(u16)(y + ((((u32)m->gdc_d1*i)/m->gdc_dc + 1u)>>1)); break;
        case 7: xx=(u16)(x - ((((u32)m->gdc_d1*i)/m->gdc_dc + 1u)>>1)); yy=(u16)(y+i); break;
        }
        pc98_gdc_write_dot(m,xx,yy,&pat);
    }
}

static void pc98_gdc_text(PC98 *m){
    u16 x,y,drawpat; pc98_gdc_prepare(m,&x,&y,&drawpat);
    u8 multiple = (u8)(m->gdc_zoom + 1u);
    u8 dir = (u8)(((m->gdc_ope & 0x80u) >> 4u) | (m->gdc_dir & 7u));
    u16 sx = m->gdc_d;
    u16 sy = (u16)(m->gdc_dc + 1u);
    u16 patnum = 0;
    u16 cy0=y;
    drawpat = 0xFFFFu;
    while(sy--){
        u8 muly = multiple;
        patnum--;
        while(muly--){
            u16 cx=x, cy=cy0;
            u8 bit = m->gdc_tx[patnum & 7u];
            u16 xrem=sx;
            while(xrem--){
                u8 mulx=multiple;
                if(bit & 1u){
                    bit = (u8)((bit >> 1u) | 0x80u);
                    while(mulx--){ pc98_gdc_write_dot(m,cx,cy,&drawpat); cx=(u16)(cx+pc98_gdc_vectdir[dir].x); cy=(u16)(cy+pc98_gdc_vectdir[dir].y); }
                } else {
                    bit >>= 1u;
                    while(mulx--){ cx=(u16)(cx+pc98_gdc_vectdir[dir].x); cy=(u16)(cy+pc98_gdc_vectdir[dir].y); }
                }
            }
            x=(u16)(x+pc98_gdc_vectdir[dir].x2);
            cy0=(u16)(cy0+pc98_gdc_vectdir[dir].y2);
        }
    }
}

static u16 pc98_gdc_circle_sagitta(u16 radius, unsigned step, unsigned diagonal_major){
    if(!radius || !diagonal_major) return 0;

    /*
       uPD7220/PC-98 circle vectors are parameterized by an octant offset.  NP2kai
       implements this with a precomputed radius table and draws one of the eight
       octants according to DIR.  Use the same geometry directly here to keep this
       HLE path chip-level rather than game-specific.
    */
    double q = ((double)step * 0.70710678118654752440) / (double)diagonal_major;
    if(q > 1.0) q = 1.0;
    double inside = 1.0 - q * q;
    if(inside < 0.0) inside = 0.0;
    double sagitta = (double)radius * (1.0 - sqrt(inside));
    if(sagitta < 0.0) sagitta = 0.0;
    if(sagitta > 65535.0) sagitta = 65535.0;
    return (u16)(sagitta + 0.5);
}

static void pc98_gdc_circle(PC98 *m){
    u16 x,y,pat; pc98_gdc_prepare(m,&x,&y,&pat);
    unsigned radius = (unsigned)m->gdc_d & 0x3FFFu;
    unsigned major = (radius * 10000u + 14141u) / 14142u;
    if(!major){ pc98_gdc_write_dot(m,x,y,&pat); return; }

    unsigned start = (unsigned)m->gdc_dm & 0x3FFFu;
    unsigned end = (unsigned)m->gdc_dc & 0x3FFFu;
    if(end > major) end = major;
    if(start > end) return;

    for(unsigned i=start; i<=end; i++){
        u16 s = pc98_gdc_circle_sagitta((u16)radius, i, major);
        u16 xx=x, yy=y;
        switch(m->gdc_dir & 7u){
        case 0: xx=(u16)(x+s); yy=(u16)(y+i); break;
        case 1: xx=(u16)(x+i); yy=(u16)(y+s); break;
        case 2: xx=(u16)(x+i); yy=(u16)(y-s); break;
        case 3: xx=(u16)(x+s); yy=(u16)(y-i); break;
        case 4: xx=(u16)(x-s); yy=(u16)(y-i); break;
        case 5: xx=(u16)(x-i); yy=(u16)(y-s); break;
        case 6: xx=(u16)(x-i); yy=(u16)(y+s); break;
        case 7: xx=(u16)(x-s); yy=(u16)(y+i); break;
        }
        pc98_gdc_write_dot(m,xx,yy,&pat);
        if(i == 0x3FFFu) break;
    }
}

static void pc98_gdc_box(PC98 *m){
    u16 x,y,pat; pc98_gdc_prepare(m,&x,&y,&pat);
    for(u16 i=0;i<m->gdc_d;i++){ pc98_gdc_write_dot(m,x,y,&pat); x=(u16)(x+pc98_gdc_vectdir[m->gdc_dir&15].x); y=(u16)(y+pc98_gdc_vectdir[m->gdc_dir&15].y); }
    for(u16 i=0;i<m->gdc_d2;i++){ pc98_gdc_write_dot(m,x,y,&pat); x=(u16)(x+pc98_gdc_vectdir[m->gdc_dir&15].x2); y=(u16)(y+pc98_gdc_vectdir[m->gdc_dir&15].y2); }
    for(u16 i=0;i<m->gdc_d;i++){ pc98_gdc_write_dot(m,x,y,&pat); x=(u16)(x-pc98_gdc_vectdir[m->gdc_dir&15].x); y=(u16)(y-pc98_gdc_vectdir[m->gdc_dir&15].y); }
    for(u16 i=0;i<m->gdc_d2;i++){ pc98_gdc_write_dot(m,x,y,&pat); x=(u16)(x-pc98_gdc_vectdir[m->gdc_dir&15].x2); y=(u16)(y-pc98_gdc_vectdir[m->gdc_dir&15].y2); }
}

static void pc98_gdc_exec(PC98 *m, u8 command){
    u8 op = m->gdc_ope;

    /*
       VECTW OPE is a bit field, not a simple enum.  NP2kai's draw path executes
       pset only when no vector bits are present, and otherwise dispatches each
       enabled vector primitive.  Preserve text drawing's existing WDAT command
       gate, but add the missing circle/arc bit (0x20) and stop dropping combined
       vector operations.
    */
    if((op & 0x78u) == 0u) pc98_gdc_pset(m);
    if(op & 0x08u) pc98_gdc_line(m);
    if((op & 0x10u) && command == 0x68u) pc98_gdc_text(m);
    if(op & 0x20u) pc98_gdc_circle(m);
    if(op & 0x40u) pc98_gdc_box(m);

    pc98_gdc_reset_draw(m);
}

static void pc98_gdc_take_cursor_pos(PC98 *m){
    if(m->gdc_step >= 2){ m->gdc_ead = (u32)m->gdc_param_tmp[0] | ((u32)m->gdc_param_tmp[1] << 8); }
    if(m->gdc_step >= 3){ m->gdc_ead |= (u32)(m->gdc_param_tmp[2] & 0x03u) << 16; m->gdc_dad = (u8)((m->gdc_param_tmp[2] >> 4u) & 0x0Fu); }
}

static void pc98_gdc_vectw(PC98 *m){
    switch(m->gdc_step){
    case 1: m->gdc_ope = m->gdc_param_tmp[0] & 0xF8u; m->gdc_dir = m->gdc_param_tmp[0] & 7u; break;
    case 2: m->gdc_dc = m->gdc_param_tmp[1]; break;
    case 3: m->gdc_dc |= (u16)(m->gdc_param_tmp[2] & 0x3Fu) << 8; break;
    case 4: m->gdc_d = m->gdc_param_tmp[3]; break;
    case 5: m->gdc_d |= (u16)(m->gdc_param_tmp[4] & 0x3Fu) << 8; break;
    case 6: m->gdc_d2 = m->gdc_param_tmp[5]; break;
    case 7: m->gdc_d2 |= (u16)(m->gdc_param_tmp[6] & 0x3Fu) << 8; break;
    case 8: m->gdc_d1 = m->gdc_param_tmp[7]; break;
    case 9: m->gdc_d1 |= (u16)(m->gdc_param_tmp[8] & 0x3Fu) << 8; break;
    case 10: m->gdc_dm = m->gdc_param_tmp[9]; break;
    case 11: m->gdc_dm |= (u16)(m->gdc_param_tmp[10] & 0x3Fu) << 8; break;
    }
}

enum GdcPramCommand {
    GDC_PRAM_LOAD = 0x70,
    GDC_PRAM_LOAD_LAST = 0x7F,
    GDC_PRAM_PATTERN_START = 8,
    GDC_PRAM_SIZE = 16,
    GDC_PRAM_INDEX_MASK = 0x0F,
};

static void pc98_gdc_write_cmd(PC98 *m, u8 v){
    m->gdc_cmd = v;
    m->gdc_step = 0;
    if(v >= GDC_PRAM_LOAD && v <= GDC_PRAM_LOAD_LAST){
        m->gdc_param_wptr = v & GDC_PRAM_INDEX_MASK;
        m->gdc_cmd = GDC_PRAM_LOAD;
        return;
    }
    switch(v){
    case 0x00:
        /* Reset the drawing parser but do not forcibly blank the HLE graphics
           layer.  VG2 relies on BIOS-initialized display state and may not
           send a matching START DISPLAY command after every reset. */
        pc98_gdc_reset_draw(m);
        break;
    case 0x0C: case 0x0D: /* display blank/display enable */
    case 0x0E: case 0x0F: /* sync with display-enable bit */
        m->show_graphics = v & 1u;
        m->gdc_cmd = v & 0xFEu;
        break;
    case 0x20: case 0x21: case 0x22: case 0x23: m->gdc_mode = v & 3u; break;
    case 0x6B: m->show_graphics = 1; break;
    case 0x68: case 0x6C: pc98_gdc_exec(m,v); m->show_graphics = 1; break;
    default: break;
    }
}

static void pc98_gdc_take_sync_params(PC98 *m){
    /* uPD7220 RESET/SYNC parameter block, mirrored after the DOSBox-X
       model: P2 is active words minus two; P7/P8 hold active display lines. */
    u16 aw = (u16)m->gdc_param_tmp[1] + 2u;
    u16 vs = (u16)(m->gdc_param_tmp[2] >> 5) | (u16)((m->gdc_param_tmp[3] & 0x03u) << 3);
    u16 vfp = (u16)(m->gdc_param_tmp[5] & 0x3Fu);
    u16 al = (u16)m->gdc_param_tmp[6] | (u16)((m->gdc_param_tmp[7] & 0x03u) << 8);
    u16 vbp = (u16)(m->gdc_param_tmp[7] >> 2);
    if(aw) m->gdc_active_display_words = aw;
    if(al) m->gdc_active_display_lines = al;
    m->gdc_vertical_sync_width = vs ? vs : 8u;
    m->gdc_vertical_front_porch = vfp;
    m->gdc_vertical_back_porch = vbp ? vbp : 25u;
}

static void pc98_gdc_take_char_setup(PC98 *m){
    /* CCHAR P1 low five bits are lines-per-row minus one.  For the slave
       graphics GDC, DOSBox-X uses this to derive the 200-line/doublescan
       state.  Keep the value for the renderer instead of guessing it later. */
    u8 rh = (u8)((m->gdc_param_tmp[0] & 0x1Fu) + 1u);
    if(!rh) rh = 1;
    m->gdc_row_height = rh;
    m->gdc_doublescan = (rh > 1u);
}

static void pc98_gdc_write_param(PC98 *m, u8 v){
    switch(m->gdc_cmd){
    case 0x00: case 0x0E:
        /* RESET/SYNC have an eight-byte parameter block on the real uPD7220. */
        if(m->gdc_step < sizeof(m->gdc_param_tmp)) m->gdc_param_tmp[m->gdc_step] = v;
        m->gdc_step++;
        if(m->gdc_step == 8) pc98_gdc_take_sync_params(m);
        break;
    case 0x0C:
        /* Display blank/enable has no parameter block.  Ignore accidental writes
           here rather than letting them desynchronise later command parsing. */
        m->gdc_step++;
        break;
    case 0x46: m->gdc_zoom = v & 0x0Fu; m->gdc_step++; break;
    case 0x47: m->gdc_pitch = v ? v : 0x100u; m->gdc_step++; break;
    case 0x49:
        if(m->gdc_step < sizeof(m->gdc_param_tmp)) m->gdc_param_tmp[m->gdc_step++] = v;
        pc98_gdc_take_cursor_pos(m);
        break;
    case 0x4B:
        if(m->gdc_step < sizeof(m->gdc_param_tmp)) m->gdc_param_tmp[m->gdc_step++] = v;
        if(m->gdc_step == 1) pc98_gdc_take_char_setup(m);
        break;
    case 0x4C:
        if(m->gdc_step < sizeof(m->gdc_param_tmp)){ m->gdc_param_tmp[m->gdc_step++] = v; pc98_gdc_vectw(m); }
        break;
    case GDC_PRAM_LOAD:
        /* PRAM bytes 8-15 also form the graphics pattern register. */
        if(m->gdc_param_wptr < GDC_PRAM_SIZE){
            unsigned index = m->gdc_param_wptr++;
            m->gdc_param_ram[index] = v;
            if(index >= GDC_PRAM_PATTERN_START){
                m->gdc_tx[index - GDC_PRAM_PATTERN_START] = v;
            }
        }
        break;
    default: m->gdc_step++; break;
    }
}

static void pc98_egc_write_reg(PC98 *m, u16 port, u16 val){
    unsigned idx = (port >> 1u) & 7u;
    m->egc_raw[idx] = val;
    switch(port & 0x0E){
    case 0x00: /* 04A0h: active/access plane mask. 0 bit means writable. */
        m->egc_access = (u8)val;
        break;
    case 0x02: /* 04A2h: lead plane and foreground/background/pattern source select */
        m->egc_fgc = (u8)((val >> 13) & 3);
        m->egc_lead_plane = (u8)((val >> 8) & 15);
        break;
    case 0x04: /* 04A4h: raster op/mode */
        m->egc_compare_lead = (u8)((((val >> 13) & 1) ^ 1) & 1);
        m->egc_lightsource = (u8)((val >> 11) & 3);
        m->egc_shiftinput = (u8)((val >> 10) & 1);
        m->egc_regload = (u8)((val >> 8) & 3);
        m->egc_rop = (u8)val;
        break;
    case 0x06: /* 04A6h: foreground color */
        m->egc_foreground_color = (u8)val;
        pc98_egc_color_to_planes(m->egc_fgcm, (u8)val);
        break;
    case 0x08: /* 04A8h: mask, valid when pattern register source is selected. */
        if(m->egc_fgc == 0){ m->egc_mask = val; m->egc_maskef = val; }
        break;
    case 0x0A: /* 04AAh: background color */
        m->egc_background_color = (u8)val;
        pc98_egc_color_to_planes(m->egc_bgcm, (u8)val);
        break;
    case 0x0C: /* 04ACh: bit address/shift. */
        m->egc_shift_descend = (val >> 12) & 1u;
        m->egc_shift_destbit = (u8)((val >> 4) & 0x0Fu);
        m->egc_shift_srcbit = (u8)(val & 0x0Fu);
        pc98_egc_shift_reinit(m);
        break;
    case 0x0E: /* 04AEh: bit length (register contains length - 1). */
        m->egc_shift_length = (u16)(val & 0x0FFFu);
        pc98_egc_shift_reinit(m);
        break;
    }
}

static void pc98_egc_write_reg_byte(PC98 *m, u16 port, u8 val){
    unsigned idx = (port >> 1u) & 7u;
    u16 old = m->egc_raw[idx];
    if(port & 1) old = (u16)((old & 0x00FFu) | ((u16)val << 8));
    else old = (u16)((old & 0xFF00u) | val);
    pc98_egc_write_reg(m, (u16)(port & 0xFFFEu), old);
}

static void egc_select_pattern(PC98 *m, u16 pat[4]){
    if(m->egc_fgc == 1){ memcpy(pat, m->egc_bgcm, sizeof(u16)*4); return; }
    if(m->egc_fgc == 2){ memcpy(pat, m->egc_fgcm, sizeof(u16)*4); return; }
    if(m->egc_fgc == 3){
        /* NP2Kai's 6000h fgbg mode uses foreground for B/R and background
           for G/E.  It is not the ordinary pattern-register mode. */
        pat[0]=m->egc_fgcm[0]; pat[1]=m->egc_fgcm[1];
        pat[2]=m->egc_bgcm[2]; pat[3]=m->egc_bgcm[3];
        return;
    }
    /* Pattern load mode is an exact two-bit mode.  Mode 3 must not be
       mistaken for mode 1.  egc_data is the EGC pattern register bank. */
    for(unsigned p=0;p<4;p++) pat[p] = (m->egc_regload == 1) ? m->egc_src[p] : m->egc_data[p];
}

static void egc_rop_generic(PC98 *m, u32 off, u16 out[4]){
    u16 pat[4], dst[4];
    egc_select_pattern(m, pat);
    for(unsigned p=0;p<4;p++) dst[p] = pc98_vram_get16(m,p,off & ~1u);
    for(unsigned p=0;p<4;p++){
        u16 r = 0, P = pat[p], S = m->egc_src[p], D = dst[p];
        u8 op = m->egc_rop;
        if(op & 0x80) r |= ( P &  S &  D);
        if(op & 0x40) r |= ((u16)~P &  S &  D);
        if(op & 0x20) r |= ( P &  S & (u16)~D);
        if(op & 0x10) r |= ((u16)~P &  S & (u16)~D);
        if(op & 0x08) r |= ( P & (u16)~S &  D);
        if(op & 0x04) r |= ((u16)~P & (u16)~S &  D);
        if(op & 0x02) r |= ( P & (u16)~S & (u16)~D);
        if(op & 0x01) r |= ((u16)~P & (u16)~S & (u16)~D);
        out[p] = r;
    }
}

static u32 pc98_egc_read(PC98 *m, u32 addr, unsigned size){
    unsigned plane; u32 off; if(!pc98_vram_decode(addr,&plane,&off)) return 0xFFFFFFFFu;
    if(size == 2 && (off & 1)) return pc98_egc_read(m,addr,1) | (pc98_egc_read(m,addr+1,1) << 8);
    unsigned odd = off & 1u;
    u32 aligned = off & (size == 2 ? ~1u : ~0u);
    for(unsigned p=0;p<4;p++){
        m->egc_last_vram[p] = (size == 2) ? pc98_vram_get16(m,p,aligned) : pc98_vram_get8(m,p,off);
    }

    if(!m->egc_shiftinput){
        pc98_egc_shift_input(m, m->egc_last_vram, size, odd);
        pc98_egc_shift_output(m, m->egc_src, size, odd);
    }

    if(m->egc_regload == 1){
        for(unsigned p=0;p<4;p++)
            pc98_egc_set_word_part(&m->egc_data[p],size,odd,m->egc_last_vram[p]);
    }

    if(m->egc_compare_lead){
        unsigned lp = m->egc_lead_plane & 3u;
        if(!m->egc_shiftinput) return pc98_egc_get_word_part(m->egc_src[lp], size, odd);
        return (size == 2) ? pc98_vram_get16(m,lp,aligned) : pc98_vram_get8(m,lp,off);
    }
    return (size == 2) ? pc98_vram_get16(m,plane,aligned) : pc98_vram_get8(m,plane,off);
}

static void pc98_egc_make_write_data(PC98 *m, u32 aligned, u32 value, unsigned size, unsigned odd, u16 out[4]){
    m->egc_maskef = m->egc_mask;
    if(m->egc_lightsource == 1){
        if(m->egc_shiftinput){
            u16 v = (size == 2) ? (u16)value : (u16)(value & 0xffu);
            if(size == 1) v |= (u16)(v << 8);
            u16 in[4] = {v,v,v,v};
            pc98_egc_shift_input(m, in, size, odd);
            pc98_egc_shift_output(m, m->egc_src, size, odd);
        }
        m->egc_maskef = (u16)(m->egc_maskef & m->egc_srcmask);
        egc_rop_generic(m, aligned, out);
        return;
    }

    if(m->egc_lightsource == 2){
        u16 v = (size == 2) ? (u16)value : (u16)(value & 0xffu);
        if(size == 1) v |= (u16)(v << 8);
        /* NP2Kai's word path always advances the EGC shifter (SHIFTW2),
           while the byte path does so only when shift-input is selected. */
        if(size == 2 || m->egc_shiftinput){
            u16 in[4] = {v,v,v,v};
            pc98_egc_shift_input(m, in, size, odd);
            pc98_egc_shift_output(m, m->egc_src, size, odd);
            m->egc_maskef = (u16)(m->egc_maskef & m->egc_srcmask);
        }
        if(m->egc_fgc == 1){ memcpy(out, m->egc_bgcm, sizeof(u16)*4); return; }
        if(m->egc_fgc == 2){ memcpy(out, m->egc_fgcm, sizeof(u16)*4); return; }
        if(size == 2) memcpy(out,m->egc_data,sizeof(u16)*4);
        else memcpy(out,m->egc_src,sizeof(u16)*4);
        return;
    }

    u16 v = (size == 2) ? (u16)value : (u16)(value & 0xffu);
    if(size == 1) v |= (u16)(v << 8);
    for(unsigned p=0;p<4;p++) out[p] = v;
    /* NP2Kai's direct word write uses SHIFTW2 even when the operation source
       is the CPU data itself, so length/end masks still apply. */
    if(size == 2){
        u16 in[4] = {v,v,v,v};
        pc98_egc_shift_input(m,in,size,odd);
        pc98_egc_shift_output(m,m->egc_src,size,odd);
        m->egc_maskef = (u16)(m->egc_maskef & m->egc_srcmask);
    }
}

static void pc98_egc_write(PC98 *m, u32 addr, u32 value, unsigned size){
    unsigned plane; u32 off; if(!pc98_vram_decode(addr,&plane,&off)) return;
    if(size == 2 && (off & 1)){ pc98_egc_write(m, addr, value & 0xff, 1); pc98_egc_write(m, addr+1, value >> 8, 1); return; }
    unsigned odd = off & 1u;
    u32 aligned = off & (size == 2 ? ~1u : ~0u);
    if(m->egc_regload == 2){
        for(unsigned p=0;p<4;p++){
            u16 v = (size == 2) ? pc98_vram_get16(m,p,aligned) : pc98_vram_get8(m,p,off);
            pc98_egc_set_word_part(&m->egc_data[p],size,odd,v);
        }
    }

    u16 rop[4];
    pc98_egc_make_write_data(m, aligned, value, size, odd, rop);
    u16 accmask = m->egc_maskef;
    if(size == 1) accmask = odd ? (u16)((accmask >> 8) & 0xffu) : (u16)(accmask & 0xffu);
    if(!accmask) return;

    for(unsigned p=0;p<4;p++) if(!(m->egc_access & (1u<<p))){
        if(size == 2){
            u16 old = pc98_vram_get16(m,p,aligned);
            u16 nv = (u16)((old & ~accmask) | (rop[p] & accmask));
            pc98_vram_put16(m,p,aligned,nv);
        } else {
            u8 old = pc98_vram_get8(m,p,off);
            u8 rv = (u8)(odd ? (rop[p] >> 8) : rop[p]);
            u8 mask = (u8)accmask;
            pc98_vram_put8(m,p,off,(u8)((old & ~mask) | (rv & mask)));
        }
    }
}

static u32 pc98_grcg_read(PC98 *m, u32 addr, unsigned size){
    unsigned plane; u32 off; if(!pc98_vram_decode(addr,&plane,&off)) return 0xFFFFFFFFu;
    if(size == 2 && (off & 1)) return pc98_grcg_read(m,addr,1) | (pc98_grcg_read(m,addr+1,1)<<8);
    if(!VRAMOP_GRCG_ACTIVE(m) || VRAMOP_EGC_ACTIVE(m))
        return size == 2 ? pc98_vram_get16(m,plane,off) : pc98_vram_get8(m,plane,off);
    if(VRAMOP_GRCG_RMW(m)) /* RMW mode reads the selected plane normally */
        return size == 2 ? pc98_vram_get16(m,plane,off) : pc98_vram_get8(m,plane,off);
    u16 r = 0;
    for(unsigned p=0;p<4;p++) if(!(m->grcg_mode & (1u<<p))){
        u16 b = size == 2 ? pc98_vram_get16(m,p,off) : pc98_vram_get8(m,p,off);
        u16 t = pc98_tile_word(m,p,off&1,size);
        r |= (u16)(b ^ t);
    }
    r = (u16)~r;
    return size == 2 ? r : (r & 0xffu);
}

static void pc98_grcg_write(PC98 *m, u32 addr, u32 value, unsigned size){
    unsigned plane; u32 off; if(!pc98_vram_decode(addr,&plane,&off)) return;
    if(size == 2 && (off & 1)){ pc98_grcg_write(m,addr,value&0xff,1); pc98_grcg_write(m,addr+1,value>>8,1); return; }
    if(VRAMOP_EGC_ACTIVE(m)){ pc98_egc_write(m,addr,value,size); return; }
    if(!VRAMOP_GRCG_ACTIVE(m)){
        if(size == 2) pc98_vram_put16(m,plane,off,(u16)value); else pc98_vram_put8(m,plane,off,(u8)value);
        return;
    }
    for(unsigned p=0;p<4;p++) if(!(m->grcg_mode & (1u<<p))){
        u16 t = pc98_tile_word(m,p,off&1,size);
        if(VRAMOP_GRCG_RMW(m)){ /* RMW */
            if(size == 2){ u16 old=pc98_vram_get16(m,p,off); u16 mask=(u16)~value; pc98_vram_put16(m,p,off,(u16)((old & mask) | ((u16)value & t))); }
            else { u8 old=pc98_vram_get8(m,p,off); u8 mask=(u8)~value; pc98_vram_put8(m,p,off,(u8)((old & mask) | ((u8)value & (u8)t))); }
        } else { /* TDW: write tile data, CPU value ignored */
            if(size == 2) pc98_vram_put16(m,p,off,t); else pc98_vram_put8(m,p,off,(u8)t);
        }
    }
}

u32 pc98_mmio_read(u32 addr, u32 size){
    PC98 *m=g_machine; if(!m) return 0xFFFFFFFFu;
    if(m->djgpp_mode){
        if(addr==0xE0100u) return m->pegc_pixelmode;
        if(addr==0xE0102u) return m->pegc_fb_enable;
    }
    if(VRAMOP_EGC_ACTIVE(m)) return pc98_egc_read(m,addr,size);
    return pc98_grcg_read(m,addr,size);
}

void pc98_mmio_write(u32 addr, u32 value, u32 size){
    PC98 *m=g_machine; if(!m) return;
    if(m->djgpp_mode){
        /* PEGC control MMIO in the E-segment window. */
        if(addr==0xE0100u){ m->pegc_pixelmode=(u8)(value&1u); return; } /* 0=packed,1=plane */
        if(addr==0xE0102u){ m->pegc_fb_enable=(u8)(value&1u); return; } /* linear FB enable */
    }
    /* Render-on-demand must also happen on VRAM writes.  Without this, data
       written after a raster has theoretically been scanned out can leak
       backward into already-visible lines when pc98_render() samples the final
       VRAM image at frame end. */
    pc98_scanout_render_to_current(m);
    pc98_grcg_write(m,addr,value,size);
    m->show_graphics = 1;
}

static u16 int_entry_off(unsigned vector){
    return (u16)(PC98_INT_ENTRY_OFF + vector * PC98_INT_ENTRY_SIZE);
}

/* The vector whose BIOS entry holds the INT just run, or -1. */
static int int_entry_vector(const CPUState *cpu){
    u32 base = ((u32)PC98_INT_STUB_SEG << 4) + PC98_INT_ENTRY_OFF;
    u32 at = cpu->regs.eip - 2u;                    /* the INT n of the entry */
    if(at < base || at >= base + 256u * PC98_INT_ENTRY_SIZE) return -1;
    if((at - base) % PC98_INT_ENTRY_SIZE) return -1;
    return (int)((at - base) / PC98_INT_ENTRY_SIZE);
}

/* The ROM code the default vectors point at: the shared IRET and each
   vector's "INT n; IRET" entry. */
static void install_bios_entries(PC98 *m){
    for(unsigned i=0;i<256;i++){
        u32 entry = ((u32)PC98_INT_STUB_SEG << 4) + int_entry_off(i);
        m->mem[entry] = 0xCD; m->mem[entry + 1] = (u8)i; m->mem[entry + 2] = 0xCF; m->mem[entry + 3] = 0x90;
    }
    m->mem[((u32)PC98_INT_STUB_SEG << 4) + PC98_INT_STUB_OFF] = 0xCF;
}

static void install_default_interrupt_stubs(PC98*m){
    install_bios_entries(m);
    for(int i=0;i<256;i++){
        if((!m->int_vec_seg[i] && !m->int_vec_off[i]) ||
           (m->int_vec_seg[i] == PC98_INT_STUB_SEG && m->int_vec_off[i] == PC98_INT_STUB_OFF)){
            m->int_vec_seg[i]=PC98_INT_STUB_SEG; m->int_vec_off[i]=int_entry_off((unsigned)i);
        }
        u32 ivt=(u32)i*4u; m->mem[ivt]=m->int_vec_off[i]&255; m->mem[ivt+1]=m->int_vec_off[i]>>8; m->mem[ivt+2]=m->int_vec_seg[i]&255; m->mem[ivt+3]=m->int_vec_seg[i]>>8;
    }
    m->mem[BIOS_EXTMEM_SIZE] = EXTMEM_UNITS;
}

static void retire_program_vectors(PC98 *m, u16 resident_top){
    for(unsigned vector = 0; vector < 256; vector++){
        u32 ivt = vector * 4u;
        u16 off = m->mem[ivt] | ((u16)m->mem[ivt + 1] << 8);
        u16 seg = m->mem[ivt + 2] | ((u16)m->mem[ivt + 3] << 8);
        m->int_vec_seg[vector] = seg;
        m->int_vec_off[vector] = off;
        if(seg < resident_top || seg >= m->dos_mem_top){
            continue;
        }

        m->int_vec_seg[vector] = PC98_INT_STUB_SEG;
        m->int_vec_off[vector] = int_entry_off(vector);
        m->mem[ivt] = int_entry_off(vector) & 0xffu;
        m->mem[ivt + 1] = int_entry_off(vector) >> 8;
        m->mem[ivt + 2] = PC98_INT_STUB_SEG & 0xffu;
        m->mem[ivt + 3] = PC98_INT_STUB_SEG >> 8;
    }
}


static void set_asset_dir(PC98 *m, const char *path){
    strncpy(m->program_path, path ? path : "", sizeof(m->program_path)-1);
    const char *slash1 = strrchr(path ? path : "", '/');
    const char *slash2 = strrchr(path ? path : "", '\\');
    const char *slash = slash1 > slash2 ? slash1 : slash2;
    if(slash){ size_t n=(size_t)(slash-path); if(n>=sizeof(m->asset_dir)) n=sizeof(m->asset_dir)-1; memcpy(m->asset_dir,path,n); m->asset_dir[n]=0; }
    else strcpy(m->asset_dir,".");
}
static void clear_text(PC98*m){ for(int y=0;y<PC98_TEXT_ROWS;y++) for(int x=0;x<PC98_TEXT_COLS;x++){ m->text_ch[y][x]=' '; m->text_attr[y][x]=PC98_TEXT_ATTR_NORMAL; } m->cursor_x=m->cursor_y=0; }
static void gfx_clear(PC98*m,u8 ci){ memset(m->gfx_planes,0,sizeof(m->gfx_planes)); if(!ci) return; for(int y=0;y<PC98_GFX_H;y++) for(int xb=0;xb<PC98_GFX_W/8;xb++){ int idx=y*(PC98_GFX_W/8)+xb; for(int p=0;p<4;p++) if(ci&(1u<<p)) m->gfx_planes[p][idx]=0xff; } }
static void gfx_px(PC98*m,int x,int y,u8 ci){ if(x<0||y<0||x>=PC98_GFX_W||y>=PC98_GFX_H)return; int idx=y*(PC98_GFX_W/8)+(x/8); u8 bit=(u8)(1u<<(7-(x&7))); for(int p=0;p<4;p++){ if(ci&(1u<<p)) m->gfx_planes[p][idx]|=bit; else m->gfx_planes[p][idx]&=(u8)~bit; } }
static void gfx_rect(PC98*m,int x,int y,int w,int h,u8 ci){ for(int yy=0;yy<h;yy++) for(int xx=0;xx<w;xx++) gfx_px(m,x+xx,y+yy,ci); }
static void gfx_box(PC98*m,int x,int y,int w,int h,u8 ci){ gfx_rect(m,x,y,w,2,ci); gfx_rect(m,x,y+h-2,w,2,ci); gfx_rect(m,x,y,2,h,ci); gfx_rect(m,x+w-2,y,2,h,ci); }
static u32 phys(u16 seg, u16 off){ return (((u32)seg << 4) + off) & 0xFFFFF; }
static u8 ah(CPUState *c){ return (u8)(c->regs.eax >> 8); }
static u8 al(CPUState *c){ return (u8)c->regs.eax; }
static u8 dl(CPUState *c){ return (u8)c->regs.edx; }
static u8 dh(CPUState *c){ return (u8)(c->regs.edx >> 8); }
static void set_ah(CPUState *c, u8 v){ c->regs.eax = (c->regs.eax & 0xffff00ffu) | ((u32)v << 8); }
static void set_al(CPUState *c, u8 v){ c->regs.eax = (c->regs.eax & 0xffffff00u) | v; }

static int csi_get_num(const char *s, int defv){
    while(*s && (*s=='>' || *s=='?' || *s==';')) s++;
    if(!(*s>='0' && *s<='9')) return defv;
    int v=0;
    while(*s>='0' && *s<='9'){ v = v*10 + (*s-'0'); s++; }
    return v;
}

static const char* csi_next_num(const char *s){
    while(*s && *s!=';') s++;
    return *s==';' ? s+1 : s;
}

static void pc98_clear_text_layer(PC98 *m){
    clear_text(m);
    /* PC-98 text VRAM aliases: A0000-A1FFF character plane,
       A2000-A3FFF attribute plane.  DOS games often clear these directly or
       through console escape sequences before using the graphics layer. */
    if(m->mem){
        memset(m->mem + 0xA0000, 0x00, 0x2000);
        memset(m->mem + 0xA2000, 0x00, 0x2000);
    }
}

static void pc98_clear_text_eol(PC98 *m){
    if(m->cursor_y < 0 || m->cursor_y >= PC98_TEXT_ROWS) return;
    for(int x=m->cursor_x; x<PC98_TEXT_COLS; x++){
        m->text_ch[m->cursor_y][x] = ' ';
        m->text_attr[m->cursor_y][x] = PC98_TEXT_ATTR_NORMAL;
        if(m->mem){
            u32 a = 0xA0000u + (u32)(m->cursor_y * PC98_TEXT_COLS + x) * 2u;
            m->mem[a] = 0; m->mem[a+1] = 0;
            u32 aa = 0xA2000u + (u32)(m->cursor_y * PC98_TEXT_COLS + x) * 2u;
            m->mem[aa] = 0; m->mem[aa+1] = 0;
        }
    }
}

static void pc98_csi_final(PC98 *m, unsigned char final){
    m->esc_buf[m->esc_len < (int)sizeof(m->esc_buf) ? m->esc_len : (int)sizeof(m->esc_buf)-1] = 0;
    const char *p = m->esc_buf;
    int private_gt = (*p == '>');
    if(private_gt) p++;

    if(private_gt && (final == 'h' || final == 'l')){
        int n = csi_get_num(p, 0);
        /* NEC console private controls used by PC-98 DOS programs.
           ESC [ > 5 h/l toggles cursor visibility.  ESC [ > 1 h/l toggles
           the system/function-key line.  Hiding it erases the labels and
           leaves the bottom row to the program. */
        if(n == 5){ m->cursor_visible = (final == 'l'); return; }
        if(n == 1){
            if(final == 'h'){
                int y = PC98_TEXT_ROWS - 1;
                u32 row = (u32)(y * PC98_TEXT_COLS * 2);
                memset(m->mem + PC98_TEXT_VRAM_CODE + row, 0, PC98_TEXT_COLS * 2);
                memset(m->mem + PC98_TEXT_VRAM_ATTR + row, 0, PC98_TEXT_COLS * 2);
                memset(m->text_ch[y], ' ', PC98_TEXT_COLS);
                memset(m->text_attr[y], PC98_TEXT_ATTR_NORMAL, PC98_TEXT_COLS);
            }
            return;
        }
    }

    if(final == 'J'){
        int n = csi_get_num(p, 0);
        if(n == 0 || n == 2) pc98_clear_text_layer(m);
        return;
    }
    if(final == 'K'){
        pc98_clear_text_eol(m);
        return;
    }
    if(final == 'H' || final == 'f'){
        int row = csi_get_num(p, 1);
        int col = csi_get_num(csi_next_num(p), 1);
        if(row < 1) row = 1; if(col < 1) col = 1;
        if(row > PC98_TEXT_ROWS) row = PC98_TEXT_ROWS;
        if(col > PC98_TEXT_COLS) col = PC98_TEXT_COLS;
        m->cursor_y = row - 1; m->cursor_x = col - 1;
        return;
    }
    if(final == 'm') return;
}

int pc98_init(PC98 *m, int scale){
    memset(m, 0, sizeof(*m));
    m->scale = scale < 1 ? 1 : scale;
    m->mem = (u8*)native_x86_alloc(PC98_MEM_SIZE);
    if(!m->mem) return 0;
    if(SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_TIMER) < 0){ fprintf(stderr,"SDL_Init: %s\n", SDL_GetError()); return 0; }
    m->screen = SDL_SetVideoMode(PC98_GFX_W*m->scale, PC98_GFX_H*m->scale, 32, SDL_SWSURFACE);
    if(!m->screen){ fprintf(stderr,"SDL_SetVideoMode: %s\n", SDL_GetError()); return 0; }
    SDL_WM_SetCaption("PC-9801 HLE Emulator", NULL);
    memcpy(m->palette, default_pal, sizeof(default_pal));
    memcpy(m->display_palette, default_pal, sizeof(default_pal));
    pc98_opna_reset(&m->opna);
    pc98_pcm86_reset(&m->pcm86);
    m->cpu_hz = 16000000.0;
    pc98_pcm86_set_clocks(&m->pcm86, m->cpu_hz, m->opna.sample_rate);
    m->cursor_visible = 1;
    m->text_layer_visible = 1;
    m->analog_16 = 1;
    m->display_analog_16 = 1;
    m->vramop = (1u << VOP_ANALOG);
    m->grcg_mode = 0;
    m->grcg_tile_counter = 0;
    pc98_egc_reset(m);
    pc98_gdc_init(m);
    pc98_text_reset(&m->text);
    pc98_set_gdc_clock(m, PC98_GDC_CLOCK_2_5MHZ);
    m->dos_mem_top = 0xA000;
    m->dos_version = PC98_DOS_VERSION_620;
    m->dos_codepage = PC98_DOS_CODEPAGE_SJIS;
    clear_text(m);
    pc98_input_reset(m);
    for(int i=0;i<256;i++){ m->int_vec_seg[i]=0xF000; m->int_vec_off[i]=0x0100; }
    install_default_interrupt_stubs(m);
    i386_init(&m->cpu, m->mem, PC98_MEM_SIZE);
    m->cpu.port_read = pc98_port_read;
    m->cpu.port_write = pc98_port_write;
    m->cpu.mmio_read = pc98_mmio_read;
    m->cpu.mmio_write = pc98_mmio_write;
    m->cpu.interrupt_handler = pc98_interrupt;
    m->running = 1; m->psp_seg = 0x0000; m->load_seg = 0x0000; pc98_dos_mem_reset(m, 0x3000, m->dos_mem_top); m->dta_seg=0; m->dta_off=0x80; m->find_index=-1;
    g_machine = m;
    return 1;
}

void pc98_destroy(PC98 *m){
    pc98_opna_destroy(&m->opna);
    pc98_midi_destroy(m->midi);
    pc98_cgrom_shutdown();
#ifndef USE_LOCAL_SDL_STUB
    if(m->screen) SDL_FreeSurface(m->screen);
#endif
    SDL_Quit(); native_x86_free(m->mem, PC98_MEM_SIZE);
}

static void setup_com_regs(PC98 *m){
    CPUState *c=&m->cpu; i386_reset(c);
    c->regs.cs=c->regs.ds=c->regs.es=c->regs.ss=m->load_seg;
    c->regs.eip=phys(m->load_seg,0x100); c->regs.esp=0xfffe; c->regs.eflags=0x202; c->halted=false;
    m->mem[phys(m->load_seg,0)] = 0xCD; m->mem[phys(m->load_seg,1)] = 0x20;
}

static void setup_psp_tail(PC98 *m, const char *tail, const char *program){
    u32 p = phys(m->psp_seg,0);
    if(p + 0x100 >= PC98_MEM_SIZE) return;
    m->mem[p+0x00] = 0xCD; m->mem[p+0x01] = 0x20;
    m->mem[p+PC98_PSP_NEXT_SEG_OFF] = m->dos_mem_top & 0xffu;
    m->mem[p+PC98_PSP_NEXT_SEG_OFF+1] = m->dos_mem_top >> 8;
    u16 env_seg = (u16)(m->psp_seg - PC98_ENV_PARAS - 1);
    m->mem[p+PC98_PSP_ENV_SEG_OFF] = env_seg & 0xffu;
    m->mem[p+PC98_PSP_ENV_SEG_OFF+1] = env_seg >> 8;

    /* DOS stores argv[0] after the environment terminator and count. */
    u32 env = phys(env_seg, 0);
    memset(m->mem + env, 0, PC98_ENV_BYTES);
    m->mem[env + 2] = 1;
    snprintf((char *)m->mem + env + PC98_ENV_PATH_OFF,
             PC98_ENV_BYTES - PC98_ENV_PATH_OFF, "%s", program ? program : "");

    /* DOS allocates separate environment and executable MCBs. */
    u32 env_mcb = phys((u16)(env_seg - 1), 0);
    u32 program_mcb = phys((u16)(m->psp_seg - 1), 0);
    m->mem[env_mcb] = 'M';
    m->mem[env_mcb + PC98_MCB_OWNER_OFF] = m->psp_seg & 0xffu;
    m->mem[env_mcb + PC98_MCB_OWNER_OFF + 1] = m->psp_seg >> 8;
    m->mem[env_mcb + PC98_MCB_SIZE_OFF] = PC98_ENV_PARAS & 0xffu;
    m->mem[env_mcb + PC98_MCB_SIZE_OFF + 1] = PC98_ENV_PARAS >> 8;
    m->mem[program_mcb] = 'Z';
    m->mem[program_mcb + PC98_MCB_OWNER_OFF] = m->psp_seg & 0xffu;
    m->mem[program_mcb + PC98_MCB_OWNER_OFF + 1] = m->psp_seg >> 8;
    u16 program_paras = (u16)(m->dos_mem_top - m->psp_seg);
    m->mem[program_mcb + PC98_MCB_SIZE_OFF] = program_paras & 0xffu;
    m->mem[program_mcb + PC98_MCB_SIZE_OFF + 1] = program_paras >> 8;

    size_t n = tail ? strlen(tail) : 0; if(n > 126) n = 126;
    m->mem[p+0x80] = (u8)n;
    if(n) memcpy(m->mem+p+0x81, tail, n);
    m->mem[p+0x81+n] = 0x0D;
    setup_psp_fcb(m, tail);
    m->dta_seg = m->psp_seg; m->dta_off = 0x80;
}

static void setup_psp_fcb(PC98 *m, const char *tail){
    u32 p = phys(m->psp_seg,0);
    if(p + 0x80 >= PC98_MEM_SIZE) return;
    memset(m->mem + p + 0x5C, 0, 16);
    memset(m->mem + p + 0x6C, 0, 16);
    if(!tail) return;
    const char *s = tail;
    while(*s == ' ' || *s == '\t') s++;
    if(!*s || *s == '\r') return;
    char tok[96]; size_t n = 0;
    while(*s && *s != ' ' && *s != '\t' && *s != '\r' && n + 1 < sizeof(tok)) tok[n++] = *s++;
    tok[n] = 0;
    unsigned drive = 0; char *name = tok;
    if(isalpha((unsigned char)tok[0]) && tok[1] == ':'){ drive = (unsigned)(toupper((unsigned char)tok[0]) - 'A' + 1); name = tok + 2; }
    char *slash = strrchr(name, '\\'); char *slash2 = strrchr(name, '/'); if(slash2 > slash) slash = slash2;
    if(slash) name = slash + 1;
    char *dot = strrchr(name, '.');
    u8 *f = m->mem + p + 0x5C; f[0] = (u8)drive;
    memset(f + 1, ' ', 8); memset(f + 9, ' ', 3);
    size_t lim = dot ? (size_t)(dot - name) : strlen(name); if(lim > 8) lim = 8;
    for(size_t i=0;i<lim;i++) f[1+i] = (u8)toupper((unsigned char)name[i]);
    if(dot){ dot++; size_t el = strlen(dot); if(el > 3) el = 3; for(size_t i=0;i<el;i++) f[9+i] = (u8)toupper((unsigned char)dot[i]); }
}

static u8 parse_fcb(PC98 *m, CPUState *cpu){
    u16 si=(u16)cpu->regs.esi;
    u32 src=phys(get_ds(cpu),si);
    u32 dst=phys(cpu->regs.es,(u16)cpu->regs.edi);
    while(strchr(" \t,;=",m->mem[src])){
        src++;
        si++;
    }

    memset(m->mem+dst,0,16);
    memset(m->mem+dst+1,' ',11);
    if(isalpha(m->mem[src]) && m->mem[src+1]==':'){
        m->mem[dst]=(u8)(toupper(m->mem[src])-'A'+1);
        src+=2;
        si+=2;
    }

    unsigned name=0;
    unsigned ext=0;
    int in_ext=0;
    int wildcard=0;
    while(m->mem[src] && !strchr(" \t,;=\r\n",m->mem[src])){
        u8 ch=m->mem[src++];
        si++;
        if(ch=='\\' || ch=='/'){
            name=0;
            ext=0;
            in_ext=0;
            memset(m->mem+dst+1,' ',11);
            continue;
        }
        if(ch=='.'){
            in_ext=1;
            continue;
        }
        if(ch=='*' || ch=='?'){
            wildcard=1;
        }
        if(in_ext){
            if(ext<3u) m->mem[dst+9+ext++]=(u8)toupper(ch);
        } else if(name<8u){
            m->mem[dst+1+name++]=(u8)toupper(ch);
        }
    }
    cpu->regs.esi=(cpu->regs.esi&0xffff0000u)|si;
    return wildcard ? 1u : 0u;
}


/* Detect a DJGPP/go32 executable: an MZ stub followed by an i386 COFF
   (magic 0x014C) with a ZMAGIC (0x010B) a.out header at the stub's end. */
static int is_djgpp_exe(const char *path, long *coff_off){
    FILE *f=fopen(path,"rb"); if(!f) return 0;
    u8 h[0x40]={0};
    if(fread(h,1,0x40,f)<0x40 || h[0]!='M' || h[1]!='Z'){ fclose(f); return 0; }
    unsigned e_cblp=h[2]|(h[3]<<8), e_cp=h[4]|(h[5]<<8);
    long mz=(long)e_cp*512; if(e_cblp) mz-=(512-(long)e_cblp);
    u8 c[24]={0};
    if(fseek(f,mz,SEEK_SET)!=0 || fread(c,1,24,f)<24){ fclose(f); return 0; }
    fclose(f);
    unsigned coffmagic=c[0]|(c[1]<<8), aout=c[20]|(c[21]<<8);
    if(coffmagic==0x014C && aout==0x010B){ if(coff_off)*coff_off=mz; return 1; }
    return 0;
}

int pc98_load_program(PC98 *m, const char *path){
    long coff_off=0;
    if(is_djgpp_exe(path,&coff_off)) return pc98_load_djgpp(m,path);
    FILE *f=fopen(path,"rb"); if(!f) return 0; u8 sig[2]={0}; fread(sig,1,2,f); fclose(f);
    if((sig[0]=='M' && sig[1]=='Z') || (sig[0]=='Z' && sig[1]=='M')) return pc98_load_mz_exe(m,path);
    return pc98_load_com(m,path);
}

int pc98_load_mz_exe(PC98 *m, const char *path){
    FILE *f=fopen(path,"rb"); if(!f) return 0;
    u8 h[28]; if(fread(h,1,sizeof(h),f)!=sizeof(h)){ fclose(f); return 0; }
    #define H16(o) ((u16)(h[(o)] | (h[(o)+1]<<8)))
    u16 last=H16(2), pages=H16(4), reloc_count=H16(6), hdr_paras=H16(8), minalloc=H16(10), ss=H16(14), sp=H16(16), ip=H16(20), cs=H16(22), reltab=H16(24);
    u32 file_size=(u32)pages*512u; if(last) file_size-=512u-last;
    u32 header_size=(u32)hdr_paras*16u; if(file_size<header_size){ fclose(f); return 0; }
    u32 image_size=file_size-header_size;
    memset(m->mem,0,PC98_MEM_SIZE);
    install_default_interrupt_stubs(m);
    pc98_egc_reset(m); pc98_gdc_init(m); pc98_text_reset(&m->text);
    pc98_reapply_gdc_clock(m);
    set_asset_dir(m,path);
    pc98_mount_host_dir_for_program(m,path);
    m->psp_seg=PC98_FIRST_PSP_SEG; m->load_seg=(u16)(m->psp_seg+0x10);
    setup_psp_tail(m, NULL, path);
    u32 base=phys(m->load_seg,0);
    fseek(f,(long)header_size,SEEK_SET); size_t got=fread(m->mem+base,1,MIN(image_size,PC98_MEM_SIZE-base),f);
    fseek(f,(long)reltab,SEEK_SET);
    for(u16 i=0;i<reloc_count;i++){ u8 r[4]; if(fread(r,1,4,f)!=4) break; u16 off=(u16)(r[0]|(r[1]<<8)), seg=(u16)(r[2]|(r[3]<<8)); u32 a=phys((u16)(m->load_seg+seg),off); u16 v=(u16)(m->mem[a] | (m->mem[(a+1)&0xfffff]<<8)); v=(u16)(v+m->load_seg); m->mem[a]=v&0xff; m->mem[(a+1)&0xfffff]=v>>8; }
    fclose(f);
    i386_reset(&m->cpu);
    CPUState*c=&m->cpu; c->regs.cs=(u16)(m->load_seg+cs); c->regs.ds=c->regs.es=m->psp_seg; c->regs.ss=(u16)(m->load_seg+ss); c->regs.eip=phys(c->regs.cs,ip); c->regs.esp=sp; c->regs.eflags=0x202; c->halted=false;
    fprintf(stderr,"loaded MZ %s image=%u bytes got=%zu load=%04X cs:ip=%04X:%04X ss:sp=%04X:%04X minalloc=%u\n", path, image_size, got, m->load_seg, c->regs.cs, ip, c->regs.ss, sp, minalloc);
    return 1;
}

int pc98_load_com(PC98 *m, const char *path){
    FILE *f=fopen(path,"rb"); if(!f) return 0;
    u32 base=phys(m->load_seg,0x100); size_t n=fread(m->mem+base,1,PC98_MEM_SIZE-base,f); fclose(f);
    setup_com_regs(m);
    fprintf(stderr,"loaded COM %s (%zu bytes) at %04X:0100\n", path, n, m->load_seg);
    return 1;
}

void pc98_load_builtin_text_demo(PC98 *m){
    static const u8 prog[] = {
        0xba,0x1a,0x01,0x00,0x00, /* mov edx,msg */
        0xb8,0x00,0x09,0x00,0x00, /* mov eax,0900h */
        0xcd,0x21,                 /* int 21h */
        0xb8,0x00,0x4c,0x00,0x00, /* mov eax,4c00h */
        0xcd,0x21,
        'P','C','-','9','8','0','1',' ','H','L','E',' ','t','e','x','t',' ','d','e','m','o',0x0d,0x0a,
        'S','D','L',' ','1','.','2',' ','h','o','s','t',',',' ','i','3','8','6',' ','c','o','r','e',',',' ','D','O','S',' ','I','N','T',' ','2','1','h','$'
    };
    memset(m->mem,0,PC98_MEM_SIZE); memcpy(m->mem+phys(m->load_seg,0x100),prog,sizeof(prog)); setup_com_regs(m);
}

enum {
    SJIS_TRAIL_MIN = 0x40,
    SJIS_TRAIL_DEL = 0x7F,
    SJIS_TRAIL_MAX = 0xFC,
    JIS_HALF_ROW_FIRST = 0x29,  /* rows 29h..2Bh are 8 dots wide */
    JIS_HALF_ROW_LAST = 0x2B,
};

static int sjis_is_lead(u8 ch){
    return (ch >= 0x81 && ch <= 0x9F) || (ch >= 0xE0 && ch <= 0xFC);
}

static int sjis_is_trail(u8 ch){
    return ch >= SJIS_TRAIL_MIN && ch <= SJIS_TRAIL_MAX && ch != SJIS_TRAIL_DEL;
}

/* 8Ch BEh -> 3840h.  Each lead byte covers two 94-character JIS rows. */
static u16 sjis_to_jis(u8 lead, u8 trail){
    unsigned row = (lead < 0xA0 ? lead - 0x81u : lead - 0xC1u) * 2u + 0x21u;
    if(trail >= 0x9F){
        return (u16)((row + 1u) << 8 | (trail - 0x7Eu));
    }
    return (u16)(row << 8 | (trail - (trail >= 0x80 ? 0x20u : 0x1Fu)));
}

static void con_scroll(PC98 *m){
    if(m->cursor_y>=PC98_TEXT_ROWS){ memmove(m->text_ch[0],m->text_ch[1],(PC98_TEXT_ROWS-1)*PC98_TEXT_COLS); memset(m->text_ch[PC98_TEXT_ROWS-1],' ',PC98_TEXT_COLS); if(m->mem){ memmove(m->mem+0xA0000, m->mem+0xA0000 + PC98_TEXT_COLS*2, (PC98_TEXT_ROWS-1)*PC98_TEXT_COLS*2); memset(m->mem+0xA0000 + (PC98_TEXT_ROWS-1)*PC98_TEXT_COLS*2, 0, PC98_TEXT_COLS*2); memmove(m->mem+0xA2000, m->mem+0xA2000 + PC98_TEXT_COLS*2, (PC98_TEXT_ROWS-1)*PC98_TEXT_COLS*2); memset(m->mem+0xA2000 + (PC98_TEXT_ROWS-1)*PC98_TEXT_COLS*2, 0, PC98_TEXT_COLS*2); } m->cursor_y=PC98_TEXT_ROWS-1; }
}

/* Writes one cell at the cursor; code is the text VRAM word. */
static void con_put_cell(PC98 *m, u16 code, u8 ch){
    if(m->cursor_y < PC98_TEXT_ROWS){
        m->text_ch[m->cursor_y][m->cursor_x] = ch;
        m->text_attr[m->cursor_y][m->cursor_x] = PC98_TEXT_ATTR_NORMAL;

        u32 cell = (u32)(m->cursor_y * PC98_TEXT_COLS + m->cursor_x) * 2u;
        m->mem[0xA0000u + cell] = (u8)code;
        m->mem[0xA0001u + cell] = (u8)(code >> 8);
        m->mem[0xA2000u + cell] = PC98_TEXT_ATTR_NORMAL;
        m->mem[0xA2001u + cell] = 0;
    }
    m->cursor_x++;
}

/* Moves to the next line when fewer than cells columns are left. */
static void con_reserve(PC98 *m, int cells){
    if(m->cursor_x + cells <= PC98_TEXT_COLS){
        return;
    }
    m->cursor_x = 0;
    m->cursor_y++;
    con_scroll(m);
}

static void con_put_kanji(PC98 *m, u8 lead, u8 trail){
    u16 jis = sjis_to_jis(lead, trail);
    u8 row = (u8)(jis >> 8);
    u16 code = (u16)(jis << 8 | (u8)(row - 0x20u));
    if(row >= JIS_HALF_ROW_FIRST && row <= JIS_HALF_ROW_LAST){
        con_reserve(m, 1);
        con_put_cell(m, code, trail);
        return;
    }

    con_reserve(m, 2);
    con_put_cell(m, code, lead);
    con_put_cell(m, code, trail);
}

/* Shift-JIS arrives a byte at a time: a lead byte waits for its trail. */
static void con_put_byte(PC98 *m, u8 ch){
    u8 lead = m->sjis_lead;
    m->sjis_lead = 0;
    if(lead && sjis_is_trail(ch)){
        con_put_kanji(m, lead, ch);
        return;
    }
    if(m->dos_codepage == PC98_DOS_CODEPAGE_SJIS && sjis_is_lead(ch)){
        m->sjis_lead = ch;
        return;
    }

    u8 shown = ch ? ch : ' ';
    con_reserve(m, 1);
    con_put_cell(m, shown, shown);
}

void pc98_text_putc(PC98 *m, unsigned char ch){
    if(m->esc_state){
        if(m->esc_state == 1){
            if(ch == '['){ m->esc_state = 2; m->esc_len = 0; return; }
            if(ch == 'c' || ch == '*'){ pc98_clear_text_layer(m); m->esc_state = 0; return; }
            m->esc_state = 0;
            return;
        }
        if(m->esc_state == 2){
            if(ch >= 0x40 && ch <= 0x7e){
                pc98_csi_final(m, ch);
                m->esc_state = 0;
                m->esc_len = 0;
                return;
            }
            if(m->esc_len < (int)sizeof(m->esc_buf)-1)
                m->esc_buf[m->esc_len++] = (char)ch;
            return;
        }
        m->esc_state = 0;
    }
    if(ch<0x20){ m->sjis_lead=0; }
    if(ch==0x1b){ m->esc_state=1; return; }
    if(ch=='\r'){ m->cursor_x=0; return; }
    if(ch=='\n'){ m->cursor_y++; m->cursor_x=0; }
    else if(ch=='\b'){ if(m->cursor_x>0) m->cursor_x--; }
    else if(ch == '\f'){ pc98_clear_text_layer(m); }
    else { con_put_byte(m,ch); }
    con_scroll(m);
}

/* Resolves "." and ".." in place: "\\NS\\SUB\\.." becomes "\\NS". */
static void path_resolve_dots(char *path){
    char *root = path + (path[0] && path[1] == ':' ? 2 : 0);
    char *out = root;
    const char *in = root;
    while(*in){
        size_t sep = *in == '\\';
        size_t len = sep + strcspn(in + sep, "\\");
        const char *name = in + sep;
        size_t name_len = len - sep;
        in += len;
        if(name_len == 1 && name[0] == '.'){
            continue;
        }
        if(name_len == 2 && name[0] == '.' && name[1] == '.'){
            while(out > root && *--out != '\\'){}
            continue;
        }

        memmove(out, name - sep, len);
        out += len;
    }
    if(out == root){
        *out++ = '\\';
    }
    *out = 0;
}

/* CHDIR: only an existing directory becomes the current one. */
static int dos_chdir(PC98 *m, char *path){
    if(!path[0]){
        return 1;
    }
    path_resolve_dots(path);
    int found = (m->hdi_mounted && hdi_has_dir(&m->hdi, path)) ||
        (m->hdib_mounted && hdi_has_dir(&m->hdib, path));
    if(!found){
        return 0;
    }

    snprintf(m->cwd, sizeof(m->cwd), "%s", path);
    return 1;
}

static void dos_print_dollar(PC98 *m, u16 seg, u16 off){
    for(unsigned i=0;i<65535;i++){ u8 c=m->mem[phys(seg,off+i)]; if(c=='$') break; pc98_text_putc(m,c); }
}

static void install_case_fn(PC98 *m){
    /* DOS exposes a far-call ASCII case mapper through country services. */
    static const u8 code[] = {
        0x3C, 0x61, 0x72, 0x06, 0x3C, 0x7A,
        0x77, 0x02, 0x2C, 0x20, 0xCB,
    };
    memcpy(m->mem+phys(PC98_DOS_INFO_SEG,PC98_DOS_CASE_OFF),code,sizeof(code));
}

static BOOL pc98_terminate_program(PC98 *m, CPUState *cpu, u8 exit_code){
    if(m->dos_depth){
        dos_resume(m, cpu, exit_code, 0);
        return TRUE;
    }
    fprintf(stderr,"DOS terminate program=%s code=%u\n",m->program_path,exit_code);
    m->running=0; cpu->halted=true;
    return TRUE;
}

/* =====================================================================
   DJGPP / go32 (CWSDPMI) high-level emulation for the PC-9821 Quake port.

   The real-mode go32 stub and embedded CWSDPMI are NOT executed.  Instead the
   COFF payload is loaded into a flat, identity-mapped 32-bit address space
   (all segment bases 0) and the DPMI/DOS services the DJGPP C runtime calls
   are serviced directly.  See docs/DJGPP_HLE.md.
   ===================================================================== */

/* Flat-memory accessors (linear == pointer in the identity model). */
static inline u32 djm_r32(PC98 *m, u32 a){ a&=(PC98_MEM_SIZE-1); return m->mem[a]|(m->mem[a+1]<<8)|(m->mem[a+2]<<16)|((u32)m->mem[a+3]<<24); }
static inline u16 djm_r16(PC98 *m, u32 a){ a&=(PC98_MEM_SIZE-1); return (u16)(m->mem[a]|(m->mem[a+1]<<8)); }
static inline void djm_w32(PC98 *m, u32 a, u32 v){ a&=(PC98_MEM_SIZE-1); m->mem[a]=v&255; m->mem[a+1]=(v>>8)&255; m->mem[a+2]=(v>>16)&255; m->mem[a+3]=(v>>24)&255; }
static inline void djm_w16(PC98 *m, u32 a, u16 v){ a&=(PC98_MEM_SIZE-1); m->mem[a]=v&255; m->mem[a+1]=(v>>8)&255; }

/* DJGPP flat address-space layout (linear == pointer).  The program image
   occupies ~0x18a8..0x2b8400, so conventional structures must live either in
   the sub-0x18a8 null-guard (segment-addressable, for the DOS transfer buffer)
   or above the framebuffer (the info block, reached via an FS descriptor). */
#define DJ_STACK_TOP   0x00E00000u   /* 14 MiB; heap grows up to here, LFB at 15 MiB */
#define DJ_HEAP_BASE   0x00300000u   /* DPMI 0501 linear blocks grow from 3 MiB */
#define DJ_HEAP_TOP    0x00E00000u
#define DJ_CONV_BASE   0x00001800u   /* DPMI 0100 conventional bump (null-guard) */
#define DJ_CONV_TOP    0x000018A8u

static u16 g_dj_next_sel = 0x00C8;   /* next free LDT selector value (index 0x19) */

static u16 dj_alloc_sel(PC98 *m, u32 base, u32 limit, u16 ar){
    u16 sel = g_dj_next_sel; g_dj_next_sel += 8;
    u32 idx = (sel>>3)&0x1FFFu;
    m->cpu.desc[idx].base=base; m->cpu.desc[idx].limit=limit; m->cpu.desc[idx].ar=ar; m->cpu.desc[idx].present=1;
    return sel;
}

int pc98_load_djgpp(PC98 *m, const char *path){
    long coff_off=0;
    if(!is_djgpp_exe(path,&coff_off)) return 0;
    FILE *f=fopen(path,"rb"); if(!f) return 0;
    fseek(f,0,SEEK_END); long fsz=ftell(f);
    u8 *img=(u8*)malloc((size_t)fsz); if(!img){ fclose(f); return 0; }
    fseek(f,0,SEEK_SET); if(fread(img,1,(size_t)fsz,f)!=(size_t)fsz){ free(img); fclose(f); return 0; }
    fclose(f);

    u8 *coff = img + coff_off;
    unsigned nscns = coff[2]|(coff[3]<<8);
    unsigned optsz = coff[16]|(coff[17]<<8);
    u8 *aout = coff+20;
    u32 entry = aout[16]|(aout[17]<<8)|(aout[18]<<16)|((u32)aout[19]<<24);
    u8 *scn = coff+20+optsz;
    u32 image_end = 0;
    for(unsigned i=0;i<nscns;i++){
        u8 *s=scn+i*40;
        u32 vaddr=s[12]|(s[13]<<8)|(s[14]<<16)|((u32)s[15]<<24);
        u32 size =s[16]|(s[17]<<8)|(s[18]<<16)|((u32)s[19]<<24);
        u32 scnptr=s[20]|(s[21]<<8)|(s[22]<<16)|((u32)s[23]<<24);
        u32 flags =s[36]|(s[37]<<8)|(s[38]<<16)|((u32)s[39]<<24);
        if(vaddr+size > PC98_MEM_SIZE){ free(img); return 0; }
        if(flags & 0x80u){ /* STYP_BSS */ memset(m->mem+vaddr,0,size); }
        else if(scnptr && (long)(coff_off+scnptr+size) <= fsz){ memcpy(m->mem+vaddr, img+coff_off+scnptr, size); }
        if(vaddr+size > image_end) image_end=vaddr+size;
    }
    free(img);

    /* Program break for sbrk-style growth begins just past the image. */
    m->djgpp_brk = (image_end + 0xFFFu) & ~0xFFFu;
    m->dpmi_lin_next = DJ_HEAP_BASE;
    m->dpmi_conv_next = DJ_CONV_BASE;
    for(int i=0;i<32;i++) m->djgpp_files[i]=NULL;

    /* Flat code/data selectors, base 0, limit 4GB. */
    memset(m->cpu.desc, 0, sizeof(m->cpu.desc));
    g_dj_next_sel = 0x00C8;
    u16 sel_code = dj_alloc_sel(m, 0, 0xFFFFFFFFu, 0xC09Bu);
    u16 sel_data = dj_alloc_sel(m, 0, 0xFFFFFFFFu, 0xC093u);
    u16 sel_dos  = dj_alloc_sel(m, 0, 0xFFFFFFFFu, 0x0093u);   /* _dos_ds: base 0, 4GB */

    /* go32 info block, accessed by the DJGPP crt0 through FS.  Placed above the
       framebuffer (16 MiB) so it never collides with the program image; FS gets
       a descriptor whose base is the info block, so fs:[off] reaches it.
       The DOS transfer buffer and PSP live in the sub-0x18a8 null-guard so they
       are real-mode-segment addressable for INT 21h reflection. */
    #define DJ_INFO_LIN 0x01000000u
    #define DJ_STUB_LIN 0x01000100u
    #define DJ_PSP_LIN  0x00000400u   /* conventional, seg 0x0040 */
    #define DJ_XFER_LIN 0x00000800u   /* conventional, seg 0x0080, 4 KiB */
    u16 sel_fs = dj_alloc_sel(m, DJ_INFO_LIN, 0x0000FFFFu, 0x0093u);
    memset(m->mem+DJ_INFO_LIN, 0, 0x1000);
    djm_w32(m, DJ_INFO_LIN+0x00, 0x28);
    djm_w32(m, DJ_INFO_LIN+0x04, 0x000A0000u);   /* primary text VRAM */
    djm_w32(m, DJ_INFO_LIN+0x0C, DJ_XFER_LIN);
    djm_w32(m, DJ_INFO_LIN+0x10, 0x00001000u);   /* transfer buffer size 4 KiB */
    djm_w32(m, DJ_INFO_LIN+0x14, 0x00080000u);   /* stack size 512 KiB */
    m->mem[DJ_INFO_LIN+0x18]=0x08; m->mem[DJ_INFO_LIN+0x19]=0x70;
    djm_w16(m, DJ_INFO_LIN+0x1A, sel_dos);
    djm_w32(m, DJ_INFO_LIN+0x1C, DJ_STACK_TOP);  /* sbrk memory top (14 MiB) */
    djm_w32(m, DJ_INFO_LIN+0x20, DJ_PSP_LIN);
    djm_w16(m, DJ_INFO_LIN+0x24, 4);             /* run mode = DPMI */
    djm_w16(m, DJ_INFO_LIN+0x26, 0x005A);
    memcpy(m->mem+DJ_STUB_LIN, "go32stub, v 2.02", 16);
    djm_w32(m, DJ_STUB_LIN+0x10, 0x30); djm_w32(m, DJ_STUB_LIN+0x14, 0x40000);
    djm_w32(m, DJ_STUB_LIN+0x20, 0x1000);
    memset(m->mem+DJ_PSP_LIN, 0, 0x100);
    m->mem[DJ_PSP_LIN+0]=0xCD; m->mem[DJ_PSP_LIN+1]=0x20; m->mem[DJ_PSP_LIN+0x80]=0; m->mem[DJ_PSP_LIN+0x81]=0x0D;
    m->dpmi_conv_next = DJ_CONV_BASE;
    /* Initial program break for the crt0 sbrk (global at .data 0x102ED6). */
    djm_w32(m, 0x00102ED6u, m->djgpp_brk);

    CPUState *c=&m->cpu;
    i386_reset(c);
    c->real_mode=false; c->protected_mode=true; c->paging_enabled=false;
    memset(&c->regs,0,sizeof(c->regs));
    c->regs.cs=sel_code;
    c->regs.ds=c->regs.es=c->regs.ss=sel_data;
    c->regs.fs=sel_fs; c->regs.gs=0;
    c->regs.eip=entry;
    c->regs.esp=DJ_STACK_TOP;
    c->regs.eflags=0x00000202u;
    c->regs.cr0 |= 1u; /* PE */
    c->flat_mmio=TRUE;   /* legacy PC-98 VRAM window is flat program RAM */
    c->halted=false;
    fpu_reset(c);

    m->djgpp_mode=1;
    m->running=1;
    m->show_graphics=1;
    set_asset_dir(m, path);
    fprintf(stderr,"DJGPP loaded %s: entry=%08X image_end=%08X cs=%04X ds=%04X esp=%08X\n",
            path, entry, image_end, sel_code, sel_data, c->regs.esp);
    return 1;
}

/* ---- DJGPP DOS (INT 21h) file I/O over the host filesystem ---- */
static void dj_dospath(const char *in, char *out, size_t cap){
    /* Map a DOS path (optional drive, backslashes) to a host-relative path. */
    const char *p=in;
    if(p[0] && p[1]==':') p+=2;               /* strip drive letter */
    while(*p=='/'||*p=='\\') p++;             /* strip leading slashes */
    size_t j=0;
    for(; *p && j+1<cap; p++) out[j++] = (*p=='\\') ? '/' : *p;
    out[j]=0;
    if(!out[0]){ snprintf(out,cap,"."); }
}
static int dj_new_handle(PC98 *m){ for(int i=5;i<32;i++) if(!m->djgpp_files[i]) return i; return -1; }

/* A register view usable by both direct INT 21h and DPMI 0300 reflected calls. */
typedef struct { u32 eax,ebx,ecx,edx,esi,edi; u16 ds,es; u32 ds_base,es_base,dsdx_lin; int carry; } DJRegs;

/* Copy a NUL-terminated DOS path from guest linear address into out[]. */
static void dj_readpath(PC98 *m, u32 lin, char *out, size_t cap){
    size_t j=0; while(j+1<cap){ u8 ch=m->mem[(lin+j)&(PC98_MEM_SIZE-1)]; if(!ch)break; out[j++]=(char)ch; } out[j]=0;
}

static void dj_dos21(PC98 *m, DJRegs *r){
    u8 ah=(u8)(r->eax>>8);
    r->carry=0;
    switch(ah){
    case 0x19: r->eax=(r->eax&0xFFFFFF00u)|2u; break;               /* current drive = C: */
    case 0x25: break;                                              /* set int vector: ignore */
    case 0x30: r->eax=(r->eax&0xFFFF0000u)|0x0A07u; break;         /* DOS 7.10 */
    case 0x35: r->ebx=0; r->es=0; break;                           /* get int vector: null */
    case 0x2A: r->eax=(r->eax&0xFFFF0000u)|0x07E9u; r->ecx=(r->ecx&0xFFFF0000u)|0x051Eu; r->edx=(r->edx&0xFFFF0000u)|0x0005u; break;
    case 0x2C: r->ecx=(r->ecx&0xFFFF0000u)|0x1200u; r->edx&=0xFFFF0000u; break;
    case 0x1A: break;                                             /* set DTA: ignore */
    case 0x33: r->edx=(r->edx&0xFFFFFF00u); break;                /* ctrl-break: off */
    case 0x67: break;                                             /* set handle count */
    case 0x4E: r->eax=(r->eax&0xFFFF0000u)|18u; r->carry=1; break;/* findfirst: none (force open path) */
    case 0x4F: r->eax=(r->eax&0xFFFF0000u)|18u; r->carry=1; break;/* findnext: none */
    case 0x60: { /* truename: copy DS:SI -> ES:DI verbatim */
        char dp[512]; dj_readpath(m, r->ds_base+(r->esi&0xFFFFu), dp, sizeof(dp));
        u32 o=r->es_base+(r->edi&0xFFFFu); size_t n=strlen(dp);
        for(size_t i=0;i<=n;i++) m->mem[(o+i)&(PC98_MEM_SIZE-1)]=(u8)dp[i]; break; }
    case 0x47: { /* get cwd -> DS:SI, empty (root) */ m->mem[(r->ds_base+(r->esi&0xFFFFu))&(PC98_MEM_SIZE-1)]=0; break; }
    case 0x44: { /* IOCTL get device info */
        u16 h=(u16)r->ebx;
        r->edx = (r->edx&0xFFFF0000u) | ((h<=2)?0x80D3u:0x0000u);
        break; }
    case 0x3C: case 0x3D: case 0x6C: { /* create / open / extended open */
        char dp[512],hp[512];
        int creating; const char *mode; u32 acc;
        u32 pathlin;
        if(ah==0x6C){ pathlin=r->ds_base+(r->esi&0xFFFFu); acc=r->ebx&7u; creating=(r->edx&2u)!=0 && !(r->edx&1u); }
        else { pathlin=r->dsdx_lin; acc=(ah==0x3C)?1u:(r->eax&3u); creating=(ah==0x3C); }
        dj_readpath(m, pathlin, dp, sizeof(dp));
        dj_dospath(dp,hp,sizeof(hp));
        mode = creating ? "wb" : (acc==0?"rb":(acc==1?"r+b":"r+b"));
        FILE *fp=fopen(hp,mode);
        if(!fp && !creating && acc!=0) fp=fopen(hp,"rb");
        int h=fp?dj_new_handle(m):-1;
        if(!fp || h<0){ if(fp)fclose(fp); r->eax=(r->eax&0xFFFF0000u)|2u; r->carry=1; }
        else { m->djgpp_files[h]=fp; r->eax=(r->eax&0xFFFF0000u)|(u32)h; r->ecx=(r->ecx&0xFFFF0000u)|1u; }
        if(getenv("PC98_TRACE_DJDOS")) fprintf(stderr,"DJ open '%s' (%s) -> %d\n",hp,mode,h);
        break; }
    case 0x3E: { u16 h=(u16)r->ebx; if(h<32&&m->djgpp_files[h]){ fclose(m->djgpp_files[h]); m->djgpp_files[h]=NULL; } break; }
    case 0x3F: { /* read: BX handle, CX count, DS:DX buffer (transfer buffer) */
        u16 h=(u16)r->ebx; u32 cnt=(u16)r->ecx; u32 got=0;
        if(h==0){ r->eax&=0xFFFF0000u; break; } /* stdin: EOF */
        if(h<32&&m->djgpp_files[h]){ static u8 tmp[65536]; if(cnt>sizeof(tmp))cnt=sizeof(tmp);
            got=(u32)fread(tmp,1,cnt,m->djgpp_files[h]);
            for(u32 i=0;i<got;i++) m->mem[(r->dsdx_lin+i)&(PC98_MEM_SIZE-1)]=tmp[i];
            r->eax=(r->eax&0xFFFF0000u)|got;
        } else { r->eax=(r->eax&0xFFFF0000u)|6u; r->carry=1; }
        break; }
    case 0x40: { /* write: BX handle, CX count, DS:DX buffer */
        u16 h=(u16)r->ebx; u32 cnt=(u16)r->ecx;
        if(h==1||h==2){ for(u32 i=0;i<cnt;i++) fputc(m->mem[(r->dsdx_lin+i)&(PC98_MEM_SIZE-1)], h==1?stdout:stderr); r->eax=(r->eax&0xFFFF0000u)|cnt; }
        else if(h<32&&m->djgpp_files[h]){ static u8 tmp[65536]; if(cnt>sizeof(tmp))cnt=sizeof(tmp);
            for(u32 i=0;i<cnt;i++) tmp[i]=m->mem[(r->dsdx_lin+i)&(PC98_MEM_SIZE-1)];
            u32 wr=(u32)fwrite(tmp,1,cnt,m->djgpp_files[h]); r->eax=(r->eax&0xFFFF0000u)|wr; }
        else { r->eax=(r->eax&0xFFFF0000u)|6u; r->carry=1; }
        break; }
    case 0x42: { /* lseek: BX handle, CX:DX offset, AL whence */
        u16 h=(u16)r->ebx; s32 off=(s32)(((u32)(u16)r->ecx<<16)|(u16)r->edx); int wh=(u8)r->eax;
        if(h<32&&m->djgpp_files[h]){ fseek(m->djgpp_files[h], off, wh==0?SEEK_SET:(wh==1?SEEK_CUR:SEEK_END));
            long pos=ftell(m->djgpp_files[h]); r->eax=(r->eax&0xFFFF0000u)|((u32)pos&0xFFFFu); r->edx=(r->edx&0xFFFF0000u)|(((u32)pos>>16)&0xFFFFu); }
        else { r->eax=(r->eax&0xFFFF0000u)|6u; r->carry=1; }
        break; }
    case 0x43: r->ecx=(r->ecx&0xFFFF0000u)|0x20u; break;           /* get/set attrib: normal */
    case 0x4C: m->running=0; m->cpu.halted=true; break;            /* exit */
    default:
        if((r->eax&0xFF00u)==0x7100u){ r->eax=(r->eax&0xFFFF0000u)|0x7100u; r->carry=1; break; } /* no LFN */
        if(getenv("PC98_TRACE_DJDOS")) fprintf(stderr,"DJ DOS AH=%02X unhandled\n",ah);
        r->carry=0;
        break;
    }
}

/* Reflect a real-mode interrupt requested via DPMI simulate (INT 31h/AX=0300). */
static void dj_reflect_int(PC98 *m, u8 vec, u32 rmcs_lin){
    DJRegs r;
    r.edx=djm_r32(m,rmcs_lin+0x14); r.ecx=djm_r32(m,rmcs_lin+0x18);
    r.ebx=djm_r32(m,rmcs_lin+0x10); r.eax=djm_r32(m,rmcs_lin+0x1C);
    r.esi=djm_r32(m,rmcs_lin+0x04); r.edi=djm_r32(m,rmcs_lin+0x00);
    r.ds =djm_r16(m,rmcs_lin+0x24); r.es =djm_r16(m,rmcs_lin+0x22);
    r.ds_base=(u32)r.ds<<4; r.es_base=(u32)r.es<<4;
    r.dsdx_lin=r.ds_base + (r.edx&0xFFFFu);
    if(vec==0x21){ dj_dos21(m,&r); }
    else if(vec==0x18){ /* PC-98 keyboard BIOS */
        u8 ah=(u8)(r.eax>>8);
        if(ah==0x04){ u8 grp=(u8)r.eax; u8 bits = grp<PC98_KEY_GROUP_COUNT ? m->key_groups[grp] : 0; r.eax=(r.eax&0xFFFF00FFu)|((u32)bits<<8); }
    }
    /* write registers + carry back into the RM-call structure */
    djm_w32(m,rmcs_lin+0x1C,r.eax); djm_w32(m,rmcs_lin+0x10,r.ebx);
    djm_w32(m,rmcs_lin+0x18,r.ecx); djm_w32(m,rmcs_lin+0x14,r.edx);
    u16 fl=djm_r16(m,rmcs_lin+0x20); if(r.carry) fl|=1; else fl&=~1u; djm_w16(m,rmcs_lin+0x20,fl);
}

/* INT 31h DPMI host. */
static void dj_dpmi(PC98 *m, CPUState *cpu){
    u16 ax=(u16)cpu->regs.eax;
    set_cf(cpu,0);
    switch(ax){
    case 0x0000: { /* allocate LDT descriptors */
        u16 n=(u16)cpu->regs.ecx; u16 first=0;
        for(u16 i=0;i<n;i++){ u16 s=dj_alloc_sel(m,0,0,0x0093u); if(i==0)first=s; }
        set_ax(cpu, first ? first : dj_alloc_sel(m,0,0,0x0093u)); break; }
    case 0x0001: break;                                            /* free descriptor */
    case 0x0003: set_ax(cpu,8); break;                             /* selector increment */
    case 0x0006: { u32 idx=(get_bx(cpu)>>3)&0x1FFFu; u32 b=cpu->desc[idx].base; cpu->regs.ecx=(cpu->regs.ecx&0xFFFF0000u)|((b>>16)&0xFFFFu); cpu->regs.edx=(cpu->regs.edx&0xFFFF0000u)|(b&0xFFFFu); break; }
    case 0x0007: { u32 idx=(get_bx(cpu)>>3)&0x1FFFu; cpu->desc[idx].base=(((u32)get_cx(cpu))<<16)|get_dx(cpu); cpu->desc[idx].present=1; break; }
    case 0x0008: { u32 idx=(get_bx(cpu)>>3)&0x1FFFu; cpu->desc[idx].limit=(((u32)get_cx(cpu))<<16)|get_dx(cpu); cpu->desc[idx].present=1; break; }
    case 0x0009: { u32 idx=(get_bx(cpu)>>3)&0x1FFFu; cpu->desc[idx].ar=get_cx(cpu); cpu->desc[idx].present=1; break; }
    case 0x000A: { u32 idx=(get_bx(cpu)>>3)&0x1FFFu; u16 s=dj_alloc_sel(m, cpu->desc[idx].base, cpu->desc[idx].limit, 0x0093u); set_ax(cpu,s); break; }
    case 0x000B: { /* get descriptor -> ES:EDI (8 bytes) */
        u32 idx=(get_bx(cpu)>>3)&0x1FFFu; u32 a=cpu->regs.edi; u32 base=cpu->desc[idx].base, lim=cpu->desc[idx].limit;
        djm_w16(m,a+0,(u16)(lim&0xFFFF)); djm_w16(m,a+2,(u16)(base&0xFFFF));
        m->mem[(a+4)&(PC98_MEM_SIZE-1)]=(u8)(base>>16); m->mem[(a+5)&(PC98_MEM_SIZE-1)]=(u8)(cpu->desc[idx].ar&0xFF);
        m->mem[(a+6)&(PC98_MEM_SIZE-1)]=(u8)(((lim>>16)&0x0F)|0xC0); m->mem[(a+7)&(PC98_MEM_SIZE-1)]=(u8)(base>>24); break; }
    case 0x000C: { /* set descriptor from ES:EDI */
        u32 idx=(get_bx(cpu)>>3)&0x1FFFu; u32 a=cpu->regs.edi;
        u32 lim=djm_r16(m,a+0); u32 base=djm_r16(m,a+2)|((u32)m->mem[(a+4)&(PC98_MEM_SIZE-1)]<<16)|((u32)m->mem[(a+7)&(PC98_MEM_SIZE-1)]<<24);
        u8 gran=m->mem[(a+6)&(PC98_MEM_SIZE-1)]; lim |= ((u32)(gran&0x0F))<<16; if(gran&0x80) lim=(lim<<12)|0xFFF;
        cpu->desc[idx].base=base; cpu->desc[idx].limit=lim; cpu->desc[idx].ar=m->mem[(a+5)&(PC98_MEM_SIZE-1)]; cpu->desc[idx].present=1; break; }
    case 0x0100: { /* allocate DOS (conventional) memory: BX paragraphs */
        u32 paras=get_bx(cpu); u32 bytes=paras*16u;
        u32 lin=(m->dpmi_conv_next+15u)&~15u;
        if(lin+bytes > DJ_CONV_TOP){ set_ax(cpu,8); cpu->regs.ebx=(cpu->regs.ebx&0xFFFF0000u)|((DJ_CONV_TOP-DJ_CONV_BASE)/16u); set_cf(cpu,1); break; }
        m->dpmi_conv_next=lin+bytes;
        u16 seg=(u16)(lin>>4); u16 sel=dj_alloc_sel(m,lin,bytes?bytes-1:0,0x0093u);
        set_ax(cpu,seg); cpu->regs.edx=(cpu->regs.edx&0xFFFF0000u)|sel; break; }
    case 0x0101: break;                                            /* free DOS memory */
    case 0x0102: break;                                            /* resize DOS memory */
    case 0x0200: case 0x0201: case 0x0204: case 0x0205: /* int vectors: benign */
        if(ax==0x0200||ax==0x0204){ cpu->regs.ecx&=0xFFFF0000u; cpu->regs.edx&=0xFFFF0000u; } break;
    case 0x0300: { /* simulate real-mode interrupt */
        u8 vec=(u8)cpu->regs.ebx; u32 rmcs=cpu->regs.edi; dj_reflect_int(m,vec,rmcs); break; }
    case 0x0400: { /* get DPMI version */
        set_ax(cpu,0x005Au); cpu->regs.ebx=(cpu->regs.ebx&0xFFFF0000u)|0x0001u;
        cpu->regs.ecx=(cpu->regs.ecx&0xFFFFFF00u)|0x03u;
        cpu->regs.edx=(cpu->regs.edx&0xFFFF0000u)|0x7008u; break; }
    case 0x0500: { /* get free memory info -> ES:EDI (48 bytes) */
        u32 a=cpu->regs.edi; for(int i=0;i<12;i++) djm_w32(m,a+(u32)i*4,0xFFFFFFFFu);
        djm_w32(m,a+0, DJ_HEAP_TOP-m->dpmi_lin_next);
        djm_w32(m,a+0x14,(DJ_HEAP_TOP-m->dpmi_lin_next)>>12); break; }
    case 0x0501: { /* allocate linear memory block: BX:CX bytes */
        u32 sz=(((u32)get_bx(cpu))<<16)|get_cx(cpu);
        u32 lin=(m->dpmi_lin_next+0xFFFu)&~0xFFFu;
        if(lin+sz > DJ_HEAP_TOP){ set_ax(cpu,8); set_cf(cpu,1); break; }
        m->dpmi_lin_next=lin+sz;
        cpu->regs.ebx=(cpu->regs.ebx&0xFFFF0000u)|((lin>>16)&0xFFFFu); cpu->regs.ecx=(cpu->regs.ecx&0xFFFF0000u)|(lin&0xFFFFu);
        cpu->regs.esi=(cpu->regs.esi&0xFFFF0000u)|((lin>>16)&0xFFFFu); cpu->regs.edi=(cpu->regs.edi&0xFFFF0000u)|(lin&0xFFFFu); break; }
    case 0x0502: break;                                            /* free linear block */
    case 0x0503: { /* resize linear block: keep base fixed, extend the arena */
        u32 sz=(((u32)get_bx(cpu))<<16)|get_cx(cpu);
        u32 base=(((u32)(u16)cpu->regs.esi)<<16)|(u16)cpu->regs.edi;
        if(base+sz > m->dpmi_lin_next) m->dpmi_lin_next = (base+sz > DJ_HEAP_TOP)?DJ_HEAP_TOP:base+sz;
        cpu->regs.ebx=(cpu->regs.ebx&0xFFFF0000u)|((base>>16)&0xFFFFu); cpu->regs.ecx=(cpu->regs.ecx&0xFFFF0000u)|(base&0xFFFFu);
        cpu->regs.esi=(cpu->regs.esi&0xFFFF0000u)|((base>>16)&0xFFFFu); cpu->regs.edi=(cpu->regs.edi&0xFFFF0000u)|(base&0xFFFFu); break; }
    case 0x0600: case 0x0601: case 0x0602: case 0x0603: break;     /* lock/unlock: no-op success */
    case 0x0604: cpu->regs.ebx&=0xFFFF0000u; cpu->regs.ecx=(cpu->regs.ecx&0xFFFF0000u)|0x1000u; break; /* page size 4K */
    case 0x0800: { /* map physical address: return the physical address as linear (identity) */
        cpu->regs.ebx=cpu->regs.ebx; cpu->regs.ecx=cpu->regs.ecx; break; }
    case 0x0801: break;                                            /* free physical mapping */
    case 0x0900: case 0x0901: case 0x0902: set_ax(cpu,(u16)((cpu->regs.eflags&0x200u)?1:0)); break; /* virtual int state */
    case 0x0E00: set_ax(cpu, (u16)cpu->regs.eax); break;           /* get coprocessor status */
    case 0x0E01: break;
    default:
        if(getenv("PC98_TRACE_DJDOS")) fprintf(stderr,"DPMI AX=%04X unhandled\n",ax);
        set_cf(cpu,1); set_ax(cpu,0x8001u); break;
    }
}

BOOL djgpp_pm_interrupt(PC98 *m, CPUState *cpu, u8 vector){
    if(getenv("PC98_TRACE_INTS")) fprintf(stderr,"PMINT %02X eax=%08X ebx=%08X ecx=%08X edx=%08X eip=%08X\n",vector,cpu->regs.eax,cpu->regs.ebx,cpu->regs.ecx,cpu->regs.edx,cpu->regs.eip);
    switch(vector){
    case 0x31: dj_dpmi(m,cpu); return TRUE;
    case 0x21: { DJRegs r; r.eax=cpu->regs.eax; r.ebx=cpu->regs.ebx; r.ecx=cpu->regs.ecx; r.edx=cpu->regs.edx;
        r.esi=cpu->regs.esi; r.edi=cpu->regs.edi; r.ds=cpu->regs.ds; r.es=cpu->regs.es;
        r.ds_base=m->cpu.desc[(cpu->regs.ds>>3)&0x1FFFu].base; r.es_base=m->cpu.desc[(cpu->regs.es>>3)&0x1FFFu].base;
        r.dsdx_lin=r.ds_base+cpu->regs.edx;
        dj_dos21(m,&r); cpu->regs.eax=r.eax; cpu->regs.ebx=r.ebx; cpu->regs.ecx=r.ecx; cpu->regs.edx=r.edx; set_cf(cpu,r.carry); return TRUE; }
    case 0x2F: set_ax(cpu,0); return TRUE;                         /* multiplex: benign */
    default:
        if(getenv("PC98_TRACE_DJDOS")) fprintf(stderr,"PM INT %02X ignored\n",vector);
        return TRUE;
    }
}

static void pc98_push16_irq(PC98 *m, u16 v);
static void pc98_read_ivt_vector(const PC98 *m, u8 vec, u16 *seg, u16 *off);

/* Hand software INT back to a guest-installed IVT handler. */
static int pc98_dispatch_guest_int(PC98 *m, CPUState *cpu, u8 vector){
    u16 seg, off;
    pc98_read_ivt_vector(m, vector, &seg, &off);

    /* Real-mode INT follows any installed IVT target, including handlers in
       the active program.  The shared ROM IRET marks HLE-owned vectors. */
    if((seg == 0 && off == 0) ||
       seg == PC98_INT_STUB_SEG){
        return 0;
    }
    if(getenv("PC98_TRACE_INTS")){
        fprintf(stderr,"INT %02X dispatch %04X:%04X\n",vector,seg,off);
    }

    u16 ret_off = (u16)(cpu->regs.eip - (((u32)cpu->regs.cs) << 4));
    pc98_push16_irq(m, (u16)cpu->regs.eflags);
    pc98_push16_irq(m, cpu->regs.cs);
    pc98_push16_irq(m, ret_off);
    cpu->regs.eflags &= ~(u32)(EFLAGS_IF | EFLAGS_TF);
    cpu->regs.cs = seg;
    cpu->regs.eip = phys(seg, off);
    return 1;
}

static int pc98_extmem_copy(PC98 *m, CPUState *cpu){
    u32 data = phys(cpu->regs.es, get_bx(cpu));
    u32 source = (i386_read32(cpu, data + PC98_EXTMEM_SRC_OFF) & 0x00ffffffu) |
        ((u32)m->mem[data + PC98_EXTMEM_SRC_HIGH_OFF] << 24);
    u32 dest = (i386_read32(cpu, data + PC98_EXTMEM_DST_OFF) & 0x00ffffffu) |
        ((u32)m->mem[data + PC98_EXTMEM_DST_HIGH_OFF] << 24);
    u32 count = ((get_cx(cpu) - 1u) & 0xffffu) + 1u;
    source += (u16)cpu->regs.esi;
    dest += (u16)cpu->regs.edi;

    if(source > PC98_MEM_SIZE || count > PC98_MEM_SIZE - source ||
       dest > PC98_MEM_SIZE || count > PC98_MEM_SIZE - dest){
        set_cf(cpu, 1);
        return TRUE;
    }

    memmove(m->mem + dest, m->mem + source, count);
    set_cf(cpu, 0);
    return TRUE;
}

static void pc98_create_psp(PC98 *m, u16 child_seg){
    u16 parent_seg = m->dos_psp;
    u32 parent = phys(parent_seg, 0);
    u32 child = phys(child_seg, 0);
    memset(m->mem + child, 0, 0x100);

    /* Build the DOS process header and inherit parent process state. */
    m->mem[child] = 0xcd;
    m->mem[child + 1] = 0x20;
    memcpy(m->mem + child + PC98_PSP_NEXT_SEG_OFF,
           m->mem + parent + PC98_PSP_NEXT_SEG_OFF, 2);
    for(unsigned vector = 0x22; vector <= 0x24; vector++){
        memcpy(m->mem + child + 0x0a + (vector - 0x22) * 4u,
               m->mem + vector * 4u, 4);
    }
    m->mem[child + PC98_PSP_PARENT_OFF] = parent_seg & 0xffu;
    m->mem[child + PC98_PSP_PARENT_OFF + 1] = parent_seg >> 8;
    memcpy(m->mem + child + PC98_PSP_FILES_OFF,
           m->mem + parent + PC98_PSP_FILES_OFF, PC98_PSP_FILE_COUNT);
    m->mem[child + PC98_PSP_MAX_FILES_OFF] = PC98_PSP_FILE_COUNT;
    m->mem[child + PC98_PSP_FILE_TABLE_OFF] = PC98_PSP_FILES_OFF;
    m->mem[child + PC98_PSP_FILE_TABLE_OFF + 2] = child_seg & 0xffu;
    m->mem[child + PC98_PSP_FILE_TABLE_OFF + 3] = child_seg >> 8;
    m->mem[child + PC98_PSP_SERVICE_OFF] = 0xcd;
    m->mem[child + PC98_PSP_SERVICE_OFF + 1] = 0x21;
    m->mem[child + PC98_PSP_SERVICE_OFF + 2] = 0xcb;
    memcpy(m->mem + child + 0x80, m->mem + parent + 0x80, 0x80);
}

/* Unshifted characters of the PC-98 keyboard by scan code (0 = none), as
   the keyboard BIOS stores them beside the scan code. */
static const char BIOS_KEY_CHARS[0x35] = {
    0x1b,'1','2','3','4','5','6','7','8','9','0','-','^','\\',0x08,0x09,
    'q','w','e','r','t','y','u','i','o','p','@','[',0x0d,'a','s','d',
    'f','g','h','j','k','l',';',':',']','z','x','c','v','b','n','m',
    ',','.','/','_',' '
};

/* The INT 18h key word: scan code << 8 | character. */
static u16 bios_key_word(const PC98 *m){
    u8 scan = m->bios_key_scan;
    u8 ch = m->last_key_ascii;
    if(!ch && scan < sizeof(BIOS_KEY_CHARS)){
        ch = (u8)BIOS_KEY_CHARS[scan];
    }
    return (u16)(scan << 8 | ch);
}

/* INT 18h AH=14h: glyph of DX into BX:CX.  DH = 0: 8x8 ANK, DH = 80h:
   8x16 ANK (character DL); otherwise DH, DL are the JIS bytes of a 16x16
   kanji (rows 29h..2Bh are 8x16).  The buffer starts with a size word
   (low byte: 8-row units, high byte: bytes per row), then the rows, left
   byte first. */
static void bios_font_read(PC98 *m, u16 seg, u16 off, u16 dx){
    enum { ROWS = 16 };
    u8 j1 = (u8)(dx >> 8), j2 = (u8)dx;
    u32 a = phys(seg, off);

    if(j1 == 0x00 || j1 == 0x80){
        int rows = j1 ? ROWS : 8;
        m->mem[a] = (u8)(rows / 8); m->mem[a + 1] = 1;
        for(int y=0;y<rows;y++){
            m->mem[a + 2 + y] = pc98_cgrom_read_byte(j2, (u8)(j1 ? y : y * 2), 0);
        }
        return;
    }

    u16 code = (u16)((u16)j2 << 8 | (u8)(j1 - 0x20));
    int wide = !(j1 >= 0x29 && j1 <= 0x2b);
    m->mem[a] = ROWS / 8; m->mem[a + 1] = (u8)(wide ? 2 : 1);
    for(int y=0;y<ROWS;y++){
        if(!wide){
            m->mem[a + 2 + y] = pc98_cgrom_read_byte(code, (u8)y, 0);
            continue;
        }
        m->mem[a + 2 + y * 2] = pc98_cgrom_read_byte(code, (u8)y, 0);
        m->mem[a + 3 + y * 2] = pc98_cgrom_read_byte(code, (u8)y, 1);
    }
}

static BOOL pc98_bios_service(PC98 *m, CPUState *cpu, u8 vector);
static void pc98_pic_command(PC98 *m, unsigned which, u8 v);

BOOL pc98_interrupt(CPUState *cpu, u8 vector){
    PC98 *m=g_machine; if(!m) return FALSE;
    if(m->djgpp_mode) return djgpp_pm_interrupt(m, cpu, vector);
    if(getenv("PC98_TRACE_INTS")) fprintf(stderr,"INT %02X AX=%04X BX=%04X CX=%04X DX=%04X DS=%04X ES=%04X CS:IP=%04X:%04X\n", vector, (unsigned)(cpu->regs.eax&0xffff), (unsigned)(cpu->regs.ebx&0xffff), (unsigned)(cpu->regs.ecx&0xffff), (unsigned)(cpu->regs.edx&0xffff), cpu->regs.ds, cpu->regs.es, cpu->regs.cs, (unsigned)(cpu->regs.eip&0xffff));
    /* Reached through a BIOS entry: the caller chained to the BIOS, so the
       service runs here whatever the IVT now points to.  Hardware IRQ
       vectors have no BIOS service; their entry only returns. */
    int chained = int_entry_vector(cpu) == vector;
    if(chained && getenv("PC98_TRACE_INTS")) fprintf(stderr,"INT %02X chained\n",vector);
    if(chained && vector >= PC98_IRQ_VECTOR_FIRST && vector <= PC98_IRQ_VECTOR_LAST){
        /* The BIOS default handlers of the slave's IRQs send the EOIs. */
        if(vector >= PC98_IRQ_VECTOR_SLAVE){
            pc98_pic_command(m, 1, PIC_EOI);
            if(!m->pic_isr[1]) pc98_pic_command(m, 0, PIC_EOI);
        }
        return TRUE;
    }
    if(!chained && pc98_dispatch_guest_int(m,cpu,vector)){
        return TRUE;
    }
    if(chained){
        pc98_bios_service(m,cpu,vector);
        return TRUE;
    }

    BOOL handled = pc98_bios_service(m,cpu,vector);
    if(vector == PC98_DOS_INT && (cpu->regs.eflags & PC98_FLAG_CARRY)){
        m->dos_last_error = (u16)cpu->regs.eax;
    }
    return handled;
}

/* INT 18h AH=42h, after NP2kai on a 24 kHz CRT.  CH bits 7-6: 01 the
   upper 200 lines, 10 the lower, 11 all 400 (00 keeps the area).  A half
   shows each VRAM line on two rasters (LR 2) with the 200-line flip-flop
   set.  Bit 5 colour, bit 4 the display page. */
static void pc98_latch_gdc_display_now(PC98 *m);

enum { AREA_KEEP = 0, AREA_UPPER = 1, AREA_LOWER = 2, AREA_ALL = 3,
       AREA_UPPER_SAD = 200 * 40, AREA_PAGE_BIT = 0x10, AREA_COLOR_BIT = 0x20,
       MODE1_COLOR = 0x02 };

static void pc98_graphics_area(PC98 *m, u8 mode){
    unsigned area = mode >> 6;
    pc98_scanout_render_to_current(m);
    if(mode & AREA_COLOR_BIT){
        m->gdc_mode1 |= MODE1_COLOR;
    } else {
        m->gdc_mode1 &= (u8)~MODE1_COLOR;
    }
    if(area == AREA_KEEP){
        return;
    }

    u16 sad = area == AREA_UPPER ? AREA_UPPER_SAD : 0;
    m->gdc_param_ram[0] = sad & 0xffu;
    m->gdc_param_ram[1] = sad >> 8;
    m->gdc_row_height = area == AREA_ALL ? 1 : 2;
    m->gdc_doublescan = m->gdc_row_height > 1;
    if(area == AREA_ALL){
        m->gdc_mode1 &= (u8)~PC98_GDC_MODE1_200LINE;
    } else {
        m->gdc_mode1 |= PC98_GDC_MODE1_200LINE;
    }

    m->display_page = (mode & AREA_PAGE_BIT) ? 1 : 0;
    pc98_latch_gdc_display_now(m);
}

/* INT 1Ch AH=00h: the calendar as six BCD bytes at ES:BX (year, month << 4
   | weekday, day, hour, minute, second).  Fixed, like DOS AH=2Ah, so runs
   repeat: Friday 2025-05-30 12:00:00. */
static BOOL pc98_calendar(PC98 *m, CPUState *cpu){
    static const u8 now[] = { 0x25, 0x55, 0x30, 0x12, 0x00, 0x00 };
    enum { CALENDAR_READ = 0x00, CALENDAR_WRITE = 0x01 };
    if(ah(cpu) == CALENDAR_WRITE){
        return TRUE;
    }
    if(ah(cpu) != CALENDAR_READ){
        fprintf(stderr, "BIOS INT 1Ch AH=%02X not implemented\n", ah(cpu));
        return TRUE;
    }

    u32 at = phys(cpu->regs.es, get_bx(cpu));
    memcpy(m->mem + at, now, sizeof(now));
    return TRUE;
}

static BOOL pc98_bios_service(PC98 *m, CPUState *cpu, u8 vector){
    switch(vector){
    case 0x1C: return pc98_calendar(m, cpu);
    case 0x1F:
        if(ah(cpu) == PC98_EXTMEM_COPY){
            return pc98_extmem_copy(m, cpu);
        }
        set_cf(cpu, 1);
        return TRUE;
    case 0x20: return pc98_terminate_program(m,cpu,0);
    case 0x27: /* old-style TSR: DX = bytes of the code segment to keep */
        if(m->dos_depth){
            dos_resume(m, cpu, 0, (u16)(((get_dx(cpu)+15u)>>4) + 0x10u));
            return TRUE;
        }
        return pc98_terminate_program(m,cpu,0);
    case 0x21:
        switch(ah(cpu)){
        case 0x01: set_al(cpu, m->last_key_ascii ? m->last_key_ascii : 0); m->last_key_ascii = 0; set_cf(cpu,0); return TRUE;
        case 0x02: pc98_text_putc(m, dl(cpu)); set_cf(cpu,0); return TRUE;
        case 0x06: if(dl(cpu)==0xff){ if(m->last_key_ascii){ set_al(cpu,m->last_key_ascii); m->last_key_ascii=0; cpu->regs.eflags &= ~0x40u; } else { set_al(cpu,0); cpu->regs.eflags |= 0x40u; } } else pc98_text_putc(m,dl(cpu)); set_cf(cpu,0); return TRUE;
        case 0x07: case 0x08: set_al(cpu, m->last_key_ascii ? m->last_key_ascii : 0); m->last_key_ascii = 0; set_cf(cpu,0); return TRUE;
        case 0x09: dos_print_dollar(m, cpu->regs.ds, (u16)cpu->regs.edx); set_cf(cpu,0); return TRUE;
        case 0x0b: set_al(cpu, m->last_key_ascii ? 0xff : 0x00); set_cf(cpu,0); return TRUE;
        case 0x0c: { /* flush keyboard buffer then execute simple console input subfunction in AL */
            u8 sub = al(cpu);
            m->last_key_ascii = 0;
            if(sub == 0x00){ set_al(cpu,0); set_cf(cpu,0); return TRUE; }
            if(sub == 0x0b){ set_al(cpu,0); set_cf(cpu,0); return TRUE; }
            if(sub == 0x06){ set_al(cpu,0); cpu->regs.eflags |= 0x40u; set_cf(cpu,0); return TRUE; }
            if(sub == 0x01 || sub == 0x07 || sub == 0x08){ set_al(cpu,0); set_cf(cpu,0); return TRUE; }
            set_al(cpu,0); set_cf(cpu,0); return TRUE;
        }
        case 0x0e: set_al(cpu,3); set_cf(cpu,0); return TRUE;
        case 0x19: set_al(cpu,2); set_cf(cpu,0); return TRUE; /* current drive C: */
        case 0x1a: m->dta_seg=get_ds(cpu); m->dta_off=get_dx(cpu); set_cf(cpu,0); return TRUE;
        case 0x25: { u8 vec=al(cpu); m->int_vec_seg[vec]=get_ds(cpu); m->int_vec_off[vec]=get_dx(cpu); u32 ivt=(u32)vec*4u; m->mem[ivt]=m->int_vec_off[vec]&255; m->mem[ivt+1]=m->int_vec_off[vec]>>8; m->mem[ivt+2]=m->int_vec_seg[vec]&255; m->mem[ivt+3]=m->int_vec_seg[vec]>>8; set_cf(cpu,0); return TRUE; }
        case 0x26:
            pc98_create_psp(m, get_dx(cpu));
            set_al(cpu, 0xf0);
            return TRUE;
        case 0x2a: set_ax(cpu,0x07e9); cpu->regs.ecx=(cpu->regs.ecx&0xffff0000u)|0x051e; cpu->regs.edx=(cpu->regs.edx&0xffff0000u)|0x0005; set_cf(cpu,0); return TRUE;
        case 0x2c: cpu->regs.ecx=(cpu->regs.ecx&0xffff0000u)|0x1200; cpu->regs.edx&=0xffff0000u; set_cf(cpu,0); return TRUE;
        case 0x2e: set_cf(cpu,0); return TRUE; /* Set disk-write verification. */
        case 0x2f: cpu->regs.es=m->dta_seg; cpu->regs.ebx=(cpu->regs.ebx&0xffff0000u)|m->dta_off; set_cf(cpu,0); return TRUE;
        case 0x29: set_al(cpu,parse_fcb(m,cpu)); set_cf(cpu,0); return TRUE;
        case 0x30: set_ax(cpu,m->dos_version); set_cf(cpu,0); return TRUE;
        case 0x33:
            if(al(cpu)==0x06){
                cpu->regs.ebx=(cpu->regs.ebx&0xffff0000u)|m->dos_version;
                cpu->regs.edx&=0xffff0000u;
            } else {
                set_al(cpu,0);
            }
            set_cf(cpu,0);
            return TRUE;
        case 0x35: { u8 vec=al(cpu); u32 ivt=(u32)vec*4u; u16 off=(u16)(m->mem[ivt]|((u16)m->mem[ivt+1]<<8)); u16 seg=(u16)(m->mem[ivt+2]|((u16)m->mem[ivt+3]<<8)); cpu->regs.es=seg; cpu->regs.ebx=(cpu->regs.ebx&0xffff0000u)|off; m->int_vec_seg[vec]=seg; m->int_vec_off[vec]=off; set_cf(cpu,0); return TRUE; }
        case 0x38: {
            u32 info=phys(get_ds(cpu),get_dx(cpu));
            memset(m->mem+info,0,34);
            m->mem[info]=2;
            m->mem[info+2]='\\';
            m->mem[info+7]=',';
            m->mem[info+9]='.';
            m->mem[info+11]='-';
            m->mem[info+13]=':';
            m->mem[info+16]=2;
            m->mem[info+18]=PC98_DOS_CASE_OFF&0xffu;
            m->mem[info+19]=PC98_DOS_CASE_OFF>>8;
            m->mem[info+20]=PC98_DOS_INFO_SEG&0xffu;
            m->mem[info+21]=PC98_DOS_INFO_SEG>>8;
            m->mem[info+22]=',';
            install_case_fn(m);
            cpu->regs.ebx=(cpu->regs.ebx&0xffff0000u)|PC98_DOS_COUNTRY_JAPAN;
            set_cf(cpu,0);
            return TRUE;
        }
        case 0x3b: {
            char p[HDI_MAX_PATH];
            dos_path_from_guest(m,p,sizeof(p),get_ds(cpu),get_dx(cpu));
            if(!dos_chdir(m,p)){
                set_ax(cpu,PC98_DOS_ERR_PATH);
                set_cf(cpu,1);
                return TRUE;
            }
            set_cf(cpu,0);
            return TRUE;
        }
        case 0x47: { u32 dst=phys(get_ds(cpu),(u16)cpu->regs.esi); strncpy((char*)m->mem+dst,m->cwd,63); m->mem[dst+63]=0; set_cf(cpu,0); return TRUE; }
        case 0x50: m->dos_psp=get_bx(cpu); set_cf(cpu,0); return TRUE;
        case 0x51: cpu->regs.ebx=(cpu->regs.ebx&0xffff0000u)|m->dos_psp; set_cf(cpu,0); return TRUE;
        case 0x52: { /* DOS list of lists: ES:BX, first MCB at ES:[BX-2]. */
            u32 info = phys(PC98_DOS_INFO_SEG, PC98_DOS_INFO_OFF);
            m->mem[info - 2] = PC98_DOS_FIRST_MCB_SEG & 0xffu;
            m->mem[info - 1] = PC98_DOS_FIRST_MCB_SEG >> 8;
            cpu->regs.es = PC98_DOS_INFO_SEG;
            cpu->regs.ebx = (cpu->regs.ebx & 0xffff0000u) | PC98_DOS_INFO_OFF;
            set_cf(cpu,0);
            return TRUE;
        }
        case 0x63: {
            static const u8 ranges[] = { 0x81, 0x9F, 0xE0, 0xFC, 0x00 };
            u32 table=phys(PC98_DOS_INFO_SEG,PC98_DOS_DBCS_OFF);
            memcpy(m->mem+table,ranges,sizeof(ranges));
            cpu->regs.ds=PC98_DOS_INFO_SEG;
            cpu->regs.esi=(cpu->regs.esi&0xffff0000u)|PC98_DOS_DBCS_OFF;
            set_al(cpu,0);
            set_cf(cpu,0);
            return TRUE;
        }
        case 0x65: {
            if(al(cpu)!=0x04 || get_cx(cpu)<5u){
                set_ax(cpu,1);
                set_cf(cpu,1);
                return TRUE;
            }

            u32 info=phys(cpu->regs.es,(u16)cpu->regs.edi);
            m->mem[info]=0x04;
            m->mem[info+1]=PC98_DOS_CASE_OFF&0xffu;
            m->mem[info+2]=PC98_DOS_CASE_OFF>>8;
            m->mem[info+3]=PC98_DOS_INFO_SEG&0xffu;
            m->mem[info+4]=PC98_DOS_INFO_SEG>>8;
            install_case_fn(m);
            set_cf(cpu,0);
            return TRUE;
        }
        case 0x66:
            if(al(cpu)==0x01){
                cpu->regs.ebx=(cpu->regs.ebx&0xffff0000u)|m->dos_codepage;
                cpu->regs.edx=(cpu->regs.edx&0xffff0000u)|m->dos_codepage;
                set_cf(cpu,0);
                return TRUE;
            }
            if(al(cpu)==0x02){
                m->dos_codepage=get_bx(cpu);
                set_cf(cpu,0);
                return TRUE;
            }
            set_ax(cpu,1);
            set_cf(cpu,1);
            return TRUE;
        case 0x62: cpu->regs.ebx=(cpu->regs.ebx&0xffff0000u)|m->dos_psp; set_cf(cpu,0); return TRUE;
        case 0x3d: { char p[HDI_MAX_PATH]; dos_path_from_guest(m,p,sizeof(p),get_ds(cpu),get_dx(cpu)); HDIFile*f=hdi_find_any(m,p); int h=f?alloc_handle(m,f):-1; if(h<0){set_ax(cpu,2);set_cf(cpu,1);} else {set_ax(cpu,(u16)h);set_cf(cpu,0); fprintf(stderr,"DOS open %s -> %d\n",p,h);} return TRUE; }
        case 0x3c: { /* create or truncate: DS:DX path, CX attributes */
            char p[HDI_MAX_PATH]; dos_path_from_guest(m,p,sizeof(p),get_ds(cpu),get_dx(cpu));
            int on_b=(p[0] && p[1]==':' && toupper((unsigned char)p[0])=='B' && m->hdib_mounted);
            HDIFile *f=hdi_create(on_b?&m->hdib:&m->hdi,p);
            int h=f?alloc_handle(m,f):-1;
            if(getenv("PC98_TRACE_DOS_FILES")) fprintf(stderr,"DOS create %s -> %d\n",p,h);
            if(h<0){ set_ax(cpu,f?4:3); set_cf(cpu,1); return TRUE; }
            set_ax(cpu,(u16)h); set_cf(cpu,0);
            return TRUE;
        }
        case 0x3e: { int h=get_bx(cpu); if(h>=5&&h<16)m->dos_handles[h].used=0; set_cf(cpu,0); return TRUE; }
        case 0x3f: { int h=get_bx(cpu); u16 cnt=get_cx(cpu); u32 dst=phys(get_ds(cpu),get_dx(cpu)); if(h>=0&&h<16&&m->dos_handles[h].used){ HDIFile*f=m->dos_handles[h].file; u32 rem=f->size-m->dos_handles[h].pos; if(cnt>rem)cnt=(u16)rem; if(dst+cnt>PC98_MEM_SIZE) cnt=(u16)(PC98_MEM_SIZE-dst); int got=hdi_read_file(hdi_owner(m,f),f,m->dos_handles[h].pos,m->mem+dst,cnt); if(got<0){set_ax(cpu,5);set_cf(cpu,1);} else {m->dos_handles[h].pos+=(u32)got; set_ax(cpu,(u16)got); set_cf(cpu,0);} } else {set_ax(cpu,6);set_cf(cpu,1);} return TRUE; }
        case 0x40: {
            int handle=get_bx(cpu);
            u16 count=get_cx(cpu);
            u32 src=phys(get_ds(cpu),get_dx(cpu));
            if(handle==1 || handle==2){
                for(u16 i=0;i<count;i++){
                    pc98_text_putc(m,m->mem[src+i]);
                }
                set_ax(cpu,count);
                set_cf(cpu,0);
                return TRUE;
            }
            if(handle>=5 && handle<16 && m->dos_handles[handle].used && src+count<=PC98_MEM_SIZE){
                HDIFile *f=m->dos_handles[handle].file;
                int put=hdi_write_file(hdi_owner(m,f),f,m->dos_handles[handle].pos,m->mem+src,count);
                if(put>=0){
                    m->dos_handles[handle].pos+=(u32)put;
                    set_ax(cpu,(u16)put);
                    set_cf(cpu,0);
                    return TRUE;
                }
            }
            set_ax(cpu,5);
            set_cf(cpu,1);
            return TRUE;
        }
        case 0x48: { /* DOS allocate memory block (paragraphs in BX). */
            u16 paras=get_bx(cpu), seg=0, maxp=0;
            int ok=pc98_dos_mem_alloc(m, paras, &seg, &maxp);
            if(ok){ set_ax(cpu,seg); set_cf(cpu,0); }
            else { set_ax(cpu,8); cpu->regs.ebx=(cpu->regs.ebx&0xffff0000u)|maxp; set_cf(cpu,1); }
            if(getenv("PC98_TRACE_DOS_MEM")) fprintf(stderr,"DOSMEM ALLOC req=%04X -> %s seg=%04X max=%04X cs:ip=%04X:%04X\n",paras,ok?"OK":"FAIL",seg,maxp,cpu->regs.cs,(unsigned)(cpu->regs.eip&0xffff));
            return TRUE;
        }
        case 0x49: { /* DOS free memory block at ES. */
            /* Some startup code releases PSP/driver-owned blocks that this HLE
               does not model as AH=48 allocations.  Preserve the previous
               permissive behavior for those while still reclaiming tracked
               game resource blocks. */
            { int ok=pc98_dos_mem_free(m, cpu->regs.es);
              if(getenv("PC98_TRACE_DOS_MEM")) fprintf(stderr,"DOSMEM FREE seg=%04X -> %s cs:ip=%04X:%04X\n",cpu->regs.es,ok?"OK":"UNTRACKED",cpu->regs.cs,(unsigned)(cpu->regs.eip&0xffff)); }
            set_cf(cpu,0);
            return TRUE;
        }
        case 0x4a: { /* DOS resize memory block at ES to BX paragraphs. */
            u16 maxp=0, req=get_bx(cpu); int tracked=pc98_dos_mem_is_tracked_used(m,cpu->regs.es), ok=1;
            if(!tracked){ set_cf(cpu,0); }
            else if(pc98_dos_mem_resize(m, cpu->regs.es, req, &maxp)){ set_cf(cpu,0); }
            else { ok=0; set_ax(cpu,8); cpu->regs.ebx=(cpu->regs.ebx&0xffff0000u)|maxp; set_cf(cpu,1); }
            if(ok && cpu->regs.es == m->psp_seg){
                if(!tracked && m->dos_mem_block_count==1 &&
                   !m->dos_mem_blocks[0].used){
                    pc98_dos_mem_reset(m,(u16)(m->psp_seg+req+1u),m->dos_mem_top);
                } else if(!tracked){
                    dos_mem_release_below(m,(u16)(m->psp_seg+req+1u));
                }
                u32 psp = phys(m->psp_seg, PC98_PSP_NEXT_SEG_OFF);
                u32 mcb = phys((u16)(m->psp_seg - 1), PC98_MCB_SIZE_OFF);
                u16 end = (u16)(m->psp_seg + req);
                m->mem[psp] = end & 0xffu;
                m->mem[psp + 1] = end >> 8;
                m->mem[mcb] = req & 0xffu;
                m->mem[mcb + 1] = req >> 8;
            }
            if(getenv("PC98_TRACE_DOS_MEM")) fprintf(stderr,"DOSMEM RESIZE seg=%04X req=%04X tracked=%d -> %s max=%04X cs:ip=%04X:%04X\n",cpu->regs.es,req,tracked,ok?"OK":"FAIL",maxp,cpu->regs.cs,(unsigned)(cpu->regs.eip&0xffff));
            return TRUE;
        }
        case 0x42: { int h=get_bx(cpu); if(h>=0&&h<16&&m->dos_handles[h].used){ s32 off=(s32)((get_cx(cpu)<<16)|get_dx(cpu)); u32 np=0; u8 wh=al(cpu); HDIFile*f=m->dos_handles[h].file; if(wh==0)np=off; else if(wh==1)np=m->dos_handles[h].pos+off; else if(wh==2)np=f->size+off; if(np>f->size)np=f->size; m->dos_handles[h].pos=np; set_ax(cpu,(u16)np); cpu->regs.edx=(cpu->regs.edx&0xffff0000u)|(np>>16); set_cf(cpu,0);} else {set_ax(cpu,6);set_cf(cpu,1);} return TRUE; }
        case 0x44:
            if(al(cpu)==0x08 || al(cpu)==0x09){
                set_ax(cpu,0);
                set_cf(cpu,0);
                return TRUE;
            }
            set_ax(cpu,1);
            set_cf(cpu,1);
            return TRUE;
        case 0x4e: { char p[HDI_MAX_PATH]; dos_path_from_guest(m,p,sizeof(p),get_ds(cpu),get_dx(cpu)); if(getenv("PC98_TRACE_DOS_FILES")) fprintf(stderr,"DOS find %s\n",p); snprintf(m->find_pat,sizeof(m->find_pat),"%s",p); m->find_index=hdi_search(&m->hdi,p,0); if(m->find_index>=0){ fill_dta(m,&m->hdi.files[m->find_index]); set_cf(cpu,0); return TRUE; } set_ax(cpu,18); set_cf(cpu,1); return TRUE; }
        case 0x4f: { if(m->find_index>=0){ m->find_index=hdi_search(&m->hdi,m->find_pat,m->find_index+1); } if(m->find_index>=0){ fill_dta(m,&m->hdi.files[m->find_index]); set_cf(cpu,0); return TRUE; } set_ax(cpu,18); set_cf(cpu,1); return TRUE; }
        case 0x4b: {
            char path[HDI_MAX_PATH], resolved[HDI_MAX_PATH];
            char tail[128];
            dos_path_from_guest(m,path,sizeof(path),get_ds(cpu),get_dx(cpu));
            resolve_exec_name(m,path,resolved,sizeof(resolved));
            read_exec_tail(m,cpu,tail,sizeof(tail));
            if(getenv("PC98_TRACE_DOS_FILES")){
                fprintf(stderr,"DOS exec %s tail=%s\n",resolved,tail);
            }

            HDIFile *file=hdi_find_any(m,resolved);
            u8 signature[2]={0};
            int is_com=file && hdi_read_file(hdi_owner(m,file),file,0,signature,sizeof(signature))==sizeof(signature) &&
                !((signature[0]=='M' && signature[1]=='Z') ||
                  (signature[0]=='Z' && signature[1]=='M'));
            if(file && dos_exec(m,cpu,file,resolved,tail,is_com)){
                return TRUE;
            }

            fprintf(stderr,"DOS exec failed: %s\n",resolved);
            set_ax(cpu,2);
            set_cf(cpu,1);
            return TRUE;
        }
        case 0x4d: set_ax(cpu,m->dos_exit_code); m->dos_exit_code=0; set_cf(cpu,0); return TRUE;
        case 0x43: { /* file attributes: AL=0 get into CX, AL=1 set from CX */
            char p[HDI_MAX_PATH]; dos_path_from_guest(m,p,sizeof(p),get_ds(cpu),get_dx(cpu));
            HDIFile *f=hdi_find_any(m,p);
            if(getenv("PC98_TRACE_DOS_FILES")) fprintf(stderr,"DOS attr %s -> %s\n",p,f?"found":"missing");
            if(!f){ set_ax(cpu,2); set_cf(cpu,1); return TRUE; }
            if(al(cpu)==0) cpu->regs.ecx=(cpu->regs.ecx&0xffff0000u)|f->attr;
            set_cf(cpu,0);
            return TRUE;
        }
        case 0x58: { /* allocation strategy: AL=0 get, AL=1 set from BX */
            if(al(cpu) == 0){ set_ax(cpu,m->dos_alloc_strategy); set_cf(cpu,0); return TRUE; }
            if(al(cpu) == 1){ m->dos_alloc_strategy = (u8)get_bx(cpu); set_cf(cpu,0); return TRUE; }
            set_ax(cpu,1); set_cf(cpu,1); return TRUE;
        }
        case 0x31: { /* terminate and stay resident: DX = paragraphs to keep */
            u16 keep=get_dx(cpu);
            if(keep < 0x11u) keep = 0x11u;
            if(m->dos_depth){
                dos_resume(m, cpu, al(cpu), keep);
                return TRUE;
            }
            return pc98_terminate_program(m,cpu,al(cpu));
        }
        case 0x4c: return pc98_terminate_program(m,cpu,al(cpu));
        case 0x59: /* extended error: AX code, BH class, BL action, CH locus */
            set_ax(cpu,m->dos_last_error);
            cpu->regs.ebx=(cpu->regs.ebx&0xffff0000u)|PC98_DOS_CLASS_NOT_FOUND<<8|PC98_DOS_ACTION_USER;
            cpu->regs.ecx=(cpu->regs.ecx&0xffff00ffu)|PC98_DOS_LOCUS_DISK<<8;
            set_cf(cpu,0);
            return TRUE;
        case 0x5d: /* network control: DOS without a network refuses it */
            set_ax(cpu,PC98_DOS_ERR_FUNCTION);
            set_cf(cpu,1);
            return TRUE;
        default:
            fprintf(stderr,"DOS INT21h AH=%02X not implemented at %04X:%04X\n", ah(cpu), cpu->regs.cs,(u16)cpu->regs.eip);
            /* A resident driver being installed gets an error back so it can
               refuse to install; only the game itself is worth stopping for. */
            if(m->dos_depth){ set_ax(cpu,1); set_cf(cpu,1); return TRUE; }
            cpu->halted=true; return TRUE;
        }
    case 0x16:
        if(ah(cpu)==0x00){ while(!m->last_key_ascii && m->running){ pc98_poll_input(m); SDL_Delay(5); } set_al(cpu,m->last_key_ascii); m->last_key_ascii=0; return TRUE; }
        if(ah(cpu)==0x01){ if(m->last_key_ascii){ cpu->regs.eflags &= ~0x40u; set_al(cpu,m->last_key_ascii);} else cpu->regs.eflags |= 0x40u; return TRUE; }
        return TRUE;
    case 0x29: /* DOS fast console output */
        pc98_text_putc(m, (u8)cpu->regs.eax);
        return TRUE;
    case 0x2F: /* DOS multiplex query: no optional service installed. */
        set_al(cpu,0);
        return TRUE;
    case 0x33: /* No DOS mouse driver. */
        set_ax(cpu,0);
        return TRUE;
    case 0x18: /* PC-98 BIOS: keyboard and CRT display control */
        switch(ah(cpu)){
        /* Keyboard BIOS: AX = scan code << 8 | character.  00h waits by
           running the INT again until a key arrives, so frames (and timed
           input) keep advancing; 01h only looks (BH = 1 when a key waits). */
        case 0x00:
            if(!m->bios_key_ready && !m->last_key_ascii){ cpu->regs.eip -= 2; return TRUE; }
            set_ax(cpu,bios_key_word(m));
            m->bios_key_ready = 0; m->last_key_ascii = 0;
            return TRUE;
        case 0x01: {
            int ready = m->bios_key_ready || m->last_key_ascii;
            set_ax(cpu,bios_key_word(m));
            cpu->regs.ebx = (cpu->regs.ebx & 0xffff00ffu) | (ready ? 0x100u : 0u);
            return TRUE;
        }
        case 0x03: m->bios_key_ready = 0; m->last_key_ascii = 0; set_cf(cpu,0); return TRUE;
        case 0x14: bios_font_read(m,get_bx(cpu),get_cx(cpu),get_dx(cpu)); return TRUE;
        case 0x04: { u8 group=al(cpu); set_ah(cpu, group<PC98_KEY_GROUP_COUNT ? m->key_groups[group] : 0); return TRUE; }
        case 0x0A: /* set text screen mode: AL bit0 = 40 columns, bit1 = 20 lines */
            m->text.col40 = (u8)(al(cpu) & 1u);
            m->text_screen_mode = al(cpu);
            set_cf(cpu,0); return TRUE;
        case 0x0B: /* report text screen mode */
            set_al(cpu, m->text_screen_mode);
            set_cf(cpu,0); return TRUE;
        /* 0Ch/0Dh gate the character layer over the graphics planes.  VG2's
           opening leaves a reverse-video mask in text VRAM that windows the
           panning CGs, then calls 0Dh to drop it for the full-width title and
           character cards and 0Ch to bring it back. */
        case 0x0C: m->text_layer_visible = 1; set_cf(cpu,0); return TRUE;
        case 0x16: { /* fill text VRAM: DL every code, DH every attribute; the memory switches from A3FE2h stay */
            for(u32 a = PC98_TEXT_VRAM_CODE; a < PC98_TEXT_VRAM_ATTR; a += 2){
                m->mem[a] = dl(cpu);
                m->mem[a + 1] = 0;
            }
            for(u32 a = PC98_TEXT_VRAM_ATTR; a < PC98_TEXT_SWITCHES; a += 2){
                m->mem[a] = dh(cpu);
            }
            set_cf(cpu,0);
            return TRUE;
        }
        case 0x0D: m->text_layer_visible = 0; set_cf(cpu,0); return TRUE;
        case 0x11: m->cursor_visible = 1; m->text.cursor_enable = 1; set_cf(cpu,0); return TRUE;
        case 0x12: m->cursor_visible = 0; m->text.cursor_enable = 0; set_cf(cpu,0); return TRUE;
        case 0x13: { u16 pos=get_dx(cpu); m->cursor_x=(int)(pos%80u); m->cursor_y=(int)(pos/80u); set_cf(cpu,0); return TRUE; }
        case 0x42: pc98_graphics_area(m, (u8)(get_cx(cpu) >> 8)); set_cf(cpu,0); return TRUE;
        case 0x40: m->show_graphics = 1; set_cf(cpu,0); return TRUE;
        case 0x41: m->show_graphics = 0; set_cf(cpu,0); return TRUE;
        default: set_cf(cpu,0); return TRUE;
        }
    case 0xDC: /* PC-98 text BIOS subset used by uploaded gfx.c */
        if(ah(cpu)==0x00){ pc98_text_putc(m, dl(cpu)); return TRUE; }
        if(ah(cpu)==0x03){ m->cursor_x=dl(cpu); m->cursor_y=dh(cpu); return TRUE; }
        return TRUE;
    default: return FALSE;
    }
}

static void pc98_pic_non_specific_eoi(PC98 *m, unsigned which){
    u8 isr = m->pic_isr[which & 1u];
    if(!isr) return;
    unsigned start = m->pic_priority[which & 1u] & 7u;
    for(unsigned n=0;n<8;n++){
        unsigned level=(start+n)&7u;
        if(isr & (1u<<level)){
            m->pic_isr[which & 1u] &= (u8)~(1u<<level);
            break;
        }
    }
}

static void pc98_pic_command(PC98 *m, unsigned which, u8 v){
    which &= 1u;
    switch(v & 0x18u){
    case 0x00: /* OCW2 */
        if(v & 0x20u){
            unsigned level;
            if(v & 0x40u){
                level=v&7u;
                m->pic_isr[which] &= (u8)~(1u<<level);
            } else {
                pc98_pic_non_specific_eoi(m,which);
                level=m->pic_priority[which];
            }
            if(v & 0x80u) m->pic_priority[which]=(u8)((level+1u)&7u);
        }
        break;
    case 0x08: { /* OCW3: preserve RIS unless RR is explicitly set. */
        u8 old=m->pic_ocw3[which];
        if(!(v & 0x02u)) v=(u8)((v & ~0x01u) | (old & 0x01u));
        if(!(v & 0x40u)) v=(u8)((v & ~0x20u) | (old & 0x20u));
        m->pic_ocw3[which]=v;
        break;
    }
    default: /* ICW1 */
        m->pic_irr[which]=m->pic_isr[which]=m->pic_imr[which]=0;
        m->pic_ocw3[which]=0; m->pic_priority[which]=0;
        break;
    }
}

/* ---- PC-9821 PEGC 256-colour port handling (DJGPP flat-mode path) ---- */
static int pegc_port_write(PC98 *m, u16 port, u8 v){
    switch(port){
    case 0x6A:
        if((v & 0xF8u) == 0){
            unsigned bit=(v>>1)&3u, val=v&1u;
            if(((m->pegc_mode2>>bit)^val)&1u) m->pegc_mode2 ^= (u8)(1u<<bit);
            if(bit==0){ if(val) m->pegc_analog|=0x01u; else m->pegc_analog&=(u8)~0x01u; }
        } else {
            switch(v){
            case 0x21: if(m->pegc_mode2 & 0x08u) m->pegc_analog|=0x02u; break; /* 256 on */
            case 0x20: if(m->pegc_mode2 & 0x08u) m->pegc_analog&=(u8)~0x02u; break; /* 256 off */
            case 0x69: m->pegc_analog|=0x04u; break; /* 256 extended */
            case 0x68: m->pegc_analog&=(u8)~0x04u; break;
            default: break;
            }
        }
        return 1;
    case 0xA8: m->pegc_palnum=v; return 1;                                  /* DAC index */
    case 0xAA: m->pegc_pal[m->pegc_palnum&255][1]=v; return 1;              /* green */
    case 0xAC: m->pegc_pal[m->pegc_palnum&255][0]=v; return 1;              /* red */
    case 0xAE: m->pegc_pal[m->pegc_palnum&255][2]=v; return 1;              /* blue */
    case 0x9A8: m->pegc_31khz = v&1u; return 1;                            /* 24/31 kHz */
    case 0x9A0: m->pegc_9a0_index = v; return 1;
    }
    return 0;
}
static int pegc_port_read(PC98 *m, u16 port, u32 *out){
    switch(port){
    case 0x043B: *out = 0x00; return 1;   /* memory-hole check: hole present -> LFB at 0xF00000 */
    case 0xA8: *out = m->pegc_palnum & 0xFFu; return 1;
    case 0xAA: *out = m->pegc_pal[m->pegc_palnum&255][1]; return 1;
    case 0xAC: *out = m->pegc_pal[m->pegc_palnum&255][0]; return 1;
    case 0xAE: *out = m->pegc_pal[m->pegc_palnum&255][2]; return 1;
    case 0x9A0:
        switch(m->pegc_9a0_index){
        case 0x00: *out=0xFF; return 1;
        case 0x04: *out=(m->pegc_mode2&1u); return 1;
        case 0x0A: *out=(m->pegc_analog&0x02u)?1:0; return 1;
        case 0x0B: *out=1; return 1;
        case 0x0D: *out=(m->pegc_analog&0x04u)?1:0; return 1;
        default: *out=0; return 1;
        }
    case 0x9A8: *out = m->pegc_31khz; return 1;
    }
    return 0;
}

u32 pc98_port_read(u16 port, u32 size){
    PC98 *m=g_machine; if(!m) return 0xff;
    if(m->djgpp_mode){ u32 v; if(pegc_port_read(m, port, &v)) return v; }
    u8 input_value;
    if(pc98_input_port_read(m, port, &input_value)) return input_value;
    if(port >= 0x4A0 && port <= 0x4AF){
        u16 v = m->egc_raw[(port >> 1u) & 7u];
        if(size == 1) return (port & 1) ? (v >> 8) : (v & 0xff);
        return v;
    }
    switch(port){
    case 0x00: return (m->pic_ocw3[0] & 0x01u) ? m->pic_isr[0] : m->pic_irr[0];
    case 0x02: return m->pic_imr[0];
    case 0x08: return (m->pic_ocw3[1] & 0x01u) ? m->pic_isr[1] : m->pic_irr[1];
    case 0x0A: return m->pic_imr[1];
    case 0x68: return m->gdc_mode1;
    case 0xA9: return pc98_cgrom_read_byte(m->cgrom_code, m->cgrom_line,
                                             m->cgrom_right_half);
    case 0xA8: return m->pal_index;
    case 0xAA: return m->palette[m->pal_index & 15][1]; /* green */
    case 0xAC: return m->palette[m->pal_index & 15][0]; /* red */
    case 0xAE: return m->palette[m->pal_index & 15][2]; /* blue */
    case 0x60: case 0x62: case 0xA0: case 0xA2: {
        enum { GDC_LINE_DOTS = 848, GDC_ACTIVE_DOTS = 640 };

        /* Match DOSBox-X's PC-98 GDC status timing more closely: bit 5 is
           asserted only during the vertical retrace interval, not for a broad
           end-of-frame tail.  The default PC-98 timing from DOSBox-X is
           active=400, VFP=7, VS=8, VBP=25, total=440 rasters. */
        u64 rel = m->cpu.cycle_count - m->gdc_frame_start_cycle;
        u32 span = m->gdc_frame_cycles ? m->gdc_frame_cycles : 20000u;
        u32 active = m->gdc_display_active_lines ? m->gdc_display_active_lines : 400u;
        u32 vfp = m->gdc_display_vertical_front_porch;
        u32 vs = m->gdc_display_vertical_sync_width ? m->gdc_display_vertical_sync_width : 8u;
        u32 vbp = m->gdc_display_vertical_back_porch ? m->gdc_display_vertical_back_porch : 25u;
        u32 total = active + vfp + vs + vbp;
        if(total < active + 1u) total = active + 40u;
        u32 raster = span ? (u32)((rel * total) / span) : 0u;
        if(raster >= total) raster = total - 1u;
        u8 status = 0x04; /* FIFO empty in this HLE subset. */
        /* NP2Kai sets gdc.vsync at screenvsync (end of active display) and
           clears it at screendisp (start of the next active display).  Thus
           status bit 5 covers the full vertical blanking interval, not only
           the narrow sync pulse. */
        if(raster >= active) status |= 0x20;

        /* Bit 6 is HBLANK, the tail of every raster (24kHz: 640 of 848
           dots active).  Turbo C's delay() counts these pulses. */
        u64 dot = ((rel * total) % span) * GDC_LINE_DOTS / span;
        if(dot >= GDC_ACTIVE_DOTS) status |= 0x40;
        return status;
    }
    case 0x7C: return m->grcg_mode;
    case 0x7E: return m->grcg_tiles[(m->grcg_tile_counter - 1) & 3][0];
    /* 8255 system port A: DIP switch bank 2.  Bit 7 clear reports a GDC
       started at 5MHz; VG2 reads it to choose its GDC pitch programming. */
    case 0x31: return m->gdc_5mhz ? PC98_DIPSW2_BASE : (PC98_DIPSW2_BASE | 0x80u);
    /* YM2608/OPNA status and data ports.  Bit 7 of the status port is the
       busy flag; an idle device must return it clear.  VG2's VSync handler
       polls this before updating music, so returning the generic 0xff value
       deadlocks the handler. */
    /* PC-9801-86 OPNA.  188h/18Ch are the address/status registers of the two
       banks, 18Ah/18Eh their data ports. */
    case 0x188: return pc98_opna_read(&m->opna, 0, 0, m->cpu.cycle_count);
    case 0x18A: return pc98_opna_read(&m->opna, 0, 1, m->cpu.cycle_count);
    case 0x18C: case 0x18E:
        if(!pc98_pcm86_opna_extended(&m->pcm86)) return 0xff;
        return pc98_opna_read(&m->opna, 1, port == 0x18E, m->cpu.cycle_count);
    case 0x288: return pc98_opna_read(&m->opna, 0, 0, m->cpu.cycle_count);
    case 0x28A: return pc98_opna_read(&m->opna, 0, 1, m->cpu.cycle_count);
    case PCM86_PORT_ID: case PCM86_PORT_STATUS: case PCM86_PORT_FIFO:
    case PCM86_PORT_DAC: case PCM86_PORT_DATA:
        return pc98_pcm86_read(&m->pcm86, port, m->cpu.cycle_count);
    /* Roland MPU-PC98II: data and command/status. */
    case MPU_DATA_C0: case MPU_DATA_E0: return pc98_midi_read(m->midi);
    case MPU_STATUS_C0: case MPU_STATUS_E0: return pc98_midi_status(m->midi);
    case 0xA4: return m->display_page & 1u; /* display page */
    case 0xA6: return m->access_page & 1u; /* CPU access page */
    default: return 0xff;
    }
}

static void pc98_latch_gdc_display_now(PC98 *m){
    memcpy(m->gdc_display_param_ram, m->gdc_param_ram, sizeof(m->gdc_display_param_ram));
    m->gdc_display_pitch = m->gdc_pitch ? m->gdc_pitch : 40u;
    m->gdc_display_active_lines = m->gdc_active_display_lines ? m->gdc_active_display_lines : 400u;
    m->gdc_display_active_words = m->gdc_active_display_words ? m->gdc_active_display_words : 40u;
    m->gdc_display_vertical_front_porch = m->gdc_vertical_front_porch;
    m->gdc_display_vertical_sync_width = m->gdc_vertical_sync_width ? m->gdc_vertical_sync_width : 8u;
    m->gdc_display_vertical_back_porch = m->gdc_vertical_back_porch ? m->gdc_vertical_back_porch : 25u;
    m->gdc_display_row_height = m->gdc_row_height ? m->gdc_row_height : 1u;
    m->gdc_display_doublescan = m->gdc_doublescan;
    m->display_page_latched = m->display_page & 1u;
    m->display_analog_16 = m->analog_16;
    memcpy(m->gfx_display_vram, m->gfx_vram, sizeof(m->gfx_display_vram));
    memcpy(m->display_palette, m->palette, sizeof(m->display_palette));
}

/* The 8253 counts at 2.4576 MHz on the 5/10 MHz machines and 1.9968 MHz
   on the 8 MHz ones; BIOS flag 0:0501h bit 7 says which. */
static double pc98_pit_hz(const PC98 *m){
    if(m->mem[BIOS_FLAG_501] & BIOS_8MHZ_FAMILY){
        return PIT_HZ_8MHZ;
    }
    return PIT_HZ_5MHZ;
}

static void pc98_pit_control(PC98 *m, u8 v){
    if((v & PIT_SELECT_MASK) != PIT_SELECT_CH0){
        return;
    }
    u8 access = (u8)((v >> PIT_ACCESS_SHIFT) & 3u);
    if(access == PIT_ACCESS_LATCH){
        return;
    }
    m->pit0_access = access;
    m->pit0_mode = (u8)((v >> PIT_MODE_SHIFT) & 7u);
    m->pit0_msb_next = 0;
    m->pit0_period = 0;
}

static void pc98_pit0_load(PC98 *m, unsigned count){
    if(count == 0){
        count = PIT_COUNT_WRAP;
    }
    m->pit0_period = (u64)((double)count * m->cpu_hz / pc98_pit_hz(m));
    if(m->pit0_period == 0){
        m->pit0_period = 1;
    }
    m->pit0_next = m->cpu.cycle_count + m->pit0_period;
}

static void pc98_pit0_write(PC98 *m, u8 v){
    switch(m->pit0_access){
    case PIT_ACCESS_LSB: pc98_pit0_load(m, v); return;
    case PIT_ACCESS_MSB: pc98_pit0_load(m, (unsigned)v << 8); return;
    default: break;
    }
    if(!m->pit0_msb_next){
        m->pit0_lsb = v;
        m->pit0_msb_next = 1;
        return;
    }
    m->pit0_msb_next = 0;
    pc98_pit0_load(m, m->pit0_lsb | ((unsigned)v << 8));
}

/* Mix the OPNA into opna_ahead up to `cycle`'s place in the frame.
   E.g. a write at half the frame's cycles first renders half its pairs. */
static void opna_catch_up(PC98 *m, u64 cycle){
    if(!m->sound_enabled || !m->gdc_frame_cycles || cycle < m->gdc_frame_start_cycle){
        return;
    }

    u64 target = (cycle - m->gdc_frame_start_cycle) * m->audio_frame_pairs / m->gdc_frame_cycles;
    if(target > m->audio_frame_pairs){
        target = m->audio_frame_pairs;
    }
    if(target > PC98_AUDIO_AHEAD_MAX){
        target = PC98_AUDIO_AHEAD_MAX;
    }
    if(target <= m->opna_ahead_pairs){
        return;
    }

    s32 *dst = m->opna_ahead + m->opna_ahead_pairs * 2u;
    unsigned count = (unsigned)target - m->opna_ahead_pairs;
    memset(dst, 0, count * 2u * sizeof(*dst));
    pc98_opna_mix(&m->opna, dst, count);
    m->opna_ahead_pairs = (u32)target;
}

/* PC98_SOUND_LOG=FILE: every sound-chip write, for music converters.
   "O cycle part A|D v" for the OPNA, "P cycle port v | DS:DI bytes" for
   86 PCM volume writes: a driver's DI there points at its part's state
   (PMD86: note, voice), which the FIFO samples do not carry. */
enum { SOUND_LOG_STATE_BYTES = 128 };

static FILE *sound_log(void){
    static FILE *f;
    static int opened;
    if(opened){
        return f;
    }
    opened = 1;
    const char *path = getenv("PC98_SOUND_LOG");
    if(path){
        f = fopen(path, "w");
    }
    if(f){
        fprintf(f, "# cpu_hz %.0f\n", g_machine->cpu_hz);
    }
    return f;
}

static void sound_log_pcm(PC98 *m, u16 port, u8 v){
    FILE *f = sound_log();
    if(!f){
        return;
    }

    const CPURegisters *r = &m->cpu.regs;
    u32 base = ((u32)r->ds << 4);
    fprintf(f, "P %llu %04X %02X |", (unsigned long long)m->cpu.cycle_count, port, v);
    for(unsigned i = 0; i < SOUND_LOG_STATE_BYTES; i++){
        u32 a = base + ((r->edi + i) & 0xFFFFu);
        fprintf(f, " %02X", a < m->cpu.memory_size ? m->cpu.memory[a] : 0u);
    }
    fputc('\n', f);
}

static void opna_port_write(PC98 *m, unsigned part, int is_data, u8 v){
    FILE *log = sound_log();
    if(log){
        fprintf(log, "O %llu %u %c %02X\n", (unsigned long long)m->cpu.cycle_count, part, is_data ? 'D' : 'A', v);
    }
    if(is_data){
        opna_catch_up(m, m->cpu.cycle_count);
    }
    pc98_opna_write(&m->opna, part, is_data, v, m->cpu.cycle_count);
}

void pc98_port_write(u16 port, u32 value, u32 size){
    PC98 *m=g_machine; (void)size; if(!m) return; u8 v=(u8)value;
    if(getenv("PC98_TRACE_PORTS")) fprintf(stderr,"OUT %04X %02X cs:ip=%04X:%04X\n", port, v, m->cpu.regs.cs, (unsigned)(m->cpu.regs.eip&0xffff));
    if(m->djgpp_mode && pegc_port_write(m, port, v)) return;
    if(pc98_input_port_write(m, port, v)) return;
    if(port >= 0x4A0 && port <= 0x4AF){
        if(size == 1) pc98_egc_write_reg_byte(m, port, v);
        else pc98_egc_write_reg(m, (u16)(port & 0xFFFEu), (u16)value);
        return;
    }
    switch(port){
    case 0x188: case 0x288: opna_port_write(m, 0, 0, v); return;
    case 0x18A: case 0x28A: opna_port_write(m, 0, 1, v); return;
    case 0x18C: case 0x18E:
        if(!pc98_pcm86_opna_extended(&m->pcm86)) return;
        opna_port_write(m, 1, port == 0x18E, v);
        return;
    case PCM86_PORT_ID: case PCM86_PORT_STATUS: case PCM86_PORT_FIFO:
    case PCM86_PORT_DAC: case PCM86_PORT_DATA:
        if(port == PCM86_PORT_STATUS){
            sound_log_pcm(m, port, v);
        }
        pc98_pcm86_write(&m->pcm86, port, v, m->cpu.cycle_count);
        return;
    case MPU_DATA_C0: case MPU_DATA_E0: pc98_midi_write(m->midi, v); return;
    case MPU_STATUS_C0: case MPU_STATUS_E0: pc98_midi_cmd(m->midi, v); return;
    case 0x00: pc98_pic_command(m,0,v); return;
    case 0x02: m->pic_imr[0]=v; return;
    case PIT_CTRL_PORT: pc98_pit_control(m, v); return;
    case PIT_CH0_PORT: pc98_pit0_write(m, v); return;
    case 0x08: pc98_pic_command(m,1,v); return;
    case 0x0A: m->pic_imr[1]=v; return;
    case 0x7C:
        m->grcg_tile_counter = 0;
        m->grcg_mode = v;
        m->vramop &= (u8)~(3u << VOP_GRCG);
        m->vramop |= (u8)((v & 0xC0u) >> (6 - VOP_GRCG));
        return;
    case 0x7E:{
        unsigned p = m->grcg_tile_counter & 3u;
        m->grcg_tiles[p][0] = v;
        m->grcg_tiles[p][1] = v;
        m->grcg_tile_counter = (m->grcg_tile_counter + 1) & 3u;
        return;
    }
    case 0xA2: /* graphics GDC command FIFO */
        pc98_scanout_render_to_current(m);
        pc98_gdc_write_cmd(m, v);
        return;
    case 0xA0: /* graphics GDC parameter FIFO */
        pc98_scanout_render_to_current(m);
        pc98_gdc_write_param(m, v);
        return;
    case 0x68:
        /* NP2Kai decodes 0..15 as bit clear/set commands for GDC mode 1. */
        if(v & 0xF0u){
            return;
        }
        u8 mode_bit = (u8)(1u << ((v >> 1u) & 7u));
        if(mode_bit & PC98_GDC_MODE1_GFX_BITS){
            pc98_scanout_render_to_current(m);
        }
        if(v & 1u){
            m->gdc_mode1 |= mode_bit;
        } else {
            m->gdc_mode1 &= (u8)~mode_bit;
        }
        if(mode_bit == PC98_GDC_MODE1_GRAPHICS){
            m->show_graphics = (m->gdc_mode1 & mode_bit) != 0;
        }
        /* 00h/01h redefine attribute bit 4; 04h/05h select 40-column text. */
        if(mode_bit == 0x01u) m->text.attr4_graphic = (v & 1u) != 0;
        if(mode_bit == 0x04u) m->text.col40 = (v & 1u) != 0;
        return;
    case 0x6A:
        /* PC-98 GDC mode command port.  00/01 switch 16-colour analog mode.
           04/05 switch EGC after the 07h register-write enable command, and
           06h disables that write-enable latch, matching the usual BIOS/lib
           programming sequence. */
        if(v == 0x00){ m->analog_16 = 0; m->vramop &= (u8)~(1u << VOP_ANALOG); }
        else if(v == 0x01){ m->analog_16 = 1; m->vramop |= (u8)(1u << VOP_ANALOG); }
        else if(v == 0x04){ if(m->egc_gate) m->vramop &= (u8)~(1u << VOP_EGC); }
        else if(v == 0x05){ if(m->egc_gate) m->vramop |= (u8)(1u << VOP_EGC); }
        else if(v == 0x06){ m->egc_gate = 0; }
        else if(v == 0x07){ m->egc_gate = 1; }
        else if(v == 0x20){ m->analog_16 = 0; }
        else if(v == 0x21){ m->analog_16 = 1; }
        /* GDC clock select.  Both clock bits must be set for 5MHz. */
        else if((v & 0xFEu) == 0x82u || (v & 0xFEu) == 0x84u){
            u8 bit = (u8)(((v & 0xFEu) == 0x82u) ? PC98_GDC_CLOCK_BIT_1
                                                 : PC98_GDC_CLOCK_BIT_2);
            if(v & 1u) m->gdc_clock_bits |= bit; else m->gdc_clock_bits &= (u8)~bit;
            m->gdc_5mhz = (m->gdc_clock_bits == PC98_GDC_CLOCK_BITS_5MHZ);
            pc98_publish_gdc_clock(m);
        }
        return;
    case 0xA4:
        pc98_scanout_render_to_current(m);
        m->display_page = v & 1u;
        pc98_latch_gdc_display_now(m);
        return;
    case 0xA6:
        m->access_page = v & 1u;
        m->vramop &= (u8)~(1u << VOP_ACCESS);
        m->vramop |= (u8)((v & 1u) << VOP_ACCESS);
        return;
    case 0xA1:
        m->cgrom_code = (u16)(((u16)v << 8) | (m->cgrom_code & 0x00ffu));
        return;
    case 0xA3:
        m->cgrom_code = (u16)((m->cgrom_code & 0xff00u) | v);
        return;
    case 0xA5:
        m->cgrom_line = v & 0x1fu;
        /* NP2Kai: lr=((~dat)&0x20)<<6.  A5 bit 5 set selects the
           left byte; clear selects the right byte. */
        m->cgrom_right_half = (v & 0x20u) ? 0u : 1u;
        return;
    case 0xA9:
        pc98_cgrom_write_byte(m->cgrom_code, m->cgrom_line,
                              m->cgrom_right_half, v);
        return;
    case 0xA8:
        pc98_scanout_render_to_current(m);
        m->pal_index = v;
        return;
    case 0xAA: /* analog 16-colour DAC: green, 4-bit */
        pc98_scanout_render_to_current(m);
        m->palette[m->pal_index & 15][1] = v & 15;
        return;
    case 0xAC: /* analog 16-colour DAC: red, 4-bit */
        pc98_scanout_render_to_current(m);
        m->palette[m->pal_index & 15][0] = v & 15;
        return;
    case 0xAE: /* analog 16-colour DAC: blue, 4-bit */
        pc98_scanout_render_to_current(m);
        m->palette[m->pal_index & 15][2] = v & 15;
        return;
    case 0x64: /* master GDC CRT/VSync interrupt arm */
        /* NP2kai's gdc_o64() sets gdc.vsyncint.  The actual IRQ is then
           generated on the next vertical-sync event, not unconditionally every
           host frame.  VG2's handler re-arms here after acknowledging the PIC. */
        m->gdc_crtv_irq_armed = 1;
        return;
    case 0x60: /* master (text) GDC parameter FIFO */
        pc98_text_write_param(&m->text, v);
        return;
    case 0x62: /* master (text) GDC command FIFO */
        pc98_text_write_cmd(&m->text, v);
        return;
    case 0x70: case 0x72: case 0x74:
    case 0x76: case 0x78: case 0x7A: /* text CRTC row/scroll registers */
        pc98_text_write_crtc(&m->text, port, v);
        return;
    default:
        return;
    }
}

void pc98_boot_game_title(PC98 *m){
    clear_text(m);
    if(!pc98_load_zx0_picture(m, "TITLE.ZX0")){
        static const u8 fallback_pal[16][3]={{0,0,0},{1,1,4},{3,1,7},{6,2,10},{9,3,12},{12,5,13},{15,7,12},{15,10,8},{15,14,6},{10,15,7},{5,13,10},{2,9,12},{1,5,9},{8,8,8},{12,12,12},{15,15,15}};
        memcpy(m->palette,fallback_pal,sizeof(fallback_pal));
        gfx_clear(m,1);
        for(int y=0;y<PC98_GFX_H;y++) gfx_rect(m,0,y,PC98_GFX_W,1,(u8)(1+(y*6/PC98_GFX_H)));
        for(int i=0;i<36;i++) gfx_box(m,54+i*2,34+i,532-i*4,284-i*2,(u8)(2+(i%7)));
    }

    /* TITLE.ZX0 is already the native title-screen picture.  Do not
       overlay placeholder text over the asset. */

    m->show_graphics=1;
    m->hle_title_active=1;
    m->cpu.halted=true;
    m->running=1;
}

static void pc98_push16_irq(PC98 *m, u16 v){
    CPUState *c = &m->cpu;
    u16 sp = (u16)((c->regs.esp - 2u) & 0xffffu);
    c->regs.esp = (c->regs.esp & 0xffff0000u) | sp;
    u32 a = phys(c->regs.ss, sp);
    m->mem[a] = (u8)v; m->mem[(a+1)&0xfffff] = (u8)(v >> 8);
}

static void pc98_read_ivt_vector(const PC98 *m, u8 vec, u16 *seg, u16 *off){
    u32 a = (u32)vec * 4u;
    *off = (u16)(m->mem[a] | ((u16)m->mem[a+1] << 8));
    *seg = (u16)(m->mem[a+2] | ((u16)m->mem[a+3] << 8));
}

static int pc98_raise_irq_vector(PC98 *m, u8 vec){
    CPUState *c = &m->cpu;
    u16 target_seg, target_off;
    if(!(c->regs.eflags & 0x200u)) return 0;
    pc98_read_ivt_vector(m, vec, &target_seg, &target_off);
    if((target_seg == 0 && target_off == 0) || target_seg == 0xF000) return 0;
    u16 off = (u16)(c->regs.eip - (((u32)c->regs.cs) << 4));
    u16 seg = c->regs.cs;
    u16 fl = (u16)c->regs.eflags;
    pc98_push16_irq(m, fl);
    pc98_push16_irq(m, seg);
    pc98_push16_irq(m, off);
    c->regs.eflags &= ~(u32)0x300u;
    c->halted = false; /* maskable IRQ wakes a CPU stopped by HLT */
    c->regs.cs = target_seg;
    c->regs.eip = phys(target_seg, target_off);
    if(vec == 0x0Au){
        m->pic_irr[0] &= (u8)~0x04u;
        m->pic_isr[0] |= 0x04u;
    }
    return 1;
}

static int pc98_try_deliver_crtv_irq(PC98 *m){
    if(!m->gdc_crtv_irq_pending) return 0;
    if(m->pic_imr[0] & PC98_PIC_VSYNC_IRQ) return 0;
    if(!pc98_raise_irq_vector(m, 0x0A)) return 0;
    m->gdc_crtv_irq_pending = 0;
    return 1;
}

static int pc98_try_deliver_key_irq(PC98 *m){
    if(!m->key_uart_ready || !(m->pic_irr[0] & PC98_PIC_KEY_IRQ)) return 0;
    if(m->pic_isr[0] & PC98_PIC_KEY_IRQ) return 0;
    if(m->pic_imr[0] & PC98_PIC_KEY_IRQ) return 0;
    if(!(m->cpu.regs.eflags & 0x200u)) return 0;
    if(!pc98_raise_irq_vector(m, PC98_INT_KEYBOARD_IRQ)) return 0;

    m->pic_irr[0] &= (u8)~PC98_PIC_KEY_IRQ;
    m->pic_isr[0] |= PC98_PIC_KEY_IRQ;
    return 1;
}

static int pc98_try_deliver_mouse_irq(PC98 *m){
    if(m->mouse_port_c & 0x10u){
        return 0;
    }

    u32 rate = 120u >> (m->mouse_rate & 3u);
    u64 interval = (u64)(m->cpu_hz / (double)rate);
    if(!interval){
        interval = 1;
    }
    if(!m->mouse_next_irq_cycle){
        m->mouse_next_irq_cycle = m->cpu.cycle_count + interval;
        return 0;
    }
    if(m->cpu.cycle_count < m->mouse_next_irq_cycle){
        return 0;
    }

    m->mouse_next_irq_cycle += interval;
    m->pic_irr[1] |= PC98_PIC_MOUSE_IRQ;
    if(m->pic_isr[1] & PC98_PIC_MOUSE_IRQ) return 0;
    if(m->pic_imr[1] & PC98_PIC_MOUSE_IRQ) return 0;
    if(m->pic_imr[0] & PC98_PIC_CASCADE_IRQ) return 0;
    if(!(m->cpu.regs.eflags & 0x200u)) return 0;
    if(!pc98_raise_irq_vector(m, PC98_INT_MOUSE_IRQ)) return 0;

    m->pic_irr[1] &= (u8)~PC98_PIC_MOUSE_IRQ;
    m->pic_isr[1] |= PC98_PIC_MOUSE_IRQ;
    m->pic_isr[0] |= PC98_PIC_CASCADE_IRQ;
    return 1;
}

/* The sound board sits on IRQ 12, slave PIC input 4, vector 14h.  FMP3's song
   clock is one tick per OPNA timer overflow, so this is the interrupt the
   opening's music-synchronised waits are counted in.  The board requests the
   interrupt once per overflow (fmtimer.c's pic_setirq) and the request stands
   until the PIC takes it, so acknowledge it here rather than re-deriving it
   from the status flags. */
/* IRQ 0 from PIT channel 0.  Modes 2 and 3 repeat; mode 0 fires once.
   A guest that falls far behind skips the lost ticks instead of taking
   them in a burst. */
static int pc98_try_deliver_pit_irq(PC98 *m){
    if(!m->pit0_period){
        return 0;
    }
    if(m->cpu.cycle_count < m->pit0_next){
        return 0;
    }
    m->pic_irr[0] |= PIC_IRQ0_BIT;
    if(m->pic_isr[0] & PIC_IRQ0_BIT){
        return 0;
    }
    if(m->pic_imr[0] & PIC_IRQ0_BIT){
        return 0;
    }
    if(!pc98_raise_irq_vector(m, PIT_IRQ_VECTOR)){
        return 0;
    }
    m->pic_irr[0] &= (u8)~PIC_IRQ0_BIT;
    m->pic_isr[0] |= PIC_IRQ0_BIT;
    if(m->pit0_mode == PIT_MODE_ONESHOT){
        m->pit0_period = 0;
        return 1;
    }
    m->pit0_next += m->pit0_period;
    if(m->cpu.cycle_count >= m->pit0_next + m->pit0_period * PIT_MAX_LAG){
        m->pit0_next = m->cpu.cycle_count + m->pit0_period;
    }
    return 1;
}

static int pc98_try_deliver_fm_irq(PC98 *m){
    if(!m->sound_enabled) return 0;
    /* The OPNA timers and the PCM FIFO share the board's INT5 line. */
    int opna_irq = pc98_opna_run_timers(&m->opna, m->cpu.cycle_count);
    int pcm_irq = pc98_pcm86_run(&m->pcm86, m->cpu.cycle_count);
    if(!opna_irq && !pcm_irq) return 0;
    if(m->pic_isr[1] & 0x10u) return 0;   /* still in service */
    if(m->pic_imr[1] & 0x10u) return 0;   /* IRQ 12 masked */
    if(m->pic_imr[0] & 0x80u) return 0;   /* cascade masked */
    if(!(m->cpu.regs.eflags & 0x200u)) return 0;
    m->pic_irr[1] |= 0x10u;
    if(!pc98_raise_irq_vector(m, 0x14)) return 0;
    pc98_opna_ack_irq(&m->opna);
    pc98_pcm86_ack_irq(&m->pcm86);
    m->pic_irr[1] &= (u8)~0x10u;
    m->pic_isr[1] |= 0x10u;
    /* The slave is cascaded on master IR7; FMP3's handler checks that bit to
       decide whether the interrupt needs a slave EOI as well. */
    m->pic_isr[0] |= 0x80u;
    return 1;
}

/* Native execution is opt-in (PC98_NATIVE=1) and only ever applies to the
   32-bit flat DJGPP model; 16-bit real-mode guests always run the interpreter,
   which native_x86_run() enforces by returning NATIVE_INELIGIBLE. */
static int pc98_native_enabled(void){
    static int cached = -1;
    if(cached < 0){
        const char *e = getenv("PC98_NATIVE");
        cached = (e && *e && *e != '0') ? 1 : 0;
    }
    return cached;
}

static PC98ExecHook g_exec_hook;

void pc98_set_exec_hook(PC98ExecHook hook){ g_exec_hook = hook; }

static void pc98_run_cpu_until(PC98 *m, u64 target_cycle, unsigned safety){
    int use_native = pc98_native_enabled() && native_x86_available();
    for(unsigned i=0;
        i<safety && m->running && m->cpu.cycle_count < target_cycle;
        i++){
        if(m->cpu.halted){
            /* HLT idles until an interrupt: let time pass so a timer can
               come due and wake the CPU. */
            m->cpu.cycle_count += HALT_IDLE_CYCLES;
            pc98_try_deliver_pit_irq(m);
            pc98_try_deliver_fm_irq(m);
            if(m->cpu.halted){
                continue;
            }
        }
        if(g_exec_hook) g_exec_hook(&m->cpu);
        if(use_native){
            /* The PEGC control latches are MMIO for the interpreter but plain
               RAM to a native burst; publish them before the burst and read
               back any change afterwards so rendering stays correct. */
            m->mem[0xE0100] = m->pegc_pixelmode;
            m->mem[0xE0102] = m->pegc_fb_enable;
            int r = native_x86_run(&m->cpu);
            if(r == NATIVE_INELIGIBLE){
                i386_step(&m->cpu);
            } else {
                u8 pm = m->mem[0xE0100] & 1u, fe = m->mem[0xE0102] & 1u;
                if(pm != m->pegc_pixelmode) pc98_mmio_write(0xE0100, pm, 1);
                if(fe != m->pegc_fb_enable) pc98_mmio_write(0xE0102, fe, 1);
                if(r == NATIVE_TRAP) i386_step(&m->cpu);       /* service faulting insn */
                else m->cpu.cycle_count += 256;                /* watchdog: bound frame */
            }
        } else {
            i386_step(&m->cpu);
        }
        pc98_try_deliver_pit_irq(m);
        pc98_try_deliver_crtv_irq(m);
        pc98_try_deliver_fm_irq(m);
        pc98_try_deliver_key_irq(m);
        pc98_try_deliver_mouse_irq(m);
    }
}

static u64 pc98_vsync_start_cycle(const PC98 *m){
    u32 span = m->gdc_frame_cycles ? m->gdc_frame_cycles : 20000u;
    u32 active = m->gdc_display_active_lines ? m->gdc_display_active_lines : 400u;
    u32 vfp = m->gdc_display_vertical_front_porch;
    u32 vs = m->gdc_display_vertical_sync_width ? m->gdc_display_vertical_sync_width : 8u;
    u32 vbp = m->gdc_display_vertical_back_porch ? m->gdc_display_vertical_back_porch : 25u;
    u32 total = active + vfp + vs + vbp;
    if(total < active + 1u) total = active + 40u;
    /* NP2Kai raises CRTV at screenvsync, immediately after the active
       display interval.  Vertical front/sync/back porch all belong to the
       status-bit-5 blanking interval. */
    u32 sync_line = active;
    if(sync_line >= total) sync_line = total - 1u;
    u64 delta = ((u64)span * sync_line) / total;
    if(delta >= span) delta = span ? span - 1u : 0u;
    return m->gdc_frame_start_cycle + delta;
}

void pc98_run_frame(PC98 *m, unsigned insn_budget){
    m->gdc_frame_start_cycle = m->cpu.cycle_count;
    m->gdc_frame_cycles = insn_budget ? insn_budget : 20000u;
    pc98_text_next_frame(&m->text);
    if(m->djgpp_mode){
        /* Flat protected-mode program: no PC-98 CRTV IRQ or planar scanout.
           The port-A0h VSYNC bit is driven from the raster timing above so the
           renderer's vertical-retrace busy-wait completes each frame. */
        u32 budget = insn_budget ? insn_budget : 20000u;
        u64 end = m->cpu.cycle_count + budget;
        pc98_run_cpu_until(m, end, budget * 64u);
        return;
    }
    pc98_latch_gdc_display_now(m);
    pc98_scanout_begin_frame(m);
    if(m->hle_title_active){
        if(m->last_key_ascii || m->key_groups[3] || m->key_groups[6] || m->key_groups[7]){ m->last_key_ascii=0; }
        pc98_scanout_finish_frame(m);
        return;
    }

    u64 frame_cycle_end = m->gdc_frame_start_cycle + (u64)(insn_budget ? insn_budget : 20000u);
    u64 vsync_cycle = pc98_vsync_start_cycle(m);
    unsigned safety = (insn_budget ? insn_budget : 20000u) * 64u;

    pc98_try_deliver_crtv_irq(m);
    pc98_run_cpu_until(m, vsync_cycle, safety);
    pc98_scanout_finish_frame(m);

    /* Master GDC CRT/VSync interrupt.  Port 64h arms one interrupt; the
       vertical-sync event consumes the arm and sets a pending PIC request. */
    if(m->gdc_crtv_irq_armed){
        m->gdc_crtv_irq_armed = 0;
        m->gdc_crtv_irq_pending = 1;
        m->pic_irr[0] |= 0x04u;
        pc98_try_deliver_crtv_irq(m);
    }

    pc98_run_cpu_until(m, frame_cycle_end, safety);
}

static void dos_path_from_guest(PC98*m, char *out, size_t cap, u16 seg, u16 off){
    size_t n=0;
    for(unsigned i=0;i<255&&n+1<cap;i++){ char c=(char)m->mem[phys(seg,off+i)]; if(!c)break; if(c=='/')c='\\'; out[n++]=c; }
    out[n]=0;
    if(!n) return;
    if(isalpha((unsigned char)out[0]) && out[1]==':'){
        /* DOS drive-relative paths such as F:VG2OP.EXE are relative to the
           current directory on that drive.  hdi_find strips absolute drive
           roots, but for drive-relative names we must prepend cwd. */
        if(out[2] != '\\' && m->cwd[0]){ char tmp[HDI_MAX_PATH]; snprintf(tmp,sizeof(tmp),"%c:%s\\%s", out[0] >= 'a' && out[0] <= 'z' ? (char)(out[0]-32) : out[0], m->cwd, out+2); snprintf(out,cap,"%s",tmp); }
        return;
    }
    if(out[0]!='\\'&&m->cwd[0]){ char tmp[HDI_MAX_PATH]; snprintf(tmp,sizeof(tmp),"%s\\%s",m->cwd,out); snprintf(out,cap,"%s",tmp); }
}
static int alloc_handle(PC98*m, HDIFile*f){ for(int i=5;i<16;i++) if(!m->dos_handles[i].used){ m->dos_handles[i].used=1; m->dos_handles[i].file=f; m->dos_handles[i].pos=0; return i; } return -1; }
static void set_cf(CPUState*c,int on){ if(on)c->regs.eflags|=1; else c->regs.eflags&=~1u; }
static u16 get_dx(CPUState*c){return (u16)c->regs.edx;} static u16 get_cx(CPUState*c){return (u16)c->regs.ecx;} static u16 get_bx(CPUState*c){return (u16)c->regs.ebx;}
static void set_ax(CPUState*c,u16 v){ c->regs.eax=(c->regs.eax&0xffff0000u)|v; }
static u16 get_ds(CPUState*c){return c->regs.ds;}
static void resolve_exec_name(PC98*m,const char*in,char*out,size_t cap){
    snprintf(out,cap,"%s",in);
    const char *base=strrchr(out,'\\');
    base=base ? base+1 : out;
    if(strchr(base,'.')){
        return;
    }

    strncat(out,".COM",cap-strlen(out)-1);
    if(hdi_find_any(m,out)){
        return;
    }

    out[strlen(out)-4]=0;
    strncat(out,".EXE",cap-strlen(out)-1);
}

static const char* base_name(const char*p){ const char*s1=strrchr(p,'\\'); const char*s2=strrchr(p,'/'); const char*s=s1>s2?s1:s2; return s? s+1:p; }
static void fill_dta(PC98*m, HDIFile*f){
    u32 a=phys(m->dta_seg,m->dta_off); memset(m->mem+a,0,43); m->mem[a+21]=f->attr;
    m->mem[a+26]=(u8)(f->size&255); m->mem[a+27]=(u8)((f->size>>8)&255); m->mem[a+28]=(u8)((f->size>>16)&255); m->mem[a+29]=(u8)((f->size>>24)&255);
    const char*bn=base_name(f->path); strncpy((char*)m->mem+a+30,bn,12); m->mem[a+42]=0;
}

static int host_add_file(PC98*m,const char*dir,const char*name){
    if(m->hdi.count>=HDI_MAX_FILES) return 0;
    char full[1024]; snprintf(full,sizeof(full),"%s/%s",dir,name);
    struct stat st; if(stat(full,&st)!=0 || !S_ISREG(st.st_mode)) return 0;
    FILE*f=fopen(full,"rb"); if(!f) return 0;
    u8*buf=(u8*)malloc((size_t)st.st_size? (size_t)st.st_size:1); if(!buf){ fclose(f); return 0; }
    size_t got=fread(buf,1,(size_t)st.st_size,f); fclose(f); if(got!=(size_t)st.st_size){ free(buf); return 0; }
    HDIFile*hf=&m->hdi.files[m->hdi.count++]; memset(hf,0,sizeof(*hf));
    snprintf(hf->path,sizeof(hf->path),"%s",name);
    for(char*q=hf->path;*q;q++){ if(*q=='/')*q='\\'; if(*q>='a'&&*q<='z')*q=(char)(*q-'a'+'A'); }
    hf->size=(u32)got; hf->data=buf; hf->attr=0; return 1;
}
static int pc98_mount_host_dir_for_program(PC98*m,const char*program_path){
    char dir[1024]; snprintf(dir,sizeof(dir),"%s",program_path?program_path:".");
    char*slash1=strrchr(dir,'/'); char*slash2=strrchr(dir,'\\'); char*slash=slash1>slash2?slash1:slash2;
    if(slash) *slash=0; else strcpy(dir,".");
    if(m->hdi_mounted) hdi_unmount(&m->hdi);
    memset(&m->hdi,0,sizeof(m->hdi));
    DIR*d=opendir(dir); if(!d) return 0;
    struct dirent*e; while((e=readdir(d))){ if(e->d_name[0]=='.') continue; host_add_file(m,dir,e->d_name); }
    closedir(d);
    m->hdi_mounted=1; m->hdi_from_host=1; m->cwd[0]=0;
    fprintf(stderr,"host DOS directory mounted: %s (%u files)\n",dir,m->hdi.count);
    return m->hdi.count>0;
}

int pc98_mount_hdi(PC98*m,const char*path){ if(m->hdi_mounted) hdi_unmount(&m->hdi); if(!hdi_mount(&m->hdi,path)) return 0; m->hdi_mounted=1; m->hdi_from_host=0; m->sound_enabled=1; m->cwd[0]=0; hdi_list(&m->hdi); return 1; }

/* Each call adds an image to the drive B changer; the first stays inserted. */
int pc98_mount_hdi_b(PC98*m,const char*path){
    if(m->hdib_count>=PC98_DISK_B_MAX) return 0;
    snprintf(m->hdib_paths[m->hdib_count],HDI_IMAGE_PATH,"%s",path);
    int idx=m->hdib_count++;
    if(idx>0) return 1;
    if(!disk_b_insert(m,idx)){ m->hdib_count=0; return 0; }
    hdi_list(&m->hdib);
    return 1;
}

/* Manual eject/insert: the next image in the changer. */
int pc98_swap_disk_b(PC98*m){
    if(m->hdib_count<2) return 0;
    if(!disk_b_insert(m,(m->hdib_cur+1)%m->hdib_count)) return 0;
    fprintf(stderr,"drive B: inserted %s\n",m->hdib_paths[m->hdib_cur]);
    return 1;
}

static int load_hdi_program_file(PC98*m,const char*name,HDIFile*f){
    u8 *buf=NULL; u32 len=0;
    if(!hdi_read_file_all(hdi_owner(m,f),f,&buf,&len)) return 0;
    int ok=pc98_load_program_bytes(m,name,buf,len);
    free(buf);
    if(ok) set_asset_dir(m,name);
    return ok;
}
/* Run COM children synchronously so DOS can keep resident programs. */

static void pc98_setup_com_psp(PC98 *m, u16 psp_seg, u16 top_seg, const char *tail){
    u16 current_mcb = (u16)(psp_seg - 1u);
    u16 system_size = (u16)(current_mcb - PC98_DOS_FIRST_MCB_SEG - 1u);
    u32 system = phys(PC98_DOS_FIRST_MCB_SEG, 0);
    u32 current = phys(current_mcb, 0);

    /* DOS programs inspect this MCB chain before resizing their block. */
    memset(m->mem + system, 0, 16);
    m->mem[system] = 'M';
    m->mem[system + 1] = PC98_DOS_SYSTEM_OWNER & 0xffu;
    m->mem[system + 2] = PC98_DOS_SYSTEM_OWNER >> 8;
    m->mem[system + 3] = system_size & 0xffu;
    m->mem[system + 4] = system_size >> 8;

    memset(m->mem + current, 0, 16);
    m->mem[current] = 'Z';
    m->mem[current + 1] = psp_seg & 0xffu;
    m->mem[current + 2] = psp_seg >> 8;
    u16 current_size = (u16)(top_seg - psp_seg);
    m->mem[current + 3] = current_size & 0xffu;
    m->mem[current + 4] = current_size >> 8;

    u32 p = phys(psp_seg,0);
    if(p + 0x100 >= PC98_MEM_SIZE) return;
    memset(m->mem+p, 0, 0x100);
    m->mem[p+0x00] = 0xCD; m->mem[p+0x01] = 0x20;      /* INT 20h */
    m->mem[p+0x02] = (u8)(top_seg & 0xFF);             /* top of memory */
    m->mem[p+0x03] = (u8)(top_seg >> 8);
    m->mem[p+0x2C] = 0x90; m->mem[p+0x2D] = 0x00;      /* environment */
    size_t n = tail ? strlen(tail) : 0; if(n > 126) n = 126;
    m->mem[p+0x80] = (u8)n;
    if(n) memcpy(m->mem+p+0x81, tail, n);
    m->mem[p+0x81+n] = 0x0D;
}

/* EXEC suspends the caller and loads the child into the largest free block,
   as DOS does:

     0050 [caller][env|PSP child .............][caller's last-fit block] A000
                  ^ child_base = resident_top   ^ child_cap

   The loaders clear memory from resident_top up; the caller's blocks above
   the child are kept across the load and cap the child's heap.  On exit the
   caller resumes after its INT 21h; a TSR's paragraphs stay. */
static u16 dos_child_base(const PC98 *m){
    u16 base = 0, best = 0;
    for(unsigned i = 0; i < m->dos_mem_block_count; i++){
        const PC98DosBlock *b = &m->dos_mem_blocks[i];
        if(!b->used && b->paras > best){
            best = b->paras;
            base = b->seg;
        }
    }
    return base > m->resident_top ? base : m->resident_top;
}

static u16 dos_child_cap(const PC98 *m, u16 base){
    u16 cap = m->dos_mem_top;
    for(unsigned i = 0; i < m->dos_mem_block_count; i++){
        const PC98DosBlock *b = &m->dos_mem_blocks[i];
        if(b->used && b->seg >= base && b->seg < cap){
            cap = b->seg;
        }
    }
    return cap;
}

static void dos_save_parent(PC98 *m, CPUState *cpu, PC98DosParent *p){
    p->regs = cpu->regs;
    p->psp_seg = m->psp_seg;
    p->dos_psp = m->dos_psp;
    p->load_seg = m->load_seg;
    p->dta_seg = m->dta_seg;
    p->dta_off = m->dta_off;
    p->resident_top = m->resident_top;
    memcpy(p->handles, m->dos_handles, sizeof(p->handles));
    p->alloc_next = m->dos_alloc_next;
    p->mem_limit = m->dos_mem_limit;
    p->block_count = m->dos_mem_block_count;
    memcpy(p->blocks, m->dos_mem_blocks, sizeof(p->blocks));
    p->find_index = m->find_index;
    memcpy(p->ivt, m->mem, sizeof(p->ivt));
    snprintf(p->program_path, sizeof(p->program_path), "%s", m->program_path);
}

/* A .COM owns its 64 KiB segment; the heap starts above it.  Its MCB takes
   the block's first paragraph, the PSP the next. */
static int load_com_child(PC98 *m, const char *path, const u8 *buf, u32 len, const char *tail){
    u16 psp = (u16)(m->resident_top + 1);
    if(phys(psp, 0x100) + len >= PC98_MEM_SIZE || len > 0xFF00u){
        return 0;
    }

    pc98_setup_com_psp(m, psp, m->dos_mem_top, tail);
    memcpy(m->mem + phys(psp, 0x100), buf, len);
    m->psp_seg = m->dos_psp = m->load_seg = psp;
    m->dta_seg = psp;
    m->dta_off = 0x80;
    pc98_dos_mem_reset(m, (u16)(psp + PC98_COM_BLOCK_PARAS), m->dos_mem_top);
    set_asset_dir(m, path);

    /* RET from the entry jumps to PSP:0000, INT 20h. */
    setup_com_regs(m);
    m->mem[phys(psp, 0xFFFE)] = 0;
    m->mem[phys(psp, 0xFFFF)] = 0;
    fprintf(stderr, "DOS exec COM %s%s at %04X:0100\n", path, tail, psp);
    return 1;
}

static int dos_exec(PC98 *m, CPUState *cpu, HDIFile *file, const char *path, const char *tail, int is_com){
    if(m->dos_depth >= PC98_DOS_EXEC_DEPTH){
        return 0;
    }

    u8 *buf = NULL;
    u32 len = 0;
    if(!hdi_read_file_all(hdi_owner(m, file), file, &buf, &len)){
        return 0;
    }

    /* The caller resumes with AX=0, CF=0. */
    PC98DosParent *p = &m->dos_parents[m->dos_depth];
    set_ax(cpu, 0);
    set_cf(cpu, 0);
    dos_save_parent(m, cpu, p);
    p->child_base = dos_child_base(m);
    u16 cap = dos_child_cap(m, p->child_base);
    u32 kept_at = (u32)cap << 4, kept_len = ((u32)m->dos_mem_top << 4) - kept_at;
    u8 *kept = malloc(kept_len ? kept_len : 1);
    if(!kept){
        free(buf);
        return 0;
    }
    memcpy(kept, m->mem + kept_at, kept_len);
    m->resident_top = p->child_base;
    m->dos_depth++;

    int ok = 0;
    if(is_com){
        ok = load_com_child(m, path, buf, len, tail);
    } else if(pc98_load_program_bytes(m, path, buf, len)){
        set_asset_dir(m, path);
        setup_psp_tail(m, tail, path);
        ok = 1;
    }
    free(buf);
    memcpy(m->mem + kept_at, kept, kept_len);
    free(kept);
    if(ok && m->dos_mem_block_count && m->dos_mem_blocks[0].seg < cap){
        pc98_dos_mem_reset(m, m->dos_mem_blocks[0].seg, cap);
    }
    if(ok){
        return 1;
    }

    m->dos_depth--;
    m->resident_top = p->resident_top;
    return 0;
}

/* Back to the suspended caller. keep: paragraphs from the child's PSP a TSR
   retains (0: a normal exit frees everything, its vectors included). */
static void dos_resume(PC98 *m, CPUState *cpu, u8 code, u16 keep){
    PC98DosParent *p = &m->dos_parents[--m->dos_depth];
    u16 child_psp = m->psp_seg;
    u16 kept_top = keep ? (u16)(child_psp + keep) : p->child_base;

    /* Vectors into freed memory go back to the caller's. */
    for(unsigned vector = 0; vector < 256u; vector++){
        u32 ivt = vector * 4u;
        u16 seg = (u16)(m->mem[ivt + 2] | ((u16)m->mem[ivt + 3] << 8));
        if(seg >= kept_top && seg < m->dos_mem_top){
            memcpy(m->mem + ivt, p->ivt + ivt, 4);
        }
        m->int_vec_off[vector] = (u16)(m->mem[ivt] | ((u16)m->mem[ivt + 1] << 8));
        m->int_vec_seg[vector] = (u16)(m->mem[ivt + 2] | ((u16)m->mem[ivt + 3] << 8));
    }

    fprintf(stderr, "DOS exit %s code=%u keep=%u -> %s\n", m->program_path, code, keep, p->program_path);
    u64 cycles = cpu->cycle_count;
    cpu->regs = p->regs;
    cpu->cycle_count = cycles;
    cpu->halted = false;
    m->psp_seg = p->psp_seg;
    m->dos_psp = p->dos_psp;
    m->load_seg = p->load_seg;
    m->dta_seg = p->dta_seg;
    m->dta_off = p->dta_off;
    memcpy(m->dos_handles, p->handles, sizeof(m->dos_handles));
    m->dos_alloc_next = p->alloc_next;
    m->dos_mem_limit = p->mem_limit;
    m->dos_mem_block_count = p->block_count;
    memcpy(m->dos_mem_blocks, p->blocks, sizeof(m->dos_mem_blocks));
    m->find_index = p->find_index;
    set_asset_dir(m, p->program_path);
    m->dos_exit_code = (u16)((keep ? DOS_EXIT_TSR : DOS_EXIT_NORMAL) << 8 | code);
    if(!keep){
        m->resident_top = p->resident_top;
        return;
    }

    /* The caller's free heap loses what the TSR now holds. */
    m->resident_top = kept_top;
    for(unsigned i = 0; i < m->dos_mem_block_count; i++){
        PC98DosBlock *b = &m->dos_mem_blocks[i];
        u16 top = (u16)(b->seg + b->paras);
        if(b->used || b->seg >= kept_top || top <= p->child_base){
            continue;
        }
        b->paras = top > kept_top ? (u16)(top - kept_top) : 0;
        b->seg = kept_top;
    }
}

static void read_exec_tail(PC98 *m, CPUState *cpu, char *tail, size_t size){
    tail[0]=0;
    if(size<2u){
        return;
    }

    u32 params=phys(cpu->regs.es,get_bx(cpu));
    u16 tail_off=(u16)(m->mem[params+2] | ((u16)m->mem[params+3]<<8));
    u16 tail_seg=(u16)(m->mem[params+4] | ((u16)m->mem[params+5]<<8));
    u32 tail_addr=phys(tail_seg,tail_off);
    unsigned tail_len=m->mem[tail_addr];
    if(tail_len>=size){
        tail_len=(unsigned)size-1u;
    }
    memcpy(tail,m->mem+tail_addr+1,tail_len);
    tail[tail_len]=0;
}

void pc98_set_cpu_hz(PC98 *m, double hz){
    m->cpu_hz = hz;
    pc98_opna_set_clocks(&m->opna, hz, m->opna.sample_rate);
    pc98_pcm86_set_clocks(&m->pcm86, hz, m->opna.sample_rate);
}

int pc98_load_sf2(PC98 *m, const char *path){
    PC98Midi *midi = pc98_midi_create(path, m->opna.sample_rate);
    if(!midi){
        return 0;
    }

    pc98_midi_destroy(m->midi);
    m->midi = midi;
    return 1;
}

void pc98_set_audio_rate(PC98 *m, unsigned rate){
    pc98_opna_set_clocks(&m->opna, m->cpu_hz, rate);
    pc98_pcm86_set_clocks(&m->pcm86, m->cpu_hz, rate);
    pc98_midi_set_rate(m->midi, rate);
}

/* 86 board line out.  FM and PCM meet in an analog mixer that does not
   clip, so they are summed in 32 bits and clamped once.  One full FM
   carrier is already ~55% of 16-bit scale here (FM_GAIN in fm.cpp);
   the 6 dB of headroom lets two loud FM channels plus PCM through, as in
   Virgin Angel's BGM (unclamped peak ~59000).

     OPNA (FM+SSG+rhythm+ADPCM) --+
                                  +--> >> BOARD_HEADROOM --> clamp16 --> out
     86 PCM ----------------------+                                   */
enum {
    BOARD_MIX_FRAMES = 512,
    BOARD_HEADROOM = 1,     /* right shift: -6 dB */
};

static s16 clamp16(s32 v){
    if(v > INT16_MAX){
        return INT16_MAX;
    }
    if(v < INT16_MIN){
        return INT16_MIN;
    }
    return (s16)v;
}

static void board_render(PC98 *m, s16 *out, unsigned frames){
    s32 mix[BOARD_MIX_FRAMES * 2];
    unsigned ahead = m->opna_ahead_pairs < frames ? m->opna_ahead_pairs : frames;
    unsigned done = 0;

    while(frames){
        unsigned count = frames < BOARD_MIX_FRAMES ? frames : BOARD_MIX_FRAMES;
        memset(mix, 0, count * 2u * sizeof(*mix));

        /* OPNA pairs mixed mid-frame come first, the rest are mixed now. */
        unsigned early = done < ahead ? ahead - done : 0;
        early = early < count ? early : count;
        memcpy(mix, m->opna_ahead + done * 2u, early * 2u * sizeof(*mix));
        pc98_opna_mix(&m->opna, mix + early * 2u, count - early);
        if(pc98_sound_heard(SOUND_SOLO_PCM86)){
            pc98_pcm86_mix(&m->pcm86, mix, count);
        }

        for(unsigned i = 0; i < count * 2u; i++){
            out[i] = clamp16(mix[i] >> BOARD_HEADROOM);
        }

        frames -= count;
        out += count * 2u;
        done += count;
    }
    m->opna_ahead_pairs = 0;
}

void pc98_render_audio(PC98 *m, s16 *out, unsigned frames){
    memset(out, 0, (size_t)frames * 4u);
    m->audio_frame_pairs = frames;
    if(m->sound_enabled){
        board_render(m, out, frames);
    }
    pc98_midi_render(m->midi, out, frames);
}

static HDIFile *config_shell(HDI *h, char *tail, size_t tail_size){
    HDIFile *config=hdi_find(h,"CONFIG.SYS");
    u8 *data=NULL;
    u32 len=0;
    if(!config || !hdi_read_file_all(h,config,&data,&len)){
        return NULL;
    }

    HDIFile *shell=NULL;
    for(u32 pos=0;pos<len;){
        while(pos<len && (data[pos]==' ' || data[pos]=='\t')){
            pos++;
        }
        u32 start=pos;
        while(pos<len && data[pos]!='=' && data[pos]!='\r' && data[pos]!='\n'){
            pos++;
        }
        u32 name_end=pos;                          /* "shell = boot.com" */
        while(name_end>start && (data[name_end-1]==' ' || data[name_end-1]=='\t')){
            name_end--;
        }
        if(pos>=len || data[pos]!='=' || name_end-start!=5 ||
           strncasecmp((const char *)data+start,"shell",5)!=0){
            while(pos<len && data[pos]!='\n'){
                pos++;
            }
            pos++;
            continue;
        }

        pos++;
        while(pos<len && (data[pos]==' ' || data[pos]=='\t')){
            pos++;
        }
        u32 end=pos;
        while(end<len && data[end]!=' ' && data[end]!='\t' &&
              data[end]!='\r' && data[end]!='\n'){
            end++;
        }
        char path[HDI_MAX_PATH];
        u32 size=end-pos;
        if(size>=sizeof(path)){
            size=sizeof(path)-1u;
        }
        memcpy(path,data+pos,size);
        path[size]=0;
        shell=hdi_find(h,path);

        while(end<len && (data[end]==' ' || data[end]=='\t')){
            end++;
        }
        u32 tail_end=end;
        while(tail_end<len && data[tail_end]!='\r' && data[tail_end]!='\n'){
            tail_end++;
        }
        size=tail_end-end;
        if(size+2u>tail_size){
            size=(u32)tail_size-2u;
        }
        if(size){
            tail[0]=' ';
            memcpy(tail+1,data+end,size);
            tail[size+1]=0;
        }
        break;
    }

    free(data);
    return shell;
}

int pc98_boot_hdi(PC98*m){
    if(!m->hdi_mounted)return 0;
    const char *boot = getenv("PC98_HDI_EXEC");
    HDIFile *f = NULL;
    const char *tail = NULL;
    char config_tail[128]={0};
    if(boot && *boot){
        f = hdi_find(&m->hdi, boot);
        tail = getenv("PC98_HDI_TAIL");
    } else {
        f=config_shell(&m->hdi,config_tail,sizeof(config_tail));
        tail=config_tail[0] ? config_tail : NULL;
        if(!f){
            f=hdi_find(&m->hdi,"COMMAND.COM");
            tail=" /P";
        }
    }
    if(!f)return 0;
    m->dos_version=find_dos_version(m,f);
    if(!load_hdi_program_file(m,f->path,f)) return 0;
    if(tail) setup_psp_tail(m, tail, f->path);
    return 1;
}

static u16 find_dos_version(PC98 *m, HDIFile *file){
    static const u8 check[] = { 0xB4, 0x30, 0xCD, 0x21, 0x3D };
    u8 *data=NULL;
    u32 size=0;
    if(!hdi_read_file_all(&m->hdi,file,&data,&size)){
        return PC98_DOS_VERSION_620;
    }

    u16 version=PC98_DOS_VERSION_620;
    for(u32 i=0;i+8u<size;i++){
        if(memcmp(data+i,check,sizeof(check)) || data[i+7]!=0x74){
            continue;
        }
        version=(u16)(data[i+5]|((u16)data[i+6]<<8));
        break;
    }
    free(data);
    return version;
}

int pc98_load_program_bytes(PC98*m,const char*name,const u8*buf,u32 len){
    if(len<2 || !((buf[0]=='M'&&buf[1]=='Z')||
                  (buf[0]=='Z'&&buf[1]=='M'))){
        if(!len || len>PC98_MEM_SIZE-phys(PC98_FIRST_PSP_SEG,0x0100)){
            return 0;
        }

        memset(m->mem,0,PC98_MEM_SIZE);
        install_default_interrupt_stubs(m);
        pc98_egc_reset(m);
        pc98_gdc_init(m);
        pc98_text_reset(&m->text);
        pc98_reapply_gdc_clock(m);
        m->psp_seg=PC98_FIRST_PSP_SEG;
        m->dos_psp=m->psp_seg;
        m->load_seg=m->psp_seg;
        u16 program_end=(u16)(m->psp_seg+((len+0x010Fu)>>4)+1u);
        pc98_dos_mem_reset(m,program_end,m->dos_mem_top);
        setup_psp_tail(m,NULL,name);
        memcpy(m->mem+phys(m->load_seg,0x0100),buf,len);
        setup_com_regs(m);
        snprintf(m->program_path,sizeof(m->program_path),"%s",name);
        fprintf(stderr,"loaded disk COM %s (%u bytes) at %04X:0100\n",
                name,len,m->load_seg);
        return 1;
    }

    /* A DOS child inherits the machine's graphics hardware. */
    int preserve_video_hardware = m->program_path[0] != 0;
    if(len<28)return 0;
    #define BH16(o) ((u16)(buf[(o)] | (buf[(o)+1]<<8)))
    u16 last=BH16(2),pages=BH16(4),reloc_count=BH16(6),hdr_paras=BH16(8),minalloc=BH16(10);
    u16 ss=BH16(14),sp=BH16(16),ip=BH16(20),cs=BH16(22),reltab=BH16(24);
    u32 file_size=(u32)pages*512u; if(last)file_size-=512u-last; if(file_size>len)file_size=len;
    u32 header_size=(u32)hdr_paras*16u; if(file_size<header_size)return 0;
    u32 image_size=file_size-header_size;
    /* Resident drivers and the vectors they own survive a program load, the
       same way they survive a real DOS EXEC. */
    u16 resident_top = m->resident_top > PC98_FIRST_PSP_SEG ? m->resident_top : 0u;
    u32 resident_bytes = (u32)resident_top << 4;
    if(resident_bytes) memset(m->mem+resident_bytes, 0, PC98_MEM_SIZE-resident_bytes);
    else memset(m->mem,0,PC98_MEM_SIZE);
    if(!resident_bytes){
        /* A destructively loaded child must not retain vectors, DOS blocks, or
           handles that point into the previous executable image. */
        memset(m->int_vec_off,0,sizeof(m->int_vec_off));
        memset(m->int_vec_seg,0,sizeof(m->int_vec_seg));
        install_default_interrupt_stubs(m);
    } else {
        retire_program_vectors(m,resident_top);
        /* The IVT itself sits below the residents, but the BIOS entries the
           unused vectors point at do not. */
        install_bios_entries(m);
    }
    pc98_reapply_gdc_clock(m);
    if(!preserve_video_hardware){
        pc98_egc_reset(m);
        pc98_gdc_init(m);
        pc98_text_reset(&m->text);
    } else {
        fprintf(stderr,"DOS EXEC preserved GDC/EGC/page hardware for %s\n",name);
    }
    /* The skipped DOS parent would retire its one-shot CRT request before
       starting the next child. */
    m->gdc_crtv_irq_armed = 0;
    m->gdc_crtv_irq_pending = 0;
    m->pic_irr[0] &= (u8)~PC98_PIC_CRT_IRQ;
    memset(m->dos_handles,0,sizeof(m->dos_handles));
    m->psp_seg = resident_top ? (u16)(resident_top + PC98_ENV_PARAS + 2) : PC98_FIRST_PSP_SEG;
    m->dos_psp=m->psp_seg;
    m->load_seg=(u16)(m->psp_seg+0x10);
    {   /* Keep the DOS heap above both the residents and this image. */
        u32 image_paras = (image_size + 15u) >> 4;
        u32 heap = (u32)m->load_seg + image_paras + (u32)minalloc + 0x40u;
        if(heap < 0x3000u) heap = 0x3000u;
        if(heap > m->dos_mem_top) heap = m->dos_mem_top;
        pc98_dos_mem_reset(m,(u16)heap,m->dos_mem_top);
    }
    m->dta_seg=0; m->dta_off=0x80; m->find_index=-1;
    setup_psp_tail(m, NULL, name);
    u32 base=phys(m->load_seg,0);
    memcpy(m->mem+base,buf+header_size,MIN(image_size,PC98_MEM_SIZE-base));
    for(u16 i=0;i<reloc_count;i++){
        u32 ro=reltab+i*4; if(ro+4>len)break;
        u16 off=(u16)(buf[ro]|(buf[ro+1]<<8)),seg=(u16)(buf[ro+2]|(buf[ro+3]<<8));
        u32 a=phys((u16)(m->load_seg+seg),off);
        u16 v=(u16)(m->mem[a]|(m->mem[(a+1)&0xfffff]<<8)); v=(u16)(v+m->load_seg);
        m->mem[a]=v&255; m->mem[(a+1)&0xfffff]=v>>8;
    }
    i386_reset(&m->cpu);
    CPUState*c=&m->cpu; c->regs.cs=(u16)(m->load_seg+cs); c->regs.ds=c->regs.es=m->psp_seg; c->regs.ss=(u16)(m->load_seg+ss); c->regs.eip=phys(c->regs.cs,ip); c->regs.esp=sp; c->regs.eflags=0x202; c->halted=false;
    fprintf(stderr,"loaded HDI MZ %s image=%u load=%04X cs:ip=%04X:%04X ss:sp=%04X:%04X minalloc=%u\n",name,image_size,m->load_seg,c->regs.cs,ip,c->regs.ss,sp,minalloc);
    return 1;
}
