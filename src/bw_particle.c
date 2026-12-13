/* Bulwark Editor - r_part particle script (particles/*.cfg) parser/serializer,
 * deterministic 3D particle simulator, and Source .pcf (DMX binary v2) inspector.
 * ISC licence. */
#include "bw_particle.h"

#include "../thirdparty/bulwark-engine/src/common/fs.h"
#include "../thirdparty/bulwark-engine/src/common/json.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* --- shared helpers -------------------------------------------------------- */

static char *part_read_file(const char *path, size_t *out_len)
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

static json_t *farr2(double a, double b)
{
	json_t *arr = JSON_New(JSON_ARRAY);
	JSON_Append(arr, JSON_NewNumber(a));
	JSON_Append(arr, JSON_NewNumber(b));
	return arr;
}

static json_t *farr3(double a, double b, double c)
{
	json_t *arr = JSON_New(JSON_ARRAY);
	JSON_Append(arr, JSON_NewNumber(a));
	JSON_Append(arr, JSON_NewNumber(b));
	JSON_Append(arr, JSON_NewNumber(c));
	return arr;
}

static json_t *farr4(double a, double b, double c, double d)
{
	json_t *arr = JSON_New(JSON_ARRAY);
	JSON_Append(arr, JSON_NewNumber(a));
	JSON_Append(arr, JSON_NewNumber(b));
	JSON_Append(arr, JSON_NewNumber(c));
	JSON_Append(arr, JSON_NewNumber(d));
	return arr;
}

static json_t *farr5(double a, double b, double c, double d, double e)
{
	json_t *arr = JSON_New(JSON_ARRAY);
	JSON_Append(arr, JSON_NewNumber(a));
	JSON_Append(arr, JSON_NewNumber(b));
	JSON_Append(arr, JSON_NewNumber(c));
	JSON_Append(arr, JSON_NewNumber(d));
	JSON_Append(arr, JSON_NewNumber(e));
	return arr;
}

static void read_farr(const json_t *obj, const char *key, float *out, int n, float def)
{
	for (int i = 0; i < n; i++)
		out[i] = def;
	const json_t *arr = JSON_Get(obj, key);
	if (!JSON_IsArray(arr))
		return;
	for (int i = 0; i < n; i++) {
		const json_t *it = JSON_At(arr, i);
		if (JSON_IsNumber(it))
			out[i] = (float)it->num;
	}
}

static char *part_err_json(const char *msg)
{
	strbuf_t sb = {0};
	json_t *r = JSON_New(JSON_OBJECT);
	JSON_SetBool(r, "ok", false);
	JSON_SetString(r, "error", msg ? msg : "error");
	JSON_Write(&sb, r, -1);
	JSON_Free(r);
	return sb.data;
}

/* --- r_part tokenizer & stage model ---------------------------------------- */

typedef struct {
	char text[256];
	bool newline;
} bwp_tok_t;

static int part_tokenize(const char *s, bwp_tok_t **out)
{
	int n = 0, cap = 0;
	bool nl = true;
	bwp_tok_t *t = NULL;
	if (!s) {
		*out = NULL;
		return 0;
	}
	while (*s) {
		const char *start;
		size_t len;
		if (*s == '\n') {
			nl = true;
			s++;
			continue;
		}
		if (*s == ' ' || *s == '\t' || *s == '\r' || *s == ';') {
			s++;
			continue;
		}
		if (s[0] == '/' && s[1] == '/') {
			while (*s && *s != '\n')
				s++;
			continue;
		}
		if (s[0] == '/' && s[1] == '*') {
			s += 2;
			while (*s && !(s[0] == '*' && s[1] == '/')) {
				if (*s == '\n')
					nl = true;
				s++;
			}
			if (*s)
				s += 2;
			continue;
		}
		if (n == cap) {
			cap = cap ? cap * 2 : 256;
			t = Mem_Realloc(t, sizeof(bwp_tok_t) * (size_t)cap);
		}
		if (*s == '"') {
			start = ++s;
			while (*s && *s != '"' && *s != '\n')
				s++;
			len = (size_t)(s - start);
			if (*s == '"')
				s++;
		} else if (*s == '{' || *s == '}') {
			start = s++;
			len = 1;
		} else {
			start = s;
			while (*s && *s != ' ' && *s != '\t' && *s != '\r' && *s != '\n' && *s != '{' && *s != '}' && *s != ';')
				s++;
			len = (size_t)(s - start);
		}
		len = BW_MIN(len, sizeof(t[n].text) - 1);
		memcpy(t[n].text, start, len);
		t[n].text[len] = 0;
		t[n].newline = nl;
		nl = false;
		n++;
	}
	*out = t;
	return n;
}

static double tok_f(const bwp_tok_t *a, int n, int i, double def)
{
	return (i >= 0 && i < n) ? atof(a[i].text) : def;
}

static json_t *new_default_stage_json(void)
{
	json_t *s = JSON_New(JSON_OBJECT);
	JSON_SetString(s, "type", "normal");
	JSON_SetString(s, "texture", "");
	JSON_SetString(s, "blend", "blendalpha");
	JSON_SetString(s, "spawnmode", "box");
	JSON_Set(s, "count", farr3(1.0, 1.0, 0.0));
	JSON_Set(s, "die", farr2(1.0, 1.0));
	JSON_Set(s, "scale", farr2(4.0, 4.0));
	JSON_SetNumber(s, "scalefactor", 1.0);
	JSON_SetNumber(s, "stretchfactor", 1.0);
	JSON_SetNumber(s, "scaledelta", 0.0);
	JSON_SetNumber(s, "alpha", 1.0);
	JSON_SetNumber(s, "alpharand", 0.0);
	JSON_SetNumber(s, "alphadelta", 0.0);
	JSON_Set(s, "rgb", farr3(255.0, 255.0, 255.0));
	JSON_Set(s, "rgbrand", farr3(0.0, 0.0, 0.0));
	JSON_Set(s, "rgbdelta", farr3(0.0, 0.0, 0.0));
	JSON_Set(s, "spawnorg", farr2(0.0, 0.0));
	JSON_Set(s, "spawnvel", farr2(0.0, 0.0));
	JSON_Set(s, "randomvel", farr2(0.0, 0.0));
	JSON_SetNumber(s, "veladd", 0.0);
	JSON_SetNumber(s, "orgadd", 0.0);
	JSON_SetNumber(s, "gravity", 0.0);
	JSON_Set(s, "friction", farr3(0.0, 0.0, 0.0));
	JSON_SetString(s, "cliptype", "");
	JSON_SetNumber(s, "clipbounce", 0.8);
	JSON_SetString(s, "assoc", "");
	JSON_SetString(s, "emit", "");
	JSON_SetNumber(s, "emitinterval", 0.0);
	JSON_SetString(s, "rampmode", "none");
	JSON_Set(s, "ramp", JSON_New(JSON_ARRAY));
	JSON_Set(s, "rotation", farr4(0.0, 0.0, 0.0, 0.0));
	JSON_Set(s, "tcoords", farr4(0.0, 0.0, 1.0, 1.0));
	JSON_SetNumber(s, "lightradius", 0.0);
	JSON_SetNumber(s, "lightradiusfade", 0.0);
	JSON_Set(s, "lightrgb", farr3(1.0, 1.0, 1.0));
	JSON_Set(s, "lightrgbfade", farr3(0.0, 0.0, 0.0));
	JSON_SetNumber(s, "lighttime", 0.0);
	JSON_SetString(s, "sound", "");
	JSON_SetString(s, "model", "");
	JSON_Set(s, "extra_lines", JSON_New(JSON_ARRAY));
	return s;
}

