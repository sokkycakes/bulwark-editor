/*
 * editor_main.c - Standalone Bulwark Editor SDK launcher and CLI
 *
 * Modes:
 *   bulwark-editor [-basedir <dir>] [-game <mod>] [open_file] [flags]
 *   bulwark-editor --list-games [-basedir <dir>]
 *   bulwark-editor --check <file.{bmap,scene,prefab,ftew}>
 *   bulwark-editor --bake <file.{bmap,scene}> [-o <out.ftew>] [-basedir <dir>] [-game <mod>]
 *   bulwark-editor --bmap-op <file.bmap> <op_json> [-o <out.bmap>]
 *   bulwark-editor --rpc <port> <method> [params_json]
 *
 * Never launches Godot's Project Manager and never stores .tscn or
 * project.godot files inside game workspaces: all Godot runtime staging
 * lives privately under ~/.cache/bulwark-editor/runtime/ (or $BULWARK_EDITOR_HOME).
 */

#define _POSIX_C_SOURCE 200809L

#include "bw_animgraph.h"
#include "bw_bmap.h"
#include "bw_bake.h"
#include "bw_particle.h"
#include "bw_rpc.h"
#include "bw_vfs_model.h"

#include "../thirdparty/bulwark-engine/src/common/common.h"
#include "../thirdparty/bulwark-engine/src/common/fs.h"
#include "../thirdparty/bulwark-engine/src/common/ftew.h"
#include "../thirdparty/bulwark-engine/src/common/json.h"
#include "../thirdparty/bulwark-engine/src/scene/scene.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#ifdef _WIN32
#include <process.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static void swap_ext(const char *path, const char *new_ext, char *out, size_t outsize);

static void norm_slashes(char *s)
{
	if (!s) {
		return;
	}
	for (; *s; s++) {
		if (*s == '\\') {
			*s = '/';
		}
	}
}

static bool is_abs_path(const char *p)
{
	if (!p || !*p) {
		return false;
	}
	return p[0] == '/' || p[0] == '\\' ||
	       (isalpha((unsigned char)p[0]) && p[1] == ':');
}

static void print_usage(const char *argv0)
{
	printf("Bulwark Editor SDK (Stage 2)\n"
	       "Usage:\n"
	       "  %s [-basedir <dir>] [-game <mod>] [open_file] [options]\n"
	       "  %s --list-games [-basedir <dir>]\n"
	       "  %s --check <file.{bmap,scene,prefab,ftew,iqm,mdl,animgraph,cfg,pcf}>\n"
	       "  %s --bake <file.{bmap,scene}> [-o <out.ftew>] [-basedir <dir>] [-game <mod>]\n"
	       "  %s --bmap-op <file.bmap> <op_json> [-o <out.bmap>]\n"
	       "  %s --animgraph-op <file.animgraph> <op_json> [-model <model>] [-o <out.animgraph>]\n"
	       "  %s --particle-op <file.cfg> <op_json> [-o <out.cfg>]\n"
	       "  %s --rpc <port> <method> [params_json]\n"
	       "\nOptions:\n"
	       "  --rpc-port <port>         Local JSON-RPC 2.0 server port (default %d, 0 disables)\n"
	       "  --headless                Run editor UI headlessly\n"
	       "  --quit-after <frames>     Exit cleanly after N editor frames\n"
	       "  --rendering-driver <drv>  Forward rendering driver to Godot core (e.g. opengl3)\n"
	       "  --godot-bin <path>        Override Godot editor binary path\n"
	       "  --ui-dir <path>           Override ui/ directory path\n"
	       "  -h, --help                Show this help text\n",
	       argv0, argv0, argv0, argv0, argv0, argv0, argv0, argv0, BW_EDITOR_DEFAULT_RPC_PORT);
}

static bool ends_with_ci(const char *s, const char *suffix)
{
	if (!s || !suffix) {
		return false;
	}
	size_t sl = strlen(s);
	size_t nl = strlen(suffix);
	if (nl > sl) {
		return false;
	}
	return Str_ICmp(s + sl - nl, suffix) == 0;
}

static bool file_exists(const char *path)
{
	struct stat st;
	return path && *path && stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool file_executable(const char *path)
{
#ifdef _WIN32
	return file_exists(path);
#else
	return path && *path && access(path, X_OK) == 0 && file_exists(path);
#endif
}

static bool dir_exists(const char *path)
{
	struct stat st;
	return path && *path && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool mkdir_p(const char *path)
{
	char tmp[PATH_MAX];
	if (!path || !*path || strlen(path) >= sizeof(tmp)) {
		return false;
	}
	Str_Copy(tmp, path, sizeof(tmp));
	norm_slashes(tmp);
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			if (p == tmp + 2 && tmp[1] == ':') {
				continue;
			}
			*p = '\0';
			if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
				return false;
			}
			*p = '/';
		}
	}
	if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
		return false;
	}
	return true;
}

static bool read_raw_file(const char *path, uint8_t **out_buf, size_t *out_len)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		return false;
	}
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return false;
	}
	long sz = ftell(f);
	if (sz < 0) {
		fclose(f);
		return false;
	}
	rewind(f);
	uint8_t *buf = (uint8_t *)malloc((size_t)sz + 1);
	if (!buf) {
		fclose(f);
		return false;
	}
	size_t rd = sz > 0 ? fread(buf, 1, (size_t)sz, f) : 0;
	fclose(f);
	if (rd != (size_t)sz) {
		free(buf);
		return false;
	}
	buf[sz] = '\0';
	*out_buf = buf;
	*out_len = (size_t)sz;
	return true;
}

static bool write_raw_file(const char *path, const void *data, size_t len)
{
	char parent[PATH_MAX];
	Str_Copy(parent, path, sizeof(parent));
	norm_slashes(parent);
	char *slash = strrchr(parent, '/');
	if (slash && slash > parent) {
		*slash = '\0';
		mkdir_p(parent);
	}
	FILE *f = fopen(path, "wb");
	if (!f) {
		return false;
	}
	size_t wr = len > 0 ? fwrite(data, 1, len, f) : 0;
	fclose(f);
	return wr == len;
}

