/* Bulwark Editor - Local TCP JSON-RPC 2.0 client/server helpers.
 * ISC licence. */
#include "bw_rpc.h"
#include "../thirdparty/bulwark-engine/src/common/json.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET bw_sock_t;
#define BW_BAD_SOCK INVALID_SOCKET
#define bw_close_sock closesocket
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
typedef int bw_sock_t;
#define BW_BAD_SOCK (-1)
#define bw_close_sock close
#endif

struct bw_rpc_server_s {
	bw_sock_t listen_fd;
	int port;
};

static void set_nonblock(bw_sock_t fd)
{
#ifdef _WIN32
	u_long mode = 1;
	ioctlsocket(fd, FIONBIO, &mode);
#else
	int fl = fcntl(fd, F_GETFL, 0);
	if (fl >= 0)
		fcntl(fd, F_SETFL, fl | O_NONBLOCK);
#endif
}

static void init_sockets(void)
{
#ifdef _WIN32
	static bool done;
	if (!done) {
		WSADATA w;
		WSAStartup(MAKEWORD(2, 2), &w);
		done = true;
	}
#endif
}

bw_rpc_server_t *BWRpc_StartServer(int port)
{
	init_sockets();
	bw_sock_t fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd == BW_BAD_SOCK)
		return NULL;
	int yes = 1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&yes, sizeof(yes));
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = htons((uint16_t)port);
	if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 8) != 0) {
		bw_close_sock(fd);
		return NULL;
	}
	set_nonblock(fd);
	bw_rpc_server_t *srv = Mem_Alloc(sizeof(*srv));
	srv->listen_fd = fd;
	srv->port = port;
	return srv;
}

void BWRpc_Poll(bw_rpc_server_t *srv, bw_rpc_handler_fn fn, void *ctx)
{
	if (!srv || srv->listen_fd == BW_BAD_SOCK || !fn)
		return;
	for (;;) {
		struct sockaddr_in cli;
		socklen_t clilen = sizeof(cli);
		bw_sock_t c = accept(srv->listen_fd, (struct sockaddr *)&cli, &clilen);
		if (c == BW_BAD_SOCK)
			break;
		strbuf_t req = {0};
		char buf[4096];
		for (;;) {
			int n = (int)recv(c, buf, sizeof(buf), 0);
			if (n <= 0)
				break;
			SB_Append(&req, buf, (size_t)n);
			if (memchr(buf, '\n', (size_t)n))
				break;
		}
		if (req.data && req.len > 0) {
			char err[128] = {0};
			json_t *jr = JSON_Parse(req.data, err, sizeof(err));
			strbuf_t resp = {0};
			if (JSON_IsObject(jr)) {
				const char *method = JSON_GetString(jr, "method", "");
				const json_t *params = JSON_Get(jr, "params");
				const json_t *id = JSON_Get(jr, "id");
				strbuf_t psb = {0};
				if (params)
					JSON_Write(&psb, params, -1);
				strbuf_t res_sb = {0};
				fn(method, psb.data ? psb.data : "{}", &res_sb, ctx);
				SB_AppendStr(&resp, "{\"jsonrpc\":\"2.0\",\"id\":");
				if (id) {
					strbuf_t idsb = {0};
					JSON_Write(&idsb, id, -1);
					SB_AppendStr(&resp, idsb.data ? idsb.data : "1");
					SB_Free(&idsb);
				} else {
					SB_AppendStr(&resp, "1");
				}
				SB_AppendStr(&resp, ",\"result\":");
				SB_AppendStr(&resp, (res_sb.data && res_sb.len) ? res_sb.data : "null");
				SB_AppendStr(&resp, "}\n");
				SB_Free(&psb);
				SB_Free(&res_sb);
			} else {
				SB_AppendStr(&resp, "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32700,\"message\":\"Parse error\"}}\n");
			}
			JSON_Free(jr);
			if (resp.data && resp.len)
				send(c, resp.data, (int)resp.len, 0);
			SB_Free(&resp);
		}
		SB_Free(&req);
		bw_close_sock(c);
	}
}

