/* Bulwark Editor - Model Skeleton / Hitbox / Attachment inspection,
 * .animgraph parser/serializer/ops, and live AnimGraph pose & CPU skinning.
 * ISC licence. */
#ifndef BW_EDITOR_ANIMGRAPH_H
#define BW_EDITOR_ANIMGRAPH_H

#include "../thirdparty/bulwark-engine/src/common/common.h"

/* Parses .animgraph text into structured JSON (ok, is_static, output, params,
 * triggers, masks, nodes, text) and validates it against AnimGraph_Parse(). */
bool BWAG_ParseToJson(const char *model_path, const char *ag_text, strbuf_t *json_out);

/* Serializes a structured AnimGraph JSON object back to canonical .animgraph text. */
bool BWAG_WriteFromJson(const char *graph_json, strbuf_t *ag_text_out);

/* Applies a single JSON graph op (parse, set_text, add_mask, add_clip, add_blend,
 * add_blend2d, add_statemachine, add_state, add_transition, add_layer, add_additive,
 * add_action, add_aimoffset, set_output, remove_node). Caller frees with Mem_Free. */
char *BWAG_RunOpJson(const char *model_path, const char *ag_text, const char *op_json);

/* Evaluates live AnimGraph (or single clip) pose + CPU skins model vertices & normals,
 * plus posed bones, hitboxes, and attachments. Caller frees with Mem_Free. */
char *BWAG_EvalPoseJson(const char *model_path, const char *ag_text, const char *eval_json);

/* Clears cached live AnimGraph evaluation instances. */
void BWAG_ResetCache(void);

#endif
