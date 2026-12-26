#ifndef R2_BNK_H
#define R2_BNK_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define R2_HIRC_SOUND          2
#define R2_HIRC_ACTION         3
#define R2_HIRC_EVENT          4
#define R2_HIRC_RANSEQ         5
#define R2_HIRC_SWITCH         6
#define R2_HIRC_ACTOR_MIXER    7
#define R2_HIRC_AUDIO_BUS      8
#define R2_HIRC_LAYER          9
#define R2_HIRC_MUSIC_SEGMENT  10
#define R2_HIRC_MUSIC_TRACK    11
#define R2_HIRC_MUSIC_SWITCH   12
#define R2_HIRC_MUSIC_RANSEQ   13

/* Wwise FNV-1 32-bit lowercase hash */
uint32_t r2_fnv1_lower(const char *s);

typedef struct R2BnkMediaLoc {
    uint32_t source_id;
    uint16_t bank_idx;
    uint32_t file_offset; /* absolute offset in .bnk file */
    uint32_t byte_size;
} R2BnkMediaLoc;

typedef struct R2SwitchPkg {
    uint32_t switch_id;
    uint32_t child_start;
    uint16_t child_count;
} R2SwitchPkg;

typedef struct R2TreeNode {
    uint32_t key;
    uint32_t audio_or_children; /* leaf: audioNodeId; internal: (count<<16)|idx */
    uint16_t weight;
    uint16_t prob;
} R2TreeNode;

typedef struct R2HircObj {
    uint32_t id;
    uint8_t  type;
    uint8_t  has_3d;
    uint16_t action_type;       /* Action: 0x0403 Play, 0x01xx Stop, 0x02xx Pause, 0x03xx Resume, 0x1204 SetState */
    uint32_t parent_id;
    uint32_t bus_id;
    uint32_t target_id;         /* Action target / Sound source_id / Switch group_id */
    uint32_t extra_id;          /* Action SetState: state_id; Switch: default_switch */
    float    vol_db;
    uint32_t list_start;        /* index into u32_pool (children, actions, or track sources) */
    uint16_t list_count;
    uint16_t aux_count;         /* Switch: switch_pkg count; MusicSwitch: tree_depth */
    uint32_t aux_start;         /* Switch: switch_pkg start; MusicSwitch: arg_group_ids start in u32_pool */
    uint32_t tree_start;        /* MusicSwitch: index into tree_pool */
    uint16_t tree_count;        /* MusicSwitch: node count */
    uint16_t seq_cursor;        /* RanSeq / MusicRanSeq round-robin cursor */
} R2HircObj;

typedef struct R2BnkFile {
    uint32_t bank_id;
    char    *path;
    int      fd; /* opened O_RDONLY for pread, -1 if closed */
} R2BnkFile;

typedef struct R2BnkStore R2BnkStore;

R2BnkStore *r2_bnk_create(void);
void        r2_bnk_destroy(R2BnkStore *st);

void        r2_bnk_set_base_path(R2BnkStore *st, const char *base_path);
const char *r2_bnk_get_base_path(const R2BnkStore *st);

/* Load bank metadata (BKHD + DIDX + HIRC) from full path or base_path/<name>.bnk.
 * Returns 0 on success, <0 on error. Safe to call repeatedly for same bank. */
int         r2_bnk_load_name(R2BnkStore *st, const char *bank_name, uint32_t *out_bank_id);
int         r2_bnk_load_path(R2BnkStore *st, const char *full_path, uint32_t *out_bank_id);

const R2HircObj     *r2_bnk_find_obj(const R2BnkStore *st, uint32_t id);
const R2BnkMediaLoc *r2_bnk_find_media(const R2BnkStore *st, uint32_t source_id);
const R2BnkFile     *r2_bnk_get_file(const R2BnkStore *st, uint16_t bank_idx);

const uint32_t    *r2_bnk_u32_slice(const R2BnkStore *st, uint32_t start);
const R2SwitchPkg *r2_bnk_switch_slice(const R2BnkStore *st, uint32_t start);
const R2TreeNode  *r2_bnk_tree_slice(const R2BnkStore *st, uint32_t start);

/* Evaluate a MusicSwitchCntr decision tree given state getter callback. Returns leaf audioNodeId or 0. */
typedef uint32_t (*R2StateLookupFn)(void *ctx, uint32_t group_id);
uint32_t r2_bnk_eval_music_switch(const R2BnkStore *st, const R2HircObj *sw,
                                  R2StateLookupFn get_state, void *ctx);

/* Stats for diagnostics / memory verification */
size_t   r2_bnk_ram_bytes(const R2BnkStore *st);
uint32_t r2_bnk_obj_count(const R2BnkStore *st);
uint32_t r2_bnk_media_count(const R2BnkStore *st);
uint32_t r2_bnk_bank_count(const R2BnkStore *st);

/* Check if loose Media/<source_id>.wem exists under base_path; writes path into dst. Returns 1 if found. */
int      r2_bnk_find_loose_wem(const R2BnkStore *st, uint32_t source_id, char *dst, size_t dst_sz);

#ifdef __cplusplus
}
#endif

#endif /* R2_BNK_H */
