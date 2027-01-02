// compress module: lz4, zlib, gzip, zstd via dlopen of system shared libraries
package main;

// --- zlib / gzip via libz.so.1 ---
typedef struct FlZStream {
    const uint8_t *next_in;
    uint32_t avail_in;
    unsigned long total_in;
    uint8_t *next_out;
    uint32_t avail_out;
    unsigned long total_out;
    const char *msg;
    void *state;
    void *zalloc;
    void *zfree;
    void *opaque;
    int data_type;
    unsigned long adler;
    unsigned long reserved;
} FlZStream;

typedef int (*FlDeflateInit2Fn)(FlZStream *, int, int, int, int, int, const char *, int);
typedef int (*FlDeflateFn)(FlZStream *, int);
typedef int (*FlDeflateEndFn)(FlZStream *);
typedef int (*FlInflateInit2Fn)(FlZStream *, int, const char *, int);
typedef int (*FlInflateFn)(FlZStream *, int);
typedef int (*FlInflateEndFn)(FlZStream *);

static void *g_fl_libz = (void *) 0;
static FlDeflateInit2Fn g_fl_deflateInit2 = (FlDeflateInit2Fn) 0;
static FlDeflateFn g_fl_deflate = (FlDeflateFn) 0;
static FlDeflateEndFn g_fl_deflateEnd = (FlDeflateEndFn) 0;
static FlInflateInit2Fn g_fl_inflateInit2 = (FlInflateInit2Fn) 0;
static FlInflateFn g_fl_inflate = (FlInflateFn) 0;
static FlInflateEndFn g_fl_inflateEnd = (FlInflateEndFn) 0;

static void fl_load_libz(FakeluaState *s) {
    if (g_fl_libz) return;
    g_fl_libz = dlopen("libz.so.1", FL_RTLD_LAZY);
    if (!g_fl_libz) g_fl_libz = dlopen("libz.so", FL_RTLD_LAZY);
    if (!g_fl_libz) FakeluaThrowError((State *) s, "compress: libz.so.1 not available");
    g_fl_deflateInit2 = (FlDeflateInit2Fn) dlsym(g_fl_libz, "deflateInit2_");
    g_fl_deflate = (FlDeflateFn) dlsym(g_fl_libz, "deflate");
    g_fl_deflateEnd = (FlDeflateEndFn) dlsym(g_fl_libz, "deflateEnd");
    g_fl_inflateInit2 = (FlInflateInit2Fn) dlsym(g_fl_libz, "inflateInit2_");
    g_fl_inflate = (FlInflateFn) dlsym(g_fl_libz, "inflate");
    g_fl_inflateEnd = (FlInflateEndFn) dlsym(g_fl_libz, "inflateEnd");
}

static CVar fl_zlib_compress_impl(FakeluaState *s, const char *data, int len, int level, int window_bits) {
    fl_load_libz(s);
    FlZStream zs;
    memset(&zs, 0, sizeof(zs));
    if (g_fl_deflateInit2(&zs, level, 8, window_bits, 8, 0, "1.2.11", (int) sizeof(FlZStream)) != 0) {
        FakeluaThrowError((State *) s, "compress: deflateInit2 failed");
    }
    zs.next_in = (const uint8_t *) data;
    zs.avail_in = (uint32_t) len;
    StrBuf out;
    out.init_cap((size_t) len + 64);
    uint8_t chunk[16384];
    while (true) {
        zs.next_out = chunk;
        zs.avail_out = sizeof(chunk);
        int rc = g_fl_deflate(&zs, 4); // Z_FINISH
        size_t have = sizeof(chunk) - zs.avail_out;
        if (have > 0) out.append_n((const char *) chunk, have);
        if (rc == 1) break; // Z_STREAM_END
        if (rc != 0 && rc != -5) {
            g_fl_deflateEnd(&zs);
            out.destroy();
            FakeluaThrowError((State *) s, "compress: deflate failed");
        }
    }
    g_fl_deflateEnd(&zs);
    CVar res = flcc_string(s, out.data, (int) out.len);
    out.destroy();
    return res;
}

