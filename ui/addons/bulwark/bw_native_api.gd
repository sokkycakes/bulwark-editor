@tool
class_name BulwarkNativeBridge
extends RefCounted
## Unified wrapper around BulwarkNative (C GDExtension or monolithic C++ module),
## with CLI fallback to bwbake / bulwark-editor when needed.

static var _native: Object = null
static var _checked := false
static var _session: Dictionary = {}


static func set_session(sess: Dictionary) -> void:
	_session = sess.duplicate(true)


static func native_object() -> Object:
	if not _checked:
		_checked = true
		if ClassDB.class_exists(&"BulwarkNative"):
			_native = ClassDB.instantiate(&"BulwarkNative")
	return _native


static func is_native_available() -> bool:
	return native_object() != null


static func call_json(cmd: String, arg1: String = "", arg2: String = "", arg3: String = "") -> Dictionary:
	var n := native_object()
	if n != null:
		var raw := str(n.call(&"call_native", cmd, arg1, arg2, arg3))
		if raw.is_empty():
			return {"ok": false, "error": "empty native reply"}
		var parsed: Variant = JSON.parse_string(raw)
		if parsed is Dictionary:
			return parsed
		return {"ok": false, "error": "invalid json from native"}
	return {"ok": false, "error": "BulwarkNative extension not loaded"}


static func call_text(cmd: String, arg1: String = "", arg2: String = "", arg3: String = "") -> String:
	var n := native_object()
	if n != null:
		return str(n.call(&"call_native", cmd, arg1, arg2, arg3))
	return ""


static func init_vfs(basedir: String, gamedir: String) -> Dictionary:
	return call_json("init_vfs", basedir, gamedir)


static func list_games(basedir: String) -> Dictionary:
	var res := call_json("list_games", basedir)
	if res.get("ok", false) or res.has("games"):
		return res
	var ed := str(_session.get("editor_bin", ""))
	if not ed.is_empty() and FileAccess.file_exists(ed):
		var out: Array = []
		var rc := OS.execute(ed, ["--list-games", "-basedir", basedir], out, true)
		if rc == 0 and out.size() > 0:
			var p: Variant = JSON.parse_string(str(out[0]))
			if p is Dictionary:
				return p
	return {"games": []}


static func vfs_exists(rel: String) -> bool:
	var r := call_json("vfs_exists", rel)
	return bool(r.get("exists", false))


static func vfs_read_text(rel: String) -> String:
	return call_text("vfs_read_text", rel)


static func resolve_scene(text_or_path: String, scene_name: String = "") -> Dictionary:
	return call_json("resolve_scene", text_or_path, scene_name)


static func scene_to_entities(text: String, scene_name: String = "") -> String:
	return call_text("scene_to_entities", text, scene_name)


static func load_model(rel: String) -> Dictionary:
	return call_json("load_model", rel)


static func bmap_op(bmap_json: String, op: Dictionary) -> Dictionary:
	return call_json("bmap_op", bmap_json, JSON.stringify(op))


static func bake_world(bmap_json: String, scene_json: String, opts: Dictionary) -> Dictionary:
	var res := call_json("bake_world", bmap_json, scene_json, JSON.stringify(opts))
	if res.has("ok"):
		return res
	var bwbake := str(_session.get("bwbake_bin", ""))
	if not bwbake.is_empty() and FileAccess.file_exists(bwbake):
		var in_path := str(opts.get("_input_path", ""))
		var out_ftew := str(opts.get("out_ftew", ""))
		if not in_path.is_empty():
			var args := PackedStringArray([in_path])
			if not out_ftew.is_empty():
				args.append_array(["-o", out_ftew])
			var out: Array = []
			var rc := OS.execute(bwbake, args, out, true)
			return {"ok": rc == 0, "stdout": "\n".join(out)}
	return res


static func animgraph_op(model_path: String, ag_text: String, op: Dictionary) -> Dictionary:
	return call_json("animgraph_op", model_path, ag_text, JSON.stringify(op))


static func animgraph_eval(model_path: String, ag_text: String, eval_req: Dictionary) -> Dictionary:
	return call_json("animgraph_eval", model_path, ag_text, JSON.stringify(eval_req))


static func particle_op(file_prefix: String, cfg_text: String, op: Dictionary) -> Dictionary:
	return call_json("particle_op", file_prefix, cfg_text, JSON.stringify(op))


static func particle_sim(file_prefix: String, cfg_text: String, sim_req: Dictionary) -> Dictionary:
	return call_json("particle_sim", file_prefix, cfg_text, JSON.stringify(sim_req))


static func pcf_inspect(path_or_vfs: String) -> Dictionary:
	return call_json("pcf_inspect", path_or_vfs)
