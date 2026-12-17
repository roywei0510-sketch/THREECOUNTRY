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
#define MAX_BOMBS 800
#define TARGET_ENEMY_COUNT 168
#define MIN_ENEMY_COUNT 140
#define FORTRESS_TREE_COUNT 18
#define ENEMY_SEPARATION_RADIUS 1.25f
#define PLAYER_SEPARATION_RADIUS 1.15f
#define GRAVITY_ACCEL -28.0f

/* Spatial hash grid for O(N) crowd separation */
#define GRID_DIM 32
#define GRID_CELLS (GRID_DIM * GRID_DIM)
#define GRID_WORLD_MIN (-48.0f)
#define GRID_CELL_SIZE 3.0f

/* Pre-allocated VFX pools */
#define MAX_PARTICLES 3600
#define MAX_SLASH_ARCS 32
#define MAX_SHOCKWAVES 20

/* Batched geometry buffer capacities */
#define ENEMY_VERTS_PER_UNIT 2600
#define MAX_ENEMY_BATCH_VERTS (MAX_ENEMIES * ENEMY_VERTS_PER_UNIT)
#define SHADOW_SEGMENTS 8
#define MAX_SHADOW_BATCH_VERTS (MAX_ENEMIES * SHADOW_SEGMENTS * 3)
#define MAX_VFX_BATCH_VERTS 72000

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
    PARTICLE_TRAIL,
    PARTICLE_STARBURST,
    PARTICLE_WIND_STREAK,
    PARTICLE_DEBRIS
} ParticleKind;

typedef enum {
    SLASH_STYLE_FIRE_CORE = 0,
    SLASH_STYLE_WHITE_FILAMENT,
    SLASH_STYLE_WIND_SHEAR
} SlashStyle;

typedef struct {
    bool active;
    ParticleKind kind;
    Vec3 pos;
    Vec3 vel;
    float age;
    float lifetime;
    float size_start;
    float size_end;
    float spin;
    float r, g, b, a;
} Particle;

typedef struct {
    bool active;
    SlashStyle style;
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
    float u, v;
    float r, g, b, a;
} LitBatchVertex;

typedef struct {
    float x, y, z;
    float r, g, b, a;
} VfxBatchVertex;

typedef struct {
    Vec3 base;
    float age;
} Bomb;
static const float bomb_radius = 4.0f, bomb_delay = 1.2f;

