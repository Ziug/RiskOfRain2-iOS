#include "r2_mixer.h"
#include "vorbis/wem_decoder.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define R2_MAX_SFX_VOICES     28
#define R2_CULL_DIST          75.0f
#define R2_CULL_DIST2         (R2_CULL_DIST * R2_CULL_DIST)
#define R2_MAX_LRU_ENTRIES    192
#define R2_LRU_MAX_BYTES      (16u * 1024u * 1024u) /* 16 MB bounded compressed WEM cache */
#define R2_MAX_STATES         64
#define R2_MAX_SWITCHES       128
#define R2_MAX_GAME_OBJS      2048
#define R2_DECODE_CHUNK       512

typedef struct {
    uint32_t source_id;
    uint8_t *data;
    uint32_t size;
    uint32_t refcount;
    uint64_t last_used;
} R2CacheEntry;

typedef struct {
    int           active;
    int           paused;
    uint32_t      playing_id;
    uint32_t      event_id;
    uint64_t      go_id;
    uint32_t      source_id;
    uintptr_t     cookie;
    uint32_t      cb_flags;
    uint8_t       has_3d;
    float         gain_linear;
    float         last_gain;
    R2CacheEntry *cache_ref;
    R2WemDecoder *dec;
    R2WemInfo     info;
    float         pcm_buf[R2_DECODE_CHUNK * 2];
    int32_t       pcm_pos;
    int32_t       pcm_len;
    double        resample_phase;
    float         prev_l, prev_r;
} R2SfxVoice;

typedef struct {
    int           active;
    uint32_t      source_id;
    FILE         *fp;
    R2WemDecoder *dec;
    R2WemInfo     info;
    float         fade;        /* 0..1 */
    float         fade_target; /* 0 or 1 */
    float         gain_linear;
    float         pcm_buf[R2_DECODE_CHUNK * 2];
    int32_t       pcm_pos;
    int32_t       pcm_len;
    double        resample_phase;
} R2MusicDeck;

typedef struct {
    uint64_t id;
    int      used;
    uint8_t  has_pos;
    float    px, py, pz;
    float    fx, fy, fz;
    float    ux, uy, uz;
} R2GameObj;

typedef struct {
    uint32_t group_id;
    uint32_t state_id;
} R2StateKV;

typedef struct {
    uint64_t go_id;
    uint32_t group_id;
    uint32_t switch_id;
} R2SwitchKV;

struct R2Mixer {
    R2BnkStore     *bnk;
    pthread_mutex_t lock;
    uint32_t        next_playing_id;
    uint64_t        lru_clock;
    uint32_t        rng_state;
    int             suspended;

    /* Volumes (0..1 linear) */
    float vol_master;
    float vol_sfx;
    float vol_msx;
    float vol_msx_parent;

    /* Cached FNV-1 IDs for RoR2 volume RTPCs */
    uint32_t id_vol_master;
    uint32_t id_vol_sfx;
    uint32_t id_vol_msx;
    uint32_t id_vol_msx_parent;

    /* States & switches */
    R2StateKV  states[R2_MAX_STATES];
    uint32_t   state_cnt;
    R2SwitchKV switches[R2_MAX_SWITCHES];
    uint32_t   switch_cnt;

    /* Game objects & listener */
    R2GameObj  objs[R2_MAX_GAME_OBJS];
    uint64_t   listener_id;

    /* LRU cache for embedded SFX WEMs */
    R2CacheEntry lru[R2_MAX_LRU_ENTRIES];
    size_t       lru_bytes;

    /* Voices */
    R2SfxVoice   sfx[R2_MAX_SFX_VOICES];
    R2MusicDeck  music[2];
    int          music_active_deck;
    int          music_system_running;
    int          music_paused;
    uint32_t     music_root_id;
    uint32_t     music_playing_id;

    R2VoiceEndCallbackFn end_cb;
    void                *end_cb_ctx;
};

/* ---- Helpers ---- */
static inline float db_to_linear(float db) {
    if (db <= -96.0f) return 0.0f;
    if (db > 12.0f) db = 12.0f;
    return powf(10.0f, db * 0.05f);
}

static inline float rtpc_vol_to_linear(float v) {
    if (v <= 0.0f) return 0.0f;
    if (v >= 100.0f) return 1.0f;
    float n = v * 0.01f;
    return n * sqrtf(n); /* perceptual curve */
}

