@tool
extends VBoxContainer
## Stage 2 Model & AnimGraph Main Screen Workspace:
## - IQM (.iqm/.vvm) and GoldSrc Studio (.mdl v10) bone, sequence, hitbox & attachment inspector
## - Native .animgraph parser/editor + 64-step Undo/Redo
## - Live stateful AnimGraph evaluator (parameters, triggers, state machines, blends)
## - Isolated 3D SubViewport (own_world_3d = true) CPU-skinned preview + X-ray overlays

signal status_message(text: String, is_error: bool)

const Convert := preload("convert.gd")
const ModelPreview := preload("model_preview.gd")
const NativeBridge := preload("bw_native_api.gd")
const Paths := preload("paths.gd")

const MAX_UNDO := 64

var model_path: String = ""
var ag_path: String = ""
var ag_text: String = ""
var model_data: Dictionary = {}
var graph_data: Dictionary = {}
var pose_data: Dictionary = {}
var live_params: Dictionary = {}

var eval_mode: String = "graph"
var selected_clip: String = ""
var clip_time: float = 0.0
var playing: bool = false
var show_mesh: bool = true
var show_bones: bool = true
var show_hitboxes: bool = true
var show_attachments: bool = true

var _scene_root: Node3D
var _preview_node: Node3D
var _vp_container: SubViewportContainer
var _sub_viewport: SubViewport
var _preview_cam: Camera3D
var _cam_yaw: float = -0.6
var _cam_pitch: float = 0.35
var _cam_dist: float = 3.2
var _cam_target: Vector3 = Vector3(0.0, 0.8, 0.0)
var _cam_drag_mode: int = 0
var _open_dialog: EditorFileDialog
var _summary_label: Label
var _status_label: Label
var _clip_select: OptionButton
var _play_btn: Button
var _params_box: VBoxContainer
var _triggers_box: HFlowContainer
var _script_edit: TextEdit
var _undo_stack: Array = []
var _redo_stack: Array = []
var _updating_ui: bool = false


func _init() -> void:
	name = "AnimGraph"
	custom_minimum_size = Vector2(320, 320)
	size_flags_horizontal = Control.SIZE_EXPAND_FILL
	size_flags_vertical = Control.SIZE_EXPAND_FILL
	_build_ui()


func _exit_tree() -> void:
	if is_instance_valid(_open_dialog):
		_open_dialog.queue_free()


