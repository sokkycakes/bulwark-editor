@tool
extends VBoxContainer
## Stage 2 Particle & FX Main Screen Workspace:
## - Parse, visually edit, and serialize Bulwark r_part scripts (particles/*.cfg)
## - Inspect Valve Source binary DMX v2 .pcf particle systems
## - Isolated 3D SubViewport (own_world_3d = true) simulation + billboard/spark quad & OmniLight3D preview

signal status_message(text: String, is_error: bool)

const Convert := preload("convert.gd")
const NativeBridge := preload("bw_native_api.gd")
const Paths := preload("paths.gd")

const MAX_UNDO := 64

var cfg_path: String = ""
var cfg_text: String = ""
var file_prefix: String = ""
var selected_effect: String = ""
var selected_stage: int = 0
var is_pcf: bool = false

var particle_data: Dictionary = {}
var pcf_data: Dictionary = {}
var sim_data: Dictionary = {}

var sim_time: float = 0.25
var loop_interval: float = 1.0
var playing: bool = false
var show_preview: bool = true

var _scene_root: Node3D
var _preview_node: Node3D
var _vp_container: SubViewportContainer
var _sub_viewport: SubViewport
var _preview_cam: Camera3D
var _cam_yaw: float = -0.6
var _cam_pitch: float = 0.35
var _cam_dist: float = 3.5
var _cam_target: Vector3 = Vector3(0.0, 0.6, 0.0)
var _cam_drag_mode: int = 0
var _open_dialog: EditorFileDialog
var _summary_label: Label
var _sim_label: Label
var _effect_select: OptionButton
var _stage_select: OptionButton
var _play_btn: Button
var _type_select: OptionButton
var _blend_select: OptionButton
var _spawnmode_select: OptionButton
var _count_spin: SpinBox
var _scale_spin: SpinBox
var _die_spin: SpinBox
var _gravity_spin: SpinBox
var _spawnvel_spin: SpinBox
var _alpha_spin: SpinBox
var _time_slider: HSlider
var _script_edit: TextEdit
var _undo_stack: Array = []
var _redo_stack: Array = []
var _updating_ui: bool = false


