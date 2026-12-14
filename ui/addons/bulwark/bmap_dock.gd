@tool
extends VBoxContainer
## Hammer 5-style editable geometry dock (.bmap), interactive 3D gizmo handles,
## Undo/Redo stack, and CPU lightmap bake trigger.

signal bmap_changed(data: Dictionary)
signal baked(report: Dictionary)
signal status_message(text: String, is_error: bool)

const BMapIO := preload("bmap_io.gd")
const Convert := preload("convert.gd")
const GizmoHandles := preload("bmap_gizmo_handles.gd")
const NativeBridge := preload("bw_native_api.gd")
const Paths := preload("paths.gd")

const MAX_UNDO := 64

var bmap_path: String = ""
var data: Dictionary = BMapIO.empty_bmap()
var selected_mesh: int = -1
var selected_face: int = -1
var tri_map: Array = []
var active_handles: Array = []
var show_overlay: bool = true
var show_handles: bool = true
var loop_cut_preview: bool = false
var loop_cut_axis: int = 2

var _attached_root: Node3D
var _preview_node: Node3D
var _handles_node: Node3D
var _summary_label: Label
var _mesh_select: OptionButton
var _face_select: OptionButton
var _mat_edit: LineEdit
var _contents_select: OptionButton
var _uv_off_u: SpinBox
var _uv_off_v: SpinBox
var _uv_scale_u: SpinBox
var _uv_scale_v: SpinBox
var _uv_rot: SpinBox
var _overlay_check: CheckBox
var _handles_check: CheckBox
var _loop_preview_check: CheckBox
var _loop_axis_select: OptionButton
var _param_spin: SpinBox
var _uv_sample: Dictionary = {}
var _updating_ui := false

var _undo_stack: Array = []
var _redo_stack: Array = []
var _drag_state: Dictionary = {}


func _init() -> void:
	name = "Geometry (.bmap)"
	custom_minimum_size = Vector2(260, 260)
	_build_ui()


