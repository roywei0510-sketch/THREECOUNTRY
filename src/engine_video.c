#define COBJMACROS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "engine_video.h"
#include "engine_gl.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    bool active;
    bool mf_started;
    bool com_started;
    int width;
    int height;
    int fps;
    LONGLONG frame_index;
    LONGLONG frame_duration;
    IMFSinkWriter *writer;
    DWORD stream_index;
    GLuint pbos[2];
    int pbo_write_idx;
    int pbo_primed;
    uint8_t *flip_buf;
} VideoRecorder;

static VideoRecorder s_v;

int engine_video_start(const char *mp4_path, int width, int height, int fps) {
    if (s_v.active) return 0;
    memset(&s_v, 0, sizeof(s_v));
    s_v.width = width;
    s_v.height = height;
    s_v.fps = fps > 0 ? fps : 60;
    s_v.frame_duration = 10000000LL / (LONGLONG)s_v.fps;

    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(hr)) {
        s_v.com_started = true;
    } else if (hr != RPC_E_CHANGED_MODE) {
        fprintf(stderr, "[Video] CoInitializeEx failed: 0x%08lx\n", (unsigned long)hr);
        return -1;
    }

    hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    if (FAILED(hr)) {
        fprintf(stderr, "[Video] MFStartup failed: 0x%08lx\n", (unsigned long)hr);
        engine_video_stop();
        return -1;
    }
    s_v.mf_started = true;

    wchar_t wpath[MAX_PATH];
    if (MultiByteToWideChar(CP_UTF8, 0, mp4_path, -1, wpath, MAX_PATH) == 0) {
        engine_video_stop();
        return -1;
    }

    IMFAttributes *attrs = NULL;
    hr = MFCreateAttributes(&attrs, 1);
    if (SUCCEEDED(hr) && attrs) {
        IMFAttributes_SetUINT32(attrs, &MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    }

    hr = MFCreateSinkWriterFromURL(wpath, NULL, attrs, &s_v.writer);
    if (attrs) IMFAttributes_Release(attrs);
    if (FAILED(hr) || !s_v.writer) {
        fprintf(stderr, "[Video] MFCreateSinkWriterFromURL failed: 0x%08lx\n", (unsigned long)hr);
        engine_video_stop();
        return -1;
    }

    IMFMediaType *out_type = NULL;
    hr = MFCreateMediaType(&out_type);
    if (FAILED(hr)) {
        engine_video_stop();
        return -1;
    }
    IMFMediaType_SetGUID(out_type, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    IMFMediaType_SetGUID(out_type, &MF_MT_SUBTYPE, &MFVideoFormat_H264);
    IMFMediaType_SetUINT32(out_type, &MF_MT_AVG_BITRATE, 20000000);
    IMFMediaType_SetUINT32(out_type, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    IMFMediaType_SetUINT64(out_type, &MF_MT_FRAME_SIZE, ((UINT64)width << 32) | (UINT64)height);
    IMFMediaType_SetUINT64(out_type, &MF_MT_FRAME_RATE, ((UINT64)s_v.fps << 32) | 1ULL);
    IMFMediaType_SetUINT64(out_type, &MF_MT_PIXEL_ASPECT_RATIO, (1ULL << 32) | 1ULL);

    hr = IMFSinkWriter_AddStream(s_v.writer, out_type, &s_v.stream_index);
    IMFMediaType_Release(out_type);
    if (FAILED(hr)) {
        fprintf(stderr, "[Video] AddStream(H264) failed: 0x%08lx\n", (unsigned long)hr);
        engine_video_stop();
        return -1;
    }

    IMFMediaType *in_type = NULL;
    hr = MFCreateMediaType(&in_type);
    if (FAILED(hr)) {
        engine_video_stop();
        return -1;
    }
    IMFMediaType_SetGUID(in_type, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    IMFMediaType_SetGUID(in_type, &MF_MT_SUBTYPE, &MFVideoFormat_RGB32);
    IMFMediaType_SetUINT32(in_type, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    IMFMediaType_SetUINT64(in_type, &MF_MT_FRAME_SIZE, ((UINT64)width << 32) | (UINT64)height);
    IMFMediaType_SetUINT64(in_type, &MF_MT_FRAME_RATE, ((UINT64)s_v.fps << 32) | 1ULL);
    IMFMediaType_SetUINT64(in_type, &MF_MT_PIXEL_ASPECT_RATIO, (1ULL << 32) | 1ULL);

    hr = IMFSinkWriter_SetInputMediaType(s_v.writer, s_v.stream_index, in_type, NULL);
    IMFMediaType_Release(in_type);
    if (FAILED(hr)) {
        fprintf(stderr, "[Video] SetInputMediaType failed: 0x%08lx\n", (unsigned long)hr);
        engine_video_stop();
        return -1;
    }

    hr = IMFSinkWriter_BeginWriting(s_v.writer);
    if (FAILED(hr)) {
        fprintf(stderr, "[Video] BeginWriting failed: 0x%08lx\n", (unsigned long)hr);
        engine_video_stop();
        return -1;
    }

    size_t frame_bytes = (size_t)width * (size_t)height * 4;
    s_v.flip_buf = (uint8_t *)malloc(frame_bytes);
    if (!s_v.flip_buf) {
        engine_video_stop();
        return -1;
    }

    g_gl.glGenBuffers(2, s_v.pbos);
    for (int i = 0; i < 2; ++i) {
        g_gl.glBindBuffer(GL_PIXEL_PACK_BUFFER, s_v.pbos[i]);
        g_gl.glBufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)frame_bytes, NULL, GL_STREAM_READ);
    }
    g_gl.glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);

    s_v.active = true;
    printf("[Video] Recording 1080p@%d MP4 -> %s\n", s_v.fps, mp4_path);
    return 0;
}

static void encode_bgra_buffer(const uint8_t *src_bottom_up) {
    DWORD stride = (DWORD)(s_v.width * 4);
    DWORD total_bytes = stride * (DWORD)s_v.height;

    for (int y = 0; y < s_v.height; ++y) {
        const uint8_t *src_row = src_bottom_up + (size_t)(s_v.height - 1 - y) * stride;
        uint8_t *dst_row = s_v.flip_buf + (size_t)y * stride;
        memcpy(dst_row, src_row, stride);
    }

    IMFMediaBuffer *buf = NULL;
    if (FAILED(MFCreateMemoryBuffer(total_bytes, &buf)) || !buf) return;

    BYTE *dst = NULL;
    if (SUCCEEDED(IMFMediaBuffer_Lock(buf, &dst, NULL, NULL)) && dst) {
        memcpy(dst, s_v.flip_buf, total_bytes);
        IMFMediaBuffer_Unlock(buf);
        IMFMediaBuffer_SetCurrentLength(buf, total_bytes);

        IMFSample *sample = NULL;
        if (SUCCEEDED(MFCreateSample(&sample)) && sample) {
            IMFSample_AddBuffer(sample, buf);
            IMFSample_SetSampleTime(sample, s_v.frame_index * s_v.frame_duration);
            IMFSample_SetSampleDuration(sample, s_v.frame_duration);
            IMFSinkWriter_WriteSample(s_v.writer, s_v.stream_index, sample);
            IMFSample_Release(sample);
            s_v.frame_index++;
        }
    }
    IMFMediaBuffer_Release(buf);
}

void engine_video_capture_frame(unsigned int final_fbo) {
    if (!s_v.active) return;

    int write_idx = s_v.pbo_write_idx;
    int read_idx = 1 - write_idx;

    g_gl.glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)final_fbo);
    g_gl.glBindBuffer(GL_PIXEL_PACK_BUFFER, s_v.pbos[write_idx]);
    glReadPixels(0, 0, s_v.width, s_v.height, GL_BGRA, GL_UNSIGNED_BYTE, 0);

    if (s_v.pbo_primed) {
        g_gl.glBindBuffer(GL_PIXEL_PACK_BUFFER, s_v.pbos[read_idx]);
        const uint8_t *ptr = (const uint8_t *)g_gl.glMapBuffer(GL_PIXEL_PACK_BUFFER, GL_READ_ONLY);
        if (ptr) {
            encode_bgra_buffer(ptr);
            g_gl.glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
        }
    }

    g_gl.glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    g_gl.glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    s_v.pbo_write_idx = read_idx;
    s_v.pbo_primed = 1;
}

