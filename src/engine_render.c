#include "engine_render.h"
#include "engine_gl.h"
#include "engine_math.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    float pos[3];
    float normal[3];
    float uv[2];
} EngineVertex;

typedef struct {
    GLuint vao;
    GLuint vbo;
    GLuint ebo;
    GLsizei index_count;
} MeshGPU;

typedef struct {
    int width;
    int height;

    MeshGPU meshes[ENGINE_MESH_COUNT];
    GLuint instance_vbo;
    GLuint empty_vao;

    GLuint shadow_fbo;
    GLuint shadow_tex;

    GLuint hdr_fbo;
    GLuint hdr_color_tex;
    GLuint hdr_depth_tex;

    GLuint bloom_fbo[2];
    GLuint bloom_tex[2];

    GLuint final_fbo;
    GLuint final_color_tex;

    GLuint shadow_prog;
    GLuint sky_prog;
    GLuint lit_prog;
    GLuint bloom_extract_prog;
    GLuint bloom_blur_prog;
    GLuint composite_prog;

    Vec3 sun_dir;
    Vec3 sun_color;
    float sun_intensity;

    Mat4 view_mat;
    Mat4 proj_mat;
    Mat4 view_proj_mat;
    Mat4 inv_view_proj_mat;
    Mat4 light_space_mat;
    Vec3 cam_pos;
    float elapsed_time;

    bool in_shadow_pass;
    int user_draw_calls;
    bool had_user_draws_last_frame;
} RenderState;

static RenderState s_r;

static const char *SHADOW_VS =
    "#version 330 core\n"
    "layout(location = 0) in vec3 aPos;\n"
    "layout(location = 3) in mat4 aInstModel;\n"
    "uniform mat4 uLightSpace;\n"
    "void main() {\n"
    "    gl_Position = uLightSpace * aInstModel * vec4(aPos, 1.0);\n"
    "}\n";

static const char *SHADOW_FS =
    "#version 330 core\n"
    "void main() {}\n";

static const char *FULLSCREEN_VS =
    "#version 330 core\n"
    "out vec2 vUV;\n"
    "void main() {\n"
    "    vec2 pos = vec2((gl_VertexID == 1) ? 3.0 : -1.0, (gl_VertexID == 2) ? 3.0 : -1.0);\n"
    "    vUV = pos * 0.5 + 0.5;\n"
    "    gl_Position = vec4(pos, 0.0, 1.0);\n"
    "}\n";

static const char *SKY_FS =
    "#version 330 core\n"
    "in vec2 vUV;\n"
    "out vec4 FragColor;\n"
    "uniform mat4 uInvViewProj;\n"
    "uniform vec3 uCamPos;\n"
    "uniform vec3 uSunDir;\n"
    "void main() {\n"
    "    vec4 ndc = vec4(vUV * 2.0 - 1.0, 1.0, 1.0);\n"
    "    vec4 world = uInvViewProj * ndc;\n"
    "    vec3 dir = normalize(world.xyz / world.w - uCamPos);\n"
    "    float h = clamp(dir.y * 0.5 + 0.5, 0.0, 1.0);\n"
    "    vec3 zenith = vec3(0.06, 0.04, 0.12);\n"
    "    vec3 mid_sky = vec3(0.36, 0.11, 0.14);\n"
    "    vec3 horizon = vec3(0.95, 0.36, 0.12);\n"
    "    vec3 col = mix(horizon, mid_sky, smoothstep(0.46, 0.65, h));\n"
    "    col = mix(col, zenith, smoothstep(0.62, 0.95, h));\n"
    "    float sun_dot = max(dot(dir, normalize(-uSunDir)), 0.0);\n"
    "    col += vec3(1.6, 0.72, 0.25) * pow(sun_dot, 16.0) * 0.65;\n"
    "    col += vec3(4.0, 2.2, 0.8) * smoothstep(0.997, 0.9994, sun_dot);\n"
    "    FragColor = vec4(col, 1.0);\n"
    "}\n";

static const char *LIT_VS =
    "#version 330 core\n"
    "layout(location = 0) in vec3 aPos;\n"
    "layout(location = 1) in vec3 aNormal;\n"
    "layout(location = 2) in vec2 aUV;\n"
    "layout(location = 3) in mat4 aInstModel;\n"
    "layout(location = 7) in vec4 aInstColorEmissive;\n"
    "layout(location = 8) in vec4 aInstMatParams;\n"
    "out vec3 vWorldPos;\n"
    "out vec3 vNormal;\n"
    "out vec2 vUV;\n"
    "out vec4 vLightSpacePos;\n"
    "out vec4 vColorEmissive;\n"
    "out vec4 vMatParams;\n"
    "uniform mat4 uViewProj;\n"
    "uniform mat4 uLightSpace;\n"
    "void main() {\n"
    "    vec4 wp = aInstModel * vec4(aPos, 1.0);\n"
    "    vWorldPos = wp.xyz;\n"
    "    mat3 normMat = transpose(inverse(mat3(aInstModel)));\n"
    "    vNormal = normalize(normMat * aNormal);\n"
    "    vUV = aUV;\n"
    "    vLightSpacePos = uLightSpace * wp;\n"
    "    vColorEmissive = aInstColorEmissive;\n"
    "    vMatParams = aInstMatParams;\n"
    "    gl_Position = uViewProj * wp;\n"
    "}\n";

