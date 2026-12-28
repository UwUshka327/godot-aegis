extends Node3D

@export var run_label: String = "aegis_suite"
@export var baseline_label: String = "baseline_suite"
@export var warmup_frames: int = 120
@export var measure_frames: int = 240
@export var pass_count: int = 5
@export var history_to_print: int = 3
@export var log_path: String = "user://aegis_bench_suite.csv"
@export var target_resolution: Vector2i = Vector2i(1280, 720)

const TESTS: Array[String] = [
	"static_shadows",
	"dynamic_lights",
	"spot_heavy",
	"alpha_overdraw",
	"physics_3d",
	"gdscript_hot_loop",
	"scene_tree_spawn",
]

const CSV_HEADER: String = "timestamp,label,test_id,renderer,mode,resolution,avg_ms,avg_fps,low_1pct_fps,render_cpu_ms,render_gpu_ms,physics_query_ms,draw_calls,objects"

var _vp_rid: RID
var _renderer_name: String = "unknown"
var _run_mode: String = "clean"
var _res_str: String = "1280x720"
var _history: Array[Dictionary] = []

var _test_idx: int = 0
var _pass_idx: int = 0
var _phase_frame: int = 0
var _physics_ticks: int = 0

var _stage_root: Node3D
var _camera: Camera3D

var _moving_meshes: Array[MeshInstance3D] = []
var _moving_anchors: PackedVector3Array = PackedVector3Array()
var _moving_phases: PackedFloat32Array = PackedFloat32Array()

var _omni_lights: Array[OmniLight3D] = []
var _omni_anchors: PackedVector3Array = PackedVector3Array()
var _omni_phases: PackedFloat32Array = PackedFloat32Array()

var _spot_lights: Array[SpotLight3D] = []
var _spot_anchors: PackedVector3Array = PackedVector3Array()
var _spot_phases: PackedFloat32Array = PackedFloat32Array()

var _alpha_layers: Array[MeshInstance3D] = []
var _alpha_base_y: PackedFloat32Array = PackedFloat32Array()

var _phys_bodies: Array[RigidBody3D] = []
var _ray_params: PhysicsRayQueryParameters3D

var _spawn_nodes: Array[Node3D] = []
var _script_sink: float = 0.0

var _frame_times_ms: PackedFloat64Array = PackedFloat64Array()
var _cpu_samples_ms: PackedFloat64Array = PackedFloat64Array()
var _gpu_samples_ms: PackedFloat64Array = PackedFloat64Array()
var _phys_query_samples_ms: PackedFloat64Array = PackedFloat64Array()

var _pass_means_ms: PackedFloat64Array = PackedFloat64Array()
var _pass_low1_fps: PackedFloat64Array = PackedFloat64Array()
var _pass_cpu_ms: PackedFloat64Array = PackedFloat64Array()
var _pass_gpu_ms: PackedFloat64Array = PackedFloat64Array()
var _pass_phys_ms: PackedFloat64Array = PackedFloat64Array()

var _draw_calls_sum: float = 0.0
var _objects_sum: float = 0.0
var _measured_frames_total: int = 0

func _ready() -> void:
	DisplayServer.window_set_vsync_mode(DisplayServer.VSYNC_DISABLED)
	Engine.max_fps = 0

	var win := get_window()
	win.mode = Window.MODE_WINDOWED
	win.content_scale_mode = Window.CONTENT_SCALE_MODE_DISABLED
	win.content_scale_factor = 1.0
	win.size = target_resolution
	var screen_rect := DisplayServer.screen_get_usable_rect(win.current_screen)
	win.position = screen_rect.position + (screen_rect.size - target_resolution) / 2

	_vp_rid = get_viewport().get_viewport_rid()
	RenderingServer.viewport_set_measure_render_time(_vp_rid, true)

	_renderer_name = str(ProjectSettings.get_setting("rendering/renderer/rendering_method", "unknown"))
	_run_mode = "debugger" if EngineDebugger.is_active() else "clean"
	var actual_res: Vector2i = get_viewport().get_visible_rect().size
	_res_str = "%dx%d" % [actual_res.x, actual_res.y]
	_history = _load_matching_history(_renderer_name, _run_mode, _res_str)

	_frame_times_ms.resize(measure_frames)

	print("[AEGIS SUITE] Start label=%s renderer=%s mode=%s res=%s tests=%d passes=%d frames=%d" % [
		run_label, _renderer_name, _run_mode, _res_str, TESTS.size(), pass_count, measure_frames
	])
	_begin_test(TESTS[0])

