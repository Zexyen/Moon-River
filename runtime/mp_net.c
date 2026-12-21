/* Online & LAN multiplayer engine for Moon River (nn::ldn + nn::socket virtual LAN).
 *
 * Supports:
 *   - Steamworks (dynamically loaded libsteam_api.so / steam_api64.dll via flat C API + ManualDispatch):
 *     * ISteamMatchmaking lobbies (CreateLobby, RequestLobbyList filtered to Moon River Bayonetta 2, JoinLobby,
 *       SetLobbyData compact NetworkInfo snapshot, LobbyChatUpdate / LobbyDataUpdate)
 *     * ISteamFriends (GameLobbyJoinRequested_t invites, ActivateGameOverlayInviteDialog, Rich Presence)
 *     * ISteamNetworkingMessages (P2P over Valve SDR relay: channel 0 reliable LDN control, channel 1
 *       unreliable-no-nagle PIA UDP datagrams)
 *   - LAN / Localhost UDP (real LAN broadcast + localhost multi-instance port range + direct IP)
 *   - Offline fallback when multiplayer = off or Steam is unavailable. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#ifndef _WIN32
#include <dlfcn.h>
#include <dirent.h>
#include <sys/stat.h>
#endif

#include "mp_net.h"
#include "steam_flat.h"
#ifndef MP_NET_STANDALONE
#include "gfx_options.h"
#endif

/* ================================================================== Wire protocol */
#define MP_MAGIC0 'M'
#define MP_MAGIC1 'R'
#define MP_MAGIC2 'M'
#define MP_MAGIC3 'P'
#define MP_PROTO_VER 1

#define MP_STEAM_CH_CTL 0
#define MP_STEAM_CH_UDP 1

#define MP_STEAM_GAME_KEY "mr_game"
#define MP_STEAM_GAME_VAL "bayo2_100"
#define MP_STEAM_VER_KEY  "mr_ver"
#define MP_STEAM_VER_VAL  "1"
#define MP_STEAM_HOST_KEY "mr_host"
#define MP_STEAM_NAME_KEY "mr_name"
#define MP_STEAM_INFO_KEY "mr_b64"
#define MP_STEAM_NODE_KEY "mr_nodes"

enum {
    MP_PKT_UDP      = 1,
    MP_PKT_SCAN_REQ = 2,
    MP_PKT_SCAN_RSP = 3,
    MP_PKT_JOIN_REQ = 4,
    MP_PKT_JOIN_ACK = 5,
    MP_PKT_NETINFO  = 6,
    MP_PKT_LEAVE    = 7,
    MP_PKT_PING     = 8,
    MP_PKT_PONG     = 9,
};

#define MP_HDR_LEN      8
#define MP_PEER_ENT_LEN 16
#define MP_PEER_DIR_LEN (MP_LDN_MAX_NODES * MP_PEER_ENT_LEN) /* 128 bytes */

/* LDN states mirrored from nnnet_c4a.inc */
enum {
    MP_LDN_NONE = 0,
    MP_LDN_INIT = 1,
    MP_LDN_AP_OPEN = 2,
    MP_LDN_AP_CREATED = 3,
    MP_LDN_ST_OPEN = 4,
    MP_LDN_ST_CONNECTED = 5,
};

static inline uint16_t rd_be16(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }
static inline uint32_t rd_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static inline uint64_t rd_be64(const uint8_t *p) {
    return ((uint64_t)rd_be32(p) << 32) | rd_be32(p + 4);
}
static inline void wr_be16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static inline void wr_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static inline void wr_be64(uint8_t *p, uint64_t v) { wr_be32(p, (uint32_t)(v >> 32)); wr_be32(p + 4, (uint32_t)v); }
static inline uint16_t rd_le16(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static inline uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint64_t rd_le64(const uint8_t *p) { return (uint64_t)rd_le32(p) | ((uint64_t)rd_le32(p + 4) << 32); }
static inline void wr_le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void wr_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static void mp_write_hdr(uint8_t *buf, uint8_t type) {
    buf[0] = MP_MAGIC0; buf[1] = MP_MAGIC1; buf[2] = MP_MAGIC2; buf[3] = MP_MAGIC3;
    buf[4] = MP_PROTO_VER; buf[5] = type; buf[6] = 0; buf[7] = 0;
}
static int mp_check_hdr(const uint8_t *buf, size_t len) {
    return len >= MP_HDR_LEN && buf[0] == MP_MAGIC0 && buf[1] == MP_MAGIC1 &&
           buf[2] == MP_MAGIC2 && buf[3] == MP_MAGIC3 && buf[4] == MP_PROTO_VER;
}

/* ================================================================== Base64 & Lobby Code helpers */
static const char k_b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

size_t mp_b64_encode(const uint8_t *in, size_t in_len, char *out, size_t out_cap) {
    size_t need = ((in_len + 2) / 3) * 4;
    if (!out || out_cap <= need) return 0;
    size_t j = 0;
    for (size_t i = 0; i < in_len; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < in_len) v |= (uint32_t)in[i + 1] << 8;
        if (i + 2 < in_len) v |= (uint32_t)in[i + 2];
        out[j++] = k_b64[(v >> 18) & 63];
        out[j++] = k_b64[(v >> 12) & 63];
        out[j++] = (i + 1 < in_len) ? k_b64[(v >> 6) & 63] : '=';
        out[j++] = (i + 2 < in_len) ? k_b64[v & 63] : '=';
    }
    out[j] = '\0';
    return j;
}

static int b64_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

int mp_b64_decode(const char *in, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (!in || !out || !out_len) return 0;
    size_t len = strlen(in);
    if (len == 0 || (len & 3) != 0) return 0;
    size_t j = 0;
    for (size_t i = 0; i < len; i += 4) {
        int a = b64_val((unsigned char)in[i]);
        int b = b64_val((unsigned char)in[i + 1]);
        int c = in[i + 2] == '=' ? -2 : b64_val((unsigned char)in[i + 2]);
        int d = in[i + 3] == '=' ? -2 : b64_val((unsigned char)in[i + 3]);
        if (a < 0 || b < 0 || c == -1 || d == -1) return 0;
        if (c == -2 && d != -2) return 0;
        uint32_t v = ((uint32_t)a << 18) | ((uint32_t)b << 12) |
                     ((uint32_t)(c >= 0 ? c : 0) << 6) | (uint32_t)(d >= 0 ? d : 0);
        if (j >= out_cap) return 0;
        out[j++] = (uint8_t)(v >> 16);
        if (c >= 0) {
            if (j >= out_cap) return 0;
            out[j++] = (uint8_t)(v >> 8);
        }
        if (d >= 0) {
            if (j >= out_cap) return 0;
            out[j++] = (uint8_t)v;
        }
    }
    *out_len = j;
    return 1;
}

int mp_lobby_code_encode(uint64_t lobby_id, char *out, size_t cap) {
    if (!lobby_id || !out || cap < 18) return 0;
    static const char k_b36[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    char tmp[32];
    int n = 0;
    uint64_t v = lobby_id;
    while (v > 0 && n < 24) {
        tmp[n++] = k_b36[v % 36];
        v /= 36;
    }
    size_t pos = 0;
    out[pos++] = 'M'; out[pos++] = 'R'; out[pos++] = '-';
    for (int i = n - 1; i >= 0 && pos + 1 < cap; i--) out[pos++] = tmp[i];
    out[pos] = '\0';
    return 1;
}

int mp_lobby_code_decode(const char *code, uint64_t *out_lobby_id) {
    if (!code || !out_lobby_id) return 0;
    while (*code && isspace((unsigned char)*code)) code++;
    if (!*code) return 0;

    /* Support steam://joinlobby/<appid>/<lobby_id>[/<user_id>] */
    const char *jl = strstr(code, "joinlobby/");
    if (jl) {
        jl += 10;
        const char *slash = strchr(jl, '/');
        if (slash) {
            char *end = NULL;
            unsigned long long id = strtoull(slash + 1, &end, 10);
            if (end && end != slash + 1 && id != 0) {
                *out_lobby_id = (uint64_t)id;
                return 1;
            }
        }
        return 0;
    }

    /* Prefixed base36 code: MR-XXXXXX */
    if ((code[0] == 'M' || code[0] == 'm') && (code[1] == 'R' || code[1] == 'r') && code[2] == '-') {
        const char *p = code + 3;
        uint64_t v = 0;
        int digits = 0;
        while (*p && !isspace((unsigned char)*p)) {
            unsigned char ch = (unsigned char)*p++;
            if (ch == '-') continue;
            int d = -1;
            if (ch >= '0' && ch <= '9') d = ch - '0';
            else if (ch >= 'A' && ch <= 'Z') d = ch - 'A' + 10;
            else if (ch >= 'a' && ch <= 'z') d = ch - 'a' + 10;
            else return 0;
            if (v > (UINT64_MAX - (uint64_t)d) / 36ULL) return 0;
            v = v * 36ULL + (uint64_t)d;
            digits++;
        }
        if (!digits || !v) return 0;
        *out_lobby_id = v;
        return 1;
    }

    /* Raw 64-bit decimal Steam Lobby ID */
    const char *p = code;
    uint64_t v = 0;
    int digits = 0;
    while (*p && !isspace((unsigned char)*p)) {
        if (*p < '0' || *p > '9') return 0;
        uint64_t d = (uint64_t)(*p++ - '0');
        if (v > (UINT64_MAX - d) / 10ULL) return 0;
        v = v * 10ULL + d;
        digits++;
    }
    if (digits < 10 || !v) return 0;
    *out_lobby_id = v;
    return 1;
}

/* ================================================================== Compact NetworkInfo codec & ScanFilter */
size_t mp_pack_netinfo_compact(const uint8_t *net_info, uint8_t *out, size_t out_cap) {
    if (!net_info || !out) return 0;
    uint8_t mask = 0;
    int n_nodes = 0;
    for (int i = 0; i < MP_LDN_MAX_NODES; i++) {
        if (net_info[0x68 + i * 0x40 + 0xb]) { mask |= (uint8_t)(1u << i); n_nodes++; }
    }
    uint16_t adv_sz = rd_le16(net_info + 0x26a);
    if (adv_sz > MP_LDN_ADV_MAX) adv_sz = MP_LDN_ADV_MAX;
    size_t need = 0x68 + 1 + (size_t)n_nodes * 0x40 + 2 + adv_sz;
    if (out_cap < need) return 0;
    size_t off = 0;
    memcpy(out + off, net_info, 0x68); off += 0x68;
    out[off++] = mask;
    for (int i = 0; i < MP_LDN_MAX_NODES; i++) {
        if (mask & (1u << i)) {
            memcpy(out + off, net_info + 0x68 + i * 0x40, 0x40);
            off += 0x40;
        }
    }
    wr_le16(out + off, adv_sz); off += 2;
    if (adv_sz) { memcpy(out + off, net_info + 0x26c, adv_sz); off += adv_sz; }
    return off;
}

int mp_unpack_netinfo_compact(const uint8_t *in, size_t in_len, uint8_t *net_info) {
    if (!in || !net_info || in_len < 0x68 + 1 + 2) return 0;
    memset(net_info, 0, MP_LDN_INFO_SIZE);
    size_t off = 0;
    memcpy(net_info, in + off, 0x68); off += 0x68;
    uint8_t mask = in[off++];
    for (int i = 0; i < MP_LDN_MAX_NODES; i++) net_info[0x68 + i * 0x40 + 0xa] = (uint8_t)i;
    for (int i = 0; i < MP_LDN_MAX_NODES; i++) {
        if (mask & (1u << i)) {
            if (off + 0x40 > in_len) return 0;
            memcpy(net_info + 0x68 + i * 0x40, in + off, 0x40);
            off += 0x40;
        }
    }
    if (off + 2 > in_len) return 0;
    uint16_t adv_sz = rd_le16(in + off); off += 2;
    if (adv_sz > MP_LDN_ADV_MAX || off + adv_sz > in_len) return 0;
    wr_le16(net_info + 0x26a, adv_sz);
    if (adv_sz) memcpy(net_info + 0x26c, in + off, adv_sz);
    return 1;
}

/* Switch nn::ldn::ScanFilter (0x60 bytes):
 *   +0x00 NetworkId (0x20): +0x00 local_communication_id (u64), +0x0a scene_id (u16), +0x10 session_id (16B)
 *   +0x20 network_type (u32)
 *   +0x24 bssid (6B)
 *   +0x2a ssid (len u8 + 33B)
 *   +0x5c flag (u32): 0x01 LocalCommId, 0x02 SessionId, 0x04 NetworkType, 0x08 Bssid, 0x10 Ssid, 0x20 SceneId */
int mp_scan_filter_matches(const uint8_t *net_info, const uint8_t *scan_filter, int is_private) {
    if (!net_info) return 0;
    if (!scan_filter) return 1;
    uint32_t flag = rd_le32(scan_filter + 0x5c);
    if (!flag) return 1;
    if ((flag & 0x01u) && rd_le64(net_info + 0x00) != rd_le64(scan_filter + 0x00)) return 0;
    if ((flag & 0x20u) && rd_le16(net_info + 0x0a) != rd_le16(scan_filter + 0x0a)) return 0;
    if ((flag & 0x02u) && memcmp(net_info + 0x10, scan_filter + 0x10, 0x10) != 0) return 0;
    if ((flag & 0x04u)) {
        uint32_t ftype = rd_le32(scan_filter + 0x20);
        uint32_t ntype = net_info[0x4b]; /* CommonNetworkInfo::network_type (2 = Ldn) */
        if (ftype && (ftype & ntype) == 0 && ftype != ntype) return 0;
    }
    if (is_private && (flag & 0x08u) && memcmp(net_info + 0x20, scan_filter + 0x24, 6) != 0) return 0;
    if ((flag & 0x10u)) {
        uint8_t flen = scan_filter[0x2a];
        uint8_t nlen = net_info[0x26];
        if (flen != nlen || (flen <= 32 && memcmp(net_info + 0x27, scan_filter + 0x2b, flen) != 0)) return 0;
    }
    return 1;
}

/* ================================================================== Internal state */
typedef struct {
    int       connected;
    uint8_t   node_id;
    uint32_t  vip;          /* host byte order: 10.114.0.(node_id+1) */
    uint64_t  steam_id;     /* Steam mode */
    uint32_t  lan_ip_be;    /* LAN mode (network byte order) */
    uint16_t  lan_port;     /* LAN mode (host byte order) */
    uint64_t  last_seen_ms;
} MpPeer;

typedef struct {
    uint8_t  net_info[MP_LDN_INFO_SIZE];
    uint64_t lobby_id;      /* Steam mode */
    uint64_t host_steam_id; /* Steam mode */
    uint32_t lan_ip_be;     /* LAN mode */
    uint16_t lan_port;      /* LAN mode */
} MpDiscovered;

#define MP_MAX_DISCOVERED 16

typedef struct {
    uint32_t src_ip;
    uint16_t src_port;
    uint16_t len;
    uint8_t *data;
} VudpPkt;

#define MP_MAX_VUDP 64
#define MP_VUDP_Q   128

typedef struct {
    int      active;
    int      sock_id;
    uint32_t bind_ip;       /* host order: 0 or 10.114.0.x */
    uint16_t port;          /* host order */
    VudpPkt  q[MP_VUDP_Q];
    int      head, tail, count;
} VudpSock;

static SRWLOCK g_mp_lock = SRWLOCK_INIT;
static SRWLOCK g_mp_init_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE g_mp_cv = CONDITION_VARIABLE_INIT;
static SRWLOCK g_vudp_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE g_vudp_cv = CONDITION_VARIABLE_INIT;

static int      g_mp_inited;
static int      g_cfg_mode = MP_MODE_STEAM;
static int      g_cfg_privacy = MP_VIS_FRIENDS;
static uint32_t g_cfg_appid = MP_DEFAULT_STEAM_APPID;
static uint16_t g_cfg_lan_port = MP_DEFAULT_LAN_PORT;
static char     g_cfg_lan_host[128];

static int      g_active_mode = MP_MODE_OFF;
static int      g_role; /* 0 = idle, 1 = host (AP), 2 = station */
static uint32_t g_local_vip = MP_LDN_HOST_IP;
static uint8_t  g_local_node_id;
static int      g_disc_reason;

static uint8_t  g_net_info[MP_LDN_INFO_SIZE];
static uint8_t  g_net_cfg[MP_LDN_CONFIG_SIZE];
static uint8_t  g_sec_cfg[MP_LDN_SEC_SIZE];
static MpPeer   g_peers[MP_LDN_MAX_NODES];
static MpLdnNotifyFn g_notify_cb;

/* Discovery table (populated by mp_scan, consulted by mp_connect) */
static MpDiscovered g_disc[MP_MAX_DISCOVERED];
static int          g_disc_count;

/* Pending join handshake state (station) */
static int      g_join_pending;
static int      g_join_done;
static int      g_join_result;
static uint8_t  g_join_out_info[MP_LDN_INFO_SIZE];
static uint8_t  g_join_out_cfg[MP_LDN_CONFIG_SIZE];
static uint8_t  g_join_assigned_id;

/* Virtual UDP sockets */
static VudpSock g_vudp[MP_MAX_VUDP];
static uint16_t g_vudp_ephem = 49152;

/* LAN socket */
static SOCKET   g_lan_sock = INVALID_SOCKET;
static uint16_t g_lan_bound_port;
#ifdef _WIN32
static int      g_lan_wsa_ready;
#endif
static int      g_lan_test_pinned;
static uint16_t g_lan_test_port;
static char     g_lan_test_peer_host[128];
static uint16_t g_lan_test_peer_port;

/* Steam state */
static SteamFlatApi g_steam;
static SteamId64    g_steam_my_id;
static char         g_steam_my_name[64];
static int          g_steam_has_persona;
static SteamId64    g_steam_lobby_id;
static SteamId64    g_steam_pending_invite_lobby;
static SteamApiCall g_steam_create_call;
static int          g_steam_create_done;
static int32_t      g_steam_create_res;
static SteamApiCall g_steam_join_call;
static int          g_steam_join_done;
static uint32_t     g_steam_join_resp;
static SteamApiCall g_steam_list_call;
static int          g_steam_list_done;
static uint32_t     g_steam_list_count;
static SteamId64    g_steam_list_ids[MP_MAX_DISCOVERED];
static SteamId64    g_steam_data_want_lobby;
static int          g_steam_data_done;

/* Pump thread */
static HANDLE   g_pump_thread;
static volatile LONG g_pump_run;

static int g_mp_log = -1;
static int mp_log_on(void) {
    if (g_mp_log < 0) { const char *e = getenv("MR_MP_LOG"); g_mp_log = (e && atoi(e) != 0) ? 1 : 0; }
    return g_mp_log;
}
#define MP_LOG(...) do { if (mp_log_on()) { printf("[mp] " __VA_ARGS__); fflush(stdout); } } while (0)

/* ================================================================== Helpers */
static uint64_t mp_now_ms(void) { return GetTickCount64(); }

static void mp_set_env_var(const char *k, const char *v) {
#ifdef _WIN32
    SetEnvironmentVariableA(k, v);
    _putenv_s(k, v);
#else
    setenv(k, v, 1);
#endif
}

static void mp_wsa_ensure(void) {
#ifdef _WIN32
    if (!g_lan_wsa_ready) {
        WSADATA d;
        if (WSAStartup(MAKEWORD(2, 2), &d) == 0) g_lan_wsa_ready = 1;
    }
#endif
}
#ifdef _WIN32
typedef int mp_socklen_t;
#else
typedef socklen_t mp_socklen_t;
#endif

static void mp_pack_peer_dir(uint8_t *out) {
    memset(out, 0, MP_PEER_DIR_LEN);
    for (int i = 0; i < MP_LDN_MAX_NODES; i++) {
        uint8_t *e = out + i * MP_PEER_ENT_LEN;
        if (!g_peers[i].connected) continue;
        wr_be64(e + 0, g_peers[i].steam_id);
        memcpy(e + 8, &g_peers[i].lan_ip_be, 4);
        wr_be16(e + 12, g_peers[i].lan_port);
        wr_be16(e + 14, 1);
    }
}

static void mp_unpack_peer_dir(const uint8_t *in, uint32_t sender_lan_ip_be, uint16_t sender_lan_port) {
    uint64_t now = mp_now_ms();
    for (int i = 0; i < MP_LDN_MAX_NODES; i++) {
        const uint8_t *e = in + i * MP_PEER_ENT_LEN;
        uint16_t fl = rd_be16(e + 14);
        if (fl & 1u) {
            g_peers[i].connected = 1;
            g_peers[i].node_id = (uint8_t)i;
            g_peers[i].vip = MP_LDN_NODE_IP(i);
            g_peers[i].steam_id = rd_be64(e + 0);
            memcpy(&g_peers[i].lan_ip_be, e + 8, 4);
            g_peers[i].lan_port = rd_be16(e + 12);
            /* Node 0 is the host: if host didn't know its own LAN IP as seen by us, use sender's IP */
            if (i == 0 && sender_lan_ip_be != 0) {
                g_peers[i].lan_ip_be = sender_lan_ip_be;
                if (sender_lan_port) g_peers[i].lan_port = sender_lan_port;
            }
            if (!g_peers[i].last_seen_ms) g_peers[i].last_seen_ms = now;
        } else {
            memset(&g_peers[i], 0, sizeof g_peers[i]);
        }
    }
}

static int mp_parse_host_port(const char *s, uint32_t *out_ip_be, uint16_t *out_port) {
    if (!s || !s[0]) return 0;
    char host[128];
    uint16_t port = g_cfg_lan_port;
    const char *colon = strrchr(s, ':');
    if (colon) {
        size_t n = (size_t)(colon - s);
        if (n == 0 || n >= sizeof host) return 0;
        memcpy(host, s, n);
        host[n] = '\0';
        int p = atoi(colon + 1);
        if (p <= 0 || p > 65535) return 0;
        port = (uint16_t)p;
    } else {
        snprintf(host, sizeof host, "%s", s);
    }
    struct in_addr ia;
    if (inet_pton(AF_INET, host, &ia) != 1) {
        if (!_stricmp(host, "localhost")) {
            ia.s_addr = htonl(INADDR_LOOPBACK);
        } else {
            struct addrinfo hints, *res = NULL;
            memset(&hints, 0, sizeof hints);
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_DGRAM;
            if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) return 0;
            ia = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
            freeaddrinfo(res);
        }
    }
    *out_ip_be = ia.s_addr;
    *out_port = port;
    return 1;
}

