/* Bulwark Editor - Model Skeleton / Hitbox / Attachment inspection,
 * .animgraph parser/serializer/ops, and live AnimGraph pose & CPU skinning.
 * ISC licence. */
#include "bw_animgraph.h"

#include "../thirdparty/bulwark-engine/src/common/animgraph.h"
#include "../thirdparty/bulwark-engine/src/common/fs.h"
#include "../thirdparty/bulwark-engine/src/common/json.h"
#include "../thirdparty/bulwark-engine/src/common/skel.h"
#include "../thirdparty/bulwark-engine/src/common/studio.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- low-level readers & file IO ------------------------------------------- */

static uint32_t ag_rdu32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static int32_t ag_rds32(const uint8_t *p) { return (int32_t)ag_rdu32(p); }
static int16_t ag_rds16(const uint8_t *p) { return (int16_t)(p[0] | (p[1] << 8)); }
static float ag_rdf32(const uint8_t *p)
{
	uint32_t u = ag_rdu32(p);
	float f;
	memcpy(&f, &u, 4);
	return f;
}

static char *ag_read_file(const char *path, size_t *out_len)
{
	if (!path || !*path)
		return NULL;
	char *d = FS_LoadFile(path, out_len);
	if (d)
		return d;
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
	if (out_len)
		*out_len = (size_t)n;
	return buf;
}

/* --- model asset container (IQM / Studio MDL / Synthetic) ------------------ */

typedef struct {
	int kind; /* 0 = synthetic/none, 1 = iqm, 2 = studio */
	skelmodel_t *skel;
	int numverts;
	float *rest_pos;       /* numverts * 3 */
	float *rest_nrm;       /* numverts * 3 */
	uint8_t (*blendidx)[4];/* iqm */
	float (*blendw)[4];    /* iqm */
	int *vbone;            /* studio */
	int *nbone;            /* studio */
	bool has_studio;
	studio_model_t st;
	uint8_t *raw_buf;
	size_t raw_size;
} bw_ag_asset_t;

static void asset_free(bw_ag_asset_t *a)
{
	if (!a)
		return;
	if (a->skel) {
		Mem_Free(a->skel->joints);
		Mem_Free(a->skel->base);
		Mem_Free(a->skel->baserel);
		Mem_Free(a->skel->invbind);
		Mem_Free(a->skel->frames);
		Mem_Free(a->skel->seqfirst);
		Mem_Free(a->skel->anims);
		Mem_Free(a->skel);
	}
	Mem_Free(a->rest_pos);
	Mem_Free(a->rest_nrm);
	Mem_Free(a->blendidx);
	Mem_Free(a->blendw);
	Mem_Free(a->vbone);
	Mem_Free(a->nbone);
	if (a->has_studio)
		Studio_Free(&a->st);
	Mem_Free(a->raw_buf);
	memset(a, 0, sizeof(*a));
}

static void asset_bind_pose(skelmodel_t *m)
{
	m->baserel = Mem_Alloc(sizeof(bonemat_t) * (size_t)BW_MAX(1, m->numjoints));
	m->invbind = Mem_Alloc(sizeof(bonemat_t) * (size_t)BW_MAX(1, m->numjoints));
	for (int j = 0; j < m->numjoints; j++)
		Bone_FromTRS(m->baserel[j], m->base + j * 10);
	Skel_ToAbsolute(m, m->baserel, m->invbind);
	for (int j = 0; j < m->numjoints; j++)
		Bone_Invert(m->invbind[j], m->invbind[j]);
}

static void apply_framegroups_sidecar(skelmodel_t *m, const char *model_path)
{
	if (!m || !model_path || !*model_path)
		return;
	char path[1200];
	snprintf(path, sizeof(path), "%s.framegroups", model_path);
	size_t len = 0;
	char *text = ag_read_file(path, &len);
	if (!text)
		return;
	framegroup_t *g = NULL;
	int n = 0, cap = 0;
	for (char *p = text; *p;) {
		char line[256];
		size_t l = 0;
		int first, cnt, loop = 1;
		float fps;
		while (*p && *p != '\n' && l < sizeof(line) - 1)
			line[l++] = *p++;
		line[l] = 0;
		if (*p)
			p++;
		if (sscanf(line, "%d %d %f %d", &first, &cnt, &fps, &loop) >= 3) {
			char *c = strstr(line, "//");
			if (n == cap) {
				cap = cap ? cap * 2 : 32;
				g = Mem_Realloc(g, sizeof(*g) * (size_t)cap);
			}
			memset(&g[n], 0, sizeof(g[n]));
			g[n].first = first;
			g[n].count = cnt > 0 ? cnt : 1;
			g[n].fps = fps > 0 ? fps : 10;
			g[n].loop = loop != 0;
			if (c) {
				c += 2;
				while (*c == ' ')
					c++;
				Str_Copy(g[n].name, c, sizeof(g[n].name));
			}
			n++;
		}
	}
	Mem_Free(text);
	if (g && n > 0) {
		Mem_Free(m->anims);
		m->anims = g;
		m->numanims = n;
	} else {
		Mem_Free(g);
	}
}

static bool asset_parse_iqm(bw_ag_asset_t *a, const uint8_t *d, size_t size, const char *path)
{
	if (size < 124 || memcmp(d, "INTERQUAKEMODEL", 16) || ag_rdu32(d + 16) != 2)
		return false;

	uint32_t num_text = ag_rdu32(d + 28), ofs_text = ag_rdu32(d + 32);
	uint32_t num_va = ag_rdu32(d + 44), num_verts = ag_rdu32(d + 48), ofs_va = ag_rdu32(d + 52);
	uint32_t num_joints = ag_rdu32(d + 68), ofs_joints = ag_rdu32(d + 72);
	uint32_t num_poses = ag_rdu32(d + 76), ofs_poses = ag_rdu32(d + 80);
	uint32_t num_anims = ag_rdu32(d + 84), ofs_anims = ag_rdu32(d + 88);
	uint32_t num_frames = ag_rdu32(d + 92), num_fchan = ag_rdu32(d + 96), ofs_frames = ag_rdu32(d + 100);

	if ((uint64_t)ofs_text + num_text > size ||
	    (uint64_t)ofs_va + (uint64_t)num_va * 20ull > size ||
	    num_verts > (1u << 20) || num_joints > 4096)
		return false;

	const char *text = (const char *)d + ofs_text;
#define IQM_STR(o) ((o) < num_text ? text + (o) : "")

	a->kind = 1;
	a->numverts = (int)num_verts;
	a->rest_pos = Mem_Alloc(sizeof(float) * 3 * (size_t)(num_verts + 1));
	a->rest_nrm = Mem_Alloc(sizeof(float) * 3 * (size_t)(num_verts + 1));
	a->blendidx = Mem_Alloc(sizeof(*a->blendidx) * (size_t)(num_verts + 1));
	a->blendw = Mem_Alloc(sizeof(*a->blendw) * (size_t)(num_verts + 1));
	for (uint32_t i = 0; i < num_verts; i++) {
		a->rest_nrm[i * 3 + 2] = 1.0f;
		a->blendw[i][0] = 1.0f;
	}

	for (uint32_t av = 0; av < num_va; av++) {
		const uint8_t *va_p = d + ofs_va + av * 20;
		uint32_t type = ag_rdu32(va_p), fmt = ag_rdu32(va_p + 8), comps = ag_rdu32(va_p + 12), ofs = ag_rdu32(va_p + 16);
		size_t elem = (fmt == 7) ? 4 : 1;
		if ((uint64_t)ofs + (uint64_t)num_verts * comps * elem > size)
			continue;
		for (uint32_t i = 0; i < num_verts; i++) {
			const uint8_t *src = d + ofs + (size_t)i * comps * elem;
			if (type == 0 && fmt == 7 && comps >= 3) {
				a->rest_pos[i * 3 + 0] = ag_rdf32(src);
				a->rest_pos[i * 3 + 1] = ag_rdf32(src + 4);
				a->rest_pos[i * 3 + 2] = ag_rdf32(src + 8);
			} else if (type == 2 && fmt == 7 && comps >= 3) {
				a->rest_nrm[i * 3 + 0] = ag_rdf32(src);
				a->rest_nrm[i * 3 + 1] = ag_rdf32(src + 4);
				a->rest_nrm[i * 3 + 2] = ag_rdf32(src + 8);
			} else if (type == 4 && fmt == 1 && comps >= 4) {
				for (int k = 0; k < 4; k++)
					a->blendidx[i][k] = (num_joints > 0 && src[k] < num_joints) ? src[k] : 0;
			} else if (type == 5 && (fmt == 1 || fmt == 7) && comps >= 4) {
				for (int k = 0; k < 4; k++)
					a->blendw[i][k] = (fmt == 1) ? ((float)src[k] / 255.0f) : ag_rdf32(src + k * 4);
			}
		}
	}

	skelmodel_t *m = Mem_Alloc(sizeof(*m));
	Str_Copy(m->name, path ? path : "model.iqm", sizeof(m->name));
	if (num_joints > 0 && (uint64_t)ofs_joints + (uint64_t)num_joints * 48ull <= size) {
		m->numjoints = (int)num_joints;
		m->joints = Mem_Alloc(sizeof(skeljoint_t) * (size_t)m->numjoints);
		m->base = Mem_Alloc(sizeof(float) * 10 * (size_t)m->numjoints);
		for (int j = 0; j < m->numjoints; j++) {
			const uint8_t *jp = d + ofs_joints + (size_t)j * 48;
			int parent = ag_rds32(jp + 4);
			Str_Copy(m->joints[j].name, IQM_STR(ag_rdu32(jp)), sizeof(m->joints[j].name));
			m->joints[j].parent = (parent >= 0 && parent < j) ? parent : -1;
			for (int k = 0; k < 10; k++)
				m->base[j * 10 + k] = ag_rdf32(jp + 8 + k * 4);
		}
		asset_bind_pose(m);
	} else {
		m->numjoints = 1;
		m->joints = Mem_Alloc(sizeof(skeljoint_t));
		Str_Copy(m->joints[0].name, "root", sizeof(m->joints[0].name));
		m->joints[0].parent = -1;
		m->base = Mem_Alloc(sizeof(float) * 10);
		m->base[6] = m->base[7] = m->base[8] = m->base[9] = 1.0f;
		asset_bind_pose(m);
	}

	if (num_joints > 0 && num_poses == num_joints && num_frames > 0 &&
	    (uint64_t)ofs_poses + (uint64_t)num_poses * 88ull <= size &&
	    (uint64_t)ofs_frames + (uint64_t)num_frames * num_fchan * 2ull <= size) {
		const uint8_t *fr = d + ofs_frames;
		const uint8_t *end = fr + (size_t)num_frames * num_fchan * 2;
		m->numframes = (int)num_frames;
		m->frames = Mem_Alloc(sizeof(float) * 10 * (size_t)m->numjoints * (size_t)m->numframes);
		for (int f = 0; f < m->numframes; f++) {
			for (int j = 0; j < m->numjoints; j++) {
				const uint8_t *pp = d + ofs_poses + (size_t)j * 88;
				uint32_t mask = ag_rdu32(pp + 4);
				float *out = m->frames + ((size_t)f * m->numjoints + j) * 10;
				for (int c = 0; c < 10; c++) {
					out[c] = ag_rdf32(pp + 8 + c * 4);
					if ((mask & (1u << c)) && fr + 2 <= end) {
						out[c] += (float)(fr[0] | (fr[1] << 8)) * ag_rdf32(pp + 48 + c * 4);
						fr += 2;
					}
				}
			}
		}
	}

	if (num_anims > 0 && (uint64_t)ofs_anims + (uint64_t)num_anims * 20ull <= size) {
		m->numanims = (int)num_anims;
		m->anims = Mem_Alloc(sizeof(framegroup_t) * (size_t)(m->numanims + 1));
		for (int i = 0; i < m->numanims; i++) {
			const uint8_t *an = d + ofs_anims + (size_t)i * 20;
			framegroup_t *g = &m->anims[i];
			Str_Copy(g->name, IQM_STR(ag_rdu32(an)), sizeof(g->name));
			g->first = (int)ag_rdu32(an + 4);
			g->count = BW_MAX(1, (int)ag_rdu32(an + 8));
			g->fps = ag_rdf32(an + 12) > 0.0f ? ag_rdf32(an + 12) : 10.0f;
			g->loop = (ag_rdu32(an + 16) & 1) != 0;
		}
	}

#undef IQM_STR
	apply_framegroups_sidecar(m, path);
	a->skel = m;
	return true;
}

