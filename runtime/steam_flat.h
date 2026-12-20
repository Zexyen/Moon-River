/* Clean-room dynamic loader for Valve's Steamworks flat C API (libsteam_api.so / steam_api64.dll).
 *
 * No proprietary Steamworks SDK headers or binaries are linked or redistributed with Moon River (GPL-3.0).
 * At runtime, when Steam multiplayer is enabled, this loader resolves the standard flat-C entry points from a
 * user-supplied libsteam_api.so / steam_api64.dll (beside the executable, in MR_DATA, or at MR_STEAM_API)
 * and uses SteamAPI_ManualDispatch_* so there is no C++ ABI or compiler dependency across Linux and Windows. */
#ifndef MR_STEAM_FLAT_H
#define MR_STEAM_FLAT_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef uint64_t SteamId64;
typedef uint64_t SteamApiCall;
typedef int32_t  HSteamPipe;
typedef int32_t  HSteamUser;
typedef uint32_t HSteamNetConnection;
typedef void     ISteamUser;
typedef void     ISteamFriends;
typedef void     ISteamMatchmaking;
typedef void     ISteamNetworkingMessages;
typedef void     ISteamNetworkingUtils;

/* Steamworks enums */
enum {
    STEAM_RESULT_OK = 1,

    STEAM_INIT_OK = 0,

    STEAM_LOBBY_PRIVATE      = 0,
    STEAM_LOBBY_FRIENDS_ONLY = 1,
    STEAM_LOBBY_PUBLIC       = 2,
    STEAM_LOBBY_INVISIBLE    = 3,

    STEAM_LOBBY_CMP_EQUAL = 0,

    STEAM_LOBBY_DIST_CLOSE     = 0,
    STEAM_LOBBY_DIST_DEFAULT   = 1,
    STEAM_LOBBY_DIST_FAR       = 2,
    STEAM_LOBBY_DIST_WORLDWIDE = 3,

    STEAM_CHAT_ENTER_SUCCESS = 1,

    STEAM_MEMBER_ENTERED      = 0x01,
    STEAM_MEMBER_LEFT         = 0x02,
    STEAM_MEMBER_DISCONNECTED = 0x04,
    STEAM_MEMBER_KICKED       = 0x08,
    STEAM_MEMBER_BANNED       = 0x10,

    STEAM_IDENTITY_INVALID = 0,
    STEAM_IDENTITY_STEAMID = 16,

    STEAM_SEND_UNRELIABLE             = 0,
    STEAM_SEND_NO_NAGLE               = 1,
    STEAM_SEND_UNRELIABLE_NO_NAGLE    = 1,
    STEAM_SEND_NO_DELAY               = 4,
    STEAM_SEND_UNRELIABLE_NO_DELAY    = 5,
    STEAM_SEND_RELIABLE               = 8,
    STEAM_SEND_RELIABLE_NO_NAGLE      = 9,
    STEAM_SEND_AUTO_RESTART_SESSION   = 32,

    /* Callback IDs (k_iCallback) */
    STEAM_CB_GAME_LOBBY_JOIN_REQUESTED = 333,   /* k_iSteamFriendsCallbacks (300) + 33 */
    STEAM_CB_LOBBY_INVITE              = 503,   /* k_iSteamMatchmakingCallbacks (500) + 3 */
    STEAM_CB_LOBBY_ENTER               = 504,
    STEAM_CB_LOBBY_DATA_UPDATE         = 505,
    STEAM_CB_LOBBY_CHAT_UPDATE         = 506,
    STEAM_CB_LOBBY_MATCH_LIST          = 510,
    STEAM_CB_LOBBY_CREATED             = 513,
    STEAM_CB_API_CALL_COMPLETED        = 703,   /* k_iSteamUtilsCallbacks (700) + 3 */
    STEAM_CB_NETMSG_SESSION_REQUEST    = 1251,  /* k_iSteamNetworkingMessagesCallbacks (1250) + 1 */
    STEAM_CB_NETMSG_SESSION_FAILED     = 1252,
};

/* SteamNetworkingIdentity: packed 136 bytes on all 64-bit platforms (steamnetworkingtypes.h) */
#pragma pack(push, 1)
typedef struct SteamNetIdentity {
    int32_t m_eType;
    int32_t m_cbSize;
    union {
        uint64_t m_steamID64;
        uint8_t  m_genericBytes[32];
        char     m_szRaw[128];
        uint32_t m_reserved[32];
    } u;
} SteamNetIdentity;
#pragma pack(pop)

