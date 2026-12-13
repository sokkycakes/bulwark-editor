/*
 * test_stage1.c - Stage 1 unit & integration suite for Bulwark Editor core
 */

#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include "bw_animgraph.h"
#include "bw_bmap.h"
#include "bw_bake.h"
#include "bw_particle.h"
#include "bw_rpc.h"
#include "bw_vfs_model.h"

#include "../thirdparty/bulwark-engine/src/common/common.h"
#include "../thirdparty/bulwark-engine/src/common/ftew.h"
#include "../thirdparty/bulwark-engine/src/common/json.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET test_sock_t;
#define TEST_BAD_SOCK INVALID_SOCKET
#define test_close_sock closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
typedef int test_sock_t;
#define TEST_BAD_SOCK (-1)
#define test_close_sock close
#endif
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "CHECK FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		abort(); \
	} \
} while (0)

static void ensure_dir(const char *p)
{
	mkdir(p, 0755);
}

static void write_file_str(const char *p, const char *s)
{
	FILE *f = fopen(p, "wb");
	CHECK(f != NULL);
	fwrite(s, 1, strlen(s), f);
	fclose(f);
}

static void write_file_bytes(const char *p, const void *buf, size_t n)
{
	FILE *f = fopen(p, "wb");
	CHECK(f != NULL);
	fwrite(buf, 1, n, f);
	fclose(f);
}

static void wr_u32(uint8_t *b, size_t ofs, uint32_t v)
{
	memcpy(b + ofs, &v, 4);
}

static void wr_i32(uint8_t *b, size_t ofs, int32_t v)
{
	memcpy(b + ofs, &v, 4);
}

static void wr_f32(uint8_t *b, size_t ofs, float v)
{
	memcpy(b + ofs, &v, 4);
}

static void wr_i16(uint8_t *b, size_t ofs, int16_t v)
{
	memcpy(b + ofs, &v, 2);
}

static void build_test_iqm(const char *out_path)
{
	/* Minimal IQM v2: 1 mesh, 4 positions/normals/uvs, 2 tris, 1 joint */
	uint8_t buf[2048];
	memset(buf, 0, sizeof(buf));

	const char *strings = "\0strip\0concrete\0root\0";
	size_t text_len = 24; /* padded to 4 bytes */
	size_t ofs_text = 124;
	size_t ofs_meshes = ofs_text + text_len;         /* 24 bytes */
	size_t ofs_va = ofs_meshes + 24;                 /* 3 * 20 = 60 bytes */
	size_t ofs_pos = ofs_va + 60;                    /* 4 * 12 = 48 bytes */
	size_t ofs_tc = ofs_pos + 48;                    /* 4 * 8 = 32 bytes */
	size_t ofs_nrm = ofs_tc + 32;                    /* 4 * 12 = 48 bytes */
	size_t ofs_tris = ofs_nrm + 48;                  /* 2 * 12 = 24 bytes */
	size_t ofs_joints = ofs_tris + 24;               /* 1 * 48 = 48 bytes */
	size_t total = ofs_joints + 48;

	memcpy(buf, "INTERQUAKEMODEL\0", 16);
	wr_u32(buf, 16, 2);
	wr_u32(buf, 20, (uint32_t)total);
	wr_u32(buf, 24, 0);
	wr_u32(buf, 28, (uint32_t)text_len);
	wr_u32(buf, 32, (uint32_t)ofs_text);
	wr_u32(buf, 36, 1); /* num_meshes */
	wr_u32(buf, 40, (uint32_t)ofs_meshes);
	wr_u32(buf, 44, 3); /* num_vertexarrays */
	wr_u32(buf, 48, 4); /* num_vertexes */
	wr_u32(buf, 52, (uint32_t)ofs_va);
	wr_u32(buf, 56, 2); /* num_triangles */
	wr_u32(buf, 60, (uint32_t)ofs_tris);
	wr_u32(buf, 64, 0); /* ofs_adjacency */
	wr_u32(buf, 68, 1); /* num_joints */
	wr_u32(buf, 72, (uint32_t)ofs_joints);

	memcpy(buf + ofs_text, strings, 20);

	/* mesh struct: name=1, mat=7, first_vert=0, num_verts=4, first_tri=0, num_tris=2 */
	wr_u32(buf, ofs_meshes + 0, 1);
	wr_u32(buf, ofs_meshes + 4, 7);
	wr_u32(buf, ofs_meshes + 8, 0);
	wr_u32(buf, ofs_meshes + 12, 4);
	wr_u32(buf, ofs_meshes + 16, 0);
	wr_u32(buf, ofs_meshes + 20, 2);

	/* vertex arrays: type, flags, format(7=float), size, offset */
	wr_u32(buf, ofs_va + 0, 0);  wr_u32(buf, ofs_va + 8, 7);  wr_u32(buf, ofs_va + 12, 3); wr_u32(buf, ofs_va + 16, (uint32_t)ofs_pos);
	wr_u32(buf, ofs_va + 20, 1); wr_u32(buf, ofs_va + 28, 7); wr_u32(buf, ofs_va + 32, 2); wr_u32(buf, ofs_va + 36, (uint32_t)ofs_tc);
	wr_u32(buf, ofs_va + 40, 2); wr_u32(buf, ofs_va + 48, 7); wr_u32(buf, ofs_va + 52, 3); wr_u32(buf, ofs_va + 56, (uint32_t)ofs_nrm);

	const float pos[12] = {0, 0, 0,  32, 0, 0,  32, 0, 32,  0, 0, 32};
	const float tc[8] = {0, 0,  1, 0,  1, 1,  0, 1};
	const float nrm[12] = {0, -1, 0,  0, -1, 0,  0, -1, 0,  0, -1, 0};
	for (int i = 0; i < 12; i++) {
		wr_f32(buf, ofs_pos + i * 4, pos[i]);
		wr_f32(buf, ofs_nrm + i * 4, nrm[i]);
	}
	for (int i = 0; i < 8; i++) {
		wr_f32(buf, ofs_tc + i * 4, tc[i]);
	}

	const uint32_t tris[6] = {0, 1, 2,  0, 2, 3};
	for (int i = 0; i < 6; i++) {
		wr_u32(buf, ofs_tris + i * 4, tris[i]);
	}

	/* joint: name=16, parent=-1, translate(0,0,0), rotate(0,0,0,1), scale(1,1,1) */
	wr_u32(buf, ofs_joints + 0, 16);
	wr_i32(buf, ofs_joints + 4, -1);
	wr_f32(buf, ofs_joints + 32, 1.0f);
	wr_f32(buf, ofs_joints + 36, 1.0f);
	wr_f32(buf, ofs_joints + 40, 1.0f);
	wr_f32(buf, ofs_joints + 44, 1.0f);

	write_file_bytes(out_path, buf, total);
}

