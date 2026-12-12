/* example.c -- usage example of the zlib compression library
 * Copyright (C) 1995-2026 Jean-loup Gailly
 * For conditions of distribution and use, see copyright notice in zlib.h
 */

/* @(#) $Id$ */

#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#  define _CRT_SECURE_NO_WARNINGS
#endif

#include "zlib.h"
#include <stdio.h>

#ifdef STDC
#  include <string.h>
#  include <stdlib.h>
#endif

#if defined(VMS)
#  define TESTFILE "foo-gz"
#elif defined(__riscos) && !defined(__TARGET_UNIXLIB__)
#  define TESTFILE "foo/gz"
#else
#  define TESTFILE "foo.gz"
#endif

#define CHECK_ERR(err, msg) { \
    if (err != Z_OK) { \
        fprintf(stderr, "%s error: %d\n", msg, err); \
        exit(1); \
    } \
}

static z_const char hello[] = "hello, hello!";
/* "hello world" would be more standard, but the repeated "hello"
 * stresses the compression code better, sorry...
 */

static const char dictionary[] = "hello";
static uLong dictId;    /* Adler32 value of the dictionary */

#ifdef Z_SOLO

static void *myalloc(void *q, unsigned n, unsigned m) {
    (void)q;
    return calloc(n, m);
}

static void myfree(void *q, void *p) {
    (void)q;
    free(p);
}

static alloc_func zalloc = myalloc;
static free_func zfree = myfree;

#else /* !Z_SOLO */

static alloc_func zalloc = (alloc_func)0;
static free_func zfree = (free_func)0;

/* ===========================================================================
 * Test compress() and uncompress()
 */
static void test_compress(Byte *compr, uLong comprLen, Byte *uncompr,
                   uLong uncomprLen) {
    int err;
    uLong len = (uLong)strlen(hello)+1;

    err = compress(compr, &comprLen, (const Bytef*)hello, len);
    CHECK_ERR(err, "compress");

    strcpy((char*)uncompr, "garbage");

    err = uncompress(uncompr, &uncomprLen, compr, comprLen);
    CHECK_ERR(err, "uncompress");

    if (strcmp((char*)uncompr, hello)) {
        fprintf(stderr, "bad uncompress\n");
        exit(1);
    } else {
        printf("uncompress(): %s\n", (char *)uncompr);
    }
}

/* ===========================================================================
 * Test read/write of .gz files
 */
static void test_gzio(const char *fname, Byte *uncompr, uLong uncomprLen) {
#ifdef NO_GZCOMPRESS
    fprintf(stderr, "NO_GZCOMPRESS -- gz* functions cannot compress\n");
#else
    int err;
    int len = (int)strlen(hello)+1;
    gzFile file;
    z_off_t pos;

    file = gzopen(fname, "wb");
    if (file == NULL) {
        fprintf(stderr, "gzopen error\n");
        exit(1);
    }
    gzputc(file, 'h');
    if (gzputs(file, "ello") != 4) {
        fprintf(stderr, "gzputs err: %s\n", gzerror(file, &err));
        exit(1);
    }
    if (gzprintf(file, ", %s!", "hello") != 8) {
        fprintf(stderr, "gzprintf err: %s\n", gzerror(file, &err));
        exit(1);
    }
    gzseek(file, 1L, SEEK_CUR); /* add one zero byte */
    gzclose(file);

    file = gzopen(fname, "rb");
    if (file == NULL) {
        fprintf(stderr, "gzopen error\n");
        exit(1);
    }
    strcpy((char*)uncompr, "garbage");

    if (gzread(file, uncompr, (unsigned)uncomprLen) != len) {
        fprintf(stderr, "gzread err: %s\n", gzerror(file, &err));
        exit(1);
    }
    if (strcmp((char*)uncompr, hello)) {
        fprintf(stderr, "bad gzread: %s\n", (char*)uncompr);
        exit(1);
    } else {
        printf("gzread(): %s\n", (char*)uncompr);
    }

    pos = gzseek(file, -8L, SEEK_CUR);
    if (pos != 6 || gztell(file) != pos) {
        fprintf(stderr, "gzseek error, pos=%ld, gztell=%ld\n",
                (long)pos, (long)gztell(file));
        exit(1);
    }

    if (gzgetc(file) != ' ') {
        fprintf(stderr, "gzgetc error\n");
        exit(1);
    }

    if (gzungetc(' ', file) != ' ') {
        fprintf(stderr, "gzungetc error\n");
        exit(1);
    }

    gzgets(file, (char*)uncompr, (int)uncomprLen);
    if (strlen((char*)uncompr) != 7) { /* " hello!" */
        fprintf(stderr, "gzgets err after gzseek: %s\n", gzerror(file, &err));
        exit(1);
    }
    if (strcmp((char*)uncompr, hello + 6)) {
        fprintf(stderr, "bad gzgets after gzseek\n");
        exit(1);
    } else {
        printf("gzgets() after gzseek: %s\n", (char*)uncompr);
    }

    gzclose(file);
#endif
}