static bool asset_parse_studio(bw_ag_asset_t *a, uint8_t *d, size_t size, const char *path)
{
	char err[256] = {0};
	if (!Studio_Parse(&a->st, d, size, err, sizeof(err)))
		return false;
	a->has_studio = true;
	a->kind = 2;
	a->raw_buf = d;
	a->raw_size = size;

	const studio_model_t *st = &a->st;
	skelmodel_t *m = Mem_Alloc(sizeof(*m));
	Str_Copy(m->name, path ? path : "model.mdl", sizeof(m->name));
	if (st->numbones > 0) {
		m->numjoints = st->numbones;
		m->joints = Mem_Alloc(sizeof(skeljoint_t) * (size_t)m->numjoints);
		m->base = Mem_Alloc(sizeof(float) * 10 * (size_t)m->numjoints);
		for (int j = 0; j < m->numjoints; j++) {
			Str_Copy(m->joints[j].name, st->bones[j].name, sizeof(m->joints[j].name));
			m->joints[j].parent = st->bones[j].parent;
		}
		Studio_RestPose(st, m->base);
		asset_bind_pose(m);
	} else {
		m->numjoints = 1;
		m->joints = Mem_Alloc(sizeof(skeljoint_t));
		Str_Copy(m->joints[0].name, "root", sizeof(m->joints[0].name));
		m->joints[0].parent = -1;
		m->base = Mem_Alloc(sizeof(float) * 10);
		m->base[6] = m->base[7] = m->base[8] = m->base[9] = 1.0f;
		asset_bind_pose(m);
	}

	int total = 0;
	for (int i = 0; i < st->numseqs; i++)
		total += BW_MAX(1, st->seqs[i].numframes);
	m->numframes = total;
	m->frames = Mem_Alloc(sizeof(float) * 10 * (size_t)m->numjoints * (size_t)BW_MAX(1, total));
	m->numanims = st->numseqs;
	m->anims = Mem_Alloc(sizeof(framegroup_t) * (size_t)(m->numanims + 1));
	total = 0;
	for (int i = 0; i < st->numseqs; i++) {
		const studio_seq_t *sq = &st->seqs[i];
		framegroup_t *g = &m->anims[i];
		int n = BW_MAX(1, sq->numframes);
		Str_Copy(g->name, sq->label, sizeof(g->name));
		g->first = total;
		g->count = n;
		g->fps = sq->fps > 0.0f ? sq->fps : 10.0f;
		g->loop = (sq->flags & STUDIO_LOOPING) != 0;
		for (int f = 0; f < n; f++) {
			float *out = m->frames + ((size_t)(total + f) * m->numjoints) * 10;
			if (!Studio_DecodeFrame(st, i, 0, f, out))
				Studio_RestPose(st, out);
		}
		total += n;
	}
	apply_framegroups_sidecar(m, path);
	a->skel = m;

	/* Extract rest-pose vertices and per-vertex bone indices in exact decode_studio_json order */
	int maxverts = 0;
	for (int b = 0; b < st->numbodyparts; b++) {
		if (st->bodyparts[b].nummodels <= 0) continue;
		const studio_submodel_t *sm = &st->bodyparts[b].models[0];
		for (int k = 0; k < sm->nummeshes; k++) {
			int tc = Studio_CountTris(st, &sm->meshes[k], sm->numverts, sm->numnorms);
			if (tc > 0) maxverts += tc * 3;
		}
	}
	if (maxverts > 0) {
		a->rest_pos = Mem_Alloc(sizeof(float) * 3 * (size_t)maxverts);
		a->rest_nrm = Mem_Alloc(sizeof(float) * 3 * (size_t)maxverts);
		a->vbone = Mem_Alloc(sizeof(int) * (size_t)maxverts);
		a->nbone = Mem_Alloc(sizeof(int) * (size_t)maxverts);
		int nv = 0;
		for (int b = 0; b < st->numbodyparts; b++) {
			if (st->bodyparts[b].nummodels <= 0) continue;
			const studio_submodel_t *sm = &st->bodyparts[b].models[0];
			for (int k = 0; k < sm->nummeshes; k++) {
				const studio_mesh_t *me = &sm->meshes[k];
				const uint8_t *p = me->cmds;
				for (;;) {
					if (p + 2 > me->cmdslimit) break;
					int n = ag_rds16(p);
					p += 2;
					if (!n) break;
					n = abs(n);
					if (p + (size_t)n * 8 > me->cmdslimit) break;
					for (int i = 0; i < n && nv < maxverts; i++, p += 8) {
						int vi = ag_rds16(p), ni = ag_rds16(p + 2);
						if (vi < 0 || vi >= sm->numverts) vi = 0;
						if (ni < 0 || ni >= sm->numnorms) ni = 0;
						a->vbone[nv] = sm->vertbone[vi];
						a->nbone[nv] = sm->normbone[ni];
						for (int c = 0; c < 3; c++) {
							a->rest_pos[nv * 3 + c] = ag_rdf32(sm->verts + vi * 12 + c * 4);
							a->rest_nrm[nv * 3 + c] = ag_rdf32(sm->norms + ni * 12 + c * 4);
						}
						nv++;
					}
				}
			}
		}
		a->numverts = nv;
	}
	return true;
}

static void add_synth_joint(skelmodel_t *m, const char *name, int max_j)
{
	if (!name || !*name)
		return;
	for (int i = 0; i < m->numjoints; i++)
		if (!Str_ICmp(m->joints[i].name, name))
			return;
	if (m->numjoints >= max_j)
		return;
	int j = m->numjoints++;
	Str_Copy(m->joints[j].name, name, sizeof(m->joints[0].name));
	m->joints[j].parent = (j == 0) ? -1 : 0;
}

static void add_synth_anim(skelmodel_t *m, const char *name, int max_a)
{
	if (!name || !*name)
		return;
	for (int i = 0; i < m->numanims; i++)
		if (!Str_ICmp(m->anims[i].name, name))
			return;
	if (m->numanims >= max_a)
		return;
	int a = m->numanims++;
	Str_Copy(m->anims[a].name, name, sizeof(m->anims[0].name));
	m->anims[a].first = 0;
	m->anims[a].count = 10;
	m->anims[a].fps = 10.0f;
	m->anims[a].loop = true;
}

static void asset_build_synthetic(bw_ag_asset_t *a, const char *ag_text)
{
	skelmodel_t *m = Mem_Alloc(sizeof(*m));
	Str_Copy(m->name, "synthetic.iqm", sizeof(m->name));
	m->joints = Mem_Alloc(sizeof(skeljoint_t) * 128);
	m->anims = Mem_Alloc(sizeof(framegroup_t) * 128);
	add_synth_joint(m, "root", 128);

	if (ag_text && *ag_text) {
		char tok[128];
		const char *p = ag_text;
		while ((p = COM_Parse(p, tok, sizeof(tok)))) {
			if (!Str_ICmp(tok, "mask")) {
				char id[64], mode[64], b1[64], b2[64];
				p = COM_Parse(p, id, sizeof(id));
				p = p ? COM_Parse(p, mode, sizeof(mode)) : NULL;
				if (!p) break;
				if (!Str_ICmp(mode, "subtree")) {
					p = COM_Parse(p, b1, sizeof(b1));
					if (p) add_synth_joint(m, b1, 128);
				} else if (!Str_ICmp(mode, "invert")) {
					p = COM_Parse(p, b1, sizeof(b1));
				} else if (!Str_ICmp(mode, "range")) {
					p = COM_Parse(p, b1, sizeof(b1));
					p = p ? COM_Parse(p, b2, sizeof(b2)) : NULL;
					if (p) {
						add_synth_joint(m, b1, 128);
						add_synth_joint(m, b2, 128);
					}
				} else {
					p = COM_Parse(p, b2, sizeof(b2));
					add_synth_joint(m, mode, 128);
					if (p) add_synth_joint(m, b2, 128);
				}
			} else if (!Str_ICmp(tok, "clip")) {
				char id[64], anim[64];
				p = COM_Parse(p, id, sizeof(id));
				p = p ? COM_Parse(p, anim, sizeof(anim)) : NULL;
				if (!p) break;
				add_synth_anim(m, anim, 128);
			} else if (!Str_ICmp(tok, "bone")) {
				char jn[64], deg[32];
				p = COM_Parse(p, jn, sizeof(jn));
				p = p ? COM_Parse(p, deg, sizeof(deg)) : NULL;
				if (!p) break;
				add_synth_joint(m, jn, 128);
			}
		}
	}
	if (m->numanims == 0)
		add_synth_anim(m, "idle", 128);

	m->base = Mem_Alloc(sizeof(float) * 10 * (size_t)BW_MAX(1, m->numjoints));
	for (int j = 0; j < m->numjoints; j++) {
		m->base[j * 10 + 1] = 0.0f;
		m->base[j * 10 + 2] = (float)j * 12.0f;
		m->base[j * 10 + 6] = 1.0f;
		m->base[j * 10 + 7] = m->base[j * 10 + 8] = m->base[j * 10 + 9] = 1.0f;
	}
	asset_bind_pose(m);
	a->kind = 0;
	a->skel = m;
}

