/* Bulwark Editor - Headless CPU lightmap + light-grid baker & FTEW v1 compiler.
 * Compiles .bmap + .scene + .rtlights into a validated maps/<name>.ftew file
 * (plus optional 2D lightmap atlas PNG and 3D ambient light-grid JSON).
 * ISC licence. */
#ifndef BW_BAKE_H
#define BW_BAKE_H

#include "bw_bmap.h"
#include "../thirdparty/bulwark-engine/src/scene/scene.h"

typedef struct {
	float subdivide_size;       /* max edge length before face subdivision (default 64, 0 = off) */
	bool embed_scene_ents;      /* include scene entities in FTEW ENTS lump (default false; worldspawn only) */
	bool write_lightmap_atlas;  /* also emit 2D lightmap atlas PNG + 3D light grid */
	int atlas_tile_size;        /* luxels per face tile (default 8) */
	int atlas_dim;              /* atlas width/height (default 256) */
	float grid_step;            /* 3D light-grid spacing in Quake units (default 64) */
	char out_atlas_png[512];    /* optional output OS path for <name>_lm.png */
	char out_lgrid_json[512];   /* optional output OS path for <name>.lgrid */
} bwbake_opts_t;

typedef struct {
	bool ok;
	char error[256];
	int num_materials;
	int num_meshes;
	int num_instances;
	int num_colliders;
	int num_triangles;
	int num_lights;
	int atlas_tiles;
	int lgrid_cells;
	double elapsed_ms;
} bwbake_report_t;

void BWBake_DefaultOpts(bwbake_opts_t *opts);

bool BWBake_CompileWorld(const bmap_t *bm, const scenefile_t *scene, const char *rtlights_text,
                         const bwbake_opts_t *opts, uint8_t **out_ftew, size_t *out_len,
                         bwbake_report_t *report);

/* High-level helper callable from GDExtension / C++ module / RPC */
char *BWBake_RunJson(const char *bmap_json, const char *scene_json, const char *rtlights_text,
                     const char *out_ftew_path, const char *opts_json);

#endif