func _init() -> void:
	name = "Particles"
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
	env.background_color = Color(0.06, 0.08, 0.12)
	env.ambient_light_source = Environment.AMBIENT_SOURCE_COLOR
	env.ambient_light_color = Color(0.55, 0.60, 0.68)
	env.ambient_light_energy = 0.6
	var wenv := WorldEnvironment.new()
	wenv.environment = env
	_sub_viewport.add_child(wenv)

	var dl := DirectionalLight3D.new()
	dl.rotation_degrees = Vector3(-45.0, -35.0, 0.0)
	dl.light_energy = 1.1
	_sub_viewport.add_child(dl)

	_sub_viewport.add_child(_build_grid_floor())

	_preview_cam = Camera3D.new()
	_preview_cam.fov = 55.0
	_preview_cam.near = 0.05
	_preview_cam.far = 500.0
	_preview_cam.current = true
	_sub_viewport.add_child(_preview_cam)

	_scene_root = Node3D.new()
	_scene_root.name = "ParticleStage3D"
	_sub_viewport.add_child(_scene_root)
	_update_camera_transform()

	var right_pane := VBoxContainer.new()
	right_pane.custom_minimum_size = Vector2(360, 300)
	right_pane.size_flags_vertical = Control.SIZE_EXPAND_FILL
	split.add_child(right_pane)

	_summary_label = Label.new()
	_summary_label.text = "No particle file open"
	_summary_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	right_pane.add_child(_summary_label)

	_sim_label = Label.new()
	_sim_label.text = "Sim t=0.25s (0 particles)"
	_sim_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	right_pane.add_child(_sim_label)

	var top_btns := HFlowContainer.new()
	right_pane.add_child(top_btns)
	_add_btn(top_btns, "Open .cfg / .pcf", _open_file_dialog)
	_play_btn = _add_btn(top_btns, "Play", func():
		playing = not playing
		_play_btn.text = "Pause" if playing else "Play"
	)
	_add_btn(top_btns, "Step +0.05s", func(): step_preview(-1.0, 0.05))
	_add_btn(top_btns, "Reset Sim", func(): step_preview(0.05, 0.0))
	_add_btn(top_btns, "Undo", func(): undo())
	_add_btn(top_btns, "Redo", func(): redo())
	_add_btn(top_btns, "Save .cfg", func(): save_particles())
	_add_btn(top_btns, "Reset Cam", _reset_camera)

	var vis_chk := CheckBox.new()
	vis_chk.text = "3D FX"
	vis_chk.button_pressed = true
	vis_chk.toggled.connect(func(v: bool):
		show_preview = v
		refresh_3d_preview()
	)
	top_btns.add_child(vis_chk)

	var sel_row := HBoxContainer.new()
	right_pane.add_child(sel_row)
	_effect_select = OptionButton.new()
	_effect_select.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_effect_select.item_selected.connect(func(idx: int):
		if _updating_ui or idx < 0:
			return
		selected_effect = _effect_select.get_item_text(idx)
		selected_stage = 0
		_rebuild_ui_from_state()
		step_preview(0.2, 0.0)
	)
	sel_row.add_child(_effect_select)

	_stage_select = OptionButton.new()
	_stage_select.item_selected.connect(func(idx: int):
		if _updating_ui or idx < 0:
			return
		selected_stage = idx
		_rebuild_ui_from_state()
	)
	sel_row.add_child(_stage_select)
	_add_btn(sel_row, "+ Stage", func():
		apply_op({"op": "add_stage", "effect": selected_effect})
	)

	var time_row := HBoxContainer.new()
	right_pane.add_child(time_row)
	var t_lbl := Label.new()
	t_lbl.text = "Time:"
	time_row.add_child(t_lbl)
	_time_slider = HSlider.new()
	_time_slider.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_time_slider.min_value = 0.0
	_time_slider.max_value = 3.0
	_time_slider.step = 0.02
	_time_slider.value = sim_time
	_time_slider.value_changed.connect(func(v: float):
		if not _updating_ui:
			step_preview(v, 0.0)
	)
	time_row.add_child(_time_slider)

	var grid := GridContainer.new()
	grid.columns = 2
	right_pane.add_child(grid)

	_type_select = OptionButton.new()
	for tname: String in ["normal", "spark", "texturedspark", "beam", "decal"]:
		_type_select.add_item(tname)
	_type_select.item_selected.connect(func(_idx: int):
		if not _updating_ui:
			_apply_prop("type", _type_select.get_item_text(_type_select.selected))
	)
	grid.add_child(_lbl("Type:"))
	grid.add_child(_type_select)

	_blend_select = OptionButton.new()
	for bname: String in ["blendalpha", "add", "addc", "subtract", "premul_add"]:
		_blend_select.add_item(bname)
	_blend_select.item_selected.connect(func(_idx: int):
		if not _updating_ui:
			_apply_prop("blend", _blend_select.get_item_text(_blend_select.selected))
	)
	grid.add_child(_lbl("Blend:"))
	grid.add_child(_blend_select)

	_spawnmode_select = OptionButton.new()
	for sname: String in ["box", "ball", "circle", "uniformcircle"]:
		_spawnmode_select.add_item(sname)
	_spawnmode_select.item_selected.connect(func(_idx: int):
		if not _updating_ui:
			_apply_prop("spawnmode", _spawnmode_select.get_item_text(_spawnmode_select.selected))
	)
	grid.add_child(_lbl("Spawn:"))
	grid.add_child(_spawnmode_select)

	_count_spin = _make_spin(0.0, 500.0, 1.0, func(v: float): _apply_prop("count", [v, v, 0.0]))
	grid.add_child(_lbl("Count:"))
	grid.add_child(_count_spin)

	_scale_spin = _make_spin(0.1, 512.0, 0.5, func(v: float): _apply_prop("scale", [v, v]))
	grid.add_child(_lbl("Scale:"))
	grid.add_child(_scale_spin)

	_die_spin = _make_spin(0.05, 30.0, 0.05, func(v: float): _apply_prop("die", [v, v * 0.6]))
	grid.add_child(_lbl("Die (s):"))
	grid.add_child(_die_spin)

	_spawnvel_spin = _make_spin(0.0, 2000.0, 8.0, func(v: float): _apply_prop("spawnvel", [v, v]))
	grid.add_child(_lbl("SpawnVel:"))
	grid.add_child(_spawnvel_spin)

	_gravity_spin = _make_spin(-2000.0, 2000.0, 20.0, func(v: float): _apply_prop("gravity", v))
	grid.add_child(_lbl("Gravity:"))
	grid.add_child(_gravity_spin)

	_alpha_spin = _make_spin(0.0, 1.0, 0.05, func(v: float): _apply_prop("alpha", v))
	grid.add_child(_lbl("Alpha:"))
	grid.add_child(_alpha_spin)

	var sc_row := HBoxContainer.new()
	right_pane.add_child(sc_row)
	var sc_lbl := Label.new()
	sc_lbl.text = "r_part Script:"
	sc_lbl.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	sc_row.add_child(sc_lbl)
	_add_btn(sc_row, "Apply Script", func():
		if _script_edit != null and not is_pcf:
			apply_op({"op": "set_text", "text": _script_edit.text})
	)

	_script_edit = TextEdit.new()
	_script_edit.custom_minimum_size = Vector2(240, 140)
	_script_edit.size_flags_vertical = Control.SIZE_EXPAND_FILL
	right_pane.add_child(_script_edit)


