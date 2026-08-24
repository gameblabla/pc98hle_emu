#include "pc98/cgrom.h"
#include <dlfcn.h>
#include <iconv.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* This is deliberately a runtime FreeType binding.  The emulator does not
   redistribute a host font and can still build on systems without FreeType
   development headers.  If libfreetype or a Japanese font is unavailable,
   deterministic ROM-like placeholder glyphs are returned instead. */
typedef signed long FT_Long;
typedef unsigned long FT_ULong;
typedef signed long FT_Pos;
typedef signed long FT_Fixed;
typedef unsigned int FT_UInt;
typedef int FT_Int;
typedef short FT_Short;
typedef unsigned short FT_UShort;
typedef char FT_String;
typedef int32_t FT_Int32;
typedef uint32_t FT_Glyph_Format;
typedef struct FT_LibraryRec_ *FT_Library;
typedef struct FT_FaceRec_ *FT_Face;
typedef struct FT_GlyphSlotRec_ *FT_GlyphSlot;
typedef struct FT_SizeRec_ *FT_Size;
typedef struct FT_CharMapRec_ *FT_CharMap;
typedef struct FT_Generic_ { void *data; void (*finalizer)(void *); } FT_Generic;
typedef struct FT_BBox_ { FT_Pos xMin, yMin, xMax, yMax; } FT_BBox;
typedef struct FT_Vector_ { FT_Pos x, y; } FT_Vector;
typedef struct FT_Bitmap_Size_ {
    FT_Short height, width;
    FT_Pos size, x_ppem, y_ppem;
} FT_Bitmap_Size;
typedef struct FT_Bitmap_ {
    unsigned int rows, width;
    int pitch;
    unsigned char *buffer;
    unsigned short num_grays;
    unsigned char pixel_mode, palette_mode;
    void *palette;
} FT_Bitmap;
typedef struct FT_Glyph_Metrics_ {
    FT_Pos width, height;
    FT_Pos horiBearingX, horiBearingY, horiAdvance;
    FT_Pos vertBearingX, vertBearingY, vertAdvance;
} FT_Glyph_Metrics;
struct FT_FaceRec_ {
    FT_Long num_faces, face_index, face_flags, style_flags, num_glyphs;
    FT_String *family_name, *style_name;
    FT_Int num_fixed_sizes;
    FT_Bitmap_Size *available_sizes;
    FT_Int num_charmaps;
    FT_CharMap *charmaps;
    FT_Generic generic;
    FT_BBox bbox;
    FT_UShort units_per_EM;
    FT_Short ascender, descender, height;
    FT_Short max_advance_width, max_advance_height;
    FT_Short underline_position, underline_thickness;
    FT_GlyphSlot glyph;
    FT_Size size;
    FT_CharMap charmap;
};
struct FT_GlyphSlotRec_ {
    FT_Library library;
    FT_Face face;
    FT_GlyphSlot next;
    FT_UInt glyph_index;
    FT_Generic generic;
    FT_Glyph_Metrics metrics;
    FT_Fixed linearHoriAdvance, linearVertAdvance;
    FT_Vector advance;
    FT_Glyph_Format format;
    FT_Bitmap bitmap;
    FT_Int bitmap_left, bitmap_top;
};

typedef int (*PFN_FT_Init_FreeType)(FT_Library *);
typedef int (*PFN_FT_New_Face)(FT_Library, const char *, FT_Long, FT_Face *);
typedef int (*PFN_FT_Set_Pixel_Sizes)(FT_Face, FT_UInt, FT_UInt);
typedef int (*PFN_FT_Load_Char)(FT_Face, FT_ULong, FT_Int32);
typedef int (*PFN_FT_Done_Face)(FT_Face);
typedef int (*PFN_FT_Done_FreeType)(FT_Library);

