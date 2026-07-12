/**
 * Win32 Emulator - Common Types
 * C23 compatible types for cross-platform development
 */

#ifndef TYPES_H
#define TYPES_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* Fixed-width integer types */
typedef uint8_t   u8;
typedef uint16_t  u16;
typedef uint32_t  u32;
typedef uint64_t  u64;

typedef int8_t    i8;
typedef int16_t   i16;
typedef int32_t   i32;
typedef int64_t   i64;

/* Also define s* variants for compatibility */
typedef int8_t    s8;
typedef int16_t   s16;
typedef int32_t   s32;
typedef int64_t   s64;

/* Pointer-sized integer types */
typedef uintptr_t uptr;
typedef intptr_t  sptr;

/* Win32 compatible types */
typedef u32 DWORD;
typedef s32 LONG;
typedef u16 WORD;
typedef s16 SHORT;
typedef u8 BYTE;
typedef char CHAR;
typedef void* HANDLE;
typedef void* HWND;
typedef void* HDC;
typedef void* HINSTANCE;
typedef void* HBRUSH;
typedef void* HFONT;
typedef void* HICON;
typedef void* HMENU;
typedef void* HMODULE;
typedef uptr LPARAM;
typedef uptr WPARAM;
typedef uptr LRESULT;
typedef uptr ATOM;

/* Boolean type */
typedef int BOOL;
typedef u8 BOOLEAN;

/* Character types */
typedef char CHAR;
typedef unsigned short WCHAR;

/* String pointers */
typedef CHAR* LPSTR;
typedef const CHAR* LPCSTR;
typedef WCHAR* LPWSTR;
typedef const WCHAR* LPCWSTR;

/* Void pointer */
typedef void* LPVOID;
typedef const void* LPCVOID;

/* Common constants */
#define TRUE  1
#define FALSE 0

#ifndef NULL
#define NULL ((void*)0)
#endif

/* Win32 calling convention (stdcall) */
#ifdef _WIN32
#define STDCALL __stdcall
#else
#define STDCALL
#endif

/* Inline functions */
#define INLINE inline

/* Unused parameter macro */
#define UNUSED(x) (void)(x)

/* Array size macro */
#define ARRAY_SIZE(arr) (sizeof(arr) / sizeof((arr)[0]))

/* Min/Max macros */
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

/* Alignment macros */
#define ALIGN_UP(x, align) (((x) + ((align) - 1)) & ~((align) - 1))
#define ALIGN_DOWN(x, align) ((x) & ~((align) - 1))

/* Byte swapping */
#define SWAP16(x) ((((x) & 0x00FF) << 8) | (((x) & 0xFF00) >> 8))
#define SWAP32(x) ((((x) & 0x000000FF) << 24) | \
                   (((x) & 0x0000FF00) << 8)  | \
                   (((x) & 0x00FF0000) >> 8)  | \
                   (((x) & 0xFF000000) >> 24))

/* Bit manipulation */
#define BIT(n) (1U << (n))
#define BIT_SET(x, n) ((x) |= BIT(n))
#define BIT_CLEAR(x, n) ((x) &= ~BIT(n))
#define BIT_TEST(x, n) (((x) & BIT(n)) != 0)

#endif /* TYPES_H */
