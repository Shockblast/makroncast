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
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 * 02111-1307, USA.
 *
 * =======================================================================
 *
 * Refresher setup and main part of the frame generation
 *
 * =======================================================================
 */

#include "header/local.h"
#include "../../../common/header/metrics.h"
#include "../display/header/hal_gfx.h"
#include "../display/header/hal_video.h"


#define NUM_BEAM_SEGS 6

model_t *r_worldmodel;

float gldepthmin, gldepthmax;

glconfig_t gl_config;
glstate_t gl_state;

/* r_notexture / r_particletexture are defined once in refresh/r_particle.c
 * (shared with the PVR renderer). */

static struct model_s *blob_shadow_model;
static int blob_shadow_model_generation = -1;


int r_visframecount; /* bumped when going to a new PVS */
int r_framecount; /* used for dlight push checking */

int c_brush_polys, c_alias_polys;

float v_blend[4]; /* final blending color */

void R_Strings(qboolean show_ext);

/* view origin */
vec3_t vup;
vec3_t vpn;
vec3_t vright;
vec3_t r_origin;

float r_world_matrix[16];
float r_base_world_matrix[16];

/* screen size info */
int r_viewcluster, r_viewcluster2, r_oldviewcluster, r_oldviewcluster2;


void LM_FreeLightmapBuffers(void);
void Scrap_Init(void);

extern void R_SetDefaultState(void);
extern void R_ResetGLBuffer(void);
extern void R_InitGLBuffer(void);
extern void R_FreeGLBuffer(void);
extern void R_RenderFlares(void);
extern void R_RenderLensFlares(void);

void
R_RotateForEntity(entity_t *e)
{
	glTranslatef(e->origin[0], e->origin[1], e->origin[2]);

	glRotatef(e->angles[1], 0, 0, 1);
	glRotatef(-e->angles[0], 0, 1, 0);
	glRotatef(-e->angles[2], 1, 0, 0);
}

void
R_DrawSpriteModel(entity_t *currententity, const model_t *currentmodel)
{
	float alpha = 1.0F;
	vec3_t point[4];
	dsprframe_t *frame;
	float *up, *right;
	dsprite_t *psprite;
	image_t *skin;

	R_EnableMultitexture(false);
	/* don't even bother culling, because it's just
	   a single polygon without a surface cache */
	psprite = (dsprite_t *)currentmodel->extradata;
	if (!psprite || (psprite->numframes <= 0) || !currentmodel->skins)
	{
		return;
	}

	currententity->frame %= psprite->numframes;
	if (currententity->frame < 0)
	{
		currententity->frame += psprite->numframes;
	}
	if (currententity->frame >= currentmodel->numskins)
	{
		return;
	}
	frame = &psprite->frames[currententity->frame];

	/* normal sprite */
	up = vup;
	right = vright;

	if (currententity->flags & RF_TRANSLUCENT)
	{
		alpha = currententity->alpha;
	}

	if (alpha != 1.0F)
	{
		glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	}

	glColor4f(1, 1, 1, alpha);

	skin = currentmodel->skins[currententity->frame];
	if (!skin)
	{
		skin = r_notexture; /* fallback... */
	}

	R_Bind(skin->texnum);

	// Dreamcast: UV Trick for NPOT Padded Sprites
	if (skin->scale_u != 1.0f || skin->scale_v != 1.0f)
	{
		glMatrixMode(GL_TEXTURE);
		glLoadIdentity();
		glScalef(skin->scale_u, skin->scale_v, 1.0f);
		glMatrixMode(GL_MODELVIEW);
	}

	R_TexEnv(GL_MODULATE);

	if (alpha == 1.0f)
	{
		glEnable(GL_ALPHA_TEST);
	}
	else
	{
		glDisable(GL_ALPHA_TEST);
	}

	GLfloat tex[] = {
		0, 1,
		0, 0,
		1, 0,
		1, 1
	};

	VectorMA( currententity->origin, -frame->origin_y, up, point[0] );
	VectorMA( point[0], -frame->origin_x, right, point[0] );

	VectorMA( currententity->origin, frame->height - frame->origin_y, up, point[1] );
	VectorMA( point[1], -frame->origin_x, right, point[1] );

	VectorMA( currententity->origin, frame->height - frame->origin_y, up, point[2] );
	VectorMA( point[2], frame->width - frame->origin_x, right, point[2] );

	VectorMA( currententity->origin, -frame->origin_y, up, point[3] );
	VectorMA( point[3], frame->width - frame->origin_x, right, point[3] );

	glEnableClientState( GL_VERTEX_ARRAY );
	glEnableClientState( GL_TEXTURE_COORD_ARRAY );

	glVertexPointer( 3, GL_FLOAT, 0, point );
	glTexCoordPointer( 2, GL_FLOAT, 0, tex );
	glDrawArrays( GL_TRIANGLE_FAN, 0, 4 );

	glDisableClientState( GL_VERTEX_ARRAY );
	glDisableClientState( GL_TEXTURE_COORD_ARRAY );

	// Dreamcast: Reset Texture Matrix if it was modified
	if (skin->scale_u != 1.0f || skin->scale_v != 1.0f)
	{
		glMatrixMode(GL_TEXTURE);
		glLoadIdentity();
		glMatrixMode(GL_MODELVIEW);
	}

	glDisable(GL_ALPHA_TEST);
	R_TexEnv(GL_REPLACE);

	if (alpha != 1.0F)
	{
		glDisable(GL_BLEND);
	}

	glColor4f(1, 1, 1, 1);
}

void
R_DrawNullModel(entity_t *currententity)
{
	vec3_t shadelight;

	if (currententity->flags & RF_FULLBRIGHT)
	{
		shadelight[0] = shadelight[1] = shadelight[2] = 1.0F;
	}
	else
	{
		R_LightPoint(currententity, currententity->origin, shadelight);
	}

	R_EnableMultitexture(false);
	glPushMatrix();
	R_RotateForEntity(currententity);

	glDisable(GL_TEXTURE_2D);
	glColor4f( shadelight[0], shadelight[1], shadelight[2], 1 );

    GLfloat vtxA[] = {
        0, 0, -16,
        16 * cos( 0 * M_PI / 2 ), 16 * sin( 0 * M_PI / 2 ), 0,
        16 * cos( 1 * M_PI / 2 ), 16 * sin( 1 * M_PI / 2 ), 0,
        16 * cos( 2 * M_PI / 2 ), 16 * sin( 2 * M_PI / 2 ), 0,
        16 * cos( 3 * M_PI / 2 ), 16 * sin( 3 * M_PI / 2 ), 0,
        16 * cos( 4 * M_PI / 2 ), 16 * sin( 4 * M_PI / 2 ), 0
    };

    glEnableClientState( GL_VERTEX_ARRAY );

    glVertexPointer( 3, GL_FLOAT, 0, vtxA );
    glDrawArrays( GL_TRIANGLE_FAN, 0, 6 );

    glDisableClientState( GL_VERTEX_ARRAY );

	GLfloat vtxB[] = {
		0, 0, 16,
		16 * cos( 4 * M_PI / 2 ), 16 * sin( 4 * M_PI / 2 ), 0,
		16 * cos( 3 * M_PI / 2 ), 16 * sin( 3 * M_PI / 2 ), 0,
		16 * cos( 2 * M_PI / 2 ), 16 * sin( 2 * M_PI / 2 ), 0,
		16 * cos( 1 * M_PI / 2 ), 16 * sin( 1 * M_PI / 2 ), 0,
		16 * cos( 0 * M_PI / 2 ), 16 * sin( 0 * M_PI / 2 ), 0
	};

	glEnableClientState( GL_VERTEX_ARRAY );

	glVertexPointer( 3, GL_FLOAT, 0, vtxB );
	glDrawArrays( GL_TRIANGLE_FAN, 0, 6 );

	glDisableClientState( GL_VERTEX_ARRAY );

	glColor4f(1, 1, 1, 1);
	glPopMatrix();
	glEnable(GL_TEXTURE_2D);
}