static const char *LIT_FS =
    "#version 330 core\n"
    "in vec3 vWorldPos;\n"
    "in vec3 vNormal;\n"
    "in vec2 vUV;\n"
    "in vec4 vLightSpacePos;\n"
    "in vec4 vColorEmissive;\n"
    "in vec4 vMatParams;\n"
    "out vec4 FragColor;\n"
    "uniform sampler2D uShadowMap;\n"
    "uniform vec3 uCamPos;\n"
    "uniform vec3 uSunDir;\n"
    "uniform vec3 uSunColor;\n"
    "uniform float uSunIntensity;\n"
    "float sample_shadow(vec4 lsp, vec3 n, vec3 l) {\n"
    "    vec3 proj = lsp.xyz / lsp.w;\n"
    "    proj = proj * 0.5 + 0.5;\n"
    "    if (proj.z > 1.0 || proj.x < 0.0 || proj.x > 1.0 || proj.y < 0.0 || proj.y > 1.0) return 0.0;\n"
    "    float bias = max(0.0025 * (1.0 - dot(n, l)), 0.0007);\n"
    "    vec2 texel = 1.0 / textureSize(uShadowMap, 0);\n"
    "    float shadow = 0.0;\n"
    "    for (int x = -1; x <= 1; ++x) {\n"
    "        for (int y = -1; y <= 1; ++y) {\n"
    "            float d = texture(uShadowMap, proj.xy + vec2(x, y) * texel).r;\n"
    "            shadow += (proj.z - bias > d) ? 1.0 : 0.0;\n"
    "        }\n"
    "    }\n"
    "    return shadow / 9.0;\n"
    "}\n"
    "void main() {\n"
    "    vec3 N = normalize(vNormal);\n"
    "    vec3 V = normalize(uCamPos - vWorldPos);\n"
    "    vec3 L = normalize(-uSunDir);\n"
    "    vec3 H = normalize(L + V);\n"
    "    vec3 albedo = vColorEmissive.rgb;\n"
    "    float emissive = vColorEmissive.a;\n"
    "    float roughness = clamp(vMatParams.x, 0.05, 1.0);\n"
    "    float rim_strength = vMatParams.y;\n"
    "    float detail_scale = vMatParams.z;\n"
    "    if (detail_scale > 0.01) {\n"
    "        float gx = abs(fract(vWorldPos.x * detail_scale) - 0.5);\n"
    "        float gz = abs(fract(vWorldPos.z * detail_scale) - 0.5);\n"
    "        float seam = smoothstep(0.45, 0.49, max(gx, gz));\n"
    "        float grain = 0.92 + 0.08 * sin(vWorldPos.x * 3.7 + vWorldPos.z * 2.9);\n"
    "        albedo *= grain * mix(1.0, 0.65, seam);\n"
    "    }\n"
    "    float ndotl = max(dot(N, L), 0.0);\n"
    "    float spec_pow = mix(96.0, 12.0, roughness);\n"
    "    float spec = pow(max(dot(N, H), 0.0), spec_pow) * (1.0 - roughness * 0.75);\n"
    "    float shadow = sample_shadow(vLightSpacePos, N, L);\n"
    "    vec3 hemi_sky = vec3(0.32, 0.16, 0.22);\n"
    "    vec3 hemi_gnd = vec3(0.14, 0.09, 0.07);\n"
    "    vec3 ambient = mix(hemi_gnd, hemi_sky, N.y * 0.5 + 0.5) * albedo * 0.75;\n"
    "    vec3 direct = (albedo * ndotl + uSunColor * spec * 0.55) * uSunColor * uSunIntensity * (1.0 - shadow * 0.78);\n"
    "    float rim = pow(1.0 - max(dot(N, V), 0.0), 3.0) * rim_strength;\n"
    "    vec3 rim_col = uSunColor * rim * 0.9;\n"
    "    vec3 color = ambient + direct + rim_col + albedo * max(emissive - 1.0, 0.0);\n"
    "    float dist = length(uCamPos - vWorldPos);\n"
    "    float fog = 1.0 - exp(-pow(dist * 0.0085, 1.6));\n"
    "    vec3 fog_color = vec3(0.55, 0.20, 0.10);\n"
    "    color = mix(color, fog_color, clamp(fog, 0.0, 0.85));\n"
    "    FragColor = vec4(color, 1.0);\n"
    "}\n";

static const char *BLOOM_EXTRACT_FS =
    "#version 330 core\n"
    "in vec2 vUV;\n"
    "out vec4 FragColor;\n"
    "uniform sampler2D uScene;\n"
    "void main() {\n"
    "    vec3 c = texture(uScene, vUV).rgb;\n"
    "    float lum = dot(c, vec3(0.2126, 0.7152, 0.0722));\n"
    "    float factor = smoothstep(0.95, 1.65, lum);\n"
    "    FragColor = vec4(c * factor, 1.0);\n"
    "}\n";

static const char *BLOOM_BLUR_FS =
    "#version 330 core\n"
    "in vec2 vUV;\n"
    "out vec4 FragColor;\n"
    "uniform sampler2D uTex;\n"
    "uniform vec2 uTexelOffset;\n"
    "void main() {\n"
    "    const float w[5] = float[](0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216);\n"
    "    vec3 res = texture(uTex, vUV).rgb * w[0];\n"
    "    for (int i = 1; i < 5; ++i) {\n"
    "        vec2 off = uTexelOffset * float(i);\n"
    "        res += texture(uTex, vUV + off).rgb * w[i];\n"
    "        res += texture(uTex, vUV - off).rgb * w[i];\n"
    "    }\n"
    "    FragColor = vec4(res, 1.0);\n"
    "}\n";

