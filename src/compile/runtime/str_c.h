/* Pure C99 inline string helpers (GCC / LLVM / WASM / FakeCC; zero preprocessor directives) */
static inline void FlStringLowerBytes(char *dst, const char *src, int len) {
    for (int i = 0; i < len; ++i) {
        unsigned char c = (unsigned char) src[i];
        dst[i] = (char) ((c >= 'A' && c <= 'Z') ? (c + 32) : c);
    }
}

static inline void FlStringUpperBytes(char *dst, const char *src, int len) {
    for (int i = 0; i < len; ++i) {
        unsigned char c = (unsigned char) src[i];
        dst[i] = (char) ((c >= 'a' && c <= 'z') ? (c - 32) : c);
    }
}

static inline void FlStringReverseBytes(char *dst, const char *src, int len) {
    for (int i = 0; i < len; ++i) {
        dst[i] = src[len - 1 - i];
    }
}
