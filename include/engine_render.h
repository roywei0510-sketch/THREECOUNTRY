#ifndef ENGINE_RENDER_H
#define ENGINE_RENDER_H

#include "game_types.h"
#include <stdbool.h>

#define ENGINE_MAX_BATCH_INSTANCES 2048
#define ENGINE_SHADOW_MAP_SIZE 2048

typedef enum {
    ENGINE_MESH_CUBE = 0,
    ENGINE_MESH_CYLINDER,
    ENGINE_MESH_SPHERE,
    ENGINE_MESH_PLANE,
    ENGINE_MESH_COUNT
} EngineMeshId;

typedef struct {
    Vec3 base_color;
    float roughness;
    float rim_strength;
    float emissive_boost; /* Values > 1.0 trigger HDR Bloom */
    float detail_scale;   /* > 0.0 enables subtle procedural surface variation */
} EngineMaterial;

typedef struct {
    Mat4 model;
    Vec3 color;
    float emissive_boost;
    float roughness;
    float rim_strength;
    float detail_scale;
    float pad;
} EngineInstanceData;

int engine_render_init(int width, int height);
void engine_render_shutdown(void);

void engine_render_set_sun(Vec3 direction, Vec3 color, float intensity);
void engine_render_begin_frame(const CameraState *cam, Vec3 focus_point, float elapsed_time);
void engine_render_begin_shadow_pass(void);
void engine_render_begin_hdr_pass(void);
void engine_render_sync_fixed_pipeline(void);
void engine_render_bind_lit_program(void);
void engine_render_end_hdr_and_composite(int window_width, int window_height);
void engine_render_bind_final_fbo(void);
void engine_render_present_final_fbo(int window_width, int window_height);

bool engine_render_is_shadow_pass(void);
unsigned int engine_render_get_final_fbo(void);
int engine_render_get_width(void);
int engine_render_get_height(void);

void engine_render_mesh(EngineMeshId mesh, Mat4 model, EngineMaterial mat);
void engine_render_mesh_instanced(EngineMeshId mesh, const EngineInstanceData *instances, int count);

/* Fallback engine preview used only while scene/character/combat modules are empty stubs */
void engine_render_draw_fallback_if_empty(const GameState *state);
void engine_render_reset_draw_counter(void);

#endif /* ENGINE_RENDER_H */