static void build_test_studio_mdl(const char *out_path)
{
	/* Minimal GoldSrc IDST v10 MDL: 1 bone, 1 seqgroup, 1 seq, 1 texture, 1 quad fan (2 tris) */
	uint8_t buf[4096];
	memset(buf, 0, sizeof(buf));

	size_t ofs_bones = 244;                   /* 1 * 112 */
	size_t ofs_hb = ofs_bones + 112;          /* 32 */
	size_t ofs_sg = ofs_hb + 32;              /* 104 */
	size_t ofs_anim = ofs_sg + 104;           /* 12 */
	size_t ofs_seq = ofs_anim + 12;           /* 176 */
	size_t ofs_tex = ofs_seq + 176;           /* 80 */
	size_t ofs_px = ofs_tex + 80;             /* 64 + 768 = 832 */
	size_t ofs_skin = ofs_px + 832;           /* 4 */
	size_t ofs_vinfo = ofs_skin + 4;          /* 4 */
	size_t ofs_ninfo = ofs_vinfo + 4;         /* 4 */
	size_t ofs_verts = ofs_ninfo + 4;         /* 4 * 12 = 48 */
	size_t ofs_norms = ofs_verts + 48;        /* 1 * 12 = 12 */
	size_t ofs_cmds = ofs_norms + 12;         /* 2 + 4*8 + 2 = 36 */
	size_t ofs_mesh = ofs_cmds + 36;          /* 20 */
	size_t ofs_sub = ofs_mesh + 20;           /* 112 */
	size_t ofs_bp = ofs_sub + 112;            /* 76 */
	size_t total = ofs_bp + 76;

	memcpy(buf, "IDST", 4);
	wr_i32(buf, 4, 10);
	memcpy(buf + 8, "prop.mdl", 9);
	wr_i32(buf, 72, (int32_t)total);

	wr_i32(buf, 140, 1); wr_i32(buf, 144, (int32_t)ofs_bones);
	wr_i32(buf, 156, 1); wr_i32(buf, 160, (int32_t)ofs_hb);
	wr_i32(buf, 164, 1); wr_i32(buf, 168, (int32_t)ofs_seq);
	wr_i32(buf, 172, 1); wr_i32(buf, 176, (int32_t)ofs_sg);
	wr_i32(buf, 180, 1); wr_i32(buf, 184, (int32_t)ofs_tex); wr_i32(buf, 188, (int32_t)ofs_px);
	wr_i32(buf, 192, 1); wr_i32(buf, 196, 1); wr_i32(buf, 200, (int32_t)ofs_skin);
	wr_i32(buf, 204, 1); wr_i32(buf, 208, (int32_t)ofs_bp);

	memcpy(buf + ofs_bones, "root", 5);
	wr_i32(buf, ofs_bones + 32, -1);
	for (int k = 0; k < 6; k++) {
		wr_i32(buf, ofs_bones + 40 + k * 4, -1);
		wr_f32(buf, ofs_bones + 88 + k * 4, (k >= 3) ? 0.01f : 1.0f);
	}
	memcpy(buf + ofs_sg, "default", 8);
	memcpy(buf + ofs_seq, "idle", 5);
	wr_f32(buf, ofs_seq + 32, 5.0f);
	wr_i32(buf, ofs_seq + 36, 1);
	wr_i32(buf, ofs_seq + 56, 1);
	wr_i32(buf, ofs_seq + 120, 1);
	wr_i32(buf, ofs_seq + 124, (int32_t)ofs_anim);

	memcpy(buf + ofs_tex, "tex.bmp", 8);
	wr_i32(buf, ofs_tex + 64, 0);
	wr_i32(buf, ofs_tex + 68, 8);
	wr_i32(buf, ofs_tex + 72, 8);
	wr_i32(buf, ofs_tex + 76, (int32_t)ofs_px);
	memset(buf + ofs_px, 1, 64);
	buf[ofs_px + 64 + 3] = 220;
	buf[ofs_px + 64 + 4] = 120;
	buf[ofs_px + 64 + 5] = 40;

	const float v[12] = {-16, -16, 0,  16, -16, 0,  16, 16, 0,  -16, 16, 0};
	for (int i = 0; i < 12; i++) {
		wr_f32(buf, ofs_verts + i * 4, v[i]);
	}
	wr_f32(buf, ofs_norms + 8, 1.0f);

	wr_i16(buf, ofs_cmds, -4); /* triangle fan of 4 vertices */
	const int16_t uvs[8] = {0, 0, 7, 0, 7, 7, 0, 7};
	for (int c = 0; c < 4; c++) {
		size_t p = ofs_cmds + 2 + c * 8;
		wr_i16(buf, p + 0, (int16_t)c);
		wr_i16(buf, p + 2, 0);
		wr_i16(buf, p + 4, uvs[c * 2]);
		wr_i16(buf, p + 6, uvs[c * 2 + 1]);
	}
	wr_i16(buf, ofs_cmds + 2 + 32, 0);

	wr_i32(buf, ofs_mesh + 0, 2);
	wr_i32(buf, ofs_mesh + 4, (int32_t)ofs_cmds);
	wr_i32(buf, ofs_mesh + 8, 0);

	memcpy(buf + ofs_sub, "body", 5);
	wr_i32(buf, ofs_sub + 72, 1);
	wr_i32(buf, ofs_sub + 76, (int32_t)ofs_mesh);
	wr_i32(buf, ofs_sub + 80, 4);
	wr_i32(buf, ofs_sub + 84, (int32_t)ofs_vinfo);
	wr_i32(buf, ofs_sub + 88, (int32_t)ofs_verts);
	wr_i32(buf, ofs_sub + 92, 1);
	wr_i32(buf, ofs_sub + 96, (int32_t)ofs_ninfo);
	wr_i32(buf, ofs_sub + 100, (int32_t)ofs_norms);

	memcpy(buf + ofs_bp, "studio", 7);
	wr_i32(buf, ofs_bp + 64, 1);
	wr_i32(buf, ofs_bp + 68, 1);
	wr_i32(buf, ofs_bp + 72, (int32_t)ofs_sub);

	write_file_bytes(out_path, buf, total);
}