enum {
    FT_LOAD_RENDER = 1 << 2,
    FT_LOAD_MONOCHROME = 1 << 12,
    FT_LOAD_TARGET_MONO = 2 << 16,
    FT_PIXEL_MODE_MONO = 1,
    FT_PIXEL_MODE_GRAY = 2
};

static const char DEFAULT_FONT_PATH[] = "98font.ttf";

static struct {
    int attempted;
    int ready;
    void *so;
    FT_Library library;
    FT_Face face;
    PFN_FT_Init_FreeType init;
    PFN_FT_New_Face new_face;
    PFN_FT_Set_Pixel_Sizes set_pixels;
    PFN_FT_Load_Char load_char;
    PFN_FT_Done_Face done_face;
    PFN_FT_Done_FreeType done_library;
    iconv_t eucjp_to_u32;
    /* Each PC-98 code caches 16 left bytes followed by 16 right bytes. */
    u8 *glyphs;
    u8 *valid;
    u8 *writable;
} cg;

static const u8 ank8[128][8] = {
#include "pc98_font8x8.inc"
};

static void make_placeholder(u16 code, u8 out[32]) {
    memset(out, 0, 32);
    for (unsigned y = 1; y < 15; y++) {
        u16 row = (y == 1 || y == 14) ? 0x7ffeu : 0x4002u;
        if (y >= 4 && y <= 11) {
            unsigned nib = (code >> ((11u - y) * 2u)) & 3u;
            row |= (u16)(0x0180u << (nib * 3u));
        }
        out[y] = (u8)(row >> 8);
        out[16 + y] = (u8)row;
    }
}

static uint32_t jis_to_unicode(u16 code) {
    /* NP2Kai stores the CG code byte order exactly this way before converting
       it to JIS: the A1 byte is the internal high byte and A3 the low byte. */
    u16 jis = (u16)((((code + 0x20u) & 0xffu) << 8) | (code >> 8));
    u8 j1 = (u8)(jis >> 8), j2 = (u8)jis;
    if (j1 < 0x21 || j1 > 0x7e || j2 < 0x21 || j2 > 0x7e) return 0;
    if (cg.eucjp_to_u32 == (iconv_t)-1) return 0;
    char inbuf[2] = {(char)(j1 | 0x80u), (char)(j2 | 0x80u)};
    char outbuf[8] = {0};
    char *in = inbuf, *out = outbuf;
    size_t inleft = sizeof(inbuf), outleft = sizeof(outbuf);
    (void)iconv(cg.eucjp_to_u32, NULL, NULL, NULL, NULL);
    if (iconv(cg.eucjp_to_u32, &in, &inleft, &out, &outleft) == (size_t)-1)
        return 0;
    return (uint32_t)(u8)outbuf[0] |
           ((uint32_t)(u8)outbuf[1] << 8) |
           ((uint32_t)(u8)outbuf[2] << 16) |
           ((uint32_t)(u8)outbuf[3] << 24);
}

static int open_face_path(const char *path) {
    if (!path || !*path) return 0;
    char *end = NULL;
    long face_index = 0;
    const char *idx = getenv("PC98_FONT_FACE_INDEX");
    if (idx && *idx) {
        face_index = strtol(idx, &end, 0);
        if (end == idx) face_index = 0;
    }
    if (cg.new_face(cg.library, path, face_index, &cg.face) != 0) return 0;
    if (cg.set_pixels(cg.face, 0, 16) != 0) {
        cg.done_face(cg.face);
        cg.face = NULL;
        return 0;
    }
    fprintf(stderr, "CGROM: using host font %s (face %ld, %s)\n",
            path, face_index,
            cg.face->family_name ? cg.face->family_name : "unknown");
    return 1;
}