static void R_DrawEntitiesOnList(qboolean translucent)
{
	int i;

	Metrics_Begin(translucent ? "R_DrawEntitiesOnList(T)" : "R_DrawEntitiesOnList(O)");

	if (!r_drawentities->value)
	{
		Metrics_End();
		return;
	}



	if (!translucent)
	{
		/* draw non-transparent first */
		for (i = 0; i < r_newrefdef.num_entities; i++)
		{
			entity_t *currententity = &r_newrefdef.entities[i];

			if (currententity->flags & RF_VIEWERMODEL)
			{
				continue; /* viewer body: shadow only, never drawn */
			}

			if (currententity->flags & RF_TRANSLUCENT)
			{
				continue; /* solid */
			}

			if (currententity->flags & RF_WEAPONMODEL)
			{
				continue; /* first-person weapon drawn last, after flares */
			}

			if (currententity->flags & RF_BEAM)
			{
				R_DrawBeam(currententity);
			}
			else
			{
				const model_t *currentmodel = currententity->model;

				if (!currentmodel)
				{
					R_DrawNullModel(currententity);
					continue;
				}

				switch (currentmodel->type)
				{
					case mod_alias:
						R_DrawAliasModel(currententity, currentmodel);
						break;
					case mod_brush:
						R_DrawBrushModel(currententity, currentmodel);
						break;
					case mod_sprite:
						R_DrawSpriteModel(currententity, currentmodel);
						break;
					default:
						Com_Error(ERR_DROP, "Bad modeltype");
						break;
				}
			}
		}
	}
	else
	{
		/* draw transparent entities
		   we could sort these if it ever
		   becomes a problem... */
		glDepthMask(GL_FALSE);

		for (i = 0; i < r_newrefdef.num_entities; i++)
		{
			entity_t *currententity = &r_newrefdef.entities[i];

			if (currententity->flags & RF_VIEWERMODEL)
			{
				continue; /* viewer body: shadow only, never drawn */
			}

			if (!(currententity->flags & RF_TRANSLUCENT))
			{
				continue; /* solid */
			}

			if (currententity->flags & RF_BEAM)
			{
				R_DrawBeam(currententity);
			}
			else
			{
				const model_t *currentmodel = currententity->model;

				if (!currentmodel)
				{
					R_DrawNullModel(currententity);
					continue;
				}

				switch (currentmodel->type)
				{
					case mod_alias:
						R_DrawAliasModel(currententity, currentmodel);
						break;
					case mod_brush:
						R_DrawBrushModel(currententity, currentmodel);
						break;
					case mod_sprite:
						R_DrawSpriteModel(currententity, currentmodel);
						break;
					default:
						Com_Error(ERR_DROP, "Bad modeltype");
						break;
				}
			}
		}

		glDepthMask(GL_TRUE); /* back to writing */
		R_EnableMultitexture(false);
	}

	Metrics_End();
}


/*
 * R_DrawViewModel
 *
 * Draws the first-person weapon (RF_WEAPONMODEL) after the flares so the gun
 * always renders on top of any glow behind it, without relying on depth test
 * (which would let the weapon's DEPTHHACK region chop up nearby billboards).
 */
static void R_DrawViewModel(void)
{
	int i;

	if (!r_drawentities->value)
	{
		return;
	}

	for (i = 0; i < r_newrefdef.num_entities; i++)
	{
		entity_t *currententity = &r_newrefdef.entities[i];

		if (currententity->flags & RF_VIEWERMODEL)
		{
			continue;
		}

		if (currententity->flags & RF_TRANSLUCENT)
		{
			continue;
		}

		if (!(currententity->flags & RF_WEAPONMODEL))
		{
			continue;
		}

		if (currententity->flags & RF_BEAM)
		{
			R_DrawBeam(currententity);
		}
		else
		{
			const model_t *currentmodel = currententity->model;

			if (!currentmodel)
			{
				R_DrawNullModel(currententity);
				continue;
			}

			switch (currentmodel->type)
			{
				case mod_alias:
					R_DrawAliasModel(currententity, currentmodel);
					break;
				case mod_brush:
					R_DrawBrushModel(currententity, currentmodel);
					break;
				case mod_sprite:
					R_DrawSpriteModel(currententity, currentmodel);
					break;
				default:
					Com_Error(ERR_DROP, "Bad modeltype");
					break;
			}
		}
	}
}


/* Per-frame particle scratch, reused across frames instead of 3
 * managed-heap allocs + 3 frees per R_DrawParticles* call (each runs
 * twice per frame: underwater + above-water passes). Sustained fire
 * (explosions = hundreds of particles) turned that churn into
 * multi-ms SH-4 heap walks every frame. Grow-only; sized for the quad
 * layout (18 floats + 12 uvs + 24 bytes per particle), which also
 * covers the point layout below. Same lifetime policy as gl_buf. */
static GLfloat *part_vtx = NULL;
static GLfloat *part_tex = NULL;
static GLubyte *part_clr = NULL;
static int part_cap = 0;

static qboolean
R_ParticleScratch(int num_particles, GLfloat **vtx, GLfloat **tex,
		GLubyte **clr)
{
	if (num_particles > part_cap)
	{
		if (part_vtx) Z_Free(part_vtx);
		if (part_tex) Z_Free(part_tex);
		if (part_clr) Z_Free(part_clr);
		part_vtx = part_tex = NULL;
		part_clr = NULL;
		part_cap = 0;

		part_vtx = Mem_AllocTagged(3 * num_particles * 6 * sizeof(GLfloat), TAG_RENDERER);
		part_tex = Mem_AllocTagged(2 * num_particles * 6 * sizeof(GLfloat), TAG_RENDERER);
		part_clr = Mem_AllocTagged(4 * num_particles * 6 * sizeof(GLubyte), TAG_RENDERER);

		if (!part_vtx || !part_tex || !part_clr)
		{
			if (part_vtx) Z_Free(part_vtx);
			if (part_tex) Z_Free(part_tex);
			if (part_clr) Z_Free(part_clr);
			part_vtx = part_tex = NULL;
			part_clr = NULL;
			return false;
		}

		part_cap = num_particles;
	}

	*vtx = part_vtx;
	*tex = part_tex;
	*clr = part_clr;
	return true;
}

void
R_DrawParticles2(int num_particles, const particle_t particles[],
		const uint32_t *colortable)
{
	const particle_t *p;
	int i;
	vec3_t up, right;
	vec3_t base, c1, c2, c3;
	YQ2_ALIGNAS_TYPE(unsigned) byte color[4];

	GLfloat *vtx, *tex;
	GLubyte *clr;
	unsigned int index_vtx = 0;
	unsigned int index_tex = 0;
	unsigned int index_clr = 0;
	unsigned int j;
	qboolean centered;
	qboolean square;
	qboolean soft;
	qboolean triangle_mode;
	unsigned int verts_per;
	float uv0, uv1;

	(void)colortable;

	if (!R_ParticleScratch(num_particles, &vtx, &tex, &clr))
	{
		return;
	}

	centered = (r_particle_centered && r_particle_centered->value != 0);
	square = (r_particle_square && r_particle_square->value != 0);
	soft = (r_particle_look && r_particle_look->value != 0) && !square;
	/* Triangle mode (3 verts) covers the classic quadrant dot; a centred or
	 * full soft texture is clipped by the single triangle, and the 8x8
	 * square loses its outer corner (u+v > 1), so those keep the 6-vert
	 * quad. */
	triangle_mode = (r_particle_quads && r_particle_quads->value == 0) &&
		!centered && !soft && !square;
	verts_per = triangle_mode ? 3 : 6;
	uv0 = r_particle_uv0;
	uv1 = r_particle_uv1;

	R_Bind(r_particletexture->texnum);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glDepthMask(GL_FALSE); /* no z buffering */
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	R_TexEnv(GL_MODULATE);

	for ( p = particles, i = 0; i < num_particles; i++, p++ )
	{
		R_ParticleAxes(up, right, p);
		R_ParticleColorGamma(p, color);

		for (j = 0; j < verts_per; j++)
		{
			clr[index_clr++] = color[0];
			clr[index_clr++] = color[1];
			clr[index_clr++] = color[2];
			clr[index_clr++] = color[3];
		}

		VectorCopy(p->origin, base);
		if (centered)
		{
			VectorMA(base, -0.5f, up, base);
			VectorMA(base, -0.5f, right, base);
		}
		VectorAdd(base, up, c1);
		VectorAdd(c1, right, c2);
		VectorAdd(base, right, c3);

		// Base (0,0), Base+Up (1,0), Base+Right (0,1), Base+Up+Right (1,1)
		// Quad = 2 triangles (Base, Up, Right) + (Up, Up+Right, Right)
		tex[index_tex++] = uv0;
		tex[index_tex++] = uv0;
		vtx[index_vtx++] = base[0];
		vtx[index_vtx++] = base[1];
		vtx[index_vtx++] = base[2];

		tex[index_tex++] = uv1;
		tex[index_tex++] = uv0;
		vtx[index_vtx++] = c1[0];
		vtx[index_vtx++] = c1[1];
		vtx[index_vtx++] = c1[2];

		tex[index_tex++] = uv0;
		tex[index_tex++] = uv1;
		vtx[index_vtx++] = c3[0];
		vtx[index_vtx++] = c3[1];
		vtx[index_vtx++] = c3[2];

		if (!triangle_mode)
		{
			tex[index_tex++] = uv1;
			tex[index_tex++] = uv0;
			vtx[index_vtx++] = c1[0];
			vtx[index_vtx++] = c1[1];
			vtx[index_vtx++] = c1[2];

			tex[index_tex++] = uv1;
			tex[index_tex++] = uv1;
			vtx[index_vtx++] = c2[0];
			vtx[index_vtx++] = c2[1];
			vtx[index_vtx++] = c2[2];

			tex[index_tex++] = uv0;
			tex[index_tex++] = uv1;
			vtx[index_vtx++] = c3[0];
			vtx[index_vtx++] = c3[1];
			vtx[index_vtx++] = c3[2];
		}
	}

	glEnableClientState( GL_VERTEX_ARRAY );
	glEnableClientState( GL_TEXTURE_COORD_ARRAY );
	glEnableClientState( GL_COLOR_ARRAY );

	glVertexPointer( 3, GL_FLOAT, 0, vtx );
	glTexCoordPointer( 2, GL_FLOAT, 0, tex );
	glColorPointer( 4, GL_UNSIGNED_BYTE, 0, clr );
	glDrawArrays( GL_TRIANGLES, 0, num_particles * verts_per );

	glDisableClientState( GL_VERTEX_ARRAY );
	glDisableClientState( GL_TEXTURE_COORD_ARRAY );
	glDisableClientState( GL_COLOR_ARRAY );

	glDisable(GL_BLEND);
	glColor4f(1, 1, 1, 1);
	glDepthMask(GL_TRUE); /* back to normal Z buffering */
	R_TexEnv(GL_REPLACE);
}

