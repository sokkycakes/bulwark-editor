@tool
class_name BulwarkPrefab3D
extends Node3D
## An instance of a .prefab. Resolves the prefab via BulwarkNative (including
## Bulwark instance overrides/patches) or falls back to SceneIO.

const Convert := preload("../convert.gd")
const NativeBridge := preload("../bw_native_api.gd")
const Paths := preload("../paths.gd")

## Game-relative path, e.g. prefabs/crate.prefab.
@export var prefab: String = "":
	set(value):
		prefab = value
		refresh_preview()

var _preview: Node3D


func _init() -> void:
	set_meta(&"fte_ignore", true)


func _ready() -> void:
	refresh_preview()


func refresh_preview() -> void:
	if not is_inside_tree() or not Engine.is_editor_hint():
		return
	if is_instance_valid(_preview):
		_preview.queue_free()
		_preview = null
	if prefab.is_empty():
		return
	_preview = build_preview(prefab)
	if _preview != null:
		add_child(_preview, false, Node.INTERNAL_MODE_FRONT)


static func build_preview(path: String) -> Node3D:
	var file := Paths.game_file(path)
	if not FileAccess.file_exists(file):
		return null
	var io = load("res://addons/bulwark/scene_io.gd").new()
	var tree: Node3D = null
	if NativeBridge.is_native_available():
		var resolved := NativeBridge.resolve_scene(file, path)
		if resolved.get("ok", false) and resolved.has("entities"):
			tree = io.import_file(file)
	if tree == null:
		tree = io.import_file(file)
	if tree == null:
		return null
	var holder := Node3D.new()
	holder.name = "PrefabPreview"
	holder.set_meta(&"bulwark_ignore", true)
	holder.transform = Convert.from_quake(Convert.FACING)
	if not tree.classname.is_empty():
		var marker: Node3D = load("res://addons/bulwark/nodes/entity.gd").new()
		marker.classname = tree.classname
		marker.properties = tree.properties
		marker.name = tree.name
		marker.transform = Convert.from_quake(Convert.FACING.affine_inverse())
		marker.set_meta(&"bulwark_ignore", true)
		holder.add_child(marker)
	for child in tree.get_children():
		tree.remove_child(child)
		_clear_owner(child)
		holder.add_child(child)
	tree.free()
	return holder


static func _clear_owner(n: Node) -> void:
	n.owner = null
	n.set_meta(&"bulwark_ignore", true)
	for c in n.get_children():
		_clear_owner(c)