static CVar fl_zlib_decompress_impl(FakeluaState *s, const char *data, int len, int window_bits) {
    if (len == 0) return flcc_string(s, "", 0);
    fl_load_libz(s);
    FlZStream zs;
    memset(&zs, 0, sizeof(zs));
    if (g_fl_inflateInit2(&zs, window_bits, "1.2.11", (int) sizeof(FlZStream)) != 0) {
        FakeluaThrowError((State *) s, "compress: inflateInit2 failed");
    }
    zs.next_in = (const uint8_t *) data;
    zs.avail_in = (uint32_t) len;
    StrBuf out;
    out.init_cap((size_t) len * 2 + 64);
    uint8_t chunk[16384];
    while (true) {
        zs.next_out = chunk;
        zs.avail_out = sizeof(chunk);
        int rc = g_fl_inflate(&zs, 0);
        size_t have = sizeof(chunk) - zs.avail_out;
        if (have > 0) out.append_n((const char *) chunk, have);
        if (rc == 1) break;
        if (rc != 0) {
            g_fl_inflateEnd(&zs);
            out.destroy();
            FakeluaThrowError((State *) s, "compress: inflate failed");
        }
    }
    g_fl_inflateEnd(&zs);
    CVar res = flcc_string(s, out.data, (int) out.len);
    out.destroy();
    return res;
}

static CVar fl_cmp_zlib_compress(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0; const char *d = fl_check_str_arg(s, args, 0, "compress.zlib_compress", &len);
    int lvl = flcc_argc(args) >= 2 && flcc_arg(args, 1).type_ != VAR_NIL ? (int) flcc_as_int(flcc_arg(args, 1)) : -1;
    return fl_zlib_compress_impl(s, d, len, lvl, 15);
}
static CVar fl_cmp_zlib_decompress(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0; const char *d = fl_check_str_arg(s, args, 0, "compress.zlib_decompress", &len);
    return fl_zlib_decompress_impl(s, d, len, 15);
}
static CVar fl_cmp_gzip_compress(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0; const char *d = fl_check_str_arg(s, args, 0, "compress.gzip_compress", &len);
    int lvl = flcc_argc(args) >= 2 && flcc_arg(args, 1).type_ != VAR_NIL ? (int) flcc_as_int(flcc_arg(args, 1)) : -1;
    return fl_zlib_compress_impl(s, d, len, lvl, 15 + 16);
}
static CVar fl_cmp_gzip_decompress(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0; const char *d = fl_check_str_arg(s, args, 0, "compress.gzip_decompress", &len);
    return fl_zlib_decompress_impl(s, d, len, 15 + 32);
}

// --- LZ4 Frame via liblz4.so.1 ---
typedef size_t (*FlLz4fBoundFn)(size_t, const void *);
typedef size_t (*FlLz4fCompFn)(void *, size_t, const void *, size_t, const void *);
typedef size_t (*FlLz4fCreateDctxFn)(void **, unsigned int);
typedef size_t (*FlLz4fFreeDctxFn)(void *);
typedef size_t (*FlLz4fDecompFn)(void *, void *, size_t *, const void *, size_t *, const void *);
typedef unsigned int (*FlLz4fIsErrFn)(size_t);

static void *g_fl_liblz4 = (void *) 0;
static FlLz4fBoundFn g_fl_lz4f_bound = (FlLz4fBoundFn) 0;
static FlLz4fCompFn g_fl_lz4f_comp = (FlLz4fCompFn) 0;
static FlLz4fCreateDctxFn g_fl_lz4f_create = (FlLz4fCreateDctxFn) 0;
static FlLz4fFreeDctxFn g_fl_lz4f_free = (FlLz4fFreeDctxFn) 0;
static FlLz4fDecompFn g_fl_lz4f_decomp = (FlLz4fDecompFn) 0;
static FlLz4fIsErrFn g_fl_lz4f_iserr = (FlLz4fIsErrFn) 0;