static void parse_vec_json(json_t *st, const char *key, const bwp_tok_t *a, int n, double mul)
{
	double v[3] = {0.0, 0.0, 0.0};
	if (n >= 4) {
		v[0] = tok_f(a, n, 1, 0.0) * mul;
		v[1] = tok_f(a, n, 2, 0.0) * mul;
		v[2] = tok_f(a, n, 3, 0.0) * mul;
	} else if (n == 3) {
		v[0] = v[1] = tok_f(a, n, 1, 0.0) * mul;
		v[2] = tok_f(a, n, 2, 0.0) * mul;
	} else {
		v[0] = v[1] = v[2] = tok_f(a, n, 1, 0.0) * mul;
	}
	JSON_Set(st, key, farr3(v[0], v[1], v[2]));
}

static void apply_prop_tokens(json_t *st, const bwp_tok_t *a, int n)
{
	const char *k = a[0].text;
#define IS(x) (!Str_ICmp(k, x))
	if (IS("texture") && n > 1) {
		JSON_SetString(st, "texture", a[1].text);
	} else if (IS("shader") && n > 1) {
		JSON_SetString(st, "texture", a[1].text);
	} else if (IS("type") && n > 1) {
		JSON_SetString(st, "type", a[1].text);
	} else if (IS("isbeam")) {
		JSON_SetString(st, "type", "beam");
	} else if (IS("clippeddecal")) {
		JSON_SetString(st, "type", "decal");
	} else if (IS("blend") && n > 1) {
		JSON_SetString(st, "blend", a[1].text);
	} else if (IS("spawnmode") && n > 1) {
		JSON_SetString(st, "spawnmode", a[1].text);
	} else if (IS("tcoords") && n > 4) {
		double sc = tok_f(a, n, 5, 1.0);
		if (fabs(sc) < 1e-6) sc = 1.0;
		JSON_Set(st, "tcoords", farr4(tok_f(a, n, 1, 0.0) / sc,
		                              tok_f(a, n, 2, 0.0) / sc,
		                              tok_f(a, n, 3, 1.0) / sc,
		                              tok_f(a, n, 4, 1.0) / sc));
	} else if (IS("count")) {
		double c0 = tok_f(a, n, 1, 1.0);
		double c1 = tok_f(a, n, 2, c0);
		double c2 = tok_f(a, n, 3, 0.0);
		JSON_Set(st, "count", farr3(c0, c1, c2));
	} else if (IS("die")) {
		double d0 = tok_f(a, n, 1, 1.0);
		double d1 = tok_f(a, n, 2, d0);
		JSON_Set(st, "die", farr2(d0, d1));
	} else if (IS("diesubrand")) {
		double d0 = 1.0;
		const json_t *da = JSON_Get(st, "die");
		if (JSON_At(da, 0)) d0 = JSON_At(da, 0)->num;
		JSON_Set(st, "die", farr2(d0, d0 - tok_f(a, n, 1, 0.0)));
	} else if (IS("scale")) {
		double s0 = tok_f(a, n, 1, 1.0);
		double s1 = tok_f(a, n, 2, s0);
		JSON_Set(st, "scale", farr2(s0, s1));
	} else if (IS("scalerand")) {
		double s0 = 1.0;
		const json_t *sa = JSON_Get(st, "scale");
		if (JSON_At(sa, 0)) s0 = JSON_At(sa, 0)->num;
		JSON_Set(st, "scale", farr2(s0, s0 + tok_f(a, n, 1, 0.0)));
	} else if (IS("scalefactor")) {
		JSON_SetNumber(st, "scalefactor", tok_f(a, n, 1, 1.0));
	} else if (IS("stretchfactor")) {
		JSON_SetNumber(st, "stretchfactor", tok_f(a, n, 1, 1.0));
	} else if (IS("scaledelta")) {
		JSON_SetNumber(st, "scaledelta", tok_f(a, n, 1, 0.0));
	} else if (IS("alpha")) {
		JSON_SetNumber(st, "alpha", tok_f(a, n, 1, 1.0));
	} else if (IS("alpharand")) {
		JSON_SetNumber(st, "alpharand", tok_f(a, n, 1, 0.0));
	} else if (IS("alphadelta")) {
		JSON_SetNumber(st, "alphadelta", tok_f(a, n, 1, 0.0));
	} else if (IS("rgb")) {
		parse_vec_json(st, "rgb", a, n == 3 ? 2 : n, 1.0);
	} else if (IS("rgbf")) {
		parse_vec_json(st, "rgb", a, n == 3 ? 2 : n, 255.0);
	} else if (IS("red") || IS("green") || IS("blue")) {
		float cur[3];
		read_farr(st, "rgb", cur, 3, 255.0f);
		if (IS("red")) cur[0] = (float)tok_f(a, n, 1, 255.0);
		if (IS("green")) cur[1] = (float)tok_f(a, n, 1, 255.0);
		if (IS("blue")) cur[2] = (float)tok_f(a, n, 1, 255.0);
		JSON_Set(st, "rgb", farr3(cur[0], cur[1], cur[2]));
	} else if (IS("rgbrand")) {
		parse_vec_json(st, "rgbrand", a, n == 3 ? 2 : n, 1.0);
	} else if (IS("rgbrandf")) {
		parse_vec_json(st, "rgbrand", a, n == 3 ? 2 : n, 255.0);
	} else if (IS("rgbdelta")) {
		parse_vec_json(st, "rgbdelta", a, n == 3 ? 2 : n, 1.0);
	} else if (IS("rgbdeltaf")) {
		parse_vec_json(st, "rgbdelta", a, n == 3 ? 2 : n, 255.0);
	} else if (IS("spawnorg")) {
		double v0 = tok_f(a, n, 1, 0.0);
		JSON_Set(st, "spawnorg", farr2(v0, tok_f(a, n, 2, v0)));
	} else if (IS("spawnvel")) {
		double v0 = tok_f(a, n, 1, 0.0);
		JSON_Set(st, "spawnvel", farr2(v0, tok_f(a, n, 2, v0)));
	} else if (IS("randomvel")) {
		double v0 = tok_f(a, n, 1, 0.0);
		JSON_Set(st, "randomvel", farr2(v0, tok_f(a, n, 2, v0)));
	} else if (IS("veladd")) {
		JSON_SetNumber(st, "veladd", tok_f(a, n, 1, 0.0));
	} else if (IS("orgadd")) {
		JSON_SetNumber(st, "orgadd", tok_f(a, n, 1, 0.0));
	} else if (IS("gravity")) {
		JSON_SetNumber(st, "gravity", tok_f(a, n, 1, 0.0));
	} else if (IS("friction")) {
		parse_vec_json(st, "friction", a, n, 1.0);
	} else if (IS("cliptype") && n > 1) {
		JSON_SetString(st, "cliptype", a[1].text);
	} else if (IS("clipbounce")) {
		JSON_SetNumber(st, "clipbounce", tok_f(a, n, 1, 0.8));
	} else if (IS("assoc") && n > 1) {
		JSON_SetString(st, "assoc", a[1].text);
	} else if (IS("emit") && n > 1) {
		JSON_SetString(st, "emit", a[1].text);
	} else if (IS("emitinterval")) {
		JSON_SetNumber(st, "emitinterval", tok_f(a, n, 1, 0.0));
	} else if (IS("rampmode") && n > 1) {
		JSON_SetString(st, "rampmode", a[1].text);
	} else if (IS("ramp")) {
		json_t *ramps = JSON_Get(st, "ramp");
		if (JSON_IsArray(ramps)) {
			double def_s = 1.0;
			const json_t *sa = JSON_Get(st, "scale");
			if (JSON_At(sa, 0)) def_s = JSON_At(sa, 0)->num;
			JSON_Append(ramps, farr5(tok_f(a, n, 1, 0.0),
			                        tok_f(a, n, 2, 0.0),
			                        tok_f(a, n, 3, 0.0),
			                        tok_f(a, n, 4, 1.0),
			                        tok_f(a, n, 5, def_s)));
		}
	} else if (IS("rotation")) {
		JSON_Set(st, "rotation", farr4(tok_f(a, n, 1, 0.0), tok_f(a, n, 2, 0.0),
		                               tok_f(a, n, 3, 0.0), tok_f(a, n, 4, 0.0)));
	} else if (IS("rotationstart")) {
		float r[4];
		read_farr(st, "rotation", r, 4, 0.0f);
		r[0] = (float)tok_f(a, n, 1, 0.0);
		r[1] = (float)tok_f(a, n, 2, r[0]);
		JSON_Set(st, "rotation", farr4(r[0], r[1], r[2], r[3]));
	} else if (IS("rotationspeed")) {
		float r[4];
		read_farr(st, "rotation", r, 4, 0.0f);
		r[2] = (float)tok_f(a, n, 1, 0.0);
		r[3] = (float)tok_f(a, n, 2, r[2]);
		JSON_Set(st, "rotation", farr4(r[0], r[1], r[2], r[3]));
	} else if (IS("lightradius")) {
		JSON_SetNumber(st, "lightradius", tok_f(a, n, 1, 0.0));
	} else if (IS("lightradiusfade")) {
		JSON_SetNumber(st, "lightradiusfade", tok_f(a, n, 1, 0.0));
	} else if (IS("lightrgb")) {
		parse_vec_json(st, "lightrgb", a, n, 1.0);
	} else if (IS("lightrgbfade")) {
		parse_vec_json(st, "lightrgbfade", a, n, 1.0);
	} else if (IS("lighttime")) {
		JSON_SetNumber(st, "lighttime", tok_f(a, n, 1, 0.0));
	} else {
		strbuf_t ln = {0};
		for (int i = 0; i < n; i++) {
			bool q = strpbrk(a[i].text, " \t;{}") != NULL || !a[i].text[0];
			SB_Printf(&ln, q ? "%s\"%s\"" : "%s%s", i > 0 ? " " : "", a[i].text);
		}
		json_t *ex = JSON_Get(st, "extra_lines");
		if (JSON_IsArray(ex) && ln.data)
			JSON_Append(ex, JSON_NewString(ln.data));
		SB_Free(&ln);
	}
#undef IS
}

