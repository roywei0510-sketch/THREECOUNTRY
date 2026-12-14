#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <GL/gl.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "combat.h"
#include "ui_audio.h"

#define COMBAT_PI 3.14159265358979323846f
#define COMBAT_TWO_PI 6.28318530717958647692f

/* Battlefield & crowd configuration */
#define ARENA_HALF_EXTENT 42.0f
#define TARGET_ENEMY_COUNT 168
#define MIN_ENEMY_COUNT 140
#define ENEMY_MAX_HP 100.0f
#define ENEMY_SEPARATION_RADIUS 1.25f
#define PLAYER_SEPARATION_RADIUS 1.15f
#define GRAVITY_ACCEL -28.0f

/* Spatial hash grid for O(N) crowd separation */
#define GRID_DIM 32
#define GRID_CELLS (GRID_DIM * GRID_DIM)
#define GRID_WORLD_MIN (-48.0f)
#define GRID_CELL_SIZE 3.0f

/* Pre-allocated VFX pools */
#define MAX_PARTICLES 2400
#define MAX_SLASH_ARCS 16
#define MAX_SHOCKWAVES 16

/* Batched geometry buffer capacities */
#define ENEMY_VERTS_PER_UNIT 132
#define MAX_ENEMY_BATCH_VERTS (MAX_ENEMIES * ENEMY_VERTS_PER_UNIT)
#define SHADOW_SEGMENTS 8
#define MAX_SHADOW_BATCH_VERTS (MAX_ENEMIES * SHADOW_SEGMENTS * 3)
#define MAX_VFX_BATCH_VERTS (MAX_PARTICLES * 6)

typedef struct {
    Vec3 angular_vel;
    float preferred_radius;
    float orbit_angle;
    float move_speed;
    float hit_flash;
    float anim_phase;
    float attack_cooldown;
    bool bounced;
    bool kill_counted;
    bool inferno_hit;
} EnemyAux;

typedef enum {
    PARTICLE_SPARK = 0,
    PARTICLE_EMBER,
    PARTICLE_FIRE_PLUME,
    PARTICLE_DUST,
    PARTICLE_TRAIL
} ParticleKind;

typedef struct {
    bool active;
    ParticleKind kind;
    Vec3 pos;
    Vec3 vel;
    float age;
    float lifetime;
    float size_start;
    float size_end;
    float r, g, b, a;
} Particle;

typedef struct {
    bool active;
    Vec3 origin;
    float yaw;
    float start_angle;
    float end_angle;
    float inner_radius;
    float outer_radius;
    float height;
    float tilt_x;
    float tilt_z;
    float age;
    float lifetime;
    float r, g, b;
} SlashArc;

typedef struct {
    bool active;
    Vec3 origin;
    float start_radius;
    float end_radius;
    float ring_width;
    float age;
    float lifetime;
    float r, g, b;
} Shockwave;

typedef struct {
    float x, y, z;
    float nx, ny, nz;
    float r, g, b, a;
} LitBatchVertex;

typedef struct {
    float x, y, z;
    float r, g, b, a;
} VfxBatchVertex;

typedef struct {
    bool initialized;
    uint32_t rng_state;

    /* Enemy auxiliary pool (1:1 with GameState->enemies) */
    EnemyAux enemy_aux[MAX_ENEMIES];
    int grid_head[GRID_CELLS];
    int grid_next[MAX_ENEMIES];
    float reinforce_timer;

    /* Player combat runtime state */
    bool prev_lmb;
    bool prev_rmb;
    bool attack_queued;
    bool swing_hit_applied;
    bool ult_detonated;
    float combo_window_timer;
    float auto_ult_cooldown;
    float auto_retarget_timer;
    Vec3 auto_target_pos;
    float trail_emit_timer;

    /* Audio rate-limit timers */
    float hit_sfx_cooldown;
    float fall_sfx_cooldown;

    /* VFX object pools */
    Particle particles[MAX_PARTICLES];
    int particle_cursor;
    SlashArc slash_arcs[MAX_SLASH_ARCS];
    int slash_cursor;
    Shockwave shockwaves[MAX_SHOCKWAVES];
    int shockwave_cursor;

    /* Pre-allocated render batch buffers */
    LitBatchVertex enemy_verts[MAX_ENEMY_BATCH_VERTS];
    VfxBatchVertex shadow_verts[MAX_SHADOW_BATCH_VERTS];
    VfxBatchVertex vfx_verts[MAX_VFX_BATCH_VERTS];
} CombatContext;

static CombatContext g_ctx;

/* -------------------------------------------------------------------------- */
/* Fast deterministic PRNG & math utilities                                   */
/* -------------------------------------------------------------------------- */

static uint32_t rng_next(void) {
    uint32_t x = g_ctx.rng_state;
    if (x == 0u) {
        x = 0x9E3779B9u;
    }
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_ctx.rng_state = x;
    return x;
}

static float rng_float01(void) {
    return (float)(rng_next() & 0x00FFFFFFu) / 16777215.0f;
}

static float rng_range(float lo, float hi) {
    return lo + (hi - lo) * rng_float01();
}

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

static float wrap_angle(float a) {
    while (a > COMBAT_PI) a -= COMBAT_TWO_PI;
    while (a < -COMBAT_PI) a += COMBAT_TWO_PI;
    return a;
}

static float turn_towards(float current, float target, float max_delta) {
    float diff = wrap_angle(target - current);
    if (diff > max_delta) diff = max_delta;
    if (diff < -max_delta) diff = -max_delta;
    return wrap_angle(current + diff);
}

static float vec3_len_xz(float x, float z) {
    return sqrtf(x * x + z * z);
}

static Vec3 vec3_normalize(Vec3 v) {
    float len = sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
    if (len > 1e-5f) {
        float inv = 1.0f / len;
        v.x *= inv;
        v.y *= inv;
        v.z *= inv;
    } else {
        v.x = 0.0f;
        v.y = 1.0f;
        v.z = 0.0f;
    }
    return v;
}

static Vec3 vec3_cross(Vec3 a, Vec3 b) {
    Vec3 r;
    r.x = a.y * b.z - a.z * b.y;
    r.y = a.z * b.x - a.x * b.z;
    r.z = a.x * b.y - a.y * b.x;
    return r;
}


void combat_init(GameState *state) { (void)state; }
void combat_update(GameState *state, float dt) { (void)state; (void)dt; }
void combat_render_enemies_and_vfx(const GameState *state) { (void)state; }