void
R_DrawParticles(void)
{
	if (r_newrefdef.num_particles <= 0) /* avoiding VLA with no size and vertexes built on it */
	{
		return;
	}

	Metrics_Begin("R_DrawParticles");

	qboolean stereo_split_tb = ((gl_state.stereo_mode == STEREO_SPLIT_VERTICAL) && gl_state.camera_separation);
	qboolean stereo_split_lr = ((gl_state.stereo_mode == STEREO_SPLIT_HORIZONTAL) && gl_state.camera_separation);

	if ((int)r_particle_method->value == 0 && gl_config.pointparameters
		&& !(stereo_split_tb || stereo_split_lr))
	{
		int i;
		uint32_t rgb;
		const particle_t *p;

		GLfloat *vtx;
		GLubyte *clr;
		GLfloat *dummy_tex;

		/* Quad-layout scratch covers this (3N floats of 18N, 4N of 24N). */
		if (!R_ParticleScratch(r_newrefdef.num_particles, &vtx, &dummy_tex, &clr))
		{
			glDepthMask(GL_TRUE);
			Metrics_End();
			return;
		}

		unsigned int index_vtx = 0;
		unsigned int index_clr = 0;

		glDepthMask(GL_FALSE);
		glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		glDisable(GL_TEXTURE_2D);

		// assume the particle size looks good with window height 480px and scale according to real resolution
		glPointSize(r_particle_size->value * (float)r_newrefdef.height/480.0f);

		for ( i = 0, p = r_newrefdef.particles; i < r_newrefdef.num_particles; i++, p++ )
		{
			rgb = r_particle_palette[p->color & 0xFF];
			clr[index_clr++] = (byte)((rgb >> PAL_SHIFT_R) & PAL_COLOR_MASK);
			clr[index_clr++] = (byte)((rgb >> PAL_SHIFT_G) & PAL_COLOR_MASK);
			clr[index_clr++] = (byte)((rgb >> PAL_SHIFT_B) & PAL_COLOR_MASK);
			clr[index_clr++] = (byte)(p->alpha * 255.0f);

			vtx[index_vtx++] = p->origin[0];
			vtx[index_vtx++] = p->origin[1];
			vtx[index_vtx++] = p->origin[2];
		}

		glEnableClientState( GL_VERTEX_ARRAY );
		glEnableClientState( GL_COLOR_ARRAY );

		glVertexPointer( 3, GL_FLOAT, 0, vtx );
		glColorPointer( 4, GL_UNSIGNED_BYTE, 0, clr );
		glDrawArrays( GL_POINTS, 0, r_newrefdef.num_particles );

		glDisableClientState( GL_VERTEX_ARRAY );
		glDisableClientState( GL_COLOR_ARRAY );

		glDisable(GL_BLEND);
		glColor4f( 1, 1, 1, 1 );
		glDepthMask(GL_TRUE);
		glEnable(GL_TEXTURE_2D);
	}
	else
	{
		R_DrawParticles2(r_newrefdef.num_particles,
				r_newrefdef.particles, pal_base);
	}
	Metrics_End();
}


void
R_PolyBlend(void)
{
	if (!r_polyblend->value)
	{
		return;
	}

	if (!v_blend[3])
	{
		return;
	}

	glDisable(GL_ALPHA_TEST);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_TEXTURE_2D);

	glLoadIdentity();

	glRotatef(-90, 1, 0, 0); /* put Z going up */
	glRotatef(90, 0, 0, 1); /* put Z going up */

	glColor4f( v_blend[0], v_blend[1], v_blend[2], v_blend[3] );

	GLfloat vtx[] = {
		10, 100, 100,
		10, -100, 100,
		10, -100, -100,
		10, 100, -100
	};

	glEnableClientState( GL_VERTEX_ARRAY );

	glVertexPointer( 3, GL_FLOAT, 0, vtx );
	glDrawArrays( GL_TRIANGLE_FAN, 0, 4 );

	glDisableClientState( GL_VERTEX_ARRAY );

	glDisable(GL_BLEND);
	glEnable(GL_TEXTURE_2D);
	glEnable(GL_ALPHA_TEST);

	glColor4f(1, 1, 1, 1);
}

void
R_SetupFrame(void)
{
	int i;
	mleaf_t *leaf;

	r_framecount++;

	/* build the transformation matrix for the given view angles */
	VectorCopy(r_newrefdef.vieworg, r_origin);

	AngleVectors(r_newrefdef.viewangles, vpn, vright, vup);

	/* current viewcluster */
	if (!(r_newrefdef.rdflags & RDF_NOWORLDMODEL))
	{
		if (!r_worldmodel)
		{
			Com_Error(ERR_DROP, "%s: bad world model", __func__);
			return;
		}

		r_oldviewcluster = r_viewcluster;
		r_oldviewcluster2 = r_viewcluster2;
		leaf = Mod_PointInLeaf(r_origin, r_worldmodel->nodes);
		r_viewcluster = r_viewcluster2 = leaf->cluster;

		/* check above and below so crossing solid water doesn't draw wrong */
		if (!leaf->contents)
		{
			/* look down a bit */
			vec3_t temp;

			VectorCopy(r_origin, temp);
			temp[2] -= 16;
			leaf = Mod_PointInLeaf(temp, r_worldmodel->nodes);

			if (!(leaf->contents & CONTENTS_SOLID) &&
				(leaf->cluster != r_viewcluster2))
			{
				r_viewcluster2 = leaf->cluster;
			}
		}
		else
		{
			/* look up a bit */
			vec3_t temp;

			VectorCopy(r_origin, temp);
			temp[2] += 16;
			leaf = Mod_PointInLeaf(temp, r_worldmodel->nodes);

			if (!(leaf->contents & CONTENTS_SOLID) &&
				(leaf->cluster != r_viewcluster2))
			{
				r_viewcluster2 = leaf->cluster;
			}
		}
	}

	for (i = 0; i < 3; i++)
	{
		v_blend[i] = r_newrefdef.blend[i] * gl_state.sw_gamma;
	}
	v_blend[3] = r_newrefdef.blend[3];

	c_brush_polys = 0;
	c_alias_polys = 0;

	/* clear out the portion of the screen that the NOWORLDMODEL defines */
	if (r_newrefdef.rdflags & RDF_NOWORLDMODEL)
	{
		glEnable(GL_SCISSOR_TEST);
		glClearColor(0.0, 0.0, 0.0, 1);
		glScissor(r_newrefdef.x,
				viddef.height - r_newrefdef.height - r_newrefdef.y,
				r_newrefdef.width, r_newrefdef.height);
		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		glDisable(GL_SCISSOR_TEST);
	}
}

void
R_SetPerspective(GLdouble fovy)
{
	/* Float-only math: GLdouble/tan/sin force FPSCR.PR=1 toggles on SH-4
	 * every frame; a mistimed FTRV under PR=1 is undefined (Flycast warns
	 * "FTRV with PR=1", real HW hangs). Compute in float, cast at the call. */
	float fovy_f = (float)fovy;
	const float zNear = (gl_znear->value < 0.1f) ? 0.1f : gl_znear->value;
	const float zFar = (r_farsee->value) ? 8192.0f : 4096.0f;
	const float aspectratio = (float)r_newrefdef.width / (float)r_newrefdef.height;

	float xmin, xmax, ymin, ymax;

	/* traditional gluPerspective calculations - https://youtu.be/YqSNGcF5nvM?t=644 */
	ymax = zNear * tanf(fovy_f * (float)M_PI / 360.0f);
	xmax = ymax * aspectratio;

	/* gfx_underwater flag lets the GFX bridge know when the view is submerged,
	 * so it can apply the software waterwarp (method 1) as a post-process. */
	extern qboolean gfx_underwater;
	gfx_underwater = (r_newrefdef.rdflags & RDF_UNDERWATER) != 0;

	if ((r_newrefdef.rdflags & RDF_UNDERWATER) && gl_waterwarp->value
		&& (int)gl_waterwarp_method->value == 0)
	{
		const float warp = sinf(r_newrefdef.time * 1.5f) * 0.03f * gl_waterwarp->value;
		ymax *= 1.0f - warp;
		xmax *= 1.0f + warp;
	}

	ymin = -ymax;
	xmin = -xmax;

	if (gl_state.camera_separation)
	{
		const float separation = - gl_stereo_convergence->value * (2 * gl_state.camera_separation) / zNear;
		xmin += separation;
		xmax += separation;
	}

	glFrustum((GLdouble)xmin, (GLdouble)xmax, (GLdouble)ymin,
		  (GLdouble)ymax, (GLdouble)zNear, (GLdouble)zFar);
}


