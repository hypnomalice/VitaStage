/* SPDX-License-Identifier: MIT */
/* Zero-dependency standard PNG writer (24-bit RGB, RFC 1950/1951 stored deflate blocks). */
#include "vitastage/vitastage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t g_crc_table[256];
static bool     g_crc_ready = false;

static void init_crc_table(void) {
    if (g_crc_ready) return;
    for (uint32_t n = 0; n < 256u; ++n) {
        uint32_t c = n;
        for (uint32_t k = 0; k < 8u; ++k) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        g_crc_table[n] = c;
    }
    g_crc_ready = true;
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *buf, size_t len) {
    uint32_t c = crc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        c = g_crc_table[(c ^ buf[i]) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

static void write_be32(FILE *f, uint32_t v) {
    uint8_t b[4] = {
        (uint8_t)((v >> 24) & 0xFFu),
        (uint8_t)((v >> 16) & 0xFFu),
        (uint8_t)((v >>  8) & 0xFFu),
        (uint8_t)((v >>  0) & 0xFFu)
    };
    fwrite(b, 1, 4, f);
}

static bool write_chunk(FILE *f, const char type[4], const uint8_t *data, uint32_t len) {
    write_be32(f, len);
    fwrite(type, 1, 4, f);
    if (len > 0u && data) {
        fwrite(data, 1, len, f);
    }
    uint32_t crc = crc32_update(0u, (const uint8_t *)type, 4u);
    if (len > 0u && data) {
        crc = crc32_update(crc, data, len);
    }
    write_be32(f, crc);
    return ferror(f) == 0;
}

VstageResult vstage_png_write_rgba8(const char *path, uint32_t width, uint32_t height,
                                    const uint8_t *rgba8) {
    if (!path || width == 0u || height == 0u || !rgba8) {
        return VSTAGE_ERR_INVALID_ARG;
    }
    init_crc_table();

    size_t row_bytes = 1u + (size_t)width * 3u;
    size_t raw_size  = row_bytes * (size_t)height;
    uint8_t *raw = (uint8_t *)malloc(raw_size);
    if (!raw) return VSTAGE_ERR_OOM;

    uint32_t s1 = 1u, s2 = 0u;
    for (uint32_t y = 0; y < height; ++y) {
        uint8_t *dst = raw + (size_t)y * row_bytes;
        const uint8_t *src = rgba8 + ((size_t)y * (size_t)width) * 4u;
        dst[0] = 0u; /* PNG filter: None */
        s1 = (s1 + 0u) % 65521u;
        s2 = (s2 + s1) % 65521u;
        for (uint32_t x = 0; x < width; ++x) {
            uint8_t r = src[x * 4u + 0u];
            uint8_t g = src[x * 4u + 1u];
            uint8_t b = src[x * 4u + 2u];
            dst[1u + x * 3u + 0u] = r;
            dst[1u + x * 3u + 1u] = g;
            dst[1u + x * 3u + 2u] = b;
            s1 = (s1 + r) % 65521u; s2 = (s2 + s1) % 65521u;
            s1 = (s1 + g) % 65521u; s2 = (s2 + s1) % 65521u;
            s1 = (s1 + b) % 65521u; s2 = (s2 + s1) % 65521u;
        }
    }

    size_t max_block = 65535u;
    size_t num_blocks = (raw_size + max_block - 1u) / max_block;
    size_t zsize = 2u + raw_size + num_blocks * 5u + 4u;
    uint8_t *zbuf = (uint8_t *)malloc(zsize);
    if (!zbuf) {
        free(raw);
        return VSTAGE_ERR_OOM;
    }

    size_t zpos = 0u;
    zbuf[zpos++] = 0x78u; /* zlib CMF: deflate 32K window */
    zbuf[zpos++] = 0x01u; /* zlib FLG: no preset dict, FCHECK */

    size_t rem = raw_size;
    size_t roff = 0u;
    while (rem > 0u) {
        uint16_t blk = (rem > max_block) ? (uint16_t)max_block : (uint16_t)rem;
        uint16_t nblk = (uint16_t)(~blk);
        uint8_t final = (rem <= max_block) ? 1u : 0u;
        zbuf[zpos++] = final; /* BFINAL | BTYPE=00 (stored) */
        zbuf[zpos++] = (uint8_t)(blk & 0xFFu);
        zbuf[zpos++] = (uint8_t)((blk >> 8) & 0xFFu);
        zbuf[zpos++] = (uint8_t)(nblk & 0xFFu);
        zbuf[zpos++] = (uint8_t)((nblk >> 8) & 0xFFu);
        memcpy(zbuf + zpos, raw + roff, blk);
        zpos += blk;
        roff += blk;
        rem  -= blk;
    }

    uint32_t adler = (s2 << 16) | s1;
    zbuf[zpos++] = (uint8_t)((adler >> 24) & 0xFFu);
    zbuf[zpos++] = (uint8_t)((adler >> 16) & 0xFFu);
    zbuf[zpos++] = (uint8_t)((adler >>  8) & 0xFFu);
    zbuf[zpos++] = (uint8_t)((adler >>  0) & 0xFFu);

    free(raw);

    FILE *f = fopen(path, "wb");
    if (!f) {
        free(zbuf);
        return VSTAGE_ERR_IO;
    }

    static const uint8_t kSig[8] = {137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};
    fwrite(kSig, 1, 8, f);

    uint8_t ihdr[13];
    ihdr[0]  = (uint8_t)((width  >> 24) & 0xFFu);
    ihdr[1]  = (uint8_t)((width  >> 16) & 0xFFu);
    ihdr[2]  = (uint8_t)((width  >>  8) & 0xFFu);
    ihdr[3]  = (uint8_t)((width  >>  0) & 0xFFu);
    ihdr[4]  = (uint8_t)((height >> 24) & 0xFFu);
    ihdr[5]  = (uint8_t)((height >> 16) & 0xFFu);
    ihdr[6]  = (uint8_t)((height >>  8) & 0xFFu);
    ihdr[7]  = (uint8_t)((height >>  0) & 0xFFu);
    ihdr[8]  = 8u; /* Bit depth */
    ihdr[9]  = 2u; /* Color type: Truecolor RGB */
    ihdr[10] = 0u; /* Compression */
    ihdr[11] = 0u; /* Filter */
    ihdr[12] = 0u; /* Interlace */

    bool ok = write_chunk(f, "IHDR", ihdr, 13u)
           && write_chunk(f, "IDAT", zbuf, (uint32_t)zpos)
           && write_chunk(f, "IEND", NULL, 0u);

    fclose(f);
    free(zbuf);
    return ok ? VSTAGE_OK : VSTAGE_ERR_IO;
}