static bool copy_file_bin(const char *src, const char *dst)
{
	uint8_t *buf = NULL;
	size_t len = 0;
	if (!read_raw_file(src, &buf, &len)) {
		return false;
	}
	bool ok = write_raw_file(dst, buf, len);
	free(buf);
	return ok;
}

static bool copy_dir_recursive(const char *src_dir, const char *dst_dir)
{
	DIR *d = opendir(src_dir);
	if (!d) {
		return false;
	}
	if (!mkdir_p(dst_dir)) {
		closedir(d);
		return false;
	}
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
			continue;
		}
		char s_path[PATH_MAX];
		char d_path[PATH_MAX];
		snprintf(s_path, sizeof(s_path), "%s/%s", src_dir, de->d_name);
		snprintf(d_path, sizeof(d_path), "%s/%s", dst_dir, de->d_name);
		struct stat st;
		if (stat(s_path, &st) != 0) {
			continue;
		}
		if (S_ISDIR(st.st_mode)) {
			if (!copy_dir_recursive(s_path, d_path)) {
				closedir(d);
				return false;
			}
		} else if (S_ISREG(st.st_mode)) {
			if (!copy_file_bin(s_path, d_path)) {
				closedir(d);
				return false;
			}
		}
	}
	closedir(d);
	return true;
}

static void resolve_abs_path(const char *in, char *out, size_t outsize)
{
	if (!in || !*in) {
		out[0] = '\0';
		return;
	}
	char *rp = realpath(in, NULL);
	if (rp) {
		Str_Copy(out, rp, outsize);
		norm_slashes(out);
		free(rp);
		return;
	}
	if (is_abs_path(in)) {
		Str_Copy(out, in, outsize);
		norm_slashes(out);
		return;
	}
	char cwd[PATH_MAX];
	if (getcwd(cwd, sizeof(cwd))) {
		norm_slashes(cwd);
		snprintf(out, outsize, "%s/%s", cwd, in);
	} else {
		Str_Copy(out, in, outsize);
	}
	norm_slashes(out);
}

static void get_exe_dir(char *out, size_t outsize)
{
	char self[PATH_MAX];
	ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
	if (n > 0) {
		self[n] = '\0';
		norm_slashes(self);
		char *slash = strrchr(self, '/');
		if (slash) {
			*slash = '\0';
			Str_Copy(out, self, outsize);
			return;
		}
	}
	if (!getcwd(out, outsize)) {
		Str_Copy(out, ".", outsize);
	}
	norm_slashes(out);
}

static bool find_in_path(const char *name, char *out, size_t outsize)
{
	const char *env_path = getenv("PATH");
	if (!env_path) {
		return false;
	}
	char *dup = Mem_Strdup(env_path);
	char *saveptr = NULL;
#ifdef _WIN32
	const char *sep = ";";
#else
	const char *sep = ":";
#endif
	for (char *tok = strtok_r(dup, sep, &saveptr); tok; tok = strtok_r(NULL, sep, &saveptr)) {
		char cand[PATH_MAX];
		snprintf(cand, sizeof(cand), "%s/%s", tok, name);
		norm_slashes(cand);
		if (file_executable(cand)) {
			Str_Copy(out, cand, outsize);
			Mem_Free(dup);
			return true;
		}
	}
	Mem_Free(dup);
	return false;
}

static int cmd_list_games(const char *basedir)
{
	char base_abs[PATH_MAX];
	if (basedir && *basedir) {
		resolve_abs_path(basedir, base_abs, sizeof(base_abs));
	} else {
		if (!getcwd(base_abs, sizeof(base_abs))) {
			Str_Copy(base_abs, ".", sizeof(base_abs));
		}
	}
	strbuf_t out = {0};
	BWM_ListGames(base_abs, &out);
	printf("%s\n", out.data ? out.data : "{\"games\":[]}");
	SB_Free(&out);
	return 0;
}

