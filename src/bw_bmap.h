/* Bulwark Editor - Hammer 5-style editable world geometry (.bmap).
 * Plain-text JSON format sitting beside maps/<name>.scene and compiling to
 * maps/<name>.ftew via bwbake. Face vertex lists are wound clockwise when
 * viewed from outside (matching FTEW v1). ISC licence. */
#ifndef BW_BMAP_H
#define BW_BMAP_H

#include "../thirdparty/bulwark-engine/src/common/common.h"
#include "../thirdparty/bulwark-engine/src/common/json.h"

#define BMAP_FORMAT_VERSION 1

enum {
	BMAP_CONTENTS_SOLID = 1,
	BMAP_CONTENTS_CLIP = 2,
	BMAP_CONTENTS_TRIGGER = 3,
	BMAP_CONTENTS_DETAIL = 4
};

typedef struct {
	int *verts;
	int numverts;
	char material[64];
	bool manual_uv;
	float uv_scale[2];
	float uv_offset[2];
	float uv_rot;
	float (*uvs)[2]; /* optional per-vertex UVs when manual_uv is true */
} bmap_face_t;

typedef struct {
	char name[64];
	uint32_t model_index; /* 0 = worldspawn, >0 = brush entity *N */
	int contents;         /* BMAP_CONTENTS_* */
	float (*verts)[3];
	int numverts;
	bmap_face_t *faces;
	int numfaces;
} bmap_mesh_t;

typedef struct {
	char name[64];
	float origin[3];
	float color[3];
	float radius;
	float intensity;
	bool is_directional;
	float dir[3];
} bmap_light_t;

typedef struct {
	int version;
	float ambient[3];
	char skyname[64];
	bmap_mesh_t *meshes;
	int nummeshes;
	bmap_light_t *lights;
	int numlights;
} bmap_t;

bmap_t *BMap_New(void);
void BMap_Free(bmap_t *bm);
bmap_t *BMap_Parse(const char *text, char *err, size_t errsize);
bmap_t *BMap_Load(const char *ospath, char *err, size_t errsize);
void BMap_Write(const bmap_t *bm, strbuf_t *out);
bool BMap_Save(const bmap_t *bm, const char *ospath);

/* Geometry queries & Hammer world-space UV mapping */
void BMap_FaceNormal(const bmap_mesh_t *m, const bmap_face_t *f, float normal[3]);
void BMap_FaceCentroid(const bmap_mesh_t *m, const bmap_face_t *f, float centroid[3]);
void BMap_EvalWorldUV(const float xyz[3], const float normal[3], const bmap_face_t *f, float st[2]);
void BMap_MeshBounds(const bmap_mesh_t *m, float mins[3], float maxs[3]);
bool BMap_MeshIsConvex(const bmap_mesh_t *m);

/* Hammer 5-style authoring operations */
int BMap_AddBox(bmap_t *bm, const char *name, const float mins[3], const float maxs[3],
                const char *material, int contents, uint32_t model_index);
int BMap_AddPolygonPrism(bmap_t *bm, const char *name, const float (*poly2d)[2], int npts,
                         float zmin, float zmax, const char *material, int contents, uint32_t model_index);
int BMap_AddLight(bmap_t *bm, const char *name, const float origin[3], const float color[3],
                  float radius, float intensity, bool is_directional, const float dir[3]);

bool BMap_ExtrudeFace(bmap_t *bm, int mesh_idx, int face_idx, float distance);
bool BMap_TranslateFace(bmap_t *bm, int mesh_idx, int face_idx, const float delta[3]);
bool BMap_PushFace(bmap_t *bm, int mesh_idx, int face_idx, float distance);
bool BMap_TranslateMesh(bmap_t *bm, int mesh_idx, const float delta[3]);
bool BMap_ScaleFace(bmap_t *bm, int mesh_idx, int face_idx, float factor);
bool BMap_InsetFace(bmap_t *bm, int mesh_idx, int face_idx, float amount);
bool BMap_BevelEdge(bmap_t *bm, int mesh_idx, int v0, int v1, float width);
bool BMap_LoopCut(bmap_t *bm, int mesh_idx, int axis, float coord);
bool BMap_CarveBox(bmap_t *bm, int mesh_idx, const float cut_mins[3], const float cut_maxs[3]);
bool BMap_AlignFaceUV(bmap_t *bm, int src_mesh, int src_face, int dst_mesh, int dst_face);
bool BMap_SaveRtLights(const bmap_t *bm, const char *ospath);

/* Executes a JSON-encoded command (used by GDExtension / C++ module / CLI) and
 * returns a newly allocated JSON response string (caller frees with Mem_Free). */
char *BMap_RunOpJson(const char *bmap_json, const char *op_json);

#endif
