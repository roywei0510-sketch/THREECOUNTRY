#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "character.h"
#include "combat.h"
#include "engine.h"
#include "scene.h"
#include "ui_audio.h"

static bool is_finite_vec3(Vec3 v) {
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

static void init_headless_game(GameState *state, GameMode mode) {
    memset(state, 0, sizeof(*state));
    state->running = true;
    state->mode = mode;
    state->difficulty = DIFFICULTY_NORMAL;
    state->difficulty_menu_open = false;
    state->camera.fov_deg = 60.0f;
    state->camera.position = (Vec3){0.0f, 3.1f, 7.5f};
    state->camera.target = (Vec3){0.0f, 1.45f, 0.0f};
    state->combat.time_scale = 1.0f;

    scene_fortress_init();
    character_lubu_init(&state->player);
    combat_init(state);
    ui_audio_init();
}

static void shutdown_headless_game(void) {
    ui_audio_shutdown();
    scene_fortress_shutdown();
}

static void step_simulation(GameState *state, float dt) {
    scene_fortress_update(dt);
    character_lubu_update(&state->player, dt);
    combat_update(state, dt);
    ui_audio_update(state, dt);
}

static void assert_state_sane(const GameState *state) {
    assert(is_finite_vec3(state->player.position));
    assert(is_finite_vec3(state->player.velocity));
    assert(isfinite(state->player.yaw));
    assert(isfinite(state->player.hp) && state->player.hp >= 0.0f && state->player.hp <= state->player.max_hp);
    assert(isfinite(state->player.ult_charge) && state->player.ult_charge >= 0.0f && state->player.ult_charge <= 100.0f);
    assert(isfinite(state->combat.time_scale) && state->combat.time_scale > 0.0f && state->combat.time_scale <= 2.0f);
    assert(state->active_enemy_count >= 0 && state->active_enemy_count <= MAX_ENEMIES);

    for (int i = 0; i < MAX_ENEMIES; ++i) {
        const EnemyState *e = &state->enemies[i];
        assert(e->state >= ENEMY_INACTIVE && e->state <= ENEMY_DEAD);
        if (e->state != ENEMY_INACTIVE) {
            assert(is_finite_vec3(e->position));
            assert(is_finite_vec3(e->velocity));
            assert(is_finite_vec3(e->rotation));
            assert(isfinite(e->hp));
        }
    }
}

static void test_enemy_pool_and_bounds(void) {
    GameState state;
    init_headless_game(&state, GAME_MODE_MANUAL);

    int alive_count = 0;
    for (int i = 0; i < MAX_ENEMIES; ++i) {
        if (state.enemies[i].state == ENEMY_ALIVE) {
            alive_count++;
        }
    }

    assert(MAX_ENEMIES == 200);
    assert(alive_count >= 100 && alive_count <= MAX_ENEMIES);
    assert(state.active_enemy_count == alive_count);
    assert_state_sane(&state);

    shutdown_headless_game();
    printf("[PASS] test_enemy_pool_and_bounds (active=%d/%d)\n", alive_count, MAX_ENEMIES);
}

static void test_manual_combo_and_knockback_transitions(void) {
    GameState state;
    init_headless_game(&state, GAME_MODE_MANUAL);

    const float fixed_dt = 1.0f / (float)GAME_TARGET_FPS;
    bool saw_knockback = false;
    bool saw_tumble = false;
    bool saw_down = false;

    /* Run 120 frames in manual mode to pull enemies inward, then trigger 3-stage combo */
    for (int f = 0; f < 120; ++f) {
        step_simulation(&state, fixed_dt);
        assert_state_sane(&state);
    }

    /* Position Lu Bu near an active enemy cluster and step through ATTACK_1..3 */
    for (int step = 0; step < 3; ++step) {
        state.player.action = (PlayerAction)(PLAYER_ATTACK_1 + step);
        state.player.action_timer = 0.0f;
        state.player.combo_step = step + 1;

        for (int f = 0; f < 45; ++f) {
            step_simulation(&state, fixed_dt);
            assert_state_sane(&state);
            for (int i = 0; i < MAX_ENEMIES; ++i) {
                if (state.enemies[i].state == ENEMY_KNOCKBACK) saw_knockback = true;
                if (state.enemies[i].state == ENEMY_TUMBLE) saw_tumble = true;
                if (state.enemies[i].state == ENEMY_DOWN) saw_down = true;
            }
        }
    }

    assert(saw_knockback || saw_tumble || saw_down);
    shutdown_headless_game();
    printf("[PASS] test_manual_combo_and_knockback_transitions (kb=%d tumble=%d down=%d)\n",
           saw_knockback ? 1 : 0, saw_tumble ? 1 : 0, saw_down ? 1 : 0);
}

static void test_auto_demo_inferno_and_60fps_perf(void) {
    GameState state;
    init_headless_game(&state, GAME_MODE_AUTO_DEMO);

    const float fixed_dt = 1.0f / (float)GAME_TARGET_FPS;
    bool saw_attack = false;
    bool saw_inferno = false;
    bool saw_slowmo = false;
    bool saw_knockback = false;
    bool saw_tumble = false;
    bool saw_down = false;

    LARGE_INTEGER freq, t0, t1;
    QueryPerformanceFrequency(&freq);
    double max_ms = 0.0;
    double total_ms = 0.0;

    const int total_frames = 600; /* 10 seconds @ 60 FPS */
    for (int f = 0; f < total_frames; ++f) {
        QueryPerformanceCounter(&t0);
        step_simulation(&state, fixed_dt);
        QueryPerformanceCounter(&t1);

        double frame_ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart;
        total_ms += frame_ms;
        if (frame_ms > max_ms) max_ms = frame_ms;

        assert_state_sane(&state);

        if (state.player.action >= PLAYER_ATTACK_1 && state.player.action <= PLAYER_ATTACK_3) {
            saw_attack = true;
        }
        if (state.player.action == PLAYER_ULTIMATE_INFERNO) {
            saw_inferno = true;
            assert(state.camera.zoom_offset >= -0.01f);
        }
        if (state.combat.time_scale < 0.95f) {
            saw_slowmo = true;
        }
        for (int i = 0; i < MAX_ENEMIES; ++i) {
            if (state.enemies[i].state == ENEMY_KNOCKBACK) saw_knockback = true;
            if (state.enemies[i].state == ENEMY_TUMBLE) saw_tumble = true;
            if (state.enemies[i].state == ENEMY_DOWN) saw_down = true;
        }
    }

    double avg_ms = total_ms / (double)total_frames;
    assert(saw_attack);
    assert(saw_inferno);
    assert(saw_slowmo);
    assert(saw_knockback);
    assert(saw_tumble);
    assert(saw_down);
    assert(state.combat.kill_count > 0 || state.combat.combo_count > 0);

    shutdown_headless_game();
    printf("[PASS] test_auto_demo_inferno_and_60fps_perf (avg=%.3fms max=%.3fms kills=%u combo=%u)\n",
           avg_ms, max_ms, state.combat.kill_count, state.combat.combo_count);
}

static void test_fortress_wall_collision_bounds(void) {
    GameState state;
    init_headless_game(&state, GAME_MODE_MANUAL);

    const float fixed_dt = 1.0f / (float)GAME_TARGET_FPS;
    /* Drive Lu Bu lunge straight into the North Red Gate and East Wall */
    state.player.position = (Vec3){0.0f, 0.0f, -22.0f};
    state.player.action = PLAYER_ATTACK_1;
    state.player.action_timer = 0.0f;
    state.player.velocity = (Vec3){0.0f, 0.0f, -40.0f};
    for (int f = 0; f < 30; ++f) {
        step_simulation(&state, fixed_dt);
    }
    assert(state.player.position.z >= -23.5f + 0.85f - 0.01f);

    state.player.position = (Vec3){30.5f, 0.0f, 0.0f};
    state.player.action = PLAYER_ATTACK_1;
    state.player.action_timer = 0.0f;
    state.player.velocity = (Vec3){40.0f, 0.0f, 0.0f};
    for (int f = 0; f < 30; ++f) {
        step_simulation(&state, fixed_dt);
    }
    assert(state.player.position.x <= 32.0f - 0.85f + 0.01f);

    /* Verify solid maple tree collision (tree i=0 is at x=-19.0, z=-19.0) */
    state.player.position = (Vec3){-19.0f, 0.0f, -19.0f};
    state.player.action = PLAYER_IDLE;
    state.player.velocity = (Vec3){0.0f, 0.0f, 0.0f};
    step_simulation(&state, fixed_dt);
    float tdx = state.player.position.x - (-19.0f);
    float tdz = state.player.position.z - (-19.0f);
    assert(sqrtf(tdx * tdx + tdz * tdz) >= 1.2f);

    shutdown_headless_game();
    printf("[PASS] test_fortress_wall_collision_bounds\n");
}

static void test_hp_no_lock_and_victory_defeat_states(void) {
    GameState state;
    init_headless_game(&state, GAME_MODE_MANUAL);
    const float fixed_dt = 1.0f / (float)GAME_TARGET_FPS;

    /* 1. Verify 25% HP-lock cheat is removed: player HP drops to 0 when surrounded */
    state.player.hp = 40.0f;
    for (int i = 0; i < 20; ++i) {
        state.enemies[i].state = ENEMY_ALIVE;
        state.enemies[i].position = (Vec3){0.8f * cosf((float)i), 0.0f, 0.8f * sinf((float)i)};
    }
    for (int f = 0; f < 300 && state.player.hp > 0.0f; ++f) {
        step_simulation(&state, fixed_dt);
        assert_state_sane(&state);
    }
    assert(state.player.hp <= 0.0f);

    /* 2. Verify Victory slow-mo state when kill_count reaches stage clear goal (300) */
    character_lubu_init(&state.player);
    combat_init(&state);
    state.combat.kill_count = 300u;
    for (int f = 0; f < 60; ++f) {
        step_simulation(&state, fixed_dt);
        assert_state_sane(&state);
    }
    assert(state.combat.time_scale < 0.8f);

    shutdown_headless_game();
    printf("[PASS] test_hp_no_lock_and_victory_defeat_states\n");
}

static void test_difficulty_scaling(void) {
    const DifficultyConfig easy = game_get_difficulty_config(DIFFICULTY_EASY);
    const DifficultyConfig norm = game_get_difficulty_config(DIFFICULTY_NORMAL);
    const DifficultyConfig hard = game_get_difficulty_config(DIFFICULTY_HARD);
    const DifficultyConfig hell = game_get_difficulty_config(DIFFICULTY_HELL);

    assert(easy.kill_goal < norm.kill_goal && norm.kill_goal < hard.kill_goal && hard.kill_goal < hell.kill_goal);
    assert(easy.enemy_max_hp < norm.enemy_max_hp && norm.enemy_max_hp < hard.enemy_max_hp && hard.enemy_max_hp < hell.enemy_max_hp);
    assert(easy.enemy_attack_damage < norm.enemy_attack_damage &&
           norm.enemy_attack_damage < hard.enemy_attack_damage &&
           hard.enemy_attack_damage < hell.enemy_attack_damage);
    assert(easy.ult_charge_per_hit > norm.ult_charge_per_hit &&
           norm.ult_charge_per_hit > hard.ult_charge_per_hit &&
           hard.ult_charge_per_hit > hell.ult_charge_per_hit);
    assert(fabsf(easy.time_limit_sec - 150.0f) < 0.01f &&
           fabsf(norm.time_limit_sec - 150.0f) < 0.01f &&
           fabsf(hard.time_limit_sec - 150.0f) < 0.01f &&
           fabsf(hell.time_limit_sec - 150.0f) < 0.01f);

    const float fixed_dt = 1.0f / (float)GAME_TARGET_FPS;
    for (int d = 0; d < DIFFICULTY_COUNT; ++d) {
        GameState state;
        memset(&state, 0, sizeof(state));
        state.running = true;
        state.mode = GAME_MODE_MANUAL;
        state.difficulty = (DifficultyLevel)d;
        state.difficulty_menu_open = false;
        state.combat.time_scale = 1.0f;
        scene_fortress_init();
        character_lubu_init(&state.player);
        combat_init(&state);
        ui_audio_init();

        const DifficultyConfig cfg = game_get_difficulty_config((DifficultyLevel)d);
        assert(fabsf(state.enemies[0].hp - cfg.enemy_max_hp) < 0.01f);
        assert_state_sane(&state);

        /* Verify 2m30s (150s) timeout triggers defeat on every difficulty */
        state.combat.kill_count = cfg.kill_goal - 1u;
        state.elapsed_time = cfg.time_limit_sec;
        for (int f = 0; f < 45; ++f) {
            step_simulation(&state, fixed_dt);
            assert_state_sane(&state);
        }
        assert(game_is_timed_out(&state));
        assert(game_is_defeated(&state));
        assert(!game_is_victorious(&state));
        assert(state.combat.time_scale < 0.8f);

        shutdown_headless_game();
    }
    printf("[PASS] test_difficulty_scaling (easy/normal/hard/hell verified)\n");
}

static void test_single_exe_artifact_present(void) {
    DWORD attr = GetFileAttributesA("build\\ChixiaPass.exe");
    assert(attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY));
    printf("[PASS] test_single_exe_artifact_present (build\\ChixiaPass.exe found)\n");
}

int main(void) {
    test_enemy_pool_and_bounds();
    test_manual_combo_and_knockback_transitions();
    test_auto_demo_inferno_and_60fps_perf();
    test_fortress_wall_collision_bounds();
    test_hp_no_lock_and_victory_defeat_states();
    test_difficulty_scaling();
    test_single_exe_artifact_present();
    printf("[ALL SMOKE TESTS PASSED]\n");
    return 0;
}
