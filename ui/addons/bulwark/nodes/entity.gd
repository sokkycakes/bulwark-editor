@tool
class_name BulwarkEntity3D
extends Node3D
## A Nuclide entity in a Bulwark scene: a GameObject with a Bulwark.Entity
## component. The node's -Z axis is the way the entity faces. Spawn keys go in
## `properties`; origin and angles come from the node's transform.

const ModelPreview := preload("../model_preview.gd")

signal definition_changed

@export var classname: String = "info_notnull":
	set(value):
		if value == classname:
			return
		classname = value
		update_gizmos()
		definition_changed.emit()

## Spawn keys and their values. Use "@<guid>" to point at another object by
## its GUID.
@export var properties: Dictionary[String, String] = {}:
	set(value):
		var old_model := str(properties.get("model", ""))
		properties = value
		update_gizmos()
		var new_model := str(properties.get("model", ""))
		if new_model != old_model or (not new_model.is_empty() and not is_instance_valid(_model_preview)):
			refresh_model_preview()

## Unchecked: the entity and everything under it are left out of the game.
@export var enabled: bool = true

## Kept in the scene file for the editor, never spawned.
@export var editor_only: bool = false

var _model_preview: Node3D
var _last_model_path := ""


func _init() -> void:
	set_meta(&"fte_ignore", true)


func _ready() -> void:
	refresh_model_preview()


func refresh_model_preview() -> void:
	if not is_inside_tree() or not Engine.is_editor_hint():
		return
	var m := get_key("model")
	if m == _last_model_path and is_instance_valid(_model_preview):
		return
	if is_instance_valid(_model_preview):
		_model_preview.queue_free()
		_model_preview = null
	_last_model_path = m
	if m.is_empty():
		return
	_model_preview = ModelPreview.build_preview(m)
	if _model_preview != null:
		add_child(_model_preview, false, Node.INTERNAL_MODE_FRONT)


func get_key(key: String, fallback: String = "") -> String:
	return properties.get(key, fallback)


func set_key(key: String, value: String) -> void:
	var p := properties.duplicate()
	if value.is_empty():
		p.erase(key)
	else:
		p[key] = value
	properties = p


func targetname() -> String:
	return get_key("targetname")
