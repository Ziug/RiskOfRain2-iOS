#include "r2_bnk.h"

#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- Little-endian & varint readers ---- */
static inline uint16_t rd16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static inline uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline float rdf32(const uint8_t *p) {
    uint32_t u = rd32(p);
    float f;
    memcpy(&f, &u, 4);
    return f;
}
static inline int rd_varint(const uint8_t *b, size_t len, size_t *pos, uint32_t *out) {
    uint32_t v = 0;
    for (int i = 0; i < 5; i++) {
        if (*pos >= len) return -1;
        uint8_t c = b[(*pos)++];
        v = (v << 7) | (uint32_t)(c & 0x7Fu);
        if (!(c & 0x80u)) {
            if (out) *out = v;
            return 0;
        }
    }
    return -1;
}

uint32_t r2_fnv1_lower(const char *s) {
    if (!s) return 0;
    uint32_t h = 2166136261u;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
        h *= 16777619u;
        h ^= c;
    }
    return h;
}

/* ---- Open-addressing hash table for uint32_t -> uint32_t index (0 = empty, idx+1 stored) ---- */
typedef struct {
    uint32_t *keys;
    uint32_t *vals;
    uint32_t  cap; /* power of 2 */
    uint32_t  cnt;
} R2Map;

static void map_init(R2Map *m, uint32_t init_cap) {
    m->cap = init_cap;
    m->cnt = 0;
    m->keys = (uint32_t *)calloc(init_cap, sizeof(uint32_t));
    m->vals = (uint32_t *)calloc(init_cap, sizeof(uint32_t));
}
static void map_free(R2Map *m) {
    free(m->keys);
    free(m->vals);
    memset(m, 0, sizeof(*m));
}
static void map_grow(R2Map *m) {
    uint32_t ncap = m->cap ? m->cap * 2 : 1024;
    R2Map nm;
    map_init(&nm, ncap);
    uint32_t mask = ncap - 1;
    for (uint32_t i = 0; i < m->cap; i++) {
        if (m->vals[i] == 0) continue;
        uint32_t h = (m->keys[i] * 2654435761u) & mask;
        while (nm.vals[h] != 0) h = (h + 1) & mask;
        nm.keys[h] = m->keys[i];
        nm.vals[h] = m->vals[i];
        nm.cnt++;
    }
    map_free(m);
    *m = nm;
}
static void map_put(R2Map *m, uint32_t key, uint32_t idx) {
    if (m->cnt * 10 >= m->cap * 7) map_grow(m);
    uint32_t mask = m->cap - 1;
    uint32_t h = (key * 2654435761u) & mask;
    while (m->vals[h] != 0) {
        if (m->keys[h] == key) { m->vals[h] = idx + 1; return; }
        h = (h + 1) & mask;
    }
    m->keys[h] = key;
    m->vals[h] = idx + 1;
    m->cnt++;
}
static int map_get(const R2Map *m, uint32_t key, uint32_t *out_idx) {
    if (!m->cap) return 0;
    uint32_t mask = m->cap - 1;
    uint32_t h = (key * 2654435761u) & mask;
    while (m->vals[h] != 0) {
        if (m->keys[h] == key) { *out_idx = m->vals[h] - 1; return 1; }
        h = (h + 1) & mask;
    }
    return 0;
}

struct R2BnkStore {
    char *base_path;

    R2BnkFile *banks;
    uint32_t   bank_cnt, bank_cap;

    R2BnkMediaLoc *media;
    uint32_t       media_cnt, media_cap;
    R2Map          media_map;

    R2HircObj *objs;
    uint32_t   obj_cnt, obj_cap;
    R2Map      obj_map;

    uint32_t *u32_pool;
    uint32_t  u32_cnt, u32_cap;

    R2SwitchPkg *sw_pool;
    uint32_t     sw_cnt, sw_cap;

    R2TreeNode *tree_pool;
    uint32_t    tree_cnt, tree_cap;
};

static uint32_t push_u32s(R2BnkStore *st, const uint32_t *vals, uint32_t n) {
    if (n == 0) return 0;
    if (st->u32_cnt + n > st->u32_cap) {
        uint32_t nc = st->u32_cap ? st->u32_cap * 2 : 4096;
        while (nc < st->u32_cnt + n) nc *= 2;
        st->u32_pool = (uint32_t *)realloc(st->u32_pool, nc * sizeof(uint32_t));
        st->u32_cap = nc;
    }
    uint32_t start = st->u32_cnt;
    memcpy(st->u32_pool + start, vals, n * sizeof(uint32_t));
    st->u32_cnt += n;
    return start;
}