void BWRpc_StopServer(bw_rpc_server_t *srv)
{
	if (!srv)
		return;
	if (srv->listen_fd != BW_BAD_SOCK)
		bw_close_sock(srv->listen_fd);
	Mem_Free(srv);
}

bool BWRpc_CallClient(const char *host, int port, const char *method, const char *params_json, strbuf_t *out)
{
	init_sockets();
	bw_sock_t fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd == BW_BAD_SOCK)
		return false;

	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((uint16_t)port);
	const char *h = (host && *host) ? host : "127.0.0.1";
	if (inet_pton(AF_INET, h, &addr.sin_addr) != 1) {
		bw_close_sock(fd);
		return false;
	}
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		bw_close_sock(fd);
		return false;
	}

	strbuf_t req = {0};
	const char *p = (params_json && *params_json) ? params_json : "{}";
	SB_Printf(&req, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"%s\",\"params\":%s}\n",
	          method ? method : "editor.status", p);
	size_t sent = 0;
	while (sent < req.len) {
		int n = (int)send(fd, req.data + sent, (int)(req.len - sent), 0);
		if (n <= 0) {
			SB_Free(&req);
			bw_close_sock(fd);
			return false;
		}
		sent += (size_t)n;
	}
	SB_Free(&req);

	char buf[4096];
	for (;;) {
		int n = (int)recv(fd, buf, sizeof(buf), 0);
		if (n <= 0)
			break;
		SB_Append(out, buf, (size_t)n);
		if (memchr(buf, '\n', (size_t)n))
			break;
	}
	bw_close_sock(fd);
	return out->len > 0;
}

bool BWRpc_SendEngineRcon(const char *host, int port, const char *password, const char *command,
                          int timeout_ms, strbuf_t *reply_out)
{
	if (!command || !*command)
		return false;
	init_sockets();
	bw_sock_t fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd == BW_BAD_SOCK)
		return false;

	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons((uint16_t)(port > 0 ? port : 27500));
	const char *h = (host && *host) ? host : "127.0.0.1";
	if (inet_pton(AF_INET, h, &addr.sin_addr) != 1) {
		bw_close_sock(fd);
		return false;
	}

	strbuf_t pkt = {0};
	const uint8_t hdr[4] = {0xff, 0xff, 0xff, 0xff};
	SB_Append(&pkt, (const char *)hdr, 4);
	SB_Printf(&pkt, "rcon %s %s", (password && *password) ? password : "", command);

	int sent = (int)sendto(fd, pkt.data, (int)pkt.len, 0, (struct sockaddr *)&addr, sizeof(addr));
	SB_Free(&pkt);
	if (sent <= 0) {
		bw_close_sock(fd);
		return false;
	}

	bool got_reply = false;
	int wait_ms = timeout_ms > 0 ? timeout_ms : 350;
	for (;;) {
		fd_set rfds;
		FD_ZERO(&rfds);
		FD_SET(fd, &rfds);
		struct timeval tv;
		tv.tv_sec = wait_ms / 1000;
		tv.tv_usec = (wait_ms % 1000) * 1000;
		int r = select((int)fd + 1, &rfds, NULL, NULL, &tv);
		if (r <= 0)
			break;
		char buf[4096];
		struct sockaddr_in from;
		socklen_t flen = sizeof(from);
		int n = (int)recvfrom(fd, buf, sizeof(buf) - 1, 0, (struct sockaddr *)&from, &flen);
		if (n <= 0)
			break;
		buf[n] = '\0';
		const char *text = buf;
		int tlen = n;
		if (tlen >= 4 && (uint8_t)buf[0] == 0xff && (uint8_t)buf[1] == 0xff &&
		    (uint8_t)buf[2] == 0xff && (uint8_t)buf[3] == 0xff) {
			text += 4;
			tlen -= 4;
		}
		if (tlen >= 6 && memcmp(text, "print\n", 6) == 0) {
			text += 6;
			tlen -= 6;
		} else if (tlen >= 1 && text[0] == 'n') {
			text += 1;
			tlen -= 1;
		}
		if (reply_out && tlen > 0)
			SB_Append(reply_out, text, (size_t)tlen);
		got_reply = true;
		wait_ms = 25; /* drain multi-packet responses */
	}

	bw_close_sock(fd);
	return got_reply;
}
