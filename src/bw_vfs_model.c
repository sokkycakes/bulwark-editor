/* Bulwark Editor - Native VFS, game manifest discovery, IQM/Studio MDL model
 * decoding, prefab resolution, and unified BulwarkNative call dispatcher.
 * ISC licence. */
#include "bw_vfs_model.h"
#include "bw_bmap.h"
#include "bw_bake.h"

#include "../thirdparty/bulwark-engine/src/common/cmd.h"
#include "../thirdparty/bulwark-engine/src/common/cvar.h"
#include "../thirdparty/bulwark-engine/src/common/fs.h"
#include "../thirdparty/bulwark-engine/src/common/json.h"
#include "../thirdparty/bulwark-engine/src/common/manifest.h"
#include "../thirdparty/bulwark-engine/src/common/skel.h"
#include "../thirdparty/bulwark-engine/src/common/studio.h"
#include "../thirdparty/bulwark-engine/src/scene/scene.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

static bool bwm_common_inited;
static char bwm_basedir[1024] = ".";

static uint32_t rdu32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static int32_t rds32(const uint8_t *p) { return (int32_t)rdu32(p); }
static int16_t rds16(const uint8_t *p) { return (int16_t)(p[0] | (p[1] << 8)); }
static float rdf32(const uint8_t *p)
{
	uint32_t u = rdu32(p);
	float f;
	memcpy(&f, &u, 4);
	return f;
}

static char *read_os_bytes(const char *path, size_t *outlen)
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
	if (outlen)
		*outlen = (size_t)n;
	return buf;
}

static char *load_vfs_or_os(const char *path, size_t *outlen)
{
	if (!path || !*path)
		return NULL;
	char *d = FS_LoadFile(path, outlen);
	if (d)
		return d;
	return read_os_bytes(path, outlen);
}

static bool dir_exists(const char *p)
{
	struct stat st;
	return !stat(p, &st) && S_ISDIR(st.st_mode);
}

static bool file_exists(const char *p)
{
	struct stat st;
	return !stat(p, &st) && S_ISREG(st.st_mode);
}

static bool looks_like_game_dir(const char *dir)
{
	if (file_exists(va("%s/progs.dat", dir)) || file_exists(va("%s/csprogs.dat", dir)) ||
	    file_exists(va("%s/default.cfg", dir)) || file_exists(va("%s/pak0.pak", dir)) ||
	    dir_exists(va("%s/maps", dir)) || dir_exists(va("%s/prefabs", dir)))
		return true;
	return false;
}

bool BWM_InitVFS(const char *basedir, const char *gamedir)
{
	if (!bwm_common_inited) {
		Cvar_Init();
		Cmd_Init();
		bwm_common_inited = true;
	}
	const char *bd = (basedir && *basedir) ? basedir : ".";
	Str_Copy(bwm_basedir, bd, sizeof(bwm_basedir));
	FS_Init(bd);

	if (gamedir && *gamedir) {
		char copy[512];
		Str_Copy(copy, gamedir, sizeof(copy));
		char *save = NULL;
		for (char *tok = strtok_r(copy, ",;", &save); tok; tok = strtok_r(NULL, ",;", &save)) {
			while (*tok == ' ') tok++;
			if (!*tok) continue;
			char fmf_path[1200];
			snprintf(fmf_path, sizeof(fmf_path), "%s/%s%s", bd, tok, strstr(tok, ".fmf") ? "" : ".fmf");
			size_t flen = 0;
			char *ftext = read_os_bytes(fmf_path, &flen);
			if (ftext) {
				manifest_t mf;
				if (Mf_Parse(&mf, ftext, fmf_path)) {
					for (int i = 0; i < mf.numbasegames; i++)
						FS_AddGameDir(mf.basegame[i]);
					for (int i = 0; i < mf.numgamedirs; i++)
						FS_AddGameDir(mf.gamedir[i]);
					if (mf.game[0])
						FS_AddGameDir(mf.game);
					Mf_Free(&mf);
					Mem_Free(ftext);
					continue;
				}
				Mem_Free(ftext);
			}
			FS_AddGameDir(tok);
		}
	}
	return true;
}