typedef struct {
    bool initialized;
    bool guarantee_bomb;
    Bomb bombs[MAX_BOMBS];
    int bomb_count;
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
    bool outcome_announced;
    float action_elapsed;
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

static void resolve_solid_trees(Vec3 *pos, Vec3 *vel, float radius, float bounce) {
    /* Exact tree trunk coordinates & scale matching src/scene_fortress.c grove() */
    for (int i = 0; i < FORTRESS_TREE_COUNT; ++i) {
        float tx = ((i % 2) ? 1.0f : -1.0f) * (19.0f + 6.0f * sinf((float)i * 2.7f));
        float tz = -19.0f + 5.2f * (float)(i / 2);
        float h = 0.93f + 0.24f * cosf((float)i * 3.7f);
        float trunk_r = 0.62f * h;
        float min_dist = trunk_r + radius;

        float dx = pos->x - tx;
        float dz = pos->z - tz;
        float dist_sq = dx * dx + dz * dz;
        if (dist_sq < min_dist * min_dist) {
            float dist = sqrtf(dist_sq);
            float nx, nz;
            if (dist > 1e-4f) {
                nx = dx / dist;
                nz = dz / dist;
            } else {
                nx = (tx >= 0.0f) ? -1.0f : 1.0f;
                nz = 0.0f;
            }
            pos->x = tx + nx * min_dist;
            pos->z = tz + nz * min_dist;
            if (vel) {
                float vn = vel->x * nx + vel->z * nz;
                if (vn < 0.0f) {
                    vel->x -= (1.0f + bounce) * vn * nx;
                    vel->z -= (1.0f + bounce) * vn * nz;
                }
            }
        }
    }
}

static void confine_to_fortress(Vec3 *pos, Vec3 *vel, float radius, float bounce) {
    resolve_solid_trees(pos, vel, radius, bounce);

    const float min_x = -32.0f + radius;
    const float max_x =  32.0f - radius;
    const float max_z =  38.0f - radius;

    if (pos->x < min_x) {
        pos->x = min_x;
        if (vel && vel->x < 0.0f) vel->x = -vel->x * bounce;
    } else if (pos->x > max_x) {
        pos->x = max_x;
        if (vel && vel->x > 0.0f) vel->x = -vel->x * bounce;
    }

    /* Respect Red Gate (-23.5) and Gatehouse (-24.5) in front of the North Wall (-26.5) */
    float min_z = -26.5f + radius;
    if (fabsf(pos->x) < 5.7f + radius) {
        min_z = -23.5f + radius;
    } else if (fabsf(pos->x) < 7.0f + radius) {
        min_z = -24.5f + radius;
    }

    if (pos->z < min_z) {
        pos->z = min_z;
        if (vel && vel->z < 0.0f) vel->z = -vel->z * bounce;
    } else if (pos->z > max_z) {
        pos->z = max_z;
        if (vel && vel->z > 0.0f) vel->z = -vel->z * bounce;
    }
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

/* -------------------------------------------------------------------------- */
/* VFX Pool Spawners                                                          */
/* -------------------------------------------------------------------------- */

static void spawn_particle(ParticleKind kind, Vec3 pos, Vec3 vel,
                           float lifetime, float size_start, float size_end,
                           float r, float g, float b, float a) {
    Particle *p = &g_ctx.particles[g_ctx.particle_cursor];
    g_ctx.particle_cursor = (g_ctx.particle_cursor + 1) % MAX_PARTICLES;

    p->active = true;
    p->kind = kind;
    p->pos = pos;
    p->vel = vel;
    p->age = 0.0f;
    p->lifetime = lifetime;
    p->size_start = size_start;
    p->size_end = size_end;
    p->spin = rng_range(0.0f, COMBAT_TWO_PI);
    p->r = r;
    p->g = g;
    p->b = b;
    p->a = a;
}

static void spawn_slash_arc(SlashStyle style, Vec3 origin, float yaw,
                            float start_angle, float end_angle,
                            float inner_radius, float outer_radius,
                            float height, float tilt_x, float tilt_z,
                            float lifetime, float r, float g, float b) {
    SlashArc *s = &g_ctx.slash_arcs[g_ctx.slash_cursor];
    g_ctx.slash_cursor = (g_ctx.slash_cursor + 1) % MAX_SLASH_ARCS;

    s->active = true;
    s->style = style;
    s->origin = origin;
    s->yaw = yaw;
    s->start_angle = start_angle;
    s->end_angle = end_angle;
    s->inner_radius = inner_radius;
    s->outer_radius = outer_radius;
    s->height = height;
    s->tilt_x = tilt_x;
    s->tilt_z = tilt_z;
    s->age = 0.0f;
    s->lifetime = lifetime;
    s->r = r;
    s->g = g;
    s->b = b;
}

static void spawn_shockwave(Vec3 origin, float start_r, float end_r,
                            float ring_width, float lifetime,
                            float r, float g, float b) {
    Shockwave *w = &g_ctx.shockwaves[g_ctx.shockwave_cursor];
    g_ctx.shockwave_cursor = (g_ctx.shockwave_cursor + 1) % MAX_SHOCKWAVES;

    w->active = true;
    w->origin = origin;
    w->start_radius = start_r;
    w->end_radius = end_r;
    w->ring_width = ring_width;
    w->age = 0.0f;
    w->lifetime = lifetime;
    w->r = r;
    w->g = g;
    w->b = b;
}

static void emit_hit_sparks(Vec3 pos, Vec3 knock_dir, Vec3 sweep_tangent, int count, bool fiery) {
    /* Blazing impact starburst flash right at contact point */
    spawn_particle(PARTICLE_STARBURST, pos, (Vec3){0.0f, 0.35f, 0.0f},
                   fiery ? 0.16f : 0.12f,
                   fiery ? 0.85f : 0.62f,
                   fiery ? 1.85f : 1.35f,
                   1.0f, fiery ? 0.52f : 0.72f, fiery ? 0.12f : 0.28f, 1.0f);

    /* High-velocity directional metal spark needles (fountain + tangential jet) */
    for (int i = 0; i < count; ++i) {
        float spread_a = rng_range(0.0f, COMBAT_TWO_PI);
        float spread_s = rng_range(3.5f, 13.0f);
        float jet_bias = (i < (count * 2) / 3) ? rng_range(12.0f, 26.0f) : rng_range(4.0f, 11.0f);
        Vec3 vel;
        vel.x = knock_dir.x * rng_range(5.0f, 13.0f) + sweep_tangent.x * jet_bias + cosf(spread_a) * spread_s;
        vel.y = rng_range(-1.8f, 11.5f);
        vel.z = knock_dir.z * rng_range(5.0f, 13.0f) + sweep_tangent.z * jet_bias + sinf(spread_a) * spread_s;

        if (fiery && (i % 4 == 0)) {
            spawn_particle(PARTICLE_EMBER, pos, vel,
                           rng_range(0.32f, 0.72f),
                           rng_range(0.16f, 0.30f), 0.03f,
                           1.0f, rng_range(0.32f, 0.60f), 0.05f, 1.0f);
        } else {
            spawn_particle(PARTICLE_SPARK, pos, vel,
                           rng_range(0.18f, 0.44f),
                           rng_range(0.08f, 0.16f), 0.015f,
                           1.0f, rng_range(0.42f, 0.78f), rng_range(0.06f, 0.22f), 1.0f);
        }
    }

    /* Tumbling battlefield debris splinters silhouetted against sky */
    int debris_n = fiery ? 4 : 2;
    for (int i = 0; i < debris_n; ++i) {
        float a = rng_range(0.0f, COMBAT_TWO_PI);
        Vec3 dvel = {
            knock_dir.x * rng_range(3.5f, 9.0f) + cosf(a) * rng_range(2.0f, 6.5f),
            rng_range(6.5f, 14.5f),
            knock_dir.z * rng_range(3.5f, 9.0f) + sinf(a) * rng_range(2.0f, 6.5f)
        };
        spawn_particle(PARTICLE_DEBRIS, pos, dvel,
                       rng_range(0.50f, 0.95f),
                       rng_range(0.10f, 0.22f), rng_range(0.08f, 0.18f),
                       0.22f, 0.15f, 0.10f, 0.92f);
    }
}

static void emit_ground_dust(Vec3 pos, int count, float speed_scale) {
    for (int i = 0; i < count; ++i) {
        float ang = rng_range(0.0f, COMBAT_TWO_PI);
        float spd = rng_range(1.4f, 4.4f) * speed_scale;
        Vec3 p = {pos.x + cosf(ang) * 0.35f, rng_range(0.12f, 0.42f), pos.z + sinf(ang) * 0.35f};
        Vec3 v = {cosf(ang) * spd, rng_range(0.6f, 2.2f), sinf(ang) * spd};
        spawn_particle(PARTICLE_DUST, p, v,
                       rng_range(0.38f, 0.72f),
                       rng_range(0.45f, 0.85f), rng_range(1.25f, 2.15f),
                       0.72f, 0.60f, 0.46f, 0.38f);
    }
}

static void emit_inferno_explosion_vfx(Vec3 center) {
    /* Blazing central impact mega-starburst */
    Vec3 core = {center.x, 1.55f, center.z};
    spawn_particle(PARTICLE_STARBURST, core, (Vec3){0.0f, 0.6f, 0.0f},
                   0.28f, 2.2f, 5.4f, 1.0f, 0.62f, 0.14f, 1.0f);

    /* Sweeping fiery & silver vortex slash arcs */
    spawn_slash_arc(SLASH_STYLE_FIRE_CORE, center, rng_range(0.0f, COMBAT_TWO_PI),
                    -COMBAT_PI, COMBAT_PI, 1.8f, 12.5f,
                    1.55f, 0.35f, -0.25f, 0.50f, 1.0f, 0.42f, 0.06f);
    spawn_slash_arc(SLASH_STYLE_WHITE_FILAMENT, center, rng_range(0.0f, COMBAT_TWO_PI),
                    -COMBAT_PI, COMBAT_PI, 8.8f, 13.0f,
                    1.62f, 0.35f, -0.25f, 0.40f, 1.0f, 0.96f, 0.78f);
    spawn_slash_arc(SLASH_STYLE_WIND_SHEAR, center, rng_range(0.0f, COMBAT_TWO_PI),
                    -COMBAT_PI, COMBAT_PI, 5.5f, 14.5f,
                    1.25f, -0.22f, 0.18f, 0.46f, 0.84f, 0.92f, 1.0f);

    /* Concentric fiery ground shockwaves */
    spawn_shockwave(center, 0.8f, 17.5f, 2.8f, 0.68f, 1.0f, 0.38f, 0.05f);
    spawn_shockwave(center, 0.5f, 14.0f, 1.7f, 0.52f, 1.0f, 0.82f, 0.25f);
    spawn_shockwave(center, 0.3f, 9.5f, 1.2f, 0.38f, 1.0f, 0.96f, 0.72f);

    /* High-velocity incandescent needle spark explosion */
    for (int i = 0; i < 160; ++i) {
        float ang = rng_range(0.0f, COMBAT_TWO_PI);
        float spd = rng_range(12.0f, 34.0f);
        Vec3 pos = {center.x + cosf(ang) * rng_range(0.3f, 2.2f),
                    rng_range(0.5f, 2.0f),
                    center.z + sinf(ang) * rng_range(0.3f, 2.2f)};
        Vec3 vel = {cosf(ang) * spd, rng_range(1.5f, 18.0f), sinf(ang) * spd};
        spawn_particle(PARTICLE_SPARK, pos, vel,
                       rng_range(0.32f, 0.78f),
                       rng_range(0.11f, 0.22f), 0.02f,
                       1.0f, rng_range(0.38f, 0.76f), 0.08f, 1.0f);
    }

    /* Radial soft volumetric fire plumes */
    for (int i = 0; i < 85; ++i) {
        float ang = rng_range(0.0f, COMBAT_TWO_PI);
        float spd = rng_range(5.0f, 22.0f);
        Vec3 pos = {center.x + cosf(ang) * rng_range(0.2f, 1.8f),
                    rng_range(0.3f, 1.6f),
                    center.z + sinf(ang) * rng_range(0.2f, 1.8f)};
        Vec3 vel = {cosf(ang) * spd, rng_range(2.5f, 13.5f), sinf(ang) * spd};
        spawn_particle(PARTICLE_FIRE_PLUME, pos, vel,
                       rng_range(0.45f, 0.95f),
                       rng_range(0.75f, 1.45f), rng_range(1.8f, 3.0f),
                       1.0f, rng_range(0.22f, 0.56f), 0.04f, 0.85f);
    }

    /* Rising volcanic embers & tumbling debris */
    for (int i = 0; i < 80; ++i) {
        float ang = rng_range(0.0f, COMBAT_TWO_PI);
        float rad = rng_range(0.2f, 4.5f);
        Vec3 pos = {center.x + cosf(ang) * rad,
                    rng_range(0.2f, 2.2f),
                    center.z + sinf(ang) * rad};
        Vec3 vel = {cosf(ang) * rng_range(1.5f, 10.0f),
                    rng_range(8.0f, 22.0f),
                    sinf(ang) * rng_range(1.5f, 10.0f)};
        spawn_particle(PARTICLE_EMBER, pos, vel,
                       rng_range(0.55f, 1.25f),
                       rng_range(0.16f, 0.34f), 0.04f,
                       1.0f, rng_range(0.50f, 0.88f), 0.12f, 1.0f);
    }
    for (int i = 0; i < 32; ++i) {
        float ang = rng_range(0.0f, COMBAT_TWO_PI);
        Vec3 pos = {center.x + cosf(ang) * rng_range(0.4f, 3.0f), 0.8f, center.z + sinf(ang) * rng_range(0.4f, 3.0f)};
        Vec3 vel = {cosf(ang) * rng_range(5.0f, 16.0f), rng_range(9.0f, 20.0f), sinf(ang) * rng_range(5.0f, 16.0f)};
        spawn_particle(PARTICLE_DEBRIS, pos, vel,
                       rng_range(0.65f, 1.25f),
                       rng_range(0.14f, 0.28f), rng_range(0.10f, 0.22f),
                       0.20f, 0.13f, 0.09f, 0.94f);
    }

    /* Dust shock ring */
    emit_ground_dust(center, 36, 3.2f);
}

/* -------------------------------------------------------------------------- */
/* Enemy Pool Spawning & Spatial Grid                                         */
/* -------------------------------------------------------------------------- */

static void spawn_enemy_at_slot(GameState *state, int idx, float min_dist, float max_dist) {
    EnemyState *e = &state->enemies[idx];
    EnemyAux *aux = &g_ctx.enemy_aux[idx];

    float angle = rng_range(0.0f, COMBAT_TWO_PI);
    float dist = rng_range(min_dist, max_dist);
    float px = state->player.position.x;
    float pz = state->player.position.z;

    e->position.x = px + sinf(angle) * dist;
    e->position.y = 0.0f;
    e->position.z = pz + cosf(angle) * dist;
    confine_to_fortress(&e->position, NULL, 0.65f, 0.0f);
    e->velocity = (Vec3){0.0f, 0.0f, 0.0f};
    e->rotation = (Vec3){0.0f, 0.0f, 0.0f};
    e->yaw = atan2f(px - e->position.x, pz - e->position.z);
    e->hp = game_get_difficulty_config(state->difficulty).enemy_max_hp;
    e->state_timer = 0.0f;
    e->state = ENEMY_ALIVE;

    aux->angular_vel = (Vec3){0.0f, 0.0f, 0.0f};
    aux->orbit_angle = (COMBAT_TWO_PI * (float)idx) / (float)MAX_ENEMIES + rng_range(-0.15f, 0.15f);
    aux->preferred_radius = 2.4f + (float)(idx % 5) * 0.85f;
    aux->move_speed = rng_range(4.3f, 5.7f);
    aux->hit_flash = 0.0f;
    aux->anim_phase = rng_range(0.0f, COMBAT_TWO_PI);
    aux->attack_cooldown = rng_range(0.5f, 1.8f);
    aux->bounced = false;
    aux->kill_counted = false;
    aux->inferno_hit = false;
}

static int grid_cell_index(float x, float z) {
    int cx = (int)floorf((x - GRID_WORLD_MIN) / GRID_CELL_SIZE);
    int cz = (int)floorf((z - GRID_WORLD_MIN) / GRID_CELL_SIZE);
    if (cx < 0) cx = 0;
    if (cx >= GRID_DIM) cx = GRID_DIM - 1;
    if (cz < 0) cz = 0;
    if (cz >= GRID_DIM) cz = GRID_DIM - 1;
    return cz * GRID_DIM + cx;
}

static void rebuild_spatial_grid(const GameState *state) {
    for (int i = 0; i < GRID_CELLS; ++i) {
        g_ctx.grid_head[i] = -1;
    }
    for (int i = 0; i < MAX_ENEMIES; ++i) {
        g_ctx.grid_next[i] = -1;
        if (state->enemies[i].state == ENEMY_ALIVE) {
            int cell = grid_cell_index(state->enemies[i].position.x, state->enemies[i].position.z);
            g_ctx.grid_next[i] = g_ctx.grid_head[cell];
            g_ctx.grid_head[cell] = i;
        }
    }
}

/* -------------------------------------------------------------------------- */
/* Hit Application & Enemy State Machine                                      */
/* -------------------------------------------------------------------------- */

void guarantee_next_bomb(void) {
    g_ctx.guarantee_bomb = true;
}

static void roll_bomb(Vec3 pos) {
    if (!g_ctx.guarantee_bomb && rng_float01() >= .03f) return;
    g_ctx.guarantee_bomb = false;
    if (g_ctx.bomb_count >= MAX_BOMBS) return;
    pos.y = .08f;
    g_ctx.bombs[g_ctx.bomb_count++] = (Bomb){pos, 0};
    spawn_shockwave(pos, .3f, bomb_radius, .15f, bomb_delay, 1, .19f, .02f);
}

static void apply_enemy_hit(GameState *state, int idx, float damage,
                            Vec3 knock_dir, float horiz_impulse, float up_impulse,
                            bool is_inferno) {
    EnemyState *e = &state->enemies[idx];
    EnemyAux *aux = &g_ctx.enemy_aux[idx];

    e->hp -= damage;
    if (e->hp < 0.0f) {
        e->hp = 0.0f;
    }

    e->state = ENEMY_KNOCKBACK;
    e->state_timer = is_inferno ? 0.24f : 0.16f;
    e->velocity.x = knock_dir.x * horiz_impulse;
    e->velocity.y = up_impulse;
    e->velocity.z = knock_dir.z * horiz_impulse;

    aux->bounced = false;
    aux->hit_flash = 0.22f;
    aux->inferno_hit = is_inferno;
    aux->angular_vel.x = rng_range(8.0f, 15.0f) * (rng_float01() < 0.5f ? 1.0f : -1.0f);
    aux->angular_vel.y = rng_range(-9.0f, 9.0f);
    aux->angular_vel.z = rng_range(6.0f, 13.0f) * (rng_float01() < 0.5f ? 1.0f : -1.0f);

    /* Update combo & ultimate charge (scaled by difficulty) */
    state->combat.combo_count += 1u;
    state->combat.combo_reset_timer = 4.0f;
    if (!is_inferno) {
        const DifficultyConfig dcfg = game_get_difficulty_config(state->difficulty);
        state->player.ult_charge = clampf(state->player.ult_charge + dcfg.ult_charge_per_hit, 0.0f, 100.0f);
    }

    /* Count lethal blow immediately so HUD reflects kills crisply */
    if (e->hp <= 0.0f && !aux->kill_counted) {
        aux->kill_counted = true;
        state->combat.kill_count += 1u;
        roll_bomb(e->position);
        state->player.hp = clampf(state->player.hp + 1.0f, 0.0f, state->player.max_hp);
    }

    Vec3 hit_pos = {e->position.x, e->position.y + 1.20f, e->position.z};
    /* Compute swing tangent perpendicular to radial knock_dir for Dynasty Warriors spark spray */
    float tangent_sign = (state->player.action == PLAYER_ATTACK_2) ? -1.0f : 1.0f;
    Vec3 sweep_tangent = {knock_dir.z * tangent_sign, 0.0f, -knock_dir.x * tangent_sign};
    emit_hit_sparks(hit_pos, knock_dir, sweep_tangent, is_inferno ? 14 : 15, is_inferno);
}

static void update_bombs(GameState *state, float dt) {
    /* 反向移除已爆炸的項目，新掉落的炸彈從下一幀起算。 */
    for (int b = g_ctx.bomb_count - 1; b >= 0; --b) {
        Bomb *bomb = &g_ctx.bombs[b];
        bomb->age += dt;
        if (bomb->age < bomb_delay) continue;
        Vec3 c = bomb->base;
        *bomb = g_ctx.bombs[--g_ctx.bomb_count];
        spawn_shockwave(c, .25f, bomb_radius, .7f, .32f, 1, .45f, .04f);
        emit_ground_dust(c, 14, 1.6f);
        spawn_particle(PARTICLE_STARBURST, (Vec3){c.x,.85f,c.z}, (Vec3){0,1,0},
                       .32f, 1.6f, 3.8f, 1, .48f, .06f, 1);
        ui_audio_play_sfx(SFX_EXPLOSION);
        for (int i = 0; i < MAX_ENEMIES; ++i) {
            EnemyState *e = &state->enemies[i];
            if (e->state == ENEMY_INACTIVE || e->state == ENEMY_DEAD || e->hp <= 0) continue;
            float dx = e->position.x - c.x, dz = e->position.z - c.z;
            float d = vec3_len_xz(dx, dz);
            if (d > bomb_radius) continue;
            Vec3 dir = d > .001f ? (Vec3){dx/d,0,dz/d} : (Vec3){0,0,1};
            apply_enemy_hit(state, i, e->hp, dir, 11, 8, true);
        }
    }
}

static void update_enemies(GameState *state, float dt) {
    rebuild_spatial_grid(state);

    const float px = state->player.position.x;
    const float pz = state->player.position.z;
    int active_count = 0;

    for (int i = 0; i < MAX_ENEMIES; ++i) {
        EnemyState *e = &state->enemies[i];
        EnemyAux *aux = &g_ctx.enemy_aux[i];

        if (aux->hit_flash > 0.0f) {
            aux->hit_flash -= dt;
            if (aux->hit_flash < 0.0f) aux->hit_flash = 0.0f;
        }

        switch (e->state) {
            case ENEMY_INACTIVE:
                break;

            case ENEMY_ALIVE: {
                active_count++;
                aux->anim_phase += dt * 7.5f;

                /* Active surrounding pathfinding */
                float to_px = px - e->position.x;
                float to_pz = pz - e->position.z;
                float dist_p = vec3_len_xz(to_px, to_pz);

                float desired_x = px;
                float desired_z = pz;
                if (dist_p < 14.0f) {
                    /* Orbit slowly around player to create dynamic encirclement */
                    aux->orbit_angle = wrap_angle(aux->orbit_angle + dt * 0.22f * ((i & 1) ? 1.0f : -1.0f));
                    desired_x = px + sinf(aux->orbit_angle) * aux->preferred_radius;
                    desired_z = pz + cosf(aux->orbit_angle) * aux->preferred_radius;
                }

                float steer_x = desired_x - e->position.x;
                float steer_z = desired_z - e->position.z;
                float steer_len = vec3_len_xz(steer_x, steer_z);
                if (steer_len > 0.05f) {
                    steer_x /= steer_len;
                    steer_z /= steer_len;
                } else {
                    steer_x = 0.0f;
                    steer_z = 0.0f;
                }

                /* Crowd separation using spatial hash grid */
                float sep_x = 0.0f;
                float sep_z = 0.0f;
                int cx = (int)floorf((e->position.x - GRID_WORLD_MIN) / GRID_CELL_SIZE);
                int cz = (int)floorf((e->position.z - GRID_WORLD_MIN) / GRID_CELL_SIZE);
                const float min_sep = ENEMY_SEPARATION_RADIUS;
                const float min_sep_sq = min_sep * min_sep;

                for (int dz = -1; dz <= 1; ++dz) {
                    int nz = cz + dz;
                    if (nz < 0 || nz >= GRID_DIM) continue;
                    for (int dx = -1; dx <= 1; ++dx) {
                        int nx = cx + dx;
                        if (nx < 0 || nx >= GRID_DIM) continue;

                        int other = g_ctx.grid_head[nz * GRID_DIM + nx];
                        while (other != -1) {
                            if (other != i) {
                                float ox = e->position.x - state->enemies[other].position.x;
                                float oz = e->position.z - state->enemies[other].position.z;
                                float dsq = ox * ox + oz * oz;
                                if (dsq < min_sep_sq) {
                                    if (dsq > 1e-5f) {
                                        float d = sqrtf(dsq);
                                        float push = (min_sep - d) / min_sep;
                                        sep_x += (ox / d) * push * 3.6f;
                                        sep_z += (oz / d) * push * 3.6f;
                                    } else {
                                        float a = (float)(i * 37 % 360) * (COMBAT_PI / 180.0f);
                                        sep_x += cosf(a) * 2.5f;
                                        sep_z += sinf(a) * 2.5f;
                                    }
                                }
                            }
                            other = g_ctx.grid_next[other];
                        }
                    }
                }

                /* Soft push away from player center so enemies do not clip inside Lu Bu */
                if (dist_p < PLAYER_SEPARATION_RADIUS) {
                    if (dist_p > 1e-4f) {
                        float push = (PLAYER_SEPARATION_RADIUS - dist_p) / PLAYER_SEPARATION_RADIUS;
                        sep_x -= (to_px / dist_p) * push * 5.0f;
                        sep_z -= (to_pz / dist_p) * push * 5.0f;
                    }
                }

                float target_vx = steer_x * aux->move_speed + sep_x * 2.8f;
                float target_vz = steer_z * aux->move_speed + sep_z * 2.8f;

                /* Clamp horizontal crowd speed */
                float spd = vec3_len_xz(target_vx, target_vz);
                float max_spd = aux->move_speed * 1.45f;
                if (spd > max_spd) {
                    target_vx = (target_vx / spd) * max_spd;
                    target_vz = (target_vz / spd) * max_spd;
                }

                float blend = clampf(dt * 8.0f, 0.0f, 1.0f);
                e->velocity.x = lerpf(e->velocity.x, target_vx, blend);
                e->velocity.y = 0.0f;
                e->velocity.z = lerpf(e->velocity.z, target_vz, blend);

                e->position.x += e->velocity.x * dt;
                e->position.y = 0.0f;
                e->position.z += e->velocity.z * dt;
                confine_to_fortress(&e->position, &e->velocity, 0.6f, 0.0f);

                /* Smoothly recover upright posture and face player */
                e->rotation.x = lerpf(e->rotation.x, 0.0f, clampf(dt * 10.0f, 0.0f, 1.0f));
                e->rotation.y = 0.0f;
                e->rotation.z = lerpf(e->rotation.z, 0.0f, clampf(dt * 10.0f, 0.0f, 1.0f));
                if (dist_p > 0.05f) {
                    float face_yaw = atan2f(to_px, to_pz);
                    e->yaw = turn_towards(e->yaw, face_yaw, dt * 8.5f);
                }

                /* Enemy melee damage when close (scaled by difficulty; player can die at 0 HP) */
                if (aux->attack_cooldown > 0.0f) {
                    aux->attack_cooldown -= dt;
                } else if (dist_p < 2.2f && state->player.action != PLAYER_ULTIMATE_INFERNO) {
                    const DifficultyConfig dcfg = game_get_difficulty_config(state->difficulty);
                    aux->attack_cooldown = rng_range(1.1f, 2.0f);
                    if (state->player.hp > 0.0f) {
                        state->player.hp = clampf(state->player.hp - dcfg.enemy_attack_damage, 0.0f, state->player.max_hp);
                        state->camera.shake_intensity = clampf(state->camera.shake_intensity + 0.14f, 0.0f, 1.5f);
                        if (g_ctx.hit_sfx_cooldown <= 0.0f) {
                            ui_audio_play_sfx(SFX_HIT);
                            g_ctx.hit_sfx_cooldown = 0.12f;
                        }
                    }
                }
                break;
            }

            case ENEMY_KNOCKBACK: {
                active_count++;
                e->state_timer -= dt;
                e->velocity.y += GRAVITY_ACCEL * dt;
                e->position.x += e->velocity.x * dt;
                e->position.y += e->velocity.y * dt;
                e->position.z += e->velocity.z * dt;
                confine_to_fortress(&e->position, &e->velocity, 0.6f, 0.35f);

                /* Initial knockback tilt */
                e->rotation.x += aux->angular_vel.x * 0.45f * dt;
                e->rotation.z += aux->angular_vel.z * 0.35f * dt;

                if (e->state_timer <= 0.0f) {
                    e->state = ENEMY_TUMBLE;
                }
                if (e->position.y < 0.0f) {
                    e->position.y = 0.0f;
                    e->state = ENEMY_TUMBLE;
                }
                break;
            }

            case ENEMY_TUMBLE: {
                active_count++;
                e->velocity.y += GRAVITY_ACCEL * dt;
                e->velocity.x *= (1.0f - clampf(0.45f * dt, 0.0f, 0.9f));
                e->velocity.z *= (1.0f - clampf(0.45f * dt, 0.0f, 0.9f));

                e->position.x += e->velocity.x * dt;
                e->position.y += e->velocity.y * dt;
                e->position.z += e->velocity.z * dt;
                confine_to_fortress(&e->position, &e->velocity, 0.6f, 0.35f);

                /* Mid-air acrobatic tumbling */
                e->rotation.x += aux->angular_vel.x * dt;
                e->rotation.y += aux->angular_vel.y * dt;
                e->rotation.z += aux->angular_vel.z * dt;

                if (aux->inferno_hit && rng_float01() < dt * 18.0f) {
                    Vec3 trail_pos = {e->position.x, e->position.y + 0.7f, e->position.z};
                    Vec3 trail_vel = {rng_range(-0.8f, 0.8f), rng_range(0.8f, 2.2f), rng_range(-0.8f, 0.8f)};
                    spawn_particle(PARTICLE_EMBER, trail_pos, trail_vel,
                                   0.32f, 0.20f, 0.04f, 1.0f, 0.45f, 0.08f, 0.9f);
                }

                if (e->position.y <= 0.0f) {
                    e->position.y = 0.0f;
                    if (!aux->bounced && e->velocity.y < -6.0f) {
                        aux->bounced = true;
                        e->velocity.y = -e->velocity.y * 0.28f;
                        e->velocity.x *= 0.55f;
                        e->velocity.z *= 0.55f;
                        aux->angular_vel.x *= 0.55f;
                        aux->angular_vel.z *= 0.55f;
                        emit_ground_dust(e->position, 3, 0.85f);
                        if (g_ctx.fall_sfx_cooldown <= 0.0f) {
                            ui_audio_play_sfx(SFX_BODY_FALL);
                            g_ctx.fall_sfx_cooldown = 0.08f;
                        }
                    } else {
                        e->velocity.y = 0.0f;
                        e->velocity.x *= 0.35f;
                        e->velocity.z *= 0.35f;
                        e->rotation.x = COMBAT_PI * 0.5f;
                        e->rotation.z = 0.0f;
                        e->state = ENEMY_DOWN;
                        e->state_timer = (e->hp <= 0.0f) ? 0.55f : rng_range(0.95f, 1.45f);
                        emit_ground_dust(e->position, 2, 0.6f);
                        if (g_ctx.fall_sfx_cooldown <= 0.0f) {
                            ui_audio_play_sfx(SFX_BODY_FALL);
                            g_ctx.fall_sfx_cooldown = 0.08f;
                        }
                    }
                }
                break;
            }

            case ENEMY_DOWN: {
                active_count++;
                e->state_timer -= dt;
                /* Ground slide friction */
                float friction = clampf(1.0f - 7.0f * dt, 0.0f, 1.0f);
                e->velocity.x *= friction;
                e->velocity.z *= friction;
                e->position.x += e->velocity.x * dt;
                e->position.z += e->velocity.z * dt;
                e->position.y = 0.0f;
                confine_to_fortress(&e->position, &e->velocity, 0.6f, 0.0f);

                if (e->state_timer <= 0.0f) {
                    if (e->hp <= 0.0f) {
                        e->state = ENEMY_DEAD;
                        e->state_timer = 1.4f;
                    } else {
                        /* Recover and rejoin the encirclement */
                        e->state = ENEMY_ALIVE;
                        e->state_timer = 0.0f;
                        aux->inferno_hit = false;
                    }
                }
                break;
            }

            case ENEMY_DEAD: {
                e->state_timer -= dt;
                /* Sink slightly into battlefield dust before recycling slot */
                if (e->state_timer < 0.6f) {
                    e->position.y -= dt * 0.9f;
                }
                if (e->state_timer <= 0.0f) {
                    e->state = ENEMY_INACTIVE;
                    e->position.y = 0.0f;
                }
                break;
            }
        }
    }

    /* Continuously maintain 100-200 active soldiers on the battlefield */
    g_ctx.reinforce_timer -= dt;
    if (active_count < TARGET_ENEMY_COUNT && g_ctx.reinforce_timer <= 0.0f) {
        int needed = TARGET_ENEMY_COUNT - active_count;
        int batch = (active_count < MIN_ENEMY_COUNT) ? needed : (needed > 10 ? 10 : needed);
        int spawned = 0;

        for (int i = 0; i < MAX_ENEMIES && spawned < batch; ++i) {
            if (state->enemies[i].state == ENEMY_INACTIVE) {
                spawn_enemy_at_slot(state, i, 22.0f, 36.0f);
                spawned++;
                active_count++;
            }
        }
        g_ctx.reinforce_timer = (active_count < MIN_ENEMY_COUNT) ? 0.05f : 0.45f;
    }

    state->active_enemy_count = active_count;
}

/* -------------------------------------------------------------------------- */
/* Player Combat, Attacks, Inferno Ultimate & Auto Demo AI                    */
/* -------------------------------------------------------------------------- */

static void start_melee_attack(GameState *state, int combo_step) {
    PlayerState *p = &state->player;
    /* 起手即震動，保留較強的既有震幅；命中時再疊加打擊回饋。 */
    float swing_shake = combo_step == 1 ? 0.18f : (combo_step == 2 ? 0.24f : 0.33f);
    state->camera.shake_intensity = fmaxf(state->camera.shake_intensity, swing_shake);
    p->combo_step = combo_step;
    p->action_timer = 0.0f;
    g_ctx.action_elapsed = 0.0f;
    g_ctx.swing_hit_applied = false;
    g_ctx.attack_queued = false;

    float fx = sinf(p->yaw);
    float fz = cosf(p->yaw);

    if (combo_step == 1) {
        p->action = PLAYER_ATTACK_1;
        p->velocity.x = fx * 9.5f;
        p->velocity.z = fz * 9.5f;
        /* Multi-layered fiery halberd arc + white-hot edge + steel-white wind-shear ribbons */
        spawn_slash_arc(SLASH_STYLE_FIRE_CORE, p->position, p->yaw, -1.65f, 1.55f, 1.8f, 5.5f,
                        1.42f, 0.22f, -0.18f, 0.30f, 1.0f, 0.56f, 0.10f);
        spawn_slash_arc(SLASH_STYLE_WHITE_FILAMENT, p->position, p->yaw, -1.58f, 1.50f, 4.1f, 5.75f,
                        1.45f, 0.22f, -0.18f, 0.24f, 1.0f, 0.97f, 0.82f);
        spawn_slash_arc(SLASH_STYLE_WIND_SHEAR, p->position, p->yaw, -1.75f, 1.45f, 2.8f, 5.95f,
                        1.26f, 0.18f, -0.14f, 0.34f, 0.82f, 0.91f, 1.0f);
        spawn_slash_arc(SLASH_STYLE_WIND_SHEAR, p->position, p->yaw, -1.60f, 1.60f, 3.9f, 6.20f,
                        1.58f, 0.26f, -0.20f, 0.30f, 0.92f, 0.96f, 1.0f);
        emit_ground_dust(p->position, 6, 1.3f);
        ui_audio_play_sfx(SFX_SLASH);
    } else if (combo_step == 2) {
        p->action = PLAYER_ATTACK_2;
        p->velocity.x = fx * 11.0f;
        p->velocity.z = fz * 11.0f;
        /* Reverse rising diagonal cleave with intense double white-hot edge & silver air-cut */
        spawn_slash_arc(SLASH_STYLE_FIRE_CORE, p->position, p->yaw, 1.75f, -1.70f, 1.9f, 6.1f,
                        1.52f, -0.34f, 0.24f, 0.32f, 1.0f, 0.50f, 0.08f);
        spawn_slash_arc(SLASH_STYLE_WHITE_FILAMENT, p->position, p->yaw, 1.68f, -1.65f, 4.4f, 6.35f,
                        1.56f, -0.34f, 0.24f, 0.26f, 1.0f, 0.97f, 0.80f);
        spawn_slash_arc(SLASH_STYLE_WIND_SHEAR, p->position, p->yaw, 1.85f, -1.60f, 3.0f, 6.55f,
                        1.32f, -0.28f, 0.20f, 0.36f, 0.80f, 0.90f, 1.0f);
        spawn_slash_arc(SLASH_STYLE_WIND_SHEAR, p->position, p->yaw, 1.65f, -1.78f, 4.2f, 6.80f,
                        1.70f, -0.38f, 0.28f, 0.32f, 0.94f, 0.97f, 1.0f);
        emit_ground_dust(p->position, 8, 1.5f);
        ui_audio_play_sfx(SFX_SLASH);
    } else {
        p->action = PLAYER_ATTACK_3;
        p->velocity.x = fx * 13.5f;
        p->velocity.z = fz * 13.5f;
        /* Full 360-degree Sky Piercer whirlwind cleave with fiery core + silver storm wake */
        spawn_slash_arc(SLASH_STYLE_FIRE_CORE, p->position, p->yaw, -COMBAT_PI, COMBAT_PI, 2.0f, 7.3f,
                        1.36f, 0.16f, 0.12f, 0.42f, 1.0f, 0.46f, 0.06f);
        spawn_slash_arc(SLASH_STYLE_WHITE_FILAMENT, p->position, p->yaw, -COMBAT_PI, COMBAT_PI, 5.2f, 7.65f,
                        1.40f, 0.16f, 0.12f, 0.34f, 1.0f, 0.98f, 0.84f);
        spawn_slash_arc(SLASH_STYLE_WIND_SHEAR, p->position, p->yaw, -COMBAT_PI, COMBAT_PI, 3.6f, 8.1f,
                        1.18f, -0.14f, 0.08f, 0.44f, 0.84f, 0.92f, 1.0f);
        spawn_slash_arc(SLASH_STYLE_WIND_SHEAR, p->position, p->yaw, -COMBAT_PI, COMBAT_PI, 5.0f, 8.4f,
                        1.62f, 0.20f, -0.10f, 0.38f, 0.95f, 0.98f, 1.0f);
        spawn_shockwave(p->position, 1.2f, 7.8f, 1.45f, 0.38f, 1.0f, 0.65f, 0.14f);
        spawn_shockwave(p->position, 0.8f, 6.2f, 0.85f, 0.28f, 0.88f, 0.94f, 1.0f);
        emit_ground_dust(p->position, 16, 2.0f);
        ui_audio_play_sfx(SFX_SLASH);
    }
}

static void start_inferno_ultimate(GameState *state) {
    PlayerState *p = &state->player;
    p->action = PLAYER_ULTIMATE_INFERNO;
    p->action_timer = 0.0f;
    g_ctx.action_elapsed = 0.0f;
    p->combo_step = 0;
    p->ult_charge = 0.0f;
    p->velocity.x = 0.0f;
    p->velocity.z = 0.0f;

    g_ctx.ult_detonated = false;
    g_ctx.attack_queued = false;
    g_ctx.auto_ult_cooldown = 6.5f;

    /* Initial gathering aura shockwave & war drum */
    spawn_shockwave(p->position, 5.5f, 0.6f, 0.9f, 0.42f, 1.0f, 0.45f, 0.08f);
    ui_audio_play_sfx(SFX_WAR_DRUM);
}

static void evaluate_melee_hit(GameState *state) {
    const PlayerState *p = &state->player;
    float reach = 5.4f;
    float half_arc = 1.55f;
    float damage = 48.0f;
    float knock_h = 11.5f;
    float knock_y = 7.2f;
    bool is_finisher = false;

    if (p->action == PLAYER_ATTACK_2) {
        reach = 6.1f;
        half_arc = 1.70f;
        damage = 60.0f;
        knock_h = 13.5f;
        knock_y = 8.8f;
    } else if (p->action == PLAYER_ATTACK_3) {
        reach = 7.6f;
        half_arc = COMBAT_PI + 0.1f;
        damage = 105.0f;
        knock_h = 18.5f;
        knock_y = 12.0f;
        is_finisher = true;
    }

    int hits = 0;
    for (int i = 0; i < MAX_ENEMIES; ++i) {
        EnemyState *e = &state->enemies[i];
        if (e->state != ENEMY_ALIVE && e->state != ENEMY_KNOCKBACK && e->state != ENEMY_TUMBLE) {
            continue;
        }

        float dx = e->position.x - p->position.x;
        float dz = e->position.z - p->position.z;
        float dist = vec3_len_xz(dx, dz);
        if (dist > reach) {
            continue;
        }

        if (half_arc < COMBAT_PI) {
            float angle_to_enemy = atan2f(dx, dz);
            float diff = fabsf(wrap_angle(angle_to_enemy - p->yaw));
            if (diff > half_arc && dist > 1.8f) {
                continue;
            }
        }

        Vec3 kdir;
        if (dist > 1e-4f) {
            kdir.x = dx / dist;
            kdir.y = 0.0f;
            kdir.z = dz / dist;
        } else {
            kdir.x = sinf(p->yaw);
            kdir.y = 0.0f;
            kdir.z = cosf(p->yaw);
        }

        apply_enemy_hit(state, i, damage, kdir,
                        knock_h * rng_range(0.88f, 1.16f),
                        knock_y * rng_range(0.85f, 1.18f),
                        false);
        hits++;
    }

    if (hits > 0) {
        /* Hitstop + camera shake + SFX */
        float stop_dur = is_finisher ? 0.055f : 0.032f;
        if (state->combat.hitstop_timer < stop_dur) {
            state->combat.hitstop_timer = stop_dur;
        }
        float shake_add = is_finisher ? 0.62f : (0.24f + clampf((float)hits * 0.025f, 0.0f, 0.22f));
        state->camera.shake_intensity = clampf(state->camera.shake_intensity + shake_add, 0.0f, 1.5f);

        if (g_ctx.hit_sfx_cooldown <= 0.0f) {
            ui_audio_play_sfx(SFX_HIT);
            g_ctx.hit_sfx_cooldown = 0.05f;
        }
        if (is_finisher) {
            ui_audio_play_sfx(SFX_EXPLOSION);
        }
    }
}

static void detonate_inferno_ultimate(GameState *state) {
    const PlayerState *p = &state->player;
    const float blast_radius = 16.5f;

    emit_inferno_explosion_vfx(p->position);
    ui_audio_play_sfx(SFX_EXPLOSION);

    int hits = 0;
    for (int i = 0; i < MAX_ENEMIES; ++i) {
        EnemyState *e = &state->enemies[i];
        if (e->state == ENEMY_INACTIVE || e->state == ENEMY_DEAD) {
            continue;
        }

        float dx = e->position.x - p->position.x;
        float dz = e->position.z - p->position.z;
        float dist = vec3_len_xz(dx, dz);
        if (dist > blast_radius) {
            continue;
        }

        Vec3 kdir;
        if (dist > 1e-4f) {
            kdir.x = dx / dist;
            kdir.y = 0.0f;
            kdir.z = dz / dist;
        } else {
            float a = rng_range(0.0f, COMBAT_TWO_PI);
            kdir.x = cosf(a);
            kdir.y = 0.0f;
            kdir.z = sinf(a);
        }

        float falloff = 1.0f - (dist / blast_radius) * 0.45f;
        apply_enemy_hit(state, i, 130.0f * falloff, kdir,
                        rng_range(21.0f, 29.0f) * falloff,
                        rng_range(13.5f, 19.5f) * falloff,
                        true);
        hits++;
    }

    state->combat.hitstop_timer = 0.085f;
    state->camera.shake_intensity = 1.45f;
    if (hits > 0 && g_ctx.hit_sfx_cooldown <= 0.0f) {
        ui_audio_play_sfx(SFX_HIT);
        g_ctx.hit_sfx_cooldown = 0.06f;
    }
}

static void get_camera_basis_xz(const GameState *state, float *fwd_x, float *fwd_z,
                                float *right_x, float *right_z) {
    float fx = state->camera.target.x - state->camera.position.x;
    float fz = state->camera.target.z - state->camera.position.z;
    float len = vec3_len_xz(fx, fz);
    if (len < 1e-3f) {
        fx = 0.0f;
        fz = -1.0f;
    } else {
        fx /= len;
        fz /= len;
    }
    *fwd_x = fx;
    *fwd_z = fz;
    /* Right-hand cross (forward x up(0,1,0)) = (-fz, fx) */
    *right_x = -fz;
    *right_z = fx;
}

static void find_densest_enemy_cluster(const GameState *state, Vec3 *out_center, int *out_nearby_count) {
    const float px = state->player.position.x;
    const float pz = state->player.position.z;

    float best_score = -1.0f;
    Vec3 best_pos = {px, 0.0f, pz};
    int nearby_total = 0;

    for (int i = 0; i < MAX_ENEMIES; ++i) {
        if (state->enemies[i].state != ENEMY_ALIVE) continue;
        float dxp = state->enemies[i].position.x - px;
        float dzp = state->enemies[i].position.z - pz;
        float dp = vec3_len_xz(dxp, dzp);
        if (dp <= 12.0f) {
            nearby_total++;
        }

        /* Sample every 3rd enemy as candidate cluster anchor for O(N) performance */
        if ((i % 3) != 0) continue;

        int cx = (int)floorf((state->enemies[i].position.x - GRID_WORLD_MIN) / GRID_CELL_SIZE);
        int cz = (int)floorf((state->enemies[i].position.z - GRID_WORLD_MIN) / GRID_CELL_SIZE);
        int density = 0;
        for (int dz = -1; dz <= 1; ++dz) {
            int nz = cz + dz;
            if (nz < 0 || nz >= GRID_DIM) continue;
            for (int dx = -1; dx <= 1; ++dx) {
                int nx = cx + dx;
                if (nx < 0 || nx >= GRID_DIM) continue;
                int other = g_ctx.grid_head[nz * GRID_DIM + nx];
                while (other != -1) {
                    density++;
                    other = g_ctx.grid_next[other];
                }
            }
        }

        float score = (float)density - dp * 0.18f;
        if (score > best_score) {
            best_score = score;
            best_pos = state->enemies[i].position;
        }
    }

    *out_center = best_pos;
    *out_nearby_count = nearby_total;
}

static void update_player_and_controls(GameState *state, float sim_dt, float raw_dt) {
    PlayerState *p = &state->player;

    float move_x = 0.0f;
    float move_z = 0.0f;
    bool want_attack = false;
    bool want_ult = false;

    if (state->mode == GAME_MODE_MANUAL) {
        float fx, fz, rx, rz;
        get_camera_basis_xz(state, &fx, &fz, &rx, &rz);

        if ((GetAsyncKeyState('W') & 0x8000) || (GetAsyncKeyState(VK_UP) & 0x8000)) {
            move_x += fx;
            move_z += fz;
        }
        if ((GetAsyncKeyState('S') & 0x8000) || (GetAsyncKeyState(VK_DOWN) & 0x8000)) {
            move_x -= fx;
            move_z -= fz;
        }
        if ((GetAsyncKeyState('D') & 0x8000) || (GetAsyncKeyState(VK_RIGHT) & 0x8000)) {
            move_x += rx;
            move_z += rz;
        }
        if ((GetAsyncKeyState('A') & 0x8000) || (GetAsyncKeyState(VK_LEFT) & 0x8000)) {
            move_x -= rx;
            move_z -= rz;
        }

        bool lmb = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        bool rmb = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
        if (lmb && !g_ctx.prev_lmb) {
            want_attack = true;
        }
        if (rmb && !g_ctx.prev_rmb) {
            want_ult = true;
        }
        g_ctx.prev_lmb = lmb;
        g_ctx.prev_rmb = rmb;
    } else {
        /* GAME_MODE_AUTO_DEMO: autonomous Musou combat showcase AI */
        g_ctx.auto_retarget_timer -= raw_dt;
        int nearby_enemies = 0;
        if (g_ctx.auto_retarget_timer <= 0.0f) {
            find_densest_enemy_cluster(state, &g_ctx.auto_target_pos, &nearby_enemies);
            g_ctx.auto_retarget_timer = 0.20f;
        } else {
            for (int i = 0; i < MAX_ENEMIES; ++i) {
                if (state->enemies[i].state == ENEMY_ALIVE) {
                    float d = vec3_len_xz(state->enemies[i].position.x - p->position.x,
                                          state->enemies[i].position.z - p->position.z);
                    if (d <= 12.0f) nearby_enemies++;
                }
            }
        }

        float dx = g_ctx.auto_target_pos.x - p->position.x;
        float dz = g_ctx.auto_target_pos.z - p->position.z;
        float dist = vec3_len_xz(dx, dz);

        if (dist > 1.2f) {
            move_x = dx / dist;
            move_z = dz / dist;
        }

        if (g_ctx.auto_ult_cooldown > 0.0f) {
            g_ctx.auto_ult_cooldown -= raw_dt;
        }

        if (p->ult_charge >= 100.0f && nearby_enemies >= 8 && g_ctx.auto_ult_cooldown <= 0.0f) {
            want_ult = true;
        } else if (dist < 5.6f || nearby_enemies >= 3) {
            want_attack = true;
        }
    }

    float move_len = vec3_len_xz(move_x, move_z);
    if (move_len > 1e-4f) {
        move_x /= move_len;
        move_z /= move_len;
    }

    /* Update combo continuation window */
    if (g_ctx.combo_window_timer > 0.0f) {
        g_ctx.combo_window_timer -= sim_dt;
        if (g_ctx.combo_window_timer <= 0.0f) {
            g_ctx.combo_window_timer = 0.0f;
            if (p->action == PLAYER_IDLE || p->action == PLAYER_RUN) {
                p->combo_step = 0;
            }
        }
    }

    /* Handle Inferno Ultimate trigger (can cancel normal attacks/movement) */
    if (want_ult && p->ult_charge >= 100.0f && p->action != PLAYER_ULTIMATE_INFERNO) {
        start_inferno_ultimate(state);
    }

    /* Active PlayerAction state machine */
    if (p->action == PLAYER_ULTIMATE_INFERNO) {
        /* Use raw_dt for cinematic timeline so slow-motion duration stays crisp */
        g_ctx.action_elapsed += raw_dt;
        float elapsed = g_ctx.action_elapsed;
        p->action_timer = elapsed * (1.50f / 1.35f);

        if (elapsed < 0.45f) {
            /* Phase 1: dramatic zoom-in (positive zoom_offset) & slow-motion buildup */
            float t = clampf(elapsed / 0.45f, 0.0f, 1.0f);
            state->camera.zoom_offset = lerpf(state->camera.zoom_offset, 3.8f, clampf(raw_dt * 10.0f, 0.0f, 1.0f));
            state->combat.time_scale = lerpf(state->combat.time_scale, 0.20f, clampf(raw_dt * 12.0f, 0.0f, 1.0f));
            state->camera.shake_intensity = clampf(state->camera.shake_intensity + raw_dt * 0.4f * t, 0.0f, 0.35f);

            /* Swirling flame vortex particles gathering around Lu Bu */
            for (int k = 0; k < 3; ++k) {
                float a = rng_range(0.0f, COMBAT_TWO_PI);
                float r = rng_range(2.2f, 5.5f) * (1.0f - 0.55f * t);
                Vec3 pos = {p->position.x + cosf(a) * r, rng_range(0.2f, 2.0f), p->position.z + sinf(a) * r};
                Vec3 vel = {-cosf(a) * 5.0f - sinf(a) * 4.0f, rng_range(1.5f, 4.5f), -sinf(a) * 5.0f + cosf(a) * 4.0f};
                spawn_particle(PARTICLE_EMBER, pos, vel, 0.36f, 0.20f, 0.05f, 1.0f, 0.50f, 0.08f, 1.0f);
            }
        } else {
            /* Phase 2: detonation! */
            if (!g_ctx.ult_detonated) {
                g_ctx.ult_detonated = true;
                detonate_inferno_ultimate(state);
            }
            /* Phase 3: smooth recovery of zoom and time_scale */
            state->camera.zoom_offset = lerpf(state->camera.zoom_offset, 0.0f, clampf(raw_dt * 4.5f, 0.0f, 1.0f));
            state->combat.time_scale = lerpf(state->combat.time_scale, 1.0f, clampf(raw_dt * 5.0f, 0.0f, 1.0f));
        }

        if (elapsed >= 1.35f) {
            p->action = PLAYER_IDLE;
            p->action_timer = 0.0f;
            g_ctx.action_elapsed = 0.0f;
            state->camera.zoom_offset = 0.0f;
            state->combat.time_scale = 1.0f;
        }
    } else if (p->action == PLAYER_ATTACK_1 || p->action == PLAYER_ATTACK_2 || p->action == PLAYER_ATTACK_3) {
        /* Smoothly ensure camera zoom/time_scale return to normal */
        state->camera.zoom_offset = lerpf(state->camera.zoom_offset, 0.0f, clampf(raw_dt * 6.0f, 0.0f, 1.0f));
        state->combat.time_scale = lerpf(state->combat.time_scale, 1.0f, clampf(raw_dt * 8.0f, 0.0f, 1.0f));

        if (want_attack) {
            g_ctx.attack_queued = true;
        }

        float total_dur = (p->action == PLAYER_ATTACK_1) ? 0.34f :
                          ((p->action == PLAYER_ATTACK_2) ? 0.36f : 0.48f);
        float lubu_dur = (p->action == PLAYER_ATTACK_1) ? 0.46f :
                         ((p->action == PLAYER_ATTACK_2) ? 0.52f : 0.68f);
        float prev_elapsed = g_ctx.action_elapsed;
        g_ctx.action_elapsed += sim_dt;
        float progress = clampf(g_ctx.action_elapsed / total_dur, 0.0f, 1.0f);
        p->action_timer = progress * lubu_dur;

        /* Slight steering into swing */
        if (move_len > 0.1f && progress < 0.35f) {
            float target_yaw = atan2f(move_x, move_z);
            p->yaw = turn_towards(p->yaw, target_yaw, sim_dt * 12.0f);
        }

        /* Forward lunge with friction */
        float lunge_drag = clampf(1.0f - 6.5f * sim_dt, 0.0f, 1.0f);
        p->velocity.x *= lunge_drag;
        p->velocity.z *= lunge_drag;
        p->position.x += p->velocity.x * sim_dt;
        p->position.z += p->velocity.z * sim_dt;
        confine_to_fortress(&p->position, &p->velocity, 0.85f, 0.0f);

        /* Emit razor-sharp tangential halberd sparks & silver wind streaks along swing arc */
        g_ctx.trail_emit_timer -= sim_dt;
        if (g_ctx.trail_emit_timer <= 0.0f && progress < 0.78f) {
            g_ctx.trail_emit_timer = 0.012f;
            float dir_sign = (p->action == PLAYER_ATTACK_2) ? -1.0f : 1.0f;
            float sweep_span = (p->action == PLAYER_ATTACK_3) ? COMBAT_PI : 1.6f;
            float sweep_ang = p->yaw + lerpf(-sweep_span, sweep_span, progress) * dir_sign;
            float r = (p->action == PLAYER_ATTACK_3) ? 6.4f : ((p->action == PLAYER_ATTACK_2) ? 5.2f : 4.6f);
            float tx = cosf(sweep_ang) * dir_sign;
            float tz = -sinf(sweep_ang) * dir_sign;
            float blade_y = 1.42f + rng_range(-0.18f, 0.22f);

            /* Blazing tangential molten spark shedding off blade tip */
            for (int k = 0; k < 2; ++k) {
                float rr = r * rng_range(0.75f, 1.08f);
                Vec3 tpos = {p->position.x + sinf(sweep_ang) * rr, blade_y, p->position.z + cosf(sweep_ang) * rr};
                float spd = rng_range(12.0f, 24.0f);
                Vec3 tvel = {
                    tx * spd + sinf(sweep_ang) * rng_range(2.0f, 7.0f),
                    rng_range(-1.2f, 4.8f),
                    tz * spd + cosf(sweep_ang) * rng_range(2.0f, 7.0f)
                };
                spawn_particle(PARTICLE_SPARK, tpos, tvel,
                               rng_range(0.14f, 0.30f),
                               rng_range(0.07f, 0.13f), 0.015f,
                               1.0f, rng_range(0.55f, 0.85f), 0.12f, 1.0f);
            }

            /* Crisp silver-white wind-shear speed line */
            Vec3 wpos = {p->position.x + sinf(sweep_ang) * (r * 0.92f), blade_y - 0.10f,
                         p->position.z + cosf(sweep_ang) * (r * 0.92f)};
            float wspd = rng_range(14.0f, 22.0f);
            Vec3 wvel = {tx * wspd, rng_range(-0.6f, 1.2f), tz * wspd};
            spawn_particle(PARTICLE_WIND_STREAK, wpos, wvel,
                           rng_range(0.14f, 0.24f),
                           rng_range(0.09f, 0.15f), 0.02f,
                           0.86f, 0.93f, 1.0f, 0.85f);
        }

        /* Trigger hit check at peak swing frame */
        if (!g_ctx.swing_hit_applied && prev_elapsed < total_dur * 0.45f && g_ctx.action_elapsed >= total_dur * 0.45f) {
            g_ctx.swing_hit_applied = true;
            evaluate_melee_hit(state);
        } else if (!g_ctx.swing_hit_applied && g_ctx.action_elapsed >= total_dur) {
            g_ctx.swing_hit_applied = true;
            evaluate_melee_hit(state);
        }

        if (g_ctx.action_elapsed >= total_dur) {
            if (g_ctx.attack_queued) {
                int next_step = (p->combo_step % 3) + 1;
                if (move_len > 0.1f) {
                    p->yaw = atan2f(move_x, move_z);
                }
                start_melee_attack(state, next_step);
            } else {
                p->action = (move_len > 0.1f) ? PLAYER_RUN : PLAYER_IDLE;
                p->action_timer = 0.0f;
                g_ctx.action_elapsed = 0.0f;
                g_ctx.swing_hit_applied = false;
                g_ctx.combo_window_timer = 0.65f;
            }
        }
    } else {
        /* Idle or Running */
        state->camera.zoom_offset = lerpf(state->camera.zoom_offset, 0.0f, clampf(raw_dt * 6.0f, 0.0f, 1.0f));
        state->combat.time_scale = lerpf(state->combat.time_scale, 1.0f, clampf(raw_dt * 8.0f, 0.0f, 1.0f));

        const float run_speed = 11.2f;
        if (move_len > 0.1f) {
            p->action = PLAYER_RUN;
            p->velocity.x = lerpf(p->velocity.x, move_x * run_speed, clampf(sim_dt * 14.0f, 0.0f, 1.0f));
            p->velocity.z = lerpf(p->velocity.z, move_z * run_speed, clampf(sim_dt * 14.0f, 0.0f, 1.0f));
            float target_yaw = atan2f(move_x, move_z);
            p->yaw = turn_towards(p->yaw, target_yaw, sim_dt * 15.0f);
        } else {
            p->action = PLAYER_IDLE;
            float stop_drag = clampf(1.0f - 14.0f * sim_dt, 0.0f, 1.0f);
            p->velocity.x *= stop_drag;
            p->velocity.z *= stop_drag;
        }

        p->position.x += p->velocity.x * sim_dt;
        p->position.y = 0.0f;
        p->position.z += p->velocity.z * sim_dt;
        confine_to_fortress(&p->position, &p->velocity, 0.85f, 0.0f);

        if (want_attack) {
            int next_step = (g_ctx.combo_window_timer > 0.0f) ? ((p->combo_step % 3) + 1) : 1;
            if (move_len > 0.1f) {
                p->yaw = atan2f(move_x, move_z);
            }
            start_melee_attack(state, next_step);
        }
    }
}

/* -------------------------------------------------------------------------- */
/* VFX Pool Update                                                            */
/* -------------------------------------------------------------------------- */

static void update_vfx(float dt) {
    for (int i = 0; i < MAX_PARTICLES; ++i) {
        Particle *p = &g_ctx.particles[i];
        if (!p->active) continue;

        p->age += dt;
        if (p->age >= p->lifetime) {
            p->active = false;
            continue;
        }

        if (p->kind == PARTICLE_SPARK) {
            p->vel.y += GRAVITY_ACCEL * 0.62f * dt;
            float drag = 1.0f - clampf(1.6f * dt, 0.0f, 0.85f);
            p->vel.x *= drag;
            p->vel.z *= drag;
        } else if (p->kind == PARTICLE_WIND_STREAK) {
            float drag = 1.0f - clampf(3.2f * dt, 0.0f, 0.9f);
            p->vel.x *= drag;
            p->vel.y *= drag;
            p->vel.z *= drag;
        } else if (p->kind == PARTICLE_DEBRIS) {
            p->vel.y += GRAVITY_ACCEL * 0.95f * dt;
            p->spin += dt * 14.0f;
        } else if (p->kind == PARTICLE_STARBURST) {
            p->spin += dt * 4.5f;
        } else if (p->kind == PARTICLE_EMBER) {
            p->vel.y += 1.6f * dt;
            p->vel.x *= (1.0f - clampf(1.2f * dt, 0.0f, 0.9f));
            p->vel.z *= (1.0f - clampf(1.2f * dt, 0.0f, 0.9f));
        } else if (p->kind == PARTICLE_FIRE_PLUME) {
            p->vel.x *= (1.0f - clampf(2.6f * dt, 0.0f, 0.9f));
            p->vel.y += 2.2f * dt;
            p->vel.z *= (1.0f - clampf(2.6f * dt, 0.0f, 0.9f));
        } else if (p->kind == PARTICLE_DUST) {
            p->vel.x *= (1.0f - clampf(3.0f * dt, 0.0f, 0.9f));
            p->vel.y *= (1.0f - clampf(2.0f * dt, 0.0f, 0.9f));
            p->vel.z *= (1.0f - clampf(3.0f * dt, 0.0f, 0.9f));
        }

        p->pos.x += p->vel.x * dt;
        p->pos.y += p->vel.y * dt;
        p->pos.z += p->vel.z * dt;

        if (p->pos.y < 0.04f && (p->kind == PARTICLE_SPARK || p->kind == PARTICLE_DEBRIS)) {
            p->pos.y = 0.04f;
            p->vel.y = -p->vel.y * 0.35f;
            p->vel.x *= 0.72f;
            p->vel.z *= 0.72f;
        }
    }

    for (int i = 0; i < MAX_SLASH_ARCS; ++i) {
        if (!g_ctx.slash_arcs[i].active) continue;
        g_ctx.slash_arcs[i].age += dt;
        if (g_ctx.slash_arcs[i].age >= g_ctx.slash_arcs[i].lifetime) {
            g_ctx.slash_arcs[i].active = false;
        }
    }

    for (int i = 0; i < MAX_SHOCKWAVES; ++i) {
        if (!g_ctx.shockwaves[i].active) continue;
        g_ctx.shockwaves[i].age += dt;
        if (g_ctx.shockwaves[i].age >= g_ctx.shockwaves[i].lifetime) {
            g_ctx.shockwaves[i].active = false;
        }
    }
}

/* -------------------------------------------------------------------------- */
/* Procedural Realistic Soldier Texture Atlas & Welded Human Anatomy Builder  */
/* -------------------------------------------------------------------------- */

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

#define SOLDIER_ATLAS_W 512
#define SOLDIER_ATLAS_H 512

static GLuint s_soldier_tex = 0;
static bool s_soldier_tex_ready = false;
static bool s_soldier_atlas_baked = false;
static uint8_t s_soldier_pixels[SOLDIER_ATLAS_W * SOLDIER_ATLAS_H * 4];

static float sol_hash2(int x, int y) {
    uint32_t h = (uint32_t)(x * 374761393 + y * 668265263);
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= (h >> 16);
    return (float)(h & 0xFFFFu) / 65535.0f;
}

static float sol_vnoise(float x, float y) {
    int ix = (int)floorf(x), iy = (int)floorf(y);
    float fx = x - (float)ix, fy = y - (float)iy;
    float ux = fx * fx * (3.0f - 2.0f * fx);
    float uy = fy * fy * (3.0f - 2.0f * fy);
    float a = sol_hash2(ix, iy), b = sol_hash2(ix + 1, iy);
    float c = sol_hash2(ix, iy + 1), d = sol_hash2(ix + 1, iy + 1);
    return a + (b - a) * ux + (c - a) * uy + (a - b - c + d) * ux * uy;
}

static float sol_fbm(float x, float y) {
    return 0.55f * sol_vnoise(x, y) + 0.30f * sol_vnoise(x * 2.1f, y * 2.1f) + 0.15f * sol_vnoise(x * 4.2f, y * 4.2f);
}

static float sol_smooth01(float t) {
    t = clampf(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static void sol_put_px(int x, int y, float r, float g, float b) {
    if (x < 0 || x >= SOLDIER_ATLAS_W || y < 0 || y >= SOLDIER_ATLAS_H) return;
    size_t idx = ((size_t)y * SOLDIER_ATLAS_W + (size_t)x) * 4u;
    s_soldier_pixels[idx + 0] = (uint8_t)(clampf(r, 0.0f, 1.0f) * 255.0f);
    s_soldier_pixels[idx + 1] = (uint8_t)(clampf(g, 0.0f, 1.0f) * 255.0f);
    s_soldier_pixels[idx + 2] = (uint8_t)(clampf(b, 0.0f, 1.0f) * 255.0f);
    s_soldier_pixels[idx + 3] = 255u;
}

static void ensure_soldier_atlas(void) {
    if (!s_soldier_atlas_baked) {
        /* 1. 撌虫? (0..255, 0..255)嚗神撖行慰頠ㄚ?萎?摰?憿?蝝?蝜??寥?嚗◢暺?擃?*/
        for (int y = 0; y < 256; ++y) {
            float v = (float)y / 255.0f;
            for (int x = 0; x < 256; ++x) {
                float u = (float)x / 255.0f; /* u=0.5 ?箸迤??(+Z) */
                float dx = (u - 0.5f) * 2.0f;
                float adx = fabsf(dx);
                float grain = sol_fbm(u * 44.0f, v * 44.0f) * 0.05f - 0.025f;

                float r = 0.73f + grain - 0.08f * adx * adx;
                float g = 0.54f + grain * 0.8f - 0.07f * adx * adx;
                float b = 0.43f + grain * 0.6f - 0.05f * adx * adx;

                if (v < 0.23f) {
                    float sh = sol_smooth01((0.23f - v) / 0.14f) * 0.22f;
                    r -= sh; g -= sh * 0.9f; b -= sh * 0.8f;
                }

                /* 曌餅??蔣?撒蝧?*/
                float bridge = expf(-(dx * dx / 0.0024f + (v - 0.50f) * (v - 0.50f) / 0.013f));
                r += bridge * 0.08f; g += bridge * 0.07f; b += bridge * 0.06f;
                float nostril = expf(-((adx - 0.036f) * (adx - 0.036f) / 0.00045f + (v - 0.42f) * (v - 0.42f) / 0.0005f));
                r *= (1.0f - 0.58f * nostril); g *= (1.0f - 0.62f * nostril); b *= (1.0f - 0.62f * nostril);

                /* ?潛版?神撖阡???*/
                float socket = expf(-((adx - 0.155f) * (adx - 0.155f) / 0.006f + (v - 0.565f) * (v - 0.565f) / 0.0025f));
                r -= socket * 0.15f; g -= socket * 0.14f; b -= socket * 0.12f;

                float ex = (adx - 0.155f) / 0.064f;
                float ey = (v - 0.564f) / 0.022f;
                float ed = ex * ex + ey * ey;
                if (ed < 1.0f) {
                    float m = sol_smooth01((1.0f - ed) * 3.0f);
                    float sr = 0.84f, sg = 0.81f, sb = 0.78f;
                    float ix = (adx - 0.150f) / 0.031f;
                    float iy = (v - 0.566f) / 0.020f;
                    if (ix * ix + iy * iy < 1.0f) {
                        sr = 0.12f; sg = 0.08f; sb = 0.06f;
                        float hl = expf(-((adx - 0.140f) * (adx - 0.140f) / 0.00008f + (v - 0.573f) * (v - 0.573f) / 0.00008f));
                        sr += hl * 0.75f; sg += hl * 0.75f; sb += hl * 0.75f;
                    }
                    if (ey > 0.42f) { sr *= 0.35f; sg *= 0.30f; sb *= 0.28f; }
                    r = r * (1.0f - m) + sr * m;
                    g = g * (1.0f - m) + sg * m;
                    b = b * (1.0f - m) + sb * m;
                }

                /* ?芰瘥?撌血??嚗??憛? */
                float bx = adx - 0.068f;
                if (bx > -0.015f && bx < 0.19f) {
                    float by = 0.605f + bx * 0.14f - bx * bx * 0.25f;
                    float bw = 0.017f * (1.0f - clampf(bx / 0.20f, 0.0f, 1.0f) * 0.6f);
                    float bd = fabsf(v - by) / fmaxf(0.003f, bw);
                    if (bd < 1.25f) {
                        float bm = sol_smooth01(1.25f - bd) * sol_smooth01((bx + 0.015f) / 0.025f);
                        r = r * (1.0f - bm * 0.85f) + 0.07f * bm;
                        g = g * (1.0f - bm * 0.85f) + 0.06f * bm;
                        b = b * (1.0f - bm * 0.85f) + 0.06f * bm;
                    }
                }

                /* ?游???撌游凝擛腦 */
                if (adx < 0.092f && v > 0.31f && v < 0.37f) {
                    float lx = adx / 0.092f;
                    float lm = sol_smooth01(1.0f - lx * lx) * expf(-(v - 0.34f) * (v - 0.34f) / 0.00035f);
                    float seam = expf(-(v - 0.34f) * (v - 0.34f) / 0.00003f);
                    r = r * (1.0f - lm * 0.75f) + (0.52f - 0.28f * seam) * lm * 0.75f;
                    g = g * (1.0f - lm * 0.75f) + (0.32f - 0.20f * seam) * lm * 0.75f;
                    b = b * (1.0f - lm * 0.75f) + (0.28f - 0.18f * seam) * lm * 0.75f;
                }
                if (v > 0.22f && v < 0.38f && adx < 0.34f) {
                    float st = sol_smooth01(1.0f - adx / 0.34f) * sol_vnoise(u * 130.0f, v * 130.0f) * 0.10f;
                    r -= st; g -= st * 0.9f; b -= st * 0.8f;
                }

                /* ?拚洽???阡?擃?*/
                if (adx > 0.43f && v > 0.32f) {
                    float st = sol_fbm(u * 80.0f, v * 22.0f);
                    r = 0.07f + 0.05f * st; g = 0.06f + 0.04f * st; b = 0.07f + 0.05f * st;
                }

                /* 憿?蝝?蝜??寥??剖葆嚗: 0.67..0.77嚗?*/
                if (v >= 0.67f && v <= 0.77f) {
                    float wv = 0.04f * sinf(u * 180.0f) * cosf(v * 220.0f);
                    float edge_ao = sol_smooth01((v - 0.67f) / 0.018f) * sol_smooth01((0.77f - v) / 0.018f);
                    r = (0.48f + wv) * (0.55f + 0.45f * edge_ao);
                    g = (0.19f + wv * 0.5f) * (0.55f + 0.45f * edge_ao);
                    b = (0.15f + wv * 0.4f) * (0.55f + 0.45f * edge_ao);
                } else if (v > 0.77f) {
                    /* ?剝??垣?楛暺???*/
                    float st = sol_fbm(u * 90.0f, v * 28.0f);
                    r = 0.07f + 0.06f * st; g = 0.06f + 0.05f * st; b = 0.07f + 0.06f * st;
                }

                sol_put_px(x, y, r, g, b);
            }
        }

        /* 2. ?喃? (256..511, 0..255)嚗神撖衣?璉??株?莎??蝡?頠葦?拍??蝝?摮?????楠??嚗?*/
        for (int y = 0; y < 256; ++y) {
            float v = (float)y / 255.0f;
            for (int x = 0; x < 256; ++x) {
                float u = (float)x / 255.0f; /* u=0.5 ?箄?脫迤銝剖亢 */
                float hide = sol_fbm(u * 36.0f, v * 36.0f) * 0.10f - 0.05f;
                float micro = sol_vnoise(u * 120.0f, v * 120.0f) * 0.04f;

                float base_r = 0.43f + hide + micro;
                float base_g = 0.21f + hide * 0.55f + micro * 0.5f;
                float base_b = 0.15f + hide * 0.40f + micro * 0.4f;

                /* ?蝡?頠葦?拍?筑??瘛梁葦 AO嚗??典??????詨??拙?霅瑁?桃嚗?*/
                float adx = fabsf(u - 0.5f);
                float px_d = (adx - 0.135f) / 0.105f;
                float py_d = (v - 0.64f) / 0.21f;
                float box_d = fmaxf(fabsf(px_d), fabsf(py_d));
                if (box_d < 1.05f && box_d > 0.86f) {
                    /* 瘛梯?桅蝮怎?皞局 */
                    base_r *= 0.48f; base_g *= 0.45f; base_b *= 0.45f;
                } else if (box_d <= 0.86f) {
                    /* ?貊?凝?賊???*/
                    float dome = (1.0f - box_d * box_d * 0.65f);
                    base_r *= (0.95f + 0.22f * dome);
                    base_g *= (0.95f + 0.20f * dome);
                    base_b *= (0.95f + 0.18f * dome);
                }

                /* 銝璈怠?撅斤??桃蝮怎??????*/
                if (v < 0.38f) {
                    float band = fmodf(v * 8.0f, 1.0f);
                    float seam = sol_smooth01(band / 0.16f);
                    base_r *= (0.62f + 0.38f * seam);
                    base_g *= (0.62f + 0.38f * seam);
                    base_b *= (0.62f + 0.38f * seam);
                }

                /* ??桅?園??????蝬?*/
                float rx = fmodf(u * 10.0f, 1.0f) - 0.5f;
                float ry = fmodf(v * 10.0f, 1.0f) - 0.5f;
                if ((v < 0.08f || v > 0.92f || fabs(adx - 0.25f) < 0.04f) && (rx * rx + ry * ry < 0.025f)) {
                    base_r = 0.58f; base_g = 0.45f; base_b = 0.26f;
                }

                sol_put_px(256 + x, y, base_r, base_g, base_b);
            }
        }

        /* 3. 撌虫? (0..255, 256..511)嚗???(y:0..127) 蝐喟蝎獄撣﹝蝜?嚗???(y:128..255) 瘛梁???啗仆撣介 */
        for (int y = 0; y < 128; ++y) {
            float v = (float)y / 127.0f;
            for (int x = 0; x < 256; ++x) {
                float u = (float)x / 255.0f;
                float weave = 0.035f * (sinf(u * 210.0f) + cosf(v * 210.0f));
                float fold = 0.84f + 0.16f * sinf(u * 26.0f + sol_fbm(u * 8.0f, v * 8.0f) * 3.0f);
                float dirt = 0.85f + 0.15f * v;
                float c = (0.62f + weave) * fold * dirt;
                sol_put_px(x, 256 + y, c * 1.02f, c * 0.98f, c * 0.89f);
            }
        }
        for (int y = 128; y < 256; ++y) {
            float v = (float)(y - 128) / 127.0f;
            for (int x = 0; x < 256; ++x) {
                float u = (float)x / 255.0f;
                float weave = 0.02f * sinf(u * 190.0f) * cosf(v * 190.0f);
                float fold = 0.78f + 0.22f * cosf(u * 22.0f + sol_fbm(u * 6.0f, v * 6.0f) * 2.5f);
                float c = (0.22f + weave) * fold;
                sol_put_px(x, 256 + y, c * 0.94f, c * 0.97f, c * 1.08f);
            }
        }

        /* 4. ?喃? (256..511, 256..511)嚗?
         * y:0..85   -> 蝝?鈭文?蝥?蝬?風????
         * y:86..170 -> 暺撖祈撣嗉?甇?葉?耦?日瘚桅??唳
         * y:171..255-> 撖??銵瑽賢?瑽?蝝?*/
        for (int y = 0; y < 86; ++y) {
            float v = (float)y / 85.0f;
            for (int x = 0; x < 256; ++x) {
                float u = (float)x / 255.0f;
                float wrap1 = fabsf(sinf((u * 3.0f + v * 5.0f) * COMBAT_PI));
                float wrap2 = fabsf(sinf((u * 3.0f - v * 5.0f) * COMBAT_PI));
                float band = 0.62f + 0.38f * fmaxf(wrap1, wrap2);
                float hide = sol_fbm(u * 30.0f, v * 30.0f) * 0.08f;
                sol_put_px(256 + x, 256 + y, (0.42f + hide) * band, (0.20f + hide * 0.5f) * band, (0.15f + hide * 0.4f) * band);
            }
        }
        for (int y = 86; y < 171; ++y) {
            float v = (float)(y - 86) / 84.0f;
            for (int x = 0; x < 256; ++x) {
                float u = (float)x / 255.0f;
                float edge = sol_smooth01(v / 0.12f) * sol_smooth01((1.0f - v) / 0.12f);
                float r = 0.14f * (0.6f + 0.4f * edge);
                float g = 0.14f * (0.6f + 0.4f * edge);
                float b = 0.15f * (0.6f + 0.4f * edge);

                /* 甇?葉憭格迤?耦?日嚗??撣嗅????鋆??撅?瘥? 8.5x嚗蝙蝡?銝??暹迤?? */
                float dx = (u - 0.5f) * 8.5f;
                float dy = (v - 0.5f) * 1.15f;
                float d = sqrtf(dx * dx + dy * dy);
                if (d < 0.42f) {
                    float rim = (d > 0.30f) ? 1.15f : (0.78f + 0.35f * (1.0f - d / 0.30f));
                    r = 0.38f * rim; g = 0.35f * rim; b = 0.31f * rim;
                }
                sol_put_px(256 + x, 256 + y, r, g, b);
            }
        }
        for (int y = 171; y < 256; ++y) {
            float v = (float)(y - 171) / 84.0f;
            for (int x = 0; x < 256; ++x) {
                float u = (float)x / 255.0f;
                float gr = sol_fbm(u * 40.0f, v * 100.0f) * 0.06f;
                float st = (u < 0.30f) ? (0.48f + 0.28f * (u / 0.30f)) : (0.78f + 0.18f * sol_smooth01((u - 0.6f) / 0.4f));
                float s = clampf(st + gr, 0.0f, 1.0f);
                sol_put_px(256 + x, 256 + y, s * 0.90f, s * 0.93f, s * 0.98f);
            }
        }

        s_soldier_atlas_baked = true;
    }

    if (!s_soldier_tex_ready && wglGetCurrentContext() != NULL) {
        glGenTextures(1, &s_soldier_tex);
        glBindTexture(GL_TEXTURE_2D, s_soldier_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, SOLDIER_ATLAS_W, SOLDIER_ATLAS_H, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, s_soldier_pixels);
        glBindTexture(GL_TEXTURE_2D, 0);
        s_soldier_tex_ready = true;
    }
}

typedef struct {
    float m[9];
    float tx, ty, tz;
} EnemyXform;

typedef struct {
    float cx, y, cz;
    float rx, rz;
    float nose_or_pec; /* >0 ?貉?韏瑚?, <0 ?曌餅?蝒絲 */
    float u0, u1, v_uv;
} SolRing;

static const float k_ring10[11][2] = {
    { 1.000000f,  0.000000f}, { 0.809017f,  0.587785f},
    { 0.309017f,  0.951057f}, {-0.309017f,  0.951057f},
    {-0.809017f,  0.587785f}, {-1.000000f,  0.000000f},
    {-0.809017f, -0.587785f}, {-0.309017f, -0.951057f},
    { 0.309017f, -0.951057f}, { 0.809017f, -0.587785f},
    { 1.000000f,  0.000000f}
};

static const float k_ring8[9][2] = {
    { 1.000000f,  0.000000f}, { 0.707107f,  0.707107f},
    { 0.000000f,  1.000000f}, {-0.707107f,  0.707107f},
    {-1.000000f,  0.000000f}, {-0.707107f, -0.707107f},
    { 0.000000f, -1.000000f}, { 0.707107f, -0.707107f},
    { 1.000000f,  0.000000f}
};

static EnemyXform make_enemy_xform(const EnemyState *e) {
    float cx = cosf(e->rotation.x), sx = sinf(e->rotation.x);
    float cz = cosf(e->rotation.z), sz = sinf(e->rotation.z);
    float yaw = e->yaw + e->rotation.y;
    float cy = cosf(yaw), sy = sinf(yaw);

    EnemyXform xf;
    xf.m[0] = cy * cz;
    xf.m[1] = -cy * sz * cx + sy * sx;
    xf.m[2] =  cy * sz * sx + sy * cx;
    xf.m[3] = sz;
    xf.m[4] = cz * cx;
    xf.m[5] = -cz * sx;
    xf.m[6] = -sy * cz;
    xf.m[7] =  sy * sz * cx + cy * sx;
    xf.m[8] = -sy * sz * sx + cy * cx;
    xf.tx = e->position.x;
    xf.ty = e->position.y;
    xf.tz = e->position.z;
    return xf;
}

static Vec3 xf_point(const EnemyXform *xf, float lx, float ly, float lz) {
    Vec3 o;
    o.x = xf->tx + xf->m[0] * lx + xf->m[1] * ly + xf->m[2] * lz;
    o.y = xf->ty + xf->m[3] * lx + xf->m[4] * ly + xf->m[5] * lz;
    o.z = xf->tz + xf->m[6] * lx + xf->m[7] * ly + xf->m[8] * lz;
    return o;
}

static Vec3 xf_normal(const EnemyXform *xf, float nx, float ny, float nz) {
    float len = sqrtf(nx * nx + ny * ny + nz * nz);
    if (len > 1e-5f) {
        float inv = 1.0f / len;
        nx *= inv; ny *= inv; nz *= inv;
    }
    Vec3 o;
    o.x = xf->m[0] * nx + xf->m[1] * ny + xf->m[2] * nz;
    o.y = xf->m[3] * nx + xf->m[4] * ny + xf->m[5] * nz;
    o.z = xf->m[6] * nx + xf->m[7] * ny + xf->m[8] * nz;
    return o;
}

static void push_tex_tri(
    int *count, int max_verts,
    Vec3 p0, Vec3 n0, float u0, float v0,
    Vec3 p1, Vec3 n1, float u1, float v1,
    Vec3 p2, Vec3 n2, float u2, float v2,
    float r, float g, float b, float a
) {
    if (*count + 3 > max_verts) return;
    LitBatchVertex *v = &g_ctx.enemy_verts[*count];
    v[0] = (LitBatchVertex){p0.x, p0.y, p0.z, n0.x, n0.y, n0.z, u0, v0, r, g, b, a};
    v[1] = (LitBatchVertex){p1.x, p1.y, p1.z, n1.x, n1.y, n1.z, u1, v1, r, g, b, a};
    v[2] = (LitBatchVertex){p2.x, p2.y, p2.z, n2.x, n2.y, n2.z, u2, v2, r, g, b, a};
    *count += 3;
}

/* ????撟單?鈭粹?蝬脫嚗?菜迤?Ｘ? +Z嚗 s = +1 撠???/?貊鞎澆?甇?葉 u_mid嚗?*/
static void push_welded_chain(
    int *count, const EnemyXform *xf,
    const SolRing *rings, int rcount, int segs,
    bool cylindrical_uv,
    float tr, float tg, float tb, float alpha
) {
    const float (*tab)[2] = (segs == 10) ? k_ring10 : k_ring8;
    Vec3 pos[10][11];
    Vec3 nor[10][11];
    if (rcount < 2 || rcount > 10) return;

    for (int r = 0; r < rcount; ++r) {
        for (int i = 0; i <= segs; ++i) {
            float c = tab[i][0]; /* +X 撌???*/
            float s = tab[i][1]; /* +Z 甇??/? */
            float rx = rings[r].rx;
            float rz = rings[r].rz;
            if (rings[r].nose_or_pec > 0.0f) {
                float front = fmaxf(0.0f, s);
                rz += front * front * 0.016f * rings[r].nose_or_pec;
            } else if (rings[r].nose_or_pec < 0.0f) {
                float front = fmaxf(0.0f, s);
                rz += powf(front, 6.0f) * expf(-c * c * 18.0f) * 0.020f * (-rings[r].nose_or_pec);
            }
            pos[r][i] = xf_point(xf, rings[r].cx + c * rx, rings[r].y, rings[r].cz + s * rz);
        }
    }

    for (int r = 0; r < rcount; ++r) {
        int rp = (r > 0) ? (r - 1) : 0;
        int rn = (r + 1 < rcount) ? (r + 1) : (rcount - 1);
        for (int i = 0; i < segs; ++i) {
            int ip = (i + segs - 1) % segs;
            int in = (i + 1) % segs;
            Vec3 t = {pos[r][in].x - pos[r][ip].x, pos[r][in].y - pos[r][ip].y, pos[r][in].z - pos[r][ip].z};
            Vec3 v = {pos[rn][i].x - pos[rp][i].x, pos[rn][i].y - pos[rp][i].y, pos[rn][i].z - pos[rp][i].z};
            /* 憭? V x T ?? */
            Vec3 n = {
                v.y * t.z - v.z * t.y,
                v.z * t.x - v.x * t.z,
                v.x * t.y - v.y * t.x
            };
            float l = sqrtf(n.x * n.x + n.y * n.y + n.z * n.z);
            if (l > 1e-6f) { n.x /= l; n.y /= l; n.z /= l; }
            nor[r][i] = n;
        }
        nor[r][segs] = nor[r][0];
    }

    for (int r = 0; r < rcount - 1; ++r) {
        for (int i = 0; i < segs; ++i) {
            float f0 = (float)i / (float)segs;
            float f1 = (float)(i + 1) / (float)segs;
            float u_a, u_b;
            if (cylindrical_uv) {
                /* tab[i]: s = sin(2*pi*f), 甇? +Z ??f = 0.25 -> 撠?鞎澆?銝剖亢 0.5嚗?撌血撟單?撅??∠蝮?*/
                float d0 = f0 - 0.25f;
                if (d0 >  0.5f) d0 -= 1.0f;
                if (d0 < -0.5f) d0 += 1.0f;
                float d1 = f1 - 0.25f;
                if (d1 >  0.5f) d1 -= 1.0f;
                if (d1 < -0.5f) d1 += 1.0f;
                if (fabsf(d1 - d0) > 0.5f) {
                    d1 = (d0 > 0.0f) ? 0.5f : -0.5f;
                }
                u_a = rings[r].u0 + (rings[r].u1 - rings[r].u0) * clampf(0.5f + d0, 0.0f, 1.0f);
                u_b = rings[r].u0 + (rings[r].u1 - rings[r].u0) * clampf(0.5f + d1, 0.0f, 1.0f);
            } else {
                float w0 = 1.0f - fabsf(f0 * 2.0f - 1.0f);
                float w1 = 1.0f - fabsf(f1 * 2.0f - 1.0f);
                u_a = rings[r].u0 + (rings[r].u1 - rings[r].u0) * w0;
                u_b = rings[r].u0 + (rings[r].u1 - rings[r].u0) * w1;
            }

            push_tex_tri(count, MAX_ENEMY_BATCH_VERTS,
                         pos[r][i],     nor[r][i],     u_a, rings[r].v_uv,
                         pos[r][i + 1], nor[r][i + 1], u_b, rings[r].v_uv,
                         pos[r + 1][i + 1], nor[r + 1][i + 1], u_b, rings[r + 1].v_uv,
                         tr, tg, tb, alpha);
            push_tex_tri(count, MAX_ENEMY_BATCH_VERTS,
                         pos[r][i],     nor[r][i],     u_a, rings[r].v_uv,
                         pos[r + 1][i + 1], nor[r + 1][i + 1], u_b, rings[r + 1].v_uv,
                         pos[r + 1][i], nor[r + 1][i], u_a, rings[r + 1].v_uv,
                         tr, tg, tb, alpha);
        }
    }
}

/* ???祕???ａ?嚗?畾蛛?銴脰/銵??嚗?銝挾嚗???霅瑁?嚗?函??仿?蝭???像皛?蝺?雿??芰蝡票??憛?銝脰嚗?*/
static void push_articulated_limb(
    int *count, const EnemyXform *xf,
    float root_x, float root_y, float root_z,
    float abduct_rad,
    float upper_len, float upper_pitch,
    float lower_len, float lower_pitch,
    const float r_profile[5],
    float up_u0, float up_u1, float up_v0, float up_v1,
    float lo_u0, float lo_u1, float lo_v0, float lo_v1,
    float tr, float tg, float tb, float alpha,
    float *out_end_x, float *out_end_y, float *out_end_z
) {
    float t_frac[5] = {0.0f, 0.52f, 1.0f, 1.52f, 2.0f};
    float sa = sinf(abduct_rad), ca = cosf(abduct_rad);
    float su = sinf(upper_pitch), cu = cosf(upper_pitch);
    float sl = sinf(lower_pitch), cl = cosf(lower_pitch);

    Vec3 dir_u = {sa * cu, -ca * cu, su};
    Vec3 dir_l = {sa * cl, -ca * cl, sl};

    Vec3 joint = {
        root_x + dir_u.x * upper_len,
        root_y + dir_u.y * upper_len,
        root_z + dir_u.z * upper_len
    };
    Vec3 end_pt = {
        joint.x + dir_l.x * lower_len,
        joint.y + dir_l.y * lower_len,
        joint.z + dir_l.z * lower_len
    };
    if (out_end_x) *out_end_x = end_pt.x;
    if (out_end_y) *out_end_y = end_pt.y;
    if (out_end_z) *out_end_z = end_pt.z;

    Vec3 pos[5][9];
    Vec3 nor[5][9];

    for (int k = 0; k < 5; ++k) {
        Vec3 c_pt, axis;
        if (t_frac[k] <= 1.0f) {
            float f = t_frac[k];
            c_pt = (Vec3){root_x + dir_u.x * (upper_len * f),
                          root_y + dir_u.y * (upper_len * f),
                          root_z + dir_u.z * (upper_len * f)};
            axis = (k == 2)
                ? vec3_normalize((Vec3){dir_u.x + dir_l.x, dir_u.y + dir_l.y, dir_u.z + dir_l.z})
                : dir_u;
        } else {
            float f = t_frac[k] - 1.0f;
            c_pt = (Vec3){joint.x + dir_l.x * (lower_len * f),
                          joint.y + dir_l.y * (lower_len * f),
                          joint.z + dir_l.z * (lower_len * f)};
            axis = dir_l;
        }

        Vec3 ref_x = {1.0f, 0.0f, 0.0f};
        Vec3 fwd_v = vec3_normalize(vec3_cross(axis, ref_x));
        Vec3 right_v = vec3_normalize(vec3_cross(fwd_v, axis));

        float rad = r_profile[k];
        for (int i = 0; i <= 8; ++i) {
            float c = k_ring8[i][0], s = k_ring8[i][1];
            float lx = c_pt.x + right_v.x * (c * rad) + fwd_v.x * (s * rad * 1.06f);
            float ly = c_pt.y + right_v.y * (c * rad) + fwd_v.y * (s * rad * 1.06f);
            float lz = c_pt.z + right_v.z * (c * rad) + fwd_v.z * (s * rad * 1.06f);
            pos[k][i] = xf_point(xf, lx, ly, lz);

            float nx = right_v.x * c + fwd_v.x * s;
            float ny = right_v.y * c + fwd_v.y * s;
            float nz = right_v.z * c + fwd_v.z * s;
            nor[k][i] = xf_normal(xf, nx, ny, nz);
        }
    }

    for (int k = 0; k < 4; ++k) {
        bool is_upper = (k < 2);
        float tu0 = is_upper ? up_u0 : lo_u0;
        float tu1 = is_upper ? up_u1 : lo_u1;
        float tv_a = is_upper ? lerpf(up_v0, up_v1, (float)k * 0.5f) : lerpf(lo_v0, lo_v1, (float)(k - 2) * 0.5f);
        float tv_b = is_upper ? lerpf(up_v0, up_v1, (float)(k + 1) * 0.5f) : lerpf(lo_v0, lo_v1, (float)(k - 1) * 0.5f);

        for (int i = 0; i < 8; ++i) {
            float w0 = 1.0f - fabsf(((float)i / 8.0f) * 2.0f - 1.0f);
            float w1 = 1.0f - fabsf(((float)(i + 1) / 8.0f) * 2.0f - 1.0f);
            float ua = tu0 + (tu1 - tu0) * w0;
            float ub = tu0 + (tu1 - tu0) * w1;

            push_tex_tri(count, MAX_ENEMY_BATCH_VERTS,
                         pos[k][i],         nor[k][i],         ua, tv_a,
                         pos[k][i + 1],     nor[k][i + 1],     ub, tv_a,
                         pos[k + 1][i + 1], nor[k + 1][i + 1], ub, tv_b,
                         tr, tg, tb, alpha);
            push_tex_tri(count, MAX_ENEMY_BATCH_VERTS,
                         pos[k][i],         nor[k][i],         ua, tv_a,
                         pos[k + 1][i + 1], nor[k + 1][i + 1], ub, tv_b,
                         pos[k + 1][i],     nor[k + 1][i],     ua, tv_b,
                         tr, tg, tb, alpha);
        }
    }
}

/* 鞎澆??航撘批漲?神撖行?Ｙ?脰?????蝝??拍???霅瑞??剜?莎? */
static void push_textured_apron(
    int *count, const EnemyXform *xf,
    float y0, float y1,
    float rx0, float rz0, float rx1, float rz1,
    float ang_center, float ang_half,
    float u0, float u1, float v0, float v1,
    float tr, float tg, float tb, float alpha
) {
    Vec3 bp[6], tp[6], nr[6];
    for (int i = 0; i <= 5; ++i) {
        float f = (float)i / 5.0f;
        float a = ang_center + (f - 0.5f) * (2.0f * ang_half);
        float sa = sinf(a), ca = cosf(a);
        bp[i] = xf_point(xf, sa * rx0, y0, ca * rz0);
        tp[i] = xf_point(xf, sa * rx1, y1, ca * rz1);
        nr[i] = xf_normal(xf, sa, 0.12f, ca);
    }
    for (int i = 0; i < 5; ++i) {
        float ua = u0 + (u1 - u0) * ((float)i / 5.0f);
        float ub = u0 + (u1 - u0) * ((float)(i + 1) / 5.0f);
        push_tex_tri(count, MAX_ENEMY_BATCH_VERTS,
                     bp[i], nr[i], ua, v0,
                     bp[i + 1], nr[i + 1], ub, v0,
                     tp[i + 1], nr[i + 1], ub, v1,
                     tr, tg, tb, alpha);
        push_tex_tri(count, MAX_ENEMY_BATCH_VERTS,
                     bp[i], nr[i], ua, v0,
                     tp[i + 1], nr[i + 1], ub, v1,
                     tp[i], nr[i], ua, v1,
                     tr, tg, tb, alpha);
    }
}

/* 撖怠祕??銵瑽賡????⊥??萄嚗移皞???雿蔭瘝踵??∟遘?辣隡賂? */
static void push_realistic_weapon(
    int *count, const EnemyXform *xf,
    float hx, float hy, float hz,
    float pitch_rad, bool is_sword,
    float tr, float tg, float tb, float alpha
) {
    /* 甇血?孵???嚗窒 (0, cos(pitch), sin(pitch)) ??銝?箏 */
    float cp = cosf(pitch_rad), sp = sinf(pitch_rad);
    Vec3 axis = {0.0f, cp, sp};
    Vec3 right_v = {1.0f, 0.0f, 0.0f};
    Vec3 fwd_v = {0.0f, -sp, cp};

    if (is_sword) {
        /* 1. 蝥???嚗擐????撅蕉??? */
        float seg_t[4] = {-0.14f, 0.02f, 0.03f, 0.065f};
        float seg_rx[4] = {0.018f, 0.016f, 0.048f, 0.036f};
        float seg_rz[4] = {0.018f, 0.016f, 0.020f, 0.016f};
        for (int k = 0; k < 3; ++k) {
            if (k == 1) continue;
            float u0 = (k == 0) ? 0.55f : 0.72f;
            float v_uv = (k == 0) ? 0.55f : 0.75f;
            for (int i = 0; i < 6; ++i) {
                float a0 = (COMBAT_TWO_PI * (float)i) / 6.0f;
                float a1 = (COMBAT_TWO_PI * (float)(i + 1)) / 6.0f;
                float c0 = cosf(a0), s0 = sinf(a0), c1 = cosf(a1), s1 = sinf(a1);
                Vec3 p00 = xf_point(xf, hx + c0 * seg_rx[k], hy + axis.y * seg_t[k] + fwd_v.y * s0 * seg_rz[k], hz + axis.z * seg_t[k] + fwd_v.z * s0 * seg_rz[k]);
                Vec3 p10 = xf_point(xf, hx + c1 * seg_rx[k], hy + axis.y * seg_t[k] + fwd_v.y * s1 * seg_rz[k], hz + axis.z * seg_t[k] + fwd_v.z * s1 * seg_rz[k]);
                Vec3 p01 = xf_point(xf, hx + c0 * seg_rx[k + 1], hy + axis.y * seg_t[k + 1] + fwd_v.y * s0 * seg_rz[k + 1], hz + axis.z * seg_t[k + 1] + fwd_v.z * s0 * seg_rz[k + 1]);
                Vec3 p11 = xf_point(xf, hx + c1 * seg_rx[k + 1], hy + axis.y * seg_t[k + 1] + fwd_v.y * s1 * seg_rz[k + 1], hz + axis.z * seg_t[k + 1] + fwd_v.z * s1 * seg_rz[k + 1]);
                Vec3 n = xf_normal(xf, c0, fwd_v.y * s0, fwd_v.z * s0);
                push_tex_tri(count, MAX_ENEMY_BATCH_VERTS, p00, n, u0, v_uv, p10, n, u0 + 0.1f, v_uv, p11, n, u0 + 0.1f, v_uv + 0.05f, tr, tg, tb, alpha);
                push_tex_tri(count, MAX_ENEMY_BATCH_VERTS, p00, n, u0, v_uv, p11, n, u0 + 0.1f, v_uv + 0.05f, p01, n, u0, v_uv + 0.05f, tr, tg, tb, alpha);
            }
        }

        /* 2. 撖怠祕銵瑽賢??潸敶ａ??慰???寥 -> ?澈?嗆? -> ?喳??嚗?*/
        float b0 = 0.062f, bm = 0.72f, bt = 0.90f;
        float w0 = 0.026f, wm = 0.020f, th = 0.008f;
        float ox[4] = {-1.0f, 0.0f, 1.0f, 0.0f};
        float oz[4] = { 0.0f, 1.0f, 0.0f,-1.0f};
        Vec3 vb[4], vm[4], vt;
        for (int i = 0; i < 4; ++i) {
            vb[i] = xf_point(xf, hx + right_v.x * (ox[i] * w0), hy + axis.y * b0 + fwd_v.y * (oz[i] * th), hz + axis.z * b0 + fwd_v.z * (oz[i] * th));
            vm[i] = xf_point(xf, hx + right_v.x * (ox[i] * wm), hy + axis.y * bm + fwd_v.y * (oz[i] * th * 0.7f), hz + axis.z * bm + fwd_v.z * (oz[i] * th * 0.7f));
        }
        vt = xf_point(xf, hx, hy + axis.y * bt, hz + axis.z * bt);
        for (int i = 0; i < 4; ++i) {
            int j = (i + 1) & 3;
            Vec3 n = xf_normal(xf, (ox[i] + ox[j]) * 0.5f, fwd_v.y * (oz[i] + oz[j]), fwd_v.z * (oz[i] + oz[j]));
            float ua = (i & 1) ? 0.54f : 0.98f;
            float ub = (j & 1) ? 0.54f : 0.98f;
            push_tex_tri(count, MAX_ENEMY_BATCH_VERTS, vb[i], n, ua, 0.86f, vb[j], n, ub, 0.86f, vm[j], n, ub, 0.95f, tr, tg, tb, alpha);
            push_tex_tri(count, MAX_ENEMY_BATCH_VERTS, vb[i], n, ua, 0.86f, vm[j], n, ub, 0.95f, vm[i], n, ua, 0.95f, tr, tg, tb, alpha);
            push_tex_tri(count, MAX_ENEMY_BATCH_VERTS, vm[i], n, ua, 0.95f, vm[j], n, ub, 0.95f, vt, n, 0.98f, 0.99f, tr, tg, tb, alpha);
        }
    } else {
        /* 1. ??函??瑟?獢?(-0.82m .. +1.22m) ???蝯脩?蝝? */
        for (int pass = 0; pass < 2; ++pass) {
            float t0 = (pass == 0) ? -0.82f : 1.06f;
            float t1 = (pass == 0) ?  1.22f : 1.22f;
            float r0 = (pass == 0) ?  0.015f : 0.044f;
            float r1 = (pass == 0) ?  0.016f : 0.018f;
            float cr = (pass == 0) ? tr * 0.82f : tr * 1.15f;
            float cg = (pass == 0) ? tg * 0.70f : tg * 0.25f;
            float cb = (pass == 0) ? tb * 0.55f : tb * 0.25f;
            float u0 = 0.55f, v0 = (pass == 0) ? 0.54f : 0.12f;
            for (int i = 0; i < 6; ++i) {
                float a0 = (COMBAT_TWO_PI * (float)i) / 6.0f;
                float a1 = (COMBAT_TWO_PI * (float)(i + 1)) / 6.0f;
                float c0 = cosf(a0), s0 = sinf(a0), c1 = cosf(a1), s1 = sinf(a1);
                Vec3 p00 = xf_point(xf, hx + c0 * r0, hy + axis.y * t0 + fwd_v.y * s0 * r0, hz + axis.z * t0 + fwd_v.z * s0 * r0);
                Vec3 p10 = xf_point(xf, hx + c1 * r0, hy + axis.y * t0 + fwd_v.y * s1 * r0, hz + axis.z * t0 + fwd_v.z * s1 * r0);
                Vec3 p01 = xf_point(xf, hx + c0 * r1, hy + axis.y * t1 + fwd_v.y * s0 * r1, hz + axis.z * t1 + fwd_v.z * s1 * r1);
                Vec3 p11 = xf_point(xf, hx + c1 * r1, hy + axis.y * t1 + fwd_v.y * s1 * r1, hz + axis.z * t1 + fwd_v.z * s1 * r1);
                Vec3 n = xf_normal(xf, c0, fwd_v.y * s0, fwd_v.z * s0);
                push_tex_tri(count, MAX_ENEMY_BATCH_VERTS, p00, n, u0, v0, p10, n, u0 + 0.12f, v0, p11, n, u0 + 0.12f, v0 + 0.08f, cr, cg, cb, alpha);
                push_tex_tri(count, MAX_ENEMY_BATCH_VERTS, p00, n, u0, v0, p11, n, u0 + 0.12f, v0 + 0.08f, p01, n, u0, v0 + 0.08f, cr, cg, cb, alpha);
            }
        }

        /* 2. ?唾?銵瑽賢??潭?撠?(+1.21m .. +1.60m) */
        float b0 = 1.21f, bm = 1.36f, bt = 1.60f;
        float w0 = 0.018f, wm = 0.032f, th = 0.011f;
        float ox[4] = {-1.0f, 0.0f, 1.0f, 0.0f};
        float oz[4] = { 0.0f, 1.0f, 0.0f,-1.0f};
        Vec3 vb[4], vm[4], vt;
        for (int i = 0; i < 4; ++i) {
            vb[i] = xf_point(xf, hx + ox[i] * w0, hy + axis.y * b0 + fwd_v.y * oz[i] * th * 0.7f, hz + axis.z * b0 + fwd_v.z * oz[i] * th * 0.7f);
            vm[i] = xf_point(xf, hx + ox[i] * wm, hy + axis.y * bm + fwd_v.y * oz[i] * th, hz + axis.z * bm + fwd_v.z * oz[i] * th);
        }
        vt = xf_point(xf, hx, hy + axis.y * bt, hz + axis.z * bt);
        for (int i = 0; i < 4; ++i) {
            int j = (i + 1) & 3;
            Vec3 n = xf_normal(xf, (ox[i] + ox[j]) * 0.5f, fwd_v.y * (oz[i] + oz[j]), fwd_v.z * (oz[i] + oz[j]));
            float ua = (i & 1) ? 0.54f : 0.98f;
            float ub = (j & 1) ? 0.54f : 0.98f;
            push_tex_tri(count, MAX_ENEMY_BATCH_VERTS, vb[i], n, ua, 0.86f, vb[j], n, ub, 0.86f, vm[j], n, ub, 0.94f, tr, tg, tb, alpha);
            push_tex_tri(count, MAX_ENEMY_BATCH_VERTS, vb[i], n, ua, 0.86f, vm[j], n, ub, 0.94f, vm[i], n, ua, 0.94f, tr, tg, tb, alpha);
            push_tex_tri(count, MAX_ENEMY_BATCH_VERTS, vm[i], n, ua, 0.94f, vm[j], n, ub, 0.94f, vt, n, 0.98f, 0.99f, tr, tg, tb, alpha);
        }
    }
}

static void push_vfx_tri(int *count, int max_verts,
                         Vec3 a, float ar, float ag, float ab, float aa,
                         Vec3 b, float br, float bg, float bb, float ba,
                         Vec3 c, float cr, float cg, float cb, float ca) {
    if (*count + 3 > max_verts) return;
    VfxBatchVertex *v = &g_ctx.vfx_verts[*count];
    v[0] = (VfxBatchVertex){a.x, a.y, a.z, ar, ag, ab, aa};
    v[1] = (VfxBatchVertex){b.x, b.y, b.z, br, bg, bb, ba};
    v[2] = (VfxBatchVertex){c.x, c.y, c.z, cr, cg, cb, ca};
    *count += 3;
}

static void render_batched_enemies_and_shadows(const GameState *state) {
    ensure_soldier_atlas();

    int enemy_vert_count = 0;
    int shadow_vert_count = 0;

    for (int i = 0; i < MAX_ENEMIES; ++i) {
        const EnemyState *e = &state->enemies[i];
        if (e->state == ENEMY_INACTIVE) continue;

        const EnemyAux *aux = &g_ctx.enemy_aux[i];
        float alpha = 1.0f;
        if (e->state == ENEMY_DEAD) {
            alpha = clampf(e->state_timer / 1.4f, 0.0f, 1.0f);
        }

        EnemyXform xf = make_enemy_xform(e);
        float phase = aux->anim_phase;
        float bob = (e->state == ENEMY_ALIVE) ? fabsf(sinf(phase)) * 0.038f : 0.0f;
        float stride = (e->state == ENEMY_ALIVE) ? sinf(phase) * 0.42f : 0.0f;
        float flash = clampf(aux->hit_flash / 0.22f, 0.0f, 1.0f);
        bool is_swordsman = ((i & 1) == 1);

        /* ??????擃漁?腹嚗像??????(1,1,1) 隞亙??游??曄?摨?撖怠祕?釭鞎澆?蝝啁? */
        float tr = lerpf(0.96f, 1.45f, flash);
        float tg = lerpf(0.95f, 1.25f, flash);
        float tb = lerpf(0.94f, 0.85f, flash);

        /* 1. ?祕 7.5 ?剛澈?????剝鈭?蝬脫嚗_uv ?湔????Tile (0,0) [0.01..0.49] ?改?蝺?撖怠祕?垣擃鳴?嚗?*/
        const SolRing head_chain[9] = {
            {0.0f, 1.39f + bob, -0.004f, 0.056f, 0.056f,  0.0f, 0.01f, 0.49f, 0.02f}, /* ?豢 */
            {0.0f, 1.45f + bob, -0.002f, 0.049f, 0.051f,  0.0f, 0.01f, 0.49f, 0.10f}, /* ?訾葉 */
            {0.0f, 1.49f + bob,  0.008f, 0.060f, 0.074f, -0.3f, 0.01f, 0.49f, 0.15f}, /* 銝毀銝? */
            {0.0f, 1.54f + bob,  0.010f, 0.072f, 0.089f, -1.1f, 0.01f, 0.49f, 0.24f}, /* ?游???3D 曌餅? */
            {0.0f, 1.59f + bob,  0.006f, 0.075f, 0.092f, -0.6f, 0.01f, 0.49f, 0.30f}, /* ???撘?*/
            {0.0f, 1.63f + bob,  0.002f, 0.076f, 0.092f,  0.0f, 0.01f, 0.49f, 0.37f}, /* 憿?蝝??寥? */
            {0.0f, 1.67f + bob, -0.004f, 0.066f, 0.080f,  0.0f, 0.01f, 0.49f, 0.43f}, /* 憓券?憿梢?擃?*/
            {0.0f, 1.70f + bob, -0.008f, 0.032f, 0.036f,  0.0f, 0.01f, 0.49f, 0.46f}, /* 蝺??垣擃桅姣 */
            {0.0f, 1.74f + bob, -0.010f, 0.022f, 0.024f,  0.0f, 0.01f, 0.49f, 0.49f}  /* 撠???*/
        };
        push_welded_chain(&enemy_vert_count, &xf, head_chain, 9, 10, true, tr, tg, tb, alpha);

        /* 2. ???函?鞎澆?????鈭粹?頠撟對??踹?頝刻票??憛?UV 銝脰嚗? */
        /* 2a. 蝐喟蝎獄撣銵????(Tile 0,1 銝? v:0.52..0.73) */
        const SolRing skirt_chain[2] = {
            {0.0f, 0.73f + bob, 0.0f, 0.188f, 0.132f, 0.0f, 0.02f, 0.48f, 0.53f},
            {0.0f, 0.89f + bob, 0.0f, 0.156f, 0.112f, 0.0f, 0.02f, 0.48f, 0.72f}
        };
        push_welded_chain(&enemy_vert_count, &xf, skirt_chain, 2, 10, true, tr, tg, tb, alpha);

        /* 2b. 暺??嗉撖祈撣?(Tile 1,1 銝剜挾 v:0.68..0.82) */
        const SolRing belt_chain[2] = {
            {0.0f, 0.88f + bob, 0.000f, 0.158f, 0.114f, 0.0f, 0.52f, 0.98f, 0.68f},
            {0.0f, 0.97f + bob, 0.002f, 0.153f, 0.110f, 0.2f, 0.52f, 0.98f, 0.82f}
        };
        push_welded_chain(&enemy_vert_count, &xf, belt_chain, 2, 10, true, tr, tg, tb, alpha);

        /* 2c. 撖怠祕蝝??????拍 (Tile 1,0 v:0.02..0.48) */
        const SolRing cuirass_chain[4] = {
            {0.0f, 0.96f + bob, 0.002f, 0.151f, 0.109f, 0.2f, 0.52f, 0.98f, 0.03f},
            {0.0f, 1.10f + bob, 0.004f, 0.166f, 0.118f, 0.5f, 0.52f, 0.98f, 0.18f},
            {0.0f, 1.26f + bob, 0.008f, 0.188f, 0.130f, 1.0f, 0.52f, 0.98f, 0.36f},
            {0.0f, 1.37f + bob, 0.002f, 0.192f, 0.122f, 0.5f, 0.52f, 0.98f, 0.48f}
        };
        push_welded_chain(&enemy_vert_count, &xf, cuirass_chain, 4, 10, true, tr, tg, tb, alpha);

        /* 2d. ???嗆??抵?蝐喟鈭日??扯﹝? (Tile 0,1 v:0.54..0.72) */
        const SolRing collar_chain[2] = {
            {0.0f, 1.36f + bob,  0.002f, 0.188f, 0.120f, 0.3f, 0.02f, 0.48f, 0.55f},
            {0.0f, 1.42f + bob, -0.002f, 0.068f, 0.066f, 0.0f, 0.02f, 0.48f, 0.72f}
        };
        push_welded_chain(&enemy_vert_count, &xf, collar_chain, 2, 10, true, tr, tg, tb, alpha);

        /* ??膜暻餃??拚??璉?怨撣塚??芰??銝???蝡荔?敺孵?瘨?抵??亦葦嚗? */
        for (int s = -1; s <= 1; s += 2) {
            const SolRing sh_dome[3] = {
                {(float)s * 0.176f, 1.29f + bob, 0.0f, 0.068f, 0.072f, 0.0f, 0.02f, 0.48f, 0.65f},
                {(float)s * 0.172f, 1.35f + bob, 0.0f, 0.058f, 0.062f, 0.0f, 0.02f, 0.48f, 0.70f},
                {(float)s * 0.155f, 1.38f + bob, 0.0f, 0.025f, 0.028f, 0.0f, 0.02f, 0.48f, 0.73f}
            };
            push_welded_chain(&enemy_vert_count, &xf, sh_dome, 3, 8, false, tr, tg, tb, alpha);

            float sa_ang = (s > 0) ? (0.5f * COMBAT_PI) : (-0.5f * COMBAT_PI);
            push_textured_apron(&enemy_vert_count, &xf, 1.31f + bob, 1.40f + bob,
                                0.215f, 0.128f, 0.135f, 0.092f, sa_ang, 0.75f,
                                0.56f, 0.94f, 0.04f, 0.22f, tr, tg, tb, alpha);
        }

        /* 鞎澆?????Ｙ?璉???脰?敺??拍 */
        push_textured_apron(&enemy_vert_count, &xf, 0.52f + bob, 0.89f + bob,
                            0.126f, 0.148f, 0.114f, 0.116f, 0.0f, 0.62f,
                            0.60f, 0.90f, 0.04f, 0.36f, tr, tg, tb, alpha);
        push_textured_apron(&enemy_vert_count, &xf, 0.58f + bob, 0.89f + bob,
                            0.140f, 0.142f, 0.122f, 0.116f, COMBAT_PI, 0.68f,
                            0.60f, 0.90f, 0.04f, 0.36f, tr * 0.9f, tg * 0.9f, tb * 0.9f, alpha);

        /* 3. ?祕??敶??嚗?畾菜楛?啁?蝐仆 Tile(0,1) v:0.76..0.98嚗?畾萇?璉漱????Tile(1,1) v:0.51..0.66嚗銝脰嚗? */
        static const float leg_r[5] = {0.088f, 0.098f, 0.060f, 0.056f, 0.042f};
        for (int s = -1; s <= 1; s += 2) {
            float hip_x = (float)s * 0.096f;
            float hip_y = 0.86f + bob;
            float hip_pitch = (float)s * stride;
            float knee_flex = (e->state == ENEMY_ALIVE)
                ? (0.14f + 0.42f * fmaxf(0.0f, -(float)s * sinf(phase + 0.5f)))
                : 0.10f;
            float shin_pitch = hip_pitch - knee_flex;
            float ax, ay, az;

            push_articulated_limb(&enemy_vert_count, &xf,
                                  hip_x, hip_y, 0.0f, (float)s * 0.035f,
                                  0.40f, hip_pitch, 0.37f, shin_pitch,
                                  leg_r,
                                  0.02f, 0.48f, 0.98f, 0.77f, /* 憭扯瘛梁撖祈仆 */
                                  0.52f, 0.98f, 0.66f, 0.52f, /* 撠蝝?鈭文?蝬 */
                                  tr, tg, tb, alpha, &ax, &ay, &az);

            const SolRing boot_chain[3] = {
                {ax, ay + 0.02f, az - 0.005f, 0.043f, 0.048f, 0.0f, 0.02f, 0.48f, 0.96f},
                {ax, fmaxf(0.03f, ay - 0.05f), az + 0.032f, 0.048f, 0.088f, 0.0f, 0.02f, 0.48f, 0.88f},
                {ax, fmaxf(0.00f, ay - 0.09f), az + 0.038f, 0.046f, 0.092f, 0.0f, 0.02f, 0.48f, 0.78f}
            };
            push_welded_chain(&enemy_vert_count, &xf, boot_chain, 3, 8, false, tr * 0.72f, tg * 0.72f, tb * 0.75f, alpha);
        }

        /* 4. ?祕??敶???嚗?畾萇掖?圈獄撣祝鋡?Tile(0,1) v:0.52..0.73嚗?畾萇?璉霅瑁? Tile(1,1) v:0.51..0.66嚗銝脰嚗? */
        static const float arm_r[5] = {0.064f, 0.072f, 0.054f, 0.046f, 0.033f};
        float sh_y = 1.33f + bob;
        {
            float l_up = -stride * 0.45f + 0.05f;
            float l_lo = l_up + 0.52f;
            float lx, ly, lz;
            push_articulated_limb(&enemy_vert_count, &xf,
                                  -0.178f, sh_y, 0.0f, -0.14f,
                                  0.26f, l_up, 0.24f, l_lo,
                                  arm_r,
                                  0.02f, 0.48f, 0.73f, 0.53f,
                                  0.52f, 0.98f, 0.66f, 0.52f,
                                  tr, tg, tb, alpha, &lx, &ly, &lz);
            const SolRing l_hand[3] = {
                {lx, ly + 0.01f, lz, 0.032f, 0.034f, 0.0f, 0.15f, 0.35f, 0.08f},
                {lx, ly - 0.03f, lz + 0.015f, 0.036f, 0.042f, 0.0f, 0.15f, 0.35f, 0.12f},
                {lx, ly - 0.06f, lz + 0.022f, 0.022f, 0.026f, 0.0f, 0.15f, 0.35f, 0.16f}
            };
            push_welded_chain(&enemy_vert_count, &xf, l_hand, 3, 8, false, tr, tg, tb, alpha);
        }

        {
            float r_up = is_swordsman ? (0.18f + stride * 0.25f) : (0.10f + stride * 0.15f);
            float r_lo = is_swordsman ? (0.82f + stride * 0.28f) : (0.72f + stride * 0.16f);
            float rx_h, ry_h, rz_h;
            push_articulated_limb(&enemy_vert_count, &xf,
                                  0.178f, sh_y, 0.0f, 0.14f,
                                  0.26f, r_up, 0.24f, r_lo,
                                  arm_r,
                                  0.02f, 0.48f, 0.73f, 0.53f,
                                  0.52f, 0.98f, 0.66f, 0.52f,
                                  tr, tg, tb, alpha, &rx_h, &ry_h, &rz_h);

            const SolRing r_hand[3] = {
                {rx_h, ry_h + 0.01f, rz_h, 0.032f, 0.034f, 0.0f, 0.15f, 0.35f, 0.08f},
                {rx_h, ry_h - 0.025f, rz_h + 0.02f, 0.038f, 0.044f, 0.0f, 0.15f, 0.35f, 0.12f},
                {rx_h, ry_h - 0.055f, rz_h + 0.03f, 0.024f, 0.028f, 0.0f, 0.15f, 0.35f, 0.16f}
            };
            push_welded_chain(&enemy_vert_count, &xf, r_hand, 3, 8, false, tr, tg, tb, alpha);

            float wp_pitch = is_swordsman ? (0.64f - stride * 0.20f) : (1.05f - stride * 0.12f);
            push_realistic_weapon(&enemy_vert_count, &xf,
                                  rx_h, ry_h - 0.02f, rz_h + 0.02f,
                                  wp_pitch, is_swordsman, tr, tg, tb, alpha);
        }

        /* Ground contact shadow disc */
        if (shadow_vert_count + SHADOW_SEGMENTS * 3 <= MAX_SHADOW_BATCH_VERTS) {
            float shadow_scale = clampf(1.0f - e->position.y * 0.07f, 0.35f, 1.0f);
            float rad = 0.48f * shadow_scale;
            float sa = 0.38f * shadow_scale * alpha;
            Vec3 c = {e->position.x, 0.03f, e->position.z};
            for (int seg = 0; seg < SHADOW_SEGMENTS; ++seg) {
                float a0 = (COMBAT_TWO_PI * (float)seg) / (float)SHADOW_SEGMENTS;
                float a1 = (COMBAT_TWO_PI * (float)(seg + 1)) / (float)SHADOW_SEGMENTS;
                VfxBatchVertex *sv = &g_ctx.shadow_verts[shadow_vert_count];
                sv[0] = (VfxBatchVertex){c.x, c.y, c.z, 0.04f, 0.02f, 0.02f, sa};
                sv[1] = (VfxBatchVertex){c.x + cosf(a0) * rad, c.y, c.z + sinf(a0) * rad, 0.04f, 0.02f, 0.02f, 0.0f};
                sv[2] = (VfxBatchVertex){c.x + cosf(a1) * rad, c.y, c.z + sinf(a1) * rad, 0.04f, 0.02f, 0.02f, 0.0f};
                shadow_vert_count += 3;
            }
        }
    }

    /* Draw ground shadows in 1 batched call */
    if (shadow_vert_count > 0) {
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_LIGHTING);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);

        glEnableClientState(GL_VERTEX_ARRAY);
        glEnableClientState(GL_COLOR_ARRAY);
        glVertexPointer(3, GL_FLOAT, (GLsizei)sizeof(VfxBatchVertex), &g_ctx.shadow_verts[0].x);
        glColorPointer(4, GL_FLOAT, (GLsizei)sizeof(VfxBatchVertex), &g_ctx.shadow_verts[0].r);
        glDrawArrays(GL_TRIANGLES, 0, shadow_vert_count);
        glDisableClientState(GL_COLOR_ARRAY);
        glDisableClientState(GL_VERTEX_ARRAY);
        glDepthMask(GL_TRUE);
    }

    /* Draw all 100-200 realistic textured enemy soldiers in 1 batched call */
    if (enemy_vert_count > 0) {
        glEnable(GL_LIGHTING);
        glShadeModel(GL_SMOOTH);
        glEnable(GL_COLOR_MATERIAL);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

        if (s_soldier_tex_ready && s_soldier_tex != 0) {
            glEnable(GL_TEXTURE_2D);
            glBindTexture(GL_TEXTURE_2D, s_soldier_tex);
            glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
        }

        glEnableClientState(GL_VERTEX_ARRAY);
        glEnableClientState(GL_NORMAL_ARRAY);
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
        glEnableClientState(GL_COLOR_ARRAY);
        glVertexPointer(3, GL_FLOAT, (GLsizei)sizeof(LitBatchVertex), &g_ctx.enemy_verts[0].x);
        glNormalPointer(GL_FLOAT, (GLsizei)sizeof(LitBatchVertex), &g_ctx.enemy_verts[0].nx);
        glTexCoordPointer(2, GL_FLOAT, (GLsizei)sizeof(LitBatchVertex), &g_ctx.enemy_verts[0].u);
        glColorPointer(4, GL_FLOAT, (GLsizei)sizeof(LitBatchVertex), &g_ctx.enemy_verts[0].r);
        glDrawArrays(GL_TRIANGLES, 0, enemy_vert_count);
        glDisableClientState(GL_COLOR_ARRAY);
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        glDisableClientState(GL_NORMAL_ARRAY);
        glDisableClientState(GL_VERTEX_ARRAY);

        glBindTexture(GL_TEXTURE_2D, 0);
        glDisable(GL_TEXTURE_2D);
    }
}

static void push_soft_radial_fan(int *count, int max_verts,
                                 Vec3 center, Vec3 right, Vec3 up,
                                 float radius, int segs,
                                 float cr, float cg, float cb, float ca,
                                 float er, float eg, float eb) {
    for (int s = 0; s < segs; ++s) {
        float a0 = (COMBAT_TWO_PI * (float)s) / (float)segs;
        float a1 = (COMBAT_TWO_PI * (float)(s + 1)) / (float)segs;
        float c0 = cosf(a0) * radius, s0 = sinf(a0) * radius;
        float c1 = cosf(a1) * radius, s1 = sinf(a1) * radius;

        Vec3 p0 = {center.x + right.x * c0 + up.x * s0,
                   center.y + right.y * c0 + up.y * s0,
                   center.z + right.z * c0 + up.z * s0};
        Vec3 p1 = {center.x + right.x * c1 + up.x * s1,
                   center.y + right.y * c1 + up.y * s1,
                   center.z + right.z * c1 + up.z * s1};

        push_vfx_tri(count, max_verts,
                     center, cr, cg, cb, ca,
                     p0, er, eg, eb, 0.0f,
                     p1, er, eg, eb, 0.0f);
    }
}

static void push_tapered_diamond_needle(int *count, int max_verts,
                                        Vec3 center, Vec3 axis, Vec3 side,
                                        float half_len, float half_w,
                                        float cr, float cg, float cb, float ca,
                                        float er, float eg, float eb) {
    Vec3 tip_f = {center.x + axis.x * (half_len * 0.65f),
                  center.y + axis.y * (half_len * 0.65f),
                  center.z + axis.z * (half_len * 0.65f)};
    Vec3 tip_b = {center.x - axis.x * (half_len * 1.35f),
                  center.y - axis.y * (half_len * 1.35f),
                  center.z - axis.z * (half_len * 1.35f)};
    Vec3 left  = {center.x - side.x * half_w,
                  center.y - side.y * half_w,
                  center.z - side.z * half_w};
    Vec3 right = {center.x + side.x * half_w,
                  center.y + side.y * half_w,
                  center.z + side.z * half_w};

    push_vfx_tri(count, max_verts,
                 center, cr, cg, cb, ca,
                 right, er, eg, eb, 0.0f,
                 tip_f, cr, cg, cb, 0.0f);
    push_vfx_tri(count, max_verts,
                 center, cr, cg, cb, ca,
                 tip_f, cr, cg, cb, 0.0f,
                 left, er, eg, eb, 0.0f);
    push_vfx_tri(count, max_verts,
                 center, cr, cg, cb, ca,
                 left, er, eg, eb, 0.0f,
                 tip_b, er, eg, eb, 0.0f);
    push_vfx_tri(count, max_verts,
                 center, cr, cg, cb, ca,
                 tip_b, er, eg, eb, 0.0f,
                 right, er, eg, eb, 0.0f);
}

static void render_batched_vfx(const GameState *state) {
    /* Camera billboard basis vectors */
    Vec3 to_cam = {
        state->camera.position.x - state->camera.target.x,
        state->camera.position.y - state->camera.target.y,
        state->camera.position.z - state->camera.target.z
    };
    Vec3 cam_fwd = vec3_normalize(to_cam);
    Vec3 world_up = {0.0f, 1.0f, 0.0f};
    Vec3 cam_right = vec3_normalize(vec3_cross(world_up, cam_fwd));
    Vec3 cam_up = vec3_normalize(vec3_cross(cam_fwd, cam_right));

    glDisable(GL_LIGHTING);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glDepthMask(GL_FALSE);

    /* Pass 1: Alpha-blended soft radial dust clouds & tumbling dark debris shards */
    int vfx_count = 0;
    for (int i = 0; i < g_ctx.bomb_count; ++i) {
        Bomb bomb = g_ctx.bombs[i];
        float t = bomb.age / bomb_delay;
        float pulse = .5f + .5f * sinf(16*t + 25*t*t);
        Vec3 c = bomb.base;
        c.y += .36f + 1.15f * fmaxf(0, 1 - 12*t*t);
        Vec3 prev = c;
        for (int j = 0; j <= 24; ++j) {
            float a = COMBAT_TWO_PI*j/24;
            float x = .36f*cosf(a), y = .36f*sinf(a);
            Vec3 next = {c.x + cam_right.x*x + cam_up.x*y,
                         c.y + cam_right.y*x + cam_up.y*y,
                         c.z + cam_right.z*x + cam_up.z*y};
            if (!j) { prev = next; continue; }
            push_vfx_tri(&vfx_count, MAX_VFX_BATCH_VERTS,
                         c,.15f+.85f*pulse,.06f,.04f,1,
                         prev,.035f,.02f,.02f,1, next,.035f,.02f,.02f,1);
            prev = next;
        }
        c.y += .36f;
        push_tapered_diamond_needle(&vfx_count,MAX_VFX_BATCH_VERTS,c,cam_up,cam_right,
                                    .32f,.09f,1,.66f,.14f,1,1,.3f,0);
        c.y += .18f;
        push_soft_radial_fan(&vfx_count,MAX_VFX_BATCH_VERTS,c,cam_right,cam_up,
                             .22f+.16f*pulse,12,1,1,.5f,1,1,.18f,0);
    }
    for (int i = 0; i < MAX_PARTICLES; ++i) {
        const Particle *p = &g_ctx.particles[i];
        if (!p->active) continue;

        if (p->kind == PARTICLE_DUST) {
            float t = clampf(p->age / p->lifetime, 0.0f, 1.0f);
            float sz = lerpf(p->size_start, p->size_end, t);
            float al = p->a * (1.0f - t) * (1.0f - t);
            push_soft_radial_fan(&vfx_count, MAX_VFX_BATCH_VERTS,
                                 p->pos, cam_right, cam_up, sz, 6,
                                 p->r, p->g, p->b, al,
                                 p->r * 0.85f, p->g * 0.85f, p->b * 0.85f);
        } else if (p->kind == PARTICLE_DEBRIS) {
            float t = clampf(p->age / p->lifetime, 0.0f, 1.0f);
            float sz = lerpf(p->size_start, p->size_end, t);
            float al = p->a * (1.0f - t * t);
            float cs = cosf(p->spin), sn = sinf(p->spin);
            Vec3 r0 = {cam_right.x * cs + cam_up.x * sn,
                       cam_right.y * cs + cam_up.y * sn,
                       cam_right.z * cs + cam_up.z * sn};
            Vec3 u0 = {-cam_right.x * sn + cam_up.x * cs,
                       -cam_right.y * sn + cam_up.y * cs,
                       -cam_right.z * sn + cam_up.z * cs};
            Vec3 a = {p->pos.x - r0.x * sz, p->pos.y - r0.y * sz, p->pos.z - r0.z * sz};
            Vec3 b = {p->pos.x + r0.x * sz * 1.15f + u0.x * sz * 0.45f,
                      p->pos.y + r0.y * sz * 1.15f + u0.y * sz * 0.45f,
                      p->pos.z + r0.z * sz * 1.15f + u0.z * sz * 0.45f};
            Vec3 c = {p->pos.x - r0.x * sz * 0.25f + u0.x * sz * 0.85f,
                      p->pos.y - r0.y * sz * 0.25f + u0.y * sz * 0.85f,
                      p->pos.z - r0.z * sz * 0.25f + u0.z * sz * 0.85f};
            push_vfx_tri(&vfx_count, MAX_VFX_BATCH_VERTS,
                         a, p->r, p->g, p->b, al,
                         b, p->r * 1.4f, p->g * 1.3f, p->b * 1.2f, al,
                         c, p->r * 0.7f, p->g * 0.7f, p->b * 0.7f, al);
        }
    }

    /* 1b. Batched 3D overhead HP bars for nearby or damaged soldiers (width & fill scaled by difficulty) */
    {
        const DifficultyConfig dcfg = game_get_difficulty_config(state->difficulty);
        const float max_hp = (dcfg.enemy_max_hp > 1.0f) ? dcfg.enemy_max_hp : 220.0f;
        const float half_w = 0.42f * clampf(0.76f + 0.24f * (max_hp / 220.0f), 0.72f, 1.32f);
        const float half_h = 0.055f;
        const float border = 0.022f;
        const float px = state->player.position.x;
        const float pz = state->player.position.z;

        for (int i = 0; i < MAX_ENEMIES; ++i) {
            const EnemyState *e = &state->enemies[i];
            if (e->state == ENEMY_INACTIVE || e->state == ENEMY_DEAD || e->hp <= 0.0f) continue;

            float ratio = clampf(e->hp / max_hp, 0.0f, 1.0f);
            float dist_p = vec3_len_xz(e->position.x - px, e->position.z - pz);
            if (ratio > 0.995f && dist_p > 15.0f) continue;

            Vec3 center = {e->position.x, e->position.y + 2.28f, e->position.z};
            float bg_w = half_w + border;
            float bg_h = half_h + border;

            Vec3 bl = {center.x - cam_right.x * bg_w - cam_up.x * bg_h,
                       center.y - cam_right.y * bg_w - cam_up.y * bg_h,
                       center.z - cam_right.z * bg_w - cam_up.z * bg_h};
            Vec3 br = {center.x + cam_right.x * bg_w - cam_up.x * bg_h,
                       center.y + cam_right.y * bg_w - cam_up.y * bg_h,
                       center.z + cam_right.z * bg_w - cam_up.z * bg_h};
            Vec3 tr = {center.x + cam_right.x * bg_w + cam_up.x * bg_h,
                       center.y + cam_right.y * bg_w + cam_up.y * bg_h,
                       center.z + cam_right.z * bg_w + cam_up.z * bg_h};
            Vec3 tl = {center.x - cam_right.x * bg_w + cam_up.x * bg_h,
                       center.y - cam_right.y * bg_w + cam_up.y * bg_h,
                       center.z - cam_right.z * bg_w + cam_up.z * bg_h};

            push_vfx_tri(&vfx_count, MAX_VFX_BATCH_VERTS,
                         bl, 0.05f, 0.02f, 0.02f, 0.82f,
                         br, 0.05f, 0.02f, 0.02f, 0.82f,
                         tr, 0.08f, 0.03f, 0.02f, 0.82f);
            push_vfx_tri(&vfx_count, MAX_VFX_BATCH_VERTS,
                         bl, 0.05f, 0.02f, 0.02f, 0.82f,
                         tr, 0.08f, 0.03f, 0.02f, 0.82f,
                         tl, 0.08f, 0.03f, 0.02f, 0.82f);

            float fill_r = -half_w + (2.0f * half_w) * ratio;
            Vec3 fbl = {center.x - cam_right.x * half_w - cam_up.x * half_h,
                        center.y - cam_right.y * half_w - cam_up.y * half_h,
                        center.z - cam_right.z * half_w - cam_up.z * half_h};
            Vec3 fbr = {center.x + cam_right.x * fill_r - cam_up.x * half_h,
                        center.y + cam_right.y * fill_r - cam_up.y * half_h,
                        center.z + cam_right.z * fill_r - cam_up.z * half_h};
            Vec3 ftr = {center.x + cam_right.x * fill_r + cam_up.x * half_h,
                        center.y + cam_right.y * fill_r + cam_up.y * half_h,
                        center.z + cam_right.z * fill_r + cam_up.z * half_h};
            Vec3 ftl = {center.x - cam_right.x * half_w + cam_up.x * half_h,
                        center.y - cam_right.y * half_w + cam_up.y * half_h,
                        center.z - cam_right.z * half_w + cam_up.z * half_h};

            float r0 = (state->difficulty == DIFFICULTY_HELL) ? 0.78f : 0.82f;
            float g0 = (state->difficulty == DIFFICULTY_HELL) ? 0.06f : (0.14f + 0.42f * ratio);
            float b0 = (state->difficulty == DIFFICULTY_HELL) ? 0.28f : 0.08f;
            float r1 = 1.0f;
            float g1 = (state->difficulty == DIFFICULTY_HELL) ? (0.18f + 0.24f * ratio) : (0.28f + 0.56f * ratio);
            float b1 = (state->difficulty == DIFFICULTY_HELL) ? 0.42f : 0.14f;

            push_vfx_tri(&vfx_count, MAX_VFX_BATCH_VERTS,
                         fbl, r0, g0, b0, 0.94f,
                         fbr, r1, g1, b1, 0.94f,
                         ftr, r1, g1, b1, 0.94f);
            push_vfx_tri(&vfx_count, MAX_VFX_BATCH_VERTS,
                         fbl, r0, g0, b0, 0.94f,
                         ftr, r1, g1, b1, 0.94f,
                         ftl, r0, g0, b0, 0.94f);
        }
    }

    if (vfx_count > 0) {
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glEnableClientState(GL_VERTEX_ARRAY);
        glEnableClientState(GL_COLOR_ARRAY);
        glVertexPointer(3, GL_FLOAT, (GLsizei)sizeof(VfxBatchVertex), &g_ctx.vfx_verts[0].x);
        glColorPointer(4, GL_FLOAT, (GLsizei)sizeof(VfxBatchVertex), &g_ctx.vfx_verts[0].r);
        glDrawArrays(GL_TRIANGLES, 0, vfx_count);
        glDisableClientState(GL_COLOR_ARRAY);
        glDisableClientState(GL_VERTEX_ARRAY);
    }

    /* Pass 2: Additive volumetric weapon slash ribbons, wind-shear, starbursts & needle sparks */
    vfx_count = 0;

    /* 2a. Multi-layered calligraphic tapered weapon slash arcs & steel-white wind-shear */
    for (int i = 0; i < MAX_SLASH_ARCS; ++i) {
        const SlashArc *s = &g_ctx.slash_arcs[i];
        if (!s->active) continue;

        float t = clampf(s->age / s->lifetime, 0.0f, 1.0f);
        float fade = (1.0f - t) * (1.0f - 0.55f * t);
        float sweep_head = clampf(t * 2.5f, 0.0f, 1.0f);
        float sweep_tail = clampf((t - 0.14f) * 1.15f, 0.0f, 0.88f);
        if (sweep_head <= sweep_tail + 0.02f) continue;

        const int segs = 32;
        int passes = (s->style == SLASH_STYLE_WHITE_FILAMENT) ? 2 : 1;

        for (int pass = 0; pass < passes; ++pass) {
            for (int seg = 0; seg < segs; ++seg) {
                float f0 = (float)seg / (float)segs;
                float f1 = (float)(seg + 1) / (float)segs;
                float u0 = lerpf(sweep_tail, sweep_head, f0);
                float u1 = lerpf(sweep_tail, sweep_head, f1);

                float a0 = s->yaw + lerpf(s->start_angle, s->end_angle, u0);
                float a1 = s->yaw + lerpf(s->start_angle, s->end_angle, u1);

                /* Calligraphic crescent width taper: sharp pointed tail & razor leading tip */
                float env0 = powf(sinf(f0 * COMBAT_PI), 0.65f) * (0.28f + 0.72f * f0);
                float env1 = powf(sinf(f1 * COMBAT_PI), 0.65f) * (0.28f + 0.72f * f1);

                float base_span = s->outer_radius - s->inner_radius;
                float rip0 = 1.0f + 0.08f * sinf(u0 * 16.0f + s->age * 24.0f);
                float rip1 = 1.0f + 0.08f * sinf(u1 * 16.0f + s->age * 24.0f);

                float out_r0 = s->outer_radius * (0.94f + 0.06f * f0);
                float out_r1 = s->outer_radius * (0.94f + 0.06f * f1);
                float in_r0 = out_r0 - base_span * env0 * rip0;
                float in_r1 = out_r1 - base_span * env1 * rip1;

                /* Ridge sits near outer cutting edge for sharp blade highlight */
                float ridge_bias = (s->style == SLASH_STYLE_WIND_SHEAR) ? 0.68f : 0.78f;
                float mid_r0 = lerpf(in_r0, out_r0, ridge_bias);
                float mid_r1 = lerpf(in_r1, out_r1, ridge_bias);

                float h0 = s->height + sinf(a0 - s->yaw) * s->tilt_x + cosf(a0 - s->yaw) * s->tilt_z;
                float h1 = s->height + sinf(a1 - s->yaw) * s->tilt_x + cosf(a1 - s->yaw) * s->tilt_z;

                Vec3 in0  = {s->origin.x + sinf(a0) * in_r0,  h0, s->origin.z + cosf(a0) * in_r0};
                Vec3 mid0 = {s->origin.x + sinf(a0) * mid_r0, h0, s->origin.z + cosf(a0) * mid_r0};
                Vec3 out0 = {s->origin.x + sinf(a0) * out_r0, h0, s->origin.z + cosf(a0) * out_r0};

                Vec3 in1  = {s->origin.x + sinf(a1) * in_r1,  h1, s->origin.z + cosf(a1) * in_r1};
                Vec3 mid1 = {s->origin.x + sinf(a1) * mid_r1, h1, s->origin.z + cosf(a1) * mid_r1};
                Vec3 out1 = {s->origin.x + sinf(a1) * out_r1, h1, s->origin.z + cosf(a1) * out_r1};

                float peak = (s->style == SLASH_STYLE_WIND_SHEAR) ? 0.56f :
                             ((s->style == SLASH_STYLE_WHITE_FILAMENT) ? 0.98f : 0.88f);
                float a_mid0 = peak * fade * env0;
                float a_mid1 = peak * fade * env1;

                /* Soft fiery outer glow tint vs incandescent ridge core */
                float mr = s->r, mg = s->g, mb = s->b;
                float er = s->r, eg = s->g * 0.42f, eb = s->b * 0.18f;
                if (s->style == SLASH_STYLE_FIRE_CORE) {
                    mr = 1.0f; mg = 0.86f; mb = 0.45f;
                    er = 1.0f; eg = 0.28f; eb = 0.03f;
                } else if (s->style == SLASH_STYLE_WIND_SHEAR) {
                    er = 0.52f; eg = 0.72f; eb = 0.96f;
                }

                /* Inner strip: inner_edge (alpha=0) -> bright ridge */
                push_vfx_tri(&vfx_count, MAX_VFX_BATCH_VERTS,
                             in0,  er, eg, eb, 0.0f,
                             mid0, mr, mg, mb, a_mid0,
                             mid1, mr, mg, mb, a_mid1);
                push_vfx_tri(&vfx_count, MAX_VFX_BATCH_VERTS,
                             in0,  er, eg, eb, 0.0f,
                             mid1, mr, mg, mb, a_mid1,
                             in1,  er, eg, eb, 0.0f);

                /* Outer strip: bright ridge -> outer_edge (alpha=0) */
                push_vfx_tri(&vfx_count, MAX_VFX_BATCH_VERTS,
                             mid0, mr, mg, mb, a_mid0,
                             out0, er, eg, eb, 0.0f,
                             out1, er, eg, eb, 0.0f);
                push_vfx_tri(&vfx_count, MAX_VFX_BATCH_VERTS,
                             mid0, mr, mg, mb, a_mid0,
                             out1, er, eg, eb, 0.0f,
                             mid1, mr, mg, mb, a_mid1);
            }
        }
    }

    /* 2b. Expanding ground shockwave rings (soft 2-strip volumetric rings) */
    for (int i = 0; i < MAX_SHOCKWAVES; ++i) {
        const Shockwave *w = &g_ctx.shockwaves[i];
        if (!w->active) continue;

        float t = clampf(w->age / w->lifetime, 0.0f, 1.0f);
        float ease = 1.0f - (1.0f - t) * (1.0f - t);
        float outer_r = lerpf(w->start_radius, w->end_radius, ease);
        float inner_r = outer_r - w->ring_width * (1.0f - 0.35f * t);
        if (inner_r < 0.05f) inner_r = 0.05f;
        float mid_r = lerpf(inner_r, outer_r, 0.76f);
        float alpha = (1.0f - t) * (1.0f - t) * 0.92f;
        const int segs = 32;

        for (int seg = 0; seg < segs; ++seg) {
            float a0 = (COMBAT_TWO_PI * (float)seg) / (float)segs;
            float a1 = (COMBAT_TWO_PI * (float)(seg + 1)) / (float)segs;

            Vec3 in0  = {w->origin.x + cosf(a0) * inner_r, 0.09f, w->origin.z + sinf(a0) * inner_r};
            Vec3 mid0 = {w->origin.x + cosf(a0) * mid_r,   0.14f, w->origin.z + sinf(a0) * mid_r};
            Vec3 out0 = {w->origin.x + cosf(a0) * outer_r, 0.11f, w->origin.z + sinf(a0) * outer_r};
            Vec3 in1  = {w->origin.x + cosf(a1) * inner_r, 0.09f, w->origin.z + sinf(a1) * inner_r};
            Vec3 mid1 = {w->origin.x + cosf(a1) * mid_r,   0.14f, w->origin.z + sinf(a1) * mid_r};
            Vec3 out1 = {w->origin.x + cosf(a1) * outer_r, 0.11f, w->origin.z + sinf(a1) * outer_r};

            push_vfx_tri(&vfx_count, MAX_VFX_BATCH_VERTS,
                         in0, w->r, w->g * 0.5f, w->b * 0.3f, 0.0f,
                         mid0, w->r, w->g, w->b, alpha,
                         mid1, w->r, w->g, w->b, alpha);
            push_vfx_tri(&vfx_count, MAX_VFX_BATCH_VERTS,
                         in0, w->r, w->g * 0.5f, w->b * 0.3f, 0.0f,
                         mid1, w->r, w->g, w->b, alpha,
                         in1, w->r, w->g * 0.5f, w->b * 0.3f, 0.0f);
            push_vfx_tri(&vfx_count, MAX_VFX_BATCH_VERTS,
                         mid0, w->r, w->g, w->b, alpha,
                         out0, w->r, w->g, w->b, 0.0f,
                         out1, w->r, w->g, w->b, 0.0f);
            push_vfx_tri(&vfx_count, MAX_VFX_BATCH_VERTS,
                         mid0, w->r, w->g, w->b, alpha,
                         out1, w->r, w->g, w->b, 0.0f,
                         mid1, w->r, w->g, w->b, alpha);
        }
    }

    /* 2c. Additive diamond needle sparks, 8-ray impact starbursts, silver wind streaks & fire */
    for (int i = 0; i < MAX_PARTICLES; ++i) {
        const Particle *p = &g_ctx.particles[i];
        if (!p->active || p->kind == PARTICLE_DUST || p->kind == PARTICLE_DEBRIS) continue;

        float t = clampf(p->age / p->lifetime, 0.0f, 1.0f);
        float sz = lerpf(p->size_start, p->size_end, t);
        float al = p->a * (1.0f - t * t);

        if (p->kind == PARTICLE_SPARK || p->kind == PARTICLE_TRAIL) {
            /* Razor-sharp velocity-stretched dual-layer diamond needle (fiery halo + white-hot core) */
            float spd = sqrtf(p->vel.x * p->vel.x + p->vel.y * p->vel.y + p->vel.z * p->vel.z);
            Vec3 vdir = (spd > 1e-3f)
                ? (Vec3){p->vel.x / spd, p->vel.y / spd, p->vel.z / spd}
                : cam_up;
            Vec3 side = vec3_normalize(vec3_cross(cam_fwd, vdir));
            float half_len = clampf(spd * 0.075f, sz * 4.2f, sz * 15.0f);

            /* Outer fiery orange-red glow needle */
            push_tapered_diamond_needle(&vfx_count, MAX_VFX_BATCH_VERTS,
                                        p->pos, vdir, side,
                                        half_len * 1.12f, sz * 0.92f,
                                        1.0f, p->g * 0.65f, 0.05f, al * 0.88f,
                                        1.0f, 0.22f, 0.02f);
            /* Inner incandescent white-gold razor core (triggers HDR bloom) */
            push_tapered_diamond_needle(&vfx_count, MAX_VFX_BATCH_VERTS,
                                        p->pos, vdir, side,
                                        half_len * 0.86f, sz * 0.30f,
                                        1.0f, 0.98f, 0.86f, al,
                                        1.0f, 0.72f, 0.16f);
        } else if (p->kind == PARTICLE_WIND_STREAK) {
            /* Sleek steel-white air-shear needle */
            float spd = sqrtf(p->vel.x * p->vel.x + p->vel.y * p->vel.y + p->vel.z * p->vel.z);
            Vec3 vdir = (spd > 1e-3f)
                ? (Vec3){p->vel.x / spd, p->vel.y / spd, p->vel.z / spd}
                : cam_right;
            Vec3 side = vec3_normalize(vec3_cross(cam_fwd, vdir));
            float half_len = clampf(spd * 0.095f, sz * 6.0f, sz * 18.0f);

            push_tapered_diamond_needle(&vfx_count, MAX_VFX_BATCH_VERTS,
                                        p->pos, vdir, side,
                                        half_len, sz * 0.65f,
                                        p->r, p->g, p->b, al * 0.72f,
                                        0.55f, 0.75f, 1.0f);
        } else if (p->kind == PARTICLE_STARBURST) {
            /* Blazing 8-ray weapon clash starburst + incandescent white-hot core */
            float flash_al = (1.0f - t) * (1.0f - t);
            push_soft_radial_fan(&vfx_count, MAX_VFX_BATCH_VERTS,
                                 p->pos, cam_right, cam_up, sz * 0.85f, 8,
                                 1.0f, p->g * 0.75f, 0.12f, flash_al * 0.90f,
                                 1.0f, 0.24f, 0.02f);
            push_soft_radial_fan(&vfx_count, MAX_VFX_BATCH_VERTS,
                                 p->pos, cam_right, cam_up, sz * 0.42f, 8,
                                 1.0f, 0.99f, 0.92f, flash_al,
                                 1.0f, 0.80f, 0.30f);

            for (int ray = 0; ray < 4; ++ray) {
                float ang = p->spin + (COMBAT_PI * (float)ray) * 0.25f;
                float cs = cosf(ang), sn = sinf(ang);
                Vec3 axis = {cam_right.x * cs + cam_up.x * sn,
                             cam_right.y * cs + cam_up.y * sn,
                             cam_right.z * cs + cam_up.z * sn};
                Vec3 side = {-cam_right.x * sn + cam_up.x * cs,
                             -cam_right.y * sn + cam_up.y * cs,
                             -cam_right.z * sn + cam_up.z * cs};
                float rlen = sz * ((ray & 1) ? 1.35f : 1.95f);
                push_tapered_diamond_needle(&vfx_count, MAX_VFX_BATCH_VERTS,
                                            p->pos, axis, side,
                                            rlen, sz * 0.14f,
                                            1.0f, 0.98f, 0.86f, flash_al,
                                            1.0f, 0.35f, 0.04f);
            }
        } else if (p->kind == PARTICLE_FIRE_PLUME) {
            /* Volumetric soft radial fire glow (outer crimson-orange + inner bright gold) */
            push_soft_radial_fan(&vfx_count, MAX_VFX_BATCH_VERTS,
                                 p->pos, cam_right, cam_up, sz, 6,
                                 p->r, p->g, p->b, al * 0.78f,
                                 1.0f, 0.16f, 0.02f);
            push_soft_radial_fan(&vfx_count, MAX_VFX_BATCH_VERTS,
                                 p->pos, cam_right, cam_up, sz * 0.45f, 6,
                                 1.0f, 0.92f, 0.62f, al * 0.72f,
                                 1.0f, 0.48f, 0.08f);
        } else {
            /* PARTICLE_EMBER: soft glowing molten ember with hot core */
            push_soft_radial_fan(&vfx_count, MAX_VFX_BATCH_VERTS,
                                 p->pos, cam_right, cam_up, sz * 1.1f, 6,
                                 p->r, p->g, p->b, al * 0.9f,
                                 1.0f, 0.20f, 0.02f);
            push_soft_radial_fan(&vfx_count, MAX_VFX_BATCH_VERTS,
                                 p->pos, cam_right, cam_up, sz * 0.45f, 6,
                                 1.0f, 0.96f, 0.78f, al,
                                 1.0f, 0.65f, 0.15f);
        }
    }

    if (vfx_count > 0) {
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        glEnableClientState(GL_VERTEX_ARRAY);
        glEnableClientState(GL_COLOR_ARRAY);
        glVertexPointer(3, GL_FLOAT, (GLsizei)sizeof(VfxBatchVertex), &g_ctx.vfx_verts[0].x);
        glColorPointer(4, GL_FLOAT, (GLsizei)sizeof(VfxBatchVertex), &g_ctx.vfx_verts[0].r);
        glDrawArrays(GL_TRIANGLES, 0, vfx_count);
        glDisableClientState(GL_COLOR_ARRAY);
        glDisableClientState(GL_VERTEX_ARRAY);
    }

    glDepthMask(GL_TRUE);
}

/* -------------------------------------------------------------------------- */
/* Public Combat Interface (include/combat.h)                                 */
/* -------------------------------------------------------------------------- */

void combat_init(GameState *state) {
    if (state == NULL) return;

    memset(&g_ctx, 0, sizeof(g_ctx));
    g_ctx.initialized = true;
    g_ctx.rng_state = 0xC41A51A7u;
    g_ctx.prev_lmb = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    g_ctx.prev_rmb = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;

    state->combat.combo_count = 0u;
    state->combat.combo_reset_timer = 0.0f;
    state->combat.kill_count = 0u;
    state->combat.hitstop_timer = 0.0f;
    state->combat.time_scale = 1.0f;
    state->camera.shake_intensity = 0.0f;
    state->camera.zoom_offset = 0.0f;

    for (int i = 0; i < GRID_CELLS; ++i) {
        g_ctx.grid_head[i] = -1;
    }
    for (int i = 0; i < MAX_ENEMIES; ++i) {
        g_ctx.grid_next[i] = -1;
        state->enemies[i].state = ENEMY_INACTIVE;
    }

    /* Populate initial encircling army (100-200 soldiers in pre-allocated pool) */
    for (int i = 0; i < TARGET_ENEMY_COUNT && i < MAX_ENEMIES; ++i) {
        spawn_enemy_at_slot(state, i, 7.5f, 32.0f);
    }
    state->active_enemy_count = TARGET_ENEMY_COUNT;
    rebuild_spatial_grid(state);
    ensure_soldier_atlas();
    ui_audio_play_sfx(SFX_WAR_DRUM);
}

void combat_update(GameState *state, float dt) {
    if (state == NULL) return;
    if (!g_ctx.initialized) {
        combat_init(state);
    }

    float raw_dt = clampf(dt, 0.0f, 0.05f);
    if (state->combat.time_scale <= 0.0f) {
        state->combat.time_scale = 1.0f;
    }

    /* Decay audio rate-limit timers */
    if (g_ctx.hit_sfx_cooldown > 0.0f) g_ctx.hit_sfx_cooldown -= raw_dt;
    if (g_ctx.fall_sfx_cooldown > 0.0f) g_ctx.fall_sfx_cooldown -= raw_dt;

    /* Decay camera shake smoothly */
    if (state->camera.shake_intensity > 0.0f) {
        state->camera.shake_intensity -= raw_dt * (2.6f + state->camera.shake_intensity * 3.8f);
        if (state->camera.shake_intensity < 0.0f) {
            state->camera.shake_intensity = 0.0f;
        }
    }

    /* Update combo reset timer */
    if (state->combat.combo_reset_timer > 0.0f) {
        state->combat.combo_reset_timer -= raw_dt;
        if (state->combat.combo_reset_timer <= 0.0f) {
            state->combat.combo_reset_timer = 0.0f;
            state->combat.combo_count = 0u;
        }
    }

    /* Handle Victory (Stage Clear) or Defeat (Lu Bu Killed) dramatic slow-mo freeze */
    const uint32_t kill_goal = game_get_difficulty_config(state->difficulty).kill_goal;
    bool defeated = (state->player.hp <= 0.0f);
    bool victorious = (!defeated && state->combat.kill_count >= kill_goal);
    if (defeated || victorious) {
        if (!g_ctx.outcome_announced) {
            g_ctx.outcome_announced = true;
            state->player.velocity = (Vec3){0.0f, 0.0f, 0.0f};
            state->player.action = PLAYER_IDLE;
            state->player.action_timer = 0.0f;
            if (defeated) {
                ui_audio_play_sfx(SFX_BODY_FALL);
                ui_audio_play_sfx(SFX_WAR_DRUM);
                state->camera.shake_intensity = 0.85f;
            } else {
                ui_audio_play_sfx(SFX_EXPLOSION);
                ui_audio_play_sfx(SFX_WAR_DRUM);
            }
        }
        float target_scale = defeated ? 0.12f : 0.22f;
        state->combat.time_scale = lerpf(state->combat.time_scale, target_scale, clampf(raw_dt * 5.0f, 0.0f, 1.0f));
        state->camera.zoom_offset = lerpf(state->camera.zoom_offset, defeated ? 1.8f : 1.2f, clampf(raw_dt * 3.0f, 0.0f, 1.0f));
        update_vfx(raw_dt * 0.25f);
        return;
    }

    /* Hitstop freezes/heavily slows combat motion while keeping VFX crisp */
    float sim_dt = raw_dt * state->combat.time_scale;
    if (state->combat.hitstop_timer > 0.0f) {
        state->combat.hitstop_timer -= raw_dt;
        if (state->combat.hitstop_timer < 0.0f) {
            state->combat.hitstop_timer = 0.0f;
        }
        sim_dt *= 0.06f;
    }

    rebuild_spatial_grid(state);
    update_bombs(state, sim_dt);
    update_player_and_controls(state, sim_dt, raw_dt);
    update_enemies(state, sim_dt);
    update_vfx(raw_dt * clampf(state->combat.time_scale, 0.35f, 1.0f));
}

void combat_render_enemies_and_vfx(const GameState *state) {
    if (state == NULL) return;
    if (wglGetCurrentContext() == NULL) return;

    glPushAttrib(GL_ENABLE_BIT | GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT |
                 GL_CURRENT_BIT | GL_POLYGON_BIT | GL_TEXTURE_BIT);

    render_batched_enemies_and_shadows(state);
    render_batched_vfx(state);

    glPopAttrib();
}