func _build_grid_floor() -> MeshInstance3D:
	var im := ImmediateMesh.new()
	im.surface_begin(Mesh.PRIMITIVE_LINES)
	for i in range(-6, 7):
		var c := Color(0.28, 0.32, 0.40) if i != 0 else Color(0.45, 0.65, 0.90)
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
	_cam_dist = 3.5
	_cam_target = Vector3(0.0, 0.6, 0.0)
	_update_camera_transform()
	refresh_3d_preview()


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
			refresh_3d_preview()
		elif mb.button_index == MOUSE_BUTTON_WHEEL_DOWN and mb.pressed:
			_cam_dist = clampf(_cam_dist * 1.1, 0.35, 60.0)
			_update_camera_transform()
			refresh_3d_preview()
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
			refresh_3d_preview()
		elif _cam_drag_mode == 2 and _preview_cam != null:
			var pan_s: float = _cam_dist * 0.0018
			_cam_target -= _preview_cam.global_basis.x * (mm.relative.x * pan_s)
			_cam_target += _preview_cam.global_basis.y * (mm.relative.y * pan_s)
			_update_camera_transform()
			refresh_3d_preview()


func _open_file_dialog() -> void:
	if is_instance_valid(_open_dialog):
		_open_dialog.queue_free()
	_open_dialog = EditorFileDialog.new()
	_open_dialog.file_mode = EditorFileDialog.FILE_MODE_OPEN_FILE
	_open_dialog.access = EditorFileDialog.ACCESS_FILESYSTEM
	_open_dialog.title = "Open Particle Script (.cfg) or Source (.pcf)"
	_open_dialog.current_dir = Paths.game_dir()
	_open_dialog.filters = PackedStringArray(["*.cfg,*.pcf ; Bulwark & Source Particles"])
	_open_dialog.file_selected.connect(func(p: String): open_particle_file(p))
	EditorInterface.get_base_control().add_child(_open_dialog)
	_open_dialog.popup_centered_ratio(0.6)


func _lbl(txt: String) -> Label:
	var l := Label.new()
	l.text = txt
	return l


func _make_spin(mn: float, mx: float, step_v: float, cb: Callable) -> SpinBox:
	var sp := SpinBox.new()
	sp.min_value = mn
	sp.max_value = mx
	sp.step = step_v
	sp.value_changed.connect(func(v: float):
		if not _updating_ui:
			cb.call(v)
	)
	return sp


func _add_btn(parent: Control, label: String, cb: Callable) -> Button:
	var b := Button.new()
	b.text = label
	b.pressed.connect(cb)
	parent.add_child(b)
	return b


func _apply_prop(key: String, val: Variant) -> void:
	apply_op({
		"op": "set_stage_prop",
		"effect": selected_effect,
		"stage": selected_stage,
		"key": key,
		"value": val,
	})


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


func _resolve_path(p: String) -> String:
	if p.is_empty():
		return ""
	if FileAccess.file_exists(p):
		return p
	var gf: String = Paths.game_file(p)
	if FileAccess.file_exists(gf):
		return gf
	return Paths.absolute(p)