/* ===========================================================================
 * Test that gzsetparams() rejects invalid compression parameters
 */
static void test_gzio_setparams(const char *fname) {
#ifdef NO_GZCOMPRESS
    (void)fname;
    fprintf(stderr, "NO_GZCOMPRESS -- gz* functions cannot compress\n");
#else
    int len = (int)strlen(hello);
    gzFile file;

    file = gzopen(fname, "wb");
    if (file == NULL) {
        fprintf(stderr, "gzopen error\n");
        exit(1);
    }
    if (gzsetparams(file, 10, Z_DEFAULT_STRATEGY) != Z_STREAM_ERROR) {
        fprintf(stderr, "gzsetparams accepted level 10\n");
        exit(1);
    }
    if (gzsetparams(file, Z_DEFAULT_COMPRESSION, 99) != Z_STREAM_ERROR) {
        fprintf(stderr, "gzsetparams accepted strategy 99\n");
        exit(1);
    }
    if (gzsetparams(file, 9, Z_FIXED) != Z_OK) {
        fprintf(stderr, "gzsetparams rejected valid parameters\n");
        exit(1);
    }
    if (gzwrite(file, hello, (unsigned)len) != len) {
        fprintf(stderr, "gzwrite err after gzsetparams\n");
        exit(1);
    }
    if (gzclose(file) != Z_OK) {
        fprintf(stderr, "gzclose err after gzsetparams\n");
        exit(1);
    }

    /* changing the level after a large write must flush pending output */
    {
        unsigned char *buf = malloc(1U << 17);
        unsigned char *back = malloc(2 * (1U << 17));
        unsigned size;

        if (buf == NULL || back == NULL) {
            fprintf(stderr, "out of memory\n");
            exit(1);
        }
        {
            unsigned seed = 1;

            for (size = 0; size < (1U << 17); size++) {
                seed = seed * 1103515245U + 12345U;
                buf[size] = (unsigned char)(seed >> 16);
            }
        }

        /* Sizes at which the pending deflate window used to leave too
           little room in the output buffer for deflateParams(). */
        for (size = 16384; size <= 16416; size++) {
            unsigned got = 0;

            file = gzopen(fname, "wb");
            if (file == NULL) {
                fprintf(stderr, "gzopen error\n");
                exit(1);
            }
            if (gzwrite(file, buf, size) != (int)size) {
                fprintf(stderr, "gzwrite err before gzsetparams\n");
                exit(1);
            }
            if (gzsetparams(file, 0, Z_DEFAULT_STRATEGY) != Z_OK) {
                fprintf(stderr, "gzsetparams failed after a large write\n");
                exit(1);
            }
            if (gzwrite(file, buf, size) != (int)size ||
                    gzclose(file) != Z_OK) {
                fprintf(stderr, "gzwrite err after gzsetparams\n");
                exit(1);
            }

            file = gzopen(fname, "rb");
            if (file == NULL) {
                fprintf(stderr, "gzopen error\n");
                exit(1);
            }
            while (got < 2 * size) {
                int n = gzread(file, back + got, 2 * size - got);
                if (n <= 0) {
                    fprintf(stderr, "gzread err after gzsetparams\n");
                    exit(1);
                }
                got += (unsigned)n;
            }
            if (gzclose(file) != Z_OK ||
                    memcmp(back, buf, size) != 0 ||
                    memcmp(back + size, buf, size) != 0) {
                fprintf(stderr, "data mismatch after gzsetparams\n");
                exit(1);
            }
        }
        free(buf);
        free(back);
    }
    printf("gzsetparams() with invalid parameters: rejected\n");
#endif
}

#endif /* Z_SOLO */

/* ===========================================================================
 * Test deflate() with small buffers
 */