func _clear_stage() -> void:
	_moving_meshes.clear()
	_moving_anchors.clear()
	_moving_phases.clear()

	_omni_lights.clear()
	_omni_anchors.clear()
	_omni_phases.clear()

	_spot_lights.clear()
	_spot_anchors.clear()
	_spot_phases.clear()

	_alpha_layers.clear()
	_alpha_base_y.clear()

	_phys_bodies.clear()
	_ray_params = null

	_spawn_nodes.clear()
	_camera = null

	if _stage_root != null and is_instance_valid(_stage_root):
		remove_child(_stage_root)
		_stage_root.queue_free()
	_stage_root = null

func _begin_test(test_id: String) -> void:
	_clear_stage()

	_pass_idx = 0
	_phase_frame = 0
	_physics_ticks = 0
	_draw_calls_sum = 0.0
	_objects_sum = 0.0
	_measured_frames_total = 0

	_pass_means_ms.clear()
	_pass_low1_fps.clear()
	_pass_cpu_ms.clear()
	_pass_gpu_ms.clear()
	_pass_phys_ms.clear()

	_cpu_samples_ms.clear()
	_gpu_samples_ms.clear()
	_phys_query_samples_ms.clear()

	_stage_root = Node3D.new()
	_stage_root.name = "Stage_" + test_id
	add_child(_stage_root)

	_camera = Camera3D.new()
	_camera.position = Vector3(0.0, 18.0, 0.0)
	_camera.rotation.x = -0.22
	_stage_root.add_child(_camera)

	var rng := RandomNumberGenerator.new()
	rng.seed = 1337

	match test_id:
		"static_shadows":
			_build_static_shadows(rng)
		"dynamic_lights":
			_build_dynamic_lights(rng)
		"spot_heavy":
			_build_spot_heavy(rng)
		"alpha_overdraw":
			_build_alpha_overdraw(rng)
		"physics_3d":
			_build_physics_3d(rng)
		"gdscript_hot_loop":
			_build_minimal_light()
		"scene_tree_spawn":
			_build_minimal_light()

	print("[AEGIS SUITE] Running test %d/%d: %s" % [_test_idx + 1, TESTS.size(), test_id])

func _build_minimal_light() -> void:
	var sun := DirectionalLight3D.new()
	sun.rotation = Vector3(-0.8, 0.5, 0.0)
	sun.shadow_enabled = false
	_stage_root.add_child(sun)

func _build_static_shadows(rng: RandomNumberGenerator) -> void:
	var box_mesh := BoxMesh.new()
	for i in 6000:
		var mi := MeshInstance3D.new()
		mi.mesh = box_mesh
		mi.position = Vector3(
			rng.randf_range(-140.0, 140.0),
			rng.randf_range(-8.0, 12.0),
			rng.randf_range(-140.0, 140.0)
		)
		_stage_root.add_child(mi)

	var inv_omni: float = 1.0 / 60.0
	for i in 60:
		var light := OmniLight3D.new()
		light.shadow_enabled = true
		light.omni_range = 26.0
		light.light_energy = 1.6
		light.light_color = Color.from_hsv(float(i) * inv_omni, 0.72, 1.0)
		light.position = Vector3(
			rng.randf_range(-115.0, 115.0),
			rng.randf_range(3.0, 10.0),
			rng.randf_range(-115.0, 115.0)
		)
		_stage_root.add_child(light)

