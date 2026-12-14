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
    float elapsed_time;
    PlayerState player;
    EnemyState enemies[MAX_ENEMIES];
    int active_enemy_count;
    CameraState camera;
    CombatMetrics combat;
} GameState;

#endif /* GAME_TYPES_H */