void BWM_ListGames(const char *basedir, strbuf_t *json_out)
{
	const char *bd = (basedir && *basedir) ? basedir : bwm_basedir;
	json_t *root = JSON_New(JSON_OBJECT);
	JSON_SetBool(root, "ok", true);
	JSON_SetString(root, "basedir", bd);
	json_t *arr = JSON_New(JSON_ARRAY);

	DIR *d = opendir(bd);
	if (d) {
		struct dirent *de;
		char seen[128][64];
		int nseen = 0;
		/* First add .fmf manifests */
		while ((de = readdir(d))) {
			if (de->d_name[0] == '.') continue;
			const char *ext = strrchr(de->d_name, '.');
			if (ext && !Str_ICmp(ext, ".fmf")) {
				char full[1200];
				snprintf(full, sizeof(full), "%s/%s", bd, de->d_name);
				char *txt = read_os_bytes(full, NULL);
				if (!txt) continue;
				manifest_t mf;
				if (Mf_Parse(&mf, txt, full)) {
					char id[64];
					Str_Copy(id, de->d_name, sizeof(id));
					char *dot = strrchr(id, '.');
					if (dot) *dot = 0;
					json_t *g = JSON_New(JSON_OBJECT);
					JSON_SetString(g, "id", id);
					JSON_SetString(g, "title", mf.name[0] ? mf.name : id);
					JSON_SetString(g, "kind", "manifest");
					JSON_SetString(g, "game_dir", mf.game[0] ? mf.game : id);
					json_t *dirs = JSON_New(JSON_ARRAY);
					for (int i = 0; i < mf.numbasegames; i++) JSON_Append(dirs, JSON_NewString(mf.basegame[i]));
					for (int i = 0; i < mf.numgamedirs; i++) JSON_Append(dirs, JSON_NewString(mf.gamedir[i]));
					if (mf.game[0]) JSON_Append(dirs, JSON_NewString(mf.game));
					JSON_Set(g, "dirs", dirs);
					JSON_Append(arr, g);
					if (nseen < 128)
						Str_Copy(seen[nseen++], mf.game[0] ? mf.game : id, 64);
					Mf_Free(&mf);
				}
				Mem_Free(txt);
			}
		}
		rewinddir(d);
		while ((de = readdir(d))) {
			if (de->d_name[0] == '.') continue;
			char full[1200];
			snprintf(full, sizeof(full), "%s/%s", bd, de->d_name);
			if (!dir_exists(full) || !looks_like_game_dir(full))
				continue;
			bool dup = false;
			for (int i = 0; i < nseen; i++)
				if (!Str_ICmp(seen[i], de->d_name)) dup = true;
			if (dup) continue;
			json_t *g = JSON_New(JSON_OBJECT);
			JSON_SetString(g, "id", de->d_name);
			JSON_SetString(g, "title", de->d_name);
			JSON_SetString(g, "kind", "dir");
			JSON_SetString(g, "game_dir", de->d_name);
			json_t *dirs = JSON_New(JSON_ARRAY);
			JSON_Append(dirs, JSON_NewString(de->d_name));
			JSON_Set(g, "dirs", dirs);
			JSON_Append(arr, g);
		}
		closedir(d);
	}
	JSON_Set(root, "games", arr);
	JSON_Write(json_out, root, -1);
	JSON_Free(root);
}

/* --- Model decoding (IQM / .vvm and GoldSrc/Source Studio .mdl v10) -------- */