static const char *COMPOSITE_FS =
    "#version 330 core\n"
    "in vec2 vUV;\n"
    "out vec4 FragColor;\n"
    "uniform sampler2D uScene;\n"
    "uniform sampler2D uBloom;\n"
    "vec3 aces_tonemap(vec3 x) {\n"
    "    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;\n"
    "    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);\n"
    "}\n"
    "void main() {\n"
    "    vec3 hdr = texture(uScene, vUV).rgb + texture(uBloom, vUV).rgb * 0.65;\n"
    "    vec3 mapped = aces_tonemap(hdr);\n"
    "    mapped = pow(mapped, vec3(1.0 / 2.2));\n"
    "    FragColor = vec4(mapped, 1.0);\n"
    "}\n";

static MeshGPU upload_mesh(const EngineVertex *verts, int vcount, const unsigned int *idx, int icount) {
    MeshGPU m;
    memset(&m, 0, sizeof(m));
    m.index_count = (GLsizei)icount;

    g_gl.glGenVertexArrays(1, &m.vao);
    g_gl.glGenBuffers(1, &m.vbo);
    g_gl.glGenBuffers(1, &m.ebo);

    g_gl.glBindVertexArray(m.vao);
    g_gl.glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
    g_gl.glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(vcount * sizeof(EngineVertex)), verts, GL_STATIC_DRAW);

    g_gl.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ebo);
    g_gl.glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(icount * sizeof(unsigned int)), idx, GL_STATIC_DRAW);

    g_gl.glEnableVertexAttribArray(0);
    g_gl.glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(EngineVertex), (void *)0);
    g_gl.glEnableVertexAttribArray(1);
    g_gl.glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(EngineVertex), (void *)(3 * sizeof(float)));
    g_gl.glEnableVertexAttribArray(2);
    g_gl.glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(EngineVertex), (void *)(6 * sizeof(float)));

    /* Bind shared instance attributes on locations 3..8 */
    g_gl.glBindBuffer(GL_ARRAY_BUFFER, s_r.instance_vbo);
    for (int i = 0; i < 4; ++i) {
        GLuint loc = (GLuint)(3 + i);
        g_gl.glEnableVertexAttribArray(loc);
        g_gl.glVertexAttribPointer(loc, 4, GL_FLOAT, GL_FALSE, sizeof(EngineInstanceData),
                                   (void *)(uintptr_t)(i * 4 * sizeof(float)));
        g_gl.glVertexAttribDivisor(loc, 1);
    }
    g_gl.glEnableVertexAttribArray(7);
    g_gl.glVertexAttribPointer(7, 4, GL_FLOAT, GL_FALSE, sizeof(EngineInstanceData),
                               (void *)offsetof(EngineInstanceData, color));
    g_gl.glVertexAttribDivisor(7, 1);

    g_gl.glEnableVertexAttribArray(8);
    g_gl.glVertexAttribPointer(8, 4, GL_FLOAT, GL_FALSE, sizeof(EngineInstanceData),
                               (void *)offsetof(EngineInstanceData, roughness));
    g_gl.glVertexAttribDivisor(8, 1);

    g_gl.glBindVertexArray(0);
    g_gl.glBindBuffer(GL_ARRAY_BUFFER, 0);
    g_gl.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    return m;
}

static MeshGPU build_cube_mesh(void) {
    static const EngineVertex verts[24] = {
        /* +Z */ {{-0.5f,-0.5f, 0.5f},{0,0,1},{0,0}}, {{ 0.5f,-0.5f, 0.5f},{0,0,1},{1,0}},
                 {{ 0.5f, 0.5f, 0.5f},{0,0,1},{1,1}}, {{-0.5f, 0.5f, 0.5f},{0,0,1},{0,1}},
        /* -Z */ {{ 0.5f,-0.5f,-0.5f},{0,0,-1},{0,0}},{{-0.5f,-0.5f,-0.5f},{0,0,-1},{1,0}},
                 {{-0.5f, 0.5f,-0.5f},{0,0,-1},{1,1}},{{ 0.5f, 0.5f,-0.5f},{0,0,-1},{0,1}},
        /* +X */ {{ 0.5f,-0.5f, 0.5f},{1,0,0},{0,0}}, {{ 0.5f,-0.5f,-0.5f},{1,0,0},{1,0}},
                 {{ 0.5f, 0.5f,-0.5f},{1,0,0},{1,1}}, {{ 0.5f, 0.5f, 0.5f},{1,0,0},{0,1}},
        /* -X */ {{-0.5f,-0.5f,-0.5f},{-1,0,0},{0,0}},{{-0.5f,-0.5f, 0.5f},{-1,0,0},{1,0}},
                 {{-0.5f, 0.5f, 0.5f},{-1,0,0},{1,1}},{{-0.5f, 0.5f,-0.5f},{-1,0,0},{0,1}},
        /* +Y */ {{-0.5f, 0.5f, 0.5f},{0,1,0},{0,0}}, {{ 0.5f, 0.5f, 0.5f},{0,1,0},{1,0}},
                 {{ 0.5f, 0.5f,-0.5f},{0,1,0},{1,1}}, {{-0.5f, 0.5f,-0.5f},{0,1,0},{0,1}},
        /* -Y */ {{-0.5f,-0.5f,-0.5f},{0,-1,0},{0,0}},{{ 0.5f,-0.5f,-0.5f},{0,-1,0},{1,0}},
                 {{ 0.5f,-0.5f, 0.5f},{0,-1,0},{1,1}},{{-0.5f,-0.5f, 0.5f},{0,-1,0},{0,1}}
    };
    unsigned int idx[36];
    for (int f = 0; f < 6; ++f) {
        unsigned int b = (unsigned int)(f * 4);
        idx[f * 6 + 0] = b + 0; idx[f * 6 + 1] = b + 1; idx[f * 6 + 2] = b + 2;
        idx[f * 6 + 3] = b + 0; idx[f * 6 + 4] = b + 2; idx[f * 6 + 5] = b + 3;
    }
    return upload_mesh(verts, 24, idx, 36);
}