static uint32_t push_sw_pkgs(R2BnkStore *st, const R2SwitchPkg *pkgs, uint32_t n) {
    if (n == 0) return 0;
    if (st->sw_cnt + n > st->sw_cap) {
        uint32_t nc = st->sw_cap ? st->sw_cap * 2 : 256;
        while (nc < st->sw_cnt + n) nc *= 2;
        st->sw_pool = (R2SwitchPkg *)realloc(st->sw_pool, nc * sizeof(R2SwitchPkg));
        st->sw_cap = nc;
    }
    uint32_t start = st->sw_cnt;
    memcpy(st->sw_pool + start, pkgs, n * sizeof(R2SwitchPkg));
    st->sw_cnt += n;
    return start;
}

static uint32_t push_tree_nodes(R2BnkStore *st, const R2TreeNode *nodes, uint32_t n) {
    if (n == 0) return 0;
    if (st->tree_cnt + n > st->tree_cap) {
        uint32_t nc = st->tree_cap ? st->tree_cap * 2 : 512;
        while (nc < st->tree_cnt + n) nc *= 2;
        st->tree_pool = (R2TreeNode *)realloc(st->tree_pool, nc * sizeof(R2TreeNode));
        st->tree_cap = nc;
    }
    uint32_t start = st->tree_cnt;
    memcpy(st->tree_pool + start, nodes, n * sizeof(R2TreeNode));
    st->tree_cnt += n;
    return start;
}

static void add_obj(R2BnkStore *st, const R2HircObj *o) {
    uint32_t existing;
    if (map_get(&st->obj_map, o->id, &existing)) {
        st->objs[existing] = *o;
        return;
    }
    if (st->obj_cnt >= st->obj_cap) {
        uint32_t nc = st->obj_cap ? st->obj_cap * 2 : 4096;
        st->objs = (R2HircObj *)realloc(st->objs, nc * sizeof(R2HircObj));
        st->obj_cap = nc;
    }
    uint32_t idx = st->obj_cnt++;
    st->objs[idx] = *o;
    map_put(&st->obj_map, o->id, idx);
}

static void add_media(R2BnkStore *st, const R2BnkMediaLoc *ml) {
    uint32_t existing;
    if (map_get(&st->media_map, ml->source_id, &existing)) {
        st->media[existing] = *ml;
        return;
    }
    if (st->media_cnt >= st->media_cap) {
        uint32_t nc = st->media_cap ? st->media_cap * 2 : 4096;
        st->media = (R2BnkMediaLoc *)realloc(st->media, nc * sizeof(R2BnkMediaLoc));
        st->media_cap = nc;
    }
    uint32_t idx = st->media_cnt++;
    st->media[idx] = *ml;
    map_put(&st->media_map, ml->source_id, idx);
}

R2BnkStore *r2_bnk_create(void) {
    R2BnkStore *st = (R2BnkStore *)calloc(1, sizeof(R2BnkStore));
    map_init(&st->media_map, 4096);
    map_init(&st->obj_map, 8192);
    return st;
}

void r2_bnk_destroy(R2BnkStore *st) {
    if (!st) return;
    for (uint32_t i = 0; i < st->bank_cnt; i++) {
        if (st->banks[i].fd >= 0) close(st->banks[i].fd);
        free(st->banks[i].path);
    }
    free(st->banks);
    free(st->base_path);
    free(st->media);
    free(st->objs);
    free(st->u32_pool);
    free(st->sw_pool);
    free(st->tree_pool);
    map_free(&st->media_map);
    map_free(&st->obj_map);
    free(st);
}

void r2_bnk_set_base_path(R2BnkStore *st, const char *base_path) {
    if (!st) return;
    free(st->base_path);
    st->base_path = base_path ? strdup(base_path) : NULL;
}

const char *r2_bnk_get_base_path(const R2BnkStore *st) {
    return st ? st->base_path : NULL;
}