func _build_ui() -> void:
	var split := HSplitContainer.new()
	split.split_offset = 520
	split.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	split.size_flags_vertical = Control.SIZE_EXPAND_FILL
	add_child(split)

	_vp_container = SubViewportContainer.new()
	_vp_container.stretch = true
	_vp_container.custom_minimum_size = Vector2(420, 320)
	_vp_container.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_vp_container.size_flags_vertical = Control.SIZE_EXPAND_FILL
	_vp_container.mouse_filter = Control.MOUSE_FILTER_STOP
	_vp_container.gui_input.connect(_on_viewport_gui_input)
	split.add_child(_vp_container)

	_sub_viewport = SubViewport.new()
	_sub_viewport.own_world_3d = true
	_sub_viewport.world_3d = World3D.new()
	_sub_viewport.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	_sub_viewport.handle_input_locally = false
	_vp_container.add_child(_sub_viewport)

	var env := Environment.new()
	env.background_mode = Environment.BG_COLOR
	env.background_color = Color(0.08, 0.10, 0.14)
	env.ambient_light_source = Environment.AMBIENT_SOURCE_COLOR
	env.ambient_light_color = Color(0.7, 0.75, 0.82)
	env.ambient_light_energy = 0.75
	var wenv := WorldEnvironment.new()
	wenv.environment = env
	_sub_viewport.add_child(wenv)

	var dl := DirectionalLight3D.new()
	dl.rotation_degrees = Vector3(-45.0, -35.0, 0.0)
	dl.light_energy = 1.25
	_sub_viewport.add_child(dl)

	_sub_viewport.add_child(_build_grid_floor())

	_preview_cam = Camera3D.new()
	_preview_cam.fov = 55.0
	_preview_cam.near = 0.05
	_preview_cam.far = 500.0
	_preview_cam.current = true
	_sub_viewport.add_child(_preview_cam)

	_scene_root = Node3D.new()
	_scene_root.name = "AnimGraphStage3D"
	_sub_viewport.add_child(_scene_root)
	_update_camera_transform()

	var right_pane := VBoxContainer.new()
	right_pane.custom_minimum_size = Vector2(360, 300)
	right_pane.size_flags_vertical = Control.SIZE_EXPAND_FILL
	split.add_child(right_pane)

	_summary_label = Label.new()
	_summary_label.text = "No model / .animgraph open"
	_summary_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	right_pane.add_child(_summary_label)

	_status_label = Label.new()
	_status_label.text = "Pose: bind"
	_status_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	right_pane.add_child(_status_label)

	var top_btns := HFlowContainer.new()
	right_pane.add_child(top_btns)
	_add_btn(top_btns, "Open Model / .animgraph", _open_file_dialog)
	_play_btn = _add_btn(top_btns, "Play", func():
		playing = not playing
		_play_btn.text = "Pause" if playing else "Play"
	)
	_add_btn(top_btns, "Step +0.05s", func(): step_preview(0.05))
	_add_btn(top_btns, "Eval Graph", func():
		eval_mode = "graph"
		step_preview(0.0, true)
	)
	_add_btn(top_btns, "Undo", func(): undo())
	_add_btn(top_btns, "Redo", func(): redo())
	_add_btn(top_btns, "Save .animgraph", func(): save_animgraph())
	_add_btn(top_btns, "Reset Cam", _reset_camera)

	var vis_row := HFlowContainer.new()
	right_pane.add_child(vis_row)
	_add_check(vis_row, "Mesh", true, func(v: bool):
		show_mesh = v
		refresh_3d_preview()
	)
	_add_check(vis_row, "Bones", true, func(v: bool):
		show_bones = v
		refresh_3d_preview()
	)
	_add_check(vis_row, "Hitboxes", true, func(v: bool):
		show_hitboxes = v
		refresh_3d_preview()
	)
	_add_check(vis_row, "Tags", true, func(v: bool):
		show_attachments = v
		refresh_3d_preview()
	)

	var clip_row := HBoxContainer.new()
	right_pane.add_child(clip_row)
	var cl := Label.new()
	cl.text = "Clip:"
	clip_row.add_child(cl)
	_clip_select = OptionButton.new()
	_clip_select.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_clip_select.item_selected.connect(func(idx: int):
		if _updating_ui or idx < 0:
			return
		selected_clip = _clip_select.get_item_text(idx)
		eval_mode = "clip"
		clip_time = 0.0
		step_preview(0.0)
	)
	clip_row.add_child(_clip_select)

	var p_hdr := Label.new()
	p_hdr.text = "Live Parameters & Triggers:"
	right_pane.add_child(p_hdr)

	_params_box = VBoxContainer.new()
	right_pane.add_child(_params_box)

	_triggers_box = HFlowContainer.new()
	right_pane.add_child(_triggers_box)

	var op_row := HFlowContainer.new()
	right_pane.add_child(op_row)
	_add_btn(op_row, "+ Clip", func():
		var anim_name: String = selected_clip if not selected_clip.is_empty() else "idle"
		var cid: String = "clip_%d" % int(graph_data.get("nodes", []).size())
		apply_op({"op": "add_clip", "id": cid, "anim": anim_name, "loop_mode": "loop"})
	)
	_add_btn(op_row, "+ Blend", func():
		var nodes: Array = graph_data.get("nodes", [])
		var a_id: String = str(nodes[0].get("id", "base_clip")) if nodes.size() > 0 else "base_clip"
		var b_id: String = str(nodes[nodes.size() - 1].get("id", "base_clip")) if nodes.size() > 1 else a_id
		apply_op({"op": "add_blend", "id": "blend_main", "a": a_id, "b": b_id, "param": "speed", "min": 0.0, "max": 300.0})
	)
	_add_btn(op_row, "+ StateMachine", func():
		var out_id: String = str(graph_data.get("output", "base_clip"))
		apply_op({"op": "add_statemachine", "id": "sm_main", "states": [{"name": "idle", "node": out_id, "fade": 0.15}], "transitions": []})
	)
	_add_btn(op_row, "Apply Script", func():
		if _script_edit != null:
			apply_op({"op": "set_text", "text": _script_edit.text})
	)

	var sc_hdr := Label.new()
	sc_hdr.text = ".animgraph Script (Single Source of Truth):"
	right_pane.add_child(sc_hdr)

	_script_edit = TextEdit.new()
	_script_edit.custom_minimum_size = Vector2(240, 170)
	_script_edit.size_flags_vertical = Control.SIZE_EXPAND_FILL
	right_pane.add_child(_script_edit)