static void test_deflate(Byte *compr, uLong comprLen) {
    z_stream c_stream; /* compression stream */
    int err;
    uLong len = (uLong)strlen(hello)+1;

    c_stream.zalloc = zalloc;
    c_stream.zfree = zfree;
    c_stream.opaque = (voidpf)0;

    err = deflateInit(&c_stream, Z_DEFAULT_COMPRESSION);
    CHECK_ERR(err, "deflateInit");

    c_stream.next_in  = (z_const unsigned char *)hello;
    c_stream.next_out = compr;

    while (c_stream.total_in != len && c_stream.total_out < comprLen) {
        c_stream.avail_in = c_stream.avail_out = 1; /* force small buffers */
        err = deflate(&c_stream, Z_NO_FLUSH);
        CHECK_ERR(err, "deflate");
    }
    /* Finish the stream, still forcing small buffers: */
    for (;;) {
        c_stream.avail_out = 1;
        err = deflate(&c_stream, Z_FINISH);
        if (err == Z_STREAM_END) break;
        CHECK_ERR(err, "deflate");
    }

    err = deflateEnd(&c_stream);
    CHECK_ERR(err, "deflateEnd");
}

/* ===========================================================================
 * Test inflate() with small buffers
 */
static void test_inflate(Byte *compr, uLong comprLen, Byte *uncompr,
                  uLong uncomprLen) {
    int err;
    z_stream d_stream; /* decompression stream */

    strcpy((char*)uncompr, "garbage");

    d_stream.zalloc = zalloc;
    d_stream.zfree = zfree;
    d_stream.opaque = (voidpf)0;

    d_stream.next_in  = compr;
    d_stream.avail_in = 0;
    d_stream.next_out = uncompr;

    err = inflateInit(&d_stream);
    CHECK_ERR(err, "inflateInit");

    while (d_stream.total_out < uncomprLen && d_stream.total_in < comprLen) {
        d_stream.avail_in = d_stream.avail_out = 1; /* force small buffers */
        err = inflate(&d_stream, Z_NO_FLUSH);
        if (err == Z_STREAM_END) break;
        CHECK_ERR(err, "inflate");
    }

    err = inflateEnd(&d_stream);
    CHECK_ERR(err, "inflateEnd");

    if (strcmp((char*)uncompr, hello)) {
        fprintf(stderr, "bad inflate\n");
        exit(1);
    } else {
        printf("inflate(): %s\n", (char *)uncompr);
    }
}

/* ===========================================================================
 * Test deflate() with large buffers and dynamic change of compression level
 */
static void test_large_deflate(Byte *compr, uLong comprLen, Byte *uncompr,
                        uLong uncomprLen) {
    z_stream c_stream; /* compression stream */
    int err;

    c_stream.zalloc = zalloc;
    c_stream.zfree = zfree;
    c_stream.opaque = (voidpf)0;

    err = deflateInit(&c_stream, Z_BEST_SPEED);
    CHECK_ERR(err, "deflateInit");

    c_stream.next_out = compr;
    c_stream.avail_out = (uInt)comprLen;

    /* At this point, uncompr is still mostly zeroes, so it should compress
     * very well:
     */
    c_stream.next_in = uncompr;
    c_stream.avail_in = (uInt)uncomprLen;
    err = deflate(&c_stream, Z_NO_FLUSH);
    CHECK_ERR(err, "deflate");
    if (c_stream.avail_in != 0) {
        fprintf(stderr, "deflate not greedy\n");
        exit(1);
    }

    /* Feed in already compressed data and switch to no compression: */
    deflateParams(&c_stream, Z_NO_COMPRESSION, Z_DEFAULT_STRATEGY);
    c_stream.next_in = compr;
    c_stream.avail_in = (uInt)uncomprLen/2;
    err = deflate(&c_stream, Z_NO_FLUSH);
    CHECK_ERR(err, "deflate");

    /* Switch back to compressing mode: */
    deflateParams(&c_stream, Z_BEST_COMPRESSION, Z_FILTERED);
    c_stream.next_in = uncompr;
    c_stream.avail_in = (uInt)uncomprLen;
    err = deflate(&c_stream, Z_NO_FLUSH);
    CHECK_ERR(err, "deflate");

    err = deflate(&c_stream, Z_FINISH);
    if (err != Z_STREAM_END) {
        fprintf(stderr, "deflate should report Z_STREAM_END\n");
        exit(1);
    }
    err = deflateEnd(&c_stream);
    CHECK_ERR(err, "deflateEnd");
}

/* ===========================================================================
 * Test inflate() with large buffers
 */
