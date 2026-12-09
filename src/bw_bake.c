/* Bulwark Editor - Headless CPU lightmap + light-grid baker & FTEW v1 compiler.
 * ISC licence. */
#include "bw_bake.h"
#include "../thirdparty/bulwark-engine/src/common/ftew.h"
#include "../thirdparty/bulwark-engine/src/common/fs.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct {
	float origin[3];
	float color[3];
	float radius;
	float intensity;
	bool is_directional;
	bool cast_shadows;
	float dir[3]; /* pointing FROM light TOWARD scene */
} bake_light_t;

typedef struct {
	float p[3][3];
	float n[3];
} occluder_tri_t;

typedef struct {
	float xyz[3];
	float st[2];
	float rgba[4];
} ftew_vtx_t;

typedef struct {
	uint32_t mat_idx;
	uint32_t model_index;
	bool is_solid;
	bool is_convex;
	ftew_vtx_t *verts;
	int numverts, capverts;
	uint32_t *indices;
	int numindices, capindices;
} mesh_bucket_t;

typedef struct {
	uint32_t model_index;
	uint32_t contents;
	float mins[3], maxs[3];
	float (*planes)[4]; /* nx, ny, nz, dist */
	int numplanes;
} coll_hull_t;

/* --- Minimal valid PNG writer (zlib stored blocks + CRC32 + Adler32) -------- */

static void wr_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)((v >> 24) & 0xff);
	p[1] = (uint8_t)((v >> 16) & 0xff);
	p[2] = (uint8_t)((v >> 8) & 0xff);
	p[3] = (uint8_t)(v & 0xff);
}

static void wr_le32(strbuf_t *sb, uint32_t v)
{
	uint8_t b[4] = {(uint8_t)(v & 0xff), (uint8_t)((v >> 8) & 0xff),
	                (uint8_t)((v >> 16) & 0xff), (uint8_t)((v >> 24) & 0xff)};
	SB_Append(sb, (const char *)b, 4);
}

static void wr_f32(strbuf_t *sb, float f)
{
	uint32_t u;
	memcpy(&u, &f, 4);
	wr_le32(sb, u);
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len)
{
	crc = ~crc;
	for (size_t i = 0; i < len; i++) {
		crc ^= data[i];
		for (int b = 0; b < 8; b++)
			crc = (crc >> 1) ^ (0xedb88320u & -(crc & 1u));
	}
	return ~crc;
}

static void png_chunk(strbuf_t *sb, const char tag[4], const uint8_t *data, size_t len)
{
	uint8_t be[4];
	wr_be32(be, (uint32_t)len);
	SB_Append(sb, (const char *)be, 4);
	SB_Append(sb, tag, 4);
	if (len)
		SB_Append(sb, (const char *)data, len);
	uint32_t c = crc32_update(0, (const uint8_t *)tag, 4);
	if (len)
		c = crc32_update(c, data, len);
	wr_be32(be, c);
	SB_Append(sb, (const char *)be, 4);
}

static bool write_rgba_png(const char *path, int w, int h, const uint8_t *rgba)
{
	if (!path || !*path || w <= 0 || h <= 0 || !rgba)
		return false;
	size_t stride = (size_t)w * 4 + 1;
	size_t raw_len = stride * (size_t)h;
	uint8_t *raw = Mem_Alloc(raw_len);
	uint32_t s1 = 1, s2 = 0;
	for (int y = 0; y < h; y++) {
		uint8_t *row = raw + (size_t)y * stride;
		row[0] = 0; /* filter None */
		memcpy(row + 1, rgba + (size_t)y * (size_t)w * 4, (size_t)w * 4);
		for (size_t i = 0; i < stride; i++) {
			s1 = (s1 + row[i]) % 65521u;
			s2 = (s2 + s1) % 65521u;
		}
	}
	uint32_t adler = (s2 << 16) | s1;

	size_t num_blocks = (raw_len + 65534) / 65535;
	if (!num_blocks)
		num_blocks = 1;
	strbuf_t idat = {0};
	uint8_t zhdr[2] = {0x78, 0x01};
	SB_Append(&idat, (const char *)zhdr, 2);
	size_t off = 0;
	for (size_t bi = 0; bi < num_blocks; bi++) {
		size_t chunk = raw_len - off;
		if (chunk > 65535)
			chunk = 65535;
		bool final = (bi + 1 == num_blocks);
		uint16_t len16 = (uint16_t)chunk;
		uint16_t nlen16 = (uint16_t)(~len16);
		uint8_t bh[5] = {
			(uint8_t)(final ? 1 : 0),
			(uint8_t)(len16 & 0xff), (uint8_t)(len16 >> 8),
			(uint8_t)(nlen16 & 0xff), (uint8_t)(nlen16 >> 8)
		};
		SB_Append(&idat, (const char *)bh, 5);
		SB_Append(&idat, (const char *)(raw + off), chunk);
		off += chunk;
	}
	uint8_t ad[4];
	wr_be32(ad, adler);
	SB_Append(&idat, (const char *)ad, 4);
	Mem_Free(raw);

	strbuf_t png = {0};
	static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
	SB_Append(&png, (const char *)sig, 8);
	uint8_t ihdr[13];
	wr_be32(ihdr, (uint32_t)w);
	wr_be32(ihdr + 4, (uint32_t)h);
	ihdr[8] = 8; /* bit depth */
	ihdr[9] = 6; /* RGBA */
	ihdr[10] = 0;
	ihdr[11] = 0;
	ihdr[12] = 0;
	png_chunk(&png, "IHDR", ihdr, 13);
	png_chunk(&png, "IDAT", (const uint8_t *)idat.data, idat.len);
	png_chunk(&png, "IEND", NULL, 0);
	SB_Free(&idat);

	FILE *f = fopen(path, "wb");
	if (!f) {
		SB_Free(&png);
		return false;
	}
	bool ok = fwrite(png.data, 1, png.len, f) == png.len;
	fclose(f);
	SB_Free(&png);
	return ok;
}

/* --- Raycasting & Lighting --------------------------------------------------- */

static bool ray_tri(const float orig[3], const float dir[3], float max_t, const occluder_tri_t *tr)
{
	float e1[3], e2[3], h[3], s[3], q[3];
	VectorSubtract(tr->p[1], tr->p[0], e1);
	VectorSubtract(tr->p[2], tr->p[0], e2);
	CrossProduct(dir, e2, h);
	float a = DotProduct(e1, h);
	if (fabsf(a) < 1e-6f)
		return false;
	float f = 1.0f / a;
	VectorSubtract(orig, tr->p[0], s);
	float u = f * DotProduct(s, h);
	if (u < 0.0f || u > 1.0f)
		return false;
	CrossProduct(s, e1, q);
	float v = f * DotProduct(dir, q);
	if (v < 0.0f || u + v > 1.0f)
		return false;
	float t = f * DotProduct(e2, q);
	return t > 0.25f && t < max_t;
}