func _build_grid_floor() -> MeshInstance3D:
	var im := ImmediateMesh.new()
	im.surface_begin(Mesh.PRIMITIVE_LINES)
	for i in range(-6, 7):
		var c := Color(0.32, 0.36, 0.44) if i != 0 else Color(0.45, 0.65, 0.90)
		im.surface_set_color(c)
		im.surface_add_vertex(Vector3(float(i), 0.0, -6.0))
		im.surface_add_vertex(Vector3(float(i), 0.0, 6.0))
		im.surface_add_vertex(Vector3(-6.0, 0.0, float(i)))
		im.surface_add_vertex(Vector3(6.0, 0.0, float(i)))
	im.surface_end()
	var mi := MeshInstance3D.new()
	mi.name = "GridFloor"
	mi.mesh = im
	var mat := StandardMaterial3D.new()
	mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	mat.vertex_color_use_as_albedo = true
	mi.material_override = mat
	return mi


func _reset_camera() -> void:
	_cam_yaw = -0.6
	_cam_pitch = 0.35
	_cam_dist = 3.2
	_cam_target = Vector3(0.0, 0.8, 0.0)
	_update_camera_transform()


func _update_camera_transform() -> void:
	if _preview_cam == null:
		return
	var cp: float = cos(_cam_pitch)
	var sp: float = sin(_cam_pitch)
	var sy: float = sin(_cam_yaw)
	var cy: float = cos(_cam_yaw)
	var offset := Vector3(cp * sy, sp, cp * cy) * _cam_dist
	_preview_cam.position = _cam_target + offset
	_preview_cam.look_at(_cam_target, Vector3.UP)


func _on_viewport_gui_input(event: InputEvent) -> void:
	if event is InputEventMouseButton:
		var mb := event as InputEventMouseButton
		if mb.button_index == MOUSE_BUTTON_WHEEL_UP and mb.pressed:
			_cam_dist = clampf(_cam_dist * 0.9, 0.35, 60.0)
			_update_camera_transform()
		elif mb.button_index == MOUSE_BUTTON_WHEEL_DOWN and mb.pressed:
			_cam_dist = clampf(_cam_dist * 1.1, 0.35, 60.0)
			_update_camera_transform()
		elif mb.button_index == MOUSE_BUTTON_LEFT or mb.button_index == MOUSE_BUTTON_MIDDLE or mb.button_index == MOUSE_BUTTON_RIGHT:
			if mb.pressed:
				var is_pan: bool = (mb.button_index == MOUSE_BUTTON_RIGHT) or (mb.button_index == MOUSE_BUTTON_MIDDLE and mb.shift_pressed)
				_cam_drag_mode = 2 if is_pan else 1
			else:
				_cam_drag_mode = 0
	elif event is InputEventMouseMotion and _cam_drag_mode != 0:
		var mm := event as InputEventMouseMotion
		if _cam_drag_mode == 1:
			_cam_yaw -= mm.relative.x * 0.008
			_cam_pitch = clampf(_cam_pitch + mm.relative.y * 0.008, -1.45, 1.45)
			_update_camera_transform()
		elif _cam_drag_mode == 2 and _preview_cam != null:
			var pan_s: float = _cam_dist * 0.0018
			_cam_target -= _preview_cam.global_basis.x * (mm.relative.x * pan_s)
			_cam_target += _preview_cam.global_basis.y * (mm.relative.y * pan_s)
			_update_camera_transform()


func _open_file_dialog() -> void:
	if is_instance_valid(_open_dialog):
		_open_dialog.queue_free()
	_open_dialog = EditorFileDialog.new()
	_open_dialog.file_mode = EditorFileDialog.FILE_MODE_OPEN_FILE
	_open_dialog.access = EditorFileDialog.ACCESS_FILESYSTEM
	_open_dialog.title = "Open Model (.iqm/.vvm/.mdl) or .animgraph"
	_open_dialog.current_dir = Paths.game_dir()
	_open_dialog.filters = PackedStringArray(["*.iqm,*.vvm,*.mdl,*.animgraph ; Models & AnimGraphs"])
	_open_dialog.file_selected.connect(func(p: String):
		if p.get_extension().to_lower() == "animgraph":
			open_animgraph(p)
		else:
			open_model(p)
	)
	EditorInterface.get_base_control().add_child(_open_dialog)
	_open_dialog.popup_centered_ratio(0.6)


