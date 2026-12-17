#include "engine.h"
#include "character.h"
#include "combat.h"
#include "engine_gl.h"
#include "engine_input.h"
#include "engine_math.h"
#include "engine_render.h"
#include "engine_video.h"
#include "scene.h"
#include "ui_audio.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    HWND hwnd;
    HDC hdc;
    HGLRC hglrc;
    int win_width;
    int win_height;
    bool quit_requested;
    float cam_orbit_yaw;
} EnginePlatform;

static EnginePlatform s_plat;
bool bomb_key_pressed(void);
void guarantee_next_bomb(void);

/* 結局鏡頭使用未縮放的秒數，播放完才交給結算介面。 */
bool scene_fortress_render_ending(const PlayerState *player, float seconds);

static bool battle_ended(const GameState *state) {
    return game_is_defeated(state) || game_is_victorious(state);
}

static void reset_battle_state(GameState *state, double *ending_seconds,
                               bool *film_finished, bool *results_visible) {
    *ending_seconds = 0.0;
    *film_finished = false;
    *results_visible = false;
    state->elapsed_time = 0.0f;
    state->combat.time_scale = 1.0f;
    s_plat.cam_orbit_yaw = 0.0f;
    state->camera.position = (Vec3){0.0f, 3.1f, 7.5f};
    state->camera.target = (Vec3){0.0f, 1.45f, 0.0f};
    character_lubu_init(&state->player);
    combat_init(state);
}