void
R_SetupGL(void)
{
	int x, x2, y2, y, w, h;

	/* set up viewport */
	x = r_newrefdef.x;
	x2 = r_newrefdef.x + r_newrefdef.width;
	y = (viddef.height - r_newrefdef.y);
	y2 = (viddef.height - (r_newrefdef.y + r_newrefdef.height));

	w = x2 - x;
	h = y - y2;

	qboolean drawing_left_eye = gl_state.camera_separation < 0;
	qboolean stereo_split_tb = ((gl_state.stereo_mode == STEREO_SPLIT_VERTICAL) && gl_state.camera_separation);
	qboolean stereo_split_lr = ((gl_state.stereo_mode == STEREO_SPLIT_HORIZONTAL) && gl_state.camera_separation);

	if(stereo_split_lr) {
		w = w / 2;
		x = drawing_left_eye ? (x / 2) : (x + viddef.width) / 2;
	}

	if(stereo_split_tb) {
		h = h / 2;
		y2 = drawing_left_eye ? (y2 + viddef.height) / 2 : (y2 / 2);
	}

	glViewport(x, y2, w, h);

	/* set up projection matrix */
	glMatrixMode(GL_PROJECTION);
	glLoadIdentity();

	R_SetPerspective(r_newrefdef.fov_y);

	glCullFace(GL_FRONT);

	glMatrixMode(GL_MODELVIEW);
	glLoadIdentity();

	glRotatef(-90, 1, 0, 0); /* put Z going up */
	glRotatef(90, 0, 0, 1); /* put Z going up */
	glRotatef(-r_newrefdef.viewangles[2], 1, 0, 0);
	glRotatef(-r_newrefdef.viewangles[0], 0, 1, 0);
	glRotatef(-r_newrefdef.viewangles[1], 0, 0, 1);
	glTranslatef(-r_newrefdef.vieworg[0], -r_newrefdef.vieworg[1],
			-r_newrefdef.vieworg[2]);

	glGetFloatv(GL_MODELVIEW_MATRIX, r_world_matrix);

	/* set drawing parms */
	if (r_cull->value)
	{
		glEnable(GL_CULL_FACE);
	}
	else
	{
		glDisable(GL_CULL_FACE);
	}

	glDisable(GL_BLEND);
	glDisable(GL_ALPHA_TEST);
	glEnable(GL_DEPTH_TEST);
}

void
R_Clear(void)
{
	// Sys_DebugPrintf("    Entering R_Clear\n");
	// Define which buffers need clearing
	GLbitfield clearFlags = 0;
	GLenum depthFunc = GL_LEQUAL;

	if (r_clear->value)
	{
		clearFlags |= GL_COLOR_BUFFER_BIT;
	}

	if (gl_state.stereo_mode >= STEREO_MODE_ROW_INTERLEAVED && gl_state.stereo_mode <= STEREO_MODE_PIXEL_INTERLEAVED)
	{
		glClearStencil(0);
		clearFlags |= GL_STENCIL_BUFFER_BIT;
	}
	else if (r_shadows->value && gl_state.stencil && gl_stencilshadow->value)
	{
		glClearStencil(1);
		clearFlags |= GL_STENCIL_BUFFER_BIT;
	}

	if (gl_config.tilerendering)
	{
		// TBR devices benefit from discarding/rewriting all buffers every frame
		clearFlags |= GL_STENCIL_BUFFER_BIT;

		if (gl_state.stereo_mode == STEREO_MODE_NONE)
		{
			clearFlags |= GL_COLOR_BUFFER_BIT;
		}
	}

	// Dreamcast: Always clear depth buffer and disable Z-trick logic
	// The PVR architecture requires clean depth state per frame.
	clearFlags |= GL_DEPTH_BUFFER_BIT;
	gldepthmin = 0;
	gldepthmax = 1;
	depthFunc = GL_LEQUAL;

	if (clearFlags)
	{
		glClearColor(0, 0, 0, 1);
		glClear(clearFlags);
	}
	// Sys_DebugPrintf("      - Setting DepthFunc...\n");
	glDepthFunc(depthFunc);
	// Sys_DebugPrintf("      - Setting DepthRange...\n");
	glDepthRange(gldepthmin, gldepthmax);
	// Sys_DebugPrintf("    Exiting R_Clear\n");
}
void
R_Flash(void)
{
	R_PolyBlend();
}

void
R_SetGL2D(void)
{
	int x, w, y, h;
	/* set 2D virtual screen size */
	qboolean drawing_left_eye = gl_state.camera_separation < 0;
	qboolean stereo_split_tb = ((gl_state.stereo_mode == STEREO_SPLIT_VERTICAL) && gl_state.camera_separation);
	qboolean stereo_split_lr = ((gl_state.stereo_mode == STEREO_SPLIT_HORIZONTAL) && gl_state.camera_separation);

	x = 0;
	w = viddef.width;
	y = 0;
	h = viddef.height;

	if(stereo_split_lr) {
		w =  w / 2;
		x = drawing_left_eye ? 0 : w;
	}

	if(stereo_split_tb) {
		h =  h / 2;
		y = drawing_left_eye ? h : 0;
	}

	glViewport(x, y, w, h);
	glMatrixMode(GL_PROJECTION);
	glLoadIdentity();
	glOrtho(0, viddef.width, viddef.height, 0, -99999, 99999);
	glMatrixMode(GL_MODELVIEW);
	glLoadIdentity();
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE);
	glDisable(GL_BLEND);
	glEnable(GL_ALPHA_TEST);
	glColor4f(1, 1, 1, 1);
}

/*
 * R_DrawBlobShadowQuad
 *
 * Callback for R_DrawBlobShadows: draws the blob shadow MD2 model
 * oriented to the surface normal (same technique as crosshair_3d).
 */
static void
R_DrawBlobShadowQuad(const blobshadow_t *shadow)
{
	entity_t ent;

	if (!blob_shadow_model ||
		strcmp(blob_shadow_model->name, "models/objects/blob_shadow/tris.md2") ||
		!blob_shadow_model->extradata ||
		blob_shadow_model->type != mod_alias ||
		blob_shadow_model_generation != R_GetImageGeneration())
	{
		blob_shadow_model = R_RegisterModel("models/objects/blob_shadow/tris.md2");
		if (!blob_shadow_model)
		{
			Com_Printf("[BLOB] R_RegisterModel returned NULL\n");
			return;
		}
		blob_shadow_model_generation = R_GetImageGeneration();
	}

	Mem_Zero(&ent, sizeof(ent));
	ent.model = blob_shadow_model;
	VectorCopy(shadow->origin, ent.origin);
	ent.origin[2] += 0.5f;
	ent.alpha = shadow->alpha;
	ent.scale = shadow->radius / 20.0f;
	ent.flags = RF_TRANSLUCENT | RF_FULLBRIGHT | RF_NOSHADOW;
	ent.frame = 0;
	ent.oldframe = 0;
	ent.backlerp = 0;

	AngleVectors2(shadow->normal, ent.angles);
	ent.angles[PITCH] += 90;

	/* Don't write depth for blob shadows: the disc is nearly coplanar with
	   the ground, so two overlapping shadows cause z-fighting. Read-only
	   depth keeps them blending correctly (GL_SRC_ALPHA). */
	glDepthMask(GL_FALSE);
	R_DrawAliasModel(&ent, blob_shadow_model);
	glDepthMask(GL_TRUE);
}

static void
R_InitBlobShadow(void)
{
}