static json_t *find_effect(json_t *effects, const char *name)
{
	JSON_FOREACH(it, effects) {
		if (!Str_ICmp(JSON_GetString(it, "name", ""), name))
			return it;
	}
	return NULL;
}

static json_t *parse_cfg_tree(const char *file_prefix, const char *cfg_text)
{
	bwp_tok_t *tok = NULL;
	int n = part_tokenize(cfg_text, &tok);
	json_t *root = JSON_New(JSON_OBJECT);
	json_t *effects = JSON_New(JSON_ARRAY);
	json_t *last_eff = NULL;
	const char *last_name = NULL;

	int i = 0;
	while (i < n) {
		if (Str_ICmp(tok[i].text, "r_part") || i + 1 >= n) {
			i++;
			continue;
		}
		const char *raw_name = tok[i + 1].text;
		bool plus = (raw_name[0] == '+');
		const char *nm = plus ? (raw_name + 1) : raw_name;
		char full[512];
		if (file_prefix && *file_prefix && !strchr(nm, '.'))
			snprintf(full, sizeof(full), "%s.%s", file_prefix, nm);
		else
			Str_Copy(full, nm, sizeof(full));
		i += 2;
		if (i >= n || strcmp(tok[i].text, "{"))
			continue;
		i++;

		json_t *stage = new_default_stage_json();
		JSON_SetBool(stage, "is_chain", plus);
		while (i < n && strcmp(tok[i].text, "}")) {
			int start = i;
			i++;
			while (i < n && !tok[i].newline && strcmp(tok[i].text, "}") && strcmp(tok[i].text, "{"))
				i++;
			apply_prop_tokens(stage, tok + start, i - start);
			if (i < n && !strcmp(tok[i].text, "{")) {
				int depth = 0;
				do {
					if (!strcmp(tok[i].text, "{")) depth++;
					else if (!strcmp(tok[i].text, "}")) depth--;
					i++;
				} while (i < n && depth > 0);
			}
		}
		if (i < n && !strcmp(tok[i].text, "}"))
			i++;

		if (plus && last_eff && last_name && !Str_ICmp(last_name, full)) {
			json_t *stages = JSON_Get(last_eff, "stages");
			JSON_Append(stages, stage);
		} else {
			json_t *existing = find_effect(effects, full);
			if (existing) {
				JSON_Detach(effects, existing);
				JSON_Free(existing);
			}
			json_t *eff = JSON_New(JSON_OBJECT);
			JSON_SetString(eff, "name", full);
			JSON_SetString(eff, "short_name", nm);
			json_t *stages = JSON_New(JSON_ARRAY);
			JSON_SetBool(stage, "is_chain", false);
			JSON_Append(stages, stage);
			JSON_Set(eff, "stages", stages);
			JSON_Append(effects, eff);
			last_eff = eff;
			last_name = JSON_GetString(eff, "name", "");
		}
	}

	Mem_Free(tok);
	JSON_SetBool(root, "ok", true);
	JSON_SetString(root, "file_prefix", file_prefix ? file_prefix : "");
	JSON_Set(root, "effects", effects);
	return root;
}