static bool asset_load(const char *model_path, const char *ag_text, bw_ag_asset_t *out)
{
	memset(out, 0, sizeof(*out));
	if (model_path && *model_path) {
		size_t sz = 0;
		uint8_t *d = (uint8_t *)ag_read_file(model_path, &sz);
		if (d) {
			if (sz >= 124 && !memcmp(d, "INTERQUAKEMODEL", 16) && ag_rdu32(d + 16) == 2) {
				bool ok = asset_parse_iqm(out, d, sz, model_path);
				Mem_Free(d);
				if (ok) return true;
				asset_free(out);
			} else if (sz >= 244 && !memcmp(d, "IDST", 4) && ag_rds32(d + 4) == 10) {
				if (asset_parse_studio(out, d, sz, model_path))
					return true;
				Mem_Free(d);
				asset_free(out);
			} else {
				Mem_Free(d);
			}
		}
	}
	asset_build_synthetic(out, ag_text);
	return true;
}

/* --- .animgraph structured JSON parser & canonical serializer -------------- */

static bool ag_is_number(const char *s)
{
	char *end;
	if (!s || !*s)
		return false;
	(void)strtod(s, &end);
	return end != s && *end == 0;
}

static const char *ag_sameline(const char *p, char *tok, size_t size)
{
	const char *s = p;
	if (!s)
		return NULL;
	while (*s) {
		if (*s == '\n' || *s == '\r')
			return NULL;
		if ((unsigned char)*s <= ' ') {
			s++;
			continue;
		}
		if (s[0] == '/' && s[1] == '/')
			return NULL;
		if (s[0] == '/' && s[1] == '*') {
			s += 2;
			while (*s && !(s[0] == '*' && s[1] == '/')) {
				if (*s == '\n')
					return NULL;
				s++;
			}
			if (*s)
				s += 2;
			continue;
		}
		if (*s == '}')
			return NULL;
		break;
	}
	if (!*s)
		return NULL;
	return COM_Parse(s, tok, size);
}

static void append_unique_str(json_t *arr, const char *s)
{
	if (!s || !*s)
		return;
	JSON_FOREACH(it, arr) {
		if (JSON_IsString(it) && it->str && !Str_ICmp(it->str, s))
			return;
	}
	JSON_Append(arr, JSON_NewString(s));
}

static const char *parse_weight_json(const char *p, json_t *obj, json_t *params_arr)
{
	char tok[64], tmin[64], tmax[64];
	const char *np;
	if (!(p = COM_Parse(p, tok, sizeof(tok)))) {
		JSON_SetString(obj, "param", "");
		JSON_SetNumber(obj, "value", 0.0);
		return NULL;
	}
	if (ag_is_number(tok)) {
		JSON_SetString(obj, "param", "");
		JSON_SetNumber(obj, "value", atof(tok));
		return p;
	}
	JSON_SetString(obj, "param", tok);
	append_unique_str(params_arr, tok);
	if ((np = ag_sameline(p, tmin, sizeof(tmin))) && ag_is_number(tmin)) {
		const char *np2 = ag_sameline(np, tmax, sizeof(tmax));
		if (np2 && ag_is_number(tmax)) {
			JSON_SetBool(obj, "has_range", true);
			JSON_SetNumber(obj, "min", atof(tmin));
			JSON_SetNumber(obj, "max", atof(tmax));
			return np2;
		}
	}
	JSON_SetBool(obj, "has_range", false);
	return p;
}

static bool is_cond_op(const char *s)
{
	return !strcmp(s, ">") || !strcmp(s, ">=") || !strcmp(s, "<") ||
	       !strcmp(s, "<=") || !strcmp(s, "==") || !strcmp(s, "!=");
}