static MeshGPU build_plane_mesh(void) {
    static const EngineVertex verts[4] = {
        {{-0.5f, 0.0f,  0.5f}, {0,1,0}, {0,0}},
        {{ 0.5f, 0.0f,  0.5f}, {0,1,0}, {1,0}},
        {{ 0.5f, 0.0f, -0.5f}, {0,1,0}, {1,1}},
        {{-0.5f, 0.0f, -0.5f}, {0,1,0}, {0,1}}
    };
    static const unsigned int idx[6] = {0, 1, 2, 0, 2, 3};
    return upload_mesh(verts, 4, idx, 6);
}

static MeshGPU build_cylinder_mesh(void) {
    const int segs = 20;
    EngineVertex verts[20 * 4 + 2];
    unsigned int idx[20 * 12];
    int v = 0, ic = 0;

    for (int i = 0; i < segs; ++i) {
        float a0 = (float)i / (float)segs * 2.0f * ENGINE_PI;
        float a1 = (float)(i + 1) / (float)segs * 2.0f * ENGINE_PI;
        float c0 = cosf(a0), s0 = sinf(a0);
        float c1 = cosf(a1), s1 = sinf(a1);
        unsigned int base = (unsigned int)v;
        verts[v++] = (EngineVertex){{c0 * 0.5f, -0.5f, s0 * 0.5f}, {c0, 0, s0}, {(float)i / segs, 0}};
        verts[v++] = (EngineVertex){{c1 * 0.5f, -0.5f, s1 * 0.5f}, {c1, 0, s1}, {(float)(i + 1) / segs, 0}};
        verts[v++] = (EngineVertex){{c1 * 0.5f,  0.5f, s1 * 0.5f}, {c1, 0, s1}, {(float)(i + 1) / segs, 1}};
        verts[v++] = (EngineVertex){{c0 * 0.5f,  0.5f, s0 * 0.5f}, {c0, 0, s0}, {(float)i / segs, 1}};
        idx[ic++] = base; idx[ic++] = base + 2; idx[ic++] = base + 1;
        idx[ic++] = base; idx[ic++] = base + 3; idx[ic++] = base + 2;
    }

    int top_center = v;
    verts[v++] = (EngineVertex){{0, 0.5f, 0}, {0, 1, 0}, {0.5f, 0.5f}};
    int bot_center = v;
    verts[v++] = (EngineVertex){{0, -0.5f, 0}, {0, -1, 0}, {0.5f, 0.5f}};
    for (int i = 0; i < segs; ++i) {
        int b = i * 4;
        int n = ((i + 1) % segs) * 4;
        idx[ic++] = (unsigned int)top_center; idx[ic++] = (unsigned int)(n + 3); idx[ic++] = (unsigned int)(b + 3);
        idx[ic++] = (unsigned int)bot_center; idx[ic++] = (unsigned int)(b + 0); idx[ic++] = (unsigned int)(n + 0);
    }

    return upload_mesh(verts, v, idx, ic);
}

static MeshGPU build_sphere_mesh(void) {
    const int stacks = 12, slices = 16;
    EngineVertex verts[(12 + 1) * (16 + 1)];
    unsigned int idx[12 * 16 * 6];
    int v = 0, ic = 0;

    for (int y = 0; y <= stacks; ++y) {
        float vy = (float)y / (float)stacks;
        float phi = vy * ENGINE_PI;
        for (int x = 0; x <= slices; ++x) {
            float vx = (float)x / (float)slices;
            float theta = vx * 2.0f * ENGINE_PI;
            float nx = cosf(theta) * sinf(phi);
            float ny = cosf(phi);
            float nz = sinf(theta) * sinf(phi);
            verts[v++] = (EngineVertex){{nx * 0.5f, ny * 0.5f, nz * 0.5f}, {nx, ny, nz}, {vx, vy}};
        }
    }
    for (int y = 0; y < stacks; ++y) {
        for (int x = 0; x < slices; ++x) {
            unsigned int i0 = (unsigned int)(y * (slices + 1) + x);
            unsigned int i1 = i0 + (unsigned int)(slices + 1);
            idx[ic++] = i0; idx[ic++] = i1; idx[ic++] = i0 + 1;
            idx[ic++] = i0 + 1; idx[ic++] = i1; idx[ic++] = i1 + 1;
        }
    }
    return upload_mesh(verts, v, idx, ic);
}

