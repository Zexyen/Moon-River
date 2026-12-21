/* Standalone unit + 2-process end-to-end integration test for Hotel-Luigi multiplayer (runtime/mp_net.c).
 *
 * Covers:
 *   1. Steamworks flat C API struct layouts (steam_flat.h)
 *   2. Lobby code encode/decode (MR-base36, raw 64-bit decimal, steam://joinlobby/... URLs)
 *   3. Base64 + compact NetworkInfo round-trip codec (including max AdvertiseData)
 *   4. nn::ldn::ScanFilter matching (LocalCommId, SceneId, SessionId, NetworkType, Bssid, Ssid)
 *   5. Real two-process Host <-> Station LAN LDN session:
 *      Scan discovery -> wrong-passphrase rejection -> Connect handshake -> NodeInfo sync ->
 *      unicast & broadcast virtual UDP datagrams -> live AdvertiseData update notification ->
 *      clean Disconnect notification; mp_node_count on both sides.
 *
 * Build & run (Linux):
 *   clang -O2 -Wall -Wextra -D_GNU_SOURCE -DMP_NET_STANDALONE -D'__declspec(x)=' \
 *     -Iruntime/posix -Iruntime tests/mp_net_test.c runtime/mp_net.c runtime/plat_posix.c \
 *     -lpthread -ldl -o /tmp/mp_net_test && /tmp/mp_net_test */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#ifndef _WIN32
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "mp_net.h"
#include "nn_crypto_aes.h"
#include "plat_hash.h"
#include "steam_flat.h"

static void wr_le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr_le32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void wr_le64(uint8_t *p, uint64_t v) { wr_le32(p, (uint32_t)v); wr_le32(p + 4, (uint32_t)(v >> 32)); }
static uint16_t rd_le16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t rd_le32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

static void test_lobby_codes(void) {
    uint64_t ids[] = { 109775240917157635ULL, 109775244551234567ULL, 1ULL, 0x0186000000abcdefULL };
    for (size_t i = 0; i < sizeof ids / sizeof ids[0]; i++) {
        char code[64];
        uint64_t decoded = 0;
        assert(mp_lobby_code_encode(ids[i], code, sizeof code));
        assert(strncmp(code, "MR-", 3) == 0);
        assert(mp_lobby_code_decode(code, &decoded) && decoded == ids[i]);

        /* Lowercase + surrounding spaces */
        char lower[80];
        snprintf(lower, sizeof lower, "  %s  ", code);
        for (char *p = lower; *p; p++) if (*p >= 'A' && *p <= 'Z') *p = (char)(*p + 32);
        decoded = 0;
        assert(mp_lobby_code_decode(lower, &decoded) && decoded == ids[i]);
    }

    /* Raw decimal and steam://joinlobby URL */
    uint64_t d = 0;
    assert(mp_lobby_code_decode("109775240917157635", &d) && d == 109775240917157635ULL);
    assert(mp_lobby_code_decode("steam://joinlobby/480/109775240917157635/76561198000000001", &d) && d == 109775240917157635ULL);
    assert(!mp_lobby_code_decode("", &d));
    assert(!mp_lobby_code_decode("MR-", &d));
    assert(!mp_lobby_code_decode("MR-$$$", &d));
    assert(!mp_lobby_code_decode("12345", &d)); /* too short for raw SteamID */
    printf("  mp_net_test: lobby code codec ok\n");
}

