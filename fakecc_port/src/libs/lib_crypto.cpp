// crypto module: digests, ciphers, hex, base64, uuid, crc32, xxhash, rc4
// Uses libcrypto.so.3 via dlopen for OpenSSL EVP digests & ciphers!
package main;

typedef uintptr_t (*FlEvpMdCtxNewFn)(void);
typedef void (*FlEvpMdCtxFreeFn)(void *);
typedef uintptr_t (*FlEvpGetDigestFn)(const char *);
typedef int (*FlEvpDigestInitFn)(void *, void *, void *);
typedef int (*FlEvpDigestUpdateFn)(void *, const void *, size_t);
typedef int (*FlEvpDigestFinalFn)(void *, uint8_t *, unsigned int *);

typedef uintptr_t (*FlEvpCipherCtxNewFn)(void);
typedef void (*FlEvpCipherCtxFreeFn)(void *);
typedef uintptr_t (*FlEvpGetCipherFn)(const char *);
typedef int (*FlEvpCipherInitFn)(void *, void *, void *, const uint8_t *, const uint8_t *, int);
typedef int (*FlEvpCipherUpdateFn)(void *, uint8_t *, int *, const uint8_t *, int);
typedef int (*FlEvpCipherFinalFn)(void *, uint8_t *, int *);
typedef uintptr_t (*FlOsslProvLoadFn)(void *, const char *);

static void *g_fl_libcrypto = (void *) 0;
static FlEvpMdCtxNewFn g_evp_md_new = (FlEvpMdCtxNewFn) 0;
static FlEvpMdCtxFreeFn g_evp_md_free = (FlEvpMdCtxFreeFn) 0;
static FlEvpGetDigestFn g_evp_get_md = (FlEvpGetDigestFn) 0;
static FlEvpDigestInitFn g_evp_md_init = (FlEvpDigestInitFn) 0;
static FlEvpDigestUpdateFn g_evp_md_upd = (FlEvpDigestUpdateFn) 0;
static FlEvpDigestFinalFn g_evp_md_fin = (FlEvpDigestFinalFn) 0;
static FlEvpCipherCtxNewFn g_evp_c_new = (FlEvpCipherCtxNewFn) 0;
static FlEvpCipherCtxFreeFn g_evp_c_free = (FlEvpCipherCtxFreeFn) 0;
static FlEvpGetCipherFn g_evp_get_c = (FlEvpGetCipherFn) 0;
static FlEvpCipherInitFn g_evp_c_init = (FlEvpCipherInitFn) 0;
static FlEvpCipherUpdateFn g_evp_c_upd = (FlEvpCipherUpdateFn) 0;
static FlEvpCipherFinalFn g_evp_c_fin = (FlEvpCipherFinalFn) 0;
static FlOsslProvLoadFn g_ossl_prov_load = (FlOsslProvLoadFn) 0;

static void fl_load_libcrypto(FakeluaState *s) {
    if (g_fl_libcrypto) return;
    g_fl_libcrypto = dlopen("libcrypto.so.3", FL_RTLD_LAZY);
    if (!g_fl_libcrypto) g_fl_libcrypto = dlopen("libcrypto.so", FL_RTLD_LAZY);
    if (!g_fl_libcrypto) FakeluaThrowError((State *) s, "crypto: libcrypto.so.3 not available");
    g_evp_md_new = (FlEvpMdCtxNewFn) dlsym(g_fl_libcrypto, "EVP_MD_CTX_new");
    g_evp_md_free = (FlEvpMdCtxFreeFn) dlsym(g_fl_libcrypto, "EVP_MD_CTX_free");
    g_evp_get_md = (FlEvpGetDigestFn) dlsym(g_fl_libcrypto, "EVP_get_digestbyname");
    g_evp_md_init = (FlEvpDigestInitFn) dlsym(g_fl_libcrypto, "EVP_DigestInit_ex");
    g_evp_md_upd = (FlEvpDigestUpdateFn) dlsym(g_fl_libcrypto, "EVP_DigestUpdate");
    g_evp_md_fin = (FlEvpDigestFinalFn) dlsym(g_fl_libcrypto, "EVP_DigestFinal_ex");
    g_evp_c_new = (FlEvpCipherCtxNewFn) dlsym(g_fl_libcrypto, "EVP_CIPHER_CTX_new");
    g_evp_c_free = (FlEvpCipherCtxFreeFn) dlsym(g_fl_libcrypto, "EVP_CIPHER_CTX_free");
    g_evp_get_c = (FlEvpGetCipherFn) dlsym(g_fl_libcrypto, "EVP_get_cipherbyname");
    g_evp_c_init = (FlEvpCipherInitFn) dlsym(g_fl_libcrypto, "EVP_CipherInit_ex");
    g_evp_c_upd = (FlEvpCipherUpdateFn) dlsym(g_fl_libcrypto, "EVP_CipherUpdate");
    g_evp_c_fin = (FlEvpCipherFinalFn) dlsym(g_fl_libcrypto, "EVP_CipherFinal_ex");
    g_ossl_prov_load = (FlOsslProvLoadFn) dlsym(g_fl_libcrypto, "OSSL_PROVIDER_load");
    if (g_ossl_prov_load) {
        g_ossl_prov_load((void *) 0, "default");
        g_ossl_prov_load((void *) 0, "legacy");
    }
}

