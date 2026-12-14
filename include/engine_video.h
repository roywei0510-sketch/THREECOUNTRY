#ifndef ENGINE_VIDEO_H
#define ENGINE_VIDEO_H

#include <stdbool.h>

int engine_video_start(const char *mp4_path, int width, int height, int fps);
void engine_video_capture_frame(unsigned int final_fbo);
void engine_video_stop(void);
bool engine_video_is_recording(void);

#endif /* ENGINE_VIDEO_H */