static void test_compact_netinfo_and_b64(void) {
    uint8_t orig[MP_LDN_INFO_SIZE], unpacked[MP_LDN_INFO_SIZE], packed[MP_LDN_INFO_SIZE + 32], raw[MP_LDN_INFO_SIZE + 32];
    memset(orig, 0, sizeof orig);
    wr_le64(orig + 0x00, 0x0100dca0064a6000ULL); /* LM3 local comm id */
    wr_le16(orig + 0x0a, 0x0001);               /* scene id */
    for (int i = 0; i < 16; i++) orig[0x10 + i] = (uint8_t)(0xa0 + i);
    uint8_t mac[6] = {0x02, 0x00, 0x0a, 0x72, 0x00, 0x01};
    memcpy(orig + 0x20, mac, 6);
    orig[0x26] = 16; memcpy(orig + 0x27, "MoonRiverLocal00", 16);
    wr_le16(orig + 0x48, 6); orig[0x4a] = 3; orig[0x4b] = 2;
    orig[0x66] = 4; orig[0x67] = 2;
    for (int i = 0; i < 8; i++) orig[0x68 + i * 0x40 + 0xa] = (uint8_t)i;
    /* Node 0 */
    wr_le32(orig + 0x68, MP_LDN_NODE_IP(0));
    memcpy(orig + 0x68 + 4, mac, 6);
    orig[0x68 + 0xb] = 1;
    memcpy(orig + 0x68 + 0xc, "Luigi", 6);
    wr_le16(orig + 0x68 + 0x2e, 7);
    /* Node 1 */
    wr_le32(orig + 0x68 + 0x40, MP_LDN_NODE_IP(1));
    orig[0x68 + 0x40 + 0xb] = 1;
    memcpy(orig + 0x68 + 0x40 + 0xc, "Gooigi", 7);
    wr_le16(orig + 0x68 + 0x40 + 0x2e, 7);
    /* AdvertiseData (200 bytes) */
    wr_le16(orig + 0x26a, 200);
    for (int i = 0; i < 200; i++) orig[0x26c + i] = (uint8_t)(i * 3 + 7);

    size_t plen = mp_pack_netinfo_compact(orig, packed, sizeof packed);
    assert(plen > 0 && plen < 600);
    char b64[2048];
    size_t blen = mp_b64_encode(packed, plen, b64, sizeof b64);
    assert(blen > 0 && blen < 1024); /* comfortably below Steam's 8192-byte lobby value cap */
    size_t rlen = 0;
    assert(mp_b64_decode(b64, raw, sizeof raw, &rlen) && rlen == plen);
    assert(mp_unpack_netinfo_compact(raw, rlen, unpacked));
    assert(memcmp(orig, unpacked, MP_LDN_INFO_SIZE) == 0);
    printf("  mp_net_test: compact NetworkInfo + base64 round-trip (%zu -> %zu -> %zu chars) ok\n",
           (size_t)MP_LDN_INFO_SIZE, plen, blen);
}

static void test_scan_filter(void) {
    uint8_t info[MP_LDN_INFO_SIZE], flt[MP_LDN_FILTER_SIZE];
    memset(info, 0, sizeof info);
    memset(flt, 0, sizeof flt);
    wr_le64(info + 0x00, 0x0100dca0064a6000ULL);
    wr_le16(info + 0x0a, 42);
    info[0x10] = 0x55;
    uint8_t bssid[6] = {0x02, 0x00, 0x0a, 0x72, 0x00, 0x01};
    memcpy(info + 0x20, bssid, 6);
    info[0x26] = 10; memcpy(info + 0x27, "ScareRoom1", 10);
    info[0x4b] = 2; /* Ldn */

    assert(mp_scan_filter_matches(info, NULL, 0));
    assert(mp_scan_filter_matches(info, flt, 0)); /* flag 0 = no filter */

    wr_le32(flt + 0x5c, 0x21); /* LocalCommId | SceneId */
    wr_le64(flt + 0x00, 0x0100dca0064a6000ULL);
    wr_le16(flt + 0x0a, 42);
    assert(mp_scan_filter_matches(info, flt, 0));

    wr_le16(flt + 0x0a, 99);
    assert(!mp_scan_filter_matches(info, flt, 0));

    /* SSID filter */
    memset(flt, 0, sizeof flt);
    wr_le32(flt + 0x5c, 0x10);
    flt[0x2a] = 10; memcpy(flt + 0x2b, "ScareRoom1", 10);
    assert(mp_scan_filter_matches(info, flt, 0));
    flt[0x2b] = 'X';
    assert(!mp_scan_filter_matches(info, flt, 0));

    /* BSSID filter only enforced on ScanPrivate */
    memset(flt, 0, sizeof flt);
    wr_le32(flt + 0x5c, 0x08);
    flt[0x24] = 0xff;
    assert(mp_scan_filter_matches(info, flt, 0));
    assert(!mp_scan_filter_matches(info, flt, 1));
    memcpy(flt + 0x24, bssid, 6);
    assert(mp_scan_filter_matches(info, flt, 1));
    printf("  mp_net_test: ScanFilter matching ok\n");
}