static void b64_encode(const uint8_t *in, size_t len, strbuf_t *out)
{
	static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	for (size_t i = 0; i < len; i += 3) {
		uint32_t v = (uint32_t)in[i] << 16;
		if (i + 1 < len) v |= (uint32_t)in[i + 1] << 8;
		if (i + 2 < len) v |= (uint32_t)in[i + 2];
		char c[4] = {
			tbl[(v >> 18) & 63],
			tbl[(v >> 12) & 63],
			(i + 1 < len) ? tbl[(v >> 6) & 63] : '=',
			(i + 2 < len) ? tbl[v & 63] : '='
		};
		SB_Append(out, c, 4);
	}
}

static json_t *float_array_json(const float *vals, int count)
{
	json_t *a = JSON_New(JSON_ARRAY);
	for (int i = 0; i < count; i++)
		JSON_Append(a, JSON_NewNumber((double)vals[i]));
	return a;
}

static bool decode_iqm_json(const uint8_t *d, size_t size, const char *name, strbuf_t *out)
{
	if (size < 124 || memcmp(d, "INTERQUAKEMODEL", 16) || rdu32(d + 16) != 2)
		return false;
	uint32_t num_text = rdu32(d + 28), ofs_text = rdu32(d + 32);
	uint32_t num_meshes = rdu32(d + 36), ofs_meshes = rdu32(d + 40);
	uint32_t num_va = rdu32(d + 44), num_verts = rdu32(d + 48), ofs_va = rdu32(d + 52);
	uint32_t num_tris = rdu32(d + 56), ofs_tris = rdu32(d + 60);
	uint32_t num_joints = rdu32(d + 68), ofs_joints = rdu32(d + 72);
	uint32_t num_anims = rdu32(d + 84), ofs_anims = rdu32(d + 88);

	if ((uint64_t)ofs_text + num_text > size ||
	    (uint64_t)ofs_meshes + (uint64_t)num_meshes * 24 > size ||
	    (uint64_t)ofs_va + (uint64_t)num_va * 20 > size ||
	    (uint64_t)ofs_tris + (uint64_t)num_tris * 12 > size ||
	    num_verts > (1u << 20))
		return false;

	const char *text = (const char *)d + ofs_text;
#define IQM_STR(o) ((o) < num_text ? text + (o) : "")

	float *pos = Mem_Alloc(sizeof(float) * 3 * (size_t)(num_verts + 1));
	float *nrm = Mem_Alloc(sizeof(float) * 3 * (size_t)(num_verts + 1));
	float *uv = Mem_Alloc(sizeof(float) * 2 * (size_t)(num_verts + 1));
	for (uint32_t i = 0; i < num_verts; i++)
		nrm[i * 3 + 2] = 1.0f;

	for (uint32_t a = 0; a < num_va; a++) {
		const uint8_t *va_p = d + ofs_va + a * 20;
		uint32_t type = rdu32(va_p), fmt = rdu32(va_p + 8), comps = rdu32(va_p + 12), ofs = rdu32(va_p + 16);
		if (fmt != 7) /* IQM_FLOAT */
			continue;
		if ((uint64_t)ofs + (uint64_t)num_verts * comps * 4 > size)
			continue;
		for (uint32_t i = 0; i < num_verts; i++) {
			const uint8_t *src = d + ofs + (size_t)i * comps * 4;
			if (type == 0 && comps >= 3) {
				pos[i * 3 + 0] = rdf32(src);
				pos[i * 3 + 1] = rdf32(src + 4);
				pos[i * 3 + 2] = rdf32(src + 8);
			} else if (type == 1 && comps >= 2) {
				uv[i * 2 + 0] = rdf32(src);
				uv[i * 2 + 1] = rdf32(src + 4);
			} else if (type == 2 && comps >= 3) {
				nrm[i * 3 + 0] = rdf32(src);
				nrm[i * 3 + 1] = rdf32(src + 4);
				nrm[i * 3 + 2] = rdf32(src + 8);
			}
		}
	}

	json_t *root = JSON_New(JSON_OBJECT);
	JSON_SetBool(root, "ok", true);
	JSON_SetString(root, "format", "iqm");
	JSON_SetString(root, "name", name);
	JSON_Set(root, "verts", float_array_json(pos, (int)num_verts * 3));
	JSON_Set(root, "normals", float_array_json(nrm, (int)num_verts * 3));
	JSON_Set(root, "uvs", float_array_json(uv, (int)num_verts * 2));

	json_t *jidx = JSON_New(JSON_ARRAY);
	for (uint32_t i = 0; i < num_tris * 3; i++) {
		uint32_t v = rdu32(d + ofs_tris + i * 4);
		JSON_Append(jidx, JSON_NewNumber((double)(v < num_verts ? v : 0)));
	}
	JSON_Set(root, "indices", jidx);

	json_t *jmeshes = JSON_New(JSON_ARRAY);
	for (uint32_t m = 0; m < num_meshes; m++) {
		const uint8_t *me = d + ofs_meshes + m * 24;
		uint32_t mname = rdu32(me), mat = rdu32(me + 4);
		uint32_t ft = rdu32(me + 16), nt = rdu32(me + 20);
		json_t *jm = JSON_New(JSON_OBJECT);
		JSON_SetString(jm, "name", IQM_STR(mname));
		JSON_SetString(jm, "material", IQM_STR(mat));
		JSON_SetNumber(jm, "first_index", (double)(ft * 3));
		JSON_SetNumber(jm, "index_count", (double)(nt * 3));
		JSON_Append(jmeshes, jm);
	}
	JSON_Set(root, "meshes", jmeshes);

	json_t *jbones = JSON_New(JSON_ARRAY);
	if (num_joints <= 4096 && (uint64_t)ofs_joints + (uint64_t)num_joints * 48 <= size) {
		for (uint32_t j = 0; j < num_joints; j++) {
			const uint8_t *jp = d + ofs_joints + j * 48;
			json_t *jb = JSON_New(JSON_OBJECT);
			JSON_SetString(jb, "name", IQM_STR(rdu32(jp)));
			JSON_SetNumber(jb, "parent", (double)rds32(jp + 4));
			JSON_Append(jbones, jb);
		}
	}
	JSON_Set(root, "bones", jbones);

	json_t *janims = JSON_New(JSON_ARRAY);
	if (num_anims <= 4096 && (uint64_t)ofs_anims + (uint64_t)num_anims * 20 <= size) {
		for (uint32_t i = 0; i < num_anims; i++) {
			const uint8_t *an = d + ofs_anims + i * 20;
			json_t *ja = JSON_New(JSON_OBJECT);
			JSON_SetString(ja, "name", IQM_STR(rdu32(an)));
			JSON_SetNumber(ja, "first", (double)rdu32(an + 4));
			JSON_SetNumber(ja, "count", (double)BW_MAX(1u, rdu32(an + 8)));
			JSON_SetNumber(ja, "fps", (double)(rdf32(an + 12) > 0 ? rdf32(an + 12) : 10.0f));
			JSON_SetBool(ja, "loop", (rdu32(an + 16) & 1) != 0);
			JSON_Append(janims, ja);
		}
	}
	JSON_Set(root, "anims", janims);

#undef IQM_STR
	JSON_Write(out, root, -1);
	JSON_Free(root);
	Mem_Free(pos);
	Mem_Free(nrm);
	Mem_Free(uv);
	return true;
}