static void test_bmap_ops(void)
{
	printf("[test_stage1] 1. .bmap CRUD + Hammer 5 geometry ops...\n");
	bmap_t *bm = BMap_New();
	CHECK(bm != NULL);

	float mins[3] = {-128, -128, 0};
	float maxs[3] = {128, 128, 128};
	int box_idx = BMap_AddBox(bm, "room_block", mins, maxs, "concrete", BMAP_CONTENTS_SOLID, 0);
	CHECK(box_idx == 0);
	CHECK(bm->meshes[0].numverts == 8);
	CHECK(bm->meshes[0].numfaces == 6);
	CHECK(BMap_MeshIsConvex(&bm->meshes[0]));

	float hex[6][2];
	for (int i = 0; i < 6; i++) {
		float a = (float)i * 6.2831853f / 6.0f;
		hex[i][0] = cosf(a) * 32.0f;
		hex[i][1] = sinf(a) * 32.0f;
	}
	int prism = BMap_AddPolygonPrism(bm, "hex_pillar", hex, 6, 0.0f, 96.0f, "brick", BMAP_CONTENTS_SOLID, 0);
	CHECK(prism == 1);
	CHECK(bm->meshes[prism].numfaces == 8);

	/* Test ExtrudeFace, InsetFace, BevelEdge, LoopCut, CarveBox, AlignFaceUV */
	int old_v = bm->meshes[0].numverts;
	CHECK(BMap_ExtrudeFace(bm, 0, 0, 32.0f));
	CHECK(bm->meshes[0].numverts > old_v);
	CHECK(BMap_InsetFace(bm, 0, 1, 8.0f));
	CHECK(BMap_BevelEdge(bm, 0, 0, 1, 4.0f));
	CHECK(BMap_LoopCut(bm, 0, 2, 64.0f));
	CHECK(BMap_AlignFaceUV(bm, 1, 0, 0, 0));
	CHECK(strcmp(bm->meshes[0].faces[0].material, "brick") == 0);

	float cmin[3] = {-32, -32, 0}, cmax[3] = {32, 32, 128};
	CHECK(BMap_CarveBox(bm, 0, cmin, cmax));

	/* JSON write + parse roundtrip */
	strbuf_t sb = {0};
	BMap_Write(bm, &sb);
	char err[256] = {0};
	bmap_t *rt = BMap_Parse(sb.data, err, sizeof(err));
	CHECK(rt != NULL);
	CHECK(rt->nummeshes == bm->nummeshes);

	char *op_res = BMap_RunOpJson(sb.data, "{\"op\":\"extrude_face\",\"mesh\":1,\"face\":0,\"distance\":16}");
	CHECK(op_res != NULL && strstr(op_res, "\"meshes\"") != NULL);

	Mem_Free(op_res);
	SB_Free(&sb);
	BMap_Free(rt);
	BMap_Free(bm);
	printf("  -> passed\n");
}

static void test_bake_ftew(void)
{
	printf("[test_stage1] 2. bwbake CPU shadow raycast + PNG atlas + .lgrid + FTEW_Parse...\n");
	ensure_dir("/tmp/bw_stage1_test");

	bmap_t *bm = BMap_New();
	float floor_min[3] = {-256, -256, -16}, floor_max[3] = {256, 256, 0};
	BMap_AddBox(bm, "floor", floor_min, floor_max, "concrete", BMAP_CONTENTS_SOLID, 0);

	/* Shadow caster pillar between light and far corner */
	float pil_min[3] = {48, -32, 0}, pil_max[3] = {96, 32, 128};
	BMap_AddBox(bm, "pillar", pil_min, pil_max, "brick", BMAP_CONTENTS_SOLID, 0);

	float lpos[3] = {-64, 0, 64}, lcol[3] = {1.0f, 0.9f, 0.8f};
	BMap_AddLight(bm, "lamp", lpos, lcol, 400.0f, 2.0f, false, NULL);

	bwbake_opts_t opts;
	BWBake_DefaultOpts(&opts);
	opts.write_lightmap_atlas = true;
	opts.subdivide_size = 64.0f;
	Str_Copy(opts.out_atlas_png, "/tmp/bw_stage1_test/baked_lm.png", sizeof(opts.out_atlas_png));
	Str_Copy(opts.out_lgrid_json, "/tmp/bw_stage1_test/baked.lgrid", sizeof(opts.out_lgrid_json));

	uint8_t *ftew_buf = NULL;
	size_t ftew_len = 0;
	bwbake_report_t rep;
	bool ok = BWBake_CompileWorld(bm, NULL, NULL, &opts, &ftew_buf, &ftew_len, &rep);
	CHECK(ok);
	CHECK(ftew_buf != NULL && ftew_len > 96);
	CHECK(rep.num_materials >= 2);
	CHECK(rep.num_colliders == 2);
	CHECK(rep.num_lights >= 1);
	CHECK(rep.lgrid_cells > 0);

	ftew_t parsed;
	char err[256] = {0};
	CHECK(FTEW_Parse(ftew_buf, ftew_len, &parsed, err, sizeof(err)));
	CHECK(parsed.numcolliders == 2);

	/* Verify subdivided mesh has both bright (lit) and dark (shadowed/far) vertex RGBA */
	uint8_t min_r = 255, max_r = 0;
	for (int m = 0; m < parsed.nummeshes; m++) {
		const ftew_mesh_t *mesh = &parsed.meshes[m];
		for (uint32_t v = 0; v < mesh->numverts; v++) {
			float xyz[3], st[2], rgba[4];
			FTEW_Vertex(mesh, v, xyz, st, rgba);
			uint8_t r = (uint8_t)(rgba[0] * 255.0f);
			if (r < min_r) min_r = r;
			if (r > max_r) max_r = r;
		}
	}
	CHECK(max_r > min_r + 20);

	/* Verify valid PNG signature on lightmap atlas */
	FILE *fp = fopen(opts.out_atlas_png, "rb");
	CHECK(fp != NULL);
	uint8_t sig[8] = {0};
	CHECK(fread(sig, 1, 8, fp) == 8);
	fclose(fp);
	const uint8_t png_magic[8] = {137, 80, 78, 71, 13, 10, 26, 10};
	CHECK(memcmp(sig, png_magic, 8) == 0);

	FILE *fl = fopen(opts.out_lgrid_json, "rb");
	CHECK(fl != NULL);
	fclose(fl);

	FTEW_Free(&parsed);
	Mem_Free(ftew_buf);
	BMap_Free(bm);
	printf("  -> passed (mats=%d meshes=%d tris=%d rgba=[%u..%u])\n",
	       rep.num_materials, rep.num_meshes, rep.num_triangles, min_r, max_r);
}