static bool ray_occluded(const float orig[3], const float dir[3], float max_t,
                         const occluder_tri_t *tris, int numtris)
{
	for (int i = 0; i < numtris; i++) {
		if (ray_tri(orig, dir, max_t, &tris[i]))
			return true;
	}
	return false;
}

static void eval_lighting(const float pos[3], const float normal[3], bool use_normal,
                          const float ambient[3], const bake_light_t *lights, int numlights,
                          const occluder_tri_t *tris, int numtris, float out_rgb[3])
{
	out_rgb[0] = ambient[0];
	out_rgb[1] = ambient[1];
	out_rgb[2] = ambient[2];

	float start[3];
	if (use_normal)
		VectorMA(pos, 0.75f, normal, start);
	else
		VectorCopy(pos, start);

	for (int li = 0; li < numlights; li++) {
		const bake_light_t *l = &lights[li];
		float ldir[3], dist, atten = 1.0f;
		if (l->is_directional) {
			/* l->dir points from light toward scene; reverse for vector to light */
			ldir[0] = -l->dir[0];
			ldir[1] = -l->dir[1];
			ldir[2] = -l->dir[2];
			if (VectorNormalize(ldir) < 1e-6f)
				continue;
			dist = 8192.0f;
		} else {
			VectorSubtract(l->origin, pos, ldir);
			dist = VectorNormalize(ldir);
			if (l->radius > 0.0f) {
				if (dist >= l->radius)
					continue;
				float x = 1.0f - (dist / l->radius);
				atten = x * x;
			} else {
				atten = 1.0f / (1.0f + dist * dist * 0.0001f);
			}
			dist = BW_MAX(0.0f, dist - 1.0f);
		}

		float ndotl = use_normal ? DotProduct(normal, ldir) : 0.75f;
		if (ndotl <= 0.0f)
			continue;

		if (l->cast_shadows && dist > 1.0f && ray_occluded(start, ldir, dist, tris, numtris))
			continue;

		float scale = ndotl * atten * l->intensity;
		out_rgb[0] += l->color[0] * scale;
		out_rgb[1] += l->color[1] * scale;
		out_rgb[2] += l->color[2] * scale;
	}

	for (int c = 0; c < 3; c++)
		out_rgb[c] = BW_CLAMP(out_rgb[c], 0.0f, 1.0f);
}

/* --- Light extraction -------------------------------------------------------- */

static void parse_vec3_str(const char *s, float out[3], float d0, float d1, float d2)
{
	out[0] = d0; out[1] = d1; out[2] = d2;
	if (!s || !*s)
		return;
	float tmp[4] = {0};
	if (Scene_ParseFloats(s, tmp, 3)) {
		out[0] = tmp[0]; out[1] = tmp[1]; out[2] = tmp[2];
	}
}

static void normalize_color255(float c[3])
{
	if (c[0] > 1.5f || c[1] > 1.5f || c[2] > 1.5f) {
		c[0] /= 255.0f;
		c[1] /= 255.0f;
		c[2] /= 255.0f;
	}
}

static void add_bake_light(bake_light_t **arr, int *n, int *cap, const bake_light_t *l)
{
	if (*n == *cap) {
		*cap = *cap ? *cap * 2 : 32;
		*arr = Mem_Realloc(*arr, sizeof(bake_light_t) * (size_t)(*cap));
	}
	(*arr)[(*n)++] = *l;
}

static void extract_lights_from_ents(const char *ents, bake_light_t **lights, int *nlights, int *cap,
                                     float ambient[3], char skyname[64])
{
	char tok[2048];
	const char *p = ents;
	while ((p = COM_Parse(p, tok, sizeof(tok)))) {
		if (strcmp(tok, "{"))
			continue;
		char cls[64] = "", origin_s[128] = "", angles_s[128] = "", color_s[128] = "", light_s[128] = "";
		char amb_s[128] = "", sky_s[64] = "";
		float pitch_override = 0.0f;
		bool has_pitch = false;
		while ((p = COM_Parse(p, tok, sizeof(tok))) && strcmp(tok, "}")) {
			char key[128], val[1024];
			Str_Copy(key, tok, sizeof(key));
			p = COM_Parse(p, tok, sizeof(tok));
			if (!p)
				break;
			Str_Copy(val, tok, sizeof(val));
			if (!Str_ICmp(key, "classname")) Str_Copy(cls, val, sizeof(cls));
			else if (!Str_ICmp(key, "origin")) Str_Copy(origin_s, val, sizeof(origin_s));
			else if (!Str_ICmp(key, "angles")) Str_Copy(angles_s, val, sizeof(angles_s));
			else if (!Str_ICmp(key, "_color") || !Str_ICmp(key, "color")) Str_Copy(color_s, val, sizeof(color_s));
			else if (!Str_ICmp(key, "_light") || !Str_ICmp(key, "light")) Str_Copy(light_s, val, sizeof(light_s));
			else if (!Str_ICmp(key, "_ambient") || !Str_ICmp(key, "ambient")) Str_Copy(amb_s, val, sizeof(amb_s));
			else if (!Str_ICmp(key, "skyname")) Str_Copy(sky_s, val, sizeof(sky_s));
			else if (!Str_ICmp(key, "pitch")) { pitch_override = (float)atof(val); has_pitch = true; }
		}
		if (!Str_ICmp(cls, "worldspawn")) {
			if (sky_s[0] && !skyname[0])
				Str_Copy(skyname, sky_s, 64);
			if (amb_s[0]) {
				float a[4] = {0};
				if (Scene_ParseFloats(amb_s, a, 3)) {
					normalize_color255(a);
					VectorCopy(a, ambient);
				} else if (Scene_ParseFloats(amb_s, a, 1)) {
					float v = a[0] > 1.5f ? a[0] / 255.0f : a[0];
					ambient[0] = ambient[1] = ambient[2] = v;
				}
			}
		} else if (!Str_ICmp(cls, "light") || !Str_ICmp(cls, "light_spot") || !Str_ICmp(cls, "light_environment")) {
			bake_light_t l;
			memset(&l, 0, sizeof(l));
			l.cast_shadows = true;
			l.radius = 280.0f;
			l.intensity = 1.0f;
			l.color[0] = l.color[1] = l.color[2] = 1.0f;
			parse_vec3_str(origin_s, l.origin, 0, 0, 0);
			if (light_s[0]) {
				float lv[4] = {0};
				if (Scene_ParseFloats(light_s, lv, 4)) {
					l.color[0] = lv[0]; l.color[1] = lv[1]; l.color[2] = lv[2];
					normalize_color255(l.color);
					l.radius = lv[3] > 1.0f ? lv[3] : 280.0f;
					l.intensity = lv[3] > 0.0f ? BW_CLAMP(lv[3] / 250.0f, 0.3f, 2.5f) : 1.0f;
				} else if (Scene_ParseFloats(light_s, lv, 1)) {
					l.radius = lv[0] > 1.0f ? lv[0] : 280.0f;
					l.intensity = BW_CLAMP(lv[0] / 250.0f, 0.25f, 2.5f);
				}
			}
			if (color_s[0]) {
				parse_vec3_str(color_s, l.color, 1, 1, 1);
				normalize_color255(l.color);
			}
			if (!Str_ICmp(cls, "light_environment")) {
				float ang[3] = {45, 45, 0}, fwd[3];
				parse_vec3_str(angles_s, ang, 45, 45, 0);
				if (has_pitch)
					ang[0] = -pitch_override;
				AngleVectors(ang, fwd, NULL, NULL);
				l.is_directional = true;
				VectorCopy(fwd, l.dir);
				VectorNormalize(l.dir);
			}
			add_bake_light(lights, nlights, cap, &l);
		}
	}
}

