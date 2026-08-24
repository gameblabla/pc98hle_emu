#include "pc98/pc98.h"

#include <stdio.h>
#include <stdlib.h>

enum {
    GDC_PARAM_PORT = 0xA0,
    GDC_COMMAND_PORT = 0xA2,
    GDC_PRAM_LOAD_12 = 0x7C,
    GDC_PRAM_START = 12,
    GDC_PRAM_COUNT = 4,
};

static int test_pram_upper_half(void){
    static const u8 expected[GDC_PRAM_COUNT] = {
        0x34, 0x12, 0x80, 0x0C,
    };
    PC98 *m = malloc(sizeof(*m));
    if(!m){
        return 1;
    }
    if(!pc98_init(m, 1)){
        free(m);
        return 1;
    }

    pc98_port_write(GDC_COMMAND_PORT, GDC_PRAM_LOAD_12, 1);
    for(unsigned i = 0; i < GDC_PRAM_COUNT; i++){
        pc98_port_write(GDC_PARAM_PORT, expected[i], 1);
    }

    int failed = 0;
    for(unsigned i = 0; i < GDC_PRAM_COUNT; i++){
        unsigned index = GDC_PRAM_START + i;
        unsigned pattern_index = index - 8u;
        if(m->gdc_param_ram[index] == expected[i] &&
           m->gdc_tx[pattern_index] == expected[i]){
            continue;
        }

        fprintf(stderr, "PRAM/pattern[%u]: expected %02x, got %02x/%02x\n",
                index, expected[i], m->gdc_param_ram[index],
                m->gdc_tx[pattern_index]);
        failed = 1;
    }

    pc98_destroy(m);
    free(m);
    return failed;
}

int main(void){
    return test_pram_upper_half();
}
