/* Imports of Bayonetta 2's main (nnSdk 3.6.0) that the shared runtime has no handler for. boot.c registers them last
 * (project.h GAME_IMPORTS). Each one says what it models. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "runtime.h"
#include "hostrt.h"
#include "plat_hash.h"
#include "achievements.h"

#define A0 (c->x[0])
#define A1 (c->x[1])
#define A2 (c->x[2])
#define A3 (c->x[3])
#define A4 (c->x[4])
#define P(n) ((void *)(uintptr_t)c->x[n])
#define RET(v) (c->x[0] = (uint64_t)(v))

static void nothing(Ctx *c) { (void)c; }
static void ret0(Ctx *c) { RET(0); }
static void unavailable(Ctx *c) { RET(0x201ull); }        /* offline: service unavailable */
static const char *safe_str(uint64_t p) { return p > 0x10000 ? (const char *)(uintptr_t)p : "(null)"; }

static void diag_AbortFormatImpl(Ctx *c) {                /* (condition, function, file, line, format, ...) */
    printf("\nnn::diag abort: %s  in %s  (%s:%d)  format \"%s\"\n", safe_str(A0), safe_str(A1), safe_str(A2), (int)A3, safe_str(A4));
    trace_printf("nn::diag abort: %s  in %s  (%s:%d)  format \"%s\"\n", safe_str(A0), safe_str(A1), safe_str(A2), (int)A3, safe_str(A4));
    guest_trap("guest called nndetailDiagAbortFormatImpl", c->x[30] - 4);
}
static void glslc_absent(Ctx *c) {
    printf("\nglslc: the game called an entry point of the run-time GLSL shader compiler (absent on retail consoles).\n");
    guest_trap("run-time shader compiler (glslc) called", c->x[30] - 4);
}

/* ---- nn::Result, nn::err::ErrorCode, nn::ldn, nn::settings, wchar_t */
static void result_IsFailure(Ctx *c) { RET((uint32_t)A0 != 0); }
static void result_IsSuccess(Ctx *c) { RET((uint32_t)A0 == 0); }
static void result_GetModule(Ctx *c) { RET((uint32_t)A0 & 0x1ff); }
static void result_GetDescription(Ctx *c) { RET(((uint32_t)A0 >> 9) & 0x1fff); }
static void err_ErrorCode_IsValid(Ctx *c) { RET(rd32(A0) != 0); }
static void ldn_MakeIpv4Address(Ctx *c) { RET(((A0 & 0xff) << 24) | ((A1 & 0xff) << 16) | ((A2 & 0xff) << 8) | (A3 & 0xff)); }
static void settings_LanguageCode_eq(Ctx *c) { RET(strncmp((const char *)P(0), (const char *)P(1), 8) == 0); }
static void c_wcslen(Ctx *c) { const uint32_t *s = (const uint32_t *)P(0); size_t n = 0; while (s[n]) n++; RET(n); }
static void c_wcscpy(Ctx *c) { uint32_t *d = (uint32_t *)P(0); const uint32_t *s = (const uint32_t *)P(1); size_t i = 0; do d[i] = s[i]; while (s[i++]); RET(A0); }
static void c_wcscmp(Ctx *c) { const uint32_t *a = (const uint32_t *)P(0), *b = (const uint32_t *)P(1); while (*a && *a == *b) { a++; b++; } RET((int64_t)(*a < *b ? -1 : *a > *b)); }

/* ---- nn::account, nn::friends: one user, no network, no friends */
static void out_true(Ctx *c) { wr8(A0, 1); RET(0); }
static void out_false(Ctx *c) { wr8(A0, 0); RET(0); }
uint32_t fr_check_user(Ctx *c, uint64_t uid);             /* nnnet.c */
static void friends_GetFriendList(Ctx *c) {
    uint64_t out_count = A0;
    uint32_t r = fr_check_user(c, A2);
    if (r) { RET(r); return; }
    wr32(out_count, 0);
    RET(0);
}

/* ---- nn::util::BinaryFileHeader / RelocationTable */
static void util_IsRelocated(Ctx *c) { RET(rd16(A0 + 0x14) & 1); }
static void util_GetFirstBlock(Ctx *c) { uint32_t off = rd16(A0 + 0x16); RET(off ? A0 + off : 0); }
static void util_GetRelocationTable(Ctx *c) { uint32_t off = rd32(A0 + 0x18); RET(off ? A0 + off : 0); }
static void util_GetBlockSize(Ctx *c) { RET(rd32(A0 + 0x8)); }
static void util_Relocate(Ctx *c) {
    uint64_t rlt = A0;
    uint64_t file = rlt - rd32(rlt + 4);
    uint32_t nsec = rd32(rlt + 8);
    uint64_t sections = rlt + 0x10, entries = sections + (uint64_t)nsec * 0x18;
    unsigned long long fixed = 0;
    for (uint32_t s = 0; s < nsec; s++) {
        uint64_t sec = sections + (uint64_t)s * 0x18;
        uint64_t base = rd64(sec);
        uint32_t first = rd32(sec + 0x10), count = rd32(sec + 0x14);
        if (base == 0) base = file;
        for (uint32_t e = first; e < first + count; e++) {
            uint64_t ent = entries + (uint64_t)e * 8;
            uint64_t p = file + rd32(ent);
            uint32_t structs = rd16(ent + 4), ptrs = rd8(ent + 6), pad = rd8(ent + 7);
            for (uint32_t k = 0; k < structs; k++) {
                for (uint32_t j = 0; j < ptrs; j++) {
                    uint64_t v = rd64(p);
                    if (v) { wr64(p, v + base); fixed++; }
                    p += 8;
                }
                p += (uint64_t)pad * 8;
            }
        }
    }
    wr16(file + 0x14, rd16(file + 0x14) | 1);
    trace_printf("     util relocate file %llx: %u sections, %llu pointers rebased\n", (unsigned long long)file, nsec, fixed);
}