static void extract_rtlights(const char *rt_text, bake_light_t **lights, int *nlights, int *cap)
{
	if (!rt_text || !*rt_text)
		return;
	char line[1024], tok[128];
	const char *p = rt_text;
	while (*p) {
		size_t n = strcspn(p, "\n");
		Str_Copy(line, p, BW_MIN(sizeof(line), n + 1));
		p += n + (p[n] == '\n');
		const char *s = line;
		while (*s == ' ' || *s == '\t' || *s == '\r')
			s++;
		if (!*s || (s[0] == '/' && s[1] == '/'))
			continue;
		bool noshadow = (*s == '!');
		if (noshadow)
			s++;
		float v[8];
		int nv = 0;
		while ((s = COM_Parse(s, tok, sizeof(tok))) && nv < 8)
			v[nv++] = (float)atof(tok);
		if (nv < 7)
			continue;
		bake_light_t l;
		memset(&l, 0, sizeof(l));
		l.origin[0] = v[0]; l.origin[1] = v[1]; l.origin[2] = v[2];
		l.radius = v[3] > 0 ? v[3] : 200.0f;
		l.color[0] = v[4]; l.color[1] = v[5]; l.color[2] = v[6];
		l.intensity = 1.0f;
		l.cast_shadows = !noshadow;
		add_bake_light(lights, nlights, cap, &l);
	}
}

/* --- FTEW helpers ------------------------------------------------------------ */

static void sanitize_mat_path(const char *in, char out[64])
{
	char tmp[64];
	size_t o = 0;
	if (!in || !*in)
		in = "textures/dev/grid";
	while (*in == '/')
		in++;
	for (; *in && o + 1 < sizeof(tmp); in++) {
		unsigned char c = (unsigned char)*in;
		if (c == '\\')
			c = '/';
		else if (c < 33 || c > 126 || c == '"' || c == ':' || c == ';')
			c = '_';
		tmp[o++] = (char)c;
	}
	tmp[o] = 0;
	if (!tmp[0] || strstr(tmp, ".."))
		Str_Copy(out, "textures/dev/grid", 64);
	else
		Str_Copy(out, tmp, 64);
}

static uint32_t intern_mat(char (**mats)[64], int *nmats, const char *raw)
{
	char clean[64];
	sanitize_mat_path(raw, clean);
	for (int i = 0; i < *nmats; i++) {
		if (!strcmp((*mats)[i], clean))
			return (uint32_t)i;
	}
	*mats = Mem_Realloc(*mats, 64u * (size_t)(*nmats + 1));
	Str_Copy((*mats)[*nmats], clean, 64);
	return (uint32_t)(*nmats)++;
}

static mesh_bucket_t *get_bucket(mesh_bucket_t **buckets, int *nbuckets, uint32_t mat_idx,
                                 uint32_t model_index, bool is_solid, bool is_convex)
{
	for (int i = 0; i < *nbuckets; i++) {
		mesh_bucket_t *b = &(*buckets)[i];
		if (b->mat_idx == mat_idx && b->model_index == model_index &&
		    b->is_solid == is_solid && b->is_convex == is_convex &&
		    b->numverts < 60000 && (b->numindices / 3) < 48000)
			return b;
	}
	*buckets = Mem_Realloc(*buckets, sizeof(mesh_bucket_t) * (size_t)(*nbuckets + 1));
	mesh_bucket_t *b = &(*buckets)[(*nbuckets)++];
	memset(b, 0, sizeof(*b));
	b->mat_idx = mat_idx;
	b->model_index = model_index;
	b->is_solid = is_solid;
	b->is_convex = is_convex;
	return b;
}

static uint32_t bucket_add_vert(mesh_bucket_t *b, const float xyz[3], const float st[2], const float rgba[4])
{
	if (b->numverts == b->capverts) {
		b->capverts = b->capverts ? b->capverts * 2 : 256;
		b->verts = Mem_Realloc(b->verts, sizeof(ftew_vtx_t) * (size_t)b->capverts);
	}
	ftew_vtx_t *v = &b->verts[b->numverts];
	VectorCopy(xyz, v->xyz);
	v->st[0] = st[0]; v->st[1] = st[1];
	v->rgba[0] = rgba[0]; v->rgba[1] = rgba[1]; v->rgba[2] = rgba[2]; v->rgba[3] = rgba[3];
	return (uint32_t)b->numverts++;
}

static void bucket_add_tri(mesh_bucket_t *b, uint32_t i0, uint32_t i1, uint32_t i2)
{
	if (b->numindices + 3 > b->capindices) {
		b->capindices = b->capindices ? b->capindices * 2 : 512;
		b->indices = Mem_Realloc(b->indices, sizeof(uint32_t) * (size_t)b->capindices);
	}
	b->indices[b->numindices++] = i0;
	b->indices[b->numindices++] = i1;
	b->indices[b->numindices++] = i2;
}

