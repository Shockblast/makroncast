/* Proxy for yquake2/src/client/cl_entities.c — adds md2lite frame adjustment via __wrap_V_AddEntity */

#include "../refresh/r_shared.h"
#include "../../yquake2/src/client/cl_entities.c"

extern void __real_V_AddEntity(entity_t *ent);

void __wrap_V_AddEntity(entity_t *ent)
{
	if (ent->model && ent->model->type == mod_alias && ent->model->anim_speed_scale > 1)
	{
		int scale = ent->model->anim_speed_scale;
		ent->frame /= scale;
		ent->oldframe /= scale;
	}
	__real_V_AddEntity(ent);
}
