#include "engine_gl.h"
#include <GL/wglext.h>
#include <stdio.h>
#include <string.h>

EngineGL g_gl;

static void *load_gl_proc(HMODULE opengl_dll, const char *name) {
    void *p = (void *)(uintptr_t)wglGetProcAddress(name);
    if (p == NULL || p == (void *)0x1 || p == (void *)0x2 ||
        p == (void *)0x3 || p == (void *)-1) {
        p = (void *)(uintptr_t)GetProcAddress(opengl_dll, name);
    }
    return p;
}

static bool load_gl33_functions(void) {
    HMODULE opengl_dll = GetModuleHandleA("opengl32.dll");
    if (!opengl_dll) {
        opengl_dll = LoadLibraryA("opengl32.dll");
    }
    if (!opengl_dll) {
        return false;
    }

    memset(&g_gl, 0, sizeof(g_gl));

#define LOAD_GL(fn)                                                    \
    do {                                                               \
        g_gl.fn = (__typeof__(g_gl.fn))(uintptr_t)load_gl_proc(opengl_dll, #fn); \
        if (!g_gl.fn) {                                                \
            fprintf(stderr, "[GL] Missing required function: %s\n", #fn); \
            return false;                                              \
        }                                                              \
    } while (0)

    LOAD_GL(glGenVertexArrays);
    LOAD_GL(glBindVertexArray);
    LOAD_GL(glDeleteVertexArrays);
    LOAD_GL(glGenBuffers);
    LOAD_GL(glBindBuffer);
    LOAD_GL(glBufferData);
    LOAD_GL(glBufferSubData);
    LOAD_GL(glDeleteBuffers);
    LOAD_GL(glMapBuffer);
    LOAD_GL(glUnmapBuffer);
    LOAD_GL(glEnableVertexAttribArray);
    LOAD_GL(glVertexAttribPointer);
    LOAD_GL(glVertexAttribDivisor);
    LOAD_GL(glCreateShader);
    LOAD_GL(glShaderSource);
    LOAD_GL(glCompileShader);
    LOAD_GL(glGetShaderiv);
    LOAD_GL(glGetShaderInfoLog);
    LOAD_GL(glDeleteShader);
    LOAD_GL(glCreateProgram);
    LOAD_GL(glAttachShader);
    LOAD_GL(glLinkProgram);
    LOAD_GL(glGetProgramiv);
    LOAD_GL(glGetProgramInfoLog);
    LOAD_GL(glDeleteProgram);
    LOAD_GL(glUseProgram);
    LOAD_GL(glGetUniformLocation);
    LOAD_GL(glUniform1i);
    LOAD_GL(glUniform1f);
    LOAD_GL(glUniform2f);
    LOAD_GL(glUniform3fv);
    LOAD_GL(glUniform4fv);
    LOAD_GL(glUniformMatrix4fv);
    LOAD_GL(glDrawElementsInstanced);
    LOAD_GL(glGenFramebuffers);
    LOAD_GL(glBindFramebuffer);
    LOAD_GL(glFramebufferTexture2D);
    LOAD_GL(glCheckFramebufferStatus);
    LOAD_GL(glDeleteFramebuffers);
    LOAD_GL(glDrawBuffers);
    LOAD_GL(glBlitFramebuffer);
    LOAD_GL(glActiveTexture);

#undef LOAD_GL
    return true;
}

static bool setup_pixel_format(HDC hdc) {
    PIXELFORMATDESCRIPTOR pfd;
    memset(&pfd, 0, sizeof(pfd));
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    pfd.iLayerType = PFD_MAIN_PLANE;

    int pf = ChoosePixelFormat(hdc, &pfd);
    if (pf == 0) {
        return false;
    }
    return SetPixelFormat(hdc, pf, &pfd) == TRUE;
}

int engine_gl_create_window_and_context(
    const wchar_t *title,
    int width,
    int height,
    WNDPROC wnd_proc,
    HWND *out_hwnd,
    HDC *out_hdc,
    HGLRC *out_hglrc
) {
    HINSTANCE hinst = GetModuleHandleW(NULL);
    const wchar_t *class_name = L"ChixiaPassWindowClass";

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = class_name;

    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        fprintf(stderr, "[Win32] RegisterClassExW failed\n");
        return -1;
    }

    RECT rect = {0, 0, width, height};
    DWORD style = WS_OVERLAPPEDWINDOW;
    AdjustWindowRectEx(&rect, style, FALSE, 0);

    int win_w = rect.right - rect.left;
    int win_h = rect.bottom - rect.top;

    HWND hwnd = CreateWindowExW(
        0,
        class_name,
        title,
        style,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        win_w,
        win_h,
        NULL,
        NULL,
        hinst,
        NULL
    );
    if (!hwnd) {
        fprintf(stderr, "[Win32] CreateWindowExW failed\n");
        return -1;
    }

    HDC hdc = GetDC(hwnd);
    if (!hdc || !setup_pixel_format(hdc)) {
        fprintf(stderr, "[Win32] PixelFormat setup failed\n");
        DestroyWindow(hwnd);
        return -1;
    }

    HGLRC temp_ctx = wglCreateContext(hdc);
    if (!temp_ctx || !wglMakeCurrent(hdc, temp_ctx)) {
        fprintf(stderr, "[WGL] Failed to create bootstrap context\n");
        if (temp_ctx) wglDeleteContext(temp_ctx);
        ReleaseDC(hwnd, hdc);
        DestroyWindow(hwnd);
        return -1;
    }

    PFNWGLCREATECONTEXTATTRIBSARBPROC wglCreateContextAttribsARB =
        (PFNWGLCREATECONTEXTATTRIBSARBPROC)(uintptr_t)wglGetProcAddress("wglCreateContextAttribsARB");
    PFNWGLSWAPINTERVALEXTPROC wglSwapIntervalEXT =
        (PFNWGLSWAPINTERVALEXTPROC)(uintptr_t)wglGetProcAddress("wglSwapIntervalEXT");

    HGLRC core_ctx = temp_ctx;
    if (wglCreateContextAttribsARB) {
        const int attribs[] = {
            WGL_CONTEXT_MAJOR_VERSION_ARB, 3,
            WGL_CONTEXT_MINOR_VERSION_ARB, 3,
            WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB,
            0
        };
        HGLRC new_ctx = wglCreateContextAttribsARB(hdc, 0, attribs);
        if (new_ctx) {
            wglMakeCurrent(NULL, NULL);
            wglDeleteContext(temp_ctx);
            wglMakeCurrent(hdc, new_ctx);
            core_ctx = new_ctx;
        }
    }

    if (!load_gl33_functions()) {
        wglMakeCurrent(NULL, NULL);
        wglDeleteContext(core_ctx);
        ReleaseDC(hwnd, hdc);
        DestroyWindow(hwnd);
        return -1;
    }

    if (wglSwapIntervalEXT) {
        wglSwapIntervalEXT(1);
    }

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    *out_hwnd = hwnd;
    *out_hdc = hdc;
    *out_hglrc = core_ctx;
    return 0;
}

void engine_gl_destroy_window_and_context(HWND hwnd, HDC hdc, HGLRC hglrc) {
    if (hglrc) {
        wglMakeCurrent(NULL, NULL);
        wglDeleteContext(hglrc);
    }
    if (hwnd && hdc) {
        ReleaseDC(hwnd, hdc);
    }
    if (hwnd) {
        DestroyWindow(hwnd);
    }
}

static GLuint compile_shader_stage(GLenum type, const char *src, const char *debug_name) {
    GLuint shader = g_gl.glCreateShader(type);
    g_gl.glShaderSource(shader, 1, &src, NULL);
    g_gl.glCompileShader(shader);

    GLint ok = 0;
    g_gl.glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        g_gl.glGetShaderInfoLog(shader, (GLsizei)sizeof(log), NULL, log);
        fprintf(stderr, "[Shader:%s] Compile error:\n%s\n", debug_name, log);
        g_gl.glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint engine_gl_compile_program(const char *vs_src, const char *fs_src, const char *debug_name) {
    GLuint vs = compile_shader_stage(GL_VERTEX_SHADER, vs_src, debug_name);
    if (!vs) return 0;

    GLuint fs = compile_shader_stage(GL_FRAGMENT_SHADER, fs_src, debug_name);
    if (!fs) {
        g_gl.glDeleteShader(vs);
        return 0;
    }

    GLuint prog = g_gl.glCreateProgram();
    g_gl.glAttachShader(prog, vs);
    g_gl.glAttachShader(prog, fs);
    g_gl.glLinkProgram(prog);

    g_gl.glDeleteShader(vs);
    g_gl.glDeleteShader(fs);

    GLint ok = 0;
    g_gl.glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        g_gl.glGetProgramInfoLog(prog, (GLsizei)sizeof(log), NULL, log);
        fprintf(stderr, "[Program:%s] Link error:\n%s\n", debug_name, log);
        g_gl.glDeleteProgram(prog);
        return 0;
    }
    return prog;
}