static void
R_RenderView(refdef_t *fd)
{

	if (r_fulldark->modified)
	{
		r_fulldark->modified = false;
		if (r_fulldark->value)
		{
			Cvar_Set(r_fullbright->name, "0");
		}
	}

	if (r_fullbright->modified)
	{
		r_fullbright->modified = false;
		if (r_fullbright->value)
		{
			Cvar_Set(r_fulldark->name, "0");
		}
	}

	if (r_fulldark->value && r_newrefdef.lightstyles)
	{
		/* r_fulldark: opposite of r_fullbright. Zero every lightstyle so the
		   world lightmaps and entity lighting render black, leaving only the
		   additive *_glow overlays visible. Lightmaps rebuild once (the
		   style value change trips the cache) then stay black. */
		int i;
		for (i = 0; i < MAX_LIGHTSTYLES; i++)
		{
			r_newrefdef.lightstyles[i].white = 0.0f;
			r_newrefdef.lightstyles[i].rgb[0] = 0.0f;
			r_newrefdef.lightstyles[i].rgb[1] = 0.0f;
			r_newrefdef.lightstyles[i].rgb[2] = 0.0f;
		}
	}

	if ((gl_state.stereo_mode != STEREO_MODE_NONE) && gl_state.camera_separation) {

		qboolean drawing_left_eye = gl_state.camera_separation < 0;
		switch (gl_state.stereo_mode) {
			case STEREO_MODE_ANAGLYPH:
				{

					// Work out the colour for each eye.
					int anaglyph_colours[] = { 0x4, 0x3 }; // Left = red, right = cyan.

					if (strlen(gl_stereo_anaglyph_colors->string) == 2) {
						int eye, colour, missing_bits;
						// Decode the colour name from its character.
						for (eye = 0; eye < 2; ++eye) {
							colour = 0;
							switch (toupper((unsigned char)gl_stereo_anaglyph_colors->string[eye])) {
								case 'B': ++colour; // 001 Blue
								case 'G': ++colour; // 010 Green
								case 'C': ++colour; // 011 Cyan
								case 'R': ++colour; // 100 Red
								case 'M': ++colour; // 101 Magenta
								case 'Y': ++colour; // 110 Yellow
									anaglyph_colours[eye] = colour;
									break;
							}
						}
						// Fill in any missing bits.
						missing_bits = ~(anaglyph_colours[0] | anaglyph_colours[1]) & 0x3;
						for (eye = 0; eye < 2; ++eye) {
							anaglyph_colours[eye] |= missing_bits;
						}
					}

					// Set the current colour.
					glColorMask(
						!!(anaglyph_colours[drawing_left_eye] & 0x4),
						!!(anaglyph_colours[drawing_left_eye] & 0x2),
						!!(anaglyph_colours[drawing_left_eye] & 0x1),
						GL_TRUE
					);
				}
				break;
			case STEREO_MODE_ROW_INTERLEAVED:
			case STEREO_MODE_COLUMN_INTERLEAVED:
			case STEREO_MODE_PIXEL_INTERLEAVED:
				{
					qboolean flip_eyes = true;
					int client_x, client_y;

					GLshort screen[] = {
						0, 0,
						(GLshort)viddef.width, 0,
						(GLshort)viddef.width, (GLshort)viddef.height,
						0, (GLshort)viddef.height
					};

					//GLimp_GetClientAreaOffset(&client_x, &client_y);
					client_x = 0;
					client_y = 0;

					R_SetGL2D();

					glEnable(GL_STENCIL_TEST);
					glStencilMask(1);
					glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);

					glStencilOp(GL_REPLACE, GL_KEEP, GL_KEEP);
					glStencilFunc(GL_NEVER, 0, 1);

					glEnableClientState(GL_VERTEX_ARRAY);
					glVertexPointer(2, GL_SHORT, 0, screen);
					glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
					glDisableClientState(GL_VERTEX_ARRAY);

					glStencilOp(GL_INVERT, GL_KEEP, GL_KEEP);
					glStencilFunc(GL_NEVER, 1, 1);

					if (gl_state.stereo_mode == STEREO_MODE_ROW_INTERLEAVED || gl_state.stereo_mode == STEREO_MODE_PIXEL_INTERLEAVED)
					{
						for (int y = 0; y <= viddef.height; y += 2)
						{
							gl_buf.vtx[gl_buf.vt    ] = 0;
							gl_buf.vtx[gl_buf.vt + 1] = y - 0.5f;
							gl_buf.vtx[gl_buf.vt + 2] = viddef.width;
							gl_buf.vtx[gl_buf.vt + 3] = y - 0.5f;
							gl_buf.vt += 4;
						}
						flip_eyes ^= (client_y & 1);
					}

					if (gl_state.stereo_mode == STEREO_MODE_COLUMN_INTERLEAVED || gl_state.stereo_mode == STEREO_MODE_PIXEL_INTERLEAVED)
					{
						for (int x = 0; x <= viddef.width; x += 2)
						{
							gl_buf.vtx[gl_buf.vt    ] = x - 0.5f;
							gl_buf.vtx[gl_buf.vt + 1] = 0;
							gl_buf.vtx[gl_buf.vt + 2] = x - 0.5f;
							gl_buf.vtx[gl_buf.vt + 3] = viddef.height;
							gl_buf.vt += 4;
						}
						flip_eyes ^= (client_x & 1);
					}

					glEnableClientState(GL_VERTEX_ARRAY);
					glVertexPointer(2, GL_FLOAT, 0, gl_buf.vtx);
					glDrawArrays(GL_LINES, 0, gl_buf.vt / 2);
					glDisableClientState(GL_VERTEX_ARRAY);
					gl_buf.vt = 0;

					glStencilMask(0);
					glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

					glStencilFunc(GL_EQUAL, drawing_left_eye ^ flip_eyes, 1);
					glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
				}
				break;
			default:
				break;
		}
	}

	if (r_norefresh->value)
	{
		return;
	}

	Metrics_Begin("R_RenderView");
	r_newrefdef = *fd;


	if (!r_worldmodel && !(r_newrefdef.rdflags & RDF_NOWORLDMODEL))
	{
		/* During a map change the world model has been freed and is
		   re-registered by CL_PrepRefresh, but a loading-plaque frame can
		   run in between. Do not ERR_DROP: just skip world rendering and
		   let R_DrawWorld/R_RenderFlares no-op on the NULL model. */
		return;
	}

	if (r_speeds->value)
	{
		c_brush_polys = 0;
		c_alias_polys = 0;
	}


	if (gl_finish->value)
	{
		glFinish();
	}

	R_SetupFrame();
	R_SetupGL();
	R_SetFrustum(vup, vpn, vright, r_origin, r_newrefdef.fov_x, r_newrefdef.fov_y, frustum);
	R_PushDlights(r_worldmodel);

	R_MarkLeaves(); /* done here so we know if we're in water */

	R_DrawWorld();

	R_DrawEntitiesOnList(false); // Opaque entities (weapon deferred)

	/* Q3 blob after the opaque entities (see R_RenderDlightsQ3): world +
	 * brush-model depth is complete for the EQUAL test. */
	Metrics_Begin("R_Dlights");
	R_RenderDlightsQ3();
	Metrics_End();

	Metrics_Begin("R_Shadows");
	R_DrawBlobShadows(R_DrawBlobShadowQuad);
	Metrics_End();   /* R_Shadows */

	/* 
	 * Makroncast: Double-Pass Transparency Technique.
	 * Pass 1: Render underwater effects (no depth write).
	 * Water: Render water surface (writes depth).
	 * Pass 2: Render above-water effects (depth test handles occlusion).
	 */
	R_DrawParticles();          // Pass 1: Underwater
	R_DrawEntitiesOnList(true); // Pass 1: Underwater Sprites

	R_DrawAlphaSurfaces();      // Translucent world (Water/Windows) - Writes depth!

	R_DrawEntitiesOnList(true); // Pass 2: Above water Sprites
	R_DrawParticles();          // Pass 2: Above water

	/* Flashblend discs after the translucent passes: water/windows write
	   depth in R_DrawAlphaSurfaces, so a disc behind them is still rejected
	   by the depth test while a disc in front renders additively on top
	   instead of being blended under the translucent surface. */
	R_RenderDlights();

	/* Flares after the translucent passes: water/blob shadows are already on
	   screen, so the additive glow renders on top of them instead of being
	   dimmed/blended through them. Doors/elevators/opaque entities are drawn
	   before, and a flare in front of a door still renders over it. Through-wall
	   and through-entity glow is faded by the PVS+LOS (SV_Trace) test in
	   gl_flare.c, so no halos leak out of occluders. Depth test stays OFF and
	   writes stay OFF so the billboard never clips against its own surface. */
	R_RenderFlares();

	/* First-person weapon drawn after the flares so it covers glow behind it
	   (draw order, no depth-test clipping of the glow). */
	R_DrawViewModel();

	/* Lens-flare ghosts drawn after the weapon so they appear over the gun. */
	R_RenderLensFlares();

	R_Flash();

	if (r_speeds->value)
	{
		Com_Printf("%4i wpoly %4i epoly %i tex %i lmaps %i q3m %i q3s %i q3t\n",
				c_brush_polys, c_alias_polys, c_visible_textures,
				c_visible_lightmaps, c_q3blob_marked, c_q3blob_surfs,
				c_q3blob_tris);
	}

	switch (gl_state.stereo_mode) {
		case STEREO_MODE_NONE:
			break;
		case STEREO_MODE_ANAGLYPH:
			glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
			break;
		case STEREO_MODE_ROW_INTERLEAVED:
		case STEREO_MODE_COLUMN_INTERLEAVED:
		case STEREO_MODE_PIXEL_INTERLEAVED:
			glDisable(GL_STENCIL_TEST);
			break;
		default:
			break;
	}
	Metrics_End();
}


enum opengl_special_buffer_modes
static GL_GetSpecialBufferModeForStereoMode(enum stereo_modes stereo_mode) {
	switch (stereo_mode) {
		case STEREO_MODE_NONE:
		case STEREO_SPLIT_HORIZONTAL:
		case STEREO_SPLIT_VERTICAL:
		case STEREO_MODE_ANAGLYPH:
			return OPENGL_SPECIAL_BUFFER_MODE_NONE;
		case STEREO_MODE_OPENGL:
			return OPENGL_SPECIAL_BUFFER_MODE_STEREO;
		case STEREO_MODE_ROW_INTERLEAVED:
		case STEREO_MODE_COLUMN_INTERLEAVED:
		case STEREO_MODE_PIXEL_INTERLEAVED:
			return OPENGL_SPECIAL_BUFFER_MODE_STENCIL;
	}
	return OPENGL_SPECIAL_BUFFER_MODE_NONE;
}

static void
R_SetLightLevel(entity_t *currententity)
{
	vec3_t shadelight;

	if (r_newrefdef.rdflags & RDF_NOWORLDMODEL)
	{
		return;
	}

	if (!r_worldmodel)
	{
		return;
	}

	/* save off light value for server to look at */
	R_LightPoint(currententity, r_newrefdef.vieworg, shadelight);

	/* pick the greatest component, which should be the
	 * same as the mono value returned by software */
	if (shadelight[0] > shadelight[1])
	{
		if (shadelight[0] > shadelight[2])
		{
			r_lightlevel->value = 150 * shadelight[0];
		}
		else
		{
			r_lightlevel->value = 150 * shadelight[2];
		}
	}
	else
	{
		if (shadelight[1] > shadelight[2])
		{
			r_lightlevel->value = 150 * shadelight[1];
		}
		else
		{
			r_lightlevel->value = 150 * shadelight[2];
		}
	}
}