static json_t *parse_script_tree(const char *ag_text, char *err, size_t errlen)
{
	if (!ag_text || !*ag_text) {
		snprintf(err, errlen, "empty animgraph text");
		return NULL;
	}
	char tok[128];
	const char *p = ag_text;
	if (!(p = COM_Parse(p, tok, sizeof(tok))) || Str_ICmp(tok, "animgraph") ||
	    !(p = COM_Parse(p, tok, sizeof(tok))) || strcmp(tok, "{")) {
		snprintf(err, errlen, "expected animgraph { ... }");
		return NULL;
	}

	json_t *root = JSON_New(JSON_OBJECT);
	json_t *masks = JSON_New(JSON_ARRAY);
	json_t *nodes = JSON_New(JSON_ARRAY);
	json_t *params = JSON_New(JSON_ARRAY);
	json_t *triggers = JSON_New(JSON_ARRAY);
	char output[64] = "";

	while ((p = COM_Parse(p, tok, sizeof(tok))) && strcmp(tok, "}")) {
		if (!Str_ICmp(tok, "mask")) {
			char id[64], mode[64], a[64] = "", b[64] = "";
			if (!(p = COM_Parse(p, id, sizeof(id))) || !(p = COM_Parse(p, mode, sizeof(mode))))
				break;
			json_t *jm = JSON_New(JSON_OBJECT);
			JSON_SetString(jm, "id", id);
			if (!Str_ICmp(mode, "subtree") || !Str_ICmp(mode, "invert")) {
				if ((p = COM_Parse(p, a, sizeof(a)))) {}
				JSON_SetString(jm, "mode", !Str_ICmp(mode, "subtree") ? "subtree" : "invert");
				JSON_SetString(jm, "bone_a", a);
			} else if (!Str_ICmp(mode, "range")) {
				if ((p = COM_Parse(p, a, sizeof(a))) && (p = COM_Parse(p, b, sizeof(b)))) {}
				JSON_SetString(jm, "mode", "range");
				JSON_SetString(jm, "bone_a", a);
				JSON_SetString(jm, "bone_b", b);
			} else {
				if ((p = COM_Parse(p, b, sizeof(b)))) {}
				JSON_SetString(jm, "mode", "range");
				JSON_SetString(jm, "bone_a", mode);
				JSON_SetString(jm, "bone_b", b);
			}
			JSON_Append(masks, jm);
		} else if (!Str_ICmp(tok, "clip")) {
			char id[64], anim[64], opt[64];
			const char *np;
			if (!(p = COM_Parse(p, id, sizeof(id))) || !(p = COM_Parse(p, anim, sizeof(anim))))
				break;
			json_t *jn = JSON_New(JSON_OBJECT);
			JSON_SetString(jn, "id", id);
			JSON_SetString(jn, "type", "clip");
			JSON_SetString(jn, "anim", anim);
			JSON_SetString(jn, "loop_mode", "auto");
			JSON_SetBool(jn, "has_time", false);
			JSON_SetNumber(jn, "fixed_time", 0.0);
			JSON_SetNumber(jn, "rate", 1.0);
			while ((np = ag_sameline(p, opt, sizeof(opt)))) {
				p = np;
				if (!Str_ICmp(opt, "loop")) {
					JSON_SetString(jn, "loop_mode", "loop");
				} else if (!Str_ICmp(opt, "oneshot") || !Str_ICmp(opt, "clamp")) {
					JSON_SetString(jn, "loop_mode", "oneshot");
				} else if (!Str_ICmp(opt, "time")) {
					char v[32];
					if ((np = ag_sameline(p, v, sizeof(v)))) {
						p = np;
						JSON_SetBool(jn, "has_time", true);
						JSON_SetNumber(jn, "fixed_time", atof(v));
					}
				} else if (!Str_ICmp(opt, "rate")) {
					char v[32];
					if ((np = ag_sameline(p, v, sizeof(v)))) {
						p = np;
						JSON_SetNumber(jn, "rate", atof(v));
					}
				} else if (ag_is_number(opt)) {
					JSON_SetBool(jn, "has_time", true);
					JSON_SetNumber(jn, "fixed_time", atof(opt));
				}
			}
			JSON_Append(nodes, jn);
		} else if (!Str_ICmp(tok, "blend")) {
			char id[64], na[64], nb[64];
			if (!(p = COM_Parse(p, id, sizeof(id))) || !(p = COM_Parse(p, na, sizeof(na))) ||
			    !(p = COM_Parse(p, nb, sizeof(nb))))
				break;
			json_t *jn = JSON_New(JSON_OBJECT);
			JSON_SetString(jn, "id", id);
			JSON_SetString(jn, "type", "blend");
			JSON_SetString(jn, "a", na);
			JSON_SetString(jn, "b", nb);
			p = parse_weight_json(p, jn, params);
			JSON_Append(nodes, jn);
		} else if (!Str_ICmp(tok, "blend2d")) {
			char id[64], px[64], py[64], btok[64];
			if (!(p = COM_Parse(p, id, sizeof(id))) || !(p = COM_Parse(p, px, sizeof(px))) ||
			    !(p = COM_Parse(p, py, sizeof(py))) || !(p = COM_Parse(p, btok, sizeof(btok))) ||
			    strcmp(btok, "{"))
				break;
			append_unique_str(params, px);
			append_unique_str(params, py);
			json_t *jn = JSON_New(JSON_OBJECT);
			JSON_SetString(jn, "id", id);
			JSON_SetString(jn, "type", "blend2d");
			JSON_SetString(jn, "param_x", px);
			JSON_SetString(jn, "param_y", py);
			json_t *samples = JSON_New(JSON_ARRAY);
			while ((p = COM_Parse(p, btok, sizeof(btok))) && strcmp(btok, "}")) {
				if (!Str_ICmp(btok, "sample")) {
					char sx[32], sy[32], sn[64];
					if (!(p = COM_Parse(p, sx, sizeof(sx))) || !(p = COM_Parse(p, sy, sizeof(sy))) ||
					    !(p = COM_Parse(p, sn, sizeof(sn))))
						break;
					json_t *js = JSON_New(JSON_OBJECT);
					JSON_SetNumber(js, "x", atof(sx));
					JSON_SetNumber(js, "y", atof(sy));
					JSON_SetString(js, "node", sn);
					JSON_Append(samples, js);
				}
			}
			JSON_Set(jn, "samples", samples);
			JSON_Append(nodes, jn);
		} else if (!Str_ICmp(tok, "statemachine")) {
			char id[64], btok[64];
			if (!(p = COM_Parse(p, id, sizeof(id))) || !(p = COM_Parse(p, btok, sizeof(btok))) ||
			    strcmp(btok, "{"))
				break;
			json_t *jn = JSON_New(JSON_OBJECT);
			JSON_SetString(jn, "id", id);
			JSON_SetString(jn, "type", "statemachine");
			json_t *states = JSON_New(JSON_ARRAY);
			json_t *trans = JSON_New(JSON_ARRAY);
			while ((p = COM_Parse(p, btok, sizeof(btok))) && strcmp(btok, "}")) {
				if (!Str_ICmp(btok, "state")) {
					char sname[64], snode[64], opt[32];
					const char *np;
					if (!(p = COM_Parse(p, sname, sizeof(sname))) || !(p = COM_Parse(p, snode, sizeof(snode))))
						break;
					json_t *js = JSON_New(JSON_OBJECT);
					JSON_SetString(js, "name", sname);
					JSON_SetString(js, "node", snode);
					double fade = 0.15;
					while ((np = ag_sameline(p, opt, sizeof(opt)))) {
						p = np;
						if (!Str_ICmp(opt, "fade")) {
							char fv[32];
							if ((np = ag_sameline(p, fv, sizeof(fv)))) {
								p = np;
								fade = atof(fv);
							}
						}
					}
					JSON_SetNumber(js, "fade", fade);
					JSON_Append(states, js);
				} else if (!Str_ICmp(btok, "transition")) {
					char sfrom[64], sto[64], ct[64];
					const char *np;
					if (!(p = COM_Parse(p, sfrom, sizeof(sfrom))) || !(p = COM_Parse(p, sto, sizeof(sto))))
						break;
					strbuf_t cond_sb = {0};
					double fade = -1.0;
					while ((np = ag_sameline(p, ct, sizeof(ct)))) {
						p = np;
						if (!strcmp(ct, "&&")) {
							continue;
						} else if (!Str_ICmp(ct, "fade")) {
							char fv[32];
							if ((np = ag_sameline(p, fv, sizeof(fv)))) {
								p = np;
								fade = atof(fv);
							}
						} else if (!Str_ICmp(ct, "done")) {
							if (cond_sb.len > 0) SB_AppendStr(&cond_sb, " && ");
							SB_AppendStr(&cond_sb, "done");
						} else if (!Str_ICmp(ct, "trigger")) {
							char tn[64];
							if ((np = ag_sameline(p, tn, sizeof(tn)))) {
								p = np;
								append_unique_str(triggers, tn);
								if (cond_sb.len > 0) SB_AppendStr(&cond_sb, " && ");
								SB_Printf(&cond_sb, "trigger %s", tn);
							}
						} else {
							char opstr[16], valstr[32];
							if ((np = ag_sameline(p, opstr, sizeof(opstr))) && is_cond_op(opstr)) {
								p = np;
								if ((np = ag_sameline(p, valstr, sizeof(valstr)))) {
									p = np;
									append_unique_str(params, ct);
									if (cond_sb.len > 0) SB_AppendStr(&cond_sb, " && ");
									SB_Printf(&cond_sb, "%s %s %s", ct, opstr, valstr);
								}
							}
						}
					}
					json_t *jt = JSON_New(JSON_OBJECT);
					JSON_SetString(jt, "from", sfrom);
					JSON_SetString(jt, "to", sto);
					JSON_SetString(jt, "cond", cond_sb.data ? cond_sb.data : "");
					JSON_SetNumber(jt, "fade", fade);
					SB_Free(&cond_sb);
					JSON_Append(trans, jt);
				}
			}
			JSON_Set(jn, "states", states);
			JSON_Set(jn, "transitions", trans);
			JSON_Append(nodes, jn);
		} else if (!Str_ICmp(tok, "layer")) {
			char id[64], base[64], ov[64], mk[64];
			if (!(p = COM_Parse(p, id, sizeof(id))) || !(p = COM_Parse(p, base, sizeof(base))) ||
			    !(p = COM_Parse(p, ov, sizeof(ov))) || !(p = COM_Parse(p, mk, sizeof(mk))))
				break;
			json_t *jn = JSON_New(JSON_OBJECT);
			JSON_SetString(jn, "id", id);
			JSON_SetString(jn, "type", "layer");
			JSON_SetString(jn, "base", base);
			JSON_SetString(jn, "overlay", ov);
			JSON_SetString(jn, "mask", mk);
			p = parse_weight_json(p, jn, params);
			JSON_Append(nodes, jn);
		} else if (!Str_ICmp(tok, "additive")) {
			char id[64], base[64], add[64], ref[64], opt[32];
			const char *np;
			if (!(p = COM_Parse(p, id, sizeof(id))) || !(p = COM_Parse(p, base, sizeof(base))) ||
			    !(p = COM_Parse(p, add, sizeof(add))) || !(p = COM_Parse(p, ref, sizeof(ref))))
				break;
			json_t *jn = JSON_New(JSON_OBJECT);
			JSON_SetString(jn, "id", id);
			JSON_SetString(jn, "type", "additive");
			JSON_SetString(jn, "base", base);
			JSON_SetString(jn, "add", add);
			JSON_SetString(jn, "ref", ref);
			p = parse_weight_json(p, jn, params);
			char mk[64] = "";
			while ((np = ag_sameline(p, opt, sizeof(opt)))) {
				p = np;
				if (!Str_ICmp(opt, "mask")) {
					char mv[64];
					if ((np = ag_sameline(p, mv, sizeof(mv)))) {
						p = np;
						Str_Copy(mk, mv, sizeof(mk));
					}
				}
			}
			JSON_SetString(jn, "mask", mk);
			JSON_Append(nodes, jn);
		} else if (!Str_ICmp(tok, "action")) {
			char id[64], base[64], btok[64];
			if (!(p = COM_Parse(p, id, sizeof(id))) || !(p = COM_Parse(p, base, sizeof(base))) ||
			    !(p = COM_Parse(p, btok, sizeof(btok))) || strcmp(btok, "{"))
				break;
			json_t *jn = JSON_New(JSON_OBJECT);
			JSON_SetString(jn, "id", id);
			JSON_SetString(jn, "type", "action");
			JSON_SetString(jn, "base", base);
			json_t *rules = JSON_New(JSON_ARRAY);
			while ((p = COM_Parse(p, btok, sizeof(btok))) && strcmp(btok, "}")) {
				if (!Str_ICmp(btok, "on")) {
					char tname[64], cname[64], opt[32];
					const char *np;
					if (!(p = COM_Parse(p, tname, sizeof(tname))) || !(p = COM_Parse(p, cname, sizeof(cname))))
						break;
					append_unique_str(triggers, tname);
					json_t *jr = JSON_New(JSON_OBJECT);
					JSON_SetString(jr, "trigger", tname);
					JSON_SetString(jr, "clip", cname);
					JSON_SetString(jr, "mask", "");
					JSON_SetString(jr, "additive", "");
					JSON_SetNumber(jr, "start", 0.0);
					JSON_SetNumber(jr, "end", -1.0);
					JSON_SetNumber(jr, "yaw", 0.0);
					JSON_SetNumber(jr, "fadein", 0.06);
					JSON_SetNumber(jr, "fadeout", 0.12);
					JSON_SetNumber(jr, "rate", 1.0);
					JSON_SetNumber(jr, "weight", 1.0);
					while ((np = ag_sameline(p, opt, sizeof(opt)))) {
						p = np;
						char v[64];
						if (!Str_ICmp(opt, "mask") && (np = ag_sameline(p, v, sizeof(v)))) {
							p = np; JSON_SetString(jr, "mask", v);
						} else if (!Str_ICmp(opt, "additive") && (np = ag_sameline(p, v, sizeof(v)))) {
							p = np; JSON_SetString(jr, "additive", v);
						} else if (!Str_ICmp(opt, "start") && (np = ag_sameline(p, v, sizeof(v)))) {
							p = np; JSON_SetNumber(jr, "start", atof(v));
						} else if (!Str_ICmp(opt, "end") && (np = ag_sameline(p, v, sizeof(v)))) {
							p = np; JSON_SetNumber(jr, "end", atof(v));
						} else if (!Str_ICmp(opt, "yaw") && (np = ag_sameline(p, v, sizeof(v)))) {
							p = np; JSON_SetNumber(jr, "yaw", atof(v));
						} else if (!Str_ICmp(opt, "fadein") && (np = ag_sameline(p, v, sizeof(v)))) {
							p = np; JSON_SetNumber(jr, "fadein", atof(v));
						} else if (!Str_ICmp(opt, "fadeout") && (np = ag_sameline(p, v, sizeof(v)))) {
							p = np; JSON_SetNumber(jr, "fadeout", atof(v));
						} else if (!Str_ICmp(opt, "rate") && (np = ag_sameline(p, v, sizeof(v)))) {
							p = np; JSON_SetNumber(jr, "rate", atof(v));
						} else if (!Str_ICmp(opt, "weight") && (np = ag_sameline(p, v, sizeof(v)))) {
							p = np; JSON_SetNumber(jr, "weight", atof(v));
						}
					}
					JSON_Append(rules, jr);
				}
			}
			JSON_Set(jn, "rules", rules);
			JSON_Append(nodes, jn);
		} else if (!Str_ICmp(tok, "aimoffset")) {
			char id[64], base[64], pname[64], ax[32], ay[32], az[32], btok[64];
			if (!(p = COM_Parse(p, id, sizeof(id))) || !(p = COM_Parse(p, base, sizeof(base))) ||
			    !(p = COM_Parse(p, pname, sizeof(pname))) || !(p = COM_Parse(p, ax, sizeof(ax))) ||
			    !(p = COM_Parse(p, ay, sizeof(ay))) || !(p = COM_Parse(p, az, sizeof(az))) ||
			    !(p = COM_Parse(p, btok, sizeof(btok))) || strcmp(btok, "{"))
				break;
			append_unique_str(params, pname);
			json_t *jn = JSON_New(JSON_OBJECT);
			JSON_SetString(jn, "id", id);
			JSON_SetString(jn, "type", "aimoffset");
			JSON_SetString(jn, "base", base);
			JSON_SetString(jn, "param", pname);
			json_t *axis = JSON_New(JSON_ARRAY);
			JSON_Append(axis, JSON_NewNumber(atof(ax)));
			JSON_Append(axis, JSON_NewNumber(atof(ay)));
			JSON_Append(axis, JSON_NewNumber(atof(az)));
			JSON_Set(jn, "axis", axis);
			json_t *bones = JSON_New(JSON_ARRAY);
			while ((p = COM_Parse(p, btok, sizeof(btok))) && strcmp(btok, "}")) {
				if (!Str_ICmp(btok, "bone")) {
					char jn_s[64], deg[32];
					if (!(p = COM_Parse(p, jn_s, sizeof(jn_s))) || !(p = COM_Parse(p, deg, sizeof(deg))))
						break;
					json_t *jb = JSON_New(JSON_OBJECT);
					JSON_SetString(jb, "joint", jn_s);
					JSON_SetNumber(jb, "deg", atof(deg));
					JSON_Append(bones, jb);
				}
			}
			JSON_Set(jn, "bones", bones);
			JSON_Append(nodes, jn);
		} else if (!Str_ICmp(tok, "output")) {
			if (!(p = COM_Parse(p, output, sizeof(output))))
				break;
		} else {
			snprintf(err, errlen, "unknown directive '%s'", tok);
			JSON_Free(root);
			JSON_Free(masks);
			JSON_Free(nodes);
			JSON_Free(params);
			JSON_Free(triggers);
			return NULL;
		}
	}

	if (!output[0] && nodes->count > 0) {
		json_t *last = nodes->last;
		if (last) Str_Copy(output, JSON_GetString(last, "id", ""), sizeof(output));
	}

	JSON_SetBool(root, "ok", true);
	JSON_SetString(root, "output", output);
	JSON_Set(root, "params", params);
	JSON_Set(root, "triggers", triggers);
	JSON_Set(root, "masks", masks);
	JSON_Set(root, "nodes", nodes);
	return root;
}