static void emit_lit_tri_recursive(mesh_bucket_t *b, const float p0[3], const float p1[3], const float p2[3],
                                   const float st0[2], const float st1[2], const float st2[2],
                                   const float normal[3], float subdiv, int depth,
                                   const float ambient[3], const bake_light_t *lights, int nlights,
                                   const occluder_tri_t *occl, int noccl)
{
	float e01 = sqrtf((p1[0]-p0[0])*(p1[0]-p0[0]) + (p1[1]-p0[1])*(p1[1]-p0[1]) + (p1[2]-p0[2])*(p1[2]-p0[2]));
	float e12 = sqrtf((p2[0]-p1[0])*(p2[0]-p1[0]) + (p2[1]-p1[1])*(p2[1]-p1[1]) + (p2[2]-p1[2])*(p2[2]-p1[2]));
	float e20 = sqrtf((p0[0]-p2[0])*(p0[0]-p2[0]) + (p0[1]-p2[1])*(p0[1]-p2[1]) + (p0[2]-p2[2])*(p0[2]-p2[2]));
	float maxe = BW_MAX(e01, BW_MAX(e12, e20));

	if (subdiv > 0.0f && depth < 3 && maxe > subdiv * 1.35f) {
		float m01[3], m12[3], m20[3], stm01[2], stm12[2], stm20[2];
		for (int k = 0; k < 3; k++) {
			m01[k] = 0.5f * (p0[k] + p1[k]);
			m12[k] = 0.5f * (p1[k] + p2[k]);
			m20[k] = 0.5f * (p2[k] + p0[k]);
		}
		for (int k = 0; k < 2; k++) {
			stm01[k] = 0.5f * (st0[k] + st1[k]);
			stm12[k] = 0.5f * (st1[k] + st2[k]);
			stm20[k] = 0.5f * (st2[k] + st0[k]);
		}
		emit_lit_tri_recursive(b, p0, m01, m20, st0, stm01, stm20, normal, subdiv, depth + 1, ambient, lights, nlights, occl, noccl);
		emit_lit_tri_recursive(b, m01, p1, m12, stm01, st1, stm12, normal, subdiv, depth + 1, ambient, lights, nlights, occl, noccl);
		emit_lit_tri_recursive(b, m20, m12, p2, stm20, stm12, st2, normal, subdiv, depth + 1, ambient, lights, nlights, occl, noccl);
		emit_lit_tri_recursive(b, m01, m12, m20, stm01, stm12, stm20, normal, subdiv, depth + 1, ambient, lights, nlights, occl, noccl);
		return;
	}

	float c0[4] = {0, 0, 0, 1}, c1[4] = {0, 0, 0, 1}, c2[4] = {0, 0, 0, 1};
	eval_lighting(p0, normal, true, ambient, lights, nlights, occl, noccl, c0);
	eval_lighting(p1, normal, true, ambient, lights, nlights, occl, noccl, c1);
	eval_lighting(p2, normal, true, ambient, lights, nlights, occl, noccl, c2);
	uint32_t i0 = bucket_add_vert(b, p0, st0, c0);
	uint32_t i1 = bucket_add_vert(b, p1, st1, c1);
	uint32_t i2 = bucket_add_vert(b, p2, st2, c2);
	bucket_add_tri(b, i0, i1, i2);
}

static void add_convex_plane(coll_hull_t *ch, const float n[3], float d)
{
	if (ch->numplanes >= 64)
		return;
	float nn[3] = {n[0], n[1], n[2]};
	if (VectorNormalize(nn) < 1e-5f)
		return;
	for (int i = 0; i < ch->numplanes; i++) {
		const float *p = ch->planes[i];
		if (DotProduct(p, nn) > 0.9995f && fabsf(p[3] - d) < 0.05f)
			return;
	}
	ch->planes = Mem_Realloc(ch->planes, sizeof(float) * 4 * (size_t)(ch->numplanes + 1));
	ch->planes[ch->numplanes][0] = nn[0];
	ch->planes[ch->numplanes][1] = nn[1];
	ch->planes[ch->numplanes][2] = nn[2];
	ch->planes[ch->numplanes][3] = d;
	ch->numplanes++;
}

void BWBake_DefaultOpts(bwbake_opts_t *opts)
{
	memset(opts, 0, sizeof(*opts));
	opts->subdivide_size = 64.0f;
	opts->embed_scene_ents = false;
	opts->write_lightmap_atlas = false;
	opts->atlas_tile_size = 8;
	opts->atlas_dim = 256;
	opts->grid_step = 64.0f;
}