func _add_btn(parent: Control, label: String, cb: Callable) -> Button:
	var b := Button.new()
	b.text = label
	b.pressed.connect(cb)
	parent.add_child(b)
	return b


func _add_check(parent: Control, label: String, pressed: bool, cb: Callable) -> CheckBox:
	var c := CheckBox.new()
	c.text = label
	c.button_pressed = pressed
	c.toggled.connect(cb)
	parent.add_child(c)
	return c


func get_preview_viewport() -> SubViewport:
	return _sub_viewport


func attach_preview_to(_ignored_root: Node3D = null) -> void:
	refresh_3d_preview()


func clear_preview() -> void:
	if is_instance_valid(_preview_node):
		if _preview_node.get_parent() != null:
			_preview_node.get_parent().remove_child(_preview_node)
		_preview_node.queue_free()
	_preview_node = null


func open_model(m_path: String, a_path: String = "") -> Dictionary:
	var resolved_m: String = _resolve_path(m_path)
	model_path = resolved_m
	model_data = NativeBridge.load_model(model_path) if not model_path.is_empty() else {"ok": false}

	if not a_path.is_empty():
		ag_path = _resolve_path(a_path)
	elif not model_path.is_empty():
		ag_path = model_path.get_basename() + ".animgraph"
	else:
		ag_path = ""

	_undo_stack.clear()
	_redo_stack.clear()
	live_params.clear()
	eval_mode = "graph"
	clip_time = 0.0

	var raw_ag: String = ""
	if not ag_path.is_empty() and FileAccess.file_exists(ag_path):
		raw_ag = FileAccess.get_file_as_string(ag_path)

	if raw_ag.strip_edges().is_empty():
		graph_data = NativeBridge.animgraph_op(model_path, "", {"op": "init_default"})
	else:
		graph_data = NativeBridge.animgraph_op(model_path, raw_ag, {"op": "parse"})

	if bool(graph_data.get("ok", false)):
		ag_text = str(graph_data.get("text", raw_ag))
	else:
		ag_text = raw_ag

	var anims: Array = model_data.get("anims", [])
	selected_clip = str(anims[0].get("name", "")) if anims.size() > 0 else ""

	var step_res: Dictionary = step_preview(0.0, true)
	_rebuild_ui_from_state()
	var msg: String = "Loaded model %s (%d bones, %d anims)" % [
		model_path.get_file(),
		model_data.get("bones", []).size(),
		anims.size(),
	]
	status_message.emit(msg, false)
	return {
		"ok": bool(model_data.get("ok", false)) or bool(graph_data.get("ok", false)),
		"model_ok": bool(model_data.get("ok", false)),
		"graph_ok": bool(graph_data.get("ok", false)),
		"model_path": model_path,
		"ag_path": ag_path,
		"bones": model_data.get("bones", []).size(),
		"anims": anims.size(),
		"hitboxes": model_data.get("hitboxes", []).size(),
		"attachments": model_data.get("attachments", []).size(),
		"status": str(step_res.get("status", "")),
		"graph": graph_data,
	}


func open_animgraph(a_path: String, m_path: String = "") -> Dictionary:
	var resolved_a: String = _resolve_path(a_path)
	var cand_model: String = m_path
	if cand_model.is_empty():
		var base: String = resolved_a.get_basename()
		for ext: String in [".iqm", ".vvm", ".mdl"]:
			if FileAccess.file_exists(base + ext):
				cand_model = base + ext
				break
	return open_model(cand_model, resolved_a)


func _resolve_path(p: String) -> String:
	if p.is_empty():
		return ""
	if FileAccess.file_exists(p):
		return p
	var gf: String = Paths.game_file(p)
	if FileAccess.file_exists(gf):
		return gf
	return Paths.absolute(p)


func get_state() -> Dictionary:
	return {
		"ok": true,
		"model_path": model_path,
		"ag_path": ag_path,
		"graph": graph_data,
		"eval_mode": eval_mode,
		"pose_status": str(pose_data.get("status", "")),
		"params": pose_data.get("params", live_params),
		"bones_count": model_data.get("bones", []).size(),
		"anims_count": model_data.get("anims", []).size(),
		"hitboxes_count": model_data.get("hitboxes", []).size(),
		"attachments_count": model_data.get("attachments", []).size(),
		"undo_depth": _undo_stack.size(),
		"redo_depth": _redo_stack.size(),
	}


