#ifndef ENGINE_H
#define ENGINE_H

#include "game_types.h"

int engine_init(GameState *state, int width, int height);
void engine_run(GameState *state);
void engine_shutdown(GameState *state);

#endif /* ENGINE_H */