static int cmd_check(const char *path)
{
	if (ends_with_ci(path, ".bmap")) {
		char err[256] = {0};
		bmap_t *bm = BMap_Load(path, err, sizeof(err));
		if (!bm) {
			fprintf(stderr, "FAIL %s: %s\n", path, err);
			return 1;
		}
		int nonconvex = 0;
		for (int i = 0; i < bm->nummeshes; i++) {
			if (!BMap_MeshIsConvex(&bm->meshes[i])) {
				nonconvex++;
			}
		}
		printf("OK %s meshes=%d lights=%d nonconvex=%d\n",
		       path, bm->nummeshes, bm->numlights, nonconvex);
		BMap_Free(bm);
		return 0;
	}

	uint8_t *buf = NULL;
	size_t len = 0;
	if (!read_raw_file(path, &buf, &len)) {
		fprintf(stderr, "FAIL %s: cannot read file\n", path);
		return 1;
	}

	if (ends_with_ci(path, ".ftew")) {
		ftew_t w;
		char err[256] = {0};
		if (!FTEW_Parse(buf, len, &w, err, sizeof(err))) {
			fprintf(stderr, "FAIL %s: %s\n", path, err);
			free(buf);
			return 1;
		}
		printf("OK %s models=%u materials=%d meshes=%d instances=%d colliders=%d\n",
		       path, w.nummodels, w.nummaterials, w.nummeshes, w.numinstances, w.numcolliders);
		FTEW_Free(&w);
		free(buf);
		return 0;
	}

	if (ends_with_ci(path, ".scene") || ends_with_ci(path, ".prefab")) {
		scenefile_t *sf = Scene_Parse((const char *)buf, path);
		free(buf);
		if (!sf) {
			fprintf(stderr, "FAIL %s: invalid scene/prefab JSON\n", path);
			return 1;
		}
		json_t *objs = Scene_Objects(sf);
		int count = 0;
		json_t *it = NULL;
		if (objs && JSON_IsArray(objs)) {
			JSON_FOREACH(objs, it) { count++; }
		} else if (objs) {
			count = 1;
		}
		Scene_Free(sf);
		printf("OK %s objects=%d\n", path, count);
		return 0;
	}

	if (ends_with_ci(path, ".iqm") || ends_with_ci(path, ".vvm") || ends_with_ci(path, ".mdl")) {
		strbuf_t mjson = {0};
		bool mok = BWM_ReadModelJson(path, &mjson);
		char err[256] = {0};
		json_t *mj = mok ? JSON_Parse(mjson.data, err, sizeof(err)) : NULL;
		if (!mok || !mj || !JSON_GetBool(mj, "ok", false)) {
			fprintf(stderr, "FAIL %s: %s\n", path, mjson.data ? mjson.data : "model parse failed");
			JSON_Free(mj);
			SB_Free(&mjson);
			free(buf);
			return 1;
		}
		const json_t *jb = JSON_Get(mj, "bones");
		const json_t *ja = JSON_Get(mj, "anims");
		const json_t *jhb = JSON_Get(mj, "hitboxes");
		const json_t *jat = JSON_Get(mj, "attachments");
		printf("OK %s format=%s bones=%d anims=%d hitboxes=%d attachments=%d\n",
		       path, JSON_GetString(mj, "format", "?"),
		       jb ? jb->count : 0, ja ? ja->count : 0,
		       jhb ? jhb->count : 0, jat ? jat->count : 0);
		JSON_Free(mj);
		SB_Free(&mjson);
		free(buf);
		return 0;
	}

	if (ends_with_ci(path, ".animgraph")) {
		char cand_iqm[PATH_MAX], cand_mdl[PATH_MAX];
		swap_ext(path, ".iqm", cand_iqm, sizeof(cand_iqm));
		swap_ext(path, ".mdl", cand_mdl, sizeof(cand_mdl));
		const char *mpath = file_exists(cand_iqm) ? cand_iqm : (file_exists(cand_mdl) ? cand_mdl : NULL);
		strbuf_t ajson = {0};
		bool ok = BWAG_ParseToJson(mpath, (const char *)buf, &ajson);
		free(buf);
		char err[256] = {0};
		json_t *aj = ok ? JSON_Parse(ajson.data, err, sizeof(err)) : NULL;
		if (!ok || !aj || !JSON_GetBool(aj, "ok", false)) {
			fprintf(stderr, "FAIL %s: %s\n", path, ajson.data ? ajson.data : "invalid animgraph");
			JSON_Free(aj);
			SB_Free(&ajson);
			return 1;
		}
		const json_t *jn = JSON_Get(aj, "nodes");
		const json_t *jp = JSON_Get(aj, "params");
		const json_t *jt = JSON_Get(aj, "triggers");
		printf("OK %s output=%s nodes=%d params=%d triggers=%d\n",
		       path, JSON_GetString(aj, "output", "?"),
		       jn ? jn->count : 0, jp ? jp->count : 0, jt ? jt->count : 0);
		JSON_Free(aj);
		SB_Free(&ajson);
		return 0;
	}

	if (ends_with_ci(path, ".cfg")) {
		strbuf_t pjson = {0};
		BWPart_ParseCfgJson("", (const char *)buf, &pjson);
		free(buf);
		char err[256] = {0};
		json_t *pj = JSON_Parse(pjson.data, err, sizeof(err));
		const json_t *jeff = pj ? JSON_Get(pj, "effects") : NULL;
		if (!pj || !jeff || jeff->count <= 0) {
			fprintf(stderr, "FAIL %s: no r_part effects found\n", path);
			JSON_Free(pj);
			SB_Free(&pjson);
			return 1;
		}
		printf("OK %s effects=%d\n", path, jeff->count);
		JSON_Free(pj);
		SB_Free(&pjson);
		return 0;
	}

	if (ends_with_ci(path, ".pcf")) {
		free(buf);
		char *pjson = BWPart_InspectPcfJson(path);
		char err[256] = {0};
		json_t *pj = pjson ? JSON_Parse(pjson, err, sizeof(err)) : NULL;
		if (!pj || !JSON_GetBool(pj, "ok", false)) {
			fprintf(stderr, "FAIL %s: %s\n", path, pjson ? pjson : "invalid pcf");
			JSON_Free(pj);
			Mem_Free(pjson);
			return 1;
		}
		const json_t *js = JSON_Get(pj, "systems");
		printf("OK %s systems=%d elements=%.0f\n",
		       path, js ? js->count : 0, JSON_GetNumber(pj, "element_count", 0.0));
		JSON_Free(pj);
		Mem_Free(pjson);
		return 0;
	}

	free(buf);
	fprintf(stderr, "FAIL %s: unsupported extension (expected .bmap/.scene/.prefab/.ftew/.iqm/.mdl/.animgraph/.cfg/.pcf)\n", path);
	return 1;
}

static void swap_ext(const char *path, const char *new_ext, char *out, size_t outsize)
{
	Str_Copy(out, path, outsize);
	char *dot = strrchr(out, '.');
	char *slash = strrchr(out, '/');
	if (dot && (!slash || dot > slash)) {
		*dot = '\0';
	}
	Str_Cat(out, new_ext, outsize);
}