static void write_weight_str(strbuf_t *sb, const json_t *obj)
{
	const char *param = JSON_GetString(obj, "param", "");
	if (param && *param) {
		SB_Printf(sb, " %s", param);
		if (JSON_GetBool(obj, "has_range", false)) {
			SB_Printf(sb, " %g %g",
			          JSON_GetNumber(obj, "min", 0.0),
			          JSON_GetNumber(obj, "max", 1.0));
		}
	} else {
		SB_Printf(sb, " %g", JSON_GetNumber(obj, "value", 0.5));
	}
}

static void write_tok_q(strbuf_t *sb, const char *s)
{
	if (!s || !*s) {
		SB_AppendStr(sb, "\"\"");
		return;
	}
	bool need_q = false;
	for (const char *p = s; *p; p++) {
		if (*p == ' ' || *p == '\t' || *p == '{' || *p == '}' || *p == '"') {
			need_q = true;
			break;
		}
	}
	if (need_q)
		SB_Printf(sb, "\"%s\"", s);
	else
		SB_AppendStr(sb, s);
}

static void write_ag_text(const json_t *root, strbuf_t *out)
{
	SB_AppendStr(out, "animgraph {\n");

	const json_t *masks = JSON_Get(root, "masks");
	JSON_FOREACH(jm, masks) {
		const char *id = JSON_GetString(jm, "id", "");
		const char *mode = JSON_GetString(jm, "mode", "subtree");
		const char *ba = JSON_GetString(jm, "bone_a", "");
		const char *bb = JSON_GetString(jm, "bone_b", "");
		SB_AppendStr(out, "\tmask ");
		write_tok_q(out, id);
		SB_Printf(out, " %s ", mode);
		write_tok_q(out, ba);
		if (!Str_ICmp(mode, "range") && bb[0]) {
			SB_AppendStr(out, " ");
			write_tok_q(out, bb);
		}
		SB_AppendStr(out, "\n");
	}

	const json_t *nodes = JSON_Get(root, "nodes");
	JSON_FOREACH(jn, nodes) {
		const char *id = JSON_GetString(jn, "id", "");
		const char *type = JSON_GetString(jn, "type", "");
		if (!Str_ICmp(type, "clip")) {
			const char *anim = JSON_GetString(jn, "anim", "idle");
			const char *lm = JSON_GetString(jn, "loop_mode", "auto");
			double rate = JSON_GetNumber(jn, "rate", 1.0);
			bool ht = JSON_GetBool(jn, "has_time", false);
			double ft = JSON_GetNumber(jn, "fixed_time", 0.0);
			SB_AppendStr(out, "\tclip ");
			write_tok_q(out, id);
			SB_AppendStr(out, " ");
			write_tok_q(out, anim);
			if (!Str_ICmp(lm, "loop")) SB_AppendStr(out, " loop");
			else if (!Str_ICmp(lm, "oneshot") || !Str_ICmp(lm, "clamp")) SB_AppendStr(out, " oneshot");
			if (fabs(rate - 1.0) > 1e-4) SB_Printf(out, " rate %g", rate);
			if (ht) SB_Printf(out, " time %g", ft);
			SB_AppendStr(out, "\n");
		} else if (!Str_ICmp(type, "blend")) {
			SB_AppendStr(out, "\tblend ");
			write_tok_q(out, id);
			SB_AppendStr(out, " ");
			write_tok_q(out, JSON_GetString(jn, "a", ""));
			SB_AppendStr(out, " ");
			write_tok_q(out, JSON_GetString(jn, "b", ""));
			write_weight_str(out, jn);
			SB_AppendStr(out, "\n");
		} else if (!Str_ICmp(type, "blend2d")) {
			SB_AppendStr(out, "\tblend2d ");
			write_tok_q(out, id);
			SB_Printf(out, " %s %s {\n",
			          JSON_GetString(jn, "param_x", "move_x"),
			          JSON_GetString(jn, "param_y", "move_y"));
			const json_t *samples = JSON_Get(jn, "samples");
			JSON_FOREACH(js, samples) {
				SB_Printf(out, "\t\tsample %g %g ",
				          JSON_GetNumber(js, "x", 0.0),
				          JSON_GetNumber(js, "y", 0.0));
				write_tok_q(out, JSON_GetString(js, "node", ""));
				SB_AppendStr(out, "\n");
			}
			SB_AppendStr(out, "\t}\n");
		} else if (!Str_ICmp(type, "statemachine")) {
			SB_AppendStr(out, "\tstatemachine ");
			write_tok_q(out, id);
			SB_AppendStr(out, " {\n");
			const json_t *states = JSON_Get(jn, "states");
			JSON_FOREACH(js, states) {
				SB_AppendStr(out, "\t\tstate ");
				write_tok_q(out, JSON_GetString(js, "name", ""));
				SB_AppendStr(out, " ");
				write_tok_q(out, JSON_GetString(js, "node", ""));
				double fade = JSON_GetNumber(js, "fade", 0.15);
				if (fabs(fade - 0.15) > 1e-4)
					SB_Printf(out, " fade %g", fade);
				SB_AppendStr(out, "\n");
			}
			const json_t *trans = JSON_Get(jn, "transitions");
			JSON_FOREACH(jt, trans) {
				const char *cond = JSON_GetString(jt, "cond", "");
				double fade = JSON_GetNumber(jt, "fade", -1.0);
				SB_AppendStr(out, "\t\ttransition ");
				write_tok_q(out, JSON_GetString(jt, "from", "*"));
				SB_AppendStr(out, " ");
				write_tok_q(out, JSON_GetString(jt, "to", ""));
				if (cond && *cond)
					SB_Printf(out, " %s", cond);
				if (fade >= 0.0)
					SB_Printf(out, " fade %g", fade);
				SB_AppendStr(out, "\n");
			}
			SB_AppendStr(out, "\t}\n");
		} else if (!Str_ICmp(type, "layer")) {
			SB_AppendStr(out, "\tlayer ");
			write_tok_q(out, id);
			SB_AppendStr(out, " ");
			write_tok_q(out, JSON_GetString(jn, "base", ""));
			SB_AppendStr(out, " ");
			write_tok_q(out, JSON_GetString(jn, "overlay", ""));
			SB_AppendStr(out, " ");
			write_tok_q(out, JSON_GetString(jn, "mask", ""));
			write_weight_str(out, jn);
			SB_AppendStr(out, "\n");
		} else if (!Str_ICmp(type, "additive")) {
			SB_AppendStr(out, "\tadditive ");
			write_tok_q(out, id);
			SB_AppendStr(out, " ");
			write_tok_q(out, JSON_GetString(jn, "base", ""));
			SB_AppendStr(out, " ");
			write_tok_q(out, JSON_GetString(jn, "add", ""));
			SB_AppendStr(out, " ");
			write_tok_q(out, JSON_GetString(jn, "ref", ""));
			write_weight_str(out, jn);
			const char *mk = JSON_GetString(jn, "mask", "");
			if (mk && *mk) {
				SB_AppendStr(out, " mask ");
				write_tok_q(out, mk);
			}
			SB_AppendStr(out, "\n");
		} else if (!Str_ICmp(type, "action")) {
			SB_AppendStr(out, "\taction ");
			write_tok_q(out, id);
			SB_AppendStr(out, " ");
			write_tok_q(out, JSON_GetString(jn, "base", ""));
			SB_AppendStr(out, " {\n");
			const json_t *rules = JSON_Get(jn, "rules");
			JSON_FOREACH(jr, rules) {
				SB_AppendStr(out, "\t\ton ");
				write_tok_q(out, JSON_GetString(jr, "trigger", ""));
				SB_AppendStr(out, " ");
				write_tok_q(out, JSON_GetString(jr, "clip", ""));
				const char *mk = JSON_GetString(jr, "mask", "");
				const char *ad = JSON_GetString(jr, "additive", "");
				if (mk && *mk) { SB_AppendStr(out, " mask "); write_tok_q(out, mk); }
				if (ad && *ad) { SB_AppendStr(out, " additive "); write_tok_q(out, ad); }
				double start = JSON_GetNumber(jr, "start", 0.0);
				double end = JSON_GetNumber(jr, "end", -1.0);
				double yaw = JSON_GetNumber(jr, "yaw", 0.0);
				double fi = JSON_GetNumber(jr, "fadein", 0.06);
				double fo = JSON_GetNumber(jr, "fadeout", 0.12);
				double rt = JSON_GetNumber(jr, "rate", 1.0);
				double wt = JSON_GetNumber(jr, "weight", 1.0);
				if (start > 0.0) SB_Printf(out, " start %g", start);
				if (end > 0.0) SB_Printf(out, " end %g", end);
				if (fabs(yaw) > 1e-4) SB_Printf(out, " yaw %g", yaw);
				if (fabs(fi - 0.06) > 1e-4) SB_Printf(out, " fadein %g", fi);
				if (fabs(fo - 0.12) > 1e-4) SB_Printf(out, " fadeout %g", fo);
				if (fabs(rt - 1.0) > 1e-4) SB_Printf(out, " rate %g", rt);
				if (fabs(wt - 1.0) > 1e-4) SB_Printf(out, " weight %g", wt);
				SB_AppendStr(out, "\n");
			}
			SB_AppendStr(out, "\t}\n");
		} else if (!Str_ICmp(type, "aimoffset")) {
			const json_t *axis = JSON_Get(jn, "axis");
			double ax = axis && JSON_At(axis, 0) ? JSON_At(axis, 0)->num : 0.0;
			double ay = axis && JSON_At(axis, 1) ? JSON_At(axis, 1)->num : 1.0;
			double az = axis && JSON_At(axis, 2) ? JSON_At(axis, 2)->num : 0.0;
			SB_AppendStr(out, "\taimoffset ");
			write_tok_q(out, id);
			SB_AppendStr(out, " ");
			write_tok_q(out, JSON_GetString(jn, "base", ""));
			SB_Printf(out, " %s %g %g %g {\n", JSON_GetString(jn, "param", "aim_pitch"), ax, ay, az);
			const json_t *bones = JSON_Get(jn, "bones");
			JSON_FOREACH(jb, bones) {
				SB_AppendStr(out, "\t\tbone ");
				write_tok_q(out, JSON_GetString(jb, "joint", ""));
				SB_Printf(out, " %g\n", JSON_GetNumber(jb, "deg", 0.0));
			}
			SB_AppendStr(out, "\t}\n");
		}
	}

	const char *output = JSON_GetString(root, "output", "");
	if (output && *output) {
		SB_AppendStr(out, "\toutput ");
		write_tok_q(out, output);
		SB_AppendStr(out, "\n");
	}
	SB_AppendStr(out, "}\n");
}

