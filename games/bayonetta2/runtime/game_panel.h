/* Moon River's night-river look of the settings panel and the first-start screen (Affogato's pcmenu.c includes this in place of
 * its own look and draws the rows, tabs and texts with it). The same look as the launcher's (../launcher/ui/launcher.rcss).
 * Marcellus: SIL OFL 1.1, OFL-Marcellus.txt. */
#include <time.h>
static const unsigned char k_font_head[] = {
#embed "Marcellus-pcmenu.ttf"
};
static stbtt_fontinfo g_f_head;
static int panel_fonts(void) { return stbtt_InitFont(&g_f_head, k_font_head, stbtt_GetFontOffsetForIndex(k_font_head, 0)); }
#define PANEL_HEAD (&g_f_head)
#define PANEL_LABEL(sel) (&g_f_head)
#define PANEL_LEFT 40
#define PANEL_LABEL_X 16
#define PANEL_ROWS_SLIDE 0
static const Rgb C_SKY0      = { 23,   8,   3},            /* #030817 */
                 C_SKY1      = { 51,  20,   7},            /* #071433 */
                 C_SKY2      = { 84,  37,  12},            /* #0c2554 */
                 C_SKY3      = { 61,  26,   8},            /* #081a3d */
                 C_RIV0      = { 73,  33,  10},            /* #0a2149 */
                 C_RIV1      = { 40,  15,   5},            /* #050f28 */
                 C_RIV2      = { 29,  10,   3},            /* #030a1d */
                 C_RIV_EDGE  = {255, 220, 160},            /* #a0dcff */
                 C_DISC      = { 66,  28,  11},            /* #0b1c42 */
                 C_WHITE     = {255, 255, 255},            /* #ffffff */
                 C_ICE       = {255, 252, 239},            /* #effcff */
                 C_INK       = {255, 247, 223},            /* #dff7ff */
                 C_BODY      = {246, 233, 207},            /* #cfe9f6 */
                 C_BAND_TXT  = {249, 238, 214},            /* #d6eef9 */
                 C_CRUMB     = {234, 211, 159},            /* #9fd3ea */
                 C_SUB       = {220, 201, 169},            /* #a9c9dc */
                 C_MUTE      = {204, 179, 143},            /* #8fb3cc */
                 C_DIM       = {153, 127,  95},            /* #5f7f99 */
                 C_CYAN      = {255, 230, 111},            /* #6fe6ff */
                 C_CYAN_MID  = {224, 182,  63},            /* #3fb6e0 */
                 C_BAND_GLOW = {180, 120,  40},            /* #2878b4 */
                 C_GOLD      = {122, 207, 255},            /* #ffcf7a */
                 C_ERR       = {189, 179, 255},            /* #ffb3bd */
                 C_ERR_DOT   = {122, 107, 255},            /* #ff6b7a */
                 C_FOOT      = { 16,   5,   1},            /* #010510 */
                 C_VIG       = { 12,   3,   0};            /* #00030c */
/* what pcmenu.c calls them */
static const Rgb C_PANEL    = { 40,  15,   5};             /* the performance overlay's box: #050f28 */
static const Rgb C_BORDER   = {120,  78,  30};
static const Rgb C_ROW_SEL  = { 92,  52,  18};
#define C_TEXT         C_INK
#define C_MUTED        C_MUTE
#define C_ACCENT       C_CYAN
#define C_RED          C_GOLD                              /* waits for the next start: the launcher's gold diamond */
#define C_TAB_ON       C_ICE
#define C_SEL_TEXT     C_WHITE
#define C_SEL_VALUE    C_WHITE
#define C_SEL_KEY2     C_CYAN
#define C_SEL_MUTED    C_DIM
#define C_SEL_LINE     C_CYAN
#define C_SEL_LINE_CAP C_GOLD
#define C_NOTE         C_CYAN

static float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static float smoothstepf(float a, float b, float x) { float t = clampf((x - a) / (b - a), 0, 1); return t * t * (3 - 2 * t); }
static float covf(float d) { return clampf(0.5f - d, 0, 1); }
static void put_pre(int x, int y, const float c[4], float a) {
    if (x < 0 || y < 0 || x >= g_pw || y >= g_ph || a <= 0) return;
    if (g_to) { layer_blend(x, y, c[0] * a, c[1] * a, c[2] * a, clampf(c[3] * a / 255.0f, 0, 1)); return; }
    uint8_t *p = g_px + ((size_t)y * g_pw + x) * 4;
    float k = 1 - clampf(c[3] * a / 255.0f, 0, 1);
    int b = (int)(p[0] * k + c[0] * a + 0.5f), g = (int)(p[1] * k + c[1] * a + 0.5f), r = (int)(p[2] * k + c[2] * a + 0.5f);
    p[0] = (uint8_t)(b > 255 ? 255 : b); p[1] = (uint8_t)(g > 255 ? 255 : g); p[2] = (uint8_t)(r > 255 ? 255 : r);
}
static void hgrad_a(int x, int y, int w, int h, Rgb a, Rgb b, float a0, float a1) {
    if (w <= 0 || h <= 0) return;
    for (int i = 0; i < w; i++) {
        float t = (float)i / (w > 1 ? w - 1 : 1);
        rect(x + i, y, 1, h, mix(a, b, t), a0 + (a1 - a0) * t);
    }
}
static void hfade_center(int x, int y, int w, int h, Rgb c, float peak_a) {      /* gen:fade?d=c: 0 -> peak_a -> 0 */
    if (w <= 0 || h <= 0) return;
    for (int i = 0; i < w; i++) {
        float u = (i + 0.5f) / w;
        float a = (1.0f - fabsf(u * 2.0f - 1.0f)) * peak_a;
        if (a > 0.002f) rect(x + i, y, 1, h, c, a);
    }
}
static void vgrad_a(int x, int y, int w, int h, Rgb c0, Rgb c1, float a0, float a1) {
    if (w <= 0 || h <= 0) return;
    for (int j = 0; j < h; j++) {
        float t = (float)j / (h > 1 ? h - 1 : 1);
        rect(x, y + j, w, 1, mix(c0, c1, t), a0 + (a1 - a0) * t);
    }
}
/* ---- art: embedded 32-bit premultiplied BGRA icon (art/icon.bmp) + the ring ---- */
static const unsigned char k_art_icon[] = {
#embed "art/icon.bmp"
};
typedef struct { int w, h; const uint8_t *px; int bottom_up; } Art32;      /* premultiplied BGRA */
static Art32 g_icon;
static uint8_t *g_ring_px;                                  /* 512x512 premultiplied BGRA celestial lunar ring */
static Art32 g_ring;

