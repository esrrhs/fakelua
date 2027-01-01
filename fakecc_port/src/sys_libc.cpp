// FakeCC glibc / POSIX extern declarations (no preprocessor / no #include).
package main;

typedef _Bool bool;
const bool false = 0;
const bool true = 1;
typedef signed char int8_t;
typedef unsigned char uint8_t;
typedef short int16_t;
typedef unsigned short uint16_t;
typedef int int32_t;
typedef unsigned int uint32_t;
typedef long long int64_t;
typedef unsigned long long uint64_t;
typedef unsigned long size_t;
typedef long ssize_t;
typedef unsigned long uintptr_t;
typedef long intptr_t;
typedef long time_t;
typedef long clock_t;
typedef int pid_t;
typedef void FILE;

typedef long fl_jmp_buf[32];

const int FL_RTLD_LAZY = 1;
const int FL_RTLD_NOW = 2;
const int FL_RTLD_GLOBAL = 256;
const int FL_SEEK_SET = 0;
const int FL_SEEK_CUR = 1;
const int FL_SEEK_END = 2;
const int FL_CLOCK_MONOTONIC = 1;

typedef struct fl_timespec {
    long tv_sec;
    long tv_nsec;
} fl_timespec;

// Standard streams (glibc)
extern FILE *stdin;
extern FILE *stdout;
extern FILE *stderr;

// Memory & process
extern void *malloc(size_t size);
extern void *calloc(size_t nmemb, size_t size);
extern void *realloc(void *ptr, size_t size);
extern void free(void *ptr);
extern void exit(int status);
extern void abort(void);
extern char *getenv(const char *name);
extern int system(const char *cmd);

// String & memory ops
extern void *memcpy(void *dst, const void *src, size_t n);
extern void *memmove(void *dst, const void *src, size_t n);
extern void *memset(void *s, int c, size_t n);
extern int memcmp(const void *s1, const void *s2, size_t n);
extern void *memchr(const void *s, int c, size_t n);
extern size_t strlen(const char *s);
extern int strcmp(const char *s1, const char *s2);
extern int strncmp(const char *s1, const char *s2, size_t n);
extern char *strcpy(char *dst, const char *src);
extern char *strchr(const char *s, int c);
extern char *strstr(const char *haystack, const char *needle);
extern double strtod(const char *nptr, char **endptr);
extern long long strtoll(const char *nptr, char **endptr, int base);
extern unsigned long long strtoull(const char *nptr, char **endptr, int base);

// Stdio
extern int printf(const char *fmt, ...);
extern int fprintf(FILE *stream, const char *fmt, ...);
extern int snprintf(char *str, size_t size, const char *fmt, ...);
extern int sprintf(char *str, const char *fmt, ...);
extern int fputs(const char *s, FILE *stream);
extern int fputc(int c, FILE *stream);
extern int fflush(FILE *stream);
extern FILE *fopen(const char *path, const char *mode);
extern size_t fread(void *ptr, size_t size, size_t nmemb, FILE *stream);
extern size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *stream);
extern int fclose(FILE *stream);
extern int fseek(FILE *stream, long offset, int whence);
extern long ftell(FILE *stream);
extern int remove(const char *pathname);

// POSIX / dlfcn / setjmp
extern void *dlopen(const char *filename, int flags);
extern void *dlsym(void *handle, const char *symbol);
extern int dlclose(void *handle);
extern char *dlerror(void);
extern int _setjmp(fl_jmp_buf env);
extern void longjmp(fl_jmp_buf env, int val);
extern int mkstemp(char *tmpl);
extern int close(int fd);
extern ssize_t write(int fd, const void *buf, size_t count);
extern int unlink(const char *pathname);
extern pid_t fork(void);
extern int execvp(const char *file, char *const argv[]);
extern pid_t waitpid(pid_t pid, int *wstatus, int options);
extern void _exit(int status);
extern int clock_gettime(int clk_id, fl_timespec *tp);

// Math
extern double floor(double x);
extern double ceil(double x);
extern double fabs(double x);
extern double fmod(double x, double y);
extern double pow(double x, double y);
extern double sqrt(double x);
extern double sin(double x);
extern double cos(double x);
extern double tan(double x);
extern double asin(double x);
extern double acos(double x);
extern double atan(double x);
extern double atan2(double y, double x);
extern double exp(double x);
extern double log(double x);
extern double log2(double x);
extern double log10(double x);
extern double modf(double x, double *iptr);
extern double ldexp(double x, int exp);
extern double frexp(double x, int *exp);
extern double trunc(double x);
extern double round(double x);
extern int rand(void);
extern void srand(unsigned int seed);
extern time_t time(time_t *tloc);
extern clock_t clock(void);

// Additional POSIX / C99 stdio, time, directory, process declarations for Phase 2 stdlib
typedef struct fl_tm {
    int tm_sec;
    int tm_min;
    int tm_hour;
    int tm_mday;
    int tm_mon;
    int tm_year;
    int tm_wday;
    int tm_yday;
    int tm_isdst;
    long tm_gmtoff;
    const char *tm_zone;
} fl_tm;

extern int rename(const char *oldpath, const char *newpath);
extern FILE *tmpfile(void);
extern char *fgets(char *s, int size, FILE *stream);
extern int fgetc(FILE *stream);
extern int ungetc(int c, FILE *stream);
extern int feof(FILE *stream);
extern int ferror(FILE *stream);
extern void clearerr(FILE *stream);
extern size_t strftime(char *s, size_t max, const char *format, const fl_tm *tm);
extern fl_tm *localtime(const time_t *timep);
extern fl_tm *gmtime(const time_t *timep);
extern time_t mktime(fl_tm *tm);
extern double difftime(time_t time1, time_t time0);
extern int usleep(unsigned int usec);
extern pid_t getpid(void);
extern char *getcwd(char *buf, size_t size);
extern void *opendir(const char *name);
extern void *readdir(void *dirp);
extern int closedir(void *dirp);
typedef struct fl_dirent {
    uint64_t d_ino;
    int64_t d_off;
    uint16_t d_reclen;
    uint8_t d_type;
    char d_name[256];
} fl_dirent;
