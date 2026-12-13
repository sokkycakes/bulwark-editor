@tool
class_name BulwarkBMapGizmoHandles
extends RefCounted
## Builds and raycasts interactive 3D viewport gizmo handles for the selected
## .bmap face (Push/Pull Normal, Extrude Collar, Inset/Scale, Edge Midpoints,
## and Loop-Cut plane preview).

const Convert := preload("convert.gd")


static func _unshaded_mat(col: Color, alpha: float = 1.0) -> StandardMaterial3D:
	var m := StandardMaterial3D.new()
	m.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	m.no_depth_test = true
	m.render_priority = 10
	if alpha < 0.999:
		m.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
		col.a = alpha
	m.albedo_color = col
	return m


static func _qvec(v: Variant) -> Vector3:
	if v is Array and v.size() >= 3:
		return Vector3(float(v[0]), float(v[1]), float(v[2]))
	return Vector3.ZERO


static func _qdir_to_g(n_q: Vector3) -> Vector3:
	var g: Vector3 = Convert.C.inverse() * n_q
	if g.length_squared() < 1e-6:
		return Vector3.UP
	return g.normalized()


static func _add_box_handle(parent: Node3D, hname: String, pos_g: Vector3, size_m: float, mat: StandardMaterial3D) -> void:
	var mi := MeshInstance3D.new()
	mi.name = hname
	var bm := BoxMesh.new()
	bm.size = Vector3(size_m, size_m, size_m)
	mi.mesh = bm
	mi.position = pos_g
	mi.material_override = mat
	mi.set_meta(&"bulwark_ignore", true)
	mi.set_meta(&"fte_ignore", true)
	parent.add_child(mi)


