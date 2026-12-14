/* Bulwark Editor - Hammer 5-style editable world geometry (.bmap).
 * ISC licence. */
#include "bw_bmap.h"
#include "../thirdparty/bulwark-engine/src/common/fs.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void default_face(bmap_face_t *f, const char *material)
{
	memset(f, 0, sizeof(*f));
	Str_Copy(f->material, material && *material ? material : "textures/dev/grid", sizeof(f->material));
	f->uv_scale[0] = 1.0f;
	f->uv_scale[1] = 1.0f;
	f->uv_offset[0] = 0.0f;
	f->uv_offset[1] = 0.0f;
	f->uv_rot = 0.0f;
}

static void free_face(bmap_face_t *f)
{
	Mem_Free(f->verts);
	Mem_Free(f->uvs);
	memset(f, 0, sizeof(*f));
}

static void free_mesh(bmap_mesh_t *m)
{
	for (int i = 0; i < m->numfaces; i++)
		free_face(&m->faces[i]);
	Mem_Free(m->faces);
	Mem_Free(m->verts);
	memset(m, 0, sizeof(*m));
}

bmap_t *BMap_New(void)
{
	bmap_t *bm = Mem_Alloc(sizeof(*bm));
	bm->version = BMAP_FORMAT_VERSION;
	bm->ambient[0] = 0.18f;
	bm->ambient[1] = 0.18f;
	bm->ambient[2] = 0.20f;
	return bm;
}

void BMap_Free(bmap_t *bm)
{
	if (!bm)
		return;
	for (int i = 0; i < bm->nummeshes; i++)
		free_mesh(&bm->meshes[i]);
	Mem_Free(bm->meshes);
	Mem_Free(bm->lights);
	Mem_Free(bm);
}

static void read_vec3(const json_t *arr, float out[3], float def0, float def1, float def2)
{
	out[0] = def0;
	out[1] = def1;
	out[2] = def2;
	if (!JSON_IsArray(arr) || arr->count < 3)
		return;
	for (int i = 0; i < 3; i++) {
		const json_t *v = JSON_At(arr, i);
		if (JSON_IsNumber(v))
			out[i] = (float)v->num;
	}
}

static void read_vec2(const json_t *arr, float out[2], float def0, float def1)
{
	out[0] = def0;
	out[1] = def1;
	if (!JSON_IsArray(arr) || arr->count < 2)
		return;
	for (int i = 0; i < 2; i++) {
		const json_t *v = JSON_At(arr, i);
		if (JSON_IsNumber(v))
			out[i] = (float)v->num;
	}
}

static json_t *vec3_json(const float v[3])
{
	json_t *a = JSON_New(JSON_ARRAY);
	for (int i = 0; i < 3; i++)
		JSON_Append(a, JSON_NewNumber((double)v[i]));
	return a;
}

static json_t *vec2_json(const float v[2])
{
	json_t *a = JSON_New(JSON_ARRAY);
	for (int i = 0; i < 2; i++)
		JSON_Append(a, JSON_NewNumber((double)v[i]));
	return a;
}

static int parse_contents(const char *s)
{
	if (!s || !*s)
		return BMAP_CONTENTS_SOLID;
	if (!Str_ICmp(s, "clip"))
		return BMAP_CONTENTS_CLIP;
	if (!Str_ICmp(s, "trigger"))
		return BMAP_CONTENTS_TRIGGER;
	if (!Str_ICmp(s, "detail"))
		return BMAP_CONTENTS_DETAIL;
	return BMAP_CONTENTS_SOLID;
}

static const char *contents_name(int c)
{
	switch (c) {
	case BMAP_CONTENTS_CLIP: return "clip";
	case BMAP_CONTENTS_TRIGGER: return "trigger";
	case BMAP_CONTENTS_DETAIL: return "detail";
	default: return "solid";
	}
}

bmap_t *BMap_Parse(const char *text, char *err, size_t errsize)
{
	char jerr[256] = {0};
	json_t *root = JSON_Parse(text, jerr, sizeof(jerr));
	if (!root) {
		if (err && errsize)
			snprintf(err, errsize, "%s", jerr[0] ? jerr : "invalid JSON");
		return NULL;
	}
	if (!JSON_IsObject(root)) {
		JSON_Free(root);
		if (err && errsize)
			snprintf(err, errsize, "bmap root must be a JSON object");
		return NULL;
	}

	bmap_t *bm = BMap_New();
	bm->version = (int)JSON_GetNumber(root, "version", BMAP_FORMAT_VERSION);
	read_vec3(JSON_Get(root, "ambient"), bm->ambient, 0.18f, 0.18f, 0.20f);
	Str_Copy(bm->skyname, JSON_GetString(root, "skyname", ""), sizeof(bm->skyname));

	const json_t *meshes = JSON_Get(root, "meshes");
	if (JSON_IsArray(meshes) && meshes->count > 0) {
		bm->meshes = Mem_Alloc(sizeof(bmap_mesh_t) * (size_t)meshes->count);
		JSON_FOREACH(jm, meshes) {
			if (!JSON_IsObject(jm))
				continue;
			bmap_mesh_t *m = &bm->meshes[bm->nummeshes++];
			Str_Copy(m->name, JSON_GetString(jm, "name", va("mesh_%d", bm->nummeshes - 1)), sizeof(m->name));
			m->model_index = (uint32_t)BW_MAX(0, (int)JSON_GetNumber(jm, "model_index", 0));
			const json_t *jc = JSON_Get(jm, "contents");
			if (JSON_IsNumber(jc))
				m->contents = (int)jc->num;
			else
				m->contents = parse_contents(JSON_GetString(jm, "contents", "solid"));

			const json_t *jverts = JSON_Get(jm, "verts");
			if (JSON_IsArray(jverts) && jverts->count > 0) {
				m->verts = Mem_Alloc(sizeof(float) * 3 * (size_t)jverts->count);
				JSON_FOREACH(jv, jverts) {
					read_vec3(jv, m->verts[m->numverts++], 0, 0, 0);
				}
			}

			const json_t *jfaces = JSON_Get(jm, "faces");
			if (JSON_IsArray(jfaces) && jfaces->count > 0) {
				m->faces = Mem_Alloc(sizeof(bmap_face_t) * (size_t)jfaces->count);
				JSON_FOREACH(jf, jfaces) {
					if (!JSON_IsObject(jf))
						continue;
					bmap_face_t *f = &m->faces[m->numfaces];
					default_face(f, JSON_GetString(jf, "material", "textures/dev/grid"));
					f->manual_uv = JSON_GetBool(jf, "manual_uv", false);
					read_vec2(JSON_Get(jf, "uv_scale"), f->uv_scale, 1.0f, 1.0f);
					if (fabsf(f->uv_scale[0]) < 1e-5f)
						f->uv_scale[0] = 1.0f;
					if (fabsf(f->uv_scale[1]) < 1e-5f)
						f->uv_scale[1] = 1.0f;
					read_vec2(JSON_Get(jf, "uv_offset"), f->uv_offset, 0.0f, 0.0f);
					f->uv_rot = (float)JSON_GetNumber(jf, "uv_rot", 0.0);

					const json_t *jidx = JSON_Get(jf, "verts");
					if (JSON_IsArray(jidx) && jidx->count >= 3) {
						f->verts = Mem_Alloc(sizeof(int) * (size_t)jidx->count);
						bool valid = true;
						JSON_FOREACH(ji, jidx) {
							int idx = JSON_IsNumber(ji) ? (int)ji->num : -1;
							if (idx < 0 || idx >= m->numverts) {
								valid = false;
								break;
							}
							f->verts[f->numverts++] = idx;
						}
						if (!valid || f->numverts < 3) {
							free_face(f);
							continue;
						}
						const json_t *juvs = JSON_Get(jf, "uvs");
						if (JSON_IsArray(juvs) && juvs->count == f->numverts) {
							f->uvs = Mem_Alloc(sizeof(float) * 2 * (size_t)f->numverts);
							int k = 0;
							JSON_FOREACH(ju, juvs) {
								read_vec2(ju, f->uvs[k++], 0, 0);
							}
						}
						m->numfaces++;
					}
				}
			}
		}
	}

	const json_t *jlights = JSON_Get(root, "lights");
	if (JSON_IsArray(jlights) && jlights->count > 0) {
		bm->lights = Mem_Alloc(sizeof(bmap_light_t) * (size_t)jlights->count);
		JSON_FOREACH(jl, jlights) {
			if (!JSON_IsObject(jl))
				continue;
			bmap_light_t *l = &bm->lights[bm->numlights++];
			Str_Copy(l->name, JSON_GetString(jl, "name", va("light_%d", bm->numlights - 1)), sizeof(l->name));
			read_vec3(JSON_Get(jl, "origin"), l->origin, 0, 0, 0);
			read_vec3(JSON_Get(jl, "color"), l->color, 1, 1, 1);
			l->radius = (float)JSON_GetNumber(jl, "radius", 256.0);
			l->intensity = (float)JSON_GetNumber(jl, "intensity", 1.0);
			l->is_directional = JSON_GetBool(jl, "is_directional", false);
			read_vec3(JSON_Get(jl, "dir"), l->dir, 0.3f, 0.4f, -0.85f);
		}
	}

	JSON_Free(root);
	if (err && errsize)
		err[0] = 0;
	return bm;
}

