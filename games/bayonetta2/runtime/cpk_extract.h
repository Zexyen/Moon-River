/* CRI CPK (@UTF table) and CRILAYLA decompression helpers for extracting Bayonetta 2's shader archives
 * (shader.dat, shader2.dat, shadereff.dat) from data000.cpk into the Vulkan shader preparation store.
 * Pure C with no OS dependencies so it can be unit-tested standalone (tests/cpk_store_test.c). */
#ifndef VKS_CPK_EXTRACT_H
#define VKS_CPK_EXTRACT_H

#include <ctype.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline uint16_t vks_be16(const uint8_t *p) { return (uint16_t)((uint16_t)p[0] << 8 | p[1]); }
static inline uint32_t vks_be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static inline uint64_t vks_be64(const uint8_t *p) { return ((uint64_t)vks_be32(p) << 32) | vks_be32(p + 4); }
static inline uint32_t vks_le32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static inline uint64_t vks_le64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

static inline int vks_ascii_casecmp(const char *a, const char *b) {
    for (;; a++, b++) {
        int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
        if (ca != cb || !ca) return ca - cb;
    }
}

/* Decompresses a CRILAYLA-compressed buffer into a newly malloc'd buffer (*out_buf, *out_len).
 * Layout:
 *   +0x00: "CRILAYLA" (8 bytes)
 *   +0x08: u32 uncomp_size   (bytes decoded after the 0x100-byte raw header)
 *   +0x0C: u32 header_offset (offset from +0x10 to the 0x100-byte raw header; bitstream sits in [0x10, 0x10 + header_offset))
 * Returns 1 on success, 0 on any format or bounds error. */
static inline int vks_crilayla_decompress(const uint8_t *src, size_t src_len, uint8_t **out_buf, size_t *out_len) {
    *out_buf = NULL;
    *out_len = 0;
    if (!src || src_len < 16 || memcmp(src, "CRILAYLA", 8) != 0) return 0;
    uint32_t uncomp_size = vks_le32(src + 8);
    uint32_t header_offset = vks_le32(src + 12);
    if (uncomp_size > (256u << 20)) return 0;
    if ((uint64_t)16 + (uint64_t)header_offset + 0x100ull > (uint64_t)src_len) return 0;

    size_t total = (size_t)uncomp_size + 0x100u;
    uint8_t *out = (uint8_t *)malloc(total);
    if (!out) return 0;
    memcpy(out, src + 16 + header_offset, 0x100);

    size_t pos = 16 + (size_t)header_offset;
    uint32_t bit_buf = 0;
    int bit_cnt = 0;

#define VKS_GET_BITS(n, dst) do {                                   \
    int _need = (n);                                                \
    uint32_t _val = 0;                                              \
    while (_need > 0) {                                             \
        if (bit_cnt == 0) {                                         \
            if (pos <= 16) { free(out); return 0; }                 \
            bit_buf = src[--pos];                                   \
            bit_cnt = 8;                                            \
        }                                                           \
        int _take = _need < bit_cnt ? _need : bit_cnt;              \
        bit_cnt -= _take;                                           \
        _val = (_val << _take) | ((bit_buf >> bit_cnt) & ((1u << _take) - 1u)); \
        _need -= _take;                                             \
    }                                                               \
    (dst) = _val;                                                   \
} while (0)

    size_t out_pos = total;
    size_t written = 0;
    static const int extra_bits[3] = {2, 3, 5};
    while (written < uncomp_size) {
        uint32_t flag;
        VKS_GET_BITS(1, flag);
        if (flag == 0) {
            uint32_t byte_val;
            VKS_GET_BITS(8, byte_val);
            out[--out_pos] = (uint8_t)byte_val;
            written++;
        } else {
            uint32_t back_raw, length = 3;
            VKS_GET_BITS(13, back_raw);
            size_t back_off = (size_t)back_raw + 3u;
            int maxed = 1;
            for (int lv = 0; lv < 3; lv++) {
                uint32_t v;
                VKS_GET_BITS(extra_bits[lv], v);
                length += v;
                if (v != (1u << extra_bits[lv]) - 1u) { maxed = 0; break; }
            }
            if (maxed) {
                for (;;) {
                    uint32_t v;
                    VKS_GET_BITS(8, v);
                    length += v;
                    if (v != 0xFFu) break;
                    if (length > uncomp_size - written) { free(out); return 0; }
                }
            }
            if (length > uncomp_size - written) { free(out); return 0; }
            if (out_pos == 0 || back_off > total - (out_pos - 1)) { free(out); return 0; }
            for (uint32_t k = 0; k < length; k++) {
                out_pos--;
                out[out_pos] = out[out_pos + back_off];
                written++;
            }
        }
    }
