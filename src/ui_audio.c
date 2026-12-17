/*
 * 虎牢關・無雙呂布 — 繁體中文戰場 HUD 與程式化音效模組 (src/ui_audio.c)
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
#include <stdlib.h>
#include <string.h>

#include "ui_audio.h"
#include "engine_input.h"

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

#ifndef GL_CURRENT_PROGRAM
#define GL_CURRENT_PROGRAM 0x8B8D
#endif

typedef void (APIENTRY *PfnGlUseProgram)(GLuint program);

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
 * WinMM waveOut 多聲道即時混音播放系統（支援 16 聲道同時發聲、不卡頓）
 * ========================================================================= */

#define AUDIO_CHANNELS      2
#define AUDIO_BLOCK_FRAMES  512
#define AUDIO_NUM_BUFFERS   4
#define AUDIO_MAX_VOICES    16

typedef struct {
    bool active;
    SoundEffectId sfx;
    float pos;
    float pitch;
    float gain_l;
    float gain_r;
    uint32_t age;
} AudioVoice;

typedef struct {
    bool lock_ready;
    bool device_open;
    volatile LONG running;
    HWAVEOUT wave_out;
    HANDLE wake_event;
    HANDLE thread;
    CRITICAL_SECTION lock;
    WAVEHDR headers[AUDIO_NUM_BUFFERS];
    int16_t buffers[AUDIO_NUM_BUFFERS][AUDIO_BLOCK_FRAMES * AUDIO_CHANNELS];
    AudioVoice voices[AUDIO_MAX_VOICES];
    uint32_t voice_seq;
    uint32_t rng;
} AudioMixer;

static AudioMixer g_mixer;

/* =========================================================================
 * 中國古戰場原聲國樂物理建模配樂系統（激戰曲／破關凱歌／敗北悲歌 三首獨立樂章）
 *
 * 聲學建模設計（徹底去除電子鋸齒波、808 電子鼓與機械琶音感）：
 * 1. 牛皮大建鼓／堂鼓：圓形鼓膜貝索非諧波模態（1.0 : 1.59 : 2.14 : 2.30）＋木桶共鳴＋雙槌擊（Flam）
 * 2. 堂鼓鼓幫（木擊）與蘇州大銅鑼／青銅編鐘：三模態硬木共鳴＋開鑼延遲金屬氣浪湧現（Gong Bloom）
 * 3. 六複音古箏／琵琶／古琴（6-Voice Polyphonic Karplus-Strong 波導＋桐木共鳴箱雙峰濾波＋五聲刮奏／掃弦排程）
 * 4. 紫檀蟒皮二胡與竹笛（Helmholtz 擦弦波＋二胡三峰木腔鼻音共鳴＋竹笛吐音氣流與笛膜泛音＋傳統滑音與壓揉）
 * 5. 低音擦弦大提琴群與古銅角（純低次諧波＋二階狀態變數共鳴濾波呼吸起伏，無高頻電子毛刺）
 * ========================================================================= */

#define BGM_STEP_BATTLE    6240u   /* 106 BPM 沉穩史詩戰場行進律動 */
#define BGM_STEP_VICTORY   6890u   /* 96 BPM  莊嚴輝煌破城凱歌 */
#define BGM_STEP_DEFEAT    11405u  /* 58 BPM  淒涼蒼茫英雄末路悲歌 */

#define BGM_LEN_BATTLE     128u
#define BGM_LEN_ENDING     64u

#define BGM_NUM_STRINGS    6
#define BGM_KS_BUF_SIZE    2048u
#define BGM_MAX_PLUCK_Q    12

#define BGM_COMB_0_LEN     1483u
#define BGM_COMB_1_LEN     1787u
#define BGM_COMB_2_LEN     1997u
#define BGM_COMB_3_LEN     2213u
#define BGM_AP_0_LEN       263u
#define BGM_AP_1_LEN       97u

/* 二階 Chamberlin 狀態變數共鳴濾波器（用於樂器木腔、鼓桶、號角共鳴） */
typedef struct {
    float lp;
    float bp;
} BgmSvf;

typedef struct {
    float buf[BGM_KS_BUF_SIZE];
    uint32_t write_idx;
    float delay_samples;
    float prev_out;
    float damping;
    float tone_blend;
    float gain_l;
    float gain_r;
    bool active;
} KarplusString;

typedef struct {
    bool active;
    uint32_t delay_samples;
    float freq_hz;
    float brightness;
    float damping;
    float tone_blend;
    float gain;
    float pan;
} QueuedPluck;

typedef struct {
    bool initialized;
    uint32_t rng;
    int active_mode;          /* 0: 虎牢激戰, 1: 破城凱歌, -1: 英雄悲歌 */
    uint32_t step_index;
    uint32_t step_sample;

    /* 主執行緒 ui_audio_update 傳入的即時戰況 */
    volatile float target_intensity;
    volatile int battle_outcome;
    volatile LONG restart_requested;

    float intensity;
    float duck_gain;
    float master_fade_in;

    /* 1. 牛皮大建鼓（含雙槌擊排程）與木製鼓幫 */
    bool drum_active;
    float drum_time;
    float drum_f0;
    float drum_gain;
    float drum_pan;
    float drum_p0, drum_p1, drum_p2, drum_p3;
    BgmSvf drum_shell_svf;
    BgmSvf drum_slap_svf;

    bool flam_pending;
    uint32_t flam_delay;
    float flam_gain;
    float flam_pan;

    bool rim_active;
    float rim_time;
    float rim_gain;
    BgmSvf rim_svf1;
    BgmSvf rim_svf2;

    /* 2. 蘇州大銅鑼（Tam-Tam）與青銅編鐘 */
    bool gong_active;
    float gong_time;
    float gong_gain;
    float gong_p0, gong_p1, gong_p2, gong_p3;
    BgmSvf gong_wash_svf;

    bool bell_active;
    float bell_time;
    float bell_freq;
    float bell_gain;
    float bell_p1, bell_p2, bell_p3, bell_p4;

    /* 3. 低音大提琴群與古銅角和聲底盤 */
    float bass_freq_cur;
    float bass_freq_target;
    float bass_env;
    float bass_swell;
    float bass_p_sub;
    float bass_p_root1;
    float bass_p_root2;
    float bass_p_fifth;
    float bass_drift_phase;
    BgmSvf bass_body_svf;

    /* 4. 六複音古箏／琵琶／古琴波導群＋桐木共鳴箱＋刮奏排程佇列 */
    KarplusString strings[BGM_NUM_STRINGS];
    int next_string_idx;
    QueuedPluck pluck_q[BGM_MAX_PLUCK_Q];
    BgmSvf zither_box_low;
    BgmSvf zither_box_mid;

    /* 5. 紫檀蟒皮二胡與竹笛主奏 */
    float lead_freq_cur;
    float lead_freq_target;
    float lead_glide_rate;
    float lead_env;
    float lead_target_env;
    float lead_note_age;
    float lead_dizi_mix;      /* 0.0 = 純獨奏悲愴二胡, 0.5 = 二胡竹笛齊奏, 0.85 = 清亮竹笛領奏 */
    float lead_phase;
    float lead_dizi_phase;
    float lead_vib_phase;
    BgmSvf erhu_f1;           /* 610 Hz  二胡琴筒木腔 */
    BgmSvf erhu_f2;           /* 1260 Hz 二胡標誌性鼻音共鳴峰 */
    BgmSvf erhu_f3;           /* 2550 Hz 蟒皮高頻光澤 */
    BgmSvf dizi_chiff_svf;    /* 1950 Hz 竹笛吹口氣音 */
    BgmSvf dizi_dimo_svf;     /* 2950 Hz 竹笛笛膜共鳴 */

    /* 6. 虎牢關朔風環境音 */
    float wind_phase;
    BgmSvf wind_svf;

    /* 7. 立體聲峽谷大堂殘響 */
    float comb0[BGM_COMB_0_LEN];
    float comb1[BGM_COMB_1_LEN];
    float comb2[BGM_COMB_2_LEN];
    float comb3[BGM_COMB_3_LEN];
    uint32_t c_idx0, c_idx1, c_idx2, c_idx3;
    float c_store0, c_store1, c_store2, c_store3;

    float ap0_l[BGM_AP_0_LEN];
    float ap0_r[BGM_AP_0_LEN];
    float ap1_l[BGM_AP_1_LEN];
    float ap1_r[BGM_AP_1_LEN];
    uint32_t ap_idx0, ap_idx1;
} BgmSynth;

static BgmSynth g_bgm;

static float bgm_midi_to_hz(int midi_note) {
    return 440.0f * powf(2.0f, ((float)midi_note - 69.0f) * (1.0f / 12.0f));
}

static void bgm_svf_step(BgmSvf *s, float in, float f_coeff, float q_damp,
                         float *out_lp, float *out_bp) {
    float hp = in - s->lp - q_damp * s->bp;
    s->bp += f_coeff * hp;
    s->lp += f_coeff * s->bp;
    /* 防止極端數值發散 */
    s->bp = clampf(s->bp, -4.0f, 4.0f);
    s->lp = clampf(s->lp, -4.0f, 4.0f);
    if (out_lp) *out_lp = s->lp;
    if (out_bp) *out_bp = s->bp;
}

/* =========================================================================
 * 三首獨立古風樂章樂譜定義
 *   > 0 : 觸發新音符（MIDI 音高）
 *   -1  : 延音連弓／連氣（Sustain）
 *    0  : 換氣休止
 * ========================================================================= */

/* 【一、激戰曲：虎牢烽火・萬軍破陣】（16 小節 128 步，D 羽／商古戰場調式） */
static const int8_t k_battle_bass[16] = {
    38, 38, 36, 38,   34, 36, 38, 38,
    34, 36, 38, 31,   34, 36, 33, 38
};

static const int8_t k_battle_lead[128] = {
    /* Bar 1-2: 戰鼓大鑼起勢（留白讓大建鼓雙槌擊與古箏刮奏震撼開場，第 2 小節二胡蒼勁破空切入） */
     0,  0,  0,  0,  0,  0, 62, -1,   69, -1, -1, -1, -1, 72, 69, -1,
    /* Bar 3-4: G4 -> A4 -> C5 --- D5 -> C5 -> A4 --- */
    67, -1, 69, -1, 72, -1, -1, 74,   72, -1, 69, -1, 67, 65, 62,  0,
    /* Bar 5-6: 英雄主題昂揚（二胡＋竹笛齊奏）D5 --- F5 - E5 - D5 | Bb: D5 -> F5 -> G5 -> A5 */
    74, -1, -1, -1, 77, 76, 74, 72,   74, -1, 77, -1, 79, -1, 81, -1,
    /* Bar 7-8: C: G5 -> F5 -> E5 -> C5 | Dm: D5 --- A4 --- */
    79, -1, 77, 76, 74, -1, 72, -1,   74, -1, -1, -1, 69, -1, -1,  0,
    /* Bar 9-10: 一騎當千高潮 Bb: A5 --- G5 - F5 | C: G5 --- E5 - C5 */
    81, -1, -1, 79, 77, -1, 74, -1,   79, -1, -1, 76, 74, -1, 72, -1,
    /* Bar 11-12: Dm: D5 - F5 - A5 --- | Gm: G5 - F5 - E5 - D5 */
    74, -1, 77, -1, 81, -1, -1, 79,   77, -1, 76, -1, 74, -1, 69,  0,
    /* Bar 13-14: Bb: F5 --- D5 - F5 | C: G5 --- A5 - G5 */
    77, -1, -1, 74, 77, -1, 74, -1,   79, -1, -1, 81, 79, -1, 76, -1,
    /* Bar 15-16: A: E5 - F5 - E5 - C#5 | Dm: D5 ====== */
    76, -1, 77, 76, 74, -1, 73, -1,   74, -1, -1, -1, -1, -1,  0,  0
};

/* 【二、破關凱歌：轅門大捷・威震華夏】（8 小節 64 步，輝煌明亮 D 宮大調五聲：D E F# A B） */
static const int8_t k_victory_bass[8] = {
    38, 38, 43, 45,   47, 43, 45, 38
};

static const int8_t k_victory_lead[64] = {
    /* Bar 1-2: 編鐘金鑼齊鳴，竹笛清亮昂首 D5 --- E5 - F#5 | A5 --- F#5 - E5 */
    74, -1, -1, 76, 78, -1, -1, -1,   81, -1, -1, 78, 76, -1, 74, -1,
    /* Bar 3-4: G: B5(83) --- A5 - F#5 | A: E5 - F#5 - A5 --- */
    83, -1, -1, 81, 78, -1, 74, -1,   76, -1, 78, -1, 81, -1, -1,  0,
    /* Bar 5-6: Bm->G: F#5 - A5 - B5 --- | A5 - F#5 - E5 - D5 */
    78, -1, 81, -1, 83, -1, -1, 81,   78, -1, 76, -1, 74, -1, 71, -1,
    /* Bar 7-8: A->D: E5 - F#5 - A5 (輝煌頂點) | D5 ====== */
    76, -1, 78, -1, 81, -1, 78, -1,   74, -1, -1, -1, -1, -1, -1,  0
};

/* 【三、敗北悲歌：殘陽喋血・英雄末路】（8 小節 64 步，淒涼 D 羽悲調，獨奏二胡泣訴＋古琴散音） */
static const int8_t k_defeat_bass[8] = {
    38, 34, 36, 38,   31, 34, 33, 38
};

static const int8_t k_defeat_lead[64] = {
    /* Bar 1-2: 孤鑼殘鼓與二胡悲鳴於跪地動畫首拍即刻切入 A4 -> Bb4 -> A4 --- | F4 -> E4 -> D4 --- */
     0, 69, -1, -1, 70, 69, -1, -1,   65, -1, 64, -1, 62, -1, -1,  0,
    /* Bar 3-4: C->Dm: G4 --- F4 - E4 | F4 --- A4 --- */
    67, -1, -1, 65, 64, -1, 60, -1,   62, -1, 65, -1, 69, -1, -1,  0,
    /* Bar 5-6: Gm->Bb: D5(泣血高音) --- Bb4 - A4 | G4 --- F4 - D4 */
    74, -1, -1, 70, 69, -1, -1, 67,   65, -1, -1, 64, 62, -1, -1,  0,
    /* Bar 7-8: A->Dm: E4 --- F4 - E4 - C#4 | D4 ====== (長嘆消散於風聲) */
    64, -1, 65, 64, 62, -1, 61, -1,   62, -1, -1, -1, -1, -1,  0,  0
};

static void bgm_trigger_pluck_now(BgmSynth *b, float freq_hz, float brightness,
                                  float damping, float tone_blend, float gain, float pan) {
    if (freq_hz < 45.0f) freq_hz = 45.0f;
    float delay = (float)AUDIO_SAMPLE_RATE / freq_hz;
    if (delay >= (float)(BGM_KS_BUF_SIZE - 4u)) {
        delay = (float)(BGM_KS_BUF_SIZE - 4u);
    }
    if (delay < 10.0f) delay = 10.0f;

    KarplusString *ks = &b->strings[b->next_string_idx];
    b->next_string_idx = (b->next_string_idx + 1) % BGM_NUM_STRINGS;

    ks->delay_samples = delay;
    ks->damping = damping;
    ks->tone_blend = tone_blend;
    ks->gain_l = gain * (1.0f - fmaxf(0.0f, pan));
    ks->gain_r = gain * (1.0f + fminf(0.0f, pan));
    ks->prev_out = 0.0f;
    ks->write_idx = 0u;
    ks->active = true;

    /* 物理撥弦激發：融合絲竹撥片柔和瞬態與琴弦基頻弧度，避免電子白噪音刺耳感 */
    uint32_t len = (uint32_t)delay + 2u;
    float lp = 0.0f;
    float lp2 = 0.0f;
    for (uint32_t i = 0; i < len && i < BGM_KS_BUF_SIZE; ++i) {
        float u = (float)i / (float)len;
        /* 三角撥弦位移包絡（真實手指／義甲將琴弦拉開再釋放的物理波形） */
        float pluck_shape = (u < 0.22f) ? (u / 0.22f) : ((1.0f - u) / 0.78f);
        float n = rng_next_signed(&b->rng);
        lp += brightness * (n - lp);
        lp2 += brightness * (lp - lp2);
        ks->buf[i] = pluck_shape * 0.58f + lp2 * 0.52f * (1.0f - 0.5f * u);
    }
}

static void bgm_schedule_pluck(BgmSynth *b, uint32_t delay_samples, int midi_note,
                               float brightness, float damping, float tone_blend,
                               float gain, float pan) {
    float hz = bgm_midi_to_hz(midi_note);
    if (delay_samples == 0u) {
        bgm_trigger_pluck_now(b, hz, brightness, damping, tone_blend, gain, pan);
        return;
    }
    for (int i = 0; i < BGM_MAX_PLUCK_Q; ++i) {
        if (!b->pluck_q[i].active) {
            b->pluck_q[i].active = true;
            b->pluck_q[i].delay_samples = delay_samples;
            b->pluck_q[i].freq_hz = hz;
            b->pluck_q[i].brightness = brightness;
            b->pluck_q[i].damping = damping;
            b->pluck_q[i].tone_blend = tone_blend;
            b->pluck_q[i].gain = gain;
            b->pluck_q[i].pan = pan;
            return;
        }
    }
}

/* 古箏五聲刮奏（Glissando）：依序撥響 5 根五聲琴弦，呈現道地中國古箏流水拂弦韻味 */
static void bgm_schedule_guzheng_gliss(BgmSynth *b, int base_midi, bool major_pent,
                                       float gain, uint32_t spacing_samples) {
    static const int k_minor_pent[5] = {0, 3, 5, 7, 10};
    static const int k_major_pent[5] = {0, 2, 4, 7, 9};
    const int *scale = major_pent ? k_major_pent : k_minor_pent;
    for (int i = 0; i < 5; ++i) {
        float pan = 0.15f + 0.08f * (float)i;
        bgm_schedule_pluck(b, (uint32_t)i * spacing_samples,
                           base_midi + scale[i],
                           0.28f, 0.9968f, 0.42f,
                           gain * (0.82f + 0.05f * (float)i), pan);
    }
}

/* 琵琶武曲掃弦（3 弦快速齊掃，帶清脆木質共鳴） */
static void bgm_schedule_pipa_strum(BgmSynth *b, int root_midi, float gain) {
    const int offsets[3] = {0, 7, 12};
    for (int i = 0; i < 3; ++i) {
        bgm_schedule_pluck(b, (uint32_t)i * 680u, /* 間隔約 15ms 的真實手指掃弦 */
                           root_midi + offsets[i],
                           0.46f, 0.9942f, 0.34f,
                           gain * (0.90f + 0.06f * (float)i), -0.32f);
    }
}