void
R_RenderFrame(refdef_t *fd)
{
	Metrics_Begin("R_RenderFrame");
	
	R_ApplyGLBuffer();	// menu rendering when needed
	R_RenderView(fd);

	R_SetLightLevel (NULL);

	Metrics_End();
}

// MAKRONCAST: Global retro resolution tracking
extern int target_w;
extern int target_h;

/*
 * Changes the video mode
 */
static int
SetMode_impl(int *pwidth, int *pheight, int mode, int fullscreen)
{
	int physical_w, physical_h;

	Com_Printf("Setting mode %d:", mode);

	// Get the actual intended physical resolution from the engine
	VID_GetModeInfo(&physical_w, &physical_h, mode);
	
	// Determine logical retro resolution HEIGHT
	if (mode <= 0) {
		target_h = 240;
	} else {
		target_h = 480;
	}

	// Calculate target_w based on the physical aspect ratio to support Widescreen!
	float aspect = (float)physical_w / (float)physical_h;
	target_w = (int)(target_h * aspect);

	// Initialize graphics with physical resolution
	*pwidth = physical_w;
	*pheight = physical_h;

	if (!GLimp_InitGraphics(fullscreen, pwidth, pheight)) {
		return rserr_invalid_mode;
	}

	// MAKRONCAST: Force engine logic to Retro Resolution!
	*pwidth = target_w;
	*pheight = target_h;
	viddef.width = target_w;
	viddef.height = target_h;

	return rserr_ok;
}

qboolean
R_SetMode(void)
{
	rserr_t err;
	int fullscreen;

	fullscreen = (int)vid_fullscreen->value;

	/* a bit hackish approach to enable custom resolutions:
	   Glimp_SetMode needs these values set for mode -1 */
	viddef.width = r_customwidth->value;
	viddef.height = r_customheight->value;

	if ((err = SetMode_impl(&viddef.width, &viddef.height, r_mode->value,
					 fullscreen)) == rserr_ok)
	{
		if (r_mode->value == -1)
		{
			gl_state.prev_mode = 4; /* safe default for custom mode */
		}
		else
		{
			gl_state.prev_mode = r_mode->value;
		}
	}
	else
	{
		if (err == rserr_invalid_mode)
		{
			Com_Printf("ref_gl::R_SetMode() - invalid mode\n");
			if (gl_msaa_samples->value != 0.0f)
			{
				Com_Printf("gl_msaa_samples was %d - will try again with gl_msaa_samples = 0\n", (int)gl_msaa_samples->value);
				Cvar_SetValue("r_msaa_samples", 0.0f);
				gl_msaa_samples->modified = false;

				if ((err = SetMode_impl(&viddef.width, &viddef.height, r_mode->value, 0)) == rserr_ok)
				{
					return true;
				}
			}
			if(r_mode->value == gl_state.prev_mode)
			{
				// trying again would result in a crash anyway, give up already
				// (this would happen if your initing fails at all and your resolution already was 640x480)
				return false;
			}
			Cvar_SetValue("r_mode", gl_state.prev_mode);
			r_mode->modified = false;
		}

		/* try setting it back to something safe */
		if ((err = SetMode_impl(&viddef.width, &viddef.height, gl_state.prev_mode, 0)) != rserr_ok)
		{
			Com_Printf("ref_gl::R_SetMode() - could not revert to safe mode\n");
			return false;
		}
	}

	return true;
}

#define GLEXTENSION_NPOT	"GL_ARB_texture_non_power_of_two"

static qboolean GL_CheckExtension(const char *ext)
{
	const char *extensions = (const char *)glGetString(GL_EXTENSIONS);
	if (!extensions || !ext)
		return false;

	return (strstr(extensions, ext) != NULL);
}

static void Arch_InitConfig(void)
{
	Com_Printf("\n\nConfiguring GFX Bridge (Unified GL1):\n");

	gl_config.pointparameters = GL_CheckExtension("GL_ARB_point_parameters");
#ifdef PLATFORM_PC
	/* Paletted textures rely on glColorTableEXT which is effectively a
	 * no-op on modern PC OpenGL drivers. The software expansion path
	 * (Path C in R_Upload8) correctly expands 8-bit data to 32-bit RGBA
	 * using the per-texture palette and is always used on PC instead. */
	gl_config.palettedtexture = false;
#else
	gl_config.palettedtexture = GL_CheckExtension("GL_EXT_paletted_texture") ||
	                            GL_CheckExtension("GL_EXT_shared_texture_palette") ||
	                            GL_CheckExtension("GL_SHARED_TEXTURE_PALETTE_EXT");
#endif

	/* r_palettedtextures is a user override for the auto-detected hardware
	 * paletted texture path:
	 *   -1 (default): auto - use the extension detection above.
	 *    0          : force off - always use the software 8->32-bit RGBA
	 *                 expansion path (Path C in R_Upload8). Useful as a
	 *                 fallback on Dreamcast if the hardware path misbehaves.
	 *    1          : force on - only honored when the extension is actually
	 *                 present; otherwise revert to software with a warning.
	 *                 On PC the extension is never advertised, so forcing on
	 *                 can never enable the no-op glColorTableEXT path. */
	if (r_palettedtexture->value == 0)
	{
		gl_config.palettedtexture = false;
	}
	else if (r_palettedtexture->value > 0)
	{
		if (!gl_config.palettedtexture)
		{
			Com_Printf("r_palettedtextures=1 but no paletted texture "
			           "extension detected; using software expansion\n");
		}
	}

	/* Anisotropic filtering is core functionality on modern GL, but some
	 * drivers don't advertise GL_EXT_texture_filter_anisotropic (and core
	 * profiles return NULL from glGetString(GL_EXTENSIONS)). Detect support
	 * by querying the max anisotropy directly: if the driver exposes a max
	 * > 1x, the feature works regardless of the extension string. */
	gl_config.max_anisotropy = 0;
	gl_config.anisotropic = GL_CheckExtension("GL_EXT_texture_filter_anisotropic");

	if (gl_config.anisotropic)
	{
		glGetFloatv(0x84FF, &gl_config.max_anisotropy);
	}
	else
	{
		glGetFloatv(0x84FF, &gl_config.max_anisotropy);
		if (gl_config.max_anisotropy > 1.0f)
		{
			gl_config.anisotropic = true;
		}
	}

	gl_config.npottextures = GL_CheckExtension("GL_ARB_texture_non_power_of_two") ||
	                         GL_CheckExtension("GL_IMG_texture_npot");

#ifdef DC_GLDC
	/* GLdc does not implement multitexture rendering (the second-texture
	 * submission in GL/submitVertices is disabled), so the lightmap would
	 * never modulate the world. Use the classic single-texture + lightmap
	 * blend pass (R_BlendLightmaps) instead, which renders lightmaps
	 * correctly on the PVR. */
	gl_config.multitexture = false;
#else
	gl_config.multitexture = gl_multitexture->value ? true : false;
#endif
	gl_config.env_combine = GL_CheckExtension("GL_ARB_texture_env_combine");

	/* Tile-Based Rendering optimizations (embedded / mobile GPUs like the PVR).
	 * 1.- Lightmap copies: keep multiple copies of the same lightmap in VRAM,
	 *     rotating between frames, so textures used recently are never modified
	 *     (slow on TBR devices). Requires multitexture.
	 * 2.- Clear color/stencil at the start of every frame, helping TBR GPUs.
	 */
	gl_config.tilerendering = false;
	if (gl_config.multitexture && gl_tilerendering->value)
	{
		gl_config.tilerendering = true;
	}

	Com_Printf(" - Point parameters: %s\n", gl_config.pointparameters ? "Enabled" : "Disabled");
	Com_Printf(" - Paletted texture: %s\n", gl_config.palettedtexture ? "Enabled" : "Disabled");
	if (gl_config.anisotropic)
	{
		Com_Printf(" - Anisotropic: Enabled (max %0.0fx)\n",
			gl_config.max_anisotropy);
	}
	else
	{
		Com_Printf(" - Anisotropic: Disabled\n");
	}
	Com_Printf(" - NPOT textures: %s\n", gl_config.npottextures ? "Enabled" : "Disabled");
	Com_Printf(" - Multitexturing: %s\n", gl_config.multitexture ? "Enabled" : "Disabled");
	Com_Printf(" - Tile rendering: %s\n", gl_config.tilerendering ? "Enabled" : "Disabled");


	GLint stencil_bits = 0;
	glGetIntegerv(GL_STENCIL_BITS, &stencil_bits);
	gl_state.stencil = (stencil_bits >= 8);
	Com_Printf(" - Stencil buffer: %s\n", gl_state.stencil ? "Enabled" : "Disabled");

}