/* SteamNetworkingMessage_t: naturally 8-byte aligned on all 64-bit platforms (208 bytes) */
typedef struct SteamNetMessage SteamNetMessage;
struct SteamNetMessage {
    void            *m_pData;
    int32_t          m_cbSize;
    HSteamNetConnection m_conn;
    SteamNetIdentity m_identityPeer;
    int64_t          m_nConnUserData;
    int64_t          m_usecTimeReceived;
    int64_t          m_nMessageNumber;
    void           (*m_pfnFreeData)(SteamNetMessage *msg);
    void           (*m_pfnRelease)(SteamNetMessage *msg);
    int32_t          m_nChannel;
    int32_t          m_nFlags;
    int64_t          m_userData;
};

/* Callback structs follow Valve's platform pack rules: 8 bytes on Windows, 4 bytes on Linux / macOS. */
#ifdef _WIN32
#pragma pack(push, 8)
#else
#pragma pack(push, 4)
#endif

typedef struct {
    HSteamUser m_hSteamUser;
    int32_t    m_iCallback;
    uint8_t   *m_pubParam;
    int32_t    m_cubParam;
} SteamCallbackMsg;

typedef struct {
    SteamApiCall m_hAsyncCall;
    int32_t      m_iCallback;
    uint32_t     m_cubParam;
} SteamApiCallCompleted;

typedef struct {
    int32_t   m_eResult;
    SteamId64 m_ulSteamIDLobby;
} SteamLobbyCreated;

typedef struct {
    SteamId64 m_ulSteamIDLobby;
    uint32_t  m_rgfChatPermissions;
    uint8_t   m_bLocked;
    uint32_t  m_EChatRoomEnterResponse;
} SteamLobbyEnter;

typedef struct {
    SteamId64 m_ulSteamIDLobby;
    SteamId64 m_ulSteamIDMember;
    uint8_t   m_bSuccess;
} SteamLobbyDataUpdate;

typedef struct {
    SteamId64 m_ulSteamIDLobby;
    SteamId64 m_ulSteamIDUserChanged;
    SteamId64 m_ulSteamIDMakingChange;
    uint32_t  m_rgfChatMemberStateChange;
} SteamLobbyChatUpdate;

typedef struct {
    uint32_t m_nLobbiesMatching;
} SteamLobbyMatchList;

typedef struct {
    SteamId64 m_steamIDLobby;
    SteamId64 m_steamIDFriend;
} SteamGameLobbyJoinRequested;

typedef struct {
    SteamNetIdentity m_identityRemote;
} SteamNetMsgSessionRequest;

#pragma pack(pop)

/* Static layout sanity checks against Valve's 64-bit ABI */
_Static_assert(sizeof(SteamNetIdentity) == 136, "SteamNetIdentity must be 136 bytes");
_Static_assert(sizeof(SteamNetMessage) == 208, "SteamNetMessage must be 208 bytes");
_Static_assert(sizeof(SteamApiCallCompleted) == 16, "SteamApiCallCompleted must be 16 bytes");
#ifdef _WIN32
_Static_assert(sizeof(SteamLobbyCreated) == 16, "SteamLobbyCreated must be 16 bytes on Windows");
_Static_assert(sizeof(SteamCallbackMsg) == 24, "SteamCallbackMsg must be 24 bytes on Windows");
#else
_Static_assert(sizeof(SteamLobbyCreated) == 12, "SteamLobbyCreated must be 12 bytes on POSIX");
_Static_assert(sizeof(SteamCallbackMsg) == 20, "SteamCallbackMsg must be 20 bytes on POSIX");
#endif

static inline void steam_id_identity(SteamNetIdentity *id, SteamId64 steam_id) {
    for (size_t i = 0; i < sizeof(*id); i++) ((uint8_t *)id)[i] = 0;
    id->m_eType = STEAM_IDENTITY_STEAMID;
    id->m_cbSize = (int32_t)sizeof(uint64_t);
    id->u.m_steamID64 = steam_id;
}

