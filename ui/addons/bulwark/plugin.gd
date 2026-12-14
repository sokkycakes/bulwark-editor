@tool
extends EditorPlugin
## Bulwark Editor SDK plugin (Stage 2):
## - Direct .scene / .prefab / .bmap editing with zero .tscn / res:// exposure
## - FTEMANIFEST game/mod switcher & BulwarkNative VFS integration
## - Hammer 4-view + grid + Entity Browser/Inspector + .bmap Geometry Dock
## - Interactive 3D .bmap gizmo handles + Undo/Redo + Live Engine Hot-Reload
## - Stage 2: Model & AnimGraph (.iqm/.mdl/.animgraph) and Particle (r_part/.pcf) Workspaces

const AnimGraphDock := preload("animgraph_dock.gd")
const BMapDock := preload("bmap_dock.gd")
const BMapIO := preload("bmap_io.gd")
const Browser := preload("browser.gd")
const Convert := preload("convert.gd")
const Defs := preload("defs.gd")
const EntityScript := preload("nodes/entity.gd")
const Gizmo := preload("gizmo.gd")
const HotReload := preload("hot_reload.gd")
const Inspector := preload("inspector.gd")
const Layout := preload("layout.gd")
const NativeBridge := preload("bw_native_api.gd")
const ParticleDock := preload("particle_dock.gd")
const Paths := preload("paths.gd")
const PrefabScript := preload("nodes/prefab.gd")
const RPCServer := preload("rpc_server.gd")
const SceneIO := preload("scene_io.gd")
const SceneScript := preload("nodes/scene_root.gd")
const WorldPreview := preload("world_preview.gd")

var defs := Defs.new()
var gizmo: Gizmo
var inspector: Inspector
var browser: Browser
var bmap_dock: BMapDock
var animgraph_dock: AnimGraphDock
var particle_dock: ParticleDock
var hot_reload := HotReload.new()
var rpc_server := RPCServer.new()

var toolbar: HBoxContainer
var game_button: OptionButton
var grid_button: OptionButton
var link_button: CheckButton
var readout: Label
var finder: ConfirmationDialog

var active_workspace: int = 0
var grid_units := 8
var placing := ""
var current_bulwark_file := ""
var _hit_cache := {}
var _session: Dictionary = {}
var _games_list: Array = []
var _boot_step := 0
var _frame_count := 0
var _quit_after := 0
var _finder_tree: Tree
var _file_dialog: EditorFileDialog
var _tab_counter := 0


func _enter_tree() -> void:
	Paths.register_settings()
	_session = Paths.load_session()
	_quit_after = int(_session.get("quit_after", 0))

	set_input_event_forwarding_always_enabled()

	gizmo = Gizmo.new(defs)
	add_node_3d_gizmo_plugin(gizmo)

	browser = Browser.new()
	browser.defs = defs
	browser.place_requested.connect(start_placing)
	add_control_to_dock(DOCK_SLOT_LEFT_UL, browser)

	bmap_dock = BMapDock.new()
	bmap_dock.status_message.connect(notify)
	add_control_to_dock(DOCK_SLOT_RIGHT_UL, bmap_dock)

	animgraph_dock = _ensure_main_screen_workspace(&"bulwark_animgraph_dock", AnimGraphDock) as AnimGraphDock
	if animgraph_dock != null and not animgraph_dock.status_message.is_connected(notify):
		animgraph_dock.status_message.connect(notify)

	particle_dock = _ensure_main_screen_workspace(&"bulwark_particle_dock", ParticleDock) as ParticleDock
	if particle_dock != null and not particle_dock.status_message.is_connected(notify):
		particle_dock.status_message.connect(notify)

	for plug_cfg: String in ["res://addons/bulwark_animgraph/plugin.cfg", "res://addons/bulwark_particles/plugin.cfg"]:
		if FileAccess.file_exists(plug_cfg) and not EditorInterface.is_plugin_enabled(plug_cfg):
			EditorInterface.set_plugin_enabled(plug_cfg, true)

	inspector = Inspector.new()
	inspector.plugin = self
	inspector.defs = defs
	inspector.pick_class = Callable(self, "_pick_class_for_inspector")
	add_inspector_plugin(inspector)

	_build_toolbar()
	_refresh_games_dropdown()
	reload_definitions()
	Layout.install_profile()

	if not scene_changed.is_connected(_on_scene_changed):
		scene_changed.connect(_on_scene_changed)
	if not scene_saved.is_connected(_on_godot_scene_saved):
		scene_saved.connect(_on_godot_scene_saved)
	if not main_screen_changed.is_connected(_on_main_screen_changed):
		main_screen_changed.connect(_on_main_screen_changed)


func _exit_tree() -> void:
	rpc_server.stop()
	if scene_changed.is_connected(_on_scene_changed):
		scene_changed.disconnect(_on_scene_changed)
	if scene_saved.is_connected(_on_godot_scene_saved):
		scene_saved.disconnect(_on_godot_scene_saved)
	if main_screen_changed.is_connected(_on_main_screen_changed):
		main_screen_changed.disconnect(_on_main_screen_changed)
	Layout.remove_profile()
	if inspector != null:
		remove_inspector_plugin(inspector)
	if gizmo != null:
		remove_node_3d_gizmo_plugin(gizmo)
	if browser != null:
		remove_control_from_docks(browser)
		browser.queue_free()
	if bmap_dock != null:
		remove_control_from_docks(bmap_dock)
		bmap_dock.queue_free()
	if animgraph_dock != null and is_instance_valid(animgraph_dock):
		if animgraph_dock.status_message.is_connected(notify):
			animgraph_dock.status_message.disconnect(notify)
	if particle_dock != null and is_instance_valid(particle_dock):
		if particle_dock.status_message.is_connected(notify):
			particle_dock.status_message.disconnect(notify)
	if toolbar != null:
		remove_control_from_container(CONTAINER_SPATIAL_EDITOR_MENU, toolbar)
		toolbar.queue_free()
	if is_instance_valid(finder):
		finder.queue_free()
	if is_instance_valid(_file_dialog):
		_file_dialog.queue_free()


func _ensure_main_screen_workspace(meta_key: StringName, script_cls: GDScript) -> Control:
	var panel: Control = null
	if Engine.has_meta(meta_key):
		var mv: Variant = Engine.get_meta(meta_key)
		if is_instance_valid(mv) and mv is Control:
			panel = mv as Control
	if panel == null:
		panel = script_cls.new()
		Engine.set_meta(meta_key, panel)
	var ms: VBoxContainer = EditorInterface.get_editor_main_screen()
	if ms != null and panel.get_parent() != ms:
		if panel.get_parent() != null:
			panel.get_parent().remove_child(panel)
		ms.add_child(panel)
	panel.visible = false
	return panel