qboolean
R_Init(void)
{
	int j;
	extern float r_turbsin[256];

	/* Metrics_Init already runs once in Qcommon_Init; re-running it here
	 * (and on vid_restart) wiped session metrics and re-registered all
	 * metrics/console commands, printing Cmd_AddCommand duplicate warnings. */
	Swap_Init();
	Mem_Zero(&gl_state, sizeof(gl_state));
	Mem_Zero(&gl_config, sizeof(gl_config));
	gl_state.prev_mode = 4;
	
	R_DrawResetCinematicTrackers();

	R_InitWarpTables();
	for (j = 0; j < 256; j++)
	{
		r_turbsin[j] *= 4.0f;
	}

	Com_Printf("Refresh: " REF_VERSION "\n");
	Com_Printf("Client: " YQ2VERSION "\n\n");

#ifdef DEBUG
	Com_Printf("ref_gl::%s - DEBUG mode enabled\n", __func__);
#endif

	Palette_Init();

	R_RegisterGL();

	/* set our "safe" mode */
	gl_state.prev_mode = 4;
	gl_state.stereo_mode = gl_stereo->value;

	/* create the window and set up the context */
	if (!R_SetMode())
	{
		Com_Printf("ref_gl::%s - could not R_SetMode()\n", __func__);
		return false;
	}

	VID_MenuInit();

	// --------

	/* get our various GL strings */
	gl_config.vendor_string = (const char *)glGetString(GL_VENDOR);
	gl_config.renderer_string = (const char *)glGetString(GL_RENDERER);
	gl_config.version_string = (const char *)glGetString(GL_VERSION);
	gl_config.extensions_string = (const char *)glGetString(GL_EXTENSIONS);
	gl_config.num_extensions = Word_Count(gl_config.extensions_string);

	Com_Printf("\nOpenGL features:\n");
	R_Strings(false);

	sscanf(gl_config.version_string, "%d.%d", &gl_config.major_version, &gl_config.minor_version);

	/* Dreamcast/GLdc reports 1.2, but we've patched it to work.
	   Relaxing this check to allow initialization. */
	if (gl_config.major_version == 1)
	{
		if (gl_config.minor_version < 4)
		{
			Com_Printf("GLdc/GL1.2 detected: ignoring version requirement.\n");
		}
	}

	Arch_InitConfig();

	R_SetDefaultState();	
	Scrap_Init();
	R_InitImages();         /* Unified manager */
	R_InitRendererImages(); /* GL implementation */
	Mod_Init();
	R_InitParticleTexture();
	R_InitDlightTexture();
	R_InitBlobShadow();
	Draw_InitLocal();
	R_InitGLBuffer();

	/* Filter-state hardening: cooked loaders used to bake LINEAR at
	 * upload (fixed at the loaders too), and any upload path that misses
	 * the nolerp rule would otherwise stay wrong until a cvar toggle:
	 * R_TextureMode only runs on modified. Flag a re-apply for the first
	 * frame so a vid_restart can never leave stale baked filters behind
	 * (smooth conchars/crosshair until 0->1 toggle). */
	if (r_texturemode)
		r_texturemode->modified = true;
	if (r_2D_unfiltered)
		r_2D_unfiltered->modified = true;
	if (r_lerp_list)
		r_lerp_list->modified = true;
	if (r_videos_unfiltered)
		r_videos_unfiltered->modified = true;
	if (gl_nolerp_list)
		gl_nolerp_list->modified = true;

	return true;
}

void
R_Shutdown(void)
{
	/* Do not remove commands during renderer restart.
	   Cmd_RemoveCommand frees memory nodes in the command list,
	   which can cause corruption. Cmd_AddCommand handles duplicates
	   safely by ignoring them, so removal is unnecessary. */
	/* Cmd_RemoveCommand("modellist"); */
	/* Cmd_RemoveCommand("screenshot"); */
	/* Cmd_RemoveCommand("imagelist"); */
	/* Cmd_RemoveCommand("gl_strings"); */

	LM_FreeLightmapBuffers();

	/* Do not free models during vid_restart. mod_known[] is in
	   globals_island (persistent) and the hunk holds valid BSP data.
	   CL_PrepRefresh finds cached models by name without reloading. */
	/* Mod_FreeAll(); */

	R_ShutdownAtlas();
	R_ShutdownRendererImages(); /* GL implementation */
	R_ShutdownImages();         /* Unified manager */

	/* report peak gl_buf usage */
	//R_ReportGLBufferUsage();
	R_FreeGLBuffer();

	/* shutdown OS specific OpenGL stuff like contexts, etc.  */
	GFX_Shutdown();
}

/*
 * Mod_BeginRegistrationImplementation
 *
 * Renderer hook called from R_BeginRegistration (r_model.c) before the world
 * model reload. On Dreamcast (GLdc) release the previous map's unused
 * textures first (same ordering as the PVR renderer), then defragment VRAM
 * so a new registration sequence starts with a contiguous texture pool.
 * No-op on PC and on the native PVR build (pvr_main.c provides its own).
 */
void
Mod_BeginRegistrationImplementation(const char *model)
{
#ifdef PLATFORM_DC
	/* registration_sequence was just bumped; images from the old map no
	 * longer match. Free their GL textures now instead of holding old+new
	 * resident until R_EndRegistration (peak VRAM spike/OOM that could
	 * fail late CS_MODELS uploads such as the ctank skins). */
	R_RendererFreeUnusedImages();
	glDefragmentTextureMemory_KOS();
#else
	(void)model;
#endif
}

extern void R_CaptureFrame(void);
extern void R_DrawRetroFrame(void);

void R_BeginFrame(float camera_separation)
{
	GFX_BeginFrame();
	gl_state.camera_separation = camera_separation;

	// Clear the entire window (including black bars)
	glViewport(0, 0, viddef.width, viddef.height);
	glDisable(GL_SCISSOR_TEST); // Ensure we clear EVERYTHING
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);

	// force a vid_restart if gl_stereo has been modified.
	if ( gl_state.stereo_mode != gl_stereo->value )
	{
		// If we've gone from one mode to another with the same special buffer requirements there's no need to restart.
		if ( GL_GetSpecialBufferModeForStereoMode( gl_state.stereo_mode ) == GL_GetSpecialBufferModeForStereoMode( gl_stereo->value ) )
		{
			gl_state.stereo_mode = gl_stereo->value;
		}
		else
		{
			Com_Printf("stereo supermode changed, restarting video!\n");
			Cbuf_ExecuteText(EXEC_APPEND, "vid_restart\n");
		}
	}

	if (vid_gamma->modified)
	{
		vid_gamma->modified = false;
		Palette_UpdateGamma(vid_gamma->value, 1.0f);
	}

	// Clamp overbrightbits
	if (r_overbrightbits->modified)
	{
		int obb_val = (int)r_overbrightbits->value;

		obb_val = Q_clamp(obb_val, 0, 4);
		if (obb_val == 3)	// allowed values: 0,1,2,4
		{
			obb_val = 2;
		}

		Cvar_SetValue("r_overbrightbits", obb_val);
		r_overbrightbits->modified = false;
	}

	/* go into 2D mode */
	R_SetGL2D();

	if ((r_particle_square && r_particle_square->modified) ||
	    (r_particle_centered && r_particle_centered->modified) ||
	    (r_particle_look && r_particle_look->modified))
	{
		if (r_particle_square && r_particle_square->modified &&
		    (int)r_particle_method->value == 0 && gl_config.pointparameters)
		{
			if (r_particle_square->value)
			{
				glDisable(GL_POINT_SMOOTH);
			}
			else
			{
				glEnable(GL_POINT_SMOOTH);
			}
		}

		// particles aren't drawn as GL_POINTS, but as textured triangles
		// => rebuild particle texture for square/centered/soft look
		R_InitParticleTexture();

		if (r_particle_square)
			r_particle_square->modified = false;
		if (r_particle_centered)
			r_particle_centered->modified = false;
		if (r_particle_look)
			r_particle_look->modified = false;
	}

	/* draw buffer stuff */
	if (gl_drawbuffer->modified)
	{
		gl_drawbuffer->modified = false;

		if ((gl_state.camera_separation == 0) || gl_state.stereo_mode != STEREO_MODE_OPENGL)
		{
			if (Q_stricmp(gl_drawbuffer->string, "GL_FRONT") == 0)
			{
				glDrawBuffer(GL_FRONT);
			}
			else
			{
				glDrawBuffer(GL_BACK);
			}
		}
	}

	/* texturemode stuff */
	if (r_texturemode->modified || (gl_config.anisotropic && gl_anisotropic->modified)
	    || gl_nolerp_list->modified || r_lerp_list->modified
		|| r_2D_unfiltered->modified || r_videos_unfiltered->modified)
	{
		R_TextureMode(r_texturemode->string);
		r_texturemode->modified = false;
		gl_anisotropic->modified = false;
		gl_nolerp_list->modified = false;
		r_lerp_list->modified = false;
		r_2D_unfiltered->modified = false;
		r_videos_unfiltered->modified = false;
	}

	if (gl_texturealphamode->modified)
	{
		R_TextureAlphaMode(gl_texturealphamode->string);
		gl_texturealphamode->modified = false;
	}

	if (gl_texturesolidmode->modified)
	{
		R_TextureSolidMode(gl_texturesolidmode->string);
		gl_texturesolidmode->modified = false;
	}

	if (r_vsync->modified)
	{
		Display_SetVSync(r_vsync->value != 0);
		r_vsync->modified = false;
	}

	/* clear screen if desired */
	R_Clear();
	// Sys_DebugPrintf("  Exiting R_BeginFrame\n");
}

void
R_SetPalette(const unsigned char *palette)
{
	int step = (palette && palette[3] == 255 && palette[7] == 255 && palette[11] == 255) ? 4 : 3;
	Palette_SetCurrent(palette, step);
	R_SetTexturePalette(pal_current_rgba);
}