static void cg_init(void) {
    if (cg.attempted) return;
    cg.attempted = 1;
    cg.eucjp_to_u32 = (iconv_t)-1;
    cg.glyphs = (u8 *)calloc(65536u, 32u);
    cg.valid = (u8 *)calloc(65536u, 1u);
    cg.writable = (u8 *)calloc(65536u, 1u);
    if (!cg.glyphs || !cg.valid || !cg.writable) return;

    const char *sonames[] = {"libfreetype.so.6", "libfreetype.so", NULL};
    for (unsigned i = 0; sonames[i] && !cg.so; i++)
        cg.so = dlopen(sonames[i], RTLD_LAZY | RTLD_LOCAL);
    if (!cg.so) return;
#define LOADSYM(field, name) do { \
    *(void **)(&cg.field) = dlsym(cg.so, name); \
    if (!cg.field) return; \
} while (0)
    LOADSYM(init, "FT_Init_FreeType");
    LOADSYM(new_face, "FT_New_Face");
    LOADSYM(set_pixels, "FT_Set_Pixel_Sizes");
    LOADSYM(load_char, "FT_Load_Char");
    LOADSYM(done_face, "FT_Done_Face");
    LOADSYM(done_library, "FT_Done_FreeType");
#undef LOADSYM
    if (cg.init(&cg.library) != 0) return;
    cg.eucjp_to_u32 = iconv_open("UTF-32LE", "EUC-JP");

    const char *requested = getenv("PC98_FONT_PATH");
    if(!requested || !*requested){
        requested = DEFAULT_FONT_PATH;
    }
    if (open_face_path(requested)) { cg.ready = 1; return; }
    static const char *paths[] = {
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/opentype/noto/NotoSerifCJK-Regular.ttc",
        "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/truetype/fonts-japanese-gothic.ttf",
        "/usr/share/fonts/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/noto/NotoSansCJK-DemiLight.ttc",
        NULL
    };
    for (unsigned i = 0; paths[i]; i++) {
        if (open_face_path(paths[i])) { cg.ready = 1; return; }
    }
    fprintf(stderr, "CGROM: no Japanese host font found; using placeholders\n");
}

/* PC-98 ANK codes 80h-9Fh and E0h-E7h are geometric cells rather than
   typographic glyphs, and PC-98 software uses them to fence off parts of the
   screen.  They are generated here instead of being looked up in a host font:
   solid blocks growing from the bottom (80h-87h) or from the left (88h-8Eh),
   a box-drawing set built from the vertical rule at column 4 and the
   horizontal rule at raster 8 (8Fh-9Fh), doubled rules (E0h-E3h) and
   diagonal ramps (E4h-E7h). */
#define ANK_GFX_BLOCK_BOTTOM_FIRST 0x80u
#define ANK_GFX_BLOCK_LEFT_FIRST   0x88u
#define ANK_GFX_LINES_FIRST        0x8Fu
#define ANK_GFX_LINES_LAST         0x9Fu
#define ANK_GFX_DOUBLE_FIRST       0xE0u
#define ANK_GFX_DOUBLE_LAST        0xE7u