static func _collect_main_screen_tabs(n: Node, out: Array) -> void:
	if n is Button:
		var b := n as Button
		if b.theme_type_variation == &"MainScreenButton" and b.visible:
			out.append(b.text)
	for c in n.get_children():
		_collect_main_screen_tabs(c, out)


func _get_main_screen_tab_names() -> Array:
	var out: Array = []
	var base := EditorInterface.get_base_control()
	if base != null:
		_collect_main_screen_tabs(base, out)
	return out


func _handles(_object: Object) -> bool:
	return true


func reload_definitions() -> void:
	defs.clear()
	for p in Paths.definition_paths():
		defs.load_path(p)
	if browser != null:
		browser.refresh()
	var n := defs.names().size()
	notify("Loaded %d entity classes (%s)" % [n, Paths.game_dir().get_file()])


func _build_toolbar() -> void:
	toolbar = HBoxContainer.new()
	add_control_to_container(CONTAINER_SPATIAL_EDITOR_MENU, toolbar)

	var glab := Label.new()
	glab.text = "Mod:"
	toolbar.add_child(glab)

	game_button = OptionButton.new()
	game_button.tooltip_text = "Switch active FTEMANIFEST game / mod"
	game_button.item_selected.connect(_on_game_selected)
	toolbar.add_child(game_button)

	_tb_btn("Open", "Open .scene, .prefab, .bmap, .iqm, .mdl, .animgraph, .cfg, or .pcf (Ctrl+Shift+O)", open_dialog)
	_tb_btn("Save", "Save active workspace file (Ctrl+S)", _save_active_workspace)
	_tb_btn("Bake", "Bake lighting + collision to .ftew (Ctrl+B)", func(): _bake_current())
	_tb_btn("Find", "Find entity by classname or targetname", find_entity)

	grid_button = OptionButton.new()
	grid_button.tooltip_text = "Snap grid size in Quake units"
	for i in Layout.GRID_SIZES.size():
		var u: int = Layout.GRID_SIZES[i]
		grid_button.add_item("G:%d" % u, u)
		if u == grid_units:
			grid_button.select(i)
	grid_button.item_selected.connect(func(idx: int): set_grid(grid_button.get_item_id(idx)))
	toolbar.add_child(grid_button)

	_tb_btn("4-View", "Hammer 4-viewport layout", func(): _layout_result(Layout.hammer_layout()))
	_tb_btn("1-View", "Single 3D viewport", func(): _layout_result(Layout.single_view()))

	link_button = CheckButton.new()
	link_button.text = "Live Link"
	link_button.button_pressed = true
	link_button.tooltip_text = "Auto hot-reload running Bulwark engine on Save / Bake"
	link_button.toggled.connect(func(v: bool): hot_reload.auto_reload = v)
	toolbar.add_child(link_button)

	_tb_btn("Sync Cam", "Teleport live engine player to editor 3D camera", sync_player_to_camera)
	_tb_btn("Play", "Launch Bulwark engine on current world (F9)", play_current)

	readout = Label.new()
	readout.text = "Bulwark Ready"
	toolbar.add_child(readout)


func _on_main_screen_changed(screen_name: String) -> void:
	if screen_name == "AnimGraph":
		active_workspace = 1
	elif screen_name == "Particles":
		active_workspace = 2
	else:
		active_workspace = 0
	if animgraph_dock != null and is_instance_valid(animgraph_dock):
		animgraph_dock.visible = (active_workspace == 1)
	if particle_dock != null and is_instance_valid(particle_dock):
		particle_dock.visible = (active_workspace == 2)


func _set_workspace(idx: int) -> void:
	active_workspace = clampi(idx, 0, 2)
	var target_screen: String = "3D"
	if active_workspace == 1:
		target_screen = "AnimGraph"
	elif active_workspace == 2:
		target_screen = "Particles"
	if _get_main_screen_tab_names().has(target_screen):
		EditorInterface.set_main_screen_editor(target_screen)
	if animgraph_dock != null and is_instance_valid(animgraph_dock):
		animgraph_dock.visible = (active_workspace == 1)
	if particle_dock != null and is_instance_valid(particle_dock):
		particle_dock.visible = (active_workspace == 2)


func _save_active_workspace() -> void:
	if active_workspace == 1 and animgraph_dock != null:
		var r: Dictionary = animgraph_dock.save_animgraph()
		if bool(r.get("ok", false)) and hot_reload.auto_reload and hot_reload.connected:
			hot_reload.reload_animgraph(animgraph_dock.model_path)
	elif active_workspace == 2 and particle_dock != null:
		var r2: Dictionary = particle_dock.save_particles()
		if bool(r2.get("ok", false)) and hot_reload.auto_reload and hot_reload.connected:
			hot_reload.reload_particles()
	else:
		save_current_bulwark()


func _tb_btn(label: String, tip: String, cb: Callable) -> Button:
	var b := Button.new()
	b.text = label
	b.tooltip_text = tip
	b.flat = true
	b.pressed.connect(cb)
	toolbar.add_child(b)
	return b


func _refresh_games_dropdown() -> void:
	if game_button == null:
		return
	game_button.clear()
	var b := Paths.base_dir()
	var res := NativeBridge.list_games(b)
	_games_list = res.get("games", []) if res.get("games") is Array else []
	if _games_list.is_empty():
		var gname := Paths.game_name() if not Paths.game_name().is_empty() else "base"
		game_button.add_item(gname, 0)
		game_button.select(0)
		return
	var cur := Paths.game_name()
	var sel := 0
	for i in _games_list.size():
		var g: Dictionary = _games_list[i]
		var gdir := str(g.get("game_dir", g.get("id", "base")))
		var title := str(g.get("title", gdir))
		game_button.add_item("%s (%s)" % [title, gdir], i)
		if gdir == cur:
			sel = i
	game_button.select(sel)


func _on_game_selected(idx: int) -> void:
	if idx < 0 or idx >= _games_list.size():
		return
	var g: Dictionary = _games_list[idx]
	var b := Paths.base_dir()
	var dirs: Variant = g.get("dirs", [])
	var gdir := ",".join(dirs) if (dirs is Array and not dirs.is_empty()) else str(g.get("game_dir", ""))
	Paths.set_active_game(b, gdir)
	var leaf := str(g.get("game_dir", ""))
	if not leaf.is_empty():
		ProjectSettings.set_setting(Paths.GAME_DIR, b.path_join(leaf))
	reload_definitions()
	var r := current_root()
	if r != null and r.has_method("refresh_preview"):
		r.refresh_preview()