func _build_ui() -> void:
	_summary_label = Label.new()
	_summary_label.text = "No .bmap loaded"
	_summary_label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	add_child(_summary_label)

	var toggles := HFlowContainer.new()
	add_child(toggles)

	_overlay_check = CheckBox.new()
	_overlay_check.text = "3D Mesh"
	_overlay_check.button_pressed = true
	_overlay_check.toggled.connect(func(v: bool):
		show_overlay = v
		refresh_preview()
		_sync_root_meta()
	)
	toggles.add_child(_overlay_check)

	_handles_check = CheckBox.new()
	_handles_check.text = "Handles"
	_handles_check.button_pressed = true
	_handles_check.toggled.connect(func(v: bool):
		show_handles = v
		refresh_preview()
	)
	toggles.add_child(_handles_check)

	_loop_preview_check = CheckBox.new()
	_loop_preview_check.text = "Cut Plane"
	_loop_preview_check.button_pressed = false
	_loop_preview_check.toggled.connect(func(v: bool):
		loop_cut_preview = v
		refresh_preview()
	)
	toggles.add_child(_loop_preview_check)

	_add_btn(toggles, "Undo", func(): undo())
	_add_btn(toggles, "Redo", func(): redo())

	var create_row := HFlowContainer.new()
	add_child(create_row)
	_add_btn(create_row, "New Box", func(): op_add_box([-128, -128, 0], [128, 128, 128], "concrete"))
	_add_btn(create_row, "New Room", _create_default_room)
	_add_btn(create_row, "+ Point Light", func(): op_add_light([0, 0, 96], [1.0, 0.92, 0.8], 320.0, 1.5, false))
	_add_btn(create_row, "+ Sun", func(): op_add_light([0, 0, 256], [1.0, 0.96, 0.88], 1024.0, 1.2, true))

	var op_row := HBoxContainer.new()
	add_child(op_row)
	var plab := Label.new()
	plab.text = "Amt:"
	op_row.add_child(plab)
	_param_spin = SpinBox.new()
	_param_spin.min_value = -512.0
	_param_spin.max_value = 512.0
	_param_spin.step = 4.0
	_param_spin.value = 32.0
	_param_spin.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_param_spin.value_changed.connect(func(_v: float):
		if loop_cut_preview:
			refresh_preview()
	)
	op_row.add_child(_param_spin)

	_loop_axis_select = OptionButton.new()
	_loop_axis_select.add_item("X", 0)
	_loop_axis_select.add_item("Y", 1)
	_loop_axis_select.add_item("Z", 2)
	_loop_axis_select.select(2)
	_loop_axis_select.item_selected.connect(func(idx: int):
		loop_cut_axis = _loop_axis_select.get_item_id(idx)
		if loop_cut_preview:
			refresh_preview()
	)
	op_row.add_child(_loop_axis_select)

	var tools_row := HFlowContainer.new()
	add_child(tools_row)
	_add_btn(tools_row, "Push +", func(): apply_op({"op": "push_face", "mesh": selected_mesh, "face": selected_face, "distance": _param_spin.value}))
	_add_btn(tools_row, "Extrude", func(): apply_op({"op": "extrude_face", "mesh": selected_mesh, "face": selected_face, "distance": _param_spin.value}))
	_add_btn(tools_row, "Inset", func(): apply_op({"op": "inset_face", "mesh": selected_mesh, "face": selected_face, "amount": maxf(2.0, _param_spin.value * 0.5)}))
	_add_btn(tools_row, "Bevel Edge", func(): apply_op({"op": "bevel_edge", "mesh": selected_mesh, "v0": 0, "v1": 1, "width": maxf(2.0, _param_spin.value * 0.25)}))
	_add_btn(tools_row, "Loop Cut", func(): apply_op({"op": "loop_cut", "mesh": selected_mesh, "axis": loop_cut_axis, "coord": _param_spin.value}))
	_add_btn(tools_row, "Carve", func(): apply_op({"op": "carve_box", "mesh": selected_mesh, "mins": [-64, -64, 0], "maxs": [64, 64, 128]}))
	_add_btn(tools_row, "Copy UV", _copy_selected_uv)
	_add_btn(tools_row, "Align UV", _paste_uv_to_selected)
	_add_btn(tools_row, "Del Brush", func(): delete_selected_mesh())
	_add_btn(tools_row, "Clear All", func(): clear_all_meshes())

	add_child(HSeparator.new())

	var grid := GridContainer.new()
	grid.columns = 2
	add_child(grid)

	_grid_label(grid, "Mesh")
	_mesh_select = OptionButton.new()
	_mesh_select.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_mesh_select.item_selected.connect(func(idx: int):
		if _updating_ui:
			return
		selected_mesh = idx
		selected_face = 0 if idx >= 0 else -1
		_sync_ui()
		refresh_preview()
	)
	grid.add_child(_mesh_select)

	_grid_label(grid, "Face")
	_face_select = OptionButton.new()
	_face_select.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_face_select.item_selected.connect(func(idx: int):
		if _updating_ui:
			return
		selected_face = idx
		_sync_face_fields()
		refresh_preview()
	)
	grid.add_child(_face_select)

	_grid_label(grid, "Material")
	_mat_edit = LineEdit.new()
	_mat_edit.text = "concrete"
	_mat_edit.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_mat_edit.text_submitted.connect(func(_t: String): _apply_face_fields())
	grid.add_child(_mat_edit)

	_grid_label(grid, "Contents")
	_contents_select = OptionButton.new()
	_contents_select.add_item("Solid (1)", 1)
	_contents_select.add_item("Clip (2)", 2)
	_contents_select.add_item("Trigger (3)", 3)
	_contents_select.add_item("Detail (4)", 4)
	grid.add_child(_contents_select)

	_grid_label(grid, "UV Off U/V")
	var uo_box := HBoxContainer.new()
	_uv_off_u = _make_uv_spin(-4096, 4096, 4, 0.0)
	_uv_off_v = _make_uv_spin(-4096, 4096, 4, 0.0)
	uo_box.add_child(_uv_off_u)
	uo_box.add_child(_uv_off_v)
	grid.add_child(uo_box)

	_grid_label(grid, "UV Scale U/V")
	var us_box := HBoxContainer.new()
	_uv_scale_u = _make_uv_spin(0.1, 32.0, 0.1, 1.0)
	_uv_scale_v = _make_uv_spin(0.1, 32.0, 0.1, 1.0)
	us_box.add_child(_uv_scale_u)
	us_box.add_child(_uv_scale_v)
	grid.add_child(us_box)

	_grid_label(grid, "UV Rot")
	_uv_rot = _make_uv_spin(-360.0, 360.0, 15.0, 0.0)
	grid.add_child(_uv_rot)

	var act_row := HBoxContainer.new()
	add_child(act_row)
	_add_btn(act_row, "Apply Face", _apply_face_fields)
	_add_btn(act_row, "Save .bmap", save_bmap)
	var bake_btn := _add_btn(act_row, "Bake Lighting (Ctrl+B)", func(): bake_world())
	bake_btn.size_flags_horizontal = Control.SIZE_EXPAND_FILL


