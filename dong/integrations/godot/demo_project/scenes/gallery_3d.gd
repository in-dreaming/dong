extends Node3D

@onready var primary_terminal: DongScreen3D = $PrimaryTerminal
@onready var secondary_terminal: DongScreen3D = $SecondaryTerminal

func _ready() -> void:
	primary_terminal.tsfg_event.connect(_on_terminal_event.bind("primary"))
	secondary_terminal.tsfg_event.connect(_on_terminal_event.bind("secondary"))

	# Demonstrate multi-view shared tsfg ScriptEngine across two 3D screens
	secondary_terminal.share_script_from_screen(primary_terminal, "secondary_terminal")

func _unhandled_input(event: InputEvent) -> void:
	if event is InputEventKey and event.pressed and not event.echo:
		if event.keycode == KEY_TAB:
			get_tree().change_scene_to_file("res://scenes/hud_2d.tscn")
		elif event.keycode == KEY_F12:
			print("[Dong3D Primary] stats=", primary_terminal.get_devtools_stats())
			print("[Dong3D Secondary] stats=", secondary_terminal.get_devtools_stats())

func _on_terminal_event(event_name: String, payload: Variant, source_name: String) -> void:
	print("[Dong3D:", source_name, "] tsfg_event=", event_name, " payload=", payload)
