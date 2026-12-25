/* Bayonetta 2's 2D draws at shapes other than 16:9: Affogato's nvn_vk_draw.c includes this before it replays commands and calls the
 * game_2d_* functions. It sees that file's state (R, g_rs_bw, g_rs_bh, tex_lookup, rs_*).
 * 21:9 / 32:9 (B2recomp PR #56): the game lays its 2D out 1280 wide; its 2D projection (vertex uniform block 12,
 * patched in post_lift) centres that layout on a wider screen. Per 2D / effect draw (fast-pathed out when g_rs_bw <= 1280),
 * full-screen pieces stretch to the wide edges while HUD/menu elements stay centred and clipped to the 16:9 area. */
static float g_uw_proj[6][64];                    /* 0 screen, 1 layout stretched, 2 right-edge panel, 3 hung from right edge, 4 w-based counter, 5 left-edge panel */
static Range g_uw_keep;
static int g_uw_sc, g_uw_sc_had, g_uw_sc_keep[4];
static float g_uw_vtx[64 * 12];
static Range g_uw_vkeep;
static int g_uw_on;                               /* 0 nothing swapped, else 1 + the uniform block index swapped */
static uint8_t g_uw_fx[4096][256];                /* effect blocks: fresh address per draw (ring_put caches by address within a batch) */
static unsigned g_uw_fxn;
static uint8_t g_uw_cam[32][4096];                /* 3D camera-locked backdrop camera blocks (c4: View + Proj) */
static unsigned g_uw_camn;
static float g_uw_bars;                           /* screen width of a movie draw just prepared: its sides are cleared black */
static float g_uw_hbars;                          /* screen height of a tall-screen movie draw: its top & bottom are cleared black */
static int g_uw_wall_n, g_uw_wall_pend;           /* [#115] multi-panel flat world-space wall (e.g. Ch. V Aesir tapestry) in current pass */
static float g_uw_wall_vz, g_uw_wall_x0, g_uw_wall_x1, g_uw_wall_w;
static float g_uw_wp_vz, g_uw_wp_x0, g_uw_wp_x1, g_uw_wp_w;
#define game_2d_pass_end game_2d_pass_end
static void game_2d_pass_end(void) {
    int n = g_uw_wall_n;
    g_uw_wall_n = 0;
    if (n < 2 || (g_uw_wall_x1 - g_uw_wall_x0) * (g_uw_wall_w / 1280.0f) <= 3.0f || !R.in_pass || R.ncol < 1 || R.pass_w <= 0 || R.pass_h <= 0) return;
    if (g_uw_wall_x0 <= -0.998f && g_uw_wall_x1 >= 0.998f) return;
    float sx = R.pass_rs ? R.pass_sx : 1.0f;
    int w = (int)(g_uw_wall_w * sx + 0.5f);
    if (w <= 0 || w > R.pass_w) w = R.pass_w;
    VkClearAttachment ca; VkClearRect cr[2]; uint32_t nc = 0;
    memset(&ca, 0, sizeof ca); memset(cr, 0, sizeof cr);
    ca.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; ca.colorAttachment = 0; ca.clearValue.color.float32[3] = 1.0f;
    if (g_uw_wall_x0 > -0.998f) {
        int lx = (int)ceilf((g_uw_wall_x0 + 1.0f) * 0.5f * (float)w);
        if (lx > w) lx = w;
        if (lx > 0) { cr[nc].rect.extent.width = (uint32_t)lx; cr[nc].rect.extent.height = (uint32_t)R.pass_h; cr[nc].layerCount = 1; nc++; }
    }
    if (g_uw_wall_x1 < 0.998f) {
        int rx = (int)floorf((g_uw_wall_x1 + 1.0f) * 0.5f * (float)w);
        if (rx < 0) rx = 0;
        if (rx < R.pass_w) { cr[nc].rect.offset.x = rx; cr[nc].rect.extent.width = (uint32_t)(R.pass_w - rx); cr[nc].rect.extent.height = (uint32_t)R.pass_h; cr[nc].layerCount = 1; nc++; }
    }
    if (nc) vkCmdClearAttachments(R.cmd, 1, &ca, nc, cr);
}

/* Update a host-side scratch buffer that buf_ref streams into R.ring: invalidate R.acache whenever its bytes change so
 * a later draw in the same batch never reuses an earlier draw's cached ring offset. */