func apply_op(op: Dictionary, record_undo: bool = true) -> Dictionary:
	var prev_text: String = ag_text
	var res: Dictionary = NativeBridge.animgraph_op(model_path, ag_text, op)
	if not bool(res.get("ok", false)):
		var err: String = str(res.get("error", "animgraph_op failed"))
		status_message.emit(err, true)
		return res
	if record_undo:
		_undo_stack.append(prev_text)
		if _undo_stack.size() > MAX_UNDO:
			_undo_stack.pop_front()
		_redo_stack.clear()
	graph_data = res
	ag_text = str(res.get("text", ag_text))
	eval_mode = "graph"
	var step_res: Dictionary = step_preview(0.0, true)
	_rebuild_ui_from_state()
	var out_dict: Dictionary = res.duplicate()
	out_dict["pose_status"] = str(step_res.get("status", ""))
	return out_dict


func set_param(param_name: String, val: float) -> Dictionary:
	live_params[param_name] = val
	eval_mode = "graph"
	return step_preview(0.0, false)


func trigger(trig_name: String, step_dt: float = 0.05) -> Dictionary:
	eval_mode = "graph"
	var req: Dictionary = {
		"mode": "graph",
		"params": live_params,
		"triggers": [trig_name],
		"dt": step_dt,
		"include_mesh": true,
	}
	var res: Dictionary = NativeBridge.animgraph_eval(model_path, ag_text, req)
	if bool(res.get("ok", false)):
		pose_data = res
		refresh_3d_preview()
		_update_status_label()
	return res


func step_preview(dt: float = 0.05, force_reset: bool = false) -> Dictionary:
	if model_path.is_empty() and ag_text.is_empty():
		return {"ok": false, "error": "No model or .animgraph open"}
	if eval_mode == "clip":
		clip_time += dt
	var req: Dictionary = {
		"mode": eval_mode,
		"clip": selected_clip,
		"time": clip_time,
		"params": live_params,
		"dt": dt,
		"reset": force_reset,
		"include_mesh": true,
	}
	var res: Dictionary = NativeBridge.animgraph_eval(model_path, ag_text, req)
	if bool(res.get("ok", false)):
		pose_data = res
		refresh_3d_preview()
		_update_status_label()
	return res


func tick(delta: float) -> void:
	if playing:
		step_preview(delta, false)


func save_animgraph(explicit_path: String = "") -> Dictionary:
	var target: String = explicit_path if not explicit_path.is_empty() else ag_path
	if target.is_empty():
		return {"ok": false, "error": "No .animgraph path"}
	var dir: String = target.get_base_dir()
	if not dir.is_empty():
		DirAccess.make_dir_recursive_absolute(dir)
	var f := FileAccess.open(target, FileAccess.WRITE)
	if f == null:
		return {"ok": false, "error": "Failed writing " + target}
	f.store_string(ag_text)
	f.close()
	ag_path = target
	status_message.emit("Saved " + target.get_file(), false)
	return {"ok": true, "path": target, "bytes": ag_text.length()}


func undo() -> Dictionary:
	if _undo_stack.is_empty():
		return {"ok": false, "error": "Nothing to undo"}
	_redo_stack.append(ag_text)
	var prev: String = str(_undo_stack.pop_back())
	var res: Dictionary = NativeBridge.animgraph_op(model_path, prev, {"op": "parse"})
	if bool(res.get("ok", false)):
		graph_data = res
		ag_text = prev
		step_preview(0.0, true)
		_rebuild_ui_from_state()
	return {
		"ok": bool(res.get("ok", false)),
		"undo_depth": _undo_stack.size(),
		"redo_depth": _redo_stack.size(),
		"graph": graph_data,
	}


func redo() -> Dictionary:
	if _redo_stack.is_empty():
		return {"ok": false, "error": "Nothing to redo"}
	_undo_stack.append(ag_text)
	var nxt: String = str(_redo_stack.pop_back())
	var res: Dictionary = NativeBridge.animgraph_op(model_path, nxt, {"op": "parse"})
	if bool(res.get("ok", false)):
		graph_data = res
		ag_text = nxt
		step_preview(0.0, true)
		_rebuild_ui_from_state()
	return {
		"ok": bool(res.get("ok", false)),
		"undo_depth": _undo_stack.size(),
		"redo_depth": _redo_stack.size(),
		"graph": graph_data,
	}