static func build_handles(face_info: Dictionary, loop_cut: Dictionary = {}) -> Dictionary:
	var root := Node3D.new()
	root.name = "BMapHandles"
	root.set_meta(&"bulwark_ignore", true)
	root.set_meta(&"fte_ignore", true)

	var handles: Array = []
	if not bool(face_info.get("ok", false)):
		return {"node": root, "handles": handles}

	var qc := _qvec(face_info.get("centroid", [0, 0, 0]))
	var qn := _qvec(face_info.get("normal", [0, 0, 1]))
	var qt := _qvec(face_info.get("tangent", [1, 0, 0]))

	var cg := Convert.point_from_quake(qc)
	var ng := _qdir_to_g(qn)
	var tg := _qdir_to_g(qt)

	var stem_len: float = 0.75
	var tip_g := cg + ng * stem_len
	var ext_g := cg + ng * (stem_len * 0.52)
	var ins_g := cg + tg * 0.45

	# Draw normal stem + tangent stem lines
	var im := ImmediateMesh.new()
	im.surface_begin(Mesh.PRIMITIVE_LINES, _unshaded_mat(Color(0.25, 0.92, 1.0)))
	im.surface_add_vertex(cg)
	im.surface_add_vertex(tip_g)
	im.surface_end()
	im.surface_begin(Mesh.PRIMITIVE_LINES, _unshaded_mat(Color(1.0, 0.58, 0.15)))
	im.surface_add_vertex(cg)
	im.surface_add_vertex(ins_g)
	im.surface_end()
	var line_mi := MeshInstance3D.new()
	line_mi.name = "HandleStems"
	line_mi.mesh = im
	line_mi.set_meta(&"bulwark_ignore", true)
	line_mi.set_meta(&"fte_ignore", true)
	root.add_child(line_mi)

	# Normal push/pull tip handle
	_add_box_handle(root, "Handle_Normal", tip_g, 0.14, _unshaded_mat(Color(0.2, 0.95, 1.0)))
	handles.append({
		"type": "normal",
		"pos_g": tip_g,
		"axis_origin_g": cg,
		"axis_g": ng,
		"radius": 0.16,
		"v0": -1,
		"v1": -1,
		"q_centroid": qc,
		"q_normal": qn,
	})

	# Extrude collar handle
	_add_box_handle(root, "Handle_Extrude", ext_g, 0.11, _unshaded_mat(Color(1.0, 0.85, 0.15)))
	handles.append({
		"type": "extrude",
		"pos_g": ext_g,
		"axis_origin_g": cg,
		"axis_g": ng,
		"radius": 0.14,
		"v0": -1,
		"v1": -1,
		"q_centroid": qc,
		"q_normal": qn,
	})

	# Scale / Inset handle
	_add_box_handle(root, "Handle_Inset", ins_g, 0.11, _unshaded_mat(Color(1.0, 0.52, 0.12)))
	handles.append({
		"type": "inset",
		"pos_g": ins_g,
		"axis_origin_g": cg,
		"axis_g": tg,
		"radius": 0.14,
		"v0": -1,
		"v1": -1,
		"q_centroid": qc,
		"q_normal": qt,
	})

	# Edge midpoint bevel handles
	var edges: Array = face_info.get("edges", [])
	var edge_mat := _unshaded_mat(Color(0.95, 0.95, 0.25))
	for ei in edges.size():
		var e: Variant = edges[ei]
		if not (e is Dictionary):
			continue
		var ed: Dictionary = e
		var mid_q := _qvec(ed.get("mid", [0, 0, 0]))
		var mid_g := Convert.point_from_quake(mid_q)
		var ev0 := int(ed.get("v0", -1))
		var ev1 := int(ed.get("v1", -1))
		_add_box_handle(root, "Handle_Edge_%d" % ei, mid_g, 0.08, edge_mat)
		handles.append({
			"type": "edge",
			"pos_g": mid_g,
			"axis_origin_g": mid_g,
			"axis_g": ng,
			"radius": 0.11,
			"v0": ev0,
			"v1": ev1,
			"edge_idx": ei,
			"q_centroid": mid_q,
			"q_normal": qn,
		})

	# Optional live loop-cut preview quad
	if bool(loop_cut.get("enabled", false)) and face_info.get("bounds") is Dictionary:
		var bounds: Dictionary = face_info["bounds"]
		var qmin := _qvec(bounds.get("mins", [-64, -64, 0]))
		var qmax := _qvec(bounds.get("maxs", [64, 64, 64]))
		var axis := clampi(int(loop_cut.get("axis", 2)), 0, 2)
		var coord := float(loop_cut.get("coord", 0.0))
		var pad := 4.0
		var qp: Array = []
		if axis == 0:
			qp = [
				Vector3(coord, qmin.y - pad, qmin.z - pad),
				Vector3(coord, qmax.y + pad, qmin.z - pad),
				Vector3(coord, qmax.y + pad, qmax.z + pad),
				Vector3(coord, qmin.y - pad, qmax.z + pad),
			]
		elif axis == 1:
			qp = [
				Vector3(qmin.x - pad, coord, qmin.z - pad),
				Vector3(qmax.x + pad, coord, qmin.z - pad),
				Vector3(qmax.x + pad, coord, qmax.z + pad),
				Vector3(qmin.x - pad, coord, qmax.z + pad),
			]
		else:
			qp = [
				Vector3(qmin.x - pad, qmin.y - pad, coord),
				Vector3(qmax.x + pad, qmin.y - pad, coord),
				Vector3(qmax.x + pad, qmax.y + pad, coord),
				Vector3(qmin.x - pad, qmax.y + pad, coord),
			]

		var gp := PackedVector3Array()
		for pt in qp:
			gp.append(Convert.point_from_quake(pt))

		var st := SurfaceTool.new()
		st.begin(Mesh.PRIMITIVE_TRIANGLES)
		for idx in [0, 1, 2, 0, 2, 3, 0, 2, 1, 0, 3, 2]:
			st.add_vertex(gp[idx])
		var qmesh := st.commit()
		if qmesh != null:
			var lmi := MeshInstance3D.new()
			lmi.name = "LoopCutPreviewPlane"
			lmi.mesh = qmesh
			var pm := _unshaded_mat(Color(0.2, 0.9, 1.0), 0.28)
			pm.cull_mode = BaseMaterial3D.CULL_DISABLED
			lmi.material_override = pm
			lmi.set_meta(&"bulwark_ignore", true)
			lmi.set_meta(&"fte_ignore", true)
			root.add_child(lmi)

	return {"node": root, "handles": handles}


static func raycast_handles(handles: Array, from: Vector3, dir: Vector3) -> Dictionary:
	var best := {"hit": false, "t": 1e20}
	var ndir := dir.normalized()
	for h in handles:
		if not (h is Dictionary):
			continue
		var hd: Dictionary = h
		var center: Vector3 = hd["pos_g"]
		var rad: float = float(hd.get("radius", 0.14))
		var oc := center - from
		var t_proj := oc.dot(ndir)
		if t_proj <= 0.0:
			continue
		var closest := from + ndir * t_proj
		if closest.distance_to(center) <= rad and t_proj < float(best["t"]):
			best = hd.duplicate()
			best["hit"] = true
			best["t"] = t_proj
	return best


static func project_ray_onto_axis(ray_from: Vector3, ray_dir: Vector3, axis_origin: Vector3, axis_dir: Vector3) -> float:
	var d := axis_dir.normalized()
	var u := ray_dir.normalized()
	var w := axis_origin - ray_from
	var b := d.dot(u)
	var denom := 1.0 - b * b
	if absf(denom) < 1e-5:
		return 0.0
	var d_dot_w := d.dot(w)
	var u_dot_w := u.dot(w)
	return (b * u_dot_w - d_dot_w) / denom