/* Parse Wwise v150 NodeBaseParams starting at *pos. Returns 0 on success. */
static int parse_node_base(const uint8_t *b, size_t len, size_t *pos,
                           uint32_t *out_bus, uint32_t *out_parent, float *out_vol, uint8_t *out_3d) {
    size_t p = *pos;
    if (p + 2 > len) return -1;
    p += 1; /* bIsOverrideParentFX */
    uint8_t nfx = b[p++];
    if (nfx > 0) {
        if (p + 1 + (size_t)nfx * 7 > len) return -1;
        p += 1 + (size_t)nfx * 7;
    }
    if (p + 2 > len) return -1;
    p += 1; /* bIsOverrideParentMetadata */
    uint8_t nmeta = b[p++];
    if (nmeta > 0) {
        if (p + (size_t)nmeta * 6 > len) return -1;
        p += (size_t)nmeta * 6;
    }
    if (p + 9 > len) return -1;
    uint32_t bus_id = rd32(b + p); p += 4;
    uint32_t parent_id = rd32(b + p); p += 4;
    p += 1; /* byBitVector */

    /* NodeInitialParams */
    if (p + 1 > len) return -1;
    uint8_t nprops = b[p++];
    if (p + (size_t)nprops * 5 > len) return -1;
    const uint8_t *pids = b + p; p += nprops;
    float vol_db = 0.0f;
    for (uint8_t i = 0; i < nprops; i++) {
        if (pids[i] == 0) vol_db = rdf32(b + p + (size_t)i * 4);
    }
    p += (size_t)nprops * 4;
    if (p + 1 > len) return -1;
    uint8_t nrprops = b[p++];
    if (p + (size_t)nrprops * 9 > len) return -1;
    p += (size_t)nrprops * 9;

    /* PositioningParams
     * has_3d encoding:
     *   0 = inherit from parent ActorMixer (bPositioningInfoOverrideParent == 0)
     *   1 = explicitly 2D (override == 1, no 3D spatialization/attenuation)
     *   2 = explicitly 3D (override == 1, listener-relative / 3D spatialization or attenuation)
     */
    if (p + 1 > len) return -1;
    uint8_t pos_bits = b[p++];
    uint8_t has_3d = 0;
    if (pos_bits & 1u) {
        has_3d = 1; /* explicitly overrides parent; default 2D unless 3D bits set */
        if ((pos_bits >> 1) & 1u) {
            if (p + 1 > len) return -1;
            uint8_t bits3d = b[p++];
            /* bits 0..1 = e3DSpatializationMode, bit 3 = bEnableAttenuation */
            if ((bits3d & 0x0Bu) != 0) has_3d = 2;
            uint8_t e3d = (bits3d >> 5) & 3u;
            if (e3d != 0) {
                if (p + 9 > len) return -1;
                p += 5;
                uint32_t nv = rd32(b + p); p += 4;
                if (p + (size_t)nv * 16 + 4 > len) return -1;
                p += (size_t)nv * 16;
                uint32_t np = rd32(b + p); p += 4;
                if (p + (size_t)np * 20 > len) return -1;
                p += (size_t)np * 20;
            }
        }
    }

    /* AuxParams */
    if (p + 1 > len) return -1;
    uint8_t aux_bits = b[p++];
    if (aux_bits & 8u) {
        if (p + 16 > len) return -1;
        p += 16;
    }
    if (p + 4 + 6 > len) return -1;
    p += 4; /* reflectionsAuxBus */
    p += 6; /* AdvSettingsParams */

    /* StateChunk */
    uint32_t nsp = 0, nsg = 0;
    if (rd_varint(b, len, &p, &nsp) != 0) return -1;
    for (uint32_t i = 0; i < nsp; i++) {
        if (rd_varint(b, len, &p, NULL) != 0) return -1;
        if (p + 2 > len) return -1;
        p += 2;
    }
    if (rd_varint(b, len, &p, &nsg) != 0) return -1;
    for (uint32_t i = 0; i < nsg; i++) {
        if (p + 5 > len) return -1;
        p += 5;
        uint32_t ns = 0;
        if (rd_varint(b, len, &p, &ns) != 0) return -1;
        if (p + (size_t)ns * 8 > len) return -1;
        p += (size_t)ns * 8;
    }

    /* InitialRTPC */
    if (p + 2 > len) return -1;
    uint16_t nrtpc = rd16(b + p); p += 2;
    for (uint16_t i = 0; i < nrtpc; i++) {
        if (p + 6 > len) return -1;
        p += 6;
        if (rd_varint(b, len, &p, NULL) != 0) return -1;
        if (p + 7 > len) return -1;
        p += 5;
        uint16_t npts = rd16(b + p); p += 2;
        if (p + (size_t)npts * 12 > len) return -1;
        p += (size_t)npts * 12;
    }

    *pos = p;
    if (out_bus) *out_bus = bus_id;
    if (out_parent) *out_parent = parent_id;
    if (out_vol) *out_vol = vol_db;
    if (out_3d) *out_3d = has_3d;
    return 0;
}

