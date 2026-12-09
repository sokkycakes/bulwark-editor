@tool
extends RefCounted
## Where Bulwark content lives on disk, synced between session.json,
## BulwarkNative VFS, and Godot project settings.

const GAME_DIR := "bulwark/game_directory"
const ENGINE := "bulwark/engine_executable"
const BASE_DIR := "bulwark/base_directory"
const GAMES := "bulwark/games"
const DEFS := "bulwark/entity_definitions"
const LAUNCH_ARGS := "bulwark/launch_arguments"
const UNITS := "bulwark/units_per_meter"

const NativeBridge := preload("bw_native_api.gd")

static var _session: Dictionary = {}
static var _active_base_dir: String = ""
static var _active_game_dir: String = ""
static var _active_game_name: String = ""


static func register_settings() -> void:
	_setting(GAME_DIR, "res://", TYPE_STRING, PROPERTY_HINT_GLOBAL_DIR, "")
	_setting(ENGINE, "", TYPE_STRING, PROPERTY_HINT_GLOBAL_FILE, "")
	_setting(BASE_DIR, "", TYPE_STRING, PROPERTY_HINT_GLOBAL_DIR, "")
	_setting(GAMES, PackedStringArray(["base"]), TYPE_PACKED_STRING_ARRAY, PROPERTY_HINT_NONE, "")
	_setting(DEFS, PackedStringArray(), TYPE_PACKED_STRING_ARRAY, PROPERTY_HINT_NONE, "")
	_setting(LAUNCH_ARGS, "-window +set developer 1", TYPE_STRING, PROPERTY_HINT_NONE, "")
	_setting(UNITS, 32.0, TYPE_FLOAT, PROPERTY_HINT_RANGE, "1,1024,0.5")


static func _setting(name: String, value: Variant, type: int, hint: int, hint_string: String) -> void:
	if not ProjectSettings.has_setting(name):
		ProjectSettings.set_setting(name, value)
	ProjectSettings.set_initial_value(name, value)
	ProjectSettings.add_property_info({"name": name, "type": type, "hint": hint, "hint_string": hint_string})


static func get_setting(name: String, fallback: Variant = "") -> Variant:
	return ProjectSettings.get_setting(name, fallback)


static func load_session() -> Dictionary:
	if not FileAccess.file_exists("res://session.json"):
		return {}
	var txt := FileAccess.get_file_as_string("res://session.json")
	var parsed: Variant = JSON.parse_string(txt)
	if not (parsed is Dictionary):
		return {}
	_session = parsed
	NativeBridge.set_session(_session)
	var b := str(_session.get("basedir", ""))
	var g := str(_session.get("gamedir", ""))
	if not b.is_empty():
		set_active_game(b, g)
	var eng := str(_session.get("engine_bin", ""))
	if not eng.is_empty():
		ProjectSettings.set_setting(ENGINE, eng)
	return _session


static func session() -> Dictionary:
	return _session


static func set_active_game(basedir: String, gamedir: String) -> void:
	_active_base_dir = basedir.trim_suffix("/")
	_active_game_name = gamedir.trim_suffix("/")
	if _active_game_name.is_empty():
		_active_game_dir = _active_base_dir
	else:
		_active_game_dir = _active_base_dir.path_join(_active_game_name)
	ProjectSettings.set_setting(BASE_DIR, _active_base_dir)
	ProjectSettings.set_setting(GAME_DIR, _active_game_dir)
	NativeBridge.init_vfs(_active_base_dir, _active_game_name)


static func absolute(path: String) -> String:
	if path.begins_with("res://") or path.begins_with("user://"):
		return ProjectSettings.globalize_path(path)
	if path.is_relative_path():
		if not _active_game_dir.is_empty():
			return _active_game_dir.path_join(path).simplify_path()
		return ProjectSettings.globalize_path("res://").path_join(path).simplify_path()
	return path


static func base_dir() -> String:
	if not _active_base_dir.is_empty():
		return _active_base_dir
	return absolute(str(get_setting(BASE_DIR, ""))).trim_suffix("/")


static func game_name() -> String:
	return _active_game_name


## The folder that holds maps/ and prefabs/: Bulwark's active game/mod directory.
static func game_dir() -> String:
	if not _active_game_dir.is_empty():
		return _active_game_dir
	return absolute(str(get_setting(GAME_DIR, "res://"))).trim_suffix("/")


## A game-relative path such as "prefabs/crate.prefab" as an OS path.
static func game_file(rel: String) -> String:
	if rel.is_absolute_path() or rel.begins_with("res://"):
		return absolute(rel)
	var g := game_dir().path_join(rel)
	if FileAccess.file_exists(g):
		return g
	var b := base_dir()
	if not b.is_empty():
		var bf := b.path_join(rel)
		if FileAccess.file_exists(bf):
			return bf
		var bbase := b.path_join("base").path_join(rel)
		if FileAccess.file_exists(bbase):
			return bbase
	return g


static func game_relative(path: String) -> String:
	var abs_path := absolute(path)
	var dir := game_dir() + "/"
	if abs_path.begins_with(dir):
		return abs_path.substr(dir.length())
	var b := base_dir()
	if not b.is_empty() and abs_path.begins_with(b + "/"):
		return abs_path.substr(b.length() + 1)
	return ""


static func map_file(map_name: String) -> String:
	var rel := map_name
	if not rel.contains("/"):
		rel = "maps/" + rel
	if rel.get_extension().is_empty():
		rel += ".ftew"
	var ftew_cand := game_file(rel)
	if FileAccess.file_exists(ftew_cand):
		return ftew_cand
	if map_name.get_extension().is_empty():
		var bsp_cand := game_file("maps/" + map_name + ".bsp")
		if FileAccess.file_exists(bsp_cand):
			return bsp_cand
	return ftew_cand


static func _scan_defs_in_dir(dir: String, out: PackedStringArray, seen: Dictionary) -> void:
	if dir.is_empty() or not DirAccess.dir_exists_absolute(dir):
		return
	for candidate: String in [
		dir.path_join("../Tools/base_entities.def"),
		dir.path_join("Tools/base_entities.def"),
		dir.path_join("decls/def"),
		dir.path_join("entities.def"),
		dir.path_join("maps/demo.def"),
	]:
		var s: String = candidate.simplify_path()
		if not seen.has(s) and (FileAccess.file_exists(s) or DirAccess.dir_exists_absolute(s)):
			seen[s] = true
			out.append(s)
	for f in DirAccess.get_files_at(dir):
		var ext := f.get_extension().to_lower()
		if ext == "fgd" or ext == "def":
			var p := dir.path_join(f).simplify_path()
			if not seen.has(p):
				seen[p] = true
				out.append(p)
	var maps_dir := dir.path_join("maps")
	if DirAccess.dir_exists_absolute(maps_dir):
		for f in DirAccess.get_files_at(maps_dir):
			var ext := f.get_extension().to_lower()
			if ext == "fgd" or ext == "def":
				var p := maps_dir.path_join(f).simplify_path()
				if not seen.has(p):
					seen[p] = true
					out.append(p)


static func definition_paths() -> PackedStringArray:
	var listed: PackedStringArray = get_setting(DEFS, PackedStringArray())
	if not listed.is_empty():
		var out: PackedStringArray = []
		for p in listed:
			out.append(absolute(p))
		return out
	var found: PackedStringArray = []
	var seen := {}
	_scan_defs_in_dir(game_dir(), found, seen)
	var b := base_dir()
	if not b.is_empty():
		_scan_defs_in_dir(b, found, seen)
		_scan_defs_in_dir(b.path_join("base"), found, seen)
	return found