static void fl_load_liblz4(FakeluaState *s) {
    if (g_fl_liblz4) return;
    g_fl_liblz4 = dlopen("liblz4.so.1", FL_RTLD_LAZY);
    if (!g_fl_liblz4) g_fl_liblz4 = dlopen("liblz4.so", FL_RTLD_LAZY);
    if (!g_fl_liblz4) FakeluaThrowError((State *) s, "compress: liblz4.so.1 not available");
    g_fl_lz4f_bound = (FlLz4fBoundFn) dlsym(g_fl_liblz4, "LZ4F_compressFrameBound");
    g_fl_lz4f_comp = (FlLz4fCompFn) dlsym(g_fl_liblz4, "LZ4F_compressFrame");
    g_fl_lz4f_create = (FlLz4fCreateDctxFn) dlsym(g_fl_liblz4, "LZ4F_createDecompressionContext");
    g_fl_lz4f_free = (FlLz4fFreeDctxFn) dlsym(g_fl_liblz4, "LZ4F_freeDecompressionContext");
    g_fl_lz4f_decomp = (FlLz4fDecompFn) dlsym(g_fl_liblz4, "LZ4F_decompress");
    g_fl_lz4f_iserr = (FlLz4fIsErrFn) dlsym(g_fl_liblz4, "LZ4F_isError");
}

static CVar fl_cmp_lz4_compress(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0; const char *d = fl_check_str_arg(s, args, 0, "compress.lz4_compress", &len);
    fl_load_liblz4(s);
    size_t bound = g_fl_lz4f_bound((size_t) len, (const void *) 0);
    if (g_fl_lz4f_iserr(bound)) FakeluaThrowError((State *) s, "compress.lz4_compress: bound error");
    char *buf = (char *) malloc(bound + 1);
    size_t written = g_fl_lz4f_comp(buf, bound, d, (size_t) len, (const void *) 0);
    if (g_fl_lz4f_iserr(written)) { free(buf); FakeluaThrowError((State *) s, "compress.lz4_compress: failed"); }
    CVar res = flcc_string(s, buf, (int) written);
    free(buf);
    return res;
}

static CVar fl_cmp_lz4_decompress(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0; const char *d = fl_check_str_arg(s, args, 0, "compress.lz4_decompress", &len);
    if (len == 0) return flcc_string(s, "", 0);
    fl_load_liblz4(s);
    void *dctx = (void *) 0;
    if (g_fl_lz4f_iserr(g_fl_lz4f_create(&dctx, 100u)) || !dctx) {
        FakeluaThrowError((State *) s, "compress.lz4_decompress: context failed");
    }
    StrBuf out;
    out.init_cap((size_t) len * 2 + 64);
    const char *src = d;
    size_t rem = (size_t) len;
    char chunk[16384];
    while (rem > 0) {
        size_t src_sz = rem;
        size_t dst_sz = sizeof(chunk);
        size_t ret = g_fl_lz4f_decomp(dctx, chunk, &dst_sz, src, &src_sz, (const void *) 0);
        if (g_fl_lz4f_iserr(ret)) {
            g_fl_lz4f_free(dctx);
            out.destroy();
            FakeluaThrowError((State *) s, "compress.lz4_decompress: failed");
        }
        if (dst_sz > 0) out.append_n(chunk, dst_sz);
        src += src_sz;
        rem -= src_sz;
        if (ret == 0) break;
    }
    g_fl_lz4f_free(dctx);
    CVar res = flcc_string(s, out.data, (int) out.len);
    out.destroy();
    return res;
}

// --- ZSTD via libzstd.so.1 ---
typedef size_t (*FlZstdBoundFn)(size_t);
typedef size_t (*FlZstdCompFn)(void *, size_t, const void *, size_t, int);
typedef unsigned long long (*FlZstdContentSizeFn)(const void *, size_t);
typedef size_t (*FlZstdDecompFn)(void *, size_t, const void *, size_t);
typedef unsigned int (*FlZstdIsErrFn)(size_t);