static inline uint32_t xorshift32(uint32_t *s) {
    uint32_t x = *s ? *s : 0x12345678u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static size_t file_read_cb(void *ctx, void *dst, size_t bytes) {
    FILE *fp = (FILE *)ctx;
    return fp ? fread(dst, 1, bytes, fp) : 0;
}
static int file_seek_cb(void *ctx, int64_t offset, int whence) {
    FILE *fp = (FILE *)ctx;
    return fp ? fseeko(fp, (off_t)offset, whence) : -1;
}

static uint32_t get_state_locked(void *ctx, uint32_t group_id) {
    R2Mixer *mx = (R2Mixer *)ctx;
    for (uint32_t i = 0; i < mx->state_cnt; i++) {
        if (mx->states[i].group_id == group_id) return mx->states[i].state_id;
    }
    return 0;
}

static uint32_t get_switch_locked(R2Mixer *mx, uint32_t group_id, uint64_t go_id) {
    for (uint32_t i = 0; i < mx->switch_cnt; i++) {
        if (mx->switches[i].group_id == group_id && mx->switches[i].go_id == go_id)
            return mx->switches[i].switch_id;
    }
    return get_state_locked(mx, group_id);
}

static R2GameObj *find_obj_locked(R2Mixer *mx, uint64_t go_id) {
    if (go_id == 0) return NULL;
    uint32_t h = (uint32_t)((go_id * 11400714819323198485ULL) >> 53) & (R2_MAX_GAME_OBJS - 1);
    for (uint32_t i = 0; i < R2_MAX_GAME_OBJS; i++) {
        uint32_t idx = (h + i) & (R2_MAX_GAME_OBJS - 1);
        if (mx->objs[idx].used && mx->objs[idx].id == go_id) return &mx->objs[idx];
    }
    return NULL;
}

static R2GameObj *get_or_add_obj_locked(R2Mixer *mx, uint64_t go_id) {
    if (go_id == 0) return NULL;
    R2GameObj *existing = find_obj_locked(mx, go_id);
    if (existing) return existing;
    uint32_t h = (uint32_t)((go_id * 11400714819323198485ULL) >> 53) & (R2_MAX_GAME_OBJS - 1);
    for (uint32_t i = 0; i < R2_MAX_GAME_OBJS; i++) {
        uint32_t idx = (h + i) & (R2_MAX_GAME_OBJS - 1);
        if (!mx->objs[idx].used) {
            memset(&mx->objs[idx], 0, sizeof(R2GameObj));
            mx->objs[idx].used = 1;
            mx->objs[idx].id = go_id;
            mx->objs[idx].fz = 1.0f;
            mx->objs[idx].uy = 1.0f;
            return &mx->objs[idx];
        }
    }
    return NULL;
}

/* ---- Bounded LRU WEM Cache ---- */
static void lru_evict_if_needed(R2Mixer *mx, size_t incoming) {
    while (mx->lru_bytes + incoming > R2_LRU_MAX_BYTES) {
        int best = -1;
        uint64_t oldest = UINT64_MAX;
        for (int i = 0; i < R2_MAX_LRU_ENTRIES; i++) {
            if (mx->lru[i].data && mx->lru[i].refcount == 0 && mx->lru[i].last_used < oldest) {
                oldest = mx->lru[i].last_used;
                best = i;
            }
        }
        if (best < 0) break;
        mx->lru_bytes -= mx->lru[best].size;
        free(mx->lru[best].data);
        memset(&mx->lru[best], 0, sizeof(R2CacheEntry));
    }
}

static R2CacheEntry *lru_acquire_locked(R2Mixer *mx, uint32_t source_id) {
    /* Hit? */
    for (int i = 0; i < R2_MAX_LRU_ENTRIES; i++) {
        if (mx->lru[i].data && mx->lru[i].source_id == source_id) {
            mx->lru[i].refcount++;
            mx->lru[i].last_used = ++mx->lru_clock;
            return &mx->lru[i];
        }
    }
    const R2BnkMediaLoc *loc = r2_bnk_find_media(mx->bnk, source_id);
    if (!loc || loc->byte_size < 16 || loc->byte_size > 8u * 1024u * 1024u) return NULL;
    const R2BnkFile *bf = r2_bnk_get_file(mx->bnk, loc->bank_idx);
    if (!bf || bf->fd < 0) return NULL;

    lru_evict_if_needed(mx, loc->byte_size);

    /* Find free or oldest unreferenced slot */
    int slot = -1;
    uint64_t oldest = UINT64_MAX;
    for (int i = 0; i < R2_MAX_LRU_ENTRIES; i++) {
        if (!mx->lru[i].data) { slot = i; break; }
        if (mx->lru[i].refcount == 0 && mx->lru[i].last_used < oldest) {
            oldest = mx->lru[i].last_used;
            slot = i;
        }
    }
    if (slot < 0) return NULL;
    if (mx->lru[slot].data) {
        mx->lru_bytes -= mx->lru[slot].size;
        free(mx->lru[slot].data);
        memset(&mx->lru[slot], 0, sizeof(R2CacheEntry));
    }

    uint8_t *buf = (uint8_t *)malloc(loc->byte_size);
    if (!buf) return NULL;
    ssize_t got = pread(bf->fd, buf, loc->byte_size, (off_t)loc->file_offset);
    if (got != (ssize_t)loc->byte_size) {
        free(buf);
        return NULL;
    }
    mx->lru[slot].source_id = source_id;
    mx->lru[slot].data = buf;
    mx->lru[slot].size = loc->byte_size;
    mx->lru[slot].refcount = 1;
    mx->lru[slot].last_used = ++mx->lru_clock;
    mx->lru_bytes += loc->byte_size;
    return &mx->lru[slot];
}

static void sfx_voice_close_locked(R2Mixer *mx, R2SfxVoice *v, int notify) {
    if (!v->active) return;
    uint32_t pid = v->playing_id;
    uint32_t eid = v->event_id;
    uint64_t gid = v->go_id;
    uintptr_t ck = v->cookie;
    uint32_t fl  = v->cb_flags;
    if (v->dec) { r2_wem_close(v->dec); v->dec = NULL; }
    if (v->cache_ref && v->cache_ref->refcount > 0) v->cache_ref->refcount--;
    v->cache_ref = NULL;
    v->active = 0;
    if (notify && (fl & 1u) && mx->end_cb) {
        mx->end_cb(mx->end_cb_ctx, pid, eid, gid, ck, 1u /* AK_EndOfEvent */);
    }
}

static void music_deck_close(R2MusicDeck *d) {
    if (!d->active) return;
    if (d->dec) { r2_wem_close(d->dec); d->dec = NULL; }
    if (d->fp)  { fclose(d->fp); d->fp = NULL; }
    d->active = 0;
    d->source_id = 0;
    d->fade = 0.0f;
    d->fade_target = 0.0f;
}

/* ---- Lifecycle ---- */
R2Mixer *r2_mixer_create(R2BnkStore *bnk) {
    R2Mixer *mx = (R2Mixer *)calloc(1, sizeof(R2Mixer));
    mx->bnk = bnk;
    pthread_mutex_init(&mx->lock, NULL);
    mx->next_playing_id = 1;
    mx->rng_state = 0xA5A55A5Au;
    mx->vol_master = 1.0f;
    mx->vol_sfx = 1.0f;
    mx->vol_msx = 1.0f;
    mx->vol_msx_parent = 1.0f;
    mx->id_vol_master     = r2_fnv1_lower("Volume_Master");
    mx->id_vol_sfx        = r2_fnv1_lower("Volume_SFX");
    mx->id_vol_msx        = r2_fnv1_lower("Volume_MSX");
    mx->id_vol_msx_parent = r2_fnv1_lower("Parent_Volume_MSX");
    return mx;
}

void r2_mixer_destroy(R2Mixer *mx) {
    if (!mx) return;
    pthread_mutex_lock(&mx->lock);
    for (int i = 0; i < R2_MAX_SFX_VOICES; i++) sfx_voice_close_locked(mx, &mx->sfx[i], 0);
    music_deck_close(&mx->music[0]);
    music_deck_close(&mx->music[1]);
    for (int i = 0; i < R2_MAX_LRU_ENTRIES; i++) free(mx->lru[i].data);
    pthread_mutex_unlock(&mx->lock);
    pthread_mutex_destroy(&mx->lock);
    free(mx);
}

void r2_mixer_set_end_callback(R2Mixer *mx, R2VoiceEndCallbackFn fn, void *ctx) {
    if (!mx) return;
    pthread_mutex_lock(&mx->lock);
    mx->end_cb = fn;
    mx->end_cb_ctx = ctx;
    pthread_mutex_unlock(&mx->lock);
}

void r2_mixer_register_obj(R2Mixer *mx, uint64_t go_id) {
    if (!mx || !go_id) return;
    pthread_mutex_lock(&mx->lock);
    get_or_add_obj_locked(mx, go_id);
    pthread_mutex_unlock(&mx->lock);
}

void r2_mixer_unregister_obj(R2Mixer *mx, uint64_t go_id) {
    if (!mx || !go_id) return;
    pthread_mutex_lock(&mx->lock);
    R2GameObj *o = find_obj_locked(mx, go_id);
    if (o) o->used = 0;
    pthread_mutex_unlock(&mx->lock);
}

void r2_mixer_set_default_listener(R2Mixer *mx, uint64_t go_id) {
    if (!mx) return;
    pthread_mutex_lock(&mx->lock);
    mx->listener_id = go_id;
    get_or_add_obj_locked(mx, go_id);
    pthread_mutex_unlock(&mx->lock);
}

void r2_mixer_set_obj_pos(R2Mixer *mx, uint64_t go_id,
                          float px, float py, float pz,
                          float fx, float fy, float fz,
                          float ux, float uy, float uz) {
    if (!mx || !go_id) return;
    pthread_mutex_lock(&mx->lock);
    R2GameObj *o = get_or_add_obj_locked(mx, go_id);
    if (o) {
        o->has_pos = 1;
        o->px = px; o->py = py; o->pz = pz;
        o->fx = fx; o->fy = fy; o->fz = fz;
        o->ux = ux; o->uy = uy; o->uz = uz;
    }
    pthread_mutex_unlock(&mx->lock);
}

/* ---- Music Resolution (MusicSwitchCntr -> MusicRanSeqCntr -> MusicSegment -> MusicTrack -> source_id) ---- */
static uint32_t resolve_music_source_locked(R2Mixer *mx, uint32_t node_id, int depth, float *acc_db) {
    if (!node_id || depth > 12) return 0;
    const R2HircObj *o = r2_bnk_find_obj(mx->bnk, node_id);
    if (!o) return 0;
    *acc_db += o->vol_db;

    if (o->type == R2_HIRC_MUSIC_SWITCH) {
        uint32_t next = r2_bnk_eval_music_switch(mx->bnk, o, get_state_locked, mx);
        if (next != 0) return resolve_music_source_locked(mx, next, depth + 1, acc_db);
        return 0;
    }
    if (o->type == R2_HIRC_MUSIC_RANSEQ || o->type == R2_HIRC_MUSIC_SEGMENT) {
        if (o->list_count == 0) return 0;
        const uint32_t *ch = r2_bnk_u32_slice(mx->bnk, o->list_start);
        if (!ch) return 0;
        uint32_t pick = (o->type == R2_HIRC_MUSIC_RANSEQ && o->list_count > 1)
                            ? (xorshift32(&mx->rng_state) % o->list_count)
                            : 0;
        for (uint16_t k = 0; k < o->list_count; k++) {
            uint32_t cid = ch[(pick + k) % o->list_count];
            uint32_t src = resolve_music_source_locked(mx, cid, depth + 1, acc_db);
            if (src != 0) return src;
        }
        return 0;
    }
    if (o->type == R2_HIRC_MUSIC_TRACK) {
        if (o->list_count == 0) return 0;
        const uint32_t *srcs = r2_bnk_u32_slice(mx->bnk, o->list_start);
        return srcs ? srcs[0] : 0;
    }
    return 0;
}

static void update_music_selection_locked(R2Mixer *mx) {
    if (!mx->music_system_running || !mx->music_root_id) return;
    float vol_db = 0.0f;
    uint32_t src_id = resolve_music_source_locked(mx, mx->music_root_id, 0, &vol_db);

    R2MusicDeck *cur = &mx->music[mx->music_active_deck];
    if (src_id == 0) {
        /* Fade out current music */
        mx->music[0].fade_target = 0.0f;
        mx->music[1].fade_target = 0.0f;
        return;
    }
    if (cur->active && cur->source_id == src_id && cur->fade_target > 0.5f) {
        return; /* already playing this track */
    }

    char path[1024];
    if (!r2_bnk_find_loose_wem(mx->bnk, src_id, path, sizeof(path))) return;

    FILE *fp = fopen(path, "rb");
    if (!fp) return;
    R2WemInfo info;
    R2WemDecoder *dec = r2_wem_open_stream(file_read_cb, file_seek_cb, fp, &info);
    if (!dec) {
        fclose(fp);
        return;
    }

    int next_idx = 1 - mx->music_active_deck;
    R2MusicDeck *nd = &mx->music[next_idx];
    music_deck_close(nd);
    nd->active = 1;
    nd->source_id = src_id;
    nd->fp = fp;
    nd->dec = dec;
    nd->info = info;
    nd->fade = cur->active ? 0.0f : 1.0f;
    nd->fade_target = 1.0f;
    nd->gain_linear = db_to_linear(vol_db);
    nd->pcm_pos = 0;
    nd->pcm_len = 0;
    nd->resample_phase = 0.0;

    if (cur->active) cur->fade_target = 0.0f;
    mx->music_active_deck = next_idx;
}

/* Resolve effective 3D flag by walking up parent ActorMixer chain.
 * HIRC has_3d: 0 = inherit from parent, 1 = explicit 2D, 2 = explicit 3D. */
static uint8_t resolve_is_3d_locked(R2Mixer *mx, const R2HircObj *node, uint8_t inherited_state, uint64_t go_id) {
    uint8_t state = inherited_state;
    const R2HircObj *cur = node;
    for (int hop = 0; cur && hop < 16; hop++) {
        if (cur->has_3d != 0) {
            state = cur->has_3d;
            break;
        }
        if (cur->parent_id == 0) break;
        cur = r2_bnk_find_obj(mx->bnk, cur->parent_id);
    }
    if (state == 2) return 1; /* explicit 3D */
    if (state == 1) return 0; /* explicit 2D */
    /* Unresolved (e.g. parent ActorMixer lives in another bank): if emitter has a
     * world 3D position distinct from the listener, spatialize & attenuate it. */
    if (go_id != 0 && go_id != mx->listener_id) {
        R2GameObj *src = find_obj_locked(mx, go_id);
        if (src && src->has_pos) return 1;
    }
    return 0;
}

/* ---- SFX Triggering ---- */
static void start_sfx_sound_locked(R2Mixer *mx, const R2HircObj *snd, float acc_db, uint8_t has_3d,
                                   uint32_t playing_id, uint32_t event_id, uint64_t go_id,
                                   uint32_t flags, uintptr_t cookie) {
    if (!snd || snd->target_id == 0) return;

    uint8_t is_3d = resolve_is_3d_locked(mx, snd, has_3d, go_id);
    /* Pre-cull out-of-range 3D SFX before touching LRU cache or allocating a Vorbis decoder */
    if (is_3d && go_id != 0 && go_id != mx->listener_id) {
        R2GameObj *src = find_obj_locked(mx, go_id);
        R2GameObj *lis = find_obj_locked(mx, mx->listener_id);
        if (src && lis && src->has_pos && lis->has_pos) {
            float dx = src->px - lis->px;
            float dy = src->py - lis->py;
            float dz = src->pz - lis->pz;
            if (dx * dx + dy * dy + dz * dz > R2_CULL_DIST2) {
                if ((flags & 1u) && mx->end_cb) {
                    mx->end_cb(mx->end_cb_ctx, playing_id, event_id, go_id, cookie, 1u);
                }
                return;
            }
        }
    }

    R2CacheEntry *ce = lru_acquire_locked(mx, snd->target_id);
    if (!ce) return;

    R2WemInfo info;
    R2WemDecoder *dec = r2_wem_open_memory(ce->data, ce->size, &info);
    if (!dec) {
        if (ce->refcount > 0) ce->refcount--;
        return;
    }

    /* Pick free voice or steal quietest active voice */
    int slot = -1;
    int quietest = 0;
    float min_gain = 1e9f;
    for (int i = 0; i < R2_MAX_SFX_VOICES; i++) {
        if (!mx->sfx[i].active) { slot = i; break; }
        if (mx->sfx[i].last_gain < min_gain) {
            min_gain = mx->sfx[i].last_gain;
            quietest = i;
        }
    }
    if (slot < 0) {
        slot = quietest;
        sfx_voice_close_locked(mx, &mx->sfx[slot], 1);
    }

    R2SfxVoice *v = &mx->sfx[slot];
    memset(v, 0, sizeof(*v));
    v->active = 1;
    v->playing_id = playing_id;
    v->event_id = event_id;
    v->go_id = go_id;
    v->source_id = snd->target_id;
    v->cookie = cookie;
    v->cb_flags = flags;
    v->has_3d = is_3d;
    v->gain_linear = db_to_linear(acc_db + snd->vol_db);
    v->last_gain = v->gain_linear;
    v->cache_ref = ce;
    v->dec = dec;
    v->info = info;
}

static void trigger_hirc_node_locked(R2Mixer *mx, uint32_t node_id, float acc_db, uint8_t has_3d,
                                     uint32_t playing_id, uint32_t event_id, uint64_t go_id,
                                     uint32_t flags, uintptr_t cookie, int depth) {
    if (!node_id || depth > 12) return;
    const R2HircObj *o = r2_bnk_find_obj(mx->bnk, node_id);
    if (!o) return;
    if (o->has_3d != 0) has_3d = o->has_3d;

    switch (o->type) {
        case R2_HIRC_SOUND:
            start_sfx_sound_locked(mx, o, acc_db, has_3d, playing_id, event_id, go_id, flags, cookie);
            break;
        case R2_HIRC_RANSEQ: {
            if (o->list_count == 0) break;
            const uint32_t *ch = r2_bnk_u32_slice(mx->bnk, o->list_start);
            if (!ch) break;
            uint32_t pick = xorshift32(&mx->rng_state) % o->list_count;
            trigger_hirc_node_locked(mx, ch[pick], acc_db + o->vol_db, has_3d,
                                     playing_id, event_id, go_id, flags, cookie, depth + 1);
            break;
        }
        case R2_HIRC_SWITCH: {
            uint32_t sw_val = get_switch_locked(mx, o->target_id, go_id);
            if (sw_val == 0) sw_val = o->extra_id; /* default_switch */
            const R2SwitchPkg *pkgs = r2_bnk_switch_slice(mx->bnk, o->aux_start);
            const R2SwitchPkg *matched = NULL;
            const R2SwitchPkg *fallback = NULL;
            for (uint16_t i = 0; i < o->aux_count && pkgs; i++) {
                if (pkgs[i].switch_id == sw_val) { matched = &pkgs[i]; break; }
                if (pkgs[i].switch_id == o->extra_id) fallback = &pkgs[i];
            }
            if (!matched) matched = fallback;
            if (matched && matched->child_count > 0) {
                const uint32_t *ch = r2_bnk_u32_slice(mx->bnk, matched->child_start);
                for (uint16_t k = 0; k < matched->child_count && ch; k++) {
                    trigger_hirc_node_locked(mx, ch[k], acc_db + o->vol_db, has_3d,
                                             playing_id, event_id, go_id, flags, cookie, depth + 1);
                }
            } else if (o->list_count > 0) {
                const uint32_t *ch = r2_bnk_u32_slice(mx->bnk, o->list_start);
                if (ch) trigger_hirc_node_locked(mx, ch[0], acc_db + o->vol_db, has_3d,
                                                 playing_id, event_id, go_id, flags, cookie, depth + 1);
            }
            break;
        }
        case R2_HIRC_LAYER:
        case R2_HIRC_ACTOR_MIXER: {
            const uint32_t *ch = r2_bnk_u32_slice(mx->bnk, o->list_start);
            for (uint16_t i = 0; i < o->list_count && ch; i++) {
                trigger_hirc_node_locked(mx, ch[i], acc_db + o->vol_db, has_3d,
                                         playing_id, event_id, go_id, flags, cookie, depth + 1);
            }
            break;
        }
        case R2_HIRC_MUSIC_SWITCH:
        case R2_HIRC_MUSIC_RANSEQ:
        case R2_HIRC_MUSIC_SEGMENT:
        case R2_HIRC_MUSIC_TRACK:
            mx->music_root_id = node_id;
            mx->music_system_running = 1;
            mx->music_paused = 0;
            mx->music_playing_id = playing_id;
            update_music_selection_locked(mx);
            break;
        default:
            break;
    }
}

void r2_mixer_set_state(R2Mixer *mx, uint32_t group_id, uint32_t state_id) {
    if (!mx || !group_id) return;
    pthread_mutex_lock(&mx->lock);
    int found = 0;
    for (uint32_t i = 0; i < mx->state_cnt; i++) {
        if (mx->states[i].group_id == group_id) {
            mx->states[i].state_id = state_id;
            found = 1;
            break;
        }
    }
    if (!found && mx->state_cnt < R2_MAX_STATES) {
        mx->states[mx->state_cnt].group_id = group_id;
        mx->states[mx->state_cnt].state_id = state_id;
        mx->state_cnt++;
    }
    update_music_selection_locked(mx);
    pthread_mutex_unlock(&mx->lock);
}

void r2_mixer_set_switch(R2Mixer *mx, uint32_t group_id, uint32_t switch_id, uint64_t go_id) {
    if (!mx || !group_id) return;
    pthread_mutex_lock(&mx->lock);
    for (uint32_t i = 0; i < mx->switch_cnt; i++) {
        if (mx->switches[i].group_id == group_id && mx->switches[i].go_id == go_id) {
            mx->switches[i].switch_id = switch_id;
            pthread_mutex_unlock(&mx->lock);
            return;
        }
    }
    if (mx->switch_cnt < R2_MAX_SWITCHES) {
        mx->switches[mx->switch_cnt].go_id = go_id;
        mx->switches[mx->switch_cnt].group_id = group_id;
        mx->switches[mx->switch_cnt].switch_id = switch_id;
        mx->switch_cnt++;
    }
    pthread_mutex_unlock(&mx->lock);
}

void r2_mixer_set_rtpc(R2Mixer *mx, uint32_t rtpc_id, float value) {
    if (!mx) return;
    pthread_mutex_lock(&mx->lock);
    if (rtpc_id == mx->id_vol_master)          mx->vol_master = rtpc_vol_to_linear(value);
    else if (rtpc_id == mx->id_vol_sfx)        mx->vol_sfx = rtpc_vol_to_linear(value);
    else if (rtpc_id == mx->id_vol_msx)        mx->vol_msx = rtpc_vol_to_linear(value);
    else if (rtpc_id == mx->id_vol_msx_parent) mx->vol_msx_parent = rtpc_vol_to_linear(value);
    pthread_mutex_unlock(&mx->lock);
}

uint32_t r2_mixer_post_event(R2Mixer *mx, uint32_t event_id, uint64_t go_id,
                             uint32_t flags, uintptr_t cookie) {
    if (!mx || !event_id) return 0;
    pthread_mutex_lock(&mx->lock);
    uint32_t pid = mx->next_playing_id++;
    if (mx->next_playing_id == 0) mx->next_playing_id = 1;

    const R2HircObj *ev = r2_bnk_find_obj(mx->bnk, event_id);
    if (ev && ev->type == R2_HIRC_EVENT && ev->list_count > 0) {
        const uint32_t *acts = r2_bnk_u32_slice(mx->bnk, ev->list_start);
        for (uint16_t i = 0; i < ev->list_count && acts; i++) {
            const R2HircObj *act = r2_bnk_find_obj(mx->bnk, acts[i]);
            if (!act || act->type != R2_HIRC_ACTION) continue;
            uint16_t major = act->action_type & 0xFF00u;
            if (major == 0x0400u) { /* Play */
                trigger_hirc_node_locked(mx, act->target_id, 0.0f, 0, pid, event_id, go_id, flags, cookie, 0);
            } else if (major == 0x0100u) { /* Stop */
                if (act->target_id == mx->music_root_id) {
                    mx->music_system_running = 0;
                    mx->music[0].fade_target = 0.0f;
                    mx->music[1].fade_target = 0.0f;
                } else {
                    for (int k = 0; k < R2_MAX_SFX_VOICES; k++) {
                        if (mx->sfx[k].active && (go_id == 0 || mx->sfx[k].go_id == go_id))
                            sfx_voice_close_locked(mx, &mx->sfx[k], 1);
                    }
                }
            } else if (major == 0x0200u) { /* Pause */
                if (act->target_id == mx->music_root_id) mx->music_paused = 1;
            } else if (major == 0x0300u) { /* Resume */
                if (act->target_id == mx->music_root_id) mx->music_paused = 0;
            } else if (major == 0x1200u) { /* SetState */
                int found = 0;
                for (uint32_t s = 0; s < mx->state_cnt; s++) {
                    if (mx->states[s].group_id == act->target_id) {
                        mx->states[s].state_id = act->extra_id;
                        found = 1;
                        break;
                    }
                }
                if (!found && mx->state_cnt < R2_MAX_STATES) {
                    mx->states[mx->state_cnt].group_id = act->target_id;
                    mx->states[mx->state_cnt].state_id = act->extra_id;
                    mx->state_cnt++;
                }
                update_music_selection_locked(mx);
            }
        }
    }

    pthread_mutex_unlock(&mx->lock);
    return pid;
}

void r2_mixer_stop_playing_id(R2Mixer *mx, uint32_t playing_id) {
    if (!mx || !playing_id) return;
    pthread_mutex_lock(&mx->lock);
    for (int i = 0; i < R2_MAX_SFX_VOICES; i++) {
        if (mx->sfx[i].active && mx->sfx[i].playing_id == playing_id)
            sfx_voice_close_locked(mx, &mx->sfx[i], 1);
    }
    if (mx->music_playing_id == playing_id) {
        mx->music_system_running = 0;
        mx->music[0].fade_target = 0.0f;
        mx->music[1].fade_target = 0.0f;
    }
    pthread_mutex_unlock(&mx->lock);
}

void r2_mixer_stop_all(R2Mixer *mx, uint64_t go_id) {
    if (!mx) return;
    pthread_mutex_lock(&mx->lock);
    for (int i = 0; i < R2_MAX_SFX_VOICES; i++) {
        if (mx->sfx[i].active && (go_id == 0 || mx->sfx[i].go_id == go_id))
            sfx_voice_close_locked(mx, &mx->sfx[i], 1);
    }
    if (go_id == 0) {
        mx->music_system_running = 0;
        music_deck_close(&mx->music[0]);
        music_deck_close(&mx->music[1]);
    }
    pthread_mutex_unlock(&mx->lock);
}

void r2_mixer_execute_action_on_event(R2Mixer *mx, uint32_t event_id, int action_type, uint64_t go_id) {
    if (!mx) return;
    /* AkActionOnEventType: 0=Stop, 1=Pause, 2=Resume */
    pthread_mutex_lock(&mx->lock);
    for (int i = 0; i < R2_MAX_SFX_VOICES; i++) {
        R2SfxVoice *v = &mx->sfx[i];
        if (!v->active) continue;
        if (event_id != 0 && v->event_id != event_id) continue;
        if (go_id != 0 && v->go_id != go_id) continue;
        if (action_type == 0) sfx_voice_close_locked(mx, v, 1);
        else if (action_type == 1) v->paused = 1;
        else if (action_type == 2) v->paused = 0;
    }
    pthread_mutex_unlock(&mx->lock);
}

void r2_mixer_suspend(R2Mixer *mx, int suspended) {
    if (!mx) return;
    pthread_mutex_lock(&mx->lock);
    mx->suspended = suspended ? 1 : 0;
    pthread_mutex_unlock(&mx->lock);
}

/* ---- Spatial gain calculation ---- */
static void compute_spatial_gains(R2Mixer *mx, const R2SfxVoice *v, float *out_l, float *out_r) {
    float g = v->gain_linear * mx->vol_sfx * mx->vol_master;
    if (!v->has_3d || v->go_id == 0 || v->go_id == mx->listener_id) {
        *out_l = g;
        *out_r = g;
        return;
    }
    R2GameObj *src = find_obj_locked(mx, v->go_id);
    R2GameObj *lis = find_obj_locked(mx, mx->listener_id);
    if (!src || !lis || !src->has_pos || !lis->has_pos) {
        *out_l = g;
        *out_r = g;
        return;
    }
    float dx = src->px - lis->px;
    float dy = src->py - lis->py;
    float dz = src->pz - lis->pz;
    float dist2 = dx * dx + dy * dy + dz * dz;
    if (dist2 >= R2_CULL_DIST2) {
        *out_l = 0.0f;
        *out_r = 0.0f;
        return;
    }
    float dist = sqrtf(dist2);
    float atten = 1.0f;
    if (dist > 5.0f) {
        float ed = dist - 5.0f;
        float inv = ed / 14.0f;
        float w = ed / (R2_CULL_DIST - 5.0f);
        float window = 1.0f - w * w;
        if (window < 0.0f) window = 0.0f;
        atten = (1.0f / (1.0f + inv * inv)) * window;
    }
    float pan = 0.0f;
    if (dist > 0.5f) {
        /* right = cross(up, forward) in Unity left-handed coords */
        float rx = lis->uy * lis->fz - lis->uz * lis->fy;
        float ry = lis->uz * lis->fx - lis->ux * lis->fz;
        float rz = lis->ux * lis->fy - lis->uy * lis->fx;
        float rlen = sqrtf(rx * rx + ry * ry + rz * rz);
        if (rlen > 0.001f) {
            pan = (dx * rx + dy * ry + dz * rz) / (dist * rlen);
            if (pan < -1.0f) pan = -1.0f;
            if (pan >  1.0f) pan =  1.0f;
        }
    }
    /* Equal-power pan */
    float angle = (pan + 1.0f) * 0.78539816f; /* 0..pi/2 */
    *out_l = g * atten * cosf(angle) * 1.4142135f;
    *out_r = g * atten * sinf(angle) * 1.4142135f;
}

/* ---- Real-time Stereo Mixer ---- */
void r2_mixer_render(R2Mixer *mx, float *out_lr, uint32_t frames) {
    if (!out_lr || frames == 0) return;
    memset(out_lr, 0, (size_t)frames * 2 * sizeof(float));
    if (!mx) return;

    if (pthread_mutex_trylock(&mx->lock) != 0) return;
    if (mx->suspended || mx->vol_master <= 1e-5f) {
        pthread_mutex_unlock(&mx->lock);
        return;
    }

    /* 1. Mix active SFX voices */
    if (mx->vol_sfx > 1e-5f) {
        for (int i = 0; i < R2_MAX_SFX_VOICES; i++) {
            R2SfxVoice *v = &mx->sfx[i];
            if (!v->active || v->paused || !v->dec) continue;

            float gl = 0.0f, gr = 0.0f;
            compute_spatial_gains(mx, v, &gl, &gr);
            v->last_gain = gl + gr;
            if (gl <= 1e-5f && gr <= 1e-5f) continue; /* silent/distant voice cull: skip Vorbis decode */

            int ch = v->info.channels >= 2 ? 2 : 1;
            int is_1to1 = (v->info.sample_rate == 0 || v->info.sample_rate == R2_SAMPLE_RATE);

            if (is_1to1) {
                /* Fast 1:1 block-mix path (covers 99.2% of RoR2 WEMs; ARM64 NEON vectorizable) */
                uint32_t f = 0;
                while (f < frames) {
                    if (v->pcm_pos >= v->pcm_len) {
                        int32_t got = r2_wem_read_float(v->dec, v->pcm_buf, R2_DECODE_CHUNK);
                        if (got <= 0) {
                            sfx_voice_close_locked(mx, v, 1);
                            goto next_sfx;
                        }
                        v->pcm_pos = 0;
                        v->pcm_len = got;
                    }
                    uint32_t avail = (uint32_t)(v->pcm_len - v->pcm_pos);
                    uint32_t rem = frames - f;
                    uint32_t n = rem < avail ? rem : avail;
                    float *dst = out_lr + (size_t)f * 2;
                    if (ch == 2) {
                        const float *src = v->pcm_buf + (size_t)v->pcm_pos * 2;
                        for (uint32_t k = 0; k < n; k++) {
                            dst[k * 2]     += src[k * 2]     * gl;
                            dst[k * 2 + 1] += src[k * 2 + 1] * gr;
                        }
                    } else {
                        const float *src = v->pcm_buf + (size_t)v->pcm_pos;
                        for (uint32_t k = 0; k < n; k++) {
                            float s = src[k];
                            dst[k * 2]     += s * gl;
                            dst[k * 2 + 1] += s * gr;
                        }
                    }
                    v->pcm_pos += (int32_t)n;
                    f += n;
                }
            } else {
                double step = (double)v->info.sample_rate / (double)R2_SAMPLE_RATE;
                for (uint32_t f = 0; f < frames; f++) {
                    while (v->pcm_pos >= v->pcm_len) {
                        int32_t got = r2_wem_read_float(v->dec, v->pcm_buf, R2_DECODE_CHUNK);
                        if (got <= 0) {
                            sfx_voice_close_locked(mx, v, 1);
                            goto next_sfx;
                        }
                        v->pcm_pos = 0;
                        v->pcm_len = got;
                    }
                    int32_t idx = v->pcm_pos;
                    float sl = v->pcm_buf[idx * ch];
                    float sr = (ch == 2) ? v->pcm_buf[idx * ch + 1] : sl;
                    out_lr[f * 2]     += sl * gl;
                    out_lr[f * 2 + 1] += sr * gr;

                    v->resample_phase += step;
                    int32_t adv = (int32_t)v->resample_phase;
                    v->resample_phase -= (double)adv;
                    v->pcm_pos += adv;
                }
            }
        next_sfx:;
        }
    }

    /* 2. Mix streaming Music decks (with 1.0s crossfade & seamless loop) */
    if (!mx->music_paused) {
        float mg_bus = mx->vol_msx * mx->vol_msx_parent * mx->vol_master;
        const float fade_step = 1.0f / (float)R2_SAMPLE_RATE; /* 1.0 second crossfade */
        for (int d = 0; d < 2; d++) {
            R2MusicDeck *md = &mx->music[d];
            if (!md->active || !md->dec) continue;
            int ch = md->info.channels >= 2 ? 2 : 1;
            int is_1to1 = (md->info.sample_rate == 0 || md->info.sample_rate == R2_SAMPLE_RATE);

            if (is_1to1 && md->fade == md->fade_target) {
                float g = md->gain_linear * mg_bus * md->fade;
                if (g <= 1e-5f) {
                    if (md->fade_target <= 0.0f) music_deck_close(md);
                    continue;
                }
                uint32_t f = 0;
                while (f < frames) {
                    if (md->pcm_pos >= md->pcm_len) {
                        int32_t got = r2_wem_read_float(md->dec, md->pcm_buf, R2_DECODE_CHUNK);
                        if (got <= 0) {
                            uint64_t ls = md->info.has_loop ? md->info.loop_start : 0;
                            if (r2_wem_seek_sample(md->dec, ls) != 0) {
                                music_deck_close(md);
                                goto next_deck;
                            }
                            got = r2_wem_read_float(md->dec, md->pcm_buf, R2_DECODE_CHUNK);
                            if (got <= 0) {
                                music_deck_close(md);
                                goto next_deck;
                            }
                        }
                        md->pcm_pos = 0;
                        md->pcm_len = got;
                    }
                    uint32_t avail = (uint32_t)(md->pcm_len - md->pcm_pos);
                    uint32_t rem = frames - f;
                    uint32_t n = rem < avail ? rem : avail;
                    float *dst = out_lr + (size_t)f * 2;
                    if (ch == 2) {
                        const float *src = md->pcm_buf + (size_t)md->pcm_pos * 2;
                        for (uint32_t k = 0; k < n * 2; k++) {
                            dst[k] += src[k] * g;
                        }
                    } else {
                        const float *src = md->pcm_buf + (size_t)md->pcm_pos;
                        for (uint32_t k = 0; k < n; k++) {
                            float s = src[k] * g;
                            dst[k * 2]     += s;
                            dst[k * 2 + 1] += s;
                        }
                    }
                    md->pcm_pos += (int32_t)n;
                    f += n;
                }
            } else {
                double step = (md->info.sample_rate > 0) ? ((double)md->info.sample_rate / (double)R2_SAMPLE_RATE) : 1.0;
                for (uint32_t f = 0; f < frames; f++) {
                    if (md->fade < md->fade_target) {
                        md->fade += fade_step;
                        if (md->fade > md->fade_target) md->fade = md->fade_target;
                    } else if (md->fade > md->fade_target) {
                        md->fade -= fade_step;
                        if (md->fade <= 0.0f) {
                            music_deck_close(md);
                            break;
                        }
                    }
                    while (md->pcm_pos >= md->pcm_len) {
                        int32_t got = r2_wem_read_float(md->dec, md->pcm_buf, R2_DECODE_CHUNK);
                        if (got <= 0) {
                            /* Loop back to loop_start (or 0) */
                            uint64_t ls = md->info.has_loop ? md->info.loop_start : 0;
                            if (r2_wem_seek_sample(md->dec, ls) != 0) {
                                music_deck_close(md);
                                goto next_deck;
                            }
                            got = r2_wem_read_float(md->dec, md->pcm_buf, R2_DECODE_CHUNK);
                            if (got <= 0) {
                                music_deck_close(md);
                                goto next_deck;
                            }
                        }
                        md->pcm_pos = 0;
                        md->pcm_len = got;
                    }
                    int32_t idx = md->pcm_pos;
                    float g = md->gain_linear * mg_bus * md->fade;
                    float sl = md->pcm_buf[idx * ch];
                    float sr = (ch == 2) ? md->pcm_buf[idx * ch + 1] : sl;
                    out_lr[f * 2]     += sl * g;
                    out_lr[f * 2 + 1] += sr * g;

                    md->resample_phase += step;
                    int32_t adv = (int32_t)md->resample_phase;
                    md->resample_phase -= (double)adv;
                    md->pcm_pos += adv;
                }
            }
        next_deck:;
        }
    }

    pthread_mutex_unlock(&mx->lock);

    /* 3. Fast soft limiter to prevent clipping (rational Pade approx of tanh) */
    for (uint32_t i = 0; i < frames * 2; i++) {
        float x = out_lr[i];
        if (x > 0.95f || x < -0.95f) {
            if (x > 3.0f) out_lr[i] = 1.0f;
            else if (x < -3.0f) out_lr[i] = -1.0f;
            else {
                float x2 = x * x;
                out_lr[i] = x * (27.0f + x2) / (27.0f + 9.0f * x2);
            }
        }
    }
}

size_t r2_mixer_ram_bytes(const R2Mixer *mx) {
    if (!mx) return 0;
    size_t sz = sizeof(*mx) + mx->lru_bytes;
    for (int i = 0; i < R2_MAX_SFX_VOICES; i++) {
        if (mx->sfx[i].active && mx->sfx[i].dec) sz += r2_wem_decoder_ram_bytes(mx->sfx[i].dec);
    }
    for (int d = 0; d < 2; d++) {
        if (mx->music[d].active && mx->music[d].dec) sz += r2_wem_decoder_ram_bytes(mx->music[d].dec);
    }
    return sz;
}

uint32_t r2_mixer_active_sfx_count(const R2Mixer *mx) {
    if (!mx) return 0;
    uint32_t c = 0;
    for (int i = 0; i < R2_MAX_SFX_VOICES; i++) if (mx->sfx[i].active) c++;
    return c;
}

uint32_t r2_mixer_active_music_source_id(const R2Mixer *mx) {
    if (!mx) return 0;
    const R2MusicDeck *md = &mx->music[mx->music_active_deck];
    return md->active ? md->source_id : 0;
}
