#include "ui_audio.h"

void ui_audio_init(void) {
    /* Initialize Traditional Chinese HUD fonts and procedural/embedded SFX synthesizer in feat/ui-audio */
}

void ui_audio_play_sfx(SoundEffectId sfx) {
    (void)sfx;
}

void ui_audio_update(const GameState *state, float dt) {
    (void)state;
    (void)dt;
}

void ui_audio_render_hud(const GameState *state) {
    (void)state;
    /* Render top-left title, right-side large golden combo counter, and black/red/gold HUD */
}

void ui_audio_shutdown(void) {
    /* Release audio device and UI resources */
}