func _pick_class_for_inspector(cb: Callable) -> void:
	if browser != null:
		browser.grab_focus()
		browser.pick(cb)


func _layout_result(ok: bool) -> void:
	if not ok:
		notify("4-view layout requires the custom Bulwark Godot core", false)


func notify(text: String, error: bool = false) -> void:
	if readout != null:
		readout.text = text
		readout.modulate = Color(1.0, 0.45, 0.45) if error else Color(0.85, 0.95, 1.0)
	if error:
		push_warning("[Bulwark] " + text)


func set_grid(units: int) -> void:
	grid_units = units
	Layout.set_grid(units)
	notify("Grid: %d units" % units)


func _process(delta: float) -> void:
	_frame_count += 1
	if _boot_step == 0:
		_boot_step = 1
		if EditorInterface.get_edited_scene_root() == null and FileAccess.file_exists("res://_stage.tscn"):
			EditorInterface.open_scene_from_path("res://_stage.tscn")
		return
	if _boot_step == 1:
		_boot_step = 2
		EditorInterface.set_main_screen_editor("3D")
		var open_f := str(_session.get("open_file", ""))
		if not open_f.is_empty() and FileAccess.file_exists(open_f):
			open_bulwark_file(open_f)
		else:
			var cr := _ensure_scene_root_script()
			if bmap_dock != null:
				bmap_dock.bind_to_scene_root(cr)
		if Layout.can_set_state():
			Layout.hammer_layout()
		var port := int(_session.get("rpc_port", 19840))
		if port > 0:
			if rpc_server.start(port, Callable(self, "_handle_rpc")):
				notify("RPC listening on 127.0.0.1:%d" % port)
			else:
				notify("RPC failed binding port %d" % port, true)
		return

	rpc_server.poll()
	if animgraph_dock != null:
		animgraph_dock.tick(delta)
	if particle_dock != null:
		particle_dock.tick(delta)

	if _quit_after > 0 and _frame_count >= _quit_after:
		rpc_server.stop()
		get_tree().quit(0)


func _shortcut_input(event: InputEvent) -> void:
	if not (event is InputEventKey) or not event.pressed or event.echo:
		return
	if event.ctrl_pressed and not event.shift_pressed and not event.alt_pressed and event.keycode == KEY_S:
		_save_active_workspace()
		get_viewport().set_input_as_handled()
	elif event.ctrl_pressed and event.keycode == KEY_Z:
		var ur: Dictionary = {}
		if active_workspace == 1 and animgraph_dock != null:
			ur = animgraph_dock.redo() if event.shift_pressed else animgraph_dock.undo()
		elif active_workspace == 2 and particle_dock != null:
			ur = particle_dock.redo() if event.shift_pressed else particle_dock.undo()
		elif bmap_dock != null:
			ur = bmap_dock.redo() if event.shift_pressed else bmap_dock.undo()
		if bool(ur.get("ok", false)):
			get_viewport().set_input_as_handled()
	elif event.ctrl_pressed and event.keycode == KEY_Y:
		var rr: Dictionary = {}
		if active_workspace == 1 and animgraph_dock != null:
			rr = animgraph_dock.redo()
		elif active_workspace == 2 and particle_dock != null:
			rr = particle_dock.redo()
		elif bmap_dock != null:
			rr = bmap_dock.redo()
		if bool(rr.get("ok", false)):
			get_viewport().set_input_as_handled()
	elif event.ctrl_pressed and event.keycode == KEY_B:
		_bake_current()
		get_viewport().set_input_as_handled()
	elif event.ctrl_pressed and event.shift_pressed and event.keycode == KEY_O:
		open_dialog()
		get_viewport().set_input_as_handled()
	elif event.keycode == KEY_F9:
		play_current()
		get_viewport().set_input_as_handled()
	elif not event.ctrl_pressed and not event.alt_pressed and event.keycode == KEY_DELETE and active_workspace == 0:
		if bmap_dock != null and EditorInterface.get_selection().get_selected_nodes().is_empty() and bmap_dock.selected_mesh >= 0:
			var dres: Dictionary = bmap_dock.delete_selected_mesh()
			if bool(dres.get("ok", false)):
				get_viewport().set_input_as_handled()


static func _write_clean_tscn(res_path: String) -> void:
	var f := FileAccess.open(res_path, FileAccess.WRITE)
	if f != null:
		f.store_string("[gd_scene load_steps=2 format=3]\n\n[ext_resource type=\"Script\" path=\"res://addons/bulwark/nodes/scene_root.gd\" id=\"1_root\"]\n\n[node name=\"Scene\" type=\"Node3D\"]\nscript = ExtResource(\"1_root\")\n")
		f.close()


func _on_godot_scene_saved(filepath: String) -> void:
	var base: String = filepath.get_file()
	if base == "_stage.tscn" or base.begins_with("_tab_"):
		_write_clean_tscn(filepath)
		if active_workspace != 0:
			_save_active_workspace()
		elif not current_bulwark_file.is_empty():
			save_current_bulwark(current_bulwark_file)


func _on_scene_changed(root: Node) -> void:
	placing = ""
	_hit_cache.clear()
	if root != null and root is Node3D:
		var r3 := root as Node3D
		if not (r3 is SceneScript):
			r3.set_script(SceneScript)
		current_bulwark_file = str(r3.get_meta(&"bulwark_scene_path", "")) if r3.has_meta(&"bulwark_scene_path") else ""
		if bmap_dock != null:
			bmap_dock.bind_to_scene_root(r3)
		if r3.has_method("refresh_preview"):
			r3.refresh_preview()
	else:
		current_bulwark_file = ""
		if bmap_dock != null:
			bmap_dock.bind_to_scene_root(null)


func _ensure_scene_root_script() -> Node3D:
	var root := EditorInterface.get_edited_scene_root()
	if root == null:
		return null
	if not (root is SceneScript):
		root.set_script(SceneScript)
	return root as Node3D


func current_root() -> Node3D:
	return _ensure_scene_root_script()