static void bgm_strike_war_drum(BgmSynth *b, float gain, float pan, bool with_flam) {
    if (with_flam) {
        /* 雙槌擊：先敲一記輕裝飾槌，28ms 後主槌重擊 */
        b->drum_active = true;
        b->drum_time = 0.0f;
        b->drum_f0 = 51.0f;
        b->drum_gain = gain * 0.48f;
        b->drum_pan = -pan * 0.7f - 0.15f;

        b->flam_pending = true;
        b->flam_delay = 1260u;
        b->flam_gain = gain;
        b->flam_pan = pan + 0.12f;
    } else {
        b->drum_active = true;
        b->drum_time = 0.0f;
        b->drum_f0 = 47.0f + rng_next_signed(&b->rng) * 1.8f;
        b->drum_gain = gain;
        b->drum_pan = pan;
    }
}

static void bgm_switch_mode(BgmSynth *b, int new_mode) {
    b->active_mode = new_mode;
    b->master_fade_in = (new_mode != 0) ? 0.65f : 0.15f;
    b->flam_pending = false;
    b->rim_active = false;
    for (int i = 0; i < BGM_MAX_PLUCK_Q; ++i) {
        b->pluck_q[i].active = false;
    }
    b->lead_env = 0.0f;
    b->lead_target_env = 0.0f;

    uint32_t total = (new_mode == 0) ? BGM_LEN_BATTLE : BGM_LEN_ENDING;
    uint32_t step_len = (new_mode == 0) ? BGM_STEP_BATTLE :
                        ((new_mode > 0) ? BGM_STEP_VICTORY : BGM_STEP_DEFEAT);
    b->step_index = total - 1u;
    b->step_sample = step_len;
}

static void bgm_reset_state(BgmSynth *b) {
    float keep_intensity = b->target_intensity;
    int keep_outcome = b->battle_outcome;
    memset(b, 0, sizeof(*b));
    b->initialized = true;
    b->rng = 0x8F3D5B79u;
    b->target_intensity = (keep_intensity > 0.1f) ? keep_intensity : 0.55f;
    b->battle_outcome = keep_outcome;
    b->intensity = 0.55f;
    b->duck_gain = 1.0f;
    b->bass_freq_cur = bgm_midi_to_hz(38);
    b->bass_freq_target = b->bass_freq_cur;
    b->lead_freq_cur = bgm_midi_to_hz(69);
    b->lead_freq_target = b->lead_freq_cur;
    b->lead_glide_rate = 0.0014f;
    bgm_switch_mode(b, keep_outcome);
}

static void bgm_trigger_battle_step(BgmSynth *b, uint32_t step) {
    uint32_t bar = (step >> 3) & 15u; /* 每小節 8 步（沉穩戰場八分律動） */
    uint32_t sub = step & 7u;
    uint32_t section = bar >> 2;
    float inten = b->intensity;

    int bass_midi = (int)k_battle_bass[bar];
    b->bass_freq_target = bgm_midi_to_hz(bass_midi);
    if (sub == 0u) {
        b->bass_swell = 1.0f;
    } else if (sub == 4u) {
        b->bass_swell = 0.84f;
    }

    /* 1. 牛皮大建鼓戰陣節奏（大氣沉穩：重拍雙槌擊＋三國行軍副拍＋段落尾滾鼓） */
    if (sub == 0u) {
        bgm_strike_war_drum(b, 0.96f, 0.0f, (bar & 1u) == 0u);
    } else if (sub == 3u && section >= 1u) {
        bgm_strike_war_drum(b, 0.66f * (0.75f + 0.25f * inten), -0.25f, false);
    } else if (sub == 4u && (bar & 1u) == 1u) {
        bgm_strike_war_drum(b, 0.74f, 0.22f, false);
    } else if (sub == 6u) {
        bgm_strike_war_drum(b, 0.80f * (0.75f + 0.25f * inten), 0.18f, false);
    } else if (((bar & 3u) == 3u) && (sub == 5u || sub == 7u)) {
        bgm_strike_war_drum(b, 0.68f + 0.08f * (float)(sub - 4u), -0.28f, false);
    }

    /* 木製堂鼓鼓幫點綴（不密集連打，僅於切分處清脆敲擊鼓框） */
    if (section >= 1u && (sub == 2u || (inten > 0.60f && sub == 7u))) {
        b->rim_active = true;
        b->rim_time = 0.0f;
        b->rim_gain = (sub == 2u ? 0.42f : 0.30f) * (0.70f + 0.30f * inten);
    }

    /* 2. 蘇州大銅鑼（開篇與樂段高潮轟然開鑼）＋青銅編鐘 */
    if (sub == 0u && (bar == 0u || bar == 4u || bar == 8u || bar == 12u)) {
        b->gong_active = true;
        b->gong_time = 0.0f;
        b->gong_gain = (bar == 0u || bar == 8u) ? 0.88f : 0.65f;
    }
    if (sub == 0u && (bar == 8u || bar == 10u)) {
        b->bell_active = true;
        b->bell_time = 0.0f;
        b->bell_freq = bgm_midi_to_hz(bass_midi + 36);
        b->bell_gain = 0.42f;
    }

    /* 3. 古箏五聲刮奏與琵琶武曲掃弦（留有餘韻呼吸，絕不機械連打） */
    if (sub == 0u && (bar == 0u || bar == 4u || bar == 8u || bar == 12u)) {
        bgm_schedule_guzheng_gliss(b, bass_midi + 12, false, 0.38f, 1320u);
    } else if (sub == 4u && (bar & 1u) == 0u) {
        /* 古箏雙音散拂（根音＋純五度） */
        bgm_schedule_pluck(b, 0u, bass_midi + 12, 0.26f, 0.9968f, 0.44f, 0.32f, 0.24f);
        bgm_schedule_pluck(b, 950u, bass_midi + 19, 0.30f, 0.9965f, 0.42f, 0.34f, 0.32f);
    }

    if (section >= 1u && (sub == 0u || sub == 3u || sub == 6u)) {
        if (sub == 0u && (bar & 1u) == 1u) {
            bgm_schedule_pipa_strum(b, bass_midi + 12, 0.34f * (0.72f + 0.28f * inten));
        } else if (sub == 3u || sub == 6u) {
            int p_off = (sub == 3u) ? 19 : 24;
            bgm_schedule_pluck(b, 0u, bass_midi + p_off,
                               0.44f, 0.9945f, 0.35f,
                               0.30f * (0.70f + 0.30f * inten), -0.30f);
        }
    }

    /* 4. 二胡＋竹笛英雄主旋律 */
    int8_t note = k_battle_lead[step];
    b->lead_dizi_mix = (section >= 2u) ? 0.52f : ((section == 1u) ? 0.40f : 0.15f);
    b->lead_glide_rate = 0.0014f;
    if (note > 0) {
        float hz = bgm_midi_to_hz((int)note);
        if (b->lead_env < 0.06f) {
            /* 起弓帶微幅下倚音滑入，呈現真實二胡按弦神韻 */
            b->lead_freq_cur = hz * 0.975f;
        }
        b->lead_freq_target = hz;
        b->lead_target_env = (section == 2u) ? 0.95f : 0.84f;
        b->lead_note_age = 0.0f;
    } else if (note == 0) {
        b->lead_target_env = 0.0f;
    }
}

static void bgm_trigger_victory_step(BgmSynth *b, uint32_t step) {
    uint32_t bar = (step >> 3) & 7u;
    uint32_t sub = step & 7u;

    int bass_midi = (int)k_victory_bass[bar];
    b->bass_freq_target = bgm_midi_to_hz(bass_midi);
    if (sub == 0u || sub == 4u) {
        b->bass_swell = (sub == 0u) ? 0.96f : 0.78f;
    }

    /* 慶典凱旋鼓樂＋金鑼編鐘齊鳴 */
    if (sub == 0u) {
        bgm_strike_war_drum(b, 0.88f, 0.0f, (bar & 1u) == 0u);
        if ((bar & 1u) == 0u) {
            b->bell_active = true;
            b->bell_time = 0.0f;
            b->bell_freq = bgm_midi_to_hz(bass_midi + 36);
            b->bell_gain = 0.56f;
        }
        if (bar == 0u || bar == 4u) {
            b->gong_active = true;
            b->gong_time = 0.0f;
            b->gong_gain = 0.78f;
            /* 輝煌 D 宮大調五聲古箏流水刮奏 */
            bgm_schedule_guzheng_gliss(b, bass_midi + 12, true, 0.42f, 1250u);
        } else {
            bgm_schedule_pipa_strum(b, bass_midi + 12, 0.36f);
        }
    } else if (sub == 4u) {
        bgm_strike_war_drum(b, 0.62f, 0.20f, false);
        bgm_schedule_pluck(b, 0u, bass_midi + 19, 0.32f, 0.9968f, 0.42f, 0.35f, 0.25f);
        bgm_schedule_pluck(b, 1100u, bass_midi + 24, 0.34f, 0.9965f, 0.40f, 0.36f, -0.22f);
    } else if (sub == 6u && (bar == 3u || bar == 7u)) {
        bgm_strike_war_drum(b, 0.68f, -0.20f, false);
    }

    /* 清亮竹笛領奏＋二胡溫暖協奏破關凱歌 */
    int8_t note = k_victory_lead[step];
    b->lead_dizi_mix = 0.72f;
    b->lead_glide_rate = 0.0024f;
    if (note > 0) {
        float hz = bgm_midi_to_hz((int)note);
        if (b->lead_env < 0.06f) {
            b->lead_freq_cur = hz * 0.985f;
        }
        b->lead_freq_target = hz;
        b->lead_target_env = 0.92f;
        b->lead_note_age = 0.0f;
    } else if (note == 0) {
        b->lead_target_env = 0.0f;
    }
}

static void bgm_trigger_defeat_step(BgmSynth *b, uint32_t step) {
    uint32_t bar = (step >> 3) & 7u;
    uint32_t sub = step & 7u;

    int bass_midi = (int)k_defeat_bass[bar];
    b->bass_freq_target = bgm_midi_to_hz(bass_midi);
    if (sub == 0u) {
        b->bass_swell = 0.72f;
    }

    /* 孤寂殘鼓、低沉喪鑼與古琴深沉散音 */
    if (sub == 0u) {
        if ((bar & 1u) == 0u) {
            bgm_strike_war_drum(b, 0.58f, 0.0f, false);
        }
        if (bar == 0u || bar == 4u) {
            b->gong_active = true;
            b->gong_time = 0.0f;
            b->gong_gain = 0.52f;
        }
        /* 低沉古琴散音（D2/Bb1 等深厚絲弦共鳴） */
        bgm_schedule_pluck(b, 0u, bass_midi + 12, 0.16f, 0.9978f, 0.58f, 0.38f, -0.18f);
    } else if (sub == 4u) {
        bgm_schedule_pluck(b, 0u, bass_midi + 19, 0.18f, 0.9975f, 0.55f, 0.30f, 0.22f);
    }

    /* 純獨奏悲愴二胡（關閉竹笛，拉長滑音與揉弦哭腔） */
    int8_t note = k_defeat_lead[step];
    b->lead_dizi_mix = 0.0f;
    b->lead_glide_rate = 0.00075f; /* 約 75ms 深情悲嘆慢滑音 */
    if (note > 0) {
        float hz = bgm_midi_to_hz((int)note);
        if (b->lead_env < 0.06f) {
            b->lead_freq_cur = hz * 1.03f; /* 悲歌起音微幅上嘆滑落 */
        }
        b->lead_freq_target = hz;
        b->lead_target_env = 0.86f;
        b->lead_note_age = 0.0f;
    } else if (note == 0) {
        b->lead_target_env = 0.0f;
    }
}