static void write_cfg_from_tree(const json_t *root, strbuf_t *out)
{
	const json_t *effects = JSON_Get(root, "effects");
	int idx_e = 0;
	JSON_FOREACH(eff, effects) {
		const char *ename = JSON_GetString(eff, "short_name", "");
		if (!ename[0]) {
			const char *full = JSON_GetString(eff, "name", "effect");
			const char *dot = strchr(full, '.');
			ename = dot ? (dot + 1) : full;
		}
		const json_t *stages = JSON_Get(eff, "stages");
		int idx_s = 0;
		JSON_FOREACH(st, stages) {
			if (idx_e > 0 || idx_s > 0)
				SB_AppendStr(out, "\n");
			SB_Printf(out, "r_part %s%s\n{\n", (idx_s > 0) ? "+" : "", ename);
			const char *tp = JSON_GetString(st, "type", "normal");
			const char *tex = JSON_GetString(st, "texture", "");
			const char *bl = JSON_GetString(st, "blend", "blendalpha");
			const char *sm = JSON_GetString(st, "spawnmode", "box");
			if (*tp && Str_ICmp(tp, "normal")) SB_Printf(out, "\ttype %s\n", tp);
			if (*tex) SB_Printf(out, "\ttexture \"%s\"\n", tex);
			float tc[4];
			read_farr(st, "tcoords", tc, 4, 0.0f);
			if (fabsf(tc[0]) > 1e-4f || fabsf(tc[1]) > 1e-4f || fabsf(tc[2] - 1.0f) > 1e-4f || fabsf(tc[3] - 1.0f) > 1e-4f)
				SB_Printf(out, "\ttcoords %g %g %g %g 1\n", tc[0], tc[1], tc[2], tc[3]);
			float cnt[3]; read_farr(st, "count", cnt, 3, 1.0f);
			if (cnt[2] != 0.0f) SB_Printf(out, "\tcount %g %g %g\n", cnt[0], cnt[1], cnt[2]);
			else if (cnt[0] != cnt[1]) SB_Printf(out, "\tcount %g %g\n", cnt[0], cnt[1]);
			else SB_Printf(out, "\tcount %g\n", cnt[0]);
			float sc[2]; read_farr(st, "scale", sc, 2, 1.0f);
			if (sc[0] != sc[1]) SB_Printf(out, "\tscale %g %g\n", sc[0], sc[1]);
			else SB_Printf(out, "\tscale %g\n", sc[0]);
			double sf = JSON_GetNumber(st, "scalefactor", 1.0);
			if (fabs(sf - 1.0) > 1e-4) SB_Printf(out, "\tscalefactor %g\n", sf);
			double stf = JSON_GetNumber(st, "stretchfactor", 1.0);
			if (fabs(stf - 1.0) > 1e-4) SB_Printf(out, "\tstretchfactor %g\n", stf);
			double sd = JSON_GetNumber(st, "scaledelta", 0.0);
			if (fabs(sd) > 1e-4) SB_Printf(out, "\tscaledelta %g\n", sd);
			float die[2]; read_farr(st, "die", die, 2, 1.0f);
			if (die[0] != die[1]) SB_Printf(out, "\tdie %g %g\n", die[0], die[1]);
			else SB_Printf(out, "\tdie %g\n", die[0]);
			SB_Printf(out, "\talpha %g\n", JSON_GetNumber(st, "alpha", 1.0));
			double ar = JSON_GetNumber(st, "alpharand", 0.0);
			double ad = JSON_GetNumber(st, "alphadelta", 0.0);
			if (fabs(ar) > 1e-4) SB_Printf(out, "\talpharand %g\n", ar);
			if (fabs(ad) > 1e-4) SB_Printf(out, "\talphadelta %g\n", ad);
			float rgb[3]; read_farr(st, "rgb", rgb, 3, 255.0f);
			SB_Printf(out, "\trgb %g %g %g\n", rgb[0], rgb[1], rgb[2]);
			float rgbd[3]; read_farr(st, "rgbdelta", rgbd, 3, 0.0f);
			if (fabsf(rgbd[0]) > 1e-4f || fabsf(rgbd[1]) > 1e-4f || fabsf(rgbd[2]) > 1e-4f)
				SB_Printf(out, "\trgbdelta %g %g %g\n", rgbd[0], rgbd[1], rgbd[2]);
			if (*bl) SB_Printf(out, "\tblend %s\n", bl);
			if (*sm && Str_ICmp(sm, "box")) SB_Printf(out, "\tspawnmode %s\n", sm);
			float so[2]; read_farr(st, "spawnorg", so, 2, 0.0f);
			if (so[0] != 0.0f || so[1] != 0.0f) SB_Printf(out, "\tspawnorg %g %g\n", so[0], so[1]);
			float sv[2]; read_farr(st, "spawnvel", sv, 2, 0.0f);
			if (sv[0] != 0.0f || sv[1] != 0.0f) SB_Printf(out, "\tspawnvel %g %g\n", sv[0], sv[1]);
			float rv[2]; read_farr(st, "randomvel", rv, 2, 0.0f);
			if (rv[0] != 0.0f || rv[1] != 0.0f) SB_Printf(out, "\trandomvel %g %g\n", rv[0], rv[1]);
			double va = JSON_GetNumber(st, "veladd", 0.0);
			double oa = JSON_GetNumber(st, "orgadd", 0.0);
			double gr = JSON_GetNumber(st, "gravity", 0.0);
			if (fabs(va) > 1e-4) SB_Printf(out, "\tveladd %g\n", va);
			if (fabs(oa) > 1e-4) SB_Printf(out, "\torgadd %g\n", oa);
			if (fabs(gr) > 1e-4) SB_Printf(out, "\tgravity %g\n", gr);
			float fr[3]; read_farr(st, "friction", fr, 3, 0.0f);
			if (fr[0] != 0.0f || fr[1] != 0.0f || fr[2] != 0.0f)
				SB_Printf(out, "\tfriction %g %g %g\n", fr[0], fr[1], fr[2]);
			const char *ct = JSON_GetString(st, "cliptype", "");
			double cb = JSON_GetNumber(st, "clipbounce", 0.8);
			if (*ct) SB_Printf(out, "\tcliptype %s\n", ct);
			if (fabs(cb - 0.8) > 1e-4) SB_Printf(out, "\tclipbounce %g\n", cb);
			const char *assoc = JSON_GetString(st, "assoc", "");
			const char *emit = JSON_GetString(st, "emit", "");
			if (*assoc) SB_Printf(out, "\tassoc %s\n", assoc);
			if (*emit) {
				SB_Printf(out, "\temit %s\n", emit);
				double ei = JSON_GetNumber(st, "emitinterval", 0.0);
				if (ei > 0.0) SB_Printf(out, "\temitinterval %g\n", ei);
			}
			float rot[4]; read_farr(st, "rotation", rot, 4, 0.0f);
			if (rot[0] != 0.0f || rot[1] != 0.0f || rot[2] != 0.0f || rot[3] != 0.0f)
				SB_Printf(out, "\trotation %g %g %g %g\n", rot[0], rot[1], rot[2], rot[3]);
			const char *rm = JSON_GetString(st, "rampmode", "none");
			const json_t *ramps = JSON_Get(st, "ramp");
			if (*rm && Str_ICmp(rm, "none"))
				SB_Printf(out, "\trampmode %s\n", rm);
			JSON_FOREACH(rp, ramps) {
				if (JSON_IsArray(rp) && rp->count >= 4) {
					double r0 = JSON_At(rp, 0)->num, r1 = JSON_At(rp, 1)->num, r2 = JSON_At(rp, 2)->num;
					double r3 = JSON_At(rp, 3)->num;
					double r4 = (rp->count >= 5) ? JSON_At(rp, 4)->num : sc[0];
					SB_Printf(out, "\tramp %g %g %g %g %g\n", r0, r1, r2, r3, r4);
				}
			}
			double lr = JSON_GetNumber(st, "lightradius", 0.0);
			if (lr > 0.0) {
				SB_Printf(out, "\tlightradius %g\n", lr);
				double lrf = JSON_GetNumber(st, "lightradiusfade", 0.0);
				double lt = JSON_GetNumber(st, "lighttime", 0.0);
				float lrgb[3]; read_farr(st, "lightrgb", lrgb, 3, 1.0f);
				if (lrf > 0.0) SB_Printf(out, "\tlightradiusfade %g\n", lrf);
				SB_Printf(out, "\tlightrgb %g %g %g\n", lrgb[0], lrgb[1], lrgb[2]);
				if (lt > 0.0) SB_Printf(out, "\tlighttime %g\n", lt);
			}
			const json_t *ex = JSON_Get(st, "extra_lines");
			JSON_FOREACH(el, ex) {
				if (JSON_IsString(el) && el->str && *el->str)
					SB_Printf(out, "\t%s\n", el->str);
			}
			SB_AppendStr(out, "}\n");
			idx_s++;
		}
		idx_e++;
	}
}

bool BWPart_ParseCfgJson(const char *file_prefix, const char *cfg_text, strbuf_t *json_out)
{
	json_t *tree = parse_cfg_tree(file_prefix, cfg_text ? cfg_text : "");
	strbuf_t canon = {0};
	write_cfg_from_tree(tree, &canon);
	JSON_SetString(tree, "text", (cfg_text && *cfg_text) ? cfg_text : "");
	JSON_SetString(tree, "canonical_text", canon.data ? canon.data : "");
	SB_Free(&canon);
	JSON_Write(json_out, tree, -1);
	JSON_Free(tree);
	return true;
}

bool BWPart_WriteCfgFromJson(const char *effects_json, strbuf_t *cfg_out)
{
	char err[256] = {0};
	json_t *j = JSON_Parse(effects_json ? effects_json : "", err, sizeof(err));
	if (!JSON_IsObject(j)) {
		JSON_Free(j);
		return false;
	}
	write_cfg_from_tree(j, cfg_out);
	JSON_Free(j);
	return true;
}

/* --- Particle ops ---------------------------------------------------------- */

