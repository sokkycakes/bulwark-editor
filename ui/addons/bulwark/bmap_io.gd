@tool
class_name BulwarkBMapIO
extends RefCounted
## Helper for loading, saving, mutating (.bmap Hammer 5 ops), and rendering live
## 3D previews + raycast face picking for .bmap editable world geometry.

const Convert := preload("convert.gd")
const NativeBridge := preload("bw_native_api.gd")
const WorldPreview := preload("world_preview.gd")


static func empty_bmap() -> Dictionary:
	return {
		"version": 1,
		"ambient": [0.12, 0.12, 0.14],
		"skyname": "sky1",
		"meshes": [],
		"lights": [],
	}


static func load_bmap(path: String) -> Dictionary:
	if path.is_empty() or not FileAccess.file_exists(path):
		return {}
	var txt := FileAccess.get_file_as_string(path)
	var parsed: Variant = JSON.parse_string(txt)
	if parsed is Dictionary:
		return parsed
	return {}


static func save_bmap(path: String, data: Dictionary) -> bool:
	if path.is_empty():
		return false
	var dir := path.get_base_dir()
	if not dir.is_empty():
		DirAccess.make_dir_recursive_absolute(dir)
	var f := FileAccess.open(path, FileAccess.WRITE)
	if f == null:
		return false
	f.store_string(JSON.stringify(data, "\t") + "\n")
	return true


static func run_op(data: Dictionary, op: Dictionary) -> Dictionary:
	var res := NativeBridge.bmap_op(JSON.stringify(data), op)
	return res


static func _face_normal_q(verts: Array, idx_list: Array) -> Vector3:
	if idx_list.size() < 3:
		return Vector3(0, 0, 1)
	var p0 := _qvec(verts[int(idx_list[0])])
	var p1 := _qvec(verts[int(idx_list[1])])
	var p2 := _qvec(verts[int(idx_list[2])])
	# CW outward normal: (p2 - p0) x (p1 - p0)
	var n := (p2 - p0).cross(p1 - p0)
	var l := n.length()
	if l < 1e-6:
		return Vector3(0, 0, 1)
	return n / l


static func _qvec(v: Variant) -> Vector3:
	if v is Array and v.size() >= 3:
		return Vector3(float(v[0]), float(v[1]), float(v[2]))
	return Vector3.ZERO


static func _eval_world_uv(p: Vector3, n: Vector3, f: Dictionary) -> Vector2:
	var ax := absf(n.x)
	var ay := absf(n.y)
	var az := absf(n.z)
	var u := p.x
	var v := -p.y
	if ax >= ay and ax >= az:
		u = p.y
		v = -p.z
	elif ay >= ax and ay >= az:
		u = p.x
		v = -p.z
	var sc: Array = f.get("uv_scale", [1.0, 1.0])
	var of: Array = f.get("uv_offset", [0.0, 0.0])
	var su := float(sc[0]) if sc.size() > 0 and absf(float(sc[0])) > 1e-5 else 1.0
	var sv := float(sc[1]) if sc.size() > 1 and absf(float(sc[1])) > 1e-5 else 1.0
	var ou := float(of[0]) if of.size() > 0 else 0.0
	var ov := float(of[1]) if of.size() > 1 else 0.0
	var rot := deg_to_rad(float(f.get("uv_rot", 0.0)))
	u /= 64.0
	v /= 64.0
	var cr := cos(rot)
	var sr := sin(rot)
	var ru := u * cr - v * sr
	var rv := u * sr + v * cr
	return Vector2(ru / su + ou / 64.0, rv / sv + ov / 64.0)


static func _palette_color(mat_name: String) -> Color:
	var h := hash(mat_name)
	var r := 0.38 + float(h & 0x3F) / 140.0
	var g := 0.42 + float((h >> 6) & 0x3F) / 140.0
	var b := 0.45 + float((h >> 12) & 0x3F) / 140.0
	if mat_name.containsn("trim") or mat_name.containsn("metal"):
		return Color(0.55, 0.62, 0.68)
	if mat_name.containsn("brick"):
		return Color(0.68, 0.36, 0.30)
	if mat_name.containsn("crate"):
		return Color(0.66, 0.50, 0.30)
	return Color(r, g, b)