static void render_bgm_block(BgmSynth *b, const float *sfx_l, const float *sfx_r,
                             float *out_l, float *out_r, uint32_t frames) {
    if (!b->initialized) {
        bgm_reset_state(b);
    }
    if (InterlockedCompareExchange(&b->restart_requested, 0, 1) == 1) {
        bgm_reset_state(b);
    }

    /* 偵測勝負狀態切換：破關立刻切換「破關凱歌」、陣亡立刻切換「敗北悲歌」 */
    int desired_mode = b->battle_outcome;
    if (desired_mode != b->active_mode) {
        bgm_switch_mode(b, desired_mode);
    }

    const float inv_sr = 1.0f / (float)AUDIO_SAMPLE_RATE;

    /* 砍殺與炎爆大音效出現時微幅側鏈閃避，讓打擊感與配樂層次分明 */
    float sfx_peak = 0.0f;
    for (uint32_t i = 0; i < frames; ++i) {
        float mag = fmaxf(fabsf(sfx_l[i]), fabsf(sfx_r[i]));
        if (mag > sfx_peak) sfx_peak = mag;
    }
    float min_duck = (b->active_mode != 0) ? 0.86f : 0.58f;
    float target_duck = (sfx_peak > 0.48f) ? clampf(1.08f - sfx_peak * 0.38f, min_duck, 1.0f) : 1.0f;
    float duck_rate = (target_duck < b->duck_gain) ? 0.16f : 0.04f;
    b->duck_gain += (target_duck - b->duck_gain) * duck_rate;

    float tgt_int = clampf(b->target_intensity, 0.35f, 1.0f);
    b->intensity += (tgt_int - b->intensity) * 0.05f;

    uint32_t step_len = (b->active_mode == 0) ? BGM_STEP_BATTLE :
                        ((b->active_mode > 0) ? BGM_STEP_VICTORY : BGM_STEP_DEFEAT);
    uint32_t total_steps = (b->active_mode == 0) ? BGM_LEN_BATTLE : BGM_LEN_ENDING;

    for (uint32_t i = 0; i < frames; ++i) {
        if (b->step_sample >= step_len) {
            b->step_sample = 0u;
            b->step_index = (b->step_index + 1u) % total_steps;
            if (b->active_mode > 0) {
                bgm_trigger_victory_step(b, b->step_index);
            } else if (b->active_mode < 0) {
                bgm_trigger_defeat_step(b, b->step_index);
            } else {
                bgm_trigger_battle_step(b, b->step_index);
            }
        }
        b->step_sample++;

        /* 處理雙槌擊（Flam）與古箏刮奏／琵琶掃弦微延遲排程 */
        if (b->flam_pending) {
            if (b->flam_delay == 0u) {
                b->flam_pending = false;
                bgm_strike_war_drum(b, b->flam_gain, b->flam_pan, false);
            } else {
                b->flam_delay--;
            }
        }
        for (int q = 0; q < BGM_MAX_PLUCK_Q; ++q) {
            if (b->pluck_q[q].active) {
                if (b->pluck_q[q].delay_samples == 0u) {
                    b->pluck_q[q].active = false;
                    bgm_trigger_pluck_now(b, b->pluck_q[q].freq_hz,
                                          b->pluck_q[q].brightness,
                                          b->pluck_q[q].damping,
                                          b->pluck_q[q].tone_blend,
                                          b->pluck_q[q].gain,
                                          b->pluck_q[q].pan);
                } else {
                    b->pluck_q[q].delay_samples--;
                }
            }
        }

        if (b->master_fade_in < 1.0f) {
            b->master_fade_in = fminf(1.0f, b->master_fade_in + inv_sr * 1.6f);
        }

        float mix_l = 0.0f;
        float mix_r = 0.0f;
        float rev_send = 0.0f;

        /* --- 1. 牛皮大建鼓（圓形鼓膜貝索非諧波模態＋木桶共鳴＋皮革槌擊） --- */
        if (b->drum_active) {
            float t = b->drum_time;
            b->drum_time += inv_sr;
            if (t > 0.85f) {
                b->drum_active = false;
            } else {
                /* 真實牛皮鼓膜受擊張力微幅回落（僅由 1.45x 回落至 1.0x，非 808 電子雷射滑音） */
                float f0 = b->drum_f0 * (1.0f + 0.46f * expf(-t * 34.0f));
                b->drum_p0 += UI_AUDIO_TWO_PI * f0 * inv_sr;
                b->drum_p1 += UI_AUDIO_TWO_PI * (f0 * 1.593f) * inv_sr;
                b->drum_p2 += UI_AUDIO_TWO_PI * (f0 * 2.135f) * inv_sr;
                b->drum_p3 += UI_AUDIO_TWO_PI * (f0 * 2.295f) * inv_sr;
                if (b->drum_p0 > UI_AUDIO_TWO_PI) b->drum_p0 -= UI_AUDIO_TWO_PI;
                if (b->drum_p1 > UI_AUDIO_TWO_PI) b->drum_p1 -= UI_AUDIO_TWO_PI;
                if (b->drum_p2 > UI_AUDIO_TWO_PI) b->drum_p2 -= UI_AUDIO_TWO_PI;
                if (b->drum_p3 > UI_AUDIO_TWO_PI) b->drum_p3 -= UI_AUDIO_TWO_PI;

                float n = rng_next_signed(&b->rng);
                float shell_bp = 0.0f, slap_bp = 0.0f;
                /* 155 Hz 樟木鼓桶胸腔共鳴 + 380 Hz 氈槌擊皮瞬態 */
                bgm_svf_step(&b->drum_shell_svf, n * expf(-t * 28.0f), 0.022f, 0.25f, NULL, &shell_bp);
                bgm_svf_step(&b->drum_slap_svf,  n * expf(-t * 75.0f), 0.054f, 0.55f, NULL, &slap_bp);

                float atk = clampf(t * 260.0f, 0.0f, 1.0f);
                float membrane = 0.68f * sinf(b->drum_p0) * expf(-t * 4.5f)
                               + 0.28f * sinf(b->drum_p1) * expf(-t * 9.5f)
                               + 0.16f * sinf(b->drum_p2) * expf(-t * 15.0f)
                               + 0.10f * sinf(b->drum_p3) * expf(-t * 20.0f);
                float sig = (membrane + shell_bp * 0.65f + slap_bp * 0.50f) * atk * b->drum_gain * 0.50f;

                mix_l += sig * (1.0f - fmaxf(0.0f, b->drum_pan));
                mix_r += sig * (1.0f + fminf(0.0f, b->drum_pan));
                rev_send += sig * 0.24f;
            }
        }

        /* 木製堂鼓鼓幫（純脈衝激發雙高 Q 值硬木共鳴腔，無正弦電子嗶聲） */
        if (b->rim_active) {
            float t = b->rim_time;
            b->rim_time += inv_sr;
            if (t > 0.065f) {
                b->rim_active = false;
            } else {
                float impulse = (t < 0.0022f) ? (rng_next_signed(&b->rng) * (1.0f - t / 0.0022f)) : 0.0f;
                float w1 = 0.0f, w2 = 0.0f;
                bgm_svf_step(&b->rim_svf1, impulse, 0.088f, 0.08f, NULL, &w1); /* ~620 Hz 硬木腔 */
                bgm_svf_step(&b->rim_svf2, impulse, 0.165f, 0.07f, NULL, &w2); /* ~1160 Hz 鼓框脆響 */
                float rim = (w1 * 0.55f + w2 * 0.45f) * b->rim_gain * 0.45f;
                mix_l += rim * 0.85f;
                mix_r += rim * 1.15f;
                rev_send += rim * 0.28f;
            }
        }

        /* --- 2. 蘇州大銅鑼（開鑼延遲金屬氣浪湧現）與青銅編鐘 --- */
        if (b->gong_active) {
            float t = b->gong_time;
            b->gong_time += inv_sr;
            if (t > 3.2f) {
                b->gong_active = false;
            } else {
                /* 大鑼受擊後微幅音高上揚與非諧波青銅震盪 */
                float bend = 1.0f - 0.025f * expf(-t * 7.0f);
                b->gong_p0 += UI_AUDIO_TWO_PI * (96.0f * bend) * inv_sr;
                b->gong_p1 += UI_AUDIO_TWO_PI * (141.5f * bend) * inv_sr;
                b->gong_p2 += UI_AUDIO_TWO_PI * (213.8f * bend) * inv_sr;
                b->gong_p3 += UI_AUDIO_TWO_PI * (319.2f * bend) * inv_sr;

                float bronze_core = 0.48f * sinf(b->gong_p0) * expf(-t * 0.95f)
                                  + 0.34f * sinf(b->gong_p1) * expf(-t * 1.25f)
                                  + 0.22f * sinf(b->gong_p2) * expf(-t * 1.75f)
                                  + 0.15f * sinf(b->gong_p3) * expf(-t * 2.40f);

                /* 大銅鑼標誌性的「開鑼」氣浪：敲擊後 0.22 秒中高頻泛音如波濤般湧現 */
                float bloom_env = clampf(t / 0.22f, 0.05f, 1.0f) * expf(-t * 1.35f);
                float gn = rng_next_signed(&b->rng) + bronze_core * 0.8f;
                float wash_bp = 0.0f;
                bgm_svf_step(&b->gong_wash_svf, gn, 0.14f + 0.08f * bloom_env, 0.32f, NULL, &wash_bp);

                float gong = (bronze_core * 0.36f + wash_bp * bloom_env * 0.38f) * b->gong_gain * 0.46f;
                mix_l += gong * 1.06f;
                mix_r += gong * 0.94f;
                rev_send += gong * 0.55f;
            }
        }

        if (b->bell_active) {
            float t = b->bell_time;
            b->bell_time += inv_sr;
            if (t > 2.2f) {
                b->bell_active = false;
            } else {
                float f = b->bell_freq;
                b->bell_p1 += UI_AUDIO_TWO_PI * f * inv_sr;
                b->bell_p2 += UI_AUDIO_TWO_PI * (f * 2.014f) * inv_sr;
                b->bell_p3 += UI_AUDIO_TWO_PI * (f * 2.982f) * inv_sr;
                b->bell_p4 += UI_AUDIO_TWO_PI * (f * 4.165f) * inv_sr;

                float atk = clampf(t * 320.0f, 0.0f, 1.0f);
                float bell = (0.55f * sinf(b->bell_p1) * expf(-t * 1.5f)
                            + 0.30f * sinf(b->bell_p2) * expf(-t * 2.8f)
                            + 0.16f * sinf(b->bell_p3) * expf(-t * 4.8f)
                            + 0.10f * sinf(b->bell_p4) * expf(-t * 8.0f)) * atk * b->bell_gain * 0.26f;
                mix_l += bell * 0.92f;
                mix_r += bell * 1.08f;
                rev_send += bell * 0.52f;
            }
        }

        /* --- 3. 低音大提琴群與古銅角（純帶限低次諧波＋二階木腔濾波，零電子鋸齒毛刺） --- */
        b->bass_freq_cur += (b->bass_freq_target - b->bass_freq_cur) * 0.0012f;
        b->bass_swell = fmaxf(0.42f, b->bass_swell - inv_sr * 0.42f);
        float bass_tgt = (0.54f + 0.28f * b->intensity) * b->bass_swell;
        b->bass_env += (bass_tgt - b->bass_env) * 0.0018f;

        b->bass_drift_phase += UI_AUDIO_TWO_PI * 0.42f * inv_sr;
        if (b->bass_drift_phase > UI_AUDIO_TWO_PI) b->bass_drift_phase -= UI_AUDIO_TWO_PI;
        float drift = 1.0f + 0.0025f * sinf(b->bass_drift_phase);

        float bf = b->bass_freq_cur;
        b->bass_p_sub   += UI_AUDIO_TWO_PI * (bf * 0.5f) * inv_sr;
        b->bass_p_root1 += UI_AUDIO_TWO_PI * bf * inv_sr;
        b->bass_p_root2 += UI_AUDIO_TWO_PI * (bf * 1.0038f * drift) * inv_sr;
        b->bass_p_fifth += UI_AUDIO_TWO_PI * (bf * 1.4983f) * inv_sr;
        if (b->bass_p_sub > UI_AUDIO_TWO_PI)   b->bass_p_sub -= UI_AUDIO_TWO_PI;
        if (b->bass_p_root1 > UI_AUDIO_TWO_PI) b->bass_p_root1 -= UI_AUDIO_TWO_PI;
        if (b->bass_p_root2 > UI_AUDIO_TWO_PI) b->bass_p_root2 -= UI_AUDIO_TWO_PI;
        if (b->bass_p_fifth > UI_AUDIO_TWO_PI) b->bass_p_fifth -= UI_AUDIO_TWO_PI;

        /* 僅疊加 1~4 次溫暖原聲泛音，模擬大提琴群擦弦與古銅角圓潤共鳴 */
        float p1 = b->bass_p_root1;
        float p2 = b->bass_p_root2;
        float cello1 = sinf(p1) + 0.58f * sinf(2.0f * p1) + 0.30f * sinf(3.0f * p1) + 0.14f * sinf(4.0f * p1);
        float cello2 = sinf(p2) + 0.54f * sinf(2.0f * p2) + 0.28f * sinf(3.0f * p2);
        float horn5  = sinf(b->bass_p_fifth) + 0.42f * sinf(2.0f * b->bass_p_fifth);
        float raw_bass = 0.38f * sinf(b->bass_p_sub) + 0.32f * cello1 + 0.28f * cello2 + 0.22f * horn5;

        float bass_lp = 0.0f, bass_bp = 0.0f;
        float svf_f = 0.022f + 0.032f * b->bass_env; /* ~155 Hz ~ 380 Hz 隨弓壓自然呼吸 */
        bgm_svf_step(&b->bass_body_svf, raw_bass, svf_f, 0.55f, &bass_lp, &bass_bp);
        float bass_sig = (bass_lp * 0.78f + bass_bp * 0.28f) * b->bass_env * 0.24f;
        mix_l += bass_sig * 1.05f;
        mix_r += bass_sig * 0.95f;
        rev_send += bass_sig * 0.30f;

        /* --- 4. 六複音古箏／琵琶／古琴波導群＋桐木共鳴箱 --- */
        float str_l = 0.0f;
        float str_r = 0.0f;
        for (int s = 0; s < BGM_NUM_STRINGS; ++s) {
            KarplusString *ks = &b->strings[s];
            if (!ks->active) continue;

            float read_pos = (float)ks->write_idx - ks->delay_samples;
            while (read_pos < 0.0f) read_pos += (float)BGM_KS_BUF_SIZE;
            uint32_t idx0 = ((uint32_t)read_pos) % BGM_KS_BUF_SIZE;
            uint32_t idx1 = (idx0 + 1u) % BGM_KS_BUF_SIZE;
            float frac = read_pos - floorf(read_pos);

            float delayed = ks->buf[idx0] + (ks->buf[idx1] - ks->buf[idx0]) * frac;
            float filtered = ((1.0f - ks->tone_blend) * delayed + ks->tone_blend * ks->prev_out) * ks->damping;
            ks->prev_out = delayed;
            ks->buf[ks->write_idx] = filtered;
            ks->write_idx = (ks->write_idx + 1u) % BGM_KS_BUF_SIZE;

            if (fabsf(filtered) < 1e-5f && fabsf(delayed) < 1e-5f) {
                ks->active = false;
            }
            str_l += delayed * ks->gain_l;
            str_r += delayed * ks->gain_r;
        }
        /* 古箏／琵琶桐木音箱雙峰共鳴（增添真實木質琴腹厚度） */
        float z_mono = (str_l + str_r) * 0.5f;
        float box_low = 0.0f, box_mid = 0.0f;
        bgm_svf_step(&b->zither_box_low, z_mono, 0.044f, 0.35f, NULL, &box_low); /* ~310 Hz */
        bgm_svf_step(&b->zither_box_mid, z_mono, 0.122f, 0.40f, NULL, &box_mid); /* ~860 Hz */
        float wood_body = (box_low * 0.35f + box_mid * 0.30f);
        mix_l += (str_l * 0.72f + wood_body) * 0.42f;
        mix_r += (str_r * 0.72f + wood_body) * 0.42f;
        rev_send += (z_mono + wood_body) * 0.34f;

        /* --- 5. 紫檀蟒皮二胡與竹笛主奏（木腔三峰鼻音共鳴＋笛膜氣音＋滑音壓揉） --- */
        b->lead_freq_cur += (b->lead_freq_target - b->lead_freq_cur) * b->lead_glide_rate;
        /* 真實運弓／吹奏漸強包絡（約 45ms 柔和起弓，徹底消除電子琴鍵開關感） */
        float atk_rate = (b->lead_target_env > b->lead_env) ? 0.0016f : 0.0009f;
        b->lead_env += (b->lead_target_env - b->lead_env) * atk_rate;
        b->lead_note_age += inv_sr;

        if (b->lead_env > 0.002f) {
            float vib_hz = (b->active_mode < 0) ? 4.6f : 5.3f;
            b->lead_vib_phase += UI_AUDIO_TWO_PI * vib_hz * inv_sr;
            if (b->lead_vib_phase > UI_AUDIO_TWO_PI) b->lead_vib_phase -= UI_AUDIO_TWO_PI;
            float vib_depth = clampf((b->lead_note_age - 0.14f) * 2.6f, 0.0f, 1.0f);
            float vib_amt = (b->active_mode < 0) ? 0.015f : 0.0095f; /* 悲歌加深二胡壓揉哭腔 */
            float vib = sinf(b->lead_vib_phase) * vib_depth;

            float lf = b->lead_freq_cur * (1.0f + vib_amt * vib);
            b->lead_phase += lf * inv_sr;
            if (b->lead_phase >= 1.0f) b->lead_phase -= 1.0f;

            /* (A) 二胡物理擦弦波（平滑非對稱 Helmholtz 弓弦黏滯釋放波，無硬切鋸齒） */
            float ph = b->lead_phase * UI_AUDIO_TWO_PI;
            float helmholtz = sinf(ph + 0.48f * sinf(ph)) + 0.28f * sinf(3.0f * ph) + 0.14f * sinf(5.0f * ph);
            /* 通過紫檀琴筒與蟒皮三組聲學共振峰（610Hz 腔體 + 1260Hz 二胡鼻音核心 + 2550Hz 蟒皮泛音） */
            float f1_bp = 0.0f, f2_bp = 0.0f, f3_bp = 0.0f, f3_lp = 0.0f;
            bgm_svf_step(&b->erhu_f1, helmholtz, 0.086f, 0.28f, NULL, &f1_bp);
            bgm_svf_step(&b->erhu_f2, helmholtz, 0.178f, 0.20f, NULL, &f2_bp);
            bgm_svf_step(&b->erhu_f3, helmholtz, 0.355f, 0.32f, &f3_lp, &f3_bp);
            float erhu_voice = f1_bp * 0.42f + f2_bp * 0.72f + f3_bp * 0.28f + f3_lp * 0.14f;

            /* (B) 竹笛聲學模型（圓潤竹管基頻＋八度泛音＋吹口吐音氣流＋笛膜微振光澤） */
            float dizi_voice = 0.0f;
            if (b->lead_dizi_mix > 0.01f) {
                b->lead_dizi_phase += UI_AUDIO_TWO_PI * (lf * 1.0015f) * inv_sr;
                if (b->lead_dizi_phase > UI_AUDIO_TWO_PI) b->lead_dizi_phase -= UI_AUDIO_TWO_PI;
                float dp = b->lead_dizi_phase;
                float tube = 0.72f * sinf(dp) + 0.36f * sinf(2.0f * dp) + 0.14f * sinf(3.0f * dp);

                float air_n = rng_next_signed(&b->rng);
                float chiff_bp = 0.0f, dimo_bp = 0.0f;
                /* 吐音瞬間竹笛吹口氣音（Chiff）與笛膜 2950 Hz 共振 */
                bgm_svf_step(&b->dizi_chiff_svf, air_n, 0.275f, 0.38f, NULL, &chiff_bp);
                bgm_svf_step(&b->dizi_dimo_svf, tube + air_n * 0.12f, 0.410f, 0.24f, NULL, &dimo_bp);
                float chiff_env = expf(-b->lead_note_age * 24.0f) * 0.32f + 0.055f;
                dizi_voice = tube * 0.68f + dimo_bp * 0.24f + chiff_bp * chiff_env;
            }

            float dm = b->lead_dizi_mix;
            float combined_lead = erhu_voice * (1.0f - 0.55f * dm) + dizi_voice * dm;
            /* 運弓力度隨揉弦自然起伏 */
            float bow_swell = b->lead_env * (0.92f + 0.12f * vib);
            float lead_sig = combined_lead * bow_swell * 0.24f;

            mix_l += lead_sig * 0.94f;
            mix_r += lead_sig * 1.06f;
            rev_send += lead_sig * 0.54f;
        }

        /* --- 6. 虎牢關朔風環境底景（敗北悲歌時風聲稍加嗚咽蒼涼） --- */
        b->wind_phase += 0.19f * inv_sr;
        if (b->wind_phase > UI_AUDIO_TWO_PI) b->wind_phase -= UI_AUDIO_TWO_PI;
        float wn = rng_next_signed(&b->rng);
        float wind_bp = 0.0f;
        float w_freq = 0.038f + 0.018f * sinf(b->wind_phase);
        bgm_svf_step(&b->wind_svf, wn, w_freq, 0.30f, NULL, &wind_bp);
        float wind_lvl = (b->active_mode < 0) ? 0.075f : 0.032f;
        mix_l += wind_bp * wind_lvl;
        mix_r += wind_bp * wind_lvl * 0.78f;

        /* --- 7. 立體聲峽谷大堂殘響（賦予國樂團真實遼闊空間感） --- */
        float o0 = b->comb0[b->c_idx0];
        b->c_store0 = o0 * 0.60f + b->c_store0 * 0.40f;
        b->comb0[b->c_idx0] = rev_send + b->c_store0 * 0.79f;
        if (++b->c_idx0 >= BGM_COMB_0_LEN) b->c_idx0 = 0u;

        float o1 = b->comb1[b->c_idx1];
        b->c_store1 = o1 * 0.60f + b->c_store1 * 0.40f;
        b->comb1[b->c_idx1] = rev_send + b->c_store1 * 0.78f;
        if (++b->c_idx1 >= BGM_COMB_1_LEN) b->c_idx1 = 0u;

        float o2 = b->comb2[b->c_idx2];
        b->c_store2 = o2 * 0.60f + b->c_store2 * 0.40f;
        b->comb2[b->c_idx2] = rev_send + b->c_store2 * 0.77f;
        if (++b->c_idx2 >= BGM_COMB_2_LEN) b->c_idx2 = 0u;

        float o3 = b->comb3[b->c_idx3];
        b->c_store3 = o3 * 0.60f + b->c_store3 * 0.40f;
        b->comb3[b->c_idx3] = rev_send + b->c_store3 * 0.76f;
        if (++b->c_idx3 >= BGM_COMB_3_LEN) b->c_idx3 = 0u;

        float rev_l = (o0 + o2 + 0.35f * o1) * 0.34f;
        float rev_r = (o1 + o3 + 0.35f * o2) * 0.34f;

        float buf_ap0_l = b->ap0_l[b->ap_idx0];
        float buf_ap0_r = b->ap0_r[b->ap_idx0];
        b->ap0_l[b->ap_idx0] = rev_l + buf_ap0_l * 0.5f;
        b->ap0_r[b->ap_idx0] = rev_r + buf_ap0_r * 0.5f;
        rev_l = buf_ap0_l - rev_l * 0.5f;
        rev_r = buf_ap0_r - rev_r * 0.5f;
        if (++b->ap_idx0 >= BGM_AP_0_LEN) b->ap_idx0 = 0u;

        float buf_ap1_l = b->ap1_l[b->ap_idx1];
        float buf_ap1_r = b->ap1_r[b->ap_idx1];
        b->ap1_l[b->ap_idx1] = rev_l + buf_ap1_l * 0.5f;
        b->ap1_r[b->ap_idx1] = rev_r + buf_ap1_r * 0.5f;
        rev_l = buf_ap1_l - rev_l * 0.5f;
        rev_r = buf_ap1_r - rev_r * 0.5f;
        if (++b->ap_idx1 >= BGM_AP_1_LEN) b->ap_idx1 = 0u;

        float bgm_gain = 0.84f * b->duck_gain * b->master_fade_in;
        out_l[i] = (mix_l + rev_l * 0.48f) * bgm_gain;
        out_r[i] = (mix_r + rev_r * 0.48f) * bgm_gain;
    }
}

static void mix_audio_block(AudioMixer *m, int16_t *out_stereo, uint32_t frames) {
    float accum_l[AUDIO_BLOCK_FRAMES];
    float accum_r[AUDIO_BLOCK_FRAMES];
    float bgm_l[AUDIO_BLOCK_FRAMES];
    float bgm_r[AUDIO_BLOCK_FRAMES];

    memset(accum_l, 0, sizeof(accum_l));
    memset(accum_r, 0, sizeof(accum_r));

    EnterCriticalSection(&m->lock);
    for (int v = 0; v < AUDIO_MAX_VOICES; ++v) {
        AudioVoice *voice = &m->voices[v];
        if (!voice->active) {
            continue;
        }

        const SfxBuffer *buf = &g_sfx_bank[voice->sfx];
        if (!buf->samples || buf->length < 2) {
            voice->active = false;
            continue;
        }

        const float max_pos = (float)(buf->length - 1);
        float pos = voice->pos;
        const float step = voice->pitch;
        const float gl = voice->gain_l;
        const float gr = voice->gain_r;

        for (uint32_t i = 0; i < frames; ++i) {
            if (pos >= max_pos) {
                voice->active = false;
                break;
            }
            uint32_t idx = (uint32_t)pos;
            float frac = pos - (float)idx;
            float s0 = (float)buf->samples[idx] * (1.0f / 32768.0f);
            float s1 = (float)buf->samples[idx + 1] * (1.0f / 32768.0f);
            float sample = s0 + (s1 - s0) * frac;

            accum_l[i] += sample * gl;
            accum_r[i] += sample * gr;
            pos += step;
        }

        if (voice->active) {
            voice->pos = pos;
        }
    }
    LeaveCriticalSection(&m->lock);

    render_bgm_block(&g_bgm, accum_l, accum_r, bgm_l, bgm_r, frames);

    for (uint32_t i = 0; i < frames; ++i) {
        out_stereo[i * 2]     = float_to_pcm16(soft_clip((accum_l[i] + bgm_l[i]) * 0.86f));
        out_stereo[i * 2 + 1] = float_to_pcm16(soft_clip((accum_r[i] + bgm_r[i]) * 0.86f));
    }
}