char *BWPart_RunOpJson(const char *file_prefix, const char *cfg_text, const char *op_json)
{
	char err[256] = {0};
	json_t *op = JSON_Parse(op_json ? op_json : "{}", err, sizeof(err));
	if (!JSON_IsObject(op)) {
		JSON_Free(op);
		return part_err_json(err[0] ? err : "invalid op_json");
	}
	const char *cmd = JSON_GetString(op, "op", "parse");

	if (!Str_ICmp(cmd, "init_default")) {
		const char *def_cfg =
			"r_part main\n{\n"
			"\ttype texturedspark\n"
			"\ttexture ball\n"
			"\tcount 24\n"
			"\tscale 4 8\n"
			"\tdie 0.8 0.4\n"
			"\talpha 0.9\n"
			"\talphadelta 0.9\n"
			"\trgb 255 180 48\n"
			"\trgbdelta 0 -80 -40\n"
			"\tblend add\n"
			"\tspawnmode ball\n"
			"\tspawnorg 4 4\n"
			"\tspawnvel 96 96\n"
			"\tgravity 300\n"
			"\tlightradius 160\n"
			"\tlightrgb 1 0.65 0.25\n"
			"\tlighttime 0.4\n"
			"}\n";
		strbuf_t out = {0};
		BWPart_ParseCfgJson(file_prefix, def_cfg, &out);
		JSON_Free(op);
		return out.data ? out.data : part_err_json("init failed");
	}

	if (!Str_ICmp(cmd, "set_text")) {
		const char *txt = JSON_GetString(op, "text", "");
		strbuf_t out = {0};
		BWPart_ParseCfgJson(file_prefix, txt, &out);
		JSON_Free(op);
		return out.data;
	}

	if (!Str_ICmp(cmd, "parse")) {
		strbuf_t out = {0};
		BWPart_ParseCfgJson(file_prefix, cfg_text ? cfg_text : "", &out);
		JSON_Free(op);
		return out.data;
	}

	json_t *tree = parse_cfg_tree(file_prefix, cfg_text ? cfg_text : "");
	json_t *effects = JSON_Get(tree, "effects");

	if (!Str_ICmp(cmd, "add_effect")) {
		const char *nm = JSON_GetString(op, "name", "effect");
		json_t *existing = find_effect(effects, nm);
		if (!existing) {
			json_t *eff = JSON_New(JSON_OBJECT);
			JSON_SetString(eff, "name", nm);
			const char *dot = strchr(nm, '.');
			JSON_SetString(eff, "short_name", dot ? (dot + 1) : nm);
			json_t *stages = JSON_New(JSON_ARRAY);
			JSON_Append(stages, new_default_stage_json());
			JSON_Set(eff, "stages", stages);
			JSON_Append(effects, eff);
		}
	} else {
		const char *ename = JSON_GetString(op, "effect", "");
		json_t *eff = ename[0] ? find_effect(effects, ename) : effects->child;
		if (!eff) {
			JSON_Free(tree);
			JSON_Free(op);
			return part_err_json("effect not found");
		}
		json_t *stages = JSON_Get(eff, "stages");
		if (!Str_ICmp(cmd, "add_stage")) {
			json_t *ns = new_default_stage_json();
			JSON_SetBool(ns, "is_chain", stages->count > 0);
			JSON_Append(stages, ns);
		} else {
			int sidx = (int)JSON_GetNumber(op, "stage", 0.0);
			json_t *st = JSON_At(stages, sidx);
			if (!st) {
				JSON_Free(tree);
				JSON_Free(op);
				return part_err_json("stage out of range");
			}
			if (!Str_ICmp(cmd, "remove_stage")) {
				if (stages->count > 1) {
					JSON_Detach(stages, st);
					JSON_Free(st);
				}
			} else if (!Str_ICmp(cmd, "clear_ramps")) {
				JSON_Set(st, "ramp", JSON_New(JSON_ARRAY));
			} else if (!Str_ICmp(cmd, "add_ramp")) {
				json_t *ramps = JSON_Get(st, "ramp");
				float rgb[3]; read_farr(op, "rgb", rgb, 3, 255.0f);
				double a = JSON_GetNumber(op, "alpha", 1.0);
				double sc = JSON_GetNumber(op, "scale", 4.0);
				JSON_Append(ramps, farr5(rgb[0], rgb[1], rgb[2], a, sc));
			} else if (!Str_ICmp(cmd, "set_stage_prop")) {
				const json_t *props = JSON_Get(op, "props");
				if (JSON_IsObject(props)) {
					JSON_FOREACH(pr, props) {
						if (pr->key) JSON_Set(st, pr->key, JSON_Clone(pr));
					}
				} else {
					const char *k = JSON_GetString(op, "key", "");
					const json_t *v = JSON_Get(op, "value");
					if (k && *k && v)
						JSON_Set(st, k, JSON_Clone(v));
				}
			} else {
				JSON_Free(tree);
				JSON_Free(op);
				return part_err_json("unknown particle op");
			}
		}
	}

	strbuf_t txt = {0};
	write_cfg_from_tree(tree, &txt);
	JSON_Free(tree);
	JSON_Free(op);

	strbuf_t out = {0};
	BWPart_ParseCfgJson(file_prefix, txt.data ? txt.data : "", &out);
	SB_Free(&txt);
	return out.data;
}

/* --- Deterministic 3D particle simulation matching r_part.c ---------------- */

#define SIM_MAX_PARTS 1024

typedef struct {
	float org[3], vel[3], rgba[4], scale, rot, rotspeed, age, life;
	float rgbdelta[3], alphadelta, scaledelta, gravity, friction[3], clipbounce;
	bool has_clip;
	int rampmode, numramp;
	float ramp[16][5];
	char kind[32], blend[32];
} sim_part_t;

static uint32_t sim_rng_step(uint32_t *s)
{
	uint32_t x = *s ? *s : 0x9e3779b9u;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*s = x;
	return x;
}

static float sim_frand(uint32_t *s) { return (sim_rng_step(s) >> 8) * (1.0f / 16777216.0f); }
static float sim_crand(uint32_t *s) { return sim_frand(s) * 2.0f - 1.0f; }
static float sim_rrange(uint32_t *s, float a, float b) { return a + (b - a) * sim_frand(s); }

static void sim_rand_ball(uint32_t *s, float out[3])
{
	for (int tries = 0; tries < 16; tries++) {
		out[0] = sim_crand(s);
		out[1] = sim_crand(s);
		out[2] = sim_crand(s);
		if (out[0] * out[0] + out[1] * out[1] + out[2] * out[2] <= 1.0f)
			return;
	}
	out[0] = out[1] = 0.0f; out[2] = 1.0f;
}

typedef struct {
	bool active;
	float org[3], rgb[3], rgbfade[3], radius, fade, die;
} sim_light_t;