/* ================================================================== Steamworks dynamic loader */
static void *steam_sym_any(HMODULE m, const char *const *names, int count) {
    for (int i = 0; i < count; i++) {
        void *p = GetProcAddress(m, names[i]);
        if (p) return p;
    }
    return NULL;
}

static void mp_free_lib(HMODULE m) {
    if (!m) return;
#ifdef _WIN32
    FreeLibrary(m);
#else
    dlclose(m);
#endif
}

static char *mp_last_sep(char *p) {
    char *s = strrchr(p, '/');
    char *b = strrchr(p, '\\');
    return (b && (!s || b > s)) ? b : s;
}

static int mp_path_eq(const char *a, const char *b) {
#ifdef _WIN32
    return _stricmp(a, b) == 0;
#else
    return strcmp(a, b) == 0;
#endif
}

static void mp_normalize_dir(char *p) {
#ifdef _WIN32
    for (char *q = p; *q; q++) if (*q == '/') *q = '\\';
#endif
    size_t len = strlen(p);
    while (len > 1 && (p[len - 1] == '/' || p[len - 1] == '\\')) {
#ifdef _WIN32
        if (len == 3 && p[1] == ':') break; /* keep "C:\" */
#endif
        p[--len] = '\0';
    }
}

static void mp_add_unique_dir(char out[][512], int *count, int max_out, const char *dir) {
    if (!dir || !dir[0] || *count >= max_out) return;
    char norm[512];
    snprintf(norm, sizeof norm, "%s", dir);
    mp_normalize_dir(norm);
    if (!norm[0]) return;
    for (int i = 0; i < *count; i++) {
        if (mp_path_eq(out[i], norm)) return;
    }
    snprintf(out[*count], sizeof out[0], "%s", norm);
    (*count)++;
}

static const char *mp_vdf_read_quoted(const char *p, char *out, size_t cap) {
    while (*p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    if (*p != '"') return NULL;
    p++;
    size_t n = 0;
    while (*p && *p != '"' && *p != '\r' && *p != '\n') {
        char ch = *p++;
        if (ch == '\\' && *p && *p != '\r' && *p != '\n') ch = *p++;
        if (n + 1 < cap) out[n++] = ch;
    }
    out[n] = '\0';
    if (*p == '"') p++;
    return p;
}

int mp_parse_vdf_library_paths(const char *vdf_text, char out[][512], int max_out) {
    if (!vdf_text || !out || max_out <= 0) return 0;
    int count = 0;
    const char *p = vdf_text;
    while (*p && count < max_out) {
        const char *eol = strchr(p, '\n');
        const char *next_line = eol ? (eol + 1) : (p + strlen(p));
        char k[128], v[512];
        const char *after_k = mp_vdf_read_quoted(p, k, sizeof k);
        if (after_k && after_k < next_line) {
            const char *after_v = mp_vdf_read_quoted(after_k, v, sizeof v);
            if (after_v && after_v <= next_line && v[0]) {
                int is_path = (_stricmp(k, "path") == 0);
                if (!is_path && k[0] >= '0' && k[0] <= '9') {
                    int all_digits = 1;
                    for (const char *q = k; *q; q++) if (*q < '0' || *q > '9') { all_digits = 0; break; }
                    if (all_digits && (v[0] == '/' || (isalpha((unsigned char)v[0]) && v[1] == ':')))
                        is_path = 1;
                }
                if (is_path) mp_add_unique_dir(out, &count, max_out, v);
            }
        }
        p = next_line;
    }
    return count;
}

static void mp_read_vdf_into(const char *vdf_path, char libs[][512], int *count, int max_libs) {
    FILE *fp = fopen(vdf_path, "rb");
    if (!fp) return;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return; }
    long sz = ftell(fp);
    if (sz <= 0 || sz > 512 * 1024) { fclose(fp); return; }
    rewind(fp);
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(fp); return; }
    size_t got = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    buf[got] = '\0';
    char parsed[16][512];
    int n = mp_parse_vdf_library_paths(buf, parsed, 16);
    free(buf);
    for (int i = 0; i < n; i++) mp_add_unique_dir(libs, count, max_libs, parsed[i]);
}

#ifdef _WIN32
static int mp_reg_read_str(HKEY root, const char *subkey, const char *val, char *out, size_t cap) {
    HKEY k = NULL;
    if (RegOpenKeyExA(root, subkey, 0, KEY_READ, &k) != ERROR_SUCCESS) return 0;
    DWORD type = 0, sz = (DWORD)(cap - 1);
    LONG r = RegQueryValueExA(k, val, NULL, &type, (LPBYTE)out, &sz);
    RegCloseKey(k);
    if (r != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) || sz == 0) return 0;
    out[sz < cap ? sz : cap - 1] = '\0';
    return out[0] != '\0';
}
#endif

static int mp_collect_steam_libraries(char libs[][512], int max_libs) {
    int n = 0;
    const char *env_root = getenv("MR_STEAM_ROOT");
    if (env_root && env_root[0]) {
        mp_add_unique_dir(libs, &n, max_libs, env_root);
    } else {
#ifdef _WIN32
        char reg[512];
        if (mp_reg_read_str(HKEY_CURRENT_USER, "Software\\Valve\\Steam", "SteamPath", reg, sizeof reg))
            mp_add_unique_dir(libs, &n, max_libs, reg);
        if (mp_reg_read_str(HKEY_LOCAL_MACHINE, "SOFTWARE\\WOW6432Node\\Valve\\Steam", "InstallPath", reg, sizeof reg))
            mp_add_unique_dir(libs, &n, max_libs, reg);
        if (mp_reg_read_str(HKEY_LOCAL_MACHINE, "SOFTWARE\\Valve\\Steam", "InstallPath", reg, sizeof reg))
            mp_add_unique_dir(libs, &n, max_libs, reg);
        mp_add_unique_dir(libs, &n, max_libs, "C:\\Program Files (x86)\\Steam");
        mp_add_unique_dir(libs, &n, max_libs, "C:\\Program Files\\Steam");
#elif defined(__APPLE__)
        const char *home = getenv("HOME");
        if (home && home[0]) {
            char p[512];
            snprintf(p, sizeof p, "%s/Library/Application Support/Steam", home);
            mp_add_unique_dir(libs, &n, max_libs, p);
        }
#else
        const char *home = getenv("HOME");
        if (home && home[0]) {
            char p[512];
            snprintf(p, sizeof p, "%s/.local/share/Steam", home);
            mp_add_unique_dir(libs, &n, max_libs, p);
            snprintf(p, sizeof p, "%s/.steam/steam", home);
            mp_add_unique_dir(libs, &n, max_libs, p);
            snprintf(p, sizeof p, "%s/.steam/root", home);
            mp_add_unique_dir(libs, &n, max_libs, p);
            snprintf(p, sizeof p, "%s/.steam/debian-installation", home);
            mp_add_unique_dir(libs, &n, max_libs, p);
            snprintf(p, sizeof p, "%s/.var/app/com.valvesoftware.Steam/.local/share/Steam", home);
            mp_add_unique_dir(libs, &n, max_libs, p);
        }
#endif
    }
    int base_n = n;
    for (int i = 0; i < base_n; i++) {
        char vdf[512];
#ifdef _WIN32
        snprintf(vdf, sizeof vdf, "%s\\steamapps\\libraryfolders.vdf", libs[i]);
        mp_read_vdf_into(vdf, libs, &n, max_libs);
        snprintf(vdf, sizeof vdf, "%s\\config\\libraryfolders.vdf", libs[i]);
        mp_read_vdf_into(vdf, libs, &n, max_libs);
#else
        snprintf(vdf, sizeof vdf, "%s/steamapps/libraryfolders.vdf", libs[i]);
        mp_read_vdf_into(vdf, libs, &n, max_libs);
        snprintf(vdf, sizeof vdf, "%s/config/libraryfolders.vdf", libs[i]);
        mp_read_vdf_into(vdf, libs, &n, max_libs);
#endif
    }
    return n;
}

/* Bind all required Steamworks flat-C exports from module m.
 * Returns: 0 = missing required exports (old SDK < 1.50), 1 = SDK 1.50+, 2 = modern SDK 1.59+ (InitFlat). */