static bool decode_studio_json(const uint8_t *d, size_t size, const char *name, strbuf_t *out)
{
	studio_model_t st;
	char err[256] = {0};
	if (!Studio_Parse(&st, d, size, err, sizeof(err))) {
		SB_Printf(out, "{\"ok\":false,\"error\":\"studio parse failed: %s\"}", err);
		return false;
	}

	float *trs = Mem_Alloc(sizeof(float) * 10 * (size_t)BW_MAX(1, st.numbones));
	bonemat_t *rest = Mem_Alloc(sizeof(bonemat_t) * (size_t)BW_MAX(1, st.numbones));
	Studio_RestPose(&st, trs);
	for (int j = 0; j < st.numbones; j++) {
		bonemat_t rel;
		Bone_FromTRS(rel, trs + j * 10);
		if (st.bones[j].parent >= 0 && st.bones[j].parent < j)
			Bone_Multiply(rest[j], rest[st.bones[j].parent], rel);
		else
			memcpy(rest[j], rel, sizeof(bonemat_t));
	}

	int maxverts = 0;
	for (int b = 0; b < st.numbodyparts; b++) {
		if (st.bodyparts[b].nummodels <= 0) continue;
		const studio_submodel_t *sm = &st.bodyparts[b].models[0];
		for (int k = 0; k < sm->nummeshes; k++) {
			int tc = Studio_CountTris(&st, &sm->meshes[k], sm->numverts, sm->numnorms);
			if (tc > 0) maxverts += tc * 3;
		}
	}

	float *pos = Mem_Alloc(sizeof(float) * 3 * (size_t)(maxverts + 1));
	float *nrm = Mem_Alloc(sizeof(float) * 3 * (size_t)(maxverts + 1));
	float *uv = Mem_Alloc(sizeof(float) * 2 * (size_t)(maxverts + 1));
	uint32_t *idx = Mem_Alloc(sizeof(uint32_t) * (size_t)(maxverts + 1));
	int nv = 0, ni = 0;

	json_t *jmeshes = JSON_New(JSON_ARRAY);

	for (int b = 0; b < st.numbodyparts; b++) {
		if (st.bodyparts[b].nummodels <= 0) continue;
		const studio_submodel_t *sm = &st.bodyparts[b].models[0];
		for (int k = 0; k < sm->nummeshes; k++) {
			const studio_mesh_t *me = &sm->meshes[k];
			int slot = me->skinref;
			int tex = st.skins && slot >= 0 && slot < st.numskinref ? st.skins[slot] : slot;
			const studio_texture_t *t = (tex >= 0 && tex < st.numtextures) ? &st.textures[tex] : NULL;
			int tw = t ? t->width : 64, th = t ? t->height : 64;
			int first_idx = ni;
			const uint8_t *p = me->cmds;
			for (;;) {
				if (p + 2 > me->cmdslimit) break;
				int n = rds16(p);
				bool fan = n < 0;
				p += 2;
				if (!n) break;
				n = abs(n);
				if (p + (size_t)n * 8 > me->cmdslimit) break;
				uint32_t corner[3] = {0, 0, 0};
				for (int i = 0; i < n; i++, p += 8) {
					int vi = rds16(p), norm_i = rds16(p + 2);
					int s_tc = rds16(p + 4), t_tc = rds16(p + 6);
					if (vi < 0 || vi >= sm->numverts) vi = 0;
					if (norm_i < 0 || norm_i >= sm->numnorms) norm_i = 0;
					int bone = sm->vertbone[vi];
					int nbone = sm->normbone[norm_i];
					float in_v[3], out_v[3], in_n[3];
					for (int c = 0; c < 3; c++) in_v[c] = rdf32(sm->verts + vi * 12 + c * 4);
					if (bone >= 0 && bone < st.numbones)
						Bone_Transform(rest[bone], in_v, out_v);
					else
						VectorCopy(in_v, out_v);
					for (int c = 0; c < 3; c++) in_n[c] = rdf32(sm->norms + norm_i * 12 + c * 4);

					pos[nv * 3 + 0] = out_v[0];
					pos[nv * 3 + 1] = out_v[1];
					pos[nv * 3 + 2] = out_v[2];
					if (nbone >= 0 && nbone < st.numbones) {
						for (int r = 0; r < 3; r++)
							nrm[nv * 3 + r] = rest[nbone][r * 4] * in_n[0] + rest[nbone][r * 4 + 1] * in_n[1] + rest[nbone][r * 4 + 2] * in_n[2];
					} else {
						VectorCopy(in_n, &nrm[nv * 3]);
					}
					uv[nv * 2 + 0] = (float)s_tc / (float)BW_MAX(1, tw);
					uv[nv * 2 + 1] = (float)t_tc / (float)BW_MAX(1, th);
					uint32_t v = (uint32_t)nv++;

					if (i >= 2) {
						if (fan) {
							idx[ni++] = corner[0]; idx[ni++] = corner[2]; idx[ni++] = v;
						} else if (i & 1) {
							idx[ni++] = corner[2]; idx[ni++] = corner[1]; idx[ni++] = v;
						} else {
							idx[ni++] = corner[1]; idx[ni++] = corner[2]; idx[ni++] = v;
						}
					}
					if (i == 0) corner[0] = v;
					corner[1] = corner[2];
					corner[2] = v;
				}
			}
			json_t *jm = JSON_New(JSON_OBJECT);
			JSON_SetString(jm, "name", st.bodyparts[b].name);
			JSON_SetString(jm, "material", t ? t->name : "$default");
			JSON_SetNumber(jm, "texture_index", (double)(tex >= 0 && tex < st.numtextures ? tex : -1));
			JSON_SetNumber(jm, "first_index", (double)first_idx);
			JSON_SetNumber(jm, "index_count", (double)(ni - first_idx));
			JSON_Append(jmeshes, jm);
		}
	}

	/* Ensure clockwise winding consistent with IQM / Godot ArrayMesh */
	int with = 0, against = 0;
	for (int i = 0; i + 2 < ni; i += 3) {
		const float *a = &pos[idx[i] * 3], *b = &pos[idx[i + 1] * 3], *c = &pos[idx[i + 2] * 3];
		float e1[3], e2[3], fn[3];
		VectorSubtract(c, a, e1);
		VectorSubtract(b, a, e2);
		CrossProduct(e1, e2, fn);
		const float *na = &nrm[idx[i] * 3];
		if (DotProduct(fn, na) > 0) with++;
		else against++;
	}
	if (against > with) {
		for (int i = 0; i + 2 < ni; i += 3) {
			uint32_t tmp = idx[i + 1];
			idx[i + 1] = idx[i + 2];
			idx[i + 2] = tmp;
		}
	}

	json_t *root = JSON_New(JSON_OBJECT);
	JSON_SetBool(root, "ok", true);
	JSON_SetString(root, "format", "studio");
	JSON_SetString(root, "name", name);
	JSON_Set(root, "verts", float_array_json(pos, nv * 3));
	JSON_Set(root, "normals", float_array_json(nrm, nv * 3));
	JSON_Set(root, "uvs", float_array_json(uv, nv * 2));
	json_t *jidx = JSON_New(JSON_ARRAY);
	for (int i = 0; i < ni; i++)
		JSON_Append(jidx, JSON_NewNumber((double)idx[i]));
	JSON_Set(root, "indices", jidx);
	JSON_Set(root, "meshes", jmeshes);

	json_t *jbones = JSON_New(JSON_ARRAY);
	for (int j = 0; j < st.numbones; j++) {
		json_t *jb = JSON_New(JSON_OBJECT);
		JSON_SetString(jb, "name", st.bones[j].name);
		JSON_SetNumber(jb, "parent", (double)st.bones[j].parent);
		JSON_Append(jbones, jb);
	}
	JSON_Set(root, "bones", jbones);

	json_t *janims = JSON_New(JSON_ARRAY);
	for (int s = 0; s < st.numseqs; s++) {
		json_t *ja = JSON_New(JSON_OBJECT);
		JSON_SetString(ja, "name", st.seqs[s].label);
		JSON_SetNumber(ja, "first", 0);
		JSON_SetNumber(ja, "count", (double)BW_MAX(1, st.seqs[s].numframes));
		JSON_SetNumber(ja, "fps", (double)(st.seqs[s].fps > 0 ? st.seqs[s].fps : 10.0f));
		JSON_SetBool(ja, "loop", (st.seqs[s].flags & STUDIO_LOOPING) != 0);
		JSON_Append(janims, ja);
	}
	JSON_Set(root, "anims", janims);

	json_t *jtex = JSON_New(JSON_ARRAY);
	for (int i = 0; i < st.numtextures; i++) {
		const studio_texture_t *t = &st.textures[i];
		json_t *jt = JSON_New(JSON_OBJECT);
		JSON_SetString(jt, "name", t->name);
		JSON_SetNumber(jt, "width", (double)t->width);
		JSON_SetNumber(jt, "height", (double)t->height);
		if (t->pixels && t->palette && t->width * t->height <= 512 * 512) {
			size_t npx = (size_t)t->width * (size_t)t->height;
			uint8_t *rgba = Mem_Alloc(npx * 4);
			bool masked = (t->flags & 0x40) != 0;
			for (size_t k = 0; k < npx; k++) {
				uint8_t c = t->pixels[k];
				rgba[k * 4 + 0] = t->palette[c * 3 + 0];
				rgba[k * 4 + 1] = t->palette[c * 3 + 1];
				rgba[k * 4 + 2] = t->palette[c * 3 + 2];
				rgba[k * 4 + 3] = (masked && c == 255) ? 0 : 255;
			}
			strbuf_t b64 = {0};
			b64_encode(rgba, npx * 4, &b64);
			JSON_SetString(jt, "rgba_b64", b64.data ? b64.data : "");
			SB_Free(&b64);
			Mem_Free(rgba);
		}
		JSON_Append(jtex, jt);
	}
	JSON_Set(root, "textures", jtex);

	JSON_Write(out, root, -1);
	JSON_Free(root);
	Mem_Free(pos);
	Mem_Free(nrm);
	Mem_Free(uv);
	Mem_Free(idx);
	Mem_Free(trs);
	Mem_Free(rest);
	Studio_Free(&st);
	return true;
}

