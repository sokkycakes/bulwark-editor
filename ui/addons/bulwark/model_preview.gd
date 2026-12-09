@tool
class_name BulwarkModelPreview
extends RefCounted
## Builds Godot 3D preview meshes from Bulwark IQM and GoldSrc Studio .mdl models
## decoded natively via BulwarkNative (BWM_ReadModelJson).

const Convert := preload("convert.gd")
const NativeBridge := preload("bw_native_api.gd")
const Paths := preload("paths.gd")

static var _cache: Dictionary = {}


static func clear_cache() -> void:
	_cache.clear()


static func _make_material(tex_info: Dictionary) -> StandardMaterial3D:
	var mat := StandardMaterial3D.new()
	mat.roughness = 0.78
	mat.specular_mode = BaseMaterial3D.SPECULAR_SCHLICK_GGX
	var b64 := str(tex_info.get("rgba_b64", tex_info.get("rgba_base64", "")))
	var w := int(tex_info.get("width", 0))
	var h := int(tex_info.get("height", 0))
	if not b64.is_empty() and w > 0 and h > 0:
		var raw := Marshalls.base64_to_raw(b64)
		if raw.size() == w * h * 4:
			var img := Image.create_from_data(w, h, false, Image.FORMAT_RGBA8, raw)
			var tex := ImageTexture.create_from_image(img)
			mat.albedo_texture = tex
			if int(tex_info.get("flags", 0)) & 0x40:
				mat.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA_SCISSOR
				mat.alpha_scissor_threshold = 0.5
	else:
		mat.albedo_color = Color(0.76, 0.80, 0.86)
	return mat


static func build_preview(model_path: String) -> Node3D:
	if model_path.is_empty():
		return null
	var data: Dictionary = {}
	if _cache.has(model_path):
		data = _cache[model_path]
	else:
		var resolved := Paths.game_file(model_path)
		var res := NativeBridge.load_model(resolved if FileAccess.file_exists(resolved) else model_path)
		if not res.get("ok", false):
			return null
		data = res
		_cache[model_path] = data

	var pos: Array = data.get("verts", [])
	var nrm: Array = data.get("normals", [])
	var uvs: Array = data.get("uvs", [])
	var idx: Array = data.get("indices", [])
	var meshes: Array = data.get("meshes", [])
	var vcount := pos.size() / 3
	if vcount == 0 or idx.size() < 3 or meshes.is_empty():
		return null

	var g_verts: PackedVector3Array = []
	var g_norms: PackedVector3Array = []
	var g_uvs: PackedVector2Array = []
	g_verts.resize(vcount)
	g_norms.resize(vcount)
	g_uvs.resize(vcount)

	for i in vcount:
		var qp := Vector3(float(pos[i * 3 + 0]), float(pos[i * 3 + 1]), float(pos[i * 3 + 2]))
		g_verts[i] = Convert.point_from_quake(Convert.FACING * qp)
		var qn := Vector3(0, 0, 1)
		if i * 3 + 2 < nrm.size():
			qn = Vector3(float(nrm[i * 3 + 0]), float(nrm[i * 3 + 1]), float(nrm[i * 3 + 2]))
		var gn := (Convert.C.inverse() * (Convert.FACING.basis * qn)).normalized()
		if gn.length_squared() < 0.001:
			gn = Vector3.UP
		g_norms[i] = gn
		var u := float(uvs[i * 2 + 0]) if i * 2 + 1 < uvs.size() else 0.0
		var v := float(uvs[i * 2 + 1]) if i * 2 + 1 < uvs.size() else 0.0
		g_uvs[i] = Vector2(u, v)

	var textures: Array = data.get("textures", [])
	var materials: Array = []
	for t in textures:
		materials.append(_make_material(t if t is Dictionary else {}))

	var root := Node3D.new()
	root.name = "ModelPreview"
	root.set_meta(&"bulwark_ignore", true)

	for m in meshes:
		if not (m is Dictionary):
			continue
		var first_i := int(m.get("first_index", 0))
		var count_i := int(m.get("index_count", 0))
		if count_i < 3 or first_i + count_i > idx.size():
			continue

		var st := SurfaceTool.new()
		st.begin(Mesh.PRIMITIVE_TRIANGLES)

		# Flip winding from Quake CW to Godot CCW
		var t := first_i
		var end_i := first_i + count_i
		while t + 2 < end_i:
			var i0 := int(idx[t + 0])
			var i1 := int(idx[t + 2])
			var i2 := int(idx[t + 1])
			if i0 < vcount and i1 < vcount and i2 < vcount:
				for vi in [i0, i1, i2]:
					st.set_normal(g_norms[vi])
					st.set_uv(g_uvs[vi])
					st.add_vertex(g_verts[vi])
			t += 3

		var arr_mesh := st.commit()
		if arr_mesh == null:
			continue
		var mi := MeshInstance3D.new()
		mi.name = str(m.get("name", "mesh"))
		mi.mesh = arr_mesh
		var tidx := int(m.get("texture_index", -1))
		if tidx >= 0 and tidx < materials.size():
			mi.material_override = materials[tidx]
		else:
			var fallback := StandardMaterial3D.new()
			fallback.albedo_color = Color(0.72, 0.78, 0.86)
			mi.material_override = fallback
		mi.set_meta(&"bulwark_ignore", true)
		root.add_child(mi)

	return root