static int steam_bind_exports(HMODULE m, SteamFlatApi *api) {
    SteamFlatApi s;
    memset(&s, 0, sizeof s);
    s.lib_handle = m;
    s.loaded = 1;

    /* Core symbols */
    s.InitFlat = (int32_t (*)(char *))GetProcAddress(m, "SteamAPI_InitFlat");
    s.Init = (bool (*)(void))GetProcAddress(m, "SteamAPI_Init");
    s.Shutdown = (void (*)(void))GetProcAddress(m, "SteamAPI_Shutdown");
    s.GetHSteamPipe = (HSteamPipe (*)(void))GetProcAddress(m, "SteamAPI_GetHSteamPipe");
    s.ManualDispatch_Init = (void (*)(void))GetProcAddress(m, "SteamAPI_ManualDispatch_Init");
    s.ManualDispatch_RunFrame = (void (*)(HSteamPipe))GetProcAddress(m, "SteamAPI_ManualDispatch_RunFrame");
    s.ManualDispatch_GetNextCallback = (bool (*)(HSteamPipe, SteamCallbackMsg *))GetProcAddress(m, "SteamAPI_ManualDispatch_GetNextCallback");
    s.ManualDispatch_FreeLastCallback = (void (*)(HSteamPipe))GetProcAddress(m, "SteamAPI_ManualDispatch_FreeLastCallback");
    s.ManualDispatch_GetAPICallResult = (bool (*)(HSteamPipe, SteamApiCall, void *, int, int, bool *))GetProcAddress(m, "SteamAPI_ManualDispatch_GetAPICallResult");

    /* Versioned interface accessors (try newest SDK versions down to older SDKs) */
    static const char *const k_user[] = {"SteamAPI_SteamUser_v023", "SteamAPI_SteamUser_v022", "SteamAPI_SteamUser_v021", "SteamAPI_SteamUser_v020", "SteamUser"};
    static const char *const k_friends[] = {"SteamAPI_SteamFriends_v018", "SteamAPI_SteamFriends_v017", "SteamAPI_SteamFriends_v016", "SteamFriends"};
    static const char *const k_mm[] = {"SteamAPI_SteamMatchmaking_v009", "SteamMatchmaking"};
    static const char *const k_netmsg[] = {"SteamAPI_SteamNetworkingMessages_SteamAPI_v002", "SteamAPI_SteamNetworkingMessages_v002"};
    static const char *const k_netutils[] = {"SteamAPI_SteamNetworkingUtils_SteamAPI_v004", "SteamAPI_SteamNetworkingUtils_SteamAPI_v003", "SteamAPI_SteamNetworkingUtils_v003"};

    s.GetUser = (ISteamUser *(*)(void))steam_sym_any(m, k_user, 5);
    s.GetFriends = (ISteamFriends *(*)(void))steam_sym_any(m, k_friends, 4);
    s.GetMatchmaking = (ISteamMatchmaking *(*)(void))steam_sym_any(m, k_mm, 2);
    s.GetNetMessages = (ISteamNetworkingMessages *(*)(void))steam_sym_any(m, k_netmsg, 2);
    s.GetNetUtils = (ISteamNetworkingUtils *(*)(void))steam_sym_any(m, k_netutils, 3);

    /* ISteamUser */
    s.User_GetSteamID = (SteamId64 (*)(ISteamUser *))GetProcAddress(m, "SteamAPI_ISteamUser_GetSteamID");

    /* ISteamFriends */
    s.Friends_GetPersonaName = (const char *(*)(ISteamFriends *))GetProcAddress(m, "SteamAPI_ISteamFriends_GetPersonaName");
    s.Friends_ActivateGameOverlayInviteDialog = (void (*)(ISteamFriends *, SteamId64))GetProcAddress(m, "SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialog");
    s.Friends_SetRichPresence = (bool (*)(ISteamFriends *, const char *, const char *))GetProcAddress(m, "SteamAPI_ISteamFriends_SetRichPresence");
    s.Friends_ClearRichPresence = (void (*)(ISteamFriends *))GetProcAddress(m, "SteamAPI_ISteamFriends_ClearRichPresence");

    /* ISteamMatchmaking */
    s.MM_CreateLobby = (SteamApiCall (*)(ISteamMatchmaking *, int, int))GetProcAddress(m, "SteamAPI_ISteamMatchmaking_CreateLobby");
    s.MM_JoinLobby = (SteamApiCall (*)(ISteamMatchmaking *, SteamId64))GetProcAddress(m, "SteamAPI_ISteamMatchmaking_JoinLobby");
    s.MM_LeaveLobby = (void (*)(ISteamMatchmaking *, SteamId64))GetProcAddress(m, "SteamAPI_ISteamMatchmaking_LeaveLobby");
    s.MM_RequestLobbyList = (SteamApiCall (*)(ISteamMatchmaking *))GetProcAddress(m, "SteamAPI_ISteamMatchmaking_RequestLobbyList");
    s.MM_AddStringFilter = (void (*)(ISteamMatchmaking *, const char *, const char *, int))GetProcAddress(m, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter");
    s.MM_AddDistanceFilter = (void (*)(ISteamMatchmaking *, int))GetProcAddress(m, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter");
    s.MM_AddResultCountFilter = (void (*)(ISteamMatchmaking *, int))GetProcAddress(m, "SteamAPI_ISteamMatchmaking_AddRequestLobbyListResultCountFilter");
    s.MM_GetLobbyByIndex = (SteamId64 (*)(ISteamMatchmaking *, int))GetProcAddress(m, "SteamAPI_ISteamMatchmaking_GetLobbyByIndex");
    s.MM_RequestLobbyData = (bool (*)(ISteamMatchmaking *, SteamId64))GetProcAddress(m, "SteamAPI_ISteamMatchmaking_RequestLobbyData");
    s.MM_GetLobbyData = (const char *(*)(ISteamMatchmaking *, SteamId64, const char *))GetProcAddress(m, "SteamAPI_ISteamMatchmaking_GetLobbyData");
    s.MM_SetLobbyData = (bool (*)(ISteamMatchmaking *, SteamId64, const char *, const char *))GetProcAddress(m, "SteamAPI_ISteamMatchmaking_SetLobbyData");
    s.MM_SetLobbyType = (bool (*)(ISteamMatchmaking *, SteamId64, int))GetProcAddress(m, "SteamAPI_ISteamMatchmaking_SetLobbyType");
    s.MM_SetLobbyJoinable = (bool (*)(ISteamMatchmaking *, SteamId64, bool))GetProcAddress(m, "SteamAPI_ISteamMatchmaking_SetLobbyJoinable");
    s.MM_GetLobbyOwner = (SteamId64 (*)(ISteamMatchmaking *, SteamId64))GetProcAddress(m, "SteamAPI_ISteamMatchmaking_GetLobbyOwner");
    s.MM_GetNumLobbyMembers = (int (*)(ISteamMatchmaking *, SteamId64))GetProcAddress(m, "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers");
    s.MM_GetLobbyMemberByIndex = (SteamId64 (*)(ISteamMatchmaking *, SteamId64, int))GetProcAddress(m, "SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex");

    /* ISteamNetworkingMessages & Utils */
    s.NetMsg_SendMessageToUser = (int32_t (*)(ISteamNetworkingMessages *, const SteamNetIdentity *, const void *, uint32_t, int, int))GetProcAddress(m, "SteamAPI_ISteamNetworkingMessages_SendMessageToUser");
    s.NetMsg_ReceiveMessagesOnChannel = (int (*)(ISteamNetworkingMessages *, int, SteamNetMessage **, int))GetProcAddress(m, "SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel");
    s.NetMsg_AcceptSessionWithUser = (bool (*)(ISteamNetworkingMessages *, const SteamNetIdentity *))GetProcAddress(m, "SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser");
    s.NetMsg_CloseSessionWithUser = (bool (*)(ISteamNetworkingMessages *, const SteamNetIdentity *))GetProcAddress(m, "SteamAPI_ISteamNetworkingMessages_CloseSessionWithUser");
    s.NetUtils_InitRelayNetworkAccess = (void (*)(ISteamNetworkingUtils *))GetProcAddress(m, "SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess");

    if ((!s.InitFlat && !s.Init) || !s.GetHSteamPipe ||
        !s.ManualDispatch_Init || !s.ManualDispatch_RunFrame ||
        !s.ManualDispatch_GetNextCallback || !s.ManualDispatch_FreeLastCallback ||
        !s.ManualDispatch_GetAPICallResult || !s.GetUser || !s.GetMatchmaking ||
        !s.GetNetMessages || !s.User_GetSteamID || !s.MM_CreateLobby ||
        !s.MM_JoinLobby || !s.MM_LeaveLobby || !s.MM_RequestLobbyList ||
        !s.MM_GetLobbyData || !s.MM_SetLobbyData || !s.NetMsg_SendMessageToUser ||
        !s.NetMsg_ReceiveMessagesOnChannel || !s.NetMsg_AcceptSessionWithUser) {
        return 0;
    }
    *api = s;
    return s.InitFlat ? 2 : 1;
}

static int mp_skip_scan_subdir(const char *name) {
    static const char *const k_skip[] = {
        "Content", "Assets", "Movies", "Videos", "Music", "Audio", "Sound", "Sounds",
        "Textures", "Maps", "Levels", "Saves", "SaveGames", "Logs", "ShaderCache",
        "Localization", "StreamingAssets", "Mods", "Workshop", "Screenshots", "Replays",
        "Downloads", "Temp", "Cache", "x86", "win32", "linux32", "i386", "i686",
        ".git", "node_modules", "__pycache__", "DirectX", "_CommonRedist", "vcredist",
    };
    if (!name || name[0] == '.') return 1;
    for (size_t i = 0; i < sizeof k_skip / sizeof k_skip[0]; i++) {
        if (_stricmp(name, k_skip[i]) == 0) return 1;
    }
    return 0;
}

typedef struct {
    const char *lib_name;
    int dirs_visited;
    uint64_t deadline_ms;
    int best_score;
    SteamFlatApi best_api;
    char best_path[512];
    int saw_old_sdk;
} SteamLibScan;

static void mp_scan_consider_file(SteamLibScan *sc, const char *path) {
    HMODULE m = LoadLibraryA(path);
    if (!m) return;
    SteamFlatApi cand;
    int score = steam_bind_exports(m, &cand);
    if (score == 0) {
        mp_free_lib(m);
        sc->saw_old_sdk++;
        return;
    }
    if (score > sc->best_score) {
        if (sc->best_api.lib_handle) mp_free_lib(sc->best_api.lib_handle);
        sc->best_api = cand;
        sc->best_score = score;
        snprintf(sc->best_path, sizeof sc->best_path, "%s", path);
        /* Once we have a working SDK 1.50+ library, cap any extra search for a newer one to 250 ms */
        if (score == 1) {
            uint64_t cap = mp_now_ms() + 250;
            if (cap < sc->deadline_ms) sc->deadline_ms = cap;
        }
    } else {
        mp_free_lib(m);
    }
}

static void mp_scan_dir_for_steam_api(SteamLibScan *sc, const char *dir, int depth) {
    if (sc->best_score >= 2 || depth > 7 || sc->dirs_visited >= 4000 || mp_now_ms() >= sc->deadline_ms) return;
    sc->dirs_visited++;

#ifdef _WIN32
    char pattern[540];
    snprintf(pattern, sizeof pattern, "%s\\*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    char subdirs[64][260];
    int nsub = 0;
    do {
        const char *name = fd.cFileName;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth < 7 && nsub < 64 && !mp_skip_scan_subdir(name))
                snprintf(subdirs[nsub++], sizeof subdirs[0], "%s", name);
        } else if (_stricmp(name, sc->lib_name) == 0) {
            char full[512];
            snprintf(full, sizeof full, "%s\\%s", dir, name);
            mp_scan_consider_file(sc, full);
            if (sc->best_score >= 2) break;
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    for (int i = 0; i < nsub && sc->best_score < 2; i++) {
        char child[512];
        snprintf(child, sizeof child, "%s\\%s", dir, subdirs[i]);
        mp_scan_dir_for_steam_api(sc, child, depth + 1);
    }
#else
    DIR *d = opendir(dir);
    if (!d) return;
    char subdirs[64][260];
    int nsub = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        const char *name = e->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        char full[512];
        snprintf(full, sizeof full, "%s/%s", dir, name);
        struct stat st;
        if (lstat(full, &st) != 0 || S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < 7 && nsub < 64 && !mp_skip_scan_subdir(name))
                snprintf(subdirs[nsub++], sizeof subdirs[0], "%s", name);
        } else if (S_ISREG(st.st_mode) && strcmp(name, sc->lib_name) == 0) {
            mp_scan_consider_file(sc, full);
            if (sc->best_score >= 2) break;
        }
    }
    closedir(d);
    for (int i = 0; i < nsub && sc->best_score < 2; i++) {
        char child[512];
        snprintf(child, sizeof child, "%s/%s", dir, subdirs[i]);
        mp_scan_dir_for_steam_api(sc, child, depth + 1);
    }
#endif
}

static void steam_cache_file_path(const char *exe_dir, char *out, size_t cap) {
#ifdef _WIN32
    const char sep = '\\';
#else
    const char sep = '/';
#endif
    const char *data = getenv("MR_DATA");
    if (data && data[0]) {
        snprintf(out, cap, "%s%ccache%csteam_api_path.txt", data, sep, sep);
    } else if (exe_dir && exe_dir[0]) {
        snprintf(out, cap, "%s%ccache%csteam_api_path.txt", exe_dir, sep, sep);
    } else {
        out[0] = '\0';
    }
}

static int steam_cache_read(const char *cache_file, char *out, size_t cap) {
    if (!cache_file || !cache_file[0]) return 0;
    FILE *fp = fopen(cache_file, "rb");
    if (!fp) return 0;
    size_t n = fread(out, 1, cap - 1, fp);
    fclose(fp);
    out[n] = '\0';
    while (n > 0 && (out[n - 1] == '\r' || out[n - 1] == '\n' || out[n - 1] == ' ')) out[--n] = '\0';
    return n > 0;
}

static void steam_cache_write(const char *cache_file, const char *path) {
    if (!cache_file || !cache_file[0] || !path || !path[0]) return;
    FILE *fp = fopen(cache_file, "wb");
    if (!fp) return;
    fprintf(fp, "%s\n", path);
    fclose(fp);
}

static int steam_discover_and_bind(SteamFlatApi *out_api, char *loaded_path, size_t path_cap,
                                   char *err_buf, size_t err_cap) {
#ifdef _WIN32
    const char *lib_name = "steam_api64.dll";
    const char sep = '\\';
#elif defined(__APPLE__)
    const char *lib_name = "libsteam_api.dylib";
    const char sep = '/';
#else
    const char *lib_name = "libsteam_api.so";
    const char sep = '/';
#endif
    char cand[16][512];
    int n = 0;
    const char *env_path = getenv("MR_STEAM_API");
    if (env_path && env_path[0]) snprintf(cand[n++], sizeof cand[0], "%s", env_path);

    char exe[512] = {0};
    char exe_dir[512] = {0};
    char hint_dir[512] = {0};
    if (GetModuleFileNameA(NULL, exe, (DWORD)(sizeof exe - 1)) > 0) {
        char *slash = mp_last_sep(exe);
        if (slash) {
            *slash = '\0';
            snprintf(exe_dir, sizeof exe_dir, "%s", exe);
            /* 1. Beside moon-river-runtime (build/) */
            snprintf(cand[n++], sizeof cand[0], "%s%c%s", exe, sep, lib_name);
            snprintf(hint_dir, sizeof hint_dir, "%s", exe);
            /* 2. Parent install folder beside moon-river-game.exe (root/) */
            char *parent = mp_last_sep(exe);
            if (parent && parent > exe) {
                *parent = '\0';
                snprintf(cand[n++], sizeof cand[0], "%s%c%s", exe, sep, lib_name);
                snprintf(hint_dir, sizeof hint_dir, "%s", exe);
                /* 3. Grandparent (nested layout) */
                char *gp = mp_last_sep(exe);
                if (gp && gp > exe) {
                    *gp = '\0';
                    snprintf(cand[n++], sizeof cand[0], "%s%c%s", exe, sep, lib_name);
                }
            }
        }
    }
    const char *data = getenv("MR_DATA");
    if (data && data[0]) {
        snprintf(cand[n++], sizeof cand[0], "%s%c%s", data, sep, lib_name);
        snprintf(cand[n++], sizeof cand[0], "%s%cbuild%c%s", data, sep, sep, lib_name);
    }
    snprintf(cand[n++], sizeof cand[0], ".%c%s", sep, lib_name);
    snprintf(cand[n++], sizeof cand[0], "..%c%s", sep, lib_name);
    snprintf(cand[n++], sizeof cand[0], "..%c..%c%s", sep, sep, lib_name);

    /* Cached path from an earlier auto-discovery (skipped when MR_STEAM_ROOT overrides) */
    char cache_file[512] = {0};
    steam_cache_file_path(exe_dir, cache_file, sizeof cache_file);
    if (!getenv("MR_STEAM_ROOT")) {
        char cached[512];
        if (steam_cache_read(cache_file, cached, sizeof cached))
            snprintf(cand[n++], sizeof cand[0], "%s", cached);
    }
    snprintf(cand[n++], sizeof cand[0], "%s", lib_name);

    char found_failed[512] = {0};
    int found_old_sdk = 0;
#ifdef _WIN32
    unsigned long found_err = 0;
#endif
    for (int i = 0; i < n; i++) {
        HMODULE m = LoadLibraryA(cand[i]);
        if (m) {
            SteamFlatApi tmp;
            if (steam_bind_exports(m, &tmp) > 0) {
                *out_api = tmp;
                snprintf(loaded_path, path_cap, "%s", cand[i]);
                return 1;
            }
            mp_free_lib(m);
            found_old_sdk++;
            continue;
        }
        if (!found_failed[0]) {
            FILE *fp = fopen(cand[i], "rb");
            if (fp) {
                fclose(fp);
                snprintf(found_failed, sizeof found_failed, "%s", cand[i]);
#ifdef _WIN32
                found_err = (unsigned long)GetLastError();
#endif
            }
        }
    }

    /* Auto-discover an official SDK 1.50+ Steamworks library from the user's local Steam libraries */
    const char *no_scan = getenv("MR_STEAM_NO_SCAN");
    if (!no_scan || atoi(no_scan) == 0) {
        char libs[16][512];
        int nlibs = mp_collect_steam_libraries(libs, 16);
        if (nlibs > 0) {
            SteamLibScan sc;
            memset(&sc, 0, sizeof sc);
            sc.lib_name = lib_name;
            sc.deadline_ms = mp_now_ms() + 1500;
            for (int i = 0; i < nlibs && sc.best_score < 2; i++) {
                char common[512];
                snprintf(common, sizeof common, "%s%csteamapps%ccommon", libs[i], sep, sep);
                mp_scan_dir_for_steam_api(&sc, common, 0);
#ifndef _WIN32
                if (sc.best_score < 2) {
                    snprintf(common, sizeof common, "%s/SteamApps/common", libs[i]);
                    mp_scan_dir_for_steam_api(&sc, common, 0);
                }
#endif
            }
            found_old_sdk += sc.saw_old_sdk;
            if (sc.best_score > 0 && sc.best_api.lib_handle) {
                *out_api = sc.best_api;
                snprintf(loaded_path, path_cap, "%s", sc.best_path);
                if (!getenv("MR_STEAM_ROOT")) steam_cache_write(cache_file, sc.best_path);
                return 1;
            }
        }
    }

    if (err_buf && err_cap) {
        if (found_failed[0]) {
#ifdef _WIN32
            if (found_err == 193)
                snprintf(err_buf, err_cap, "Found %s but it is not a 64-bit DLL (error 193; need 64-bit steam_api64.dll)", found_failed);
            else
                snprintf(err_buf, err_cap, "Found %s but LoadLibraryA failed (error %lu)", found_failed, found_err);
#else
            snprintf(err_buf, err_cap, "Found %s but failed to load (wrong architecture or missing deps)", found_failed);
#endif
        } else if (found_old_sdk > 0) {
            snprintf(err_buf, err_cap, "Found %d older %s copy(s) missing SDK 1.50+ flat-C exports; place a newer %s in %s",
                     found_old_sdk, lib_name, lib_name, hint_dir[0] ? hint_dir : "the Moon River folder");
        } else if (hint_dir[0]) {
            snprintf(err_buf, err_cap, "%s not found in %s or local Steam libraries", lib_name, hint_dir);
        } else {
            snprintf(err_buf, err_cap, "%s not found", lib_name);
        }
    }
    return 0;
}

static int steam_load_and_init(uint32_t app_id) {
    if (g_steam.initialized) return 1;
    memset(&g_steam, 0, sizeof g_steam);
    g_steam.app_id = app_id ? app_id : MP_DEFAULT_STEAM_APPID;

    /* Always set SteamAppId/SteamGameId to the configured multiplayer AppID (default 480 Spacewar)
     * BEFORE loading steam_api64.dll / calling SteamAPI_InitFlat: launching Moon River as a
     * Non-Steam Game through Steam sets SteamAppId to 0 or a shortcut ID (>0x80000000), which
     * otherwise prevents Steamworks matchmaking and SDR networking from initializing. */
    {
        char id_str[32];
        snprintf(id_str, sizeof id_str, "%u", g_steam.app_id);
        mp_set_env_var("SteamAppId", id_str);
        mp_set_env_var("SteamGameId", id_str);
    }

    char loaded_path[512] = {0};
    char err_buf[256] = {0};
    uint32_t want_app = g_steam.app_id;
    if (!steam_discover_and_bind(&g_steam, loaded_path, sizeof loaded_path, err_buf, sizeof err_buf)) {
        g_steam.app_id = want_app;
        snprintf(g_steam.last_error, sizeof g_steam.last_error, "%s",
                 err_buf[0] ? err_buf : "Steam API library not found");
        return 0;
    }
    g_steam.app_id = want_app;
    snprintf(g_steam.loaded_path, sizeof g_steam.loaded_path, "%s", loaded_path);

    /* Ensure SteamAppId/SteamGameId are still set right before InitFlat/Init */
    {
        char id_str[32];
        snprintf(id_str, sizeof id_str, "%u", g_steam.app_id);
        mp_set_env_var("SteamAppId", id_str);
        mp_set_env_var("SteamGameId", id_str);
    }

    int ok = 0;
    if (g_steam.InitFlat) {
        char err[1024] = {0};
        int32_t r = g_steam.InitFlat(err);
        ok = (r == STEAM_INIT_OK);
        if (!ok) snprintf(g_steam.last_error, sizeof g_steam.last_error, "%s", err[0] ? err : "SteamAPI_InitFlat failed (is Steam running?)");
    } else {
        ok = g_steam.Init() ? 1 : 0;
        if (!ok) snprintf(g_steam.last_error, sizeof g_steam.last_error, "SteamAPI_Init failed (is Steam running?)");
    }
    if (!ok) return 0;

    g_steam.ManualDispatch_Init();

    ISteamUser *u = g_steam.GetUser();
    g_steam_my_id = u ? g_steam.User_GetSteamID(u) : 0;
    g_steam_has_persona = 0;
    if (g_steam.GetFriends && g_steam.Friends_GetPersonaName) {
        ISteamFriends *f = g_steam.GetFriends();
        const char *pn = f ? g_steam.Friends_GetPersonaName(f) : NULL;
        if (pn && pn[0]) {
            snprintf(g_steam_my_name, sizeof g_steam_my_name, "%s", pn);
            g_steam_has_persona = 1;
        }
    }
    if (!g_steam_has_persona) {
        snprintf(g_steam_my_name, sizeof g_steam_my_name, "SteamUser");
    }
    g_steam.initialized = 1;
    if (g_steam.GetNetUtils && g_steam.NetUtils_InitRelayNetworkAccess) {
        ISteamNetworkingUtils *nu = g_steam.GetNetUtils();
        if (nu) g_steam.NetUtils_InitRelayNetworkAccess(nu);
    }

    printf("mp_net: Steamworks initialized (%s, AppID %u, user \"%s\", SteamID %llu)\n",
           g_steam.loaded_path, g_steam.app_id, g_steam_my_name, (unsigned long long)g_steam_my_id);
    return 1;
}

static int mp_steam_lobby_type(void) {
    if (g_cfg_privacy == MP_VIS_PUBLIC) return STEAM_LOBBY_PUBLIC;
    if (g_cfg_privacy == MP_VIS_PRIVATE) return STEAM_LOBBY_PRIVATE;
    return STEAM_LOBBY_FRIENDS_ONLY;
}

static void mp_steam_update_rich_presence(SteamId64 lobby_id) {
    if (!g_steam.initialized || !g_steam.GetFriends) return;
    ISteamFriends *f = g_steam.GetFriends();
    if (!f) return;
    if (lobby_id) {
        char val[64];
        snprintf(val, sizeof val, "+connect_lobby %llu", (unsigned long long)lobby_id);
        if (g_steam.Friends_SetRichPresence) {
            g_steam.Friends_SetRichPresence(f, "connect", val);
            snprintf(val, sizeof val, "%llu", (unsigned long long)lobby_id);
            g_steam.Friends_SetRichPresence(f, "steam_player_group", val);
        }
    } else if (g_steam.Friends_ClearRichPresence) {
        g_steam.Friends_ClearRichPresence(f);
    }
}

static void mp_steam_publish_lobby_data_locked(void) {
    if (!g_steam.initialized || !g_steam_lobby_id || g_role != 1) return;
    ISteamMatchmaking *mm = g_steam.GetMatchmaking();
    if (!mm) return;

    uint8_t packed[MP_LDN_INFO_SIZE + 16];
    size_t plen = mp_pack_netinfo_compact(g_net_info, packed, sizeof packed);
    char b64[2048];
    if (plen && mp_b64_encode(packed, plen, b64, sizeof b64)) {
        g_steam.MM_SetLobbyData(mm, g_steam_lobby_id, MP_STEAM_INFO_KEY, b64);
    }
    g_steam.MM_SetLobbyData(mm, g_steam_lobby_id, MP_STEAM_GAME_KEY, MP_STEAM_GAME_VAL);
    g_steam.MM_SetLobbyData(mm, g_steam_lobby_id, MP_STEAM_VER_KEY, MP_STEAM_VER_VAL);
    char tmp[64];
    snprintf(tmp, sizeof tmp, "%llu", (unsigned long long)g_steam_my_id);
    g_steam.MM_SetLobbyData(mm, g_steam_lobby_id, MP_STEAM_HOST_KEY, tmp);
    g_steam.MM_SetLobbyData(mm, g_steam_lobby_id, MP_STEAM_NAME_KEY, g_steam_my_name);
    snprintf(tmp, sizeof tmp, "%u/%u", g_net_info[0x67], g_net_info[0x66]);
    g_steam.MM_SetLobbyData(mm, g_steam_lobby_id, MP_STEAM_NODE_KEY, tmp);
    if (g_steam.MM_SetLobbyJoinable) {
        int joinable = (g_net_info[0x62] == 0) && (g_net_info[0x67] < g_net_info[0x66]);
        g_steam.MM_SetLobbyJoinable(mm, g_steam_lobby_id, joinable ? true : false);
    }
}

/* ================================================================== Low-level packet send */
static void mp_send_to_peer_raw(const MpPeer *peer, int reliable, int channel, const uint8_t *buf, size_t len) {
    if (!peer || !peer->connected) return;
    if (g_active_mode == MP_MODE_STEAM && g_steam.initialized && peer->steam_id) {
        ISteamNetworkingMessages *nm = g_steam.GetNetMessages();
        if (!nm) return;
        SteamNetIdentity id;
        steam_id_identity(&id, peer->steam_id);
        int flags = (reliable ? STEAM_SEND_RELIABLE_NO_NAGLE : STEAM_SEND_UNRELIABLE_NO_NAGLE) |
                    STEAM_SEND_AUTO_RESTART_SESSION;
        g_steam.NetMsg_SendMessageToUser(nm, &id, buf, (uint32_t)len, flags, channel);
    } else if (g_active_mode == MP_MODE_LAN && g_lan_sock != INVALID_SOCKET && peer->lan_ip_be && peer->lan_port) {
        struct sockaddr_in to;
        memset(&to, 0, sizeof to);
        to.sin_family = AF_INET;
        to.sin_addr.s_addr = peer->lan_ip_be;
        to.sin_port = htons(peer->lan_port);
        sendto(g_lan_sock, (const char *)buf, (int)len, 0, (struct sockaddr *)&to, sizeof to);
    }
}

static void mp_send_to_steam_id(SteamId64 sid, int reliable, int channel, const uint8_t *buf, size_t len) {
    if (!g_steam.initialized || !sid) return;
    ISteamNetworkingMessages *nm = g_steam.GetNetMessages();
    if (!nm) return;
    SteamNetIdentity id;
    steam_id_identity(&id, sid);
    int flags = (reliable ? STEAM_SEND_RELIABLE_NO_NAGLE : STEAM_SEND_UNRELIABLE_NO_NAGLE) |
                STEAM_SEND_AUTO_RESTART_SESSION;
    g_steam.NetMsg_SendMessageToUser(nm, &id, buf, (uint32_t)len, flags, channel);
}

static void mp_send_to_lan_ep(uint32_t ip_be, uint16_t port, const uint8_t *buf, size_t len) {
    if (g_lan_sock == INVALID_SOCKET || !ip_be || !port) return;
    struct sockaddr_in to;
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = ip_be;
    to.sin_port = htons(port);
    sendto(g_lan_sock, (const char *)buf, (int)len, 0, (struct sockaddr *)&to, sizeof to);
}

/* ================================================================== Virtual UDP socket queue */
static void vudp_free_pkt(VudpPkt *p) {
    free(p->data);
    p->data = NULL;
    p->len = 0;
}

static void vudp_deliver_local(uint32_t src_ip, uint16_t src_port, uint32_t dst_ip, uint16_t dst_port,
                               const uint8_t *payload, size_t len) {
    if (len > 65507) return;
    AcquireSRWLockExclusive(&g_vudp_lock);
    int delivered = 0;
    for (int i = 0; i < MP_MAX_VUDP; i++) {
        VudpSock *s = &g_vudp[i];
        if (!s->active || s->port != dst_port) continue;
        if (s->bind_ip != 0 && dst_ip != MP_LDN_BROADCAST && dst_ip != 0xffffffffu && s->bind_ip != dst_ip) continue;
        uint8_t *copy = (uint8_t *)malloc(len ? len : 1);
        if (!copy) continue;
        if (len) memcpy(copy, payload, len);
        if (s->count == MP_VUDP_Q) {
            vudp_free_pkt(&s->q[s->head]);
            s->head = (s->head + 1) % MP_VUDP_Q;
            s->count--;
        }
        VudpPkt *slot = &s->q[s->tail];
        slot->src_ip = src_ip;
        slot->src_port = src_port;
        slot->len = (uint16_t)len;
        slot->data = copy;
        s->tail = (s->tail + 1) % MP_VUDP_Q;
        s->count++;
        delivered = 1;
    }
    if (delivered) WakeAllConditionVariable(&g_vudp_cv);
    ReleaseSRWLockExclusive(&g_vudp_lock);
}

static VudpSock *vudp_find_locked(int sock_id) {
    for (int i = 0; i < MP_MAX_VUDP; i++)
        if (g_vudp[i].active && g_vudp[i].sock_id == sock_id) return &g_vudp[i];
    return NULL;
}

static int vudp_port_in_use_locked(uint16_t port) {
    for (int i = 0; i < MP_MAX_VUDP; i++)
        if (g_vudp[i].active && g_vudp[i].port == port) return 1;
    return 0;
}

static uint16_t vudp_alloc_ephemeral_locked(void) {
    for (int tries = 0; tries < 16000; tries++) {
        uint16_t p = g_vudp_ephem++;
        if (g_vudp_ephem >= 65000 || g_vudp_ephem < 49152) g_vudp_ephem = 49152;
        if (!vudp_port_in_use_locked(p)) return p;
    }
    return 49152;
}

int mp_vudp_bind(int sock_id, uint32_t bind_ip_host, uint16_t *port_host_inout) {
    AcquireSRWLockExclusive(&g_vudp_lock);
    VudpSock *s = vudp_find_locked(sock_id);
    if (!s) {
        for (int i = 0; i < MP_MAX_VUDP; i++) if (!g_vudp[i].active) { s = &g_vudp[i]; break; }
    }
    if (!s) { ReleaseSRWLockExclusive(&g_vudp_lock); return 0; }
    uint16_t p = port_host_inout ? *port_host_inout : 0;
    if (p == 0) p = vudp_alloc_ephemeral_locked();
    if (!s->active) {
        memset(s, 0, sizeof *s);
        s->active = 1;
        s->sock_id = sock_id;
    }
    s->bind_ip = bind_ip_host;
    s->port = p;
    if (port_host_inout) *port_host_inout = p;
    ReleaseSRWLockExclusive(&g_vudp_lock);
    return 1;
}

void mp_vudp_unbind(int sock_id) {
    AcquireSRWLockExclusive(&g_vudp_lock);
    VudpSock *s = vudp_find_locked(sock_id);
    if (s) {
        for (int k = 0; k < s->count; k++) {
            vudp_free_pkt(&s->q[(s->head + k) % MP_VUDP_Q]);
        }
        memset(s, 0, sizeof *s);
        WakeAllConditionVariable(&g_vudp_cv);
    }
    ReleaseSRWLockExclusive(&g_vudp_lock);
}

int mp_vudp_readable(int sock_id) {
    AcquireSRWLockExclusive(&g_vudp_lock);
    VudpSock *s = vudp_find_locked(sock_id);
    int r = (s && s->count > 0) ? 1 : 0;
    ReleaseSRWLockExclusive(&g_vudp_lock);
    return r;
}

int mp_vudp_sendto(int sock_id, const void *buf, size_t len, uint32_t dst_ip_host, uint16_t dst_port_host) {
    if (len > 65507) return -1;
    /* Ensure sender has a bound virtual port */
    AcquireSRWLockExclusive(&g_vudp_lock);
    VudpSock *s = vudp_find_locked(sock_id);
    uint16_t src_port = 0;
    if (s) {
        src_port = s->port;
    } else {
        for (int i = 0; i < MP_MAX_VUDP; i++) {
            if (!g_vudp[i].active) {
                s = &g_vudp[i];
                memset(s, 0, sizeof *s);
                s->active = 1;
                s->sock_id = sock_id;
                s->bind_ip = 0;
                s->port = vudp_alloc_ephemeral_locked();
                src_port = s->port;
                break;
            }
        }
    }
    ReleaseSRWLockExclusive(&g_vudp_lock);
    if (!src_port) return -1;

    uint32_t src_ip = mp_local_ip();
    if (dst_ip_host == src_ip) {
        vudp_deliver_local(src_ip, src_port, dst_ip_host, dst_port_host, (const uint8_t *)buf, len);
        return (int)len;
    }

    size_t flen = MP_HDR_LEN + 12 + len;
    uint8_t stack_buf[1600];
    uint8_t *pkt = flen <= sizeof stack_buf ? stack_buf : (uint8_t *)malloc(flen);
    if (!pkt) return -1;
    mp_write_hdr(pkt, MP_PKT_UDP);
    wr_be16(pkt + 8, src_port);
    wr_be16(pkt + 10, dst_port_host);
    wr_be32(pkt + 12, src_ip);
    wr_be32(pkt + 16, dst_ip_host);
    if (len) memcpy(pkt + 20, buf, len);

    /* Snapshot target peers under lock, then transmit outside lock */
    MpPeer targets[MP_LDN_MAX_NODES];
    int n_targets = 0;
    AcquireSRWLockExclusive(&g_mp_lock);
    int bcast = (dst_ip_host == MP_LDN_BROADCAST || dst_ip_host == 0xffffffffu);
    for (int i = 0; i < MP_LDN_MAX_NODES; i++) {
        if (!g_peers[i].connected) continue;
        if (i == g_local_node_id) continue;
        if (bcast || g_peers[i].vip == dst_ip_host) {
            targets[n_targets++] = g_peers[i];
            if (!bcast) break;
        }
    }
    ReleaseSRWLockExclusive(&g_mp_lock);

    for (int i = 0; i < n_targets; i++) {
        mp_send_to_peer_raw(&targets[i], 0, MP_STEAM_CH_UDP, pkt, flen);
    }
    if (mp_log_on()) {
        static volatile LONG s_tx_cnt;
        LONG n = InterlockedIncrement(&s_tx_cnt);
        if (n <= 20 || (n % 100) == 0)
            MP_LOG("vudp TX #%ld: %08x:%u -> %08x:%u (%zu B, %d peer(s))\n", (long)n, src_ip, src_port, dst_ip_host, dst_port_host, len, n_targets);
    }
    if (pkt != stack_buf) free(pkt);
    return (int)len;
}

int mp_vudp_recvfrom(int sock_id, void *buf, size_t cap, int peek, int nonblock, int timeout_ms,
                     uint32_t *out_src_ip_host, uint16_t *out_src_port_host) {
    uint64_t deadline = (timeout_ms > 0) ? mp_now_ms() + (uint64_t)timeout_ms : 0;
    AcquireSRWLockExclusive(&g_vudp_lock);
    for (;;) {
        VudpSock *s = vudp_find_locked(sock_id);
        if (!s) { ReleaseSRWLockExclusive(&g_vudp_lock); return -1; }
        if (s->count > 0) {
            VudpPkt *p = &s->q[s->head];
            size_t copy = p->len < cap ? p->len : cap;
            if (copy && buf) memcpy(buf, p->data, copy);
            if (out_src_ip_host) *out_src_ip_host = p->src_ip;
            if (out_src_port_host) *out_src_port_host = p->src_port;
            if (!peek) {
                vudp_free_pkt(p);
                s->head = (s->head + 1) % MP_VUDP_Q;
                s->count--;
            }
            ReleaseSRWLockExclusive(&g_vudp_lock);
            return (int)copy;
        }
        if (nonblock) {
            ReleaseSRWLockExclusive(&g_vudp_lock);
            return 0; /* EAGAIN */
        }
        DWORD wait_ms = 20;
        if (deadline) {
            uint64_t now = mp_now_ms();
            if (now >= deadline) { ReleaseSRWLockExclusive(&g_vudp_lock); return 0; }
            uint64_t rem = deadline - now;
            if (rem < wait_ms) wait_ms = (DWORD)rem;
        }
        SleepConditionVariableSRW(&g_vudp_cv, &g_vudp_lock, wait_ms, 0);
    }
}

/* ================================================================== Host / Station LDN protocol handlers */
static void mp_broadcast_netinfo_locked(MpPeer *out_peers, int *out_n, uint8_t *out_pkt) {
    mp_write_hdr(out_pkt, MP_PKT_NETINFO);
    memcpy(out_pkt + MP_HDR_LEN, g_net_info, MP_LDN_INFO_SIZE);
    mp_pack_peer_dir(out_pkt + MP_HDR_LEN + MP_LDN_INFO_SIZE);
    int n = 0;
    for (int i = 1; i < MP_LDN_MAX_NODES; i++) {
        if (g_peers[i].connected) out_peers[n++] = g_peers[i];
    }
    *out_n = n;
}

static void mp_remove_node_locked(int idx) {
    if (idx <= 0 || idx >= MP_LDN_MAX_NODES || !g_peers[idx].connected) return;
    memset(&g_peers[idx], 0, sizeof g_peers[idx]);
    uint8_t *node = g_net_info + 0x68 + idx * 0x40;
    memset(node, 0, 0x40);
    node[0xa] = (uint8_t)idx;
    uint8_t cnt = 0;
    for (int i = 0; i < MP_LDN_MAX_NODES; i++) if (g_net_info[0x68 + i * 0x40 + 0xb]) cnt++;
    g_net_info[0x67] = cnt;
}

static void mp_handle_packet(const uint8_t *buf, size_t len, SteamId64 from_steam,
                             uint32_t from_lan_ip_be, uint16_t from_lan_port) {
    if (!mp_check_hdr(buf, len)) return;
    uint8_t type = buf[5];

    if (type == MP_PKT_UDP) {
        if (len < MP_HDR_LEN + 12) return;
        uint16_t src_port = rd_be16(buf + 8);
        uint16_t dst_port = rd_be16(buf + 10);
        uint32_t src_vip  = rd_be32(buf + 12);
        uint32_t dst_vip  = rd_be32(buf + 16);
        if (mp_log_on()) {
            static volatile LONG s_rx_cnt;
            LONG n = InterlockedIncrement(&s_rx_cnt);
            if (n <= 20 || (n % 100) == 0)
                MP_LOG("vudp RX #%ld: %08x:%u -> %08x:%u (%zu B)\n", (long)n, src_vip, src_port, dst_vip, dst_port, len - 20);
        }
        vudp_deliver_local(src_vip, src_port, dst_vip, dst_port, buf + 20, len - 20);
        return;
    }

    MpLdnNotifyFn notify = NULL;
    int do_notify = 0, notify_state = -1, notify_reason = 0;
    uint8_t notify_info[MP_LDN_INFO_SIZE], notify_cfg[MP_LDN_CONFIG_SIZE];

    MpPeer bcast_peers[MP_LDN_MAX_NODES];
    int bcast_n = 0;
    uint8_t bcast_pkt[MP_HDR_LEN + MP_LDN_INFO_SIZE + MP_PEER_DIR_LEN];

    uint8_t reply_pkt[MP_HDR_LEN + 8 + MP_LDN_INFO_SIZE + MP_LDN_CONFIG_SIZE + MP_PEER_DIR_LEN];
    size_t reply_len = 0;
    int send_reply = 0;

    AcquireSRWLockExclusive(&g_mp_lock);
    uint64_t now = mp_now_ms();

    /* Touch last_seen for sender */
    for (int i = 0; i < MP_LDN_MAX_NODES; i++) {
        if (!g_peers[i].connected) continue;
        if ((from_steam && g_peers[i].steam_id == from_steam) ||
            (from_lan_ip_be && g_peers[i].lan_ip_be == from_lan_ip_be && g_peers[i].lan_port == from_lan_port)) {
            g_peers[i].last_seen_ms = now;
        }
    }

    switch (type) {
    case MP_PKT_SCAN_REQ:
        if (g_role == 1 && from_lan_ip_be && from_lan_port) {
            mp_write_hdr(reply_pkt, MP_PKT_SCAN_RSP);
            wr_be16(reply_pkt + 8, g_lan_bound_port);
            wr_be16(reply_pkt + 10, 0);
            memcpy(reply_pkt + 12, g_net_info, MP_LDN_INFO_SIZE);
            reply_len = 12 + MP_LDN_INFO_SIZE;
            send_reply = 1;
        }
        break;

    case MP_PKT_SCAN_RSP:
        if (len >= 12 + MP_LDN_INFO_SIZE && from_lan_ip_be) {
            uint16_t host_port = rd_be16(buf + 8);
            if (!host_port) host_port = from_lan_port;
            int found = -1;
            for (int i = 0; i < g_disc_count; i++) {
                /* Deduplicate by NetworkId (bytes 0..0x20) so a host responding on both LAN broadcast
                 * and 127.0.0.1 loopback appears only once in the room list. */
                if (memcmp(g_disc[i].net_info, buf + 12, 0x20) == 0 ||
                    (g_disc[i].lan_ip_be == from_lan_ip_be && g_disc[i].lan_port == host_port)) {
                    found = i;
                    break;
                }
            }
            if (found < 0 && g_disc_count < MP_MAX_DISCOVERED) found = g_disc_count++;
            if (found >= 0) {
                memcpy(g_disc[found].net_info, buf + 12, MP_LDN_INFO_SIZE);
                g_disc[found].lobby_id = 0;
                g_disc[found].host_steam_id = 0;
                g_disc[found].lan_ip_be = from_lan_ip_be;
                g_disc[found].lan_port = host_port;
                WakeAllConditionVariable(&g_mp_cv);
            }
        }
        break;

    case MP_PKT_JOIN_REQ:
        if (g_role == 1 && len >= MP_HDR_LEN + 4 + MP_LDN_USER_SIZE + MP_LDN_SEC_SIZE) {
            uint16_t st_port = rd_be16(buf + 8);
            uint16_t comm_ver = rd_be16(buf + 10);
            const uint8_t *user_cfg = buf + 12;
            const uint8_t *sec_cfg = buf + 12 + MP_LDN_USER_SIZE;
            if (!st_port) st_port = from_lan_port;

            uint32_t res = 0;
            uint8_t assigned = 0;
            uint8_t max_nodes = g_net_info[0x66];
            if (max_nodes == 0 || max_nodes > MP_LDN_MAX_NODES) max_nodes = MP_LDN_MAX_NODES;

            /* Check accept policy and security passphrase */
            if (g_net_info[0x62] != 0) {
                res = 0x3ecbu; /* Rejected / accept policy */
            } else {
                uint16_t host_sec_mode = rd_le16(g_sec_cfg + 0);
                uint16_t host_pass_len = rd_le16(g_sec_cfg + 2);
                uint16_t req_pass_len = rd_le16(sec_cfg + 2);
                if (host_sec_mode != 0 && host_pass_len > 0 && host_pass_len <= 64) {
                    if (req_pass_len != host_pass_len || memcmp(g_sec_cfg + 4, sec_cfg + 4, host_pass_len) != 0) {
                        res = 0x3ecbu;
                    }
                }
            }

            /* Reuse existing slot if same peer reconnects, else pick lowest free slot 1..max_nodes-1 */
            if (res == 0) {
                int slot = -1;
                for (int i = 1; i < (int)max_nodes; i++) {
                    if (g_peers[i].connected &&
                        ((from_steam && g_peers[i].steam_id == from_steam) ||
                         (!from_steam && g_peers[i].lan_ip_be == from_lan_ip_be && g_peers[i].lan_port == st_port))) {
                        slot = i;
                        break;
                    }
                }
                if (slot < 0) {
                    for (int i = 1; i < (int)max_nodes; i++) {
                        if (!g_peers[i].connected) { slot = i; break; }
                    }
                }
                if (slot < 0) {
                    res = 0x3ecbu; /* room full */
                } else {
                    assigned = (uint8_t)slot;
                    g_peers[slot].connected = 1;
                    g_peers[slot].node_id = assigned;
                    g_peers[slot].vip = MP_LDN_NODE_IP(slot);
                    g_peers[slot].steam_id = from_steam;
                    g_peers[slot].lan_ip_be = from_lan_ip_be;
                    g_peers[slot].lan_port = st_port;
                    g_peers[slot].last_seen_ms = now;

                    uint8_t *node = g_net_info + 0x68 + slot * 0x40;
                    memset(node, 0, 0x40);
                    wr_le32(node + 0, g_peers[slot].vip);
                    node[4] = 0x02; node[5] = 0x00; node[6] = 0x0a; node[7] = 0x72; node[8] = 0x00; node[9] = (uint8_t)(slot + 1);
                    node[0xa] = assigned;
                    node[0xb] = 1; /* is_connected */
                    memcpy(node + 0xc, user_cfg, 0x20);
                    wr_le16(node + 0x2e, comm_ver ? comm_ver : rd_le16(g_net_cfg + 0x14));

                    uint8_t cnt = 0;
                    for (int i = 0; i < MP_LDN_MAX_NODES; i++) if (g_net_info[0x68 + i * 0x40 + 0xb]) cnt++;
                    g_net_info[0x67] = cnt;

                    mp_steam_publish_lobby_data_locked();
                    mp_broadcast_netinfo_locked(bcast_peers, &bcast_n, bcast_pkt);
                    do_notify = 1;
                    notify_state = MP_LDN_AP_CREATED;
                    memcpy(notify_info, g_net_info, MP_LDN_INFO_SIZE);
                    memcpy(notify_cfg, g_net_cfg, MP_LDN_CONFIG_SIZE);
                    notify = g_notify_cb;
                    MP_LOG("HOST accepted station slot=%d vip=%08x nodes=%u/%u\n", slot, g_peers[slot].vip, g_net_info[0x67], g_net_info[0x66]);
                }
            }

            mp_write_hdr(reply_pkt, MP_PKT_JOIN_ACK);
            wr_be32(reply_pkt + 8, res);
            reply_pkt[12] = assigned;
            reply_pkt[13] = reply_pkt[14] = reply_pkt[15] = 0;
            memcpy(reply_pkt + 16, g_net_info, MP_LDN_INFO_SIZE);
            memcpy(reply_pkt + 16 + MP_LDN_INFO_SIZE, g_net_cfg, MP_LDN_CONFIG_SIZE);
            mp_pack_peer_dir(reply_pkt + 16 + MP_LDN_INFO_SIZE + MP_LDN_CONFIG_SIZE);
            reply_len = 16 + MP_LDN_INFO_SIZE + MP_LDN_CONFIG_SIZE + MP_PEER_DIR_LEN;
            send_reply = 1;
        }
        break;

    case MP_PKT_JOIN_ACK:
        if (g_join_pending && len >= 16 + MP_LDN_INFO_SIZE + MP_LDN_CONFIG_SIZE + MP_PEER_DIR_LEN) {
            g_join_result = (int)rd_be32(buf + 8);
            g_join_assigned_id = buf[12];
            memcpy(g_join_out_info, buf + 16, MP_LDN_INFO_SIZE);
            memcpy(g_join_out_cfg, buf + 16 + MP_LDN_INFO_SIZE, MP_LDN_CONFIG_SIZE);
            if (g_join_result == 0) {
                memcpy(g_net_info, g_join_out_info, MP_LDN_INFO_SIZE);
                memcpy(g_net_cfg, g_join_out_cfg, MP_LDN_CONFIG_SIZE);
                mp_unpack_peer_dir(buf + 16 + MP_LDN_INFO_SIZE + MP_LDN_CONFIG_SIZE, from_lan_ip_be, from_lan_port);
                g_local_node_id = g_join_assigned_id;
                g_local_vip = MP_LDN_NODE_IP(g_join_assigned_id);
                g_role = 2;
            }
            g_join_done = 1;
            WakeAllConditionVariable(&g_mp_cv);
        }
        break;

    case MP_PKT_NETINFO:
        if (g_role == 2 && len >= MP_HDR_LEN + MP_LDN_INFO_SIZE + MP_PEER_DIR_LEN) {
            memcpy(g_net_info, buf + MP_HDR_LEN, MP_LDN_INFO_SIZE);
            mp_unpack_peer_dir(buf + MP_HDR_LEN + MP_LDN_INFO_SIZE, from_lan_ip_be, from_lan_port);
            do_notify = 1;
            notify_state = MP_LDN_ST_CONNECTED;
            memcpy(notify_info, g_net_info, MP_LDN_INFO_SIZE);
            memcpy(notify_cfg, g_net_cfg, MP_LDN_CONFIG_SIZE);
            notify = g_notify_cb;
        }
        break;

    case MP_PKT_LEAVE:
        if (len >= MP_HDR_LEN + 8) {
            int reason = (int)rd_be32(buf + 8);
            uint8_t nid = buf[12];
            if (g_role == 1 && nid >= 1 && nid < MP_LDN_MAX_NODES && g_peers[nid].connected) {
                mp_remove_node_locked(nid);
                mp_steam_publish_lobby_data_locked();
                mp_broadcast_netinfo_locked(bcast_peers, &bcast_n, bcast_pkt);
                do_notify = 1;
                notify_state = MP_LDN_AP_CREATED;
                memcpy(notify_info, g_net_info, MP_LDN_INFO_SIZE);
                memcpy(notify_cfg, g_net_cfg, MP_LDN_CONFIG_SIZE);
                notify = g_notify_cb;
            } else if (g_role == 2 && nid == 0) {
                g_role = 0;
                g_disc_reason = reason ? reason : MP_DISC_DESTROYED_BY_USER;
                memset(g_peers, 0, sizeof g_peers);
                do_notify = 1;
                notify_state = MP_LDN_ST_OPEN;
                notify_reason = g_disc_reason;
                memcpy(notify_info, g_net_info, MP_LDN_INFO_SIZE);
                memcpy(notify_cfg, g_net_cfg, MP_LDN_CONFIG_SIZE);
                notify = g_notify_cb;
            }
        }
        break;

    case MP_PKT_PING:
        if (len >= MP_HDR_LEN + 12) {
            mp_write_hdr(reply_pkt, MP_PKT_PONG);
            reply_pkt[8] = g_local_node_id;
            reply_pkt[9] = reply_pkt[10] = reply_pkt[11] = 0;
            memcpy(reply_pkt + 12, buf + 12, 8);
            reply_len = 20;
            send_reply = 1;
        }
        break;

    case MP_PKT_PONG:
        /* last_seen_ms already refreshed above */
        break;
    }

    ReleaseSRWLockExclusive(&g_mp_lock);

    if (send_reply && reply_len) {
        if (from_steam) mp_send_to_steam_id(from_steam, 1, MP_STEAM_CH_CTL, reply_pkt, reply_len);
        else if (from_lan_ip_be && from_lan_port) mp_send_to_lan_ep(from_lan_ip_be, from_lan_port, reply_pkt, reply_len);
    }
    for (int i = 0; i < bcast_n; i++) {
        mp_send_to_peer_raw(&bcast_peers[i], 1, MP_STEAM_CH_CTL, bcast_pkt, sizeof bcast_pkt);
    }
    if (do_notify && notify) notify(notify_state, notify_reason, notify_info, notify_cfg);
}

/* ================================================================== Steam callback & message pump */
static void mp_steam_handle_callback(int32_t cb_id, const uint8_t *data, int32_t sz) {
    switch (cb_id) {
    case STEAM_CB_LOBBY_CREATED:
        if (sz >= (int32_t)sizeof(SteamLobbyCreated)) {
            const SteamLobbyCreated *e = (const SteamLobbyCreated *)data;
            AcquireSRWLockExclusive(&g_mp_lock);
            g_steam_create_res = e->m_eResult;
            if (e->m_eResult == STEAM_RESULT_OK) g_steam_lobby_id = e->m_ulSteamIDLobby;
            g_steam_create_done = 1;
            WakeAllConditionVariable(&g_mp_cv);
            ReleaseSRWLockExclusive(&g_mp_lock);
        }
        break;

    case STEAM_CB_LOBBY_ENTER:
        if (sz >= (int32_t)sizeof(SteamLobbyEnter)) {
            const SteamLobbyEnter *e = (const SteamLobbyEnter *)data;
            AcquireSRWLockExclusive(&g_mp_lock);
            g_steam_join_resp = e->m_EChatRoomEnterResponse;
            if (e->m_EChatRoomEnterResponse == STEAM_CHAT_ENTER_SUCCESS) g_steam_lobby_id = e->m_ulSteamIDLobby;
            g_steam_join_done = 1;
            WakeAllConditionVariable(&g_mp_cv);
            ReleaseSRWLockExclusive(&g_mp_lock);
            if (e->m_EChatRoomEnterResponse == STEAM_CHAT_ENTER_SUCCESS) {
                mp_steam_update_rich_presence(e->m_ulSteamIDLobby);
            }
        }
        break;

    case STEAM_CB_LOBBY_DATA_UPDATE:
        if (sz >= (int32_t)sizeof(SteamLobbyDataUpdate)) {
            const SteamLobbyDataUpdate *e = (const SteamLobbyDataUpdate *)data;
            AcquireSRWLockExclusive(&g_mp_lock);
            if (e->m_ulSteamIDLobby == g_steam_data_want_lobby) {
                g_steam_data_done = 1;
                WakeAllConditionVariable(&g_mp_cv);
            }
            ReleaseSRWLockExclusive(&g_mp_lock);
        }
        break;

    case STEAM_CB_LOBBY_MATCH_LIST:
        if (sz >= (int32_t)sizeof(SteamLobbyMatchList)) {
            const SteamLobbyMatchList *e = (const SteamLobbyMatchList *)data;
            ISteamMatchmaking *mm = g_steam.GetMatchmaking();
            uint32_t n = e->m_nLobbiesMatching;
            if (n > MP_MAX_DISCOVERED) n = MP_MAX_DISCOVERED;
            AcquireSRWLockExclusive(&g_mp_lock);
            g_steam_list_count = 0;
            for (uint32_t i = 0; i < n && mm; i++) {
                SteamId64 lid = g_steam.MM_GetLobbyByIndex(mm, (int)i);
                if (lid) g_steam_list_ids[g_steam_list_count++] = lid;
            }
            g_steam_list_done = 1;
            WakeAllConditionVariable(&g_mp_cv);
            ReleaseSRWLockExclusive(&g_mp_lock);
        }
        break;

    case STEAM_CB_GAME_LOBBY_JOIN_REQUESTED:
        if (sz >= (int32_t)sizeof(SteamGameLobbyJoinRequested)) {
            const SteamGameLobbyJoinRequested *e = (const SteamGameLobbyJoinRequested *)data;
            AcquireSRWLockExclusive(&g_mp_lock);
            g_steam_pending_invite_lobby = e->m_steamIDLobby;
            ReleaseSRWLockExclusive(&g_mp_lock);
            ISteamMatchmaking *mm = g_steam.GetMatchmaking();
            if (mm && g_steam.MM_RequestLobbyData) g_steam.MM_RequestLobbyData(mm, e->m_steamIDLobby);
            printf("mp_net: Steam invite/join received for lobby %llu (open Tag Climax -> Local Play -> Search for Room)\n",
                   (unsigned long long)e->m_steamIDLobby);
        }
        break;

    case STEAM_CB_LOBBY_CHAT_UPDATE:
        if (sz >= (int32_t)sizeof(SteamLobbyChatUpdate)) {
            const SteamLobbyChatUpdate *e = (const SteamLobbyChatUpdate *)data;
            uint32_t left_mask = STEAM_MEMBER_LEFT | STEAM_MEMBER_DISCONNECTED | STEAM_MEMBER_KICKED | STEAM_MEMBER_BANNED;
            if (e->m_rgfChatMemberStateChange & left_mask) {
                MpPeer bcast_peers[MP_LDN_MAX_NODES];
                int bcast_n = 0;
                uint8_t bcast_pkt[MP_HDR_LEN + MP_LDN_INFO_SIZE + MP_PEER_DIR_LEN];
                MpLdnNotifyFn notify = NULL;
                int do_notify = 0, nstate = -1, nreason = 0;
                uint8_t ninfo[MP_LDN_INFO_SIZE], ncfg[MP_LDN_CONFIG_SIZE];

                AcquireSRWLockExclusive(&g_mp_lock);
                if (e->m_ulSteamIDLobby == g_steam_lobby_id) {
                    if (g_role == 1) {
                        for (int i = 1; i < MP_LDN_MAX_NODES; i++) {
                            if (g_peers[i].connected && g_peers[i].steam_id == e->m_ulSteamIDUserChanged) {
                                mp_remove_node_locked(i);
                                mp_steam_publish_lobby_data_locked();
                                mp_broadcast_netinfo_locked(bcast_peers, &bcast_n, bcast_pkt);
                                do_notify = 1; nstate = MP_LDN_AP_CREATED;
                                memcpy(ninfo, g_net_info, MP_LDN_INFO_SIZE);
                                memcpy(ncfg, g_net_cfg, MP_LDN_CONFIG_SIZE);
                                notify = g_notify_cb;
                                break;
                            }
                        }
                    } else if (g_role == 2 && g_peers[0].connected && g_peers[0].steam_id == e->m_ulSteamIDUserChanged) {
                        g_role = 0;
                        g_disc_reason = MP_DISC_SIGNAL_LOST;
                        memset(g_peers, 0, sizeof g_peers);
                        do_notify = 1; nstate = MP_LDN_ST_OPEN; nreason = g_disc_reason;
                        memcpy(ninfo, g_net_info, MP_LDN_INFO_SIZE);
                        memcpy(ncfg, g_net_cfg, MP_LDN_CONFIG_SIZE);
                        notify = g_notify_cb;
                    }
                }
                ReleaseSRWLockExclusive(&g_mp_lock);
                for (int i = 0; i < bcast_n; i++) mp_send_to_peer_raw(&bcast_peers[i], 1, MP_STEAM_CH_CTL, bcast_pkt, sizeof bcast_pkt);
                if (do_notify && notify) notify(nstate, nreason, ninfo, ncfg);
            }
        }
        break;

    case STEAM_CB_NETMSG_SESSION_REQUEST:
        if (sz >= (int32_t)sizeof(SteamNetMsgSessionRequest)) {
            const SteamNetMsgSessionRequest *e = (const SteamNetMsgSessionRequest *)data;
            /* Accept sessions from any peer in our active lobby (or while hosting/connecting) */
            ISteamNetworkingMessages *nm = g_steam.GetNetMessages();
            if (nm && g_steam_lobby_id) {
                g_steam.NetMsg_AcceptSessionWithUser(nm, &e->m_identityRemote);
            }
        }
        break;
    }
}

static void mp_pump_steam(void) {
    if (!g_steam.initialized) return;
    HSteamPipe pipe = g_steam.GetHSteamPipe();
    if (!pipe) return;
    g_steam.ManualDispatch_RunFrame(pipe);

    SteamCallbackMsg msg;
    while (g_steam.ManualDispatch_GetNextCallback(pipe, &msg)) {
        if (msg.m_iCallback == STEAM_CB_API_CALL_COMPLETED && msg.m_pubParam &&
            msg.m_cubParam >= (int32_t)sizeof(SteamApiCallCompleted)) {
            const SteamApiCallCompleted *ac = (const SteamApiCallCompleted *)msg.m_pubParam;
            uint8_t rbuf[512];
            if (ac->m_cubParam <= sizeof rbuf) {
                bool failed = false;
                if (g_steam.ManualDispatch_GetAPICallResult(pipe, ac->m_hAsyncCall, rbuf, (int)ac->m_cubParam, ac->m_iCallback, &failed) && !failed) {
                    mp_steam_handle_callback(ac->m_iCallback, rbuf, (int32_t)ac->m_cubParam);
                } else {
                    /* Unblock any waiter on call failure */
                    AcquireSRWLockExclusive(&g_mp_lock);
                    if (ac->m_hAsyncCall == g_steam_create_call) { g_steam_create_res = 2; g_steam_create_done = 1; }
                    if (ac->m_hAsyncCall == g_steam_join_call) { g_steam_join_resp = 0; g_steam_join_done = 1; }
                    if (ac->m_hAsyncCall == g_steam_list_call) { g_steam_list_count = 0; g_steam_list_done = 1; }
                    WakeAllConditionVariable(&g_mp_cv);
                    ReleaseSRWLockExclusive(&g_mp_lock);
                }
            }
        } else if (msg.m_pubParam) {
            mp_steam_handle_callback(msg.m_iCallback, msg.m_pubParam, msg.m_cubParam);
        }
        g_steam.ManualDispatch_FreeLastCallback(pipe);
    }

    ISteamNetworkingMessages *nm = g_steam.GetNetMessages();
    if (!nm) return;
    for (int ch = 0; ch < 2; ch++) {
        SteamNetMessage *msgs[32];
        int n = g_steam.NetMsg_ReceiveMessagesOnChannel(nm, ch, msgs, 32);
        for (int i = 0; i < n; i++) {
            SteamNetMessage *m = msgs[i];
            if (m && m->m_pData && m->m_cbSize > 0) {
                SteamId64 sid = (m->m_identityPeer.m_eType == STEAM_IDENTITY_STEAMID) ? m->m_identityPeer.u.m_steamID64 : 0;
                mp_handle_packet((const uint8_t *)m->m_pData, (size_t)m->m_cbSize, sid, 0, 0);
            }
            if (m && m->m_pfnRelease) m->m_pfnRelease(m);
        }
    }
}

static void mp_pump_lan(void) {
    if (g_lan_sock == INVALID_SOCKET) return;
    uint8_t buf[4096];
    for (int iter = 0; iter < 64; iter++) {
        struct sockaddr_in from;
        mp_socklen_t flen = sizeof from;
        int n = recvfrom(g_lan_sock, (char *)buf, (int)sizeof buf, 0, (struct sockaddr *)&from, &flen);
        if (n <= 0) break;
        mp_handle_packet(buf, (size_t)n, 0, from.sin_addr.s_addr, ntohs(from.sin_port));
    }
}

static void mp_keepalive_tick(uint64_t now) {
    static uint64_t last_ping;
    if (now - last_ping < 2000) return;
    last_ping = now;

    MpPeer to_ping[MP_LDN_MAX_NODES];
    int n_ping = 0;
    MpPeer bcast_peers[MP_LDN_MAX_NODES];
    int bcast_n = 0;
    uint8_t bcast_pkt[MP_HDR_LEN + MP_LDN_INFO_SIZE + MP_PEER_DIR_LEN];
    MpLdnNotifyFn notify = NULL;
    int do_notify = 0, nstate = -1, nreason = 0;
    uint8_t ninfo[MP_LDN_INFO_SIZE], ncfg[MP_LDN_CONFIG_SIZE];
    uint8_t ping_pkt[20];

    AcquireSRWLockExclusive(&g_mp_lock);
    mp_write_hdr(ping_pkt, MP_PKT_PING);
    ping_pkt[8] = g_local_node_id;
    ping_pkt[9] = ping_pkt[10] = ping_pkt[11] = 0;
    wr_be64(ping_pkt + 12, now);

    if (g_role == 1) {
        int removed = 0;
        for (int i = 1; i < MP_LDN_MAX_NODES; i++) {
            if (!g_peers[i].connected) continue;
            if (g_peers[i].last_seen_ms && now - g_peers[i].last_seen_ms > 30000) {
                mp_remove_node_locked(i);
                removed = 1;
            } else {
                to_ping[n_ping++] = g_peers[i];
            }
        }
        if (removed) {
            mp_steam_publish_lobby_data_locked();
            mp_broadcast_netinfo_locked(bcast_peers, &bcast_n, bcast_pkt);
            do_notify = 1; nstate = MP_LDN_AP_CREATED;
            memcpy(ninfo, g_net_info, MP_LDN_INFO_SIZE);
            memcpy(ncfg, g_net_cfg, MP_LDN_CONFIG_SIZE);
            notify = g_notify_cb;
        }
    } else if (g_role == 2) {
        if (g_peers[0].connected) {
            if (g_peers[0].last_seen_ms && now - g_peers[0].last_seen_ms > 30000) {
                g_role = 0;
                g_disc_reason = MP_DISC_SIGNAL_LOST;
                memset(g_peers, 0, sizeof g_peers);
                do_notify = 1; nstate = MP_LDN_ST_OPEN; nreason = g_disc_reason;
                memcpy(ninfo, g_net_info, MP_LDN_INFO_SIZE);
                memcpy(ncfg, g_net_cfg, MP_LDN_CONFIG_SIZE);
                notify = g_notify_cb;
            } else {
                to_ping[n_ping++] = g_peers[0];
            }
        }
    }
    ReleaseSRWLockExclusive(&g_mp_lock);

    for (int i = 0; i < n_ping; i++) mp_send_to_peer_raw(&to_ping[i], 0, MP_STEAM_CH_CTL, ping_pkt, sizeof ping_pkt);
    for (int i = 0; i < bcast_n; i++) mp_send_to_peer_raw(&bcast_peers[i], 1, MP_STEAM_CH_CTL, bcast_pkt, sizeof bcast_pkt);
    if (do_notify && notify) notify(nstate, nreason, ninfo, ncfg);
}

static DWORD WINAPI mp_pump_proc(LPVOID arg) {
    (void)arg;
    while (InterlockedCompareExchange(&g_pump_run, 1, 1) == 1) {
        if (g_active_mode == MP_MODE_STEAM) mp_pump_steam();
        else if (g_active_mode == MP_MODE_LAN) mp_pump_lan();
        mp_keepalive_tick(mp_now_ms());
        Sleep(5);
    }
    return 0;
}

static void mp_pump_start(void) {
    if (g_pump_thread) return;
    InterlockedExchange(&g_pump_run, 1);
    g_pump_thread = CreateThread(NULL, 0, mp_pump_proc, NULL, 0, NULL);
}

static void mp_pump_stop(void) {
    if (!g_pump_thread) return;
    InterlockedExchange(&g_pump_run, 0);
    WaitForSingleObject(g_pump_thread, 2000);
    CloseHandle(g_pump_thread);
    g_pump_thread = NULL;
}

/* ================================================================== LAN socket setup */
static int mp_lan_open(void) {
    if (g_lan_sock != INVALID_SOCKET) return 1;
    mp_wsa_ensure();
    SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == INVALID_SOCKET) return 0;

    int on = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char *)&on, sizeof on);
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);

    uint16_t base = g_lan_test_pinned ? g_lan_test_port : g_cfg_lan_port;
    int tries = g_lan_test_pinned ? 1 : 8;
    int bound = 0;
    for (int i = 0; i < tries; i++) {
        struct sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        a.sin_port = htons((uint16_t)(base + i));
        if (bind(s, (struct sockaddr *)&a, sizeof a) == 0) {
            mp_socklen_t alen = sizeof a;
            if (getsockname(s, (struct sockaddr *)&a, &alen) == 0) g_lan_bound_port = ntohs(a.sin_port);
            else g_lan_bound_port = (uint16_t)(base + i);
            bound = 1;
            break;
        }
    }
    if (!bound) {
        struct sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        a.sin_port = 0;
        if (bind(s, (struct sockaddr *)&a, sizeof a) == 0) {
            mp_socklen_t alen = sizeof a;
            if (getsockname(s, (struct sockaddr *)&a, &alen) == 0) g_lan_bound_port = ntohs(a.sin_port);
            bound = 1;
        }
    }
    if (!bound) { closesocket(s); return 0; }
    g_lan_sock = s;
    printf("mp_net: LAN transport ready on UDP port %u\n", (unsigned)g_lan_bound_port);
    return 1;
}