func _add_btn(parent: Control, label: String, cb: Callable) -> Button:
	var b := Button.new()
	b.text = label
	b.pressed.connect(cb)
	parent.add_child(b)
	return b


func _grid_label(grid: GridContainer, text: String) -> void:
	var l := Label.new()
	l.text = text
	grid.add_child(l)


func _make_uv_spin(lo: float, hi: float, st: float, defval: float) -> SpinBox:
	var s := SpinBox.new()
	s.min_value = lo
	s.max_value = hi
	s.step = st
	s.value = defval
	s.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	return s


func push_undo() -> void:
	_undo_stack.append({
		"json": JSON.stringify(data),
		"mesh": selected_mesh,
		"face": selected_face,
	})
	if _undo_stack.size() > MAX_UNDO:
		_undo_stack.remove_at(0)
	_redo_stack.clear()


func undo() -> Dictionary:
	if _undo_stack.is_empty():
		return {"ok": false, "error": "Nothing to undo"}
	_redo_stack.append({
		"json": JSON.stringify(data),
		"mesh": selected_mesh,
		"face": selected_face,
	})
	var snap: Dictionary = _undo_stack.pop_back()
	var parsed: Variant = JSON.parse_string(str(snap["json"]))
	if parsed is Dictionary:
		data = parsed
		selected_mesh = int(snap.get("mesh", selected_mesh))
		selected_face = int(snap.get("face", selected_face))
		if is_instance_valid(_attached_root):
			_attached_root.set_meta(&"bulwark_bmap_edited", true)
		_sync_ui()
		refresh_preview()
		_sync_root_meta()
		bmap_changed.emit(data)
		status_message.emit("bmap: undo", false)
		return {"ok": true, "bmap": data, "undo_depth": _undo_stack.size(), "redo_depth": _redo_stack.size()}
	return {"ok": false, "error": "Corrupt undo snapshot"}


func redo() -> Dictionary:
	if _redo_stack.is_empty():
		return {"ok": false, "error": "Nothing to redo"}
	_undo_stack.append({
		"json": JSON.stringify(data),
		"mesh": selected_mesh,
		"face": selected_face,
	})
	var snap: Dictionary = _redo_stack.pop_back()
	var parsed: Variant = JSON.parse_string(str(snap["json"]))
	if parsed is Dictionary:
		data = parsed
		selected_mesh = int(snap.get("mesh", selected_mesh))
		selected_face = int(snap.get("face", selected_face))
		if is_instance_valid(_attached_root):
			_attached_root.set_meta(&"bulwark_bmap_edited", true)
		_sync_ui()
		refresh_preview()
		_sync_root_meta()
		bmap_changed.emit(data)
		status_message.emit("bmap: redo", false)
		return {"ok": true, "bmap": data, "undo_depth": _undo_stack.size(), "redo_depth": _redo_stack.size()}
	return {"ok": false, "error": "Corrupt redo snapshot"}


func load_bmap_file(path: String) -> void:
	bmap_path = path
	_undo_stack.clear()
	_redo_stack.clear()
	var loaded := BMapIO.load_bmap(path)
	if loaded.is_empty():
		data = BMapIO.empty_bmap()
	else:
		data = loaded
	var meshes: Array = data.get("meshes", [])
	selected_mesh = 0 if not meshes.is_empty() else -1
	selected_face = 0 if (selected_mesh == 0 and not meshes[0].get("faces", []).is_empty()) else -1
	if is_instance_valid(_attached_root):
		_attached_root.set_meta(&"bulwark_bmap_edited", false)
	_sync_ui()
	refresh_preview()
	_sync_root_meta()


