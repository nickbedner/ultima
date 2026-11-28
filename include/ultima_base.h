#pragma once

#include <stdint.h>

// Signed integers
typedef int8_t i8;
typedef int16_t i16;
typedef int32_t i32;
typedef int64_t i64;

// Unsigned integers
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;

// Real numbers
typedef float r32;
typedef double r64;

// Boolean storage
typedef uint8_t b8;
typedef uint32_t b32;

// Linkage helpers
#define global static
#define internal static
#define persist static

#define TRUE 1
#define FALSE 0