## Builds a Node3D containing MeshInstance3D previews for every mesh in bmap.
## Returns { "node": Node3D, "tri_map": [ {mesh_idx, face_idx, p0, p1, p2}, ... ] }.
static func build_preview(data: Dictionary, sel_mesh: int = -1, sel_face: int = -1) -> Dictionary:
	var root := Node3D.new()
	root.name = "BMapPreview"
	root.set_meta(&"bulwark_ignore", true)
	root.set_meta(&"fte_ignore", true)

	var tri_map: Array = []
	var meshes: Array = data.get("meshes", [])
	var tools: Dictionary = {}

	for mi in meshes.size():
		var m: Dictionary = meshes[mi]
		var verts: Array = m.get("verts", [])
		var faces: Array = m.get("faces", [])
		for fi in faces.size():
			var f: Dictionary = faces[fi]
			var idx: Array = f.get("verts", [])
			if idx.size() < 3:
				continue
			var mat_name := str(f.get("material", "concrete"))
			if mat_name == "sky" or mat_name == "nodraw":
				continue
			var key := mat_name + ("#SEL" if (mi == sel_mesh and fi == sel_face) else "")
			if not tools.has(key):
				var st := SurfaceTool.new()
				st.begin(Mesh.PRIMITIVE_TRIANGLES)
				tools[key] = {"st": st, "material": mat_name, "selected": (mi == sel_mesh and fi == sel_face)}
			var st: SurfaceTool = tools[key]["st"]
			var qn := _face_normal_q(verts, idx)
			var gn := (Convert.C.inverse() * qn).normalized()
			if gn.length_squared() < 0.001:
				gn = Vector3.UP

			var v_g: Array = []
			var v_uv: Array = []
			var manual_uvs: Array = f.get("uvs", [])
			var use_manual := bool(f.get("manual_uv", false)) and manual_uvs.size() == idx.size()
			for k in idx.size():
				var qp := _qvec(verts[int(idx[k])])
				v_g.append(Convert.point_from_quake(qp))
				if use_manual:
					var uv_a: Array = manual_uvs[k]
					v_uv.append(Vector2(float(uv_a[0]), float(uv_a[1])))
				else:
					v_uv.append(_eval_world_uv(qp, qn, f))

			# Triangle fan from v[0], flipped for Godot CCW winding: (0, k+1, k)
			for k in range(1, idx.size() - 1):
				var p0: Vector3 = v_g[0]
				var p1: Vector3 = v_g[k + 1]
				var p2: Vector3 = v_g[k]
				for tri_i in [0, k + 1, k]:
					st.set_normal(gn)
					st.set_uv(v_uv[tri_i])
					st.add_vertex(v_g[tri_i])
				tri_map.append({"mesh": mi, "face": fi, "p0": p0, "p1": p1, "p2": p2})

	for key in tools:
		var entry: Dictionary = tools[key]
		var st: SurfaceTool = entry["st"]
		var mesh := st.commit()
		if mesh == null:
			continue
		var inst := MeshInstance3D.new()
		inst.name = "BMap_" + str(key).replace("#", "_")
		inst.mesh = mesh
		inst.set_meta(&"bulwark_ignore", true)
		inst.set_meta(&"fte_ignore", true)
		var std := WorldPreview.material_for(entry["material"])
		if std.albedo_texture == null:
			std.albedo_color = _palette_color(entry["material"])
		if entry["selected"]:
			std = std.duplicate()
			std.albedo_color = std.albedo_color.lerp(Color(1.0, 0.65, 0.2), 0.45)
			std.emission_enabled = true
			std.emission = Color(0.85, 0.45, 0.1)
			std.emission_energy_multiplier = 0.25
		inst.material_override = std
		root.add_child(inst)

	return {"node": root, "tri_map": tri_map}


static func raycast_face(tri_map: Array, from: Vector3, dir: Vector3) -> Dictionary:
	var best := {"t": 1e20, "mesh": -1, "face": -1, "point": Vector3.ZERO}
	for tri in tri_map:
		var hit: Variant = Geometry3D.ray_intersects_triangle(from, dir, tri["p0"], tri["p1"], tri["p2"])
		if hit == null:
			hit = Geometry3D.ray_intersects_triangle(from, dir, tri["p0"], tri["p2"], tri["p1"])
		if hit is Vector3:
			var t: float = ((hit as Vector3) - from).dot(dir)
			if t > 0.0 and t < float(best["t"]):
				best = {"t": t, "mesh": tri["mesh"], "face": tri["face"], "point": hit}
	return best