static Art32 art32_bmp(const unsigned char *b, size_t n) {
    Art32 a = {0};
    if (n < 54 || b[0] != 'B' || b[1] != 'M') return a;
    uint32_t off = b[10] | (b[11] << 8) | (b[12] << 16) | ((uint32_t)b[13] << 24);
    int w = (int)(b[18] | (b[19] << 8) | (b[20] << 16) | ((uint32_t)b[21] << 24));
    int h = (int)(b[22] | (b[23] << 8) | (b[24] << 16) | ((uint32_t)b[25] << 24));
    uint16_t bpp = (uint16_t)(b[28] | (b[29] << 8));
    if (bpp != 32 || w <= 0 || h == 0) return a;
    a.bottom_up = h > 0; if (h < 0) h = -h;
    if (off + (size_t)w * (size_t)h * 4 > n) return a;
    a.w = w; a.h = h; a.px = b + off;
    return a;
}
static const uint8_t k_clear[4];
static inline const uint8_t *art32_entry(const Art32 *a, int x, int y) {
    if (x < 0 || y < 0 || x >= a->w || y >= a->h) return k_clear;
    int ry = a->bottom_up ? (a->h - 1 - y) : y;
    return a->px + ((size_t)ry * a->w + x) * 4;
}
static inline void art32_sample(const Art32 *a, float u, float v, float out[4]) {
    float fu = u - 0.5f, fv = v - 0.5f;
    int x = (int)floorf(fu), y = (int)floorf(fv);
    float fx = fu - x, fy = fv - y;
    const uint8_t *e00 = art32_entry(a, x, y), *e10 = art32_entry(a, x + 1, y), *e01 = art32_entry(a, x, y + 1), *e11 = art32_entry(a, x + 1, y + 1);
    if (!(e00[3] | e10[3] | e01[3] | e11[3])) { out[3] = 0; return; }
    float w00 = (1 - fx) * (1 - fy), w10 = fx * (1 - fy), w01 = (1 - fx) * fy, w11 = fx * fy;
    for (int k = 0; k < 4; k++) out[k] = e00[k] * w00 + e10[k] * w10 + e01[k] * w01 + e11[k] * w11;
}