func _build_dynamic_lights(rng: RandomNumberGenerator) -> void:
	var box_mesh := BoxMesh.new()
	for i in 6000:
		var mi := MeshInstance3D.new()
		mi.mesh = box_mesh
		mi.position = Vector3(
			rng.randf_range(-140.0, 140.0),
			rng.randf_range(-8.0, 12.0),
			rng.randf_range(-140.0, 140.0)
		)
		_stage_root.add_child(mi)

	_moving_anchors.resize(400)
	_moving_phases.resize(400)
	for i in 400:
		var mi := MeshInstance3D.new()
		mi.mesh = box_mesh
		var anchor := Vector3(
			rng.randf_range(-110.0, 110.0),
			rng.randf_range(0.0, 10.0),
			rng.randf_range(-110.0, 110.0)
		)
		mi.position = anchor
		_stage_root.add_child(mi)
		_moving_meshes.append(mi)
		_moving_anchors[i] = anchor
		_moving_phases[i] = rng.randf_range(0.0, TAU)

	_omni_anchors.resize(60)
	_omni_phases.resize(60)
	var inv_omni: float = 1.0 / 60.0
	for i in 60:
		var light := OmniLight3D.new()
		light.shadow_enabled = true
		light.omni_range = 26.0
		light.light_energy = 1.6
		light.light_color = Color.from_hsv(float(i) * inv_omni, 0.78, 1.0)
		var anchor := Vector3(
			rng.randf_range(-115.0, 115.0),
			rng.randf_range(3.0, 10.0),
			rng.randf_range(-115.0, 115.0)
		)
		light.position = anchor
		_stage_root.add_child(light)
		_omni_lights.append(light)
		_omni_anchors[i] = anchor
		_omni_phases[i] = rng.randf_range(0.0, TAU)

	_spot_anchors.resize(16)
	_spot_phases.resize(16)
	var inv_spot: float = 1.0 / 16.0
	for i in 16:
		var spot := SpotLight3D.new()
		spot.shadow_enabled = true
		spot.spot_range = 34.0
		spot.spot_angle = 45.0
		spot.light_energy = 2.0
		spot.light_color = Color.from_hsv(fposmod(float(i) * inv_spot + 0.5, 1.0), 0.82, 1.0)
		var anchor := Vector3(
			rng.randf_range(-95.0, 95.0),
			11.0,
			rng.randf_range(-95.0, 95.0)
		)
		spot.position = anchor
		_stage_root.add_child(spot)
		_spot_lights.append(spot)
		_spot_anchors[i] = anchor
		_spot_phases[i] = rng.randf_range(0.0, TAU)

func _build_spot_heavy(rng: RandomNumberGenerator) -> void:
	var box_mesh := BoxMesh.new()
	for i in 4500:
		var mi := MeshInstance3D.new()
		mi.mesh = box_mesh
		mi.position = Vector3(
			rng.randf_range(-120.0, 120.0),
			rng.randf_range(-6.0, 10.0),
			rng.randf_range(-120.0, 120.0)
		)
		_stage_root.add_child(mi)

	var spot_count: int = 96
	_spot_anchors.resize(spot_count)
	_spot_phases.resize(spot_count)
	var inv_spot: float = 1.0 / float(spot_count)
	for i in spot_count:
		var spot := SpotLight3D.new()
		spot.shadow_enabled = true
		spot.spot_range = 34.0
		spot.spot_angle = 52.0
		spot.light_energy = 1.8
		spot.light_color = Color.from_hsv(float(i) * inv_spot, 0.80, 1.0)
		var anchor := Vector3(
			rng.randf_range(-105.0, 105.0),
			rng.randf_range(8.0, 15.0),
			rng.randf_range(-105.0, 105.0)
		)
		spot.position = anchor
		_stage_root.add_child(spot)
		_spot_lights.append(spot)
		_spot_anchors[i] = anchor
		_spot_phases[i] = rng.randf_range(0.0, TAU)

func _build_alpha_overdraw(rng: RandomNumberGenerator) -> void:
	_camera.position = Vector3(0.0, 10.0, 22.0)
	_camera.rotation = Vector3(-0.22, 0.0, 0.0)

	var sun := DirectionalLight3D.new()
	sun.rotation = Vector3(-0.85, 0.45, 0.0)
	sun.shadow_enabled = false
	_stage_root.add_child(sun)

	var quad := QuadMesh.new()
	quad.size = Vector2(28.0, 16.0)

	var layer_count: int = 48
	_alpha_base_y.resize(layer_count)
	for i in layer_count:
		var mat := StandardMaterial3D.new()
		mat.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
		mat.cull_mode = BaseMaterial3D.CULL_DISABLED
		var c := Color.from_hsv(float(i) / float(layer_count), 0.65, 0.95, 0.09)
		mat.albedo_color = c
		mat.roughness = 0.45

		var mi := MeshInstance3D.new()
		mi.mesh = quad
		mi.material_override = mat
		var z_pos: float = -24.0 + float(i) * 0.72
		var y_pos: float = 5.5 + rng.randf_range(-0.6, 0.6)
		mi.position = Vector3(rng.randf_range(-1.2, 1.2), y_pos, z_pos)
		_stage_root.add_child(mi)
		_alpha_layers.append(mi)
		_alpha_base_y[i] = y_pos

