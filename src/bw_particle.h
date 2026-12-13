/* Bulwark Editor - r_part particle script (particles/*.cfg) parser/serializer,
 * deterministic 3D particle simulator, and Source .pcf (DMX binary v2) inspector.
 * ISC licence. */
#ifndef BW_EDITOR_PARTICLE_H
#define BW_EDITOR_PARTICLE_H

#include "../thirdparty/bulwark-engine/src/common/common.h"

/* Parses r_part script text into structured JSON (effects, stages, text). */
bool BWPart_ParseCfgJson(const char *file_prefix, const char *cfg_text, strbuf_t *json_out);

/* Serializes structured particle JSON back to canonical r_part .cfg text. */
bool BWPart_WriteCfgFromJson(const char *effects_json, strbuf_t *cfg_out);

/* Applies a single JSON op (parse, set_text, init_default, add_effect, add_stage,
 * set_stage_prop, add_ramp, clear_ramps, remove_stage). Caller frees with Mem_Free. */
char *BWPart_RunOpJson(const char *file_prefix, const char *cfg_text, const char *op_json);

/* Runs deterministic particle simulation up to target time matching r_part.c math
 * and returns active particles + light + bounds JSON. Caller frees with Mem_Free. */
char *BWPart_SimulateJson(const char *file_prefix, const char *cfg_text, const char *sim_json);

/* Parses binary DMX v2 Source .pcf file and returns JSON summary of systems and
 * operators/initializers/emitters/renderers/children. Caller frees with Mem_Free. */
char *BWPart_InspectPcfJson(const char *path_or_vfs);

#endif