func open_particle_file(path: String, effect_name: String = "") -> Dictionary:
	var resolved: String = _resolve_path(path)
	cfg_path = resolved
	file_prefix = ""
	_undo_stack.clear()
	_redo_stack.clear()

	if resolved.get_extension().to_lower() == "pcf":
		is_pcf = true
		pcf_data = NativeBridge.pcf_inspect(resolved)
		particle_data = {}
		cfg_text = JSON.stringify(pcf_data, "  ")
		var systems: Array = pcf_data.get("systems", [])
		selected_effect = str(systems[0].get("name", "")) if systems.size() > 0 else ""
		sim_data = {"ok": false, "particles": []}
		_rebuild_ui_from_state()
		clear_preview()
		status_message.emit("Inspected .pcf (%d systems)" % systems.size(), not bool(pcf_data.get("ok", false)))
		return {
			"ok": bool(pcf_data.get("ok", false)),
			"format": "pcf",
			"path": resolved,
			"systems": systems.size(),
			"pcf": pcf_data,
		}

	is_pcf = false
	pcf_data = {}
	var raw_cfg: String = ""
	if FileAccess.file_exists(resolved):
		raw_cfg = FileAccess.get_file_as_string(resolved)

	if raw_cfg.strip_edges().is_empty():
		particle_data = NativeBridge.particle_op(file_prefix, "", {"op": "init_default"})
	else:
		particle_data = NativeBridge.particle_op(file_prefix, raw_cfg, {"op": "parse"})

	cfg_text = str(particle_data.get("canonical_text", raw_cfg))
	var effs: Array = particle_data.get("effects", [])
	if not effect_name.is_empty():
		selected_effect = effect_name
	elif effs.size() > 0:
		selected_effect = str(effs[0].get("name", "main"))
	else:
		selected_effect = ""
	selected_stage = 0
	sim_time = 0.25

	var sres: Dictionary = step_preview(sim_time, 0.0)
	_rebuild_ui_from_state()
	status_message.emit("Opened %s (%d effects)" % [resolved.get_file(), effs.size()], false)
	return {
		"ok": bool(particle_data.get("ok", false)),
		"format": "cfg",
		"path": resolved,
		"effects_count": effs.size(),
		"selected_effect": selected_effect,
		"active_particles": int(sres.get("active_count", 0)),
		"particles": particle_data,
	}


func get_state() -> Dictionary:
	return {
		"ok": true,
		"path": cfg_path,
		"is_pcf": is_pcf,
		"selected_effect": selected_effect,
		"selected_stage": selected_stage,
		"sim_time": sim_time,
		"active_count": int(sim_data.get("active_count", 0)),
		"effects_count": particle_data.get("effects", []).size(),
		"undo_depth": _undo_stack.size(),
		"redo_depth": _redo_stack.size(),
		"data": pcf_data if is_pcf else particle_data,
	}


func apply_op(op: Dictionary, record_undo: bool = true) -> Dictionary:
	if is_pcf:
		return {"ok": false, "error": ".pcf files are read-only; open particles/*.cfg to author"}
	var prev_text: String = cfg_text
	var res: Dictionary = NativeBridge.particle_op(file_prefix, cfg_text, op)
	if not bool(res.get("ok", false)):
		status_message.emit(str(res.get("error", "particle_op failed")), true)
		return res
	if record_undo:
		_undo_stack.append(prev_text)
		if _undo_stack.size() > MAX_UNDO:
			_undo_stack.pop_front()
		_redo_stack.clear()
	particle_data = res
	cfg_text = str(res.get("canonical_text", cfg_text))
	var effs: Array = particle_data.get("effects", [])
	if selected_effect.is_empty() and effs.size() > 0:
		selected_effect = str(effs[0].get("name", ""))
	if op.has("name") and str(op.get("op", "")) == "add_effect":
		selected_effect = str(op["name"])
		selected_stage = 0
	var sres: Dictionary = step_preview(sim_time, 0.0)
	_rebuild_ui_from_state()
	var out: Dictionary = res.duplicate()
	out["active_count"] = int(sres.get("active_count", 0))
	return out