func save_bmap() -> bool:
	if bmap_path.is_empty():
		return false
	var ok := BMapIO.save_bmap(bmap_path, data)
	status_message.emit("Saved " + bmap_path if ok else "Failed saving " + bmap_path, not ok)
	return ok


func _create_default_room() -> void:
	var walls := [
		["floor", [-256, -256, -16], [256, 256, 0], "concrete"],
		["ceil", [-256, -256, 256], [256, 256, 272], "concrete"],
		["wall_n", [-256, 256, 0], [256, 272, 256], "brick"],
		["wall_s", [-256, -272, 0], [256, -256, 256], "brick"],
		["wall_e", [256, -256, 0], [272, 256, 256], "brick"],
		["wall_w", [-272, -256, 0], [-256, 256, 256], "brick"],
	]
	for w in walls:
		apply_op({"op": "add_box", "name": w[0], "mins": w[1], "maxs": w[2], "material": w[3], "contents": 1})


func op_add_box(mins: Array, maxs: Array, mat: String, name_str: String = "brush") -> Dictionary:
	return apply_op({"op": "add_box", "name": name_str, "mins": mins, "maxs": maxs, "material": mat, "contents": 1})


func op_add_light(origin: Array, color: Array, radius: float, intensity: float, is_dir: bool) -> Dictionary:
	return apply_op({
		"op": "add_light",
		"name": "sun" if is_dir else "light",
		"origin": origin,
		"color": color,
		"radius": radius,
		"intensity": intensity,
		"directional": is_dir,
		"dir": [0.3, 0.2, -0.9],
	})


func delete_selected_mesh(mesh_idx: int = -1) -> Dictionary:
	var m: int = selected_mesh if mesh_idx < 0 else mesh_idx
	if m < 0:
		return {"ok": false, "error": "No brush selected"}
	return apply_op({"op": "remove_mesh", "mesh": m})


func clear_all_meshes() -> Dictionary:
	push_undo()
	data["meshes"] = []
	data["lights"] = []
	selected_mesh = -1
	selected_face = -1
	if is_instance_valid(_attached_root):
		_attached_root.set_meta(&"bulwark_bmap_edited", true)
	_sync_ui()
	refresh_preview()
	_sync_root_meta()
	bmap_changed.emit(data)
	status_message.emit("bmap: cleared all meshes & lights", false)
	return {"ok": true, "bmap": data}


func apply_op(op: Dictionary, record_undo: bool = true) -> Dictionary:
	if str(op.get("op", "")) == "face_info" or str(op.get("op", "")) == "export_rtlights":
		return BMapIO.run_op(data, op)
	var pre_snapshot := ""
	if record_undo:
		pre_snapshot = JSON.stringify(data)
	var res := BMapIO.run_op(data, op)
	if res.has("meshes") and res.get("ok", true):
		if record_undo and not pre_snapshot.is_empty():
			_undo_stack.append({
				"json": pre_snapshot,
				"mesh": selected_mesh,
				"face": selected_face,
			})
			if _undo_stack.size() > MAX_UNDO:
				_undo_stack.remove_at(0)
			_redo_stack.clear()
		data = res
		var meshes: Array = data.get("meshes", [])
		if selected_mesh < 0 or selected_mesh >= meshes.size():
			selected_mesh = meshes.size() - 1
		if selected_mesh >= 0:
			var faces: Array = meshes[selected_mesh].get("faces", [])
			if selected_face < 0 or selected_face >= faces.size():
				selected_face = 0 if not faces.is_empty() else -1
		else:
			selected_face = -1
		if is_instance_valid(_attached_root):
			_attached_root.set_meta(&"bulwark_bmap_edited", true)
		_sync_ui()
		refresh_preview()
		_sync_root_meta()
		bmap_changed.emit(data)
		status_message.emit("bmap: " + str(op.get("op", "ok")), false)
		return {"ok": true, "bmap": data}
	else:
		status_message.emit("bmap op error: " + str(res.get("error", "failed")), true)
	return res


