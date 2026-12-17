/* Unit tests for games/bayonetta2/runtime/cpk_extract.h (CRI CPK @UTF parser + CRILAYLA decompressor).
 * Run with no arguments for synthetic tests (CI), or pass a path to Bayonetta 2's data000.cpk to also verify real extraction. */
#include "cpk_extract.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define vks_test_seek _fseeki64
#else
#define vks_test_seek fseeko
#endif

/* Tiny backwards bitstream writer for building synthetic CRILAYLA test payloads. */
typedef struct {
    uint8_t bytes[4096];
    size_t len;
    uint8_t cur;
    int bits;
} BitW;

static void bw_put(BitW *w, uint32_t val, int n) {
    for (int i = n - 1; i >= 0; i--) {
        w->cur = (uint8_t)((w->cur << 1) | ((val >> i) & 1u));
        if (++w->bits == 8) {
            assert(w->len < sizeof w->bytes);
            w->bytes[w->len++] = w->cur;
            w->cur = 0;
            w->bits = 0;
        }
    }
}

static size_t bw_finish_reversed(BitW *w, uint8_t *dst) {
    if (w->bits > 0) {
        w->cur = (uint8_t)(w->cur << (8 - w->bits));
        w->bytes[w->len++] = w->cur;
        w->cur = 0;
        w->bits = 0;
    }
    /* CRILAYLA reads bytes from high index down to 16, MSB first inside each byte. */
    for (size_t i = 0; i < w->len; i++) dst[i] = w->bytes[w->len - 1 - i];
    return w->len;
}

static void put_be16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put_be32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void put_be64(uint8_t *p, uint64_t v) { put_be32(p, (uint32_t)(v >> 32)); put_be32(p + 4, (uint32_t)v); }
static void put_le32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void put_le64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }

static void test_crilayla_literals_and_backrefs(void) {
    /* Build an expected uncompressed buffer: 0x100-byte raw header + 320-byte body.
     * Body decoded backwards (from end towards 0x100):
     *   - 4 literals at the very end: 0xAA, 0xBB, 0xCC, 0xDD  (at out[total-1..total-4])
     *   - Backref of distance 3 (raw=0), length 3 (2-bit extra = 0)
     *   - Long overlapping RLE backref of distance 3 (raw=0), length 313:
     *       3 + 3 (2-bit max) + 7 (3-bit max) + 31 (5-bit max) + 255 (8-bit max) + 14 = 313!
     * Total body = 4 + 3 + 313 = 320 bytes. */
    const uint32_t body_len = 320;
    const size_t total = 0x100 + body_len;
    uint8_t expected[0x100 + 320];
    for (size_t i = 0; i < 0x100; i++) expected[i] = (uint8_t)(i ^ 0x5A);

    size_t pos = total;
    expected[--pos] = 0xAA;
    expected[--pos] = 0xBB;
    expected[--pos] = 0xCC;
    expected[--pos] = 0xDD;
    for (int k = 0; k < 3; k++) { pos--; expected[pos] = expected[pos + 3]; }
    for (int k = 0; k < 313; k++) { pos--; expected[pos] = expected[pos + 3]; }
    assert(pos == 0x100);

    BitW bw;
    memset(&bw, 0, sizeof bw);
    /* 4 literals */
    bw_put(&bw, 0, 1); bw_put(&bw, 0xAA, 8);
    bw_put(&bw, 0, 1); bw_put(&bw, 0xBB, 8);
    bw_put(&bw, 0, 1); bw_put(&bw, 0xCC, 8);
    bw_put(&bw, 0, 1); bw_put(&bw, 0xDD, 8);
    /* Short backref: dist=3 (raw=0), len=3 (extra 2-bit = 0) */
    bw_put(&bw, 1, 1); bw_put(&bw, 0, 13); bw_put(&bw, 0, 2);
    /* Long backref: dist=3 (raw=0), len=313 = 3+3+7+31+255+14 */
    bw_put(&bw, 1, 1); bw_put(&bw, 0, 13);
    bw_put(&bw, 3, 2);
    bw_put(&bw, 7, 3);
    bw_put(&bw, 31, 5);
    bw_put(&bw, 255, 8);
    bw_put(&bw, 14, 8);

    uint8_t comp[16 + 4096 + 0x100];
    size_t bs_len = bw_finish_reversed(&bw, comp + 16);
    memcpy(comp, "CRILAYLA", 8);
    put_le32(comp + 8, body_len);
    put_le32(comp + 12, (uint32_t)bs_len);
    memcpy(comp + 16 + bs_len, expected, 0x100);

    uint8_t *out = NULL;
    size_t out_len = 0;
    int ok = vks_crilayla_decompress(comp, 16 + bs_len + 0x100, &out, &out_len);
    assert(ok == 1);
    assert(out_len == total);
    assert(memcmp(out, expected, total) == 0);
    free(out);

    /* Reject malformed inputs */
    assert(vks_crilayla_decompress(comp, 16 + bs_len + 0x80, &out, &out_len) == 0); /* truncated raw header */
    comp[0] = 'X';
    assert(vks_crilayla_decompress(comp, 16 + bs_len + 0x100, &out, &out_len) == 0); /* bad magic */
    comp[0] = 'C';
    put_le32(comp + 8, body_len + 10); /* asks for more bytes than bitstream provides */
    assert(vks_crilayla_decompress(comp, 16 + bs_len + 0x100, &out, &out_len) == 0);
}