static CVar fl_hex_encode_bytes(FakeluaState *s, const uint8_t *data, int len) {
    const char *hex = "0123456789abcdef";
    char *out = (char *) malloc((size_t) len * 2 + 1);
    for (int i = 0; i < len; ++i) {
        out[i * 2] = hex[data[i] >> 4];
        out[i * 2 + 1] = hex[data[i] & 0xF];
    }
    out[len * 2] = 0;
    CVar res = flcc_string(s, out, len * 2);
    free(out);
    return res;
}

static CVar fl_crypto_evp_digest(FakeluaState *s, const char *alg, const char *data, int len, bool raw) {
    fl_load_libcrypto(s);
    void *md = (void *) g_evp_get_md(alg);
    if (!md) FakeluaThrowError((State *) s, "crypto: unknown digest algorithm");
    void *ctx = (void *) g_evp_md_new();
    uint8_t out[128];
    unsigned int out_len = 0;
    g_evp_md_init(ctx, md, (void *) 0);
    if (len > 0) g_evp_md_upd(ctx, data, (size_t) len);
    g_evp_md_fin(ctx, out, &out_len);
    g_evp_md_free(ctx);
    if (raw) return flcc_string(s, (const char *) out, (int) out_len);
    return fl_hex_encode_bytes(s, out, (int) out_len);
}

static CVar fl_crypto_evp_cipher(FakeluaState *s, const char *alg, const char *data, int len, const char *key, const char *iv, int enc) {
    fl_load_libcrypto(s);
    void *cipher = (void *) g_evp_get_c(alg);
    if (!cipher) FakeluaThrowError((State *) s, "crypto: unknown cipher algorithm");
    void *ctx = (void *) g_evp_c_new();
    if (!g_evp_c_init(ctx, cipher, (void *) 0, (const uint8_t *) key, (const uint8_t *) iv, enc)) {
        g_evp_c_free(ctx);
        FakeluaThrowError((State *) s, "crypto: cipher init failed");
    }
    uint8_t *out = (uint8_t *) malloc((size_t) len + 64);
    int l1 = 0;
    int l2 = 0;
    if (!g_evp_c_upd(ctx, out, &l1, (const uint8_t *) data, len) || !g_evp_c_fin(ctx, out + l1, &l2)) {
        g_evp_c_free(ctx);
        free(out);
        FakeluaThrowError((State *) s, "crypto: cipher operation failed");
    }
    g_evp_c_free(ctx);
    CVar res = flcc_string(s, (const char *) out, l1 + l2);
    free(out);
    return res;
}

