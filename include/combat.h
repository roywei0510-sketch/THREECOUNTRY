#ifndef COMBAT_H
#define COMBAT_H

#include "game_types.h"

void combat_init(GameState *state);
void combat_update(GameState *state, float dt);
void combat_render_enemies_and_vfx(const GameState *state);

#endif /* COMBAT_H */