bool BWM_ReadModelJson(const char *path_or_vfs, strbuf_t *json_out)
{
	size_t len = 0;
	uint8_t *d = (uint8_t *)load_vfs_or_os(path_or_vfs, &len);
	if (!d) {
		SB_Printf(json_out, "{\"ok\":false,\"error\":\"model not found: %s\"}", path_or_vfs ? path_or_vfs : "");
		return false;
	}
	bool ok = false;
	if (len >= 124 && !memcmp(d, "INTERQUAKEMODEL", 16))
		ok = decode_iqm_json(d, len, path_or_vfs, json_out);
	else if (len >= 244 && !memcmp(d, "IDST", 4) && rds32(d + 4) == 10)
		ok = decode_studio_json(d, len, path_or_vfs, json_out);
	else
		SB_Printf(json_out, "{\"ok\":false,\"error\":\"unsupported model format\"}");
	Mem_Free(d);
	return ok;
}

bool BWM_ResolveSceneJson(const char *text_or_path, const char *name, strbuf_t *json_out)
{
	scenefile_t *sf = NULL;
	if (text_or_path && (strchr(text_or_path, '{') != NULL)) {
		sf = Scene_Parse(text_or_path, name && *name ? name : "inline.scene");
	} else if (text_or_path && *text_or_path) {
		sf = Scene_Load(text_or_path);
		if (!sf) {
			char *txt = read_os_bytes(text_or_path, NULL);
			if (txt) {
				sf = Scene_Parse(txt, text_or_path);
				Mem_Free(txt);
			}
		}
	}
	if (!sf) {
		SB_AppendStr(json_out, "{\"ok\":false,\"error\":\"failed to load scene\"}");
		return false;
	}
	scene_prefabcache_t *pc = Scene_NewPrefabCache();
	scenefile_t *res = Scene_Resolve(sf, Scene_PrefabCacheLoad, pc);
	Scene_Write(res, json_out);
	Scene_Free(res);
	Scene_Free(sf);
	Scene_FreePrefabCache(pc);
	return true;
}

