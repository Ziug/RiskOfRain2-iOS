#ifndef R2_AUDIO_IOS_H
#define R2_AUDIO_IOS_H

#include "r2_mixer.h"

#ifdef __cplusplus
extern "C" {
#endif

int  r2_audio_ios_start(R2Mixer *mixer);
void r2_audio_ios_stop(void);
void r2_audio_ios_set_suspended(int suspended);

#ifdef __cplusplus
}
#endif

#endif /* R2_AUDIO_IOS_H */
