// SPDX-License-Identifier: GPL-3.0-or-later
// xdelta3's decoder, compiled into QuadM (DECISIONS.md #43). xdelta3 3.1.0 is GPL-2.0-or-later.
// Only the decoder: no encoder, no command-line main, secondary compressors as AM2R's patches need
// (LZMA only: xdelta3's DJW and FGK coders call encoder functions even in a decoder-only build,
// an error since GCC 14).
#define XD3_MAIN 0
#define XD3_ENCODER 0
#define XD3_DEBUG 0
#define REGRESSION_TEST 0
#define EXTERNAL_COMPRESSION 0
#define VCDIFF_TOOLS 0
#define SECONDARY_LZMA 1
#define SECONDARY_DJW 0
#define SECONDARY_FGK 0
#define SIZEOF_SIZE_T 8
#define SIZEOF_UNSIGNED_LONG_LONG 8
#define XD3_USE_LARGEFILE64 1

#include "xdelta_apply.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "xdelta3.h"
#include "xdelta3.c"

static void set_err(char *err, size_t n, const char *what, const char *msg) {
    if (n) snprintf(err, n, "%s%s%s", what, msg && *msg ? ": " : "", msg ? msg : "");
}

int quadm_xdelta_apply(const uint8_t *src, size_t src_size, const uint8_t *patch, size_t patch_size,
                       uint8_t **out, size_t *out_size, char *err, size_t err_size) {
    enum { kBlk = 1 << 20, kWin = 1 << 23 };   // source served in 1 MiB blocks; 8 MiB of input at a time
    xd3_stream stream;
    xd3_config config;
    xd3_source source;
    size_t cap = src_size + patch_size + 1024, len = 0, pos = 0;
    uint8_t *buf = (uint8_t *) malloc(cap);
    int ret = -1;
    if (!buf) {
        set_err(err, err_size, "out of memory", NULL);
        return -1;
    }
    memset(&stream, 0, sizeof stream);
    memset(&source, 0, sizeof source);
    xd3_init_config(&config, XD3_ADLER32);
    config.winsize = kWin;
    if (xd3_config_stream(&stream, &config) != 0) {
        set_err(err, err_size, "xdelta3: configuring the decoder", stream.msg);
        free(buf);
        return -1;
    }
    source.blksize = kBlk;
    source.curblkno = 0;
    source.curblk = src;
    source.onblk = (usize_t) (src_size < kBlk ? src_size : kBlk);
    xd3_set_source_and_size(&stream, &source, (xoff_t) src_size);

    for (;;) {
        const size_t n = patch_size - pos < (size_t) kWin ? patch_size - pos : (size_t) kWin;
        if (pos + n >= patch_size) xd3_set_flags(&stream, XD3_FLUSH | stream.flags);
        xd3_avail_input(&stream, patch + pos, (usize_t) n);
        pos += n;
        for (;;) {
            const int r = xd3_decode_input(&stream);
            if (r == XD3_INPUT) break;
            if (r == XD3_OUTPUT) {
                if (len + stream.avail_out > cap) {
                    size_t ncap = cap * 2;
                    while (ncap < len + stream.avail_out) ncap *= 2;
                    uint8_t *nbuf = (uint8_t *) realloc(buf, ncap);
                    if (!nbuf) {
                        set_err(err, err_size, "out of memory", NULL);
                        goto done;
                    }
                    buf = nbuf;
                    cap = ncap;
                }
                memcpy(buf + len, stream.next_out, stream.avail_out);
                len += stream.avail_out;
                xd3_consume_output(&stream);
                continue;
            }
            if (r == XD3_GETSRCBLK) {   // the source is all in memory: point at the block
                const xoff_t off = source.getblkno * (xoff_t) kBlk;
                if (off >= src_size) {
                    set_err(err, err_size, "xdelta3: patch reads past the end of the source", NULL);
                    goto done;
                }
                source.curblkno = source.getblkno;
                source.curblk = src + off;
                source.onblk = (usize_t) (src_size - off < kBlk ? src_size - off : kBlk);
                continue;
            }
            if (r == XD3_GOTHEADER || r == XD3_WINSTART || r == XD3_WINFINISH) continue;
            set_err(err, err_size, "xdelta3", stream.msg ? stream.msg : xd3_strerror(r));
            goto done;
        }
        if (pos >= patch_size) break;
    }
    ret = 0;
done:
    xd3_close_stream(&stream);
    xd3_free_stream(&stream);
    if (ret != 0) {
        free(buf);
        return ret;
    }
    *out = buf;
    *out_size = len;
    return 0;
}