#undef VKS_GET_BITS

    if (out_pos != 0x100) { free(out); return 0; }
    *out_buf = out;
    *out_len = total;
    return 1;
}

/* CRI @UTF table parser (big-endian schema & values). */
#define VKS_UTF_MAX_COLS 64

typedef struct {
    const char *name;
    uint8_t storage;      /* 0x10 null/zero, 0x30 constant, 0x50 per-row */
    uint8_t type;         /* 0/1 u8, 2/3 u16, 4/5 u32, 6/7 u64, 8 f32, 10 string, 11 data */
    uint32_t off;         /* byte offset in row (storage 0x50) or in table (storage 0x30) */
} VksUtfCol;

typedef struct {
    const uint8_t *buf;
    size_t table_end;     /* 8 + table_size, validated <= len */
    uint32_t rows_off;
    uint32_t str_off;
    uint32_t data_off;
    uint32_t row_len;
    uint32_t num_rows;
    uint16_t num_cols;
    VksUtfCol cols[VKS_UTF_MAX_COLS];
} VksUtf;

static inline uint32_t vks_utf_type_size(uint8_t t) {
    switch (t) {
    case 0: case 1: return 1;
    case 2: case 3: return 2;
    case 4: case 5: case 8: case 10: return 4;
    case 6: case 7: case 11: return 8;
    default: return 0;
    }
}

static inline const char *vks_utf_cstr(const VksUtf *u, uint32_t rel_off) {
    if ((uint64_t)u->str_off + rel_off >= u->table_end) return NULL;
    size_t start = (size_t)u->str_off + rel_off;
    const uint8_t *p = u->buf + start;
    const uint8_t *nul = (const uint8_t *)memchr(p, 0, u->table_end - start);
    return nul ? (const char *)p : NULL;
}

static inline int vks_utf_parse(const uint8_t *buf, size_t len, VksUtf *u) {
    memset(u, 0, sizeof *u);
    if (!buf || len < 32 || memcmp(buf, "@UTF", 4) != 0) return 0;
    uint32_t tsz = vks_be32(buf + 4);
    if (tsz < 24 || (uint64_t)8 + tsz > (uint64_t)len) return 0;
    u->buf = buf;
    u->table_end = (size_t)8 + tsz;
    uint32_t ro = vks_be32(buf + 8);
    uint32_t so = vks_be32(buf + 12);
    uint32_t doff = vks_be32(buf + 16);
    if ((uint64_t)8 + ro > u->table_end || (uint64_t)8 + so > u->table_end || (uint64_t)8 + doff > u->table_end) return 0;
    u->rows_off = 8 + ro;
    u->str_off = 8 + so;
    u->data_off = 8 + doff;
    u->num_cols = vks_be16(buf + 24);
    u->row_len = vks_be16(buf + 26);
    u->num_rows = vks_be32(buf + 28);
    if (u->num_cols > VKS_UTF_MAX_COLS) return 0;
    if ((uint64_t)u->rows_off + (uint64_t)u->num_rows * u->row_len > u->table_end) return 0;

    size_t pos = 32;
    uint32_t rpos = 0;
    for (uint16_t i = 0; i < u->num_cols; i++) {
        if (pos + 5 > u->table_end) return 0;
        uint8_t flags = buf[pos++];
        uint32_t name_off = vks_be32(buf + pos); pos += 4;
        const char *nm = vks_utf_cstr(u, name_off);
        if (!nm) return 0;
        uint8_t st = flags & 0xF0u, ct = flags & 0x0Fu;
        uint32_t csz = vks_utf_type_size(ct);
        if (!csz) return 0;
        u->cols[i].name = nm;
        u->cols[i].storage = st;
        u->cols[i].type = ct;
        if (st == 0x30u) {
            if (pos + csz > u->table_end) return 0;
            u->cols[i].off = (uint32_t)pos;
            pos += csz;
        } else if (st == 0x50u) {
            if (rpos + csz > u->row_len) return 0;
            u->cols[i].off = rpos;
            rpos += csz;
        } else if (st == 0x10u) {
            u->cols[i].off = 0;
        } else {
            return 0;
        }
    }
    return 1;
}

static inline const VksUtfCol *vks_utf_col(const VksUtf *u, const char *name) {
    for (uint16_t i = 0; i < u->num_cols; i++)
        if (!strcmp(u->cols[i].name, name)) return &u->cols[i];
    return NULL;
}

