/* TCC host string helpers (zero preprocessor directives) */
extern void FlHostStringLower(char *dst, const char *src, int len);
extern void FlHostStringUpper(char *dst, const char *src, int len);
extern void FlHostStringReverse(char *dst, const char *src, int len);

static inline void FlStringLowerBytes(char *dst, const char *src, int len) {
    FlHostStringLower(dst, src, len);
}

static inline void FlStringUpperBytes(char *dst, const char *src, int len) {
    FlHostStringUpper(dst, src, len);
}

static inline void FlStringReverseBytes(char *dst, const char *src, int len) {
    FlHostStringReverse(dst, src, len);
}