static void test_vfs_models_and_scene(void)
{
	printf("[test_stage1] 3. VFS, FTEMANIFEST, IQM/MDL decoding, & Scene resolver...\n");
	ensure_dir("/tmp/bw_stage1_test/vfs");
	ensure_dir("/tmp/bw_stage1_test/vfs/base");
	ensure_dir("/tmp/bw_stage1_test/vfs/base/models");
	ensure_dir("/tmp/bw_stage1_test/vfs/base/prefabs");
	ensure_dir("/tmp/bw_stage1_test/vfs/base/maps");
	ensure_dir("/tmp/bw_stage1_test/vfs/mod_alpha");

	write_file_str("/tmp/bw_stage1_test/vfs/mod_alpha.fmf",
		       "FTEMANIFEST\n"
		       "GAME \"Alpha Mod\"\n"
		       "BASEGAME base\n"
		       "BASEGAME mod_alpha\n");

	write_file_str("/tmp/bw_stage1_test/vfs/base/prefabs/crate.prefab",
		       "{\n"
		       "  \"RootObject\": {\n"
		       "    \"__guid\": \"00000000-0000-0000-0000-000000000001\",\n"
		       "    \"__version\": 2,\n"
		       "    \"Flags\": 0,\n"
		       "    \"Name\": \"crate_prefab\",\n"
		       "    \"Position\": \"0,0,0\",\n"
		       "    \"Enabled\": true,\n"
		       "    \"Components\": [{\"__type\": \"Bulwark.Entity\", \"__guid\": \"00000000-0000-0000-0000-000000000010\", \"__enabled\": true, \"Flags\": 0, \"classname\": \"misc_model\", \"model\": \"models/test.iqm\"}],\n"
		       "    \"Children\": []\n"
		       "  }\n"
		       "}\n");

	write_file_str("/tmp/bw_stage1_test/vfs/base/maps/demo.scene",
		       "{\n"
		       "  \"__guid\": \"00000000-0000-0000-0000-0000000000ff\",\n"
		       "  \"GameObjects\": [\n"
		       "    {\"__guid\": \"00000000-0000-0000-0000-000000000002\", \"__version\": 2, \"Flags\": 0, \"Name\": \"CrateA\", \"Position\": \"64,0,0\", \"Enabled\": true, \"__Prefab\": \"prefabs/crate.prefab\", \"__PrefabInstancePatch\": {}, \"__PrefabVariables\": {}}\n"
		       "  ]\n"
		       "}\n");

	build_test_iqm("/tmp/bw_stage1_test/vfs/base/models/test.iqm");
	build_test_studio_mdl("/tmp/bw_stage1_test/vfs/base/models/prop.mdl");

	char *games = BWM_DispatchNativeCall("list_games", "/tmp/bw_stage1_test/vfs", "", "");
	CHECK(games != NULL && strstr(games, "Alpha Mod") != NULL);
	Mem_Free(games);

	char *init_r = BWM_DispatchNativeCall("init_vfs", "/tmp/bw_stage1_test/vfs", "base", "");
	CHECK(init_r != NULL && strstr(init_r, "\"ok\":true") != NULL);
	Mem_Free(init_r);

	char *iqm_json = BWM_DispatchNativeCall("load_model", "/tmp/bw_stage1_test/vfs/base/models/test.iqm", "", "");
	CHECK(iqm_json != NULL && strstr(iqm_json, "\"format\":\"iqm\"") != NULL);
	CHECK(strstr(iqm_json, "\"strip\"") != NULL);
	Mem_Free(iqm_json);

	char *mdl_json = BWM_DispatchNativeCall("load_model", "/tmp/bw_stage1_test/vfs/base/models/prop.mdl", "", "");
	CHECK(mdl_json != NULL && strstr(mdl_json, "\"format\":\"studio\"") != NULL);
	CHECK(strstr(mdl_json, "\"rgba_b64\"") != NULL);
	Mem_Free(mdl_json);

	char *ents = BWM_DispatchNativeCall("scene_to_entities", "/tmp/bw_stage1_test/vfs/base/maps/demo.scene", "demo", "");
	Mem_Free(ents);

	char *res = BWM_DispatchNativeCall("resolve_scene", "/tmp/bw_stage1_test/vfs/base/maps/demo.scene", "demo", "");
	CHECK(res != NULL && strstr(res, "\"GameObjects\"") != NULL);
	Mem_Free(res);
	printf("  -> passed\n");
}

typedef struct {
	bw_rpc_server_t *srv;
	volatile int stop;
} rpc_poll_ctx_t;

static void rpc_test_handler(const char *method, const char *params_json, strbuf_t *result_json, void *ctx)
{
	(void)ctx;
	SB_Printf(result_json, "{\"ok\":true,\"method\":\"%s\",\"echo\":%s}",
		  method, (params_json && *params_json) ? params_json : "{}");
}

static void *rpc_thread_fn(void *arg)
{
	rpc_poll_ctx_t *p = (rpc_poll_ctx_t *)arg;
	while (!p->stop) {
		BWRpc_Poll(p->srv, rpc_test_handler, NULL);
		usleep(1000);
	}
	return NULL;
}