func _update_status_label() -> void:
	if _summary_label != null:
		var mname: String = model_path.get_file() if not model_path.is_empty() else "standalone"
		var nb: int = model_data.get("bones", []).size()
		var na: int = model_data.get("anims", []).size()
		var nh: int = model_data.get("hitboxes", []).size()
		var nat: int = model_data.get("attachments", []).size()
		_summary_label.text = "%s | bones:%d anims:%d hitboxes:%d tags:%d" % [mname, nb, na, nh, nat]
	if _status_label != null:
		_status_label.text = "Pose: %s" % str(pose_data.get("status", "bind"))


func _rebuild_ui_from_state() -> void:
	_updating_ui = true
	_update_status_label()

	if _clip_select != null:
		_clip_select.clear()
		var anims: Array = model_data.get("anims", [])
		var sel_i: int = 0
		for i in anims.size():
			var a: Dictionary = anims[i] if anims[i] is Dictionary else {}
			var aname: String = str(a.get("name", "anim%d" % i))
			_clip_select.add_item(aname, i)
			if aname == selected_clip:
				sel_i = i
		if anims.size() > 0:
			_clip_select.select(sel_i)

	if _params_box != null:
		for c in _params_box.get_children():
			c.queue_free()
		var pnames: Array = graph_data.get("params", [])
		for pn_var in pnames:
			var pn: String = str(pn_var)
			var row := HBoxContainer.new()
			_params_box.add_child(row)
			var lbl := Label.new()
			lbl.custom_minimum_size = Vector2(76, 0)
			var cur_val: float = float(live_params.get(pn, 0.0))
			lbl.text = "%s: %.2f" % [pn, cur_val]
			row.add_child(lbl)
			var slider := HSlider.new()
			slider.size_flags_horizontal = Control.SIZE_EXPAND_FILL
			var is_speed: bool = pn.to_lower().contains("speed")
			slider.min_value = 0.0 if is_speed else -1.0
			slider.max_value = 350.0 if is_speed else 1.0
			slider.step = 1.0 if is_speed else 0.05
			slider.value = cur_val
			slider.value_changed.connect(func(v: float):
				lbl.text = "%s: %.2f" % [pn, v]
				set_param(pn, v)
			)
			row.add_child(slider)

	if _triggers_box != null:
		for c in _triggers_box.get_children():
			c.queue_free()
		var trigs: Array = graph_data.get("triggers", [])
		for tn_var in trigs:
			var tn: String = str(tn_var)
			_add_btn(_triggers_box, "Trigger: " + tn, func(): trigger(tn, 0.05))

	if _script_edit != null and _script_edit.text != ag_text:
		_script_edit.text = ag_text

	_updating_ui = false


func refresh_3d_preview(_ignored_root: Node3D = null) -> void:
	if _scene_root == null or not is_instance_valid(_scene_root):
		return

	if not is_instance_valid(_preview_node):
		_preview_node = Node3D.new()
		_preview_node.name = "AnimGraphPreview3D"
		_preview_node.set_meta(&"bulwark_ignore", true)
		_scene_root.add_child(_preview_node)
	elif _preview_node.get_parent() != _scene_root:
		if _preview_node.get_parent() != null:
			_preview_node.get_parent().remove_child(_preview_node)
		_scene_root.add_child(_preview_node)

	for c in _preview_node.get_children():
		_preview_node.remove_child(c)
		c.queue_free()

	if show_mesh and bool(model_data.get("ok", false)):
		_build_skinned_mesh()
	if show_bones:
		_build_bone_lines()
	if show_hitboxes:
		_build_hitbox_lines()
	if show_attachments:
		_build_attachment_axes()


static func _q_to_godot(qp: Vector3) -> Vector3:
	return Convert.point_from_quake(Convert.FACING * qp)


static func _q_dir_to_godot(qd: Vector3) -> Vector3:
	var gn: Vector3 = (Convert.C.inverse() * (Convert.FACING.basis * qd)).normalized()
	return Vector3.UP if gn.length_squared() < 0.001 else gn


