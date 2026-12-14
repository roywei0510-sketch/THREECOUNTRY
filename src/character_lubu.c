#include "character.h"

void character_lubu_init(PlayerState *player) {
    player->position = (Vec3){0.0f, 0.0f, 0.0f};
    player->velocity = (Vec3){0.0f, 0.0f, 0.0f};
    player->yaw = 0.0f;
    player->hp = 1000.0f;
    player->max_hp = 1000.0f;
    player->ult_charge = 100.0f;
    player->action = PLAYER_IDLE;
    player->action_timer = 0.0f;
    player->combo_step = 0;
}

void character_lubu_update(PlayerState *player, float dt) {
    (void)player;
    (void)dt;
    /* Implement Lu Bu procedural armor/cape/feather rigging & combat animation in feat/character-scene */
}

void character_lubu_render(const PlayerState *player) {
    (void)player;
    /* Implement 3D rendering of Lu Bu & Sky Piercer halberd in feat/character-scene */
}