static void test_rpc_loopback(void)
{
	printf("[test_stage1] 4. BWRpc TCP JSON-RPC 2.0 loopback...\n");
	int port = 19847;
	bw_rpc_server_t *srv = NULL;
	for (int i = 0; i < 16 && !srv; i++) {
		port = 19847 + i;
		srv = BWRpc_StartServer(port);
	}
	CHECK(srv != NULL);

	rpc_poll_ctx_t ctx = {srv, 0};
	pthread_t th;
	CHECK(pthread_create(&th, NULL, rpc_thread_fn, &ctx) == 0);

	strbuf_t out = {0};
	CHECK(BWRpc_CallClient("127.0.0.1", port, "editor.status", "{\"v\":1}", &out));
	CHECK(out.data && strstr(out.data, "\"ok\":true") != NULL);
	CHECK(strstr(out.data, "editor.status") != NULL);

	ctx.stop = 1;
	pthread_join(th, NULL);
	SB_Free(&out);
	BWRpc_StopServer(srv);
	printf("  -> passed (port %d)\n", port);
}

typedef struct {
	test_sock_t fd;
	int got_expected;
} rcon_mock_ctx_t;

static void *rcon_mock_thread_fn(void *arg)
{
	rcon_mock_ctx_t *ctx = (rcon_mock_ctx_t *)arg;
	struct sockaddr_in peer;
	socklen_t peer_len = sizeof(peer);
	char buf[1024];
	int n = (int)recvfrom(ctx->fd, buf, sizeof(buf) - 1, 0,
			      (struct sockaddr *)&peer, &peer_len);
	if (n > 4) {
		buf[n] = '\0';
		const unsigned char *u = (const unsigned char *)buf;
		if (u[0] == 0xff && u[1] == 0xff && u[2] == 0xff && u[3] == 0xff &&
		    strstr(buf + 4, "rcon testpw status") != NULL) {
			ctx->got_expected = 1;
			const char *resp = "\xff\xff\xff\xffprint\nmap stage1 ok\n";
			sendto(ctx->fd, resp, (int)strlen(resp), 0,
			       (const struct sockaddr *)&peer, peer_len);
		}
	}
	return NULL;
}

static void test_stage1_5_polish(void)
{
	printf("[test_stage1] 5. Stage 1.5 bmap handles, .rtlights, stub progs.dat, UDP RCON...\n");
	ensure_dir("/tmp/bw_stage1_test");

	bmap_t *bm = BMap_New();
	CHECK(bm != NULL);
	float mins[3] = {-64, -64, 0};
	float maxs[3] = {64, 64, 64};
	CHECK(BMap_AddBox(bm, "handle_box", mins, maxs, "concrete", BMAP_CONTENTS_SOLID, 0) == 0);
	float lpos[3] = {0, 0, 128}, lcol[3] = {1.0f, 0.9f, 0.8f};
	CHECK(BMap_AddLight(bm, "lamp1", lpos, lcol, 320.0f, 1.5f, false, NULL) == 0);

	/* Face push, translate, mesh translate, scale */
	CHECK(BMap_PushFace(bm, 0, 0, 16.0f));
	float fdelta[3] = {4.0f, -4.0f, 8.0f};
	CHECK(BMap_TranslateFace(bm, 0, 1, fdelta));
	CHECK(BMap_ScaleFace(bm, 0, 0, 0.5f));
	float mdelta[3] = {16.0f, 0.0f, 0.0f};
	float x0 = bm->meshes[0].verts[0][0];
	CHECK(BMap_TranslateMesh(bm, 0, mdelta));
	CHECK(fabsf(bm->meshes[0].verts[0][0] - (x0 + 16.0f)) < 1e-3f);

	/* face_info JSON endpoint */
	strbuf_t sb = {0};
	BMap_Write(bm, &sb);
	char *finfo = BMap_RunOpJson(sb.data, "{\"op\":\"face_info\",\"mesh\":0,\"face\":0}");
	CHECK(finfo != NULL);
	CHECK(strstr(finfo, "\"ok\":true") != NULL);
	CHECK(strstr(finfo, "\"normal\"") != NULL);
	CHECK(strstr(finfo, "\"tangent\"") != NULL);
	CHECK(strstr(finfo, "\"edges\"") != NULL);
	CHECK(strstr(finfo, "\"bounds\"") != NULL);
	Mem_Free(finfo);
	SB_Free(&sb);

	/* .rtlights export */
	const char *rtl_path = "/tmp/bw_stage1_test/stage1_5.rtlights";
	CHECK(BMap_SaveRtLights(bm, rtl_path));
	struct stat rtl_st;
	CHECK(stat(rtl_path, &rtl_st) == 0 && rtl_st.st_size > 10);
	BMap_Free(bm);

	/* Stub QuakeC v6 progs.dat generator */
	const char *progs_path = "/tmp/bw_stage1_test/stub_progs.dat";
	CHECK(BWM_WriteStubProgs(progs_path));
	struct stat pst;
	CHECK(stat(progs_path, &pst) == 0 && pst.st_size > 56);
	FILE *pf = fopen(progs_path, "rb");
	CHECK(pf != NULL);
	uint8_t hdr[8];
	CHECK(fread(hdr, 1, 8, pf) == 8);
	fclose(pf);
	uint32_t ver = (uint32_t)hdr[0] | ((uint32_t)hdr[1] << 8) |
		       ((uint32_t)hdr[2] << 16) | ((uint32_t)hdr[3] << 24);
	CHECK(ver == 6);

	/* UDP RCON loopback */
#ifdef _WIN32
	WSADATA wsa;
	WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
	test_sock_t fd = socket(AF_INET, SOCK_DGRAM, 0);
	CHECK(fd != TEST_BAD_SOCK);
#ifdef _WIN32
	DWORD rcv_ms = 2000;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&rcv_ms, sizeof(rcv_ms));
#else
	struct timeval tv = {2, 0};
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = htons(0);
	CHECK(bind(fd, (const struct sockaddr *)&addr, sizeof(addr)) == 0);
	socklen_t alen = sizeof(addr);
	CHECK(getsockname(fd, (struct sockaddr *)&addr, &alen) == 0);
	int rcon_port = (int)ntohs(addr.sin_port);

	rcon_mock_ctx_t rctx = {fd, 0};
	pthread_t rth;
	CHECK(pthread_create(&rth, NULL, rcon_mock_thread_fn, &rctx) == 0);

	strbuf_t reply = {0};
	CHECK(BWRpc_SendEngineRcon("127.0.0.1", rcon_port, "testpw", "status", 1500, &reply));
	pthread_join(rth, NULL);
	test_close_sock(fd);
	CHECK(rctx.got_expected == 1);
	CHECK(reply.data != NULL && strstr(reply.data, "map stage1 ok") != NULL);
	SB_Free(&reply);

	printf("  -> passed (rcon port %d)\n", rcon_port);
}

