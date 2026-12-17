// SPDX-License-Identifier: MIT
// Freestanding C declarations for TCC JIT with -nostdinc.
// Only used when the generated translation unit is compiled by TinyCC
// (__TINYC__ is predefined). GCC JIT / AOT keep using system headers.
#pragma once

namespace fakelua {

// Keep in sync with the subset of libc/libm/assert/stdarg actually referenced by
// c_runtime_cov.h and c_gen.cpp. Types mirror TinyCC's own include/*.h where it
// matters for ABI (especially va_list on x86_64 SysV).
inline constexpr const char *kTccFreestandingHeader = R"FLFS(
/* ---- stddef ---- */
typedef __SIZE_TYPE__ size_t;
typedef __PTRDIFF_TYPE__ ptrdiff_t;
#ifndef NULL
#define NULL ((void *)0)
#endif

/* ---- stdbool ---- */
#ifndef __bool_true_false_are_defined
#define __bool_true_false_are_defined 1
typedef _Bool bool;
#define true 1
#define false 0
#endif

/* ---- stdint ---- */
typedef signed char int8_t;
typedef short int16_t;
typedef int int32_t;
typedef long long int64_t;
typedef unsigned char uint8_t;
typedef unsigned short uint16_t;
typedef unsigned int uint32_t;
typedef unsigned long long uint64_t;
#ifdef __INTPTR_TYPE__
typedef __INTPTR_TYPE__ intptr_t;
typedef __UINTPTR_TYPE__ uintptr_t;
#else
typedef long long intptr_t;
typedef unsigned long long uintptr_t;
#endif
#ifndef INT64_MAX
#define INT8_MAX 127
#define INT8_MIN (-128)
#define UINT8_MAX 255
#define INT16_MAX 32767
#define INT16_MIN (-32768)
#define UINT16_MAX 65535
#define INT32_MAX 2147483647
#define INT32_MIN (-2147483647-1)
#define UINT32_MAX 4294967295U
#define INT64_MAX 9223372036854775807LL
#define INT64_MIN (-INT64_MAX-1)
#define UINT64_MAX 18446744073709551615ULL
#endif

/* ---- stdarg (TinyCC builtins from tccdefs; __va_arg provided by host) ---- */
typedef __builtin_va_list va_list;
#define va_start __builtin_va_start
#define va_arg __builtin_va_arg
#define va_copy __builtin_va_copy
#define va_end __builtin_va_end

/* ---- assert ---- */
#define assert(cond) ((void)((cond) ? 0 : (abort(), 0)))

/* ---- math (decls only; symbols bound via tcc_add_symbol) ---- */
#ifndef HUGE_VAL
#define HUGE_VAL (1.0 / 0.0)
#endif
#ifndef INFINITY
#define INFINITY ((float)(1.0 / 0.0))
#endif
#ifndef NAN
#define NAN ((float)(0.0 / 0.0))
#endif
double floor(double);
double ceil(double);
double fabs(double);
double fmod(double, double);
double pow(double, double);
double sqrt(double);
double sin(double);
double cos(double);
double tan(double);
double sinh(double);
double cosh(double);
double tanh(double);
double asin(double);
double acos(double);
double atan(double);
double atan2(double, double);
double exp(double);
double log(double);
double log2(double);
double log10(double);
double modf(double, double *);
double ldexp(double, int);
double frexp(double, int *);
double trunc(double);
double round(double);
/* TCC does not implement these as real builtins in -nostdlib mode. */
#ifndef isnan
#define isnan(x) ((x) != (x))
#endif
#ifndef isinf
#define isinf(x) (!isnan(x) && isnan((x) - (x)))
#endif
#ifndef isfinite
#define isfinite(x) (((x) - (x)) == 0)
#endif

/* ---- string / memory ---- */
void *memcpy(void *, const void *, size_t);
void *memmove(void *, const void *, size_t);
void *memset(void *, int, size_t);
int memcmp(const void *, const void *, size_t);
void *memchr(const void *, int, size_t);
size_t strlen(const char *);
int strcmp(const char *, const char *);
int strncmp(const char *, const char *, size_t);

/* ---- stdio ---- */
int snprintf(char *, size_t, const char *, ...);
int sprintf(char *, const char *, ...);

/* ---- stdlib ---- */
void abort(void);
void *malloc(size_t);
void *calloc(size_t, size_t);
void *realloc(void *, size_t);
void free(void *);
int abs(int);
long labs(long);
long long llabs(long long);
int rand(void);
void srand(unsigned);
#ifndef RAND_MAX
#define RAND_MAX 2147483647
#endif

/* ---- time ---- */
typedef long time_t;
typedef long clock_t;
time_t time(time_t *);
clock_t clock(void);
)FLFS";

}// namespace fakelua