static int parse_children(R2BnkStore *st, const uint8_t *b, size_t len, size_t *pos,
                          uint32_t *out_start, uint16_t *out_cnt) {
    if (*pos + 4 > len) return -1;
    uint32_t nc = rd32(b + *pos); *pos += 4;
    if (*pos + (size_t)nc * 4 > len || nc > 4096) return -1;
    uint32_t tmp[64];
    uint32_t *buf = nc <= 64 ? tmp : (uint32_t *)malloc(nc * sizeof(uint32_t));
    for (uint32_t i = 0; i < nc; i++) {
        buf[i] = rd32(b + *pos + (size_t)i * 4);
    }
    *pos += (size_t)nc * 4;
    *out_start = push_u32s(st, buf, nc);
    *out_cnt = (uint16_t)nc;
    if (buf != tmp) free(buf);
    return 0;
}

static void parse_hirc(R2BnkStore *st, const uint8_t *body, size_t body_len) {
    if (body_len < 4) return;
    uint32_t cnt = rd32(body);
    size_t hp = 4;
    for (uint32_t idx = 0; idx < cnt && hp + 5 <= body_len; idx++) {
        uint8_t ht = body[hp];
        uint32_t hs = rd32(body + hp + 1);
        hp += 5;
        if (hp + hs > body_len || hs < 4) break;
        const uint8_t *hb = body + hp;
        hp += hs;

        R2HircObj o;
        memset(&o, 0, sizeof(o));
        o.id = rd32(hb);
        o.type = ht;

        if (ht == R2_HIRC_SOUND && hs >= 18) {
            /* id(4), pluginId(4), streamType(1), sourceId(4), inMemSize(4), sourceBits(1), NodeBaseParams */
            o.target_id = rd32(hb + 9);
            size_t p = 18;
            parse_node_base(hb, hs, &p, &o.bus_id, &o.parent_id, &o.vol_db, &o.has_3d);
            add_obj(st, &o);
        } else if (ht == R2_HIRC_ACTION && hs >= 11) {
            o.action_type = rd16(hb + 4);
            o.target_id = rd32(hb + 6);
            /* For SetState (0x1204): id(4) + type(2) + target(4) + isBus(1) + nprops(1) + nrprops(1) + groupId(4) + stateId(4) */
            if ((o.action_type & 0xFF00u) == 0x1200u && hs >= 21) {
                size_t p = 11;
                uint8_t np = hb[p++];
                p += (size_t)np * 5;
                if (p < hs) {
                    uint8_t nrp = hb[p++];
                    p += (size_t)nrp * 9;
                }
                if (p + 8 <= hs) {
                    o.target_id = rd32(hb + p);     /* stateGroupId */
                    o.extra_id  = rd32(hb + p + 4); /* stateId */
                }
            }
            add_obj(st, &o);
        } else if (ht == R2_HIRC_EVENT && hs >= 5) {
            size_t p = 4;
            uint32_t na = 0;
            if (rd_varint(hb, hs, &p, &na) == 0 && p + (size_t)na * 4 <= hs && na <= 256) {
                uint32_t tmp[32];
                uint32_t *buf = na <= 32 ? tmp : (uint32_t *)malloc(na * sizeof(uint32_t));
                for (uint32_t i = 0; i < na; i++) buf[i] = rd32(hb + p + (size_t)i * 4);
                o.list_start = push_u32s(st, buf, na);
                o.list_count = (uint16_t)na;
                if (buf != tmp) free(buf);
                add_obj(st, &o);
            }
        } else if (ht == R2_HIRC_RANSEQ) {
            size_t p = 4;
            if (parse_node_base(hb, hs, &p, &o.bus_id, &o.parent_id, &o.vol_db, &o.has_3d) == 0) {
                /* RanSeqCntr header after NodeBaseParams: 24 bytes before Children */
                /* uLoopCount(2) + uLoopModMin(2) + uLoopModMax(2) + fTransitionTime(4) + fTransModMin(4) + fTransModMax(4)
                 * + wAvoidRepeatCount(2) + eTransitionMode(1) + eRandomMode(1) + eMode(1) + byBitVector(1) = 24 bytes */
                if (p + 24 <= hs) {
                    p += 24;
                    parse_children(st, hb, hs, &p, &o.list_start, &o.list_count);
                }
                add_obj(st, &o);
            }
        } else if (ht == R2_HIRC_SWITCH) {
            size_t p = 4;
            if (parse_node_base(hb, hs, &p, &o.bus_id, &o.parent_id, &o.vol_db, &o.has_3d) == 0) {
                /* eGroupType(1) + ulGroupID(4) + ulDefaultSwitch(4) + bIsContinuousValidation(1) */
                if (p + 10 <= hs) {
                    p += 1; /* eGroupType */
                    o.target_id = rd32(hb + p); p += 4;
                    o.extra_id  = rd32(hb + p); p += 4;
                    p += 1; /* bIsContinuousValidation */
                    if (parse_children(st, hb, hs, &p, &o.list_start, &o.list_count) == 0 && p + 4 <= hs) {
                        uint32_t npkg = rd32(hb + p); p += 4;
                        if (npkg > 0 && npkg <= 256) {
                            R2SwitchPkg pkgs[64];
                            R2SwitchPkg *pbuf = npkg <= 64 ? pkgs : (R2SwitchPkg *)malloc(npkg * sizeof(R2SwitchPkg));
                            uint32_t valid = 0;
                            for (uint32_t i = 0; i < npkg && p + 8 <= hs; i++) {
                                uint32_t sw_id = rd32(hb + p); p += 4;
                                uint32_t nitems = rd32(hb + p); p += 4;
                                if (p + (size_t)nitems * 4 > hs || nitems > 256) break;
                                uint32_t tmp[32];
                                uint32_t *ibuf = nitems <= 32 ? tmp : (uint32_t *)malloc(nitems * sizeof(uint32_t));
                                for (uint32_t k = 0; k < nitems; k++) ibuf[k] = rd32(hb + p + (size_t)k * 4);
                                p += (size_t)nitems * 4;
                                pbuf[valid].switch_id = sw_id;
                                pbuf[valid].child_start = push_u32s(st, ibuf, nitems);
                                pbuf[valid].child_count = (uint16_t)nitems;
                                valid++;
                                if (ibuf != tmp) free(ibuf);
                            }
                            o.aux_start = push_sw_pkgs(st, pbuf, valid);
                            o.aux_count = (uint16_t)valid;
                            if (pbuf != pkgs) free(pbuf);
                        }
                    }
                }
                add_obj(st, &o);
            }
        } else if (ht == R2_HIRC_ACTOR_MIXER || ht == R2_HIRC_LAYER) {
            size_t p = 4;
            if (parse_node_base(hb, hs, &p, &o.bus_id, &o.parent_id, &o.vol_db, &o.has_3d) == 0) {
                parse_children(st, hb, hs, &p, &o.list_start, &o.list_count);
                add_obj(st, &o);
            }
        } else if (ht == R2_HIRC_MUSIC_SEGMENT || ht == R2_HIRC_MUSIC_RANSEQ) {
            size_t p = 5; /* id(4) + uFlags(1) */
            if (p < hs && parse_node_base(hb, hs, &p, &o.bus_id, &o.parent_id, &o.vol_db, &o.has_3d) == 0) {
                parse_children(st, hb, hs, &p, &o.list_start, &o.list_count);
                add_obj(st, &o);
            }
        } else if (ht == R2_HIRC_MUSIC_TRACK) {
            /* id(4) + uFlags(1) + uNumSources(4) + AkBankSourceData[n] (each 14 bytes: pluginId(4)+streamType(1)+sourceId(4)+inMemSize(4)+sourceBits(1)) */
            if (hs >= 9) {
                size_t p = 5;
                uint32_t nsrc = rd32(hb + p); p += 4;
                if (nsrc > 0 && nsrc <= 64 && p + (size_t)nsrc * 14 <= hs) {
                    uint32_t srcs[64];
                    for (uint32_t i = 0; i < nsrc; i++) {
                        srcs[i] = rd32(hb + p + (size_t)i * 14 + 5);
                    }
                    o.list_start = push_u32s(st, srcs, nsrc);
                    o.list_count = (uint16_t)nsrc;
                }
                add_obj(st, &o);
            }
        } else if (ht == R2_HIRC_MUSIC_SWITCH) {
            size_t p = 5; /* id(4) + uFlags(1) */
            if (p < hs && parse_node_base(hb, hs, &p, &o.bus_id, &o.parent_id, &o.vol_db, &o.has_3d) == 0) {
                parse_children(st, hb, hs, &p, &o.list_start, &o.list_count);
                /* Locate decision tree from the end of MusicSwitchCntr:
                 * [uTreeDepth:4][argIds:4*d][argTypes:1*d][uTreeDataSize:4][uMode:1][nodes:uTreeDataSize]
                 * Each node is 12 bytes, so uTreeDataSize == 12*N and p_tail + 4 + 5*d + 5 + 12*N == hs! */
                for (uint32_t d = 1; d <= 6; d++) {
                    size_t hdr_sz = 4 + (size_t)d * 5 + 5;
                    if (hs <= p + hdr_sz + 12) continue;
                    /* Scan backwards for valid (d, tree_size) pair */
                    for (size_t q = p; q + hdr_sz + 12 <= hs; q++) {
                        if (rd32(hb + q) != d) continue;
                        uint32_t tsz = rd32(hb + q + 4 + (size_t)d * 5);
                        uint8_t mode = hb[q + 4 + (size_t)d * 5 + 4];
                        if (tsz >= 12 && (tsz % 12) == 0 && mode <= 1 &&
                            q + hdr_sz + tsz == hs) {
                            /* Check argTypes are all 0 or 1 (switch/state) */
                            int ok = 1;
                            for (uint32_t k = 0; k < d; k++) {
                                if (hb[q + 4 + (size_t)d * 4 + k] > 1) { ok = 0; break; }
                            }
                            if (!ok) continue;
                            uint32_t args[8];
                            for (uint32_t k = 0; k < d; k++) args[k] = rd32(hb + q + 4 + (size_t)k * 4);
                            o.aux_start = push_u32s(st, args, d);
                            o.aux_count = (uint16_t)d;

                            uint32_t nn = tsz / 12;
                            R2TreeNode *nbuf = (R2TreeNode *)malloc(nn * sizeof(R2TreeNode));
                            const uint8_t *tp = hb + q + hdr_sz;
                            for (uint32_t k = 0; k < nn; k++) {
                                nbuf[k].key = rd32(tp + (size_t)k * 12);
                                nbuf[k].audio_or_children = rd32(tp + (size_t)k * 12 + 4);
                                nbuf[k].weight = rd16(tp + (size_t)k * 12 + 8);
                                nbuf[k].prob = rd16(tp + (size_t)k * 12 + 10);
                            }
                            o.tree_start = push_tree_nodes(st, nbuf, nn);
                            o.tree_count = (uint16_t)nn;
                            free(nbuf);
                            d = 99; /* break outer */
                            break;
                        }
                    }
                }
                add_obj(st, &o);
            }
        }
    }
}