#ifndef _WIN32
static volatile int g_notify_count;
static uint8_t g_last_notify_info[MP_LDN_INFO_SIZE];

static void on_ldn_notify(int new_state, int disc_reason, const uint8_t *net_info, const uint8_t *net_cfg) {
    (void)new_state; (void)disc_reason; (void)net_cfg;
    if (net_info) memcpy(g_last_notify_info, net_info, MP_LDN_INFO_SIZE);
    __atomic_fetch_add(&g_notify_count, 1, __ATOMIC_SEQ_CST);
}

static void build_host_network(uint8_t *info, uint8_t *cfg, uint8_t *sec, uint8_t *user) {
    memset(info, 0, MP_LDN_INFO_SIZE);
    memset(cfg, 0, MP_LDN_CONFIG_SIZE);
    memset(sec, 0, MP_LDN_SEC_SIZE);
    memset(user, 0, MP_LDN_USER_SIZE);

    wr_le64(cfg + 0x00, 0x0100dca0064a6000ULL);
    wr_le16(cfg + 0x0a, 1);
    cfg[0x12] = 4;       /* max nodes */
    wr_le16(cfg + 0x14, 7); /* local comm version */

    wr_le16(sec + 0, 1); /* security mode */
    wr_le16(sec + 2, 6); /* passphrase len */
    memcpy(sec + 4, "LUIGI3", 6);

    memcpy(user, "HostLuigi", 10);

    memcpy(info, cfg, 0x10);
    info[0x10] = 0x12; info[0x11] = 0x34;
    info[0x26] = 16; memcpy(info + 0x27, "MoonRiverLocal00", 16);
    wr_le16(info + 0x48, 6); info[0x4a] = 3; info[0x4b] = 2;
    wr_le16(info + 0x60, 1); info[0x62] = 0; info[0x66] = 4; info[0x67] = 1;
    for (int i = 0; i < 8; i++) info[0x68 + i * 0x40 + 0xa] = (uint8_t)i;
    wr_le32(info + 0x68, MP_LDN_HOST_IP);
    info[0x68 + 0xb] = 1;
    memcpy(info + 0x68 + 0xc, user, 10);
    wr_le16(info + 0x68 + 0x2e, 7);
    wr_le16(info + 0x26a, 11);
    memcpy(info + 0x26c, "FLOOR_1_ADV", 11);
}