/* R_DrawBeam */
void
R_DrawBeam(const entity_t *e)
{
	int i, clr[4];

	vec3_t perpvec;
	vec3_t direction, normalized_direction;
	vec3_t start_points[NUM_BEAM_SEGS], end_points[NUM_BEAM_SEGS];
	vec3_t oldorigin, origin;

	GLfloat vtx[3*NUM_BEAM_SEGS*4];
	unsigned int index_vtx = 0;
	unsigned int pointb;

	oldorigin[0] = e->oldorigin[0];
	oldorigin[1] = e->oldorigin[1];
	oldorigin[2] = e->oldorigin[2];

	origin[0] = e->origin[0];
	origin[1] = e->origin[1];
	origin[2] = e->origin[2];

	normalized_direction[0] = direction[0] = oldorigin[0] - origin[0];
	normalized_direction[1] = direction[1] = oldorigin[1] - origin[1];
	normalized_direction[2] = direction[2] = oldorigin[2] - origin[2];

	if (VectorNormalize(normalized_direction) == 0)
	{
		return;
	}

	if (r_laser_2d->value)
	{
		vec3_t right, to_camera;

		VectorSubtract(r_origin, origin, to_camera);
		CrossProduct(to_camera, normalized_direction, right);
		if (VectorNormalize(right) < 0.01f)
		{
			PerpendicularVector(right, normalized_direction);
		}
		VectorScale(right, e->frame / 2, right);

		R_EnableMultitexture(false);
		glDisable(GL_TEXTURE_2D);
		glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		glDepthMask(GL_FALSE);

		clr[0] = (LittleLong(pal_base[e->skinnum & 0xFF])) & 0xFF;
		clr[1] = (LittleLong(pal_base[e->skinnum & 0xFF]) >> 8) & 0xFF;
		clr[2] = (LittleLong(pal_base[e->skinnum & 0xFF]) >> 16) & 0xFF;
		clr[3] = e->alpha * 255;

		glColor4ub(pal_gammatable[clr[0]], pal_gammatable[clr[1]],
			pal_gammatable[clr[2]], clr[3]);

		{
			GLfloat quad[] = {
				origin[0] - right[0], origin[1] - right[1], origin[2] - right[2],
				origin[0] + right[0], origin[1] + right[1], origin[2] + right[2],
				oldorigin[0] - right[0], oldorigin[1] - right[1], oldorigin[2] - right[2],
				oldorigin[0] + right[0], oldorigin[1] + right[1], oldorigin[2] + right[2]
			};

			glEnableClientState(GL_VERTEX_ARRAY);
			glVertexPointer(3, GL_FLOAT, 0, quad);
			glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
			glDisableClientState(GL_VERTEX_ARRAY);
		}

		glEnable(GL_TEXTURE_2D);
		glDisable(GL_BLEND);
		glDepthMask(GL_TRUE);
		return;
	}

	PerpendicularVector(perpvec, normalized_direction);
	VectorScale(perpvec, e->frame / 2, perpvec);

	for (i = 0; i < 6; i++)
	{
		RotatePointAroundVector(start_points[i], normalized_direction, perpvec,
				(360.0f / NUM_BEAM_SEGS) * (float)i);
		VectorAdd(start_points[i], origin, start_points[i]);
		VectorAdd(start_points[i], direction, end_points[i]);
	}

	R_EnableMultitexture(false);
	glDisable(GL_TEXTURE_2D);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDepthMask(GL_FALSE);

	clr[0] = (LittleLong(pal_base[e->skinnum & 0xFF])) & 0xFF;
	clr[1] = (LittleLong(pal_base[e->skinnum & 0xFF]) >> 8) & 0xFF;
	clr[2] = (LittleLong(pal_base[e->skinnum & 0xFF]) >> 16) & 0xFF;
	clr[3] = e->alpha * 255;

	glColor4ub(pal_gammatable[clr[0]], pal_gammatable[clr[1]],
		pal_gammatable[clr[2]], clr[3]);

	for ( i = 0; i < NUM_BEAM_SEGS; i++ )
	{
		vtx[index_vtx++] = start_points [ i ][ 0 ];
		vtx[index_vtx++] = start_points [ i ][ 1 ];
		vtx[index_vtx++] = start_points [ i ][ 2 ];

		vtx[index_vtx++] = end_points [ i ][ 0 ];
		vtx[index_vtx++] = end_points [ i ][ 1 ];
		vtx[index_vtx++] = end_points [ i ][ 2 ];

		pointb = ( i + 1 ) % NUM_BEAM_SEGS;
		vtx[index_vtx++] = start_points [ pointb ][ 0 ];
		vtx[index_vtx++] = start_points [ pointb ][ 1 ];
		vtx[index_vtx++] = start_points [ pointb ][ 2 ];

		vtx[index_vtx++] = end_points [ pointb ][ 0 ];
		vtx[index_vtx++] = end_points [ pointb ][ 1 ];
		vtx[index_vtx++] = end_points [ pointb ][ 2 ];
	}

	glEnableClientState( GL_VERTEX_ARRAY );

	glVertexPointer( 3, GL_FLOAT, 0, vtx );
	glDrawArrays( GL_TRIANGLE_STRIP, 0, NUM_BEAM_SEGS*4 );

	glDisableClientState( GL_VERTEX_ARRAY );

	glEnable(GL_TEXTURE_2D);
	glDisable(GL_BLEND);
	glDepthMask(GL_TRUE);
}

int R_PrepareForWindow(void)
{
	return 0;
}

/* Frames to present unblocked after (re-)init before arming the
 * configured swap interval. Set by R_InitContext, consumed by R_EndFrame. */
static int r_vsync_arm_frames = 0;

int R_InitContext(void* win)
{
	int ok;
	(void)win;
	ok = GFX_Init() ? 1 : 0;

	if (ok)
	{
		/* Arm vsync deferred: the new window presents its first frames
		 * unblocked, then R_EndFrame enables the configured interval.
		 * Arming GLX swap-interval on a just-recreated window wedges
		 * NVIDIA's vblank wait (drmSyncobjTimelineWait+ETIME, ~5s/frame,
		 * black screen) while the server/compositor still retires the
		 * old window; Mesa tolerates it. See R_EndFrame. */
		Display_SetVSync(false);
		r_vsync_arm_frames = 2;
	}

	return ok;
}

void R_GetDrawableSize(int *width, int *height)
{
	GFX_GetDrawableSize(width, height);
}

void R_ShutdownContext(void)
{
	GFX_Shutdown();
}

qboolean R_IsVSyncActive(void)
{
	return (r_vsync && r_vsync->value) ? true : false;
}

void R_EndFrame(void)
{
	R_ApplyGLBuffer();
	GFX_EndFrame();

	/* Deferred vsync arming (see R_InitContext): enable the configured
	 * interval only after the new window has presented clean frames. */
	if (r_vsync_arm_frames > 0)
	{
		if (--r_vsync_arm_frames == 0 && r_vsync && r_vsync->value)
		{
			Display_SetVSync(true);
		}
	}
}

int R_GetFrameworkVersion(void)
{
	return 1;
}

extern void R_BeginRegistration(const char *model);
extern struct model_s * R_RegisterModel(const char *name);
extern struct image_s * R_RegisterSkin(const char *name);

extern void R_SetSky(const char *name, float rotate, vec3_t axis);
extern void R_RenderFrame(refdef_t *fd);

extern void R_SetPalette(const unsigned char *palette);

/*
=====================
R_EndWorldRenderpass
=====================
*/
qboolean
R_EndWorldRenderpass( void )
{
	/* MAKRONCAST: Restore 2D ortho mode after the 3D world pass.
	 * R_SetupGL() leaves the GL state with a perspective frustum
	 * and a 3D viewport active. Without this reset, HUD elements
	 * drawn afterwards (SCR_DrawStats, SCR_DrawLayout, SCR_DrawConsole)
	 * get projected into world space and appear at map origin (0,0,0).
	 */
	R_ApplyGLBuffer();
	R_SetGL2D();
	return true;
}


#ifdef DEBUG
void
glCheckError_(const char *file, const char *function, int line)
{
	GLenum errorCode;
	const char * msg;

#define MY_ERROR_CASE(X) case X : msg = #X; break;

	while ((errorCode = glGetError()) != GL_NO_ERROR)
	{
		switch(errorCode)
		{
			MY_ERROR_CASE(GL_INVALID_ENUM);
			MY_ERROR_CASE(GL_INVALID_VALUE);
			MY_ERROR_CASE(GL_INVALID_OPERATION);
			MY_ERROR_CASE(GL_STACK_OVERFLOW);
			MY_ERROR_CASE(GL_STACK_UNDERFLOW);
			MY_ERROR_CASE(GL_OUT_OF_MEMORY);
			default: msg = "UNKNOWN";
		}
		Com_Printf("glError: %s in %s (%s, %d)\n", msg, function, file, line);
	}

#undef MY_ERROR_CASE

}
#endif

void R_FreeAllImages(void)
{
	/* GLDC/GL1 handles this via ShutdownImages or internal management */
}

void R_ClearMapBuffers(void)
{
	/* GL1 doesn't use the same software-specific buffers */
}

/*
 * Implementation Bridges
 */
__attribute__((unused)) static void Mod_MarkSurfaceLightsImplementation(dlight_t *light, int bit, mnode_t *node, int lightframecount)
{
	R_MarkSurfaceLights(light, bit, node, lightframecount);
}