bool BWM_SceneToEntities(const char *text, const char *name, strbuf_t *ents_out)
{
	scenefile_t *sf = Scene_Parse(text ? text : "", name && *name ? name : "inline.scene");
	if (!sf)
		return false;
	scene_prefabcache_t *pc = Scene_NewPrefabCache();
	scenefile_t *res = Scene_Resolve(sf, Scene_PrefabCacheLoad, pc);
	scene_entinfo_t info;
	Scene_BuildEntities(res, NULL, ents_out, &info);
	Scene_Free(res);
	Scene_Free(sf);
	Scene_FreePrefabCache(pc);
	return true;
}

char *BWM_DispatchNativeCall(const char *cmd, const char *arg1, const char *arg2, const char *arg3)
{
	if (!bwm_common_inited)
		BWM_InitVFS(".", "");

	if (!cmd) cmd = "";
	if (!arg1) arg1 = "";
	if (!arg2) arg2 = "";
	if (!arg3) arg3 = "";

	if (!strcmp(cmd, "init_vfs")) {
		bool ok = BWM_InitVFS(arg1, arg2);
		strbuf_t sb = {0};
		SB_Printf(&sb, "{\"ok\":%s}", ok ? "true" : "false");
		return sb.data;
	}
	if (!strcmp(cmd, "list_games")) {
		strbuf_t sb = {0};
		BWM_ListGames(arg1, &sb);
		return sb.data;
	}
	if (!strcmp(cmd, "vfs_exists")) {
		bool ex = FS_FileExists(arg1);
		strbuf_t sb = {0};
		SB_Printf(&sb, "{\"ok\":true,\"exists\":%s}", ex ? "true" : "false");
		return sb.data;
	}
	if (!strcmp(cmd, "vfs_read_text")) {
		size_t len = 0;
		char *d = FS_LoadFile(arg1, &len);
		if (!d)
			return Mem_Strdup("");
		return d;
	}
	if (!strcmp(cmd, "resolve_scene")) {
		strbuf_t sb = {0};
		BWM_ResolveSceneJson(arg1, arg2, &sb);
		return sb.data ? sb.data : Mem_Strdup("");
	}
	if (!strcmp(cmd, "scene_to_entities")) {
		strbuf_t sb = {0};
		BWM_SceneToEntities(arg1, arg2, &sb);
		return sb.data ? sb.data : Mem_Strdup("");
	}
	if (!strcmp(cmd, "load_model")) {
		strbuf_t sb = {0};
		BWM_ReadModelJson(arg1, &sb);
		return sb.data ? sb.data : Mem_Strdup("{\"ok\":false}");
	}
	if (!strcmp(cmd, "bmap_op")) {
		return BMap_RunOpJson(arg1, arg2);
	}
	if (!strcmp(cmd, "bake_world")) {
		/* arg1 = bmap_json, arg2 = scene_json, arg3 = JSON { out_ftew, rtlights, opts } */
		char err[128] = {0};
		char out_ftew[512] = "";
		char rtlights[8192] = "";
		char opts_buf[2048] = "";
		if (*arg3) {
			json_t *j3 = JSON_Parse(arg3, err, sizeof(err));
			if (JSON_IsObject(j3)) {
				Str_Copy(out_ftew, JSON_GetString(j3, "out_ftew", ""), sizeof(out_ftew));
				Str_Copy(rtlights, JSON_GetString(j3, "rtlights", ""), sizeof(rtlights));
				const json_t *jo = JSON_Get(j3, "opts");
				if (JSON_IsObject(jo)) {
					strbuf_t osb = {0};
					JSON_Write(&osb, jo, -1);
					if (osb.data) Str_Copy(opts_buf, osb.data, sizeof(opts_buf));
					SB_Free(&osb);
				}
			}
			JSON_Free(j3);
		}
		return BWBake_RunJson(arg1, arg2, rtlights, out_ftew, opts_buf);
	}

	strbuf_t sb = {0};
	SB_Printf(&sb, "{\"ok\":false,\"error\":\"unknown command: %s\"}", cmd);
	return sb.data;
}
