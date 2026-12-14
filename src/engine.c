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

static void update_back_tracking_camera(GameState *state, float real_dt) {
    CameraState *cam = &state->camera;

    if (state->mode == GAME_MODE_MANUAL) {
        s_plat.cam_orbit_yaw -= engine_input_get_mouse_dx() * 0.0035f;
    } else {
        /* Smoothly trail behind Lu Bu in auto-demo mode */
        float diff = state->player.yaw - s_plat.cam_orbit_yaw;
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
    Vec3 desired_pos = {
        p.x + sinf(s_plat.cam_orbit_yaw) * base_dist,
        p.y + cam_height,
        p.z + cosf(s_plat.cam_orbit_yaw) * base_dist
    };

    float smooth = engine_clampf(real_dt * 10.0f, 0.0f, 1.0f);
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
        cam->shake_intensity *= expf(-real_dt * 9.0f);
        if (cam->shake_intensity < 0.002f) cam->shake_intensity = 0.0f;
    }

    cam->zoom_offset *= expf(-real_dt * 4.5f);
}

static void handle_baseline_manual_motion(GameState *state, float sim_dt) {
    if (state->mode != GAME_MODE_MANUAL) return;

    float mx = engine_input_get_move_x();
    float mz = engine_input_get_move_z();
    if (fabsf(mx) > 0.01f || fabsf(mz) > 0.01f) {
        float cy = cosf(s_plat.cam_orbit_yaw);
        float sy = sinf(s_plat.cam_orbit_yaw);
        Vec3 forward = {-sy, 0.0f, -cy};
        Vec3 right = {cy, 0.0f, -sy};
        Vec3 move_dir = vec3_normalize(vec3_add(vec3_scale(right, mx), vec3_scale(forward, -mz)));
        float speed = 9.0f;
        state->player.position = vec3_add(state->player.position, vec3_scale(move_dir, speed * sim_dt));
        state->player.yaw = atan2f(-move_dir.x, -move_dir.z);
        if (state->player.action == PLAYER_IDLE) {
            state->player.action = PLAYER_RUN;
        }
    } else if (state->player.action == PLAYER_RUN) {
        state->player.action = PLAYER_IDLE;
    }
}

int engine_init(GameState *state, int width, int height) {
    memset(&s_plat, 0, sizeof(s_plat));
    s_plat.win_width = width;
    s_plat.win_height = height;

    engine_input_init();

    if (engine_gl_create_window_and_context(
            L"\x8D64\x971E\x95DC\x30FB\x7834\x57CE\x4E4B\x6230",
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

        if (engine_input_was_quit_pressed()) {
            state->running = false;
            break;
        }
        if (engine_input_was_toggle_mode_pressed()) {
            state->mode = (state->mode == GAME_MODE_MANUAL) ? GAME_MODE_AUTO_DEMO : GAME_MODE_MANUAL;
        }
        if (engine_input_was_toggle_record_pressed()) {
            if (engine_video_is_recording()) {
                engine_video_stop();
            } else {
                engine_video_start("ChixiaPass_demo.mp4", GAME_TARGET_WIDTH, GAME_TARGET_HEIGHT, GAME_TARGET_FPS);
            }
        }

        QueryPerformanceCounter(&cur_cnt);
        double frame_sec = (double)(cur_cnt.QuadPart - prev_cnt.QuadPart) / (double)freq.QuadPart;
        prev_cnt = cur_cnt;
        if (frame_sec > 0.1) frame_sec = 0.1;
        accumulator += frame_sec;

        while (accumulator >= (double)fixed_dt) {
            float scale = engine_clampf(state->combat.time_scale, 0.05f, 2.0f);
            float sim_dt = fixed_dt * scale;
            state->elapsed_time += fixed_dt;

            handle_baseline_manual_motion(state, sim_dt);
            scene_fortress_update(sim_dt);
            character_lubu_update(&state->player, sim_dt);
            combat_update(state, sim_dt);

            /* Camera & HUD stay responsive at real-time dt during slow motion */
            update_back_tracking_camera(state, fixed_dt);
            ui_audio_update(state, fixed_dt);

            accumulator -= (double)fixed_dt;
        }

        engine_render_reset_draw_counter();
        engine_render_begin_frame(&state->camera, state->player.position, state->elapsed_time);

        /* Pass 1: Shadow Map */
        engine_render_begin_shadow_pass();
        scene_fortress_render(&state->camera);
        character_lubu_render(&state->player);
        combat_render_enemies_and_vfx(state);
        engine_render_draw_fallback_if_empty(state);

        /* Pass 2: HDR Scene + Sky */
        engine_render_begin_hdr_pass();
        scene_fortress_render(&state->camera);
        character_lubu_render(&state->player);
        combat_render_enemies_and_vfx(state);
        engine_render_draw_fallback_if_empty(state);

        /* Pass 3: Bloom + ACES Composite -> 1920x1080 Final FBO */
        engine_render_end_hdr_and_composite(s_plat.win_width, s_plat.win_height);

        /* Pass 4: HUD onto 1920x1080 Final FBO so MP4 captures both 3D + HUD */
        engine_render_bind_final_fbo();
        ui_audio_render_hud(state);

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