static void mp_lan_close(void) {
    if (g_lan_sock != INVALID_SOCKET) {
        closesocket(g_lan_sock);
        g_lan_sock = INVALID_SOCKET;
        g_lan_bound_port = 0;
    }
}

/* ================================================================== Public lifecycle & configuration */
void mp_boot_args(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "+connect_lobby") && i + 1 < argc) {
            uint64_t lid = 0;
            if (mp_lobby_code_decode(argv[i + 1], &lid)) {
                g_steam_pending_invite_lobby = lid;
                printf("mp_net: launch argument +connect_lobby %llu queued\n", (unsigned long long)lid);
            }
            i++;
        }
    }
}

static void mp_read_config(void) {
#ifndef MP_NET_STANDALONE
    const GfxOptions *o = gfx_options();
    g_cfg_mode = o->multiplayer;
    g_cfg_privacy = o->steam_lobby_privacy;
    g_cfg_appid = o->steam_appid ? (uint32_t)o->steam_appid : MP_DEFAULT_STEAM_APPID;
    g_cfg_lan_port = o->lan_port ? (uint16_t)o->lan_port : MP_DEFAULT_LAN_PORT;
    if (o->lan_host[0]) snprintf(g_cfg_lan_host, sizeof g_cfg_lan_host, "%s", o->lan_host);
    else g_cfg_lan_host[0] = '\0';
#endif
    const char *e = getenv("MR_MULTIPLAYER");
    if (e && e[0]) {
        if (!_stricmp(e, "off") || !strcmp(e, "0")) g_cfg_mode = MP_MODE_OFF;
        else if (!_stricmp(e, "steam")) g_cfg_mode = MP_MODE_STEAM;
        else if (!_stricmp(e, "lan")) g_cfg_mode = MP_MODE_LAN;
    }
    const char *ae = getenv("MR_STEAM_APPID");
    if (ae && atoi(ae) > 0) g_cfg_appid = (uint32_t)atoi(ae);
    const char *pe = getenv("MR_LAN_PORT");
    if (pe && atoi(pe) > 0 && atoi(pe) <= 65535) g_cfg_lan_port = (uint16_t)atoi(pe);
    const char *he = getenv("MR_LAN_HOST");
    if (he && he[0]) snprintf(g_cfg_lan_host, sizeof g_cfg_lan_host, "%s", he);
    const char *je = getenv("MR_JOIN_LOBBY");
    if (je && je[0] && !g_steam_pending_invite_lobby) {
        uint64_t lid = 0;
        if (mp_lobby_code_decode(je, &lid)) g_steam_pending_invite_lobby = lid;
    }
}