bool BWAG_WriteFromJson(const char *graph_json, strbuf_t *ag_text_out)
{
	char err[256] = {0};
	json_t *j = JSON_Parse(graph_json ? graph_json : "", err, sizeof(err));
	if (!JSON_IsObject(j)) {
		JSON_Free(j);
		return false;
	}
	write_ag_text(j, ag_text_out);
	JSON_Free(j);
	return true;
}

bool BWAG_ParseToJson(const char *model_path, const char *ag_text, strbuf_t *json_out)
{
	char err[256] = {0};
	json_t *tree = parse_script_tree(ag_text, err, sizeof(err));
	if (!tree) {
		SB_Printf(json_out, "{\"ok\":false,\"error\":\"%s\"}", err[0] ? err : "parse error");
		return false;
	}

	bw_ag_asset_t asset;
	asset_load(model_path, ag_text, &asset);
	animgraph_t *g = AnimGraph_Parse(asset.skel, model_path ? model_path : "<animgraph>", ag_text);
	if (!g) {
		JSON_Free(tree);
		asset_free(&asset);
		SB_AppendStr(json_out, "{\"ok\":false,\"error\":\"AnimGraph validation failed (missing output or bad syntax)\"}");
		return false;
	}

	JSON_SetBool(tree, "is_static", AnimGraph_IsStatic(g));
	strbuf_t canon = {0};
	write_ag_text(tree, &canon);
	JSON_SetString(tree, "text", ag_text);
	JSON_SetString(tree, "canonical_text", canon.data ? canon.data : ag_text);
	SB_Free(&canon);

	JSON_Write(json_out, tree, -1);
	JSON_Free(tree);
	AnimGraph_Free(g);
	asset_free(&asset);
	return true;
}

/* --- AnimGraph manipulation ops -------------------------------------------- */

static json_t *find_or_replace_named(json_t *arr, const char *id)
{
	JSON_FOREACH(it, arr) {
		if (!Str_ICmp(JSON_GetString(it, "id", ""), id))
			return it;
	}
	return NULL;
}

static char *ag_err_json(const char *msg)
{
	strbuf_t sb = {0};
	json_t *r = JSON_New(JSON_OBJECT);
	JSON_SetBool(r, "ok", false);
	JSON_SetString(r, "error", msg ? msg : "error");
	JSON_Write(&sb, r, -1);
	JSON_Free(r);
	return sb.data;
}

