/*
 * 赤霞關・破城之戰 — 繁體中文戰場 HUD 與程式化音效模組 (src/ui_audio.c)
 *
 * 負責範圍：
 * 1. 程式化數學合成 5 種戰場 PCM 音效（無外部 .wav / .mp3 依賴）
 * 2. WinMM waveOut 多聲道即時混音播放系統（不卡頓、支援同時發聲）
 * 3. Windows GDI 預繪繁體中文與數字 OpenGL 貼圖（無外部 .ttf 依賴）
 * 4. 黑、紅、金古代戰爭風格 HUD 與右側金色連擊跳動動畫
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <mmsystem.h>
#include <GL/gl.h>

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ui_audio.h"

/* =========================================================================
 * 共用數學與音訊常數定義
 * ========================================================================= */

#define UI_AUDIO_PI 3.14159265358979323846f
#define UI_AUDIO_TWO_PI 6.28318530717958647692f

#define SFX_COUNT 5
#define AUDIO_SAMPLE_RATE 44100

/* 各音效長度（取樣點數，單聲道 16-bit PCM） */
#define SFX_LEN_WAR_DRUM   37485  /* 0.85 秒：低沉戰鼓 */
#define SFX_LEN_SLASH      14112  /* 0.32 秒：方天畫戟破風揮舞 */
#define SFX_LEN_HIT        11466  /* 0.26 秒：重擊命中 */
#define SFX_LEN_EXPLOSION  59535  /* 1.35 秒：炎爆大爆炸 */
#define SFX_LEN_BODY_FALL  16758  /* 0.38 秒：士兵倒地 */

typedef struct {
    const int16_t *samples;
    uint32_t length;
    float default_gain;
} SfxBuffer;

/* 靜態預先配置 PCM 緩衝區，避免主迴圈 malloc/free 或磁碟 I/O */
static int16_t g_pcm_war_drum[SFX_LEN_WAR_DRUM];
static int16_t g_pcm_slash[SFX_LEN_SLASH];
static int16_t g_pcm_hit[SFX_LEN_HIT];
static int16_t g_pcm_explosion[SFX_LEN_EXPLOSION];
static int16_t g_pcm_body_fall[SFX_LEN_BODY_FALL];

static SfxBuffer g_sfx_bank[SFX_COUNT];
static bool g_sfx_synthesized = false;

/* =========================================================================
 * 數學與 DSP 輔助函式
 * ========================================================================= */

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float soft_clip(float x) {
    /* 柔和飽和限幅，讓戰鼓與炎爆更有衝擊力且不破音 */
    float ax = fabsf(x);
    return x / (1.0f + 0.55f * ax + 0.15f * ax * ax);
}

static int16_t float_to_pcm16(float sample) {
    float s = clampf(sample, -1.0f, 1.0f);
    return (int16_t)(s * 32767.0f);
}

/* 可重現的 Xorshift32 雜訊產生器，回傳 [-1.0, 1.0] */
static float rng_next_signed(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return ((float)(x & 0x00FFFFFFu) / 8388607.5f) - 1.0f;
}

/* 一階低通濾波係數 */
static float lp_alpha(float cutoff_hz) {
    float rc = 1.0f / (UI_AUDIO_TWO_PI * cutoff_hz);
    float dt = 1.0f / (float)AUDIO_SAMPLE_RATE;
    return dt / (rc + dt);
}

/* =========================================================================
 * 5 種戰場音效程式化數學合成
 * ========================================================================= */