static int cmd_bake(const char *input_path, const char *out_path, const char *basedir, const char *gamedir)
{
	char bmap_path[PATH_MAX] = {0};
	char scene_path[PATH_MAX] = {0};
	char rtlights_path[PATH_MAX] = {0};
	char ftew_out[PATH_MAX] = {0};

	if (basedir && *basedir) {
		BWM_InitVFS(basedir, gamedir);
	}

	if (ends_with_ci(input_path, ".bmap")) {
		Str_Copy(bmap_path, input_path, sizeof(bmap_path));
		swap_ext(input_path, ".scene", scene_path, sizeof(scene_path));
	} else {
		Str_Copy(scene_path, input_path, sizeof(scene_path));
		swap_ext(input_path, ".bmap", bmap_path, sizeof(bmap_path));
	}
	swap_ext(input_path, ".rtlights", rtlights_path, sizeof(rtlights_path));
	if (out_path && *out_path) {
		Str_Copy(ftew_out, out_path, sizeof(ftew_out));
	} else {
		swap_ext(input_path, ".ftew", ftew_out, sizeof(ftew_out));
	}

	bmap_t *bm = NULL;
	if (file_exists(bmap_path)) {
		char err[256] = {0};
		bm = BMap_Load(bmap_path, err, sizeof(err));
		if (!bm) {
			fprintf(stderr, "bwbake: failed parsing %s: %s\n", bmap_path, err);
			return 1;
		}
	}

	scenefile_t *sf = NULL;
	if (file_exists(scene_path)) {
		uint8_t *sbuf = NULL;
		size_t slen = 0;
		if (read_raw_file(scene_path, &sbuf, &slen)) {
			scenefile_t *raw = Scene_Parse((const char *)sbuf, scene_path);
			free(sbuf);
			if (!raw) {
				fprintf(stderr, "bwbake: failed parsing %s\n", scene_path);
				BMap_Free(bm);
				return 1;
			}
			sf = Scene_Resolve(raw, NULL, NULL);
			Scene_Free(raw);
			if (!sf) {
				fprintf(stderr, "bwbake: failed resolving %s\n", scene_path);
				BMap_Free(bm);
				return 1;
			}
		}
	}

	uint8_t *rt_buf = NULL;
	size_t rt_len = 0;
	if (file_exists(rtlights_path)) {
		read_raw_file(rtlights_path, &rt_buf, &rt_len);
	}

	bwbake_opts_t opts;
	BWBake_DefaultOpts(&opts);
	opts.write_lightmap_atlas = true;
	swap_ext(ftew_out, "_lm.png", opts.out_atlas_png, sizeof(opts.out_atlas_png));
	swap_ext(ftew_out, ".lgrid", opts.out_lgrid_json, sizeof(opts.out_lgrid_json));

	uint8_t *ftew_buf = NULL;
	size_t ftew_len = 0;
	bwbake_report_t rep;
	bool ok = BWBake_CompileWorld(bm, sf, (const char *)rt_buf, &opts, &ftew_buf, &ftew_len, &rep);

	free(rt_buf);
	Scene_Free(sf);
	BMap_Free(bm);

	if (!ok) {
		fprintf(stderr, "bwbake FAILED: %s\n", rep.error);
		return 1;
	}
	if (!write_raw_file(ftew_out, ftew_buf, ftew_len)) {
		fprintf(stderr, "bwbake FAILED: could not write %s\n", ftew_out);
		Mem_Free(ftew_buf);
		return 1;
	}
	Mem_Free(ftew_buf);

	printf("OK baked %s (%zu bytes) mats=%d meshes=%d insts=%d colls=%d tris=%d lights=%d lgrid=%d (%.2f ms)\n",
	       ftew_out, ftew_len, rep.num_materials, rep.num_meshes, rep.num_instances,
	       rep.num_colliders, rep.num_triangles, rep.num_lights, rep.lgrid_cells, rep.elapsed_ms);
	return 0;
}

static int cmd_bmap_op(const char *in_path, const char *op_json, const char *out_path)
{
	uint8_t *buf = NULL;
	size_t len = 0;
	const char *bmap_text = "{}";
	if (file_exists(in_path)) {
		if (!read_raw_file(in_path, &buf, &len)) {
			fprintf(stderr, "Failed reading %s\n", in_path);
			return 1;
		}
		bmap_text = (const char *)buf;
	}
	char *res = BMap_RunOpJson(bmap_text, op_json);
	free(buf);
	if (!res) {
		fprintf(stderr, "BMap_RunOpJson returned NULL\n");
		return 1;
	}

	char err[256] = {0};
	json_t *root = JSON_Parse(res, err, sizeof(err));
	if (!root || !JSON_GetBool(root, "ok", true)) {
		fprintf(stderr, "%s\n", res);
		JSON_Free(root);
		Mem_Free(res);
		return 1;
	}

	const json_t *bmap_obj = JSON_Get(root, "bmap");
	if (!bmap_obj && JSON_Get(root, "meshes")) {
		bmap_obj = root;
	}
	const char *target = (out_path && *out_path) ? out_path : in_path;
	if (bmap_obj) {
		strbuf_t out_sb = {0};
		JSON_Write(&out_sb, bmap_obj, 1);
		bool wrote = write_raw_file(target, out_sb.data, out_sb.len);
		SB_Free(&out_sb);
		if (!wrote) {
			fprintf(stderr, "Failed writing %s\n", target);
			JSON_Free(root);
			Mem_Free(res);
			return 1;
		}
	}
	printf("{\"ok\":true,\"file\":\"%s\"}\n", target);
	JSON_Free(root);
	Mem_Free(res);
	return 0;
}

static int cmd_animgraph_op(const char *in_path, const char *op_json, const char *model_path, const char *out_path)
{
	uint8_t *buf = NULL;
	size_t len = 0;
	const char *ag_text = "";
	if (file_exists(in_path)) {
		if (!read_raw_file(in_path, &buf, &len)) {
			fprintf(stderr, "Failed reading %s\n", in_path);
			return 1;
		}
		ag_text = (const char *)buf;
	}
	char *res = BWAG_RunOpJson(model_path ? model_path : "", ag_text, op_json);
	free(buf);
	if (!res) {
		fprintf(stderr, "BWAG_RunOpJson returned NULL\n");
		return 1;
	}
	char err[256] = {0};
	json_t *root = JSON_Parse(res, err, sizeof(err));
	if (!root || !JSON_GetBool(root, "ok", false)) {
		fprintf(stderr, "%s\n", res);
		JSON_Free(root);
		Mem_Free(res);
		return 1;
	}
	const char *txt = JSON_GetString(root, "text", "");
	const char *target = (out_path && *out_path) ? out_path : in_path;
	if (*txt && !write_raw_file(target, txt, strlen(txt))) {
		fprintf(stderr, "Failed writing %s\n", target);
		JSON_Free(root);
		Mem_Free(res);
		return 1;
	}
	printf("{\"ok\":true,\"file\":\"%s\",\"output\":\"%s\"}\n",
	       target, JSON_GetString(root, "output", ""));
	JSON_Free(root);
	Mem_Free(res);
	return 0;
}

