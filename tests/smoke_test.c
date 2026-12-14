#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "character.h"
#include "combat.h"
#include "engine.h"
#include "scene.h"
#include "ui_audio.h"

static void test_initial_state(void) {
    GameState state;
    memset(&state, 0, sizeof(state));
    state.mode = GAME_MODE_AUTO_DEMO;
    state.combat.time_scale = 1.0f;

    assert(engine_init(&state, GAME_TARGET_WIDTH, GAME_TARGET_HEIGHT) == 0);
    assert(state.running == true);
    assert(state.player.hp > 0.0f);
    assert(state.player.max_hp >= state.player.hp);
    assert(MAX_ENEMIES >= 100 && MAX_ENEMIES <= 200);

    for (int i = 0; i < MAX_ENEMIES; ++i) {
        assert(state.enemies[i].state == ENEMY_INACTIVE ||
               state.enemies[i].state == ENEMY_ALIVE);
    }

    engine_shutdown(&state);
    printf("[PASS] test_initial_state\n");
}

static void test_auto_demo_simulation_180_frames(void) {
    GameState state;
    memset(&state, 0, sizeof(state));
    state.mode = GAME_MODE_AUTO_DEMO;
    state.combat.time_scale = 1.0f;

    assert(engine_init(&state, GAME_TARGET_WIDTH, GAME_TARGET_HEIGHT) == 0);

    const float fixed_dt = 1.0f / (float)GAME_TARGET_FPS;
    for (int frame = 0; frame < 180; ++frame) {
        scene_fortress_update(fixed_dt);
        character_lubu_update(&state.player, fixed_dt);
        combat_update(&state, fixed_dt);
        ui_audio_update(&state, fixed_dt);

        assert(!isnan(state.player.position.x));
        assert(!isnan(state.player.position.y));
        assert(!isnan(state.player.position.z));
    }

    engine_shutdown(&state);
    printf("[PASS] test_auto_demo_simulation_180_frames\n");
}

int main(void) {
    test_initial_state();
    test_auto_demo_simulation_180_frames();
    printf("[ALL SMOKE TESTS PASSED]\n");
    return 0;
}
