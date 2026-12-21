#include "pc98/cgrom.h"
#include <stdio.h>
#include <string.h>

/* The PC-98 character generator must return the ROM's own bitmaps: half-width
   ANK glyphs in an 8x16 cell and JIS kanji in a 16x16 cell, both top aligned
   on the cell. */

#define CELL_H 16

static int failures;

static void check_rows(const char *what, u16 code, const char *const art[CELL_H]){
    for(unsigned line = 0; line < CELL_H; line++){
        for(unsigned x = 0; art[line][x]; x++){
            unsigned right = x >= 8u;
            u8 row = pc98_cgrom_read_byte(code, (u8)line, (u8)right);
            int on = (row >> (7u - (x & 7u))) & 1u;
            if(on == (art[line][x] == '#')) continue;

            printf("FAIL %s: code %04X line %u column %u\n", what, code, line, x);
            failures++;
            return;
        }
    }
}

/* 41h 'A' as the ANK ROM draws it. */
static const char *const ank_A[CELL_H] = {
    "........", "........", "........", "....#...",
    "...#.#..", "..#...#.", ".#.....#", ".#.....#",
    ".#.....#", ".#.....#", ".#######", ".#.....#",
    ".#.....#", ".#.....#", "........", "........",
};

/* JIS rows 29h and 2Ah hold the ANK set as two-byte half-width characters. */
static void check_half_row(u16 code, u16 ank){
    for(unsigned line = 0; line < CELL_H; line++){
        if(pc98_cgrom_read_byte(code, (u8)line, 0) == pc98_cgrom_read_byte(ank, (u8)line, 0) &&
           !pc98_cgrom_read_byte(code, (u8)line, 1)) continue;

        printf("FAIL half-width code %04X is not ANK %02X\n", code, ank);
        failures++;
        return;
    }
}

/* CG code 2204h is JIS 2422h, hiragana A.  A 16x16 kanji cell fills the row
   from raster 0, so a glyph placed on a text baseline would be clipped. */
static const char *const kanji_a[CELL_H] = {
    "................", "......#.........", ".......#....#...", "...#...#.###....",
    "....#####.......", "......#.........", "......#.####....", ".....###.#..##..",
    "....#.#..#....#.", "...#..#..#....#.", "...#...##.....#.", "..#....##.....#.",
    "..#..##......#..", "...##......##...", "........###.....", "................",
};

int main(void){
    check_rows("ANK 'A'", 0x0041, ank_A);
    check_rows("kanji hiragana A", 0x2204, kanji_a);

    /* An ANK cell has no right half. */
    for(unsigned line = 0; line < CELL_H; line++){
        if(!pc98_cgrom_read_byte(0x0041, (u8)line, 1)) continue;

        printf("FAIL ANK 'A': right half is not blank at line %u\n", line);
        failures++;
        break;
    }

    check_half_row(0x4109, 0x41);
    check_half_row(0x7E09, 0x7E);
    check_half_row(0x210A, 0xA1);
    check_half_row(0x5F0A, 0xDF);

    /* Bit 7 of either byte marks the right-hand cell; it is not part of the
       code. */
    check_rows("kanji hiragana A, right cell", 0x2284, kanji_a);
    pc98_cgrom_write_byte(0x2156, 3, 1, 0x5A);
    if(pc98_cgrom_read_byte(0x21D6, 3, 1) != 0x5A){
        printf("FAIL gaiji 2156h: right cell 21D6h reads another glyph\n");
        failures++;
    }

    pc98_cgrom_shutdown();
    if(failures){ printf("font_test: %d failure(s)\n", failures); return 1; }
    printf("font_test: ok\n");
    return 0;
}