void mp_test_configure_lan(uint16_t listen_port, const char *direct_peer_host, uint16_t direct_peer_port) {
    g_lan_test_pinned = 1;
    g_lan_test_port = listen_port;
    g_cfg_mode = MP_MODE_LAN;
    g_cfg_lan_port = listen_port;
    if (direct_peer_host && direct_peer_host[0]) {
        snprintf(g_lan_test_peer_host, sizeof g_lan_test_peer_host, "%s", direct_peer_host);
        g_lan_test_peer_port = direct_peer_port;
    } else {
        g_lan_test_peer_host[0] = '\0';
        g_lan_test_peer_port = 0;
    }
}

static void mp_apply_options_locked(void) {
    mp_read_config();
    int want = g_cfg_mode;

    if (want == MP_MODE_STEAM) {
        mp_lan_close();
        if (steam_load_and_init(g_cfg_appid)) {
            g_active_mode = MP_MODE_STEAM;
            mp_pump_start();
            if (g_steam_lobby_id && g_role == 1 && g_steam.MM_SetLobbyType) {
                ISteamMatchmaking *mm = g_steam.GetMatchmaking();
                if (mm) g_steam.MM_SetLobbyType(mm, g_steam_lobby_id, mp_steam_lobby_type());
            }
        } else {
            static int logged_once;
            if (!logged_once) {
                logged_once = 1;
                printf("mp_net: Steam multiplayer unavailable (%s); falling back to offline solo LDN. "
                       "Place libsteam_api.so / steam_api64.dll beside the executable (or set multiplayer = lan).\n",
                       g_steam.last_error);
            }
            g_active_mode = MP_MODE_OFF;
        }
    } else if (want == MP_MODE_LAN) {
        if (mp_lan_open()) {
            g_active_mode = MP_MODE_LAN;
            mp_pump_start();
        } else {
            g_active_mode = MP_MODE_OFF;
        }
    } else {
        mp_pump_stop();
        mp_lan_close();
        g_active_mode = MP_MODE_OFF;
    }
}

