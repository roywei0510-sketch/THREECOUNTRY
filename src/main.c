#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.h"
#include "engine_video.h"

int main(int argc, char **argv) {
    GameState state;
    memset(&state, 0, sizeof(state));
    state.mode = GAME_MODE_MANUAL;
    state.difficulty = DIFFICULTY_NORMAL;
    state.difficulty_menu_open = true;
    state.combat.time_scale = 1.0f;

    const char *record_path = NULL;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--auto-demo") == 0) {
            state.mode = GAME_MODE_AUTO_DEMO;
            state.difficulty_menu_open = false;
        } else if (strcmp(argv[i], "--record-mp4") == 0 && i + 1 < argc) {
            record_path = argv[++i];
        } else if (strcmp(argv[i], "--difficulty") == 0 && i + 1 < argc) {
            const char *lvl = argv[++i];
            if (strcmp(lvl, "easy") == 0) state.difficulty = DIFFICULTY_EASY;
            else if (strcmp(lvl, "normal") == 0) state.difficulty = DIFFICULTY_NORMAL;
            else if (strcmp(lvl, "hard") == 0) state.difficulty = DIFFICULTY_HARD;
            else if (strcmp(lvl, "hell") == 0) state.difficulty = DIFFICULTY_HELL;
            state.difficulty_menu_open = false;
        }
    }

    if (engine_init(&state, GAME_TARGET_WIDTH, GAME_TARGET_HEIGHT) != 0) {
        fprintf(stderr, "[Main] Engine initialization failed.\n");
        return 1;
    }

    if (record_path) {
        engine_video_start(record_path, GAME_TARGET_WIDTH, GAME_TARGET_HEIGHT, GAME_TARGET_FPS);
    }

    engine_run(&state);
    engine_shutdown(&state);
    return 0;
}