static const u8 ank_gfx_lines[ANK_GFX_LINES_LAST - ANK_GFX_LINES_FIRST + 1][16] = {
    {0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0xFF,0x08,0x08,0x08,0x08,0x08,0x08,0x08}, /* 8F cross */
    {0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0xFF,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* 90 up tee */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF,0x08,0x08,0x08,0x08,0x08,0x08,0x08}, /* 91 down tee */
    {0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0xF8,0x08,0x08,0x08,0x08,0x08,0x08,0x08}, /* 92 left tee */
    {0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x0F,0x08,0x08,0x08,0x08,0x08,0x08,0x08}, /* 93 right tee */
    {0xFF,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* 94 top rule */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* 95 mid rule */
    {0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08}, /* 96 rule at col 4 */
    {0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01}, /* 97 rule at col 7 */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x0F,0x08,0x08,0x08,0x08,0x08,0x08,0x08}, /* 98 top-left */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xF8,0x08,0x08,0x08,0x08,0x08,0x08,0x08}, /* 99 top-right */
    {0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x0F,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* 9A bottom-left */
    {0x08,0x08,0x08,0x08,0x08,0x08,0x08,0x08,0xF8,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* 9B bottom-right */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x01,0x02,0x04,0x04,0x08,0x08,0x08,0x08}, /* 9C round TL */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xC0,0x20,0x10,0x10,0x08,0x08,0x08,0x08}, /* 9D round TR */
    {0x08,0x08,0x08,0x08,0x08,0x04,0x04,0x02,0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* 9E round BL */
    {0x08,0x08,0x08,0x08,0x08,0x10,0x10,0x20,0xC0,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* 9F round BR */
};

static const u8 ank_gfx_double[ANK_GFX_DOUBLE_LAST - ANK_GFX_DOUBLE_FIRST + 1][16] = {
    {0x00,0x00,0x00,0x00,0xFF,0x00,0x00,0x00,0x00,0x00,0xFF,0x00,0x00,0x00,0x00,0x00}, /* E0 */
    {0x08,0x08,0x08,0x08,0x0F,0x08,0x08,0x08,0x08,0x08,0x0F,0x08,0x08,0x08,0x08,0x08}, /* E1 */
    {0x08,0x08,0x08,0x08,0xFF,0x08,0x08,0x08,0x08,0x08,0xFF,0x08,0x08,0x08,0x08,0x08}, /* E2 */
    {0x08,0x08,0x08,0x08,0xF8,0x08,0x08,0x08,0x08,0x08,0xF8,0x08,0x08,0x08,0x08,0x08}, /* E3 */
    {0x01,0x01,0x03,0x03,0x07,0x07,0x0F,0x0F,0x1F,0x1F,0x3F,0x3F,0x7F,0x7F,0xFF,0xFF}, /* E4 */
    {0x80,0x80,0xC0,0xC0,0xE0,0xE0,0xF0,0xF0,0xF8,0xF8,0xFC,0xFC,0xFE,0xFE,0xFF,0xFF}, /* E5 */
    {0xFF,0xFF,0x7F,0x7F,0x3F,0x3F,0x1F,0x1F,0x0F,0x0F,0x07,0x07,0x03,0x03,0x01,0x01}, /* E6 */
    {0xFF,0xFF,0xFE,0xFE,0xFC,0xFC,0xF8,0xF8,0xF0,0xF0,0xE0,0xE0,0xC0,0xC0,0x80,0x80}, /* E7 */
};

static int ank_graphic(unsigned ch, u8 out[32]) {
    if (ch >= ANK_GFX_BLOCK_BOTTOM_FIRST && ch < ANK_GFX_BLOCK_LEFT_FIRST) {
        unsigned filled = (ch - ANK_GFX_BLOCK_BOTTOM_FIRST + 1u) * 2u;
        for (unsigned y = 0; y < 16; y++) out[y] = (y >= 16u - filled) ? 0xFFu : 0x00u;
        return 1;
    }
    if (ch >= ANK_GFX_BLOCK_LEFT_FIRST && ch < ANK_GFX_LINES_FIRST) {
        unsigned cols = ch - ANK_GFX_BLOCK_LEFT_FIRST + 1u;
        u8 mask = (u8)(0xFFu << (8u - cols));
        for (unsigned y = 0; y < 16; y++) out[y] = mask;
        return 1;
    }
    if (ch >= ANK_GFX_LINES_FIRST && ch <= ANK_GFX_LINES_LAST) {
        memcpy(out, ank_gfx_lines[ch - ANK_GFX_LINES_FIRST], 16);
        return 1;
    }
    if (ch >= ANK_GFX_DOUBLE_FIRST && ch <= ANK_GFX_DOUBLE_LAST) {
        memcpy(out, ank_gfx_double[ch - ANK_GFX_DOUBLE_FIRST], 16);
        return 1;
    }
    return 0;
}

static void render_code(u16 code, u8 out[32]) {
    memset(out, 0, 32);
    if ((code & 0xff00u) == 0) {
        unsigned ch = code & 0xffu;
        if (ch < 128u) {
            for (unsigned y = 0; y < 16; y++)
                out[y] = ank8[ch][y >> 1];
            return;
        }
        if (ank_graphic(ch, out)) return;
    }
    if (!cg.ready || !cg.face) {
        make_placeholder(code, out);
        return;
    }
    uint32_t cp;
    if (code & 0xff00u) cp = jis_to_unicode(code);
    else if ((code & 0xffu) >= 0xa1u && (code & 0xffu) <= 0xdfu)
        cp = 0xff61u + ((code & 0xffu) - 0xa1u);
    else cp = code & 0xffu;
    if (!cp || cg.load_char(cg.face, cp,
            FT_LOAD_RENDER | FT_LOAD_MONOCHROME | FT_LOAD_TARGET_MONO) != 0) {
        make_placeholder(code, out);
        return;
    }
    FT_GlyphSlot slot = cg.face->glyph;
    FT_Bitmap *bm = &slot->bitmap;
    /* A 16-pixel PC-98 cell uses a baseline near raster 14. */
    int x0 = slot->bitmap_left;
    int y0 = 14 - slot->bitmap_top;
    for (unsigned sy = 0; sy < bm->rows; sy++) {
        int dy = y0 + (int)sy;
        if (dy < 0 || dy >= 16) continue;
        int srcrow = bm->pitch >= 0 ? (int)sy : (int)bm->rows - 1 - (int)sy;
        const u8 *row = bm->buffer + (size_t)srcrow * (size_t)(bm->pitch >= 0 ? bm->pitch : -bm->pitch);
        for (unsigned sx = 0; sx < bm->width; sx++) {
            int dx = x0 + (int)sx;
            if (dx < 0 || dx >= 16) continue;
            int on = 0;
            if (bm->pixel_mode == FT_PIXEL_MODE_MONO)
                on = (row[sx >> 3] & (0x80u >> (sx & 7u))) != 0;
            else if (bm->pixel_mode == FT_PIXEL_MODE_GRAY)
                on = row[sx] >= 128u;
            if (on) out[(dx >= 8 ? 16 : 0) + dy] |= (u8)(0x80u >> (dx & 7));
        }
    }
}

u8 pc98_cgrom_read_byte(u16 code, u8 line, u8 right_half) {
    cg_init();
    if (!cg.glyphs || !cg.valid) return 0;
    if (!cg.valid[code]) {
        render_code(code, cg.glyphs + (size_t)code * 32u);
        cg.valid[code] = 1;
    }
    return cg.glyphs[(size_t)code * 32u + (right_half ? 16u : 0u) + (line & 15u)];
}

void pc98_cgrom_write_byte(u16 code, u8 line, u8 right_half, u8 value) {
    cg_init();
    if (!cg.glyphs || !cg.valid || !cg.writable) return;
    /* NP2Kai permits writes only to the PC-98 gaiji rows 56h/57h. */
    if ((code & 0x007eu) != 0x0056u) return;
    if (!cg.valid[code]) {
        memset(cg.glyphs + (size_t)code * 32u, 0, 32u);
        cg.valid[code] = 1;
    }
    cg.glyphs[(size_t)code * 32u + (right_half ? 16u : 0u) + (line & 15u)] = value;
    cg.writable[code] = 1;
}

void pc98_cgrom_shutdown(void) {
    if (!cg.attempted) return;
    if (cg.face && cg.done_face) cg.done_face(cg.face);
    if (cg.library && cg.done_library) cg.done_library(cg.library);
    if (cg.eucjp_to_u32 != (iconv_t)-1) iconv_close(cg.eucjp_to_u32);
    if (cg.so) dlclose(cg.so);
    free(cg.glyphs); free(cg.valid); free(cg.writable);
    memset(&cg, 0, sizeof(cg));
}