static int cmd_particle_op(const char *in_path, const char *op_json, const char *out_path)
{
	uint8_t *buf = NULL;
	size_t len = 0;
	const char *cfg_text = "";
	if (file_exists(in_path)) {
		if (!read_raw_file(in_path, &buf, &len)) {
			fprintf(stderr, "Failed reading %s\n", in_path);
			return 1;
		}
		cfg_text = (const char *)buf;
	}
	char *res = BWPart_RunOpJson("", cfg_text, op_json);
	free(buf);
	if (!res) {
		fprintf(stderr, "BWPart_RunOpJson returned NULL\n");
		return 1;
	}
	char err[256] = {0};
	json_t *root = JSON_Parse(res, err, sizeof(err));
	if (!root || !JSON_GetBool(root, "ok", false)) {
		fprintf(stderr, "%s\n", res);
		JSON_Free(root);
		Mem_Free(res);
		return 1;
	}
	const char *txt = JSON_GetString(root, "canonical_text", JSON_GetString(root, "text", ""));
	const char *target = (out_path && *out_path) ? out_path : in_path;
	if (*txt && !write_raw_file(target, txt, strlen(txt))) {
		fprintf(stderr, "Failed writing %s\n", target);
		JSON_Free(root);
		Mem_Free(res);
		return 1;
	}
	const json_t *effs = JSON_Get(root, "effects");
	printf("{\"ok\":true,\"file\":\"%s\",\"effects\":%d}\n", target, effs ? effs->count : 0);
	JSON_Free(root);
	Mem_Free(res);
	return 0;
}

static int cmd_rpc(int port, const char *method, const char *params_json)
{
	strbuf_t out = {0};
	bool ok = BWRpc_CallClient("127.0.0.1", port, method, params_json ? params_json : "{}", &out);
	if (out.data && out.len > 0) {
		printf("%s\n", out.data);
	}
	SB_Free(&out);
	return ok ? 0 : 1;
}

static void json_write_kv_str(strbuf_t *sb, const char *key, const char *val, bool comma)
{
	SB_Printf(sb, "  \"%s\": \"", key);
	if (val) {
		for (const char *p = val; *p; p++) {
			if (*p == '\\' || *p == '"') {
				SB_Append(sb, "\\", 1);
			}
			SB_Append(sb, p, 1);
		}
	}
	SB_AppendStr(sb, comma ? "\",\n" : "\"\n");
}