static void sim_spawn_effect(const json_t *effects, const json_t *eff, const float org[3], const float dir[3],
                             float count_scale, uint32_t *rng, sim_part_t *parts, int *numparts,
                             sim_light_t *light, float spawn_t, int depth)
{
	if (!eff || depth > 3)
		return;
	const json_t *stages = JSON_Get(eff, "stages");
	JSON_FOREACH(st, stages) {
		float lr = (float)JSON_GetNumber(st, "lightradius", 0.0);
		if (lr > 0.0f) {
			light->active = true;
			VectorCopy(org, light->org);
			read_farr(st, "lightrgb", light->rgb, 3, 1.0f);
			read_farr(st, "lightrgbfade", light->rgbfade, 3, 0.0f);
			light->radius = lr;
			light->fade = (float)JSON_GetNumber(st, "lightradiusfade", 0.0);
			float lt = (float)JSON_GetNumber(st, "lighttime", 0.0);
			light->die = spawn_t + (lt > 0.0f ? lt : 0.1f);
		}

		float cnt[3]; read_farr(st, "count", cnt, 3, 1.0f);
		float sc[2]; read_farr(st, "scale", sc, 2, 4.0f);
		float die[2]; read_farr(st, "die", die, 2, 1.0f);
		float so[2]; read_farr(st, "spawnorg", so, 2, 0.0f);
		float sv[2]; read_farr(st, "spawnvel", sv, 2, 0.0f);
		float rv[2]; read_farr(st, "randomvel", rv, 2, 0.0f);
		float rgb[3]; read_farr(st, "rgb", rgb, 3, 255.0f);
		float rgbrand[3]; read_farr(st, "rgbrand", rgbrand, 3, 0.0f);
		float rgbdelta[3]; read_farr(st, "rgbdelta", rgbdelta, 3, 0.0f);
		float fric[3]; read_farr(st, "friction", fric, 3, 0.0f);
		float rot[4]; read_farr(st, "rotation", rot, 4, 0.0f);
		float alpha = (float)JSON_GetNumber(st, "alpha", 1.0);
		float alpharand = (float)JSON_GetNumber(st, "alpharand", 0.0);
		float alphadelta = (float)JSON_GetNumber(st, "alphadelta", 0.0);
		float scaledelta = (float)JSON_GetNumber(st, "scaledelta", 0.0);
		float veladd = (float)JSON_GetNumber(st, "veladd", 0.0);
		float orgadd = (float)JSON_GetNumber(st, "orgadd", 0.0);
		float gravity = (float)JSON_GetNumber(st, "gravity", 0.0);
		float clipbounce = (float)JSON_GetNumber(st, "clipbounce", 0.8);
		const char *cliptype = JSON_GetString(st, "cliptype", "");
		const char *sm = JSON_GetString(st, "spawnmode", "box");
		const char *kind = JSON_GetString(st, "type", "normal");
		const char *blend = JSON_GetString(st, "blend", "blendalpha");
		const char *rm = JSON_GetString(st, "rampmode", "none");
		int rmode = !Str_ICmp(rm, "nearest") ? 1 : !Str_ICmp(rm, "lerp") ? 2 : !Str_ICmp(rm, "delta") ? 3 : 0;

		int n = (int)(sim_rrange(rng, cnt[0], cnt[1]) * count_scale + sim_frand(rng)) + (int)cnt[2];
		if (n < 0) n = 0;

		for (int i = 0; i < n && *numparts < SIM_MAX_PARTS; i++) {
			sim_part_t *p = &parts[(*numparts)++];
			memset(p, 0, sizeof(*p));
			VectorCopy(org, p->org);
			float r[3] = {0, 0, 0};
			if (!Str_ICmp(sm, "ball")) {
				sim_rand_ball(rng, r);
				for (int k = 0; k < 3; k++) {
					p->org[k] += r[k] * (k == 2 ? so[1] : so[0]);
					p->vel[k] += r[k] * (k == 2 ? sv[1] : sv[0]);
				}
			} else if (!Str_ICmp(sm, "circle") || !Str_ICmp(sm, "uniformcircle")) {
				float a = !Str_ICmp(sm, "uniformcircle")
				              ? ((float)i / (float)BW_MAX(1, n)) * 2.0f * (float)M_PI
				              : sim_frand(rng) * 2.0f * (float)M_PI;
				r[0] = cosf(a); r[1] = sinf(a); r[2] = !Str_ICmp(sm, "circle") ? sim_crand(rng) : 0.0f;
				for (int k = 0; k < 3; k++) {
					p->org[k] += r[k] * (k == 2 ? so[1] : so[0]);
					p->vel[k] += r[k] * (k == 2 ? sv[1] : sv[0]);
				}
			} else {
				for (int k = 0; k < 3; k++) {
					p->org[k] += sim_crand(rng) * (k == 2 ? so[1] : so[0]);
					p->vel[k] += sim_crand(rng) * (k == 2 ? sv[1] : sv[0]);
				}
			}
			for (int k = 0; k < 3; k++) {
				p->vel[k] += sim_crand(rng) * rv[k == 2 ? 1 : 0] + dir[k] * veladd;
				p->org[k] += dir[k] * orgadd;
				p->rgba[k] = (rgb[k] + sim_frand(rng) * rgbrand[k]) / 255.0f;
				p->rgbdelta[k] = rgbdelta[k] / 255.0f;
				p->friction[k] = fric[k];
			}
			p->rgba[3] = alpha + sim_frand(rng) * alpharand;
			p->alphadelta = alphadelta;
			p->scale = sim_rrange(rng, sc[0], sc[1]);
			p->scaledelta = scaledelta;
			p->rot = sim_rrange(rng, rot[0], rot[1]);
			p->rotspeed = sim_rrange(rng, rot[2], rot[3]);
			p->life = BW_MAX(0.02f, sim_rrange(rng, die[1], die[0]));
			p->gravity = gravity;
			p->clipbounce = clipbounce;
			p->has_clip = (cliptype[0] != '\0' || fabsf(clipbounce - 0.8f) > 1e-4f);
			p->rampmode = rmode;
			const json_t *ramps = JSON_Get(st, "ramp");
			JSON_FOREACH(rp, ramps) {
				if (p->numramp >= 16 || !JSON_IsArray(rp) || rp->count < 4)
					break;
				int rk = p->numramp++;
				p->ramp[rk][0] = (float)JSON_At(rp, 0)->num / 255.0f;
				p->ramp[rk][1] = (float)JSON_At(rp, 1)->num / 255.0f;
				p->ramp[rk][2] = (float)JSON_At(rp, 2)->num / 255.0f;
				p->ramp[rk][3] = (float)JSON_At(rp, 3)->num;
				p->ramp[rk][4] = (rp->count >= 5) ? (float)JSON_At(rp, 4)->num : p->scale;
			}
			Str_Copy(p->kind, kind, sizeof(p->kind));
			Str_Copy(p->blend, blend, sizeof(p->blend));
		}

		const char *assoc = JSON_GetString(st, "assoc", "");
		if (*assoc) {
			const json_t *aeff = find_effect((json_t *)effects, assoc);
			if (aeff && aeff != eff) {
				sim_spawn_effect(effects, aeff, org, dir, count_scale, rng, parts, numparts, light, spawn_t, depth + 1);
			}
		}
	}
}