void mp_apply_options(void) {
    AcquireSRWLockExclusive(&g_mp_init_lock);
    if (g_mp_inited) {
        mp_apply_options_locked();
    } else {
        AcquireSRWLockExclusive(&g_mp_lock);
        mp_read_config();
        ReleaseSRWLockExclusive(&g_mp_lock);
    }
    ReleaseSRWLockExclusive(&g_mp_init_lock);
}

void mp_boot_init(void) {
    AcquireSRWLockExclusive(&g_mp_init_lock);
    if (g_mp_inited) { ReleaseSRWLockExclusive(&g_mp_init_lock); return; }
    AcquireSRWLockExclusive(&g_mp_lock);
    mp_read_config();
    int have_invite = g_steam_pending_invite_lobby != 0;
    int want = g_cfg_mode;
    ReleaseSRWLockExclusive(&g_mp_lock);
    if (have_invite) {
        mp_apply_options_locked();
        g_mp_inited = 1;
    } else if (want == MP_MODE_STEAM) {
        printf("mp_net: Steam multiplayer armed (deferred until Tag Climax)\n");
    }
    ReleaseSRWLockExclusive(&g_mp_init_lock);
}

void mp_init(void) {
    AcquireSRWLockExclusive(&g_mp_init_lock);
    if (g_mp_inited) { ReleaseSRWLockExclusive(&g_mp_init_lock); return; }
    mp_apply_options_locked();
    g_mp_inited = 1;
    ReleaseSRWLockExclusive(&g_mp_init_lock);
}