func _build_physics_3d(rng: RandomNumberGenerator) -> void:
	_camera.position = Vector3(0.0, 26.0, 34.0)
	_camera.rotation = Vector3(-0.58, 0.0, 0.0)

	var sun := DirectionalLight3D.new()
	sun.rotation = Vector3(-0.9, 0.5, 0.0)
	sun.shadow_enabled = false
	_stage_root.add_child(sun)

	var floor_body := StaticBody3D.new()
	var floor_shape := CollisionShape3D.new()
	var floor_box := BoxShape3D.new()
	floor_box.size = Vector3(46.0, 2.0, 46.0)
	floor_shape.shape = floor_box
	floor_body.add_child(floor_shape)
	floor_body.position = Vector3(0.0, -1.0, 0.0)
	_stage_root.add_child(floor_body)

	var wall_configs: Array[Array] = [
		[Vector3(0.0, 6.0, -23.0), Vector3(46.0, 14.0, 2.0)],
		[Vector3(0.0, 6.0, 23.0), Vector3(46.0, 14.0, 2.0)],
		[Vector3(-23.0, 6.0, 0.0), Vector3(2.0, 14.0, 46.0)],
		[Vector3(23.0, 6.0, 0.0), Vector3(2.0, 14.0, 46.0)],
	]
	for cfg in wall_configs:
		var wb := StaticBody3D.new()
		var ws := CollisionShape3D.new()
		var wbox := BoxShape3D.new()
		wbox.size = cfg[1]
		ws.shape = wbox
		wb.add_child(ws)
		wb.position = cfg[0]
		_stage_root.add_child(wb)

	var body_shape := BoxShape3D.new()
	body_shape.size = Vector3(1.1, 1.1, 1.1)
	var body_mesh := BoxMesh.new()
	body_mesh.size = Vector3(1.1, 1.1, 1.1)

	for i in 320:
		var rb := RigidBody3D.new()
		rb.can_sleep = false
		var cs := CollisionShape3D.new()
		cs.shape = body_shape
		rb.add_child(cs)
		var mi := MeshInstance3D.new()
		mi.mesh = body_mesh
		rb.add_child(mi)
		rb.position = Vector3(
			rng.randf_range(-17.0, 17.0),
			1.5 + float(i >> 5) * 1.6,
			rng.randf_range(-17.0, 17.0)
		)
		_stage_root.add_child(rb)
		_phys_bodies.append(rb)

	_ray_params = PhysicsRayQueryParameters3D.create(Vector3(0.0, 24.0, 0.0), Vector3(0.0, -2.0, 0.0))

func _run_gdscript_hot_loop(frame_seed: int) -> void:
	var arr := PackedFloat64Array()
	arr.resize(2048)
	var dict: Dictionary = {}
	var acc: float = float(frame_seed) * 0.001
	for i in 2048:
		var v: float = sin(acc + float(i) * 0.017) * cos(float(i) * 0.013)
		arr[i] = v
		if (i & 7) == 0:
			dict[i] = v * 1.25
	var vec := Vector3(1.0, 2.0, 3.0)
	for i in 2048:
		var idx: int = (i * 37 + frame_seed) & 2047
		var val: float = arr[idx]
		vec = vec.rotated(Vector3.UP, val * 0.01) + Vector3(val, -val, val * 0.5)
		if (i & 7) == 0 and dict.has(i):
			acc += float(dict[i])
		acc += vec.x * 0.0001
	_script_sink = acc

func _run_scene_tree_spawn(frame_seed: int) -> void:
	for n in _spawn_nodes:
		if is_instance_valid(n):
			_stage_root.remove_child(n)
			n.free()
	_spawn_nodes.clear()

	const SPAWN_COUNT: int = 240
	_spawn_nodes.resize(SPAWN_COUNT)
	for i in SPAWN_COUNT:
		var n := Node3D.new()
		var a: float = float(i + frame_seed) * 0.11
		n.position = Vector3(cos(a) * 12.0, sin(a * 0.7) * 4.0, sin(a) * 12.0)
		n.rotation = Vector3(a * 0.2, a * 0.3, 0.0)
		_stage_root.add_child(n)
		_spawn_nodes[i] = n