static GLuint create_tex_2d(int w, int h, GLint internal_fmt, GLenum fmt, GLenum type, GLint filter) {
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, internal_fmt, w, h, 0, fmt, type, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return tex;
}

static bool invert_mat4(const float m[16], float inv_out[16]) {
    float inv[16];
    inv[0] = m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
    inv[4] = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
    inv[8] = m[4]*m[9]*m[15] - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14] + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
    inv[1] = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
    inv[5] = m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
    inv[9] = -m[0]*m[9]*m[15] + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
    inv[13] = m[0]*m[9]*m[14] - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
    inv[2] = m[1]*m[6]*m[15] - m[1]*m[7]*m[14] - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7] - m[13]*m[3]*m[6];
    inv[6] = -m[0]*m[6]*m[15] + m[0]*m[7]*m[14] + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7] + m[12]*m[3]*m[6];
    inv[10] = m[0]*m[5]*m[15] - m[0]*m[7]*m[13] - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7] - m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14] + m[0]*m[6]*m[13] + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6] + m[12]*m[2]*m[5];
    inv[3] = -m[1]*m[6]*m[11] + m[1]*m[7]*m[10] + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7] + m[9]*m[3]*m[6];
    inv[7] = m[0]*m[6]*m[11] - m[0]*m[7]*m[10] - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7] - m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11] + m[0]*m[7]*m[9] + m[4]*m[1]*m[11] - m[4]*m[3]*m[9] - m[8]*m[1]*m[7] + m[8]*m[3]*m[5];
    inv[15] = m[0]*m[5]*m[10] - m[0]*m[6]*m[9] - m[4]*m[1]*m[10] + m[4]*m[2]*m[9] + m[8]*m[1]*m[6] - m[8]*m[2]*m[5];

    float det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
    if (fabsf(det) < 1e-8f) return false;
    float inv_det = 1.0f / det;
    for (int i = 0; i < 16; ++i) inv_out[i] = inv[i] * inv_det;
    return true;
}

int engine_render_init(int width, int height) {
    memset(&s_r, 0, sizeof(s_r));
    s_r.width = width;
    s_r.height = height;
    s_r.sun_dir = vec3_normalize((Vec3){0.45f, -0.35f, -0.82f});
    s_r.sun_color = (Vec3){1.0f, 0.56f, 0.24f};
    s_r.sun_intensity = 2.6f;

    g_gl.glGenVertexArrays(1, &s_r.empty_vao);
    g_gl.glGenBuffers(1, &s_r.instance_vbo);
    g_gl.glBindBuffer(GL_ARRAY_BUFFER, s_r.instance_vbo);
    g_gl.glBufferData(GL_ARRAY_BUFFER,
                      (GLsizeiptr)(ENGINE_MAX_BATCH_INSTANCES * sizeof(EngineInstanceData)),
                      NULL, GL_DYNAMIC_DRAW);
    g_gl.glBindBuffer(GL_ARRAY_BUFFER, 0);

    s_r.meshes[ENGINE_MESH_CUBE] = build_cube_mesh();
    s_r.meshes[ENGINE_MESH_CYLINDER] = build_cylinder_mesh();
    s_r.meshes[ENGINE_MESH_SPHERE] = build_sphere_mesh();
    s_r.meshes[ENGINE_MESH_PLANE] = build_plane_mesh();

    s_r.shadow_prog = engine_gl_compile_program(SHADOW_VS, SHADOW_FS, "Shadow");
    s_r.sky_prog = engine_gl_compile_program(FULLSCREEN_VS, SKY_FS, "SunsetSky");
    s_r.lit_prog = engine_gl_compile_program(LIT_VS, LIT_FS, "LitMain");
    s_r.bloom_extract_prog = engine_gl_compile_program(FULLSCREEN_VS, BLOOM_EXTRACT_FS, "BloomExtract");
    s_r.bloom_blur_prog = engine_gl_compile_program(FULLSCREEN_VS, BLOOM_BLUR_FS, "BloomBlur");
    s_r.composite_prog = engine_gl_compile_program(FULLSCREEN_VS, COMPOSITE_FS, "Composite");

    if (!s_r.shadow_prog || !s_r.sky_prog || !s_r.lit_prog ||
        !s_r.bloom_extract_prog || !s_r.bloom_blur_prog || !s_r.composite_prog) {
        return -1;
    }

    /* Shadow Map FBO */
    g_gl.glGenFramebuffers(1, &s_r.shadow_fbo);
    s_r.shadow_tex = create_tex_2d(ENGINE_SHADOW_MAP_SIZE, ENGINE_SHADOW_MAP_SIZE,
                                   GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_FLOAT, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, s_r.shadow_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER);
    float border[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, border);
    g_gl.glBindFramebuffer(GL_FRAMEBUFFER, s_r.shadow_fbo);
    g_gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, s_r.shadow_tex, 0);
    GLenum none_buf = GL_NONE;
    g_gl.glDrawBuffers(1, &none_buf);

    /* HDR Scene FBO */
    g_gl.glGenFramebuffers(1, &s_r.hdr_fbo);
    s_r.hdr_color_tex = create_tex_2d(width, height, GL_RGBA16F, GL_RGBA, GL_FLOAT, GL_LINEAR);
    s_r.hdr_depth_tex = create_tex_2d(width, height, GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_FLOAT, GL_NEAREST);
    g_gl.glBindFramebuffer(GL_FRAMEBUFFER, s_r.hdr_fbo);
    g_gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_r.hdr_color_tex, 0);
    g_gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, s_r.hdr_depth_tex, 0);

    /* Half-res Ping-Pong Bloom FBOs */
    int bw = width / 2, bh = height / 2;
    g_gl.glGenFramebuffers(2, s_r.bloom_fbo);
    for (int i = 0; i < 2; ++i) {
        s_r.bloom_tex[i] = create_tex_2d(bw, bh, GL_RGBA16F, GL_RGBA, GL_FLOAT, GL_LINEAR);
        g_gl.glBindFramebuffer(GL_FRAMEBUFFER, s_r.bloom_fbo[i]);
        g_gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_r.bloom_tex[i], 0);
    }

    /* Final 1920x1080 RGBA8 FBO (also captured for 1080P MP4 export) */
    g_gl.glGenFramebuffers(1, &s_r.final_fbo);
    s_r.final_color_tex = create_tex_2d(width, height, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR);
    g_gl.glBindFramebuffer(GL_FRAMEBUFFER, s_r.final_fbo);
    g_gl.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_r.final_color_tex, 0);

    if (g_gl.glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "[Render] Framebuffer incomplete\n");
        g_gl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return -1;
    }

    g_gl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    return 0;
}