int main(int argc, char **argv)
{
	if (argc >= 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
		print_usage(argv[0]);
		return 0;
	}

	const char *basedir = NULL;
	const char *gamedir = NULL;
	const char *open_file = NULL;
	const char *godot_bin_arg = NULL;
	const char *ui_dir_arg = NULL;
	const char *rendering_driver = NULL;
	int rpc_port = BW_EDITOR_DEFAULT_RPC_PORT;
	int quit_after = 0;
	bool headless = false;

	if (argc >= 2 && strcmp(argv[1], "--list-games") == 0) {
		for (int i = 2; i < argc; i++) {
			if (strcmp(argv[i], "-basedir") == 0 && i + 1 < argc) {
				basedir = argv[++i];
			}
		}
		return cmd_list_games(basedir);
	}

	if (argc >= 3 && strcmp(argv[1], "--check") == 0) {
		return cmd_check(argv[2]);
	}

	if (argc >= 3 && strcmp(argv[1], "--bake") == 0) {
		const char *in_file = argv[2];
		const char *out_file = NULL;
		for (int i = 3; i < argc; i++) {
			if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
				out_file = argv[++i];
			} else if (strcmp(argv[i], "-basedir") == 0 && i + 1 < argc) {
				basedir = argv[++i];
			} else if (strcmp(argv[i], "-game") == 0 && i + 1 < argc) {
				gamedir = argv[++i];
			}
		}
		return cmd_bake(in_file, out_file, basedir, gamedir);
	}

	if (argc >= 4 && strcmp(argv[1], "--bmap-op") == 0) {
		const char *in_file = argv[2];
		const char *op_json = argv[3];
		const char *out_file = NULL;
		for (int i = 4; i < argc; i++) {
			if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
				out_file = argv[++i];
			}
		}
		return cmd_bmap_op(in_file, op_json, out_file);
	}

	if (argc >= 4 && strcmp(argv[1], "--animgraph-op") == 0) {
		const char *in_file = argv[2];
		const char *op_json = argv[3];
		const char *model_path = NULL;
		const char *out_file = NULL;
		for (int i = 4; i < argc; i++) {
			if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
				out_file = argv[++i];
			} else if (strcmp(argv[i], "-model") == 0 && i + 1 < argc) {
				model_path = argv[++i];
			}
		}
		return cmd_animgraph_op(in_file, op_json, model_path, out_file);
	}

	if (argc >= 4 && strcmp(argv[1], "--particle-op") == 0) {
		const char *in_file = argv[2];
		const char *op_json = argv[3];
		const char *out_file = NULL;
		for (int i = 4; i < argc; i++) {
			if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
				out_file = argv[++i];
			}
		}
		return cmd_particle_op(in_file, op_json, out_file);
	}

	if (argc >= 4 && strcmp(argv[1], "--rpc") == 0) {
		int port = atoi(argv[2]);
		const char *method = argv[3];
		const char *params = argc >= 5 ? argv[4] : "{}";
		return cmd_rpc(port, method, params);
	}

	if (argc >= 5 && strcmp(argv[1], "--rcon") == 0) {
		char *res = BWM_DispatchNativeCall("engine_rcon", argv[2], argv[3], argv[4]);
		printf("%s\n", res ? res : "{\"ok\":false}");
		bool ok = res && strstr(res, "\"ok\":true") != NULL;
		if (res) Mem_Free(res);
		return ok ? 0 : 1;
	}

	if (argc >= 3 && strcmp(argv[1], "--write-stub-progs") == 0) {
		bool ok = BWM_WriteStubProgs(argv[2]);
		printf("{\"ok\":%s,\"path\":\"%s\"}\n", ok ? "true" : "false", argv[2]);
		return ok ? 0 : 1;
	}

	for (int i = 1; i < argc; i++) {
		if ((strcmp(argv[i], "-basedir") == 0 || strcmp(argv[i], "--basedir") == 0) && i + 1 < argc) {
			basedir = argv[++i];
		} else if ((strcmp(argv[i], "-game") == 0 || strcmp(argv[i], "--game") == 0) && i + 1 < argc) {
			gamedir = argv[++i];
		} else if (strcmp(argv[i], "--rpc-port") == 0 && i + 1 < argc) {
			rpc_port = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--quit-after") == 0 && i + 1 < argc) {
			quit_after = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--rendering-driver") == 0 && i + 1 < argc) {
			rendering_driver = argv[++i];
		} else if (strcmp(argv[i], "--godot-bin") == 0 && i + 1 < argc) {
			godot_bin_arg = argv[++i];
		} else if (strcmp(argv[i], "--ui-dir") == 0 && i + 1 < argc) {
			ui_dir_arg = argv[++i];
		} else if (strcmp(argv[i], "--headless") == 0) {
			headless = true;
		} else if (argv[i][0] != '-' && !open_file) {
			open_file = argv[i];
		} else {
			fprintf(stderr, "Unknown option: %s\n", argv[i]);
			return 1;
		}
	}

	char exe_dir[PATH_MAX];
	get_exe_dir(exe_dir, sizeof(exe_dir));

	/* 1. Locate Godot editor core */
	char godot_bin[PATH_MAX] = {0};
	const char *env_godot = getenv("BULWARK_GODOT_BIN");
	if (godot_bin_arg && file_executable(godot_bin_arg)) {
		resolve_abs_path(godot_bin_arg, godot_bin, sizeof(godot_bin));
	} else if (env_godot && file_executable(env_godot)) {
		resolve_abs_path(env_godot, godot_bin, sizeof(godot_bin));
	} else {
		const char *home = getenv("HOME");
		char cands[7][PATH_MAX];
		snprintf(cands[0], PATH_MAX, "%s/bulwark-editor-core", exe_dir);
		snprintf(cands[1], PATH_MAX, "%s/bulwark-editor-core.exe", exe_dir);
		snprintf(cands[2], PATH_MAX, "%s/Godot_v4.5.2-stable_win64.exe", exe_dir);
		snprintf(cands[3], PATH_MAX, "%s/Godot_v4.5.2-stable_linux.x86_64", exe_dir);
		snprintf(cands[4], PATH_MAX, "%s/../thirdparty/godot/bin/godot.linuxbsd.editor.x86_64", exe_dir);
		snprintf(cands[5], PATH_MAX, "%s/.cache/bulwark-editor/godot-core/Godot_v4.5.2-stable_linux.x86_64",
		         home ? home : "/tmp");
		snprintf(cands[6], PATH_MAX, "%s/../scripts/Godot_v4.5.2-stable_linux.x86_64", exe_dir);
		for (int c = 0; c < 7; c++) {
			if (file_executable(cands[c])) {
				resolve_abs_path(cands[c], godot_bin, sizeof(godot_bin));
				break;
			}
		}
		if (!godot_bin[0]) {
#ifdef _WIN32
			if (!find_in_path("godot4.exe", godot_bin, sizeof(godot_bin))) {
				find_in_path("godot.exe", godot_bin, sizeof(godot_bin));
			}
#else
			if (!find_in_path("godot4", godot_bin, sizeof(godot_bin))) {
				find_in_path("godot", godot_bin, sizeof(godot_bin));
			}
#endif
		}
	}
	if (!godot_bin[0]) {
		fprintf(stderr,
		        "bulwark-editor: could not find Godot 4.5.2 editor core.\n"
		        "Run scripts/fetch_godot_core.sh or set BULWARK_GODOT_BIN.\n");
		return 1;
	}

	/* 2. Locate ui/ directory */
	char ui_dir[PATH_MAX] = {0};
	const char *env_ui = getenv("BULWARK_EDITOR_UI_DIR");
	if (ui_dir_arg && dir_exists(ui_dir_arg)) {
		resolve_abs_path(ui_dir_arg, ui_dir, sizeof(ui_dir));
	} else if (env_ui && dir_exists(env_ui)) {
		resolve_abs_path(env_ui, ui_dir, sizeof(ui_dir));
	} else {
		char ucands[4][PATH_MAX];
		snprintf(ucands[0], PATH_MAX, "%s/ui", exe_dir);
		snprintf(ucands[1], PATH_MAX, "%s/../ui", exe_dir);
		snprintf(ucands[2], PATH_MAX, "%s/../share/bulwark-editor/ui", exe_dir);
		snprintf(ucands[3], PATH_MAX, "./ui");
		for (int c = 0; c < 4; c++) {
			if (dir_exists(ucands[c])) {
				resolve_abs_path(ucands[c], ui_dir, sizeof(ui_dir));
				break;
			}
		}
	}
	if (!ui_dir[0]) {
		fprintf(stderr, "bulwark-editor: could not find ui/ directory\n");
		return 1;
	}

	/* 3. Locate libbweditor.so/dll, bwbake, self, and optional engine binary */
	char self_bin[PATH_MAX] = {0};
	ssize_t n = readlink("/proc/self/exe", self_bin, sizeof(self_bin) - 1);
	if (n > 0) {
		self_bin[n] = '\0';
		norm_slashes(self_bin);
	} else {
		resolve_abs_path(argv[0], self_bin, sizeof(self_bin));
	}

	char gdext_so[PATH_MAX] = {0};
	char scands[4][PATH_MAX];
	snprintf(scands[0], PATH_MAX, "%s/libbweditor.so", exe_dir);
	snprintf(scands[1], PATH_MAX, "%s/libbweditor.dll", exe_dir);
	snprintf(scands[2], PATH_MAX, "%s/../lib/libbweditor.so", exe_dir);
	snprintf(scands[3], PATH_MAX, "%s/build/libbweditor.so", exe_dir);
	for (int c = 0; c < 4; c++) {
		if (file_exists(scands[c])) {
			resolve_abs_path(scands[c], gdext_so, sizeof(gdext_so));
			break;
		}
	}

	char bwbake_bin[PATH_MAX] = {0};
	snprintf(bwbake_bin, sizeof(bwbake_bin), "%s/bwbake", exe_dir);
	if (!file_executable(bwbake_bin)) {
		snprintf(bwbake_bin, sizeof(bwbake_bin), "%s/bwbake.exe", exe_dir);
		if (!file_executable(bwbake_bin)) {
			bwbake_bin[0] = '\0';
		}
	}

	char engine_bin[PATH_MAX] = {0};
	const char *env_eng = getenv("BULWARK_ENGINE_BIN");
	if (env_eng && file_executable(env_eng)) {
		resolve_abs_path(env_eng, engine_bin, sizeof(engine_bin));
	} else {
		char ecands[4][PATH_MAX];
		snprintf(ecands[0], PATH_MAX, "%s/bulwark", exe_dir);
		snprintf(ecands[1], PATH_MAX, "%s/bulwark.exe", exe_dir);
		snprintf(ecands[2], PATH_MAX, "%s/../build-engine/bulwark", exe_dir);
		snprintf(ecands[3], PATH_MAX, "%s/../build-engine/bulwark-ded", exe_dir);
		for (int c = 0; c < 4; c++) {
			if (file_executable(ecands[c])) {
				resolve_abs_path(ecands[c], engine_bin, sizeof(engine_bin));
				break;
			}
		}
	}

	/* 4. Stage private runtime directory under ~/.cache/bulwark-editor/runtime/ */
	char runtime_dir[PATH_MAX];
	const char *ed_home = getenv("BULWARK_EDITOR_HOME");
	const char *xdg = getenv("XDG_CACHE_HOME");
	const char *home = getenv("HOME");