func _physics_process(_delta: float) -> void:
	if _test_idx >= TESTS.size():
		return
	if TESTS[_test_idx] != "physics_3d" or _ray_params == null:
		return

	_physics_ticks += 1
	if (_physics_ticks % 20) == 0:
		var count: int = _phys_bodies.size()
		for i in count:
			var rb: RigidBody3D = _phys_bodies[i]
			var ang: float = float(_physics_ticks + i * 17) * 0.13
			rb.apply_central_impulse(Vector3(cos(ang) * 4.2, 5.5, sin(ang) * 4.2))

	var space_state := get_world_3d().direct_space_state
	var t0: int = Time.get_ticks_usec()
	var hits: int = 0
	for i in 256:
		var gx: float = float((i & 15) - 8) * 2.3 + sin(float(_physics_ticks) * 0.05)
		var gz: float = float((i >> 4) - 8) * 2.3 + cos(float(_physics_ticks) * 0.05)
		_ray_params.from = Vector3(gx, 24.0, gz)
		_ray_params.to = Vector3(gx, -2.0, gz)
		if not space_state.intersect_ray(_ray_params).is_empty():
			hits += 1
	var query_ms: float = float(Time.get_ticks_usec() - t0) * 0.001
	_script_sink = float(hits)

	if _phase_frame > warmup_frames:
		_phys_query_samples_ms.append(query_ms)

func _update_stage(test_id: String, theta: float, frame_seed: int) -> void:
	match test_id:
		"static_shadows":
			_camera.rotation.y = theta
		"dynamic_lights":
			_camera.rotation.y = theta
			var hue_shift: float = theta / TAU
			var inv_omni: float = 1.0 / float(maxi(_omni_lights.size(), 1))
			for i in _omni_lights.size():
				var p: float = _omni_phases[i] + theta * 2.0
				var a: Vector3 = _omni_anchors[i]
				var light: OmniLight3D = _omni_lights[i]
				light.position = Vector3(a.x + cos(p) * 14.0, a.y + sin(p * 1.5) * 3.0, a.z + sin(p) * 14.0)
				light.omni_range = 22.0 + 6.0 * sin(p)
				light.light_color = Color.from_hsv(fposmod(float(i) * inv_omni + hue_shift, 1.0), 0.78, 1.0)
			var inv_spot: float = 1.0 / float(maxi(_spot_lights.size(), 1))
			for i in _spot_lights.size():
				var p: float = _spot_phases[i] + theta * 2.0
				var a: Vector3 = _spot_anchors[i]
				var spot: SpotLight3D = _spot_lights[i]
				spot.position = Vector3(a.x + sin(p) * 10.0, a.y, a.z + cos(p) * 10.0)
				spot.rotation = Vector3(-0.75 + 0.25 * sin(p), p, 0.0)
				spot.spot_angle = 52.0 + 24.0 * sin(p)
				spot.light_color = Color.from_hsv(fposmod(float(i) * inv_spot + 0.5 - hue_shift, 1.0), 0.82, 1.0)
			for i in _moving_meshes.size():
				var p: float = _moving_phases[i] + theta * 3.0
				var a: Vector3 = _moving_anchors[i]
				_moving_meshes[i].position = Vector3(a.x + cos(p) * 4.0, a.y + sin(p) * 2.5, a.z)
		"spot_heavy":
			_camera.rotation.y = theta
			for i in _spot_lights.size():
				var p: float = _spot_phases[i] + theta * 2.0
				var a: Vector3 = _spot_anchors[i]
				var spot: SpotLight3D = _spot_lights[i]
				spot.position = Vector3(a.x + cos(p) * 8.0, a.y, a.z + sin(p) * 8.0)
				spot.rotation = Vector3(-0.72 + 0.28 * cos(p), p, 0.0)
				spot.spot_angle = 52.0 + 24.0 * sin(p)
		"alpha_overdraw":
			_camera.rotation.y = sin(theta) * 0.14
			for i in _alpha_layers.size():
				var mi: MeshInstance3D = _alpha_layers[i]
				mi.position.y = _alpha_base_y[i] + sin(theta * 2.0 + float(i) * 0.25) * 0.8
		"physics_3d":
			_camera.position = Vector3(sin(theta) * 34.0, 26.0, cos(theta) * 34.0)
			_camera.look_at(Vector3(0.0, 3.0, 0.0), Vector3.UP)
		"gdscript_hot_loop":
			_run_gdscript_hot_loop(frame_seed)
		"scene_tree_spawn":
			_run_scene_tree_spawn(frame_seed)