void mp_shutdown(void) {
    AcquireSRWLockExclusive(&g_mp_init_lock);
    if (!g_mp_inited) { ReleaseSRWLockExclusive(&g_mp_init_lock); return; }
    mp_host_stop(MP_DISC_DESTROYED_BY_USER);
    mp_disconnect();
    mp_pump_stop();
    mp_lan_close();
    if (g_steam.initialized && g_steam.Shutdown) {
        mp_steam_update_rich_presence(0);
        g_steam.Shutdown();
        g_steam.initialized = 0;
    }
    g_active_mode = MP_MODE_OFF;
    g_mp_inited = 0;
    ReleaseSRWLockExclusive(&g_mp_init_lock);
}

int mp_is_active(void) { return g_active_mode != MP_MODE_OFF; }
int mp_active_mode(void) { return g_active_mode; }
int mp_steam_ready(void) { return g_steam.initialized != 0; }
int mp_steam_persona_name(char *buf, size_t cap) {
    if (!buf || !cap) return 0;
    buf[0] = '\0';
    AcquireSRWLockExclusive(&g_mp_lock);
    int ok = (g_steam.initialized && g_steam_has_persona && g_steam_my_name[0] != '\0');
    if (ok) snprintf(buf, cap, "%s", g_steam_my_name);
    ReleaseSRWLockExclusive(&g_mp_lock);
    return ok;
}
void mp_set_ldn_notify(MpLdnNotifyFn fn) { AcquireSRWLockExclusive(&g_mp_lock); g_notify_cb = fn; ReleaseSRWLockExclusive(&g_mp_lock); }

uint32_t mp_local_ip(void) { return g_active_mode == MP_MODE_OFF ? 0x7f000001u : g_local_vip; }
uint32_t mp_local_mask(void) { return g_active_mode == MP_MODE_OFF ? 0xff000000u : MP_LDN_SUBNET_MASK; }
int mp_is_virtual_ip(uint32_t host_ip) {
    return ((host_ip & MP_LDN_SUBNET_MASK) == MP_LDN_SUBNET_BASE) || host_ip == 0xffffffffu;
}

/* ================================================================== LDN Host & Station operations */
int mp_host_start(uint8_t *net_info, const uint8_t *net_cfg, const uint8_t *sec_cfg, const uint8_t *user_cfg) {
    (void)user_cfg;
    if (!g_mp_inited) mp_init();
    if (g_active_mode == MP_MODE_OFF) return 0;

    AcquireSRWLockExclusive(&g_mp_lock);
    memset(g_peers, 0, sizeof g_peers);
    g_role = 1;
    g_local_node_id = 0;
    g_local_vip = MP_LDN_HOST_IP;
    g_disc_reason = MP_DISC_NONE;

    /* Stamp host node 0 IP & MAC into NetworkInfo */
    uint8_t *node0 = net_info + 0x68;
    wr_le32(node0 + 0, MP_LDN_HOST_IP);
    node0[4] = 0x02; node0[5] = 0x00; node0[6] = 0x0a; node0[7] = 0x72; node0[8] = 0x00; node0[9] = 0x01;
    memcpy(net_info + 0x20, node0 + 4, 6); /* BSSID matches host MAC */

    memcpy(g_net_info, net_info, MP_LDN_INFO_SIZE);
    memcpy(g_net_cfg, net_cfg, MP_LDN_CONFIG_SIZE);
    if (sec_cfg) memcpy(g_sec_cfg, sec_cfg, MP_LDN_SEC_SIZE);
    else memset(g_sec_cfg, 0, sizeof g_sec_cfg);

    g_peers[0].connected = 1;
    g_peers[0].node_id = 0;
    g_peers[0].vip = MP_LDN_HOST_IP;
    g_peers[0].steam_id = g_steam_my_id;
    g_peers[0].lan_ip_be = 0;
    g_peers[0].lan_port = g_lan_bound_port;
    g_peers[0].last_seen_ms = mp_now_ms();
    ReleaseSRWLockExclusive(&g_mp_lock);

    if (g_active_mode == MP_MODE_STEAM && g_steam.initialized) {
        ISteamMatchmaking *mm = g_steam.GetMatchmaking();
        if (mm) {
            if (g_steam_lobby_id) {
                g_steam.MM_LeaveLobby(mm, g_steam_lobby_id);
                g_steam_lobby_id = 0;
            }
            int max_m = g_net_info[0x66] ? g_net_info[0x66] : 4;
            if (max_m < 2) max_m = 2;
            if (max_m > MP_LDN_MAX_NODES) max_m = MP_LDN_MAX_NODES;

            AcquireSRWLockExclusive(&g_mp_lock);
            g_steam_create_done = 0;
            g_steam_create_res = 0;
            g_steam_create_call = g_steam.MM_CreateLobby(mm, mp_steam_lobby_type(), max_m);
            uint64_t deadline = mp_now_ms() + 6000;
            while (!g_steam_create_done && mp_now_ms() < deadline) {
                SleepConditionVariableSRW(&g_mp_cv, &g_mp_lock, 50, 0);
            }
            int ok = g_steam_create_done && g_steam_create_res == STEAM_RESULT_OK && g_steam_lobby_id != 0;
            if (ok) mp_steam_publish_lobby_data_locked();
            SteamId64 lid = g_steam_lobby_id;
            ReleaseSRWLockExclusive(&g_mp_lock);

            if (ok) {
                mp_steam_update_rich_presence(lid);
                char code[32];
                mp_lobby_code_encode(lid, code, sizeof code);
                printf("mp_net: hosting Steam lobby %llu (code %s, max %d consoles)\n",
                       (unsigned long long)lid, code, max_m);
            } else {
                printf("mp_net: Steam CreateLobby timed out or failed (res=%d); room remains local\n", (int)g_steam_create_res);
            }
        }
    }
    return 1;
}

void mp_host_update(const uint8_t *net_info) {
    if (g_active_mode == MP_MODE_OFF) return;
    MpPeer bcast_peers[MP_LDN_MAX_NODES];
    int bcast_n = 0;
    uint8_t bcast_pkt[MP_HDR_LEN + MP_LDN_INFO_SIZE + MP_PEER_DIR_LEN];

    AcquireSRWLockExclusive(&g_mp_lock);
    if (g_role != 1) { ReleaseSRWLockExclusive(&g_mp_lock); return; }
    /* Preserve connected remote node entries while updating AdvertiseData & accept policy */
    g_net_info[0x62] = net_info[0x62];
    memcpy(g_net_info + 0x26a, net_info + 0x26a, 2 + MP_LDN_ADV_MAX);
    mp_steam_publish_lobby_data_locked();
    mp_broadcast_netinfo_locked(bcast_peers, &bcast_n, bcast_pkt);
    ReleaseSRWLockExclusive(&g_mp_lock);

    for (int i = 0; i < bcast_n; i++) {
        mp_send_to_peer_raw(&bcast_peers[i], 1, MP_STEAM_CH_CTL, bcast_pkt, sizeof bcast_pkt);
    }
}

int mp_host_reject(uint32_t node_ip_host) {
    if (g_active_mode == MP_MODE_OFF) return 0;
    MpPeer kicked;
    int found = 0;
    MpPeer bcast_peers[MP_LDN_MAX_NODES];
    int bcast_n = 0;
    uint8_t bcast_pkt[MP_HDR_LEN + MP_LDN_INFO_SIZE + MP_PEER_DIR_LEN];
    uint8_t leave_pkt[16];

    AcquireSRWLockExclusive(&g_mp_lock);
    if (g_role == 1) {
        for (int i = 1; i < MP_LDN_MAX_NODES; i++) {
            if (g_peers[i].connected && g_peers[i].vip == node_ip_host) {
                kicked = g_peers[i];
                found = 1;
                mp_remove_node_locked(i);
                mp_steam_publish_lobby_data_locked();
                mp_broadcast_netinfo_locked(bcast_peers, &bcast_n, bcast_pkt);
                break;
            }
        }
    }
    ReleaseSRWLockExclusive(&g_mp_lock);

    if (found) {
        mp_write_hdr(leave_pkt, MP_PKT_LEAVE);
        wr_be32(leave_pkt + 8, MP_DISC_REJECTED);
        leave_pkt[12] = 0; /* from host */
        leave_pkt[13] = leave_pkt[14] = leave_pkt[15] = 0;
        mp_send_to_peer_raw(&kicked, 1, MP_STEAM_CH_CTL, leave_pkt, sizeof leave_pkt);
        for (int i = 0; i < bcast_n; i++) mp_send_to_peer_raw(&bcast_peers[i], 1, MP_STEAM_CH_CTL, bcast_pkt, sizeof bcast_pkt);
    }
    return found;
}

void mp_host_stop(int reason) {
    MpPeer peers[MP_LDN_MAX_NODES];
    int n = 0;
    SteamId64 lid = 0;

    AcquireSRWLockExclusive(&g_mp_lock);
    if (g_role == 1) {
        for (int i = 1; i < MP_LDN_MAX_NODES; i++) if (g_peers[i].connected) peers[n++] = g_peers[i];
        g_role = 0;
        memset(g_peers, 0, sizeof g_peers);
        lid = g_steam_lobby_id;
        g_steam_lobby_id = 0;
    }
    ReleaseSRWLockExclusive(&g_mp_lock);

    if (n > 0) {
        uint8_t leave_pkt[16];
        mp_write_hdr(leave_pkt, MP_PKT_LEAVE);
        wr_be32(leave_pkt + 8, (uint32_t)(reason ? reason : MP_DISC_DESTROYED_BY_USER));
        leave_pkt[12] = 0; leave_pkt[13] = leave_pkt[14] = leave_pkt[15] = 0;
        for (int i = 0; i < n; i++) mp_send_to_peer_raw(&peers[i], 1, MP_STEAM_CH_CTL, leave_pkt, sizeof leave_pkt);
    }
    if (lid && g_steam.initialized) {
        ISteamMatchmaking *mm = g_steam.GetMatchmaking();
        if (mm) g_steam.MM_LeaveLobby(mm, lid);
        mp_steam_update_rich_presence(0);
    }
}

static int mp_steam_read_lobby_entry(ISteamMatchmaking *mm, SteamId64 lid, MpDiscovered *out) {
    const char *game = g_steam.MM_GetLobbyData(mm, lid, MP_STEAM_GAME_KEY);
    if (!game || strcmp(game, MP_STEAM_GAME_VAL) != 0) return 0;
    const char *b64 = g_steam.MM_GetLobbyData(mm, lid, MP_STEAM_INFO_KEY);
    if (!b64 || !b64[0]) return 0;
    uint8_t raw[MP_LDN_INFO_SIZE + 16];
    size_t rlen = 0;
    if (!mp_b64_decode(b64, raw, sizeof raw, &rlen)) return 0;
    if (!mp_unpack_netinfo_compact(raw, rlen, out->net_info)) return 0;
    out->lobby_id = lid;
    const char *hs = g_steam.MM_GetLobbyData(mm, lid, MP_STEAM_HOST_KEY);
    out->host_steam_id = (hs && hs[0]) ? strtoull(hs, NULL, 10) : (g_steam.MM_GetLobbyOwner ? g_steam.MM_GetLobbyOwner(mm, lid) : 0);
    out->lan_ip_be = 0;
    out->lan_port = 0;
    return out->host_steam_id != 0;
}