static void test_cpk_utf_and_toc(void) {
    /* Synthetic CPK header packet with constant ContentOffset and per-row TocOffset/TocSize. */
    uint8_t cpk[512];
    memset(cpk, 0, sizeof cpk);
    const char *strs = "\0TocOffset\0TocSize\0ContentOffset";
    /* String offsets: ""=0, "TocOffset"=1, "TocSize"=11, "ContentOffset"=19 */
    const size_t str_len = 33;
    uint8_t *u = cpk + 16;
    memcpy(u, "@UTF", 4);
    /* Schema starts at u+32:
     *   col 0: TocOffset     (0x56 = per-row u64)   -> 5 bytes
     *   col 1: TocSize       (0x56 = per-row u64)   -> 5 bytes
     *   col 2: ContentOffset (0x36 = const u64)     -> 5 + 8 = 13 bytes
     * Total schema = 23 bytes -> rows at 32+23 = 55 (rel to u+8: 47), row_len = 16, 1 row -> strings at 71 (rel: 63) */
    uint32_t rows_off = 55 - 8;
    uint32_t str_off = 71 - 8;
    uint32_t data_off = (uint32_t)(str_off + str_len);
    uint32_t tsz = data_off;
    put_be32(u + 4, tsz);
    put_be32(u + 8, rows_off);
    put_be32(u + 12, str_off);
    put_be32(u + 16, data_off);
    put_be32(u + 20, 0);
    put_be16(u + 24, 3);
    put_be16(u + 26, 16);
    put_be32(u + 28, 1);

    size_t p = 32;
    u[p++] = 0x56; put_be32(u + p, 1); p += 4;
    u[p++] = 0x56; put_be32(u + p, 11); p += 4;
    u[p++] = 0x36; put_be32(u + p, 19); p += 4; put_be64(u + p, 75776); p += 8;
    assert(p == 55);
    put_be64(u + p, 2048); p += 8;
    put_be64(u + p, 4096); p += 8;
    assert(p == 71);
    memcpy(u + p, strs, str_len);

    memcpy(cpk, "CPK ", 4);
    put_le32(cpk + 4, 0);
    put_le64(cpk + 8, 8 + tsz);

    uint64_t toc_off = 0, toc_sz = 0, content_off = 0;
    assert(vks_cpk_parse_header(cpk, 16 + 8 + tsz, &toc_off, &toc_sz, &content_off) == 1);
    assert(toc_off == 2048 && toc_sz == 4096 && content_off == 75776);

    /* Synthetic TOC packet with 4 rows:
     *   0: "core" / "shader.dat"    (must be ignored: non-root DirName)
     *   1: ""     / "Shader.DAT"    (must match case-insensitively!)
     *   2: ""     / "other.dat"     (ignored)
     *   3: ""     / "shadereff.dat" (must match!) */
    uint8_t toc[1024];
    memset(toc, 0, sizeof toc);
    const char *tstrs = "\0DirName\0FileName\0FileSize\0ExtractSize\0FileOffset\0core\0Shader.DAT\0other.dat\0shadereff.dat";
    /* Offsets:
     *   ""=0, "DirName"=1, "FileName"=9, "FileSize"=18, "ExtractSize"=27, "FileOffset"=39,
     *   "core"=50, "Shader.DAT"=55, "other.dat"=66, "shadereff.dat"=76 (len 90) */
    const size_t tstr_len = 90;
    u = toc + 16;
    memcpy(u, "@UTF", 4);
    /* 5 per-row columns: DirName (0x5A,4), FileName (0x5A,4), FileSize (0x54,4), ExtractSize (0x54,4), FileOffset (0x56,8) => row_len = 24
     * Schema = 5 * 5 = 25 bytes -> rows at 32+25 = 57 (rel 49), 4 rows = 96 bytes -> strings at 153 (rel 145) */
    rows_off = 57 - 8;
    str_off = 153 - 8;
    data_off = (uint32_t)(str_off + tstr_len);
    tsz = data_off;
    put_be32(u + 4, tsz);
    put_be32(u + 8, rows_off);
    put_be32(u + 12, str_off);
    put_be32(u + 16, data_off);
    put_be32(u + 20, 0);
    put_be16(u + 24, 5);
    put_be16(u + 26, 24);
    put_be32(u + 28, 4);

    p = 32;
    u[p++] = 0x5A; put_be32(u + p, 1); p += 4;
    u[p++] = 0x5A; put_be32(u + p, 9); p += 4;
    u[p++] = 0x54; put_be32(u + p, 18); p += 4;
    u[p++] = 0x54; put_be32(u + p, 27); p += 4;
    u[p++] = 0x56; put_be32(u + p, 39); p += 4;
    assert(p == 57);
    /* row 0 */
    put_be32(u + p, 50); put_be32(u + p + 4, 55); put_be32(u + p + 8, 100); put_be32(u + p + 12, 200); put_be64(u + p + 16, 1000); p += 24;
    /* row 1 */
    put_be32(u + p, 0);  put_be32(u + p + 4, 55); put_be32(u + p + 8, 1234); put_be32(u + p + 12, 5678); put_be64(u + p + 16, 2000); p += 24;
    /* row 2 */
    put_be32(u + p, 0);  put_be32(u + p + 4, 66); put_be32(u + p + 8, 500); put_be32(u + p + 12, 500); put_be64(u + p + 16, 3000); p += 24;
    /* row 3 */
    put_be32(u + p, 0);  put_be32(u + p + 4, 76); put_be32(u + p + 8, 4321); put_be32(u + p + 12, 9999); put_be64(u + p + 16, 4000); p += 24;
    assert(p == 153);
    memcpy(u + p, tstrs, tstr_len);

    memcpy(toc, "TOC ", 4);
    put_le32(toc + 4, 0);
    put_le64(toc + 8, 8 + tsz);

    static const char *const want[3] = {"shader.dat", "shader2.dat", "shadereff.dat"};
    VksCpkEntry out[3];
    int n = vks_cpk_find_root_files(toc, 16 + 8 + tsz, 2048, want, 3, out);
    assert(n == 2);
    assert(strcmp(out[0].name, "shader.dat") == 0);
    assert(out[0].offset == 2048 + 2000 && out[0].file_size == 1234 && out[0].extract_size == 5678);
    assert(strcmp(out[1].name, "shadereff.dat") == 0);
    assert(out[1].offset == 2048 + 4000 && out[1].file_size == 4321 && out[1].extract_size == 9999);

    /* Reject bad magic */
    toc[0] = 'X';
    assert(vks_cpk_find_root_files(toc, 16 + 8 + tsz, 2048, want, 3, out) == -1);
}