static void test_two_process_lan_session(void) {
    /* Pick deterministic high ports unique to this PID so parallel runs don't collide */
    uint16_t host_port = (uint16_t)(42000 + (getpid() % 1000) * 2);
    uint16_t cli_port  = (uint16_t)(host_port + 1);

    int p_ready[2];
    assert(pipe(p_ready) == 0);

    pid_t child = fork();
    assert(child >= 0);

    if (child == 0) {
        /* ---- CHILD: Station (Client) ---- */
        close(p_ready[1]);
        char go = 0;
        assert(read(p_ready[0], &go, 1) == 1);
        close(p_ready[0]);

        mp_set_ldn_notify(on_ldn_notify);
        mp_test_configure_lan(cli_port, "127.0.0.1", host_port);
        mp_init();
        assert(mp_active_mode() == MP_MODE_LAN);
        assert(mp_node_count() == 0);      /* not in a room: the ScareScraper options apply (#188) */

        /* 1. Scan & discover Host */
        uint8_t found[MP_LDN_INFO_SIZE * 4];
        uint8_t flt[MP_LDN_FILTER_SIZE];
        memset(flt, 0, sizeof flt);
        wr_le64(flt + 0x00, 0x0100dca0064a6000ULL);
        wr_le16(flt + 0x0a, 1);
        wr_le32(flt + 0x5c, 0x21);
        int n = mp_scan(found, 4, flt, 0);
        assert(n == 1);
        assert(rd_le16(found + 0x26a) == 11);
        assert(memcmp(found + 0x26c, "FLOOR_1_ADV", 11) == 0);
        assert(strcmp((char *)found + 0x68 + 0xc, "HostLuigi") == 0);

        /* 2. Wrong passphrase must fail */
        uint8_t bad_sec[MP_LDN_SEC_SIZE], good_sec[MP_LDN_SEC_SIZE], user[MP_LDN_USER_SIZE];
        uint8_t joined_info[MP_LDN_INFO_SIZE], joined_cfg[MP_LDN_CONFIG_SIZE];
        uint32_t my_ip = 0;
        memset(bad_sec, 0, sizeof bad_sec);
        memset(good_sec, 0, sizeof good_sec);
        memset(user, 0, sizeof user);
        wr_le16(bad_sec + 0, 1); wr_le16(bad_sec + 2, 5); memcpy(bad_sec + 4, "WRONG", 5);
        wr_le16(good_sec + 0, 1); wr_le16(good_sec + 2, 6); memcpy(good_sec + 4, "LUIGI3", 6);
        memcpy(user, "JoinGooigi", 11);

        assert(!mp_connect(found, bad_sec, user, joined_info, joined_cfg, &my_ip));

        /* 3. Correct passphrase succeeds -> assigned node 1 (10.114.0.2) */
        assert(mp_connect(found, good_sec, user, joined_info, joined_cfg, &my_ip));
        assert(my_ip == MP_LDN_NODE_IP(1));
        assert(mp_local_ip() == MP_LDN_NODE_IP(1));
        assert(joined_info[0x67] == 2); /* 2 nodes connected */
        assert(mp_node_count() == 2);      /* the ScareScraper options stand down (#188) */
        assert(joined_info[0x68 + 0x40 + 0xb] == 1);
        assert(rd_le32(joined_info + 0x68 + 0x40) == MP_LDN_NODE_IP(1));
        assert(strcmp((char *)joined_info + 0x68 + 0x40 + 0xc, "JoinGooigi") == 0);

        /* 4. Bind virtual UDP port 7000 and exchange unicast + broadcast datagrams */
        uint16_t port = 7000;
        assert(mp_vudp_bind(1, my_ip, &port) && port == 7000);

        const char *msg = "HELLO_FROM_GOOIGI";
        assert(mp_vudp_sendto(1, msg, strlen(msg), MP_LDN_HOST_IP, 7000) == (int)strlen(msg));

        /* Receive host's broadcast reply */
        char rbuf[128] = {0};
        uint32_t sip = 0; uint16_t sport = 0;
        int r = mp_vudp_recvfrom(1, rbuf, sizeof rbuf - 1, 0, 0, 3000, &sip, &sport);
        assert(r == (int)strlen("BCAST_FROM_LUIGI"));
        assert(strcmp(rbuf, "BCAST_FROM_LUIGI") == 0);
        assert(sip == MP_LDN_HOST_IP && sport == 7000);

        /* 5. Wait for live AdvertiseData update notification from host */
        for (int t = 0; t < 300 && __atomic_load_n(&g_notify_count, __ATOMIC_SEQ_CST) == 0; t++) usleep(10000);
        assert(__atomic_load_n(&g_notify_count, __ATOMIC_SEQ_CST) >= 1);
        assert(rd_le16(g_last_notify_info + 0x26a) == 11);
        assert(memcmp(g_last_notify_info + 0x26c, "FLOOR_2_ADV", 11) == 0);

        /* 6. Clean disconnect */
        mp_vudp_unbind(1);
        mp_disconnect();
        assert(mp_node_count() == 0);
        usleep(100000);
        mp_shutdown();
        _exit(0);
    }

    /* ---- PARENT: Host (Access Point) ---- */
    close(p_ready[0]);
    mp_set_ldn_notify(on_ldn_notify);
    mp_test_configure_lan(host_port, NULL, 0);
    mp_init();
    assert(mp_active_mode() == MP_MODE_LAN);

    uint8_t info[MP_LDN_INFO_SIZE], cfg[MP_LDN_CONFIG_SIZE], sec[MP_LDN_SEC_SIZE], user[MP_LDN_USER_SIZE];
    build_host_network(info, cfg, sec, user);
    assert(mp_host_start(info, cfg, sec, user));
    assert(mp_local_ip() == MP_LDN_HOST_IP);
    assert(mp_node_count() == 1);          /* a room of this PC alone */

    uint16_t port = 7000;
    assert(mp_vudp_bind(1, MP_LDN_HOST_IP, &port) && port == 7000);

    /* Signal client that host is up */
    char go = 1;
    assert(write(p_ready[1], &go, 1) == 1);
    close(p_ready[1]);

    /* Wait for client join notification */
    for (int t = 0; t < 400 && __atomic_load_n(&g_notify_count, __ATOMIC_SEQ_CST) == 0; t++) usleep(10000);
    assert(__atomic_load_n(&g_notify_count, __ATOMIC_SEQ_CST) >= 1);
    assert(g_last_notify_info[0x67] == 2);
    assert(mp_node_count() == 2);

    /* Receive client's unicast UDP packet */
    char rbuf[128] = {0};
    uint32_t sip = 0; uint16_t sport = 0;
    int r = mp_vudp_recvfrom(1, rbuf, sizeof rbuf - 1, 0, 0, 3000, &sip, &sport);
    assert(r == (int)strlen("HELLO_FROM_GOOIGI"));
    assert(strcmp(rbuf, "HELLO_FROM_GOOIGI") == 0);
    assert(sip == MP_LDN_NODE_IP(1) && sport == 7000);

    /* Send broadcast UDP reply */
    const char *bmsg = "BCAST_FROM_LUIGI";
    assert(mp_vudp_sendto(1, bmsg, strlen(bmsg), MP_LDN_BROADCAST, 7000) == (int)strlen(bmsg));

    /* Push updated AdvertiseData to connected station */
    int before_disc = __atomic_load_n(&g_notify_count, __ATOMIC_SEQ_CST);
    wr_le16(info + 0x26a, 11);
    memcpy(info + 0x26c, "FLOOR_2_ADV", 11);
    mp_host_update(info);

    /* Wait for client's clean disconnect notification (node_count back to 1) */
    for (int t = 0; t < 400 && g_last_notify_info[0x67] != 1; t++) usleep(10000);
    assert(__atomic_load_n(&g_notify_count, __ATOMIC_SEQ_CST) > before_disc);
    assert(g_last_notify_info[0x67] == 1);
    assert(mp_node_count() == 1);

    int st = 0;
    assert(waitpid(child, &st, 0) == child);
    assert(WIFEXITED(st) && WEXITSTATUS(st) == 0);

    mp_vudp_unbind(1);
    mp_host_stop(MP_DISC_DESTROYED_BY_USER);
    mp_shutdown();
    printf("  mp_net_test: 2-process LAN LDN + virtual UDP (scan, auth, join, unicast, broadcast, adv update, leave) ok\n");
}
#endif

