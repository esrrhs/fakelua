/* Pure C99 freestanding declarations (zero preprocessor directives) */

/* ---- stdbool ---- */
typedef _Bool bool;
enum { false = 0, true = 1 };

/* ---- stdint ---- */
typedef signed char int8_t;
typedef short int16_t;
typedef int int32_t;
typedef long long int64_t;
typedef unsigned char uint8_t;
typedef unsigned short uint16_t;
typedef unsigned int uint32_t;
typedef unsigned long long uint64_t;

static const int8_t FL_INT8_MAX = 127;
static const int8_t FL_INT8_MIN = (-128);
static const uint8_t FL_UINT8_MAX = 255;
static const int16_t FL_INT16_MAX = 32767;
static const int16_t FL_INT16_MIN = (-32768);
static const uint16_t FL_UINT16_MAX = 65535;
static const int32_t FL_INT32_MAX = 2147483647;
static const int32_t FL_INT32_MIN = (-2147483647 - 1);
static const uint32_t FL_UINT32_MAX = 4294967295U;
static const int64_t FL_INT64_MAX = 9223372036854775807LL;
static const int64_t FL_INT64_MIN = (-9223372036854775807LL - 1);
static const uint64_t FL_UINT64_MAX = 18446744073709551615ULL;

/* ---- stdlib ---- */
extern void abort(void);
extern void *malloc(size_t);
extern void *calloc(size_t, size_t);
extern void *realloc(void *, size_t);
extern void free(void *);
extern int abs(int);
extern long labs(long);
extern long long llabs(long long);
extern int rand(void);
extern void srand(unsigned);
static const int FL_RAND_MAX = 2147483647;

/* ---- assert ---- */
static inline void FlAssert(int cond) {
    if (!cond) abort();
}

/* ---- math (decls only; symbols bound by host JIT) ---- */
extern double floor(double);
extern double ceil(double);
extern double fabs(double);
extern double fmod(double, double);
extern double pow(double, double);
extern double sqrt(double);
extern double sin(double);
extern double cos(double);
extern double tan(double);
extern double sinh(double);
extern double cosh(double);
extern double tanh(double);
extern double asin(double);
extern double acos(double);
extern double atan(double);
extern double atan2(double, double);
extern double exp(double);
extern double log(double);
extern double log2(double);
extern double log10(double);
extern double modf(double, double *);
extern double ldexp(double, int);
extern double frexp(double, int *);
extern double trunc(double);
extern double round(double);

static inline int isnan(double x) {
    return x != x;
}
static inline int isinf(double x) {
    return !isnan(x) && isnan(x - x);
}
static inline int isfinite(double x) {
    return (x - x) == 0.0;
}

/* ---- string / memory ---- */
extern void *memcpy(void *, const void *, size_t);
extern void *memmove(void *, const void *, size_t);
extern void *memset(void *, int, size_t);
extern int memcmp(const void *, const void *, size_t);
extern void *memchr(const void *, int, size_t);
extern size_t strlen(const char *);
extern int strcmp(const char *, const char *);
extern int strncmp(const char *, const char *, size_t);

/* ---- stdio ---- */
extern int snprintf(char *, size_t, const char *, ...);
extern int sprintf(char *, const char *, ...);

/* ---- time ---- */
typedef int64_t time_t;
typedef long clock_t;
extern time_t time(time_t *);
extern clock_t clock(void);