static const char *fl_aes_alg_name(int klen, const char *mode) {
    if (klen == 16) {
        if (strcmp(mode, "ecb") == 0) return "aes-128-ecb";
        if (strcmp(mode, "cbc") == 0) return "aes-128-cbc";
        return "aes-128-ctr";
    }
    if (klen == 24) {
        if (strcmp(mode, "ecb") == 0) return "aes-192-ecb";
        if (strcmp(mode, "cbc") == 0) return "aes-192-cbc";
        return "aes-192-ctr";
    }
    if (strcmp(mode, "ecb") == 0) return "aes-256-ecb";
    if (strcmp(mode, "cbc") == 0) return "aes-256-cbc";
    return "aes-256-ctr";
}

static CVar fl_crypto_md5(VarClosure *cl, CVar args) {
    (void) cl; int l = 0; const char *d = fl_check_str_arg(g_active_state, args, 0, "crypto.md5", &l);
    return fl_crypto_evp_digest(g_active_state, "md5", d, l, false);
}
static CVar fl_crypto_sha1(VarClosure *cl, CVar args) {
    (void) cl; int l = 0; const char *d = fl_check_str_arg(g_active_state, args, 0, "crypto.sha1", &l);
    return fl_crypto_evp_digest(g_active_state, "sha1", d, l, false);
}
static CVar fl_crypto_sha256(VarClosure *cl, CVar args) {
    (void) cl; int l = 0; const char *d = fl_check_str_arg(g_active_state, args, 0, "crypto.sha256", &l);
    return fl_crypto_evp_digest(g_active_state, "sha256", d, l, false);
}
static CVar fl_crypto_digest(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state;
    int al = 0; const char *alg = fl_check_str_arg(s, args, 0, "crypto.digest", &al);
    int dl = 0; const char *d = fl_check_str_arg(s, args, 1, "crypto.digest", &dl);
    return fl_crypto_evp_digest(s, alg, d, dl, false);
}
static CVar fl_crypto_digest_raw(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state;
    int al = 0; const char *alg = fl_check_str_arg(s, args, 0, "crypto.digest_raw", &al);
    int dl = 0; const char *d = fl_check_str_arg(s, args, 1, "crypto.digest_raw", &dl);
    return fl_crypto_evp_digest(s, alg, d, dl, true);
}

static CVar fl_crypto_hex_encode(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state;
    int l = 0; const char *d = fl_check_str_arg(s, args, 0, "crypto.hex_encode", &l);
    return fl_hex_encode_bytes(s, (const uint8_t *) d, l);
}

static CVar fl_crypto_hex_decode(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state;
    int l = 0; const char *d = fl_check_str_arg(s, args, 0, "crypto.hex_decode", &l);
    if ((l & 1) != 0) FakeluaThrowError((State *) s, "crypto.hex_decode: odd length");
    char *out = (char *) malloc((size_t) (l / 2) + 1);
    for (int i = 0; i < l; i += 2) {
        int hi = fl_url_hex(d[i]);
        int lo = fl_url_hex(d[i + 1]);
        if (hi < 0 || lo < 0) { free(out); FakeluaThrowError((State *) s, "crypto.hex_decode: invalid hex"); }
        out[i / 2] = (char) ((hi << 4) | lo);
    }
    CVar res = flcc_string(s, out, l / 2);
    free(out);
    return res;
}