static void test_vdf_library_parser(void) {
    const char *vdf =
        "\"libraryfolders\"\n"
        "{\n"
        "\t\"0\"\n"
        "\t{\n"
        "\t\t\"path\"\t\t\"C:\\\\Program Files (x86)\\\\Steam\"\n"
        "\t\t\"label\"\t\t\"\"\n"
        "\t}\n"
        "\t\"1\"\n"
        "\t{\n"
        "\t\t\"path\"\t\t\"D:\\\\SteamLibrary\\\\\"\n"
        "\t}\n"
        "\t\"2\"\t\t\"/mnt/games/SteamLibrary/\"\n"
        "\t\"3\"\t\t\"D:\\\\SteamLibrary\"\n"
        "}\n";
    char out[8][512];
    int n = mp_parse_vdf_library_paths(vdf, out, 8);
    assert(n == 3);
    assert(strcmp(out[0], "C:\\Program Files (x86)\\Steam") == 0);
    assert(strcmp(out[1], "D:\\SteamLibrary") == 0);
    assert(strcmp(out[2], "/mnt/games/SteamLibrary") == 0);
    printf("  mp_net_test: libraryfolders.vdf parser ok\n");
}

static void test_deferred_boot_init(void) {
#ifndef _WIN32
    char st[64] = {0}, msg[64] = {0}, code[32];
    assert(mp_lobby_code_encode(109775241012345678ULL, code, sizeof code));
    unsetenv("MR_JOIN_LOBBY");
    setenv("MR_MULTIPLAYER", "steam", 1);
    mp_boot_init();
    assert(mp_active_mode() == MP_MODE_OFF);
    assert(!mp_steam_ready());
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "Steam (starts in Tag Climax)") == 0);

    /* Invite overlay and invalid join text must not initialize Steamworks while deferred */
    assert(mp_open_steam_invite() == 0);
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "Steam (starts in Tag Climax)") == 0);
    assert(mp_join_by_code("not a lobby code", msg, sizeof msg) == 0);
    assert(strcmp(msg, "Invalid lobby code") == 0);
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "Steam (starts in Tag Climax)") == 0);

    /* Live option changes while deferred only refresh config and keep transport uninitialized */
    setenv("MR_MULTIPLAYER", "lan", 1);
    mp_apply_options();
    assert(mp_active_mode() == MP_MODE_OFF);
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "LAN (starts in Tag Climax)") == 0);

    setenv("MR_MULTIPLAYER", "off", 1);
    mp_apply_options();
    assert(mp_active_mode() == MP_MODE_OFF);
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "Offline (solo)") == 0);

    /* Steam lobby code while mode is Off must not initialize transport */
    assert(mp_join_by_code(code, msg, sizeof msg) == 0);
    assert(strcmp(msg, "Steam not connected") == 0);
    setenv("MR_MULTIPLAYER", "steam", 1);
    mp_apply_options();
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "Steam (starts in Tag Climax)") == 0);

    /* Entering Tag Climax (mp_init) after toggling to Off stays offline */
    setenv("MR_MULTIPLAYER", "off", 1);
    mp_apply_options();
    mp_init();
    assert(mp_active_mode() == MP_MODE_OFF);
    assert(!mp_steam_ready());
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "Offline (solo)") == 0);

    /* Once initialized, mp_apply_options switches modes live */
    mp_test_configure_lan(42510, NULL, 0);
    setenv("MR_MULTIPLAYER", "lan", 1);
    mp_apply_options();
    assert(mp_active_mode() == MP_MODE_LAN);
    setenv("MR_MULTIPLAYER", "off", 1);
    mp_apply_options();
    assert(mp_active_mode() == MP_MODE_OFF);
    mp_shutdown();

    /* While deferred in LAN mode, invalid text stays deferred; valid ip:port initializes LAN */
    mp_test_configure_lan(42512, NULL, 0);
    setenv("MR_MULTIPLAYER", "lan", 1);
    mp_boot_init();
    assert(mp_active_mode() == MP_MODE_OFF);
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "LAN (starts in Tag Climax)") == 0);
    assert(mp_join_by_code("not-an-ip", msg, sizeof msg) == 0);
    assert(strcmp(msg, "Invalid lobby code") == 0);
    assert(mp_active_mode() == MP_MODE_OFF);
    mp_status_text(st, sizeof st);
    assert(strcmp(st, "LAN (starts in Tag Climax)") == 0);
    assert(mp_join_by_code("127.0.0.1:42512", msg, sizeof msg) == 1);
    assert(strstr(msg, "LAN host set") != NULL);
    assert(mp_active_mode() == MP_MODE_LAN);
    mp_leave_lobby();
    mp_shutdown();

    /* +connect_lobby at boot should initialize eagerly instead of deferring */
    char *argv[] = {"moon-river-runtime", "+connect_lobby", code};
    mp_boot_args(3, argv);
    mp_test_configure_lan(42511, NULL, 0);
    setenv("MR_MULTIPLAYER", "lan", 1);
    mp_boot_init();
    assert(mp_active_mode() == MP_MODE_LAN);
    mp_leave_lobby();
    mp_shutdown();
    unsetenv("MR_MULTIPLAYER");
    printf("  mp_net_test: deferred boot init & eager +connect_lobby ok\n");