static void build_skel2_iqm(const char *out_path)
{
	uint8_t buf[4096];
	memset(buf, 0, sizeof(buf));

	const char strings[36] = "\0strip\0white\0root\0tip\0still\0bend\0\0\0";
	/* offsets: strip=1, white=7, root=13, tip=18, still=22, bend=28 */
	size_t ofs_text = 124;
	size_t ofs_meshes = ofs_text + 36;               /* 24 */
	size_t ofs_va = ofs_meshes + 24;                 /* 5 * 20 = 100 */
	size_t ofs_pos = ofs_va + 100;                   /* 4 * 12 = 48 */
	size_t ofs_tc = ofs_pos + 48;                    /* 4 * 8 = 32 */
	size_t ofs_nrm = ofs_tc + 32;                    /* 4 * 12 = 48 */
	size_t ofs_bidx = ofs_nrm + 48;                  /* 4 * 4 = 16 */
	size_t ofs_bw = ofs_bidx + 16;                   /* 4 * 4 = 16 */
	size_t ofs_tris = ofs_bw + 16;                   /* 2 * 12 = 24 */
	size_t ofs_joints = ofs_tris + 24;               /* 2 * 48 = 96 */
	size_t ofs_poses = ofs_joints + 96;              /* 2 * 88 = 176 */
	size_t ofs_anims = ofs_poses + 176;              /* 2 * 20 = 40 */
	size_t ofs_frames = ofs_anims + 40;              /* 3 * 8 = 24 */
	size_t total = ofs_frames + 24;

	memcpy(buf, "INTERQUAKEMODEL\0", 16);
	wr_u32(buf, 16, 2);
	wr_u32(buf, 20, (uint32_t)total);
	wr_u32(buf, 28, 36);              wr_u32(buf, 32, (uint32_t)ofs_text);
	wr_u32(buf, 36, 1);               wr_u32(buf, 40, (uint32_t)ofs_meshes);
	wr_u32(buf, 44, 5);               wr_u32(buf, 48, 4); wr_u32(buf, 52, (uint32_t)ofs_va);
	wr_u32(buf, 56, 2);               wr_u32(buf, 60, (uint32_t)ofs_tris);
	wr_u32(buf, 68, 2);               wr_u32(buf, 72, (uint32_t)ofs_joints);
	wr_u32(buf, 76, 2);               wr_u32(buf, 80, (uint32_t)ofs_poses);
	wr_u32(buf, 84, 2);               wr_u32(buf, 88, (uint32_t)ofs_anims);
	wr_u32(buf, 92, 3);               wr_u32(buf, 96, 4); wr_u32(buf, 100, (uint32_t)ofs_frames);

	memcpy(buf + ofs_text, strings, 33);
	wr_u32(buf, ofs_meshes + 0, 1); wr_u32(buf, ofs_meshes + 4, 7);
	wr_u32(buf, ofs_meshes + 12, 4); wr_u32(buf, ofs_meshes + 20, 2);

	/* va: pos(0,7,3), tc(1,7,2), nrm(2,7,3), bidx(4,1,4), bw(5,1,4) */
	wr_u32(buf, ofs_va + 0, 0);  wr_u32(buf, ofs_va + 8, 7);  wr_u32(buf, ofs_va + 12, 3); wr_u32(buf, ofs_va + 16, (uint32_t)ofs_pos);
	wr_u32(buf, ofs_va + 20, 1); wr_u32(buf, ofs_va + 28, 7); wr_u32(buf, ofs_va + 32, 2); wr_u32(buf, ofs_va + 36, (uint32_t)ofs_tc);
	wr_u32(buf, ofs_va + 40, 2); wr_u32(buf, ofs_va + 48, 7); wr_u32(buf, ofs_va + 52, 3); wr_u32(buf, ofs_va + 56, (uint32_t)ofs_nrm);
	wr_u32(buf, ofs_va + 60, 4); wr_u32(buf, ofs_va + 68, 1); wr_u32(buf, ofs_va + 72, 4); wr_u32(buf, ofs_va + 76, (uint32_t)ofs_bidx);
	wr_u32(buf, ofs_va + 80, 5); wr_u32(buf, ofs_va + 88, 1); wr_u32(buf, ofs_va + 92, 4); wr_u32(buf, ofs_va + 96, (uint32_t)ofs_bw);

	const float pos[12] = {0, 0, 0,  32, 0, 0,  64, 0, 0,  64, 0, 8};
	const float tc[8] = {0, 0,  0.5f, 0,  1, 0,  1, 1};
	const float nrm[12] = {0, -1, 0,  0, -1, 0,  0, -1, 0,  0, -1, 0};
	for (int i = 0; i < 12; i++) { wr_f32(buf, ofs_pos + i * 4, pos[i]); wr_f32(buf, ofs_nrm + i * 4, nrm[i]); }
	for (int i = 0; i < 8; i++) wr_f32(buf, ofs_tc + i * 4, tc[i]);
	buf[ofs_bidx + 8] = 1;
	buf[ofs_bidx + 12] = 1;
	for (int i = 0; i < 4; i++) buf[ofs_bw + i * 4] = 255;
	const uint32_t tris[6] = {1, 2, 3,  0, 1, 3};
	for (int i = 0; i < 6; i++) wr_u32(buf, ofs_tris + i * 4, tris[i]);

	/* joints */
	wr_u32(buf, ofs_joints + 0, 13); wr_i32(buf, ofs_joints + 4, -1);
	for (int k = 6; k <= 9; k++) wr_f32(buf, ofs_joints + 8 + k * 4, 1.0f);
	wr_u32(buf, ofs_joints + 48, 18); wr_i32(buf, ofs_joints + 52, 0);
	wr_f32(buf, ofs_joints + 56, 32.0f);
	for (int k = 6; k <= 9; k++) wr_f32(buf, ofs_joints + 56 + k * 4, 1.0f);

	/* poses */
	float qs = 2.0f / 65535.0f;
	wr_i32(buf, ofs_poses, -1);
	for (int k = 6; k <= 9; k++) wr_f32(buf, ofs_poses + 8 + k * 4, 1.0f);
	wr_i32(buf, ofs_poses + 88, 0); wr_u32(buf, ofs_poses + 92, 0x78);
	wr_f32(buf, ofs_poses + 96 + 0, 32.0f);
	for (int k = 3; k <= 6; k++) {
		wr_f32(buf, ofs_poses + 96 + k * 4, -1.0f);
		wr_f32(buf, ofs_poses + 136 + k * 4, qs);
	}
	for (int k = 7; k <= 9; k++) wr_f32(buf, ofs_poses + 96 + k * 4, 1.0f);

	/* anims */
	wr_u32(buf, ofs_anims + 0, 22); wr_u32(buf, ofs_anims + 4, 0); wr_u32(buf, ofs_anims + 8, 1); wr_f32(buf, ofs_anims + 12, 10.0f); wr_u32(buf, ofs_anims + 16, 0);
	wr_u32(buf, ofs_anims + 20, 28); wr_u32(buf, ofs_anims + 24, 0); wr_u32(buf, ofs_anims + 28, 3); wr_f32(buf, ofs_anims + 32, 10.0f); wr_u32(buf, ofs_anims + 36, 1);

	/* frames: 0, 90, 180 deg Z rotation */
	float angs[3] = {0.0f, 1.5707963f, 3.1415926f};
	for (int f = 0; f < 3; f++) {
		float q[4] = {0.0f, 0.0f, sinf(angs[f] * 0.5f), cosf(angs[f] * 0.5f)};
		for (int c = 0; c < 4; c++) {
			uint16_t u = (uint16_t)(int)roundf((q[c] + 1.0f) / qs);
			buf[ofs_frames + f * 8 + c * 2] = (uint8_t)(u & 0xff);
			buf[ofs_frames + f * 8 + c * 2 + 1] = (uint8_t)((u >> 8) & 0xff);
		}
	}
	write_file_bytes(out_path, buf, total);
}