static void test_large_inflate(Byte *compr, uLong comprLen, Byte *uncompr,
                        uLong uncomprLen) {
    int err;
    z_stream d_stream; /* decompression stream */

    strcpy((char*)uncompr, "garbage");

    d_stream.zalloc = zalloc;
    d_stream.zfree = zfree;
    d_stream.opaque = (voidpf)0;

    d_stream.next_in  = compr;
    d_stream.avail_in = (uInt)comprLen;

    err = inflateInit(&d_stream);
    CHECK_ERR(err, "inflateInit");

    for (;;) {
        d_stream.next_out = uncompr;            /* discard the output */
        d_stream.avail_out = (uInt)uncomprLen;
        err = inflate(&d_stream, Z_NO_FLUSH);
        if (err == Z_STREAM_END) break;
        CHECK_ERR(err, "large inflate");
    }

    err = inflateEnd(&d_stream);
    CHECK_ERR(err, "inflateEnd");

    if (d_stream.total_out != 2*uncomprLen + uncomprLen/2) {
        fprintf(stderr, "bad large inflate: %lu\n", d_stream.total_out);
        exit(1);
    } else {
        printf("large_inflate(): OK\n");
    }
}

/* ===========================================================================
 * Test deflate() with full flush
 */
static void test_flush(Byte *compr, uLong *comprLen) {
    z_stream c_stream; /* compression stream */
    int err;
    uInt len = (uInt)strlen(hello)+1;

    c_stream.zalloc = zalloc;
    c_stream.zfree = zfree;
    c_stream.opaque = (voidpf)0;

    err = deflateInit(&c_stream, Z_DEFAULT_COMPRESSION);
    CHECK_ERR(err, "deflateInit");

    c_stream.next_in  = (z_const unsigned char *)hello;
    c_stream.next_out = compr;
    c_stream.avail_in = 3;
    c_stream.avail_out = (uInt)*comprLen;
    err = deflate(&c_stream, Z_FULL_FLUSH);
    CHECK_ERR(err, "deflate");

    compr[3]++; /* force an error in first compressed block */
    c_stream.avail_in = len - 3;

    err = deflate(&c_stream, Z_FINISH);
    if (err != Z_STREAM_END) {
        CHECK_ERR(err, "deflate");
    }
    err = deflateEnd(&c_stream);
    CHECK_ERR(err, "deflateEnd");

    *comprLen = c_stream.total_out;
}

/* ===========================================================================
 * Test inflateSync()
 */
static void test_sync(Byte *compr, uLong comprLen, Byte *uncompr,
                      uLong uncomprLen) {
    int err;
    z_stream d_stream; /* decompression stream */

    strcpy((char*)uncompr, "garbage");

    d_stream.zalloc = zalloc;
    d_stream.zfree = zfree;
    d_stream.opaque = (voidpf)0;

    d_stream.next_in  = compr;
    d_stream.avail_in = 2; /* just read the zlib header */

    err = inflateInit(&d_stream);
    CHECK_ERR(err, "inflateInit");

    d_stream.next_out = uncompr;
    d_stream.avail_out = (uInt)uncomprLen;

    err = inflate(&d_stream, Z_NO_FLUSH);
    CHECK_ERR(err, "inflate");

    d_stream.avail_in = (uInt)comprLen-2;   /* read all compressed data */
    err = inflateSync(&d_stream);           /* but skip the damaged part */
    CHECK_ERR(err, "inflateSync");

    err = inflate(&d_stream, Z_FINISH);
    if (err != Z_STREAM_END) {
        fprintf(stderr, "inflate should report Z_STREAM_END\n");
        exit(1);
    }
    err = inflateEnd(&d_stream);
    CHECK_ERR(err, "inflateEnd");

    printf("after inflateSync(): hel%s\n", (char *)uncompr);
}

/* ===========================================================================
 * Test deflate() with preset dictionary
 */
static void test_dict_deflate(Byte *compr, uLong comprLen) {
    z_stream c_stream; /* compression stream */
    int err;

    c_stream.zalloc = zalloc;
    c_stream.zfree = zfree;
    c_stream.opaque = (voidpf)0;

    err = deflateInit(&c_stream, Z_BEST_COMPRESSION);
    CHECK_ERR(err, "deflateInit");

    err = deflateSetDictionary(&c_stream,
                (const Bytef*)dictionary, (int)sizeof(dictionary));
    CHECK_ERR(err, "deflateSetDictionary");

    dictId = c_stream.adler;
    c_stream.next_out = compr;
    c_stream.avail_out = (uInt)comprLen;

    c_stream.next_in = (z_const unsigned char *)hello;
    c_stream.avail_in = (uInt)strlen(hello)+1;

    err = deflate(&c_stream, Z_FINISH);
    if (err != Z_STREAM_END) {
        fprintf(stderr, "deflate should report Z_STREAM_END\n");
        exit(1);
    }
    err = deflateEnd(&c_stream);
    CHECK_ERR(err, "deflateEnd");
}

