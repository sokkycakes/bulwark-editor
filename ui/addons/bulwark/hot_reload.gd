@tool
class_name BulwarkHotReload
extends RefCounted
## Live hot-reload bridge between Bulwark Editor and a running Bulwark Engine
## instance via UDP out-of-band RCON + .rtlights / map hot-reload commands.

const BMapIO := preload("bmap_io.gd")
const NativeBridge := preload("bw_native_api.gd")
const Paths := preload("paths.gd")

var host: String = "127.0.0.1"
var port: int = 27500
var password: String = "bweditor"
var auto_reload: bool = true
var connected: bool = false
var last_reply: String = ""


func configure(cfg: Dictionary) -> Dictionary:
	if cfg.has("host"):
		host = str(cfg["host"])
	if cfg.has("port"):
		port = int(cfg["port"])
	if cfg.has("password"):
		password = str(cfg["password"])
	if cfg.has("auto_reload"):
		auto_reload = bool(cfg["auto_reload"])
	var p := ping()
	connected = bool(p.get("ok", false))
	return status()


func status() -> Dictionary:
	return {
		"ok": true,
		"host": host,
		"port": port,
		"auto_reload": auto_reload,
		"connected": connected,
		"last_reply": last_reply,
	}


func send_rcon(cmd: String) -> Dictionary:
	var target := "%s:%d" % [host, port]
	var res := NativeBridge.call_json("engine_rcon", target, password, cmd)
	if bool(res.get("ok", false)):
		connected = true
		last_reply = str(res.get("reply", ""))
	else:
		connected = false
	return res


func ping() -> Dictionary:
	return send_rcon("status")


func ensure_progs_dat() -> Dictionary:
	var game_path := Paths.game_dir()
	var progs := game_path.path_join("progs.dat")
	if FileAccess.file_exists(progs):
		return {"ok": true, "path": progs, "created": false}
	var base := Paths.base_dir()
	if not base.is_empty():
		var base_progs := base.path_join("base/progs.dat")
		if FileAccess.file_exists(base_progs):
			return {"ok": true, "path": base_progs, "created": false}
	var res := NativeBridge.call_json("write_stub_progs", progs)
	res["created"] = bool(res.get("ok", false))
	return res


func reload_lights(bmap_data: Dictionary, bmap_path: String) -> Dictionary:
	if bmap_path.is_empty():
		return {"ok": false, "error": "No bmap path"}
	var rt_path := bmap_path.get_basename() + ".rtlights"
	var exp := BMapIO.run_op(bmap_data, {"op": "export_rtlights", "path": rt_path})
	if not bool(exp.get("ok", false)):
		return exp
	var rcon := send_rcon("r_editlights_reload rtlights")
	return {
		"ok": bool(rcon.get("ok", false)),
		"rtlights": rt_path,
		"lights": int(exp.get("lights", 0)),
		"rcon": rcon,
	}


func reload_map(map_name: String) -> Dictionary:
	var clean := map_name.get_file().get_basename()
	if clean.is_empty():
		return {"ok": false, "error": "Empty map name"}
	return send_rcon("map " + clean)


func teleport_player(qpos: Vector3, yaw: float = 0.0) -> Dictionary:
	var cmd := "link_teleport %.1f %.1f %.1f %.1f" % [qpos.x, qpos.y, qpos.z, yaw]
	return send_rcon(cmd)


func reload_particles(effect_name: String = "") -> Dictionary:
	var res := send_rcon("r_partreload")
	if not effect_name.is_empty():
		var spawn := send_rcon("r_effect " + effect_name)
		res["effect_reply"] = str(spawn.get("reply", ""))
	return res


func reload_animgraph(model_path: String = "") -> Dictionary:
	var info := send_rcon("skel_info")
	info["model"] = model_path
	return info