int r2_bnk_load_path(R2BnkStore *st, const char *full_path, uint32_t *out_bank_id) {
    if (!st || !full_path) return -1;

    /* Check if already loaded */
    for (uint32_t i = 0; i < st->bank_cnt; i++) {
        if (st->banks[i].path && strcmp(st->banks[i].path, full_path) == 0) {
            if (out_bank_id) *out_bank_id = st->banks[i].bank_id;
            return 0;
        }
    }

    int fd = open(full_path, O_RDONLY);
    if (fd < 0) return -2;

    struct stat sb;
    if (fstat(fd, &sb) != 0 || sb.st_size < 16) {
        close(fd);
        return -3;
    }
    size_t fsize = (size_t)sb.st_size;

    uint32_t bank_id = 0;
    uint32_t data_file_off = 0;
    uint8_t *didx_buf = NULL;
    size_t   didx_len = 0;
    uint8_t *hirc_buf = NULL;
    size_t   hirc_len = 0;

    size_t pos = 0;
    uint8_t hdr[8];
    while (pos + 8 <= fsize) {
        if (pread(fd, hdr, 8, (off_t)pos) != 8) break;
        uint32_t sz = rd32(hdr + 4);
        size_t body_off = pos + 8;
        if (body_off + sz > fsize) break;

        if (memcmp(hdr, "BKHD", 4) == 0 && sz >= 8) {
            uint8_t bkhd[16];
            size_t r = sz < 16 ? sz : 16;
            if (pread(fd, bkhd, r, (off_t)body_off) == (ssize_t)r) {
                bank_id = rd32(bkhd + 4);
            }
        } else if (memcmp(hdr, "DIDX", 4) == 0 && sz >= 12) {
            didx_buf = (uint8_t *)malloc(sz);
            if (didx_buf && pread(fd, didx_buf, sz, (off_t)body_off) == (ssize_t)sz)
                didx_len = sz;
        } else if (memcmp(hdr, "DATA", 4) == 0) {
            data_file_off = (uint32_t)body_off;
        } else if (memcmp(hdr, "HIRC", 4) == 0 && sz >= 4) {
            hirc_buf = (uint8_t *)malloc(sz);
            if (hirc_buf && pread(fd, hirc_buf, sz, (off_t)body_off) == (ssize_t)sz)
                hirc_len = sz;
        }
        pos = body_off + sz;
    }

    if (st->bank_cnt >= st->bank_cap) {
        uint32_t nc = st->bank_cap ? st->bank_cap * 2 : 64;
        st->banks = (R2BnkFile *)realloc(st->banks, nc * sizeof(R2BnkFile));
        st->bank_cap = nc;
    }
    uint16_t bidx = (uint16_t)st->bank_cnt++;
    st->banks[bidx].bank_id = bank_id;
    st->banks[bidx].path = strdup(full_path);
    /* Keep fd open only if bank has DATA entries; otherwise close to save FDs */
    if (didx_len > 0 && data_file_off > 0) {
        st->banks[bidx].fd = fd;
    } else {
        close(fd);
        st->banks[bidx].fd = -1;
    }

    if (didx_buf && data_file_off > 0) {
        for (size_t i = 0; i + 12 <= didx_len; i += 12) {
            R2BnkMediaLoc ml;
            ml.source_id = rd32(didx_buf + i);
            ml.bank_idx = bidx;
            ml.file_offset = data_file_off + rd32(didx_buf + i + 4);
            ml.byte_size = rd32(didx_buf + i + 8);
            add_media(st, &ml);
        }
    }
    free(didx_buf);

    if (hirc_buf && hirc_len >= 4) {
        parse_hirc(st, hirc_buf, hirc_len);
    }
    free(hirc_buf);

    if (out_bank_id) *out_bank_id = bank_id;
    return 0;
}