char *BWAG_RunOpJson(const char *model_path, const char *ag_text, const char *op_json)
{
	char err[256] = {0};
	json_t *op = JSON_Parse(op_json ? op_json : "{}", err, sizeof(err));
	if (!JSON_IsObject(op)) {
		JSON_Free(op);
		return ag_err_json(err[0] ? err : "invalid op json");
	}
	const char *cmd = JSON_GetString(op, "op", "parse");

	if (!Str_ICmp(cmd, "init_default")) {
		bw_ag_asset_t asset;
		asset_load(model_path, "", &asset);
		const char *anim0 = (asset.skel && asset.skel->numanims > 0 && asset.skel->anims[0].name[0])
		                        ? asset.skel->anims[0].name
		                        : "idle";
		strbuf_t init_txt = {0};
		SB_Printf(&init_txt,
		          "animgraph {\n\tclip base_clip \"%s\" loop\n\toutput base_clip\n}\n",
		          anim0);
		asset_free(&asset);
		strbuf_t out = {0};
		BWAG_ParseToJson(model_path, init_txt.data, &out);
		SB_Free(&init_txt);
		JSON_Free(op);
		return out.data ? out.data : ag_err_json("init failed");
	}

	if (!Str_ICmp(cmd, "set_text")) {
		const char *txt = JSON_GetString(op, "text", "");
		strbuf_t out = {0};
		BWAG_ParseToJson(model_path, txt, &out);
		JSON_Free(op);
		return out.data ? out.data : ag_err_json("set_text failed");
	}

	if (!Str_ICmp(cmd, "parse")) {
		strbuf_t out = {0};
		BWAG_ParseToJson(model_path, ag_text ? ag_text : "", &out);
		JSON_Free(op);
		return out.data ? out.data : ag_err_json("parse failed");
	}

	json_t *tree = NULL;
	if (ag_text && *ag_text) {
		tree = parse_script_tree(ag_text, err, sizeof(err));
	} else {
		tree = JSON_New(JSON_OBJECT);
		JSON_SetBool(tree, "ok", true);
		JSON_SetString(tree, "output", "");
		JSON_Set(tree, "params", JSON_New(JSON_ARRAY));
		JSON_Set(tree, "triggers", JSON_New(JSON_ARRAY));
		JSON_Set(tree, "masks", JSON_New(JSON_ARRAY));
		JSON_Set(tree, "nodes", JSON_New(JSON_ARRAY));
	}
	if (!tree) {
		JSON_Free(op);
		return ag_err_json(err[0] ? err : "failed parsing existing animgraph");
	}

	json_t *masks = JSON_Get(tree, "masks");
	json_t *nodes = JSON_Get(tree, "nodes");

	if (!Str_ICmp(cmd, "add_mask")) {
		const char *id = JSON_GetString(op, "id", "mask0");
		json_t *jm = find_or_replace_named(masks, id);
		if (!jm) {
			jm = JSON_New(JSON_OBJECT);
			JSON_SetString(jm, "id", id);
			JSON_Append(masks, jm);
		}
		JSON_SetString(jm, "mode", JSON_GetString(op, "mode", "subtree"));
		JSON_SetString(jm, "bone_a", JSON_GetString(op, "bone_a", "root"));
		JSON_SetString(jm, "bone_b", JSON_GetString(op, "bone_b", ""));
	} else if (!Str_ICmp(cmd, "add_clip")) {
		const char *id = JSON_GetString(op, "id", "clip0");
		json_t *jn = find_or_replace_named(nodes, id);
		if (!jn) {
			jn = JSON_New(JSON_OBJECT);
			JSON_SetString(jn, "id", id);
			JSON_Append(nodes, jn);
		}
		JSON_SetString(jn, "type", "clip");
		JSON_SetString(jn, "anim", JSON_GetString(op, "anim", "idle"));
		JSON_SetString(jn, "loop_mode", JSON_GetString(op, "loop_mode", "auto"));
		JSON_SetNumber(jn, "rate", JSON_GetNumber(op, "rate", 1.0));
		JSON_SetBool(jn, "has_time", JSON_GetBool(op, "has_time", false));
		JSON_SetNumber(jn, "fixed_time", JSON_GetNumber(op, "fixed_time", 0.0));
	} else if (!Str_ICmp(cmd, "add_blend")) {
		const char *id = JSON_GetString(op, "id", "blend0");
		json_t *jn = find_or_replace_named(nodes, id);
		if (!jn) {
			jn = JSON_New(JSON_OBJECT);
			JSON_SetString(jn, "id", id);
			JSON_Append(nodes, jn);
		}
		JSON_SetString(jn, "type", "blend");
		JSON_SetString(jn, "a", JSON_GetString(op, "a", ""));
		JSON_SetString(jn, "b", JSON_GetString(op, "b", ""));
		JSON_SetString(jn, "param", JSON_GetString(op, "param", ""));
		JSON_SetNumber(jn, "value", JSON_GetNumber(op, "value", 0.5));
		bool hr = JSON_GetBool(op, "has_range", false) || JSON_Get(op, "min") != NULL;
		JSON_SetBool(jn, "has_range", hr);
		if (hr) {
			JSON_SetNumber(jn, "min", JSON_GetNumber(op, "min", 0.0));
			JSON_SetNumber(jn, "max", JSON_GetNumber(op, "max", 1.0));
		}
	} else if (!Str_ICmp(cmd, "add_blend2d")) {
		const char *id = JSON_GetString(op, "id", "blend2d0");
		json_t *jn = find_or_replace_named(nodes, id);
		if (!jn) {
			jn = JSON_New(JSON_OBJECT);
			JSON_SetString(jn, "id", id);
			JSON_Append(nodes, jn);
		}
		JSON_SetString(jn, "type", "blend2d");
		JSON_SetString(jn, "param_x", JSON_GetString(op, "param_x", "move_x"));
		JSON_SetString(jn, "param_y", JSON_GetString(op, "param_y", "move_y"));
		const json_t *smps = JSON_Get(op, "samples");
		JSON_Set(jn, "samples", smps ? JSON_Clone(smps) : JSON_New(JSON_ARRAY));
	} else if (!Str_ICmp(cmd, "add_statemachine")) {
		const char *id = JSON_GetString(op, "id", "sm");
		json_t *jn = find_or_replace_named(nodes, id);
		if (!jn) {
			jn = JSON_New(JSON_OBJECT);
			JSON_SetString(jn, "id", id);
			JSON_Append(nodes, jn);
		}
		JSON_SetString(jn, "type", "statemachine");
		const json_t *st = JSON_Get(op, "states");
		const json_t *tr = JSON_Get(op, "transitions");
		JSON_Set(jn, "states", st ? JSON_Clone(st) : JSON_New(JSON_ARRAY));
		JSON_Set(jn, "transitions", tr ? JSON_Clone(tr) : JSON_New(JSON_ARRAY));
	} else if (!Str_ICmp(cmd, "add_state")) {
		const char *sm_id = JSON_GetString(op, "sm_id", "sm");
		json_t *jn = find_or_replace_named(nodes, sm_id);
		if (!jn) {
			JSON_Free(tree);
			JSON_Free(op);
			return ag_err_json("statemachine not found");
		}
		json_t *states = JSON_Get(jn, "states");
		const char *sname = JSON_GetString(op, "name", "state0");
		json_t *existing = NULL;
		JSON_FOREACH(it, states) {
			if (!Str_ICmp(JSON_GetString(it, "name", ""), sname)) {
				existing = it;
				break;
			}
		}
		if (!existing) {
			existing = JSON_New(JSON_OBJECT);
			JSON_SetString(existing, "name", sname);
			JSON_Append(states, existing);
		}
		JSON_SetString(existing, "node", JSON_GetString(op, "node", ""));
		JSON_SetNumber(existing, "fade", JSON_GetNumber(op, "fade", 0.15));
	} else if (!Str_ICmp(cmd, "add_transition")) {
		const char *sm_id = JSON_GetString(op, "sm_id", "sm");
		json_t *jn = find_or_replace_named(nodes, sm_id);
		if (!jn) {
			JSON_Free(tree);
			JSON_Free(op);
			return ag_err_json("statemachine not found");
		}
		json_t *trans = JSON_Get(jn, "transitions");
		json_t *jt = JSON_New(JSON_OBJECT);
		JSON_SetString(jt, "from", JSON_GetString(op, "from", "*"));
		JSON_SetString(jt, "to", JSON_GetString(op, "to", ""));
		JSON_SetString(jt, "cond", JSON_GetString(op, "cond", "done"));
		JSON_SetNumber(jt, "fade", JSON_GetNumber(op, "fade", -1.0));
		JSON_Append(trans, jt);
	} else if (!Str_ICmp(cmd, "add_layer")) {
		const char *id = JSON_GetString(op, "id", "layer0");
		json_t *jn = find_or_replace_named(nodes, id);
		if (!jn) {
			jn = JSON_New(JSON_OBJECT);
			JSON_SetString(jn, "id", id);
			JSON_Append(nodes, jn);
		}
		JSON_SetString(jn, "type", "layer");
		JSON_SetString(jn, "base", JSON_GetString(op, "base", ""));
		JSON_SetString(jn, "overlay", JSON_GetString(op, "overlay", ""));
		JSON_SetString(jn, "mask", JSON_GetString(op, "mask", ""));
		JSON_SetString(jn, "param", JSON_GetString(op, "param", ""));
		JSON_SetNumber(jn, "value", JSON_GetNumber(op, "value", 1.0));
		bool hr = JSON_GetBool(op, "has_range", false) || JSON_Get(op, "min") != NULL;
		JSON_SetBool(jn, "has_range", hr);
		if (hr) {
			JSON_SetNumber(jn, "min", JSON_GetNumber(op, "min", 0.0));
			JSON_SetNumber(jn, "max", JSON_GetNumber(op, "max", 1.0));
		}
	} else if (!Str_ICmp(cmd, "add_additive")) {
		const char *id = JSON_GetString(op, "id", "add0");
		json_t *jn = find_or_replace_named(nodes, id);
		if (!jn) {
			jn = JSON_New(JSON_OBJECT);
			JSON_SetString(jn, "id", id);
			JSON_Append(nodes, jn);
		}
		JSON_SetString(jn, "type", "additive");
		JSON_SetString(jn, "base", JSON_GetString(op, "base", ""));
		JSON_SetString(jn, "add", JSON_GetString(op, "add", ""));
		JSON_SetString(jn, "ref", JSON_GetString(op, "ref", ""));
		JSON_SetString(jn, "param", JSON_GetString(op, "param", ""));
		JSON_SetNumber(jn, "value", JSON_GetNumber(op, "value", 1.0));
		JSON_SetString(jn, "mask", JSON_GetString(op, "mask", ""));
	} else if (!Str_ICmp(cmd, "add_action")) {
		const char *id = JSON_GetString(op, "id", "act");
		json_t *jn = find_or_replace_named(nodes, id);
		if (!jn) {
			jn = JSON_New(JSON_OBJECT);
			JSON_SetString(jn, "id", id);
			JSON_SetString(jn, "type", "action");
			JSON_Set(jn, "rules", JSON_New(JSON_ARRAY));
			JSON_Append(nodes, jn);
		}
		JSON_SetString(jn, "base", JSON_GetString(op, "base", JSON_GetString(jn, "base", "")));
		json_t *rules = JSON_Get(jn, "rules");
		if (!rules) {
			rules = JSON_New(JSON_ARRAY);
			JSON_Set(jn, "rules", rules);
		}
		json_t *jr = JSON_New(JSON_OBJECT);
		JSON_SetString(jr, "trigger", JSON_GetString(op, "trigger", "fire"));
		JSON_SetString(jr, "clip", JSON_GetString(op, "clip", ""));
		JSON_SetString(jr, "mask", JSON_GetString(op, "mask", ""));
		JSON_SetString(jr, "additive", JSON_GetString(op, "additive", ""));
		JSON_SetNumber(jr, "fadein", JSON_GetNumber(op, "fadein", 0.06));
		JSON_SetNumber(jr, "fadeout", JSON_GetNumber(op, "fadeout", 0.12));
		JSON_SetNumber(jr, "rate", JSON_GetNumber(op, "rate", 1.0));
		JSON_SetNumber(jr, "weight", JSON_GetNumber(op, "weight", 1.0));
		JSON_Append(rules, jr);
	} else if (!Str_ICmp(cmd, "add_aimoffset")) {
		const char *id = JSON_GetString(op, "id", "aim");
		json_t *jn = find_or_replace_named(nodes, id);
		if (!jn) {
			jn = JSON_New(JSON_OBJECT);
			JSON_SetString(jn, "id", id);
			JSON_SetString(jn, "type", "aimoffset");
			JSON_Set(jn, "bones", JSON_New(JSON_ARRAY));
			JSON_Append(nodes, jn);
		}
		JSON_SetString(jn, "base", JSON_GetString(op, "base", JSON_GetString(jn, "base", "")));
		JSON_SetString(jn, "param", JSON_GetString(op, "param", "aim_pitch"));
		const json_t *ax = JSON_Get(op, "axis");
		if (ax) {
			JSON_Set(jn, "axis", JSON_Clone(ax));
		} else if (!JSON_Get(jn, "axis")) {
			json_t *a = JSON_New(JSON_ARRAY);
			JSON_Append(a, JSON_NewNumber(0.0));
			JSON_Append(a, JSON_NewNumber(1.0));
			JSON_Append(a, JSON_NewNumber(0.0));
			JSON_Set(jn, "axis", a);
		}
		const char *bone = JSON_GetString(op, "bone", "");
		if (bone && *bone) {
			json_t *bones = JSON_Get(jn, "bones");
			json_t *jb = JSON_New(JSON_OBJECT);
			JSON_SetString(jb, "joint", bone);
			JSON_SetNumber(jb, "deg", JSON_GetNumber(op, "deg", 30.0));
			JSON_Append(bones, jb);
		}
	} else if (!Str_ICmp(cmd, "set_output")) {
		JSON_SetString(tree, "output", JSON_GetString(op, "output", ""));
	} else if (!Str_ICmp(cmd, "remove_node")) {
		const char *id = JSON_GetString(op, "id", "");
		JSON_FOREACH(it, nodes) {
			if (!Str_ICmp(JSON_GetString(it, "id", ""), id)) {
				JSON_Detach(nodes, it);
				JSON_Free(it);
				break;
			}
		}
	} else {
		JSON_Free(tree);
		JSON_Free(op);
		return ag_err_json("unknown animgraph op");
	}

	strbuf_t updated_txt = {0};
	write_ag_text(tree, &updated_txt);
	JSON_Free(tree);
	JSON_Free(op);

	strbuf_t out = {0};
	BWAG_ParseToJson(model_path, updated_txt.data ? updated_txt.data : "", &out);
	SB_Free(&updated_txt);
	return out.data ? out.data : ag_err_json("failed validating updated graph");
}

/* --- Live stateful evaluation + CPU vertex skinning ------------------------ */

typedef struct {
	bool active;
	char model_path[512];
	char *ag_text;
	char param_names[32][64];
	int num_param_names;
	bw_ag_asset_t asset;
	animgraph_t *graph;
	animgraph_inst_t *inst;
} bw_ag_live_t;

static bw_ag_live_t s_live;

void BWAG_ResetCache(void)
{
	if (s_live.inst)
		AnimGraph_FreeInst(s_live.inst);
	if (s_live.graph)
		AnimGraph_Free(s_live.graph);
	asset_free(&s_live.asset);
	Mem_Free(s_live.ag_text);
	memset(&s_live, 0, sizeof(s_live));
}

static bool ensure_live_instance(const char *model_path, const char *ag_text, bool force_reset)
{
	const char *mp = model_path ? model_path : "";
	const char *at = ag_text ? ag_text : "";
	if (!force_reset && s_live.active &&
	    !strcmp(s_live.model_path, mp) &&
	    ((!s_live.ag_text && !*at) || (s_live.ag_text && !strcmp(s_live.ag_text, at)))) {
		return true;
	}
	BWAG_ResetCache();
	Str_Copy(s_live.model_path, mp, sizeof(s_live.model_path));
	s_live.ag_text = Mem_Strdup(at);
	asset_load(mp, at, &s_live.asset);
	if (*at) {
		s_live.graph = AnimGraph_Parse(s_live.asset.skel, *mp ? mp : "<live>", at);
		if (s_live.graph) {
			s_live.inst = AnimGraph_CreateInst(s_live.graph);
			char perr[128] = {0};
			json_t *tree = parse_script_tree(at, perr, sizeof(perr));
			if (tree) {
				const json_t *ps = JSON_Get(tree, "params");
				JSON_FOREACH(p, ps) {
					if (s_live.num_param_names < 32 && JSON_IsString(p) && p->str)
						Str_Copy(s_live.param_names[s_live.num_param_names++], p->str, 64);
				}
				JSON_Free(tree);
			}
		}
	}
	s_live.active = true;
	return true;
}

static void mat_transform_normal(const bonemat_t m, const float in[3], float out[3])
{
	float nx = m[0] * in[0] + m[1] * in[1] + m[2] * in[2];
	float ny = m[4] * in[0] + m[5] * in[1] + m[6] * in[2];
	float nz = m[8] * in[0] + m[9] * in[1] + m[10] * in[2];
	float l = sqrtf(nx * nx + ny * ny + nz * nz);
	if (l > 1e-6f) {
		out[0] = nx / l;
		out[1] = ny / l;
		out[2] = nz / l;
	} else {
		out[0] = 0.0f;
		out[1] = 0.0f;
		out[2] = 1.0f;
	}
}

static json_t *farr3(const float v[3])
{
	json_t *a = JSON_New(JSON_ARRAY);
	JSON_Append(a, JSON_NewNumber((double)v[0]));
	JSON_Append(a, JSON_NewNumber((double)v[1]));
	JSON_Append(a, JSON_NewNumber((double)v[2]));
	return a;
}