static inline int vks_utf_u64(const VksUtf *u, uint32_t row, const char *col, uint64_t *out) {
    *out = 0;
    if (row >= u->num_rows) return 0;
    const VksUtfCol *c = vks_utf_col(u, col);
    if (!c) return 0;
    if (c->storage == 0x10u) { *out = 0; return 1; }
    size_t at = c->storage == 0x30u ? c->off : (size_t)u->rows_off + (size_t)row * u->row_len + c->off;
    switch (c->type) {
    case 0: case 1: *out = u->buf[at]; return 1;
    case 2: case 3: *out = vks_be16(u->buf + at); return 1;
    case 4: case 5: *out = vks_be32(u->buf + at); return 1;
    case 6: case 7: *out = vks_be64(u->buf + at); return 1;
    default: return 0;
    }
}

static inline const char *vks_utf_str(const VksUtf *u, uint32_t row, const char *col) {
    if (row >= u->num_rows) return NULL;
    const VksUtfCol *c = vks_utf_col(u, col);
    if (!c || c->type != 10) return NULL;
    if (c->storage == 0x10u) return "";
    size_t at = c->storage == 0x30u ? c->off : (size_t)u->rows_off + (size_t)row * u->row_len + c->off;
    return vks_utf_cstr(u, vks_be32(u->buf + at));
}

typedef struct {
    char name[64];
    uint64_t offset;
    uint64_t file_size;
    uint64_t extract_size;
} VksCpkEntry;

static inline int vks_cpk_parse_header(const uint8_t *pkt, size_t len, uint64_t *toc_off, uint64_t *toc_size, uint64_t *content_off) {
    *toc_off = *toc_size = *content_off = 0;
    if (!pkt || len < 16 || memcmp(pkt, "CPK ", 4) != 0) return 0;
    uint64_t pkt_sz = vks_le64(pkt + 8);
    if (pkt_sz < 32 || pkt_sz > len - 16) return 0;
    VksUtf u;
    if (!vks_utf_parse(pkt + 16, (size_t)pkt_sz, &u) || u.num_rows < 1) return 0;
    if (!vks_utf_u64(&u, 0, "TocOffset", toc_off) || !vks_utf_u64(&u, 0, "TocSize", toc_size)) return 0;
    vks_utf_u64(&u, 0, "ContentOffset", content_off);
    return *toc_off > 0 && *toc_size >= 48;
}

/* Searches a CPK TOC packet ("TOC " + 12-byte header + @UTF) for root-directory files whose FileName matches any of
 * names[0..nnames-1] (case-insensitive). Returns the number of matched entries written into out[] (at most nnames). */
static inline int vks_cpk_find_root_files(const uint8_t *toc_pkt, size_t len, uint64_t base_off,
                                          const char *const *names, int nnames, VksCpkEntry *out) {
    if (!toc_pkt || len < 16 || memcmp(toc_pkt, "TOC ", 4) != 0) return -1;
    uint64_t pkt_sz = vks_le64(toc_pkt + 8);
    if (pkt_sz < 32 || pkt_sz > len - 16) return -1;
    VksUtf u;
    if (!vks_utf_parse(toc_pkt + 16, (size_t)pkt_sz, &u)) return -1;

    int found = 0;
    for (uint32_t r = 0; r < u.num_rows && found < nnames; r++) {
        const char *dir = vks_utf_str(&u, r, "DirName");
        const char *fn = vks_utf_str(&u, r, "FileName");
        if (!fn || (dir && dir[0] != '\0')) continue;
        int match = -1;
        for (int k = 0; k < nnames; k++) {
            if (vks_ascii_casecmp(fn, names[k]) == 0) { match = k; break; }
        }
        if (match < 0) continue;
        uint64_t foff = 0, fsz = 0, esz = 0;
        if (!vks_utf_u64(&u, r, "FileOffset", &foff) || !vks_utf_u64(&u, r, "FileSize", &fsz)) continue;
        vks_utf_u64(&u, r, "ExtractSize", &esz);
        int dup = 0;
        for (int j = 0; j < found; j++) if (!vks_ascii_casecmp(out[j].name, names[match])) { dup = 1; break; }
        if (dup) continue;
        snprintf(out[found].name, sizeof out[found].name, "%s", names[match]);
        out[found].offset = base_off + foff;
        out[found].file_size = fsz;
        out[found].extract_size = esz;
        found++;
    }
    return found;
}

#endif /* VKS_CPK_EXTRACT_H */