int r2_bnk_load_name(R2BnkStore *st, const char *bank_name, uint32_t *out_bank_id) {
    if (!st || !bank_name || !bank_name[0]) return -1;
    char path[1024];
    const char *base = st->base_path ? st->base_path : ".";
    size_t nlen = strlen(bank_name);
    int has_ext = (nlen >= 4 && strcasecmp(bank_name + nlen - 4, ".bnk") == 0);
    if (bank_name[0] == '/') {
        snprintf(path, sizeof(path), "%s%s", bank_name, has_ext ? "" : ".bnk");
    } else {
        snprintf(path, sizeof(path), "%s/%s%s", base, bank_name, has_ext ? "" : ".bnk");
    }
    int rc = r2_bnk_load_path(st, path, out_bank_id);
    if (rc != 0 && out_bank_id) {
        /* Compute bank_id from stem even if file missing */
        char stem[256];
        size_t copy = has_ext ? nlen - 4 : nlen;
        if (copy >= sizeof(stem)) copy = sizeof(stem) - 1;
        memcpy(stem, bank_name, copy);
        stem[copy] = '\0';
        *out_bank_id = r2_fnv1_lower(stem);
    }
    return rc;
}

const R2HircObj *r2_bnk_find_obj(const R2BnkStore *st, uint32_t id) {
    uint32_t idx;
    if (!st || !map_get(&st->obj_map, id, &idx)) return NULL;
    return &st->objs[idx];
}