static void uw_write_cached(void *dst, const void *src, size_t n) {
    if (memcmp(dst, src, n) != 0) {
        memcpy(dst, src, n);
        ring_inval_range((uint64_t)(uintptr_t)dst, (uint64_t)n);
    }
}
static int uw_centred_x(const float *m) {
    float W = m[0] > 1.0f ? 2560.0f / m[0] : 0;
    if (W < 1281.0f || W > 8192.0f || fabsf(m[3] * W - 1280.0f) > 1.0f || m[1] != 0 || fabsf(m[5] - 2.0f) > 1e-4f || fabsf(m[7] - 1.0f) > 1e-4f ||
        m[12] != 0 || m[13] != 0 || m[14] != 0 || m[15] != 1.0f) return 0;
    return (int)W;
}
static int uw_centred_y(const float *m) {
    float H = m[5] > 1.0f ? 1440.0f / m[5] : 0;
    if (H < 721.0f || H > 4096.0f || fabsf(m[7] * H - 720.0f) > 1.0f || m[4] != 0 || fabsf(m[0] - 2.0f) > 1e-4f || fabsf(m[3] - 1.0f) > 1e-4f ||
        m[12] != 0 || m[13] != 0 || m[14] != 0 || m[15] != 1.0f) return 0;
    return (int)H;
}
static int uw_vrange(const Cmd *m, int indexed, uint64_t *lo, uint64_t *hi) {
    const uint64_t *a = m->a;
    if (!indexed) { *lo = a[1]; *hi = a[1] + a[2]; return *hi > *lo; }
    int count = (int)a[2];
    if (count <= 0) return 0;
    unsigned t = (unsigned)a[1] < 3 ? (unsigned)a[1] : 1;
    const uint8_t *ip = P(a[3]);
    uint32_t mn = ~0u, mx = 0, rst = t == 0 ? 0xffu : t == 1 ? 0xffffu : 0xffffffffu;
    if (!ip) return 0;
    for (int i = 0; i < count; i++) {
        uint32_t v = t == 0 ? ip[i] : t == 1 ? ((const uint16_t *)ip)[i] : ((const uint32_t *)ip)[i];
        if (R.restart && v == rst) continue;
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    if (mn > mx) return 0;
    int64_t lo_s = (int64_t)mn + (int32_t)a[4], hi_s = (int64_t)mx + (int32_t)a[4] + 1;
    if (lo_s < 0 || hi_s <= lo_s) return 0;
    *lo = (uint64_t)lo_s;
    *hi = (uint64_t)hi_s;
    return 1;
}
static int uw_is_screen_tex(const Tex *t, int W) {
    if (!t || t->dead || !t->gpu_written || t->b.width <= 0 || t->b.height <= 0) return 0;
    if (g_rs_bh > 720 && g_rs_bw <= 1280) {
        int th = t->b.height, H = g_rs_bh;
        return abs(th - H) <= 1 || abs(th - H / 2) <= 1 || abs(th - H / 4) <= 1;
    }
    int tw = t->b.width;
    return abs(tw - W) <= 1 || abs(tw - W / 2) <= 1 || abs(tw - W / 4) <= 1;
}
static int uw_has_screen_tex(int W) {
    VStage *fs = R.prog[1] ? (VStage *)R.prog[1]->st[1].vk : NULL;
    Tex *t; View v; SamplerParams sp;
    if (fs && fs->nsmp > 0) {
        for (int i = 0; i < fs->nsmp; i++) {
            unsigned u = fs->smp[i].unit;
            if (u < 32 && (tex_lookup(1, u, &t, &v, &sp) & 1) && uw_is_screen_tex(t, W)) return 1;
        }
        return 0;
    }
    return (tex_lookup(1, 0, &t, &v, &sp) & 1) && uw_is_screen_tex(t, W);
}
static int uw_is_movie_fx(void) {
    if (!(R.blend_on & 1)) return 1;
    VStage *fs = R.prog[1] ? (VStage *)R.prog[1]->st[1].vk : NULL;
    if (fs && fs->nsmp >= 3) return 1;
    Tex *t; View v; SamplerParams sp;
    if ((tex_lookup(1, 0, &t, &v, &sp) & 1) && t && !t->dead) {
        int w = t->b.width, h = t->b.height;
        if ((w == 1280 && (h == 720 || h == 736)) || (w == 1920 && (h == 1080 || h == 1088))) return 1;
    }
    return 0;
}
static int uw_fx_begin(const Cmd *m, int indexed) {
    int tall = g_rs_bh > 720 && g_rs_bw <= 1280;
    {   /* the screen-copy pass (Panther Within's zoom blur): unit quad, float3 at stride 12, its 4x4 in block 8 */
        const Range *b = &R.ubo[0][8];
        if (b->addr && b->size >= 64 && b->size <= sizeof g_uw_fx[0] && R.vstream[0].stride == 12 && (R.vattr[0] & 0xff) == 0x22 &&
            (tall ? uw_centred_y(P(b->addr)) : uw_centred_x(P(b->addr)))) {
            uint8_t tmp[256];
            memcpy(tmp, P(b->addr), (size_t)b->size);
            if (tall) { ((float *)tmp)[5] = 2.0f; ((float *)tmp)[7] = 1.0f; }
            else { ((float *)tmp)[0] = 2.0f; ((float *)tmp)[3] = 1.0f; }
            uint8_t *p = g_uw_fx[g_uw_fxn++ & 4095];
            uw_write_cached(p, tmp, (size_t)b->size);
            g_uw_keep = *b; g_uw_on = 1 + 8;
            R.ubo[0][8].addr = (uint64_t)(uintptr_t)p;
            return 1;
        }
    }
    const Range *u = &R.ubo[0][4];
    if (!u->addr || u->size < 128 || u->size > sizeof g_uw_fx[0]) return 0;
    const float *q = P(u->addr);
    float W = (float)g_rs_bw, H = (float)g_rs_bh;
    if ((!tall && W < 1281.0f) || (tall && H < 721.0f) || fabsf(q[28]) > 1e-4f || fabsf(q[29]) > 1e-4f || q[31] <= 1e-4f) return 0;
    int axis = q[16] != 0 && q[21] != 0 && fabsf(q[17]) <= 1e-4f * q[31] && fabsf(q[20]) <= 1e-4f * q[31];
    int ortho2d = fabsf(q[30]) <= 1e-4f && fabsf(q[31] - 1.0f) < 1e-4f && fabsf(q[18]) <= 1e-4f && fabsf(q[22]) <= 1e-4f;
    if (!axis && !(ortho2d && (fabsf(q[16]) + fabsf(q[17]) > 1e-4f) && (fabsf(q[20]) + fabsf(q[21]) > 1e-4f))) return 0;
    if (R.vstream[0].stride != 32 || (R.vattr[0] & 0xff) != 0x2e || (R.vattr[5] & 0xff) != 0x2e || !R.vbuf[0].addr) return 0;
    uint64_t lo, hi;
    if (!uw_vrange(m, indexed, &lo, &hi) || hi - lo > 1024 || hi * 32 > R.vbuf[0].size) return 0;
    float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;
    for (uint64_t i = lo; i < hi; i++) {
        const float *v = (const float *)((const uint8_t *)P(R.vbuf[0].addr) + i * 32);
        float vw = q[28] * v[0] + q[29] * v[1] + q[30] * v[2] + q[31];
        if (vw <= 1e-4f) return 0;
        float x = (q[16] * v[0] + q[17] * v[1] + q[18] * v[2] + q[19]) / vw;
        float y = (q[20] * v[0] + q[21] * v[1] + q[22] * v[2] + q[23]) / vw;
        if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y;
    }
    if (tall) {
        if (y0 <= -0.995f && y1 >= 0.995f) return 0;
        float span = (y1 - y0) * H / 1440.0f;
        int has_scr = uw_has_screen_tex(1280);
        float xmin = has_scr ? 0.90f : 0.98f;
        float edge = 720.0f / H;
        int full_centered = axis && x0 <= -xmin && x1 >= xmin && fabsf(y0 + y1) <= 0.06f && span >= 0.85f;
        int partial_16_9 = axis && ortho2d && fabsf(y0 + y1) <= 0.04f && fabsf(span - 1.0f) <= 0.03f && (x0 <= -0.95f || x1 >= 0.95f) && (x1 - x0) >= 0.45f;
        int edge_sheet = ortho2d && x0 <= -0.98f && x1 >= 0.98f && (
            (fabsf(y0 + edge) < 0.08f && y1 >= 0.5f) || (fabsf(y1 - edge) < 0.08f && y0 <= -0.5f)
        );
        if (!full_centered && !partial_16_9 && !edge_sheet) return 0;
        if (full_centered && fabsf(q[31] - 1.0f) < 1e-4f && q[0] == 1.0f && q[1] == 1.0f && q[2] == 1.0f && uw_is_movie_fx()) { g_uw_hbars = H; return 0; }
        uint8_t tmp[256];
        memcpy(tmp, q, (size_t)u->size);
        float s = H / 720.0f;
        ((float *)tmp)[20] *= s; ((float *)tmp)[21] *= s; ((float *)tmp)[22] *= s; ((float *)tmp)[23] *= s;
        uint8_t *p = g_uw_fx[g_uw_fxn++ & 4095];
        uw_write_cached(p, tmp, (size_t)u->size);
        g_uw_keep = *u; g_uw_on = 1 + 4;
        R.ubo[0][4].addr = (uint64_t)(uintptr_t)p;
        return 1;
    }
    if (x0 <= -0.995f && x1 >= 0.995f) return 0;
    float span = (x1 - x0) * W / 2560.0f;
    int has_scr = uw_has_screen_tex((int)(W + 0.5f));
    float ymin = has_scr ? 0.90f : 0.98f;
    float edge = 1280.0f / W;
    int full_centered = axis && y0 <= -ymin && y1 >= ymin && fabsf(x0 + x1) <= 0.06f && span >= 0.85f;
    int partial_16_9 = axis && ortho2d && fabsf(x0 + x1) <= 0.04f && fabsf(span - 1.0f) <= 0.03f && (y0 <= -0.95f || y1 >= 0.95f) && (y1 - y0) >= 0.45f;
    int edge_sheet = ortho2d && y0 <= -0.98f && y1 >= 0.98f && (
        (fabsf(x0 + edge) < 0.08f && x1 >= 0.5f) || (fabsf(x1 - edge) < 0.08f && x0 <= -0.5f) ||
        (x0 <= -edge + 0.05f && x0 > -0.95f && x1 >= -0.10f && x1 <= 0.20f) ||
        (x1 >= edge - 0.05f && x1 < 0.95f && x0 <= 0.10f && x0 >= -0.20f)
    );
    if (!full_centered && !partial_16_9 && !edge_sheet) return 0;
    if (full_centered && fabsf(q[31] - 1.0f) < 1e-4f && q[0] == 1.0f && q[1] == 1.0f && q[2] == 1.0f && fabsf(q[21] - 2.0f) < 1e-4f && fabsf(q[19] * W - 1280.0f) < 1.0f && uw_is_movie_fx()) { g_uw_bars = W; return 0; }
    uint8_t tmp[256];
    memcpy(tmp, q, (size_t)u->size);
    float s = W / 1280.0f;
    ((float *)tmp)[16] *= s; ((float *)tmp)[17] *= s; ((float *)tmp)[18] *= s; ((float *)tmp)[19] *= s;
    uint8_t *p = g_uw_fx[g_uw_fxn++ & 4095];
    uw_write_cached(p, tmp, (size_t)u->size);
    g_uw_keep = *u; g_uw_on = 1 + 4;
    R.ubo[0][4].addr = (uint64_t)(uintptr_t)p;
    return 1;
}
static int uw_3d_backdrop_begin(const Cmd *m, int indexed) {
    /* Camera-locked 3D backdrop quads (e.g. Angel Book cathedral hallway, drawn in both Z-prepass and color pass):
     * c4 (R.ubo[0][1]) holds row-major View[0..15] + Proj[16..31], c5 (R.ubo[0][2]) holds row-major Model 3x4.
     * When R_view * R_model ~= I and the planar mesh fills one screen axis at ~16:9 on the other, expand the short Proj row.
     * [#71] A plane that shows the screen's own picture (cutscene shots inside the clock frame: the scene so far, drawn
     * on a 16:9 plane by the frame's swaying camera) is taken without the camera lock; left alone it squeezes the picture. */
    int tall = g_rs_bh > 720 && g_rs_bw <= 1280;
    float W = (float)g_rs_bw, H = (float)g_rs_bh;
    if ((!tall && (W < 1281.0f || fabsf(R.viewport[2] - W) > 0.5f || fabsf(R.viewport[3] - 720.0f) > 0.5f)) ||
        (tall && (H < 721.0f || fabsf(R.viewport[2] - 1280.0f) > 0.5f || fabsf(R.viewport[3] - H) > 0.5f))) return 0;
    if ((R.vattr[0] & 0xff) != 0x22 || (R.vattr[0] >> 8 & 31) != 0 || (R.vattr[0] >> 14 & 0xffff) != 0) return 0;
    uint32_t stride = R.vstream[0].stride;
    if (stride < 12 || !R.vbuf[0].addr) return 0;
    const Range *u1 = &R.ubo[0][1], *u2 = &R.ubo[0][2];
    if (!u1->addr || u1->size < 128 || u1->size > sizeof g_uw_cam[0] || !u2->addr || u2->size < 48) return 0;
    const float *V = (const float *)P(u1->addr), *Pm = V + 16, *M = (const float *)P(u2->addr);
    if (Pm[0] <= 0.1f || Pm[5] <= 0.1f || fabsf(Pm[1]) > 1e-4f || fabsf(Pm[4]) > 1e-4f ||
        fabsf(Pm[12]) > 1e-4f || fabsf(Pm[13]) > 1e-4f || fabsf(Pm[14] + 1.0f) > 0.05f || fabsf(Pm[15]) > 1e-4f) return 0;
    int lock = fabsf(M[3]) + fabsf(M[7]) + fabsf(M[11]) > 0.01f;       /* 0: only the [#71] screen-picture plane is left */
    float VM[12];
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            float s = V[r * 4 + 0] * M[c] + V[r * 4 + 1] * M[4 + c] + V[r * 4 + 2] * M[8 + c];
            if (fabsf(s - (r == c ? 1.0f : 0.0f)) > 0.005f) lock = 0;
            VM[r * 4 + c] = s;
        }
        VM[r * 4 + 3] = V[r * 4 + 0] * M[3] + V[r * 4 + 1] * M[7] + V[r * 4 + 2] * M[11] + V[r * 4 + 3];
    }
    int scr = uw_has_screen_tex((int)(W + 0.5f));
    if (!lock && !scr) return 0;
    uint64_t lo, hi;
    if (!uw_vrange(m, indexed, &lo, &hi) || hi - lo > 1024 || hi * stride > R.vbuf[0].size) return 0;
    float nx0 = 1e30f, nx1 = -1e30f, ny0 = 1e30f, ny1 = -1e30f, vz0 = 1e30f, vz1 = -1e30f;
    for (uint64_t i = lo; i < hi; i++) {
        const float *v = (const float *)((const uint8_t *)P(R.vbuf[0].addr) + i * stride);
        float vx = VM[0] * v[0] + VM[1] * v[1] + VM[2] * v[2] + VM[3];
        float vy = VM[4] * v[0] + VM[5] * v[1] + VM[6] * v[2] + VM[7];
        float vz = VM[8] * v[0] + VM[9] * v[1] + VM[10] * v[2] + VM[11];
        if (vz >= (lock && !scr ? -0.1f : -0.01f)) return 0;      /* [#71] the clock frame's plane is 0.1 from its camera */
        float cx = Pm[0] * vx + Pm[1] * vy + Pm[2] * vz + Pm[3];
        float cy = Pm[4] * vx + Pm[5] * vy + Pm[6] * vz + Pm[7];
        float cw = Pm[12] * vx + Pm[13] * vy + Pm[14] * vz + Pm[15];
        if (cw <= 0.05f) return 0;
        float nx = cx / cw, ny = cy / cw;
        if (nx < nx0) nx0 = nx; if (nx > nx1) nx1 = nx;
        if (ny < ny0) ny0 = ny; if (ny > ny1) ny1 = ny;
        if (vz < vz0) vz0 = vz; if (vz > vz1) vz1 = vz;
    }
    if (vz1 - vz0 >= 0.5f * (-vz0)) return 0;
    if (!lock && vz0 < -1.0f) return 0;                 /* a scene mesh that samples the screen (water, glass) is far away */
    /* [#115] The clock frame's pictures: the scene so far, drawn on halves and quarters of the clock's dial (z ~0, texture
     * coordinates as two halfs at byte 12, u/v along the piece's local x or y), 0.1 to 0.2 from the frame's camera, which pans,
     * zooms and rolls over them. Halves/full pieces are ~16:9 meshes whose scene was rendered Hor+ (wide) or Vert+ (tall);
     * remapping their u (wide) or v (tall) to the middle 16:9 keeps exact 1:1 proportions and position without growing the
     * semicircle past the circular dial rim (visible at 32:9 / 16:10) or across a neighbour piece. Quarter pieces are ~1:1
     * square meshes whose scene is rendered by the game at aspect = 1.0f (f_710091c030), so they already have the right
     * proportions and must stay untouched. */
    if (vz0 >= -1.0f && stride >= 16 && hi - lo >= 4 && scr) {
        double n = (double)(hi - lo), sx = 0, sy = 0, su = 0, sv = 0, sxx = 0, syy = 0, sxy = 0, sxu = 0, syu = 0, sxv = 0, syv = 0;
        int ok = 1;
        for (uint64_t i = lo; i < hi; i++) {
            const uint8_t *vb = (const uint8_t *)P(R.vbuf[0].addr) + i * stride;
            const float *v = (const float *)vb;
            uint16_t hu, hv; memcpy(&hu, vb + 12, 2); memcpy(&hv, vb + 14, 2);
            float uu = tex_half_to_float(hu), vv = tex_half_to_float(hv);
            if (uu < -0.01f || uu > 1.01f || vv < -0.01f || vv > 1.01f || fabsf(v[2]) > 0.01f) { ok = 0; break; }
            sx += v[0]; sy += v[1]; su += uu; sv += vv;
            sxx += (double)v[0] * v[0]; syy += (double)v[1] * v[1]; sxy += (double)v[0] * v[1];
            sxu += (double)v[0] * uu; syu += (double)v[1] * uu;
            sxv += (double)v[0] * vv; syv += (double)v[1] * vv;
        }
        double cxx = sxx - sx * sx / n, cyy = syy - sy * sy / n, cxy = sxy - sx * sy / n;
        double cxu = sxu - sx * su / n, cyu = syu - sy * su / n;
        double cxv = sxv - sx * sv / n, cyv = syv - sy * sv / n;
        double det = cxx * cyy - cxy * cxy;
        if (ok && det > 1e-12) {
            double gx = (cxu * cyy - cyu * cxy) / det, gy = (cyu * cxx - cxu * cxy) / det;      /* u = u0 + gx x + gy y, least squares */
            double hx = (cxv * cyy - cyv * cxy) / det, hy = (cyv * cxx - cxv * cxy) / det;      /* v = v0 + hx x + hy y */
            double gu = hypot(gx, gy), gv = hypot(hx, hy);
            double mesh_asp = gu > 1e-6 ? gv / gu : 0.0;
            int ax = tall
                ? (fabs(hx) > 4.0 * fabs(hy) ? 0 : fabs(hy) > 4.0 * fabs(hx) ? 1 : -1)
                : (fabs(gx) > 4.0 * fabs(gy) ? 0 : fabs(gy) > 4.0 * fabs(gx) ? 1 : -1);
            if (ax >= 0) {
                if (mesh_asp > 0.5 && mesh_asp < 1.35) {
                    return 0;
                }
                size_t nb = (size_t)(hi - lo) * stride;
                if (nb <= sizeof g_uw_vtx) {
                    float sc = tall ? H / 720.0f : W / 1280.0f;
                    size_t uv_off = tall ? 14 : 12;
                    uint8_t vt[sizeof g_uw_vtx];
                    memcpy(vt, (const uint8_t *)P(R.vbuf[0].addr) + lo * stride, nb);
                    for (size_t o = uv_off; o < nb; o += stride) {
                        uint16_t h; memcpy(&h, vt + o, 2);
                        h = tex_float_to_half(0.5f + (tex_half_to_float(h) - 0.5f) / sc);
                        memcpy(vt + o, &h, 2);
                    }
                    uw_write_cached(g_uw_vtx, vt, nb);
                    g_uw_vkeep = R.vbuf[0]; g_2d_vtx = 1; g_2d_vlo = (int64_t)lo;
                    R.vbuf[0].addr = (uint64_t)(uintptr_t)g_uw_vtx; R.vbuf[0].size = nb;
                    return 1;
                }
            }
        }
    }
    if (lock && vz1 >= -0.1f) return 0;                 /* [#115] closer than that, only the clock frame's pictures above */
    /* [#115] Bound lock backdrops to ~16:9 full/half NDC extents (and require half-quads to fall short of the screen
     * edge): wider world-space walls like Ch. V's scrolling Aesir tapestry panels (~2.38 wide in 16:9 NDC) already tile
     * across the screen natively and must not snap-stretch as individual panels cross centre or x = 0. */
    if (tall) {
        if (nx0 > -0.95f || nx1 < 0.95f || (lock && ny0 <= -0.995f && ny1 >= 0.995f)) return 0;
        float scale = H / 720.0f, sy0 = ny0 * scale, sy1 = ny1 * scale;
        int full = sy0 < -0.85f && sy1 > 0.85f && (!lock || (fabsf(sy0 + sy1) < 0.30f && sy1 - sy0 < 2.25f && nx1 - nx0 < 2.25f));
        int thalf = sy0 < -0.85f && sy0 > -1.20f && ny0 > -0.995f && fabsf(sy1) < 0.25f;
        int bhalf = sy1 > 0.85f && sy1 < 1.20f && ny1 < 0.995f && fabsf(sy0) < 0.25f;
        if (!full && (!lock || (!thalf && !bhalf))) return 0;
        uint8_t tmp[4096];
        memcpy(tmp, V, (size_t)u1->size);
        ((float *)tmp)[20] *= scale; ((float *)tmp)[21] *= scale;
        ((float *)tmp)[22] *= scale; ((float *)tmp)[23] *= scale;
        uint8_t *p = g_uw_cam[g_uw_camn++ & 31];
        uw_write_cached(p, tmp, (size_t)u1->size);
        g_uw_keep = *u1; g_uw_on = 1 + 1;
        R.ubo[0][1].addr = (uint64_t)(uintptr_t)p;
        return 1;
    }
    if (ny0 > -0.95f || ny1 < 0.95f) return 0;
    float scale = W / 1280.0f, sx0 = nx0 * scale, sx1 = nx1 * scale;
    if (lock && !scr && R.ncol == 1 && R.col[0].tex && fabsf((float)R.col[0].tex->b.width - W) <= 0.5f &&
        vz1 - vz0 < 0.01f && sx1 - sx0 >= 2.25f) {
        g_uw_wall_pend = 1; g_uw_wp_vz = vz0; g_uw_wp_x0 = nx0; g_uw_wp_x1 = nx1; g_uw_wp_w = W;
    }
    if (lock && nx0 <= -0.995f && nx1 >= 0.995f) return 0;
    int full = sx0 < -0.85f && sx1 > 0.85f && (!lock || (fabsf(sx0 + sx1) < 0.30f && sx1 - sx0 < 2.25f));
    int lhalf = sx0 < -0.85f && sx0 > -1.20f && nx0 > -0.995f && fabsf(sx1) < 0.25f;
    int rhalf = sx1 > 0.85f && sx1 < 1.20f && nx1 < 0.995f && fabsf(sx0) < 0.25f;
    if (!full && (!lock || (!lhalf && !rhalf))) return 0;
    uint8_t tmp[4096];
    memcpy(tmp, V, (size_t)u1->size);
    ((float *)tmp)[16] *= scale; ((float *)tmp)[17] *= scale;
    ((float *)tmp)[18] *= scale; ((float *)tmp)[19] *= scale;
    uint8_t *p = g_uw_cam[g_uw_camn++ & 31];
    uw_write_cached(p, tmp, (size_t)u1->size);
    g_uw_keep = *u1; g_uw_on = 1 + 1;
    R.ubo[0][1].addr = (uint64_t)(uintptr_t)p;
    return 1;
}
/* Full-screen 2D quads on tall (e.g. 16:10) screens: only stretch GPU-written screen captures
 * (whose V coordinates are rescaled 1:1 below) and tiny solid/gradient fade textures (<= 32x32,
 * such as 4x4 full-screen dimmers/fades). Full-screen pre-authored UI artwork plates (e.g. the
 * 2048x2048 character menu book circle/handwriting layer) stay centered 1:1 so circles and UI
 * elements are never stretched vertically into ovals or misaligned with other centered layers. */
