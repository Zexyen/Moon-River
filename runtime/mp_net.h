/* Online & LAN multiplayer transport for nn::ldn + nn::socket (Tag Climax Local Play).
 *
 * Bridges Nintendo Switch's Local Wireless API (nn::ldn) and PIA's UDP sockets (nn::socket) over:
 *   - Steamworks (ISteamMatchmaking lobbies + ISteamNetworkingMessages via Valve SDR relay, dynamically loaded)
 *   - LAN / Localhost UDP (broadcast discovery + localhost multi-instance + direct IP)
 *   - Off (original solo offline LDN behavior: 127.0.0.1, Scan finds nobody) */
#ifndef MR_MP_NET_H
#define MR_MP_NET_H

#include <stdint.h>
#include <stddef.h>

/* Multiplayer backend mode (graphics.ini: multiplayer = off | steam | lan; env MR_MULTIPLAYER) */
enum {
    MP_MODE_OFF   = 0,
    MP_MODE_STEAM = 1,
    MP_MODE_LAN   = 2,
};

/* Steam lobby privacy (graphics.ini: steam_lobby_privacy = friends | public | private) */
enum {
    MP_VIS_FRIENDS = 0,
    MP_VIS_PUBLIC  = 1,
    MP_VIS_PRIVATE = 2,
};

/* Virtual LDN subnet (host byte order, matching nn::ldn::Ipv4Address): 10.114.0.0 / 255.255.0.0 */
#define MP_LDN_SUBNET_BASE   0x0a720000u   /* 10.114.0.0 */
#define MP_LDN_SUBNET_MASK   0xffff0000u   /* 255.255.0.0 */
#define MP_LDN_BROADCAST     0x0a72ffffu   /* 10.114.255.255 */
#define MP_LDN_HOST_IP       0x0a720001u   /* 10.114.0.1 (node 0) */
#define MP_LDN_NODE_IP(idx)  (MP_LDN_SUBNET_BASE | (uint32_t)((idx) + 1))

#define MP_LDN_INFO_SIZE     0x480
#define MP_LDN_CONFIG_SIZE   0x20
#define MP_LDN_SEC_SIZE      0x44
#define MP_LDN_SECPARAM_SIZE 0x20
#define MP_LDN_USER_SIZE     0x30
#define MP_LDN_FILTER_SIZE   0x60
#define MP_LDN_MAX_NODES     8
#define MP_LDN_ADV_MAX       0x180

#define MP_DEFAULT_STEAM_APPID 480u        /* Spacewar */
#define MP_DEFAULT_LAN_PORT    39886u

/* Disconnect reasons (nn::ldn::DisconnectReason) */
enum {
    MP_DISC_NONE                 = 0,
    MP_DISC_DISCONNECTED_BY_USER = 1,
    MP_DISC_DISCONNECTED_BY_SYS  = 2,
    MP_DISC_DESTROYED_BY_USER    = 3,
    MP_DISC_DESTROYED_BY_SYS     = 4,
    MP_DISC_REJECTED             = 5,
    MP_DISC_SIGNAL_LOST          = 6,
};

/* ---- Lifecycle & configuration (called from boot.c, gfx_options.c, pcmenu.c) ---- */
void mp_boot_args(int argc, char **argv);      /* inspect +connect_lobby <id> from Steam launch */
void mp_boot_init(void);                       /* read config at boot; defer Steamworks/LAN until Tag Climax or F1 > Multiplayer unless an invite is queued */
void mp_init(void);                            /* initialize active transport from graphics.ini / env */
void mp_shutdown(void);
void mp_apply_options(void);                   /* live reload when graphics.ini / F1 menu changes */
int  mp_is_active(void);                       /* 1 when Steam (connected) or LAN transport is running */
int  mp_active_mode(void);                     /* MP_MODE_OFF | MP_MODE_STEAM | MP_MODE_LAN */
int  mp_steam_ready(void);                     /* 1 when Steamworks DLL is loaded & initialized */
int  mp_steam_persona_name(char *buf, size_t cap); /* 1 and writes UTF-8 Steam display name when available */