static void test_real_cpk(const char *path) {
    FILE *fp = fopen(path, "rb");
    assert(fp != NULL);
    uint8_t head[16];
    assert(fread(head, 1, 16, fp) == 16);
    uint64_t pkt_sz = vks_le64(head + 8);
    uint8_t *pkt = (uint8_t *)malloc((size_t)(16 + pkt_sz));
    assert(pkt != NULL);
    memcpy(pkt, head, 16);
    assert(fread(pkt + 16, 1, (size_t)pkt_sz, fp) == (size_t)pkt_sz);
    uint64_t toc_off = 0, toc_sz = 0, content_off = 0;
    assert(vks_cpk_parse_header(pkt, (size_t)(16 + pkt_sz), &toc_off, &toc_sz, &content_off) == 1);
    free(pkt);

    uint8_t *toc = (uint8_t *)malloc((size_t)toc_sz);
    assert(toc != NULL);
    assert(vks_test_seek(fp, (long long)toc_off, SEEK_SET) == 0);
    assert(fread(toc, 1, (size_t)toc_sz, fp) == (size_t)toc_sz);
    uint64_t base_off = (!content_off || toc_off < content_off) ? toc_off : content_off;
    static const char *const want[3] = {"shader.dat", "shader2.dat", "shadereff.dat"};
    VksCpkEntry entries[3];
    int n = vks_cpk_find_root_files(toc, (size_t)toc_sz, base_off, want, 3, entries);
    free(toc);
    assert(n == 3);

    uint32_t total_entries = 0;
    for (int i = 0; i < n; i++) {
        uint8_t *raw = (uint8_t *)malloc((size_t)entries[i].file_size);
        assert(raw != NULL);
        assert(vks_test_seek(fp, (long long)entries[i].offset, SEEK_SET) == 0);
        assert(fread(raw, 1, (size_t)entries[i].file_size, fp) == (size_t)entries[i].file_size);
        uint8_t *dec = NULL;
        size_t dec_len = 0;
        assert(vks_crilayla_decompress(raw, (size_t)entries[i].file_size, &dec, &dec_len) == 1);
        assert(dec_len == entries[i].extract_size);
        assert(memcmp(dec, "DAT\0", 4) == 0);
        uint32_t cnt = vks_le32(dec + 4);
        total_entries += cnt;
        printf("  %s: %zu bytes, %u DAT entries\n", entries[i].name, dec_len, cnt);
        free(dec);
        free(raw);
    }
    fclose(fp);
    assert(total_entries == 2073);
}

int main(int argc, char **argv) {
    test_crilayla_literals_and_backrefs();
    test_cpk_utf_and_toc();
    if (argc > 1) test_real_cpk(argv[1]);
    printf("cpk_store_test: PASS\n");
    return 0;
}