/* ===========================================================================
 * Test inflate() with a preset dictionary
 */
static void test_dict_inflate(Byte *compr, uLong comprLen, Byte *uncompr,
                       uLong uncomprLen) {
    int err;
    z_stream d_stream; /* decompression stream */

    strcpy((char*)uncompr, "garbage");

    d_stream.zalloc = zalloc;
    d_stream.zfree = zfree;
    d_stream.opaque = (voidpf)0;

    d_stream.next_in  = compr;
    d_stream.avail_in = (uInt)comprLen;

    err = inflateInit(&d_stream);
    CHECK_ERR(err, "inflateInit");

    d_stream.next_out = uncompr;
    d_stream.avail_out = (uInt)uncomprLen;

    for (;;) {
        err = inflate(&d_stream, Z_NO_FLUSH);
        if (err == Z_STREAM_END) break;
        if (err == Z_NEED_DICT) {
            if (d_stream.adler != dictId) {
                fprintf(stderr, "unexpected dictionary");
                exit(1);
            }
            err = inflateSetDictionary(&d_stream, (const Bytef*)dictionary,
                                       (int)sizeof(dictionary));
        }
        CHECK_ERR(err, "inflate with dict");
    }

    err = inflateEnd(&d_stream);
    CHECK_ERR(err, "inflateEnd");

    if (strcmp((char*)uncompr, hello)) {
        fprintf(stderr, "bad inflate with dict\n");
        exit(1);
    } else {
        printf("inflate with dictionary: %s\n", (char *)uncompr);
    }
}

/* ===========================================================================
 * Fill buf[0..len-1] with pseudo-random bytes from seed. Use Melissa O'Neil's
 * single-sequence 32-bit PCG.
 */
static void fill_random(unsigned char *buf, z_size_t len, unsigned long seed) {
    seed = ((seed + 2891336453UL) * 747796405UL + 2891336453UL) & 0xffffffffUL;
    while (len--) {
        unsigned long was = seed;
        seed = (seed * 747796405UL + 2891336453UL) & 0xffffffffUL;
        *buf++ = (unsigned char)(((was >> 11) ^ was) >> ((was >> 30) + 11));
    }
}

/* ===========================================================================
 * Check a calculated check value against the expected one, and exit if they
 * differ, reporting where in the test vector it failed.
 */
static void check_value(const char *what, uLong got, uLong want,
                        unsigned long init, z_size_t off, z_size_t len) {
    if (got != want) {
        fprintf(stderr, "%s error: init %08lx offset %lu length %lu: "
                "%08lx should be %08lx\n", what, init, (unsigned long)off,
                (unsigned long)len, got, want);
        exit(1);
    }
}

/* ===========================================================================
 * Test crc32() and crc32_z() against a bit-at-a-time CRC, for every length
 * to 600 at every offset from 0 to 15, which covers the short-length paths,
 * the x86 PCLMULQDQ and ymm length changes at 16, 64, and 256, the alignment
 * and word-at-a-time steps of every method, and around the lengths where the
 * methods change, including the three-way batches of the ARM instructions at
 * multiples of three times the batch sizes, at a few offsets. Also check
 * computing a CRC in pieces, crc32_combine(), and crc32_combine_gen() with
 * crc32_combine_op().
 */