bool BWBake_CompileWorld(const bmap_t *bm, const scenefile_t *scene, const char *rtlights_text,
                         const bwbake_opts_t *in_opts, uint8_t **out_ftew, size_t *out_len,
                         bwbake_report_t *report)
{
	double t_start = Sys_Milliseconds();
	bwbake_opts_t opts;
	if (in_opts)
		opts = *in_opts;
	else
		BWBake_DefaultOpts(&opts);

	bwbake_report_t rep;
	memset(&rep, 0, sizeof(rep));

	if (!bm) {
		Str_Copy(rep.error, "null bmap", sizeof(rep.error));
		if (report) *report = rep;
		return false;
	}

	float ambient[3] = {bm->ambient[0], bm->ambient[1], bm->ambient[2]};
	char skyname[64];
	Str_Copy(skyname, bm->skyname, sizeof(skyname));

	/* 1. Gather lights from .bmap, .scene, and .rtlights */
	bake_light_t *lights = NULL;
	int nlights = 0, caplights = 0;
	for (int i = 0; i < bm->numlights; i++) {
		const bmap_light_t *src = &bm->lights[i];
		bake_light_t l;
		memset(&l, 0, sizeof(l));
		VectorCopy(src->origin, l.origin);
		VectorCopy(src->color, l.color);
		l.radius = src->radius > 0 ? src->radius : 256.0f;
		l.intensity = src->intensity > 0 ? src->intensity : 1.0f;
		l.is_directional = src->is_directional;
		l.cast_shadows = true;
		VectorCopy(src->dir, l.dir);
		add_bake_light(&lights, &nlights, &caplights, &l);
	}

	strbuf_t scene_ents = {0};
	if (scene) {
		scene_prefabcache_t *pc = Scene_NewPrefabCache();
		scenefile_t *res = Scene_Resolve(scene, Scene_PrefabCacheLoad, pc);
		if (res) {
			scene_entinfo_t info;
			Scene_BuildEntities(res, NULL, &scene_ents, &info);
			if (scene_ents.data)
				extract_lights_from_ents(scene_ents.data, &lights, &nlights, &caplights, ambient, skyname);
			Scene_Free(res);
		}
		Scene_FreePrefabCache(pc);
	}
	if (rtlights_text && *rtlights_text)
		extract_rtlights(rtlights_text, &lights, &nlights, &caplights);

	/* 2. Build shadow occluder triangle soup from SOLID meshes */
	occluder_tri_t *occl = NULL;
	int noccl = 0, capoccl = 0;
	for (int mi = 0; mi < bm->nummeshes; mi++) {
		const bmap_mesh_t *m = &bm->meshes[mi];
		if (m->contents != BMAP_CONTENTS_SOLID)
			continue;
		for (int fi = 0; fi < m->numfaces; fi++) {
			const bmap_face_t *f = &m->faces[fi];
			if (f->numverts < 3)
				continue;
			float n[3];
			BMap_FaceNormal(m, f, n);
			for (int k = 1; k + 1 < f->numverts; k++) {
				if (noccl == capoccl) {
					capoccl = capoccl ? capoccl * 2 : 128;
					occl = Mem_Realloc(occl, sizeof(occluder_tri_t) * (size_t)capoccl);
				}
				occluder_tri_t *tr = &occl[noccl++];
				VectorCopy(m->verts[f->verts[0]], tr->p[0]);
				VectorCopy(m->verts[f->verts[k]], tr->p[1]);
				VectorCopy(m->verts[f->verts[k + 1]], tr->p[2]);
				VectorCopy(n, tr->n);
			}
		}
	}

	/* 3. Build visible mesh buckets & convex collision hulls */
	char (*mats)[64] = NULL;
	int nmats = 0;
	mesh_bucket_t *buckets = NULL;
	int nbuckets = 0;
	coll_hull_t *hulls = NULL;
	int nhulls = 0;
	uint32_t max_model = 0;

	/* Optional 2D lightmap atlas setup */
	uint8_t *atlas_rgba = NULL;
	int atlas_dim = opts.atlas_dim > 0 ? opts.atlas_dim : 256;
	int tile = opts.atlas_tile_size > 0 ? opts.atlas_tile_size : 8;
	int tiles_per_row = atlas_dim / tile;
	int atlas_tiles = 0;
	if (opts.write_lightmap_atlas && tiles_per_row > 0)
		atlas_rgba = Mem_Alloc((size_t)atlas_dim * (size_t)atlas_dim * 4);

	float wmin[3] = {1e30f, 1e30f, 1e30f}, wmax[3] = {-1e30f, -1e30f, -1e30f};

	for (int mi = 0; mi < bm->nummeshes; mi++) {
		const bmap_mesh_t *m = &bm->meshes[mi];
		if (m->model_index > max_model)
			max_model = m->model_index;
		for (int v = 0; v < m->numverts; v++) {
			for (int k = 0; k < 3; k++) {
				wmin[k] = BW_MIN(wmin[k], m->verts[v][k]);
				wmax[k] = BW_MAX(wmax[k], m->verts[v][k]);
			}
		}
		bool is_convex = BMap_MeshIsConvex(m);
		bool has_coll = (m->contents == BMAP_CONTENTS_SOLID || m->contents == BMAP_CONTENTS_CLIP ||
		                 m->contents == BMAP_CONTENTS_TRIGGER);
		if (has_coll && is_convex) {
			float bmin[3], bmax[3];
			BMap_MeshBounds(m, bmin, bmax);
			if (bmin[0] < bmax[0] && bmin[1] < bmax[1] && bmin[2] < bmax[2]) {
				hulls = Mem_Realloc(hulls, sizeof(coll_hull_t) * (size_t)(nhulls + 1));
				coll_hull_t *ch = &hulls[nhulls++];
				memset(ch, 0, sizeof(*ch));
				ch->model_index = m->model_index;
				ch->contents = 1;
				VectorCopy(bmin, ch->mins);
				VectorCopy(bmax, ch->maxs);
				for (int fi = 0; fi < m->numfaces; fi++) {
					float n[3];
					BMap_FaceNormal(m, &m->faces[fi], n);
					add_convex_plane(ch, n, DotProduct(n, m->verts[m->faces[fi].verts[0]]));
				}
				/* Add 6 axial bevel planes */
				for (int k = 0; k < 3; k++) {
					float ax[3] = {0, 0, 0};
					ax[k] = 1.0f;
					add_convex_plane(ch, ax, bmax[k]);
					ax[k] = -1.0f;
					add_convex_plane(ch, ax, -bmin[k]);
				}
				if (ch->numplanes < 4) {
					Mem_Free(ch->planes);
					nhulls--;
				}
			}
		}

		bool is_visible = (m->contents == BMAP_CONTENTS_SOLID || m->contents == BMAP_CONTENTS_DETAIL);
		if (!is_visible)
			continue;

		bool inst_collide = (m->contents == BMAP_CONTENTS_SOLID && !is_convex);

		for (int fi = 0; fi < m->numfaces; fi++) {
			const bmap_face_t *f = &m->faces[fi];
			if (f->numverts < 3)
				continue;
			uint32_t mat_idx = intern_mat(&mats, &nmats, f->material);
			mesh_bucket_t *b = get_bucket(&buckets, &nbuckets, mat_idx, m->model_index,
			                              inst_collide, is_convex);
			float normal[3];
			BMap_FaceNormal(m, f, normal);

			/* Optional atlas tile bake for this face */
			if (atlas_rgba && atlas_tiles < tiles_per_row * tiles_per_row) {
				int tx = (atlas_tiles % tiles_per_row) * tile;
				int ty = (atlas_tiles / tiles_per_row) * tile;
				const float *p0 = m->verts[f->verts[0]];
				const float *p1 = m->verts[f->verts[1]];
				const float *p2 = m->verts[f->verts[f->numverts - 1]];
				for (int ly = 0; ly < tile; ly++) {
					for (int lx = 0; lx < tile; lx++) {
						float u = (lx + 0.5f) / (float)tile;
						float v = (ly + 0.5f) / (float)tile;
						float pos[3], lrgb[3];
						for (int k = 0; k < 3; k++)
							pos[k] = p0[k] + (p1[k] - p0[k]) * u + (p2[k] - p0[k]) * v;
						eval_lighting(pos, normal, true, ambient, lights, nlights, occl, noccl, lrgb);
						uint8_t *px = atlas_rgba + ((size_t)(ty + ly) * (size_t)atlas_dim + (size_t)(tx + lx)) * 4;
						px[0] = (uint8_t)BW_CLAMP(lrgb[0] * 255.0f + 0.5f, 0.0f, 255.0f);
						px[1] = (uint8_t)BW_CLAMP(lrgb[1] * 255.0f + 0.5f, 0.0f, 255.0f);
						px[2] = (uint8_t)BW_CLAMP(lrgb[2] * 255.0f + 0.5f, 0.0f, 255.0f);
						px[3] = 255;
					}
				}
				atlas_tiles++;
			}

			if (f->numverts == 4 && opts.subdivide_size > 0.0f) {
				const float *q[4] = {
					m->verts[f->verts[0]], m->verts[f->verts[1]],
					m->verts[f->verts[2]], m->verts[f->verts[3]]
				};
				float stq[4][2];
				for (int k = 0; k < 4; k++) {
					if (f->manual_uv && f->uvs) {
						stq[k][0] = f->uvs[k][0]; stq[k][1] = f->uvs[k][1];
					} else {
						BMap_EvalWorldUV(q[k], normal, f, stq[k]);
					}
				}
				float d01 = sqrtf((q[1][0]-q[0][0])*(q[1][0]-q[0][0]) + (q[1][1]-q[0][1])*(q[1][1]-q[0][1]) + (q[1][2]-q[0][2])*(q[1][2]-q[0][2]));
				float d23 = sqrtf((q[2][0]-q[3][0])*(q[2][0]-q[3][0]) + (q[2][1]-q[3][1])*(q[2][1]-q[3][1]) + (q[2][2]-q[3][2])*(q[2][2]-q[3][2]));
				float d03 = sqrtf((q[3][0]-q[0][0])*(q[3][0]-q[0][0]) + (q[3][1]-q[0][1])*(q[3][1]-q[0][1]) + (q[3][2]-q[0][2])*(q[3][2]-q[0][2]));
				float d12 = sqrtf((q[2][0]-q[1][0])*(q[2][0]-q[1][0]) + (q[2][1]-q[1][1])*(q[2][1]-q[1][1]) + (q[2][2]-q[1][2])*(q[2][2]-q[1][2]));
				int nu = BW_CLAMP((int)ceilf(BW_MAX(d01, d23) / opts.subdivide_size), 1, 16);
				int nv = BW_CLAMP((int)ceilf(BW_MAX(d03, d12) / opts.subdivide_size), 1, 16);

				uint32_t *grid_idx = Mem_Alloc(sizeof(uint32_t) * (size_t)((nu + 1) * (nv + 1)));
				for (int j = 0; j <= nv; j++) {
					float tv = (float)j / (float)nv;
					for (int i = 0; i <= nu; i++) {
						float tu = (float)i / (float)nu;
						float p[3], st[2], rgba[4] = {0, 0, 0, 1};
						for (int k = 0; k < 3; k++) {
							float top = q[0][k] + (q[1][k] - q[0][k]) * tu;
							float bot = q[3][k] + (q[2][k] - q[3][k]) * tu;
							p[k] = top + (bot - top) * tv;
						}
						for (int k = 0; k < 2; k++) {
							float top = stq[0][k] + (stq[1][k] - stq[0][k]) * tu;
							float bot = stq[3][k] + (stq[2][k] - stq[3][k]) * tu;
							st[k] = top + (bot - top) * tv;
						}
						eval_lighting(p, normal, true, ambient, lights, nlights, occl, noccl, rgba);
						grid_idx[j * (nu + 1) + i] = bucket_add_vert(b, p, st, rgba);
					}
				}
				for (int j = 0; j < nv; j++) {
					for (int i = 0; i < nu; i++) {
						uint32_t i00 = grid_idx[j * (nu + 1) + i];
						uint32_t i10 = grid_idx[j * (nu + 1) + (i + 1)];
						uint32_t i11 = grid_idx[(j + 1) * (nu + 1) + (i + 1)];
						uint32_t i01 = grid_idx[(j + 1) * (nu + 1) + i];
						bucket_add_tri(b, i00, i10, i11);
						bucket_add_tri(b, i00, i11, i01);
					}
				}
				Mem_Free(grid_idx);
			} else {
				const float *p0 = m->verts[f->verts[0]];
				float st0[2];
				if (f->manual_uv && f->uvs) { st0[0] = f->uvs[0][0]; st0[1] = f->uvs[0][1]; }
				else BMap_EvalWorldUV(p0, normal, f, st0);
				for (int k = 1; k + 1 < f->numverts; k++) {
					const float *p1 = m->verts[f->verts[k]];
					const float *p2 = m->verts[f->verts[k + 1]];
					float st1[2], st2[2];
					if (f->manual_uv && f->uvs) {
						st1[0] = f->uvs[k][0]; st1[1] = f->uvs[k][1];
						st2[0] = f->uvs[k + 1][0]; st2[1] = f->uvs[k + 1][1];
					} else {
						BMap_EvalWorldUV(p1, normal, f, st1);
						BMap_EvalWorldUV(p2, normal, f, st2);
					}
					emit_lit_tri_recursive(b, p0, p1, p2, st0, st1, st2, normal, opts.subdivide_size, 0,
					                       ambient, lights, nlights, occl, noccl);
				}
			}
		}
	}

	/* 4. Optional lightmap atlas PNG & 3D ambient light-grid JSON */
	if (atlas_rgba && opts.out_atlas_png[0])
		write_rgba_png(opts.out_atlas_png, atlas_dim, atlas_dim, atlas_rgba);
	Mem_Free(atlas_rgba);

	int lgrid_cells = 0;
	if (opts.write_lightmap_atlas && opts.out_lgrid_json[0] && wmin[0] < wmax[0]) {
		float step = opts.grid_step > 8.0f ? opts.grid_step : 64.0f;
		int gx = BW_CLAMP((int)ceilf((wmax[0] - wmin[0]) / step) + 1, 1, 24);
		int gy = BW_CLAMP((int)ceilf((wmax[1] - wmin[1]) / step) + 1, 1, 24);
		int gz = BW_CLAMP((int)ceilf((wmax[2] - wmin[2]) / step) + 1, 1, 16);
		json_t *lg = JSON_New(JSON_OBJECT);
		json_t *orig = JSON_New(JSON_ARRAY);
		for (int k = 0; k < 3; k++) JSON_Append(orig, JSON_NewNumber(wmin[k]));
		JSON_Set(lg, "origin", orig);
		json_t *sz = JSON_New(JSON_ARRAY);
		for (int k = 0; k < 3; k++) JSON_Append(sz, JSON_NewNumber(step));
		JSON_Set(lg, "size", sz);
		json_t *bnd = JSON_New(JSON_ARRAY);
		JSON_Append(bnd, JSON_NewNumber(gx));
		JSON_Append(bnd, JSON_NewNumber(gy));
		JSON_Append(bnd, JSON_NewNumber(gz));
		JSON_Set(lg, "bounds", bnd);
		json_t *cells = JSON_New(JSON_ARRAY);
		float up[3] = {0, 0, 1};
		for (int z = 0; z < gz; z++)
			for (int y = 0; y < gy; y++)
				for (int x = 0; x < gx; x++) {
					float p[3] = {wmin[0] + x * step, wmin[1] + y * step, wmin[2] + z * step};
					float c[3];
					eval_lighting(p, up, false, ambient, lights, nlights, occl, noccl, c);
					json_t *jc = JSON_New(JSON_ARRAY);
					JSON_Append(jc, JSON_NewNumber((int)(c[0] * 255.0f + 0.5f)));
					JSON_Append(jc, JSON_NewNumber((int)(c[1] * 255.0f + 0.5f)));
					JSON_Append(jc, JSON_NewNumber((int)(c[2] * 255.0f + 0.5f)));
					JSON_Append(cells, jc);
					lgrid_cells++;
				}
		JSON_Set(lg, "cells", cells);
		strbuf_t lsb = {0};
		JSON_Write(&lsb, lg, 2);
		JSON_Free(lg);
		FILE *lf = fopen(opts.out_lgrid_json, "wb");
		if (lf) {
			fwrite(lsb.data, 1, lsb.len, lf);
			fclose(lf);
		}
		SB_Free(&lsb);
	}

	/* 5. Build the five FTEW v1 sections in exact order: MATL, MESH, INST, COLL, ENTS */
	strbuf_t sec_matl = {0}, sec_mesh = {0}, sec_inst = {0}, sec_coll = {0}, sec_ents = {0};

	for (int i = 0; i < nmats; i++) {
		uint32_t l = (uint32_t)strlen(mats[i]);
		wr_le32(&sec_matl, l);
		SB_Append(&sec_matl, mats[i], l);
	}

	uint32_t total_tris = 0;
	int out_meshes = 0, out_insts = 0;
	for (int i = 0; i < nbuckets; i++) {
		const mesh_bucket_t *b = &buckets[i];
		if (b->numverts < 3 || b->numindices < 3)
			continue;
		wr_le32(&sec_mesh, b->mat_idx);
		wr_le32(&sec_mesh, (uint32_t)b->numverts);
		wr_le32(&sec_mesh, (uint32_t)b->numindices);
		for (int v = 0; v < b->numverts; v++) {
			for (int k = 0; k < 3; k++) wr_f32(&sec_mesh, b->verts[v].xyz[k]);
			for (int k = 0; k < 2; k++) wr_f32(&sec_mesh, b->verts[v].st[k]);
			for (int k = 0; k < 4; k++) wr_f32(&sec_mesh, b->verts[v].rgba[k]);
		}
		for (int idx = 0; idx < b->numindices; idx++)
			wr_le32(&sec_mesh, b->indices[idx]);

		/* Identity transform instance */
		wr_le32(&sec_inst, (uint32_t)out_meshes);
		wr_le32(&sec_inst, b->model_index);
		wr_le32(&sec_inst, b->is_solid ? (FTEW_INST_VISIBLE | FTEW_INST_COLLIDE) : FTEW_INST_VISIBLE);
		float xf[12] = {1, 0, 0,  0, 1, 0,  0, 0, 1,  0, 0, 0};
		for (int k = 0; k < 12; k++)
			wr_f32(&sec_inst, xf[k]);

		out_meshes++;
		out_insts++;
		total_tris += (uint32_t)(b->numindices / 3);
	}

	for (int i = 0; i < nhulls; i++) {
		const coll_hull_t *ch = &hulls[i];
		wr_le32(&sec_coll, ch->model_index);
		wr_le32(&sec_coll, ch->contents);
		for (int k = 0; k < 3; k++) wr_f32(&sec_coll, ch->mins[k]);
		for (int k = 0; k < 3; k++) wr_f32(&sec_coll, ch->maxs[k]);
		wr_le32(&sec_coll, (uint32_t)ch->numplanes);
		for (int p = 0; p < ch->numplanes; p++)
			for (int k = 0; k < 4; k++)
				wr_f32(&sec_coll, ch->planes[p][k]);
	}

	/* ENTS lump (must be NUL-terminated, no embedded NULs) */
	SB_AppendStr(&sec_ents, "{\n\"classname\" \"worldspawn\"\n");
	if (skyname[0])
		SB_Printf(&sec_ents, "\"skyname\" \"%s\"\n", skyname);
	SB_AppendStr(&sec_ents, "}\n");
	if (opts.embed_scene_ents && scene_ents.data && scene_ents.len > 0)
		SB_Append(&sec_ents, scene_ents.data, scene_ents.len);
	char nul = '\0';
	SB_Append(&sec_ents, &nul, 1);

	/* 6. Assemble contiguous FTEW binary */
	uint32_t off_matl = FTEW_HEADER_SIZE;
	uint32_t off_mesh = off_matl + (uint32_t)sec_matl.len;
	uint32_t off_inst = off_mesh + (uint32_t)sec_mesh.len;
	uint32_t off_coll = off_inst + (uint32_t)sec_inst.len;
	uint32_t off_ents = off_coll + (uint32_t)sec_coll.len;
	uint32_t total_size = off_ents + (uint32_t)sec_ents.len;

	strbuf_t ftew = {0};
	SB_Append(&ftew, "FTEW", 4);
	wr_le32(&ftew, 1);
	wr_le32(&ftew, total_size);
	wr_le32(&ftew, max_model + 1);

	SB_Append(&ftew, "MATL", 4); wr_le32(&ftew, off_matl); wr_le32(&ftew, (uint32_t)sec_matl.len); wr_le32(&ftew, (uint32_t)nmats);
	SB_Append(&ftew, "MESH", 4); wr_le32(&ftew, off_mesh); wr_le32(&ftew, (uint32_t)sec_mesh.len); wr_le32(&ftew, (uint32_t)out_meshes);
	SB_Append(&ftew, "INST", 4); wr_le32(&ftew, off_inst); wr_le32(&ftew, (uint32_t)sec_inst.len); wr_le32(&ftew, (uint32_t)out_insts);
	SB_Append(&ftew, "COLL", 4); wr_le32(&ftew, off_coll); wr_le32(&ftew, (uint32_t)sec_coll.len); wr_le32(&ftew, (uint32_t)nhulls);
	SB_Append(&ftew, "ENTS", 4); wr_le32(&ftew, off_ents); wr_le32(&ftew, (uint32_t)sec_ents.len); wr_le32(&ftew, 1);

	if (sec_matl.len) SB_Append(&ftew, sec_matl.data, sec_matl.len);
	if (sec_mesh.len) SB_Append(&ftew, sec_mesh.data, sec_mesh.len);
	if (sec_inst.len) SB_Append(&ftew, sec_inst.data, sec_inst.len);
	if (sec_coll.len) SB_Append(&ftew, sec_coll.data, sec_coll.len);
	SB_Append(&ftew, sec_ents.data, sec_ents.len);

	/* Clean up temporaries */
	SB_Free(&sec_matl);
	SB_Free(&sec_mesh);
	SB_Free(&sec_inst);
	SB_Free(&sec_coll);
	SB_Free(&sec_ents);
	SB_Free(&scene_ents);
	Mem_Free(lights);
	Mem_Free(occl);
	Mem_Free(mats);
	for (int i = 0; i < nbuckets; i++) {
		Mem_Free(buckets[i].verts);
		Mem_Free(buckets[i].indices);
	}
	Mem_Free(buckets);
	for (int i = 0; i < nhulls; i++)
		Mem_Free(hulls[i].planes);
	Mem_Free(hulls);

	/* 7. Self-validate with Bulwark's FTEW_Parse */
	ftew_t check;
	char verr[128] = {0};
	if (!FTEW_Parse(ftew.data, ftew.len, &check, verr, sizeof(verr))) {
		Str_Copy(rep.error, verr[0] ? verr : "FTEW_Parse validation failed", sizeof(rep.error));
		SB_Free(&ftew);
		if (report) *report = rep;
		return false;
	}
	FTEW_Free(&check);

	*out_ftew = (uint8_t *)ftew.data;
	*out_len = ftew.len;

	rep.ok = true;
	rep.num_materials = nmats;
	rep.num_meshes = out_meshes;
	rep.num_instances = out_insts;
	rep.num_colliders = nhulls;
	rep.num_triangles = (int)total_tris;
	rep.num_lights = nlights;
	rep.atlas_tiles = atlas_tiles;
	rep.lgrid_cells = lgrid_cells;
	rep.elapsed_ms = Sys_Milliseconds() - t_start;
	if (report)
		*report = rep;
	return true;
}

