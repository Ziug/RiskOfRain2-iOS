#include "r2_bnk.h"
#include "r2_mixer.h"
#include "r2_audio_ios.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AK_SUCCESS 1
#define AK_FAIL    2
#define AK_CB_END_OF_EVENT 0x00000001u
#define AK_CB_BANK         0x40000000u

typedef struct { float x, y, z; } R2Vec3;

/* ---- UTF-16LE ([LPWStr] in AK.Wwise.Unity.API.dll) -> UTF-8 ---- */
static void utf16_to_utf8(const uint16_t *src, char *dst, size_t dst_sz) {
    if (!dst || dst_sz == 0) return;
    dst[0] = '\0';
    if (!src) return;
    size_t out = 0;
    for (size_t i = 0; src[i] != 0 && out + 4 < dst_sz; i++) {
        uint32_t cp = src[i];
        if (cp < 0x80u) {
            dst[out++] = (char)cp;
        } else if (cp < 0x800u) {
            dst[out++] = (char)(0xC0u | (cp >> 6));
            dst[out++] = (char)(0x80u | (cp & 0x3Fu));
        } else {
            dst[out++] = (char)(0xE0u | (cp >> 12));
            dst[out++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            dst[out++] = (char)(0x80u | (cp & 0x3Fu));
        }
    }
    dst[out] = '\0';
}

/* ---- AkCallbackSerializer Queue ---- */
typedef struct R2CbNode {
    uintptr_t        pPackage;
    uint32_t         eType;
    struct R2CbNode *pNext;
    /* Bank callback payload */
    uint32_t         bankID;
    uintptr_t        inMemoryBankPtr;
    int32_t          loadResult;
    /* Event callback payload */
    uint32_t         playingID;
    uint32_t         eventID;
    uint64_t         gameObjID;
    uintptr_t        pCookie;
} R2CbNode;

static pthread_mutex_t g_cb_lock = PTHREAD_MUTEX_INITIALIZER;
static R2CbNode *g_cb_head = NULL;
static R2CbNode *g_cb_tail = NULL;
static R2CbNode *g_cb_locked_head = NULL;

static R2BnkStore *g_bnk = NULL;
static R2Mixer    *g_mx = NULL;
static int         g_initialized = 0;

/* Non-null dummy SWIG structs so AkSoundEngineInitialization never sees IntPtr.Zero */
static uint64_t g_dummy_init_settings[32];
static uint64_t g_dummy_stream_mgr[8];
static uint64_t g_dummy_device[8];
static uint64_t g_dummy_init[8];
static uint64_t g_dummy_platform[8];
static uint64_t g_dummy_music[8];
static uint64_t g_dummy_unity_plat[8];
static uint64_t g_dummy_output[8];
static uint64_t g_dummy_chan_cfg[4];
static uint64_t g_dummy_spatial[16];
static uint64_t g_dummy_comm[16];

static void enqueue_bank_cb(uintptr_t cookie, uint32_t bank_id, int32_t result) {
    if (cookie == 0) return;
    R2CbNode *n = (R2CbNode *)calloc(1, sizeof(R2CbNode));
    if (!n) return;
    n->pPackage = cookie;
    n->eType = AK_CB_BANK;
    n->bankID = bank_id;
    n->inMemoryBankPtr = 0;
    n->loadResult = result;

    pthread_mutex_lock(&g_cb_lock);
    if (g_cb_tail) g_cb_tail->pNext = n;
    else g_cb_head = n;
    g_cb_tail = n;
    pthread_mutex_unlock(&g_cb_lock);
}

static void on_mixer_voice_end(void *ctx, uint32_t playing_id, uint32_t event_id,
                               uint64_t go_id, uintptr_t cookie, uint32_t flags) {
    (void)ctx;
    if (cookie == 0) return;
    R2CbNode *n = (R2CbNode *)calloc(1, sizeof(R2CbNode));
    if (!n) return;
    n->pPackage = cookie;
    n->eType = flags ? flags : AK_CB_END_OF_EVENT;
    n->playingID = playing_id;
    n->eventID = event_id;
    n->gameObjID = go_id;
    n->pCookie = cookie;

    pthread_mutex_lock(&g_cb_lock);
    if (g_cb_tail) g_cb_tail->pNext = n;
    else g_cb_head = n;
    g_cb_tail = n;
    pthread_mutex_unlock(&g_cb_lock);
}

static void free_cb_list(R2CbNode *head) {
    while (head) {
        R2CbNode *nx = head->pNext;
        free(head);
        head = nx;
    }
}

/* ==== SWIG Settings Objects ==== */
void *CSharp_new_AkInitializationSettings(void) { return g_dummy_init_settings; }
void  CSharp_delete_AkInitializationSettings(void *p) { (void)p; }
void *CSharp_AkInitializationSettings_streamMgrSettings_get(void *p) { (void)p; return g_dummy_stream_mgr; }
void *CSharp_AkInitializationSettings_deviceSettings_get(void *p) { (void)p; return g_dummy_device; }
void *CSharp_AkInitializationSettings_initSettings_get(void *p) { (void)p; return g_dummy_init; }
void *CSharp_AkInitializationSettings_platformSettings_get(void *p) { (void)p; return g_dummy_platform; }
void *CSharp_AkInitializationSettings_musicSettings_get(void *p) { (void)p; return g_dummy_music; }
void *CSharp_AkInitializationSettings_unityPlatformSpecificSettings_get(void *p) { (void)p; return g_dummy_unity_plat; }
void *CSharp_AkInitSettings_settingsMainOutput_get(void *p) { (void)p; return g_dummy_output; }
void *CSharp_AkOutputSettings_channelConfig_get(void *p) { (void)p; return g_dummy_chan_cfg; }
void *CSharp_new_AkOutputSettings__SWIG_0(void) { return g_dummy_output; }
void *CSharp_new_AkOutputSettings__SWIG_1(const char *a, uint32_t b, void *c, int32_t d) { (void)a;(void)b;(void)c;(void)d; return g_dummy_output; }
void *CSharp_new_AkOutputSettings__SWIG_2(const char *a, uint32_t b, void *c) { (void)a;(void)b;(void)c; return g_dummy_output; }
void *CSharp_new_AkOutputSettings__SWIG_3(const char *a, uint32_t b) { (void)a;(void)b; return g_dummy_output; }
void *CSharp_new_AkOutputSettings__SWIG_4(const char *a) { (void)a; return g_dummy_output; }
void  CSharp_delete_AkOutputSettings(void *p) { (void)p; }
void *CSharp_new_AkSpatialAudioInitSettings(void) { return g_dummy_spatial; }
void  CSharp_delete_AkSpatialAudioInitSettings(void *p) { (void)p; }
void *CSharp_new_AkCommunicationSettings(void) { return g_dummy_comm; }
void  CSharp_delete_AkCommunicationSettings(void *p) { (void)p; }
void *CSharp_new_AkChannelConfig__SWIG_0(void) { return g_dummy_chan_cfg; }
void *CSharp_new_AkChannelConfig__SWIG_1(uint32_t a, uint32_t b) { (void)a;(void)b; return g_dummy_chan_cfg; }
void  CSharp_delete_AkChannelConfig(void *p) { (void)p; }

/* ==== Lifecycle ==== */
int32_t CSharp_Init(void *settings) {
    (void)settings;
    if (g_initialized) return AK_SUCCESS;
    g_bnk = r2_bnk_create();
    g_mx = r2_mixer_create(g_bnk);
    r2_mixer_set_end_callback(g_mx, on_mixer_voice_end, NULL);
    r2_audio_ios_start(g_mx);
    g_initialized = 1;
    fprintf(stderr, "[R2Audio] Native Wwise arm64 runtime initialized\n");
    return AK_SUCCESS;
}

void CSharp_Term(void) {
    if (!g_initialized) return;
    g_initialized = 0;
    r2_audio_ios_stop();
    if (g_mx)  { r2_mixer_destroy(g_mx); g_mx = NULL; }
    if (g_bnk) { r2_bnk_destroy(g_bnk); g_bnk = NULL; }
    pthread_mutex_lock(&g_cb_lock);
    free_cb_list(g_cb_head); g_cb_head = g_cb_tail = NULL;
    free_cb_list(g_cb_locked_head); g_cb_locked_head = NULL;
    pthread_mutex_unlock(&g_cb_lock);
}

int8_t CSharp_IsInitialized(void) {
    return g_initialized ? 1 : 0;
}

int32_t CSharp_RenderAudio__SWIG_0(int8_t allowSync) { (void)allowSync; return AK_SUCCESS; }
int32_t CSharp_RenderAudio__SWIG_1(void) { return AK_SUCCESS; }

int32_t CSharp_Suspend__SWIG_0(int8_t renderAnyway, int8_t fadeOut) {
    (void)renderAnyway; (void)fadeOut;
    if (g_mx) r2_mixer_suspend(g_mx, 1);
    r2_audio_ios_set_suspended(1);
    return AK_SUCCESS;
}
int32_t CSharp_Suspend__SWIG_1(int8_t renderAnyway) { return CSharp_Suspend__SWIG_0(renderAnyway, 1); }
int32_t CSharp_Suspend__SWIG_2(void) { return CSharp_Suspend__SWIG_0(0, 1); }

int32_t CSharp_WakeupFromSuspend__SWIG_0(uint32_t delayMs) {
    (void)delayMs;
    if (g_mx) r2_mixer_suspend(g_mx, 0);
    r2_audio_ios_set_suspended(0);
    return AK_SUCCESS;
}
int32_t CSharp_WakeupFromSuspend__SWIG_1(void) { return CSharp_WakeupFromSuspend__SWIG_0(0); }

/* ==== Paths & IDs ==== */
#include <sys/stat.h>

static int dir_has_init_bnk(const char *dir) {
    if (!dir || !dir[0]) return 0;
    char p[1024];
    snprintf(p, sizeof(p), "%s/Init.bnk", dir);
    struct stat sb;
    return stat(p, &sb) == 0;
}

int32_t CSharp_SetBasePath(const uint16_t *path_u16) {
    char buf[1024];
    utf16_to_utf8(path_u16, buf, sizeof(buf));
    size_t l = strlen(buf);
    while (l > 1 && (buf[l - 1] == '/' || buf[l - 1] == '\\')) buf[--l] = '\0';
    for (size_t i = 0; i < l; i++) if (buf[i] == '\\') buf[i] = '/';
    if (g_bnk && l > 0) {
        r2_bnk_set_base_path(g_bnk, buf);
        fprintf(stderr, "[R2Audio] SetBasePath = %s (Init.bnk=%d)\n", buf, dir_has_init_bnk(buf));
    }
    return AK_SUCCESS;
}

int32_t CSharp_AddBasePath(const uint16_t *path_u16) {
    char buf[1024];
    utf16_to_utf8(path_u16, buf, sizeof(buf));
    size_t l = strlen(buf);
    while (l > 1 && (buf[l - 1] == '/' || buf[l - 1] == '\\')) buf[--l] = '\0';
    for (size_t i = 0; i < l; i++) if (buf[i] == '\\') buf[i] = '/';
    if (g_bnk && l > 0) {
        const char *cur = r2_bnk_get_base_path(g_bnk);
        if (!cur || !dir_has_init_bnk(cur)) {
            if (dir_has_init_bnk(buf) || !cur) {
                r2_bnk_set_base_path(g_bnk, buf);
                fprintf(stderr, "[R2Audio] AddBasePath -> %s (Init.bnk=%d)\n", buf, dir_has_init_bnk(buf));
            }
        }
    }
    return AK_SUCCESS;
}

int32_t CSharp_SetCurrentLanguage(const uint16_t *lang_u16) { (void)lang_u16; return AK_SUCCESS; }

uint32_t CSharp_GetIDFromString__SWIG_0(const uint16_t *str_u16) {
    char buf[512];
    utf16_to_utf8(str_u16, buf, sizeof(buf));
    return r2_fnv1_lower(buf);
}

/* ==== Outputs ==== */
int32_t CSharp_AddOutput__SWIG_0(void *s, uint64_t *out_id, uint64_t *listeners, uint32_t n) {
    (void)s; (void)listeners; (void)n;
    if (out_id) *out_id = 1;
    return AK_SUCCESS;
}
int32_t CSharp_AddOutput__SWIG_1(void *s, uint64_t *out_id, uint64_t *listeners) {
    return CSharp_AddOutput__SWIG_0(s, out_id, listeners, 0);
}
int32_t CSharp_AddOutput__SWIG_2(void *s, uint64_t *out_id) {
    return CSharp_AddOutput__SWIG_0(s, out_id, NULL, 0);
}
int32_t CSharp_AddOutput__SWIG_3(void *s) {
    return CSharp_AddOutput__SWIG_0(s, NULL, NULL, 0);
}

/* ==== SoundBanks ==== */
static int32_t do_load_bank_str(const uint16_t *name_u16, uint32_t *out_bid,
                                void *cb_fn, void *cookie) {
    (void)cb_fn;
    char name[512];
    utf16_to_utf8(name_u16, name, sizeof(name));
    uint32_t bid = 0;
    if (g_bnk) {
        r2_bnk_load_name(g_bnk, name, &bid);
    }
    if (out_bid) *out_bid = bid;
    /* AkSoundEngine.LoadBank passes in_pfnCallback=IntPtr.Zero and puts BankCallbackPackage hash in cookie */
    if (cookie != NULL) {
        enqueue_bank_cb((uintptr_t)cookie, bid, AK_SUCCESS);
    }
    return AK_SUCCESS;
}

int32_t CSharp_LoadBank__SWIG_0(const uint16_t *n, uint32_t *bid, uint32_t bt) { (void)bt; return do_load_bank_str(n, bid, NULL, NULL); }
int32_t CSharp_LoadBank__SWIG_1(const uint16_t *n, uint32_t *bid) { return do_load_bank_str(n, bid, NULL, NULL); }
int32_t CSharp_LoadBank__SWIG_4(uint32_t bid, uint32_t bt) { (void)bid; (void)bt; return AK_SUCCESS; }
int32_t CSharp_LoadBank__SWIG_5(uint32_t bid) { (void)bid; return AK_SUCCESS; }
int32_t CSharp_LoadBank__SWIG_6(const uint16_t *n, void *cb, void *ck, uint32_t *bid, uint32_t bt) { (void)bt; return do_load_bank_str(n, bid, cb, ck); }
int32_t CSharp_LoadBank__SWIG_7(const uint16_t *n, void *cb, void *ck, uint32_t *bid) { return do_load_bank_str(n, bid, cb, ck); }
int32_t CSharp_LoadBank__SWIG_10(uint32_t bid, void *cb, void *ck, uint32_t bt) { (void)cb;(void)bt; if (ck) enqueue_bank_cb((uintptr_t)ck, bid, AK_SUCCESS); return AK_SUCCESS; }
int32_t CSharp_LoadBank__SWIG_11(uint32_t bid, void *cb, void *ck) { (void)cb; if (ck) enqueue_bank_cb((uintptr_t)ck, bid, AK_SUCCESS); return AK_SUCCESS; }

int32_t CSharp_UnloadBank__SWIG_0(const uint16_t *n, void *m, uint32_t bt) { (void)n;(void)m;(void)bt; return AK_SUCCESS; }
int32_t CSharp_UnloadBank__SWIG_1(const uint16_t *n, void *m) { (void)n;(void)m; return AK_SUCCESS; }
int32_t CSharp_UnloadBank__SWIG_4(uint32_t bid, void *m, uint32_t bt) { (void)bid;(void)m;(void)bt; return AK_SUCCESS; }
int32_t CSharp_UnloadBank__SWIG_5(uint32_t bid, void *m) { (void)bid;(void)m; return AK_SUCCESS; }
int32_t CSharp_UnloadBank__SWIG_6(const uint16_t *n, void *m, void *cb, void *ck, uint32_t bt) { (void)cb;(void)m;(void)bt; if (ck) enqueue_bank_cb((uintptr_t)ck, CSharp_GetIDFromString__SWIG_0(n), AK_SUCCESS); return AK_SUCCESS; }
int32_t CSharp_UnloadBank__SWIG_7(const uint16_t *n, void *m, void *cb, void *ck) { (void)cb;(void)m; if (ck) enqueue_bank_cb((uintptr_t)ck, CSharp_GetIDFromString__SWIG_0(n), AK_SUCCESS); return AK_SUCCESS; }
int32_t CSharp_UnloadBank__SWIG_10(uint32_t bid, void *m, void *cb, void *ck, uint32_t bt) { (void)cb;(void)m;(void)bt; if (ck) enqueue_bank_cb((uintptr_t)ck, bid, AK_SUCCESS); return AK_SUCCESS; }
int32_t CSharp_UnloadBank__SWIG_11(uint32_t bid, void *m, void *cb, void *ck) { (void)cb;(void)m; if (ck) enqueue_bank_cb((uintptr_t)ck, bid, AK_SUCCESS); return AK_SUCCESS; }

/* ==== GameObjects & Spatialization ==== */
int32_t CSharp_RegisterGameObjInternal(uint64_t go_id) {
    if (g_mx) r2_mixer_register_obj(g_mx, go_id);
    return AK_SUCCESS;
}
int32_t CSharp_RegisterGameObjInternal_WithName(uint64_t go_id, const uint16_t *name) {
    (void)name;
    if (g_mx) r2_mixer_register_obj(g_mx, go_id);
    return AK_SUCCESS;
}
int32_t CSharp_UnregisterGameObjInternal(uint64_t go_id) {
    if (g_mx) r2_mixer_unregister_obj(g_mx, go_id);
    return AK_SUCCESS;
}
int32_t CSharp_AddDefaultListener(uint64_t go_id) {
    if (g_mx && go_id) r2_mixer_set_default_listener(g_mx, go_id);
    return AK_SUCCESS;
}
int32_t CSharp_SetDefaultListeners(const uint64_t *listeners, uint32_t count) {
    if (g_mx && listeners && count > 0 && listeners[0] != 0)
        r2_mixer_set_default_listener(g_mx, listeners[0]);
    return AK_SUCCESS;
}
int32_t CSharp_SetListeners(uint64_t emitter, const uint64_t *listeners, uint32_t count) {
    (void)emitter;
    if (g_mx && listeners && count > 0 && listeners[0] != 0)
        r2_mixer_set_default_listener(g_mx, listeners[0]);
    return AK_SUCCESS;
}
int32_t CSharp_RegisterSpatialAudioListener(uint64_t go_id) {
    if (g_mx && go_id) r2_mixer_set_default_listener(g_mx, go_id);
    return AK_SUCCESS;
}
int32_t CSharp_AddListener(uint64_t emitter, uint64_t listener) {
    (void)emitter;
    if (g_mx && listener) r2_mixer_set_default_listener(g_mx, listener);
    return AK_SUCCESS;
}
int32_t CSharp_RemoveListener(uint64_t e, uint64_t l) { (void)e;(void)l; return AK_SUCCESS; }
int32_t CSharp_SetObjectPosition(uint64_t go_id, R2Vec3 pos, R2Vec3 fwd, R2Vec3 up) {
    if (g_mx) r2_mixer_set_obj_pos(g_mx, go_id, pos.x, pos.y, pos.z, fwd.x, fwd.y, fwd.z, up.x, up.y, up.z);
    return AK_SUCCESS;
}

/* ==== Events ==== */
uint32_t CSharp_PostEvent__SWIG_0(uint32_t eid, uint64_t gid, uint32_t flags, void *cb, void *ck, uint32_t nExt, void *ext, uint32_t pid) {
    (void)cb; (void)nExt; (void)ext; (void)pid;
    if (!g_mx) return 0;
    return r2_mixer_post_event(g_mx, eid, gid, ck ? flags : 0, (uintptr_t)ck);
}
uint32_t CSharp_PostEvent__SWIG_1(uint32_t eid, uint64_t gid, uint32_t flags, void *cb, void *ck, uint32_t nExt, void *ext) {
    return CSharp_PostEvent__SWIG_0(eid, gid, flags, cb, ck, nExt, ext, 0);
}
uint32_t CSharp_PostEvent__SWIG_2(uint32_t eid, uint64_t gid, uint32_t flags, void *cb, void *ck) {
    return CSharp_PostEvent__SWIG_0(eid, gid, flags, cb, ck, 0, NULL, 0);
}
uint32_t CSharp_PostEvent__SWIG_3(uint32_t eid, uint64_t gid) {
    return CSharp_PostEvent__SWIG_0(eid, gid, 0, NULL, NULL, 0, NULL, 0);
}
uint32_t CSharp_PostEvent__SWIG_4(const uint16_t *name, uint64_t gid, uint32_t flags, void *cb, void *ck, uint32_t nExt, void *ext, uint32_t pid) {
    return CSharp_PostEvent__SWIG_0(CSharp_GetIDFromString__SWIG_0(name), gid, flags, cb, ck, nExt, ext, pid);
}
uint32_t CSharp_PostEvent__SWIG_5(const uint16_t *name, uint64_t gid, uint32_t flags, void *cb, void *ck, uint32_t nExt, void *ext) {
    return CSharp_PostEvent__SWIG_4(name, gid, flags, cb, ck, nExt, ext, 0);
}
uint32_t CSharp_PostEvent__SWIG_6(const uint16_t *name, uint64_t gid, uint32_t flags, void *cb, void *ck) {
    return CSharp_PostEvent__SWIG_4(name, gid, flags, cb, ck, 0, NULL, 0);
}
uint32_t CSharp_PostEvent__SWIG_7(const uint16_t *name, uint64_t gid) {
    return CSharp_PostEvent__SWIG_4(name, gid, 0, NULL, NULL, 0, NULL, 0);
}

void CSharp_StopPlayingID__SWIG_0(uint32_t pid, int32_t dur, int32_t curve) { (void)dur;(void)curve; if (g_mx) r2_mixer_stop_playing_id(g_mx, pid); }
void CSharp_StopPlayingID__SWIG_1(uint32_t pid, int32_t dur) { (void)dur; if (g_mx) r2_mixer_stop_playing_id(g_mx, pid); }
void CSharp_StopPlayingID__SWIG_2(uint32_t pid) { if (g_mx) r2_mixer_stop_playing_id(g_mx, pid); }

void CSharp_StopAll__SWIG_0(uint64_t gid) { if (g_mx) r2_mixer_stop_all(g_mx, gid); }
void CSharp_StopAll__SWIG_1(void) { if (g_mx) r2_mixer_stop_all(g_mx, 0); }

int32_t CSharp_ExecuteActionOnEvent__SWIG_0(uint32_t eid, int32_t act, uint64_t gid, int32_t dur, int32_t curve, uint32_t pid) {
    (void)dur;(void)curve;(void)pid;
    if (g_mx) r2_mixer_execute_action_on_event(g_mx, eid, act, gid);
    return AK_SUCCESS;
}
int32_t CSharp_ExecuteActionOnEvent__SWIG_1(uint32_t eid, int32_t act, uint64_t gid, int32_t d, int32_t c) { return CSharp_ExecuteActionOnEvent__SWIG_0(eid, act, gid, d, c, 0); }
int32_t CSharp_ExecuteActionOnEvent__SWIG_2(uint32_t eid, int32_t act, uint64_t gid, int32_t d) { return CSharp_ExecuteActionOnEvent__SWIG_0(eid, act, gid, d, 0, 0); }
int32_t CSharp_ExecuteActionOnEvent__SWIG_3(uint32_t eid, int32_t act, uint64_t gid) { return CSharp_ExecuteActionOnEvent__SWIG_0(eid, act, gid, 0, 0, 0); }
int32_t CSharp_ExecuteActionOnEvent__SWIG_4(uint32_t eid, int32_t act) { return CSharp_ExecuteActionOnEvent__SWIG_0(eid, act, 0, 0, 0, 0); }
int32_t CSharp_ExecuteActionOnEvent__SWIG_5(const uint16_t *n, int32_t act, uint64_t gid, int32_t d, int32_t c, uint32_t p) { return CSharp_ExecuteActionOnEvent__SWIG_0(CSharp_GetIDFromString__SWIG_0(n), act, gid, d, c, p); }
int32_t CSharp_ExecuteActionOnEvent__SWIG_6(const uint16_t *n, int32_t act, uint64_t gid, int32_t d, int32_t c) { return CSharp_ExecuteActionOnEvent__SWIG_5(n, act, gid, d, c, 0); }
int32_t CSharp_ExecuteActionOnEvent__SWIG_7(const uint16_t *n, int32_t act, uint64_t gid, int32_t d) { return CSharp_ExecuteActionOnEvent__SWIG_5(n, act, gid, d, 0, 0); }
int32_t CSharp_ExecuteActionOnEvent__SWIG_8(const uint16_t *n, int32_t act, uint64_t gid) { return CSharp_ExecuteActionOnEvent__SWIG_5(n, act, gid, 0, 0, 0); }
int32_t CSharp_ExecuteActionOnEvent__SWIG_9(const uint16_t *n, int32_t act) { return CSharp_ExecuteActionOnEvent__SWIG_5(n, act, 0, 0, 0, 0); }

void CSharp_ExecuteActionOnPlayingID__SWIG_0(int32_t act, uint32_t pid, int32_t d, int32_t c) { (void)d;(void)c; if (act == 0 && g_mx) r2_mixer_stop_playing_id(g_mx, pid); }
void CSharp_ExecuteActionOnPlayingID__SWIG_1(int32_t act, uint32_t pid, int32_t d) { CSharp_ExecuteActionOnPlayingID__SWIG_0(act, pid, d, 0); }
void CSharp_ExecuteActionOnPlayingID__SWIG_2(int32_t act, uint32_t pid) { CSharp_ExecuteActionOnPlayingID__SWIG_0(act, pid, 0, 0); }

/* ==== States, Switches, RTPCs ==== */
int32_t CSharp_SetState__SWIG_0(uint32_t group_id, uint32_t state_id) {
    if (g_mx) r2_mixer_set_state(g_mx, group_id, state_id);
    return AK_SUCCESS;
}
int32_t CSharp_SetState__SWIG_1(const uint16_t *g, const uint16_t *s) {
    return CSharp_SetState__SWIG_0(CSharp_GetIDFromString__SWIG_0(g), CSharp_GetIDFromString__SWIG_0(s));
}
int32_t CSharp_SetSwitch__SWIG_0(uint32_t group_id, uint32_t switch_id, uint64_t go_id) {
    if (g_mx) r2_mixer_set_switch(g_mx, group_id, switch_id, go_id);
    return AK_SUCCESS;
}
int32_t CSharp_SetSwitch__SWIG_1(const uint16_t *g, const uint16_t *s, uint64_t go_id) {
    return CSharp_SetSwitch__SWIG_0(CSharp_GetIDFromString__SWIG_0(g), CSharp_GetIDFromString__SWIG_0(s), go_id);
}

int32_t CSharp_SetRTPCValue__SWIG_0(uint32_t id, float v, uint64_t g, int32_t d, int32_t c, int8_t b) { (void)g;(void)d;(void)c;(void)b; if (g_mx) r2_mixer_set_rtpc(g_mx, id, v); return AK_SUCCESS; }
int32_t CSharp_SetRTPCValue__SWIG_1(uint32_t id, float v, uint64_t g, int32_t d, int32_t c) { return CSharp_SetRTPCValue__SWIG_0(id, v, g, d, c, 0); }
int32_t CSharp_SetRTPCValue__SWIG_2(uint32_t id, float v, uint64_t g, int32_t d) { return CSharp_SetRTPCValue__SWIG_0(id, v, g, d, 0, 0); }
int32_t CSharp_SetRTPCValue__SWIG_3(uint32_t id, float v, uint64_t g) { return CSharp_SetRTPCValue__SWIG_0(id, v, g, 0, 0, 0); }
int32_t CSharp_SetRTPCValue__SWIG_4(uint32_t id, float v) { return CSharp_SetRTPCValue__SWIG_0(id, v, 0, 0, 0, 0); }
int32_t CSharp_SetRTPCValue__SWIG_5(const uint16_t *n, float v, uint64_t g, int32_t d, int32_t c, int8_t b) { return CSharp_SetRTPCValue__SWIG_0(CSharp_GetIDFromString__SWIG_0(n), v, g, d, c, b); }
int32_t CSharp_SetRTPCValue__SWIG_6(const uint16_t *n, float v, uint64_t g, int32_t d, int32_t c) { return CSharp_SetRTPCValue__SWIG_5(n, v, g, d, c, 0); }
int32_t CSharp_SetRTPCValue__SWIG_7(const uint16_t *n, float v, uint64_t g, int32_t d) { return CSharp_SetRTPCValue__SWIG_5(n, v, g, d, 0, 0); }
int32_t CSharp_SetRTPCValue__SWIG_8(const uint16_t *n, float v, uint64_t g) { return CSharp_SetRTPCValue__SWIG_5(n, v, g, 0, 0, 0); }
int32_t CSharp_SetRTPCValue__SWIG_9(const uint16_t *n, float v) { return CSharp_SetRTPCValue__SWIG_5(n, v, 0, 0, 0, 0); }

/* ==== AkCallbackSerializer & Callback Info Accessors ==== */
int32_t CSharp_AkCallbackSerializer_Init(void) { return AK_SUCCESS; }
void    CSharp_AkCallbackSerializer_Term(void) {
    pthread_mutex_lock(&g_cb_lock);
    free_cb_list(g_cb_head); g_cb_head = g_cb_tail = NULL;
    free_cb_list(g_cb_locked_head); g_cb_locked_head = NULL;
    pthread_mutex_unlock(&g_cb_lock);
}
void *CSharp_AkCallbackSerializer_Lock(void) {
    pthread_mutex_lock(&g_cb_lock);
    free_cb_list(g_cb_locked_head);
    g_cb_locked_head = g_cb_head;
    g_cb_head = g_cb_tail = NULL;
    pthread_mutex_unlock(&g_cb_lock);
    return (void *)g_cb_locked_head;
}
void CSharp_AkCallbackSerializer_Unlock(void) {
    pthread_mutex_lock(&g_cb_lock);
    free_cb_list(g_cb_locked_head);
    g_cb_locked_head = NULL;
    pthread_mutex_unlock(&g_cb_lock);
}

void    *CSharp_AkSerializedCallbackHeader_pPackage_get(void *hdr) { return hdr ? (void *)((R2CbNode *)hdr)->pPackage : NULL; }
uint32_t CSharp_AkSerializedCallbackHeader_eType_get(void *hdr)    { return hdr ? ((R2CbNode *)hdr)->eType : 0; }
void    *CSharp_AkSerializedCallbackHeader_GetData(void *hdr)      { return hdr; }
void    *CSharp_AkSerializedCallbackHeader_pNext_get(void *hdr)    { return hdr ? (void *)((R2CbNode *)hdr)->pNext : NULL; }

uint32_t CSharp_AkBankCallbackInfo_bankID_get(void *info)          { return info ? ((R2CbNode *)info)->bankID : 0; }
void    *CSharp_AkBankCallbackInfo_inMemoryBankPtr_get(void *info) { return info ? (void *)((R2CbNode *)info)->inMemoryBankPtr : NULL; }
int32_t  CSharp_AkBankCallbackInfo_loadResult_get(void *info)      { return info ? ((R2CbNode *)info)->loadResult : AK_SUCCESS; }

uint32_t CSharp_AkEventCallbackInfo_playingID_get(void *info)      { return info ? ((R2CbNode *)info)->playingID : 0; }
uint32_t CSharp_AkEventCallbackInfo_eventID_get(void *info)        { return info ? ((R2CbNode *)info)->eventID : 0; }
void    *CSharp_AkEventCallbackInfo_SWIGUpcast(void *info)         { return info; }
void    *CSharp_AkCallbackInfo_pCookie_get(void *info)             { return info ? (void *)((R2CbNode *)info)->pCookie : NULL; }
uint64_t CSharp_AkCallbackInfo_gameObjID_get(void *info)           { return info ? ((R2CbNode *)info)->gameObjID : 0; }
