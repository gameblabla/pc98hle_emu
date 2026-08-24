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

    pc98_cgrom_shutdown();
    if(failures){ printf("font_test: %d failure(s)\n", failures); return 1; }
    printf("font_test: ok\n");
    return 0;
}
