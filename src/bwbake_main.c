/* Bulwark Editor - Standalone CLI lightmapper and FTEW compiler (bwbake).
 * ISC licence. */
#include "bw_bake.h"
#include "../thirdparty/bulwark-engine/src/common/cmd.h"
#include "../thirdparty/bulwark-engine/src/common/cvar.h"
#include "../thirdparty/bulwark-engine/src/common/fs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void usage(void)
{
	printf("usage: bwbake [-basedir dir] [-game dir]... <input.bmap|input.scene> [options]\n"
	       "  -o <out.ftew>        output FTEW file (default: sibling .ftew)\n"
	       "  --subdivide <units>  max edge size for vertex-lit subdivision (default: 64, 0=off)\n"
	       "  --atlas <out.png>    also bake 2D lightmap atlas PNG and .lgrid sidecar\n"
	       "  --embed-ents         include resolved scene entities in FTEW ENTS lump\n"
	       "  --json               print bake report as JSON\n");
}

static char *read_os_text(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (n < 0) {
		fclose(f);
		return NULL;
	}
	char *buf = Mem_Alloc((size_t)n + 1);
	if (n > 0 && fread(buf, 1, (size_t)n, f) != (size_t)n) {
		Mem_Free(buf);
		fclose(f);
		return NULL;
	}
	fclose(f);
	buf[n] = 0;
	return buf;
}

static void replace_ext(const char *in, const char *new_ext, char *out, size_t outsize)
{
	Str_Copy(out, in, outsize);
	char *dot = strrchr(out, '.');
	char *slash = strrchr(out, '/');
	if (dot && (!slash || dot > slash))
		*dot = 0;
	Str_Cat(out, new_ext, outsize);
}

int main(int argc, char **argv)
{
	const char *basedir = ".";
	const char *games[16];
	int numgames = 0;
	const char *input = NULL;
	const char *output = NULL;
	bool print_json = false;
	bwbake_opts_t opts;
	BWBake_DefaultOpts(&opts);

	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
			usage();
			return 0;
		} else if (!strcmp(argv[i], "-basedir") && i + 1 < argc) {
			basedir = argv[++i];
		} else if (!strcmp(argv[i], "-game") && i + 1 < argc && numgames < 16) {
			games[numgames++] = argv[++i];
		} else if (!strcmp(argv[i], "-o") && i + 1 < argc) {
			output = argv[++i];
		} else if (!strcmp(argv[i], "--subdivide") && i + 1 < argc) {
			opts.subdivide_size = (float)atof(argv[++i]);
		} else if (!strcmp(argv[i], "--atlas") && i + 1 < argc) {
			opts.write_lightmap_atlas = true;
			Str_Copy(opts.out_atlas_png, argv[++i], sizeof(opts.out_atlas_png));
			replace_ext(opts.out_atlas_png, ".lgrid", opts.out_lgrid_json, sizeof(opts.out_lgrid_json));
		} else if (!strcmp(argv[i], "--embed-ents")) {
			opts.embed_scene_ents = true;
		} else if (!strcmp(argv[i], "--json")) {
			print_json = true;
		} else if (argv[i][0] == '-') {
			fprintf(stderr, "bwbake: unknown option %s\n", argv[i]);
			return 1;
		} else if (!input) {
			input = argv[i];
		} else {
			fprintf(stderr, "bwbake: unexpected argument %s\n", argv[i]);
			return 1;
		}
	}

	if (!input) {
		usage();
		return 1;
	}

	Cvar_Init();
	Cmd_Init();
	FS_Init(basedir);
	for (int g = 0; g < numgames; g++)
		FS_AddGameDir(games[g]);

	char bmap_path[512], scene_path[512], rt_path[512], out_path[512];
	const char *ext = strrchr(input, '.');
	if (ext && !Str_ICmp(ext, ".scene")) {
		Str_Copy(scene_path, input, sizeof(scene_path));
		replace_ext(input, ".bmap", bmap_path, sizeof(bmap_path));
	} else {
		Str_Copy(bmap_path, input, sizeof(bmap_path));
		replace_ext(input, ".scene", scene_path, sizeof(scene_path));
	}
	replace_ext(bmap_path, ".rtlights", rt_path, sizeof(rt_path));
	if (output)
		Str_Copy(out_path, output, sizeof(out_path));
	else
		replace_ext(bmap_path, ".ftew", out_path, sizeof(out_path));

	char err[256] = {0};
	bmap_t *bm = BMap_Load(bmap_path, err, sizeof(err));
	if (!bm) {
		if (print_json) {
			printf("{\"ok\":false,\"error\":\"cannot load %s: %s\"}\n", bmap_path, err);
		} else {
			fprintf(stderr, "bwbake: cannot load %s: %s\n", bmap_path, err);
		}
		return 1;
	}

	scenefile_t *sf = NULL;
	char *scene_text = read_os_text(scene_path);
	if (scene_text) {
		sf = Scene_Parse(scene_text, scene_path);
		Mem_Free(scene_text);
	}
	char *rt_text = read_os_text(rt_path);

	uint8_t *buf = NULL;
	size_t len = 0;
	bwbake_report_t rep;
	bool ok = BWBake_CompileWorld(bm, sf, rt_text, &opts, &buf, &len, &rep);

	if (ok) {
		FS_CreatePath(out_path);
		FILE *f = fopen(out_path, "wb");
		if (!f || fwrite(buf, 1, len, f) != len) {
			ok = false;
			snprintf(rep.error, sizeof(rep.error), "cannot write %s", out_path);
		}
		if (f)
			fclose(f);
	}

	if (print_json) {
		printf("{\"ok\":%s,\"output\":\"%s\",\"bytes\":%zu,\"materials\":%d,\"meshes\":%d,"
		       "\"instances\":%d,\"colliders\":%d,\"triangles\":%d,\"lights\":%d,"
		       "\"atlas_tiles\":%d,\"lgrid_cells\":%d,\"elapsed_ms\":%.2f",
		       ok ? "true" : "false", out_path, len, rep.num_materials, rep.num_meshes,
		       rep.num_instances, rep.num_colliders, rep.num_triangles, rep.num_lights,
		       rep.atlas_tiles, rep.lgrid_cells, rep.elapsed_ms);
		if (!ok)
			printf(",\"error\":\"%s\"", rep.error);
		printf("}\n");
	} else if (ok) {
		printf("bwbake: wrote %s (%zu bytes, %d tris, %d colliders, %d lights, %.1f ms)\n",
		       out_path, len, rep.num_triangles, rep.num_colliders, rep.num_lights, rep.elapsed_ms);
	} else {
		fprintf(stderr, "bwbake: failed: %s\n", rep.error);
	}

	Mem_Free(buf);
	Mem_Free(rt_text);
	if (sf) Scene_Free(sf);
	BMap_Free(bm);
	return ok ? 0 : 1;
}