func get_face_info(mesh_idx: int = -1, face_idx: int = -1) -> Dictionary:
	var m := selected_mesh if mesh_idx < 0 else mesh_idx
	var f := selected_face if face_idx < 0 else face_idx
	if m < 0 or f < 0:
		return {"ok": false, "error": "No mesh/face selected"}
	return BMapIO.run_op(data, {"op": "face_info", "mesh": m, "face": f})


func _copy_selected_uv() -> void:
	if selected_mesh < 0 or selected_face < 0:
		return
	_uv_sample = {"mesh": selected_mesh, "face": selected_face}
	status_message.emit("Copied UV from mesh %d face %d" % [selected_mesh, selected_face], false)


func _paste_uv_to_selected() -> void:
	if _uv_sample.is_empty() or selected_mesh < 0 or selected_face < 0:
		return
	apply_op({
		"op": "align_uv",
		"src_mesh": _uv_sample["mesh"],
		"src_face": _uv_sample["face"],
		"dst_mesh": selected_mesh,
		"dst_face": selected_face,
	})


func _apply_face_fields() -> void:
	var meshes: Array = data.get("meshes", [])
	if selected_mesh < 0 or selected_mesh >= meshes.size():
		return
	push_undo()
	var m: Dictionary = meshes[selected_mesh]
	m["contents"] = _contents_select.get_selected_id()
	var faces: Array = m.get("faces", [])
	if selected_face >= 0 and selected_face < faces.size():
		var f: Dictionary = faces[selected_face]
		f["material"] = _mat_edit.text.strip_edges()
		f["uv_offset"] = [_uv_off_u.value, _uv_off_v.value]
		f["uv_scale"] = [_uv_scale_u.value, _uv_scale_v.value]
		f["uv_rot"] = _uv_rot.value
	if is_instance_valid(_attached_root):
		_attached_root.set_meta(&"bulwark_bmap_edited", true)
	_sync_ui()
	refresh_preview()
	_sync_root_meta()
	bmap_changed.emit(data)


func select_face(mesh_idx: int, face_idx: int) -> void:
	selected_mesh = mesh_idx
	selected_face = face_idx
	_sync_ui()
	refresh_preview()


func handle_alt_right_click(mesh_idx: int, face_idx: int) -> bool:
	if selected_mesh < 0 or selected_face < 0 or mesh_idx < 0 or face_idx < 0:
		return false
	var res := apply_op({
		"op": "align_uv",
		"src_mesh": selected_mesh,
		"src_face": selected_face,
		"dst_mesh": mesh_idx,
		"dst_face": face_idx,
	})
	return bool(res.get("ok", false))


func raycast(from: Vector3, dir: Vector3) -> Dictionary:
	return BMapIO.raycast_face(tri_map, from, dir)


func raycast_handles(from: Vector3, dir: Vector3) -> Dictionary:
	if not show_handles or active_handles.is_empty():
		return {"hit": false}
	return GizmoHandles.raycast_handles(active_handles, from, dir)


func is_dragging_handle() -> bool:
	return bool(_drag_state.get("active", false))


func begin_handle_drag(hit: Dictionary, ray_from: Vector3, ray_dir: Vector3, ctrl_held: bool = false) -> void:
	if not bool(hit.get("hit", false)) or selected_mesh < 0 or selected_face < 0:
		return
	push_undo()
	var htype: String = str(hit.get("type", "normal"))
	if htype == "normal" and ctrl_held:
		htype = "extrude"
	if htype == "extrude":
		var ext_res := BMapIO.run_op(data, {"op": "extrude_face", "mesh": selected_mesh, "face": selected_face, "distance": 0.0})
		if ext_res.has("meshes") and ext_res.get("ok", true):
			data = ext_res
	var baseline: Dictionary = data.duplicate(true)
	var axis_orig: Vector3 = hit.get("axis_origin_g", Vector3.ZERO)
	var axis_dir: Vector3 = hit.get("axis_g", Vector3.UP)
	var start_s: float = GizmoHandles.project_ray_onto_axis(ray_from, ray_dir, axis_orig, axis_dir)
	_drag_state = {
		"active": true,
		"type": htype,
		"axis_origin_g": axis_orig,
		"axis_g": axis_dir,
		"start_s": start_s,
		"baseline": baseline,
		"mesh": selected_mesh,
		"face": selected_face,
		"v0": int(hit.get("v0", 0)),
		"v1": int(hit.get("v1", 1)),
	}


