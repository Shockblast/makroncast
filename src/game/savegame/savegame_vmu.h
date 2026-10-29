/* Private shared bits of the MKV1 savegame split
   (savegame_vmu.c / savegame_vmubuild.c / savegame_vmuapply.c).
   Not for use outside savegame/. */

#ifndef SAVEGAME_VMU_H
#define SAVEGAME_VMU_H

/* moveinfo.state values (mirrors g_func.c, restore snapping only) */
#define VMU_MSTATE_TOP 0
#define VMU_MSTATE_BOTTOM 1

/* spawn_class categories for the spawn map */
#define VMU_CLS_IGNORE 0
#define VMU_CLS_MONSTER 1
#define VMU_CLS_MOVER 2		/* func_door, func_door_rotating, func_plat */
#define VMU_CLS_WALL 3		/* func_wall, func_explosive */
#define VMU_CLS_TRIGGER 4	/* trigger_once, trigger_counter, target_secret */
#define VMU_CLS_ITEM 5		/* item_*, weapon_*, ammo_*, key_* */
#define VMU_CLS_BUTTON 6	/* func_button (stuck-pressed only) */

/* Upper bound for the spawn-lump index space (power2: 1658) */
#define VMU_SPAWN_CLASS_MAX 2048

/* monster record mflags bits */
#define VMU_MFLAG_AGGRO 1	/* saw the player: hunt on load */
#define VMU_MFLAG_DEAD 2	/* corpse: restore dead, no AI */

/* classname predicate shared by the apply + census files */
qboolean VMU_IsMonsterClass(const char *classname);

#endif /* SAVEGAME_VMU_H */
