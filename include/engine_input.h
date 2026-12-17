#ifndef ENGINE_INPUT_H
#define ENGINE_INPUT_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdbool.h>

#define HUD_STAGE_CLEAR_KILLS_GOAL 300u

/* End-screen clickable button rects in 1920x1080 virtual HUD coordinates */
#define HUD_BTN_RESTART_X 534.0f
#define HUD_BTN_RESTART_Y 668.0f
#define HUD_BTN_RESTART_W 260.0f
#define HUD_BTN_RESTART_H 72.0f

#define HUD_BTN_DIFF_X    830.0f
#define HUD_BTN_DIFF_Y    668.0f
#define HUD_BTN_DIFF_W    260.0f
#define HUD_BTN_DIFF_H    72.0f

#define HUD_BTN_QUIT_X    1126.0f
#define HUD_BTN_QUIT_Y    668.0f
#define HUD_BTN_QUIT_W    260.0f
#define HUD_BTN_QUIT_H    72.0f

/* Difficulty selection overlay 2x2 card rects in 1920x1080 virtual HUD coordinates */
#define HUD_DIFF_CARD_W   480.0f
#define HUD_DIFF_CARD_H   156.0f

static inline float hud_diff_card_x(int tier) {
    return ((tier & 1) == 0) ? 456.0f : 984.0f;
}

static inline float hud_diff_card_y(int tier) {
    return (tier < 2) ? 382.0f : 570.0f;
}

/* Top-left HUD clickable difficulty badge rect */
#define HUD_BADGE_DIFF_X  416.0f
#define HUD_BADGE_DIFF_Y  52.0f
#define HUD_BADGE_DIFF_W  108.0f
#define HUD_BADGE_DIFF_H  38.0f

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
bool engine_input_was_difficulty_menu_pressed(void);
int  engine_input_get_pressed_difficulty_key(void);
bool engine_input_was_toggle_record_pressed(void);
bool engine_input_was_restart_pressed(void);
bool engine_input_was_quit_pressed(void);

static inline bool engine_input_point_in_rect(float px, float py, float x, float y, float w, float h) {
    return (px >= x && px <= (x + w) && py >= y && py <= (y + h));
}

#endif /* ENGINE_INPUT_H */
