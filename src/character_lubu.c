/*
 * 虎牢關・無雙呂布 — 寫實人體比例與程序化材質貼圖版「呂布」3D 建模 (src/character_lubu.c)
 *
 * 寫實化核心設計：
 * 1. 真實八頭身武將人體比例（身高 1.86m，自然斜方肌溜肩、倒三角胸背收腰、修長大腿與小腿肚肌群、靈活雙節手臂與膝肘關節）。
 * 2. 連續焊接平滑人體網格（Welded Multi-Ring Skinning）：相鄰截面共用頂點與平均平滑法線，徹底消除積木／圓筒接縫感。
 * 3. 初始化階段烘焙 512x512 寫實材質與五官貼圖集（魚鱗金甲、玄鐵重甲、暗紋紅披風、獸面浮雕、寫實武將臉孔五官與寒鋼刃口），
 *    全程零外部圖檔、主迴圈零動態記憶體配置，並相容 HDR + ACES 色調映射不爆光。
 */

#include "character.h"
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <GL/gl.h>

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

#define LUBU_PI 3.14159265358979323846f
#define ATLAS_W 512
#define ATLAS_H 512
#define RING_SEGS 20

typedef struct {
    float height, lean, twist, arm, elbow, swing, tilt, stride, knee, flare;
} Pose;

/* 連續焊接截面定義：y 高度、cz 前後中心偏移、rx 左右半寬、rz 前後厚度、chest_sculpt 胸背肌肉起伏 */
typedef struct {
    float y;
    float cz;
    float rx;
    float rz;
    float sculpt;
    float v_tex;
} LoftRing;

static float wind_time = 0.0f;
static bool shadow_pass = false;

static GLuint s_atlas_tex = 0;
static bool s_atlas_ready = false;
static uint8_t s_atlas_pixels[ATLAS_W * ATLAS_H * 4];
static bool s_atlas_baked = false;

static float s_cos20[RING_SEGS + 1];
static float s_sin20[RING_SEGS + 1];
static bool s_trig_ready = false;

/* =========================================================================
 * 數學與程序化雜訊工具（用於烘焙寫實皮革、金屬魚鱗、織物與五官貼圖）
 * ========================================================================= */