int mp_scan(uint8_t *out_infos, int max_count, const uint8_t *scan_filter, int is_private) {
    if (!g_mp_inited) mp_init();
    if (g_active_mode == MP_MODE_OFF || !out_infos || max_count <= 0) return 0;

    AcquireSRWLockExclusive(&g_mp_lock);
    g_disc_count = 0;
    ReleaseSRWLockExclusive(&g_mp_lock);

    if (g_active_mode == MP_MODE_STEAM && g_steam.initialized) {
        ISteamMatchmaking *mm = g_steam.GetMatchmaking();
        if (!mm) return 0;

        /* 1. If user accepted a Steam invite or entered a lobby code, include it first */
        SteamId64 pinned = g_steam_pending_invite_lobby;
        if (pinned && g_steam.MM_RequestLobbyData) {
            const char *have = g_steam.MM_GetLobbyData(mm, pinned, MP_STEAM_INFO_KEY);
            if (!have || !have[0]) {
                AcquireSRWLockExclusive(&g_mp_lock);
                g_steam_data_want_lobby = pinned;
                g_steam_data_done = 0;
                ReleaseSRWLockExclusive(&g_mp_lock);
                g_steam.MM_RequestLobbyData(mm, pinned);
                uint64_t dl_data = mp_now_ms() + 1000;
                AcquireSRWLockExclusive(&g_mp_lock);
                while (!g_steam_data_done && mp_now_ms() < dl_data) {
                    SleepConditionVariableSRW(&g_mp_cv, &g_mp_lock, 40, 0);
                }
                g_steam_data_want_lobby = 0;
                ReleaseSRWLockExclusive(&g_mp_lock);
            }
        }

        /* 2. Query public Moon River lobbies */
        if (g_steam.MM_AddStringFilter) g_steam.MM_AddStringFilter(mm, MP_STEAM_GAME_KEY, MP_STEAM_GAME_VAL, STEAM_LOBBY_CMP_EQUAL);
        if (g_steam.MM_AddDistanceFilter) g_steam.MM_AddDistanceFilter(mm, STEAM_LOBBY_DIST_WORLDWIDE);
        if (g_steam.MM_AddResultCountFilter) g_steam.MM_AddResultCountFilter(mm, MP_MAX_DISCOVERED);

        AcquireSRWLockExclusive(&g_mp_lock);
        g_steam_list_done = 0;
        g_steam_list_count = 0;
        g_steam_list_call = g_steam.MM_RequestLobbyList(mm);
        uint64_t deadline = mp_now_ms() + 2500;
        while (!g_steam_list_done && mp_now_ms() < deadline) {
            SleepConditionVariableSRW(&g_mp_cv, &g_mp_lock, 50, 0);
        }
        SteamId64 ids[MP_MAX_DISCOVERED + 1];
        int nid = 0;
        if (pinned) ids[nid++] = pinned;
        for (uint32_t i = 0; i < g_steam_list_count && nid < MP_MAX_DISCOVERED; i++) {
            if (g_steam_list_ids[i] != pinned) ids[nid++] = g_steam_list_ids[i];
        }
        ReleaseSRWLockExclusive(&g_mp_lock);

        AcquireSRWLockExclusive(&g_mp_lock);
        for (int i = 0; i < nid && g_disc_count < MP_MAX_DISCOVERED; i++) {
            MpDiscovered d;
            if (mp_steam_read_lobby_entry(mm, ids[i], &d)) {
                if (d.host_steam_id == g_steam_my_id) continue; /* don't list our own lobby */
                g_disc[g_disc_count++] = d;
            }
        }
        ReleaseSRWLockExclusive(&g_mp_lock);
    } else if (g_active_mode == MP_MODE_LAN && g_lan_sock != INVALID_SOCKET) {
        uint8_t req[12];
        mp_write_hdr(req, MP_PKT_SCAN_REQ);
        wr_be16(req + 8, g_lan_bound_port);
        wr_be16(req + 10, 0);

        /* Direct configured peer (MR_LAN_HOST / F1 menu / test override) */
        if (g_lan_test_pinned && g_lan_test_peer_host[0] && g_lan_test_peer_port) {
            uint32_t ip = 0; uint16_t port = g_lan_test_peer_port;
            if (mp_parse_host_port(g_lan_test_peer_host, &ip, &port)) {
                mp_send_to_lan_ep(ip, g_lan_test_peer_port, req, sizeof req);
            }
        } else {
            if (g_cfg_lan_host[0]) {
                uint32_t ip = 0; uint16_t port = g_cfg_lan_port;
                if (mp_parse_host_port(g_cfg_lan_host, &ip, &port)) mp_send_to_lan_ep(ip, port, req, sizeof req);
            }
            /* Real LAN broadcast */
            mp_send_to_lan_ep(htonl(INADDR_BROADCAST), g_cfg_lan_port, req, sizeof req);
            /* Same-PC multi-instance discovery (127.0.0.1:base..base+7) */
            for (int i = 0; i < 8; i++) {
                uint16_t p = (uint16_t)(g_cfg_lan_port + i);
                if (p != g_lan_bound_port) mp_send_to_lan_ep(htonl(INADDR_LOOPBACK), p, req, sizeof req);
            }
        }

        /* Collect responses for ~250 ms (or return early once pinned direct peer responds) */
        uint64_t deadline = mp_now_ms() + 250;
        AcquireSRWLockExclusive(&g_mp_lock);
        while (mp_now_ms() < deadline) {
            if (g_lan_test_pinned && g_disc_count > 0) break;
            SleepConditionVariableSRW(&g_mp_cv, &g_mp_lock, 25, 0);
        }
        ReleaseSRWLockExclusive(&g_mp_lock);
    }

    int out_n = 0;
    AcquireSRWLockExclusive(&g_mp_lock);
    for (int i = 0; i < g_disc_count && out_n < max_count; i++) {
        if (!mp_scan_filter_matches(g_disc[i].net_info, scan_filter, is_private)) continue;
        memcpy(out_infos + (size_t)out_n * MP_LDN_INFO_SIZE, g_disc[i].net_info, MP_LDN_INFO_SIZE);
        out_n++;
    }
    ReleaseSRWLockExclusive(&g_mp_lock);
    if (mp_log_on()) MP_LOG("mp_scan -> %d room(s) matched (discovered=%d)\n", out_n, g_disc_count);
    return out_n;
}

int mp_connect(const uint8_t *target_info, const uint8_t *sec_cfg, const uint8_t *user_cfg,
               uint8_t *out_info, uint8_t *out_cfg, uint32_t *out_local_ip) {
    if (!g_mp_inited) mp_init();
    if (g_active_mode == MP_MODE_OFF || !target_info) return 0;

    /* Locate discovered target matching NetworkId (bytes 0..0x20) or BSSID (bytes 0x20..0x26) */
    MpDiscovered target;
    int found = 0;
    AcquireSRWLockExclusive(&g_mp_lock);
    for (int i = 0; i < g_disc_count; i++) {
        if (memcmp(g_disc[i].net_info, target_info, 0x20) == 0 ||
            memcmp(g_disc[i].net_info + 0x20, target_info + 0x20, 6) == 0) {
            target = g_disc[i];
            found = 1;
            break;
        }
    }
    if (!found && g_disc_count == 1) { target = g_disc[0]; found = 1; }
    ReleaseSRWLockExclusive(&g_mp_lock);
    if (!found) return 0;

    if (g_active_mode == MP_MODE_STEAM && g_steam.initialized) {
        ISteamMatchmaking *mm = g_steam.GetMatchmaking();
        if (!mm || !target.lobby_id) return 0;
        if (g_steam_lobby_id && g_steam_lobby_id != target.lobby_id) {
            g_steam.MM_LeaveLobby(mm, g_steam_lobby_id);
            g_steam_lobby_id = 0;
        }
        AcquireSRWLockExclusive(&g_mp_lock);
        g_steam_join_done = 0;
        g_steam_join_resp = 0;
        g_steam_join_call = g_steam.MM_JoinLobby(mm, target.lobby_id);
        uint64_t dl = mp_now_ms() + 6000;
        while (!g_steam_join_done && mp_now_ms() < dl) {
            SleepConditionVariableSRW(&g_mp_cv, &g_mp_lock, 50, 0);
        }
        int joined = g_steam_join_done && g_steam_join_resp == STEAM_CHAT_ENTER_SUCCESS;
        ReleaseSRWLockExclusive(&g_mp_lock);
        if (!joined) return 0;
        g_steam_pending_invite_lobby = 0;
    }

    uint8_t req[MP_HDR_LEN + 4 + MP_LDN_USER_SIZE + MP_LDN_SEC_SIZE];
    mp_write_hdr(req, MP_PKT_JOIN_REQ);
    wr_be16(req + 8, g_lan_bound_port);
    wr_be16(req + 10, rd_le16(target.net_info + 0x68 + 0x2e));
    if (user_cfg) memcpy(req + 12, user_cfg, MP_LDN_USER_SIZE);
    else memset(req + 12, 0, MP_LDN_USER_SIZE);
    if (sec_cfg) memcpy(req + 12 + MP_LDN_USER_SIZE, sec_cfg, MP_LDN_SEC_SIZE);
    else memset(req + 12 + MP_LDN_USER_SIZE, 0, MP_LDN_SEC_SIZE);

    AcquireSRWLockExclusive(&g_mp_lock);
    g_join_pending = 1;
    g_join_done = 0;
    g_join_result = -1;
    g_disc_reason = MP_DISC_NONE;
    ReleaseSRWLockExclusive(&g_mp_lock);

    /* Send join request (with retries on LAN/Steam SDR warmup) */
    uint64_t deadline = mp_now_ms() + 5000;
    uint64_t next_send = 0;
    int ok = 0;
    for (;;) {
        uint64_t now = mp_now_ms();
        if (now >= next_send) {
            if (g_active_mode == MP_MODE_STEAM) mp_send_to_steam_id(target.host_steam_id, 1, MP_STEAM_CH_CTL, req, sizeof req);
            else mp_send_to_lan_ep(target.lan_ip_be, target.lan_port, req, sizeof req);
            next_send = now + 500;
        }
        AcquireSRWLockExclusive(&g_mp_lock);
        if (g_join_done) {
            ok = (g_join_result == 0);
            if (ok) {
                if (out_info) memcpy(out_info, g_join_out_info, MP_LDN_INFO_SIZE);
                if (out_cfg) memcpy(out_cfg, g_join_out_cfg, MP_LDN_CONFIG_SIZE);
                if (out_local_ip) *out_local_ip = g_local_vip;
            }
            g_join_pending = 0;
            ReleaseSRWLockExclusive(&g_mp_lock);
            break;
        }
        if (now >= deadline) {
            g_join_pending = 0;
            ReleaseSRWLockExclusive(&g_mp_lock);
            break;
        }
        SleepConditionVariableSRW(&g_mp_cv, &g_mp_lock, 40, 0);
        ReleaseSRWLockExclusive(&g_mp_lock);
    }

    if (!ok && g_active_mode == MP_MODE_STEAM && g_steam_lobby_id) {
        ISteamMatchmaking *mm = g_steam.GetMatchmaking();
        if (mm) g_steam.MM_LeaveLobby(mm, g_steam_lobby_id);
        g_steam_lobby_id = 0;
        mp_steam_update_rich_presence(0);
    }
    if (mp_log_on()) MP_LOG("mp_connect -> %s (vip=%08x)\n", ok ? "OK" : "FAILED", g_local_vip);
    return ok;
}

void mp_disconnect(void) {
    MpPeer host;
    int was_station = 0;
    uint8_t my_id = 0;
    SteamId64 lid = 0;

    AcquireSRWLockExclusive(&g_mp_lock);
    if (g_role == 2) {
        was_station = 1;
        host = g_peers[0];
        my_id = g_local_node_id;
        g_role = 0;
        g_local_node_id = 0;
        g_local_vip = MP_LDN_HOST_IP;
        memset(g_peers, 0, sizeof g_peers);
        lid = g_steam_lobby_id;
        g_steam_lobby_id = 0;
    }
    ReleaseSRWLockExclusive(&g_mp_lock);

    if (was_station && host.connected) {
        uint8_t leave_pkt[16];
        mp_write_hdr(leave_pkt, MP_PKT_LEAVE);
        wr_be32(leave_pkt + 8, MP_DISC_DISCONNECTED_BY_USER);
        leave_pkt[12] = my_id; leave_pkt[13] = leave_pkt[14] = leave_pkt[15] = 0;
        mp_send_to_peer_raw(&host, 1, MP_STEAM_CH_CTL, leave_pkt, sizeof leave_pkt);
    }
    if (lid && g_steam.initialized) {
        ISteamMatchmaking *mm = g_steam.GetMatchmaking();
        if (mm) g_steam.MM_LeaveLobby(mm, lid);
        mp_steam_update_rich_presence(0);
    }
}

/* ================================================================== F1 PC menu helpers */
int mp_node_count(void) {      /* no lock: read on each pad read, and the lock is held across Steam calls; a byte read is atomic */
    return *(volatile int *)&g_role ? *(volatile uint8_t *)&g_net_info[0x67] : 0;
}

void mp_status_text(char *buf, size_t cap) {
    if (!buf || !cap) return;
    AcquireSRWLockExclusive(&g_mp_lock);
    if (g_cfg_mode == MP_MODE_OFF) {
        snprintf(buf, cap, "Offline (solo)");
    } else if (!g_mp_inited) {
        snprintf(buf, cap, g_cfg_mode == MP_MODE_STEAM ? "Steam (starts in Tag Climax)" : "LAN (starts in Tag Climax)");
    } else if (g_active_mode == MP_MODE_STEAM) {
        if (g_role == 1 && g_steam_lobby_id) {
            snprintf(buf, cap, "Steam host (%u/%u)", g_net_info[0x67], g_net_info[0x66]);
        } else if (g_role == 2) {
            snprintf(buf, cap, "Steam joined (%u/%u)", g_net_info[0x67], g_net_info[0x66]);
        } else if (g_steam_pending_invite_lobby) {
            snprintf(buf, cap, "Invite ready (Search)");
        } else {
            snprintf(buf, cap, "Steam ready (%s)", g_steam_my_name);
        }
    } else if (g_active_mode == MP_MODE_LAN) {
        if (g_role == 1) snprintf(buf, cap, "LAN host :%u (%u/%u)", g_lan_bound_port, g_net_info[0x67], g_net_info[0x66]);
        else if (g_role == 2) snprintf(buf, cap, "LAN joined (%u/%u)", g_net_info[0x67], g_net_info[0x66]);
        else snprintf(buf, cap, "LAN ready (UDP :%u)", g_lan_bound_port);
    } else {
        snprintf(buf, cap, "Steam unavailable (offline)");
    }
    ReleaseSRWLockExclusive(&g_mp_lock);
}

int mp_lobby_code(char *buf, size_t cap) {
    if (!buf || !cap) return 0;
    AcquireSRWLockExclusive(&g_mp_lock);
    SteamId64 lid = g_steam_lobby_id ? g_steam_lobby_id : g_steam_pending_invite_lobby;
    int mode = g_active_mode;
    uint16_t port = g_lan_bound_port;
    ReleaseSRWLockExclusive(&g_mp_lock);

    if (mode == MP_MODE_STEAM && lid) {
        return mp_lobby_code_encode(lid, buf, cap);
    }
    if (mode == MP_MODE_LAN && port) {
        snprintf(buf, cap, "127.0.0.1:%u", (unsigned)port);
        return 1;
    }
    buf[0] = '\0';
    return 0;
}

int mp_open_steam_invite(void) {
    if (g_active_mode != MP_MODE_STEAM || !g_steam.initialized || !g_steam_lobby_id) return 0;
    if (!g_steam.GetFriends || !g_steam.Friends_ActivateGameOverlayInviteDialog) return 0;
    ISteamFriends *f = g_steam.GetFriends();
    if (!f) return 0;
    g_steam.Friends_ActivateGameOverlayInviteDialog(f, g_steam_lobby_id);
    return 1;
}

int mp_join_by_code(const char *code, char *msg_out, size_t msg_cap) {
    if (!code || !code[0]) {
        if (msg_out) snprintf(msg_out, msg_cap, "Clipboard empty");
        return 0;
    }
    uint64_t lid = 0;
    if (mp_lobby_code_decode(code, &lid)) {
        AcquireSRWLockExclusive(&g_mp_lock);
        int want = g_cfg_mode;
        ReleaseSRWLockExclusive(&g_mp_lock);
        if (!g_mp_inited && want == MP_MODE_STEAM) mp_init();
        if (g_active_mode != MP_MODE_STEAM || !g_steam.initialized) {
            if (msg_out) snprintf(msg_out, msg_cap, "Steam not connected");
            return 0;
        }
        AcquireSRWLockExclusive(&g_mp_lock);
        g_steam_pending_invite_lobby = lid;
        ReleaseSRWLockExclusive(&g_mp_lock);
        ISteamMatchmaking *mm = g_steam.GetMatchmaking();
        if (mm && g_steam.MM_RequestLobbyData) g_steam.MM_RequestLobbyData(mm, lid);
        if (msg_out) snprintf(msg_out, msg_cap, "Lobby queued! Open Local Play");
        return 1;
    }
    AcquireSRWLockExclusive(&g_mp_lock);
    int want = g_cfg_mode;
    uint16_t def_port = g_cfg_lan_port;
    ReleaseSRWLockExclusive(&g_mp_lock);
    uint32_t ip = 0; uint16_t port = def_port;
    if ((g_active_mode == MP_MODE_LAN || (!g_mp_inited && want == MP_MODE_LAN)) &&
        mp_parse_host_port(code, &ip, &port)) {
        if (!g_mp_inited) mp_init();
        if (g_active_mode != MP_MODE_LAN) {
            if (msg_out) snprintf(msg_out, msg_cap, "LAN unavailable");
            return 0;
        }
        AcquireSRWLockExclusive(&g_mp_lock);
        snprintf(g_cfg_lan_host, sizeof g_cfg_lan_host, "%s", code);
        ReleaseSRWLockExclusive(&g_mp_lock);
        if (msg_out) snprintf(msg_out, msg_cap, "LAN host set! Open Local Play");
        return 1;
    }
    if (msg_out) snprintf(msg_out, msg_cap, "Invalid lobby code");
    return 0;
}

void mp_leave_lobby(void) {
    AcquireSRWLockExclusive(&g_mp_lock);
    g_steam_pending_invite_lobby = 0;
    g_cfg_lan_host[0] = '\0';
    int r = g_role;
    ReleaseSRWLockExclusive(&g_mp_lock);
    if (r == 1) mp_host_stop(MP_DISC_DESTROYED_BY_USER);
    else if (r == 2) mp_disconnect();
}