const R2BnkMediaLoc *r2_bnk_find_media(const R2BnkStore *st, uint32_t source_id) {
    uint32_t idx;
    if (!st || !map_get(&st->media_map, source_id, &idx)) return NULL;
    return &st->media[idx];
}

const R2BnkFile *r2_bnk_get_file(const R2BnkStore *st, uint16_t bank_idx) {
    if (!st || bank_idx >= st->bank_cnt) return NULL;
    return &st->banks[bank_idx];
}

const uint32_t *r2_bnk_u32_slice(const R2BnkStore *st, uint32_t start) {
    return (st && start < st->u32_cnt) ? (st->u32_pool + start) : NULL;
}
const R2SwitchPkg *r2_bnk_switch_slice(const R2BnkStore *st, uint32_t start) {
    return (st && start < st->sw_cnt) ? (st->sw_pool + start) : NULL;
}
const R2TreeNode *r2_bnk_tree_slice(const R2BnkStore *st, uint32_t start) {
    return (st && start < st->tree_cnt) ? (st->tree_pool + start) : NULL;
}

static uint32_t eval_tree_rec(const R2TreeNode *nodes, uint16_t ncnt,
                              const uint32_t *state_vals, uint16_t depth,
                              uint16_t level, uint16_t node_idx) {
    if (node_idx >= ncnt) return 0;
    const R2TreeNode *nd = &nodes[node_idx];
    if (level >= depth) return nd->audio_or_children;

    uint16_t child_idx = (uint16_t)(nd->audio_or_children & 0xFFFFu);
    uint16_t child_cnt = (uint16_t)((nd->audio_or_children >> 16) & 0xFFFFu);
    if (child_idx + child_cnt > ncnt) return 0;

    uint32_t want = state_vals[level];
    uint16_t wildcard = 0xFFFFu;
    for (uint16_t i = 0; i < child_cnt; i++) {
        uint16_t ci = (uint16_t)(child_idx + i);
        if (nodes[ci].key == want) {
            uint32_t res = eval_tree_rec(nodes, ncnt, state_vals, depth, (uint16_t)(level + 1), ci);
            if (res != 0) return res;
        } else if (nodes[ci].key == 0) {
            wildcard = ci;
        }
    }
    if (wildcard != 0xFFFFu) {
        return eval_tree_rec(nodes, ncnt, state_vals, depth, (uint16_t)(level + 1), wildcard);
    }
    return 0;
}

