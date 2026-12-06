/* Stand-in for zstd's compressor. The release package's zstd is decoder-only (game-build/fefw/third_party/zstd); only the
 * shader-pack WRITER (nvn_shaders.cpp) calls these, and the PS4 never writes packs (the PC prepares them). They fail.
 * Replacement of: the compress half of nxrt_zstd. */
#include <stddef.h>
#include "zstd.h"

ZSTD_CCtx* ZSTD_createCCtx(void) { return NULL; }
size_t ZSTD_freeCCtx(ZSTD_CCtx* cctx) { (void)cctx; return 0; }
size_t ZSTD_compressBound(size_t srcSize) { return srcSize + (srcSize >> 8) + 64; }
size_t ZSTD_compressCCtx(ZSTD_CCtx* cctx, void* dst, size_t dstCap, const void* src, size_t srcSize, int level) {
    (void)cctx; (void)dst; (void)dstCap; (void)src; (void)srcSize; (void)level;
    return (size_t)-1;      /* ZSTD_error_GENERIC: ZSTD_isError() is true */
}