static DWORD WINAPI audio_mixer_thread(LPVOID param) {
    AudioMixer *m = (AudioMixer *)param;

    while (InterlockedCompareExchange(&m->running, 1, 1) != 0) {
        WaitForSingleObject(m->wake_event, 20);
        if (InterlockedCompareExchange(&m->running, 1, 1) == 0) {
            break;
        }

        for (int i = 0; i < AUDIO_NUM_BUFFERS; ++i) {
            if ((m->headers[i].dwFlags & WHDR_DONE) != 0) {
                mix_audio_block(m, m->buffers[i], AUDIO_BLOCK_FRAMES);
                m->headers[i].dwFlags &= ~(DWORD)WHDR_DONE;
                waveOutWrite(m->wave_out, &m->headers[i], sizeof(WAVEHDR));
            }
        }
    }

    return 0;
}

static void init_audio_mixer(void) {
    if (g_mixer.device_open) {
        return;
    }

    memset(&g_mixer, 0, sizeof(g_mixer));
    bgm_reset_state(&g_bgm);
    g_mixer.rng = 0xC0FFEE42u;
    InitializeCriticalSection(&g_mixer.lock);
    g_mixer.lock_ready = true;

    g_mixer.wake_event = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (!g_mixer.wake_event) {
        return;
    }

    WAVEFORMATEX wfx;
    memset(&wfx, 0, sizeof(wfx));
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = AUDIO_CHANNELS;
    wfx.nSamplesPerSec = AUDIO_SAMPLE_RATE;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = (WORD)(wfx.nChannels * (wfx.wBitsPerSample / 8));
    wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;

    MMRESULT res = waveOutOpen(
        &g_mixer.wave_out,
        WAVE_MAPPER,
        &wfx,
        (DWORD_PTR)g_mixer.wake_event,
        0,
        CALLBACK_EVENT
    );
    if (res != MMSYSERR_NOERROR) {
        CloseHandle(g_mixer.wake_event);
        g_mixer.wake_event = NULL;
        return;
    }

    g_mixer.device_open = true;
    InterlockedExchange(&g_mixer.running, 1);

    for (int i = 0; i < AUDIO_NUM_BUFFERS; ++i) {
        WAVEHDR *hdr = &g_mixer.headers[i];
        memset(hdr, 0, sizeof(*hdr));
        hdr->lpData = (LPSTR)g_mixer.buffers[i];
        hdr->dwBufferLength = (DWORD)sizeof(g_mixer.buffers[i]);
        if (waveOutPrepareHeader(g_mixer.wave_out, hdr, sizeof(WAVEHDR)) == MMSYSERR_NOERROR) {
            waveOutWrite(g_mixer.wave_out, hdr, sizeof(WAVEHDR));
        }
    }

    g_mixer.thread = CreateThread(NULL, 0, audio_mixer_thread, &g_mixer, 0, NULL);
    if (!g_mixer.thread) {
        InterlockedExchange(&g_mixer.running, 0);
        waveOutReset(g_mixer.wave_out);
        for (int i = 0; i < AUDIO_NUM_BUFFERS; ++i) {
            if ((g_mixer.headers[i].dwFlags & WHDR_PREPARED) != 0) {
                waveOutUnprepareHeader(g_mixer.wave_out, &g_mixer.headers[i], sizeof(WAVEHDR));
            }
        }
        waveOutClose(g_mixer.wave_out);
        g_mixer.wave_out = NULL;
        g_mixer.device_open = false;
        CloseHandle(g_mixer.wake_event);
        g_mixer.wake_event = NULL;
    }
}

static void shutdown_audio_mixer(void) {
    if (g_mixer.device_open) {
        InterlockedExchange(&g_mixer.running, 0);
        if (g_mixer.wake_event) {
            SetEvent(g_mixer.wake_event);
        }
        if (g_mixer.thread) {
            WaitForSingleObject(g_mixer.thread, 1000);
            CloseHandle(g_mixer.thread);
            g_mixer.thread = NULL;
        }

        waveOutReset(g_mixer.wave_out);
        for (int i = 0; i < AUDIO_NUM_BUFFERS; ++i) {
            if ((g_mixer.headers[i].dwFlags & WHDR_PREPARED) != 0) {
                waveOutUnprepareHeader(g_mixer.wave_out, &g_mixer.headers[i], sizeof(WAVEHDR));
            }
        }
        waveOutClose(g_mixer.wave_out);
        g_mixer.wave_out = NULL;
        g_mixer.device_open = false;
    }

    if (g_mixer.wake_event) {
        CloseHandle(g_mixer.wake_event);
        g_mixer.wake_event = NULL;
    }
    if (g_mixer.lock_ready) {
        DeleteCriticalSection(&g_mixer.lock);
        g_mixer.lock_ready = false;
    }
}

/* =========================================================================
 * Windows GDI 繁體中文字型與數字 OpenGL 貼圖預繪系統（無外部 .ttf 依賴）
 * ========================================================================= */

typedef enum {
    HUD_TEX_TITLE = 0,       /* 虎牢關・無雙呂布 */
    HUD_TEX_LUBU_HP,         /* 呂布・生命 */
    HUD_TEX_ULT_LABEL,       /* 無雙／炎爆 */
    HUD_TEX_ULT_READY,       /* 炎爆就緒 */
    HUD_TEX_MODE_MANUAL,     /* 手動遊玩 */
    HUD_TEX_MODE_AUTO,       /* 自動展示 */
    HUD_TEX_COMBO_LABEL,     /* 連擊 */
    HUD_TEX_KILLS_LABEL,     /* 擊破 */
    HUD_TEX_SLASH_SEP,       /* / */
    HUD_TEX_VICTORY_TITLE,   /* 破城大捷 */
    HUD_TEX_VICTORY_SUB,     /* 虎牢關攻破・鬼神無雙 */
    HUD_TEX_DEFEAT_TITLE,    /* 力竭陣亡 */
    HUD_TEX_DEFEAT_SUB,      /* 呂布戰死虎牢關 */
    HUD_TEX_TIMEOUT_TITLE,   /* 逾時敗北 */
    HUD_TEX_TIMEOUT_SUB,     /* 兩分半限時已盡・未能攻破虎牢關 */
    HUD_TEX_TIMER_LABEL,     /* 破關限時 */
    HUD_TEX_COLON_SEP,       /* : */
    HUD_TEX_MAX_COMBO_LABEL, /* 最高連擊 */
    HUD_TEX_BTN_RESTART,     /* 重新開始 */
    HUD_TEX_BTN_DIFF,        /* 切換難度 */
    HUD_TEX_BTN_QUIT,        /* 離開遊戲 */
    HUD_TEX_END_HINT,        /* 點擊按鈕或按 R 鍵返回開局 */
    HUD_TEX_DIFF_MENU_TITLE, /* 選擇戰場難度 */
    HUD_TEX_DIFF_MENU_HINT,  /* 點擊卡片或按 1-4 鍵開戰（戰中按 F3 切換難度） */
    HUD_TEX_DIFF_EASY,       /* 簡單 */
    HUD_TEX_DIFF_NORMAL,     /* 一般 */
    HUD_TEX_DIFF_HARD,       /* 困難 */
    HUD_TEX_DIFF_HELL,       /* 地獄 */
    HUD_TEX_DIFF_DESC_EASY,  /* [1] 目標 150｜兵血 140｜兵攻 4.5｜無雙極快 */
    HUD_TEX_DIFF_DESC_NORMAL,/* [2] 目標 300｜兵血 220｜兵攻 8.0｜無雙標準 */
    HUD_TEX_DIFF_DESC_HARD,  /* [3] 目標 450｜兵血 320｜兵攻 13｜無雙較慢 */
    HUD_TEX_DIFF_DESC_HELL,  /* [4] 目標 600｜兵血 450｜兵攻 20｜無雙極慢 */
    HUD_TEX_DIGIT_0,
    HUD_TEX_DIGIT_1,
    HUD_TEX_DIGIT_2,
    HUD_TEX_DIGIT_3,
    HUD_TEX_DIGIT_4,
    HUD_TEX_DIGIT_5,
    HUD_TEX_DIGIT_6,
    HUD_TEX_DIGIT_7,
    HUD_TEX_DIGIT_8,
    HUD_TEX_DIGIT_9,
    HUD_TEX_COUNT
} HudTexId;

typedef struct {
    GLuint gl_id;
    int tex_w;
    int tex_h;
    int draw_w;
    int draw_h;
    float u_max;
    float v_max;
    uint8_t *rgba;
    bool uploaded;
} HudTexture;

static HudTexture g_hud_tex[HUD_TEX_COUNT];
static bool g_hud_baked = false;
static PfnGlUseProgram g_gl_use_program = NULL;
static bool g_gl_procs_loaded = false;

static int next_pow2(int v) {
    int p = 1;
    while (p < v && p < 2048) {
        p <<= 1;
    }
    return p;
}

static bool wstr_ieq(const wchar_t *a, const wchar_t *b) {
    while (*a && *b) {
        wchar_t ca = *a++;
        wchar_t cb = *b++;
        if (ca >= L'A' && ca <= L'Z') ca = (wchar_t)(ca - L'A' + L'a');
        if (cb >= L'A' && cb <= L'Z') cb = (wchar_t)(cb - L'A' + L'a');
        if (ca != cb) return false;
    }
    return (*a == 0 && *b == 0);
}

static HFONT create_best_cjk_font(HDC hdc, int font_px, int weight, bool prefer_calligraphy) {
    static const wchar_t *k_calligraphy_faces[] = {
        L"DFKai-SB",
        L"KaiTi",
        L"Microsoft JhengHei",
        L"PMingLiU",
        L"SimSun"
    };
    static const wchar_t *k_ui_faces[] = {
        L"Microsoft JhengHei",
        L"DFKai-SB",
        L"PMingLiU",
        L"KaiTi",
        L"SimSun"
    };

    const wchar_t *const *candidates = prefer_calligraphy ? k_calligraphy_faces : k_ui_faces;
    const size_t count = prefer_calligraphy
        ? (sizeof(k_calligraphy_faces) / sizeof(k_calligraphy_faces[0]))
        : (sizeof(k_ui_faces) / sizeof(k_ui_faces[0]));

    for (size_t i = 0; i < count; ++i) {
        HFONT f = CreateFontW(
            -font_px, 0, 0, 0,
            weight,
            FALSE, FALSE, FALSE,
            CHINESEBIG5_CHARSET,
            OUT_TT_PRECIS,
            CLIP_DEFAULT_PRECIS,
            ANTIALIASED_QUALITY,
            DEFAULT_PITCH | FF_ROMAN,
            candidates[i]
        );
        if (!f) {
            continue;
        }
        HGDIOBJ old = SelectObject(hdc, f);
        wchar_t actual[64];
        memset(actual, 0, sizeof(actual));
        GetTextFaceW(hdc, 63, actual);
        SelectObject(hdc, old);

        if (wstr_ieq(actual, candidates[i])) {
            return f;
        }
        DeleteObject(f);
    }

    /* 後備字型：交由系統自動挑選繁中字體 */
    return CreateFontW(
        -font_px, 0, 0, 0,
        weight,
        FALSE, FALSE, FALSE,
        DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE,
        L""
    );
}

static void bake_gdi_text_texture(
    HudTexture *dst,
    HDC hdc,
    const wchar_t *text,
    int font_px,
    int weight,
    int outline_px,
    bool prefer_calligraphy
) {
    memset(dst, 0, sizeof(*dst));

    HFONT font = create_best_cjk_font(hdc, font_px, weight, prefer_calligraphy);
    if (!font) {
        return;
    }

    HGDIOBJ old_font = SelectObject(hdc, font);

    RECT measure = { 0, 0, 0, 0 };
    DrawTextW(hdc, text, -1, &measure, DT_SINGLELINE | DT_CALCRECT | DT_NOPREFIX);

    int pad = outline_px + 6;
    int text_w = (int)(measure.right - measure.left);
    int text_h = (int)(measure.bottom - measure.top);
    if (text_w < 8) text_w = 8;
    if (text_h < 8) text_h = 8;

    int draw_w = text_w + pad * 2;
    int draw_h = text_h + pad * 2;
    int tex_w = next_pow2(draw_w);
    int tex_h = next_pow2(draw_h);

    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = tex_w;
    bmi.bmiHeader.biHeight = -tex_h; /* Top-down DIB，與 HUD 螢幕座標一致 */
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void *dib_bits = NULL;
    HBITMAP bmp = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &dib_bits, NULL, 0);
    if (!bmp || !dib_bits) {
        SelectObject(hdc, old_font);
        DeleteObject(font);
        return;
    }

    HGDIOBJ old_bmp = SelectObject(hdc, bmp);
    memset(dib_bits, 0, (size_t)tex_w * (size_t)tex_h * 4u);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));

    RECT draw_rc;
    draw_rc.left = pad;
    draw_rc.top = pad;
    draw_rc.right = pad + text_w + 4;
    draw_rc.bottom = pad + text_h + 4;
    DrawTextW(hdc, text, -1, &draw_rc, DT_SINGLELINE | DT_LEFT | DT_TOP | DT_NOPREFIX);
    GdiFlush();

    uint8_t *rgba = (uint8_t *)calloc((size_t)tex_w * (size_t)tex_h * 4u, 1u);
    if (rgba) {
        const uint8_t *src = (const uint8_t *)dib_bits;

        for (int y = 0; y < draw_h; ++y) {
            /* 細微金屬縱向高光漸層（上亮下沉），套用 glColor4f 金色時更有立體感 */
            float v_grad = (draw_h > 1) ? ((float)y / (float)(draw_h - 1)) : 0.0f;
            float sheen = 1.0f - 0.16f * v_grad;

            for (int x = 0; x < draw_w; ++x) {
                size_t idx = ((size_t)y * (size_t)tex_w + (size_t)x) * 4u;
                float fg = (float)src[idx + 1] * (1.0f / 255.0f);

                /* 計算墨黑外描邊與右下微陰影，確保在夕陽火海背景依然清晰 */
                float outline = 0.0f;
                for (int dy = -outline_px; dy <= outline_px; ++dy) {
                    int sy = y + dy;
                    if (sy < 0 || sy >= draw_h) continue;
                    for (int dx = -outline_px; dx <= outline_px; ++dx) {
                        if (dx * dx + dy * dy > outline_px * outline_px + 1) continue;
                        int sx = x + dx;
                        if (sx < 0 || sx >= draw_w) continue;
                        size_t sidx = ((size_t)sy * (size_t)tex_w + (size_t)sx) * 4u;
                        float cov = (float)src[sidx + 1] * (1.0f / 255.0f);
                        if (cov > outline) {
                            outline = cov;
                        }
                    }
                }

                /* 右下柔化投影 */
                float shadow = 0.0f;
                int sh_x = x - 2;
                int sh_y = y - 2;
                if (sh_x >= 0 && sh_x < draw_w && sh_y >= 0 && sh_y < draw_h) {
                    size_t sh_idx = ((size_t)sh_y * (size_t)tex_w + (size_t)sh_x) * 4u;
                    shadow = (float)src[sh_idx + 1] * (0.72f / 255.0f);
                }

                float bg_a = fmaxf(outline * 0.92f, shadow);
                float out_a = fg + bg_a * (1.0f - fg);

                if (out_a > 0.001f) {
                    /* 前景保持明亮白色（方便 glColor4f 染色），描邊為深墨色 */
                    float r = (fg * 255.0f * sheen + (1.0f - fg) * bg_a * 16.0f) / out_a;
                    float g = (fg * 250.0f * sheen + (1.0f - fg) * bg_a * 10.0f) / out_a;
                    float b = (fg * 238.0f * sheen + (1.0f - fg) * bg_a * 8.0f) / out_a;
                    rgba[idx + 0] = (uint8_t)clampf(r, 0.0f, 255.0f);
                    rgba[idx + 1] = (uint8_t)clampf(g, 0.0f, 255.0f);
                    rgba[idx + 2] = (uint8_t)clampf(b, 0.0f, 255.0f);
                    rgba[idx + 3] = (uint8_t)clampf(out_a * 255.0f, 0.0f, 255.0f);
                }
            }
        }

        dst->tex_w = tex_w;
        dst->tex_h = tex_h;
        dst->draw_w = draw_w;
        dst->draw_h = draw_h;
        dst->u_max = (float)draw_w / (float)tex_w;
        dst->v_max = (float)draw_h / (float)tex_h;
        dst->rgba = rgba;
        dst->uploaded = false;
    }

    SelectObject(hdc, old_bmp);
    DeleteObject(bmp);
    SelectObject(hdc, old_font);
    DeleteObject(font);
}

static void load_gl_optional_procs(void) {
    if (g_gl_procs_loaded) {
        return;
    }
    union {
        PROC proc;
        PfnGlUseProgram fn;
    } converter;
    converter.proc = wglGetProcAddress("glUseProgram");
    g_gl_use_program = converter.fn;
    g_gl_procs_loaded = true;
}

static void upload_hud_textures_if_ready(void) {
    if (!g_hud_baked || wglGetCurrentContext() == NULL) {
        return;
    }

    load_gl_optional_procs();

    for (int i = 0; i < HUD_TEX_COUNT; ++i) {
        HudTexture *t = &g_hud_tex[i];
        if (t->uploaded || !t->rgba || t->tex_w <= 0 || t->tex_h <= 0) {
            continue;
        }

        glGenTextures(1, &t->gl_id);
        glBindTexture(GL_TEXTURE_2D, t->gl_id);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(
            GL_TEXTURE_2D,
            0,
            GL_RGBA,
            t->tex_w,
            t->tex_h,
            0,
            GL_RGBA,
            GL_UNSIGNED_BYTE,
            t->rgba
        );
        t->uploaded = true;
    }
    glBindTexture(GL_TEXTURE_2D, 0);
}