func _build_skinned_mesh() -> void:
	var pos: Array = pose_data.get("verts", model_data.get("verts", []))
	var nrm: Array = pose_data.get("normals", model_data.get("normals", []))
	var uvs: Array = model_data.get("uvs", [])
	var idx: Array = model_data.get("indices", [])
	var meshes: Array = model_data.get("meshes", [])
	var vcount: int = pos.size() / 3
	if vcount == 0 or idx.size() < 3 or meshes.is_empty():
		return

	var g_verts := PackedVector3Array()
	var g_norms := PackedVector3Array()
	var g_uvs := PackedVector2Array()
	g_verts.resize(vcount)
	g_norms.resize(vcount)
	g_uvs.resize(vcount)

	for i in vcount:
		var qp := Vector3(float(pos[i * 3 + 0]), float(pos[i * 3 + 1]), float(pos[i * 3 + 2]))
		g_verts[i] = _q_to_godot(qp)
		var qn := Vector3(0.0, 0.0, 1.0)
		if i * 3 + 2 < nrm.size():
			qn = Vector3(float(nrm[i * 3 + 0]), float(nrm[i * 3 + 1]), float(nrm[i * 3 + 2]))
		g_norms[i] = _q_dir_to_godot(qn)
		var u: float = float(uvs[i * 2 + 0]) if i * 2 + 1 < uvs.size() else 0.0
		var v: float = float(uvs[i * 2 + 1]) if i * 2 + 1 < uvs.size() else 0.0
		g_uvs[i] = Vector2(u, v)

	var textures: Array = model_data.get("textures", [])
	var materials: Array = []
	for t_var in textures:
		materials.append(ModelPreview._make_material(t_var if t_var is Dictionary else {}))

	for m_var in meshes:
		if not (m_var is Dictionary):
			continue
		var m: Dictionary = m_var
		var first_i: int = int(m.get("first_index", 0))
		var count_i: int = int(m.get("index_count", 0))
		if count_i < 3 or first_i + count_i > idx.size():
			continue
		var st := SurfaceTool.new()
		st.begin(Mesh.PRIMITIVE_TRIANGLES)
		var t: int = first_i
		var end_i: int = first_i + count_i
		while t + 2 < end_i:
			var i0: int = int(idx[t + 0])
			var i1: int = int(idx[t + 2])
			var i2: int = int(idx[t + 1])
			if i0 < vcount and i1 < vcount and i2 < vcount:
				for vi: int in [i0, i1, i2]:
					st.set_normal(g_norms[vi])
					st.set_uv(g_uvs[vi])
					st.add_vertex(g_verts[vi])
			t += 3
		var amesh := st.commit()
		if amesh == null:
			continue
		var mi := MeshInstance3D.new()
		mi.name = str(m.get("name", "part"))
		mi.mesh = amesh
		var tidx: int = int(m.get("texture_index", -1))
		if tidx >= 0 and tidx < materials.size():
			mi.material_override = materials[tidx]
		else:
			var fb := StandardMaterial3D.new()
			fb.albedo_color = Color(0.76, 0.80, 0.88)
			mi.material_override = fb
		mi.set_meta(&"bulwark_ignore", true)
		_preview_node.add_child(mi)


func _build_bone_lines() -> void:
	var bones: Array = pose_data.get("bones_posed", model_data.get("bones", []))
	if bones.is_empty():
		return
	var im := ImmediateMesh.new()
	im.surface_begin(Mesh.PRIMITIVE_LINES)
	for b_var in bones:
		if not (b_var is Dictionary):
			continue
		var b: Dictionary = b_var
		var ha: Array = b.get("head", [])
		var ta: Array = b.get("tail", [])
		if ha.size() < 3 or ta.size() < 3:
			continue
		var p0: Vector3 = _q_to_godot(Vector3(float(ha[0]), float(ha[1]), float(ha[2])))
		var p1: Vector3 = _q_to_godot(Vector3(float(ta[0]), float(ta[1]), float(ta[2])))
		im.surface_set_color(Color(0.15, 0.95, 1.0))
		im.surface_add_vertex(p0)
		im.surface_add_vertex(p1)
		var par: int = int(b.get("parent", -1))
		if par >= 0 and par < bones.size() and bones[par] is Dictionary:
			var ph: Array = bones[par].get("head", [])
			if ph.size() >= 3:
				var pp: Vector3 = _q_to_godot(Vector3(float(ph[0]), float(ph[1]), float(ph[2])))
				im.surface_set_color(Color(1.0, 0.85, 0.25))
				im.surface_add_vertex(pp)
				im.surface_add_vertex(p0)
	im.surface_end()
	_add_overlay_mesh("BonesOverlay", im)