/* Dynamically resolved Steamworks flat C API table */
typedef struct SteamFlatApi {
    void *lib_handle;
    int   loaded;
    int   initialized;
    uint32_t app_id;
    char  loaded_path[512];
    char  last_error[256];

    /* Core lifecycle & manual dispatch */
    int32_t    (*InitFlat)(char *out_err_msg);
    bool       (*Init)(void);
    void       (*Shutdown)(void);
    HSteamPipe (*GetHSteamPipe)(void);
    void       (*ManualDispatch_Init)(void);
    void       (*ManualDispatch_RunFrame)(HSteamPipe pipe);
    bool       (*ManualDispatch_GetNextCallback)(HSteamPipe pipe, SteamCallbackMsg *out_msg);
    void       (*ManualDispatch_FreeLastCallback)(HSteamPipe pipe);
    bool       (*ManualDispatch_GetAPICallResult)(HSteamPipe pipe, SteamApiCall call, void *buf, int buf_sz, int expected_cb, bool *failed);

    /* Interface accessors */
    ISteamUser               *(*GetUser)(void);
    ISteamFriends            *(*GetFriends)(void);
    ISteamMatchmaking        *(*GetMatchmaking)(void);
    ISteamNetworkingMessages *(*GetNetMessages)(void);
    ISteamNetworkingUtils    *(*GetNetUtils)(void);

    /* ISteamUser */
    SteamId64 (*User_GetSteamID)(ISteamUser *self);

    /* ISteamFriends */
    const char *(*Friends_GetPersonaName)(ISteamFriends *self);
    void        (*Friends_ActivateGameOverlayInviteDialog)(ISteamFriends *self, SteamId64 lobby);
    bool        (*Friends_SetRichPresence)(ISteamFriends *self, const char *key, const char *val);
    void        (*Friends_ClearRichPresence)(ISteamFriends *self);

    /* ISteamMatchmaking */
    SteamApiCall (*MM_CreateLobby)(ISteamMatchmaking *self, int lobby_type, int max_members);
    SteamApiCall (*MM_JoinLobby)(ISteamMatchmaking *self, SteamId64 lobby);
    void         (*MM_LeaveLobby)(ISteamMatchmaking *self, SteamId64 lobby);
    SteamApiCall (*MM_RequestLobbyList)(ISteamMatchmaking *self);
    void         (*MM_AddStringFilter)(ISteamMatchmaking *self, const char *key, const char *val, int cmp);
    void         (*MM_AddDistanceFilter)(ISteamMatchmaking *self, int dist);
    void         (*MM_AddResultCountFilter)(ISteamMatchmaking *self, int max_results);
    SteamId64    (*MM_GetLobbyByIndex)(ISteamMatchmaking *self, int index);
    bool         (*MM_RequestLobbyData)(ISteamMatchmaking *self, SteamId64 lobby);
    const char  *(*MM_GetLobbyData)(ISteamMatchmaking *self, SteamId64 lobby, const char *key);
    bool         (*MM_SetLobbyData)(ISteamMatchmaking *self, SteamId64 lobby, const char *key, const char *val);
    bool         (*MM_SetLobbyType)(ISteamMatchmaking *self, SteamId64 lobby, int lobby_type);
    bool         (*MM_SetLobbyJoinable)(ISteamMatchmaking *self, SteamId64 lobby, bool joinable);
    SteamId64    (*MM_GetLobbyOwner)(ISteamMatchmaking *self, SteamId64 lobby);
    int          (*MM_GetNumLobbyMembers)(ISteamMatchmaking *self, SteamId64 lobby);
    SteamId64    (*MM_GetLobbyMemberByIndex)(ISteamMatchmaking *self, SteamId64 lobby, int index);

    /* ISteamNetworkingMessages */
    int32_t (*NetMsg_SendMessageToUser)(ISteamNetworkingMessages *self, const SteamNetIdentity *peer,
                                        const void *data, uint32_t size, int flags, int channel);
    int     (*NetMsg_ReceiveMessagesOnChannel)(ISteamNetworkingMessages *self, int channel,
                                               SteamNetMessage **out_msgs, int max_msgs);
    bool    (*NetMsg_AcceptSessionWithUser)(ISteamNetworkingMessages *self, const SteamNetIdentity *peer);
    bool    (*NetMsg_CloseSessionWithUser)(ISteamNetworkingMessages *self, const SteamNetIdentity *peer);

    /* ISteamNetworkingUtils (optional: warms up Valve SDR relay network) */
    void    (*NetUtils_InitRelayNetworkAccess)(ISteamNetworkingUtils *self);
} SteamFlatApi;

#endif /* MR_STEAM_FLAT_H */
