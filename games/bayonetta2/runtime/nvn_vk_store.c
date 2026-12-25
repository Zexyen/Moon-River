/* Bayonetta 2 shader container store (included by affogato/runtime/nvn_vk_m4.c; not a build unit of its own).
 * Extracts the three PlatinumGames shader DAT archives (shader.dat, shader2.dat, shadereff.dat; 2,073 BNSH single-stage
 * containers in total) from data000.cpk into `dir`, decompressing CRILAYLA on the fly, so prep_main can translate and
 * compile every stage ahead of play. While a build is under way the folder holds "store_building.txt"; a start that
 * finds it builds again. */
#include "cpk_extract.h"

#define VKS_SOURCE_FILE "data000.cpk"

static void vks_mkdirs(const char *dir) {
    char tmp[400];
    snprintf(tmp, sizeof tmp, "%s", dir);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/' || *p == '\\') {
            if (p == tmp + 2 && tmp[1] == ':') continue;      /* Windows drive root "C:\" */
            char sep = *p;
            *p = '\0';
            CreateDirectoryA(tmp, NULL);
            *p = sep;
        }
    }
    CreateDirectoryA(tmp, NULL);
}

static int vks_build_pkz(const char *dir) {
    static const char *const want[3] = {"shader.dat", "shader2.dat", "shadereff.dat"};
    const char *rom = getenv("AG_ROMFS");
    char arc[400], mark[400], outpath[440];
    LARGE_INTEGER fq;
    QueryPerformanceFrequency(&fq);
    LONG64 t0 = tk();

    snprintf(arc, sizeof arc, "%s/%s", rom && rom[0] ? rom : "../romfs", VKS_SOURCE_FILE);
    FILE *fp = fopen(arc, "rb");
    if (!fp) {
        printf("nvn_vk_store: %s cannot be opened: no container store\n", arc);
        return 0;
    }

    uint8_t cpk_head[16];
    if (fread(cpk_head, 1, 16, fp) != 16 || memcmp(cpk_head, "CPK ", 4) != 0) {
        printf("nvn_vk_store: %s is not a CPK archive: no container store\n", arc);
        fclose(fp);
        return 0;
    }
    uint64_t pkt_sz = vks_le64(cpk_head + 8);
    if (pkt_sz < 32 || pkt_sz > (16ull << 20)) {
        printf("nvn_vk_store: %s has an invalid CPK header size (%llu): no container store\n", arc, (unsigned long long)pkt_sz);
        fclose(fp);
        return 0;
    }
    uint8_t *cpk_pkt = (uint8_t *)malloc((size_t)(16 + pkt_sz));
    if (!cpk_pkt) { fclose(fp); return 0; }
    memcpy(cpk_pkt, cpk_head, 16);
    if (fread(cpk_pkt + 16, 1, (size_t)pkt_sz, fp) != (size_t)pkt_sz) {
        printf("nvn_vk_store: %s CPK header truncated: no container store\n", arc);
        free(cpk_pkt); fclose(fp); return 0;
    }

    uint64_t toc_off = 0, toc_sz = 0, content_off = 0;
    if (!vks_cpk_parse_header(cpk_pkt, (size_t)(16 + pkt_sz), &toc_off, &toc_sz, &content_off) || toc_sz > (64ull << 20)) {
        printf("nvn_vk_store: %s CPK @UTF header could not be parsed: no container store\n", arc);
        free(cpk_pkt); fclose(fp); return 0;
    }
    free(cpk_pkt);

    uint8_t *toc_buf = (uint8_t *)malloc((size_t)toc_sz);
    if (!toc_buf) { fclose(fp); return 0; }
    if (_fseeki64(fp, (long long)toc_off, SEEK_SET) != 0 || fread(toc_buf, 1, (size_t)toc_sz, fp) != (size_t)toc_sz) {
        printf("nvn_vk_store: %s TOC could not be read at %llu: no container store\n", arc, (unsigned long long)toc_off);
        free(toc_buf); fclose(fp); return 0;
    }

    uint64_t base_off = (!content_off || toc_off < content_off) ? toc_off : content_off;
    VksCpkEntry entries[3];
    int nfound = vks_cpk_find_root_files(toc_buf, (size_t)toc_sz, base_off, want, 3, entries);
    free(toc_buf);
    if (nfound <= 0) {
        printf("nvn_vk_store: no shader DAT archives found in %s TOC: no container store\n", arc);
        fclose(fp); return 0;
    }

    vks_mkdirs(dir);
    snprintf(mark, sizeof mark, "%s/store_building.txt", dir);
    {
        FILE *mf = fopen(mark, "wb");
        if (!mf) {
            printf("nvn_vk_store: the folder %s cannot be written: no container store\n", dir);
            fclose(fp); return 0;
        }
        fputs("the container store is being written\n", mf);
        fclose(mf);
    }

    printf("nvn_vk_store: extracting %d shader archive(s) from %s into %s\n", nfound, arc, dir);
    fflush(stdout);

    uint64_t total_comp = 0, done_comp = 0, total_out = 0;
    for (int i = 0; i < nfound; i++) total_comp += entries[i].file_size;

    int ok_count = 0;
    for (int i = 0; i < nfound && !g_m4_quit; i++) {
        const VksCpkEntry *e = &entries[i];
        if (e->file_size == 0 || e->file_size > (256ull << 20)) {
            printf("nvn_vk_store: %s: unexpected size %llu\n", e->name, (unsigned long long)e->file_size);
            break;
        }
        uint8_t *raw = (uint8_t *)malloc((size_t)e->file_size);
        if (!raw) break;
        if (_fseeki64(fp, (long long)e->offset, SEEK_SET) != 0 || fread(raw, 1, (size_t)e->file_size, fp) != (size_t)e->file_size) {
            printf("nvn_vk_store: %s: read failed at %llu (%llu bytes)\n", e->name, (unsigned long long)e->offset, (unsigned long long)e->file_size);
            free(raw); break;
        }

        uint8_t *dec = NULL;
        size_t dec_len = 0;
        const uint8_t *payload = NULL;
        size_t payload_len = 0;
        if (e->file_size >= 16 && memcmp(raw, "CRILAYLA", 8) == 0) {
            if (!vks_crilayla_decompress(raw, (size_t)e->file_size, &dec, &dec_len)) {
                printf("nvn_vk_store: %s: CRILAYLA decompression failed\n", e->name);
                free(raw); break;
            }
            payload = dec;
            payload_len = dec_len;
        } else {
            payload = raw;
            payload_len = (size_t)e->file_size;
        }

        if (payload_len < 0x20 || memcmp(payload, "DAT\0", 4) != 0) {
            printf("nvn_vk_store: %s: decoded payload is not a DAT archive (%zu bytes)\n", e->name, payload_len);
            free(dec); free(raw); break;
        }

        snprintf(outpath, sizeof outpath, "%s/%s", dir, e->name);
        FILE *of = fopen(outpath, "wb");
        int wrote = of && fwrite(payload, 1, payload_len, of) == payload_len;
        if (of && fclose(of) != 0) wrote = 0;
        free(dec);
        free(raw);
        if (!wrote) {
            printf("nvn_vk_store: %s: failed to write %s\n", e->name, outpath);
            break;
        }
        total_out += payload_len;
        done_comp += e->file_size;
        g_store_pct = total_comp ? (int)(100 * done_comp / total_comp) : 100;
        ok_count++;
    }

    fclose(fp);
    if (ok_count == nfound && !g_m4_quit) {
        g_store_pct = 100;
        DeleteFileA(mark);
        printf("nvn_vk_store: extracted %d shader archive(s) (%.1f MB) from %s in %.0f ms\n",
               ok_count, (double)total_out / 1048576.0, VKS_SOURCE_FILE,
               (double)(tk() - t0) * 1000.0 / (double)fq.QuadPart);
        fflush(stdout);
        return 1;
    }
    printf("nvn_vk_store: extraction incomplete (%d of %d): the next start will try again\n", ok_count, nfound);
    fflush(stdout);
    return 0;
}