void engine_render_shutdown(void) {
    for (int i = 0; i < ENGINE_MESH_COUNT; ++i) {
        if (s_r.meshes[i].vao) g_gl.glDeleteVertexArrays(1, &s_r.meshes[i].vao);
        if (s_r.meshes[i].vbo) g_gl.glDeleteBuffers(1, &s_r.meshes[i].vbo);
        if (s_r.meshes[i].ebo) g_gl.glDeleteBuffers(1, &s_r.meshes[i].ebo);
    }
    if (s_r.empty_vao) g_gl.glDeleteVertexArrays(1, &s_r.empty_vao);
    if (s_r.instance_vbo) g_gl.glDeleteBuffers(1, &s_r.instance_vbo);

    GLuint progs[] = {
        s_r.shadow_prog, s_r.sky_prog, s_r.lit_prog,
        s_r.bloom_extract_prog, s_r.bloom_blur_prog, s_r.composite_prog
    };
    for (size_t i = 0; i < sizeof(progs) / sizeof(progs[0]); ++i) {
        if (progs[i]) g_gl.glDeleteProgram(progs[i]);
    }

    GLuint texs[] = {
        s_r.shadow_tex, s_r.hdr_color_tex, s_r.hdr_depth_tex,
        s_r.bloom_tex[0], s_r.bloom_tex[1], s_r.final_color_tex
    };
    glDeleteTextures((GLsizei)(sizeof(texs) / sizeof(texs[0])), texs);

    GLuint fbos[] = {
        s_r.shadow_fbo, s_r.hdr_fbo, s_r.bloom_fbo[0], s_r.bloom_fbo[1], s_r.final_fbo
    };
    g_gl.glDeleteFramebuffers((GLsizei)(sizeof(fbos) / sizeof(fbos[0])), fbos);
    memset(&s_r, 0, sizeof(s_r));
}

void engine_render_set_sun(Vec3 direction, Vec3 color, float intensity) {
    s_r.sun_dir = vec3_normalize(direction);
    s_r.sun_color = color;
    s_r.sun_intensity = intensity;
}

void engine_render_begin_frame(const CameraState *cam, Vec3 focus_point, float elapsed_time) {
    s_r.cam_pos = cam->position;
    s_r.elapsed_time = elapsed_time;

    float aspect = (float)s_r.width / (float)s_r.height;
    s_r.proj_mat = mat4_perspective(cam->fov_deg > 1.0f ? cam->fov_deg : 60.0f, aspect, 0.2f, 260.0f);
    s_r.view_mat = mat4_look_at(cam->position, cam->target, (Vec3){0.0f, 1.0f, 0.0f});
    s_r.view_proj_mat = mat4_mul(s_r.proj_mat, s_r.view_mat);
    invert_mat4(s_r.view_proj_mat.m, s_r.inv_view_proj_mat.m);

    Vec3 light_pos = vec3_sub(focus_point, vec3_scale(s_r.sun_dir, 45.0f));
    Mat4 light_view = mat4_look_at(light_pos, focus_point, (Vec3){0.0f, 1.0f, 0.0f});
    Mat4 light_proj = mat4_ortho(-32.0f, 32.0f, -32.0f, 32.0f, 1.0f, 120.0f);
    s_r.light_space_mat = mat4_mul(light_proj, light_view);
}

void engine_render_reset_draw_counter(void) {
    s_r.had_user_draws_last_frame = (s_r.user_draw_calls > 0);
    s_r.user_draw_calls = 0;
}

void engine_render_begin_shadow_pass(void) {
    s_r.in_shadow_pass = true;
    g_gl.glBindFramebuffer(GL_FRAMEBUFFER, s_r.shadow_fbo);
    glViewport(0, 0, ENGINE_SHADOW_MAP_SIZE, ENGINE_SHADOW_MAP_SIZE);
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glCullFace(GL_FRONT);

    g_gl.glUseProgram(s_r.shadow_prog);
    g_gl.glUniformMatrix4fv(g_gl.glGetUniformLocation(s_r.shadow_prog, "uLightSpace"),
                            1, GL_FALSE, s_r.light_space_mat.m);
}

