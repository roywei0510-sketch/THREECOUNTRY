#ifndef CHARACTER_H
#define CHARACTER_H

#include "game_types.h"

void character_lubu_init(PlayerState *player);
void character_lubu_update(PlayerState *player, float dt);
void character_lubu_render(const PlayerState *player);

#endif /* CHARACTER_H */