func _process(delta: float) -> void:
	if _test_idx >= TESTS.size():
		return

	var test_id: String = TESTS[_test_idx]
	_phase_frame += 1

	if _phase_frame <= warmup_frames:
		var wt: float = (float(_phase_frame) / float(maxi(warmup_frames, 1))) * TAU
		_update_stage(test_id, wt, _phase_frame)
		return

	var sample_idx: int = _phase_frame - warmup_frames - 1
	if sample_idx < measure_frames:
		var t: float = (float(sample_idx) / float(measure_frames)) * TAU
		_update_stage(test_id, t, _pass_idx * measure_frames + sample_idx + 1)

		_frame_times_ms[sample_idx] = delta * 1000.0
		if (sample_idx % 30) == 0 or sample_idx == measure_frames - 1:
			_cpu_samples_ms.append(RenderingServer.viewport_get_measured_render_time_cpu(_vp_rid))
			_gpu_samples_ms.append(RenderingServer.viewport_get_measured_render_time_gpu(_vp_rid))
		_draw_calls_sum += Performance.get_monitor(Performance.RENDER_TOTAL_DRAW_CALLS_IN_FRAME)
		_objects_sum += Performance.get_monitor(Performance.RENDER_TOTAL_OBJECTS_IN_FRAME)
		_measured_frames_total += 1
		return

	_commit_pass(test_id)
	_pass_idx += 1
	if _pass_idx < pass_count:
		_phase_frame = warmup_frames
		_cpu_samples_ms.clear()
		_gpu_samples_ms.clear()
		_phys_query_samples_ms.clear()
		return

	_finish_current_test(test_id)
	_test_idx += 1
	if _test_idx < TESTS.size():
		_begin_test(TESTS[_test_idx])
	else:
		_clear_stage()
		print("[AEGIS SUITE] All %d tests completed -> %s" % [TESTS.size(), log_path])
		set_process(false)

func _mean(values: PackedFloat64Array) -> float:
	if values.is_empty():
		return 0.0
	var total: float = 0.0
	for v in values:
		total += v
	return total / float(values.size())

func _commit_pass(test_id: String) -> void:
	var pass_mean: float = _mean(_frame_times_ms)
	var sorted := _frame_times_ms.duplicate()
	sorted.sort()
	var p99_idx: int = clampi(int(ceil(float(measure_frames) * 0.99)) - 1, 0, measure_frames - 1)
	var pass_low1: float = 1000.0 / maxf(sorted[p99_idx], 0.0001)
	var pass_cpu: float = _mean(_cpu_samples_ms)
	var pass_gpu: float = _mean(_gpu_samples_ms)
	var pass_phys: float = _mean(_phys_query_samples_ms)

	_pass_means_ms.append(pass_mean)
	_pass_low1_fps.append(pass_low1)
	_pass_cpu_ms.append(pass_cpu)
	_pass_gpu_ms.append(pass_gpu)
	_pass_phys_ms.append(pass_phys)

	print("[AEGIS PASS] test=%s %d/%d | mean=%.3f ms (%.1f FPS) | 1%%low=%.1f | rCPU=%.2f | rGPU=%.2f | physQ=%.3f ms" % [
		test_id, _pass_idx + 1, pass_count, pass_mean, 1000.0 / maxf(pass_mean, 0.0001), pass_low1, pass_cpu, pass_gpu, pass_phys
	])

