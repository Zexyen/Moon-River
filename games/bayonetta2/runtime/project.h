/* Moon River's identity and settings: what the shared runtime, launcher and build tool (affogato/) know of this game. The
 * names are read by C, C++, resources, CMake and agbuild's build.rs, which takes the lines `#define PROJECT_X "..."` as they
 * are. affogato/runtime/game_options.h explains every GAME_* setting and has its default. */
#ifndef PROJECT_H
#define PROJECT_H
#define PROJECT_NAME "Moon River"        /* as the player sees it: window titles, messages, shortcuts */
#define PROJECT_SLUG "moon-river"        /* window and desktop ids; the programs are moon-river-launcher and moon-river-game */
#define PROJECT_ENV "MR"                 /* the players' variables: MR_X is read as AG_X */
#define PROJECT_REPO "Zexyen/Moon-River"         /* the launcher updates from its releases */
#define PROJECT_APPIMAGE_NAME "MoonRiver"        /* the AppImage's folder beside it, since the first release */
#define PROJECT_PACK_EXT "mrx"           /* index.mrx: the texture packs players have */

#define LAUNCHER_FONTS {"Marcellus-Regular.ttf", "Marcellus", 400}      /* launcher/ui/fonts */
#define LAUNCHER_ROWS {"icon", "Launcher icon", "On the launcher's window and in the corner of these screens", \
    {{"river", "Moon and river"}, {"ornate", "Ornate dial"}}, 4, nullptr, "/launcher.ini"},      /* launcher/launcher_app.h */

/* The folders the game has text for (its control data). */
#define GAME_LANGUAGES(X) \
    X("en-US", "English (US)") X("en-GB", "English (UK)") X("fr", "French") X("fr-CA", "French (Canada)") X("de", "German") \
    X("it", "Italian") X("es", "Spanish") X("es-419", "Spanish (LatAm)") X("nl", "Dutch") X("ja", "Japanese") X("ko", "Korean") \
    X("zh-Hans", "Chinese (Simp.)") X("zh-Hant", "Chinese (Trad.)") X("ru", "Russian")

#define GAME_IMPORTS register_b2_imports         /* b2_imports.c: imports of nnSdk 3.6.0 this game alone uses */
#define GAME_NNSDK 360                           /* nn::nvn's structs as main 1.2.0 has them */
#define GAME_PAD_POLL b2_pad_poll                /* b2_hooks.c, these three */
#define GAME_TEX_PACK_DIR b2_tex_pack_dir
#define GAME_FS_HOOKS 1

#define GAME_FPS 60
#define GAME_FLASHLOG 0
#define GAME_HAS_RAY_TRACING 0
#define GAME_SWITCHES(X) \
    X(WIIU_TEXTURES, "wiiu_textures", "Wii U textures", "Used once they are imported from your Wii U disc dump", \
      "On: the textures you imported from your Wii U dump with the launcher take the place of the Switch's. Applies at the next start.")
#define GAME_PAD_SWITCHES(X) \
    X(DPAD_WEAPONS, "dpad_weapon_sets", "D-pad weapon sets", "Hold a D-pad direction to store your weapons, tap to load them", \
      "Hold a D-pad direction to store the weapons you are using on it. Tap it to load them into your other weapon set, then swap as usual; loading ends the attack you are in. The D-pad's items and taunts are off meanwhile.") \
    X(LOCK_DODGE, "lock_on_dodge", "Lock-On + Jump dodges", "Jump is Dodge while you hold Lock-On", \
      "Jump is Dodge while you hold Lock-On, as in Bayonetta 1. Let go of Lock-On to jump.")

#define GAME_NATIVE_H_DOCKED 720
#define GAME_NATIVE_H_HANDHELD 720
#define GAME_HAS_ASPECT 1
#define GAME_ASPECT_TALLER 1             /* its 2D views have a fixed 1280 width */
#define GAME_HAS_HUD_AREA 1
#define GAME_HAS_MODEL_LOD 1
#define GAME_HAS_SHADOW_SCALE 1
#define GAME_HAS_AO 1
#define GAME_HAS_MOUSE_SPIN 1
#define GAME_HAS_MASH_ASSIST 1
#define GAME_HAS_SURROUND 1
#define GAME_PAD_BIND_IN_PLAY 1          /* the menus keep their own buttons */