static void build_test_pcf(const char *out_path)
{
	uint8_t buf[512];
	size_t p = 0;
	const char *hdr = "<!-- dmx encoding binary 2 format pcf 1 -->\n";
	memcpy(buf, hdr, strlen(hdr));
	p = strlen(hdr);
	buf[p++] = 0;

	/* numstrings = 2: "DmeParticleSystemDefinition", "max_particles" */
	buf[p++] = 2; buf[p++] = 0;
	const char *s0 = "DmeParticleSystemDefinition";
	const char *s1 = "max_particles";
	memcpy(buf + p, s0, strlen(s0) + 1); p += strlen(s0) + 1;
	memcpy(buf + p, s1, strlen(s1) + 1); p += strlen(s1) + 1;

	/* numelems = 1 */
	wr_i32(buf, p, 1); p += 4;
	/* elem 0 header: type=0, name="boom_sys", 16B guid */
	buf[p++] = 0; buf[p++] = 0;
	const char *en = "boom_sys";
	memcpy(buf + p, en, strlen(en) + 1); p += strlen(en) + 1;
	memset(buf + p, 0x11, 16); p += 16;

	/* elem 0 body: nattrs=1, attr name=1 ("max_particles"), type=2 (AT_INT), value=64 */
	wr_i32(buf, p, 1); p += 4;
	buf[p++] = 1; buf[p++] = 0;
	buf[p++] = 2;
	wr_i32(buf, p, 64); p += 4;

	write_file_bytes(out_path, buf, p);
}