#ifdef _WIN32
	if (ed_home && *ed_home) {
		snprintf(runtime_dir, sizeof(runtime_dir), "%s/runtime", ed_home);
	} else if (xdg && *xdg) {
		snprintf(runtime_dir, sizeof(runtime_dir), "%s/bulwark-editor/runtime", xdg);
	} else if (home && *home) {
		snprintf(runtime_dir, sizeof(runtime_dir), "%s/.cache/bulwark-editor/runtime", home);
	} else {
		const char *la = getenv("LOCALAPPDATA");
		const char *tp = getenv("TEMP");
		if (la && *la) {
			snprintf(runtime_dir, sizeof(runtime_dir), "%s/bulwark-editor/runtime", la);
		} else if (tp && *tp) {
			snprintf(runtime_dir, sizeof(runtime_dir), "%s/bulwark-editor/runtime", tp);
		} else {
			snprintf(runtime_dir, sizeof(runtime_dir), "%s/runtime", exe_dir);
		}
	}
#else
	if (ed_home && *ed_home) {
		snprintf(runtime_dir, sizeof(runtime_dir), "%s/runtime", ed_home);
	} else if (xdg && *xdg) {
		snprintf(runtime_dir, sizeof(runtime_dir), "%s/bulwark-editor/runtime", xdg);
	} else {
		snprintf(runtime_dir, sizeof(runtime_dir), "%s/.cache/bulwark-editor/runtime",
		         home ? home : "/tmp");
	}