static void init_hud_textures(void) {
    if (g_hud_baked) {
        upload_hud_textures_if_ready();
        return;
    }

    HDC hdc = CreateCompatibleDC(NULL);
    if (!hdc) {
        return;
    }

    /* 使用標準 UTF-16 編碼常數，避免任何原始碼編碼頁造成繁體中文亂碼 */
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_TITLE],       hdc, L"\x864E\x7262\x95DC\x30FB\x7121\x96D9\x5442\x5E03", 44, FW_HEAVY, 3, true);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_LUBU_HP],     hdc, L"\x5442\x5E03\x30FB\x751F\x547D", 23, FW_BOLD, 2, false);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_ULT_LABEL],   hdc, L"\x7121\x96D9\xFF0F\x708E\x7206", 23, FW_BOLD, 2, false);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_ULT_READY],   hdc, L"\x708E\x7206\x5C31\x7DD2", 21, FW_HEAVY, 2, true);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_MODE_MANUAL], hdc, L"\x624B\x52D5\x904A\x73A9", 21, FW_BOLD, 2, false);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_MODE_AUTO],   hdc, L"\x81EA\x52D5\x5C55\x793A", 21, FW_BOLD, 2, false);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_COMBO_LABEL], hdc, L"\x9023\x64CA", 38, FW_HEAVY, 3, true);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_KILLS_LABEL],     hdc, L"\x64CA\x7834", 21, FW_BOLD, 2, false);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_SLASH_SEP],       hdc, L"/", 24, FW_BOLD, 2, false);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_VICTORY_TITLE],   hdc, L"\x7834\x57CE\x5927\x6377", 96, FW_HEAVY, 4, true);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_VICTORY_SUB],     hdc, L"\x864E\x7262\x95DC\x653B\x7834\x30FB\x9B3C\x795E\x7121\x96D9", 34, FW_BOLD, 2, true);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_DEFEAT_TITLE],    hdc, L"\x529B\x7AED\x9663\x4EA1", 96, FW_HEAVY, 4, true);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_DEFEAT_SUB],      hdc, L"\x5442\x5E03\x6230\x6B7B\x864E\x7262\x95DC", 34, FW_BOLD, 2, true);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_TIMEOUT_TITLE],   hdc, L"\x903E\x6642\x6557\x5317", 96, FW_HEAVY, 4, true);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_TIMEOUT_SUB],     hdc, L"\x5169\x5206\x534A\x9650\x6642\x5DF2\x76E1\x30FB\x672A\x80FD\x653B\x7834\x864E\x7262\x95DC", 34, FW_BOLD, 2, true);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_TIMER_LABEL],     hdc, L"\x7834\x95DC\x9650\x6642", 21, FW_BOLD, 2, false);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_COLON_SEP],       hdc, L":", 72, FW_HEAVY, 3, true);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_MAX_COMBO_LABEL], hdc, L"\x6700\x9AD8\x9023\x64CA", 28, FW_BOLD, 2, false);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_BTN_RESTART],     hdc, L"\x91CD\x65B0\x958B\x59CB", 32, FW_HEAVY, 2, true);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_BTN_DIFF],        hdc, L"\x5207\x63DB\x96E3\x5EA6", 32, FW_HEAVY, 2, true);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_BTN_QUIT],        hdc, L"\x96E2\x958B\x904A\x6232", 32, FW_HEAVY, 2, true);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_END_HINT],        hdc, L"\x9EDE\x64CA\x6309\x9215\x6216\x6309 R \x9375\x8FD4\x56DE\x958B\x5C40", 22, FW_BOLD, 2, false);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_DIFF_MENU_TITLE], hdc, L"\x9078\x64C7\x6230\x5834\x96E3\x5EA6\xFF08\x9650\x6642 02:30 \x7834\x95DC\xFF09", 38, FW_HEAVY, 3, true);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_DIFF_MENU_HINT],  hdc, L"\x9EDE\x64CA\x5361\x7247\x6216\x6309 1-4 \x9375\x958B\x6230\xFF08\x6230\x4E2D\x6309 F3 \x5207\x63DB\x96E3\x5EA6\xFF09", 22, FW_BOLD, 2, false);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_DIFF_EASY],       hdc, L"\x7C21\x55AE", 46, FW_HEAVY, 3, true);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_DIFF_NORMAL],     hdc, L"\x4E00\x822C", 46, FW_HEAVY, 3, true);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_DIFF_HARD],       hdc, L"\x56F0\x96E3", 46, FW_HEAVY, 3, true);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_DIFF_HELL],       hdc, L"\x5730\x7344", 46, FW_HEAVY, 3, true);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_DIFF_DESC_EASY],  hdc, L"[1] \x76EE\x6A19 150\xFF5C\x5175\x8840 140\xFF5C\x5175\x653B 4.5\xFF5C\x7121\x96D9\x6975\x5FEB", 19, FW_BOLD, 2, false);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_DIFF_DESC_NORMAL],hdc, L"[2] \x76EE\x6A19 300\xFF5C\x5175\x8840 220\xFF5C\x5175\x653B 8.0\xFF5C\x7121\x96D9\x6A19\x6E96", 19, FW_BOLD, 2, false);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_DIFF_DESC_HARD],  hdc, L"[3] \x76EE\x6A19 450\xFF5C\x5175\x8840 320\xFF5C\x5175\x653B 13\xFF5C\x7121\x96D9\x8F03\x6162", 19, FW_BOLD, 2, false);
    bake_gdi_text_texture(&g_hud_tex[HUD_TEX_DIFF_DESC_HELL],  hdc, L"[4] \x76EE\x6A19 600\xFF5C\x5175\x8840 450\xFF5C\x5175\x653B 20\xFF5C\x7121\x96D9\x6975\x6162", 19, FW_BOLD, 2, false);

    for (int d = 0; d < 10; ++d) {
        wchar_t digit_str[2];
        digit_str[0] = (wchar_t)(L'0' + d);
        digit_str[1] = L'\0';
        bake_gdi_text_texture(&g_hud_tex[HUD_TEX_DIGIT_0 + d], hdc, digit_str, 96, FW_HEAVY, 3, true);
    }

    DeleteDC(hdc);
    g_hud_baked = true;

    upload_hud_textures_if_ready();
}

static void shutdown_hud_textures(void) {
    bool has_gl = (wglGetCurrentContext() != NULL);

    for (int i = 0; i < HUD_TEX_COUNT; ++i) {
        HudTexture *t = &g_hud_tex[i];
        if (has_gl && t->uploaded && t->gl_id != 0) {
            glDeleteTextures(1, &t->gl_id);
        }
        if (t->rgba) {
            free(t->rgba);
        }
        memset(t, 0, sizeof(*t));
    }
    g_hud_baked = false;
}

/* =========================================================================
 * HUD 動畫狀態與黑紅金古代戰場介面渲染（1920x1080 虛擬座標系）
 * ========================================================================= */

#define HUD_VIRTUAL_W 1920.0f
#define HUD_VIRTUAL_H 1080.0f
#define HUD_STAGE_CLEAR_KILLS HUD_STAGE_CLEAR_KILLS_GOAL

typedef struct {
    bool initialized;
    float time;
    float hp_display;
    float hp_trail;
    float ult_display;
    bool ult_uses_100_scale;
    uint32_t prev_combo;
    uint32_t displayed_combo;
    uint32_t max_combo;
    float combo_pop_time;
    float combo_scale;
    float combo_flash;
    float combo_alpha;
    float combo_timer_peak;
    GameMode prev_mode;
    float mode_flash;
    float low_hp_pulse;
    float end_overlay_alpha;
} HudAnimState;

static HudAnimState g_hud_anim;

static float compute_hp_ratio(const GameState *state) {
    float max_hp = (state->player.max_hp > 0.0f) ? state->player.max_hp : 100.0f;
    return clampf(state->player.hp / max_hp, 0.0f, 1.0f);
}

static float compute_ult_ratio(const GameState *state) {
    float raw = state->player.ult_charge;
    if (raw > 1.05f) {
        g_hud_anim.ult_uses_100_scale = true;
    }
    float ratio = g_hud_anim.ult_uses_100_scale ? (raw * 0.01f) : raw;
    return clampf(ratio, 0.0f, 1.0f);
}

static void reset_hud_anim_state(void) {
    memset(&g_hud_anim, 0, sizeof(g_hud_anim));
    g_hud_anim.hp_display = 1.0f;
    g_hud_anim.hp_trail = 1.0f;
    g_hud_anim.combo_pop_time = 10.0f;
    g_hud_anim.combo_scale = 1.0f;
    g_hud_anim.combo_timer_peak = 3.0f;
}

static void draw_slanted_bar(
    float x, float y, float w, float h, float slant,
    float r0, float g0, float b0, float a0,
    float r1, float g1, float b1, float a1
) {
    if (w <= 0.5f) {
        return;
    }
    glDisable(GL_TEXTURE_2D);
    glBegin(GL_QUADS);
    glColor4f(r0, g0, b0, a0);
    glVertex2f(x + slant, y);
    glColor4f(r1, g1, b1, a1);
    glVertex2f(x + w + slant, y);
    glVertex2f(x + w, y + h);
    glColor4f(r0, g0, b0, a0);
    glVertex2f(x, y + h);
    glEnd();
}

static void draw_slanted_outline(
    float x, float y, float w, float h, float slant,
    float line_w, float r, float g, float b, float a
) {
    glDisable(GL_TEXTURE_2D);
    glLineWidth(line_w);
    glColor4f(r, g, b, a);
    glBegin(GL_LINE_LOOP);
    glVertex2f(x + slant, y);
    glVertex2f(x + w + slant, y);
    glVertex2f(x + w, y + h);
    glVertex2f(x, y + h);
    glEnd();
    glLineWidth(1.0f);
}

static void draw_chamfer_panel(
    float x, float y, float w, float h, float cut,
    float r, float g, float b, float a
) {
    glDisable(GL_TEXTURE_2D);
    glColor4f(r, g, b, a);
    glBegin(GL_POLYGON);
    glVertex2f(x, y);
    glVertex2f(x + w, y);
    glVertex2f(x + w - cut, y + h);
    glVertex2f(x, y + h);
    glEnd();
}

static void draw_gold_corner_frame(float x, float y, float w, float h, float cut, float alpha) {
    /* 外層暗紅描邊與內層燙金飾框 */
    glDisable(GL_TEXTURE_2D);
    glLineWidth(2.0f);
    glColor4f(0.55f, 0.10f, 0.08f, 0.85f * alpha);
    glBegin(GL_LINE_LOOP);
    glVertex2f(x - 2.0f, y - 2.0f);
    glVertex2f(x + w + 2.0f, y - 2.0f);
    glVertex2f(x + w - cut + 2.0f, y + h + 2.0f);
    glVertex2f(x - 2.0f, y + h + 2.0f);
    glEnd();

    glLineWidth(2.0f);
    glColor4f(0.88f, 0.68f, 0.24f, 0.95f * alpha);
    glBegin(GL_LINE_LOOP);
    glVertex2f(x, y);
    glVertex2f(x + w, y);
    glVertex2f(x + w - cut, y + h);
    glVertex2f(x, y + h);
    glEnd();

    /* 左上與左下古代兵器紋金色直角扣飾 */
    const float c = 16.0f;
    glLineWidth(3.0f);
    glColor4f(1.0f, 0.85f, 0.36f, alpha);
    glBegin(GL_LINES);
    glVertex2f(x + 4.0f, y + 4.0f);       glVertex2f(x + 4.0f + c, y + 4.0f);
    glVertex2f(x + 4.0f, y + 4.0f);       glVertex2f(x + 4.0f, y + 4.0f + c);
    glVertex2f(x + 4.0f, y + h - 4.0f);   glVertex2f(x + 4.0f + c, y + h - 4.0f);
    glVertex2f(x + 4.0f, y + h - 4.0f);   glVertex2f(x + 4.0f, y + h - 4.0f - c);
    glEnd();
    glLineWidth(1.0f);
}

static void draw_hud_tex_scaled(
    HudTexId id,
    float x, float y, float scale,
    float r, float g, float b, float a
) {
    if ((int)id < 0 || (int)id >= HUD_TEX_COUNT) {
        return;
    }
    const HudTexture *t = &g_hud_tex[id];
    if (!t->uploaded || t->gl_id == 0 || a <= 0.001f) {
        return;
    }

    float w = (float)t->draw_w * scale;
    float h = (float)t->draw_h * scale;

    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, t->gl_id);
    glColor4f(r, g, b, a);
    glBegin(GL_QUADS);
    glTexCoord2f(0.0f, 0.0f);         glVertex2f(x, y);
    glTexCoord2f(t->u_max, 0.0f);     glVertex2f(x + w, y);
    glTexCoord2f(t->u_max, t->v_max); glVertex2f(x + w, y + h);
    glTexCoord2f(0.0f, t->v_max);     glVertex2f(x, y + h);
    glEnd();
    glBindTexture(GL_TEXTURE_2D, 0);
}

static float measure_number_width(uint32_t value, float scale, float advance_factor) {
    char buf[16];
    int len = 0;
    if (value == 0) {
        buf[len++] = '0';
    } else {
        char rev[16];
        int rlen = 0;
        while (value > 0 && rlen < 15) {
            rev[rlen++] = (char)('0' + (value % 10u));
            value /= 10u;
        }
        for (int i = rlen - 1; i >= 0; --i) {
            buf[len++] = rev[i];
        }
    }

    float total_w = 0.0f;
    for (int i = 0; i < len; ++i) {
        int d = buf[i] - '0';
        float dw = (float)g_hud_tex[HUD_TEX_DIGIT_0 + d].draw_w * scale;
        total_w += (i + 1 < len) ? (dw * advance_factor) : dw;
    }
    return total_w;
}

static void draw_hud_number(
    uint32_t value,
    float x, float y, float scale, float advance_factor,
    float r, float g, float b, float a
) {
    char buf[16];
    int len = 0;
    if (value == 0) {
        buf[len++] = '0';
    } else {
        char rev[16];
        int rlen = 0;
        while (value > 0 && rlen < 15) {
            rev[rlen++] = (char)('0' + (value % 10u));
            value /= 10u;
        }
        for (int i = rlen - 1; i >= 0; --i) {
            buf[len++] = rev[i];
        }
    }

    float cur_x = x;
    for (int i = 0; i < len; ++i) {
        int d = buf[i] - '0';
        HudTexId tid = (HudTexId)(HUD_TEX_DIGIT_0 + d);
        draw_hud_tex_scaled(tid, cur_x, y, scale, r, g, b, a);
        cur_x += (float)g_hud_tex[tid].draw_w * scale * advance_factor;
    }
}

static HudTexId difficulty_name_tex(DifficultyLevel level) {
    switch (level) {
        case DIFFICULTY_EASY:   return HUD_TEX_DIFF_EASY;
        case DIFFICULTY_NORMAL: return HUD_TEX_DIFF_NORMAL;
        case DIFFICULTY_HARD:   return HUD_TEX_DIFF_HARD;
        case DIFFICULTY_HELL:   return HUD_TEX_DIFF_HELL;
        default:                return HUD_TEX_DIFF_NORMAL;
    }
}

static HudTexId difficulty_desc_tex(DifficultyLevel level) {
    switch (level) {
        case DIFFICULTY_EASY:   return HUD_TEX_DIFF_DESC_EASY;
        case DIFFICULTY_NORMAL: return HUD_TEX_DIFF_DESC_NORMAL;
        case DIFFICULTY_HARD:   return HUD_TEX_DIFF_DESC_HARD;
        case DIFFICULTY_HELL:   return HUD_TEX_DIFF_DESC_HELL;
        default:                return HUD_TEX_DIFF_DESC_NORMAL;
    }
}

static void difficulty_accent_color(DifficultyLevel level, float *r, float *g, float *b) {
    switch (level) {
        case DIFFICULTY_EASY:   *r = 0.42f; *g = 0.90f; *b = 0.56f; break;
        case DIFFICULTY_NORMAL: *r = 1.00f; *g = 0.84f; *b = 0.34f; break;
        case DIFFICULTY_HARD:   *r = 1.00f; *g = 0.48f; *b = 0.16f; break;
        case DIFFICULTY_HELL:   *r = 1.00f; *g = 0.18f; *b = 0.28f; break;
        default:                *r = 1.00f; *g = 0.84f; *b = 0.34f; break;
    }
}