func _build_hitbox_lines() -> void:
	var hbs: Array = pose_data.get("hitboxes_posed", model_data.get("hitboxes", []))
	if hbs.is_empty():
		return
	var im := ImmediateMesh.new()
	im.surface_begin(Mesh.PRIMITIVE_LINES)
	im.surface_set_color(Color(1.0, 0.45, 0.15))
	for hb_var in hbs:
		if not (hb_var is Dictionary):
			continue
		var hb: Dictionary = hb_var
		var ca: Array = hb.get("center", [])
		var ha: Array = hb.get("half_extents", [])
		var xa: Array = hb.get("axis_x", [1, 0, 0])
		var ya: Array = hb.get("axis_y", [0, 1, 0])
		var za: Array = hb.get("axis_z", [0, 0, 1])
		if ca.size() < 3:
			continue
		var center := Vector3(float(ca[0]), float(ca[1]), float(ca[2]))
		var half: Vector3 = Vector3(float(ha[0]), float(ha[1]), float(ha[2])) if ha.size() >= 3 else Vector3(4.0, 4.0, 4.0)
		if half == Vector3.ZERO and hb.has("mins") and hb.has("maxs"):
			var mn: Array = hb["mins"]
			var mx: Array = hb["maxs"]
			if mn.size() >= 3 and mx.size() >= 3:
				half = 0.5 * (Vector3(float(mx[0]), float(mx[1]), float(mx[2])) - Vector3(float(mn[0]), float(mn[1]), float(mn[2])))
		var ax := Vector3(float(xa[0]), float(xa[1]), float(xa[2])) * half.x
		var ay := Vector3(float(ya[0]), float(ya[1]), float(ya[2])) * half.y
		var az := Vector3(float(za[0]), float(za[1]), float(za[2])) * half.z
		var pts: Array[Vector3] = []
		for sx: float in [-1.0, 1.0]:
			for sy: float in [-1.0, 1.0]:
				for sz: float in [-1.0, 1.0]:
					pts.append(_q_to_godot(center + ax * sx + ay * sy + az * sz))
		var edges: Array = [[0,1],[2,3],[4,5],[6,7],[0,2],[1,3],[4,6],[5,7],[0,4],[1,5],[2,6],[3,7]]
		for e_var in edges:
			var e: Array = e_var
			im.surface_add_vertex(pts[int(e[0])])
			im.surface_add_vertex(pts[int(e[1])])
	im.surface_end()
	_add_overlay_mesh("HitboxesOverlay", im)


func _build_attachment_axes() -> void:
	var atts: Array = pose_data.get("attachments_posed", model_data.get("attachments", []))
	if atts.is_empty():
		return
	var im := ImmediateMesh.new()
	im.surface_begin(Mesh.PRIMITIVE_LINES)
	for att_var in atts:
		if not (att_var is Dictionary):
			continue
		var att: Dictionary = att_var
		var oa: Array = att.get("origin", att.get("world_org", []))
		if oa.size() < 3:
			continue
		var qp := Vector3(float(oa[0]), float(oa[1]), float(oa[2]))
		var gp: Vector3 = _q_to_godot(qp)
		im.surface_set_color(Color(1.0, 0.2, 0.2))
		im.surface_add_vertex(gp)
		im.surface_add_vertex(gp + Vector3(0.18, 0.0, 0.0))
		im.surface_set_color(Color(0.2, 1.0, 0.2))
		im.surface_add_vertex(gp)
		im.surface_add_vertex(gp + Vector3(0.0, 0.18, 0.0))
		im.surface_set_color(Color(0.3, 0.5, 1.0))
		im.surface_add_vertex(gp)
		im.surface_add_vertex(gp + Vector3(0.0, 0.0, 0.18))
	im.surface_end()
	_add_overlay_mesh("AttachmentsOverlay", im)


func _add_overlay_mesh(node_name: String, im: ImmediateMesh) -> void:
	if im.get_surface_count() == 0:
		return
	var mi := MeshInstance3D.new()
	mi.name = node_name
	mi.mesh = im
	var mat := StandardMaterial3D.new()
	mat.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	mat.vertex_color_use_as_albedo = true
	mat.no_depth_test = true
	mi.material_override = mat
	mi.set_meta(&"bulwark_ignore", true)
	_preview_node.add_child(mi)
