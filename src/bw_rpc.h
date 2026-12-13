/* Bulwark Editor - Local TCP JSON-RPC 2.0 client/server helpers.
 * Used by bulwark-editor --rpc and live hot-reload push between the editor
 * and running Bulwark engine instances. ISC licence. */
#ifndef BW_RPC_H
#define BW_RPC_H

#include "../thirdparty/bulwark-engine/src/common/common.h"

#define BW_EDITOR_DEFAULT_RPC_PORT 19840

typedef struct bw_rpc_server_s bw_rpc_server_t;
typedef void (*bw_rpc_handler_fn)(const char *method, const char *params_json, strbuf_t *result_json, void *ctx);

bw_rpc_server_t *BWRpc_StartServer(int port);
void BWRpc_Poll(bw_rpc_server_t *srv, bw_rpc_handler_fn fn, void *ctx);
void BWRpc_StopServer(bw_rpc_server_t *srv);

bool BWRpc_CallClient(const char *host, int port, const char *method, const char *params_json, strbuf_t *out);

bool BWRpc_SendEngineRcon(const char *host, int port, const char *password, const char *command,
                          int timeout_ms, strbuf_t *reply_out);

#endif