/* ---- nn::crypto: SHA-1 in one call; an MD5 is kept beside the game's object, by its address */
static void crypto_Sha1(Ctx *c) {                         /* (void *out, size_t outSize, const void *data, size_t size) */
    PlatHash h;
    uint8_t digest[20];
    ph_init(&h, 1); ph_update(&h, P(2), (size_t)A3); ph_final(&h, digest);
    memcpy(P(0), digest, A1 < sizeof digest ? (size_t)A1 : sizeof digest);
}
static struct { uint64_t key; PlatHash h; } g_md5[64];
static SRWLOCK g_md5_lock = SRWLOCK_INIT;
static PlatHash *md5_slot(uint64_t key, uint64_t found) {      /* the slot whose key is `found` (0: a free one), then `key`'s */
    PlatHash *h = NULL;
    AcquireSRWLockExclusive(&g_md5_lock);
    for (int i = 0; i < 64 && !h; i++) if (g_md5[i].key == found) { g_md5[i].key = key; h = &g_md5[i].h; }
    ReleaseSRWLockExclusive(&g_md5_lock);
    return h;
}
static void crypto_Md5_Initialize(Ctx *c) {
    PlatHash *h = md5_slot(A0, A0);
    if (!h) h = md5_slot(A0, 0);
    if (!h) { guest_trap("nn::crypto Md5Impl: more than 64 hashes in progress", c->x[30] - 4); return; }
    ph_init(h, 0);
}
static void crypto_Md5_Update(Ctx *c) { PlatHash *h = md5_slot(A0, A0); if (h) ph_update(h, P(1), (size_t)A2); }
static void crypto_Md5_GetHash(Ctx *c) {                  /* (this, void *out, size_t outSize) */
    PlatHash *h = md5_slot(A0, A0);
    uint8_t digest[16] = {0};
    if (h) ph_final(h, digest);
    memcpy(P(1), digest, A2 < sizeof digest ? (size_t)A2 : sizeof digest);
}
static void crypto_Md5_dtor(Ctx *c) { md5_slot(0, A0); }

/* ---- nn::nfp: an amiibo reader that never sees a tag */
#define NFP_RESULT(desc) ((uint32_t)(115 | ((desc) << 9)))
#define NFP_WRONG_STATE NFP_RESULT(73)
#define NFP_INVALID_ARGUMENT NFP_RESULT(65)
static volatile LONG g_nfp_init, g_nfp_searching;
static void nfp_Initialize(Ctx *c) { (void)c; g_nfp_init = 1; g_nfp_searching = 0; }
static void nfp_Finalize(Ctx *c) { (void)c; g_nfp_init = 0; g_nfp_searching = 0; }
static void nfp_GetState(Ctx *c) { RET(g_nfp_init ? 1 : 0); }
static void nfp_GetDeviceState(Ctx *c) { RET(!g_nfp_init ? 5 : g_nfp_searching ? 1 : 0); }
static void nfp_ListDevices(Ctx *c) {
    if (A1) wr32(A1, 0);
    if (!g_nfp_init) { RET(NFP_WRONG_STATE); return; }
    if (!A0 || (int)A2 < 1) { RET(NFP_INVALID_ARGUMENT); return; }
    wr64(A0, 0);
    if (A1) wr32(A1, 1);
    RET(0);
}
static void nfp_StartDetection(Ctx *c) { if (!g_nfp_init || g_nfp_searching) { RET(NFP_WRONG_STATE); return; } g_nfp_searching = 1; RET(0); }
static void nfp_StopDetection(Ctx *c) { if (!g_nfp_init || !g_nfp_searching) { RET(NFP_WRONG_STATE); return; } g_nfp_searching = 0; RET(0); }
static void nfp_needs_tag(Ctx *c) { RET(NFP_WRONG_STATE); }

/* the "recently played with" key. It works offline on the console, and Tag Climax closes the room it just made if this fails */
static void friends_GetPlayHistoryKey(Ctx *c) { memset(P(0), 0, 0x40); RET(0); }