func _forward_3d_gui_input(camera: Camera3D, event: InputEvent) -> int:
	if event is InputEventMouseMotion and bmap_dock != null and bmap_dock.is_dragging_handle():
		var mm := event as InputEventMouseMotion
		var mfrom := camera.project_ray_origin(mm.position)
		var mdir := camera.project_ray_normal(mm.position)
		bmap_dock.update_handle_drag(mfrom, mdir, grid_units)
		return AFTER_GUI_INPUT_STOP

	if event is InputEventMouseButton:
		var mb := event as InputEventMouseButton
		var from := camera.project_ray_origin(mb.position)
		var dir := camera.project_ray_normal(mb.position)

		if not mb.pressed and mb.button_index == MOUSE_BUTTON_LEFT and bmap_dock != null and bmap_dock.is_dragging_handle():
			bmap_dock.end_handle_drag()
			return AFTER_GUI_INPUT_STOP

		if mb.pressed:
			# Placing selected entity from Entity Browser
			if not placing.is_empty():
				if mb.button_index == MOUSE_BUTTON_RIGHT:
					placing = ""
					notify("Placement cancelled")
					return AFTER_GUI_INPUT_STOP
				if mb.button_index == MOUSE_BUTTON_LEFT:
					var hit := surface_point(from, dir)
					place_entity(placing, hit)
					if not mb.shift_pressed:
						placing = ""
					return AFTER_GUI_INPUT_STOP

			# Interactive 3D .bmap gizmo handle drag (Normal Push/Pull, Extrude, Inset, Edge Bevel)
			if mb.button_index == MOUSE_BUTTON_LEFT and not mb.shift_pressed and not mb.alt_pressed and bmap_dock != null:
				var hhit := bmap_dock.raycast_handles(from, dir)
				if bool(hhit.get("hit", false)):
					bmap_dock.begin_handle_drag(hhit, from, dir, mb.ctrl_pressed)
					return AFTER_GUI_INPUT_STOP

			# Alt + Right-Click: Hammer Align UV onto target .bmap face
			if mb.button_index == MOUSE_BUTTON_RIGHT and mb.alt_pressed and bmap_dock != null:
				var bhit := bmap_dock.raycast(from, dir)
				if int(bhit.get("mesh", -1)) >= 0:
					bmap_dock.handle_alt_right_click(int(bhit["mesh"]), int(bhit["face"]))
					return AFTER_GUI_INPUT_STOP

			# Shift + Left-Click: select .bmap face
			if mb.button_index == MOUSE_BUTTON_LEFT and mb.shift_pressed and bmap_dock != null:
				var fhit := bmap_dock.raycast(from, dir)
				if int(fhit.get("mesh", -1)) >= 0:
					bmap_dock.select_face(int(fhit["mesh"]), int(fhit["face"]))
					notify("Selected bmap mesh %d face %d" % [int(fhit["mesh"]), int(fhit["face"])])
					return AFTER_GUI_INPUT_STOP

	if event is InputEventKey and event.pressed and event.keycode == KEY_ESCAPE and not placing.is_empty():
		placing = ""
		notify("Placement cancelled")
		return AFTER_GUI_INPUT_STOP

	return AFTER_GUI_INPUT_PASS


func start_placing(classname: String) -> void:
	placing = classname
	if browser != null:
		browser.set_status("Click in 3D view to place " + classname)
	notify("Placing " + classname + " (Shift+Click repeats, Esc cancels)")


func surface_point(from: Vector3, dir: Vector3) -> Dictionary:
	var best := {"t": 1e20, "point": from + dir * 6.0, "normal": Vector3.UP}
	if bmap_dock != null:
		var bh := bmap_dock.raycast(from, dir)
		if int(bh.get("mesh", -1)) >= 0 and float(bh["t"]) < best["t"]:
			best = {"t": bh["t"], "point": bh["point"], "normal": Vector3.UP}
	var root := current_root()
	if root != null:
		_ray_meshes(root, from, dir, best)
	return best


func _ray_meshes(n: Node, from: Vector3, dir: Vector3, best: Dictionary) -> void:
	if n is MeshInstance3D and n.mesh != null:
		var mi := n as MeshInstance3D
		var xf := mi.global_transform
		var inv := xf.affine_inverse()
		var lf := inv * from
		var ld := (inv.basis * dir).normalized()
		if not _hit_cache.has(mi.mesh):
			_hit_cache[mi.mesh] = mi.mesh.get_faces()
		var faces: PackedVector3Array = _hit_cache[mi.mesh]
		var i := 0
		while i + 2 < faces.size():
			var h: Variant = Geometry3D.ray_intersects_triangle(lf, ld, faces[i], faces[i + 1], faces[i + 2])
			if h is Vector3:
				var wp := xf * (h as Vector3)
				var t := (wp - from).dot(dir)
				if t > 0.0 and t < float(best["t"]):
					var nrm := (faces[i + 1] - faces[i]).cross(faces[i + 2] - faces[i]).normalized()
					best["t"] = t
					best["point"] = wp
					best["normal"] = (xf.basis * nrm).normalized()
			i += 3
	for c in n.get_children(true):
		_ray_meshes(c, from, dir, best)


func place_entity(classname: String, hit: Dictionary, custom_name: String = "") -> Node3D:
	var root := current_root()
	if root == null:
		return null
	var ent := EntityScript.new()
	ent.classname = classname
	ent.name = _unique_name(root, classname if custom_name.is_empty() else custom_name)
	var p: Vector3 = hit.get("point", Vector3.ZERO)
	var step := float(grid_units) / Convert.units()
	if step > 0.0:
		p = Vector3(snappedf(p.x, step), snappedf(p.y, step), snappedf(p.z, step))
	root.add_child(ent)
	ent.owner = root
	ent.global_position = p
	var def := defs.get_class_def(classname)
	if def.has("defaults") and def["defaults"] is Dictionary:
		for k in def["defaults"]:
			ent.set_key(str(k), str(def["defaults"][k]))
	var sel := EditorInterface.get_selection()
	sel.clear()
	sel.add_node(ent)
	notify("Placed %s at %s" % [classname, str(Convert.point_to_quake(p))])
	return ent


static func _unique_name(root: Node, base: String) -> String:
	var clean := base.validate_node_name()
	if clean.is_empty():
		clean = "entity"
	if root.get_node_or_null(clean) == null:
		return clean
	var n := 2
	while root.get_node_or_null("%s_%d" % [clean, n]) != null:
		n += 1
	return "%s_%d" % [clean, n]


func open_dialog() -> void:
	if is_instance_valid(_file_dialog):
		_file_dialog.queue_free()
	_file_dialog = EditorFileDialog.new()
	_file_dialog.file_mode = EditorFileDialog.FILE_MODE_OPEN_FILE
	_file_dialog.access = EditorFileDialog.ACCESS_FILESYSTEM
	_file_dialog.title = "Open Bulwark World, Model, AnimGraph, or Particle File"
	_file_dialog.current_dir = Paths.game_dir()
	_file_dialog.filters = PackedStringArray(["*.scene,*.prefab,*.bmap,*.iqm,*.vvm,*.mdl,*.animgraph,*.cfg,*.pcf ; Bulwark SDK Files"])
	_file_dialog.file_selected.connect(func(p: String): open_bulwark_file(p))
	EditorInterface.get_base_control().add_child(_file_dialog)
	_file_dialog.popup_centered_ratio(0.6)