/* Procedural 512x512 celestial lunar dial ring (double thin rings, 4 cardinal phase marks, star ticks) */
static void ring_over(uint8_t *px, int N, int x, int y, Rgb c, float a) {
    if (x < 0 || y < 0 || x >= N || y >= N || a <= 0) return;
    if (a > 1) a = 1;
    uint8_t *p = px + ((size_t)y * N + x) * 4;
    float k = 1 - a;
    int b = (int)(p[0] * k + c.b * a + 0.5f), g = (int)(p[1] * k + c.g * a + 0.5f), r = (int)(p[2] * k + c.r * a + 0.5f), al = (int)(p[3] * k + 255 * a + 0.5f);
    p[0] = (uint8_t)(b > 255 ? 255 : b); p[1] = (uint8_t)(g > 255 ? 255 : g); p[2] = (uint8_t)(r > 255 ? 255 : r); p[3] = (uint8_t)(al > 255 ? 255 : al);
}
static void art_ring_build(void) {
    if (g_ring_px) return;
    const int N = 512;
    g_ring_px = calloc((size_t)N * N, 4);
    if (!g_ring_px) return;
    const float c = N * 0.5f;
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
        float dx = x + 0.5f - c, dy = y + 0.5f - c, r = sqrtf(dx * dx + dy * dy);
        if (r < 200 || r > 254) continue;
        float d1 = fabsf(r - 242.0f), d2 = fabsf(r - 226.0f), d3 = fabsf(r - 214.0f);
        if (d1 < 8.0f) ring_over(g_ring_px, N, x, y, C_CYAN, expf(-(d1 * d1) / 14.0f) * 0.30f);
        float a1 = covf(d1 - 1.3f), a2 = covf(d2 - 1.0f), a3 = covf(d3 - 0.65f);
        if (a1 > 0) ring_over(g_ring_px, N, x, y, C_ICE, a1 * 0.90f);
        if (a2 > 0) ring_over(g_ring_px, N, x, y, C_CYAN, a2 * 0.72f);
        if (a3 > 0) ring_over(g_ring_px, N, x, y, C_CYAN_MID, a3 * 0.45f);
    }
    /* 12 dial marks between r=226 and r=242 (4 cardinal lunar phase markers + 8 small star dots) */
    for (int k = 0; k < 12; k++) {
        float ang = k * (3.14159265f / 6.0f) - 1.57079633f;
        float mx = c + cosf(ang) * 234.0f, my = c + sinf(ang) * 234.0f;
        int cardinal = (k % 3) == 0;
        float rad = cardinal ? 5.6f : 2.3f;
        int x0 = (int)floorf(mx - rad - 4), y0 = (int)floorf(my - rad - 4), x1 = (int)ceilf(mx + rad + 4), y1 = (int)ceilf(my + rad + 4);
        for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
            float ux = x + 0.5f - mx, uy = y + 0.5f - my, d = sqrtf(ux * ux + uy * uy);
            if (d < rad + 4) ring_over(g_ring_px, N, x, y, C_CYAN, expf(-(d * d) / (rad * rad * 0.8f)) * (cardinal ? 0.35f : 0.25f));
            if (cardinal) {
                float rim = covf(fabsf(d - rad) - 0.85f);
                if (rim > 0) ring_over(g_ring_px, N, x, y, C_ICE, rim * 0.95f);
                float inside = covf(d - (rad - 0.7f));
                if (inside > 0) {
                    int fill = k == 0 ? 1 : k == 6 ? 0 : (k == 3 ? ux >= 0 : ux <= 0);
                    if (fill) ring_over(g_ring_px, N, x, y, C_ICE, inside * 0.92f);
                }
            } else {
                float dot = covf(d - rad);
                if (dot > 0) ring_over(g_ring_px, N, x, y, C_ICE, dot * 0.88f);
            }
        }
    }
    g_ring.w = N; g_ring.h = N; g_ring.px = g_ring_px; g_ring.bottom_up = 0;
}
static void art_init(void) {
    if (!g_icon.w) g_icon = art32_bmp(k_art_icon, sizeof k_art_icon);
    if (!g_ring.w) art_ring_build();
}
#define CLIPPED(c) ((c) > -1e8f)
static void art32_blit(const Art32 *a, float x, float y, float w, float h, float alpha, float deg, float clip_x, int clip_right) {
    if (!a->w || w <= 0 || h <= 0 || alpha <= 0) return;
    float cx = x + w * 0.5f, cy = y + h * 0.5f, cs = cosf(deg * 3.14159265f / 180.0f), sn = sinf(deg * 3.14159265f / 180.0f);
    float sx = a->w / w, sy = a->h / h;
    float hw = w * 0.5f, hh = h * 0.5f, bx = fabsf(hw * cs) + fabsf(hh * sn), by = fabsf(hw * sn) + fabsf(hh * cs);
    int x0 = (int)floorf(cx - bx) - 1, y0 = (int)floorf(cy - by) - 1, x1 = (int)ceilf(cx + bx) + 1, y1 = (int)ceilf(cy + by) + 1;
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > g_pw) x1 = g_pw; if (y1 > g_ph) y1 = g_ph;
    if (CLIPPED(clip_x)) { int e = (int)floorf(clip_x); if (clip_right) { if (e > x0) x0 = e; } else if (e < x1) x1 = e; }
    for (int j = y0; j < y1; j++) for (int i = x0; i < x1; i++) {
        float dx = i + 0.5f - cx, dy = j + 0.5f - cy;
        float u = (dx * cs + dy * sn + hw) * sx, v = (-dx * sn + dy * cs + hh) * sy, c[4];
        if (u < 0 || v < 0 || u >= a->w || v >= a->h) continue;
        art32_sample(a, u, v, c);
        if (c[3] > 0) put_pre(i, j, c, alpha);
    }
}
/* ---- Moon River procedural backdrop: sky, river, live moon phase, river shimmer, vignette ---- */
static double moon_phase_now(void) {
    const char *env = getenv("AG_MOON_PHASE");
    if (env && env[0]) { double p = fmod(atof(env), 1.0); return p < 0 ? p + 1.0 : p; }
    const double SYNODIC = 29.530588853, REF_NEW = 947182440.0;
    double p = fmod(((double)time(NULL) - REF_NEW) / 86400.0 / SYNODIC, 1.0);
    return p < 0.0 ? p + 1.0 : p;
}
static void draw_sky_river(int x0, int x1, int H, float s, int river_h) {
    if (x0 < 0) x0 = 0; if (x1 > g_pw) x1 = g_pw;
    if (x1 <= x0) return;
    int ry = H - river_h;
    for (int y = 0; y < H; y++) {
        Rgb c;
        if (y < ry) {
            float t = (y + 0.5f) / H;
            c = t < 0.45f ? mix(C_SKY0, C_SKY1, t / 0.45f)
              : t < 0.72f ? mix(C_SKY1, C_SKY2, (t - 0.45f) / 0.27f)
              : mix(C_SKY2, C_SKY3, (t - 0.72f) / 0.28f);
        } else {
            float rt = (y - ry + 0.5f) / (river_h > 0 ? river_h : 1);
            c = rt < 0.70f ? mix(C_RIV0, C_RIV1, rt / 0.70f)
              : mix(C_RIV1, C_RIV2, (rt - 0.70f) / 0.30f);
        }
        rect(x0, y, x1 - x0, 1, c, 1);
    }
    int eh = (int)(1 * s + 0.5f); if (eh < 1) eh = 1;
    rect(x0, ry, x1 - x0, eh, C_RIV_EDGE, 0.16f);
}
static void draw_moon_phase(float cx, float cy, float R, float R_halo, float overall, int clip_x0, float *lit_out) {
    float phase = (float)moon_phase_now();
    float cs = cosf(2.0f * 3.14159265f * phase);
    float lit = (1.0f - cs) * 0.5f;
    if (lit_out) *lit_out = lit;
    int waxing = phase < 0.5f;
    float halo_mul = 0.25f + 0.75f * lit;
    static const float craters[4][4] = {
        { 23.0f / 95.0f,  15.0f / 95.0f, 17.0f / 95.0f, 0.35f},
        {-30.0f / 95.0f,  30.0f / 95.0f, 11.0f / 95.0f, 0.25f},
        { 10.0f / 95.0f, -40.0f / 95.0f,  9.0f / 95.0f, 0.22f},
        {-45.0f / 95.0f, -15.0f / 95.0f,  7.0f / 95.0f, 0.18f},
    };
    int x0 = (int)floorf(cx - R_halo), y0 = (int)floorf(cy - R_halo);
    int x1 = (int)ceilf(cx + R_halo), y1 = (int)ceilf(cy + R_halo);
    if (x0 < clip_x0) x0 = clip_x0; if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
    if (x1 > g_pw) x1 = g_pw; if (y1 > g_ph) y1 = g_ph;
    for (int y = y0; y < y1; y++) {
        float dy = y + 0.5f - cy;
        for (int x = x0; x < x1; x++) {
            float dx = x + 0.5f - cx, r = sqrtf(dx * dx + dy * dy);
            if (r >= R_halo) continue;
            float mb = 0, mg = 0, mr = 0, ma = 0;           /* premultiplied local composite */
            /* 1. soft blue-white halo */
            float rn = r / R_halo, ht = rn <= 0.45f ? 0.0f : (rn - 0.45f) / 0.55f;
            float hr = 170.0f + (90.0f - 170.0f) * ht, hg = 215.0f + (160.0f - 215.0f) * ht, hb = 255.0f;
            float ha = (1.0f - ht) * 0.28f * halo_mul;
            mb = hb * ha; mg = hg * ha; mr = hr * ha; ma = ha;
            /* 2. unlit disc + subtle rim + lit crescent/gibbous face */
            if (r < R + 1.5f) {
                float dcov = covf(r - R);
                if (dcov > 0) {
                    float a = 0.55f * dcov, k = 1 - a;
                    mb = mb * k + 74 * a; mg = mg * k + 37 * a; mr = mr * k + 19 * a; ma = ma * k + a;
                }
                float rcov = covf(fabsf(r - R) - 0.55f);
                if (rcov > 0) {
                    float a = 0.16f * rcov, k = 1 - a;
                    mb = mb * k + 255 * a; mg = mg * k + 215 * a; mr = mr * k + 170 * a; ma = ma * k + a;
                }
                if (dcov > 0) {
                    float w = sqrtf(R * R > dy * dy ? R * R - dy * dy : 0);
                    float xt = (waxing ? cs : -cs) * w;
                    float sx = waxing ? (dx - xt) : (xt - dx);
                    float slope = w > 1.0f ? (fabsf(cs) * fabsf(dy) / w) : 4.0f;
                    float lcov = dcov * clampf(0.5f + sx / sqrtf(1.0f + slope * slope), 0, 1);
                    if (lcov > 0) {
                        float gt = clampf(sqrtf((dx + 0.24f * R) * (dx + 0.24f * R) + (dy + 0.28f * R) * (dy + 0.28f * R)) / (1.4f * R), 0, 1);
                        float fr, fg, fb;
                        if (gt < 0.55f) { float u = gt / 0.55f; fr = 251 + (224 - 251) * u; fg = 253 + (236 - 253) * u; fb = 255 + (251 - 255) * u; }
                        else { float u = (gt - 0.55f) / 0.45f; fr = 224 + (169 - 224) * u; fg = 236 + (192 - 236) * u; fb = 251 + (224 - 251) * u; }
                        float nx = dx / R, ny = dy / R;
                        for (int c = 0; c < 4; c++) {
                            float cd = (sqrtf((nx - craters[c][0]) * (nx - craters[c][0]) + (ny - craters[c][1]) * (ny - craters[c][1])) - craters[c][2]) * R;
                            float ca = covf(cd) * craters[c][3];
                            if (ca > 0) { fr = fr * (1 - ca) + 120 * ca; fg = fg * (1 - ca) + 150 * ca; fb = fb * (1 - ca) + 190 * ca; }
                        }
                        float k = 1 - lcov;
                        mb = mb * k + fb * lcov; mg = mg * k + fg * lcov; mr = mr * k + fr * lcov; ma = ma * k + lcov;
                    }
                }
            }
            if (ma > 0.001f) {
                float col[4] = {mb, mg, mr, ma * 255.0f};
                put_pre(x, y, col, overall);
            }
        }
    }
}
static void draw_shimmer(float cx, int river_y, float rw, float rh, float s, float lit, float overall, int clip_x0) {
    int x0 = (int)floorf(cx - rw * 0.5f), x1 = (int)ceilf(cx + rw * 0.5f);
    int y0 = river_y + 2, y1 = (int)ceilf(river_y + rh);
    if (x0 < clip_x0) x0 = clip_x0; if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
    if (x1 > g_pw) x1 = g_pw; if (y1 > g_ph) y1 = g_ph;
    float mul = overall * (0.35f + 0.65f * lit);
    Rgb c = {255, 240, 220};
    for (int y = y0; y < y1; y++) {
        float y_dp = (y - river_y + 0.5f) / s;
        float mod = fmodf(y_dp, 9.0f);
        float stripe = mod < 6.5f ? 0 : mod < 7.5f ? (mod - 6.5f) : mod <= 8.5f ? 1.0f : clampf(9.5f - mod, 0, 1);
        if (stripe <= 0) continue;
        float v = (y - river_y + 0.5f) / rh;
        for (int x = x0; x < x1; x++) {
            float u = (x + 0.5f - cx) / rw;
            float d = sqrtf((u / 0.5f) * (u / 0.5f) + (v / 0.5f) * (v / 0.5f));
            float mask = 1.0f - smoothstepf(0.20f, 0.78f, d);
            float a = stripe * 0.55f * mask * mul;
            if (a > 0.004f) put(x, y, c, a);
        }
    }
}
static void draw_vignette(int x0, int x1, int H, float strength) {
    if (x0 < 0) x0 = 0; if (x1 > g_pw) x1 = g_pw;
    float w = (float)(x1 - x0);
    if (w <= 1 || H <= 1) return;
    for (int y = 0; y < H; y++) {
        float dy = ((y + 0.5f) / H - 0.45f) / 0.70f, dy2 = dy * dy;
        for (int x = x0; x < x1; x++) {
            float dx = ((x - x0 + 0.5f) / w - 0.50f) / 0.75f;
            float d = sqrtf(dx * dx + dy2);
            if (d > 0.55f) put(x, y, C_VIG, clampf((d - 0.55f) / 0.45f, 0, 1) * strength);
        }
    }
}
/* Fast O(W*H) separable running-sum box blur on an 8-bit alpha mask (two passes approximate a smooth Gaussian glow) */
static void blur_alpha(uint8_t *src, uint8_t *tmp, int w, int h, int rad) {
    if (rad <= 0 || w <= 0 || h <= 0) return;
    int diam = rad * 2 + 1;
    for (int y = 0; y < h; y++) {
        const uint8_t *r = src + (size_t)y * w;
        uint8_t *d = tmp + (size_t)y * w;
        int sum = r[0] * (rad + 1);
        for (int k = 1; k <= rad; k++) sum += r[k < w ? k : w - 1];
        for (int x = 0; x < w; x++) {
            d[x] = (uint8_t)((sum + rad) / diam);
            int xr = x + rad + 1, xl = x - rad;
            sum += r[xr < w ? xr : w - 1] - r[xl >= 0 ? xl : 0];
        }
    }
    for (int x = 0; x < w; x++) {
        int sum = tmp[x] * (rad + 1);
        for (int k = 1; k <= rad; k++) sum += tmp[(size_t)(k < h ? k : h - 1) * w + x];
        for (int y = 0; y < h; y++) {
            src[(size_t)y * w + x] = (uint8_t)((sum + rad) / diam);
            int yd = y + rad + 1, yu = y - rad;
            sum += tmp[(size_t)(yd < h ? yd : h - 1) * w + x] - tmp[(size_t)(yu >= 0 ? yu : 0) * w + x];
        }
    }
}
static float text_glow(const stbtt_fontinfo *f, float x, int base, const char *s, float px, Rgb col, Rgb glow_c, float glow_rad, float glow_a, float track) {
    int rad = (int)(glow_rad + 0.5f);
    if (rad < 1) rad = 1;
    if (rad > 24) rad = 24;
    int pad = rad * 2 + 2;
    float tw = text_w(f, s, px, track);
    int bw = (int)ceilf(tw) + pad * 2 + 8, bh = (int)ceilf(px * 1.45f) + pad * 2 + 8;
    int ox = (int)floorf(x) - pad - 2, oy = base - (int)ceilf(px * 1.05f) - pad - 2;
    if (bw > 0 && bh > 0 && bw <= 2400 && bh <= 600) {
        size_t sz = (size_t)bw * bh;
        uint8_t *m = calloc(sz, 1), *tmp = malloc(sz);
        if (m && tmp) {
            static uint8_t gbuf[384 * 384];
            float sc = stbtt_ScaleForPixelHeight(f, px), pen = x;
            int prev = 0, adv, lsb;
            const char *p = s;
            while (*p) {
                int c = utf8(&p), x0, y0, x1, y1;
                if (prev) pen += sc * stbtt_GetCodepointKernAdvance(f, prev, c);
                float fx = pen - floorf(pen);
                stbtt_GetCodepointBitmapBoxSubpixel(f, c, sc, sc, fx, 0, &x0, &y0, &x1, &y1);
                int gw = x1 - x0, gh = y1 - y0;
                if (gw > 0 && gh > 0 && gw <= 384 && gh <= 384) {
                    stbtt_MakeCodepointBitmapSubpixel(f, gbuf, gw, gh, gw, sc, sc, fx, 0, c);
                    int gx = (int)floorf(pen) + x0 - ox, gy = base + y0 - oy;
                    for (int j = 0; j < gh; j++) {
                        int dy = gy + j; if (dy < 0 || dy >= bh) continue;
                        for (int i = 0; i < gw; i++) {
                            int dx = gx + i; if (dx < 0 || dx >= bw) continue;
                            int v = m[(size_t)dy * bw + dx] + gbuf[j * gw + i];
                            m[(size_t)dy * bw + dx] = (uint8_t)(v > 255 ? 255 : v);
                        }
                    }
                }
                stbtt_GetCodepointHMetrics(f, c, &adv, &lsb);
                pen += adv * sc + track;
                prev = c;
            }
            blur_alpha(m, tmp, bw, bh, rad);
            blur_alpha(m, tmp, bw, bh, rad);
            for (int j = 0; j < bh; j++) for (int i = 0; i < bw; i++) {
                uint8_t v = m[(size_t)j * bw + i];
                if (v) put(ox + i, oy + j, glow_c, (v / 255.0f) * glow_a);
            }
        }
        free(m); free(tmp);
    }
    return text(f, x, base, s, px, col, track);
}
/* the ground: night sky, river, the moon as it is tonight and its ring; the drawer's cyan edge */
static void panel_ground(int W, int H, float s, float edge) {
    int ex = (int)edge, river_h = (int)(196 * s), bw = (int)(2 * s + 0.5f) < 1 ? 1 : (int)(2 * s + 0.5f), shw = (int)(52 * s), bloom = (int)(14 * s);
    float mx = (float)W - 142 * s, my = 215 * s, mr = 74 * s, rr = mr * 1.48f, lit = 0.5f;
    art_init();
    draw_sky_river(0, W, H, s, river_h);
    draw_moon_phase(mx, my, mr, mr * 2.4f, 0.13f, ex, &lit);
    draw_shimmer(mx, H - river_h, 230 * s, 170 * s, s, lit, 0.18f, ex);
    draw_vignette(ex, W, H, 0.42f);
    art32_blit(&g_ring, mx - rr, my - rr, 2 * rr, 2 * rr, 0.14f, 0, edge, 1);
    for (int i = 0; i < shw && ex - 1 - i >= 0; i++) {     /* (left of the edge: only seen when the panel cannot be laid over the game) */
        float u = 1.0f - (float)i / (shw > 1 ? shw : 1);
        rect(ex - 1 - i, 0, 1, H, C_VIG, u * u * 0.56f);
        if (i < 16 * s) rect(ex - 1 - i, 0, 1, H, C_CYAN, expf(-(float)(i * i) / (36 * s * s)) * 0.28f);
    }
    for (int i = 0; i < bloom && ex + i < W; i++) rect(ex + i, 0, 1, H, C_CYAN, expf(-(float)(i * i) / (28 * s * s)) * 0.22f);
    for (int y = 0; y < H; y++) rect(ex, y, bw, 1, C_CYAN, 0.42f + 0.40f * sinf((y + 0.5f) / H * 3.14159265f));
}
static void panel_sel(float left, float y, float width, float rowh, float s, int cap, int row) {      /* under the chosen row; cap: it waits for a key */
    Rgb c = cap ? C_GOLD : C_CYAN;
    int x = (int)left, y0 = (int)y, w = (int)width, h = (int)rowh, barw = (int)(2.5f * s + 0.5f) < 2 ? 2 : (int)(2.5f * s + 0.5f);
    (void)row;
    hgrad_a(x, y0, w, h, c, c, 0.16f, 0.02f);
    hgrad_a(x, y0, (int)(12 * s), h, c, c, 0.20f, 0.0f);
    rect(x, y0, barw, h, c, 0.95f);
    hgrad_a(x, y0, w, 1, c, c, 0.30f, 0.04f);
    hgrad_a(x, y0 + h - 1, w, 1, c, c, 0.28f, 0.04f);
}
static void panel_row(float left, float y, float width, float rowh, float s) {      /* under the other rows */
    (void)s;
    rect((int)left, (int)y + (int)rowh - 1, (int)width, 1, C_CYAN, 0.11f);
}
static void panel_foot(int ex, int W, int H, float band_y, float s) {      /* under the help text and the button hints */
    int bh = (int)(54 * s), fh = (int)(58 * s);
    hfade_center(ex, (int)band_y, W - ex, bh, C_BAND_GLOW, 0.24f);
    hfade_center(ex, (int)band_y, W - ex, 1, C_CYAN, 0.42f);
    hfade_center(ex, (int)band_y + bh - 1, W - ex, 1, C_CYAN, 0.42f);
    vgrad_a(ex, H - fh, W - ex, fh, C_FOOT, C_FOOT, 0.12f, 0.86f);
}

