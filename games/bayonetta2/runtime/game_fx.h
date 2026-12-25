#ifndef B2_GAME_FX_H
#define B2_GAME_FX_H
/* What the renderer knows of Bayonetta 2: Affogato's runtime/nvn_vk_game_fx.h includes this first and fills in the rest. */

enum { B2_FX_AA = 16 };                            /* its cutscenes' edge filter (issue 51); its tone map and bloom are found without hashes */
#define game_stage_fx game_stage_fx
static int game_stage_fx(uint64_t h) { return h == 0x7417553987c23fd4ULL || h == 0xa9038719bb50c954ULL ? B2_FX_AA : 0; }

/* issue 51: Bayonetta 2's cutscene edge filter (two fragment stages, game_stage_fx B2_FX_AA: edge detection, then the blend) steps
 * through the picture in constants of the console's 1280x720: 1, 1.5, 3.5, 5.5 and 7.5 pixels. On a scaled image a step
 * was that many times too wide (3 to 22 pixels at 3.0) and edges got a second, blurry copy. The constants are multiplied
 * by 1280 / width and 720 / height of the image the stage reads, so a step is the image's pixel again; 1.0 at the game's size. */
static void game_stage_patch_text(int patch, char **glsl) {
    (void)patch;
    static const uint32_t kx[5] = {0x3a4ccccd, 0x3a99999a, 0x3b333333, 0x3b8ccccd, 0x3bc00000}, ky[5] = {0x3ab60b61, 0x3b088889, 0x3b9f49f5, 0x3bfa4fa5, 0x3c2aaaab};
    static const char def[] = "#define mx_aa_x (1280.0 / float(textureSize(mx_t0_sampler2D, 0).x))\n#define mx_aa_y (720.0 / float(textureSize(mx_t0_sampler2D, 0).y))\n";
    char *t = *glsl, *m = strstr(t, "\nvoid main() {"), *o, *w;
    int n = 0;
    if (!m || !strstr(t, "uniform sampler2D mx_t0_sampler2D;") || !(o = malloc(strlen(t) * 2 + sizeof def))) return;
    memcpy(o, t, (size_t)(m + 1 - t)); w = o + (m + 1 - t);
    memcpy(w, def, sizeof def - 1); w += sizeof def - 1;
    for (const char *r = m + 1; *r; ) {
        unsigned v; int axis = 0;
        if (!strncmp(r, "F(0x", 4) && sscanf(r + 4, "%8x", &v) == 1 && !strncmp(r + 12, "u)", 2)) {
            for (int i = 0; i < 5; i++) { if ((v & 0x7fffffffu) == kx[i]) axis = 1; if ((v & 0x7fffffffu) == ky[i]) axis = 2; }
            if (axis) { w += sprintf(w, "(%.14s * mx_aa_%c)", r, axis == 1 ? 'x' : 'y'); r += 14; n++; continue; }
        }
        *w++ = *r++;
    }
    *w = 0;
    free(t); *glsl = o;
    { static int said; if (!said++) { printf("nvn_vk_scale: cutscene edge filter: its 1280x720 steps follow the scaled image (%d constants in the first stage; issue 51)\n", n); fflush(stdout); } }
}
#define game_stage_patch game_stage_patch
static float rs_scale(void), rs_render_scale(void), rs_shape(void), rs_shadow_scale(void);
static int game_stage_patch(int fx) {              /* on scaled images only. TEST: AG_VK_AA_STEPS=0 = the steps as they were */
    static int off = -1;
    if (fx != B2_FX_AA) return 0;
    if (off < 0) { const char *e = getenv("AG_VK_AA_STEPS"); off = e && !atoi(e); }
    return !off && (rs_scale() != 1.0f || rs_render_scale() != 1.0f || rs_shape() != 1.0f || rs_shadow_scale() != 1.0f);
}

/* shadow_scale: the atlas of the sun's shadow, two 1024 x 1024 cascades one above the other */
#define game_shadow_map game_shadow_map
static int game_shadow_map(int format, int target, int w, int h, int layers) {
    (void)format;
    return (target == 1 || target == 5) && layers == 1 && w == 1024 && h == 2048;
}

#define GAME_RS_FLOOR 1.0f                         /* an upscaler's quality mode never draws the scene below 720p */
#define GAME_RS_SMALL_SOURCES 1                    /* the bloom's 320x176 reads a reduced copy (issue 56) */
#define GAME_RT16_ALSO(w, h) ((w) == 320 && (h) == 176)      /* that target, 2.3 % off the window's shape */
#define GAME_SCENE_READER 1                        /* the upscaler runs before the draw that reads the finished scene (issues 42, 101) */
#define GAME_SCENE_LDR 1                           /* the scene is RGBA8 */
#define GAME_CUT_DISTANCE 100.0f                   /* its camera moves 5 to 11 units a frame in play */
#define GAME_MV_PAIR 1                             /* an object's matrices come out of a pool, at another address every frame */
#define GAME_MV_CAM 4
#define GAME_MV_PAL 5                              /* the bones, or 8 for the stages that read that one */
#define GAME_MV_PAL2 8
#endif