#endif
	norm_slashes(runtime_dir);

	if (!mkdir_p(runtime_dir)) {
		fprintf(stderr, "bulwark-editor: failed to create runtime dir %s\n", runtime_dir);
		return 1;
	}

	char src_addons[PATH_MAX], dst_addons[PATH_MAX];
	snprintf(src_addons, sizeof(src_addons), "%s/addons", ui_dir);
	snprintf(dst_addons, sizeof(dst_addons), "%s/addons", runtime_dir);
	if (!copy_dir_recursive(src_addons, dst_addons)) {
		fprintf(stderr, "bulwark-editor: failed staging %s -> %s\n", src_addons, dst_addons);
		return 1;
	}

	if (gdext_so[0]) {
		char dst_bin_dir[PATH_MAX], dst_so[PATH_MAX], dst_gde[PATH_MAX];
		snprintf(dst_bin_dir, sizeof(dst_bin_dir), "%s/bin", runtime_dir);
		mkdir_p(dst_bin_dir);
		const char *so_name = ends_with_ci(gdext_so, ".dll") ? "libbweditor.dll" : "libbweditor.so";
		snprintf(dst_so, sizeof(dst_so), "%s/%s", dst_bin_dir, so_name);
		copy_file_bin(gdext_so, dst_so);

		const char *gde_text =
			"[configuration]\n"
			"entry_symbol = \"bulwark_gdextension_init\"\n"
			"compatibility_minimum = \"4.1\"\n"
			"\n"
			"[libraries]\n"
			"linux.debug.x86_64 = \"res://bin/libbweditor.so\"\n"
			"linux.release.x86_64 = \"res://bin/libbweditor.so\"\n"
			"linux.editor.x86_64 = \"res://bin/libbweditor.so\"\n"
			"windows.debug.x86_64 = \"res://bin/libbweditor.dll\"\n"
			"windows.release.x86_64 = \"res://bin/libbweditor.dll\"\n"
			"windows.editor.x86_64 = \"res://bin/libbweditor.dll\"\n";
		snprintf(dst_gde, sizeof(dst_gde), "%s/bulwark_native.gdextension", runtime_dir);
		write_raw_file(dst_gde, gde_text, strlen(gde_text));
	}

	/* Out-of-the-box sample_game fallback when launched with zero arguments */
	char sample_base[PATH_MAX] = {0};
	char sample_scene[PATH_MAX] = {0};
	if (!basedir && !gamedir && !open_file) {
		snprintf(sample_base, sizeof(sample_base), "%s/sample_game", exe_dir);
		snprintf(sample_scene, sizeof(sample_scene), "%s/base/maps/stage1_lab.scene", sample_base);
		if (file_exists(sample_scene)) {
			basedir = sample_base;
			gamedir = "base";
			open_file = "maps/stage1_lab.scene";
		}
	}

	char base_abs[PATH_MAX] = {0};
	if (basedir && *basedir) {
		resolve_abs_path(basedir, base_abs, sizeof(base_abs));
	} else {
		if (!getcwd(base_abs, sizeof(base_abs))) {
			Str_Copy(base_abs, ".", sizeof(base_abs));
		}
		norm_slashes(base_abs);
	}

	char game_abs[PATH_MAX] = {0};
	if (gamedir && *gamedir) {
		snprintf(game_abs, sizeof(game_abs), "%s/%s", base_abs, gamedir);
	} else {
		Str_Copy(game_abs, base_abs, sizeof(game_abs));
	}
	norm_slashes(game_abs);

	char open_abs[PATH_MAX] = {0};
	if (open_file && *open_file) {
		if (is_abs_path(open_file) || file_exists(open_file)) {
			resolve_abs_path(open_file, open_abs, sizeof(open_abs));
		} else {
			char cand[PATH_MAX];
			snprintf(cand, sizeof(cand), "%s/%s", game_abs, open_file);
			if (file_exists(cand)) {
				resolve_abs_path(cand, open_abs, sizeof(open_abs));
			} else {
				resolve_abs_path(open_file, open_abs, sizeof(open_abs));
			}
		}
		if (!basedir && !gamedir && open_abs[0]) {
			const char *m = strstr(open_abs, "/maps/");
			if (!m) {
				m = strstr(open_abs, "/prefabs/");
			}
			if (m && m > open_abs) {
				size_t gl = (size_t)(m - open_abs);
				if (gl < sizeof(game_abs)) {
					memcpy(game_abs, open_abs, gl);
					game_abs[gl] = '\0';
					Str_Copy(base_abs, game_abs, sizeof(base_abs));
					char *sl = strrchr(base_abs, '/');
					if (sl && sl > base_abs) {
						*sl = '\0';
					}
				}
			}
		}
	}

	/* Write hidden project.godot and _stage.tscn in private runtime cache only */
	strbuf_t proj = {0};
	SB_Printf(&proj,
		  "; Auto-staged internal runtime config for Bulwark Editor\n"
		  "config_version=5\n\n"
		  "[application]\n\n"
		  "config/name=\"Bulwark Editor\"\n"
		  "run/main_scene=\"res://_stage.tscn\"\n"
		  "config/features=PackedStringArray(\"4.5\", \"GL Compatibility\")\n\n"
		  "[bulwark]\n\n"
		  "base_directory=\"%s\"\n"
		  "game_directory=\"%s\"\n"
		  "engine_executable=\"%s\"\n"
		  "units_per_meter=32.0\n\n"
		  "[editor_plugins]\n\n"
		  "enabled=PackedStringArray(\"res://addons/bulwark/plugin.cfg\", \"res://addons/bulwark_animgraph/plugin.cfg\", \"res://addons/bulwark_particles/plugin.cfg\")\n\n"
		  "[rendering]\n\n"
		  "renderer/rendering_method=\"gl_compatibility\"\n"
		  "renderer/rendering_method.mobile=\"gl_compatibility\"\n"
		  "environment/defaults/default_clear_color=Color(0.07, 0.09, 0.13, 1)\n",
		  base_abs, game_abs, engine_bin);

	char dst_proj[PATH_MAX];
	snprintf(dst_proj, sizeof(dst_proj), "%s/project.godot", runtime_dir);
	write_raw_file(dst_proj, proj.data, proj.len);
	SB_Free(&proj);

	const char *stage_tscn =
		"[gd_scene load_steps=2 format=3]\n\n"
		"[ext_resource type=\"Script\" path=\"res://addons/bulwark/nodes/scene_root.gd\" id=\"1_root\"]\n\n"
		"[node name=\"Scene\" type=\"Node3D\"]\n"
		"script = ExtResource(\"1_root\")\n";
	char dst_stage[PATH_MAX];
	snprintf(dst_stage, sizeof(dst_stage), "%s/_stage.tscn", runtime_dir);
	write_raw_file(dst_stage, stage_tscn, strlen(stage_tscn));

	/* Write session.json */
	strbuf_t sess = {0};
	SB_AppendStr(&sess, "{\n");
	json_write_kv_str(&sess, "basedir", base_abs, true);
	json_write_kv_str(&sess, "gamedir", gamedir ? gamedir : "", true);
	json_write_kv_str(&sess, "open_file", open_abs, true);
	json_write_kv_str(&sess, "bwbake_bin", bwbake_bin, true);
	json_write_kv_str(&sess, "editor_bin", self_bin, true);
	json_write_kv_str(&sess, "engine_bin", engine_bin, true);
	SB_Printf(&sess, "  \"rpc_port\": %d,\n", rpc_port);
	SB_Printf(&sess, "  \"quit_after\": %d\n", quit_after);
	SB_AppendStr(&sess, "}\n");

	char dst_sess[PATH_MAX];
	snprintf(dst_sess, sizeof(dst_sess), "%s/session.json", runtime_dir);
	write_raw_file(dst_sess, sess.data, sess.len);
	SB_Free(&sess);

	/* 5. Exec/Spawn Godot editor directly into staged project (--editor skips Project Manager) */
	const char *gargv[16];
	int gargc = 0;
	gargv[gargc++] = godot_bin;
	gargv[gargc++] = "--editor";
	gargv[gargc++] = "--path";
	gargv[gargc++] = runtime_dir;
	if (headless) {
		gargv[gargc++] = "--headless";
	}
	if (rendering_driver && *rendering_driver) {
		gargv[gargc++] = "--rendering-driver";
		gargv[gargc++] = rendering_driver;
	}
	gargv[gargc] = NULL;

#ifdef _WIN32
	char qbuf[16][PATH_MAX + 8];
	const char *qargv[16];
	for (int i = 0; i < gargc; i++) {
		snprintf(qbuf[i], sizeof(qbuf[i]), "\"%s\"", gargv[i]);
		qargv[i] = qbuf[i];
	}
	qargv[gargc] = NULL;
	int rc = (int)_spawnv(_P_WAIT, godot_bin, (const char *const *)qargv);
	if (rc < 0) {
		fprintf(stderr, "bulwark-editor: failed to spawn %s: %s\n", godot_bin, strerror(errno));
		return 1;
	}
	return rc;
#else
	execv(godot_bin, (char *const *)gargv);
	fprintf(stderr, "bulwark-editor: failed to exec %s: %s\n", godot_bin, strerror(errno));
	return 1;
#endif
}
