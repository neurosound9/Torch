/* Written for Torch: only what the encoder needs, the same for every compiler. */
#pragma once
#define STDC_HEADERS 1
#define HAVE_ERRNO_H 1
#define HAVE_FCNTL_H 1
#define HAVE_LIMITS_H 1
#define HAVE_STDINT_H 1
#define HAVE_STRING_H 1
#define HAVE_STRCHR 1
#define HAVE_MEMCPY 1
#define PACKAGE "lame"
#define PROTOTYPES 1
#define USE_FAST_LOG 1
#include <stdint.h>
#include <limits.h>
typedef double ieee754_float64_t;
typedef float ieee754_float32_t;