static void synth_war_drum(int16_t *out, uint32_t count) {
    uint32_t rng = 0x19283746u;
    float phase_main = 0.0f;
    float phase_sub = 0.0f;
    float phase_rim = 0.0f;
    float lp_noise = 0.0f;
    const float inv_sr = 1.0f / (float)AUDIO_SAMPLE_RATE;

    for (uint32_t i = 0; i < count; ++i) {
        float t = (float)i * inv_sr;
        float progress = (float)i / (float)count;

        /* 鼓皮受擊後音高由 142 Hz 快速下墜至 46 Hz */
        float freq = 46.0f + 96.0f * expf(-t * 22.0f);
        phase_main += UI_AUDIO_TWO_PI * freq * inv_sr;
        phase_sub += UI_AUDIO_TWO_PI * (freq * 0.52f) * inv_sr;
        phase_rim += UI_AUDIO_TWO_PI * (freq * 2.38f) * inv_sr;

        /* 鼓槌敲擊鼓皮瞬間的皮革悶響 */
        float raw_n = rng_next_signed(&rng);
        lp_noise += lp_alpha(620.0f) * (raw_n - lp_noise);
        float strike_env = expf(-t * 68.0f);

        /* 鼓身低頻共鳴包絡 */
        float attack = clampf(t / 0.0045f, 0.0f, 1.0f);
        float body_env = attack * expf(-t * 4.4f);
        float sub_env = attack * expf(-t * 3.1f);
        float rim_env = attack * expf(-t * 19.0f);
        float tail_fade = (progress > 0.88f) ? (1.0f - (progress - 0.88f) / 0.12f) : 1.0f;

        float sig = 0.72f * sinf(phase_main) * body_env
                  + 0.42f * sinf(phase_sub) * sub_env
                  + 0.18f * sinf(phase_rim) * rim_env
                  + 0.55f * lp_noise * strike_env;

        out[i] = float_to_pcm16(soft_clip(sig * 1.45f) * tail_fade);
    }
}

static void synth_slash(int16_t *out, uint32_t count) {
    uint32_t rng = 0x5A1A5401u;
    float lp1 = 0.0f;
    float lp2 = 0.0f;
    float hp_prev_in = 0.0f;
    float hp_prev_out = 0.0f;
    float phase_blade1 = 0.0f;
    float phase_blade2 = 0.0f;
    const float inv_sr = 1.0f / (float)AUDIO_SAMPLE_RATE;

    for (uint32_t i = 0; i < count; ++i) {
        float t = (float)i * inv_sr;
        float u = (float)i / (float)count;

        /* 破風呼嘯：先急升後拖尾的風壓包絡 */
        float env_attack = powf(clampf(u / 0.24f, 0.0f, 1.0f), 1.4f);
        float env_decay = expf(-fmaxf(0.0f, u - 0.20f) * 4.6f);
        float whoosh_env = env_attack * env_decay;

        /* 動態掃頻帶通濾波：由高頻破空掃至低沉風聲 */
        float cutoff = 520.0f + 2900.0f * expf(-u * 3.8f);
        float n = rng_next_signed(&rng);
        float a = lp_alpha(cutoff);
        lp1 += a * (n - lp1);
        lp2 += a * (lp1 - lp2);

        /* 簡易高通去除過低直流隆隆聲 */
        float hp = 0.94f * (hp_prev_out + lp2 - hp_prev_in);
        hp_prev_in = lp2;
        hp_prev_out = hp;

        /* 方天畫戟鋒刃震鳴泛音 */
        float blade_freq = 1280.0f - 540.0f * u;
        phase_blade1 += UI_AUDIO_TWO_PI * blade_freq * inv_sr;
        phase_blade2 += UI_AUDIO_TWO_PI * (blade_freq * 2.17f) * inv_sr;
        float metallic_env = expf(-t * 16.0f) * clampf(t / 0.015f, 0.0f, 1.0f);
        float metallic = (0.65f * sinf(phase_blade1) + 0.35f * sinf(phase_blade2)) * metallic_env;

        float tail_fade = (u > 0.85f) ? (1.0f - (u - 0.85f) / 0.15f) : 1.0f;
        float sig = (hp * 2.35f * whoosh_env) + (metallic * 0.22f);
        out[i] = float_to_pcm16(soft_clip(sig * 1.25f) * tail_fade);
    }
}

