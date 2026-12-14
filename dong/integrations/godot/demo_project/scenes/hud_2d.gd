extends Control

@onready var dong_hud: DongViewControl = $DongHud

var _devtools_visible: bool = false

func _ready() -> void:
	dong_hud.tsfg_event.connect(_on_tsfg_event)

func _unhandled_input(event: InputEvent) -> void:
	if event is InputEventKey and event.pressed and not event.echo:
		if event.keycode == KEY_F12:
			_devtools_visible = not _devtools_visible
			var stats: Dictionary = dong_hud.get_devtools_stats()
			print("[DongDevTools] stats=", stats)
		elif event.keycode == KEY_TAB:
			get_tree().change_scene_to_file("res://scenes/gallery_3d.tscn")

func _on_tsfg_event(event_name: String, payload: Variant) -> void:
	print("[DongHUD] tsfg_event: ", event_name, " payload=", payload)
	if event_name == "open_3d_gallery":
		get_tree().change_scene_to_file("res://scenes/gallery_3d.tscn")