/* ---- First-start shader preparation screen (nvn_vk_draw.c prep_first_hold) ----
 * Matches the Moon River launcher's Building screen: full night sky + river shimmer, Moon River breadcrumb,
 * centered-right dark moon disc with rising lit moonlight fill, glowing cyan clockwise progress ring and the
 * celestial ring. */
static void prep_disc_geom(int W, int H, float s, float *cx, float *cy, float *r_disc, float *r_ring) {
    *cx = W * 0.66f;
    *cy = H * 0.46f;
    *r_disc = 136 * s;
    *r_ring = 156 * s;
}
static void draw_prep(int W, int H) {
    float s = scale_of(W, H), cx, cy, rd, rr;
    art_init();
    alloc_panel(W, H);
    if (!g_px) return;
    g_rect[0] = 0; g_rect[1] = 0; g_rect[2] = W; g_rect[3] = H;
    prep_disc_geom(W, H, s, &cx, &cy, &rd, &rr);
    if (g_bg && (g_bg_w != W || g_bg_h != H)) { free(g_bg); g_bg = NULL; }
    if (!g_bg) {
        int river_h = (int)(206 * s);
        draw_sky_river(0, W, H, s, river_h);
        draw_shimmer(cx, H - river_h, 280 * s, 180 * s, s, 0.75f, 0.40f, 0);
        draw_vignette(0, W, H, 0.65f);
        /* Static moon disc base + rim + outer faint track ring (matching launcher gen:builddisc) */
        int x0 = (int)floorf(cx - rr - 6 * s), y0 = (int)floorf(cy - rr - 6 * s);
        int x1 = (int)ceilf(cx + rr + 6 * s), y1 = (int)ceilf(cy + rr + 6 * s);
        if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > W) x1 = W; if (y1 > H) y1 = H;
        for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
            float r = sqrtf((x + 0.5f - cx) * (x + 0.5f - cx) + (y + 0.5f - cy) * (y + 0.5f - cy));
            float fc = covf(r - rd);
            if (fc > 0) put(x, y, C_DISC, fc);
            float ec = covf(fabsf(r - rd) - 0.7f * s);
            if (ec > 0) put(x, y, C_RIV_EDGE, 0.22f * ec);
            float tc = covf(fabsf(r - rr) - 1.5f * s);
            if (tc > 0) put(x, y, C_CYAN, 0.14f * tc);
        }
        art32_blit(&g_ring, cx - rr - 24 * s, cy - rr - 24 * s, 2 * (rr + 24 * s), 2 * (rr + 24 * s), 0.24f, 0, NOCLIP, 0);
        /* Top-left breadcrumb (Moon River — First start) */
        float hy = 38 * s, ic = 32 * s, cpx = 21 * s;
        int cbase = (int)(hy + ic * 0.5f + cpx * 0.34f);
        art32_blit(&g_icon, 56 * s, hy, ic, ic, 1.0f, 0, NOCLIP, 0);
        float hx = text(&g_f_head, 56 * s + ic + 10 * s, cbase, "Moon River", cpx, C_CRUMB, 0.4f * s) + 14 * s;
        rect((int)hx, (int)(hy + ic * 0.5f), (int)(24 * s), (int)(1.2f * s + 0.5f) ? (int)(1.2f * s + 0.5f) : 1, C_CYAN_MID, 0.9f);
        hx += 24 * s + 14 * s;
        text_glow(&g_f_head, hx, cbase, "First start", cpx, C_ICE, C_CYAN, 4.5f * s, 0.55f, 0.4f * s);
        /* Left lead column */
        float lx = 68 * s, ly = 218 * s, ttl = 44 * s;
        text_glow(&g_f_head, lx, (int)(ly + ttl * 0.78f), "Preparing shaders", ttl, C_ICE, C_CYAN, 5.5f * s, 0.48f, 0);
        hgrad_a((int)lx, (int)(ly + ttl * 1.12f), (int)(240 * s), 1, C_CYAN, C_CYAN, 0.75f, 0.0f);
        text(&g_f_ui, lx, (int)(ly + ttl * 1.12f + 36 * s), "Compiling shader pipelines for your GPU.", 18 * s, C_BODY, 0.2f * s);
        text(&g_f_ui, lx, (int)(ly + ttl * 1.12f + 68 * s), "This happens once per GPU, driver, or update.", 15.5f * s, C_MUTE, 0.2f * s);
        text(&g_f_ui, lx, (int)(ly + ttl * 1.12f + 94 * s), "Closing the window keeps everything built so far.", 15.5f * s, C_MUTE, 0.2f * s);
        /* Bottom status band + footer */
        int band_y = (int)(H - 102 * s), bh = (int)(40 * s), foot_y = (int)(H - 58 * s), fh = H - foot_y;
        hfade_center(0, band_y, W, bh, C_BAND_GLOW, 0.22f);
        const char *bn = "First start only  \xC2\xB7  Closing the window keeps what is done.";
        float bw = text_w(&g_f_ui, bn, 16 * s, 0.3f * s);
        text(&g_f_ui, (W - bw) * 0.5f, band_y + (int)(bh * 0.5f + 5.5f * s), bn, 16 * s, C_BAND_TXT, 0.3f * s);
        vgrad_a(0, foot_y, W, fh, C_FOOT, C_FOOT, 0.12f, 0.86f);
        float fic = 26 * s;
        art32_blit(&g_icon, 44 * s, foot_y + (fh - fic) * 0.5f, fic, fic, 1.0f, 0, NOCLIP, 0);
        text(&g_f_ui, 44 * s + fic + 12 * s, foot_y + (int)(fh * 0.56f + 4 * s), g_prep.info, 15 * s, C_SUB, 0.3f * s);
        g_bg = malloc((size_t)W * H * 4); g_bg_w = W; g_bg_h = H;
        if (g_bg) memcpy(g_bg, g_px, (size_t)W * H * 4);
    } else memcpy(g_px, g_bg, (size_t)W * H * 4);

    /* Rising lit moon fill inside the disc (matching launcher gen:moonfill) */
    float frac = clampf(g_prep.pct / 100.0f, 0, 1);
    if (frac > 0.002f) {
        float cut_y = (cy + rd) - frac * (2.0f * rd);
        int x0 = (int)floorf(cx - rd - 1), x1 = (int)ceilf(cx + rd + 1);
        int y0 = (int)floorf(cut_y - 1), y1 = (int)ceilf(cy + rd + 1);
        if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > W) x1 = W; if (y1 > H) y1 = H;
        for (int y = y0; y < y1; y++) {
            float rcov = clampf((y + 0.5f) - cut_y + 0.5f, 0, 1);
            if (rcov <= 0) continue;
            float dy = y + 0.5f - cy;
            for (int x = x0; x < x1; x++) {
                float dx = x + 0.5f - cx;
                float c = covf(sqrtf(dx * dx + dy * dy) - (rd - 1.0f)) * rcov;
                if (c <= 0) continue;
                float gx = (dx / (2 * rd) + 0.5f) - 0.40f, gy = (dy / (2 * rd) + 0.5f) - 0.38f;
                float gt = clampf(sqrtf(gx * gx + gy * gy) / 0.72f, 0, 1);
                float r, g, b;
                if (gt < 0.60f) { float u = gt / 0.60f; r = 251 + (207 - 251) * u; g = 253 + (224 - 253) * u; b = 255 + (245 - 255) * u; }
                else { float u = (gt - 0.60f) / 0.40f; r = 207 + (143 - 207) * u; g = 224 + (169 - 224) * u; b = 245 + (208 - 245) * u; }
                Rgb mc = {(uint8_t)b, (uint8_t)g, (uint8_t)r};
                put(x, y, mc, 0.28f * c);
            }
        }
    }
    /* Glowing cyan clockwise progress arc from 12 o'clock with smooth rounded glowing end-caps (matching launcher gen:glowring) */
    if (frac > 0.002f) {
        const float TAU = 6.28318530f;
        float max_ang = frac * TAU;
        float glow_span = 18 * s;
        float ex0 = cx, ey0 = cy - rr;
        float ex1 = cx + sinf(max_ang) * rr, ey1 = cy - cosf(max_ang) * rr;
        int x0 = (int)floorf(cx - rr - glow_span), x1 = (int)ceilf(cx + rr + glow_span);
        int y0 = (int)floorf(cy - rr - glow_span), y1 = (int)ceilf(cy + rr + glow_span);
        if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > W) x1 = W; if (y1 > H) y1 = H;
        for (int y = y0; y < y1; y++) {
            float dy = y + 0.5f - cy;
            for (int x = x0; x < x1; x++) {
                float dx = x + 0.5f - cx, rad_d = sqrtf(dx * dx + dy * dy), dist = fabsf(rad_d - rr);
                if (dist > glow_span) continue;
                float ang = atan2f(dx, -dy);               /* 0 at top, clockwise 0 .. 2pi */
                if (ang < 0) ang += TAU;
                if (frac < 0.999f && ang > max_ang) {
                    float d0 = sqrtf((x + 0.5f - ex0) * (x + 0.5f - ex0) + (y + 0.5f - ey0) * (y + 0.5f - ey0));
                    float d1 = sqrtf((x + 0.5f - ex1) * (x + 0.5f - ex1) + (y + 0.5f - ey1) * (y + 0.5f - ey1));
                    dist = d0 < d1 ? d0 : d1;
                    if (dist > glow_span) continue;
                }
                float dn = dist / s;
                float halo = expf(-(dn * dn) / 36.0f) * 0.55f;
                float core = covf(dist - 1.6f * s);
                float a = clampf(halo + core * (1.0f - halo), 0, 1);
                if (a > 0.004f) {
                    Rgb gc = {
                        (uint8_t)(C_CYAN.b + (255 - C_CYAN.b) * core * 0.4f),
                        (uint8_t)(C_CYAN.g + (252 - C_CYAN.g) * core * 0.4f),
                        (uint8_t)(C_CYAN.r + (235 - C_CYAN.r) * core * 0.4f)
                    };
                    put(x, y, gc, a);
                }
            }
        }
    }
    /* Centered Marcellus percentage + stage & ETA notes inside the moon disc */
    char num[32], t1[64], t2[64];
    snprintf(num, sizeof num, "%d", g_prep.pct);
    float big = 78 * s, sym = 32 * s;
    float nw = text_w(&g_f_head, num, big, 0), sw = text_w(&g_f_head, "%", sym, 0);
    int pb = (int)(cy + big * 0.24f);
    float nx = cx - (nw + 3 * s + sw) * 0.5f;
    text_glow(&g_f_head, nx, pb, num, big, C_ICE, C_CYAN, 6.0f * s, 0.55f, 0);
    text_glow(&g_f_head, nx + nw + 3 * s, pb, "%", sym, C_ICE, C_CYAN, 4.0f * s, 0.45f, 0);
    if (g_prep.reading) snprintf(t1, sizeof t1, "reading the game data");
    else snprintf(t1, sizeof t1, "%lld of about %lld stages", g_prep.done, g_prep.total);
    float w1 = text_w(&g_f_ui, t1, 15 * s, 0.2f * s);
    text(&g_f_ui, cx - w1 * 0.5f, pb + (int)(30 * s), t1, 15 * s, C_SUB, 0.2f * s);
    if (g_prep.eta >= 0) snprintf(t2, sizeof t2, "about %d:%02d left", g_prep.eta / 60, g_prep.eta % 60);
    else snprintf(t2, sizeof t2, "working out the time left");
    float w2 = text_w(&g_f_ui, t2, 14 * s, 0.2f * s);
    text(&g_f_ui, cx - w2 * 0.5f, pb + (int)(52 * s), t2, 14 * s, C_MUTE, 0.2f * s);
}