func open_bulwark_file(path: String) -> Dictionary:
	var root := current_root()
	if root == null:
		return {"ok": false, "error": "No active scene root"}
	var ext := path.get_extension().to_lower()
	if ext in ["iqm", "vvm", "mdl"] and animgraph_dock != null:
		_set_workspace(1)
		return animgraph_dock.open_model(path)
	if ext == "animgraph" and animgraph_dock != null:
		_set_workspace(1)
		return animgraph_dock.open_animgraph(path)
	if ext in ["cfg", "pcf"] and particle_dock != null:
		_set_workspace(2)
		return particle_dock.open_particle_file(path)

	_set_workspace(0)

	var scene_to_load := path
	var bmap_to_load := ""

	if ext == "bmap":
		bmap_to_load = path
		var cand_scene := path.get_basename() + ".scene"
		scene_to_load = cand_scene if FileAccess.file_exists(cand_scene) else ""
	else:
		var cand_bmap := path.get_basename() + ".bmap"
		if FileAccess.file_exists(cand_bmap):
			bmap_to_load = cand_bmap

	# Clear existing children (including internal previews) and stale tab metadata before loading
	for c in root.get_children(true):
		root.remove_child(c)
		c.queue_free()
	for meta_key in [&"bulwark_scene_path", &"bulwark_bmap_path", &"bulwark_bmap_data", &"bulwark_bmap_edited"]:
		if root.has_meta(meta_key):
			root.remove_meta(meta_key)

	if not scene_to_load.is_empty() and FileAccess.file_exists(scene_to_load):
		var io := SceneIO.new()
		var imported := io.import_file(scene_to_load)
		if imported == null:
			notify("Failed reading %s" % scene_to_load, true)
			return {"ok": false, "error": ", ".join(io.errors)}
		root.name = imported.name
		root.kind = imported.kind
		root.scene_name = imported.scene_name
		root.title = imported.title
		root.world = imported.world
		root.spawn_map_entities = imported.spawn_map_entities
		root.world_collision = imported.world_collision
		root.preview_world = imported.preview_world
		root.classname = imported.classname
		root.properties = imported.properties
		for mk in imported.get_meta_list():
			root.set_meta(mk, imported.get_meta(mk))
		for c in imported.get_children():
			imported.remove_child(c)
			_clear_owner_recursive(c)
			root.add_child(c)
			_set_owner_recursive(c, root)
		imported.free()
		current_bulwark_file = scene_to_load
		if bmap_to_load.is_empty() and not str(root.world).is_empty():
			var wname: String = str(root.world)
			var rel: String = wname if wname.contains("/") else "maps/" + wname
			var wb := Paths.game_file(rel.get_basename() + ".bmap")
			if FileAccess.file_exists(wb):
				bmap_to_load = wb
	else:
		root.kind = 0
		root.scene_name = path.get_file().get_basename()
		root.title = root.scene_name
		root.world = ""
		current_bulwark_file = path.get_basename() + ".scene"

	root.set_meta(&"bulwark_scene_path", current_bulwark_file)

	if bmap_to_load.is_empty() and ext != "prefab":
		bmap_to_load = current_bulwark_file.get_basename() + ".bmap"
	if bmap_dock != null:
		bmap_dock.load_bmap_file(bmap_to_load)
		bmap_dock.attach_preview_to(root)

	if root.has_method("refresh_preview"):
		root.refresh_preview()

	notify("Opened %s" % path.get_file())
	return {
		"ok": true,
		"path": current_bulwark_file,
		"bmap_path": bmap_to_load,
		"entity_count": _count_entities(root),
		"bmap_meshes": bmap_dock.data.get("meshes", []).size() if bmap_dock != null else 0,
	}


static func _clear_owner_recursive(n: Node) -> void:
	n.owner = null
	for c in n.get_children():
		_clear_owner_recursive(c)


static func _set_owner_recursive(n: Node, root: Node) -> void:
	if not n.has_meta(&"bulwark_ignore"):
		n.owner = root
	for c in n.get_children():
		_set_owner_recursive(c, root)


static func _count_entities(n: Node) -> int:
	var count: int = 1 if n is EntityScript else 0
	for c in n.get_children():
		count += _count_entities(c)
	return count


func save_current_bulwark(explicit_path: String = "") -> Dictionary:
	var root := current_root()
	if root == null:
		return {"ok": false, "error": "No edited scene"}
	var target: String = explicit_path if not explicit_path.is_empty() else current_bulwark_file
	if target.is_empty():
		var raw_sname: String = str(root.get("scene_name"))
		var sname: String = raw_sname if not raw_sname.is_empty() else "untitled"
		var is_prefab: bool = int(root.get("kind")) == 1
		var folder: String = "prefabs" if is_prefab else "maps"
		var ext: String = ".prefab" if is_prefab else ".scene"
		target = Paths.game_dir().path_join(folder + "/" + sname + ext)

	var io := SceneIO.new()
	var written := io.export_file(root, target)
	if written.is_empty():
		var msg: String = ", ".join(io.errors) if not io.errors.is_empty() else "Export failed"
		notify(msg, true)
		return {"ok": false, "error": msg}

	current_bulwark_file = written
	var bmap_saved := ""
	var rt_info: Dictionary = {}
	if bmap_dock != null and not bmap_dock.bmap_path.is_empty():
		if bmap_dock.save_bmap():
			bmap_saved = bmap_dock.bmap_path
		if hot_reload.auto_reload and hot_reload.connected:
			rt_info = hot_reload.reload_lights(bmap_dock.data, bmap_dock.bmap_path)
	notify("Saved %s" % written.get_file())
	return {"ok": true, "path": written, "bmap_path": bmap_saved, "rtlights": rt_info}


func _active_map_name() -> String:
	var root := current_root()
	if root != null and not str(root.get("world")).is_empty():
		return str(root.get("world")).get_file().get_basename()
	if not current_bulwark_file.is_empty():
		return current_bulwark_file.get_file().get_basename()
	return "test"


func _bake_current() -> Dictionary:
	var root := current_root()
	if root == null or bmap_dock == null:
		return {"ok": false, "error": "No active scene or geometry dock"}
	save_current_bulwark()
	var io := SceneIO.new()
	var scene_txt := io.export_text(root)
	var ftew_out := ""
	var wname: String = str(root.get("world"))
	if not wname.is_empty():
		var rel: String = wname if wname.contains("/") else "maps/" + wname
		if rel.get_extension().is_empty():
			rel += ".ftew"
		ftew_out = Paths.game_dir().path_join(rel)
	elif not current_bulwark_file.is_empty():
		ftew_out = current_bulwark_file.get_basename() + ".ftew"
	var res := bmap_dock.bake_world(scene_txt, ftew_out)
	if bool(res.get("ok", false)) and hot_reload.auto_reload and hot_reload.connected:
		var hr := trigger_hot_reload()
		res["hot_reload"] = hr
	return res


