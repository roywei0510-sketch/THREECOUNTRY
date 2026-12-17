#include "engine_input.h"
#include <math.h>
#include <string.h>

typedef struct {
    bool keys[256];
    bool bomb_pressed;
    bool prev_keys[256];
    bool lmb;
    bool prev_lmb;
    bool lmb_clicked_event;
    bool rmb;
    bool prev_rmb;
    bool async_r;
    bool prev_async_r;
    bool async_diff[4];
    bool prev_async_diff[4];
    int last_mouse_x;
    int last_mouse_y;
    bool has_mouse_pos;
    float mouse_dx;
    float hud_mouse_x;
    float hud_mouse_y;
} InputState;

static InputState s_in;

void engine_input_init(void) {
    memset(&s_in, 0, sizeof(s_in));
}

void engine_input_begin_frame(void) {
    memcpy(s_in.prev_keys, s_in.keys, sizeof(s_in.keys));
    s_in.prev_lmb = s_in.lmb;
    s_in.lmb_clicked_event = false;
    s_in.bomb_pressed = false;
    s_in.prev_rmb = s_in.rmb;
    s_in.prev_async_r = s_in.async_r;
    memcpy(s_in.prev_async_diff, s_in.async_diff, sizeof(s_in.async_diff));
    s_in.mouse_dx = 0.0f;
}

void engine_input_poll_async(HWND hwnd, int win_w, int win_h) {
    bool focused = (hwnd != NULL && GetForegroundWindow() == hwnd);
    /* Physical key polling bypasses Chinese IME VK_PROCESSKEY swallowing 'R' & '1'-'4' */
    s_in.async_r = focused && ((GetAsyncKeyState('R') & 0x8000) != 0);
    for (int i = 0; i < 4; ++i) {
        s_in.async_diff[i] = focused &&
            (((GetAsyncKeyState('1' + i) & 0x8000) != 0) ||
             ((GetAsyncKeyState(VK_NUMPAD1 + i) & 0x8000) != 0));
    }

    if (hwnd != NULL && win_w > 0 && win_h > 0) {
        POINT pt;
        if (GetCursorPos(&pt) && ScreenToClient(hwnd, &pt)) {
            s_in.hud_mouse_x = (float)pt.x * (1920.0f / (float)win_w);
            s_in.hud_mouse_y = (float)pt.y * (1080.0f / (float)win_h);
        }
    }
}

bool engine_input_handle_wndproc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam, LRESULT *out_res) {
    (void)hwnd;
    switch (msg) {
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (wparam == VK_F1 && !(lparam & (1L << 30))) s_in.bomb_pressed = true;
            if (wparam < 256) s_in.keys[wparam] = true;
            *out_res = 0;
            return true;
        case WM_KEYUP:
        case WM_SYSKEYUP:
            if (wparam < 256) s_in.keys[wparam] = false;
            *out_res = 0;
            return true;
        case WM_LBUTTONDOWN:
            s_in.lmb = true;
            s_in.lmb_clicked_event = true;
            *out_res = 0;
            return true;
        case WM_LBUTTONUP:
            s_in.lmb = false;
            *out_res = 0;
            return true;
        case WM_RBUTTONDOWN:
            s_in.rmb = true;
            *out_res = 0;
            return true;
        case WM_RBUTTONUP:
            s_in.rmb = false;
            *out_res = 0;
            return true;
        case WM_MOUSEMOVE: {
            int mx = (int)(short)LOWORD(lparam);
            int my = (int)(short)HIWORD(lparam);
            if (s_in.has_mouse_pos) {
                s_in.mouse_dx += (float)(mx - s_in.last_mouse_x);
            }
            s_in.last_mouse_x = mx;
            s_in.last_mouse_y = my;
            s_in.has_mouse_pos = true;
            *out_res = 0;
            return true;
        }
        case WM_KILLFOCUS:
            memset(s_in.keys, 0, sizeof(s_in.keys));
            s_in.lmb = false;
            s_in.rmb = false;
            s_in.async_r = false;
            memset(s_in.async_diff, 0, sizeof(s_in.async_diff));
            s_in.has_mouse_pos = false;
            *out_res = 0;
            return true;
        default:
            return false;
    }
}

float engine_input_get_move_x(void) {
    float x = 0.0f;
    if (s_in.keys['D']) x += 1.0f;
    if (s_in.keys['A']) x -= 1.0f;
    float z = 0.0f;
    if (s_in.keys['S']) z += 1.0f;
    if (s_in.keys['W']) z -= 1.0f;
    float len = sqrtf(x * x + z * z);
    return len > 1.0f ? (x / len) : x;
}

float engine_input_get_move_z(void) {
    float x = 0.0f;
    if (s_in.keys['D']) x += 1.0f;
    if (s_in.keys['A']) x -= 1.0f;
    float z = 0.0f;
    if (s_in.keys['S']) z += 1.0f;
    if (s_in.keys['W']) z -= 1.0f;
    float len = sqrtf(x * x + z * z);
    return len > 1.0f ? (z / len) : z;
}

float engine_input_get_mouse_dx(void) {
    return s_in.mouse_dx;
}

float engine_input_get_hud_mouse_x(void) {
    return s_in.hud_mouse_x;
}

float engine_input_get_hud_mouse_y(void) {
    return s_in.hud_mouse_y;
}

bool engine_input_is_lmb_down(void) {
    return s_in.lmb;
}

bool engine_input_was_lmb_pressed(void) {
    return s_in.lmb_clicked_event || (s_in.lmb && !s_in.prev_lmb);
}

bool engine_input_is_rmb_down(void) {
    return s_in.rmb;
}

bool engine_input_was_rmb_pressed(void) {
    return s_in.rmb && !s_in.prev_rmb;
}

bool engine_input_was_dodge_pressed(void) {
    return (s_in.keys[VK_SPACE] && !s_in.prev_keys[VK_SPACE]) ||
           (s_in.keys[VK_SHIFT] && !s_in.prev_keys[VK_SHIFT]);
}

bool engine_input_was_toggle_mode_pressed(void) {
    return s_in.keys[VK_F2] && !s_in.prev_keys[VK_F2];
}

bool engine_input_was_difficulty_menu_pressed(void) {
    return s_in.keys[VK_F3] && !s_in.prev_keys[VK_F3];
}

int engine_input_get_pressed_difficulty_key(void) {
    for (int i = 0; i < 4; ++i) {
        if ((s_in.keys['1' + i] && !s_in.prev_keys['1' + i]) ||
            (s_in.keys[VK_NUMPAD1 + i] && !s_in.prev_keys[VK_NUMPAD1 + i]) ||
            (s_in.async_diff[i] && !s_in.prev_async_diff[i])) {
            return i;
        }
    }
    return -1;
}

bool bomb_key_pressed(void) {
    return s_in.bomb_pressed;
}

bool engine_input_was_toggle_record_pressed(void) {
    return s_in.keys[VK_F9] && !s_in.prev_keys[VK_F9];
}

bool engine_input_was_restart_pressed(void) {
    return (s_in.keys['R'] && !s_in.prev_keys['R']) ||
           (s_in.async_r && !s_in.prev_async_r);
}

bool engine_input_was_quit_pressed(void) {
    return s_in.keys[VK_ESCAPE] && !s_in.prev_keys[VK_ESCAPE];
}