bmap_t *BMap_Load(const char *ospath, char *err, size_t errsize)
{
	FILE *f = fopen(ospath, "rb");
	if (!f) {
		if (err && errsize)
			snprintf(err, errsize, "cannot open %s", ospath);
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	long len = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (len < 0) {
		fclose(f);
		if (err && errsize)
			snprintf(err, errsize, "cannot stat %s", ospath);
		return NULL;
	}
	char *buf = Mem_Alloc((size_t)len + 1);
	if (len > 0 && fread(buf, 1, (size_t)len, f) != (size_t)len) {
		Mem_Free(buf);
		fclose(f);
		if (err && errsize)
			snprintf(err, errsize, "cannot read %s", ospath);
		return NULL;
	}
	fclose(f);
	buf[len] = 0;
	bmap_t *bm = BMap_Parse(buf, err, errsize);
	Mem_Free(buf);
	return bm;
}

void BMap_Write(const bmap_t *bm, strbuf_t *out)
{
	json_t *root = JSON_New(JSON_OBJECT);
	JSON_SetNumber(root, "version", bm->version ? bm->version : BMAP_FORMAT_VERSION);
	JSON_Set(root, "ambient", vec3_json(bm->ambient));
	if (bm->skyname[0])
		JSON_SetString(root, "skyname", bm->skyname);

	json_t *jmeshes = JSON_New(JSON_ARRAY);
	for (int mi = 0; mi < bm->nummeshes; mi++) {
		const bmap_mesh_t *m = &bm->meshes[mi];
		json_t *jm = JSON_New(JSON_OBJECT);
		JSON_SetString(jm, "name", m->name);
		JSON_SetNumber(jm, "model_index", (double)m->model_index);
		JSON_SetString(jm, "contents", contents_name(m->contents));

		json_t *jverts = JSON_New(JSON_ARRAY);
		for (int v = 0; v < m->numverts; v++)
			JSON_Append(jverts, vec3_json(m->verts[v]));
		JSON_Set(jm, "verts", jverts);

		json_t *jfaces = JSON_New(JSON_ARRAY);
		for (int fi = 0; fi < m->numfaces; fi++) {
			const bmap_face_t *f = &m->faces[fi];
			json_t *jf = JSON_New(JSON_OBJECT);
			JSON_SetString(jf, "material", f->material);
			json_t *jidx = JSON_New(JSON_ARRAY);
			for (int k = 0; k < f->numverts; k++)
				JSON_Append(jidx, JSON_NewNumber((double)f->verts[k]));
			JSON_Set(jf, "verts", jidx);
			JSON_SetBool(jf, "manual_uv", f->manual_uv);
			JSON_Set(jf, "uv_scale", vec2_json(f->uv_scale));
			JSON_Set(jf, "uv_offset", vec2_json(f->uv_offset));
			JSON_SetNumber(jf, "uv_rot", (double)f->uv_rot);
			if (f->manual_uv && f->uvs) {
				json_t *juvs = JSON_New(JSON_ARRAY);
				for (int k = 0; k < f->numverts; k++)
					JSON_Append(juvs, vec2_json(f->uvs[k]));
				JSON_Set(jf, "uvs", juvs);
			}
			JSON_Append(jfaces, jf);
		}
		JSON_Set(jm, "faces", jfaces);
		JSON_Append(jmeshes, jm);
	}
	JSON_Set(root, "meshes", jmeshes);

	json_t *jlights = JSON_New(JSON_ARRAY);
	for (int li = 0; li < bm->numlights; li++) {
		const bmap_light_t *l = &bm->lights[li];
		json_t *jl = JSON_New(JSON_OBJECT);
		JSON_SetString(jl, "name", l->name);
		JSON_Set(jl, "origin", vec3_json(l->origin));
		JSON_Set(jl, "color", vec3_json(l->color));
		JSON_SetNumber(jl, "radius", (double)l->radius);
		JSON_SetNumber(jl, "intensity", (double)l->intensity);
		JSON_SetBool(jl, "is_directional", l->is_directional);
		if (l->is_directional)
			JSON_Set(jl, "dir", vec3_json(l->dir));
		JSON_Append(jlights, jl);
	}
	JSON_Set(root, "lights", jlights);

	JSON_Write(out, root, 2);
	SB_AppendStr(out, "\n");
	JSON_Free(root);
}

bool BMap_Save(const bmap_t *bm, const char *ospath)
{
	strbuf_t sb = {0};
	BMap_Write(bm, &sb);
	FILE *f = fopen(ospath, "wb");
	if (!f) {
		SB_Free(&sb);
		return false;
	}
	bool ok = fwrite(sb.data, 1, sb.len, f) == sb.len;
	fclose(f);
	SB_Free(&sb);
	return ok;
}

/* --- Geometry & UVs ---------------------------------------------------------- */

void BMap_FaceNormal(const bmap_mesh_t *m, const bmap_face_t *f, float normal[3])
{
	float n[3] = {0, 0, 0};
	if (!m || !f || f->numverts < 3) {
		normal[0] = 0;
		normal[1] = 0;
		normal[2] = 1;
		return;
	}
	for (int i = 0; i < f->numverts; i++) {
		const float *a = m->verts[f->verts[i]];
		const float *b = m->verts[f->verts[(i + 1) % f->numverts]];
		/* Negated Newell gives outward normal for clockwise polygons */
		n[0] -= (a[1] - b[1]) * (a[2] + b[2]);
		n[1] -= (a[2] - b[2]) * (a[0] + b[0]);
		n[2] -= (a[0] - b[0]) * (a[1] + b[1]);
	}
	if (VectorNormalize(n) < 1e-6f) {
		n[0] = 0;
		n[1] = 0;
		n[2] = 1;
	}
	VectorCopy(n, normal);
}

void BMap_FaceCentroid(const bmap_mesh_t *m, const bmap_face_t *f, float centroid[3])
{
	VectorClear(centroid);
	if (!m || !f || f->numverts <= 0)
		return;
	for (int i = 0; i < f->numverts; i++) {
		const float *p = m->verts[f->verts[i]];
		centroid[0] += p[0];
		centroid[1] += p[1];
		centroid[2] += p[2];
	}
	float inv = 1.0f / (float)f->numverts;
	centroid[0] *= inv;
	centroid[1] *= inv;
	centroid[2] *= inv;
}

static void pick_uv_axes(const float normal[3], float ax_u[3], float ax_v[3])
{
	float ax = fabsf(normal[0]), ay = fabsf(normal[1]), az = fabsf(normal[2]);
	if (az >= ax && az >= ay) {
		ax_u[0] = 1; ax_u[1] = 0; ax_u[2] = 0;
		ax_v[0] = 0; ax_v[1] = -1; ax_v[2] = 0;
	} else if (ax >= ay) {
		ax_u[0] = 0; ax_u[1] = 1; ax_u[2] = 0;
		ax_v[0] = 0; ax_v[1] = 0; ax_v[2] = -1;
	} else {
		ax_u[0] = 1; ax_u[1] = 0; ax_u[2] = 0;
		ax_v[0] = 0; ax_v[1] = 0; ax_v[2] = -1;
	}
}

void BMap_EvalWorldUV(const float xyz[3], const float normal[3], const bmap_face_t *f, float st[2])
{
	float ax_u[3], ax_v[3];
	pick_uv_axes(normal, ax_u, ax_v);
	float pu = DotProduct(xyz, ax_u) / 64.0f;
	float pv = DotProduct(xyz, ax_v) / 64.0f;
	float r = f->uv_rot * (float)(M_PI / 180.0);
	float c = cosf(r), s = sinf(r);
	float ru = pu * c - pv * s;
	float rv = pu * s + pv * c;
	float su = fabsf(f->uv_scale[0]) > 1e-5f ? f->uv_scale[0] : 1.0f;
	float sv = fabsf(f->uv_scale[1]) > 1e-5f ? f->uv_scale[1] : 1.0f;
	st[0] = ru / su + f->uv_offset[0];
	st[1] = rv / sv + f->uv_offset[1];
}

void BMap_MeshBounds(const bmap_mesh_t *m, float mins[3], float maxs[3])
{
	if (!m || m->numverts <= 0) {
		VectorClear(mins);
		VectorClear(maxs);
		return;
	}
	VectorCopy(m->verts[0], mins);
	VectorCopy(m->verts[0], maxs);
	for (int i = 1; i < m->numverts; i++) {
		for (int k = 0; k < 3; k++) {
			if (m->verts[i][k] < mins[k])
				mins[k] = m->verts[i][k];
			if (m->verts[i][k] > maxs[k])
				maxs[k] = m->verts[i][k];
		}
	}
}

bool BMap_MeshIsConvex(const bmap_mesh_t *m)
{
	if (!m || m->numverts < 4 || m->numfaces < 4)
		return false;
	for (int fi = 0; fi < m->numfaces; fi++) {
		const bmap_face_t *f = &m->faces[fi];
		if (f->numverts < 3)
			return false;
		float n[3], d;
		BMap_FaceNormal(m, f, n);
		d = DotProduct(n, m->verts[f->verts[0]]);
		for (int vi = 0; vi < m->numverts; vi++) {
			if (DotProduct(n, m->verts[vi]) > d + 0.05f)
				return false;
		}
	}
	return true;
}

/* --- Mutation helpers -------------------------------------------------------- */

static int add_vertex(bmap_mesh_t *m, const float p[3])
{
	m->verts = Mem_Realloc(m->verts, sizeof(float) * 3 * (size_t)(m->numverts + 1));
	VectorCopy(p, m->verts[m->numverts]);
	return m->numverts++;
}

static int add_face_verts(bmap_mesh_t *m, const int *verts, int n, const char *mat,
                          const float uv_scale[2], const float uv_offset[2], float uv_rot)
{
	m->faces = Mem_Realloc(m->faces, sizeof(bmap_face_t) * (size_t)(m->numfaces + 1));
	bmap_face_t *f = &m->faces[m->numfaces];
	default_face(f, mat);
	if (uv_scale) {
		f->uv_scale[0] = fabsf(uv_scale[0]) > 1e-5f ? uv_scale[0] : 1.0f;
		f->uv_scale[1] = fabsf(uv_scale[1]) > 1e-5f ? uv_scale[1] : 1.0f;
	}
	if (uv_offset) {
		f->uv_offset[0] = uv_offset[0];
		f->uv_offset[1] = uv_offset[1];
	}
	f->uv_rot = uv_rot;
	f->numverts = n;
	f->verts = Mem_Alloc(sizeof(int) * (size_t)n);
	memcpy(f->verts, verts, sizeof(int) * (size_t)n);
	return m->numfaces++;
}

static int alloc_mesh(bmap_t *bm, const char *name, const char *material, int contents, uint32_t model_index)
{
	(void)material;
	bm->meshes = Mem_Realloc(bm->meshes, sizeof(bmap_mesh_t) * (size_t)(bm->nummeshes + 1));
	bmap_mesh_t *m = &bm->meshes[bm->nummeshes];
	memset(m, 0, sizeof(*m));
	Str_Copy(m->name, name && *name ? name : va("mesh_%d", bm->nummeshes), sizeof(m->name));
	m->contents = contents ? contents : BMAP_CONTENTS_SOLID;
	m->model_index = model_index;
	return bm->nummeshes++;
}

int BMap_AddBox(bmap_t *bm, const char *name, const float mins[3], const float maxs[3],
                const char *material, int contents, uint32_t model_index)
{
	float lo[3], hi[3];
	for (int k = 0; k < 3; k++) {
		lo[k] = BW_MIN(mins[k], maxs[k]);
		hi[k] = BW_MAX(mins[k], maxs[k]);
		if (hi[k] - lo[k] < 1e-3f)
			return -1;
	}
	int mi = alloc_mesh(bm, name, material, contents, model_index);
	bmap_mesh_t *m = &bm->meshes[mi];
	m->numverts = 8;
	m->verts = Mem_Alloc(sizeof(float) * 3 * 8);
	float v[8][3] = {
		{lo[0], lo[1], lo[2]}, /* 0 */
		{hi[0], lo[1], lo[2]}, /* 1 */
		{hi[0], hi[1], lo[2]}, /* 2 */
		{lo[0], hi[1], lo[2]}, /* 3 */
		{lo[0], lo[1], hi[2]}, /* 4 */
		{hi[0], lo[1], hi[2]}, /* 5 */
		{hi[0], hi[1], hi[2]}, /* 6 */
		{lo[0], hi[1], hi[2]}, /* 7 */
	};
	memcpy(m->verts, v, sizeof(v));

	/* Clockwise when viewed from outside each face */
	const int quads[6][4] = {
		{7, 6, 5, 4}, /* +Z top */
		{0, 1, 2, 3}, /* -Z bottom */
		{4, 5, 1, 0}, /* -Y front/south */
		{6, 7, 3, 2}, /* +Y back/north */
		{5, 6, 2, 1}, /* +X right/east */
		{7, 4, 0, 3}, /* -X left/west */
	};
	for (int f = 0; f < 6; f++)
		add_face_verts(m, quads[f], 4, material, NULL, NULL, 0.0f);
	return mi;
}

int BMap_AddPolygonPrism(bmap_t *bm, const char *name, const float (*poly2d)[2], int npts,
                         float zmin, float zmax, const char *material, int contents, uint32_t model_index)
{
	if (!bm || !poly2d || npts < 3)
		return -1;
	float lo = BW_MIN(zmin, zmax), hi = BW_MAX(zmin, zmax);
	if (hi - lo < 1e-3f)
		return -1;
	/* Determine signed area in XY to ensure CW top winding */
	double area2 = 0.0;
	for (int i = 0; i < npts; i++) {
		int j = (i + 1) % npts;
		area2 += (double)poly2d[i][0] * poly2d[j][1] - (double)poly2d[j][0] * poly2d[i][1];
	}
	if (fabs(area2) < 1e-5)
		return -1;

	int mi = alloc_mesh(bm, name, material, contents, model_index);
	bmap_mesh_t *m = &bm->meshes[mi];
	m->numverts = npts * 2;
	m->verts = Mem_Alloc(sizeof(float) * 3 * (size_t)m->numverts);
	/* Store top ring [0..npts-1] clockwise in XY (area2 < 0 is CW) */
	bool flip = area2 > 0.0;
	for (int i = 0; i < npts; i++) {
		int src = flip ? (npts - 1 - i) : i;
		m->verts[i][0] = poly2d[src][0];
		m->verts[i][1] = poly2d[src][1];
		m->verts[i][2] = hi;
		m->verts[npts + i][0] = poly2d[src][0];
		m->verts[npts + i][1] = poly2d[src][1];
		m->verts[npts + i][2] = lo;
	}

	int *top = Mem_Alloc(sizeof(int) * (size_t)npts);
	int *bot = Mem_Alloc(sizeof(int) * (size_t)npts);
	for (int i = 0; i < npts; i++) {
		top[i] = i;
		bot[i] = npts + (npts - 1 - i);
	}
	add_face_verts(m, top, npts, material, NULL, NULL, 0.0f);
	add_face_verts(m, bot, npts, material, NULL, NULL, 0.0f);
	for (int i = 0; i < npts; i++) {
		int j = (i + 1) % npts;
		int side[4] = {i, j, npts + j, npts + i};
		add_face_verts(m, side, 4, material, NULL, NULL, 0.0f);
	}
	Mem_Free(top);
	Mem_Free(bot);
	return mi;
}

int BMap_AddLight(bmap_t *bm, const char *name, const float origin[3], const float color[3],
                  float radius, float intensity, bool is_directional, const float dir[3])
{
	if (!bm)
		return -1;
	bm->lights = Mem_Realloc(bm->lights, sizeof(bmap_light_t) * (size_t)(bm->numlights + 1));
	bmap_light_t *l = &bm->lights[bm->numlights];
	memset(l, 0, sizeof(*l));
	Str_Copy(l->name, name && *name ? name : va("light_%d", bm->numlights), sizeof(l->name));
	if (origin)
		VectorCopy(origin, l->origin);
	if (color)
		VectorCopy(color, l->color);
	else {
		l->color[0] = l->color[1] = l->color[2] = 1.0f;
	}
	l->radius = radius > 0 ? radius : 256.0f;
	l->intensity = intensity > 0 ? intensity : 1.0f;
	l->is_directional = is_directional;
	if (dir) {
		VectorCopy(dir, l->dir);
		if (VectorNormalize(l->dir) < 1e-6f) {
			l->dir[0] = 0.3f; l->dir[1] = 0.4f; l->dir[2] = -0.85f;
			VectorNormalize(l->dir);
		}
	} else {
		l->dir[0] = 0.3f; l->dir[1] = 0.4f; l->dir[2] = -0.85f;
		VectorNormalize(l->dir);
	}
	return bm->numlights++;
}

bool BMap_ExtrudeFace(bmap_t *bm, int mesh_idx, int face_idx, float distance)
{
	if (!bm || mesh_idx < 0 || mesh_idx >= bm->nummeshes)
		return false;
	bmap_mesh_t *m = &bm->meshes[mesh_idx];
	if (face_idx < 0 || face_idx >= m->numfaces)
		return false;
	bmap_face_t *f = &m->faces[face_idx];
	int n = f->numverts;
	if (n < 3)
		return false;

	float normal[3];
	BMap_FaceNormal(m, f, normal);

	int *old_v = Mem_Alloc(sizeof(int) * (size_t)n);
	int *new_v = Mem_Alloc(sizeof(int) * (size_t)n);
	memcpy(old_v, f->verts, sizeof(int) * (size_t)n);
	for (int i = 0; i < n; i++) {
		float p[3];
		VectorMA(m->verts[old_v[i]], distance, normal, p);
		new_v[i] = add_vertex(m, p);
	}
	/* Re-acquire f after realloc inside add_face_verts */
	char mat[64];
	float uv_scale[2], uv_offset[2], uv_rot;
	Str_Copy(mat, m->faces[face_idx].material, sizeof(mat));
	memcpy(uv_scale, m->faces[face_idx].uv_scale, sizeof(uv_scale));
	memcpy(uv_offset, m->faces[face_idx].uv_offset, sizeof(uv_offset));
	uv_rot = m->faces[face_idx].uv_rot;

	memcpy(m->faces[face_idx].verts, new_v, sizeof(int) * (size_t)n);
	m->faces[face_idx].manual_uv = false;

	for (int i = 0; i < n; i++) {
		int j = (i + 1) % n;
		int quad[4] = {old_v[i], old_v[j], new_v[j], new_v[i]};
		add_face_verts(m, quad, 4, mat, uv_scale, uv_offset, uv_rot);
	}

	Mem_Free(old_v);
	Mem_Free(new_v);
	return true;
}

bool BMap_InsetFace(bmap_t *bm, int mesh_idx, int face_idx, float amount)
{
	if (!bm || mesh_idx < 0 || mesh_idx >= bm->nummeshes)
		return false;
	bmap_mesh_t *m = &bm->meshes[mesh_idx];
	if (face_idx < 0 || face_idx >= m->numfaces)
		return false;
	bmap_face_t *f = &m->faces[face_idx];
	int n = f->numverts;
	if (n < 3 || amount <= 0.0f)
		return false;

	float center[3];
	BMap_FaceCentroid(m, f, center);

	int *old_v = Mem_Alloc(sizeof(int) * (size_t)n);
	int *in_v = Mem_Alloc(sizeof(int) * (size_t)n);
	memcpy(old_v, f->verts, sizeof(int) * (size_t)n);

	for (int i = 0; i < n; i++) {
		float dir[3], p[3];
		VectorSubtract(center, m->verts[old_v[i]], dir);
		float d = VectorNormalize(dir);
		float step = BW_MIN(amount, d * 0.9f);
		VectorMA(m->verts[old_v[i]], step, dir, p);
		in_v[i] = add_vertex(m, p);
	}

	char mat[64];
	float uv_scale[2], uv_offset[2], uv_rot;
	Str_Copy(mat, m->faces[face_idx].material, sizeof(mat));
	memcpy(uv_scale, m->faces[face_idx].uv_scale, sizeof(uv_scale));
	memcpy(uv_offset, m->faces[face_idx].uv_offset, sizeof(uv_offset));
	uv_rot = m->faces[face_idx].uv_rot;

	memcpy(m->faces[face_idx].verts, in_v, sizeof(int) * (size_t)n);
	m->faces[face_idx].manual_uv = false;

	for (int i = 0; i < n; i++) {
		int j = (i + 1) % n;
		int quad[4] = {old_v[i], old_v[j], in_v[j], in_v[i]};
		add_face_verts(m, quad, 4, mat, uv_scale, uv_offset, uv_rot);
	}

	Mem_Free(old_v);
	Mem_Free(in_v);
	return true;
}

static bool face_has_directed_edge(const bmap_face_t *f, int a, int b, int *pos_out)
{
	for (int i = 0; i < f->numverts; i++) {
		int j = (i + 1) % f->numverts;
		if (f->verts[i] == a && f->verts[j] == b) {
			if (pos_out)
				*pos_out = i;
			return true;
		}
	}
	return false;
}

static void face_replace_edge_with_two(bmap_face_t *f, int pos, int v_new0, int v_new1)
{
	int oldn = f->numverts;
	int *nv = Mem_Alloc(sizeof(int) * (size_t)(oldn + 1));
	/* f->verts[pos] -> v_new0, f->verts[(pos+1)%oldn] -> v_new1 */
	int next = (pos + 1) % oldn;
	int out = 0;
	for (int i = 0; i < oldn; i++) {
		if (i == pos) {
			nv[out++] = v_new0;
		} else if (i == next) {
			nv[out++] = v_new1;
		} else {
			nv[out++] = f->verts[i];
		}
	}
	/* Also keep one extra slot? Wait: replacing 2 vertices with 2 vertices keeps count,
	 * wait - in a bevel, each of the 2 endpoints splits into two vertices along the 2 faces!
	 * So in face A, (a, b) is simply replaced by (a_A, b_A) while face B replaces (b, a) by (b_B, a_B),
	 * and the chamfer quad bridges [a_A, b_A, b_B, a_B] -> wait: if other faces also touch a or b,
	 * they need to step across both! Let's update neighbor faces cleanly too! */
	Mem_Free(f->verts);
	f->verts = nv;
	f->numverts = out;
	f->manual_uv = false;
}

static void insert_after_in_face(bmap_face_t *f, int target_v, int insert_v, bool before)
{
	for (int i = 0; i < f->numverts; i++) {
		if (f->verts[i] == target_v) {
			int *nv = Mem_Alloc(sizeof(int) * (size_t)(f->numverts + 1));
			int out = 0;
			for (int k = 0; k < f->numverts; k++) {
				if (k == i && before)
					nv[out++] = insert_v;
				nv[out++] = f->verts[k];
				if (k == i && !before)
					nv[out++] = insert_v;
			}
			Mem_Free(f->verts);
			f->verts = nv;
			f->numverts++;
			f->manual_uv = false;
			return;
		}
	}
}

bool BMap_BevelEdge(bmap_t *bm, int mesh_idx, int v0, int v1, float width)
{
	if (!bm || mesh_idx < 0 || mesh_idx >= bm->nummeshes || width <= 0.0f)
		return false;
	bmap_mesh_t *m = &bm->meshes[mesh_idx];
	if (v0 < 0 || v0 >= m->numverts || v1 < 0 || v1 >= m->numverts || v0 == v1)
		return false;

	/* Find face A containing (v0 -> v1) and face B containing (v1 -> v0) */
	int fa = -1, fb = -1, pos_a = -1, pos_b = -1;
	for (int fi = 0; fi < m->numfaces; fi++) {
		int pos;
		if (face_has_directed_edge(&m->faces[fi], v0, v1, &pos)) {
			fa = fi;
			pos_a = pos;
		} else if (face_has_directed_edge(&m->faces[fi], v1, v0, &pos)) {
			fb = fi;
			pos_b = pos;
		}
	}
	if (fa < 0 || fb < 0)
		return false;

	float na[3], nb[3], edge_dir[3];
	BMap_FaceNormal(m, &m->faces[fa], na);
	BMap_FaceNormal(m, &m->faces[fb], nb);
	VectorSubtract(m->verts[v1], m->verts[v0], edge_dir);
	if (VectorNormalize(edge_dir) < 1e-5f)
		return false;

	/* Inward direction along face A from edge (v0->v1) is normal_A x (-edge_dir) or similar;
	 * move toward face centroid projected perpendicular to edge_dir */
	float ca[3], cb[3];
	BMap_FaceCentroid(m, &m->faces[fa], ca);
	BMap_FaceCentroid(m, &m->faces[fb], cb);

	float mid[3];
	for (int k = 0; k < 3; k++)
		mid[k] = 0.5f * (m->verts[v0][k] + m->verts[v1][k]);

	float dir_a[3], dir_b[3];
	VectorSubtract(ca, mid, dir_a);
	float da_proj = DotProduct(dir_a, edge_dir);
	VectorMA(dir_a, -da_proj, edge_dir, dir_a);
	if (VectorNormalize(dir_a) < 1e-5f)
		return false;

	VectorSubtract(cb, mid, dir_b);
	float db_proj = DotProduct(dir_b, edge_dir);
	VectorMA(dir_b, -db_proj, edge_dir, dir_b);
	if (VectorNormalize(dir_b) < 1e-5f)
		return false;

	float p_a0[3], p_a1[3], p_b0[3], p_b1[3];
	VectorMA(m->verts[v0], width, dir_a, p_a0);
	VectorMA(m->verts[v1], width, dir_a, p_a1);
	VectorMA(m->verts[v0], width, dir_b, p_b0);
	VectorMA(m->verts[v1], width, dir_b, p_b1);

	int va0 = add_vertex(m, p_a0);
	int va1 = add_vertex(m, p_a1);
	int vb0 = add_vertex(m, p_b0);
	int vb1 = add_vertex(m, p_b1);

	char mat[64];
	float uv_scale[2], uv_offset[2], uv_rot;
	Str_Copy(mat, m->faces[fa].material, sizeof(mat));
	memcpy(uv_scale, m->faces[fa].uv_scale, sizeof(uv_scale));
	memcpy(uv_offset, m->faces[fa].uv_offset, sizeof(uv_offset));
	uv_rot = m->faces[fa].uv_rot;

	/* Update face A (v0->v1 => va0->va1) and face B (v1->v0 => vb1->vb0) */
	face_replace_edge_with_two(&m->faces[fa], pos_a, va0, va1);
	face_replace_edge_with_two(&m->faces[fb], pos_b, vb1, vb0);

	/* End-cap faces that touched v0 or v1 need to connect va0<->vb0 (or va1<->vb1) */
	for (int fi = 0; fi < m->numfaces; fi++) {
		if (fi == fa || fi == fb)
			continue;
		bmap_face_t *fc = &m->faces[fi];
		for (int i = 0; i < fc->numverts; i++) {
			if (fc->verts[i] == v0) {
				int prev = fc->verts[(i + fc->numverts - 1) % fc->numverts];
				bool prev_in_a = false;
				for (int k = 0; k < m->faces[fa].numverts; k++)
					if (m->faces[fa].verts[k] == prev)
						prev_in_a = true;
				fc->verts[i] = prev_in_a ? va0 : vb0;
				insert_after_in_face(fc, fc->verts[i], prev_in_a ? vb0 : va0, false);
				break;
			}
		}
		for (int i = 0; i < fc->numverts; i++) {
			if (fc->verts[i] == v1) {
				int prev = fc->verts[(i + fc->numverts - 1) % fc->numverts];
				bool prev_in_a = false;
				for (int k = 0; k < m->faces[fa].numverts; k++)
					if (m->faces[fa].verts[k] == prev)
						prev_in_a = true;
				fc->verts[i] = prev_in_a ? va1 : vb1;
				insert_after_in_face(fc, fc->verts[i], prev_in_a ? vb1 : va1, false);
				break;
			}
		}
	}

	/* Chamfer quad bridging face A (va1->va0) and face B (vb0->vb1), CW outward */
	int chamfer[4] = {vb0, vb1, va1, va0};
	add_face_verts(m, chamfer, 4, mat, uv_scale, uv_offset, uv_rot);
	return true;
}

static int find_or_add_vertex(bmap_mesh_t *m, const float p[3])
{
	for (int i = 0; i < m->numverts; i++) {
		if (fabsf(m->verts[i][0] - p[0]) < 1e-3f &&
		    fabsf(m->verts[i][1] - p[1]) < 1e-3f &&
		    fabsf(m->verts[i][2] - p[2]) < 1e-3f)
			return i;
	}
	return add_vertex(m, p);
}

bool BMap_LoopCut(bmap_t *bm, int mesh_idx, int axis, float coord)
{
	if (!bm || mesh_idx < 0 || mesh_idx >= bm->nummeshes || axis < 0 || axis > 2)
		return false;
	bmap_mesh_t *m = &bm->meshes[mesh_idx];
	int orig_faces = m->numfaces;
	bool any_cut = false;
	const float eps = 1e-3f;

	for (int fi = 0; fi < orig_faces; fi++) {
		int n = m->faces[fi].numverts;
		if (n < 3)
			continue;
		bool has_pos = false, has_neg = false;
		for (int i = 0; i < n; i++) {
			float d = m->verts[m->faces[fi].verts[i]][axis] - coord;
			if (d > eps) has_pos = true;
			if (d < -eps) has_neg = true;
		}
		if (!has_pos || !has_neg)
			continue;

		any_cut = true;
		int *orig_v = Mem_Alloc(sizeof(int) * (size_t)n);
		memcpy(orig_v, m->faces[fi].verts, sizeof(int) * (size_t)n);

		char mat[64];
		float uv_scale[2], uv_offset[2], uv_rot;
		Str_Copy(mat, m->faces[fi].material, sizeof(mat));
		memcpy(uv_scale, m->faces[fi].uv_scale, sizeof(uv_scale));
		memcpy(uv_offset, m->faces[fi].uv_offset, sizeof(uv_offset));
		uv_rot = m->faces[fi].uv_rot;

		int *neg_poly = Mem_Alloc(sizeof(int) * (size_t)(n + 4));
		int *pos_poly = Mem_Alloc(sizeof(int) * (size_t)(n + 4));
		int n_neg = 0, n_pos = 0;

		for (int i = 0; i < n; i++) {
			int i0 = orig_v[i];
			int i1 = orig_v[(i + 1) % n];
			float d0 = m->verts[i0][axis] - coord;
			float d1 = m->verts[i1][axis] - coord;

			if (d0 <= eps)
				neg_poly[n_neg++] = i0;
			if (d0 >= -eps)
				pos_poly[n_pos++] = i0;

			if ((d0 > eps && d1 < -eps) || (d0 < -eps && d1 > eps)) {
				float t = d0 / (d0 - d1);
				float inter[3];
				for (int k = 0; k < 3; k++)
					inter[k] = m->verts[i0][k] + (m->verts[i1][k] - m->verts[i0][k]) * t;
				inter[axis] = coord;
				int vi = find_or_add_vertex(m, inter);
				neg_poly[n_neg++] = vi;
				pos_poly[n_pos++] = vi;
			}
		}

		if (n_neg >= 3 && n_pos >= 3) {
			Mem_Free(m->faces[fi].verts);
			m->faces[fi].verts = Mem_Alloc(sizeof(int) * (size_t)n_neg);
			memcpy(m->faces[fi].verts, neg_poly, sizeof(int) * (size_t)n_neg);
			m->faces[fi].numverts = n_neg;
			m->faces[fi].manual_uv = false;

			add_face_verts(m, pos_poly, n_pos, mat, uv_scale, uv_offset, uv_rot);
		}
		Mem_Free(orig_v);
		Mem_Free(neg_poly);
		Mem_Free(pos_poly);
	}
	return any_cut;
}

bool BMap_CarveBox(bmap_t *bm, int mesh_idx, const float cut_mins[3], const float cut_maxs[3])
{
	if (!bm || mesh_idx < 0 || mesh_idx >= bm->nummeshes)
		return false;
	bmap_mesh_t *m = &bm->meshes[mesh_idx];
	float bmin[3], bmax[3], cmin[3], cmax[3];
	BMap_MeshBounds(m, bmin, bmax);

	for (int k = 0; k < 3; k++) {
		cmin[k] = BW_MAX(bmin[k], BW_MIN(cut_mins[k], cut_maxs[k]));
		cmax[k] = BW_MIN(bmax[k], BW_MAX(cut_mins[k], cut_maxs[k]));
		if (cmax[k] - cmin[k] < 1e-2f)
			return false; /* no overlap */
	}

	char base_name[64], mat[64];
	Str_Copy(base_name, m->name, sizeof(base_name));
	Str_Copy(mat, m->numfaces > 0 ? m->faces[0].material : "textures/dev/grid", sizeof(mat));
	int contents = m->contents;
	uint32_t model_index = m->model_index;

	/* Generate up to 6 non-overlapping box pieces surrounding the carved box */
	struct { float lo[3], hi[3]; } pieces[6];
	int np = 0;
	/* Left (-X) & Right (+X) across full Y,Z */
	if (cmin[0] - bmin[0] > 1e-2f) {
		pieces[np].lo[0] = bmin[0]; pieces[np].lo[1] = bmin[1]; pieces[np].lo[2] = bmin[2];
		pieces[np].hi[0] = cmin[0]; pieces[np].hi[1] = bmax[1]; pieces[np].hi[2] = bmax[2];
		np++;
	}
	if (bmax[0] - cmax[0] > 1e-2f) {
		pieces[np].lo[0] = cmax[0]; pieces[np].lo[1] = bmin[1]; pieces[np].lo[2] = bmin[2];
		pieces[np].hi[0] = bmax[0]; pieces[np].hi[1] = bmax[1]; pieces[np].hi[2] = bmax[2];
		np++;
	}
	/* Front (-Y) & Back (+Y) within [cmin.x, cmax.x] and full Z */
	if (cmin[1] - bmin[1] > 1e-2f) {
		pieces[np].lo[0] = cmin[0]; pieces[np].lo[1] = bmin[1]; pieces[np].lo[2] = bmin[2];
		pieces[np].hi[0] = cmax[0]; pieces[np].hi[1] = cmin[1]; pieces[np].hi[2] = bmax[2];
		np++;
	}
	if (bmax[1] - cmax[1] > 1e-2f) {
		pieces[np].lo[0] = cmin[0]; pieces[np].lo[1] = cmax[1]; pieces[np].lo[2] = bmin[2];
		pieces[np].hi[0] = cmax[0]; pieces[np].hi[1] = bmax[1]; pieces[np].hi[2] = bmax[2];
		np++;
	}
	/* Bottom (-Z) & Top (+Z) within [cmin.x..cmax.x, cmin.y..cmax.y] */
	if (cmin[2] - bmin[2] > 1e-2f) {
		pieces[np].lo[0] = cmin[0]; pieces[np].lo[1] = cmin[1]; pieces[np].lo[2] = bmin[2];
		pieces[np].hi[0] = cmax[0]; pieces[np].hi[1] = cmax[1]; pieces[np].hi[2] = cmin[2];
		np++;
	}
	if (bmax[2] - cmax[2] > 1e-2f) {
		pieces[np].lo[0] = cmin[0]; pieces[np].lo[1] = cmin[1]; pieces[np].lo[2] = cmax[2];
		pieces[np].hi[0] = cmax[0]; pieces[np].hi[1] = cmax[1]; pieces[np].hi[2] = bmax[2];
		np++;
	}

	/* Remove the original mesh by replacing it or shifting array */
	free_mesh(&bm->meshes[mesh_idx]);
	if (mesh_idx < bm->nummeshes - 1)
		memmove(&bm->meshes[mesh_idx], &bm->meshes[mesh_idx + 1],
		        sizeof(bmap_mesh_t) * (size_t)(bm->nummeshes - 1 - mesh_idx));
	bm->nummeshes--;

	for (int p = 0; p < np; p++) {
		char pname[64];
		snprintf(pname, sizeof(pname), "%.48s_%d", base_name, p);
		BMap_AddBox(bm, pname, pieces[p].lo, pieces[p].hi, mat, contents, model_index);
	}
	return true;
}

bool BMap_AlignFaceUV(bmap_t *bm, int src_mesh, int src_face, int dst_mesh, int dst_face)
{
	if (!bm || src_mesh < 0 || src_mesh >= bm->nummeshes || dst_mesh < 0 || dst_mesh >= bm->nummeshes)
		return false;
	const bmap_mesh_t *sm = &bm->meshes[src_mesh];
	const bmap_mesh_t *dm = &bm->meshes[dst_mesh];
	if (src_face < 0 || src_face >= sm->numfaces || dst_face < 0 || dst_face >= dm->numfaces)
		return false;

	const bmap_face_t *sf = &sm->faces[src_face];
	bmap_face_t *df = &dm->faces[dst_face];
	float sn[3], dn[3];
	BMap_FaceNormal(sm, sf, sn);
	BMap_FaceNormal(dm, df, dn);

	Str_Copy(df->material, sf->material, sizeof(df->material));
	df->uv_scale[0] = sf->uv_scale[0];
	df->uv_scale[1] = sf->uv_scale[1];
	df->uv_rot = sf->uv_rot;
	df->manual_uv = false;

	/* Find closest pair of vertices between source and destination faces */
	float best_d2 = 1e30f;
	float anchor_s[3] = {0}, anchor_d[3] = {0};
	for (int i = 0; i < sf->numverts; i++) {
		for (int j = 0; j < df->numverts; j++) {
			const float *ps = sm->verts[sf->verts[i]];
			const float *pd = dm->verts[df->verts[j]];
			float dx = ps[0] - pd[0], dy = ps[1] - pd[1], dz = ps[2] - pd[2];
			float d2 = dx * dx + dy * dy + dz * dz;
			if (d2 < best_d2) {
				best_d2 = d2;
				VectorCopy(ps, anchor_s);
				VectorCopy(pd, anchor_d);
			}
		}
	}

	float uv_src[2], uv_dst[2];
	df->uv_offset[0] = 0.0f;
	df->uv_offset[1] = 0.0f;
	BMap_EvalWorldUV(anchor_s, sn, sf, uv_src);
	BMap_EvalWorldUV(anchor_d, dn, df, uv_dst);
	df->uv_offset[0] = uv_src[0] - uv_dst[0];
	df->uv_offset[1] = uv_src[1] - uv_dst[1];
	return true;
}

bool BMap_TranslateFace(bmap_t *bm, int mesh_idx, int face_idx, const float delta[3])
{
	if (!bm || !delta || mesh_idx < 0 || mesh_idx >= bm->nummeshes)
		return false;
	bmap_mesh_t *m = &bm->meshes[mesh_idx];
	if (face_idx < 0 || face_idx >= m->numfaces)
		return false;
	bmap_face_t *f = &m->faces[face_idx];
	if (m->numverts <= 0 || f->numverts <= 0)
		return false;

	bool *moved = Mem_Alloc((size_t)m->numverts);
	for (int i = 0; i < f->numverts; i++) {
		int vi = f->verts[i];
		if (vi >= 0 && vi < m->numverts && !moved[vi]) {
			moved[vi] = true;
			m->verts[vi][0] += delta[0];
			m->verts[vi][1] += delta[1];
			m->verts[vi][2] += delta[2];
		}
	}
	Mem_Free(moved);
	return true;
}

bool BMap_PushFace(bmap_t *bm, int mesh_idx, int face_idx, float distance)
{
	if (!bm || mesh_idx < 0 || mesh_idx >= bm->nummeshes)
		return false;
	const bmap_mesh_t *m = &bm->meshes[mesh_idx];
	if (face_idx < 0 || face_idx >= m->numfaces)
		return false;
	float n[3];
	BMap_FaceNormal(m, &m->faces[face_idx], n);
	float delta[3] = {n[0] * distance, n[1] * distance, n[2] * distance};
	return BMap_TranslateFace(bm, mesh_idx, face_idx, delta);
}

bool BMap_TranslateMesh(bmap_t *bm, int mesh_idx, const float delta[3])
{
	if (!bm || !delta || mesh_idx < 0 || mesh_idx >= bm->nummeshes)
		return false;
	bmap_mesh_t *m = &bm->meshes[mesh_idx];
	for (int i = 0; i < m->numverts; i++) {
		m->verts[i][0] += delta[0];
		m->verts[i][1] += delta[1];
		m->verts[i][2] += delta[2];
	}
	return true;
}

bool BMap_ScaleFace(bmap_t *bm, int mesh_idx, int face_idx, float factor)
{
	if (!bm || mesh_idx < 0 || mesh_idx >= bm->nummeshes)
		return false;
	bmap_mesh_t *m = &bm->meshes[mesh_idx];
	if (face_idx < 0 || face_idx >= m->numfaces || m->numverts <= 0)
		return false;
	if (factor < 0.05f)
		factor = 0.05f;
	if (factor > 10.0f)
		factor = 10.0f;

	float c[3];
	BMap_FaceCentroid(m, &m->faces[face_idx], c);
	bool *moved = Mem_Alloc((size_t)m->numverts);
	bmap_face_t *f = &m->faces[face_idx];
	for (int i = 0; i < f->numverts; i++) {
		int vi = f->verts[i];
		if (vi >= 0 && vi < m->numverts && !moved[vi]) {
			moved[vi] = true;
			m->verts[vi][0] = c[0] + (m->verts[vi][0] - c[0]) * factor;
			m->verts[vi][1] = c[1] + (m->verts[vi][1] - c[1]) * factor;
			m->verts[vi][2] = c[2] + (m->verts[vi][2] - c[2]) * factor;
		}
	}
	Mem_Free(moved);
	return true;
}

bool BMap_SaveRtLights(const bmap_t *bm, const char *ospath)
{
	if (!bm || !ospath || !*ospath)
		return false;
	strbuf_t sb = {0};
	for (int i = 0; i < bm->numlights; i++) {
		const bmap_light_t *l = &bm->lights[i];
		float r = l->color[0] * BW_MAX(0.1f, l->intensity);
		float g = l->color[1] * BW_MAX(0.1f, l->intensity);
		float b = l->color[2] * BW_MAX(0.1f, l->intensity);
		float rad = BW_MAX(16.0f, l->radius);
		SB_Printf(&sb, "%g %g %g %g %g %g %g 0 \"\" 0 0 0 0 0 0.1 1 1 3\n",
		          l->origin[0], l->origin[1], l->origin[2], rad, r, g, b);
	}
	FS_CreatePath(ospath);
	FILE *f = fopen(ospath, "wb");
	if (!f) {
		SB_Free(&sb);
		return false;
	}
	bool ok = (!sb.len || fwrite(sb.data, 1, sb.len, f) == sb.len);
	fclose(f);
	SB_Free(&sb);
	return ok;
}

/* --- JSON operation dispatcher --------------------------------------------- */

static char *err_json(const char *msg)
{
	strbuf_t sb = {0};
	json_t *r = JSON_New(JSON_OBJECT);
	JSON_SetBool(r, "ok", false);
	JSON_SetString(r, "error", msg);
	JSON_Write(&sb, r, -1);
	JSON_Free(r);
	return sb.data;
}

static char *face_info_json(const bmap_t *bm, int mesh_idx, int face_idx)
{
	if (!bm || mesh_idx < 0 || mesh_idx >= bm->nummeshes)
		return err_json("invalid mesh index");
	const bmap_mesh_t *m = &bm->meshes[mesh_idx];
	if (face_idx < 0 || face_idx >= m->numfaces)
		return err_json("invalid face index");
	const bmap_face_t *f = &m->faces[face_idx];

	float centroid[3], normal[3], tangent[3] = {1, 0, 0}, bitangent[3] = {0, 1, 0};
	BMap_FaceCentroid(m, f, centroid);
	BMap_FaceNormal(m, f, normal);

	if (f->numverts >= 2) {
		VectorSubtract(m->verts[f->verts[1]], m->verts[f->verts[0]], tangent);
		float d = DotProduct(tangent, normal);
		for (int k = 0; k < 3; k++)
			tangent[k] -= d * normal[k];
		if (VectorNormalize(tangent) < 1e-4f) {
			float ref[3] = {fabsf(normal[2]) < 0.9f ? 0.0f : 1.0f, 0.0f, fabsf(normal[2]) < 0.9f ? 1.0f : 0.0f};
			CrossProduct(ref, normal, tangent);
			VectorNormalize(tangent);
		}
	}
	CrossProduct(normal, tangent, bitangent);
	VectorNormalize(bitangent);

	float bmin[3], bmax[3];
	BMap_MeshBounds(m, bmin, bmax);

	json_t *root = JSON_New(JSON_OBJECT);
	JSON_SetBool(root, "ok", true);
	JSON_SetNumber(root, "mesh", mesh_idx);
	JSON_SetNumber(root, "face", face_idx);
	JSON_SetString(root, "material", f->material);
	JSON_Set(root, "centroid", vec3_json(centroid));
	JSON_Set(root, "normal", vec3_json(normal));
	JSON_Set(root, "tangent", vec3_json(tangent));
	JSON_Set(root, "bitangent", vec3_json(bitangent));

	json_t *jbounds = JSON_New(JSON_OBJECT);
	JSON_Set(jbounds, "mins", vec3_json(bmin));
	JSON_Set(jbounds, "maxs", vec3_json(bmax));
	JSON_Set(root, "bounds", jbounds);

	json_t *jedges = JSON_New(JSON_ARRAY);
	for (int i = 0; i < f->numverts; i++) {
		int v0 = f->verts[i];
		int v1 = f->verts[(i + 1) % f->numverts];
		float mid[3] = {
			0.5f * (m->verts[v0][0] + m->verts[v1][0]),
			0.5f * (m->verts[v0][1] + m->verts[v1][1]),
			0.5f * (m->verts[v0][2] + m->verts[v1][2]),
		};
		json_t *je = JSON_New(JSON_OBJECT);
		JSON_SetNumber(je, "v0", v0);
		JSON_SetNumber(je, "v1", v1);
		JSON_Set(je, "mid", vec3_json(mid));
		JSON_Append(jedges, je);
	}
	JSON_Set(root, "edges", jedges);

	strbuf_t sb = {0};
	JSON_Write(&sb, root, -1);
	JSON_Free(root);
	return sb.data;
}

static char *bmap_to_preview_json(const bmap_t *bm)
{
	strbuf_t sb = {0};
	json_t *root = JSON_New(JSON_OBJECT);
	JSON_SetBool(root, "ok", true);
	json_t *jmeshes = JSON_New(JSON_ARRAY);

	for (int mi = 0; mi < bm->nummeshes; mi++) {
		const bmap_mesh_t *m = &bm->meshes[mi];
		json_t *jm = JSON_New(JSON_OBJECT);
		JSON_SetString(jm, "name", m->name);
		JSON_SetString(jm, "contents", contents_name(m->contents));
		JSON_SetNumber(jm, "model_index", (double)m->model_index);
		json_t *jfaces = JSON_New(JSON_ARRAY);
		for (int fi = 0; fi < m->numfaces; fi++) {
			const bmap_face_t *f = &m->faces[fi];
			float n[3];
			BMap_FaceNormal(m, f, n);
			json_t *jf = JSON_New(JSON_OBJECT);
			JSON_SetString(jf, "material", f->material);
			JSON_Set(jf, "normal", vec3_json(n));
			json_t *jverts = JSON_New(JSON_ARRAY);
			json_t *juvs = JSON_New(JSON_ARRAY);
			for (int k = 0; k < f->numverts; k++) {
				const float *p = m->verts[f->verts[k]];
				float st[2];
				if (f->manual_uv && f->uvs) {
					st[0] = f->uvs[k][0];
					st[1] = f->uvs[k][1];
				} else {
					BMap_EvalWorldUV(p, n, f, st);
				}
				JSON_Append(jverts, vec3_json(p));
				JSON_Append(juvs, vec2_json(st));
			}
			JSON_Set(jf, "verts", jverts);
			JSON_Set(jf, "uvs", juvs);
			JSON_Append(jfaces, jf);
		}
		JSON_Set(jm, "faces", jfaces);
		JSON_Append(jmeshes, jm);
	}
	JSON_Set(root, "meshes", jmeshes);
	JSON_Write(&sb, root, -1);
	JSON_Free(root);
	return sb.data;
}

char *BMap_RunOpJson(const char *bmap_json, const char *op_json)
{
	char err[256] = {0};
	json_t *jop = JSON_Parse(op_json ? op_json : "{}", err, sizeof(err));
	if (!jop || !JSON_IsObject(jop)) {
		JSON_Free(jop);
		return err_json(err[0] ? err : "invalid op JSON");
	}
	const char *op = JSON_GetString(jop, "op", "");
	bmap_t *bm = (bmap_json && *bmap_json) ? BMap_Parse(bmap_json, err, sizeof(err)) : BMap_New();
	if (!bm) {
		JSON_Free(jop);
		return err_json(err[0] ? err : "invalid bmap JSON");
	}

	bool ok = true;
	const char *fail_msg = "operation failed";
	if (!strcmp(op, "to_preview_meshes")) {
		char *res = bmap_to_preview_json(bm);
		BMap_Free(bm);
		JSON_Free(jop);
		return res;
	} else if (!strcmp(op, "face_info")) {
		int mesh = (int)JSON_GetNumber(jop, "mesh", -1);
		int face = (int)JSON_GetNumber(jop, "face", -1);
		char *res = face_info_json(bm, mesh, face);
		BMap_Free(bm);
		JSON_Free(jop);
		return res;
	} else if (!strcmp(op, "export_rtlights")) {
		const char *out_p = JSON_GetString(jop, "path", "");
		bool saved = BMap_SaveRtLights(bm, out_p);
		int nl = bm->numlights;
		BMap_Free(bm);
		JSON_Free(jop);
		if (!saved)
			return err_json("failed writing .rtlights");
		strbuf_t rsb = {0};
		json_t *jr = JSON_New(JSON_OBJECT);
		JSON_SetBool(jr, "ok", true);
		JSON_SetString(jr, "path", out_p);
		JSON_SetNumber(jr, "lights", nl);
		JSON_Write(&rsb, jr, -1);
		JSON_Free(jr);
		return rsb.data;
	} else if (!strcmp(op, "add_box")) {
		float mins[3], maxs[3];
		read_vec3(JSON_Get(jop, "mins"), mins, -64, -64, 0);
		read_vec3(JSON_Get(jop, "maxs"), maxs, 64, 64, 16);
		const char *name = JSON_GetString(jop, "name", "");
		const char *mat = JSON_GetString(jop, "material", "textures/dev/grid");
		int contents = parse_contents(JSON_GetString(jop, "contents", "solid"));
		uint32_t model_index = (uint32_t)BW_MAX(0, (int)JSON_GetNumber(jop, "model_index", 0));
		ok = BMap_AddBox(bm, name, mins, maxs, mat, contents, model_index) >= 0;
		fail_msg = "add_box requires non-degenerate mins/maxs";
	} else if (!strcmp(op, "add_prism")) {
		const json_t *pts = JSON_Get(jop, "points");
		int n = JSON_IsArray(pts) ? pts->count : 0;
		if (n < 3) {
			ok = false;
			fail_msg = "add_prism requires at least 3 2D points";
		} else {
			float (*poly)[2] = Mem_Alloc(sizeof(float) * 2 * (size_t)n);
			int idx = 0;
			JSON_FOREACH(jp, pts) {
				read_vec2(jp, poly[idx++], 0, 0);
			}
			float zmin = (float)JSON_GetNumber(jop, "zmin", 0.0);
			float zmax = (float)JSON_GetNumber(jop, "zmax", 128.0);
			const char *name = JSON_GetString(jop, "name", "");
			const char *mat = JSON_GetString(jop, "material", "textures/dev/grid");
			int contents = parse_contents(JSON_GetString(jop, "contents", "solid"));
			uint32_t model_index = (uint32_t)BW_MAX(0, (int)JSON_GetNumber(jop, "model_index", 0));
			ok = BMap_AddPolygonPrism(bm, name, poly, n, zmin, zmax, mat, contents, model_index) >= 0;
			Mem_Free(poly);
			fail_msg = "add_prism failed (degenerate polygon or zero height)";
		}
	} else if (!strcmp(op, "extrude_face")) {
		int mesh = (int)JSON_GetNumber(jop, "mesh", -1);
		int face = (int)JSON_GetNumber(jop, "face", -1);
		float dist = (float)JSON_GetNumber(jop, "distance", 16.0);
		ok = BMap_ExtrudeFace(bm, mesh, face, dist);
		fail_msg = "extrude_face failed (bad mesh or face index)";
	} else if (!strcmp(op, "push_face")) {
		int mesh = (int)JSON_GetNumber(jop, "mesh", -1);
		int face = (int)JSON_GetNumber(jop, "face", -1);
		float dist = (float)JSON_GetNumber(jop, "distance", 16.0);
		ok = BMap_PushFace(bm, mesh, face, dist);
		fail_msg = "push_face failed (bad mesh or face index)";
	} else if (!strcmp(op, "translate_face")) {
		int mesh = (int)JSON_GetNumber(jop, "mesh", -1);
		int face = (int)JSON_GetNumber(jop, "face", -1);
		float delta[3];
		read_vec3(JSON_Get(jop, "delta"), delta, 0, 0, 0);
		ok = BMap_TranslateFace(bm, mesh, face, delta);
		fail_msg = "translate_face failed";
	} else if (!strcmp(op, "translate_mesh")) {
		int mesh = (int)JSON_GetNumber(jop, "mesh", -1);
		float delta[3];
		read_vec3(JSON_Get(jop, "delta"), delta, 0, 0, 0);
		ok = BMap_TranslateMesh(bm, mesh, delta);
		fail_msg = "translate_mesh failed";
	} else if (!strcmp(op, "scale_face")) {
		int mesh = (int)JSON_GetNumber(jop, "mesh", -1);
		int face = (int)JSON_GetNumber(jop, "face", -1);
		float factor = (float)JSON_GetNumber(jop, "factor", 1.0);
		ok = BMap_ScaleFace(bm, mesh, face, factor);
		fail_msg = "scale_face failed";
	} else if (!strcmp(op, "inset_face")) {
		int mesh = (int)JSON_GetNumber(jop, "mesh", -1);
		int face = (int)JSON_GetNumber(jop, "face", -1);
		float amount = (float)JSON_GetNumber(jop, "amount", 8.0);
		ok = BMap_InsetFace(bm, mesh, face, amount);
		fail_msg = "inset_face failed";
	} else if (!strcmp(op, "bevel_edge")) {
		int mesh = (int)JSON_GetNumber(jop, "mesh", -1);
		int v0 = (int)JSON_GetNumber(jop, "v0", -1);
		int v1 = (int)JSON_GetNumber(jop, "v1", -1);
		float width = (float)JSON_GetNumber(jop, "width", 4.0);
		ok = BMap_BevelEdge(bm, mesh, v0, v1, width);
		fail_msg = "bevel_edge failed (shared edge not found)";
	} else if (!strcmp(op, "loop_cut")) {
		int mesh = (int)JSON_GetNumber(jop, "mesh", -1);
		int axis = (int)JSON_GetNumber(jop, "axis", 0);
		float coord = (float)JSON_GetNumber(jop, "coord", 0.0);
		ok = BMap_LoopCut(bm, mesh, axis, coord);
		fail_msg = "loop_cut did not cross any face";
	} else if (!strcmp(op, "carve_box")) {
		int mesh = (int)JSON_GetNumber(jop, "mesh", -1);
		float mins[3], maxs[3];
		read_vec3(JSON_Get(jop, "mins"), mins, -32, -32, 0);
		read_vec3(JSON_Get(jop, "maxs"), maxs, 32, 32, 96);
		ok = BMap_CarveBox(bm, mesh, mins, maxs);
		fail_msg = "carve_box failed (no overlap)";
	} else if (!strcmp(op, "align_uv") || !strcmp(op, "align_face_uv")) {
		int sm = (int)JSON_GetNumber(jop, "src_mesh", -1);
		int sf = (int)JSON_GetNumber(jop, "src_face", -1);
		int dm = (int)JSON_GetNumber(jop, "dst_mesh", -1);
		int df = (int)JSON_GetNumber(jop, "dst_face", -1);
		ok = BMap_AlignFaceUV(bm, sm, sf, dm, df);
		fail_msg = "align_uv failed";
	} else if (!strcmp(op, "add_light")) {
		float org[3], col[3], dir[3];
		read_vec3(JSON_Get(jop, "origin"), org, 0, 0, 96);
		read_vec3(JSON_Get(jop, "color"), col, 1, 1, 1);
		read_vec3(JSON_Get(jop, "dir"), dir, 0.3f, 0.2f, -0.9f);
		float radius = (float)JSON_GetNumber(jop, "radius", 320.0);
		float intensity = (float)JSON_GetNumber(jop, "intensity", 1.5);
		bool is_dir = JSON_GetBool(jop, "directional", false);
		const char *lname = JSON_GetString(jop, "name", "light");
		ok = BMap_AddLight(bm, lname, org, col, radius, intensity, is_dir, is_dir ? dir : NULL) >= 0;
		fail_msg = "add_light failed";
	} else if (!strcmp(op, "set_face_material")) {
		int mesh = (int)JSON_GetNumber(jop, "mesh", -1);
		int face = (int)JSON_GetNumber(jop, "face", -1);
		const char *mat = JSON_GetString(jop, "material", "");
		if (mesh >= 0 && mesh < bm->nummeshes && face >= 0 && face < bm->meshes[mesh].numfaces && *mat) {
			Str_Copy(bm->meshes[mesh].faces[face].material, mat, sizeof(bm->meshes[mesh].faces[face].material));
		} else {
			ok = false;
			fail_msg = "set_face_material failed";
		}
	} else if (!strcmp(op, "set_face_uv")) {
		int mesh = (int)JSON_GetNumber(jop, "mesh", -1);
		int face = (int)JSON_GetNumber(jop, "face", -1);
		if (mesh >= 0 && mesh < bm->nummeshes && face >= 0 && face < bm->meshes[mesh].numfaces) {
			bmap_face_t *f = &bm->meshes[mesh].faces[face];
			if (JSON_Get(jop, "uv_scale"))
				read_vec2(JSON_Get(jop, "uv_scale"), f->uv_scale, f->uv_scale[0], f->uv_scale[1]);
			if (JSON_Get(jop, "uv_offset"))
				read_vec2(JSON_Get(jop, "uv_offset"), f->uv_offset, f->uv_offset[0], f->uv_offset[1]);
			if (JSON_Get(jop, "uv_rot"))
				f->uv_rot = (float)JSON_GetNumber(jop, "uv_rot", f->uv_rot);
		} else {
			ok = false;
			fail_msg = "set_face_uv failed";
		}
	} else if (!strcmp(op, "set_mesh_contents")) {
		int mesh = (int)JSON_GetNumber(jop, "mesh", -1);
		if (mesh >= 0 && mesh < bm->nummeshes) {
			bm->meshes[mesh].contents = parse_contents(JSON_GetString(jop, "contents", "solid"));
		} else {
			ok = false;
			fail_msg = "set_mesh_contents failed";
		}
	} else if (!strcmp(op, "remove_mesh") || !strcmp(op, "delete_mesh")) {
		int mesh = (int)JSON_GetNumber(jop, "mesh", -1);
		if (mesh >= 0 && mesh < bm->nummeshes) {
			free_mesh(&bm->meshes[mesh]);
			if (mesh < bm->nummeshes - 1)
				memmove(&bm->meshes[mesh], &bm->meshes[mesh + 1],
				        sizeof(bmap_mesh_t) * (size_t)(bm->nummeshes - 1 - mesh));
			bm->nummeshes--;
		} else {
			ok = false;
			fail_msg = "remove_mesh failed";
		}
	} else {
		ok = false;
		fail_msg = "unknown bmap operation";
	}

	if (!ok) {
		BMap_Free(bm);
		JSON_Free(jop);
		return err_json(fail_msg);
	}

	strbuf_t bsb = {0};
	BMap_Write(bm, &bsb);
	BMap_Free(bm);
	JSON_Free(jop);
	return bsb.data;
}