#define CRC_POLY 0xedb88320
#define CRC_MAX ((z_size_t)1 << 20)
static void test_crc32(void) {
    static const unsigned long init[] = {0, 0x9abcdef0, 0xffffffff};
    static const unsigned batch[] = {464, 976, 2000, 3920, 8016, 16208,
                                     32592};
    static const z_size_t big[] = {65535, 65536, 65537, 131072 + 5,
                                   CRC_MAX - 1, CRC_MAX};
    static const z_size_t offs[] = {0, 1, 5, 7, 8, 13};
    unsigned char *buf;
    z_size_t *len, n, k, i, j, off, last;
    unsigned long reg, c;
    int b;
    unsigned m, d;
    uLong a, op;

    buf = (unsigned char *)malloc(CRC_MAX + 16);
    len = (z_size_t *)malloc(1024 * sizeof(z_size_t));
    if (buf == Z_NULL || len == Z_NULL) {
        printf("out of memory\n");
        exit(1);
    }
    fill_random(buf, CRC_MAX + 16, 1);

    /* every length to 600 at every offset to 15 */
    for (i = 0; i < 3; i++)
        for (off = 0; off < 16; off++) {
            reg = init[i] ^ 0xffffffff;
            for (n = 0; ; n++) {
                c = reg ^ 0xffffffff;
                check_value("crc32_z", crc32_z(init[i], buf + off, n), c,
                            init[i], off, n);
                check_value("crc32", crc32(init[i], buf + off, (uInt)n), c,
                            init[i], off, n);
                if (n == 600)
                    break;
                reg ^= buf[off + n];
                for (b = 0; b < 8; b++)
                    reg = reg & 1 ? (reg >> 1) ^ CRC_POLY : reg >> 1;
            }
        }

    /* lengths near the method changes, and long lengths, in order */
    k = 0;
    for (d = 0; d <= 18; d++)
        len[k++] = 1392 - 9 + d;
    for (j = sizeof(batch) / sizeof(batch[0]); j--;)
        for (m = 3; m <= 6; m += 3)
            for (d = 0; d <= 18; d++)
                len[k++] = (z_size_t)batch[j] * m - 9 + d;
    for (j = 0; j < sizeof(big) / sizeof(big[0]); j++)
        len[k++] = big[j];
    for (i = 1; i < k; i++)
        for (j = i; j && len[j - 1] > len[j]; j--) {
            n = len[j];
            len[j] = len[j - 1];
            len[j - 1] = n;
        }
    for (i = 0; i < sizeof(offs) / sizeof(offs[0]); i++) {
        off = offs[i];
        reg = init[i % 3] ^ 0xffffffff;
        last = 0;
        for (j = 0; j < k; j++) {
            for (n = last; n < len[j]; n++) {
                reg ^= buf[off + n];
                for (b = 0; b < 8; b++)
                    reg = reg & 1 ? (reg >> 1) ^ CRC_POLY : reg >> 1;
            }
            last = len[j];
            check_value("crc32_z", crc32_z(init[i % 3], buf + off, last),
                        reg ^ 0xffffffff, init[i % 3], off, last);
        }
    }

    /* pieces of varied lengths, and combinations */
    c = crc32_z(0, buf, CRC_MAX);
    a = crc32(0, Z_NULL, 0);
    for (off = 0, i = 0; off < CRC_MAX; off += n, i++) {
        n = 1 + (i * 7919) % 5000;
        if (n > CRC_MAX - off)
            n = CRC_MAX - off;
        a = crc32_z(a, buf + off, n);
    }
    check_value("crc32_z pieces", a, c, 0, 0, CRC_MAX);
    for (n = 0; n <= 70000; n += n < 100 ? 1 : 6997) {
        a = crc32_combine(crc32_z(0, buf, CRC_MAX - n),
                          crc32_z(0, buf + CRC_MAX - n, n), (z_off_t)n);
        check_value("crc32_combine", a, c, 0, CRC_MAX - n, n);
        op = crc32_combine_gen((z_off_t)n);
        a = crc32_combine_op(crc32_z(0, buf, CRC_MAX - n),
                             crc32_z(0, buf + CRC_MAX - n, n), op);
        check_value("crc32_combine_op", a, c, 0, CRC_MAX - n, n);
    }
    check_value("crc32 of Z_NULL", crc32(0x1234, Z_NULL, 10), 0, 0x1234, 0,
                10);

    free(len);
    free(buf);
    printf("crc32 check ok\n");
}

/* ===========================================================================
 * Update the Adler-32 sums s[0] and s[1] with the bytes from buf[from] up to
 * buf[to - 1], a byte at a time. This is as simple as it gets.
 */
static void adler_bytes(unsigned long *s, const unsigned char *buf,
                        z_size_t from, z_size_t to) {
    while (from < to) {
        s[0] += buf[from++];
        if (s[0] >= 65521)
            s[0] -= 65521;
        s[1] += s[0];
        if (s[1] >= 65521)
            s[1] -= 65521;
    }
}

