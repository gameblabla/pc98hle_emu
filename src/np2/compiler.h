#ifndef NP2_COMPILER_H
#define NP2_COMPILER_H

#include <stdint.h>
#include <string.h>

typedef int8_t SINT8;
typedef int16_t SINT16;
typedef int32_t SINT32;
typedef int64_t SINT64;
typedef uint8_t UINT8;
typedef uint16_t UINT16;
typedef uint32_t UINT32;
typedef unsigned int UINT;
typedef uint8_t REG8;

#define TRUE 1
#define FALSE 0
#define TRACEOUT(args) ((void)0)
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define LOADINTELWORD(p) ((UINT16)((p)[0] | ((UINT16)(p)[1] << 8)))
#define STOREINTELWORD(p, v) do { \
    (p)[0] = (UINT8)(v); \
    (p)[1] = (UINT8)((v) >> 8); \
} while(0)

#endif