static void synth_hit(int16_t *out, uint32_t count) {
    uint32_t rng = 0x77119933u;
    float phase_thump = 0.0f;
    float phase_clang1 = 0.0f;
    float phase_clang2 = 0.0f;
    float lp_crunch = 0.0f;
    const float inv_sr = 1.0f / (float)AUDIO_SAMPLE_RATE;

    for (uint32_t i = 0; i < count; ++i) {
        float t = (float)i * inv_sr;
        float u = (float)i / (float)count;

        /* 重擊低頻拳骨／鎧甲鈍響 */
        float thump_freq = 54.0f + 190.0f * expf(-t * 42.0f);
        phase_thump += UI_AUDIO_TWO_PI * thump_freq * inv_sr;
        float thump_env = expf(-t * 15.5f);

        /* 瞬間撕裂與鎧甲碎裂噪訊 */
        float n = rng_next_signed(&rng);
        lp_crunch += lp_alpha(2400.0f * expf(-t * 10.0f) + 320.0f) * (n - lp_crunch);
        float crunch_env = expf(-t * 36.0f);

        /* 兵刃交擊金屬清脆泛音 */
        phase_clang1 += UI_AUDIO_TWO_PI * 920.0f * inv_sr;
        phase_clang2 += UI_AUDIO_TWO_PI * 2140.0f * inv_sr;
        float clang_env = expf(-t * 24.0f);
        float clang = (0.6f * sinf(phase_clang1) + 0.4f * sinf(phase_clang2)) * clang_env;

        float tail_fade = (u > 0.86f) ? (1.0f - (u - 0.86f) / 0.14f) : 1.0f;
        float sig = 0.82f * sinf(phase_thump) * thump_env
                  + 0.95f * lp_crunch * crunch_env
                  + 0.28f * clang;
        out[i] = float_to_pcm16(soft_clip(sig * 1.6f) * tail_fade);
    }
}

static void synth_explosion(int16_t *out, uint32_t count) {
    uint32_t rng = 0xE1910510u;
    float phase_sub = 0.0f;
    float lp_rumble1 = 0.0f;
    float lp_rumble2 = 0.0f;
    float lp_fire = 0.0f;
    const float inv_sr = 1.0f / (float)AUDIO_SAMPLE_RATE;

    for (uint32_t i = 0; i < count; ++i) {
        float t = (float)i * inv_sr;
        float u = (float)i / (float)count;

        /* 炎爆起爆瞬間衝擊波與地鳴低頻 */
        float sub_freq = 25.0f + 85.0f * expf(-t * 11.0f);
        phase_sub += UI_AUDIO_TWO_PI * sub_freq * inv_sr;
        float sub_env = clampf(t / 0.006f, 0.0f, 1.0f) * expf(-t * 2.8f);

        /* 雙階低通滾雷轟鳴 */
        float n1 = rng_next_signed(&rng);
        float cutoff_rumble = 140.0f + 980.0f * expf(-t * 4.5f);
        float a_rumble = lp_alpha(cutoff_rumble);
        lp_rumble1 += a_rumble * (n1 - lp_rumble1);
        lp_rumble2 += a_rumble * (lp_rumble1 - lp_rumble2);
        float rumble_env = clampf(t / 0.010f, 0.0f, 1.0f) * expf(-t * 2.15f);

        /* 烈焰爆裂與火星劈啪聲 */
        float n2 = rng_next_signed(&rng);
        lp_fire += lp_alpha(1800.0f * expf(-t * 1.8f) + 260.0f) * (n2 - lp_fire);
        float crackle = (fabsf(n2) > 0.965f) ? (n2 * 0.75f) : 0.0f;
        float fire_env = expf(-t * 3.4f) * (0.75f + 0.25f * sinf(UI_AUDIO_TWO_PI * 7.5f * t));

        /* 初期氣浪銳利爆點 */
        float crack_env = expf(-t * 52.0f);
        float tail_fade = (u > 0.85f) ? (1.0f - (u - 0.85f) / 0.15f) : 1.0f;

        float sig = 0.88f * sinf(phase_sub) * sub_env
                  + 1.55f * lp_rumble2 * rumble_env
                  + 0.42f * (lp_fire + crackle) * fire_env
                  + 0.65f * n1 * crack_env;

        out[i] = float_to_pcm16(soft_clip(sig * 1.45f) * tail_fade);
    }
}