func step_preview(explicit_time: float = -1.0, dt: float = 0.05) -> Dictionary:
	if is_pcf or cfg_text.strip_edges().is_empty():
		return {"ok": false, "error": "No .cfg particle effect active"}
	if explicit_time >= 0.0:
		sim_time = explicit_time
	else:
		sim_time += dt
		if sim_time > 3.0:
			sim_time = 0.05
	var req: Dictionary = {
		"effect": selected_effect,
		"time": sim_time,
		"seed": 1337,
		"origin": [0.0, 0.0, 16.0],
		"dir": [0.0, 0.0, 1.0],
		"loop_interval": loop_interval,
	}
	var res: Dictionary = NativeBridge.particle_sim(file_prefix, cfg_text, req)
	if bool(res.get("ok", false)):
		sim_data = res
		refresh_3d_preview()
		_update_labels()
	return res


func tick(delta: float) -> void:
	if playing:
		step_preview(-1.0, delta)


func save_particles(explicit_path: String = "") -> Dictionary:
	if is_pcf:
		return {"ok": false, "error": "Cannot overwrite binary .pcf"}
	var target: String = explicit_path if not explicit_path.is_empty() else cfg_path
	if target.is_empty():
		target = Paths.game_dir().path_join("particles/fx_custom.cfg")
	var dir: String = target.get_base_dir()
	if not dir.is_empty():
		DirAccess.make_dir_recursive_absolute(dir)
	var f := FileAccess.open(target, FileAccess.WRITE)
	if f == null:
		return {"ok": false, "error": "Failed writing " + target}
	f.store_string(cfg_text)
	f.close()
	cfg_path = target
	status_message.emit("Saved " + target.get_file(), false)
	return {"ok": true, "path": target, "effect": selected_effect, "bytes": cfg_text.length()}


func undo() -> Dictionary:
	if _undo_stack.is_empty():
		return {"ok": false, "error": "Nothing to undo"}
	_redo_stack.append(cfg_text)
	var prev: String = str(_undo_stack.pop_back())
	var res: Dictionary = NativeBridge.particle_op(file_prefix, prev, {"op": "parse"})
	if bool(res.get("ok", false)):
		particle_data = res
		cfg_text = prev
		step_preview(sim_time, 0.0)
		_rebuild_ui_from_state()
	return {
		"ok": bool(res.get("ok", false)),
		"undo_depth": _undo_stack.size(),
		"redo_depth": _redo_stack.size(),
		"data": particle_data,
	}


func redo() -> Dictionary:
	if _redo_stack.is_empty():
		return {"ok": false, "error": "Nothing to redo"}
	_undo_stack.append(cfg_text)
	var nxt: String = str(_redo_stack.pop_back())
	var res: Dictionary = NativeBridge.particle_op(file_prefix, nxt, {"op": "parse"})
	if bool(res.get("ok", false)):
		particle_data = res
		cfg_text = nxt
		step_preview(sim_time, 0.0)
		_rebuild_ui_from_state()
	return {
		"ok": bool(res.get("ok", false)),
		"undo_depth": _undo_stack.size(),
		"redo_depth": _redo_stack.size(),
		"data": particle_data,
	}


func _current_stage_dict() -> Dictionary:
	var effs: Array = particle_data.get("effects", [])
	for e_var in effs:
		if not (e_var is Dictionary):
			continue
		var e: Dictionary = e_var
		if str(e.get("name", "")) == selected_effect or selected_effect.is_empty():
			var stages: Array = e.get("stages", [])
			if selected_stage >= 0 and selected_stage < stages.size() and stages[selected_stage] is Dictionary:
				return stages[selected_stage]
			if stages.size() > 0 and stages[0] is Dictionary:
				return stages[0]
	return {}


func _update_labels() -> void:
	if _summary_label != null:
		if is_pcf:
			_summary_label.text = "%s (.pcf read-only, %d systems)" % [cfg_path.get_file(), pcf_data.get("systems", []).size()]
		else:
			_summary_label.text = "%s (%d effects)" % [cfg_path.get_file(), particle_data.get("effects", []).size()]
	if _sim_label != null:
		_sim_label.text = "Sim t=%.2fs (%d active particles)" % [sim_time, int(sim_data.get("active_count", 0))]