CVar fl_crypto_b64_encode(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state;
    int l = 0; const char *d = fl_check_str_arg(s, args, 0, "crypto.base64_encode", &l);
    const char *tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    StrBuf sb;
    sb.init_cap((size_t) ((l + 2) / 3) * 4 + 4);
    for (int i = 0; i < l; i += 3) {
        uint32_t b0 = (uint8_t) d[i];
        uint32_t b1 = (i + 1 < l) ? (uint8_t) d[i + 1] : 0;
        uint32_t b2 = (i + 2 < l) ? (uint8_t) d[i + 2] : 0;
        uint32_t tri = (b0 << 16) | (b1 << 8) | b2;
        sb.push_char(tbl[(tri >> 18) & 63]);
        sb.push_char(tbl[(tri >> 12) & 63]);
        sb.push_char((i + 1 < l) ? tbl[(tri >> 6) & 63] : '=');
        sb.push_char((i + 2 < l) ? tbl[tri & 63] : '=');
    }
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

static int fl_b64_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

CVar fl_crypto_b64_decode(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state;
    int l = 0; const char *d = fl_check_str_arg(s, args, 0, "crypto.base64_decode", &l);
    StrBuf sb;
    sb.init_cap((size_t) l + 4);
    int vals[4];
    int n = 0;
    for (int i = 0; i < l; ++i) {
        unsigned char c = (unsigned char) d[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        if (c == '=') { vals[n++] = -2; }
        else {
            int v = fl_b64_val(c);
            if (v < 0) { sb.destroy(); FakeluaThrowError((State *) s, "crypto.base64_decode: invalid base64"); }
            vals[n++] = v;
        }
        if (n == 4) {
            sb.push_char((char) ((vals[0] << 2) | (vals[1] >> 4)));
            if (vals[2] != -2) sb.push_char((char) (((vals[1] & 15) << 4) | (vals[2] >> 2)));
            if (vals[3] != -2) sb.push_char((char) (((vals[2] & 3) << 6) | vals[3]));
            n = 0;
        }
    }
    CVar res = flcc_string(s, sb.data, (int) sb.len);
    sb.destroy();
    return res;
}

static CVar fl_crypto_uuid(VarClosure *cl, CVar args) {
    (void) cl; (void) args;
    FakeluaState *s = g_active_state;
    uint8_t b[16];
    FILE *fp = fopen("/dev/urandom", "rb");
    if (fp) { fread(b, 1, 16, fp); fclose(fp); }
    else { for (int i = 0; i < 16; ++i) b[i] = (uint8_t) (rand() & 0xFF); }
    b[6] = (uint8_t) ((b[6] & 0x0F) | 0x40);
    b[8] = (uint8_t) ((b[8] & 0x3F) | 0x80);
    const char *hex = "0123456789abcdef";
    char buf[40];
    int p = 0;
    for (int i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) buf[p++] = '-';
        buf[p++] = hex[b[i] >> 4];
        buf[p++] = hex[b[i] & 0xF];
    }
    buf[p] = 0;
    return flcc_string(s, buf, 36);
}

static CVar fl_crypto_crc32(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state;
    int l = 0; const char *d = fl_check_str_arg(s, args, 0, "crypto.crc32", &l);
    uint32_t crc = 0xFFFFFFFFu;
    for (int i = 0; i < l; ++i) {
        crc ^= (uint8_t) d[i];
        for (int b = 0; b < 8; ++b) {
            if (crc & 1u) crc = (crc >> 1) ^ 0xEDB88320u;
            else crc >>= 1;
        }
    }
    return flcc_int((int64_t) (crc ^ 0xFFFFFFFFu));
}

static uint64_t fl_xxh_rotl64(uint64_t x, int r) { return (x << r) | (x >> (64 - r)); }
static uint64_t fl_xxh_read64(const uint8_t *p) { uint64_t v = 0; memcpy(&v, p, 8); return v; }
static uint32_t fl_xxh_read32(const uint8_t *p) { uint32_t v = 0; memcpy(&v, p, 4); return v; }

static CVar fl_crypto_xxhash(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state;
    int len = 0; const char *data = fl_check_str_arg(s, args, 0, "crypto.xxhash", &len);
    uint64_t seed = flcc_argc(args) >= 2 && flcc_arg(args, 1).type_ != VAR_NIL ? (uint64_t) flcc_as_int(flcc_arg(args, 1)) : 0ULL;
    const uint64_t P1 = 11400714785074694791ULL;
    const uint64_t P2 = 14029467366897019727ULL;
    const uint64_t P3 = 1609587929392839161ULL;
    const uint64_t P4 = 9650029242287828579ULL;
    const uint64_t P5 = 2870177450012600261ULL;
    const uint8_t *p = (const uint8_t *) data;
    const uint8_t *end = p + len;
    uint64_t h64 = 0;
    if (len >= 32) {
        const uint8_t *lim = end - 32;
        uint64_t v1 = seed + P1 + P2;
        uint64_t v2 = seed + P2;
        uint64_t v3 = seed;
        uint64_t v4 = seed - P1;
        while (p <= lim) {
            v1 = fl_xxh_rotl64(v1 + fl_xxh_read64(p) * P2, 31) * P1; p += 8;
            v2 = fl_xxh_rotl64(v2 + fl_xxh_read64(p) * P2, 31) * P1; p += 8;
            v3 = fl_xxh_rotl64(v3 + fl_xxh_read64(p) * P2, 31) * P1; p += 8;
            v4 = fl_xxh_rotl64(v4 + fl_xxh_read64(p) * P2, 31) * P1; p += 8;
        }
        h64 = fl_xxh_rotl64(v1, 1) + fl_xxh_rotl64(v2, 7) + fl_xxh_rotl64(v3, 12) + fl_xxh_rotl64(v4, 18);
        v1 = fl_xxh_rotl64(v1 * P2, 31) * P1; h64 = (h64 ^ v1) * P1 + P4;
        v2 = fl_xxh_rotl64(v2 * P2, 31) * P1; h64 = (h64 ^ v2) * P1 + P4;
        v3 = fl_xxh_rotl64(v3 * P2, 31) * P1; h64 = (h64 ^ v3) * P1 + P4;
        v4 = fl_xxh_rotl64(v4 * P2, 31) * P1; h64 = (h64 ^ v4) * P1 + P4;
    } else {
        h64 = seed + P5;
    }
    h64 += (uint64_t) len;
    while (p + 8 <= end) {
        uint64_t k1 = fl_xxh_rotl64(fl_xxh_read64(p) * P2, 31) * P1;
        h64 = fl_xxh_rotl64(h64 ^ k1, 27) * P1 + P4;
        p += 8;
    }
    if (p + 4 <= end) {
        h64 = fl_xxh_rotl64(h64 ^ ((uint64_t) fl_xxh_read32(p) * P1), 23) * P2 + P3;
        p += 4;
    }
    while (p < end) {
        h64 = fl_xxh_rotl64(h64 ^ ((uint64_t) (*p++) * P5), 11) * P1;
    }
    h64 ^= h64 >> 33; h64 *= P2;
    h64 ^= h64 >> 29; h64 *= P3;
    h64 ^= h64 >> 32;
    return flcc_int((int64_t) h64);
}

static CVar fl_crypto_rc4(VarClosure *cl, CVar args) {
    (void) cl; FakeluaState *s = g_active_state;
    int dl = 0; const char *d = fl_check_str_arg(s, args, 0, "crypto.rc4", &dl);
    int kl = 0; const char *k = fl_check_str_arg(s, args, 1, "crypto.rc4", &kl);
    if (kl <= 0) FakeluaThrowError((State *) s, "crypto.rc4: empty key");
    uint8_t S[256];
    for (int i = 0; i < 256; ++i) S[i] = (uint8_t) i;
    int j = 0;
    for (int i = 0; i < 256; ++i) {
        j = (j + S[i] + (uint8_t) k[i % kl]) & 255;
        uint8_t tmp = S[i]; S[i] = S[j]; S[j] = tmp;
    }
    char *out = (char *) malloc((size_t) dl + 1);
    int i = 0; j = 0;
    for (int n = 0; n < dl; ++n) {
        i = (i + 1) & 255;
        j = (j + S[i]) & 255;
        uint8_t tmp = S[i]; S[i] = S[j]; S[j] = tmp;
        out[n] = (char) ((uint8_t) d[n] ^ S[(S[i] + S[j]) & 255]);
    }
    CVar res = flcc_string(s, out, dl);
    free(out);
    return res;
}

static CVar fl_crypto_aes_ecb(FakeluaState *s, CVar args, int enc) {
    int dl = 0; const char *d = fl_check_str_arg(s, args, 0, "crypto.aes_ecb", &dl);
    int kl = 0; const char *k = fl_check_str_arg(s, args, 1, "crypto.aes_ecb", &kl);
    return fl_crypto_evp_cipher(s, fl_aes_alg_name(kl, "ecb"), d, dl, k, (const char *) 0, enc);
}
static CVar fl_crypto_aes_cbc(FakeluaState *s, CVar args, int enc) {
    int dl = 0; const char *d = fl_check_str_arg(s, args, 0, "crypto.aes_cbc", &dl);
    int kl = 0; const char *k = fl_check_str_arg(s, args, 1, "crypto.aes_cbc", &kl);
    int il = 0; const char *iv = fl_check_str_arg(s, args, 2, "crypto.aes_cbc", &il);
    return fl_crypto_evp_cipher(s, fl_aes_alg_name(kl, "cbc"), d, dl, k, iv, enc);
}
static CVar fl_crypto_aes_ctr(FakeluaState *s, CVar args, int enc) {
    int dl = 0; const char *d = fl_check_str_arg(s, args, 0, "crypto.aes_ctr", &dl);
    int kl = 0; const char *k = fl_check_str_arg(s, args, 1, "crypto.aes_ctr", &kl);
    int il = 0; const char *iv = fl_check_str_arg(s, args, 2, "crypto.aes_ctr", &il);
    return fl_crypto_evp_cipher(s, fl_aes_alg_name(kl, "ctr"), d, dl, k, iv, enc);
}

static CVar fl_c_aes_enc_ecb(VarClosure *cl, CVar a) { (void) cl; return fl_crypto_aes_ecb(g_active_state, a, 1); }
static CVar fl_c_aes_dec_ecb(VarClosure *cl, CVar a) { (void) cl; return fl_crypto_aes_ecb(g_active_state, a, 0); }
static CVar fl_c_aes_enc_cbc(VarClosure *cl, CVar a) { (void) cl; return fl_crypto_aes_cbc(g_active_state, a, 1); }
static CVar fl_c_aes_dec_cbc(VarClosure *cl, CVar a) { (void) cl; return fl_crypto_aes_cbc(g_active_state, a, 0); }
static CVar fl_c_aes_enc_ctr(VarClosure *cl, CVar a) { (void) cl; return fl_crypto_aes_ctr(g_active_state, a, 1); }
static CVar fl_c_aes_dec_ctr(VarClosure *cl, CVar a) { (void) cl; return fl_crypto_aes_ctr(g_active_state, a, 0); }

static CVar fl_c_legacy_cipher(FakeluaState *s, CVar a, const char *alg_ecb, const char *alg_cbc, int enc) {
    int dl = 0;
    int kl = 0;
    int il = 0;
    const char *d = fl_check_str_arg(s, a, 0, alg_ecb, &dl);
    const char *k = fl_check_str_arg(s, a, 1, alg_ecb, &kl);
    const char *iv = (const char *) 0;
    if (flcc_argc(a) >= 3 && flcc_arg(a, 2).type_ != VAR_NIL) {
        iv = fl_check_str_arg(s, a, 2, alg_cbc, &il);
    }
    return fl_crypto_evp_cipher(s, iv ? alg_cbc : alg_ecb, d, dl, k, iv, enc);
}
static CVar fl_c_bf_enc(VarClosure *cl, CVar a) { (void) cl; return fl_c_legacy_cipher(g_active_state, a, "bf-ecb", "bf-cbc", 1); }
static CVar fl_c_bf_dec(VarClosure *cl, CVar a) { (void) cl; return fl_c_legacy_cipher(g_active_state, a, "bf-ecb", "bf-cbc", 0); }
static CVar fl_c_des_enc(VarClosure *cl, CVar a) { (void) cl; return fl_c_legacy_cipher(g_active_state, a, "des-ecb", "des-cbc", 1); }
static CVar fl_c_des_dec(VarClosure *cl, CVar a) { (void) cl; return fl_c_legacy_cipher(g_active_state, a, "des-ecb", "des-cbc", 0); }
static CVar fl_c_3des_enc(VarClosure *cl, CVar a) { (void) cl; return fl_c_legacy_cipher(g_active_state, a, "des-ede3-ecb", "des-ede3-cbc", 1); }
static CVar fl_c_3des_dec(VarClosure *cl, CVar a) { (void) cl; return fl_c_legacy_cipher(g_active_state, a, "des-ede3-ecb", "des-ede3-cbc", 0); }

static CVar fl_c_encrypt(VarClosure *cl, CVar a) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int al = 0;
    int dl = 0;
    int kl = 0;
    int il = 0;
    const char *alg = fl_check_str_arg(s, a, 0, "crypto.encrypt", &al);
    const char *d = fl_check_str_arg(s, a, 1, "crypto.encrypt", &dl);
    const char *k = fl_check_str_arg(s, a, 2, "crypto.encrypt", &kl);
    const char *iv = (const char *) 0;
    if (flcc_argc(a) >= 4 && flcc_arg(a, 3).type_ != VAR_NIL) {
        iv = fl_check_str_arg(s, a, 3, "crypto.encrypt", &il);
    }
    return fl_crypto_evp_cipher(s, alg, d, dl, k, iv, 1);
}
static CVar fl_c_decrypt(VarClosure *cl, CVar a) {
    (void) cl;
    FakeluaState *s = g_active_state;
    int al = 0;
    int dl = 0;
    int kl = 0;
    int il = 0;
    const char *alg = fl_check_str_arg(s, a, 0, "crypto.decrypt", &al);
    const char *d = fl_check_str_arg(s, a, 1, "crypto.decrypt", &dl);
    const char *k = fl_check_str_arg(s, a, 2, "crypto.decrypt", &kl);
    const char *iv = (const char *) 0;
    if (flcc_argc(a) >= 4 && flcc_arg(a, 3).type_ != VAR_NIL) {
        iv = fl_check_str_arg(s, a, 3, "crypto.decrypt", &il);
    }
    return fl_crypto_evp_cipher(s, alg, d, dl, k, iv, 0);
}

