#include <assert.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* FL_-prefixed limit constants, matching the freestanding fragment (hosted values come from the standard headers). */
static const int8_t FL_INT8_MAX = INT8_MAX;
static const int8_t FL_INT8_MIN = INT8_MIN;
static const uint8_t FL_UINT8_MAX = UINT8_MAX;
static const int16_t FL_INT16_MAX = INT16_MAX;
static const int16_t FL_INT16_MIN = INT16_MIN;
static const uint16_t FL_UINT16_MAX = UINT16_MAX;
static const int32_t FL_INT32_MAX = INT32_MAX;
static const int32_t FL_INT32_MIN = INT32_MIN;
static const uint32_t FL_UINT32_MAX = UINT32_MAX;
static const int64_t FL_INT64_MAX = INT64_MAX;
static const int64_t FL_INT64_MIN = INT64_MIN;
static const uint64_t FL_UINT64_MAX = UINT64_MAX;
static const int FL_RAND_MAX = RAND_MAX;

static inline void FlAssert(int cond) {
    assert(cond);
}
