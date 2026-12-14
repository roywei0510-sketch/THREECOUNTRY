#ifndef ENGINE_INPUT_H
#define ENGINE_INPUT_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdbool.h>

#define HUD_STAGE_CLEAR_KILLS_GOAL 300u

/* End-screen clickable button rects in 1920x1080 virtual HUD coordinates */
#define HUD_BTN_RESTART_X 600.0f
#define HUD_BTN_RESTART_Y 668.0f
#define HUD_BTN_RESTART_W 320.0f
#define HUD_BTN_RESTART_H 72.0f

#define HUD_BTN_QUIT_X    1000.0f
#define HUD_BTN_QUIT_Y    668.0f
#define HUD_BTN_QUIT_W    320.0f
#define HUD_BTN_QUIT_H    72.0f

void engine_input_init(void);
void engine_input_begin_frame(void);
void engine_input_poll_async(HWND hwnd, int win_w, int win_h);
bool engine_input_handle_wndproc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam, LRESULT *out_res);

float engine_input_get_move_x(void);
float engine_input_get_move_z(void);
float engine_input_get_mouse_dx(void);
float engine_input_get_hud_mouse_x(void);
float engine_input_get_hud_mouse_y(void);

bool engine_input_is_lmb_down(void);
bool engine_input_was_lmb_pressed(void);
bool engine_input_is_rmb_down(void);
bool engine_input_was_rmb_pressed(void);
bool engine_input_was_dodge_pressed(void);
bool engine_input_was_toggle_mode_pressed(void);
bool engine_input_was_toggle_record_pressed(void);
bool engine_input_was_restart_pressed(void);
bool engine_input_was_quit_pressed(void);

static inline bool engine_input_point_in_rect(float px, float py, float x, float y, float w, float h) {
    return (px >= x && px <= (x + w) && py >= y && py <= (y + h));
}

#endif /* ENGINE_INPUT_H */