void fl_register_lib_crypto(FakeluaState *s) {
    CVar t = fl_table_new(s);
    fl_table_set_fn(s, t, "md5", fl_crypto_md5);
    fl_table_set_fn(s, t, "sha1", fl_crypto_sha1);
    fl_table_set_fn(s, t, "sha256", fl_crypto_sha256);
    fl_table_set_fn(s, t, "hex_encode", fl_crypto_hex_encode);
    fl_table_set_fn(s, t, "hex_decode", fl_crypto_hex_decode);
    fl_table_set_fn(s, t, "base64_encode", fl_crypto_b64_encode);
    fl_table_set_fn(s, t, "base64_decode", fl_crypto_b64_decode);
    fl_table_set_fn(s, t, "uuid", fl_crypto_uuid);
    fl_table_set_fn(s, t, "crc32", fl_crypto_crc32);
    fl_table_set_fn(s, t, "xxhash", fl_crypto_xxhash);
    fl_table_set_fn(s, t, "rc4", fl_crypto_rc4);
    fl_table_set_fn(s, t, "aes_encrypt_ecb", fl_c_aes_enc_ecb);
    fl_table_set_fn(s, t, "aes_decrypt_ecb", fl_c_aes_dec_ecb);
    fl_table_set_fn(s, t, "aes_encrypt_cbc", fl_c_aes_enc_cbc);
    fl_table_set_fn(s, t, "aes_decrypt_cbc", fl_c_aes_dec_cbc);
    fl_table_set_fn(s, t, "aes_encrypt_ctr", fl_c_aes_enc_ctr);
    fl_table_set_fn(s, t, "aes_decrypt_ctr", fl_c_aes_dec_ctr);
    fl_table_set_fn(s, t, "blowfish_encrypt", fl_c_bf_enc);
    fl_table_set_fn(s, t, "blowfish_decrypt", fl_c_bf_dec);
    fl_table_set_fn(s, t, "des_encrypt", fl_c_des_enc);
    fl_table_set_fn(s, t, "des_decrypt", fl_c_des_dec);
    fl_table_set_fn(s, t, "triple_des_encrypt", fl_c_3des_enc);
    fl_table_set_fn(s, t, "triple_des_decrypt", fl_c_3des_dec);
    fl_table_set_fn(s, t, "digest", fl_crypto_digest);
    fl_table_set_fn(s, t, "digest_raw", fl_crypto_digest_raw);
    fl_table_set_fn(s, t, "encrypt", fl_c_encrypt);
    fl_table_set_fn(s, t, "decrypt", fl_c_decrypt);
    flcc_set_global(s, "crypto", t);
}