static LRESULT CALLBACK engine_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    LRESULT res = 0;
    if (engine_input_handle_wndproc(hwnd, msg, wparam, lparam, &res)) {
        return res;
    }

    switch (msg) {
        case WM_SIZE:
            s_plat.win_width = (int)LOWORD(lparam);
            s_plat.win_height = (int)HIWORD(lparam);
            return 0;
        case WM_CLOSE:
            s_plat.quit_requested = true;
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            s_plat.quit_requested = true;
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

typedef struct {
    float min_x, max_x;
    float min_y, max_y;
    float min_z, max_z;
} CamWallBox;

static float ray_aabb_intersect(Vec3 orig, Vec3 delta, const CamWallBox *b) {
    float tmin = 0.0f;
    float tmax = 1.0f;

    const float o[3] = {orig.x, orig.y, orig.z};
    const float d[3] = {delta.x, delta.y, delta.z};
    const float lo[3] = {b->min_x, b->min_y, b->min_z};
    const float hi[3] = {b->max_x, b->max_y, b->max_z};

    for (int i = 0; i < 3; ++i) {
        if (fabsf(d[i]) < 1e-6f) {
            if (o[i] < lo[i] || o[i] > hi[i]) {
                return 2.0f;
            }
        } else {
            float inv = 1.0f / d[i];
            float t1 = (lo[i] - o[i]) * inv;
            float t2 = (hi[i] - o[i]) * inv;
            if (t1 > t2) {
                float tmp = t1;
                t1 = t2;
                t2 = tmp;
            }
            if (t1 > tmin) tmin = t1;
            if (t2 < tmax) tmax = t2;
            if (tmin > tmax) {
                return 2.0f;
            }
        }
    }
    return tmin;
}

static Vec3 resolve_camera_wall_collision(Vec3 target, Vec3 pos) {
    /* Expanded solid fortress walls & gatehouse AABBs (clearance=1.2m prevents near-plane clipping) */
    static const CamWallBox walls[] = {
        /* North Main Wall (z = -26.5) */
        {-56.0f,  56.0f, -1.0f, 14.0f, -34.0f, -25.3f},
        /* Central Gatehouse & Red Gate protrusion (x in [-7, 7], front z = -23.5) */
        { -8.2f,   8.2f, -1.0f, 16.0f, -34.0f, -22.3f},
        /* West Side Wall (inner face x = -32.0, z in [-26.5, 38.5]) */
        {-38.0f, -30.8f, -1.0f, 12.0f, -28.0f,  39.7f},
        /* East Side Wall (inner face x = +32.0, z in [-26.5, 38.5]) */
        { 30.8f,  38.0f, -1.0f, 12.0f, -28.0f,  39.7f}
    };
    const int wall_count = (int)(sizeof(walls) / sizeof(walls[0]));

    Vec3 delta = vec3_sub(pos, target);
    float best_t = 1.0f;
    for (int i = 0; i < wall_count; ++i) {
        float hit_t = ray_aabb_intersect(target, delta, &walls[i]);
        if (hit_t >= 0.0f && hit_t < best_t) {
            best_t = hit_t;
        }
    }

    Vec3 out = pos;
    if (best_t < 1.0f) {
        float safe_t = engine_clampf(best_t - 0.02f, 0.12f, 1.0f);
        out = vec3_add(target, vec3_scale(delta, safe_t));
        /* Slightly raise over-the-shoulder view when compressed against a wall */
        out.y += (1.0f - safe_t) * 0.95f;
    }

    /* Final hard containment clamp so shake/lerp can never push camera into walls or floor */
    out.x = engine_clampf(out.x, -30.7f, 30.7f);
    float min_z = (fabsf(out.x) < 8.2f) ? -22.2f : -25.2f;
    if (out.z < min_z) out.z = min_z;
    if (out.z > 46.0f) out.z = 46.0f;
    if (out.y < 0.75f) out.y = 0.75f;
    return out;
}

static void update_back_tracking_camera(GameState *state, float real_dt) {
    CameraState *cam = &state->camera;

    if (state->mode == GAME_MODE_MANUAL) {
        s_plat.cam_orbit_yaw -= engine_input_get_mouse_dx() * 0.0035f;
    } else {
        /* Smoothly trail behind Lu Bu in auto-demo mode (combat_vfx yaw=0 faces +Z, model yaw=0 faces -Z) */
        float target_cam_yaw = state->player.yaw + ENGINE_PI;
        float diff = target_cam_yaw - s_plat.cam_orbit_yaw;
        while (diff > ENGINE_PI) diff -= 2.0f * ENGINE_PI;
        while (diff < -ENGINE_PI) diff += 2.0f * ENGINE_PI;
        s_plat.cam_orbit_yaw += diff * engine_clampf(real_dt * 3.0f, 0.0f, 1.0f);
    }

    float base_dist = 7.5f - cam->zoom_offset;
    base_dist = engine_clampf(base_dist, 2.8f, 14.0f);
    float cam_height = 3.1f - cam->zoom_offset * 0.35f;
    cam_height = engine_clampf(cam_height, 1.4f, 6.0f);

    Vec3 p = state->player.position;
    Vec3 desired_target = {p.x, p.y + 1.45f, p.z};
    Vec3 raw_desired_pos = {
        p.x + sinf(s_plat.cam_orbit_yaw) * base_dist,
        p.y + cam_height,
        p.z + cosf(s_plat.cam_orbit_yaw) * base_dist
    };
    Vec3 desired_pos = resolve_camera_wall_collision(desired_target, raw_desired_pos);

    float smooth = engine_clampf(real_dt * 12.0f, 0.0f, 1.0f);
    cam->target = vec3_lerp(cam->target, desired_target, smooth);
    cam->position = vec3_lerp(cam->position, desired_pos, smooth);

    if (cam->shake_intensity > 0.001f) {
        float t = state->elapsed_time * 47.0f;
        Vec3 shake = {
            sinf(t * 1.3f) * cam->shake_intensity,
            cosf(t * 1.9f) * cam->shake_intensity * 0.7f,
            sinf(t * 2.3f) * cam->shake_intensity
        };
        cam->position = vec3_add(cam->position, shake);
        cam->target = vec3_add(cam->target, vec3_scale(shake, 0.4f));
    }

    /* Enforce collision again after lerp + camera shake so camera never clips walls */
    cam->position = resolve_camera_wall_collision(cam->target, cam->position);
}

int engine_init(GameState *state, int width, int height) {
    memset(&s_plat, 0, sizeof(s_plat));
    s_plat.win_width = width;
    s_plat.win_height = height;

    engine_input_init();

    if (engine_gl_create_window_and_context(
            L"\x864E\x7262\x95DC\x30FB\x7121\x96D9\x5442\x5E03",
            width, height, engine_wnd_proc,
            &s_plat.hwnd, &s_plat.hdc, &s_plat.hglrc) != 0) {
        return -1;
    }

    if (engine_render_init(GAME_TARGET_WIDTH, GAME_TARGET_HEIGHT) != 0) {
        engine_gl_destroy_window_and_context(s_plat.hwnd, s_plat.hdc, s_plat.hglrc);
        return -1;
    }

    state->running = true;
    state->camera.fov_deg = 60.0f;
    state->camera.position = (Vec3){0.0f, 3.1f, 7.5f};
    state->camera.target = (Vec3){0.0f, 1.45f, 0.0f};
    if (state->combat.time_scale <= 0.0f) {
        state->combat.time_scale = 1.0f;
    }

    scene_fortress_init();
    character_lubu_init(&state->player);
    combat_init(state);
    ui_audio_init();

    return 0;
}

void engine_run(GameState *state) {
    LARGE_INTEGER freq, prev_cnt, cur_cnt;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&prev_cnt);

    const float fixed_dt = 1.0f / (float)GAME_TARGET_FPS;
    double accumulator = 0.0;
    double ending_seconds = 0.0;
    bool film_finished = false;
    bool results_visible = false;

    while (state->running && !s_plat.quit_requested) {
        engine_input_begin_frame();

        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                s_plat.quit_requested = true;
                state->running = false;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!state->running || s_plat.quit_requested) break;

        engine_input_poll_async(s_plat.hwnd, s_plat.win_width, s_plat.win_height);

        if (state->difficulty_menu_open) {
            int chosen = engine_input_get_pressed_difficulty_key();
            if (chosen < 0 && engine_input_was_lmb_pressed()) {
                float mx = engine_input_get_hud_mouse_x();
                float my = engine_input_get_hud_mouse_y();
                for (int tier = 0; tier < DIFFICULTY_COUNT; ++tier) {
                    if (engine_input_point_in_rect(mx, my,
                            hud_diff_card_x(tier), hud_diff_card_y(tier),
                            HUD_DIFF_CARD_W, HUD_DIFF_CARD_H)) {
                        chosen = tier;
                        break;
                    }
                }
            }
            if (chosen >= 0 && chosen < DIFFICULTY_COUNT) {
                state->difficulty = (DifficultyLevel)chosen;
                state->difficulty_menu_open = false;
                reset_battle_state(state, &ending_seconds, &film_finished, &results_visible);
            }
        } else {
            if (!battle_ended(state) && bomb_key_pressed()) guarantee_next_bomb();
            if (!battle_ended(state) && engine_input_was_toggle_mode_pressed()) {
                state->mode = (state->mode == GAME_MODE_MANUAL) ? GAME_MODE_AUTO_DEMO : GAME_MODE_MANUAL;
            }
            if (!battle_ended(state) && engine_input_was_difficulty_menu_pressed()) {
                state->difficulty_menu_open = true;
            }
            if (!battle_ended(state) && engine_input_was_lmb_pressed()) {
                float mx = engine_input_get_hud_mouse_x();
                float my = engine_input_get_hud_mouse_y();
                if (engine_input_point_in_rect(mx, my,
                        HUD_BADGE_DIFF_X, HUD_BADGE_DIFF_Y, HUD_BADGE_DIFF_W, HUD_BADGE_DIFF_H)) {
                    state->difficulty_menu_open = true;
                }
            }
        }
        if (engine_input_was_toggle_record_pressed()) {
            if (engine_video_is_recording()) {
                engine_video_stop();
            } else {
                engine_video_start("ChixiaPass_demo.mp4", GAME_TARGET_WIDTH, GAME_TARGET_HEIGHT, GAME_TARGET_FPS);
            }
        }

        if (results_visible && !state->difficulty_menu_open) {
            bool want_restart = engine_input_was_restart_pressed();
            bool want_diff = engine_input_was_difficulty_menu_pressed();
            bool want_quit = false;

            if (engine_input_was_lmb_pressed()) {
                float mx = engine_input_get_hud_mouse_x();
                float my = engine_input_get_hud_mouse_y();
                if (engine_input_point_in_rect(mx, my,
                        HUD_BTN_RESTART_X, HUD_BTN_RESTART_Y, HUD_BTN_RESTART_W, HUD_BTN_RESTART_H)) {
                    want_restart = true;
                } else if (engine_input_point_in_rect(mx, my,
                        HUD_BTN_DIFF_X, HUD_BTN_DIFF_Y, HUD_BTN_DIFF_W, HUD_BTN_DIFF_H)) {
                    want_diff = true;
                } else if (engine_input_point_in_rect(mx, my,
                        HUD_BTN_QUIT_X, HUD_BTN_QUIT_Y, HUD_BTN_QUIT_W, HUD_BTN_QUIT_H)) {
                    want_quit = true;
                }
            }

            if (want_quit) {
                state->running = false;
                break;
            }
            if (want_diff) {
                state->difficulty_menu_open = true;
            } else if (want_restart) {
                reset_battle_state(state, &ending_seconds, &film_finished, &results_visible);
            }
        }

        QueryPerformanceCounter(&cur_cnt);
        double frame_sec = (double)(cur_cnt.QuadPart - prev_cnt.QuadPart) / (double)freq.QuadPart;
        prev_cnt = cur_cnt;
        if (frame_sec > 0.1) frame_sec = 0.1;
        accumulator += frame_sec;

        while (accumulator >= (double)fixed_dt) {
            if (state->difficulty_menu_open) {
                /* 難度選擇畫面：緩慢環繞虎牢關背景，暫停戰鬥模擬避免開戰前遭敵兵圍攻 */
                scene_fortress_update(fixed_dt);
                s_plat.cam_orbit_yaw += fixed_dt * 0.22f;
                Vec3 p = state->player.position;
                Vec3 tgt = {p.x, p.y + 1.65f, p.z};
                Vec3 raw_pos = {
                    p.x + sinf(s_plat.cam_orbit_yaw) * 8.2f,
                    p.y + 3.4f,
                    p.z + cosf(s_plat.cam_orbit_yaw) * 8.2f
                };
                state->camera.target = tgt;
                state->camera.position = resolve_camera_wall_collision(tgt, raw_pos);
                ui_audio_update(state, fixed_dt);
                accumulator -= (double)fixed_dt;
                continue;
            }

            float scale = engine_clampf(state->combat.time_scale, 0.05f, 2.0f);
            float sim_dt = fixed_dt * scale;
            if (!battle_ended(state)) {
                const float limit = game_get_difficulty_config(state->difficulty).time_limit_sec;
                state->elapsed_time += fixed_dt;
                if (state->elapsed_time > limit) {
                    state->elapsed_time = limit;
                }
            }

            scene_fortress_update(sim_dt);
            character_lubu_update(&state->player, sim_dt);
            /* combat_update applies time_scale internally while keeping hitstop/cinematics on real dt */
            combat_update(state, fixed_dt);

            /* 勝負成立的當幀就暫停戰鬥 HUD，避免結算先閃現；傳 dt=0 讓勝敗專屬配樂於過場動畫首幀立即奏響。 */
            if (battle_ended(state)) {
                if (film_finished) {
                    ui_audio_update(state, fixed_dt);
                    results_visible = true;
                } else {
                    ending_seconds += fixed_dt;
                    ui_audio_update(state, 0.0f);
                }
            } else {
                update_back_tracking_camera(state, fixed_dt);
                ui_audio_update(state, fixed_dt);
            }

            accumulator -= (double)fixed_dt;
        }

        engine_render_reset_draw_counter();
        engine_render_begin_frame(&state->camera, state->player.position, state->elapsed_time);

        /* Pass 1: Shadow Map (reserved for instanced shader geometry) */
        engine_render_begin_shadow_pass();

        /* Pass 2: HDR Scene + Fixed-Pipeline Character/Fortress/Combat */
        engine_render_begin_hdr_pass();
        engine_render_sync_fixed_pipeline();
        if (!state->difficulty_menu_open && battle_ended(state)) {
            PlayerState ending_player = state->player;
            if (game_is_defeated(state)) {
                /* 逾時敗北時同樣觸發呂布跪地畫戟脫手的敗北過場運鏡 */
                ending_player.hp = 0.0f;
            }
            film_finished = scene_fortress_render_ending(&ending_player, (float)ending_seconds);
        } else {
            scene_fortress_render(&state->camera);
            PlayerState render_player = state->player;
            render_player.yaw += ENGINE_PI;
            character_lubu_render(&render_player);
            combat_render_enemies_and_vfx(state);
        }

        /* Pass 3: Bloom + ACES Composite -> 1920x1080 Final FBO */
        engine_render_end_hdr_and_composite(s_plat.win_width, s_plat.win_height);

        /* Pass 4: HUD onto 1920x1080 Final FBO so MP4 captures both 3D + HUD */
        engine_render_bind_final_fbo();
        if (state->difficulty_menu_open || !battle_ended(state) || results_visible) {
            ui_audio_render_hud(state);
        }

        /* Record exact 1080p frame if recording is active */
        if (engine_video_is_recording()) {
            engine_video_capture_frame(engine_render_get_final_fbo());
        }

        /* Present to window backbuffer */
        engine_render_present_final_fbo(s_plat.win_width, s_plat.win_height);
        SwapBuffers(s_plat.hdc);
    }
}

void engine_shutdown(GameState *state) {
    (void)state;
    engine_video_stop();
    ui_audio_shutdown();
    scene_fortress_shutdown();
    engine_render_shutdown();
    engine_gl_destroy_window_and_context(s_plat.hwnd, s_plat.hdc, s_plat.hglrc);
    memset(&s_plat, 0, sizeof(s_plat));
}