char *BWAG_EvalPoseJson(const char *model_path, const char *ag_text, const char *eval_json)
{
	char err[256] = {0};
	json_t *ev = JSON_Parse(eval_json ? eval_json : "{}", err, sizeof(err));
	if (!JSON_IsObject(ev)) {
		JSON_Free(ev);
		return ag_err_json("invalid eval_json");
	}

	bool force_reset = JSON_GetBool(ev, "reset", false);
	ensure_live_instance(model_path, ag_text, force_reset);

	const skelmodel_t *m = s_live.asset.skel;
	int nj = m ? m->numjoints : 0;
	if (!m || nj <= 0) {
		JSON_Free(ev);
		return ag_err_json("no skeleton available");
	}

	const char *mode = JSON_GetString(ev, "mode", "graph");
	double dt = JSON_GetNumber(ev, "dt", 0.0);
	bool include_mesh = JSON_GetBool(ev, "include_mesh", true);

	bonemat_t *rel = Mem_Alloc(sizeof(bonemat_t) * (size_t)nj);
	bonemat_t *abs = Mem_Alloc(sizeof(bonemat_t) * (size_t)nj);
	bonemat_t *skin = Mem_Alloc(sizeof(bonemat_t) * (size_t)nj);
	char status[160] = "bind pose";

	if (!Str_ICmp(mode, "clip")) {
		const char *cname = JSON_GetString(ev, "clip", "");
		double t = JSON_GetNumber(ev, "time", 0.0);
		int cidx = Skel_FindAnim(m, cname);
		if (cidx < 0 && ag_is_number(cname))
			cidx = atoi(cname);
		Skel_SampleRelative(m, cidx, (float)t, rel);
		snprintf(status, sizeof(status), "clip %s @ %.2fs",
		         (cidx >= 0 && cidx < m->numanims) ? m->anims[cidx].name : "bind", t);
	} else if (s_live.inst) {
		const json_t *params = JSON_Get(ev, "params");
		if (JSON_IsObject(params)) {
			JSON_FOREACH(p, params) {
				if (p->key && JSON_IsNumber(p))
					AnimGraph_SetParam(s_live.inst, p->key, (float)p->num);
			}
		}
		const json_t *trigs = JSON_Get(ev, "triggers");
		if (JSON_IsArray(trigs)) {
			JSON_FOREACH(t, trigs) {
				if (JSON_IsString(t) && t->str)
					AnimGraph_Trigger(s_live.inst, t->str);
			}
		}
		AnimGraph_Update(s_live.inst, (float)dt);
		AnimGraph_Eval(s_live.inst, rel);
		AnimGraph_Status(s_live.inst, status, sizeof(status));
	} else {
		Skel_SampleRelative(m, -1, 0.0f, rel);
	}

	Skel_ToAbsolute(m, rel, abs);
	for (int j = 0; j < nj; j++)
		Bone_Multiply(skin[j], abs[j], m->invbind[j]);

	json_t *out = JSON_New(JSON_OBJECT);
	JSON_SetBool(out, "ok", true);
	JSON_SetString(out, "status", status);
	JSON_SetNumber(out, "joint_count", nj);
	JSON_SetBool(out, "has_graph", s_live.inst != NULL);

	/* Report current parameter values */
	if (s_live.inst && s_live.graph) {
		json_t *jp = JSON_New(JSON_OBJECT);
		for (int i = 0; i < s_live.num_param_names; i++) {
			JSON_SetNumber(jp, s_live.param_names[i],
			               (double)AnimGraph_GetParam(s_live.inst, s_live.param_names[i]));
		}
		JSON_Set(out, "params", jp);
	}

	/* Posed skeleton joints (head + tail for 3D bone wireframe visualization) */
	json_t *jbones = JSON_New(JSON_ARRAY);
	for (int j = 0; j < nj; j++) {
		float head[3] = {abs[j][3], abs[j][7], abs[j][11]};
		float tail[3] = {0, 0, 0};
		int nch = 0;
		for (int c = j + 1; c < nj; c++) {
			if (m->joints[c].parent == j) {
				tail[0] += abs[c][3];
				tail[1] += abs[c][7];
				tail[2] += abs[c][11];
				nch++;
			}
		}
		if (nch > 0) {
			tail[0] /= (float)nch;
			tail[1] /= (float)nch;
			tail[2] /= (float)nch;
		} else {
			tail[0] = head[0] + abs[j][0] * 6.0f;
			tail[1] = head[1] + abs[j][4] * 6.0f;
			tail[2] = head[2] + abs[j][8] * 6.0f;
		}
		json_t *jb = JSON_New(JSON_OBJECT);
		JSON_SetString(jb, "name", m->joints[j].name);
		JSON_SetNumber(jb, "parent", m->joints[j].parent);
		JSON_Set(jb, "head", farr3(head));
		JSON_Set(jb, "tail", farr3(tail));
		JSON_Append(jbones, jb);
	}
	JSON_Set(out, "bones_posed", jbones);

	/* Posed hitboxes & attachments (Studio models) */
	if (s_live.asset.has_studio) {
		const studio_model_t *st = &s_live.asset.st;
		json_t *jhb = JSON_New(JSON_ARRAY);
		for (int i = 0; i < st->numhitboxes; i++) {
			const studio_hitbox_t *hb = &st->hitboxes[i];
			if (hb->bone < 0 || hb->bone >= nj)
				continue;
			float lcenter[3] = {
				0.5f * (hb->mins[0] + hb->maxs[0]),
				0.5f * (hb->mins[1] + hb->maxs[1]),
				0.5f * (hb->mins[2] + hb->maxs[2]),
			};
			float half[3] = {
				0.5f * (hb->maxs[0] - hb->mins[0]),
				0.5f * (hb->maxs[1] - hb->mins[1]),
				0.5f * (hb->maxs[2] - hb->mins[2]),
			};
			float wcenter[3], ax[3], ay[3], az[3];
			Bone_Transform(abs[hb->bone], lcenter, wcenter);
			ax[0] = abs[hb->bone][0]; ax[1] = abs[hb->bone][4]; ax[2] = abs[hb->bone][8];
			ay[0] = abs[hb->bone][1]; ay[1] = abs[hb->bone][5]; ay[2] = abs[hb->bone][9];
			az[0] = abs[hb->bone][2]; az[1] = abs[hb->bone][6]; az[2] = abs[hb->bone][10];
			json_t *jh = JSON_New(JSON_OBJECT);
			JSON_SetNumber(jh, "bone", hb->bone);
			JSON_SetNumber(jh, "group", hb->group);
			JSON_Set(jh, "center", farr3(wcenter));
			JSON_Set(jh, "half_extents", farr3(half));
			JSON_Set(jh, "axis_x", farr3(ax));
			JSON_Set(jh, "axis_y", farr3(ay));
			JSON_Set(jh, "axis_z", farr3(az));
			JSON_Append(jhb, jh);
		}
		JSON_Set(out, "hitboxes_posed", jhb);

		json_t *jat = JSON_New(JSON_ARRAY);
		for (int i = 0; i < st->numattachments; i++) {
			const studio_attachment_t *att = &st->attachments[i];
			int b = (att->bone >= 0 && att->bone < nj) ? att->bone : 0;
			float worg[3], fwd[3], right[3], up[3];
			Bone_Transform(abs[b], att->org, worg);
			Bone_ToVectors(abs[b], NULL, fwd, right, up);
			json_t *ja = JSON_New(JSON_OBJECT);
			JSON_SetString(ja, "name", att->name[0] ? att->name : va("att%d", i));
			JSON_SetNumber(ja, "bone", b);
			JSON_Set(ja, "origin", farr3(worg));
			JSON_Set(ja, "fwd", farr3(fwd));
			JSON_Set(ja, "right", farr3(right));
			JSON_Set(ja, "up", farr3(up));
			JSON_Append(jat, ja);
		}
		JSON_Set(out, "attachments_posed", jat);
	}

	/* CPU vertex skinning matching BWM_ReadModelJson vertex order */
	if (include_mesh && s_live.asset.numverts > 0) {
		int nv = s_live.asset.numverts;
		json_t *jv = JSON_New(JSON_ARRAY);
		json_t *jn = JSON_New(JSON_ARRAY);
		if (s_live.asset.kind == 1) {
			for (int i = 0; i < nv; i++) {
				const float *rp = &s_live.asset.rest_pos[i * 3];
				const float *rn = &s_live.asset.rest_nrm[i * 3];
				float outp[3] = {0, 0, 0}, outn[3] = {0, 0, 0};
				float wsum = 0.0f;
				for (int k = 0; k < 4; k++) {
					float w = s_live.asset.blendw[i][k];
					if (w <= 0.0f) continue;
					int j = s_live.asset.blendidx[i][k];
					if (j < 0 || j >= nj) j = 0;
					float tp[3], tn[3];
					Bone_Transform(skin[j], rp, tp);
					mat_transform_normal(skin[j], rn, tn);
					outp[0] += tp[0] * w; outp[1] += tp[1] * w; outp[2] += tp[2] * w;
					outn[0] += tn[0] * w; outn[1] += tn[1] * w; outn[2] += tn[2] * w;
					wsum += w;
				}
				if (wsum <= 0.0f) {
					VectorCopy(rp, outp);
					VectorCopy(rn, outn);
				}
				float nl = sqrtf(outn[0] * outn[0] + outn[1] * outn[1] + outn[2] * outn[2]);
				if (nl > 1e-6f) { outn[0] /= nl; outn[1] /= nl; outn[2] /= nl; }
				for (int c = 0; c < 3; c++) {
					JSON_Append(jv, JSON_NewNumber((double)outp[c]));
					JSON_Append(jn, JSON_NewNumber((double)outn[c]));
				}
			}
		} else if (s_live.asset.kind == 2) {
			for (int i = 0; i < nv; i++) {
				const float *rp = &s_live.asset.rest_pos[i * 3];
				const float *rn = &s_live.asset.rest_nrm[i * 3];
				int vb = s_live.asset.vbone[i];
				int nb = s_live.asset.nbone[i];
				float outp[3], outn[3];
				if (vb >= 0 && vb < nj) Bone_Transform(abs[vb], rp, outp);
				else VectorCopy(rp, outp);
				if (nb >= 0 && nb < nj) mat_transform_normal(abs[nb], rn, outn);
				else VectorCopy(rn, outn);
				for (int c = 0; c < 3; c++) {
					JSON_Append(jv, JSON_NewNumber((double)outp[c]));
					JSON_Append(jn, JSON_NewNumber((double)outn[c]));
				}
			}
		}
		JSON_Set(out, "verts", jv);
		JSON_Set(out, "normals", jn);
	}

	Mem_Free(rel);
	Mem_Free(abs);
	Mem_Free(skin);
	JSON_Free(ev);

	strbuf_t sb = {0};
	JSON_Write(&sb, out, -1);
	JSON_Free(out);
	return sb.data;
}