char *BWPart_SimulateJson(const char *file_prefix, const char *cfg_text, const char *sim_json)
{
	char err[256] = {0};
	json_t *req = JSON_Parse(sim_json ? sim_json : "{}", err, sizeof(err));
	if (!JSON_IsObject(req)) {
		JSON_Free(req);
		return part_err_json("invalid sim json");
	}

	json_t *tree = parse_cfg_tree(file_prefix, cfg_text ? cfg_text : "");
	json_t *effects = JSON_Get(tree, "effects");
	const char *req_eff = JSON_GetString(req, "effect", "");
	json_t *eff = (req_eff && *req_eff) ? find_effect(effects, req_eff) : effects->child;
	if (!eff) {
		JSON_Free(req);
		JSON_Free(tree);
		return part_err_json("effect not found");
	}

	double target_time = BW_MAX(0.0, BW_MIN(15.0, JSON_GetNumber(req, "time", 0.25)));
	double loop_interval = JSON_GetNumber(req, "loop_interval", 0.0);
	uint32_t rng = (uint32_t)JSON_GetNumber(req, "seed", 1337.0);
	float count_scale = (float)JSON_GetNumber(req, "count_scale", 1.0);
	float org[3], dir[3];
	read_farr(req, "origin", org, 3, 0.0f);
	dir[0] = 0.0f; dir[1] = 0.0f; dir[2] = 1.0f;
	if (JSON_Get(req, "dir"))
		read_farr(req, "dir", dir, 3, 0.0f);

	sim_part_t *parts = Mem_Alloc(sizeof(sim_part_t) * SIM_MAX_PARTS);
	int numparts = 0;
	sim_light_t light;
	memset(&light, 0, sizeof(light));

	sim_spawn_effect(effects, eff, org, dir, count_scale, &rng, parts, &numparts, &light, 0.0f, 0);

	float next_respawn = (loop_interval > 0.01) ? (float)loop_interval : 1e9f;
	float cur_t = 0.0f;
	const float dt = 0.02f;
	while (cur_t + 1e-5f < (float)target_time) {
		float step = BW_MIN(dt, (float)target_time - cur_t);
		cur_t += step;
		if (cur_t >= next_respawn - 1e-5f) {
			sim_spawn_effect(effects, eff, org, dir, count_scale, &rng, parts, &numparts, &light, cur_t, 0);
			next_respawn += (float)loop_interval;
		}
		int out = 0;
		for (int i = 0; i < numparts; i++) {
			sim_part_t *p = &parts[i];
			p->age += step;
			if (p->age >= p->life)
				continue;
			if (Str_ICmp(p->kind, "beam") != 0) {
				p->vel[2] -= p->gravity * step;
				for (int k = 0; k < 3; k++) {
					p->vel[k] *= (1.0f - p->friction[k] * step);
					p->org[k] += p->vel[k] * step;
				}
			}
			if (p->numramp > 0 && p->rampmode > 0) {
				float frac = BW_MAX(0.0f, BW_MIN(0.9999f, p->age / p->life)) * (float)p->numramp;
				int ri = (int)frac;
				float r[5];
				if (p->rampmode == 2 && ri + 1 < p->numramp) {
					float l = frac - (float)ri;
					for (int k = 0; k < 5; k++)
						r[k] = p->ramp[ri][k] + (p->ramp[ri + 1][k] - p->ramp[ri][k]) * l;
				} else {
					memcpy(r, p->ramp[BW_MIN(ri, p->numramp - 1)], sizeof(r));
				}
				if (p->rampmode == 3) {
					for (int k = 0; k < 4; k++)
						p->rgba[k] -= r[k] * step;
				} else {
					memcpy(p->rgba, r, sizeof(float) * 4);
					p->scale = r[4];
				}
			} else {
				for (int k = 0; k < 3; k++)
					p->rgba[k] += p->rgbdelta[k] * step;
				p->scale += p->scaledelta * step;
			}
			p->rgba[3] -= p->alphadelta * step;
			p->rot += p->rotspeed * step;
			if (p->scale <= 0.0f)
				continue;
			if (p->has_clip && p->org[2] < 0.0f && p->vel[2] < 0.0f) {
				p->org[2] = 0.05f;
				p->vel[0] *= p->clipbounce;
				p->vel[1] *= p->clipbounce;
				p->vel[2] = -p->vel[2] * p->clipbounce;
			}
			if (out != i)
				parts[out] = *p;
			out++;
		}
		numparts = out;
		if (light.active) {
			light.radius -= light.fade * step;
			for (int k = 0; k < 3; k++)
				light.rgb[k] -= light.rgbfade[k] * step;
			if (light.radius <= 0.0f || cur_t >= light.die)
				light.active = false;
		}
	}

	float mins[3] = {1e9f, 1e9f, 1e9f}, maxs[3] = {-1e9f, -1e9f, -1e9f};
	json_t *jparts = JSON_New(JSON_ARRAY);
	for (int i = 0; i < numparts; i++) {
		const sim_part_t *p = &parts[i];
		for (int k = 0; k < 3; k++) {
			if (p->org[k] < mins[k]) mins[k] = p->org[k];
			if (p->org[k] > maxs[k]) maxs[k] = p->org[k];
		}
		json_t *jp = JSON_New(JSON_OBJECT);
		JSON_Set(jp, "org", farr3(p->org[0], p->org[1], p->org[2]));
		JSON_Set(jp, "vel", farr3(p->vel[0], p->vel[1], p->vel[2]));
		JSON_Set(jp, "rgba", farr4(BW_MAX(0.0f, BW_MIN(1.0f, p->rgba[0])),
		                           BW_MAX(0.0f, BW_MIN(1.0f, p->rgba[1])),
		                           BW_MAX(0.0f, BW_MIN(1.0f, p->rgba[2])),
		                           BW_MAX(0.0f, BW_MIN(1.0f, p->rgba[3]))));
		JSON_SetNumber(jp, "scale", p->scale);
		JSON_SetNumber(jp, "rot", p->rot);
		JSON_SetString(jp, "kind", p->kind);
		JSON_SetString(jp, "blend", p->blend);
		JSON_Append(jparts, jp);
	}
	if (numparts == 0) {
		VectorCopy(org, mins);
		VectorCopy(org, maxs);
	}

	json_t *jlight = JSON_New(JSON_OBJECT);
	JSON_SetBool(jlight, "active", light.active);
	JSON_Set(jlight, "origin", farr3(light.org[0], light.org[1], light.org[2]));
	JSON_Set(jlight, "rgb", farr3(BW_MAX(0.0f, light.rgb[0]), BW_MAX(0.0f, light.rgb[1]), BW_MAX(0.0f, light.rgb[2])));
	JSON_SetNumber(jlight, "radius", BW_MAX(0.0f, light.radius));

	json_t *jbounds = JSON_New(JSON_OBJECT);
	JSON_Set(jbounds, "mins", farr3(mins[0], mins[1], mins[2]));
	JSON_Set(jbounds, "maxs", farr3(maxs[0], maxs[1], maxs[2]));

	json_t *res = JSON_New(JSON_OBJECT);
	JSON_SetBool(res, "ok", true);
	JSON_SetString(res, "effect", JSON_GetString(eff, "name", ""));
	JSON_SetNumber(res, "time", cur_t);
	JSON_SetNumber(res, "active_count", numparts);
	JSON_Set(res, "particles", jparts);
	JSON_Set(res, "light", jlight);
	JSON_Set(res, "bounds", jbounds);

	Mem_Free(parts);
	JSON_Free(req);
	JSON_Free(tree);

	strbuf_t out = {0};
	JSON_Write(&out, res, -1);
	JSON_Free(res);
	return out.data;
}

/* --- Binary DMX v2 Source .pcf inspector matching r_pcf.c ------------------ */

typedef struct {
	const uint8_t *d;
	size_t len, p;
	bool bad;
} pcf_rd_t;

static int pcf_i32(pcf_rd_t *r)
{
	if (r->p + 4 > r->len) { r->bad = true; return 0; }
	int v = (int)((uint32_t)r->d[r->p] | ((uint32_t)r->d[r->p + 1] << 8) |
	              ((uint32_t)r->d[r->p + 2] << 16) | ((uint32_t)r->d[r->p + 3] << 24));
	r->p += 4;
	return v;
}

static int pcf_i16(pcf_rd_t *r)
{
	if (r->p + 2 > r->len) { r->bad = true; return 0; }
	int v = (int16_t)(r->d[r->p] | (r->d[r->p + 1] << 8));
	r->p += 2;
	return v;
}

static float pcf_f32(pcf_rd_t *r)
{
	int i = pcf_i32(r);
	float f;
	memcpy(&f, &i, 4);
	return f;
}

static char *pcf_str(pcf_rd_t *r)
{
	size_t s = r->p;
	while (r->p < r->len && r->d[r->p])
		r->p++;
	if (r->p >= r->len) { r->bad = true; return Mem_Strdup(""); }
	char *out = Mem_Alloc(r->p - s + 1);
	memcpy(out, r->d + s, r->p - s);
	r->p++;
	return out;
}

static int pcf_comps(int type)
{
	switch (type) {
	case 8: case 11: case 13: return 4;
	case 9: return 2;
	case 10: case 12: return 3;
	case 14: return 16;
	default: return 1;
	}
}