void engine_render_begin_hdr_pass(void) {
    s_r.in_shadow_pass = false;
    glCullFace(GL_BACK);
    g_gl.glBindFramebuffer(GL_FRAMEBUFFER, s_r.hdr_fbo);
    glViewport(0, 0, s_r.width, s_r.height);
    glClearColor(0.08f, 0.03f, 0.04f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    /* Render sunset gradient sky fullscreen */
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    g_gl.glUseProgram(s_r.sky_prog);
    g_gl.glUniformMatrix4fv(g_gl.glGetUniformLocation(s_r.sky_prog, "uInvViewProj"),
                            1, GL_FALSE, s_r.inv_view_proj_mat.m);
    g_gl.glUniform3fv(g_gl.glGetUniformLocation(s_r.sky_prog, "uCamPos"), 1, &s_r.cam_pos.x);
    g_gl.glUniform3fv(g_gl.glGetUniformLocation(s_r.sky_prog, "uSunDir"), 1, &s_r.sun_dir.x);
    g_gl.glBindVertexArray(s_r.empty_vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);

    /* Bind Lit Main Shader */
    engine_render_bind_lit_program();
}

void engine_render_sync_fixed_pipeline(void) {
    g_gl.glUseProgram(0);
    g_gl.glBindVertexArray(0);
    g_gl.glBindBuffer(GL_ARRAY_BUFFER, 0);
    g_gl.glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

    g_gl.glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    g_gl.glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_CULL_FACE);

    /* Default sunset lighting for fixed-pipeline batches (e.g. enemy soldiers) */
    const GLfloat sun_pos[4] = {-0.36f, 1.0f, -0.84f, 0.0f};
    const GLfloat sun_diff[4] = {1.0f, 0.78f, 0.56f, 1.0f};
    const GLfloat sun_amb[4] = {0.50f, 0.44f, 0.52f, 1.0f};
    glEnable(GL_LIGHT0);
    glLightfv(GL_LIGHT0, GL_POSITION, sun_pos);
    glLightfv(GL_LIGHT0, GL_DIFFUSE, sun_diff);
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, sun_amb);

    glMatrixMode(GL_PROJECTION);
    glLoadMatrixf(s_r.proj_mat.m);
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(s_r.view_mat.m);
}

void engine_render_bind_lit_program(void) {
    g_gl.glUseProgram(s_r.lit_prog);
    g_gl.glUniformMatrix4fv(g_gl.glGetUniformLocation(s_r.lit_prog, "uViewProj"),
                            1, GL_FALSE, s_r.view_proj_mat.m);
    g_gl.glUniformMatrix4fv(g_gl.glGetUniformLocation(s_r.lit_prog, "uLightSpace"),
                            1, GL_FALSE, s_r.light_space_mat.m);
    g_gl.glUniform3fv(g_gl.glGetUniformLocation(s_r.lit_prog, "uCamPos"), 1, &s_r.cam_pos.x);
    g_gl.glUniform3fv(g_gl.glGetUniformLocation(s_r.lit_prog, "uSunDir"), 1, &s_r.sun_dir.x);
    g_gl.glUniform3fv(g_gl.glGetUniformLocation(s_r.lit_prog, "uSunColor"), 1, &s_r.sun_color.x);
    g_gl.glUniform1f(g_gl.glGetUniformLocation(s_r.lit_prog, "uSunIntensity"), s_r.sun_intensity);

    g_gl.glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s_r.shadow_tex);
    g_gl.glUniform1i(g_gl.glGetUniformLocation(s_r.lit_prog, "uShadowMap"), 0);
}

void engine_render_end_hdr_and_composite(int window_width, int window_height) {
    (void)window_width;
    (void)window_height;

    int bw = s_r.width / 2, bh = s_r.height / 2;
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    g_gl.glBindVertexArray(s_r.empty_vao);

    /* 1. Bright-pass extract */
    g_gl.glBindFramebuffer(GL_FRAMEBUFFER, s_r.bloom_fbo[0]);
    glViewport(0, 0, bw, bh);
    g_gl.glUseProgram(s_r.bloom_extract_prog);
    g_gl.glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s_r.hdr_color_tex);
    g_gl.glUniform1i(g_gl.glGetUniformLocation(s_r.bloom_extract_prog, "uScene"), 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    /* 2. Ping-pong Gaussian blur */
    g_gl.glUseProgram(s_r.bloom_blur_prog);
    g_gl.glUniform1i(g_gl.glGetUniformLocation(s_r.bloom_blur_prog, "uTex"), 0);
    GLint offset_loc = g_gl.glGetUniformLocation(s_r.bloom_blur_prog, "uTexelOffset");
    for (int pass = 0; pass < 4; ++pass) {
        bool horiz = (pass % 2 == 0);
        g_gl.glBindFramebuffer(GL_FRAMEBUFFER, s_r.bloom_fbo[horiz ? 1 : 0]);
        glBindTexture(GL_TEXTURE_2D, s_r.bloom_tex[horiz ? 0 : 1]);
        g_gl.glUniform2f(offset_loc, horiz ? (1.0f / (float)bw) : 0.0f, horiz ? 0.0f : (1.0f / (float)bh));
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }

    /* 3. Tone-map & composite into 1920x1080 final_fbo */
    g_gl.glBindFramebuffer(GL_FRAMEBUFFER, s_r.final_fbo);
    glViewport(0, 0, s_r.width, s_r.height);
    g_gl.glUseProgram(s_r.composite_prog);
    g_gl.glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s_r.hdr_color_tex);
    g_gl.glUniform1i(g_gl.glGetUniformLocation(s_r.composite_prog, "uScene"), 0);
    g_gl.glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, s_r.bloom_tex[0]);
    g_gl.glUniform1i(g_gl.glGetUniformLocation(s_r.composite_prog, "uBloom"), 1);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    g_gl.glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    g_gl.glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    g_gl.glBindVertexArray(0);
    g_gl.glBindBuffer(GL_ARRAY_BUFFER, 0);
    g_gl.glUseProgram(0);

    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
}