func update_handle_drag(ray_from: Vector3, ray_dir: Vector3, grid_units: int) -> Dictionary:
	if not is_dragging_handle():
		return {"ok": false}
	var axis_orig: Vector3 = _drag_state["axis_origin_g"]
	var axis_dir: Vector3 = _drag_state["axis_g"]
	var cur_s: float = GizmoHandles.project_ray_onto_axis(ray_from, ray_dir, axis_orig, axis_dir)
	var raw_q: float = (cur_s - float(_drag_state["start_s"])) * Convert.units()
	var delta_q: float = snappedf(raw_q, float(maxi(1, grid_units)))
	var htype: String = str(_drag_state["type"])
	var base: Dictionary = _drag_state["baseline"]
	var m_idx: int = int(_drag_state["mesh"])
	var f_idx: int = int(_drag_state["face"])
	var res: Dictionary = {}
	if htype == "normal" or htype == "extrude":
		res = BMapIO.run_op(base, {"op": "push_face", "mesh": m_idx, "face": f_idx, "distance": delta_q})
	elif htype == "inset":
		var factor: float = clampf(1.0 + delta_q / 64.0, 0.1, 4.0)
		res = BMapIO.run_op(base, {"op": "scale_face", "mesh": m_idx, "face": f_idx, "factor": factor})
	elif htype == "edge":
		var width: float = maxf(2.0, absf(delta_q))
		res = BMapIO.run_op(base, {"op": "bevel_edge", "mesh": m_idx, "v0": int(_drag_state["v0"]), "v1": int(_drag_state["v1"]), "width": width})
	if res.has("meshes") and res.get("ok", true):
		data = res
		refresh_preview()
		status_message.emit("Drag %s: %.0f units" % [htype, delta_q], false)
		return {"ok": true, "delta": delta_q}
	return res


func end_handle_drag() -> Dictionary:
	if not is_dragging_handle():
		return {"ok": false}
	_drag_state.clear()
	if is_instance_valid(_attached_root):
		_attached_root.set_meta(&"bulwark_bmap_edited", true)
	_sync_ui()
	refresh_preview()
	_sync_root_meta()
	bmap_changed.emit(data)
	return {"ok": true, "bmap": data}


func drag_handle_by_quake_units(handle_type: String, amount: float, edge_v0: int = -1, edge_v1: int = -1) -> Dictionary:
	if selected_mesh < 0 or selected_face < 0:
		return {"ok": false, "error": "No mesh/face selected"}
	if handle_type == "extrude":
		return apply_op({"op": "extrude_face", "mesh": selected_mesh, "face": selected_face, "distance": amount})
	elif handle_type == "normal" or handle_type == "push":
		return apply_op({"op": "push_face", "mesh": selected_mesh, "face": selected_face, "distance": amount})
	elif handle_type == "inset" or handle_type == "scale":
		var factor: float = amount if (amount > 0.05 and amount <= 4.0 and absf(amount - 1.0) > 0.01 and absf(amount) <= 4.0) else clampf(1.0 + amount / 64.0, 0.1, 4.0)
		return apply_op({"op": "scale_face", "mesh": selected_mesh, "face": selected_face, "factor": factor})
	elif handle_type == "edge" or handle_type == "bevel":
		var v0 := edge_v0
		var v1 := edge_v1
		if v0 < 0 or v1 < 0:
			var fi := get_face_info()
			var edges: Array = fi.get("edges", [])
			if not edges.is_empty() and edges[0] is Dictionary:
				v0 = int(edges[0].get("v0", 0))
				v1 = int(edges[0].get("v1", 1))
			else:
				v0 = 0
				v1 = 1
		return apply_op({"op": "bevel_edge", "mesh": selected_mesh, "v0": v0, "v1": v1, "width": maxf(2.0, absf(amount))})
	return {"ok": false, "error": "Unknown handle_type: " + handle_type}


func _sync_root_meta() -> void:
	if is_instance_valid(_attached_root):
		_attached_root.set_meta(&"bulwark_bmap_path", bmap_path)
		_attached_root.set_meta(&"bulwark_bmap_data", data.duplicate(true))
		_attached_root.set_meta(&"bulwark_bmap_overlay", show_overlay)
		if _attached_root.has_method("refresh_preview"):
			_attached_root.refresh_preview()