func _finish_current_test(test_id: String) -> void:
	var mean_ms: float = _mean(_pass_means_ms)
	var mean_fps: float = 1000.0 / maxf(mean_ms, 0.0001)
	var mean_low1: float = _mean(_pass_low1_fps)
	var mean_cpu: float = _mean(_pass_cpu_ms)
	var mean_gpu: float = _mean(_pass_gpu_ms)
	var mean_phys: float = _mean(_pass_phys_ms)
	var avg_draws: float = _draw_calls_sum / float(maxi(_measured_frames_total, 1))
	var avg_objs: float = _objects_sum / float(maxi(_measured_frames_total, 1))

	var past_same: Array[Dictionary] = []
	for row in _history:
		if row["test_id"] == test_id:
			past_same.append(row)

	var stamp: String = Time.get_datetime_string_from_system(false, true)
	_append_csv_row(stamp, test_id, mean_ms, mean_fps, mean_low1, mean_cpu, mean_gpu, mean_phys, avg_draws, avg_objs)

	print("[AEGIS TEST] test=%s label=%s | mean=%.4f ms (%.2f FPS) | 1%%low=%.2f | rCPU=%.3f | rGPU=%.3f | physQ=%.3f ms | draws=%.1f | objs=%.1f" % [
		test_id, run_label, mean_ms, mean_fps, mean_low1, mean_cpu, mean_gpu, mean_phys, avg_draws, avg_objs
	])

	if not past_same.is_empty():
		var prev_row: Dictionary = past_same[past_same.size() - 1]
		_print_diff(test_id, "vs prev", prev_row["label"], prev_row["avg_ms"], mean_ms)

		var hist_sum: float = 0.0
		for r in past_same:
			hist_sum += float(r["avg_ms"])
		var hist_mean: float = hist_sum / float(past_same.size())
		_print_diff(test_id, "vs history mean (%d)" % past_same.size(), "all_prev", hist_mean, mean_ms)

		for i in range(past_same.size() - 1, -1, -1):
			if past_same[i]["label"] == baseline_label:
				_print_diff(test_id, "vs baseline", baseline_label, past_same[i]["avg_ms"], mean_ms)
				break

		var from_idx: int = maxi(0, past_same.size() - history_to_print)
		for i in range(from_idx, past_same.size()):
			var r: Dictionary = past_same[i]
			print("  [hist %s #%d] %s | %s | mean=%.4f ms (%.2f FPS) | physQ=%.3f ms" % [
				test_id, i + 1, r["timestamp"], r["label"], r["avg_ms"], r["avg_fps"], r["physics_query_ms"]
			])
	else:
		print("[AEGIS DIFF] test=%s: first saved run for (%s | %s | %s)" % [test_id, _renderer_name, _run_mode, _res_str])

	_history.append({
		"timestamp": stamp,
		"label": run_label,
		"test_id": test_id,
		"renderer": _renderer_name,
		"mode": _run_mode,
		"resolution": _res_str,
		"avg_ms": mean_ms,
		"avg_fps": mean_fps,
		"physics_query_ms": mean_phys,
	})

func _print_diff(test_id: String, tag: String, ref_label: String, ref_ms: float, cur_ms: float) -> void:
	if ref_ms <= 0.0:
		return
	var diff_ms: float = cur_ms - ref_ms
	var pct: float = (absf(diff_ms) / ref_ms) * 100.0
	var verdict: String = "faster" if diff_ms < 0.0 else ("slower" if diff_ms > 0.0 else "same")
	print("[AEGIS DIFF] test=%s %s [%s]: %s by %.4f ms (%.2f%%)" % [test_id, tag, ref_label, verdict, absf(diff_ms), pct])

func _append_csv_row(stamp: String, test_id: String, mean_ms: float, mean_fps: float, mean_low1: float, mean_cpu: float, mean_gpu: float, mean_phys: float, avg_draws: float, avg_objs: float) -> void:
	var exists: bool = FileAccess.file_exists(log_path)
	var f := FileAccess.open(log_path, FileAccess.READ_WRITE if exists else FileAccess.WRITE)
	if f == null:
		push_error("Cannot open benchmark log: " + log_path)
		return
	if exists:
		f.seek_end()
	else:
		f.store_line(CSV_HEADER)
	f.store_line("%s,%s,%s,%s,%s,%s,%.4f,%.2f,%.2f,%.4f,%.4f,%.4f,%.1f,%.1f" % [
		stamp, run_label, test_id, _renderer_name, _run_mode, _res_str,
		mean_ms, mean_fps, mean_low1, mean_cpu, mean_gpu, mean_phys, avg_draws, avg_objs
	])
	f.close()

func _load_matching_history(target_renderer: String, target_mode: String, target_res: String) -> Array[Dictionary]:
	var out: Array[Dictionary] = []
	if not FileAccess.file_exists(log_path):
		return out
	var lines := FileAccess.get_file_as_string(log_path).strip_edges().split("\n")
	for i in range(1, lines.size()):
		var cols := lines[i].split(",")
		if cols.size() >= 14 and cols[3] == target_renderer and cols[4] == target_mode and cols[5] == target_res:
			out.append({
				"timestamp": cols[0],
				"label": cols[1],
				"test_id": cols[2],
				"renderer": cols[3],
				"mode": cols[4],
				"resolution": cols[5],
				"avg_ms": cols[6].to_float(),
				"avg_fps": cols[7].to_float(),
				"physics_query_ms": cols[11].to_float(),
			})
	return out
