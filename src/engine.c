#include <stdio.h>
#include "engine.h"
#include "character.h"
#include "scene.h"
#include "combat.h"
#include "ui_audio.h"

int engine_init(GameState *state, int width, int height) {
    (void)width;
    (void)height;

    state->running = true;
    state->camera.fov_deg = 60.0f;

    scene_fortress_init();
    character_lubu_init(&state->player);
    combat_init(state);
    ui_audio_init();

    printf("Initialized Chixia Pass (%dx%d @ %d FPS target)\n",
           GAME_TARGET_WIDTH, GAME_TARGET_HEIGHT, GAME_TARGET_FPS);
    return 0;
}

void engine_run(GameState *state) {
    const float fixed_dt = 1.0f / (float)GAME_TARGET_FPS;

    /* Baseline verification tick; replace with Win32 + OpenGL 60 FPS loop in feat/engine-core */
    if (state->running) {
        scene_fortress_update(fixed_dt);
        character_lubu_update(&state->player, fixed_dt);
        combat_update(state, fixed_dt);
        ui_audio_update(state, fixed_dt);

        scene_fortress_render(&state->camera);
        character_lubu_render(&state->player);
        combat_render_enemies_and_vfx(state);
        ui_audio_render_hud(state);

        state->running = false;
    }
}

void engine_shutdown(GameState *state) {
    (void)state;
    ui_audio_shutdown();
    scene_fortress_shutdown();
}