static func _purge_preview_children(root: Node) -> void:
	if root == null or not is_instance_valid(root):
		return
	for c in root.get_children(true):
		var nm: String = str(c.name)
		if nm == "BMapPreview3D" or nm == "AnimGraphPreview3D" or nm == "ParticlePreview3D":
			root.remove_child(c)
			c.queue_free()


func bind_to_scene_root(root: Node3D) -> void:
	_drag_state.clear()
	if is_instance_valid(_handles_node):
		if _handles_node.get_parent() != null:
			_handles_node.get_parent().remove_child(_handles_node)
		_handles_node.queue_free()
		_handles_node = null
	if is_instance_valid(_preview_node):
		if _preview_node.get_parent() != null:
			_preview_node.get_parent().remove_child(_preview_node)
		_preview_node.queue_free()
		_preview_node = null
	tri_map.clear()
	active_handles.clear()
	_attached_root = root
	if root == null or not is_instance_valid(root):
		bmap_path = ""
		data = BMapIO.empty_bmap()
		selected_mesh = -1
		selected_face = -1
		_undo_stack.clear()
		_redo_stack.clear()
		_sync_ui()
		return
	_purge_preview_children(root)
	if root.has_meta(&"bulwark_bmap_data") and root.get_meta(&"bulwark_bmap_data") is Dictionary:
		bmap_path = str(root.get_meta(&"bulwark_bmap_path", ""))
		data = (root.get_meta(&"bulwark_bmap_data") as Dictionary).duplicate(true)
	else:
		bmap_path = ""
		data = BMapIO.empty_bmap()
		if root is BulwarkScene3D and not root.has_meta(&"bulwark_scene_path"):
			root.world = ""
		_sync_root_meta()
	var meshes: Array = data.get("meshes", [])
	selected_mesh = 0 if not meshes.is_empty() else -1
	selected_face = 0 if (selected_mesh == 0 and not meshes[0].get("faces", []).is_empty()) else -1
	_undo_stack.clear()
	_redo_stack.clear()
	_sync_ui()
	refresh_preview(root)


func attach_preview_to(root: Node3D) -> void:
	_attached_root = root
	if is_instance_valid(_preview_node) and _preview_node.get_parent() != root:
		if _preview_node.get_parent() != null:
			_preview_node.get_parent().remove_child(_preview_node)
		_preview_node.queue_free()
		_preview_node = null
	if root != null:
		_purge_preview_children(root)
	refresh_preview(root)
	_sync_root_meta()


func refresh_preview(explicit_root: Node3D = null) -> void:
	var root: Node3D = explicit_root
	if root == null:
		if is_instance_valid(_attached_root):
			root = _attached_root
		else:
			var ed_root: Node = EditorInterface.get_edited_scene_root()
			if ed_root is Node3D:
				root = ed_root as Node3D
	if is_instance_valid(_handles_node):
		if _handles_node.get_parent() != null:
			_handles_node.get_parent().remove_child(_handles_node)
		_handles_node.queue_free()
		_handles_node = null
	if is_instance_valid(_preview_node):
		if _preview_node.get_parent() != null:
			_preview_node.get_parent().remove_child(_preview_node)
		_preview_node.queue_free()
		_preview_node = null
	tri_map.clear()
	active_handles.clear()
	if root == null or not is_instance_valid(root):
		return
	_purge_preview_children(root)
	if not show_overlay:
		return
	var built := BMapIO.build_preview(data, selected_mesh, selected_face)
	_preview_node = built["node"]
	tri_map = built["tri_map"]
	if _preview_node != null:
		root.add_child(_preview_node, false, Node.INTERNAL_MODE_FRONT)
		if show_handles and selected_mesh >= 0 and selected_face >= 0:
			var fi := get_face_info(selected_mesh, selected_face)
			if bool(fi.get("ok", false)):
				var lc := {
					"enabled": loop_cut_preview,
					"axis": loop_cut_axis,
					"coord": _param_spin.value if _param_spin != null else 0.0,
				}
				var hb := GizmoHandles.build_handles(fi, lc)
				_handles_node = hb["node"]
				active_handles = hb["handles"]
				if _handles_node != null:
					_preview_node.add_child(_handles_node, false, Node.INTERNAL_MODE_FRONT)