char *BWPart_InspectPcfJson(const char *path_or_vfs)
{
	size_t len = 0;
	uint8_t *d = (uint8_t *)part_read_file(path_or_vfs, &len);
	if (!d)
		return part_err_json("cannot open .pcf file");

	pcf_rd_t r = {d, len, 0, false};
	while (r.p < len && d[r.p] != '\n')
		r.p++;
	if (r.p + 2 > len) {
		Mem_Free(d);
		return part_err_json("truncated .pcf header");
	}
	const char *hdr = strstr((const char *)d, "encoding binary ");
	if (!hdr || (const uint8_t *)hdr > d + r.p || atoi(hdr + 16) != 2) {
		Mem_Free(d);
		return part_err_json("expected DMX binary v2 header");
	}
	r.p += 2;

	int nstr = pcf_i16(&r);
	if (r.bad || nstr < 0 || nstr > 65536) {
		Mem_Free(d);
		return part_err_json("bad .pcf string table");
	}
	char **strs = Mem_Alloc(sizeof(char *) * (size_t)BW_MAX(1, nstr));
	for (int i = 0; i < nstr && !r.bad; i++)
		strs[i] = pcf_str(&r);

	int nelem = pcf_i32(&r);
	if (r.bad || nelem < 0 || nelem > (1 << 16)) {
		for (int i = 0; i < nstr; i++) Mem_Free(strs[i]);
		Mem_Free(strs);
		Mem_Free(d);
		return part_err_json("bad .pcf element count");
	}

	typedef struct {
		const char *type;
		char *name;
		char *material;
		float radius;
		int max_particles;
		float color[4];
		int *refs[5]; /* emitters, initializers, operators, renderers, children */
		int nrefs[5];
	} pcf_elem_t;

	pcf_elem_t *elems = Mem_Alloc(sizeof(pcf_elem_t) * (size_t)BW_MAX(1, nelem));
	for (int i = 0; i < nelem && !r.bad; i++) {
		int t = pcf_i16(&r);
		elems[i].type = (t >= 0 && t < nstr) ? strs[t] : "";
		elems[i].name = pcf_str(&r);
		elems[i].radius = 5.0f;
		elems[i].max_particles = 1000;
		for (int k = 0; k < 4; k++) elems[i].color[k] = 1.0f;
		r.p += 16; /* GUID */
	}

	for (int i = 0; i < nelem && !r.bad; i++) {
		int nattrs = pcf_i32(&r);
		if (nattrs < 0 || nattrs > 4096) { r.bad = true; break; }
		for (int a = 0; a < nattrs && !r.bad; a++) {
			int ni = pcf_i16(&r);
			const char *aname = (ni >= 0 && ni < nstr) ? strs[ni] : "";
			if (r.p >= len) { r.bad = true; break; }
			int t = d[r.p++];
			bool is_arr = t > 14;
			int base_t = is_arr ? (t - 14) : t;
			int cnt = is_arr ? pcf_i32(&r) : 1;
			if (cnt < 0 || cnt > (1 << 18) || base_t < 1 || base_t > 14) { r.bad = true; break; }

			int list_slot = -1;
			if (!Str_ICmp(aname, "emitters")) list_slot = 0;
			else if (!Str_ICmp(aname, "initializers")) list_slot = 1;
			else if (!Str_ICmp(aname, "operators")) list_slot = 2;
			else if (!Str_ICmp(aname, "renderers")) list_slot = 3;
			else if (!Str_ICmp(aname, "children")) list_slot = 4;

			if (list_slot >= 0 && base_t == 1 && cnt > 0) {
				elems[i].refs[list_slot] = Mem_Alloc(sizeof(int) * (size_t)cnt);
				elems[i].nrefs[list_slot] = cnt;
			}

			for (int k = 0; k < cnt && !r.bad; k++) {
				if (base_t == 1) {
					int ref = pcf_i32(&r);
					if (ref == -2) Mem_Free(pcf_str(&r));
					if (list_slot >= 0 && elems[i].refs[list_slot])
						elems[i].refs[list_slot][k] = ref;
				} else if (base_t == 5) {
					char *sv = pcf_str(&r);
					if (!Str_ICmp(aname, "material") && k == 0 && !elems[i].material)
						elems[i].material = sv;
					else
						Mem_Free(sv);
				} else if (base_t == 6) {
					int n = pcf_i32(&r);
					if (n < 0 || r.p + (size_t)n > len) r.bad = true;
					else r.p += (size_t)n;
				} else if (base_t == 7) {
					r.p += 16;
				} else if (base_t == 2) {
					int iv = pcf_i32(&r);
					if (!Str_ICmp(aname, "max_particles") && k == 0)
						elems[i].max_particles = iv;
				} else if (base_t == 4) {
					if (r.p >= len) r.bad = true;
					else r.p++;
				} else if (base_t == 8) {
					float c[4] = {1, 1, 1, 1};
					for (int j = 0; j < 4; j++) {
						if (r.p >= len) r.bad = true;
						else c[j] = (float)d[r.p++] / 255.0f;
					}
					if (!Str_ICmp(aname, "color") && k == 0)
						memcpy(elems[i].color, c, sizeof(c));
				} else {
					int nc = pcf_comps(base_t);
					float first = 0.0f;
					for (int j = 0; j < nc; j++) {
						float fv = pcf_f32(&r);
						if (j == 0) first = fv;
					}
					if (!Str_ICmp(aname, "radius") && k == 0)
						elems[i].radius = first;
				}
			}
		}
	}

	json_t *res = JSON_New(JSON_OBJECT);
	if (r.bad) {
		JSON_SetBool(res, "ok", false);
		JSON_SetString(res, "error", "damaged DMX binary v2 payload");
	} else {
		JSON_SetBool(res, "ok", true);
		JSON_SetString(res, "path", path_or_vfs);
		JSON_SetNumber(res, "element_count", nelem);
		json_t *systems = JSON_New(JSON_ARRAY);
		for (int i = 0; i < nelem; i++) {
			if (Str_ICmp(elems[i].type, "DmeParticleSystemDefinition") != 0)
				continue;
			json_t *sys = JSON_New(JSON_OBJECT);
			JSON_SetString(sys, "name", elems[i].name ? elems[i].name : "");
			JSON_SetString(sys, "material", elems[i].material ? elems[i].material : "");
			JSON_SetNumber(sys, "max_particles", elems[i].max_particles);
			JSON_SetNumber(sys, "radius", elems[i].radius);
			JSON_Set(sys, "color", farr4(elems[i].color[0], elems[i].color[1], elems[i].color[2], elems[i].color[3]));
			static const char *slot_names[5] = {"emitters", "initializers", "operators", "renderers", "children"};
			for (int s = 0; s < 5; s++) {
				json_t *sa = JSON_New(JSON_ARRAY);
				for (int k = 0; k < elems[i].nrefs[s]; k++) {
					int idx = elems[i].refs[s][k];
					if (idx >= 0 && idx < nelem)
						JSON_Append(sa, JSON_NewString(elems[idx].name ? elems[idx].name : ""));
				}
				JSON_Set(sys, slot_names[s], sa);
			}
			JSON_Append(systems, sys);
		}
		JSON_Set(res, "systems", systems);
	}

	strbuf_t out = {0};
	JSON_Write(&out, res, -1);
	JSON_Free(res);

	for (int i = 0; i < nelem; i++) {
		Mem_Free(elems[i].name);
		Mem_Free(elems[i].material);
		for (int s = 0; s < 5; s++) Mem_Free(elems[i].refs[s]);
	}
	Mem_Free(elems);
	for (int i = 0; i < nstr; i++) Mem_Free(strs[i]);
	Mem_Free(strs);
	Mem_Free(d);
	return out.data;
}