func _select_opt_text(opt: OptionButton, txt: String) -> void:
	for i in opt.item_count:
		if opt.get_item_text(i).to_lower() == txt.to_lower():
			opt.select(i)
			return


func _rebuild_ui_from_state() -> void:
	_updating_ui = true
	_update_labels()

	if _time_slider != null:
		_time_slider.value = sim_time

	if _effect_select != null:
		_effect_select.clear()
		var effs: Array = particle_data.get("effects", [])
		var sel_e: int = 0
		for i in effs.size():
			var en: String = str(effs[i].get("name", ""))
			_effect_select.add_item(en, i)
			if en == selected_effect:
				sel_e = i
		if effs.size() > 0:
			_effect_select.select(sel_e)

	if _stage_select != null:
		_stage_select.clear()
		var effs: Array = particle_data.get("effects", [])
		for e_var in effs:
			if e_var is Dictionary and str(e_var.get("name", "")) == selected_effect:
				var stgs: Array = e_var.get("stages", [])
				for s_idx in stgs.size():
					_stage_select.add_item("Stage %d%s" % [s_idx, " (+)" if s_idx > 0 else ""], s_idx)
				if stgs.size() > 0:
					selected_stage = clampi(selected_stage, 0, stgs.size() - 1)
					_stage_select.select(selected_stage)
				break

	var st: Dictionary = _current_stage_dict()
	if not st.is_empty():
		_select_opt_text(_type_select, str(st.get("type", "normal")))
		_select_opt_text(_blend_select, str(st.get("blend", "blendalpha")))
		_select_opt_text(_spawnmode_select, str(st.get("spawnmode", "box")))
		var cnt: Array = st.get("count", [1.0])
		var sc: Array = st.get("scale", [4.0])
		var die: Array = st.get("die", [1.0])
		var sv: Array = st.get("spawnvel", [0.0])
		_count_spin.value = float(cnt[0]) if cnt.size() > 0 else 1.0
		_scale_spin.value = float(sc[0]) if sc.size() > 0 else 4.0
		_die_spin.value = float(die[0]) if die.size() > 0 else 1.0
		_spawnvel_spin.value = float(sv[0]) if sv.size() > 0 else 0.0
		_gravity_spin.value = float(st.get("gravity", 0.0))
		_alpha_spin.value = float(st.get("alpha", 1.0))

	if _script_edit != null and _script_edit.text != cfg_text:
		_script_edit.text = cfg_text

	_updating_ui = false


