#ifndef SCENE_H
#define SCENE_H

#include "game_types.h"

void scene_fortress_init(void);
void scene_fortress_update(float dt);
void scene_fortress_render(const CameraState *cam);
void scene_fortress_shutdown(void);

#endif /* SCENE_H */
