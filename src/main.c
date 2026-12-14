#include <string.h>
#include "engine.h"

int main(void) {
    GameState state;
    memset(&state, 0, sizeof(state));
    state.mode = GAME_MODE_MANUAL;
    state.combat.time_scale = 1.0f;

    if (engine_init(&state, GAME_TARGET_WIDTH, GAME_TARGET_HEIGHT) != 0) {
        return 1;
    }

    engine_run(&state);
    engine_shutdown(&state);
    return 0;
}
