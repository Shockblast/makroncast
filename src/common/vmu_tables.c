/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program; if not, write to the Free
 * Software Foundation, Inc., 59 Temple Place - Suite 330,
 * Boston, MA 02111-1307, USA.
 *
 * =======================================================================
 *
 * Single definition of the MKV1 canonical tables (see vmu.h).
 * Order is wire format: appending is fine, reordering is not.
 *
 * =======================================================================
 */

#include "header/common.h"
#include "header/vmu.h"

const char *const vmu_map_names[] = {
	"base1", "base2", "base3", "biggun", "boss1", "boss2", "bunk1",
	"city1", "city2", "city3", "command", "cool1", "fact1", "fact2",
	"fact3", "hangar1", "hangar2", "jail1", "jail2", "jail3", "jail4",
	"jail5", "lab", "mine1", "mine2", "mine3", "mine4", "mintro",
	"power1", "power2", "security", "space", "strike", "train",
	"ware1", "ware2", "waste1", "waste2", "waste3"
};

const char *const vmu_monster_names[] = {
	"monster_berserk", "monster_boss2", "monster_boss3_stand",
	"monster_brain", "monster_chick", "monster_commander_body",
	"monster_flipper", "monster_floater", "monster_flyer",
	"monster_gladiator", "monster_gunner", "monster_hover",
	"monster_infantry", "monster_jorg", "monster_makron",
	"monster_medic", "monster_mutant", "monster_parasite",
	"monster_soldier", "monster_soldier_light", "monster_soldier_ss",
	"monster_supertank", "monster_tank", "monster_tank_commander",
	"misc_insane"
};

/* Wire order is format: fail the build if a table drifts from its
   VMU_*_COUNT instead of silently renumbering every save. */
typedef char vmu_map_count_check[
	(sizeof(vmu_map_names) / sizeof(vmu_map_names[0]) == VMU_MAP_COUNT)
	? 1 : -1];
typedef char vmu_monster_count_check[
	(sizeof(vmu_monster_names) / sizeof(vmu_monster_names[0]) ==
	VMU_MONSTER_COUNT) ? 1 : -1];
