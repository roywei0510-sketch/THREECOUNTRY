#ifndef GAME_TYPES_H
#define GAME_TYPES_H

#include <stdbool.h>
#include <stdint.h>

#define GAME_TARGET_WIDTH 1920
#define GAME_TARGET_HEIGHT 1080
#define GAME_TARGET_FPS 60
#define MAX_ENEMIES 200

typedef struct {
    float x;
    float y;
    float z;
} Vec3;

typedef struct {
    float m[16];
} Mat4;

typedef enum {
    GAME_MODE_MANUAL = 0,
    GAME_MODE_AUTO_DEMO = 1
} GameMode;

typedef enum {
    DIFFICULTY_EASY = 0,   /* 簡單 */
    DIFFICULTY_NORMAL = 1, /* 一般 */
    DIFFICULTY_HARD = 2,   /* 困難 */
    DIFFICULTY_HELL = 3,   /* 地獄 */
    DIFFICULTY_COUNT = 4
} DifficultyLevel;

typedef struct {
    uint32_t kill_goal;        /* 破關目標擊殺士兵數 */
    float enemy_max_hp;        /* 士兵最大血量 */
    float enemy_attack_damage; /* 士兵單次近戰攻擊力 */
    float ult_charge_per_hit;  /* 每次命中累積大招條量 */
} DifficultyConfig;

static inline DifficultyConfig game_get_difficulty_config(DifficultyLevel level) {
    static const DifficultyConfig k_configs[DIFFICULTY_COUNT] = {
        /* 簡單 */ { 150u, 140.0f,  4.5f, 4.0f },
        /* 一般 */ { 300u, 220.0f,  8.0f, 2.4f },
        /* 困難 */ { 450u, 320.0f, 13.0f, 1.6f },
        /* 地獄 */ { 600u, 450.0f, 20.0f, 1.0f }
    };
    if ((int)level < 0 || (int)level >= DIFFICULTY_COUNT) {
        return k_configs[DIFFICULTY_NORMAL];
    }
    return k_configs[(int)level];
}

typedef enum {
    PLAYER_IDLE = 0,
    PLAYER_RUN,
    PLAYER_ATTACK_1,
    PLAYER_ATTACK_2,
    PLAYER_ATTACK_3,
    PLAYER_ULTIMATE_INFERNO
} PlayerAction;

typedef enum {
    ENEMY_INACTIVE = 0,
    ENEMY_ALIVE,
    ENEMY_KNOCKBACK,
    ENEMY_TUMBLE,
    ENEMY_DOWN,
    ENEMY_DEAD
} EnemyBehaviorState;

typedef struct {
    Vec3 position;
    Vec3 velocity;
    float yaw;
    float hp;
    float max_hp;
    float ult_charge;
    PlayerAction action;
    float action_timer;
    int combo_step;
} PlayerState;

typedef struct {
    Vec3 position;
    Vec3 velocity;
    Vec3 rotation;
    float yaw;
    float hp;
    float state_timer;
    EnemyBehaviorState state;
} EnemyState;

typedef struct {
    Vec3 position;
    Vec3 target;
    float fov_deg;
    float shake_intensity;
    float zoom_offset;
} CameraState;

typedef struct {
    uint32_t combo_count;
    float combo_reset_timer;
    uint32_t kill_count;
    float hitstop_timer;
    float time_scale;
} CombatMetrics;

typedef struct {
    bool running;
    GameMode mode;
    DifficultyLevel difficulty;
    bool difficulty_menu_open;
    float elapsed_time;
    PlayerState player;
    EnemyState enemies[MAX_ENEMIES];
    int active_enemy_count;
    CameraState camera;
    CombatMetrics combat;
} GameState;

#endif /* GAME_TYPES_H */