void engine_video_stop(void) {
    if (s_v.active && s_v.pbo_primed) {
        int last_idx = 1 - s_v.pbo_write_idx;
        g_gl.glBindBuffer(GL_PIXEL_PACK_BUFFER, s_v.pbos[last_idx]);
        const uint8_t *ptr = (const uint8_t *)g_gl.glMapBuffer(GL_PIXEL_PACK_BUFFER, GL_READ_ONLY);
        if (ptr) {
            encode_bgra_buffer(ptr);
            g_gl.glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
        }
        g_gl.glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    }

    if (s_v.pbos[0] || s_v.pbos[1]) {
        g_gl.glDeleteBuffers(2, s_v.pbos);
    }
    if (s_v.flip_buf) {
        free(s_v.flip_buf);
    }
    if (s_v.writer) {
        if (s_v.active) {
            IMFSinkWriter_Finalize(s_v.writer);
        }
        IMFSinkWriter_Release(s_v.writer);
    }
    if (s_v.mf_started) {
        MFShutdown();
    }
    if (s_v.com_started) {
        CoUninitialize();
    }
    if (s_v.active) {
        printf("[Video] Export finished (%lld frames)\n", (long long)s_v.frame_index);
    }
    memset(&s_v, 0, sizeof(s_v));
}

bool engine_video_is_recording(void) {
    return s_v.active;
}