static float clamp01(float v) {
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

static float smooth01(float t) {
    t = clamp01(t);
    return t * t * (3.0f - 2.0f * t);
}

static float hash2f(int x, int y) {
    uint32_t h = (uint32_t)(x * 374761393 + y * 668265263);
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= (h >> 16);
    return (float)(h & 0xFFFFu) / 65535.0f;
}

static float vnoise(float x, float y) {
    int ix = (int)floorf(x);
    int iy = (int)floorf(y);
    float fx = x - (float)ix;
    float fy = y - (float)iy;
    float ux = fx * fx * (3.0f - 2.0f * fx);
    float uy = fy * fy * (3.0f - 2.0f * fy);
    float a = hash2f(ix, iy);
    float b = hash2f(ix + 1, iy);
    float c = hash2f(ix, iy + 1);
    float d = hash2f(ix + 1, iy + 1);
    return a + (b - a) * ux + (c - a) * uy + (a - b - c + d) * ux * uy;
}

static float fbm(float x, float y) {
    return 0.55f * vnoise(x, y) + 0.30f * vnoise(x * 2.1f, y * 2.1f) + 0.15f * vnoise(x * 4.3f, y * 4.3f);
}

static void put_px(int x, int y, float r, float g, float b) {
    if (x < 0 || x >= ATLAS_W || y < 0 || y >= ATLAS_H) return;
    size_t idx = ((size_t)y * ATLAS_W + (size_t)x) * 4u;
    s_atlas_pixels[idx + 0] = (uint8_t)(clamp01(r) * 255.0f);
    s_atlas_pixels[idx + 1] = (uint8_t)(clamp01(g) * 255.0f);
    s_atlas_pixels[idx + 2] = (uint8_t)(clamp01(b) * 255.0f);
    s_atlas_pixels[idx + 3] = 255u;
}

/*
 * 512x512 寫實材質貼圖集分區（每格 256x256，留邊距防滲色）：
 * (0,0) [u:0.00..0.50, v:0.00..0.50] -> 寫實武將臉孔與頭頸膚質（含劍眉、深邃雙眼、鼻影、唇線、下顎鬍渣）
 * (1,0) [u:0.50..1.00, v:0.00..0.50] -> 鎏金魚鱗重甲（緊密立體圓弧魚鱗片、深色鱗縫 AO、古銅高光與鍛打紋）
 * (0,1) [u:0.00..0.50, v:0.50..1.00] -> 玄鐵札甲與黑金雕花皮革（拉絲黑鋼、甲片縫線、銅鉚釘與暗金鑲邊）
 * (1,1) [u:0.50..1.00, v:0.50..1.00] -> 上半：深紅暗紋錦緞披風與金邊；下半：寒鋼血槽刀刃與墨黑髮絲紋
 */
static void bake_lubu_atlas(void) {
    if (s_atlas_baked) return;

    /* 1. 左上 (0..255, 0..255)：寫實東方武將臉孔貼圖（u=0.25 為正臉中線 -Z） */
    for (int y = 0; y < 256; ++y) {
        float v = (float)y / 255.0f; /* 0=頸底, 1=頭頂 */
        for (int x = 0; x < 256; ++x) {
            float u = (float)x / 255.0f; /* 0.5=正臉中央, 0/1=後腦 */
            float dx = (u - 0.5f) * 2.0f; /* -1..1 */
            float adx = fabsf(dx);

            float pores = fbm(u * 42.0f, v * 42.0f) * 0.05f - 0.025f;
            /* 寫實亞洲武將健康暖膚色（帶臉頰血色、眼窩與下顎自然陰影） */
            float r = 0.76f + pores - 0.08f * adx * adx;
            float g = 0.56f + pores * 0.8f - 0.07f * adx * adx;
            float b = 0.44f + pores * 0.6f - 0.05f * adx * adx;

            /* 頸部與下顎下方自然環境遮蔽陰影 */
            if (v < 0.24f) {
                float neck_sh = smooth01((0.24f - v) / 0.14f) * 0.22f;
                r -= neck_sh * 0.9f; g -= neck_sh * 0.85f; b -= neck_sh * 0.8f;
            }

            /* 臉頰微紅與顴骨高光 */
            float cheek = expf(-((adx - 0.22f) * (adx - 0.22f) / 0.012f + (v - 0.50f) * (v - 0.50f) / 0.010f));
            r += cheek * 0.05f; g -= cheek * 0.01f;

            /* 鼻樑高光、鼻翼陰影與鼻孔 */
            float bridge = expf(-(dx * dx / 0.0022f + (v - 0.53f) * (v - 0.53f) / 0.014f));
            r += bridge * 0.09f; g += bridge * 0.08f; b += bridge * 0.07f;
            float nostril = expf(-((adx - 0.038f) * (adx - 0.038f) / 0.00045f + (v - 0.44f) * (v - 0.44f) / 0.0005f));
            r *= (1.0f - 0.62f * nostril); g *= (1.0f - 0.65f * nostril); b *= (1.0f - 0.65f * nostril);

            /* 眼窩深邃陰影 */
            float socket = expf(-((adx - 0.155f) * (adx - 0.155f) / 0.0065f + (v - 0.595f) * (v - 0.595f) / 0.0028f));
            r -= socket * 0.16f; g -= socket * 0.15f; b -= socket * 0.13f;

            /* 寫實杏眼（眼白、深棕黑虹膜、眼神高光點、上下眼瞼線） */
            float ex = (adx - 0.155f) / 0.068f;
            float ey = (v - 0.592f) / 0.023f;
            float eye_d = ex * ex + ey * ey;
            if (eye_d < 1.0f) {
                float lid = smooth01((1.0f - eye_d) * 3.2f);
                float sr = 0.86f, sg = 0.83f, sb = 0.80f;
                /* 虹膜與瞳孔 */
                float ix = (adx - 0.148f) / 0.032f;
                float iy = (v - 0.594f) / 0.021f;
                float iris_d = ix * ix + iy * iy;
                if (iris_d < 1.0f) {
                    sr = 0.13f; sg = 0.09f; sb = 0.07f;
                    if (iris_d < 0.35f) { sr = 0.04f; sg = 0.03f; sb = 0.03f; }
                    /* 眼神反光點 */
                    float hl = expf(-((adx - 0.138f) * (adx - 0.138f) / 0.00008f + (v - 0.601f) * (v - 0.601f) / 0.00008f));
                    sr += hl * 0.85f; sg += hl * 0.85f; sb += hl * 0.85f;
                }
                /* 上眼線陰影 */
                if (ey > 0.45f) { sr *= 0.35f; sg *= 0.30f; sb *= 0.28f; }
                r = r * (1.0f - lid) + sr * lid;
                g = g * (1.0f - lid) + sg * lid;
                b = b * (1.0f - lid) + sb * lid;
            }

            /* 飛揚寫實毛流劍眉（眉頭濃、眉尾斜飛漸細，絕非方塊） */
            float bx = adx - 0.065f;
            if (bx > -0.02f && bx < 0.21f) {
                float brow_curve = 0.635f + bx * 0.23f - bx * bx * 0.25f;
                float bw = 0.019f * (1.0f - clamp01(bx / 0.22f) * 0.65f);
                float bd = fabsf(v - brow_curve) / fmaxf(0.003f, bw);
                if (bd < 1.3f) {
                    float hair_strands = 0.75f + 0.25f * sinf((adx * 190.0f) + (v * 90.0f));
                    float bm = smooth01(1.25f - bd) * smooth01((bx + 0.02f) / 0.03f) * hair_strands;
                    r = r * (1.0f - bm * 0.88f) + 0.06f * bm;
                    g = g * (1.0f - bm * 0.88f) + 0.05f * bm;
                    b = b * (1.0f - bm * 0.88f) + 0.05f * bm;
                }
            }

            /* 人中、寫實雙唇與下巴青黑鬍渣陰影 */
            float lip_w = 0.095f;
            if (adx < lip_w) {
                float lx = adx / lip_w;
                float upper_y = 0.365f + 0.010f * cosf(lx * LUBU_PI) - 0.005f * expf(-lx * lx * 18.0f);
                float lower_y = 0.340f + 0.012f * lx * lx;
                if (v < upper_y + 0.016f && v > lower_y - 0.014f) {
                    float lm = smooth01(1.0f - lx * lx);
                    float seam = expf(-(v - 0.354f) * (v - 0.354f) / 0.00003f);
                    float lr_c = 0.56f - 0.32f * seam;
                    float lg_c = 0.33f - 0.22f * seam;
                    float lb_c = 0.29f - 0.20f * seam;
                    r = r * (1.0f - lm * 0.78f) + lr_c * lm * 0.78f;
                    g = g * (1.0f - lm * 0.78f) + lg_c * lm * 0.78f;
                    b = b * (1.0f - lm * 0.78f) + lb_c * lm * 0.78f;
                }
            }
            /* 下顎淡淡剛毅鬍渣質感 */
            if (v > 0.22f && v < 0.40f && adx < 0.36f) {
                float beard_zone = smooth01(1.0f - fabsf(v - 0.28f) / 0.11f) * smooth01(1.0f - adx / 0.36f);
                float grain = vnoise(u * 140.0f, v * 140.0f);
                float stubble = beard_zone * 0.14f * grain;
                r -= stubble; g -= stubble * 0.9f; b -= stubble * 0.75f;
            }

            /* 髮際線、兩鬢與後腦墨黑髮絲（自然過渡） */
            float hairline = 0.76f - 0.10f * adx * adx + 0.03f * expf(-dx * dx * 30.0f);
            bool side_hair = (adx > 0.44f && v > 0.32f);
            bool temple_burn = (adx > 0.35f && adx <= 0.45f && v > 0.46f);
            if (v > hairline || side_hair || temple_burn) {
                float strands = fbm(u * 95.0f, v * 24.0f);
                float hm = 1.0f;
                if (!side_hair && !temple_burn) hm = smooth01((v - hairline) / 0.04f);
                float hr = 0.07f + 0.06f * strands;
                float hg = 0.06f + 0.05f * strands;
                float hb = 0.08f + 0.06f * strands;
                r = r * (1.0f - hm) + hr * hm;
                g = g * (1.0f - hm) + hg * hm;
                b = b * (1.0f - hm) + hb * hm;
            }

            put_px(x, y, r, g, b);
        }
    }

    /* 2. 右上 (256..511, 0..255)：寫實古銅鎏金魚鱗甲（沉穩金屬光澤，絕不刺眼卡通黃） */
    for (int y = 0; y < 256; ++y) {
        float v = (float)y / 255.0f;
        for (int x = 0; x < 256; ++x) {
            float u = (float)x / 255.0f;
            float cols = 10.0f, rows = 12.0f;
            float ry = v * rows;
            int row = (int)floorf(ry);
            float fy = ry - (float)row;
            float rx = u * cols + ((row & 1) ? 0.5f : 0.0f);
            float fx = (rx - floorf(rx)) - 0.5f; /* -0.5..0.5 */

            /* 圓弧魚鱗甲片高度場與邊緣深縫 AO */
            float arch = fy + 0.55f * fx * fx * 2.2f;
            float edge = fminf(arch, 1.08f - arch);
            float ao = smooth01(edge / 0.22f);
            float bevel = clamp01(1.0f - fabsf(fx) * 1.4f) * (0.65f + 0.35f * sinf(fy * LUBU_PI));
            float hammer = fbm(u * 64.0f, v * 64.0f) * 0.10f;

            float lum = (0.22f + 0.72f * ao * bevel + hammer);
            float r = lum * 0.84f;
            float g = lum * 0.64f;
            float b = lum * 0.27f;
            /* 鱗片頂點微金屬高光 */
            float spec = powf(clamp01(bevel * ao), 4.0f) * 0.22f;
            put_px(256 + x, y, r + spec, g + spec * 0.9f, b + spec * 0.6f);
        }
    }

    /* 3. 左下 (0..255, 256..511)：玄鐵拉絲重甲＋札甲縫線＋古銅鉚釘與金邊 */
    for (int y = 0; y < 256; ++y) {
        float v = (float)y / 255.0f;
        for (int x = 0; x < 256; ++x) {
            float u = (float)x / 255.0f;
            float brush = fbm(u * 90.0f, v * 18.0f) * 0.06f;
            float wear = fbm(u * 22.0f, v * 22.0f) * 0.05f;

            /* 橫向札甲層疊甲葉陰影 */
            float band = fmodf(v * 6.0f, 1.0f);
            float seam = smooth01(band / 0.14f) * smooth01((1.0f - band) / 0.08f);

            float base = (0.12f + brush + wear) * (0.45f + 0.55f * seam);
            float r = base * 0.95f;
            float g = base * 1.00f;
            float b = base * 1.18f;

            /* 上下邊緣古銅金鑲邊 */
            if (v < 0.07f || v > 0.93f) {
                float gm = 0.65f + 0.25f * brush * 10.0f;
                r = 0.70f * gm; g = 0.52f * gm; b = 0.22f * gm;
            } else {
                /* 規律古銅鉚釘 */
                float rx = fmodf(u * 8.0f, 1.0f) - 0.5f;
                float ry = band - 0.5f;
                float rd = sqrtf(rx * rx + ry * ry);
                if (rd < 0.11f) {
                    float dome = clamp01(1.0f - rd / 0.11f);
                    r = 0.58f * (0.4f + dome);
                    g = 0.44f * (0.4f + dome);
                    b = 0.20f * (0.4f + dome);
                }
            }
            put_px(x, 256 + y, r, g, b);
        }
    }

    /* 4. 右下 (256..511, 256..511)：上半 (y:0..127) 深紅暗紋錦緞披風；下半 (y:128..255) 寒鋼血槽刃口 */
    for (int y = 0; y < 128; ++y) {
        float v = (float)y / 127.0f;
        for (int x = 0; x < 256; ++x) {
            float u = (float)x / 255.0f;
            float weave = 0.03f * sinf(u * 220.0f) * sinf(v * 220.0f);
            float damask = 0.05f * sinf(u * 28.0f + sinf(v * 18.0f)) * cosf(v * 24.0f);
            float fold = 0.85f + 0.15f * cosf(u * 18.0f);
            float r = (0.50f + damask + weave) * fold;
            float g = (0.08f + weave * 0.3f) * fold;
            float b = (0.10f + weave * 0.3f) * fold;

            /* 披風底擺與側邊暗金刺繡回紋 */
            if (v > 0.88f || u < 0.05f || u > 0.95f) {
                float pat = 0.75f + 0.25f * sinf(u * 90.0f) * cosf(v * 90.0f);
                r = 0.68f * pat; g = 0.50f * pat; b = 0.20f * pat;
            }
            put_px(256 + x, 256 + y, r, g, b);
        }
    }
    for (int y = 128; y < 256; ++y) {
        float v = (float)(y - 128) / 127.0f;
        for (int x = 0; x < 256; ++x) {
            float u = (float)x / 255.0f; /* 0=刃脊/血槽, 1=開鋒寒鋼白刃 */
            float grain = fbm(u * 40.0f, v * 120.0f) * 0.06f;
            float fuller = (u < 0.28f) ? (0.48f + 0.3f * (u / 0.28f)) : (0.76f + 0.20f * smooth01((u - 0.65f) / 0.35f));
            float s = clamp01(fuller + grain);
            put_px(256 + x, 256 + y, s * 0.90f, s * 0.93f, s * 0.98f);
        }
    }

    s_atlas_baked = true;
}

static void ensure_trig_and_atlas(void) {
    if (!s_trig_ready) {
        for (int i = 0; i <= RING_SEGS; ++i) {
            float a = (2.0f * LUBU_PI * (float)i) / (float)RING_SEGS;
            s_cos20[i] = cosf(a);
            s_sin20[i] = sinf(a);
        }
        s_trig_ready = true;
    }
    if (!s_atlas_baked) {
        bake_lubu_atlas();
    }
    if (!s_atlas_ready && wglGetCurrentContext() != NULL) {
        glGenTextures(1, &s_atlas_tex);
        glBindTexture(GL_TEXTURE_2D, s_atlas_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, ATLAS_W, ATLAS_H, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, s_atlas_pixels);
        glBindTexture(GL_TEXTURE_2D, 0);
        s_atlas_ready = true;
    }
}

/* =========================================================================
 * 動作關鍵幀插值（保持與戰鬥判定完全同步）
 * ========================================================================= */

static Pose tween(Pose a, Pose b, float t) {
    t = t * t * (3.0f - 2.0f * t);
#define MIX(f) a.f += (b.f - a.f) * t
    MIX(height); MIX(lean); MIX(twist); MIX(arm); MIX(elbow);
    MIX(swing); MIX(tilt); MIX(stride); MIX(knee); MIX(flare);
#undef MIX
    return a;
}

static Pose sample_pose(const PlayerState *p) {
    static const Pose rest = {0, 2, -8, 12, 28, -14, -25, 6, 10, 0};
    static const Pose run[] = {
        {-.05f, 16, -16, -24, 55, -12, -58,  42, 18, 1},
        { .04f, 12,   0,   8, 52,   0, -50,   0, 48, 1},
        {-.05f, 16,  16,  40, 42,  12, -45, -42, 70, 1},
        { .04f, 12,   0,   8, 52,   0, -50,   0, 12, 1},
        {-.05f, 16, -16, -24, 55, -12, -58,  42, 18, 1}
    };
    static const struct { float seconds; Pose keys[3]; } attacks[] = {
        {.46f, {{-.09f,  6, -55, -34, 55, -44,  -65, 22, 29, .5f},
                {-.04f, 18,  16,  67, 14,   3,  -88, 33, 36, 1.0f},
                {-.08f, 12,  49,  38, 35,  62,  -74, 23, 25, .7f}}},
        {.52f, {{-.11f, 14,  46,  32, 50,  60, -110, 24, 37, .6f},
                {-.03f,  8, -14,  72, 10,  -5,  -80, 34, 30, 1.0f},
                { .02f, -7, -56,  48, 44, -55,  -35, 18, 21, .8f}}},
        {.68f, {{ .08f,-18, -36, 132, 26, -14,   35, 12, 10, .5f},
                {-.16f, 32,  20,  60, 10,   0, -114, 42, 48, 1.0f},
                {-.19f, 30,  28,  34, 22,  12, -120, 36, 54, .8f}}},
        {1.50f,{{-.22f, 24, -62, -35, 56, -60,  -78, 30, 66, .8f},
                { .84f,-14, 122, 136, 22,  20,   14, 43, 62, 1.5f},
                {-.21f, 34, 360,  52, 14,   0, -121, 38, 62, 1.4f}}}
    };

    float t = fmaxf(0.0f, p->action_timer);
    if (p->action == PLAYER_RUN) {
        float frame = fmodf(t * 7.5f, 4.0f);
        int i = (int)frame;
        return tween(run[i], run[i + 1], frame - (float)i);
    }
    if (p->action >= PLAYER_ATTACK_1 && p->action <= PLAYER_ULTIMATE_INFERNO) {
        int index = p->action - PLAYER_ATTACK_1;
        const Pose *k = attacks[index].keys;
        t /= attacks[index].seconds;
        if (t < .28f) return tween(rest, k[0], t / .28f);
        if (t < .52f) return tween(k[0], k[1], (t - .28f) / .24f);
        if (t < .74f) return tween(k[1], k[2], (t - .52f) / .22f);
        Pose end = rest;
        if (p->action == PLAYER_ULTIMATE_INFERNO) end.twist += 360.0f;
        return tween(k[2], end, fminf(1.0f, (t - .74f) / .26f));
    }

    Pose breath = rest;
    breath.height = .018f;
    breath.lean = -1.0f;
    breath.elbow += 4.5f;
    return tween(rest, breath, .5f - .5f * cosf(t * 2.6f));
}

/* =========================================================================
 * 寫實連續焊接人體曲面網格產生器（Welded Anatomical Mesh Lofting）
 * ========================================================================= */

static void tint3f(float r, float g, float b) {
    if (shadow_pass) return;
    glColor3f(r, g, b);
}

/* 根據角度計算人體胸背／鼻樑自然解剖起伏，而非死板正圓柱 */
static void eval_ring_point(const LoftRing *rg, int idx, float *ox, float *oy, float *oz) {
    float c = s_cos20[idx]; /* +X 右, -X 左 */
    float s = s_sin20[idx]; /* -Z 前臉/前胸 (s = -1 at idx=15), +Z 後背 (s = +1 at idx=5) */

    float rx = rg->rx;
    float rz = rg->rz;

    if (rg->sculpt > 0.0f) {
        /* 胸大肌雙峰微隆起與脊椎中溝微內收（真實人體軀幹橫截面） */
        float front = fmaxf(0.0f, -s);
        float pec = front * front * (0.5f + 0.5f * sinf(fabsf(c) * LUBU_PI)) * 0.022f * rg->sculpt;
        float spine = fmaxf(0.0f, s) * expf(-c * c * 10.0f) * 0.012f * rg->sculpt;
        rz += pec - spine;
    } else if (rg->sculpt < 0.0f) {
        /* 頭部 3D 鼻樑立體突起與下巴輪廓（配合五官貼圖） */
        float nose_amt = -rg->sculpt;
        float front = fmaxf(0.0f, -s);
        float nose = powf(front, 8.0f) * expf(-c * c * 28.0f) * 0.024f * nose_amt;
        float brow = powf(front, 4.0f) * 0.006f * nose_amt;
        rz += nose + brow;
    }

    *ox = c * rx;
    *oy = rg->y;
    *oz = rg->cz + s * rz;
}

/* 繪製多節完全焊接的連續人體部位，相鄰環共用平滑平均法線，支援材質分區 UV 映射 */
static void draw_welded_loft(
    const LoftRing *rings, int count,
    float u0, float u1, float v0, float v1,
    bool face_uv_mode,
    float tr, float tg, float tb
) {
    float px[12][RING_SEGS + 1];
    float py[12][RING_SEGS + 1];
    float pz[12][RING_SEGS + 1];
    float nx[12][RING_SEGS + 1];
    float ny[12][RING_SEGS + 1];
    float nz[12][RING_SEGS + 1];

    if (count < 2 || count > 12) return;
    tint3f(tr, tg, tb);

    for (int r = 0; r < count; ++r) {
        for (int i = 0; i <= RING_SEGS; ++i) {
            eval_ring_point(&rings[r], i, &px[r][i], &py[r][i], &pz[r][i]);
        }
    }

    /* 計算每個焊接頂點的連續平滑法線（由前後環切線與圓周切線外積得出真實曲面法線） */
    for (int r = 0; r < count; ++r) {
        int r_prev = (r > 0) ? (r - 1) : 0;
        int r_next = (r + 1 < count) ? (r + 1) : (count - 1);
        for (int i = 0; i < RING_SEGS; ++i) {
            int i_prev = (i + RING_SEGS - 1) % RING_SEGS;
            int i_next = (i + 1) % RING_SEGS;

            float tx = px[r][i_next] - px[r][i_prev];
            float ty = py[r][i_next] - py[r][i_prev];
            float tz = pz[r][i_next] - pz[r][i_prev];

            float vx = px[r_next][i] - px[r_prev][i];
            float vy = py[r_next][i] - py[r_prev][i];
            float vz = pz[r_next][i] - pz[r_prev][i];

            /* 外積 V x T 指向外側 */
            float cx = vy * tz - vz * ty;
            float cy = vz * tx - vx * tz;
            float cz = vx * ty - vy * tx;
            float len = sqrtf(cx * cx + cy * cy + cz * cz);
            if (len > 1e-6f) {
                nx[r][i] = cx / len;
                ny[r][i] = cy / len;
                nz[r][i] = cz / len;
            } else {
                nx[r][i] = s_cos20[i];
                ny[r][i] = 0.0f;
                nz[r][i] = s_sin20[i];
            }
        }
        nx[r][RING_SEGS] = nx[r][0];
        ny[r][RING_SEGS] = ny[r][0];
        nz[r][RING_SEGS] = nz[r][0];
    }

    for (int r = 0; r < count - 1; ++r) {
        float tv0 = v0 + (v1 - v0) * rings[r].v_tex;
        float tv1 = v0 + (v1 - v0) * rings[r + 1].v_tex;

        glBegin(GL_QUAD_STRIP);
        for (int i = 0; i <= RING_SEGS; ++i) {
            float frac = (float)i / (float)RING_SEGS;
            float tu;
            if (face_uv_mode) {
                /* 讓正面半圓 (-90..+90 度, angle_from_front = -0.25..+0.25) 展開對應完整五官寬度，雙眼間距自然寫實 */
                float angle_from_front = (frac - 0.75f);
                if (angle_from_front >  0.5f) angle_from_front -= 1.0f;
                if (angle_from_front < -0.5f) angle_from_front += 1.0f;
                float face_u = clamp01(0.5f + angle_from_front * 1.75f);
                tu = u0 + (u1 - u0) * face_u;
            } else {
                float wrap = 1.0f - fabsf(frac * 2.0f - 1.0f);
                tu = u0 + (u1 - u0) * wrap;
            }

            glNormal3f(nx[r][i], ny[r][i], nz[r][i]);
            glTexCoord2f(tu, tv0);
            glVertex3f(px[r][i], py[r][i], pz[r][i]);

            glNormal3f(nx[r + 1][i], ny[r + 1][i], nz[r + 1][i]);
            glTexCoord2f(tu, tv1);
            glVertex3f(px[r + 1][i], py[r + 1][i], pz[r + 1][i]);
        }
        glEnd();
    }
}

/* 貼合人體曲率的帶紋理曲面甲片（前檔鱗甲、翼形側裙甲、曲面護脛、肩甲葉） */
static void draw_textured_armor_shell(
    float y0, float y1,
    float rx0, float rz0, float rx1, float rz1,
    float ang_center, float ang_half,
    float flare_bottom,
    float u0, float u1, float v0, float v1,
    float tr, float tg, float tb
) {
    const int segs = 10;
    tint3f(tr, tg, tb);
    glBegin(GL_QUAD_STRIP);
    for (int i = 0; i <= segs; ++i) {
        float f = (float)i / (float)segs;
        float a = ang_center + (f - 0.5f) * (2.0f * ang_half);
        float ca = cosf(a), sa = sinf(a);
        float tu = u0 + (u1 - u0) * f;

        glNormal3f(ca, 0.14f + flare_bottom * 0.5f, sa);
        glTexCoord2f(tu, v0);
        glVertex3f(ca * (rx0 + flare_bottom), y0, sa * (rz0 + flare_bottom));

        glTexCoord2f(tu, v1);
        glVertex3f(ca * rx1, y1, sa * rz1);
    }
    glEnd();
}

/* =========================================================================
 * 寫實版方天畫戟（寒鋼開鋒血槽月牙刃＋龍首銅箍＋細緻絲穗紅纓＋鐵木長桿）
 * ========================================================================= */

static void draw_realistic_halberd(void) {
    /* 鐵木長桿與寫實銅金箍節 */
    static const LoftRing shaft[] = {
        {-1.12f, 0.0f, 0.004f, 0.004f, 0.0f, 0.0f},
        {-1.02f, 0.0f, 0.022f, 0.022f, 0.0f, 0.08f},
        { 0.00f, 0.0f, 0.020f, 0.020f, 0.0f, 0.50f},
        { 1.18f, 0.0f, 0.021f, 0.021f, 0.0f, 0.92f},
        { 1.32f, 0.0f, 0.036f, 0.032f, 0.0f, 1.00f}
    };
    draw_welded_loft(shaft, 5, 0.02f, 0.48f, 0.52f, 0.98f, false, 0.75f, 0.72f, 0.70f);

    /* 絲質垂墜紅纓與鎏金龍吞口 */
    static const LoftRing tassel[] = {
        {1.02f, 0.0f, 0.068f, 0.068f, 0.0f, 0.85f},
        {1.15f, 0.0f, 0.044f, 0.044f, 0.0f, 0.50f},
        {1.28f, 0.0f, 0.028f, 0.028f, 0.0f, 0.10f},
        {1.38f, 0.0f, 0.048f, 0.038f, 0.0f, 0.02f}
    };
    draw_welded_loft(tassel, 4, 0.52f, 0.98f, 0.52f, 0.73f, false, 0.95f, 0.85f, 0.85f);

    /* 中央菱形開鋒寒鋼矛尖（帶血槽材質 UV） */
    tint3f(0.95f, 0.96f, 1.0f);
    float tip_y0 = 1.36f, tip_y1 = 1.94f;
    float wx = 0.052f, tz = 0.018f;
    float bx[4] = {-wx, 0.0f, wx, 0.0f};
    float bz[4] = {0.0f, -tz, 0.0f, tz};
    for (int i = 0; i < 4; ++i) {
        int j = (i + 1) & 3;
        glBegin(GL_TRIANGLES);
        glNormal3f(bx[i] + bx[j], 0.15f, (bz[i] + bz[j]) * 3.0f);
        glTexCoord2f((i & 1) ? 0.52f : 0.98f, 0.78f);
        glVertex3f(bx[i], tip_y0, bz[i]);
        glTexCoord2f((j & 1) ? 0.52f : 0.98f, 0.78f);
        glVertex3f(bx[j], tip_y0, bz[j]);
        glTexCoord2f(0.98f, 0.98f);
        glVertex3f(0.0f, tip_y1, 0.0f);
        glEnd();
    }

    /* 雙側流線開鋒月牙鋼刃（內暗血槽、外亮白刃口） */
    for (int s = -1; s <= 1; s += 2) {
        glPushMatrix();
        glRotatef(s > 0 ? 0.0f : 180.0f, 0.0f, 1.0f, 0.0f);
        for (int face = -1; face <= 1; face += 2) {
            float z_spine = (float)face * 0.009f;
            glNormal3f(0.1f, 0.0f, (float)face);
            tint3f(0.96f, 0.97f, 1.0f);
            glBegin(GL_QUAD_STRIP);
            for (int j = -10; j <= 10; ++j) {
                float u = (float)j / 10.0f;
                float y = 1.44f + 0.31f * u;
                float outer_x = 0.245f - 0.155f * u * u + 0.025f * u;
                float inner_x = 0.125f - 0.052f * u * u;
                float v_uv = 0.77f + 0.21f * (u * 0.5f + 0.5f);
                glTexCoord2f(0.98f, v_uv);
                glVertex3f(outer_x, y, 0.0f);
                glTexCoord2f(0.55f, v_uv);
                glVertex3f(inner_x, y, z_spine);
            }
            glEnd();

            /* 古銅鏤空月牙刃托架 */
            tint3f(0.82f, 0.66f, 0.34f);
            glBegin(GL_TRIANGLES);
            glTexCoord2f(0.60f, 0.10f); glVertex3f(0.02f, 1.34f, z_spine);
            glTexCoord2f(0.85f, 0.25f); glVertex3f(0.13f, 1.41f, z_spine);
            glTexCoord2f(0.60f, 0.40f); glVertex3f(0.02f, 1.47f, z_spine);

            glTexCoord2f(0.60f, 0.10f); glVertex3f(0.015f, 1.52f, z_spine);
            glTexCoord2f(0.85f, 0.25f); glVertex3f(0.11f,  1.56f, z_spine);
            glTexCoord2f(0.60f, 0.40f); glVertex3f(0.015f, 1.60f, z_spine);
            glEnd();
        }
        glPopMatrix();
    }
}

/* =========================================================================
 * 寫實織物垂墜深紅暗紋大披風（自然肩摺＋物理風浪）
 * ========================================================================= */

static void draw_realistic_cape(float flare, float prone, float kneel) {
    const int rows = 18;
    const int half_cols = 10;
    tint3f(0.95f, 0.92f, 0.92f);

    for (int j = 0; j < rows; ++j) {
        glBegin(GL_QUAD_STRIP);
        for (int i = -half_cols; i <= half_cols; ++i) {
            float u = (float)i / (float)half_cols;
            float tu = 0.51f + 0.48f * (u * 0.5f + 0.5f);
            for (int k = 0; k < 2; ++k) {
                float v = (float)(j + k) / (float)rows;
                float tv = 0.51f + 0.23f * v;
                float wave = sinf(4.6f * wind_time - 6.5f * v + 1.2f * u) * (1.0f - 0.88f * prone);
                float fold = cosf(10.0f * u + 0.7f * wave);

                glNormal3f(0.42f * sinf(10.0f * u + wave), 0.16f + flare * 0.35f, 1.0f);
                glTexCoord2f(tu, tv);
                float x = u * (0.23f + 0.34f * v) + 0.12f * v * wave;
                float y = 0.53f - v * (1.38f - 0.36f * flare) + v * v * (0.07f * wave + 0.05f * u * u);
                float z = 0.165f + v * (0.32f + 0.68f * flare + 0.08f * wave) + 0.032f * fold * v;
                /* 跪下時披風下襬堆在地面，前撲後沿背甲及腿部垂下。 */
                y += 0.29f * v * v * kneel * (1.0f - prone);
                z -= 0.438f * v * v * prone;
                glVertex3f(x, y, z);
            }
        }
        glEnd();
    }
}

/* =========================================================================
 * 寫實八頭身頭部：連續焊接頭頸五官網格＋紫金束髮冠＋雙羽軸雉雞翎
 * ========================================================================= */

static void draw_realistic_head(float flare) {
    /* 1. 連續焊接人體頭頸模型（由鎖骨頸根 -> 喉結 -> 下巴 -> 唇頰 -> 顴鼻 -> 眉眼 -> 額頭 -> 顱頂） */
    static const LoftRing head_rings[] = {
        {-0.035f,  0.005f, 0.064f, 0.064f,  0.0f, 0.02f}, /* 頸根 */
        { 0.025f,  0.002f, 0.055f, 0.057f,  0.0f, 0.16f}, /* 頸中 */
        { 0.062f, -0.012f, 0.062f, 0.078f, -0.4f, 0.25f}, /* 下顎底與下巴 */
        { 0.100f, -0.014f, 0.074f, 0.092f, -0.6f, 0.38f}, /* 嘴唇與下頰 */
        { 0.138f, -0.010f, 0.079f, 0.098f, -1.2f, 0.52f}, /* 鼻樑尖與顴骨 */
        { 0.172f, -0.006f, 0.080f, 0.099f, -0.7f, 0.63f}, /* 眉弓與眼窩 */
        { 0.212f,  0.002f, 0.078f, 0.097f,  0.0f, 0.78f}, /* 前額與髮際 */
        { 0.248f,  0.010f, 0.062f, 0.078f,  0.0f, 0.90f}, /* 顱頂黑髮 */
        { 0.270f,  0.014f, 0.024f, 0.030f,  0.0f, 0.98f}  /* 頭頂收束 */
    };
    draw_welded_loft(head_rings, 9, 0.01f, 0.49f, 0.01f, 0.49f, true, 1.0f, 0.98f, 0.96f);

    /* 2. 墨黑束髮髮髻與精緻古銅紫金冠（緊湊寫實比例，非球狀） */
    static const LoftRing hair_bun[] = {
        {0.246f, 0.014f, 0.036f, 0.038f, 0.0f, 0.78f},
        {0.285f, 0.016f, 0.034f, 0.036f, 0.0f, 0.90f},
        {0.312f, 0.016f, 0.018f, 0.020f, 0.0f, 0.98f}
    };
    draw_welded_loft(hair_bun, 3, 0.02f, 0.48f, 0.38f, 0.48f, false, 0.55f, 0.55f, 0.60f);

    static const LoftRing crown_rings[] = {
        {0.248f, 0.014f, 0.044f, 0.046f, 0.0f, 0.15f},
        {0.272f, 0.014f, 0.048f, 0.050f, 0.0f, 0.55f},
        {0.296f, 0.015f, 0.042f, 0.044f, 0.0f, 0.90f}
    };
    draw_welded_loft(crown_rings, 3, 0.52f, 0.98f, 0.02f, 0.48f, false, 0.95f, 0.85f, 0.62f);

    /* 3. 寫實雙長雉雞翎（帶中央金褐羽軸＋羽毛漸細自然分叉弧線） */
    for (int s = -1; s <= 1; s += 2) {
        glBegin(GL_QUAD_STRIP);
        for (int j = 0; j <= 30; ++j) {
            float u = (float)j / 30.0f;
            float a = u * 3.45f;
            float barb_w = 0.032f * sinf(powf(u, 0.65f) * LUBU_PI) + 0.004f * (1.0f - u);
            float sway_x = 0.08f * u * u * sinf(5.2f * wind_time - 4.0f * u + (float)s);
            float sway_z = 0.10f * u * u * sinf(4.4f * wind_time + 1.7f * (float)s - 5.0f * u);

            float x = (float)s * (0.038f + 0.28f * u) + sway_x;
            float y = 0.33f + 0.54f * sinf(a) - u * u * (0.17f + 0.20f * flare);
            float z = 0.01f + 0.50f * (1.0f - cosf(a)) + sway_z;

            glNormal3f(0.0f, sinf(a), -cosf(a));
            float band = 0.82f + 0.18f * sinf(u * 55.0f);
            tint3f(0.88f * band, 0.18f * band, 0.16f * band);
            glTexCoord2f(0.55f, 0.52f + 0.20f * u);
            glVertex3f(x - barb_w, y, z);
            glTexCoord2f(0.95f, 0.52f + 0.20f * u);
            glVertex3f(x + barb_w, y, z);
        }
        glEnd();
    }
}

/* =========================================================================
 * 寫實八頭身軀幹、雙節手臂與修長雙腿（連續焊接曲面＋魚鱗／玄鐵貼圖）
 * ========================================================================= */

/* 結局使用獨立的實秒時間軸，沿用原本的受創、跪地、前撲與回彈節奏。 */
static Pose fall_pose(float t) {
    static const struct { float time; Pose pose; } keys[] = {
        {0,     {0,2,-8,12,28,-14,-25,6,10,0}},
        {0.28f, {-.03f,-14,9,-15,36,-14,-25,9,24,.22f}},
        {0.91f, {-.424f,23,6,23,31,-14,-25,4,93,.12f}},
        {1.25f, {-.444f,35,2,40,21,-14,-25,3,102,.05f}},
        {1.64f, {-.54f,61,0,106,42,-14,-25,2,87,0}},
        {1.99f, {-.771f,89,0,166,12,-14,-25,0,11,0}},
        {2.11f, {-.733f,85,0,157,18,-14,-25,0,16,0}},
        {2.38f, {-.77f,90,0,169,9,-14,-25,0,9,0}}
    };
    const size_t count = sizeof(keys) / sizeof(keys[0]);
    for (size_t i = 1; i < count; ++i) {
        if (t < keys[i].time) {
            float span = keys[i].time - keys[i-1].time;
            return tween(keys[i-1].pose, keys[i].pose, (t - keys[i-1].time) / span);
        }
    }
    return keys[count-1].pose;
}

static void rig(Pose p, float left_knee, float fall_time) {
    bool falling = fall_time >= 0.0f;
    float kneel = smooth01((fall_time - 0.27f) / 0.64f);
    float prone = smooth01((fall_time - 1.25f) / 0.74f);
    if (falling) {
        /* 從新版右手握點脫離，長桿末端接地後以接觸點為支撐落平。 */
        float drop = smooth01((fall_time - 0.04f) / 0.89f);
        float bounce = 0.087f * sinf(LUBU_PI * smooth01((fall_time - 0.93f) / 0.28f));
        float tilt = -25.0f - 65.0f * drop;
        float height = fmaxf(0.932f - 0.864f * drop, 1.12f * cosf(tilt * LUBU_PI / 180.0f));
        glPushMatrix();
        glTranslatef(0.364f + 0.40f * drop, height + bounce, -0.22f - 0.20f * drop);
        glRotatef(-22.0f + 14.0f * drop, 0, 1, 0);
        glRotatef(tilt, 1, 0, 0);
        draw_realistic_halberd();
        glPopMatrix();
    }
    /* 骨盆中心位於真實人體高度 0.95m（腿長佔全身一半以上，徹底擺脫五短積木比例） */
    glTranslatef(0.0f, 0.95f + p.height, 0.0f);

    /* 1. 修長寫實雙腿：大腿肌肉收束至膝 -> 護膝 -> 小腿肚肌群收束至腳踝 -> 流線戰靴 */
    for (int s = -1; s <= 1; s += 2) {
        glPushMatrix();
        glTranslatef(0.108f * (float)s, 0.0f, 0.0f);
        glRotatef((float)s * 3.5f, 0.0f, 0.0f, 1.0f);
        float knee = (s < 0) ? left_knee : p.knee;
        float thigh = (float)s * p.stride + knee * 0.45f;
        thigh += (6.0f - thigh) * kneel;
        thigh += (-84.0f - thigh) * prone;
        glRotatef(thigh, 1.0f, 0.0f, 0.0f);

        /* 大腿連續焊接網格（髖根 -> 股四頭肌中段 -> 膝上收束） */
        static const LoftRing thigh_rings[] = {
            {-0.43f,  0.000f, 0.066f, 0.070f, 0.0f, 0.10f},
            {-0.26f, -0.006f, 0.088f, 0.094f, 0.0f, 0.45f},
            {-0.09f,  0.002f, 0.098f, 0.104f, 0.0f, 0.80f},
            { 0.02f,  0.005f, 0.092f, 0.098f, 0.0f, 0.95f}
        };
        draw_welded_loft(thigh_rings, 4, 0.02f, 0.48f, 0.52f, 0.98f, false, 0.72f, 0.74f, 0.82f);

        /* 膝關節彎曲與小腿（膝蓋 -> 飽滿小腿肚後弧 -> 纖細腳踝 -> 戰靴） */
        glTranslatef(0.0f, -0.43f, 0.0f);
        glRotatef(-knee, 1.0f, 0.0f, 0.0f);

        /* 貼合式古銅鎏金護膝甲 */
        draw_textured_armor_shell(-0.045f, 0.055f, 0.070f, 0.076f, 0.068f, 0.074f,
                                  -0.5f * LUBU_PI, 0.85f, 0.008f,
                                  0.52f, 0.98f, 0.02f, 0.48f, 0.95f, 0.88f, 0.70f);

        /* 小腿玄鐵底甲（真實小腿肚向後微隆、向腳踝收細） */
        static const LoftRing shin_rings[] = {
            {-0.42f,  0.004f, 0.048f, 0.054f, 0.0f, 0.06f}, /* 纖細腳踝 */
            {-0.29f,  0.010f, 0.062f, 0.070f, 0.0f, 0.35f}, /* 小腿下段 */
            {-0.15f,  0.016f, 0.072f, 0.082f, 0.0f, 0.70f}, /* 小腿肚肌腹 */
            { 0.00f,  0.000f, 0.065f, 0.070f, 0.0f, 0.96f}  /* 膝下 */
        };
        draw_welded_loft(shin_rings, 4, 0.02f, 0.48f, 0.52f, 0.98f, false, 0.85f, 0.85f, 0.90f);

        /* 前側包覆式流線鎏金脛甲（略微浮出底甲避免 Z-fighting） */
        draw_textured_armor_shell(-0.40f, -0.03f, 0.056f, 0.064f, 0.078f, 0.090f,
                                  -0.5f * LUBU_PI, 0.92f, 0.005f,
                                  0.52f, 0.98f, 0.02f, 0.48f, 0.94f, 0.86f, 0.66f);

        /* 寫實流線戰靴（腳踝 -> 腳背斜坡 -> 修長圓潤靴尖） */
        static const LoftRing boot_rings[] = {
            {-0.52f, -0.048f, 0.054f, 0.118f, 0.0f, 0.05f}, /* 靴底 */
            {-0.48f, -0.042f, 0.056f, 0.112f, 0.0f, 0.35f}, /* 靴面與靴頭 */
            {-0.44f, -0.015f, 0.052f, 0.074f, 0.0f, 0.75f}, /* 腳背收束 */
            {-0.41f,  0.004f, 0.050f, 0.056f, 0.0f, 0.95f}  /* 靴筒踝口 */
        };
        draw_welded_loft(boot_rings, 4, 0.02f, 0.48f, 0.52f, 0.98f, false, 0.80f, 0.76f, 0.72f);
        glPopMatrix();
    }

    /* 2. 寫實倒三角武將軀幹（骨盆 -> 緊實腰腹 -> 飽滿胸背肌 -> 自然斜方肌溜肩 -> 立領） */
    glRotatef(p.twist, 0.0f, 1.0f, 0.0f);
    glRotatef(-p.lean, 1.0f, 0.0f, 0.0f);

    static const LoftRing torso_rings[] = {
        {-0.04f,  0.004f, 0.172f, 0.120f, 0.2f, 0.04f}, /* 骨盆髖部 */
        { 0.07f,  0.000f, 0.160f, 0.112f, 0.3f, 0.20f}, /* 獸面腰帶收腰處 */
        { 0.20f, -0.004f, 0.174f, 0.122f, 0.6f, 0.40f}, /* 護腹甲 */
        { 0.36f, -0.008f, 0.222f, 0.146f, 1.0f, 0.68f}, /* 飽滿胸大肌與背闊肌 */
        { 0.49f, -0.002f, 0.232f, 0.140f, 0.7f, 0.86f}, /* 寬闊武將上胸肩鎖處 */
        { 0.56f,  0.004f, 0.126f, 0.096f, 0.0f, 0.95f}, /* 自然斜方肌溜肩斜坡 */
        { 0.60f,  0.005f, 0.076f, 0.074f, 0.0f, 0.99f}  /* 黑金立領口 */
    };
    draw_welded_loft(torso_rings, 7, 0.02f, 0.48f, 0.52f, 0.98f, false, 0.92f, 0.92f, 0.96f);

    /* 胸前雙段曲面貼合胸肌弧度的鎏金魚鱗護胸甲（完整包覆上胸與下胸，零穿模） */
    draw_textured_armor_shell(0.24f, 0.37f, 0.196f, 0.156f, 0.232f, 0.178f,
                              -0.5f * LUBU_PI, 0.72f, 0.002f,
                              0.52f, 0.98f, 0.02f, 0.25f, 1.0f, 0.95f, 0.84f);
    draw_textured_armor_shell(0.37f, 0.50f, 0.232f, 0.178f, 0.236f, 0.170f,
                              -0.5f * LUBU_PI, 0.72f, 0.000f,
                              0.52f, 0.98f, 0.25f, 0.48f, 1.0f, 0.95f, 0.84f);

    /* 腰間深紅戰綢腰帶與翠玉獸面金扣 */
    draw_textured_armor_shell(0.03f, 0.11f, 0.168f, 0.124f, 0.166f, 0.122f,
                              -0.5f * LUBU_PI, 1.55f, 0.004f,
                              0.52f, 0.98f, 0.52f, 0.72f, 1.0f, 0.90f, 0.90f);
    draw_textured_armor_shell(0.035f, 0.118f, 0.174f, 0.132f, 0.172f, 0.130f,
                              -0.5f * LUBU_PI, 0.34f, 0.006f,
                              0.52f, 0.98f, 0.02f, 0.48f, 1.0f, 0.95f, 0.80f);

    /* 自然垂墜的前檔鎏金魚鱗甲裙與左右包覆式三層札甲腿裙 */
    draw_textured_armor_shell(-0.36f, 0.03f, 0.152f, 0.140f, 0.166f, 0.126f,
                              -0.5f * LUBU_PI, 0.46f, 0.018f,
                              0.52f, 0.98f, 0.02f, 0.48f, 0.98f, 0.92f, 0.78f);
    for (int side = -1; side <= 1; side += 2) {
        float ang = (side > 0) ? -0.15f : (LUBU_PI + 0.15f);
        /* 內層玄鐵札甲裙 */
        draw_textured_armor_shell(-0.35f, 0.03f, 0.180f, 0.132f, 0.172f, 0.122f,
                                  ang, 0.75f, 0.042f,
                                  0.02f, 0.48f, 0.52f, 0.98f, 0.95f, 0.95f, 1.0f);
        /* 外層鎏金浮雕翼形腿甲（獨立外浮一層不交錯閃爍） */
        draw_textured_armor_shell(-0.28f, 0.02f, 0.192f, 0.142f, 0.180f, 0.130f,
                                  ang, 0.52f, 0.048f,
                                  0.52f, 0.98f, 0.02f, 0.48f, 0.96f, 0.90f, 0.74f);
    }
    /* 後臀玄鐵札甲裙 */
    draw_textured_armor_shell(-0.32f, 0.03f, 0.178f, 0.128f, 0.172f, 0.122f,
                              0.5f * LUBU_PI, 0.72f, 0.035f,
                              0.02f, 0.48f, 0.52f, 0.98f, 0.90f, 0.90f, 0.95f);

    /* 深紅暗紋大披風 */
    draw_realistic_cape(p.flare, prone, kneel);

    /* 3. 寫實武將頭顱與紫金冠雙翎（降低頸根至 0.58m，呈現精悍粗壯武將頸部比例） */
    glPushMatrix();
    glTranslatef(0.0f, 0.580f, 0.0f);
    glRotatef(p.lean * 0.50f * (1.0f - prone), 1.0f, 0.0f, 0.0f);
    glRotatef(-25.0f * sinf(p.twist * 0.0174533f), 0.0f, 1.0f, 0.0f);
    draw_realistic_head(p.flare);
    glPopMatrix();

    /* 4. 寫實雙節手臂（魁梧肩寬 ±0.255m，層疊魚鱗吞肩甲 -> 二頭肌布袖 -> 手肘 -> 鎏金護腕 -> 握戟戰手） */
    for (int s = -1; s <= 1; s += 2) {
        glPushMatrix();
        glTranslatef(0.255f * (float)s, 0.485f, 0.0f);
        float arm = (s > 0 || falling) ? p.arm : (22.0f - p.arm * 0.55f);
        float elbow = (s > 0 || falling) ? p.elbow : 40.0f;
        glRotatef((float)s * (9.0f - 27.0f * prone), 0.0f, 0.0f, 1.0f);
        glRotatef(arm, 1.0f, 0.0f, 0.0f);

        /* 貼合三角肌曲線的雙層威武魚鱗吞肩甲 */
        float sh_ang = (s > 0) ? 0.0f : LUBU_PI;
        draw_textured_armor_shell(-0.15f, 0.06f, 0.096f, 0.102f, 0.068f, 0.072f,
                                  sh_ang, 1.30f, 0.032f,
                                  0.02f, 0.48f, 0.52f, 0.98f, 0.95f, 0.95f, 1.0f);
        draw_textured_armor_shell(-0.08f, 0.08f, 0.104f, 0.110f, 0.062f, 0.066f,
                                  sh_ang, 1.12f, 0.028f,
                                  0.52f, 0.98f, 0.02f, 0.48f, 0.98f, 0.90f, 0.72f);

        /* 上臂肌肉與玄青戰袍布袖（三角肌 -> 二頭肌 -> 肘窩收細） */
        static const LoftRing upper_arm[] = {
            {-0.29f, 0.0f, 0.050f, 0.052f, 0.0f, 0.10f},
            {-0.16f, 0.0f, 0.065f, 0.068f, 0.0f, 0.55f},
            { 0.02f, 0.0f, 0.070f, 0.072f, 0.0f, 0.95f}
        };
        draw_welded_loft(upper_arm, 3, 0.02f, 0.48f, 0.52f, 0.98f, false, 0.78f, 0.80f, 0.88f);

        /* 肘關節彎曲 -> 前臂肌腹與完整包覆鎏金魚鱗護腕 -> 修長手腕 -> 握拳戰手 */
        glTranslatef(0.0f, -0.29f, 0.0f);
        glRotatef(elbow, 1.0f, 0.0f, 0.0f);

        static const LoftRing forearm[] = {
            {-0.26f, 0.0f, 0.036f, 0.040f, 0.0f, 0.08f},
            {-0.11f, 0.0f, 0.052f, 0.055f, 0.0f, 0.60f},
            { 0.01f, 0.0f, 0.048f, 0.050f, 0.0f, 0.95f}
        };
        draw_welded_loft(forearm, 3, 0.02f, 0.48f, 0.52f, 0.98f, false, 0.88f, 0.88f, 0.92f);
        draw_textured_armor_shell(-0.24f, -0.03f, 0.043f, 0.047f, 0.058f, 0.062f,
                                  sh_ang, 1.15f, 0.004f,
                                  0.52f, 0.98f, 0.02f, 0.48f, 0.96f, 0.88f, 0.70f);

        /* 寫實握戟手掌與指節輪廓 */
        glTranslatef(0.0f, -0.27f, 0.0f);
        static const LoftRing hand_rings[] = {
            {-0.075f, -0.006f, 0.026f, 0.032f, 0.0f, 0.15f},
            {-0.035f, -0.004f, 0.038f, 0.044f, 0.0f, 0.55f},
            { 0.015f,  0.000f, 0.035f, 0.038f, 0.0f, 0.92f}
        };
        draw_welded_loft(hand_rings, 3, 0.02f, 0.48f, 0.52f, 0.98f, false, 0.62f, 0.54f, 0.50f);

        if (s > 0 && !falling) {
            glRotatef(-(float)s * 8.5f, 0.0f, 0.0f, 1.0f);
            glRotatef(-arm - elbow + p.lean, 1.0f, 0.0f, 0.0f);
            glRotatef(p.swing, 0.0f, 1.0f, 0.0f);
            glRotatef(p.tilt, 1.0f, 0.0f, 0.0f);
            draw_realistic_halberd();
        }
        glPopMatrix();
    }
}

/* =========================================================================
 * 公開介面實作
 * ========================================================================= */

void character_lubu_init(PlayerState *player) {
    wind_time = 0.0f;
    player->position = (Vec3){0.0f, 0.0f, 0.0f};
    player->velocity = (Vec3){0.0f, 0.0f, 0.0f};
    player->yaw = 0.0f;
    player->hp = 1000.0f;
    player->max_hp = 1000.0f;
    player->ult_charge = 100.0f;
    player->action = PLAYER_IDLE;
    player->action_timer = 0.0f;
    player->combo_step = 0;

    ensure_trig_and_atlas();
}

void character_lubu_update(PlayerState *player, float dt) {
    if (dt <= 0.0f) return;
    wind_time += dt;
    player->action_timer += dt;
}

static void render_pose(const PlayerState *player, float fall_time) {
    if (!wglGetCurrentContext()) return;
    ensure_trig_and_atlas();

    Pose pose = fall_time >= 0.0f ? fall_pose(fall_time) : sample_pose(player);
    float left_knee = pose.knee;
    if (fall_time < 0.0f && player->action == PLAYER_RUN) {
        PlayerState opposite = *player;
        opposite.action_timer += 2.0f / 7.5f;
        left_knee = sample_pose(&opposite).knee;
    }

    GLfloat sun[] = {-0.36f + 0.045f * sinf(0.25f * wind_time), 1.0f, -0.84f, 0.0f};
    /* 柔和寫實夕陽光照明（避免 HDR + ACES 過曝洗白） */
    const GLfloat warm[] = {0.92f, 0.78f, 0.62f, 1.0f};
    const GLfloat spec[] = {0.42f, 0.36f, 0.26f, 1.0f};
    const GLfloat mat_spec[] = {0.35f, 0.30f, 0.22f, 1.0f};
    const GLfloat fill[] = {0.40f, 0.39f, 0.46f, 1.0f};
    const GLfloat black[] = {0.0f, 0.0f, 0.0f, 1.0f};
    GLfloat shadow[] = {1, 0, 0, 0, -sun[0], 0, -sun[2], 0, 0, 0, 1, 0, 0, 0, 0, 1};

    glPushAttrib(GL_ALL_ATTRIB_BITS);
    glMatrixMode(GL_MODELVIEW);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glShadeModel(GL_SMOOTH);

    /* 1. 地面斜射夕陽投影 */
    glDisable(GL_TEXTURE_2D);
    glPushMatrix();
    glTranslatef(player->position.x, 0.0f, player->position.z);
    glPushMatrix();
    glTranslatef(0.0f, 0.009f, 0.0f);
    glMultMatrixf(shadow);
    glTranslatef(0.0f, player->position.y, 0.0f);
    glRotatef(player->yaw * 57.29578f, 0.0f, 1.0f, 0.0f);
    glDisable(GL_LIGHTING);
    glColor3ub(44, 34, 42);
    shadow_pass = true;
    rig(pose, left_knee, fall_time);
    shadow_pass = false;
    glPopMatrix();
    glPopMatrix();

    /* 2. 啟用程序化寫實材質貼圖集與金屬光澤繪製本體 */
    glEnable(GL_LIGHTING);
    for (int i = 0; i < 8; ++i) glDisable(GL_LIGHT0 + i);
    glMaterialfv(GL_FRONT_AND_BACK, GL_EMISSION, black);
    glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, mat_spec);
    glMaterialf(GL_FRONT_AND_BACK, GL_SHININESS, 34.0f);
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, fill);

    glEnable(GL_LIGHT0);
    glLightfv(GL_LIGHT0, GL_POSITION, sun);
    glLightfv(GL_LIGHT0, GL_DIFFUSE, warm);
    glLightfv(GL_LIGHT0, GL_SPECULAR, spec);
    glEnable(GL_NORMALIZE);
    glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
    glEnable(GL_COLOR_MATERIAL);

    if (s_atlas_ready && s_atlas_tex != 0) {
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, s_atlas_tex);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    }

    glPushMatrix();
    glTranslatef(player->position.x, player->position.y, player->position.z);
    glRotatef(player->yaw * 57.29578f, 0.0f, 1.0f, 0.0f);
    rig(pose, left_knee, fall_time);
    glPopMatrix();

    glBindTexture(GL_TEXTURE_2D, 0);
    glPopAttrib();
}

void character_lubu_render(const PlayerState *player) {
    render_pose(player, -1.0f);
}

void character_lubu_render_fall(const PlayerState *player, float seconds) {
    render_pose(player, fmaxf(0.0f, seconds));
}