func trigger_hot_reload() -> Dictionary:
	var rt_res: Dictionary = {}
	if bmap_dock != null and not bmap_dock.bmap_path.is_empty():
		rt_res = hot_reload.reload_lights(bmap_dock.data, bmap_dock.bmap_path)
	var mres := hot_reload.reload_map(_active_map_name())
	if bool(mres.get("ok", false)):
		notify("Hot-reloaded live engine (%s)" % _active_map_name())
	return {
		"ok": bool(mres.get("ok", false)),
		"map": _active_map_name(),
		"rcon": mres,
		"rtlights": rt_res,
	}


func sync_player_to_camera() -> Dictionary:
	var vp := EditorInterface.get_editor_viewport_3d(0)
	var cam := vp.get_camera_3d() if vp != null else null
	if cam == null:
		return {"ok": false, "error": "No 3D viewport camera"}
	var qpos := Convert.point_to_quake(cam.global_position)
	var fwd := -cam.global_basis.z
	var qfwd := Vector3(fwd.x, -fwd.z, fwd.y)
	var yaw := rad_to_deg(atan2(qfwd.y, qfwd.x))
	var res := hot_reload.teleport_player(qpos, yaw)
	if bool(res.get("ok", false)):
		notify("Teleported player to %.0f %.0f %.0f" % [qpos.x, qpos.y, qpos.z])
	return res


func play_current() -> void:
	var eng := str(Paths.get_setting(Paths.ENGINE, ""))
	if eng.is_empty() or not FileAccess.file_exists(eng):
		notify("No Bulwark engine binary found (set BULWARK_ENGINE_BIN)", true)
		return
	hot_reload.ensure_progs_dat()
	save_current_bulwark()
	var map_name := _active_map_name()
	var args := PackedStringArray(["-basedir", Paths.base_dir()])
	if not Paths.game_name().is_empty():
		args.append_array(["-game", Paths.game_name()])
	args.append_array([
		"+set", "maxclients", "2",
		"+set", "sv_port", str(hot_reload.port),
		"+set", "rcon_password", hot_reload.password,
		"+set", "sv_cheats", "1",
		"+map", map_name,
	])
	OS.create_process(eng, args)
	notify("Launched %s +map %s (RCON %d)" % [eng.get_file(), map_name, hot_reload.port])


func find_entity() -> void:
	if not is_instance_valid(finder):
		finder = ConfirmationDialog.new()
		finder.title = "Find Entity"
		finder.min_size = Vector2(360, 420)
		_finder_tree = Tree.new()
		_finder_tree.hide_root = true
		_finder_tree.columns = 2
		_finder_tree.item_activated.connect(_finder_pick)
		finder.add_child(_finder_tree)
		finder.confirmed.connect(_finder_pick)
		EditorInterface.get_base_control().add_child(finder)
	_finder_tree.clear()
	var froot := _finder_tree.create_item()
	var root := current_root()
	if root != null:
		var ents: Array = []
		_collect_entities(root, ents)
		for e in ents:
			var it := _finder_tree.create_item(froot)
			it.set_text(0, e.name)
			it.set_text(1, e.classname + ((" [" + e.targetname() + "]") if not e.targetname().is_empty() else ""))
			it.set_metadata(0, e)
	finder.popup_centered()


func _collect_entities(n: Node, out: Array) -> void:
	if n is EntityScript:
		out.append(n)
	for c in n.get_children():
		_collect_entities(c, out)


func _finder_pick() -> void:
	var item := _finder_tree.get_selected()
	if item == null:
		return
	var node: Node = item.get_metadata(0)
	if is_instance_valid(node) and node is Node3D:
		var sel := EditorInterface.get_selection()
		sel.clear()
		sel.add_node(node)
		Layout.look_at((node as Node3D).global_position)
		finder.hide()


# --- JSON-RPC 2.0 Handler ----------------------------------------------------