/* ===========================================================================
 * Test adler32() and adler32_z() against a byte-at-a-time Adler-32, for every
 * length to 600 at every offset from 0 to 15, around multiples of the block
 * lengths of the methods, and long lengths. Do those with pseudo-random data
 * as well as with all 0xff bytes, for the largest sums. Adler-32 is checked
 * with five starting values, including the largest valid sums, as well as sums
 * that are not valid, for which the result should still be reduced. Also check
 * computing an Adler-32 in pieces, and adler32_combine().
 */
#define ADLER_MAX ((z_size_t)1 << 20)
static void test_adler32(void) {
    static const unsigned long init[] = {1, 0x9abcdef0, 0xfff0fff0,
                                         0xfffffff0, 0xffffffff};
    static const unsigned block[] = {4096, 4112, 5376, 5504, 5536, 5552,
                                     8192};
    static const z_size_t big[] = {65535, 65536, 65537, 131072 + 5,
                                   ADLER_MAX - 1, ADLER_MAX};
    static const z_size_t offs[] = {0, 1, 5, 7, 8, 13, 15};
    unsigned char *buf, *data;
    z_size_t *len, n, k, i, j, off, last;
    unsigned long s[2], a, c;
    unsigned m, d, ff;

    buf = (unsigned char *)malloc(2 * (ADLER_MAX + 16));
    len = (z_size_t *)malloc(1024 * sizeof(z_size_t));
    if (buf == Z_NULL || len == Z_NULL) {
        printf("out of memory\n");
        exit(1);
    }
    fill_random(buf, ADLER_MAX + 16, 2);
    memset(buf + ADLER_MAX + 16, 0xff, ADLER_MAX + 16);

    /* every length to 600 at every offset to 15 */
    for (ff = 0; ff < 2; ff++) {
        data = buf + ff * (ADLER_MAX + 16);
        for (i = 0; i < 5; i++)
            for (off = 0; off < 16; off++) {
                s[0] = (init[i] & 0xffff) % 65521;
                s[1] = (init[i] >> 16) % 65521;
                for (n = 0;; n++) {
                    c = s[0] | (s[1] << 16);
                    check_value("adler32_z",
                                adler32_z(init[i], data + off, n), c,
                                init[i], off, n);
                    check_value("adler32",
                                adler32(init[i], data + off, (uInt)n), c,
                                init[i], off, n);
                    if (n == 600)
                        break;
                    adler_bytes(s, data + off, n, n + 1);
                }
            }
    }

    /* lengths near multiples of the blocks, and long lengths, in order */
    k = 0;
    for (j = 0; j < sizeof(block) / sizeof(block[0]); j++)
        for (m = 1; m <= 3; m++)
            for (d = 0; d <= 34; d++)
                len[k++] = (z_size_t)block[j] * m - 17 + d;
    for (j = 0; j < sizeof(big) / sizeof(big[0]); j++)
        len[k++] = big[j];
    for (i = 1; i < k; i++)         /* insertion sort */
        for (j = i; j && len[j - 1] > len[j]; j--) {
            n = len[j];
            len[j] = len[j - 1];
            len[j - 1] = n;
        }
    for (ff = 0; ff < 2; ff++) {
        data = buf + ff * (ADLER_MAX + 16);
        for (i = 0; i < sizeof(offs) / sizeof(offs[0]); i++) {
            off = offs[i];
            a = init[(i + ff) % 5];
            s[0] = (a & 0xffff) % 65521;
            s[1] = (a >> 16) % 65521;
            last = 0;
            for (j = 0; j < k; j++) {
                adler_bytes(s, data + off, last, len[j]);
                last = len[j];
                check_value("adler32_z", adler32_z(a, data + off, last),
                            s[0] | (s[1] << 16), a, off, last);
            }
        }
    }

    /* pieces of varied lengths, and combinations */
    c = adler32_z(1, buf, ADLER_MAX);
    a = adler32(0, Z_NULL, 0);
    for (off = 0, i = 0; off < ADLER_MAX; off += n, i++) {
        n = 1 + (i * 7919) % 5000;
        if (n > ADLER_MAX - off)
            n = ADLER_MAX - off;
        a = adler32_z(a, buf + off, n);
    }
    check_value("adler32_z pieces", a, c, 1, 0, ADLER_MAX);
    for (n = 0; n <= 70000; n += n < 100 ? 1 : 6997) {
        a = adler32_combine(adler32_z(1, buf, ADLER_MAX - n),
                            adler32_z(1, buf + ADLER_MAX - n, n),
                            (z_off_t)n);
        check_value("adler32_combine", a, c, 1, ADLER_MAX - n, n);
    }
    check_value("adler32 of Z_NULL", adler32(0x1234, Z_NULL, 10), 1, 0x1234,
                0, 10);

    free(len);
    free(buf);
    printf("adler32 check ok\n");
}