static void test_stage2_animgraph_and_particles(void)
{
	printf("[test_stage2] 6. Stage 2 AnimGraph, CPU skinning, r_part sim, and .pcf...\n");
	ensure_dir("/tmp/bw_stage1_test");

	const char *iqm2 = "/tmp/bw_stage1_test/skel2.iqm";
	build_skel2_iqm(iqm2);

	/* 6a. Model inspection includes bone head/tail, duration, studio hitboxes */
	strbuf_t mjs = {0};
	CHECK(BWM_ReadModelJson(iqm2, &mjs));
	CHECK(mjs.data && strstr(mjs.data, "\"head\"") != NULL && strstr(mjs.data, "\"tail\"") != NULL);
	CHECK(strstr(mjs.data, "\"duration\"") != NULL);
	SB_Free(&mjs);

	strbuf_t mdl_js = {0};
	CHECK(BWM_ReadModelJson("/tmp/bw_stage1_test/vfs/base/models/prop.mdl", &mdl_js));
	CHECK(mdl_js.data && strstr(mdl_js.data, "\"hitboxes\"") != NULL && strstr(mdl_js.data, "\"attachments\"") != NULL);
	SB_Free(&mdl_js);

	/* 6b. AnimGraph graph ops, validation, roundtrip, stateful transition & CPU skinning */
	char *r0 = BWAG_RunOpJson(iqm2, "", "{\"op\":\"init_default\"}");
	CHECK(r0 != NULL && strstr(r0, "\"ok\":true") != NULL);
	char err[256] = {0};
	json_t *j0 = JSON_Parse(r0, err, sizeof(err));
	CHECK(j0 != NULL);
	char *ag_txt = Mem_Strdup(JSON_GetString(j0, "text", ""));
	JSON_Free(j0);
	Mem_Free(r0);

	const char *ops[] = {
		"{\"op\":\"add_mask\",\"id\":\"upper\",\"mode\":\"subtree\",\"bone_a\":\"tip\"}",
		"{\"op\":\"add_clip\",\"id\":\"idle_c\",\"anim\":\"still\",\"loop_mode\":\"loop\"}",
		"{\"op\":\"add_clip\",\"id\":\"bend_c\",\"anim\":\"bend\",\"loop_mode\":\"loop\"}",
		"{\"op\":\"add_blend\",\"id\":\"loco\",\"a\":\"idle_c\",\"b\":\"bend_c\",\"param\":\"speed\",\"min\":0,\"max\":300}",
		"{\"op\":\"add_statemachine\",\"id\":\"sm\",\"states\":[{\"name\":\"idle\",\"node\":\"idle_c\"},{\"name\":\"move\",\"node\":\"loco\"}],\"transitions\":[{\"from\":\"idle\",\"to\":\"move\",\"cond\":\"speed > 10\",\"fade\":0.1}]}",
		"{\"op\":\"set_output\",\"output\":\"sm\"}"
	};
	for (size_t i = 0; i < sizeof(ops) / sizeof(ops[0]); i++) {
		char *ri = BWAG_RunOpJson(iqm2, ag_txt, ops[i]);
		CHECK(ri != NULL);
		json_t *ji = JSON_Parse(ri, err, sizeof(err));
		CHECK(ji != NULL && JSON_GetBool(ji, "ok", false));
		Mem_Free(ag_txt);
		ag_txt = Mem_Strdup(JSON_GetString(ji, "text", ""));
		JSON_Free(ji);
		Mem_Free(ri);
	}

	/* Write back JSON -> text roundtrip */
	strbuf_t parsed = {0};
	CHECK(BWAG_ParseToJson(iqm2, ag_txt, &parsed));
	strbuf_t rewritten = {0};
	CHECK(BWAG_WriteFromJson(parsed.data, &rewritten));
	CHECK(strstr(rewritten.data, "statemachine sm") != NULL);
	SB_Free(&parsed);
	SB_Free(&rewritten);

	/* Evaluate idle then transition to move with speed=150 */
	BWAG_ResetCache();
	char *ev0 = BWAG_EvalPoseJson(iqm2, ag_txt, "{\"mode\":\"graph\",\"params\":{\"speed\":0},\"dt\":0.05,\"reset\":true}");
	CHECK(ev0 != NULL && strstr(ev0, "\"ok\":true") != NULL && strstr(ev0, "state idle") != NULL);
	json_t *je0 = JSON_Parse(ev0, err, sizeof(err));
	CHECK(je0 != NULL);
	double x0 = JSON_At(JSON_Get(je0, "verts"), 6)->num; /* vert 2 (tip bone) rest X = 64 */
	CHECK(fabs(x0 - 64.0) < 0.5);
	JSON_Free(je0);
	Mem_Free(ev0);

	char *ev1 = BWAG_EvalPoseJson(iqm2, ag_txt, "{\"mode\":\"graph\",\"params\":{\"speed\":250},\"dt\":0.05}");
	CHECK(ev1 != NULL && strstr(ev1, "\"ok\":true") != NULL);
	CHECK(strstr(ev1, "move") != NULL);
	Mem_Free(ev1);

	/* Advance past fade: 0.1 so crossfade completes into move state */
	char *ev2 = BWAG_EvalPoseJson(iqm2, ag_txt, "{\"mode\":\"graph\",\"params\":{\"speed\":250},\"dt\":0.15}");
	CHECK(ev2 != NULL && strstr(ev2, "\"ok\":true") != NULL);
	json_t *je2 = JSON_Parse(ev2, err, sizeof(err));
	CHECK(je2 != NULL);
	const json_t *jv2 = JSON_Get(je2, "verts");
	double x2 = JSON_At(jv2, 6)->num;
	double y2 = JSON_At(jv2, 7)->num;
	/* Tip rotated away from (64,0,0) under blend/move */
	CHECK(fabs(x2 - 64.0) > 1.0 || fabs(y2) > 1.0);
	JSON_Free(je2);
	Mem_Free(ev2);
	BWAG_ResetCache();
	Mem_Free(ag_txt);

	/* 6c. r_part ops + deterministic particle simulation */
	char *p0 = BWPart_RunOpJson("", "", "{\"op\":\"init_default\"}");
	CHECK(p0 != NULL && strstr(p0, "\"ok\":true") != NULL);
	json_t *jp0 = JSON_Parse(p0, err, sizeof(err));
	char *cfg_txt = Mem_Strdup(JSON_GetString(jp0, "canonical_text", ""));
	JSON_Free(jp0);
	Mem_Free(p0);

	char *p1 = BWPart_RunOpJson("", cfg_txt,
		"{\"op\":\"set_stage_prop\",\"effect\":\"main\",\"stage\":0,\"props\":{\"type\":\"spark\",\"count\":[16,16,0],\"gravity\":400,\"lightradius\":128,\"lighttime\":1.0}}");
	CHECK(p1 != NULL && strstr(p1, "\"ok\":true") != NULL);
	json_t *jp1 = JSON_Parse(p1, err, sizeof(err));
	Mem_Free(cfg_txt);
	cfg_txt = Mem_Strdup(JSON_GetString(jp1, "canonical_text", ""));
	JSON_Free(jp1);
	Mem_Free(p1);

	char *sim = BWPart_SimulateJson("", cfg_txt, "{\"effect\":\"main\",\"time\":0.2,\"seed\":42,\"origin\":[0,0,64]}");
	CHECK(sim != NULL && strstr(sim, "\"ok\":true") != NULL);
	json_t *jsim = JSON_Parse(sim, err, sizeof(err));
	CHECK(jsim != NULL && JSON_GetNumber(jsim, "active_count", 0.0) >= 12.0);
	const json_t *jlight = JSON_Get(jsim, "light");
	CHECK(jlight != NULL && JSON_GetBool(jlight, "active", false));
	JSON_Free(jsim);
	Mem_Free(sim);
	Mem_Free(cfg_txt);

	/* 6d. DMX binary v2 .pcf inspection */
	const char *pcf_path = "/tmp/bw_stage1_test/test_fx.pcf";
	build_test_pcf(pcf_path);
	char *pcfj = BWPart_InspectPcfJson(pcf_path);
	CHECK(pcfj != NULL && strstr(pcfj, "\"ok\":true") != NULL);
	CHECK(strstr(pcfj, "boom_sys") != NULL && strstr(pcfj, "\"max_particles\":64") != NULL);
	Mem_Free(pcfj);

	printf("  -> passed\n");
}

int main(void)
{
	test_bmap_ops();
	test_bake_ftew();
	test_vfs_models_and_scene();
	test_rpc_loopback();
	test_stage1_5_polish();
	test_stage2_animgraph_and_particles();
	printf("[test_stage1] ALL STAGE 2 C TESTS PASSED.\n");
	return 0;
}