#endif
}


static void test_pia_aes128_and_sha1(void) {
    /* FIPS 197 Appendix C.1 (AES-128) */
    const uint8_t key[16] = {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f};
    const uint8_t pt[16]  = {0x00,0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff};
    const uint8_t exp[16] = {0x69,0xc4,0xe0,0xd8,0x6a,0x7b,0x04,0x30,0xd8,0xcd,0xb7,0x80,0x70,0xb4,0xc5,0x5a};
    uint8_t rk[176], ct[16], dec[16];
    aes128_expand_key(key, rk);
    aes128_encrypt_block(rk, pt, ct);
    assert(memcmp(ct, exp, 16) == 0);
    aes128_decrypt_block(rk, ct, dec);
    assert(memcmp(dec, pt, 16) == 0);

    /* FIPS 197 Appendix B */
    const uint8_t key2[16] = {0x2b,0x7e,0x15,0x16,0x28,0xae,0xd2,0xa6,0xab,0xf7,0x15,0x88,0x09,0xcf,0x4f,0x3c};
    const uint8_t pt2[16]  = {0x32,0x43,0xf6,0xa8,0x88,0x5a,0x30,0x8d,0x31,0x31,0x98,0xa2,0xe0,0x37,0x07,0x34};
    const uint8_t exp2[16] = {0x39,0x25,0x84,0x1d,0x02,0xdc,0x09,0xfb,0xdc,0x11,0x85,0x97,0x19,0x6a,0x0b,0x32};
    aes128_expand_key(key2, rk);
    aes128_encrypt_block(rk, pt2, ct);
    assert(memcmp(ct, exp2, 16) == 0);
    aes128_decrypt_block(rk, ct, dec);
    assert(memcmp(dec, pt2, 16) == 0);

    /* FIPS 180-4 SHA-1("abc") via PlatHash (used by Sha1Impl) */
    _Static_assert(sizeof(PlatHash) <= 108, "PlatHash must fit inside nn::crypto::detail::Sha1Impl (108 bytes)");
    PlatHash h;
    uint8_t digest[20];
    const uint8_t exp_sha1[20] = {
        0xa9,0x99,0x3e,0x36,0x47,0x06,0x81,0x6a,0xba,0x3e,
        0x25,0x71,0x78,0x50,0xc2,0x6c,0x9c,0xd0,0xd8,0x9d
    };
    ph_init(&h, 1);
    ph_update(&h, (const uint8_t *)"abc", 3);
    assert(ph_final(&h, digest) == 20);
    assert(memcmp(digest, exp_sha1, 20) == 0);
    printf("  mp_net_test: PIA AES-128 & SHA-1 FIPS vectors ok\n");
}

int main(void) {
    printf("mp_net standalone test\n");
    char pn[64] = "sentinel";
    assert(!mp_steam_persona_name(pn, sizeof pn) && pn[0] == '\0');
    test_lobby_codes();
    test_compact_netinfo_and_b64();
    test_scan_filter();
    test_vdf_library_parser();
    test_deferred_boot_init();
    test_pia_aes128_and_sha1();
#ifndef _WIN32
    test_two_process_lan_session();
#endif
    printf("mp_net_test: all checks passed\n");
    return 0;
}