static void render_top_left_panel(const GameState *state) {
    const float px = 38.0f;
    const float py = 30.0f;
    const float pw = 680.0f;
    const float ph = 224.0f;
    const float cut = 34.0f;
    const uint32_t stage_clear_kills = game_get_difficulty_config(state->difficulty).kill_goal;

    /* 1. 漆黑戰旗底板 + 暗紅內襯 + 金邊角飾 */
    draw_chamfer_panel(px + 6.0f, py + 6.0f, pw, ph, cut, 0.02f, 0.01f, 0.01f, 0.55f);
    draw_chamfer_panel(px, py, pw, ph, cut, 0.06f, 0.04f, 0.04f, 0.84f);
    /* 頂部暗赤霞色漸層飾條 */
    draw_slanted_bar(px + 2.0f, py + 2.0f, pw - 6.0f, 6.0f, 0.0f,
                     0.62f, 0.08f, 0.06f, 0.95f,
                     0.92f, 0.65f, 0.20f, 0.85f);
    draw_gold_corner_frame(px, py, pw, ph, cut, 1.0f);

    /* 2. 左上角遊戲標題「虎牢關・無雙呂布」與赤金菱形印記 */
    glDisable(GL_TEXTURE_2D);
    glColor4f(0.82f, 0.14f, 0.10f, 0.95f);
    glBegin(GL_POLYGON);
    glVertex2f(px + 26.0f, py + 28.0f);
    glVertex2f(px + 37.0f, py + 39.0f);
    glVertex2f(px + 26.0f, py + 50.0f);
    glVertex2f(px + 15.0f, py + 39.0f);
    glEnd();
    glColor4f(1.0f, 0.84f, 0.34f, 0.95f);
    glLineWidth(1.5f);
    glBegin(GL_LINE_LOOP);
    glVertex2f(px + 26.0f, py + 28.0f);
    glVertex2f(px + 37.0f, py + 39.0f);
    glVertex2f(px + 26.0f, py + 50.0f);
    glVertex2f(px + 15.0f, py + 39.0f);
    glEnd();
    glLineWidth(1.0f);

    draw_hud_tex_scaled(HUD_TEX_TITLE, px + 44.0f, py + 12.0f, 0.94f, 1.0f, 0.86f, 0.36f, 1.0f);

    /* 標題下方燙金分隔線 */
    draw_slanted_bar(px + 20.0f, py + 72.0f, pw - 66.0f, 2.0f, 0.0f,
                     0.95f, 0.76f, 0.28f, 0.90f,
                     0.55f, 0.10f, 0.08f, 0.25f);

    /* 3. 目前難度印章（點擊可切換）與模式印章（手動遊玩／自動展示） */
    {
        float dr, dg, db;
        difficulty_accent_color(state->difficulty, &dr, &dg, &db);
        float mx = engine_input_get_hud_mouse_x();
        float my = engine_input_get_hud_mouse_y();
        bool hover_diff = engine_input_point_in_rect(mx, my,
            HUD_BADGE_DIFF_X, HUD_BADGE_DIFF_Y, HUD_BADGE_DIFF_W, HUD_BADGE_DIFF_H);
        float boost = hover_diff ? 0.16f : 0.0f;
        draw_slanted_bar(HUD_BADGE_DIFF_X, HUD_BADGE_DIFF_Y, HUD_BADGE_DIFF_W, HUD_BADGE_DIFF_H, 8.0f,
                         0.12f + dr * 0.24f + boost, 0.05f + dg * 0.14f + boost * 0.6f, 0.05f + db * 0.14f + boost * 0.4f, 0.94f,
                         0.06f + dr * 0.14f + boost, 0.03f + dg * 0.08f + boost * 0.4f, 0.03f + db * 0.08f + boost * 0.3f, 0.94f);
        draw_slanted_outline(HUD_BADGE_DIFF_X, HUD_BADGE_DIFF_Y, HUD_BADGE_DIFF_W, HUD_BADGE_DIFF_H, 8.0f,
                             hover_diff ? 2.4f : 1.6f, dr, dg, db, 0.95f);
        HudTexId dtex = difficulty_name_tex(state->difficulty);
        float dscale = 0.48f;
        float dw = (float)g_hud_tex[dtex].draw_w * dscale;
        float dh = (float)g_hud_tex[dtex].draw_h * dscale;
        draw_hud_tex_scaled(dtex,
                            HUD_BADGE_DIFF_X + (HUD_BADGE_DIFF_W - dw) * 0.5f + 4.0f,
                            HUD_BADGE_DIFF_Y + (HUD_BADGE_DIFF_H - dh) * 0.5f,
                            dscale, dr, dg, db, 1.0f);
    }

    bool is_auto = (state->mode == GAME_MODE_AUTO_DEMO);
    float badge_x = px + 498.0f;
    float badge_y = py + 22.0f;
    float badge_w = 136.0f;
    float badge_h = 38.0f;
    float mode_glow = g_hud_anim.mode_flash;
    float auto_pulse = is_auto ? (0.5f + 0.5f * sinf(g_hud_anim.time * 4.2f)) : 0.0f;

    if (is_auto) {
        draw_slanted_bar(badge_x, badge_y, badge_w, badge_h, 8.0f,
                         0.44f + 0.25f * mode_glow, 0.24f + 0.20f * auto_pulse, 0.04f, 0.92f,
                         0.24f + 0.25f * mode_glow, 0.12f + 0.10f * auto_pulse, 0.03f, 0.92f);
        draw_slanted_outline(badge_x, badge_y, badge_w, badge_h, 8.0f, 1.8f,
                             1.0f, 0.84f, 0.34f, 0.95f);
        float tw = (float)g_hud_tex[HUD_TEX_MODE_AUTO].draw_w * 0.88f;
        float th = (float)g_hud_tex[HUD_TEX_MODE_AUTO].draw_h * 0.88f;
        draw_hud_tex_scaled(HUD_TEX_MODE_AUTO,
                            badge_x + (badge_w - tw) * 0.5f + 4.0f,
                            badge_y + (badge_h - th) * 0.5f,
                            0.88f, 1.0f, 0.92f, 0.55f, 1.0f);
    } else {
        draw_slanted_bar(badge_x, badge_y, badge_w, badge_h, 8.0f,
                         0.46f + 0.25f * mode_glow, 0.07f, 0.06f, 0.92f,
                         0.22f + 0.20f * mode_glow, 0.03f, 0.03f, 0.92f);
        draw_slanted_outline(badge_x, badge_y, badge_w, badge_h, 8.0f, 1.8f,
                             0.92f, 0.72f, 0.26f, 0.92f);
        float tw = (float)g_hud_tex[HUD_TEX_MODE_MANUAL].draw_w * 0.88f;
        float th = (float)g_hud_tex[HUD_TEX_MODE_MANUAL].draw_h * 0.88f;
        draw_hud_tex_scaled(HUD_TEX_MODE_MANUAL,
                            badge_x + (badge_w - tw) * 0.5f + 4.0f,
                            badge_y + (badge_h - th) * 0.5f,
                            0.88f, 1.0f, 0.92f, 0.78f, 1.0f);
    }

    /* 4. 呂布生命條（黑槽 + 延遲金紅扣血殘影 + 鮮赤主血條 + 金色刻度） */
    float bar_x = px + 24.0f;
    float bar_w = 588.0f;
    float hp_label_y = py + 78.0f;
    float hp_bar_y = py + 112.0f;
    float hp_bar_h = 22.0f;
    float slant = 10.0f;

    draw_hud_tex_scaled(HUD_TEX_LUBU_HP, bar_x, hp_label_y, 0.86f, 1.0f, 0.90f, 0.74f, 1.0f);

    /* 右側顯示精確血量數值 */
    uint32_t cur_hp_int = (uint32_t)(fmaxf(0.0f, state->player.hp) + 0.5f);
    uint32_t max_hp_int = (uint32_t)(((state->player.max_hp > 0.0f) ? state->player.max_hp : 100.0f) + 0.5f);
    float num_scale = 0.24f;
    float max_w = measure_number_width(max_hp_int, num_scale, 0.78f);
    float slash_w = (float)g_hud_tex[HUD_TEX_SLASH_SEP].draw_w * 0.78f;
    float cur_w = measure_number_width(cur_hp_int, num_scale, 0.78f);
    float hp_num_right = bar_x + bar_w + slant;
    float hp_num_y = hp_label_y + 2.0f;

    draw_hud_number(max_hp_int, hp_num_right - max_w, hp_num_y, num_scale, 0.78f,
                    0.82f, 0.72f, 0.54f, 0.92f);
    draw_hud_tex_scaled(HUD_TEX_SLASH_SEP, hp_num_right - max_w - slash_w, hp_label_y + 1.0f, 0.78f,
                        0.82f, 0.65f, 0.30f, 0.85f);
    draw_hud_number(cur_hp_int, hp_num_right - max_w - slash_w - cur_w, hp_num_y, num_scale, 0.78f,
                    1.0f, 0.92f, 0.75f, 1.0f);

    draw_slanted_bar(bar_x, hp_bar_y, bar_w, hp_bar_h, slant,
                     0.09f, 0.03f, 0.03f, 0.95f,
                     0.04f, 0.02f, 0.02f, 0.95f);

    if (g_hud_anim.hp_trail > g_hud_anim.hp_display + 0.002f) {
        draw_slanted_bar(bar_x + 2.0f, hp_bar_y + 2.0f, (bar_w - 4.0f) * g_hud_anim.hp_trail, hp_bar_h - 4.0f, slant,
                         0.85f, 0.56f, 0.14f, 0.90f,
                         1.0f, 0.78f, 0.28f, 0.90f);
    }

    if (g_hud_anim.hp_display > 0.002f) {
        float fill_w = (bar_w - 4.0f) * g_hud_anim.hp_display;
        draw_slanted_bar(bar_x + 2.0f, hp_bar_y + 2.0f, fill_w, hp_bar_h - 4.0f, slant,
                         0.54f, 0.05f, 0.05f, 0.98f,
                         0.94f, 0.18f, 0.12f, 0.98f);
        /* 血條上半高光 */
        draw_slanted_bar(bar_x + 2.0f, hp_bar_y + 2.0f, fill_w, (hp_bar_h - 4.0f) * 0.38f, slant,
                         1.0f, 0.45f, 0.30f, 0.36f,
                         1.0f, 0.65f, 0.40f, 0.24f);
    }

    /* 生命條金色區段刻度 */
    glDisable(GL_TEXTURE_2D);
    glColor4f(0.10f, 0.04f, 0.04f, 0.55f);
    glLineWidth(1.5f);
    glBegin(GL_LINES);
    for (int seg = 1; seg < 4; ++seg) {
        float sx = bar_x + bar_w * ((float)seg * 0.25f);
        glVertex2f(sx + slant, hp_bar_y + 2.0f);
        glVertex2f(sx, hp_bar_y + hp_bar_h - 2.0f);
    }
    glEnd();
    draw_slanted_outline(bar_x, hp_bar_y, bar_w, hp_bar_h, slant, 1.8f,
                         0.90f, 0.70f, 0.26f, 0.95f);

    /* 5. 無雙／炎爆能量條（熔金炎浪漸層 + 流動火光 + 滿格脈衝） */
    float ult_label_y = py + 144.0f;
    float ult_bar_y = py + 178.0f;
    float ult_bar_h = 18.0f;
    bool ult_full = (g_hud_anim.ult_display >= 0.995f);
    float full_pulse = ult_full ? (0.5f + 0.5f * sinf(g_hud_anim.time * 6.5f)) : 0.0f;

    draw_hud_tex_scaled(HUD_TEX_ULT_LABEL, bar_x, ult_label_y, 0.84f,
                        1.0f, 0.84f, 0.36f, 1.0f);

    if (ult_full) {
        draw_hud_tex_scaled(HUD_TEX_ULT_READY, bar_x + 150.0f, ult_label_y + 1.0f, 0.84f,
                            1.0f, 0.55f + 0.45f * full_pulse, 0.16f + 0.30f * full_pulse, 1.0f);
    }

    /* 右下擊破數（擊破 XXX / 目標） */
    float goal_num_w = measure_number_width(stage_clear_kills, 0.22f, 0.78f);
    float kill_slash_w = (float)g_hud_tex[HUD_TEX_SLASH_SEP].draw_w * 0.72f;
    float kills_num_w = measure_number_width(state->combat.kill_count, 0.24f, 0.78f);
    float kills_lbl_w = (float)g_hud_tex[HUD_TEX_KILLS_LABEL].draw_w * 0.82f;
    float total_kills_w = kills_lbl_w + 4.0f + kills_num_w + kill_slash_w + goal_num_w;
    float kx = hp_num_right - total_kills_w;
    draw_hud_tex_scaled(HUD_TEX_KILLS_LABEL, kx, ult_label_y + 1.0f, 0.82f, 0.92f, 0.72f, 0.32f, 0.95f);
    kx += kills_lbl_w + 4.0f;
    draw_hud_number(state->combat.kill_count, kx, ult_label_y + 2.0f, 0.24f, 0.78f, 1.0f, 0.88f, 0.44f, 1.0f);
    kx += kills_num_w;
    draw_hud_tex_scaled(HUD_TEX_SLASH_SEP, kx, ult_label_y + 2.0f, 0.72f, 0.78f, 0.62f, 0.32f, 0.85f);
    kx += kill_slash_w;
    draw_hud_number(stage_clear_kills, kx, ult_label_y + 3.0f, 0.22f, 0.78f, 0.88f, 0.74f, 0.44f, 0.85f);

    if (ult_full) {
        /* 滿格炎爆外發光光暈 */
        draw_slanted_bar(bar_x - 3.0f, ult_bar_y - 3.0f, bar_w + 6.0f, ult_bar_h + 6.0f, slant,
                         1.0f, 0.48f, 0.08f, 0.18f + 0.26f * full_pulse,
                         1.0f, 0.86f, 0.22f, 0.22f + 0.30f * full_pulse);
    }

    draw_slanted_bar(bar_x, ult_bar_y, bar_w, ult_bar_h, slant,
                     0.08f, 0.05f, 0.02f, 0.95f,
                     0.04f, 0.02f, 0.01f, 0.95f);

    if (g_hud_anim.ult_display > 0.002f) {
        float fill_w = (bar_w - 4.0f) * g_hud_anim.ult_display;
        draw_slanted_bar(bar_x + 2.0f, ult_bar_y + 2.0f, fill_w, ult_bar_h - 4.0f, slant,
                         0.76f, 0.22f, 0.04f, 0.98f,
                         1.0f, 0.78f + 0.16f * full_pulse, 0.18f + 0.14f * full_pulse, 0.98f);

        /* 動態流光掃過能量條 */
        float sweep = fmodf(g_hud_anim.time * 0.65f, 1.35f) - 0.15f;
        float sx = bar_x + 2.0f + fill_w * sweep;
        float sw = fminf(68.0f, fill_w * 0.32f);
        if (sx > bar_x + 2.0f && sx + sw < bar_x + 2.0f + fill_w) {
            draw_slanted_bar(sx, ult_bar_y + 2.0f, sw, ult_bar_h - 4.0f, slant,
                             1.0f, 0.95f, 0.62f, 0.0f,
                             1.0f, 0.95f, 0.68f, 0.48f);
        }
    }

    draw_slanted_outline(bar_x, ult_bar_y, bar_w, ult_bar_h, slant, 1.6f,
                         ult_full ? 1.0f : 0.86f,
                         ult_full ? (0.82f + 0.18f * full_pulse) : 0.66f,
                         ult_full ? 0.30f : 0.22f,
                         0.95f);
}

static void render_countdown_timer(const GameState *state) {
    const float limit = game_get_difficulty_config(state->difficulty).time_limit_sec;
    float rem = clampf(limit - state->elapsed_time, 0.0f, limit);
    uint32_t total_sec = (uint32_t)ceilf(rem - 1e-4f);
    if (rem <= 0.0f) {
        total_sec = 0u;
    }
    uint32_t mins = total_sec / 60u;
    uint32_t secs = total_sec % 60u;
    float ratio = (limit > 0.1f) ? clampf(rem / limit, 0.0f, 1.0f) : 0.0f;

    bool urgent = (rem <= 30.0f);
    bool critical = (rem <= 10.0f);
    float pulse = urgent ? (0.5f + 0.5f * sinf(g_hud_anim.time * (critical ? 11.0f : 6.0f))) : 0.0f;

    const float pw = 252.0f;
    const float ph = 104.0f;
    const float px = (HUD_VIRTUAL_W - pw) * 0.5f;
    const float py = 28.0f;
    const float cut = 20.0f;

    /* 1. 頂部中央黑紅金軍令計時牌 */
    draw_chamfer_panel(px + 5.0f, py + 5.0f, pw, ph, cut, 0.02f, 0.01f, 0.01f, 0.55f);
    draw_chamfer_panel(px, py, pw, ph, cut,
                       urgent ? (0.14f + 0.14f * pulse) : 0.06f,
                       0.03f, 0.03f, 0.88f);
    draw_slanted_bar(px + 2.0f, py + 2.0f, pw - 6.0f, 5.0f, 0.0f,
                     urgent ? 0.95f : 0.62f,
                     urgent ? (0.16f + 0.24f * pulse) : 0.08f,
                     0.06f, 0.95f,
                     1.0f, urgent ? 0.45f : 0.72f, 0.22f, 0.90f);
    draw_gold_corner_frame(px, py, pw, ph, cut, 1.0f);

    /* 2. 「破關限時」標題 */
    float lbl_scale = 0.82f;
    float lbl_w = (float)g_hud_tex[HUD_TEX_TIMER_LABEL].draw_w * lbl_scale;
    draw_hud_tex_scaled(HUD_TEX_TIMER_LABEL,
                        px + (pw - lbl_w) * 0.5f - 4.0f, py + 8.0f,
                        lbl_scale,
                        1.0f,
                        urgent ? (0.52f + 0.36f * pulse) : 0.86f,
                        urgent ? 0.32f : 0.48f,
                        0.96f);

    /* 3. 等寬 MM:SS 倒數數字（02:30 -> 00:00 不抖動） */
    float d_scale = critical ? (0.44f + 0.03f * pulse) : 0.44f;
    float cell_w = (float)g_hud_tex[HUD_TEX_DIGIT_0].draw_w * d_scale * 0.74f;
    float colon_scale = d_scale * 1.12f;
    float colon_w = (float)g_hud_tex[HUD_TEX_COLON_SEP].draw_w * colon_scale * 0.72f;
    float total_w = cell_w * 4.0f + colon_w;
    float start_x = px + (pw - total_w) * 0.5f - 4.0f;
    float num_y = py + 31.0f;

    float nr = 1.0f;
    float ng = urgent ? (0.24f + 0.52f * pulse) : 0.90f;
    float nb = urgent ? (0.16f + 0.24f * pulse) : 0.42f;

    int digits[4] = {
        (int)((mins / 10u) % 10u),
        (int)(mins % 10u),
        (int)((secs / 10u) % 10u),
        (int)(secs % 10u)
    };
    float cx = start_x;
    for (int i = 0; i < 4; ++i) {
        if (i == 2) {
            float cw = (float)g_hud_tex[HUD_TEX_COLON_SEP].draw_w * colon_scale;
            draw_hud_tex_scaled(HUD_TEX_COLON_SEP,
                                cx + (colon_w - cw) * 0.5f, num_y + 2.0f,
                                colon_scale, nr, ng, nb, 0.95f);
            cx += colon_w;
        }
        HudTexId tid = (HudTexId)(HUD_TEX_DIGIT_0 + digits[i]);
        float dw = (float)g_hud_tex[tid].draw_w * d_scale;
        draw_hud_tex_scaled(tid, cx + (cell_w - dw) * 0.5f, num_y, d_scale, nr, ng, nb, 1.0f);
        cx += cell_w;
    }

    /* 4. 底部沙漏倒數進度條 */
    float bx = px + 18.0f;
    float by = py + ph - 18.0f;
    float bw = pw - 46.0f;
    float bh = 8.0f;
    draw_slanted_bar(bx, by, bw, bh, 5.0f,
                     0.08f, 0.03f, 0.03f, 0.92f,
                     0.04f, 0.02f, 0.02f, 0.92f);
    if (ratio > 0.003f) {
        draw_slanted_bar(bx + 1.0f, by + 1.0f, (bw - 2.0f) * ratio, bh - 2.0f, 5.0f,
                         urgent ? 0.85f : 0.74f,
                         urgent ? 0.10f : 0.26f,
                         0.06f, 0.98f,
                         1.0f,
                         urgent ? (0.30f + 0.45f * pulse) : 0.84f,
                         urgent ? 0.14f : 0.28f,
                         0.98f);
    }
    draw_slanted_outline(bx, by, bw, bh, 5.0f, 1.3f,
                         urgent ? 1.0f : 0.88f,
                         urgent ? (0.35f + 0.40f * pulse) : 0.68f,
                         0.24f, 0.92f);
}