/* ===========================================================================
 * Usage:  example [output.gz  [input.gz]]
 */

/* Names of the bits of zlibCompileFlags() from bit 8 up, for show_flags(). */
static const struct {
    unsigned bit;
    const char *name;
} flag_names[] = {
    {8, "ZLIB_DEBUG"},
    {9, "ASM code (ASMV or ASMINF)"},
    {10, "ZLIB_WINAPI calling convention"},
    {12, "BUILDFIXED"},
    {13, "DYNAMIC_CRC_TABLE"},
    {14, "adler32 vector code compiled in"},
    {15, "crc32 hardware code compiled in"},
    {16, "NO_GZCOMPRESS"},
    {17, "NO_GZIP"},
    {20, "PKZIP_BUG_WORKAROUND"},
    {21, "FASTEST"},
    {24, "s* sprintf variant (20 arguments at most)"},
    {25, "*printf sprintf variant (gzprintf() not secure)"},
    {26, "void sprintf variant (inferred string length)"},
    {27, "gzprintf() not present"}
};

/* Print the four type sizes in flags, then each bit set from bit 8 up. Bits
   that are 0 are not printed. */
static void show_flags(uLong flags) {
    static const char *sizes[] = {"16 bits", "32 bits", "64 bits", "other"};
    static const char *types[] = {"uInt", "uLong", "voidpf", "z_off_t"};
    unsigned i, bit, k;
    const char *name;

    for (i = 0; i < 4; i++)
        printf("  %s: %s\n", types[i], sizes[(flags >> (2 * i)) & 3]);
    for (bit = 8; bit < 32; bit++) {
        if (((flags >> bit) & 1) == 0)
            continue;
        name = "reserved";
        for (k = 0; k < sizeof(flag_names) / sizeof(flag_names[0]); k++)
            if (flag_names[k].bit == bit)
                name = flag_names[k].name;
        printf("  %s\n", name);
    }
}

int main(int argc, char *argv[]) {
    Byte *compr, *uncompr;
    uLong uncomprLen = 20000;
    uLong comprLen = 3 * uncomprLen;
    uLong flags;
    static const char* myVersion = ZLIB_VERSION;

    if (zlibVersion()[0] != myVersion[0]) {
        fprintf(stderr, "incompatible zlib version\n");
        exit(1);

    } else if (strcmp(zlibVersion(), ZLIB_VERSION) != 0) {
        fprintf(stderr, "warning: different zlib version linked: %s\n",
                zlibVersion());
    }

    flags = zlibCompileFlags();
    printf("zlib version %s = 0x%04x\n",
            ZLIB_VERSION, (unsigned)ZLIB_VERNUM);
    printf("Compile flags:\n");
    show_flags(flags);
    test_adler32();
    test_crc32();

    compr    = (Byte*)calloc((uInt)comprLen, 1);
    uncompr  = (Byte*)calloc((uInt)uncomprLen, 1);
    /* compr and uncompr are cleared to avoid reading uninitialized
     * data and to ensure that uncompr compresses well.
     */
    if (compr == Z_NULL || uncompr == Z_NULL) {
        printf("out of memory\n");
        exit(1);
    }

#ifdef Z_SOLO
    (void)argc;
    (void)argv;
#else
    test_compress(compr, comprLen, uncompr, uncomprLen);

    test_gzio((argc > 1 ? argv[1] : TESTFILE),
              uncompr, uncomprLen);

    test_gzio_setparams((argc > 1 ? argv[1] : TESTFILE));
#endif

    test_deflate(compr, comprLen);
    test_inflate(compr, comprLen, uncompr, uncomprLen);

    test_large_deflate(compr, comprLen, uncompr, uncomprLen);
    test_large_inflate(compr, comprLen, uncompr, uncomprLen);

    test_flush(compr, &comprLen);
    test_sync(compr, comprLen, uncompr, uncomprLen);
    comprLen = 3 * uncomprLen;

    test_dict_deflate(compr, comprLen);
    test_dict_inflate(compr, comprLen, uncompr, uncomprLen);

    free(compr);
    free(uncompr);

    return 0;
}