func _handle_rpc(method: String, params: Dictionary) -> Variant:
	var root := current_root()
	match method:
		"editor.status":
			return {
				"ok": true,
				"native": NativeBridge.is_native_available(),
				"workspace": active_workspace,
				"main_screen_tabs": _get_main_screen_tab_names(),
				"basedir": Paths.base_dir(),
				"gamedir": Paths.game_name(),
				"game_path": Paths.game_dir(),
				"open_file": current_bulwark_file,
				"bmap_file": bmap_dock.bmap_path if bmap_dock != null else "",
				"entity_count": _count_entities(root) if root != null else 0,
				"scene_root_children": _get_child_names(root),
				"bmap_meshes": bmap_dock.data.get("meshes", []).size() if bmap_dock != null else 0,
				"bmap_lights": bmap_dock.data.get("lights", []).size() if bmap_dock != null else 0,
				"selected_mesh": bmap_dock.selected_mesh if bmap_dock != null else -1,
				"selected_face": bmap_dock.selected_face if bmap_dock != null else -1,
				"handles_count": bmap_dock.active_handles.size() if bmap_dock != null else 0,
				"animgraph": animgraph_dock.get_state() if animgraph_dock != null else {},
				"particles": particle_dock.get_state() if particle_dock != null else {},
				"hot_reload": hot_reload.status(),
				"rpc_port": rpc_server.port(),
			}
		"editor.open_scene":
			return open_bulwark_file(str(params.get("path", "")))
		"editor.save_scene":
			return save_current_bulwark(str(params.get("path", "")))
		"editor.get_scene_tree":
			if root == null:
				return {"ok": false, "error": "No root"}
			return {"ok": true, "tree": _serialize_node(root, root)}
		"editor.get_selection":
			var names: Array = []
			for n in EditorInterface.get_selection().get_selected_nodes():
				names.append(n.name)
			return {
				"ok": true,
				"nodes": names,
				"selected_mesh": bmap_dock.selected_mesh if bmap_dock != null else -1,
				"selected_face": bmap_dock.selected_face if bmap_dock != null else -1,
			}
		"editor.set_selection":
			if params.has("nodes") and params["nodes"] is Array and root != null:
				var sel := EditorInterface.get_selection()
				sel.clear()
				for nm in params["nodes"]:
					var found := root.find_child(str(nm), true, false)
					if found != null:
						sel.add_node(found)
			if bmap_dock != null and (params.has("mesh") or params.has("face")):
				bmap_dock.select_face(int(params.get("mesh", bmap_dock.selected_mesh)),
						      int(params.get("face", bmap_dock.selected_face)))
			return {"ok": true}
		"editor.place_entity":
			var cls := str(params.get("classname", "info_notnull"))
			var qpos := Vector3.ZERO
			if params.get("origin") is Array and params["origin"].size() >= 3:
				var oa: Array = params["origin"]
				qpos = Vector3(float(oa[0]), float(oa[1]), float(oa[2]))
			var hit := {"point": Convert.point_from_quake(qpos), "normal": Vector3.UP}
			var ent := place_entity(cls, hit, str(params.get("name", "")))
			if ent == null:
				return {"ok": false, "error": "Could not place entity"}
			if params.get("angles") is Array and params["angles"].size() >= 3:
				var aa: Array = params["angles"]
				ent.global_basis = Convert.basis_from_angles(Vector3(float(aa[0]), float(aa[1]), float(aa[2])))
			if params.get("properties") is Dictionary:
				for k in params["properties"]:
					ent.set_key(str(k), str(params["properties"][k]))
			return {"ok": true, "name": ent.name, "classname": ent.classname}
		"editor.set_entity_key":
			if root == null:
				return {"ok": false, "error": "No root"}
			var target_node := root.find_child(str(params.get("name", "")), true, false)
			if target_node == null or not (target_node is EntityScript):
				return {"ok": false, "error": "Entity not found"}
			(target_node as EntityScript).set_key(str(params.get("key", "")), str(params.get("value", "")))
			return {"ok": true}
		"editor.delete_entity":
			if root == null:
				return {"ok": false, "error": "No root"}
			var del_node := root.find_child(str(params.get("name", "")), true, false)
			if del_node == null or del_node == root:
				return {"ok": false, "error": "Node not found"}
			del_node.get_parent().remove_child(del_node)
			del_node.queue_free()
			return {"ok": true}
		"editor.bmap_face_info":
			var mi: int = int(params.get("mesh", bmap_dock.selected_mesh if bmap_dock != null else -1))
			var fi: int = int(params.get("face", bmap_dock.selected_face if bmap_dock != null else -1))
			return bmap_dock.get_face_info(mi, fi)
		"editor.bmap_add_box":
			var op := params.duplicate()
			op["op"] = "add_box"
			return bmap_dock.apply_op(op)
		"editor.bmap_extrude_face":
			var op := params.duplicate()
			op["op"] = "extrude_face"
			return bmap_dock.apply_op(op)
		"editor.bmap_push_face":
			var op := params.duplicate()
			op["op"] = "push_face"
			return bmap_dock.apply_op(op)
		"editor.bmap_translate_face":
			var op := params.duplicate()
			op["op"] = "translate_face"
			return bmap_dock.apply_op(op)
		"editor.bmap_translate_mesh":
			var op := params.duplicate()
			op["op"] = "translate_mesh"
			return bmap_dock.apply_op(op)
		"editor.bmap_scale_face":
			var op := params.duplicate()
			op["op"] = "scale_face"
			return bmap_dock.apply_op(op)
		"editor.bmap_drag_handle":
			if params.has("mesh") or params.has("face"):
				bmap_dock.select_face(int(params.get("mesh", bmap_dock.selected_mesh)),
						      int(params.get("face", bmap_dock.selected_face)))
			return bmap_dock.drag_handle_by_quake_units(
				str(params.get("handle", "normal")),
				float(params.get("amount", 16.0)),
				int(params.get("v0", -1)),
				int(params.get("v1", -1)),
			)
		"editor.bmap_inset_face":
			var op := params.duplicate()
			op["op"] = "inset_face"
			return bmap_dock.apply_op(op)
		"editor.bmap_bevel_edge":
			var op := params.duplicate()
			op["op"] = "bevel_edge"
			return bmap_dock.apply_op(op)
		"editor.bmap_loop_cut":
			var op := params.duplicate()
			op["op"] = "loop_cut"
			return bmap_dock.apply_op(op)
		"editor.bmap_carve_box":
			var op := params.duplicate()
			op["op"] = "carve_box"
			return bmap_dock.apply_op(op)
		"editor.bmap_align_uv":
			var op := params.duplicate()
			op["op"] = "align_face_uv"
			return bmap_dock.apply_op(op)
		"editor.bmap_undo":
			return bmap_dock.undo()
		"editor.bmap_redo":
			return bmap_dock.redo()
		"editor.bmap_delete_mesh":
			if bmap_dock == null:
				return {"ok": false, "error": "BMap dock unavailable"}
			var del_idx: int = int(params.get("mesh", params.get("index", -1)))
			if del_idx >= 0:
				bmap_dock.selected_mesh = del_idx
			if bmap_dock.selected_mesh < 0:
				return {"ok": false, "error": "No brush selected"}
			bmap_dock.delete_selected_mesh()
			return {
				"ok": true,
				"bmap_meshes": bmap_dock.data.get("meshes", []).size(),
				"selected_mesh": bmap_dock.selected_mesh,
			}
		"editor.bmap_clear":
			if bmap_dock == null:
				return {"ok": false, "error": "BMap dock unavailable"}
			bmap_dock.clear_all_meshes()
			return {
				"ok": true,
				"bmap_meshes": bmap_dock.data.get("meshes", []).size(),
				"selected_mesh": bmap_dock.selected_mesh,
			}
		"editor.set_workspace":
			var ws_val = params.get("workspace", params.get("index", 0))
			var ws_idx: int = 0
			if typeof(ws_val) == TYPE_STRING:
				var s: String = str(ws_val).to_lower()
				if s == "animgraph":
					ws_idx = 1
				elif s == "particles":
					ws_idx = 2
				else:
					ws_idx = int(ws_val) if s.is_valid_int() else 0
			else:
				ws_idx = int(ws_val)
			_set_workspace(ws_idx)
			return {"ok": true, "workspace": active_workspace}
		"editor.new_scene_tab":
			_tab_counter += 1
			var tp: String = "res://_tab_%d.tscn" % _tab_counter
			_write_clean_tscn(tp)
			EditorInterface.open_scene_from_path(tp)
			var new_root := current_root()
			if bmap_dock != null:
				bmap_dock.bind_to_scene_root(new_root)
			return {
				"ok": true,
				"tab": tp,
				"entity_count": _count_entities(new_root) if new_root != null else 0,
				"bmap_meshes": bmap_dock.data.get("meshes", []).size() if bmap_dock != null else 0,
				"scene_root_children": _get_child_names(new_root),
			}
		"editor.model_inspect":
			var mpath: String = str(params.get("path", ""))
			var resolved_m: String = Paths.game_file(mpath) if not FileAccess.file_exists(mpath) else mpath
			return NativeBridge.load_model(resolved_m)
		"editor.animgraph_open":
			if animgraph_dock == null:
				return {"ok": false, "error": "AnimGraph dock unavailable"}
			_set_workspace(1)
			var mp: String = str(params.get("model_path", ""))
			var ap: String = str(params.get("animgraph_path", ""))
			if not mp.is_empty():
				return animgraph_dock.open_model(mp, ap)
			return animgraph_dock.open_animgraph(ap)
		"editor.animgraph_get":
			return animgraph_dock.get_state() if animgraph_dock != null else {"ok": false}
		"editor.animgraph_op":
			return animgraph_dock.apply_op(params) if animgraph_dock != null else {"ok": false}
		"editor.animgraph_set_param":
			if animgraph_dock == null:
				return {"ok": false}
			if params.get("params") is Dictionary:
				var pdict: Dictionary = params["params"]
				for k in pdict:
					animgraph_dock.live_params[str(k)] = float(pdict[k])
				return animgraph_dock.step_preview(float(params.get("dt", 0.0)), false)
			return animgraph_dock.set_param(str(params.get("name", "")), float(params.get("value", 0.0)))
		"editor.animgraph_trigger":
			return animgraph_dock.trigger(str(params.get("name", "")), float(params.get("dt", 0.05))) if animgraph_dock != null else {"ok": false}
		"editor.animgraph_step":
			return animgraph_dock.step_preview(float(params.get("dt", 0.05)), bool(params.get("reset", false))) if animgraph_dock != null else {"ok": false}
		"editor.animgraph_save":
			if animgraph_dock == null:
				return {"ok": false}
			var agr := animgraph_dock.save_animgraph(str(params.get("path", "")))
			if bool(agr.get("ok", false)) and hot_reload.auto_reload and hot_reload.connected:
				agr["hot_reload"] = hot_reload.reload_animgraph(animgraph_dock.model_path)
			return agr
		"editor.animgraph_undo":
			return animgraph_dock.undo() if animgraph_dock != null else {"ok": false}
		"editor.animgraph_redo":
			return animgraph_dock.redo() if animgraph_dock != null else {"ok": false}
		"editor.particle_open":
			if particle_dock == null:
				return {"ok": false, "error": "Particle dock unavailable"}
			_set_workspace(2)
			return particle_dock.open_particle_file(str(params.get("path", "")), str(params.get("effect", "")))
		"editor.particle_get":
			return particle_dock.get_state() if particle_dock != null else {"ok": false}
		"editor.particle_op":
			return particle_dock.apply_op(params) if particle_dock != null else {"ok": false}
		"editor.particle_step":
			return particle_dock.step_preview(float(params.get("time", -1.0)), float(params.get("dt", 0.05))) if particle_dock != null else {"ok": false}
		"editor.particle_save":
			if particle_dock == null:
				return {"ok": false}
			var pr := particle_dock.save_particles(str(params.get("path", "")))
			if bool(pr.get("ok", false)) and hot_reload.auto_reload and hot_reload.connected:
				pr["hot_reload"] = hot_reload.reload_particles(str(pr.get("effect", "")))
			return pr
		"editor.particle_undo":
			return particle_dock.undo() if particle_dock != null else {"ok": false}
		"editor.particle_redo":
			return particle_dock.redo() if particle_dock != null else {"ok": false}
		"editor.pcf_inspect":
			var ppath: String = str(params.get("path", ""))
			var rp: String = Paths.game_file(ppath) if not FileAccess.file_exists(ppath) else ppath
			return NativeBridge.pcf_inspect(rp)
		"editor.engine_connect":
			return hot_reload.configure(params)
		"editor.engine_rcon":
			return hot_reload.send_rcon(str(params.get("command", "status")))
		"editor.hot_reload":
			return trigger_hot_reload()
		"editor.sync_player_to_camera":
			return sync_player_to_camera()
		"editor.bake_world":
			return _bake_current()
		"editor.capture_screenshot":
			return _capture_screenshot(str(params.get("path", "")))
		"editor.quit":
			call_deferred("_deferred_quit")
			return {"ok": true}
	return {"ok": false, "error": "Unknown method: " + method}