static void render_low_hp_vignette(void) {
    if (g_hud_anim.low_hp_pulse <= 0.01f) {
        return;
    }

    float wave = 0.55f + 0.45f * sinf(g_hud_anim.time * 5.2f);
    float edge_a = clampf(g_hud_anim.low_hp_pulse * (0.20f + 0.22f * wave), 0.0f, 0.48f);
    const float border_x = 120.0f;
    const float border_y = 85.0f;

    glDisable(GL_TEXTURE_2D);
    glBegin(GL_QUADS);
    /* 上緣赤紅警示光暈 */
    glColor4f(0.58f, 0.02f, 0.02f, edge_a);
    glVertex2f(0.0f, 0.0f);
    glVertex2f(HUD_VIRTUAL_W, 0.0f);
    glColor4f(0.58f, 0.02f, 0.02f, 0.0f);
    glVertex2f(HUD_VIRTUAL_W, border_y);
    glVertex2f(0.0f, border_y);

    /* 下緣赤紅警示光暈 */
    glColor4f(0.58f, 0.02f, 0.02f, 0.0f);
    glVertex2f(0.0f, HUD_VIRTUAL_H - border_y);
    glVertex2f(HUD_VIRTUAL_W, HUD_VIRTUAL_H - border_y);
    glColor4f(0.58f, 0.02f, 0.02f, edge_a);
    glVertex2f(HUD_VIRTUAL_W, HUD_VIRTUAL_H);
    glVertex2f(0.0f, HUD_VIRTUAL_H);

    /* 左緣赤紅警示光暈 */
    glColor4f(0.58f, 0.02f, 0.02f, edge_a * 0.85f);
    glVertex2f(0.0f, 0.0f);
    glColor4f(0.58f, 0.02f, 0.02f, 0.0f);
    glVertex2f(border_x, 0.0f);
    glVertex2f(border_x, HUD_VIRTUAL_H);
    glColor4f(0.58f, 0.02f, 0.02f, edge_a * 0.85f);
    glVertex2f(0.0f, HUD_VIRTUAL_H);

    /* 右緣赤紅警示光暈 */
    glColor4f(0.58f, 0.02f, 0.02f, 0.0f);
    glVertex2f(HUD_VIRTUAL_W - border_x, 0.0f);
    glColor4f(0.58f, 0.02f, 0.02f, edge_a * 0.85f);
    glVertex2f(HUD_VIRTUAL_W, 0.0f);
    glVertex2f(HUD_VIRTUAL_W, HUD_VIRTUAL_H);
    glColor4f(0.58f, 0.02f, 0.02f, 0.0f);
    glVertex2f(HUD_VIRTUAL_W - border_x, HUD_VIRTUAL_H);
    glEnd();
}

static void render_combo_panel(const GameState *state) {
    float alpha = g_hud_anim.combo_alpha;
    uint32_t combo = g_hud_anim.displayed_combo;
    if (alpha <= 0.005f || combo == 0) {
        return;
    }

    const float right_anchor = HUD_VIRTUAL_W - 64.0f;
    const float base_center_y = 372.0f;
    const float base_scale = 1.38f;
    const float anim_scale = base_scale * g_hud_anim.combo_scale;
    const float flash = g_hud_anim.combo_flash;

    /* 依據連擊段數提升帝王金／赤炎金色階 */
    float tier_glow = 0.0f;
    float r_num = 1.0f;
    float g_num = 0.86f;
    float b_num = 0.30f;
    if (combo >= 30u) {
        float fire_wave = 0.5f + 0.5f * sinf(g_hud_anim.time * 8.0f);
        tier_glow = 0.45f + 0.25f * fire_wave;
        r_num = 1.0f;
        g_num = 0.72f + 0.22f * fire_wave;
        b_num = 0.16f + 0.20f * fire_wave;
    } else if (combo >= 10u) {
        tier_glow = 0.26f;
        r_num = 1.0f;
        g_num = 0.82f;
        b_num = 0.22f;
    }

    /* 命中瞬間向亮金白爆閃 */
    r_num = clampf(r_num + flash * 0.20f, 0.0f, 1.0f);
    g_num = clampf(g_num + flash * 0.16f, 0.0f, 1.0f);
    b_num = clampf(b_num + flash * 0.48f, 0.0f, 1.0f);

    float base_num_w = measure_number_width(combo, base_scale, 0.72f);
    float base_num_h = (float)g_hud_tex[HUD_TEX_DIGIT_0].draw_h * base_scale;
    float scaled_num_w = measure_number_width(combo, anim_scale, 0.72f);
    float scaled_num_h = (float)g_hud_tex[HUD_TEX_DIGIT_0].draw_h * anim_scale;

    /* 1. 右側墨黑赤紅刀鋒緞帶底襯（向左漸隱） */
    float ribbon_w = fmaxf(290.0f, base_num_w + 110.0f);
    float ribbon_x = right_anchor - ribbon_w;
    float ribbon_y = base_center_y - base_num_h * 0.52f;
    float ribbon_h = base_num_h + 76.0f;

    glDisable(GL_TEXTURE_2D);
    glBegin(GL_QUADS);
    glColor4f(0.05f, 0.02f, 0.02f, 0.0f);
    glVertex2f(ribbon_x + 28.0f, ribbon_y);
    glColor4f(0.10f + 0.28f * flash, 0.03f + 0.05f * flash, 0.03f, 0.78f * alpha);
    glVertex2f(right_anchor + 24.0f, ribbon_y);
    glColor4f(0.18f + 0.25f * flash, 0.04f, 0.03f, 0.82f * alpha);
    glVertex2f(right_anchor + 6.0f, ribbon_y + ribbon_h);
    glColor4f(0.05f, 0.02f, 0.02f, 0.0f);
    glVertex2f(ribbon_x, ribbon_y + ribbon_h);
    glEnd();

    /* 上下赤金刀鋒裝飾線 */
    draw_slanted_bar(ribbon_x + 36.0f, ribbon_y + 2.0f, ribbon_w - 18.0f, 3.0f, 0.0f,
                     0.75f, 0.14f, 0.08f, 0.0f,
                     1.0f, 0.82f + 0.15f * flash, 0.28f + 0.30f * flash, 0.92f * alpha);
    draw_slanted_bar(ribbon_x + 12.0f, ribbon_y + ribbon_h - 4.0f, ribbon_w - 8.0f, 3.0f, 0.0f,
                     0.75f, 0.14f, 0.08f, 0.0f,
                     0.92f, 0.22f + 0.40f * flash, 0.10f, 0.92f * alpha);

    /* 2. 以靜止中心點為基準進行放大跳動繪製，避免數字偏移晃動 */
    float center_x = right_anchor - base_num_w * 0.5f;
    float num_x = center_x - scaled_num_w * 0.5f;
    float num_y = base_center_y - scaled_num_h * 0.5f - 8.0f;

    /* 命中金光殘影／高連擊赤金光暈 */
    float halo_a = (flash * 0.55f + tier_glow * 0.42f) * alpha;
    if (halo_a > 0.01f) {
        float halo_scale = anim_scale * (1.06f + 0.10f * flash);
        float halo_w = measure_number_width(combo, halo_scale, 0.72f);
        float halo_h = (float)g_hud_tex[HUD_TEX_DIGIT_0].draw_h * halo_scale;
        draw_hud_number(
            combo,
            center_x - halo_w * 0.5f,
            base_center_y - halo_h * 0.5f - 8.0f,
            halo_scale,
            0.72f,
            1.0f, 0.52f + 0.35f * flash, 0.10f,
            halo_a
        );
    }

    /* 主體大型金色連擊數字 */
    draw_hud_number(combo, num_x, num_y, anim_scale, 0.72f, r_num, g_num, b_num, alpha);

    /* 3. 「連擊」書法金字標籤與剩餘連擊倒數條 */
    float lbl_scale = 0.96f + 0.10f * flash;
    float lbl_w = (float)g_hud_tex[HUD_TEX_COMBO_LABEL].draw_w * lbl_scale;
    float lbl_x = right_anchor - lbl_w - 4.0f;
    float lbl_y = base_center_y + base_num_h * 0.36f;

    draw_hud_tex_scaled(HUD_TEX_COMBO_LABEL, lbl_x, lbl_y, lbl_scale,
                        1.0f, 0.84f + 0.12f * flash, 0.34f + 0.20f * flash, alpha);

    float timer_w = fmaxf(165.0f, ribbon_w * 0.62f);
    float timer_h = 8.0f;
    float timer_x = right_anchor - timer_w;
    float timer_y = lbl_y + (float)g_hud_tex[HUD_TEX_COMBO_LABEL].draw_h * 0.96f + 4.0f;
    float timer_ratio = (state->combat.combo_count > 0 && g_hud_anim.combo_timer_peak > 0.001f)
        ? clampf(state->combat.combo_reset_timer / g_hud_anim.combo_timer_peak, 0.0f, 1.0f)
        : 0.0f;

    draw_slanted_bar(timer_x, timer_y, timer_w, timer_h, 6.0f,
                     0.08f, 0.03f, 0.03f, 0.85f * alpha,
                     0.04f, 0.02f, 0.02f, 0.85f * alpha);
    if (timer_ratio > 0.005f) {
        draw_slanted_bar(timer_x + 1.0f, timer_y + 1.0f, (timer_w - 2.0f) * timer_ratio, timer_h - 2.0f, 6.0f,
                         0.82f, 0.16f, 0.08f, 0.95f * alpha,
                         1.0f, 0.84f, 0.28f, 0.98f * alpha);
    }
    draw_slanted_outline(timer_x, timer_y, timer_w, timer_h, 6.0f, 1.2f,
                         0.90f, 0.70f, 0.24f, 0.85f * alpha);
}

static void render_difficulty_menu(const GameState *state) {
    float pulse = 0.5f + 0.5f * sinf(g_hud_anim.time * 4.2f);
    float mx = engine_input_get_hud_mouse_x();
    float my = engine_input_get_hud_mouse_y();

    /* 1. 半透明古戰場暮色暗幕 */
    glDisable(GL_TEXTURE_2D);
    glBegin(GL_QUADS);
    glColor4f(0.04f, 0.02f, 0.02f, 0.68f);
    glVertex2f(0.0f, 0.0f);
    glVertex2f(HUD_VIRTUAL_W, 0.0f);
    glColor4f(0.11f, 0.03f, 0.02f, 0.82f);
    glVertex2f(HUD_VIRTUAL_W, HUD_VIRTUAL_H);
    glVertex2f(0.0f, HUD_VIRTUAL_H);
    glEnd();

    /* 2. 中央黑紅金軍令底板 */
    const float card_w = 1140.0f;
    const float card_h = 680.0f;
    const float card_x = (HUD_VIRTUAL_W - card_w) * 0.5f;
    const float card_y = (HUD_VIRTUAL_H - card_h) * 0.5f;

    draw_chamfer_panel(card_x + 8.0f, card_y + 8.0f, card_w, card_h, 44.0f,
                       0.02f, 0.01f, 0.01f, 0.55f);
    draw_chamfer_panel(card_x, card_y, card_w, card_h, 44.0f,
                       0.06f, 0.03f, 0.03f, 0.92f);
    draw_slanted_bar(card_x + 24.0f, card_y + 16.0f, card_w - 64.0f, 6.0f, 0.0f,
                     0.72f, 0.10f, 0.06f, 0.96f,
                     1.0f, 0.84f, 0.28f, 0.96f);
    draw_gold_corner_frame(card_x, card_y, card_w, card_h, 44.0f, 1.0f);

    /* 3. 主標題「虎牢關・無雙呂布」與副標「選擇戰場難度」 */
    {
        float tscale = 1.24f;
        float tw = (float)g_hud_tex[HUD_TEX_TITLE].draw_w * tscale;
        draw_hud_tex_scaled(HUD_TEX_TITLE,
                            (HUD_VIRTUAL_W - tw) * 0.5f, card_y + 30.0f,
                            tscale, 1.0f, 0.86f, 0.34f, 1.0f);

        float sw = (float)g_hud_tex[HUD_TEX_DIFF_MENU_TITLE].draw_w * 0.92f;
        draw_hud_tex_scaled(HUD_TEX_DIFF_MENU_TITLE,
                            (HUD_VIRTUAL_W - sw) * 0.5f, card_y + 104.0f,
                            0.92f, 0.98f, 0.90f, 0.72f, 0.96f);
    }

    draw_slanted_bar(card_x + 90.0f, card_y + 162.0f, card_w - 180.0f, 2.0f, 0.0f,
                     0.70f, 0.14f, 0.08f, 0.35f,
                     1.0f, 0.80f, 0.30f, 0.92f);

    /* 4. 四階難度 2x2 可點擊戰旗卡片（簡單／一般／困難／地獄） */
    for (int tier = 0; tier < DIFFICULTY_COUNT; ++tier) {
        DifficultyLevel lvl = (DifficultyLevel)tier;
        float bx = hud_diff_card_x(tier);
        float by = hud_diff_card_y(tier);
        float bw = HUD_DIFF_CARD_W;
        float bh = HUD_DIFF_CARD_H;
        bool hovered = engine_input_point_in_rect(mx, my, bx, by, bw, bh);
        bool selected = (state->difficulty == lvl);

        float ar, ag, ab;
        difficulty_accent_color(lvl, &ar, &ag, &ab);

        float hi = hovered ? 0.24f : (selected ? 0.12f : 0.0f);
        draw_slanted_bar(bx, by, bw, bh, 12.0f,
                         0.10f + ar * (0.20f + hi),
                         0.04f + ag * (0.12f + hi * 0.7f),
                         0.04f + ab * (0.12f + hi * 0.5f),
                         0.94f,
                         0.05f + ar * (0.12f + hi * 0.8f),
                         0.02f + ag * (0.06f + hi * 0.5f),
                         0.02f + ab * (0.06f + hi * 0.4f),
                         0.94f);
        draw_slanted_outline(bx, by, bw, bh, 12.0f,
                             hovered ? 3.4f : (selected ? 2.4f : 1.6f),
                             ar, ag, ab, hovered ? 1.0f : (selected ? 0.95f : 0.75f));

        /* 頂部難度色條 */
        draw_slanted_bar(bx + 18.0f, by + 10.0f, bw - 36.0f, 4.0f, 4.0f,
                         ar, ag, ab, hovered ? 0.98f : 0.78f,
                         ar * 0.6f, ag * 0.6f, ab * 0.6f, 0.25f);

        /* 難度大字標題 */
        HudTexId name_id = difficulty_name_tex(lvl);
        float nscale = hovered ? 1.06f : 1.0f;
        float nw = (float)g_hud_tex[name_id].draw_w * nscale;
        draw_hud_tex_scaled(name_id,
                            bx + (bw - nw) * 0.5f + 6.0f,
                            by + 20.0f,
                            nscale, ar, ag, ab, 1.0f);

        /* 難度完整數值說明（擊殺目標／士兵血量／士兵攻擊／無雙累積速度） */
        HudTexId desc_id = difficulty_desc_tex(lvl);
        float dscale = 0.88f;
        float dw = (float)g_hud_tex[desc_id].draw_w * dscale;
        if (dw > bw - 26.0f) {
            dscale *= (bw - 26.0f) / dw;
            dw = (float)g_hud_tex[desc_id].draw_w * dscale;
        }
        draw_hud_tex_scaled(desc_id,
                            bx + (bw - dw) * 0.5f + 4.0f,
                            by + 104.0f,
                            dscale,
                            hovered ? 1.0f : 0.94f,
                            hovered ? 0.96f : 0.88f,
                            hovered ? 0.82f : 0.72f,
                            0.98f);
    }

    /* 5. 底部快捷鍵操作提示 */
    {
        float hw = (float)g_hud_tex[HUD_TEX_DIFF_MENU_HINT].draw_w * 0.95f;
        draw_hud_tex_scaled(HUD_TEX_DIFF_MENU_HINT,
                            (HUD_VIRTUAL_W - hw) * 0.5f,
                            card_y + card_h - 62.0f,
                            0.95f, 0.96f, 0.86f, 0.60f, 0.65f + 0.30f * pulse);
    }
}

