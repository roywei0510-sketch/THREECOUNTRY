#ifndef UI_AUDIO_H
#define UI_AUDIO_H

#include "game_types.h"

typedef enum {
    SFX_WAR_DRUM = 0,
    SFX_SLASH,
    SFX_HIT,
    SFX_EXPLOSION,
    SFX_BODY_FALL
} SoundEffectId;

void ui_audio_init(void);
void ui_audio_play_sfx(SoundEffectId sfx);
void ui_audio_update(const GameState *state, float dt);
void ui_audio_render_hud(const GameState *state);
void ui_audio_shutdown(void);

#endif /* UI_AUDIO_H */