static void synth_body_fall(int16_t *out, uint32_t count) {
    uint32_t rng = 0xB0D7FA11u;
    float phase_thud1 = 0.0f;
    float phase_thud2 = 0.0f;
    float phase_armor = 0.0f;
    float lp_dirt = 0.0f;
    const float inv_sr = 1.0f / (float)AUDIO_SAMPLE_RATE;

    for (uint32_t i = 0; i < count; ++i) {
        float t = (float)i * inv_sr;
        float u = (float)i / (float)count;

        /* 第一次軀幹重摔落地悶響 */
        float freq1 = 38.0f + 78.0f * expf(-t * 34.0f);
        phase_thud1 += UI_AUDIO_TWO_PI * freq1 * inv_sr;
        float env1 = clampf(t / 0.004f, 0.0f, 1.0f) * expf(-t * 18.0f);

        /* 約 0.11 秒後的二次彈地與甲冑摩擦 */
        float t2 = t - 0.11f;
        float thud2 = 0.0f;
        float armor = 0.0f;
        if (t2 > 0.0f) {
            float freq2 = 42.0f + 56.0f * expf(-t2 * 38.0f);
            phase_thud2 += UI_AUDIO_TWO_PI * freq2 * inv_sr;
            thud2 = sinf(phase_thud2) * clampf(t2 / 0.005f, 0.0f, 1.0f) * expf(-t2 * 22.0f);

            phase_armor += UI_AUDIO_TWO_PI * 760.0f * inv_sr;
            armor = sinf(phase_armor) * sinf(phase_armor * 1.93f) * expf(-t2 * 28.0f);
        }

        /* 地面塵土碎石摩擦聲 */
        float n = rng_next_signed(&rng);
        lp_dirt += lp_alpha(950.0f) * (n - lp_dirt);
        float dirt_env = expf(-t * 14.0f) * 0.5f + ((t2 > 0.0f) ? expf(-t2 * 20.0f) * 0.35f : 0.0f);

        float tail_fade = (u > 0.85f) ? (1.0f - (u - 0.85f) / 0.15f) : 1.0f;
        float sig = 0.78f * sinf(phase_thud1) * env1
                  + 0.44f * thud2
                  + 0.52f * lp_dirt * dirt_env
                  + 0.18f * armor;

        out[i] = float_to_pcm16(soft_clip(sig * 1.45f) * tail_fade);
    }
}

static void init_sfx_bank(void) {
    if (g_sfx_synthesized) {
        return;
    }

    synth_war_drum(g_pcm_war_drum, SFX_LEN_WAR_DRUM);
    synth_slash(g_pcm_slash, SFX_LEN_SLASH);
    synth_hit(g_pcm_hit, SFX_LEN_HIT);
    synth_explosion(g_pcm_explosion, SFX_LEN_EXPLOSION);
    synth_body_fall(g_pcm_body_fall, SFX_LEN_BODY_FALL);

    g_sfx_bank[SFX_WAR_DRUM].samples = g_pcm_war_drum;
    g_sfx_bank[SFX_WAR_DRUM].length = SFX_LEN_WAR_DRUM;
    g_sfx_bank[SFX_WAR_DRUM].default_gain = 0.90f;

    g_sfx_bank[SFX_SLASH].samples = g_pcm_slash;
    g_sfx_bank[SFX_SLASH].length = SFX_LEN_SLASH;
    g_sfx_bank[SFX_SLASH].default_gain = 0.75f;

    g_sfx_bank[SFX_HIT].samples = g_pcm_hit;
    g_sfx_bank[SFX_HIT].length = SFX_LEN_HIT;
    g_sfx_bank[SFX_HIT].default_gain = 0.85f;

    g_sfx_bank[SFX_EXPLOSION].samples = g_pcm_explosion;
    g_sfx_bank[SFX_EXPLOSION].length = SFX_LEN_EXPLOSION;
    g_sfx_bank[SFX_EXPLOSION].default_gain = 0.95f;

    g_sfx_bank[SFX_BODY_FALL].samples = g_pcm_body_fall;
    g_sfx_bank[SFX_BODY_FALL].length = SFX_LEN_BODY_FALL;
    g_sfx_bank[SFX_BODY_FALL].default_gain = 0.72f;

    g_sfx_synthesized = true;
}

/* =========================================================================
 * 公開介面（後續提交將接續實作混音播放、GDI 貼圖與 HUD 渲染）
 * ========================================================================= */

void ui_audio_init(void) {
    init_sfx_bank();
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
}

void ui_audio_shutdown(void) {
}