static int tall_stretch_tex_ok(void) {
    if (uw_has_screen_tex(1280)) return 1;
    VStage *fs = R.prog[1] ? (VStage *)R.prog[1]->st[1].vk : NULL;
    Tex *t = NULL; View v; SamplerParams sp;
    if (fs && fs->nsmp > 0) {
        for (int i = 0; i < fs->nsmp; i++) {
            unsigned u = fs->smp[i].unit;
            if (u < 32 && (tex_lookup(1, u, &t, &v, &sp) & 1) && t && !t->dead &&
                (t->b.width > 32 || t->b.height > 32))
                return 0;
        }
        return 1;
    }
    if ((tex_lookup(1, 0, &t, &v, &sp) & 1) && t && !t->dead &&
        (t->b.width > 32 || t->b.height > 32))
        return 0;
    return 1;
}
/* Tall screens narrower than 16:9 (16:10 Steam Deck 1280x800, 4:3 1280x960): mirror of uw2d_begin on the Y axis.
 * 2D layout is 1280x720 centered vertically by post_lift's UW_CENTRE_LAB; full-screen fades and screen captures
 * fill the full height, HUD top/bottom elements anchor to the screen edges when hud_area = screen, and menus stay centered in 16:9. */
static void tall2d_begin(const Cmd *m, int indexed) {
    if (R.nattr < 9) return;
#define UW_F4(i, off) ((R.vattr[i] & 0xff) == 0x2e && (R.vattr[i] >> 8 & 31) == 0 && (R.vattr[i] >> 14 & 0xffff) == (off))
    if (!UW_F4(0, 0) || !UW_F4(5, 16) || !UW_F4(8, 32) || R.vstream[0].stride != 48) return;
#undef UW_F4
    const Range *u = R.ubo[0];
    if (!u[12].addr || !u[13].addr || u[12].size < 32 || u[12].size > sizeof g_uw_proj[0] || u[13].size < 32 || !R.vbuf[0].addr) return;
    const float *o = P(u[12].addr), *w = P(u[13].addr);
    float sy = o[5] < 0 ? -1.0f : 1.0f;
    float H = fabsf(o[5]) > 0 ? 2.0f / fabsf(o[5]) : 0;
    if (H < 721.0f || o[5] * o[7] >= 0 || fabsf(fabsf(o[7]) * H - 720.0f) > 0.5f) return;
    uint64_t lo, hi;
    if (!uw_vrange(m, indexed, &lo, &hi)) return;
    if (hi <= lo || hi * 48 > R.vbuf[0].size || hi - lo > 65536) return;
    float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;
    for (uint64_t i = lo; i < hi; i++) {
        const float *v = (const float *)((const uint8_t *)P(R.vbuf[0].addr) + i * 48);
        float x = w[0] * v[0] + w[1] * v[1] + w[2] * v[2] + w[3], y = w[4] * v[0] + w[5] * v[1] + w[6] * v[2] + w[7];
        if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y;
    }
    static long long g_tall_bg_frame = -1;
    static int g_tall_menu_bg = 0, g_tall_hud_seen = 0, g_tall_menu_prev = 0;
    {
        long long f = nvn_front_frame_next();
        if (f != g_tall_bg_frame) {
            g_tall_menu_prev = (g_tall_bg_frame >= 0 && f - g_tall_bg_frame <= 4) ? (g_tall_menu_bg && !g_tall_hud_seen) : 0;
            g_tall_bg_frame = f;
            g_tall_menu_bg = 0;
            g_tall_hud_seen = 0;
        }
    }
    int k = -1;
    int onscreen = fabsf(R.viewport[3] - H) <= 0.5f && !(R.ncol && R.col[0].tex && fabsf((float)R.col[0].tex->b.height - H) > 0.5f);
    if (onscreen && fabsf(w[3] - 45.0f) < 25.0f && fabsf(w[7] - 52.0f) < 25.0f && x0 >= 15.0f && x1 <= 400.0f && y0 >= 10.0f && y1 <= 110.0f &&
        x1 - x0 >= 100.0f)      /* the health gauge (176 and 324 wide), not a 5 px menu sparkle drifting through the corner */
        g_tall_hud_seen = 1;
    int full_16_9 = (fabsf(y0 + y1 - 720.0f) < 40.0f && y1 - y0 > 650.0f && y1 - y0 < 780.0f && x1 - x0 > 1150.0f) ||
                    (fabsf(y0 + y1 - 720.0f) < 100.0f && y0 <= 10.0f && y1 >= 710.0f && y1 - y0 < H - 1.0f && x0 <= 10.0f && x1 >= 1270.0f);
    if (!onscreen) k = 1;
    else if (full_16_9 && tall_stretch_tex_ok()) {
        if (x0 <= 10.0f && x1 >= 1270.0f) g_tall_menu_bg = 1;
        k = 1;
    } else if (fabsf(y0 + y1 - 720.0f) < 40.0f && y1 - y0 >= H - 1.0f && x0 <= 10.0f && x1 >= 1270.0f) {
        g_tall_menu_bg = 1;
        return;
    } else if (y0 < 1.0f && y1 > H - 1.0f && x0 < 1.0f && x1 > 1279.0f) {
        g_tall_menu_bg = 1;
        k = 0;
    } else {
        if (full_16_9 && x0 <= 10.0f && x1 >= 1270.0f)
            g_tall_menu_bg = 1;
        else if (!g_tall_hud_seen && x1 - x0 >= 300.0f && y1 - y0 >= 250.0f && y0 >= 40.0f && y1 <= 680.0f &&
                 y1 >= 410.0f)   /* a menu panel reaches below the middle (436 or more); the chapter card's entry glow (388 at most) does not */
            g_tall_menu_bg = 1;
        int tall_hud = !gfx_options()->hud_centre && (g_tall_hud_seen || (!g_tall_menu_bg && !g_tall_menu_prev));
        int has_scr = hi - lo <= 64 && y1 - y0 > 1.0f && uw_has_screen_tex(1280);
        if (tall_hud && !has_scr && y1 - y0 < 360.0f && y0 < 200.0f && y1 <= 320.0f) {
            k = 0;
        } else if (tall_hud && !has_scr && y1 - y0 < 360.0f && y0 >= 420.0f && y1 <= 740.0f) {
            k = 3;
            if (R.have_scissor && !(R.scissor[1] <= 0 && R.scissor[1] + R.scissor[3] >= (int)H)) {
                memcpy(g_uw_sc_keep, R.scissor, sizeof g_uw_sc_keep); g_uw_sc_had = R.have_scissor; g_uw_sc = 1;
                R.scissor[1] += (int)(H - 720.0f); R.dyn_dirty = 1;
            }
        }
        if (k < 0) {
            if (has_scr) {
                int match = 1;
                for (uint64_t i = lo; i < hi; i++) {
                    const float *v = (const float *)((const uint8_t *)P(R.vbuf[0].addr) + i * 48);
                    float vy = w[4] * v[0] + w[5] * v[1] + w[6] * v[2] + w[7];
                    if (fabsf(v[5] - vy / H) > 0.01f) { match = 0; break; }
                }
                if (match) {
                    float tmp[64 * 12];
                    float dv = (H - 720.0f) * 0.5f / H;
                    size_t nbytes = (size_t)(hi - lo) * 48;
                    memcpy(tmp, (const uint8_t *)P(R.vbuf[0].addr) + lo * 48, nbytes);
                    for (uint64_t i = 0; i < hi - lo; i++) tmp[i * 12 + 5] += dv;
                    uw_write_cached(g_uw_vtx, tmp, nbytes);
                    g_uw_vkeep = R.vbuf[0]; g_2d_vtx = 1; g_2d_vlo = (int64_t)lo;
                    R.vbuf[0].addr = (uint64_t)(uintptr_t)g_uw_vtx; R.vbuf[0].size = nbytes;
                }
            }
            int t = (int)((H - 720.0f) * 0.5f), scy = R.have_scissor ? R.scissor[1] : 0, sch = R.have_scissor ? R.scissor[3] : (int)H;
            int is_add = (R.blend_on & 1) && R.blend[0][1] == 2 && (R.blend[0][4] == 0 || R.blend[0][4] == 1);
            if (R.have_scissor && !(scy <= 0 && scy + sch >= (int)H)) scy += t;
            else if ((y0 >= 0 && y1 <= 720.0f) || ((is_add || y1 - y0 >= 800.0f) && y0 < 700.0f && y1 > 20.0f)) return;
            int a0 = scy > t ? scy : t, a1 = scy + sch < t + 720 ? scy + sch : t + 720;
            memcpy(g_uw_sc_keep, R.scissor, sizeof g_uw_sc_keep); g_uw_sc_had = R.have_scissor; g_uw_sc = 1;
            if (!R.have_scissor) { R.scissor[0] = 0; R.scissor[2] = 1280; }
            R.scissor[1] = a0; R.scissor[3] = a1 > a0 ? a1 - a0 : 0; R.have_scissor = 1; R.dyn_dirty = 1;
            return;
        }
    }
    if (k == 1 && hi - lo <= 64 && onscreen) {
        float v0 = 1e30f, v1 = -1e30f;
        for (uint64_t i = lo; i < hi; i++) { float t = ((const float *)((const uint8_t *)P(R.vbuf[0].addr) + i * 48))[5]; if (t < v0) v0 = t; if (t > v1) v1 = t; }
        if (fabsf((v1 - v0) - (y1 - y0) / H) < 0.01f) {
            float tmp[64 * 12];
            size_t nbytes = (size_t)(hi - lo) * 48;
            memcpy(tmp, (const uint8_t *)P(R.vbuf[0].addr) + lo * 48, nbytes);
            for (uint64_t i = 0; i < hi - lo; i++) tmp[i * 12 + 5] *= H / 720.0f;
            uw_write_cached(g_uw_vtx, tmp, nbytes);
            g_uw_vkeep = R.vbuf[0]; g_2d_vtx = 1; g_2d_vlo = (int64_t)lo;
            R.vbuf[0].addr = (uint64_t)(uintptr_t)g_uw_vtx; R.vbuf[0].size = nbytes;
        }
    }
    float tmp[64];
    memcpy(tmp, o, (size_t)u[12].size);
    tmp[4] = tmp[6] = 0;
    tmp[5] = sy * 2.0f / (k == 1 ? 720.0f : H);
    tmp[7] = k == 3 ? -sy * (1440.0f / H - 1.0f) : -sy;
    uw_write_cached(g_uw_proj[k], tmp, (size_t)u[12].size);
    g_uw_keep = R.ubo[0][12]; g_uw_on = 1 + 12;
    R.ubo[0][12].addr = (uint64_t)(uintptr_t)g_uw_proj[k];
}
static void game_2d_begin(const Cmd *m, int indexed) {
    if ((g_rs_bw <= 1280 && g_rs_bh <= 720) || !R.prog[0]) return;
    if (uw_fx_begin(m, indexed)) return;
    if (uw_3d_backdrop_begin(m, indexed)) return;
    if (g_rs_bh > 720 && g_rs_bw <= 1280) { tall2d_begin(m, indexed); return; }
    if (R.nattr < 9) return;
#define UW_F4(i, off) ((R.vattr[i] & 0xff) == 0x2e && (R.vattr[i] >> 8 & 31) == 0 && (R.vattr[i] >> 14 & 0xffff) == (off))
    if (!UW_F4(0, 0) || !UW_F4(5, 16) || !UW_F4(8, 32) || R.vstream[0].stride != 48) return;
#undef UW_F4
    const Range *u = R.ubo[0];
    if (!u[12].addr || !u[13].addr || u[12].size < 32 || u[12].size > sizeof g_uw_proj[0] || u[13].size < 32 || !R.vbuf[0].addr) return;
    const float *o = P(u[12].addr), *w = P(u[13].addr);
    float W = o[0] > 0 ? 2.0f / o[0] : 0;
    if (W < 1281.0f || fabsf(o[3] * W + 1280.0f) > 0.5f) return;
    uint64_t lo, hi;
    if (!uw_vrange(m, indexed, &lo, &hi)) return;
    if (hi <= lo || hi * 48 > R.vbuf[0].size || hi - lo > 65536) return;
    float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;
    for (uint64_t i = lo; i < hi; i++) {
        const float *v = (const float *)((const uint8_t *)P(R.vbuf[0].addr) + i * 48);
        float x = w[0] * v[0] + w[1] * v[1] + w[2] * v[2] + w[3], y = w[4] * v[0] + w[5] * v[1] + w[6] * v[2] + w[7];
        if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y;
    }
    static long long g_uw_bg_frame = -1;
    static int g_uw_menu_bg = 0, g_uw_hud_seen = 0, g_uw_menu_prev = 0;
    static int g_uw_shop = 0, g_uw_shop_side = 0, g_uw_menu_hdr = 0;
    {
        long long f = nvn_front_frame_next();
        if (f != g_uw_bg_frame) {
            g_uw_menu_prev = (g_uw_bg_frame >= 0 && f - g_uw_bg_frame <= 4) ? (g_uw_menu_bg && !g_uw_hud_seen) : 0;
            g_uw_bg_frame = f;
            g_uw_menu_bg = 0;
            g_uw_hud_seen = 0;
            g_uw_shop = 0;
            g_uw_shop_side = 0;
            g_uw_menu_hdr = 0;
        }
    }
    int k = -1;
    int onscreen = fabsf(R.viewport[2] - W) <= 0.5f && !(R.ncol && R.col[0].tex && fabsf((float)R.col[0].tex->b.width - W) > 0.5f);
    if (onscreen && fabsf(w[3] - 45.0f) < 25.0f && fabsf(w[7] - 52.0f) < 25.0f && x0 >= 15.0f && x1 <= 400.0f && y0 >= 10.0f && y1 <= 110.0f &&
        x1 - x0 >= 100.0f)      /* the health gauge (176 and 324 wide), not a 5 px menu sparkle drifting through the corner */
        g_uw_hud_seen = 1;
    if (onscreen && !gfx_options()->hud_centre && !g_uw_hud_seen && !g_uw_menu_bg && !g_uw_shop &&
        x1 - x0 >= 440.0f && x1 - x0 <= 520.0f && y1 - y0 >= 95.0f && y1 - y0 <= 130.0f && y0 >= 15.0f && y0 <= 45.0f && x1 <= 520.0f) {
        Tex *st; View sv; SamplerParams ssp;
        if ((tex_lookup(1, 0, &st, &sv, &ssp) & 1) && st && !st->dead && st->b.width == 2048 && st->b.height == 256)
            g_uw_shop = 1;
    }
    if (!onscreen) k = 1;
    else if ((fabsf(x0 + x1 - 1280.0f) < 40.0f && x1 - x0 > 1150.0f && x1 - x0 < 1400.0f) || (fabsf(x0 + x1 - 1280.0f) < 160.0f && x0 <= 10.0f && x1 >= 1270.0f && x1 - x0 < W - 1.0f && y0 <= 10.0f && y1 >= 710.0f)) { if (y0 <= 10.0f && y1 >= 710.0f) { g_uw_menu_bg = 1; if (g_uw_shop) { g_uw_shop = 2; g_uw_shop_side = 0; } } k = 1; }
    else if (fabsf(x0 + x1 - 1280.0f) < 40.0f && x1 - x0 >= W - 1.0f && y0 <= 10.0f && y1 >= 710.0f) { g_uw_menu_bg = 1; if (g_uw_shop) { g_uw_shop = 2; g_uw_shop_side = 0; } return; }
    else if (x0 < 1.0f && x1 > W - 1.0f && y0 < 1.0f && y1 > 719.0f) { g_uw_menu_bg = 1; if (g_uw_shop) { g_uw_shop = 2; g_uw_shop_side = 0; } k = 0; }
    else if (!g_uw_shop && y1 - y0 >= 200.0f && ((fabsf(w[3] - 1280.0f) < 0.5f && x1 > 1279.0f && x1 < 1281.0f && x0 > 320.0f && 1280.0f - x0 > 1.0f) || (x1 > 1300.0f && x0 > 320.0f && x0 < 1260.0f))) { g_uw_menu_bg = 1; k = 2; }
    else if (!g_uw_shop && y1 - y0 >= 200.0f && ((fabsf(w[3]) < 0.5f && x0 > -1.0f && x0 < 1.0f && x1 > 1.0f && x1 < 960.0f) || (x0 < -20.0f && x1 > 20.0f && x1 < 960.0f))) { g_uw_menu_bg = 1; k = 5; }
    else {
        if (!g_uw_hud_seen && x1 - x0 >= 300.0f && y1 - y0 >= 250.0f && y0 >= 40.0f && y1 <= 680.0f &&
            y1 >= 410.0f)       /* a menu panel reaches below the middle (436 or more); the chapter card's entry glow (388 at most) does not */
            g_uw_menu_bg = 1;
        int wide_hud = !gfx_options()->hud_centre && (g_uw_hud_seen || (!g_uw_menu_bg && !g_uw_menu_prev));
        int wbased = w[3] > 1280.0f + (W - 1280.0f) * 0.25f && w[3] <= W + 0.5f && y1 < 140.0f;
        int has_scr = !wbased && hi - lo <= 64 && x1 - x0 > 1.0f && uw_has_screen_tex((int)(W + 0.5f));
        if (g_uw_shop == 1) {
            if (x1 - x0 >= 450.0f && y1 - y0 >= 400.0f && y0 >= 40.0f && y1 <= 680.0f) {
                if (x0 >= 1275.0f || (x1 - x0 >= 1050.0f && x1 >= 1260.0f && x0 >= 30.0f)) g_uw_shop_side = 2;
                else if (x0 < 1275.0f) g_uw_shop_side = 1;
                else g_uw_shop_side = 0;
            } else if (x1 - x0 >= 300.0f && y1 - y0 >= 150.0f && x0 > 100.0f && x1 < 1180.0f && fabsf(x0 + x1 - 1280.0f) < 60.0f) {
                g_uw_shop_side = 0;
            }
            if (y0 >= 600.0f && x0 >= 750.0f && x1 <= 1300.0f) {
                g_uw_shop_side = 0;
                k = 3;
            } else if (g_uw_shop_side == 1) {
                k = 0;
            } else if (g_uw_shop_side == 2) {
                k = 3;
            } else if (x0 >= -20.0f && x1 <= 560.0f && y1 <= 160.0f) {
                k = 0;
            } else if (x0 >= 900.0f && x1 <= 1300.0f && y1 <= 140.0f) {
                k = 3;
            }
            if (k == 3 && R.have_scissor && !(R.scissor[0] <= 0 && R.scissor[0] + R.scissor[2] >= (int)W)) {
                memcpy(g_uw_sc_keep, R.scissor, sizeof g_uw_sc_keep); g_uw_sc_had = R.have_scissor; g_uw_sc = 1;
                R.scissor[0] += (int)(W - 1280.0f); R.dyn_dirty = 1;
            }
        } else if (wide_hud && wbased) {
            k = 0;
        } else if (wide_hud && w[3] > 1280.5f && w[3] < 1280.0f + (W - 1280.0f) * 0.25f) {
            k = 3;
        } else if (wide_hud && !has_scr && x1 - x0 < 900.0f && x0 < 420.0f && x1 <= 580.0f) {
            k = 0;
        } else if (wide_hud && !has_scr && x1 - x0 < 900.0f && ((x0 >= 790.0f && x0 < 1279.0f) || (x0 >= 600.0f && x0 + x1 >= 1920.0f && x0 < 1279.0f))) {
            k = 3;
            if (R.have_scissor && !(R.scissor[0] <= 0 && R.scissor[0] + R.scissor[2] >= (int)W)) {
                memcpy(g_uw_sc_keep, R.scissor, sizeof g_uw_sc_keep); g_uw_sc_had = R.have_scissor; g_uw_sc = 1;
                R.scissor[0] += (int)(W - 1280.0f); R.dyn_dirty = 1;
            }
        } else if (!wide_hud && !g_uw_hud_seen && !has_scr && y0 >= 10.0f && y0 < 60.0f && y1 - y0 >= 40.0f && y1 - y0 < 150.0f && fabsf(x0 - w[3]) < 1.0f && x0 < 0.0f && x0 > -20.0f && x1 >= 300.0f && x1 < 960.0f) {
            if (!gfx_options()->hud_centre) { g_uw_menu_hdr = 1; k = 0; }
            else k = 5;
        } else if (!wide_hud && !g_uw_hud_seen && !has_scr && g_uw_menu_hdr &&
                   ((x1 - x0 < 40.0f && y1 - y0 < 40.0f && x0 >= -20.0f && x1 <= 650.0f && y0 >= 0.0f && y1 <= 140.0f) ||
                    (fabsf(w[3] - 76.0f) < 20.0f && fabsf(w[7] - 69.0f) < 20.0f && x0 >= 40.0f && x1 <= 800.0f && y0 >= 10.0f && y1 <= 140.0f))) {
            k = 0;
        } else if (!wide_hud && !g_uw_hud_seen && !has_scr && !gfx_options()->hud_centre &&
                   w[3] >= 1150.0f && w[3] <= 1285.0f && w[7] >= 620.0f && w[7] <= 695.0f && y0 >= 600.0f && y1 <= 725.0f && x0 >= 400.0f && x1 - x0 < 950.0f) {
            k = 3;
            if (R.have_scissor && !(R.scissor[0] <= 0 && R.scissor[0] + R.scissor[2] >= (int)W)) {
                memcpy(g_uw_sc_keep, R.scissor, sizeof g_uw_sc_keep); g_uw_sc_had = R.have_scissor; g_uw_sc = 1;
                R.scissor[0] += (int)(W - 1280.0f); R.dyn_dirty = 1;
            }
        } else if (!wide_hud && !has_scr && y0 >= 580.0f && w[0] > 2.0f && fabsf(x0 - w[3]) < 1.0f && x0 >= 1200.0f && x0 < 1279.0f && x1 > 1280.5f && y1 - y0 < 120.0f) {
            k = 2;
        } else if (g_uw_menu_hdr && y1 > 140.0f) {
            g_uw_menu_hdr = 0;
        }
        if (k < 0) {
            if (has_scr) {
                int match = 1;
                for (uint64_t i = lo; i < hi; i++) {
                    const float *v = (const float *)((const uint8_t *)P(R.vbuf[0].addr) + i * 48);
                    float vx = w[0] * v[0] + w[1] * v[1] + w[2] * v[2] + w[3];
                    if (fabsf(v[4] - vx / W) > 0.01f) { match = 0; break; }
                }
                if (match) {
                    float tmp[64 * 12];
                    float du = (W - 1280.0f) * 0.5f / W;
                    size_t nbytes = (size_t)(hi - lo) * 48;
                    memcpy(tmp, (const uint8_t *)P(R.vbuf[0].addr) + lo * 48, nbytes);
                    for (uint64_t i = 0; i < hi - lo; i++) tmp[i * 12 + 4] += du;
                    uw_write_cached(g_uw_vtx, tmp, nbytes);
                    g_uw_vkeep = R.vbuf[0]; g_2d_vtx = 1; g_2d_vlo = (int64_t)lo;
                    R.vbuf[0].addr = (uint64_t)(uintptr_t)g_uw_vtx; R.vbuf[0].size = nbytes;
                }
            }
            int l = (int)((W - 1280.0f) * 0.5f), sx = R.have_scissor ? R.scissor[0] : 0, sw = R.have_scissor ? R.scissor[2] : (int)W;
            int is_add = (R.blend_on & 1) && R.blend[0][1] == 2 && (R.blend[0][4] == 0 || R.blend[0][4] == 1);
            if (R.have_scissor && !(sx <= 0 && sx + sw >= (int)W)) sx += l;
            else if (!wbased && ((x0 >= 0 && x1 <= 1280.0f) || ((is_add || x1 - x0 >= 1400.0f) && x0 < 1260.0f && x1 > 20.0f))) return;
            if (wbased) {
                float tmp[64];
                memcpy(tmp, o, (size_t)u[12].size);
                tmp[0] = 2.0f / W; tmp[1] = tmp[2] = 0; tmp[3] = -1.0f - (W - 1280.0f) / W;
                uw_write_cached(g_uw_proj[4], tmp, (size_t)u[12].size);
                g_uw_keep = R.ubo[0][12]; g_uw_on = 1 + 12;
                R.ubo[0][12].addr = (uint64_t)(uintptr_t)g_uw_proj[4];
            }
            int a0 = sx > l ? sx : l, a1 = sx + sw < l + 1280 ? sx + sw : l + 1280;
            memcpy(g_uw_sc_keep, R.scissor, sizeof g_uw_sc_keep); g_uw_sc_had = R.have_scissor; g_uw_sc = 1;
            if (!R.have_scissor) { R.scissor[1] = 0; R.scissor[3] = 720; }
            R.scissor[0] = a0; R.scissor[2] = a1 > a0 ? a1 - a0 : 0; R.have_scissor = 1; R.dyn_dirty = 1;
            return;
        }
    }
    if (k == 1 && hi - lo <= 64 && onscreen) {
        float u0 = 1e30f, u1 = -1e30f;
        for (uint64_t i = lo; i < hi; i++) { float t = ((const float *)((const uint8_t *)P(R.vbuf[0].addr) + i * 48))[4]; if (t < u0) u0 = t; if (t > u1) u1 = t; }
        if (fabsf((u1 - u0) - (x1 - x0) / W) < 0.01f) {
            float tmp[64 * 12];
            size_t nbytes = (size_t)(hi - lo) * 48;
            memcpy(tmp, (const uint8_t *)P(R.vbuf[0].addr) + lo * 48, nbytes);
            for (uint64_t i = 0; i < hi - lo; i++) tmp[i * 12 + 4] *= W / 1280.0f;
            uw_write_cached(g_uw_vtx, tmp, nbytes);
            g_uw_vkeep = R.vbuf[0]; g_2d_vtx = 1; g_2d_vlo = (int64_t)lo;
            R.vbuf[0].addr = (uint64_t)(uintptr_t)g_uw_vtx; R.vbuf[0].size = nbytes;
        }
    }
    float tmp[64];
    memcpy(tmp, o, (size_t)u[12].size);
    tmp[0] = 2.0f / (k == 1 ? 1280.0f : W); tmp[1] = tmp[2] = 0; tmp[3] = -1.0f;
    if (k == 3) tmp[3] = -1.0f + 2.0f * (W - 1280.0f) / W;
    if (k == 5) {
        float off = (W - 1280.0f) * 0.5f, a_ = (off + x1) / x1;
        tmp[0] = 2.0f * a_ / W; tmp[3] = -1.0f + 2.0f * (off + x1 - a_ * x1) / W;
    }
    if (k == 2) {
        float off = (W - 1280.0f) * 0.5f, a_ = (1280.0f + off - x0) / (1280.0f - x0);
        tmp[0] = 2.0f * a_ / W; tmp[3] = -1.0f + 2.0f * (off + x0 - a_ * x0) / W;
    }
    uw_write_cached(g_uw_proj[k], tmp, (size_t)u[12].size);
    g_uw_keep = R.ubo[0][12]; g_uw_on = 1 + 12;
    R.ubo[0][12].addr = (uint64_t)(uintptr_t)g_uw_proj[k];
}
static void game_2d_end(void) {
    if (g_uw_on) { R.ubo[0][g_uw_on - 1] = g_uw_keep; g_uw_on = 0; }
    if (g_2d_vtx) { R.vbuf[0] = g_uw_vkeep; g_2d_vtx = 0; }
    if (g_uw_sc) { memcpy(R.scissor, g_uw_sc_keep, sizeof g_uw_sc_keep); R.have_scissor = g_uw_sc_had; R.dyn_dirty = 1; g_uw_sc = 0; }
}
#define game_2d_drawn game_2d_drawn
static void game_2d_drawn(int ok) {
    if (g_uw_wall_pend) {
        g_uw_wall_pend = 0;
        if (ok && R.in_pass && R.ncol == 1) {
            if (g_uw_wall_n == 0) {
                g_uw_wall_vz = g_uw_wp_vz; g_uw_wall_x0 = g_uw_wp_x0; g_uw_wall_x1 = g_uw_wp_x1; g_uw_wall_w = g_uw_wp_w; g_uw_wall_n = 1;
            } else if (fabsf(g_uw_wp_vz - g_uw_wall_vz) < 0.05f) {
                if (g_uw_wp_x0 < g_uw_wall_x0) g_uw_wall_x0 = g_uw_wp_x0;
                if (g_uw_wp_x1 > g_uw_wall_x1) g_uw_wall_x1 = g_uw_wp_x1;
                g_uw_wall_n++;
            }
        }
    }
    if (g_uw_bars > 0) {
        float W = g_uw_bars, sx = R.pass_rs ? R.pass_sx : 1.0f; g_uw_bars = 0;
        if (!ok || !R.in_pass || R.ncol < 1) return;
        int side = (int)((W - 1280.0f) * 0.5f * sx + 0.5f), w = (int)(W * sx + 0.5f);
        if (side <= 0 || w > R.pass_w) return;
        VkClearAttachment ca; VkClearRect cr[2];
        memset(&ca, 0, sizeof ca); memset(cr, 0, sizeof cr);
        ca.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; ca.colorAttachment = 0; ca.clearValue.color.float32[3] = 1.0f;
        cr[0].rect.extent.width = (uint32_t)side; cr[0].rect.extent.height = (uint32_t)R.pass_h; cr[0].layerCount = 1;
        cr[1] = cr[0]; cr[1].rect.offset.x = w - side;
        vkCmdClearAttachments(R.cmd, 1, &ca, 2, cr);
    }
    if (g_uw_hbars > 0) {
        float H = g_uw_hbars, sy = R.pass_rs ? R.pass_sy : 1.0f; g_uw_hbars = 0;
        if (!ok || !R.in_pass || R.ncol < 1) return;
        int bar = (int)((H - 720.0f) * 0.5f * sy + 0.5f), h = (int)(H * sy + 0.5f);
        if (bar <= 0 || h > R.pass_h) return;
        VkClearAttachment ca; VkClearRect cr[2];
        memset(&ca, 0, sizeof ca); memset(cr, 0, sizeof cr);
        ca.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; ca.colorAttachment = 0; ca.clearValue.color.float32[3] = 1.0f;
        cr[0].rect.extent.width = (uint32_t)R.pass_w; cr[0].rect.extent.height = (uint32_t)bar; cr[0].layerCount = 1;
        cr[1] = cr[0]; cr[1].rect.offset.y = h - bar;
        vkCmdClearAttachments(R.cmd, 1, &ca, 2, cr);
    }
}
static void game_2d_indirect(void) {}
static void game_2d_viewport(float *x, float *y, float *w, float *h) { (void)x; (void)y; (void)w; (void)h; }
