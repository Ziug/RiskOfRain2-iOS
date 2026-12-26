#ifndef R2_MIXER_H
#define R2_MIXER_H

#include <stddef.h>
#include <stdint.h>
#include "r2_bnk.h"

#ifdef __cplusplus
extern "C" {
#endif

#define R2_SAMPLE_RATE 44100

typedef void (*R2VoiceEndCallbackFn)(void *ctx, uint32_t playing_id, uint32_t event_id,
                                     uint64_t game_obj_id, uintptr_t cookie, uint32_t flags);

typedef struct R2Mixer R2Mixer;

R2Mixer *r2_mixer_create(R2BnkStore *bnk);
void     r2_mixer_destroy(R2Mixer *mx);

void r2_mixer_set_end_callback(R2Mixer *mx, R2VoiceEndCallbackFn fn, void *ctx);

/* GameObject / Listener / 3D position tracking */
void r2_mixer_register_obj(R2Mixer *mx, uint64_t go_id);
void r2_mixer_unregister_obj(R2Mixer *mx, uint64_t go_id);
void r2_mixer_set_default_listener(R2Mixer *mx, uint64_t go_id);
void r2_mixer_set_obj_pos(R2Mixer *mx, uint64_t go_id,
                          float px, float py, float pz,
                          float fx, float fy, float fz,
                          float ux, float uy, float uz);

/* States, Switches, RTPCs */
void r2_mixer_set_state(R2Mixer *mx, uint32_t group_id, uint32_t state_id);
void r2_mixer_set_switch(R2Mixer *mx, uint32_t group_id, uint32_t switch_id, uint64_t go_id);
void r2_mixer_set_rtpc(R2Mixer *mx, uint32_t rtpc_id, float value);

/* Events & Playback */
uint32_t r2_mixer_post_event(R2Mixer *mx, uint32_t event_id, uint64_t go_id,
                             uint32_t flags, uintptr_t cookie);
void     r2_mixer_stop_playing_id(R2Mixer *mx, uint32_t playing_id);
void     r2_mixer_stop_all(R2Mixer *mx, uint64_t go_id); /* go_id==0 stops all */
void     r2_mixer_execute_action_on_event(R2Mixer *mx, uint32_t event_id, int action_type, uint64_t go_id);
void     r2_mixer_suspend(R2Mixer *mx, int suspended);

/* Real-time render callback: writes interleaved stereo float32 (2 * frames floats) at 44100 Hz */
void     r2_mixer_render(R2Mixer *mx, float *out_lr, uint32_t frames);

/* Diagnostics */
size_t   r2_mixer_ram_bytes(const R2Mixer *mx);
uint32_t r2_mixer_active_sfx_count(const R2Mixer *mx);
uint32_t r2_mixer_active_music_source_id(const R2Mixer *mx);

#ifdef __cplusplus
}
#endif

#endif /* R2_MIXER_H */