func refresh_3d_preview(_ignored_root: Node3D = null) -> void:
	if _scene_root == null or not is_instance_valid(_scene_root):
		return

	if not is_instance_valid(_preview_node):
		_preview_node = Node3D.new()
		_preview_node.name = "ParticlePreview3D"
		_preview_node.set_meta(&"bulwark_ignore", true)
		_scene_root.add_child(_preview_node)
	elif _preview_node.get_parent() != _scene_root:
		if _preview_node.get_parent() != null:
			_preview_node.get_parent().remove_child(_preview_node)
		_scene_root.add_child(_preview_node)

	for c in _preview_node.get_children():
		_preview_node.remove_child(c)
		c.queue_free()

	if not show_preview or is_pcf:
		return

	var parts: Array = sim_data.get("particles", [])
	var u: float = maxf(1.0, Convert.units())

	var st_add := SurfaceTool.new()
	st_add.begin(Mesh.PRIMITIVE_TRIANGLES)
	var st_alpha := SurfaceTool.new()
	st_alpha.begin(Mesh.PRIMITIVE_TRIANGLES)
	var n_add: int = 0
	var n_alpha: int = 0

	var cam_right := Vector3(1.0, 0.0, 0.0)
	var cam_up := Vector3(0.0, 1.0, 0.0)
	if _preview_cam != null:
		cam_right = _preview_cam.global_basis.x.normalized()
		cam_up = _preview_cam.global_basis.y.normalized()

	for p_var in parts:
		if not (p_var is Dictionary):
			continue
		var p: Dictionary = p_var
		var oa: Array = p.get("org", [0, 0, 0])
		var va: Array = p.get("vel", [0, 0, 0])
		var ca: Array = p.get("rgba", [1, 1, 1, 1])
		if oa.size() < 3 or ca.size() < 4:
			continue
		var pos: Vector3 = Convert.point_from_quake(Vector3(float(oa[0]), float(oa[1]), float(oa[2])))
		var half: float = maxf(0.03, (float(p.get("scale", 4.0)) * 0.5) / u)
		var col := Color(float(ca[0]), float(ca[1]), float(ca[2]), clampf(float(ca[3]), 0.0, 1.0))
		var blend: String = str(p.get("blend", "blendalpha")).to_lower()
		var is_add: bool = blend.contains("add")
		var st: SurfaceTool = st_add if is_add else st_alpha
		var kind: String = str(p.get("kind", "normal")).to_lower()

		var ax: Vector3 = cam_right * half
		var ay: Vector3 = cam_up * half
		if (kind == "spark" or kind == "texturedspark") and va.size() >= 3:
			var qv := Vector3(float(va[0]), float(va[1]), float(va[2]))
			var gv := Vector3(qv.x, qv.z, -qv.y)
			if gv.length() > 1.0:
				var dir_v: Vector3 = gv.normalized()
				var side_v: Vector3 = dir_v.cross(Vector3.UP).normalized()
				if side_v.length_squared() < 0.01:
					side_v = Vector3.RIGHT
				ay = dir_v * maxf(half * 2.5, (gv.length() / u) * 0.05)
				ax = side_v * maxf(0.02, half * 0.45)

		var p0: Vector3 = pos - ax - ay
		var p1: Vector3 = pos + ax - ay
		var p2: Vector3 = pos + ax + ay
		var p3: Vector3 = pos - ax + ay

		for pt: Array in [[p0, Vector2(0, 1)], [p1, Vector2(1, 1)], [p2, Vector2(1, 0)], [p0, Vector2(0, 1)], [p2, Vector2(1, 0)], [p3, Vector2(0, 0)]]:
			st.set_color(col)
			st.set_uv(pt[1])
			st.add_vertex(pt[0])
		if is_add:
			n_add += 1
		else:
			n_alpha += 1

	if n_add > 0:
		var mi_add := MeshInstance3D.new()
		mi_add.name = "ParticlesAdd"
		mi_add.mesh = st_add.commit()
		var m_add := StandardMaterial3D.new()
		m_add.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
		m_add.vertex_color_use_as_albedo = true
		m_add.blend_mode = BaseMaterial3D.BLEND_MODE_ADD
		m_add.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
		m_add.cull_mode = BaseMaterial3D.CULL_DISABLED
		mi_add.material_override = m_add
		mi_add.set_meta(&"bulwark_ignore", true)
		_preview_node.add_child(mi_add)

	if n_alpha > 0:
		var mi_alpha := MeshInstance3D.new()
		mi_alpha.name = "ParticlesAlpha"
		mi_alpha.mesh = st_alpha.commit()
		var m_alpha := StandardMaterial3D.new()
		m_alpha.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
		m_alpha.vertex_color_use_as_albedo = true
		m_alpha.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
		m_alpha.cull_mode = BaseMaterial3D.CULL_DISABLED
		mi_alpha.material_override = m_alpha
		mi_alpha.set_meta(&"bulwark_ignore", true)
		_preview_node.add_child(mi_alpha)

	var linfo: Dictionary = sim_data.get("light", {})
	if bool(linfo.get("active", false)):
		var lorg: Array = linfo.get("origin", [0, 0, 16])
		var lrgb: Array = linfo.get("rgb", [1, 1, 1])
		var lr: float = float(linfo.get("radius", 64.0)) / u
		if lorg.size() >= 3 and lrgb.size() >= 3 and lr > 0.05:
			var light := OmniLight3D.new()
			light.name = "ParticleLight3D"
			light.position = Convert.point_from_quake(Vector3(float(lorg[0]), float(lorg[1]), float(lorg[2])))
			light.light_color = Color(clampf(float(lrgb[0]), 0.0, 1.0), clampf(float(lrgb[1]), 0.0, 1.0), clampf(float(lrgb[2]), 0.0, 1.0))
			light.omni_range = lr
			light.light_energy = 2.0
			light.set_meta(&"bulwark_ignore", true)
			_preview_node.add_child(light)