static void render_end_screen(const GameState *state) {
    bool timed_out = game_is_timed_out(state);
    bool defeated = game_is_defeated(state);
    bool victorious = (!defeated && game_is_victorious(state));
    float a = g_hud_anim.end_overlay_alpha;
    if ((!defeated && !victorious) || a <= 0.005f) {
        return;
    }

    float ease = 1.0f - (1.0f - a) * (1.0f - a);
    float pulse = 0.5f + 0.5f * sinf(g_hud_anim.time * 4.5f);

    /* 1. 全螢幕暗幕（勝利為黑金暮色，敗北為墨黑血紅） */
    glDisable(GL_TEXTURE_2D);
    glBegin(GL_QUADS);
    if (victorious) {
        glColor4f(0.06f, 0.03f, 0.01f, 0.76f * ease);
        glVertex2f(0.0f, 0.0f);
        glVertex2f(HUD_VIRTUAL_W, 0.0f);
        glColor4f(0.14f, 0.05f, 0.02f, 0.84f * ease);
        glVertex2f(HUD_VIRTUAL_W, HUD_VIRTUAL_H);
        glVertex2f(0.0f, HUD_VIRTUAL_H);
    } else {
        glColor4f(0.09f, 0.01f, 0.01f, 0.80f * ease);
        glVertex2f(0.0f, 0.0f);
        glVertex2f(HUD_VIRTUAL_W, 0.0f);
        glColor4f(0.22f, 0.02f, 0.02f, 0.88f * ease);
        glVertex2f(HUD_VIRTUAL_W, HUD_VIRTUAL_H);
        glVertex2f(0.0f, HUD_VIRTUAL_H);
    }
    glEnd();

    /* 2. 中央黑紅金戰報儀仗底板 */
    const float card_w = 980.0f;
    const float card_h = 540.0f;
    const float card_x = (HUD_VIRTUAL_W - card_w) * 0.5f;
    const float card_y = (HUD_VIRTUAL_H - card_h) * 0.5f;

    draw_chamfer_panel(card_x, card_y, card_w, card_h, 42.0f,
                       0.06f, 0.03f, 0.03f, 0.92f * ease);
    draw_slanted_bar(card_x + 24.0f, card_y + 18.0f, card_w - 64.0f, 6.0f, 0.0f,
                     victorious ? 0.92f : 0.75f, victorious ? 0.68f : 0.08f, 0.12f, 0.95f * ease,
                     victorious ? 1.0f : 0.45f, victorious ? 0.90f : 0.05f, 0.25f, 0.95f * ease);
    draw_gold_corner_frame(card_x, card_y, card_w, card_h, 42.0f, ease);

    /* 3. 大型書法標題（破城大捷 / 力竭陣亡 / 逾時敗北） */
    bool show_timeout = (!victorious && state->player.hp > 0.0f && timed_out);
    HudTexId title_id = victorious ? HUD_TEX_VICTORY_TITLE :
                        (show_timeout ? HUD_TEX_TIMEOUT_TITLE : HUD_TEX_DEFEAT_TITLE);
    HudTexId sub_id = victorious ? HUD_TEX_VICTORY_SUB :
                      (show_timeout ? HUD_TEX_TIMEOUT_SUB : HUD_TEX_DEFEAT_SUB);
    float title_scale = (1.16f - 0.16f * ease) * 1.15f;
    float tw = (float)g_hud_tex[title_id].draw_w * title_scale;
    float th = (float)g_hud_tex[title_id].draw_h * title_scale;
    float tx = (HUD_VIRTUAL_W - tw) * 0.5f;
    float ty = card_y + 42.0f;

    if (victorious) {
        draw_hud_tex_scaled(title_id, tx, ty, title_scale,
                            1.0f, 0.84f + 0.12f * pulse, 0.28f + 0.18f * pulse, ease);
    } else {
        draw_hud_tex_scaled(title_id, tx, ty, title_scale,
                            0.96f, 0.16f + 0.08f * pulse, 0.12f, ease);
    }

    float sw = (float)g_hud_tex[sub_id].draw_w * 1.0f;
    float sx = (HUD_VIRTUAL_W - sw) * 0.5f;
    float sy = ty + th + 4.0f;
    draw_hud_tex_scaled(sub_id, sx, sy, 1.0f,
                        victorious ? 1.0f : 0.92f,
                        victorious ? 0.88f : 0.72f,
                        victorious ? 0.58f : 0.66f,
                        0.95f * ease);

    /* 4. 戰績統計列（擊破數 & 最高連擊） */
    float stats_y = card_y + 266.0f;
    float k_lbl_w = (float)g_hud_tex[HUD_TEX_KILLS_LABEL].draw_w * 1.25f;
    float k_num_w = measure_number_width(state->combat.kill_count, 0.42f, 0.78f);
    float k_total_w = k_lbl_w + 14.0f + k_num_w;
    float k_start_x = card_x + card_w * 0.28f - k_total_w * 0.5f;
    draw_hud_tex_scaled(HUD_TEX_KILLS_LABEL, k_start_x, stats_y + 10.0f, 1.25f,
                        0.95f, 0.78f, 0.40f, ease);
    draw_hud_number(state->combat.kill_count, k_start_x + k_lbl_w + 14.0f, stats_y,
                    0.42f, 0.78f, 1.0f, 0.90f, 0.42f, ease);

    float c_lbl_w = (float)g_hud_tex[HUD_TEX_MAX_COMBO_LABEL].draw_w * 1.0f;
    float c_num_w = measure_number_width(g_hud_anim.max_combo, 0.42f, 0.78f);
    float c_total_w = c_lbl_w + 14.0f + c_num_w;
    float c_start_x = card_x + card_w * 0.72f - c_total_w * 0.5f;
    draw_hud_tex_scaled(HUD_TEX_MAX_COMBO_LABEL, c_start_x, stats_y + 8.0f, 1.0f,
                        0.95f, 0.78f, 0.40f, ease);
    draw_hud_number(g_hud_anim.max_combo, c_start_x + c_lbl_w + 14.0f, stats_y,
                    0.42f, 0.78f, 1.0f, 0.84f, 0.30f, ease);

    /* 5. 可點擊按鈕：[ 重新開始 ]、[ 切換難度 ] 與 [ 離開遊戲 ] */
    float mx = engine_input_get_hud_mouse_x();
    float my = engine_input_get_hud_mouse_y();
    bool hover_restart = engine_input_point_in_rect(mx, my,
        HUD_BTN_RESTART_X, HUD_BTN_RESTART_Y, HUD_BTN_RESTART_W, HUD_BTN_RESTART_H);
    bool hover_diff = engine_input_point_in_rect(mx, my,
        HUD_BTN_DIFF_X, HUD_BTN_DIFF_Y, HUD_BTN_DIFF_W, HUD_BTN_DIFF_H);
    bool hover_quit = engine_input_point_in_rect(mx, my,
        HUD_BTN_QUIT_X, HUD_BTN_QUIT_Y, HUD_BTN_QUIT_W, HUD_BTN_QUIT_H);

    /* [ 重新開始 ] 按鈕（帝王金紅） */
    draw_slanted_bar(HUD_BTN_RESTART_X, HUD_BTN_RESTART_Y, HUD_BTN_RESTART_W, HUD_BTN_RESTART_H, 10.0f,
                     hover_restart ? 0.72f : 0.48f, hover_restart ? 0.22f : 0.08f, 0.05f, 0.96f * ease,
                     hover_restart ? 0.98f : 0.74f, hover_restart ? 0.56f : 0.24f, 0.08f, 0.96f * ease);
    draw_slanted_outline(HUD_BTN_RESTART_X, HUD_BTN_RESTART_Y, HUD_BTN_RESTART_W, HUD_BTN_RESTART_H, 10.0f,
                         hover_restart ? 3.2f : 2.0f,
                         1.0f, hover_restart ? 0.92f : 0.78f, hover_restart ? 0.46f : 0.26f, ease);
    {
        float bw = (float)g_hud_tex[HUD_TEX_BTN_RESTART].draw_w;
        float bh = (float)g_hud_tex[HUD_TEX_BTN_RESTART].draw_h;
        draw_hud_tex_scaled(HUD_TEX_BTN_RESTART,
            HUD_BTN_RESTART_X + (HUD_BTN_RESTART_W - bw) * 0.5f + 4.0f,
            HUD_BTN_RESTART_Y + (HUD_BTN_RESTART_H - bh) * 0.5f,
            1.0f, 1.0f, hover_restart ? 0.98f : 0.88f, hover_restart ? 0.75f : 0.45f, ease);
    }

    /* [ 切換難度 ] 按鈕（赤金戰旗） */
    draw_slanted_bar(HUD_BTN_DIFF_X, HUD_BTN_DIFF_Y, HUD_BTN_DIFF_W, HUD_BTN_DIFF_H, 10.0f,
                     hover_diff ? 0.52f : 0.28f, hover_diff ? 0.34f : 0.18f, hover_diff ? 0.08f : 0.05f, 0.96f * ease,
                     hover_diff ? 0.72f : 0.44f, hover_diff ? 0.48f : 0.26f, hover_diff ? 0.12f : 0.06f, 0.96f * ease);
    draw_slanted_outline(HUD_BTN_DIFF_X, HUD_BTN_DIFF_Y, HUD_BTN_DIFF_W, HUD_BTN_DIFF_H, 10.0f,
                         hover_diff ? 3.2f : 2.0f,
                         1.0f, hover_diff ? 0.92f : 0.76f, hover_diff ? 0.48f : 0.28f, ease);
    {
        float bw = (float)g_hud_tex[HUD_TEX_BTN_DIFF].draw_w;
        float bh = (float)g_hud_tex[HUD_TEX_BTN_DIFF].draw_h;
        draw_hud_tex_scaled(HUD_TEX_BTN_DIFF,
            HUD_BTN_DIFF_X + (HUD_BTN_DIFF_W - bw) * 0.5f + 4.0f,
            HUD_BTN_DIFF_Y + (HUD_BTN_DIFF_H - bh) * 0.5f,
            1.0f, 1.0f, hover_diff ? 0.96f : 0.86f, hover_diff ? 0.72f : 0.48f, ease);
    }

    /* [ 離開遊戲 ] 按鈕（墨黑暗金） */
    draw_slanted_bar(HUD_BTN_QUIT_X, HUD_BTN_QUIT_Y, HUD_BTN_QUIT_W, HUD_BTN_QUIT_H, 10.0f,
                     hover_quit ? 0.30f : 0.14f, hover_quit ? 0.09f : 0.06f, hover_quit ? 0.09f : 0.06f, 0.94f * ease,
                     hover_quit ? 0.44f : 0.22f, hover_quit ? 0.14f : 0.08f, hover_quit ? 0.12f : 0.08f, 0.94f * ease);
    draw_slanted_outline(HUD_BTN_QUIT_X, HUD_BTN_QUIT_Y, HUD_BTN_QUIT_W, HUD_BTN_QUIT_H, 10.0f,
                         hover_quit ? 2.8f : 1.8f,
                         hover_quit ? 0.95f : 0.72f, hover_quit ? 0.52f : 0.54f, hover_quit ? 0.32f : 0.24f, ease);
    {
        float bw = (float)g_hud_tex[HUD_TEX_BTN_QUIT].draw_w;
        float bh = (float)g_hud_tex[HUD_TEX_BTN_QUIT].draw_h;
        draw_hud_tex_scaled(HUD_TEX_BTN_QUIT,
            HUD_BTN_QUIT_X + (HUD_BTN_QUIT_W - bw) * 0.5f + 4.0f,
            HUD_BTN_QUIT_Y + (HUD_BTN_QUIT_H - bh) * 0.5f,
            1.0f, 0.95f, hover_quit ? 0.85f : 0.74f, hover_quit ? 0.70f : 0.58f, ease);
    }

    /* 6. 底部輔助提示 */
    float hw = (float)g_hud_tex[HUD_TEX_END_HINT].draw_w * 1.0f;
    float hx = (HUD_VIRTUAL_W - hw) * 0.5f;
    float hy = card_y + card_h - 46.0f;
    draw_hud_tex_scaled(HUD_TEX_END_HINT, hx, hy, 1.0f,
                        0.95f, 0.84f, 0.58f, (0.60f + 0.35f * pulse) * ease);
}

/* =========================================================================
 * 公開介面實作
 * ========================================================================= */

void ui_audio_init(void) {
    init_sfx_bank();
    init_audio_mixer();
    init_hud_textures();
    reset_hud_anim_state();
}

void ui_audio_play_sfx(SoundEffectId sfx) {
    if ((int)sfx < 0 || (int)sfx >= SFX_COUNT) {
        return;
    }
    if (!g_sfx_synthesized) {
        init_sfx_bank();
    }
    if (!g_mixer.device_open || !g_mixer.lock_ready) {
        return;
    }

    EnterCriticalSection(&g_mixer.lock);

    int slot = -1;
    uint32_t oldest_age = 0xFFFFFFFFu;
    int oldest_slot = 0;

    for (int i = 0; i < AUDIO_MAX_VOICES; ++i) {
        if (!g_mixer.voices[i].active) {
            slot = i;
            break;
        }
        if (g_mixer.voices[i].age < oldest_age) {
            oldest_age = g_mixer.voices[i].age;
            oldest_slot = i;
        }
    }
    if (slot < 0) {
        slot = oldest_slot;
    }

    /* 細微音高與立體聲偏擺變化，避免連續揮擊聽起來生硬重複 */
    float pitch_jitter = (sfx == SFX_WAR_DRUM || sfx == SFX_EXPLOSION) ? 0.03f : 0.07f;
    float pan = (sfx == SFX_WAR_DRUM || sfx == SFX_EXPLOSION)
        ? 0.0f
        : rng_next_signed(&g_mixer.rng) * 0.25f;
    float gain = g_sfx_bank[sfx].default_gain;

    AudioVoice *v = &g_mixer.voices[slot];
    v->active = true;
    v->sfx = sfx;
    v->pos = 0.0f;
    v->pitch = 1.0f + rng_next_signed(&g_mixer.rng) * pitch_jitter;
    v->gain_l = gain * (1.0f - fmaxf(0.0f, pan));
    v->gain_r = gain * (1.0f + fminf(0.0f, pan));
    v->age = ++g_mixer.voice_seq;

    LeaveCriticalSection(&g_mixer.lock);

    if (g_mixer.wake_event) {
        SetEvent(g_mixer.wake_event);
    }
}

void ui_audio_update(const GameState *state, float dt) {
    if (!state) {
        return;
    }

    /* HUD 動畫嚴格依據傳入 dt 計算，不受 combat.time_scale 慢動作影響 */
    float step = clampf(dt, 0.0f, 0.1f);
    float hp_ratio = compute_hp_ratio(state);
    float ult_ratio = compute_ult_ratio(state);

    if (!g_hud_anim.initialized) {
        reset_hud_anim_state();
        g_hud_anim.hp_display = hp_ratio;
        g_hud_anim.hp_trail = hp_ratio;
        g_hud_anim.ult_display = ult_ratio;
        g_hud_anim.prev_combo = state->combat.combo_count;
        g_hud_anim.displayed_combo = state->combat.combo_count;
        g_hud_anim.combo_alpha = (state->combat.combo_count > 0) ? 1.0f : 0.0f;
        g_hud_anim.prev_mode = state->mode;
        g_hud_anim.initialized = true;
    }

    g_hud_anim.time += step;

    /* 生命條與延遲扣血殘影平滑追蹤 */
    float hp_lerp = 1.0f - expf(-step * 14.0f);
    g_hud_anim.hp_display += (hp_ratio - g_hud_anim.hp_display) * hp_lerp;
    if (g_hud_anim.hp_trail < g_hud_anim.hp_display) {
        g_hud_anim.hp_trail = g_hud_anim.hp_display;
    } else {
        float trail_lerp = 1.0f - expf(-step * 3.2f);
        g_hud_anim.hp_trail += (g_hud_anim.hp_display - g_hud_anim.hp_trail) * trail_lerp;
    }

    /* 無雙／炎爆能量條平滑追蹤 */
    float ult_lerp = 1.0f - expf(-step * 10.0f);
    g_hud_anim.ult_display += (ult_ratio - g_hud_anim.ult_display) * ult_lerp;

    /* 模式切換閃光回饋 */
    if (state->mode != g_hud_anim.prev_mode) {
        g_hud_anim.prev_mode = state->mode;
        g_hud_anim.mode_flash = 1.0f;
    }
    g_hud_anim.mode_flash = fmaxf(0.0f, g_hud_anim.mode_flash - step * 2.8f);

    /* 重新開始對戰時同步歸零統計與結算畫面，並重啟戰場配樂開篇雷鼓 */
    bool defeated = (!state->difficulty_menu_open && game_is_defeated(state));
    bool victorious = (!state->difficulty_menu_open && !defeated && game_is_victorious(state));
    if (!defeated && !victorious &&
        state->combat.kill_count == 0u && state->combat.combo_count == 0u && state->elapsed_time < 0.25f) {
        if (g_hud_anim.end_overlay_alpha > 0.05f || g_hud_anim.max_combo > 0u || g_bgm.battle_outcome != 0) {
            InterlockedExchange(&g_bgm.restart_requested, 1);
        }
        g_hud_anim.max_combo = 0u;
        g_hud_anim.end_overlay_alpha = 0.0f;
    }

    /* 動態更新古戰場史詩配樂的激戰強度與勝負情緒轉折（過場動畫首幀即喚醒混音器切換樂章） */
    {
        int new_outcome = defeated ? -1 : (victorious ? 1 : 0);
        if (new_outcome != g_bgm.battle_outcome) {
            g_bgm.battle_outcome = new_outcome;
            if (g_mixer.wake_event) {
                SetEvent(g_mixer.wake_event);
            }
        }

        float combo_boost = clampf((float)state->combat.combo_count / 45.0f, 0.0f, 0.35f);
        float action_boost = (state->player.action == PLAYER_ULTIMATE_INFERNO) ? 0.30f :
                             ((state->player.action >= PLAYER_ATTACK_1) ? 0.16f : 0.0f);
        float crowd_boost = clampf((float)state->active_enemy_count / 180.0f, 0.0f, 0.15f);
        g_bgm.target_intensity = clampf(0.48f + combo_boost + action_boost + crowd_boost, 0.38f, 1.0f);
    }

    /* 連擊數增加時觸發彈性放大跳動動畫與金光爆閃 */
    uint32_t combo = state->combat.combo_count;
    if (combo > g_hud_anim.max_combo) {
        g_hud_anim.max_combo = combo;
    }
    if (combo > g_hud_anim.prev_combo) {
        g_hud_anim.displayed_combo = combo;
        g_hud_anim.combo_pop_time = 0.0f;
        g_hud_anim.combo_flash = 1.0f;
    } else if (combo > 0) {
        g_hud_anim.displayed_combo = combo;
    }
    g_hud_anim.prev_combo = combo;

    if (combo > 0) {
        g_hud_anim.combo_alpha = clampf(g_hud_anim.combo_alpha + step * 9.0f, 0.0f, 1.0f);
        if (state->combat.combo_reset_timer > g_hud_anim.combo_timer_peak) {
            g_hud_anim.combo_timer_peak = state->combat.combo_reset_timer;
        }
    } else {
        g_hud_anim.combo_alpha = clampf(g_hud_anim.combo_alpha - step * 2.4f, 0.0f, 1.0f);
    }

    g_hud_anim.combo_pop_time += step;
    float bounce = expf(-g_hud_anim.combo_pop_time * 9.5f)
                 * (0.58f * cosf(g_hud_anim.combo_pop_time * 18.0f) + 0.14f);
    g_hud_anim.combo_scale = 1.0f + fmaxf(-0.06f, bounce);
    g_hud_anim.combo_flash = fmaxf(0.0f, g_hud_anim.combo_flash - step * 4.5f);

    /* 瀕危低血量脈動強度（血量低於 30% 時啟動） */
    float target_low = (hp_ratio < 0.30f) ? ((0.30f - hp_ratio) / 0.30f) : 0.0f;
    g_hud_anim.low_hp_pulse += (target_low - g_hud_anim.low_hp_pulse) * (1.0f - expf(-step * 6.0f));

    /* 破關勝利 / 力竭陣亡結算畫面淡入動畫 */
    bool is_end = defeated || victorious;
    if (is_end) {
        g_hud_anim.end_overlay_alpha = clampf(g_hud_anim.end_overlay_alpha + step * 2.2f, 0.0f, 1.0f);
    } else {
        g_hud_anim.end_overlay_alpha = clampf(g_hud_anim.end_overlay_alpha - step * 4.0f, 0.0f, 1.0f);
    }
}

void ui_audio_render_hud(const GameState *state) {
    if (!state || wglGetCurrentContext() == NULL) {
        return;
    }

    if (!g_hud_baked) {
        init_hud_textures();
    } else {
        upload_hud_textures_if_ready();
    }

    /* 若外部 3D 渲染啟用了 GLSL Shader，暫時切換回固定管線繪製 2D HUD 後還原 */
    GLint prev_program = 0;
    if (g_gl_use_program != NULL) {
        glGetIntegerv(GL_CURRENT_PROGRAM, &prev_program);
        if (prev_program != 0) {
            g_gl_use_program(0);
        }
    }

    glPushAttrib(
        GL_ENABLE_BIT | GL_COLOR_BUFFER_BIT | GL_CURRENT_BIT |
        GL_TEXTURE_BIT | GL_LINE_BIT | GL_POLYGON_BIT
    );

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_LIGHTING);
    glDisable(GL_CULL_FACE);
    glDisable(GL_FOG);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);

    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glOrtho(0.0, (double)HUD_VIRTUAL_W, (double)HUD_VIRTUAL_H, 0.0, -1.0, 1.0);

    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();

    if (state->difficulty_menu_open) {
        render_difficulty_menu(state);
    } else {
        render_low_hp_vignette();
        render_top_left_panel(state);
        render_countdown_timer(state);
        render_combo_panel(state);
        render_end_screen(state);
    }

    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glMatrixMode(GL_MODELVIEW);

    glPopAttrib();

    if (g_gl_use_program != NULL && prev_program != 0) {
        g_gl_use_program((GLuint)prev_program);
    }
}

void ui_audio_shutdown(void) {
    shutdown_hud_textures();
    shutdown_audio_mixer();
    reset_hud_anim_state();
    g_gl_use_program = NULL;
    g_gl_procs_loaded = false;
}