static void *g_fl_libzstd = (void *) 0;
static FlZstdBoundFn g_fl_zstd_bound = (FlZstdBoundFn) 0;
static FlZstdCompFn g_fl_zstd_comp = (FlZstdCompFn) 0;
static FlZstdContentSizeFn g_fl_zstd_csz = (FlZstdContentSizeFn) 0;
static FlZstdDecompFn g_fl_zstd_decomp = (FlZstdDecompFn) 0;
static FlZstdIsErrFn g_fl_zstd_iserr = (FlZstdIsErrFn) 0;

static void fl_load_libzstd(FakeluaState *s) {
    if (g_fl_libzstd) return;
    g_fl_libzstd = dlopen("libzstd.so.1", FL_RTLD_LAZY);
    if (!g_fl_libzstd) g_fl_libzstd = dlopen("libzstd.so", FL_RTLD_LAZY);
    if (!g_fl_libzstd) FakeluaThrowError((State *) s, "compress: libzstd.so.1 not available");
    g_fl_zstd_bound = (FlZstdBoundFn) dlsym(g_fl_libzstd, "ZSTD_compressBound");
    g_fl_zstd_comp = (FlZstdCompFn) dlsym(g_fl_libzstd, "ZSTD_compress");
    g_fl_zstd_csz = (FlZstdContentSizeFn) dlsym(g_fl_libzstd, "ZSTD_getFrameContentSize");
    g_fl_zstd_decomp = (FlZstdDecompFn) dlsym(g_fl_libzstd, "ZSTD_decompress");
    g_fl_zstd_iserr = (FlZstdIsErrFn) dlsym(g_fl_libzstd, "ZSTD_isError");
}

static CVar fl_cmp_zstd_compress(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0; const char *d = fl_check_str_arg(s, args, 0, "compress.zstd_compress", &len);
    int lvl = flcc_argc(args) >= 2 && flcc_arg(args, 1).type_ != VAR_NIL ? (int) flcc_as_int(flcc_arg(args, 1)) : 3;
    fl_load_libzstd(s);
    size_t bound = g_fl_zstd_bound((size_t) len);
    char *buf = (char *) malloc(bound + 1);
    size_t written = g_fl_zstd_comp(buf, bound, d, (size_t) len, lvl);
    if (g_fl_zstd_iserr(written)) { free(buf); FakeluaThrowError((State *) s, "compress.zstd_compress: failed"); }
    CVar res = flcc_string(s, buf, (int) written);
    free(buf);
    return res;
}

static CVar fl_cmp_zstd_decompress(VarClosure *cl, CVar args) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int len = 0; const char *d = fl_check_str_arg(s, args, 0, "compress.zstd_decompress", &len);
    if (len == 0) return flcc_string(s, "", 0);
    fl_load_libzstd(s);
    unsigned long long csz = g_fl_zstd_csz(d, (size_t) len);
    if (csz == 18446744073709551614ULL || csz == 18446744073709551615ULL || csz > 64ULL * 1024 * 1024) {
        FakeluaThrowError((State *) s, "compress.zstd_decompress: invalid frame content size");
    }
    char *buf = (char *) malloc((size_t) csz + 1);
    size_t written = g_fl_zstd_decomp(buf, (size_t) csz, d, (size_t) len);
    if (g_fl_zstd_iserr(written)) { free(buf); FakeluaThrowError((State *) s, "compress.zstd_decompress: failed"); }
    CVar res = flcc_string(s, buf, (int) written);
    free(buf);
    return res;
}

void fl_register_lib_compress(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "lz4_compress", fl_cmp_lz4_compress);
    fl_table_set_fn(s, t, "lz4_decompress", fl_cmp_lz4_decompress);
    fl_table_set_fn(s, t, "zlib_compress", fl_cmp_zlib_compress);
    fl_table_set_fn(s, t, "zlib_decompress", fl_cmp_zlib_decompress);
    fl_table_set_fn(s, t, "gzip_compress", fl_cmp_gzip_compress);
    fl_table_set_fn(s, t, "gzip_decompress", fl_cmp_gzip_decompress);
    fl_table_set_fn(s, t, "zstd_compress", fl_cmp_zstd_compress);
    fl_table_set_fn(s, t, "zstd_decompress", fl_cmp_zstd_decompress);
    flcc_set_global(s, "compress", t);
}
