"""Builds the three test levels of the UnrealToolkit test project, lists them for cooking and makes their chunk labels.

  /Game/Maps/Lvl_Test01  start-up level: a floor, a sun, the echo actor, and one cube mesh placed 225 times as separate
                         static-mesh actors (the bt-optimize Unreal pass later merges them into instances)
  /Game/Maps/Lvl_Test02  a green floor at sunset with a ring of spheres around a column, and the echo actor
  /Game/Maps/Lvl_Test03  a purple floor in blue light and fog with a spiral tower of cones, and the echo actor

Chunks (Primary Asset Labels in /Game/Chunks): chunk 0 is the start-up download (level 1 and everything it shares, such as
the base material), chunks 1 and 2 hold levels 2 and 3 and are "late" on the Wasm platform (downloaded after the game
is ready). The higher priority keeps shared assets in the earlier chunk, so nothing is copied into two chunks.

Running it again rebuilds the levels in place. Run headless (the editor module must be compiled first):
  UnrealEditor-Cmd <abs>/TestProject.uproject -run=pythonscript -script=<abs>/Scripts/build_test_levels.py \\
      -EnablePlugins=PythonScriptPlugin,EditorScriptingUtilities -unattended -nosplash -nullrhi
"""
import math
import os

import unreal

BASE_MATERIAL_FOLDER = "/Game/Materials"
BASE_MATERIAL_NAME = "M_TestColor"
CHUNK_LABEL_FOLDER = "/Game/Chunks"
ECHO_ACTOR_CLASS_PATH = "/Script/TestProject.WebMessageEchoActor"

CUBE_MESH_PATH = "/Engine/BasicShapes/Cube.Cube"
SPHERE_MESH_PATH = "/Engine/BasicShapes/Sphere.Sphere"
CYLINDER_MESH_PATH = "/Engine/BasicShapes/Cylinder.Cylinder"
CONE_MESH_PATH = "/Engine/BasicShapes/Cone.Cone"
PLANE_MESH_PATH = "/Engine/BasicShapes/Plane.Plane"

FLOOR_SCALE = 40.0                # the engine plane is 1 m wide, so the floor is 40 m wide
REPEATED_PROP_GRID_SIDE = 15      # 15 x 15 = 225 separate cube actors in level 1 (at least 200 are required)
REPEATED_PROP_SPACING = 200.0     # centimetres between cube centres
RING_SPHERE_COUNT = 24
RING_RADIUS = 1200.0
TOWER_CONE_COUNT = 30

LEVELS = [
    # map path,               folder of its own assets,  chunk, priority, label name
    ("/Game/Maps/Lvl_Test01", "/Game/Levels/Level01", 0, 10, "PAL_Level1"),
    ("/Game/Maps/Lvl_Test02", "/Game/Levels/Level02", 1, 5, "PAL_Level2"),
    ("/Game/Maps/Lvl_Test03", "/Game/Levels/Level03", 2, 1, "PAL_Level3"),
]

asset_tools = unreal.AssetToolsHelpers.get_asset_tools()
editor_assets = unreal.EditorAssetLibrary
material_editing = unreal.MaterialEditingLibrary
level_editor = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
actor_editor = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)


def log_step(message):
    """Writes one progress line the run's log can be searched for."""
    unreal.log(f"TESTLEVELS {message}")


def load_or_create_asset(name, folder, asset_class, factory):
    """Returns the asset folder/name, creating it with factory when it does not exist yet."""
    path = f"{folder}/{name}"
    if editor_assets.does_asset_exist(path):
        return editor_assets.load_asset(path)
    return asset_tools.create_asset(name, folder, asset_class, factory)


def build_base_material():
    """Makes the one opaque material every level uses, with Color and Roughness parameters for its instances."""
    material = load_or_create_asset(BASE_MATERIAL_NAME, BASE_MATERIAL_FOLDER, unreal.Material, unreal.MaterialFactoryNew())
    material_editing.delete_all_material_expressions(material)
    color = material_editing.create_material_expression(material, unreal.MaterialExpressionVectorParameter, -400, 0)
    color.set_editor_property("parameter_name", "Color")
    color.set_editor_property("default_value", unreal.LinearColor(0.5, 0.5, 0.5, 1.0))
    material_editing.connect_material_property(color, "", unreal.MaterialProperty.MP_BASE_COLOR)
    roughness = material_editing.create_material_expression(material, unreal.MaterialExpressionScalarParameter, -400, 250)
    roughness.set_editor_property("parameter_name", "Roughness")
    roughness.set_editor_property("default_value", 0.6)
    material_editing.connect_material_property(roughness, "", unreal.MaterialProperty.MP_ROUGHNESS)
    try:
        material_editing.recompile_material(material)
    except RuntimeError as error:
        # A -nullrhi run has no renderer to compile shaders with; the saved graph compiles on first load and at cook
        log_step(f"note {BASE_MATERIAL_NAME} saved without compiling ({error})")
    editor_assets.save_loaded_asset(material, only_if_is_dirty=False)
    return material


