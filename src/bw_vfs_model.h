/* Bulwark Editor - Native VFS, game manifest discovery, IQM/Studio MDL model
 * decoding, prefab resolution, and unified BulwarkNative call dispatcher.
 * ISC licence. */
#ifndef BW_VFS_MODEL_H
#define BW_VFS_MODEL_H

#include "../thirdparty/bulwark-engine/src/common/common.h"

bool BWM_InitVFS(const char *basedir, const char *gamedir);
void BWM_ListGames(const char *basedir, strbuf_t *json_out);
bool BWM_ReadModelJson(const char *path_or_vfs, strbuf_t *json_out);
bool BWM_ResolveSceneJson(const char *text_or_path, const char *name, strbuf_t *json_out);
bool BWM_SceneToEntities(const char *text, const char *name, strbuf_t *ents_out);
bool BWM_WriteStubProgs(const char *ospath);

/* Unified entry point shared by GDExtension (libbweditor.so), SCons module
 * (modules/bulwark), and CLI helper. Caller frees returned buffer with Mem_Free. */
char *BWM_DispatchNativeCall(const char *cmd, const char *arg1, const char *arg2, const char *arg3);

#endif