func _deferred_quit() -> void:
	rpc_server.stop()
	get_tree().quit(0)


static func _serialize_node(n: Node, root: Node) -> Dictionary:
	var d := {"name": n.name}
	if n == root and n is SceneScript:
		d["kind"] = "scene"
		d["world"] = n.world
	elif n is EntityScript:
		d["classname"] = n.classname
		d["properties"] = n.properties
		var qpos := Convert.point_to_quake((n as Node3D).global_position)
		d["origin"] = [qpos.x, qpos.y, qpos.z]
	elif n is PrefabScript:
		d["prefab"] = n.prefab
	var children: Array = []
	for c in n.get_children():
		if c.has_meta(&"bulwark_ignore"):
			continue
		children.append(_serialize_node(c, root))
	d["children"] = children
	return d


static func _get_child_names(root: Node) -> Array:
	var out: Array = []
	if root == null or not is_instance_valid(root):
		return out
	for c in root.get_children(true):
		out.append(str(c.name))
	return out

func _capture_screenshot(out_path: String) -> Dictionary:
	if out_path.is_empty():
		return {"ok": false, "error": "Missing path"}
	var dir := out_path.get_base_dir()
	if not dir.is_empty():
		DirAccess.make_dir_recursive_absolute(dir)
	var img: Image = null
	var vp3d: SubViewport = null
	if active_workspace == 1 and animgraph_dock != null:
		vp3d = animgraph_dock.get_preview_viewport()
	elif active_workspace == 2 and particle_dock != null:
		vp3d = particle_dock.get_preview_viewport()
	else:
		vp3d = EditorInterface.get_editor_viewport_3d(0)
	if vp3d != null:
		vp3d.render_target_update_mode = SubViewport.UPDATE_ALWAYS
		var t3 := vp3d.get_texture()
		if t3 != null:
			img = t3.get_image()
	if img == null or img.is_empty():
		var base_vp := EditorInterface.get_base_control().get_viewport()
		if base_vp != null and base_vp.get_texture() != null:
			img = base_vp.get_texture().get_image()
	if img == null or img.is_empty():
		return {"ok": false, "error": "Viewport texture unavailable"}
	var err := img.save_png(out_path)
	return {"ok": err == OK, "path": out_path, "width": img.get_width(), "height": img.get_height()}