func _sync_ui() -> void:
	_updating_ui = true
	var meshes: Array = data.get("meshes", [])
	var lights: Array = data.get("lights", [])
	_summary_label.text = "%s | %d meshes, %d lights | Undo:%d Redo:%d" % [
		bmap_path.get_file() if not bmap_path.is_empty() else "(unsaved .bmap)",
		meshes.size(),
		lights.size(),
		_undo_stack.size(),
		_redo_stack.size(),
	]
	_mesh_select.clear()
	for i in meshes.size():
		_mesh_select.add_item("%d: %s" % [i, str(meshes[i].get("name", "mesh"))], i)
	if selected_mesh >= 0 and selected_mesh < meshes.size():
		_mesh_select.select(selected_mesh)
	_face_select.clear()
	if selected_mesh >= 0 and selected_mesh < meshes.size():
		var faces: Array = meshes[selected_mesh].get("faces", [])
		for i in faces.size():
			_face_select.add_item("%d (%s)" % [i, str(faces[i].get("material", "concrete"))], i)
		if selected_face >= 0 and selected_face < faces.size():
			_face_select.select(selected_face)
	_updating_ui = false
	_sync_face_fields()


func _sync_face_fields() -> void:
	var meshes: Array = data.get("meshes", [])
	if selected_mesh < 0 or selected_mesh >= meshes.size():
		return
	var m: Dictionary = meshes[selected_mesh]
	var c := int(m.get("contents", 1))
	for i in _contents_select.item_count:
		if _contents_select.get_item_id(i) == c:
			_contents_select.select(i)
	var faces: Array = m.get("faces", [])
	if selected_face >= 0 and selected_face < faces.size():
		var f: Dictionary = faces[selected_face]
		_mat_edit.text = str(f.get("material", "concrete"))
		var uo: Array = f.get("uv_offset", [0.0, 0.0])
		var us: Array = f.get("uv_scale", [1.0, 1.0])
		_uv_off_u.value = float(uo[0]) if uo.size() > 0 else 0.0
		_uv_off_v.value = float(uo[1]) if uo.size() > 1 else 0.0
		_uv_scale_u.value = float(us[0]) if us.size() > 0 else 1.0
		_uv_scale_v.value = float(us[1]) if us.size() > 1 else 1.0
		_uv_rot.value = float(f.get("uv_rot", 0.0))


func bake_world(scene_json_text: String = "", out_ftew_path: String = "") -> Dictionary:
	save_bmap()
	var target_ftew := out_ftew_path
	if target_ftew.is_empty() and not bmap_path.is_empty():
		target_ftew = bmap_path.get_basename() + ".ftew"
	if target_ftew.is_empty():
		var name_base := "world"
		var root := EditorInterface.get_edited_scene_root()
		if root != null and root.get("scene_name") != null and not str(root.scene_name).is_empty():
			name_base = str(root.scene_name)
		target_ftew = Paths.game_dir().path_join("maps/" + name_base + ".ftew")

	var opts := {
		"out_ftew": target_ftew,
		"_input_path": bmap_path,
		"opts": {
			"out_atlas_png": target_ftew.get_basename() + "_lm.png",
			"out_lgrid_json": target_ftew.get_basename() + ".lgrid",
			"write_lightmap_atlas": true,
			"subdivide_size": 64.0,
		},
	}
	var res := NativeBridge.bake_world(JSON.stringify(data), scene_json_text, opts)
	if res.get("ok", false):
		var root := EditorInterface.get_edited_scene_root()
		if root != null and root.get("world") != null:
			var rel_world := Paths.game_relative(target_ftew)
			if rel_world.is_empty():
				rel_world = "maps/" + target_ftew.get_file()
			root.world = rel_world.trim_prefix("maps/")
			if root.has_method("refresh_preview"):
				root.refresh_preview()
		status_message.emit("Baked %s (%d tris, %d lights)" % [
			target_ftew.get_file(),
			int(res.get("triangles", 0)),
			int(res.get("lights", 0)),
		], false)
		baked.emit(res)
	else:
		status_message.emit("Bake failed: " + str(res.get("error", "unknown")), true)
	return res
