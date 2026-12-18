#include <stddef.h>
#include <stdlib.h>
#include <esp_heap_caps.h>

// pl_mpeg c871f2be, MIT. Only the video decoder is used on built-in streams.
#define PLM_NO_STDIO
#define PL_MPEG_IMPLEMENTATION
#define PLM_MALLOC(n) heap_caps_malloc(n, (n) > 32768 ? MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT : MALLOC_CAP_8BIT)
#define PLM_REALLOC(p,n) realloc(p,n)
#define PLM_FREE(p) free(p)
// Optimize the decoder alone; keep the rest of the image size-optimized.
#pragma GCC optimize ("O3")
#include "pl_mpeg.h"