#define GAME_TEXTURES_GB 2.3
#define GAME_SCALES(X) X("0.5") X("0.75") X("1.0") X("1.25") X("1.5") X("2.0") X("2.5") X("3.0")      /* 360p to 2160p */
#define GAME_GFX_PRESETS(X) \
    X("resolution_scale",  "0.5",  "1.0",  "1.5",     "2.0") \
    X("shadow_scale",      "1",    "1",    "2",       "4") \
    X("hud_upscale",       "off",  "off",  "2x",      "4x") \
    X("ambient_occlusion", "off",  "off",  "on",      "on") \
    X("deband",            "off",  "on",   "on",      "on") \
    X("model_lod",         "game", "game", "highest", "highest")

/* what the buttons do in play, in the panel's Keyboard & Mouse and Controller Buttons pages */
#define GAME_ROW_TEXTS(X) \
    X("kb_x", "Punch", "") X("kb_a", "Kick / Confirm", "") X("kb_b", "Jump / Back", "") X("kb_y", "Shoot", "") X("kb_zr", "Dodge", "") \
    X("kb_zl", "Lock-On", "") X("kb_r", "Weapon Set", "") X("kb_l", "Umbran Climax", "") X("kb_r3", "Reset Camera", "") \
    X("kb_l3", "Left Stick Press", "") X("kb_left", "Item / Menu Left", "") X("kb_up", "Item / Menu Up", "") \
    X("kb_right", "Item / Menu Right", "") X("kb_down", "Item / Menu Down", "") X("kb_minus", "Subscreen", "") X("kb_plus", "Pause", "") \
    X("kb_ls_up", "Move Up", "") X("kb_ls_down", "Move Down", "") X("kb_ls_left", "Move Left", "") X("kb_ls_right", "Move Right", "") \
    X("kb_walk", "Walk", "") X("kb_rs_up", "Camera Up", "") X("kb_rs_down", "Camera Down", "") X("kb_rs_left", "Camera Left", "") \
    X("kb_rs_right", "Camera Right", "") \
    X("pad_x", "Punch", "") X("pad_a", "Kick", "") X("pad_b", "Jump", "") X("pad_y", "Shoot", "") X("pad_zr", "Dodge", "") \
    X("pad_zl", "Lock-On", "") X("pad_r", "Weapon Set", "") X("pad_l", "Umbran Climax", "") X("pad_r3", "Reset Camera", "") \
    X("pad_l3", "Left Stick Press", "") X("pad_left", "Item Left", "") X("pad_up", "Item Up", "") X("pad_right", "Item Right", "") \
    X("pad_down", "Item Down", "") X("pad_minus", "Subscreen", "") X("pad_plus", "Pause", "") \
    X("swap_confirm", "", "Menus confirm with the bottom button and go back with the right one, and show it. Gameplay and the keyboard stay the same. This panel follows when it next opens.") \
    X("mash_assist", "", "Hold the button instead of pressing it rapidly in Torture Attacks and other mash prompts. Everything else plays the same.") \
    X("mouse_spin", "", "Circle the mouse to trigger 360-degree attacks and Bullet Climax (with Mouse camera on). WASD always works too.") \
    X("pad_controls", "", "Gives every button of gameplay another controller button. The menus keep their own buttons, and the game's prompts follow yours.")

/* Tag Climax's Local Play over Steam or a LAN. The names are those of the released versions, which must find each other. */
#define GAME_MULTIPLAYER 1
#define GAME_MP_DEFAULT "steam"
#define GAME_MP_KEYS "mr_"
#define GAME_MP_ID "bayo2_100"
#define GAME_MP_MAGIC "MRMP"
#define GAME_MP_CODE_PREFIX "MR-"
#define GAME_MP_LAN_PORT 39886
#define GAME_MP_WHERE "Tag Climax > Local Play"
#endif