def build_material_instance(name, folder, base_material, color, roughness=0.6):
    """Makes (or updates) a colour instance of the base material in folder."""
    instance = load_or_create_asset(name, folder, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
    material_editing.set_material_instance_parent(instance, base_material)
    material_editing.set_material_instance_vector_parameter_value(instance, "Color", unreal.LinearColor(color[0], color[1], color[2], 1.0))
    material_editing.set_material_instance_scalar_parameter_value(instance, "Roughness", roughness)
    material_editing.update_material_instance(instance)
    editor_assets.save_loaded_asset(instance, only_if_is_dirty=False)
    return instance


def open_empty_level(map_path):
    """Opens map_path with no actors in it: an existing level is cleared, a missing one is created."""
    if editor_assets.does_asset_exist(map_path):
        level_editor.load_level(map_path)
        for actor in actor_editor.get_all_level_actors():
            actor_editor.destroy_actor(actor)
        return
    if not level_editor.new_level(map_path):
        raise RuntimeError(f"could not create {map_path}")


def spawn_mesh(label, mesh, material, location, scale, rotation=None):
    """Places one static-mesh actor."""
    actor = actor_editor.spawn_actor_from_class(unreal.StaticMeshActor, location, rotation or unreal.Rotator())
    actor.set_actor_label(label)
    actor.set_actor_scale3d(scale)
    component = actor.static_mesh_component
    component.set_static_mesh(mesh)
    component.set_material(0, material)
    return actor


def spawn_environment(sun_color, sun_pitch, sun_yaw, sun_intensity):
    """Places the sun (a directional light) and a sky light.

    No SkyAtmosphere: the web tiers (mobile renderers) draw it only through a sky mesh with an IsSky material, and without
    one they print an on-screen warning over the game. The height fog gives each level its sky colour instead, and the sky
    light captures the scene once at load (a real-time capture would need the atmosphere).
    """
    sun = actor_editor.spawn_actor_from_class(unreal.DirectionalLight, unreal.Vector(0, 0, 1000), unreal.Rotator(pitch=sun_pitch, yaw=sun_yaw, roll=0))
    sun.set_actor_label("Sun")
    sun_component = sun.light_component
    sun_component.set_intensity(sun_intensity)
    sun_component.set_light_color(unreal.LinearColor(sun_color[0], sun_color[1], sun_color[2], 1.0))
    sky_light = actor_editor.spawn_actor_from_class(unreal.SkyLight, unreal.Vector(0, 0, 600))
    sky_light.set_actor_label("SkyLight")
    # Captured once at load, not in real time: a real-time capture needs a SkyAtmosphere, volumetric clouds or an IsSky mesh
    sky_light.light_component.set_editor_property("real_time_capture", False)


def spawn_fog(density, inscattering_color):
    """Places height fog, which also gives the horizon a colour instead of the dark ground below the sky."""
    fog = actor_editor.spawn_actor_from_class(unreal.ExponentialHeightFog, unreal.Vector(0, 0, 0))
    fog.set_actor_label("Fog")
    fog_component = fog.get_component_by_class(unreal.ExponentialHeightFogComponent)
    fog_component.set_fog_density(density)
    fog_component.set_fog_inscattering_color(unreal.LinearColor(inscattering_color[0], inscattering_color[1], inscattering_color[2], 1.0))


def spawn_camera_and_start(location, pitch, yaw):
    """Places the view the player gets (a camera that takes player 0) and a player start beside it."""
    camera = actor_editor.spawn_actor_from_class(unreal.CameraActor, location, unreal.Rotator(pitch=pitch, yaw=yaw, roll=0))
    camera.set_actor_label("ViewCamera")
    camera.set_editor_property("auto_activate_for_player", unreal.AutoReceiveInput.PLAYER0)
    # A CameraActor constrains its view to 16:9 by default, which letterboxes the game inside any other page or frame size
    camera.camera_component.set_editor_property("constrain_aspect_ratio", False)
    player_start = actor_editor.spawn_actor_from_class(unreal.PlayerStart, location + unreal.Vector(0, 0, -200), unreal.Rotator(pitch=0, yaw=yaw, roll=0))
    player_start.set_actor_label("PlayerStart")


def spawn_echo_actor(echo_class):
    """Places the bridge's echo actor."""
    echo = actor_editor.spawn_actor_from_class(echo_class, unreal.Vector(0, 0, 100))
    echo.set_actor_label("WebMessageEcho")


def spawn_floor(material):
    """Places the 40 m floor."""
    plane = editor_assets.load_asset(PLANE_MESH_PATH)
    spawn_mesh("Floor", plane, material, unreal.Vector(0, 0, 0), unreal.Vector(FLOOR_SCALE, FLOOR_SCALE, 1.0))


def build_level_one(base_material, echo_class):
    """Level 1: slate floor, warm noon sun in blue haze, 225 orange cubes in a grid whose heights ripple outwards."""
    folder = LEVELS[0][1]
    floor_material = build_material_instance("MI_Level01_Floor", folder, base_material, (0.10, 0.14, 0.22), 0.8)
    prop_material = build_material_instance("MI_Level01_Prop", folder, base_material, (0.90, 0.42, 0.08), 0.45)
    open_empty_level(LEVELS[0][0])
    spawn_floor(floor_material)
    cube = editor_assets.load_asset(CUBE_MESH_PATH)
    half_grid = (REPEATED_PROP_GRID_SIDE - 1) / 2.0
    for row in range(REPEATED_PROP_GRID_SIDE):
        for column in range(REPEATED_PROP_GRID_SIDE):
            x = (column - half_grid) * REPEATED_PROP_SPACING
            y = (row - half_grid) * REPEATED_PROP_SPACING
            distance_from_centre = math.hypot(column - half_grid, row - half_grid)
            height_scale = 0.5 + 0.9 * (0.5 + 0.5 * math.cos(distance_from_centre * 0.9))
            index = row * REPEATED_PROP_GRID_SIDE + column
            spawn_mesh(f"RepeatedCube_{index:03d}", cube, prop_material, unreal.Vector(x, y, 50.0 * height_scale), unreal.Vector(0.6, 0.6, height_scale))
    spawn_environment((1.0, 0.95, 0.88), -50.0, 30.0, 8.0)
    spawn_fog(0.04, (0.45, 0.60, 0.85))
    spawn_camera_and_start(unreal.Vector(-2400, -2400, 1500), -25.0, 45.0)
    spawn_echo_actor(echo_class)
    level_editor.save_current_level()
    log_step(f"ok {LEVELS[0][0]} repeated_cubes={REPEATED_PROP_GRID_SIDE * REPEATED_PROP_GRID_SIDE}")


def build_level_two(base_material, echo_class):
    """Level 2: green floor at sunset, a ring of pale spheres around a tall column."""
    folder = LEVELS[1][1]
    floor_material = build_material_instance("MI_Level02_Floor", folder, base_material, (0.08, 0.25, 0.10), 0.85)
    sphere_material = build_material_instance("MI_Level02_Sphere", folder, base_material, (0.85, 0.90, 0.95), 0.25)
    column_material = build_material_instance("MI_Level02_Column", folder, base_material, (0.95, 0.75, 0.20), 0.35)
    open_empty_level(LEVELS[1][0])
    spawn_floor(floor_material)
    sphere = editor_assets.load_asset(SPHERE_MESH_PATH)
    for index in range(RING_SPHERE_COUNT):
        angle = 2.0 * math.pi * index / RING_SPHERE_COUNT
        location = unreal.Vector(math.cos(angle) * RING_RADIUS, math.sin(angle) * RING_RADIUS, 150.0)
        spawn_mesh(f"RingSphere_{index:02d}", sphere, sphere_material, location, unreal.Vector(3.0, 3.0, 3.0))
    cylinder = editor_assets.load_asset(CYLINDER_MESH_PATH)
    spawn_mesh("Column", cylinder, column_material, unreal.Vector(0, 0, 400), unreal.Vector(2.5, 2.5, 8.0))
    spawn_environment((1.0, 0.55, 0.30), -10.0, 160.0, 6.0)
    spawn_fog(0.03, (0.80, 0.42, 0.18))
    spawn_camera_and_start(unreal.Vector(-2600, 0, 900), -15.0, 0.0)
    spawn_echo_actor(echo_class)
    level_editor.save_current_level()
    log_step(f"ok {LEVELS[1][0]} ring_spheres={RING_SPHERE_COUNT}")


def build_level_three(base_material, echo_class):
    """Level 3: purple floor under blue light and fog, a spiral tower of cyan cones."""
    folder = LEVELS[2][1]
    floor_material = build_material_instance("MI_Level03_Floor", folder, base_material, (0.18, 0.05, 0.22), 0.7)
    cone_material = build_material_instance("MI_Level03_Cone", folder, base_material, (0.10, 0.80, 0.90), 0.3)
    open_empty_level(LEVELS[2][0])
    spawn_floor(floor_material)
    cone = editor_assets.load_asset(CONE_MESH_PATH)
    for index in range(TOWER_CONE_COUNT):
        angle = index * 0.55
        radius = 900.0 - index * 25.0
        location = unreal.Vector(math.cos(angle) * radius, math.sin(angle) * radius, 60.0 + index * 70.0)
        spawn_mesh(f"TowerCone_{index:02d}", cone, cone_material, location, unreal.Vector(1.4, 1.4, 1.4), unreal.Rotator(pitch=0, yaw=math.degrees(angle), roll=0))
    spawn_environment((0.60, 0.70, 1.0), -65.0, -40.0, 5.0)
    spawn_fog(0.05, (0.35, 0.15, 0.55))
    spawn_camera_and_start(unreal.Vector(-2200, -1400, 1400), -20.0, 32.0)
    spawn_echo_actor(echo_class)
    level_editor.save_current_level()
    log_step(f"ok {LEVELS[2][0]} tower_cones={TOWER_CONE_COUNT}")


def build_chunk_labels():
    """Makes one Primary Asset Label per level: the level and everything it references follow it into its chunk."""
    for map_path, _folder, chunk, priority, label_name in LEVELS:
        label = load_or_create_asset(label_name, CHUNK_LABEL_FOLDER, unreal.PrimaryAssetLabel, unreal.DataAssetFactory())
        rules = unreal.PrimaryAssetRules()
        rules.set_editor_property("priority", priority)
        rules.set_editor_property("chunk_id", chunk)
        rules.set_editor_property("apply_recursively", True)
        rules.set_editor_property("cook_rule", unreal.PrimaryAssetCookRule.UNKNOWN)  # labels only; cooking follows MapsToCook
        label.set_editor_property("rules", rules)
        label.set_editor_property("label_assets_in_my_directory", False)  # the labels have a folder of their own
        label.set_editor_property("explicit_assets", [editor_assets.load_asset(map_path)])
        if not editor_assets.save_loaded_asset(label, only_if_is_dirty=False):
            raise RuntimeError(f"could not save {CHUNK_LABEL_FOLDER}/{label_name}")
        log_step(f"ok chunk label {label_name} chunk={chunk} priority={priority} map={map_path}")


def ensure_maps_to_cook():
    """Makes sure Config/DefaultGame.ini lists the three levels in MapsToCook (the bridge only opens listed levels)."""
    config_path = os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_config_dir()), "DefaultGame.ini")
    with open(config_path, encoding="utf-8") as config_file:
        config_text = config_file.read()
    missing_lines = [f'+MapsToCook=(FilePath="{map_path}")' for map_path, *_ in LEVELS if f'FilePath="{map_path}"' not in config_text]
    if missing_lines:
        section = "[/Script/UnrealEd.ProjectPackagingSettings]"
        if section not in config_text:
            config_text += f"\n{section}\nbGenerateChunks=True\n"
        config_text = config_text.replace(section, section + "\n" + "\n".join(missing_lines), 1)
        with open(config_path, "w", encoding="utf-8") as config_file:
            config_file.write(config_text)
    log_step(f"ok MapsToCook lists {len(LEVELS)} levels ({len(missing_lines)} added)")


def main():
    """Builds everything and fails the run on the first error."""
    echo_class = unreal.load_class(None, ECHO_ACTOR_CLASS_PATH)
    if echo_class is None:
        raise RuntimeError(f"{ECHO_ACTOR_CLASS_PATH} is not loaded: compile the TestProjectEditor target first")
    base_material = build_base_material()
    build_level_one(base_material, echo_class)
    build_level_two(base_material, echo_class)
    build_level_three(base_material, echo_class)
    build_chunk_labels()
    ensure_maps_to_cook()
    log_step("DONE ok")


try:
    main()
except Exception as error:
    unreal.log_error(f"TESTLEVELS DONE failed: {error}")
    raise
