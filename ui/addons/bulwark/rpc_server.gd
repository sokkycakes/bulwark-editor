@tool
class_name BulwarkRPCServer
extends RefCounted
## Embedded local TCP JSON-RPC 2.0 server for autonomous coding-agent and
## headless E2E automation of the running Bulwark Editor.

var _server: TCPServer = null
var _port: int = 0
var _clients: Array = [] # Array of { "peer": StreamPeerTCP, "buf": String }
var _handler: Callable


func start(port: int, handler: Callable) -> bool:
	stop()
	_handler = handler
	if port <= 0:
		return false
	_server = TCPServer.new()
	var err := _server.listen(port, "127.0.0.1")
	if err != OK:
		_server = null
		return false
	_port = port
	return true


func port() -> int:
	return _port


func is_listening() -> bool:
	return _server != null and _server.is_listening()


func stop() -> void:
	for c in _clients:
		var p: StreamPeerTCP = c["peer"]
		p.disconnect_from_host()
	_clients.clear()
	if _server != null:
		_server.stop()
		_server = null
	_port = 0


func poll() -> void:
	if _server == null:
		return
	while _server.is_connection_available():
		var peer := _server.take_connection()
		if peer != null:
			peer.set_no_delay(true)
			_clients.append({"peer": peer, "buf": ""})

	var alive: Array = []
	for c in _clients:
		var peer: StreamPeerTCP = c["peer"]
		peer.poll()
		var st := peer.get_status()
		if st == StreamPeerTCP.STATUS_ERROR or st == StreamPeerTCP.STATUS_NONE:
			continue
		var avail := peer.get_available_bytes()
		if avail > 0:
			var bytes := peer.get_data(avail)
			if bytes[0] == OK:
				c["buf"] += (bytes[1] as PackedByteArray).get_string_from_utf8()
				_process_buffer(c)
		if peer.get_status() == StreamPeerTCP.STATUS_CONNECTED:
			alive.append(c)
	_clients = alive


func _process_buffer(client: Dictionary) -> void:
	var peer: StreamPeerTCP = client["peer"]
	var buf: String = client["buf"]
	while true:
		var nl := buf.find("\n")
		if nl < 0:
			break
		var line := buf.substr(0, nl).strip_edges()
		buf = buf.substr(nl + 1)
		if line.is_empty():
			continue
		var reply := _dispatch_line(line)
		if not reply.is_empty():
			peer.put_data((reply + "\n").to_utf8_buffer())
	client["buf"] = buf


func _dispatch_line(line: String) -> String:
	var req: Variant = JSON.parse_string(line)
	if not (req is Dictionary):
		return JSON.stringify({"jsonrpc": "2.0", "id": null, "error": {"code": -32700, "message": "Parse error"}})
	var rid: Variant = req.get("id", null)
	var method := str(req.get("method", ""))
	var params: Dictionary = req.get("params", {}) if req.get("params") is Dictionary else {}
	if method.is_empty():
		return JSON.stringify({"jsonrpc": "2.0", "id": rid, "error": {"code": -32600, "message": "Invalid Request"}})
	var res: Variant = {"ok": false, "error": "No handler"}
	if _handler.is_valid():
		res = _handler.call(method, params)
	return JSON.stringify({"jsonrpc": "2.0", "id": rid, "result": res})