uint32_t r2_bnk_eval_music_switch(const R2BnkStore *st, const R2HircObj *sw,
                                  R2StateLookupFn get_state, void *ctx) {
    if (!st || !sw || sw->type != R2_HIRC_MUSIC_SWITCH || sw->tree_count == 0 || sw->aux_count == 0)
        return 0;
    const uint32_t *groups = r2_bnk_u32_slice(st, sw->aux_start);
    const R2TreeNode *nodes = r2_bnk_tree_slice(st, sw->tree_start);
    if (!groups || !nodes) return 0;

    uint32_t vals[8];
    uint16_t d = sw->aux_count > 8 ? 8 : sw->aux_count;
    for (uint16_t i = 0; i < d; i++) {
        vals[i] = get_state ? get_state(ctx, groups[i]) : 0;
    }
    return eval_tree_rec(nodes, sw->tree_count, vals, d, 0, 0);
}

int r2_bnk_find_loose_wem(const R2BnkStore *st, uint32_t source_id, char *dst, size_t dst_sz) {
    if (!st || !st->base_path || !dst || dst_sz < 32) return 0;
    snprintf(dst, dst_sz, "%s/Media/%u.wem", st->base_path, source_id);
    struct stat sb;
    if (stat(dst, &sb) == 0 && sb.st_size > 16) return 1;
    snprintf(dst, dst_sz, "%s/%u.wem", st->base_path, source_id);
    if (stat(dst, &sb) == 0 && sb.st_size > 16) return 1;
    return 0;
}

size_t r2_bnk_ram_bytes(const R2BnkStore *st) {
    if (!st) return 0;
    size_t sz = sizeof(*st);
    sz += (size_t)st->bank_cap * sizeof(R2BnkFile);
    sz += (size_t)st->media_cap * sizeof(R2BnkMediaLoc);
    sz += (size_t)st->obj_cap * sizeof(R2HircObj);
    sz += (size_t)st->u32_cap * sizeof(uint32_t);
    sz += (size_t)st->sw_cap * sizeof(R2SwitchPkg);
    sz += (size_t)st->tree_cap * sizeof(R2TreeNode);
    sz += (size_t)st->media_map.cap * 8;
    sz += (size_t)st->obj_map.cap * 8;
    return sz;
}
uint32_t r2_bnk_obj_count(const R2BnkStore *st) { return st ? st->obj_cnt : 0; }
uint32_t r2_bnk_media_count(const R2BnkStore *st) { return st ? st->media_cnt : 0; }
uint32_t r2_bnk_bank_count(const R2BnkStore *st) { return st ? st->bank_cnt : 0; }