char *BWBake_RunJson(const char *bmap_json, const char *scene_json, const char *rtlights_text,
                     const char *out_ftew_path, const char *opts_json)
{
	char err[256] = {0};
	bmap_t *bm = BMap_Parse(bmap_json ? bmap_json : "{}", err, sizeof(err));
	if (!bm) {
		strbuf_t sb = {0};
		json_t *r = JSON_New(JSON_OBJECT);
		JSON_SetBool(r, "ok", false);
		JSON_SetString(r, "error", err[0] ? err : "failed to parse bmap JSON");
		JSON_Write(&sb, r, -1);
		JSON_Free(r);
		return sb.data;
	}

	scenefile_t *sf = NULL;
	if (scene_json && *scene_json)
		sf = Scene_Parse(scene_json, "bake.scene");

	bwbake_opts_t opts;
	BWBake_DefaultOpts(&opts);
	if (opts_json && *opts_json) {
		char oerr[128] = {0};
		json_t *jo = JSON_Parse(opts_json, oerr, sizeof(oerr));
		if (JSON_IsObject(jo)) {
			opts.subdivide_size = (float)JSON_GetNumber(jo, "subdivide_size", opts.subdivide_size);
			opts.embed_scene_ents = JSON_GetBool(jo, "embed_scene_ents", opts.embed_scene_ents);
			opts.write_lightmap_atlas = JSON_GetBool(jo, "write_lightmap_atlas", opts.write_lightmap_atlas);
			opts.atlas_tile_size = (int)JSON_GetNumber(jo, "atlas_tile_size", opts.atlas_tile_size);
			opts.atlas_dim = (int)JSON_GetNumber(jo, "atlas_dim", opts.atlas_dim);
			Str_Copy(opts.out_atlas_png, JSON_GetString(jo, "out_atlas_png", ""), sizeof(opts.out_atlas_png));
			Str_Copy(opts.out_lgrid_json, JSON_GetString(jo, "out_lgrid_json", ""), sizeof(opts.out_lgrid_json));
		}
		JSON_Free(jo);
	}

	uint8_t *buf = NULL;
	size_t len = 0;
	bwbake_report_t rep;
	bool ok = BWBake_CompileWorld(bm, sf, rtlights_text, &opts, &buf, &len, &rep);

	if (ok && out_ftew_path && *out_ftew_path) {
		FS_CreatePath(out_ftew_path);
		FILE *f = fopen(out_ftew_path, "wb");
		if (!f || fwrite(buf, 1, len, f) != len) {
			ok = false;
			rep.ok = false;
			snprintf(rep.error, sizeof(rep.error), "cannot write %s", out_ftew_path);
		}
		if (f)
			fclose(f);
	}

	Mem_Free(buf);
	if (sf) Scene_Free(sf);
	BMap_Free(bm);

	json_t *jr = JSON_New(JSON_OBJECT);
	JSON_SetBool(jr, "ok", rep.ok);
	if (!rep.ok)
		JSON_SetString(jr, "error", rep.error);
	if (out_ftew_path && *out_ftew_path)
		JSON_SetString(jr, "output", out_ftew_path);
	JSON_SetNumber(jr, "bytes", (double)len);
	JSON_SetNumber(jr, "materials", rep.num_materials);
	JSON_SetNumber(jr, "meshes", rep.num_meshes);
	JSON_SetNumber(jr, "instances", rep.num_instances);
	JSON_SetNumber(jr, "colliders", rep.num_colliders);
	JSON_SetNumber(jr, "triangles", rep.num_triangles);
	JSON_SetNumber(jr, "lights", rep.num_lights);
	JSON_SetNumber(jr, "atlas_tiles", rep.atlas_tiles);
	JSON_SetNumber(jr, "lgrid_cells", rep.lgrid_cells);
	JSON_SetNumber(jr, "elapsed_ms", rep.elapsed_ms);

	strbuf_t out = {0};
	JSON_Write(&out, jr, -1);
	JSON_Free(jr);
	return out.data;
}