/* ---- Callback invoked when LDN NetworkInfo / state changes asynchronously ---- */
typedef void (*MpLdnNotifyFn)(int new_state, int disconnect_reason, const uint8_t *net_info, const uint8_t *net_cfg);
void mp_set_ldn_notify(MpLdnNotifyFn fn);

/* ---- LDN session operations (called from nnnet_c4a.inc) ---- */
uint32_t mp_local_ip(void);                    /* current virtual IPv4 (host byte order) */
uint32_t mp_local_mask(void);                  /* current virtual subnet mask (host byte order) */
int      mp_is_virtual_ip(uint32_t host_ip);   /* 1 if host_ip is in 10.114.0.0/16 or 255.255.255.255 */

int  mp_host_start(uint8_t *net_info, const uint8_t *net_cfg, const uint8_t *sec_cfg, const uint8_t *user_cfg);
void mp_host_update(const uint8_t *net_info);  /* called after SetAdvertiseData / SetStationAcceptPolicy */
int  mp_host_reject(uint32_t node_ip_host);    /* kick station by virtual IP */
void mp_host_stop(int reason);

int  mp_scan(uint8_t *out_infos, int max_count, const uint8_t *scan_filter, int is_private);
int  mp_connect(const uint8_t *target_info, const uint8_t *sec_cfg, const uint8_t *user_cfg,
                uint8_t *out_info, uint8_t *out_cfg, uint32_t *out_local_ip);
void mp_disconnect(void);

/* ---- Virtual UDP socket bus (called from nnnet_c4a.inc for sockets bound to 0.0.0.0 or 10.114.x.y) ---- */
int  mp_vudp_bind(int sock_id, uint32_t bind_ip_host, uint16_t *port_host_inout);
void mp_vudp_unbind(int sock_id);
int  mp_vudp_sendto(int sock_id, const void *buf, size_t len, uint32_t dst_ip_host, uint16_t dst_port_host);
/* Returns bytes received (>0), 0 if queue empty (EAGAIN), or -1 on error. */
int  mp_vudp_recvfrom(int sock_id, void *buf, size_t cap, int peek, int nonblock, int timeout_ms,
                      uint32_t *out_src_ip_host, uint16_t *out_src_port_host);
int  mp_vudp_readable(int sock_id);            /* 1 if at least one datagram is queued */

/* ---- F1 PC menu & UI integration (called from pcmenu.c) ---- */
void mp_status_text(char *buf, size_t cap);    /* short status string for F1 menu */
int  mp_node_count(void);                      /* consoles in the current room, this one included; 0 outside a room */
int  mp_lobby_code(char *buf, size_t cap);     /* returns 1 and writes shareable code/address when in a lobby */
int  mp_open_steam_invite(void);               /* opens Steam Friends Invite overlay; 1 on success */
int  mp_join_by_code(const char *code, char *msg_out, size_t msg_cap); /* join Steam lobby code or LAN ip[:port] */
void mp_leave_lobby(void);                     /* leave active/pending lobby */

/* ---- Pure helpers exposed for standalone unit tests (tests/mp_net_test.c) ---- */
int      mp_lobby_code_encode(uint64_t lobby_id, char *out, size_t cap);
int      mp_lobby_code_decode(const char *code, uint64_t *out_lobby_id);
size_t   mp_b64_encode(const uint8_t *in, size_t in_len, char *out, size_t out_cap);
int      mp_b64_decode(const char *in, uint8_t *out, size_t out_cap, size_t *out_len);
int      mp_scan_filter_matches(const uint8_t *net_info, const uint8_t *scan_filter, int is_private);
size_t   mp_pack_netinfo_compact(const uint8_t *net_info, uint8_t *out, size_t out_cap);
int      mp_unpack_netinfo_compact(const uint8_t *in, size_t in_len, uint8_t *net_info);
int      mp_parse_vdf_library_paths(const char *vdf_text, char out[][512], int max_out);

/* Optional per-instance test override (lets a single process or multi-process unit test pin LAN port & peer) */
void mp_test_configure_lan(uint16_t listen_port, const char *direct_peer_host, uint16_t direct_peer_port);

#endif /* MR_MP_NET_H */