#define AC(n) "_ZN2nn7account" n
#define FR(n) "_ZN2nn7friends" n
#define NFP(n) "_ZN2nn3nfp" n
#define MD5(n) "_ZN2nn6crypto6detail7Md5Impl" n
static const ImportDef b2_imports[] = {
    {"nndetailDiagAbortFormatImpl", diag_AbortFormatImpl},
    {"glslcCompile", glslc_absent}, {"glslcCompilePreSpecialized", glslc_absent}, {"glslcCompileSpecialized", glslc_absent},
    {"glslcFinalize", glslc_absent}, {"glslcGetDefaultOptions", glslc_absent}, {"glslcGetVersion", glslc_absent},
    {"glslcInitialize", glslc_absent}, {"glslcSetAllocator", glslc_absent},
    {"_ZN2nn2oe10InitializeEv", nothing}, {"_ZN2nn2oe31LeaveExitRequestHandlingSectionEv", nothing},
    {"_ZN2nn2os29IsVirtualAddressMemoryEnabledEv", ret0},
    {"_ZN2nn2vi8FinalizeEv", nothing}, {"_ZN2nn2vi12CloseDisplayEPNS0_7DisplayE", nothing}, {"_ZN2nn2vi12DestroyLayerEPNS0_5LayerE", nothing},
    {"_ZN2nn2vi19SetLayerScalingModeEPNS0_5LayerENS0_11ScalingModeE", ret0},
    {"nnResultIsFailure", result_IsFailure}, {"nnResultIsSuccess", result_IsSuccess},
    {"nnResultGetModule", result_GetModule}, {"nnResultGetDescription", result_GetDescription},
    {"_ZN2nn3err9ErrorCode19GetInvalidErrorCodeEv", ret0}, {"_ZNK2nn3err9ErrorCode7IsValidEv", err_ErrorCode_IsValid},
    {"_ZN2nn3ldn15MakeIpv4AddressEhhhh", ldn_MakeIpv4Address},
    {"_ZN2nn8settingseqERKNS0_12LanguageCodeES3_", settings_LanguageCode_eq},
    {"wcslen", c_wcslen}, {"wcscpy", c_wcscpy}, {"wcscmp", c_wcscmp},
    {AC("12AsyncContext6CancelEv"), ret0}, {AC("12AsyncContext7HasDoneEPb"), out_true},
    {AC("32IsNetworkServiceAccountAvailableEPbRKNS0_10UserHandleE"), out_false},
    {"_ZN2nn4nifm20SubmitNetworkRequestEv", nothing}, {"_ZN2nn4nifm22IsNetworkRequestOnHoldEv", ret0},
    {FR("10InitializeEv"), ret0}, {FR("6FriendC1Ev"), nothing}, {"_ZNK2nn7friends6Friend7IsValidEv", ret0}, {FR("12UserPresence6CommitEv"), ret0},
    {FR("13GetFriendListEPiPNS0_6FriendERKNS_7account3UidEiiRKNS0_12FriendFilterE"), friends_GetFriendList},
    {FR("14AddPlayHistoryERKNS_7account3UidERKNS0_26PlayHistoryRegistrationKeyERKNS0_15InAppScreenNameESA_"), ret0},
    {FR("29GetPlayHistoryRegistrationKeyEPNS0_26PlayHistoryRegistrationKeyERKNS_7account3UidEb"), friends_GetPlayHistoryKey},
    {"_ZNK2nn4util16BinaryFileHeader11IsRelocatedEv", util_IsRelocated},
    {"_ZN2nn4util16BinaryFileHeader13GetFirstBlockEv", util_GetFirstBlock}, {"_ZNK2nn4util16BinaryFileHeader13GetFirstBlockEv", util_GetFirstBlock},
    {"_ZN2nn4util16BinaryFileHeader18GetRelocationTableEv", util_GetRelocationTable},
    {"_ZNK2nn4util17BinaryBlockHeader12GetBlockSizeEv", util_GetBlockSize}, {"_ZN2nn4util15RelocationTable8RelocateEv", util_Relocate},
    {"_ZN2nn6crypto16GenerateSha1HashEPvmPKvm", crypto_Sha1}, {MD5("10InitializeEv"), crypto_Md5_Initialize},
    {MD5("6UpdateEPKvm"), crypto_Md5_Update}, {MD5("7GetHashEPvm"), crypto_Md5_GetHash}, {MD5("D1Ev"), crypto_Md5_dtor},
    {NFP("10InitializeEv"), nfp_Initialize}, {NFP("8FinalizeEv"), nfp_Finalize}, {NFP("8GetStateEv"), nfp_GetState},
    {NFP("14GetDeviceStateERKNS0_12DeviceHandleE"), nfp_GetDeviceState}, {NFP("11ListDevicesEPNS0_12DeviceHandleEPii"), nfp_ListDevices},
    {NFP("14StartDetectionERKNS0_12DeviceHandleE"), nfp_StartDetection}, {NFP("13StopDetectionERKNS0_12DeviceHandleE"), nfp_StopDetection},
    {NFP("10GetTagInfoEPNS0_7TagInfoERKNS0_12DeviceHandleE"), nfp_needs_tag},
    {NFP("12GetModelInfoEPNS0_9ModelInfoERKNS0_12DeviceHandleE"), nfp_needs_tag},
};
void register_b2_imports(void) {
    register_imports(b2_imports, (int)(sizeof b2_imports / sizeof b2_imports[0]));
    achievements_start();
}
