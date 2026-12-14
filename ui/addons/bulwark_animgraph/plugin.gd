@tool
extends EditorPlugin

const AnimGraphWorkspaceScript := preload("res://addons/bulwark/animgraph_dock.gd")


func _has_main_screen() -> bool:
	return true


func _get_plugin_name() -> String:
	return "AnimGraph"


func _get_plugin_icon() -> Texture2D:
	var th: Theme = EditorInterface.get_editor_theme()
	if th != null and th.has_icon(&"Skeleton3D", &"EditorIcons"):
		return th.get_icon(&"Skeleton3D", &"EditorIcons")
	return null


func _enter_tree() -> void:
	var panel: Control = null
	if Engine.has_meta(&"bulwark_animgraph_dock"):
		var mv: Variant = Engine.get_meta(&"bulwark_animgraph_dock")
		if is_instance_valid(mv) and mv is Control:
			panel = mv as Control
	if panel == null:
		panel = AnimGraphWorkspaceScript.new()
		Engine.set_meta(&"bulwark_animgraph_dock", panel)
	var ms: VBoxContainer = EditorInterface.get_editor_main_screen()
	if ms != null and panel.get_parent() != ms:
		if panel.get_parent() != null:
			panel.get_parent().remove_child(panel)
		ms.add_child(panel)
	panel.visible = false


func _exit_tree() -> void:
	if Engine.has_meta(&"bulwark_animgraph_dock"):
		var mv: Variant = Engine.get_meta(&"bulwark_animgraph_dock")
		if is_instance_valid(mv) and mv is Control:
			var panel: Control = mv as Control
			if panel.get_parent() != null:
				panel.get_parent().remove_child(panel)
			panel.queue_free()
		Engine.remove_meta(&"bulwark_animgraph_dock")


func _make_visible(visible: bool) -> void:
	if Engine.has_meta(&"bulwark_animgraph_dock"):
		var mv: Variant = Engine.get_meta(&"bulwark_animgraph_dock")
		if is_instance_valid(mv) and mv is Control:
			(mv as Control).visible = visible