void engine_render_bind_final_fbo(void) {
    g_gl.glBindFramebuffer(GL_FRAMEBUFFER, s_r.final_fbo);
    glViewport(0, 0, s_r.width, s_r.height);
    g_gl.glUseProgram(0);
    g_gl.glBindVertexArray(0);
    g_gl.glBindBuffer(GL_ARRAY_BUFFER, 0);
    g_gl.glActiveTexture(GL_TEXTURE0);
}

void engine_render_present_final_fbo(int window_width, int window_height) {
    g_gl.glBindFramebuffer(GL_READ_FRAMEBUFFER, s_r.final_fbo);
    g_gl.glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    g_gl.glBlitFramebuffer(0, 0, s_r.width, s_r.height,
                           0, 0, window_width > 0 ? window_width : s_r.width,
                           window_height > 0 ? window_height : s_r.height,
                           GL_COLOR_BUFFER_BIT, GL_LINEAR);
    g_gl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

bool engine_render_is_shadow_pass(void) {
    return s_r.in_shadow_pass;
}

unsigned int engine_render_get_final_fbo(void) {
    return (unsigned int)s_r.final_fbo;
}

int engine_render_get_width(void) {
    return s_r.width;
}

int engine_render_get_height(void) {
    return s_r.height;
}

void engine_render_mesh(EngineMeshId mesh, Mat4 model, EngineMaterial mat) {
    EngineInstanceData inst;
    inst.model = model;
    inst.color = mat.base_color;
    inst.emissive_boost = mat.emissive_boost > 0.0f ? mat.emissive_boost : 1.0f;
    inst.roughness = mat.roughness;
    inst.rim_strength = mat.rim_strength;
    inst.detail_scale = mat.detail_scale;
    inst.pad = 0.0f;
    engine_render_mesh_instanced(mesh, &inst, 1);
}

void engine_render_mesh_instanced(EngineMeshId mesh, const EngineInstanceData *instances, int count) {
    if (count <= 0 || mesh < 0 || mesh >= ENGINE_MESH_COUNT) return;
    if (count > ENGINE_MAX_BATCH_INSTANCES) count = ENGINE_MAX_BATCH_INSTANCES;

    if (!s_r.in_shadow_pass) {
        s_r.user_draw_calls++;
    }

    g_gl.glBindBuffer(GL_ARRAY_BUFFER, s_r.instance_vbo);
    g_gl.glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)((size_t)count * sizeof(EngineInstanceData)), instances);

    MeshGPU *m = &s_r.meshes[mesh];
    g_gl.glBindVertexArray(m->vao);
    g_gl.glDrawElementsInstanced(GL_TRIANGLES, m->index_count, GL_UNSIGNED_INT, 0, (GLsizei)count);
    g_gl.glBindVertexArray(0);
}

void engine_render_draw_fallback_if_empty(const GameState *state) {
    if (s_r.in_shadow_pass && s_r.had_user_draws_last_frame) {
        return;
    }
    if (!s_r.in_shadow_pass && s_r.user_draw_calls > 0) {
        return;
    }

    /* Minimal Greybox Engine Verification Preview (stone slab + Lu Bu marker + glowing beacon) */
    EngineMaterial stone = {{0.30f, 0.25f, 0.22f}, 0.85f, 0.15f, 1.0f, 0.5f};
    engine_render_mesh(ENGINE_MESH_PLANE, mat4_scale((Vec3){90.0f, 1.0f, 90.0f}), stone);

    EngineMaterial lubu_body = {{0.14f, 0.12f, 0.14f}, 0.35f, 0.9f, 1.0f, 0.0f};
    Vec3 p = state->player.position;
    Mat4 body_m = mat4_trs((Vec3){p.x, p.y + 0.95f, p.z}, (Vec3){0.0f, state->player.yaw, 0.0f}, (Vec3){0.7f, 1.85f, 0.5f});
    engine_render_mesh(ENGINE_MESH_CYLINDER, body_m, lubu_body);

    EngineMaterial gold_halberd = {{1.0f, 0.72f, 0.20f}, 0.2f, 1.0f, 2.4f, 0.0f};
    Mat4 halberd_m = mat4_trs((Vec3){p.x + 0.6f, p.y + 1.2f, p.z - 0.3f}, (Vec3){0.3f, state->player.yaw, 0.2f}, (Vec3){0.1f, 2.4f, 0.1f});
    engine_render_mesh(ENGINE_MESH_CUBE, halberd_m, gold_halberd);

    /* Keep fallback draw counter at 0 so real teammate modules take precedence next frame */
    if (!s_r.in_shadow_pass) {
        s_r.user_draw_calls = 0;
    }
}
