@tool
class_name BulwarkScene3D
extends Node3D
## The root of a Bulwark .scene or .prefab. Its children are the GameObjects.
## Godot meshes and CSG under it are previews or Stiletto world geometry and
## are not written to the scene file.

const WorldPreview := preload("../world_preview.gd")

@export_enum("Scene", "Prefab") var kind: int = 0

## File name without extension: maps/<name>.scene or prefabs/<name>.prefab.
## Empty uses the Godot scene's file name.
@export var scene_name: String = ""

@export var title: String = ""

@export_group("World")
## The BSP or FTEW world, as a MapInstance MapName: "ai" for maps/ai.bsp,
## "lab.ftew" for maps/lab.ftew. Empty for a prefab.
@export var world: String = "":
	set(value):
		world = value
		refresh_preview()

## Spawn the world's own entities too. Off for scenes that hold the map's
## entities themselves, as `bwscene frombsp` writes them.
@export var spawn_map_entities: bool = true

@export var world_collision: bool = true

## Show the world in the editor. The preview is never saved or exported.
@export var preview_world: bool = true:
	set(value):
		preview_world = value
		refresh_preview()

@export_group("Prefab root entity")
## For a prefab whose root object is an entity. Leave empty otherwise.
@export var classname: String = ""
@export var properties: Dictionary[String, String] = {}

var _preview: Node3D


func _init() -> void:
	set_meta(&"fte_ignore", true)


func _ready() -> void:
	refresh_preview()


func refresh_preview() -> void:
	if not is_inside_tree() or not Engine.is_editor_hint():
		return
	for c in get_children(true):
		if c.name == "WorldPreview" or c.has_meta(&"bulwark_world_preview"):
			remove_child(c)
			c.queue_free()
	_preview = null
	if not preview_world or world.is_empty():
		return
	var overlay_on: bool = bool(get_meta(&"bulwark_bmap_overlay", true)) if has_meta(&"bulwark_bmap_overlay") else true
	if overlay_on:
		if has_meta(&"bulwark_bmap_data"):
			var bd: Variant = get_meta(&"bulwark_bmap_data")
			if bd is Dictionary and (bd as Dictionary).get("meshes", []) is Array:
				if ((bd as Dictionary).get("meshes", []) as Array).size() > 0:
					return
		if bool(get_meta(&"bulwark_bmap_edited", false)):
			return
		var bp: String = str(get_meta(&"bulwark_bmap_path", "")) if has_meta(&"bulwark_bmap_path") else ""
		if not bp.is_empty() and FileAccess.file_exists(bp):
			return
	_preview = WorldPreview.build(world)
	if _preview != null:
		_preview.set_meta(&"bulwark_world_preview", true)
		add_child(_preview, false, Node.INTERNAL_MODE_FRONT)
