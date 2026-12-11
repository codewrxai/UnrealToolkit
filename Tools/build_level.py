"""Builds or edits an Unreal level from a JSON scene file, headless, so an agent can author scenes without the editor UI.

Run it through build-level.sh (it finds the engine and checks the result):
  sh UnrealToolkit/Tools/build-level.sh <abs>/scene.json [<abs>/Project.uproject]
or directly (the project's editor modules must be compiled first):
  UNREAL_TOOLKIT_SCENE=<abs>/scene.json UnrealEditor-Cmd <abs>/Project.uproject -run=pythonscript \\
      -script=<abs>/build_level.py -EnablePlugins=PythonScriptPlugin,EditorScriptingUtilities -unattended -nosplash -nullrhi

The scene file (every key but "level" is optional; units are Unreal's: centimetres, degrees, Z up):
  {
    "level": "/Game/Maps/Lvl_Demo",
    "mode": "replace",                 # "replace": start from an empty level (default) | "edit": keep what is there
    "assetFolder": "/Game/Levels/Lvl_Demo",
    "cook": true,                      # list the level in MapsToCook (Config/DefaultGame.ini) so packaging cooks it
    "materials": { "Floor": { "color": [0.1, 0.14, 0.22], "roughness": 0.8, "metallic": 0.0 } },
    "remove": ["OldCube"],             # actor labels to delete (edit mode)
    "actors": [
      { "type": "mesh", "name": "Floor", "mesh": "plane", "material": "Floor", "location": [0, 0, 0], "scale": [40, 40, 1] },
      { "type": "sun", "rotation": [-50, 30, 0], "intensity": 8, "color": [1, 0.95, 0.88] },
      { "type": "skyLight" },
      { "type": "fog", "density": 0.04, "color": [0.45, 0.6, 0.85] },
      { "type": "pointLight", "location": [0, 0, 300], "intensity": 5000, "color": [1, 0.6, 0.3], "radius": 1500 },
      { "type": "spotLight", "location": [0, 0, 800], "rotation": [-90, 0, 0], "intensity": 20000, "coneAngle": 30 },
      { "type": "camera", "location": [-2400, -2400, 1500], "rotation": [-25, 45, 0] },
      { "type": "playerStart", "location": [-2400, -2400, 1300], "rotation": [0, 45, 0] },
      { "type": "class", "class": "/Script/TestProject.WebMessageEchoActor", "location": [0, 0, 100] }
    ]
  }

Actors: "name" is the actor's label; in edit mode an actor with the same label is replaced, so running a scene file
again gives the same level. "rotation" is [pitch, yaw, roll]; "scale" is a number or [x, y, z]. A mesh is a shortcut
(cube, sphere, cylinder, cone, plane — the engine's 1 m basic shapes) or a static mesh asset path. A material is a name
from "materials" (made as a colour instance of the base material in assetFolder) or a material asset path. "class" is
a native class path (/Script/Module.Class) or a Blueprint class (/Game/Path/BP_Name.BP_Name_C); its "properties" are
set with set_editor_property (snake_case names, plain values).

Every step logs a line starting with BUILDLEVEL; the last is "BUILDLEVEL DONE ok …" or "BUILDLEVEL DONE failed: …".
"""
import json
import os
import sys

import unreal

BASE_MATERIAL_PATH = "/Game/UnrealToolkit/Materials/M_ToolkitColor"
DEFAULT_ASSET_ROOT = "/Game/Levels"
MESH_SHORTCUTS = {
    "cube": "/Engine/BasicShapes/Cube.Cube",
    "sphere": "/Engine/BasicShapes/Sphere.Sphere",
    "cylinder": "/Engine/BasicShapes/Cylinder.Cylinder",
    "cone": "/Engine/BasicShapes/Cone.Cone",
    "plane": "/Engine/BasicShapes/Plane.Plane",
}
PACKAGING_SECTION = "[/Script/UnrealEd.ProjectPackagingSettings]"

asset_tools = unreal.AssetToolsHelpers.get_asset_tools()
editor_assets = unreal.EditorAssetLibrary
material_editing = unreal.MaterialEditingLibrary
level_editor = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
actor_editor = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)


def log_step(message):
    """Writes one progress line the run's log can be searched for."""
    unreal.log(f"BUILDLEVEL {message}")


def read_scene_file():
    """Reads the scene file named by UNREAL_TOOLKIT_SCENE (or the script's first argument)."""
    scene_path = os.environ.get("UNREAL_TOOLKIT_SCENE") or (sys.argv[1] if len(sys.argv) > 1 else "")
    if not scene_path:
        raise RuntimeError("no scene file: set UNREAL_TOOLKIT_SCENE to its absolute path")
    with open(scene_path, encoding="utf-8") as scene_file:
        scene = json.load(scene_file)
    if not str(scene.get("level", "")).startswith("/Game/"):
        raise RuntimeError('the scene file needs "level": "/Game/<folder>/<LevelName>"')
    return scene


def to_vector(values, default=(0.0, 0.0, 0.0)):
    """Turns [x, y, z] into an unreal.Vector."""
    x, y, z = values if values is not None else default
    return unreal.Vector(float(x), float(y), float(z))


def to_rotator(values):
    """Turns [pitch, yaw, roll] into an unreal.Rotator."""
    pitch, yaw, roll = values if values is not None else (0.0, 0.0, 0.0)
    return unreal.Rotator(pitch=float(pitch), yaw=float(yaw), roll=float(roll))


def to_scale(value):
    """Turns a number or [x, y, z] into a scale vector."""
    if value is None:
        return unreal.Vector(1.0, 1.0, 1.0)
    if isinstance(value, (int, float)):
        return unreal.Vector(float(value), float(value), float(value))
    return to_vector(value)


def to_color(values, default=(1.0, 1.0, 1.0)):
    """Turns [r, g, b] (linear, 0..1) into an unreal.LinearColor."""
    red, green, blue = values if values is not None else default
    return unreal.LinearColor(float(red), float(green), float(blue), 1.0)


def load_or_create_asset(asset_path, asset_class, factory):
    """Returns the asset at asset_path, creating it with factory when it does not exist yet."""
    if editor_assets.does_asset_exist(asset_path):
        return editor_assets.load_asset(asset_path)
    folder, name = asset_path.rsplit("/", 1)
    return asset_tools.create_asset(name, folder, asset_class, factory)


def load_required_asset(asset_path):
    """Loads an asset or fails with its path."""
    asset = editor_assets.load_asset(asset_path)
    if asset is None:
        raise RuntimeError(f"asset not found: {asset_path}")
    return asset


def build_base_material():
    """Makes (once) the opaque material every colour instance uses: Color, Roughness and Metallic parameters."""
    if editor_assets.does_asset_exist(BASE_MATERIAL_PATH):
        return editor_assets.load_asset(BASE_MATERIAL_PATH)
    material = load_or_create_asset(BASE_MATERIAL_PATH, unreal.Material, unreal.MaterialFactoryNew())
    parameters = [
        (unreal.MaterialExpressionVectorParameter, "Color", unreal.LinearColor(0.5, 0.5, 0.5, 1.0), unreal.MaterialProperty.MP_BASE_COLOR),
        (unreal.MaterialExpressionScalarParameter, "Roughness", 0.6, unreal.MaterialProperty.MP_ROUGHNESS),
        (unreal.MaterialExpressionScalarParameter, "Metallic", 0.0, unreal.MaterialProperty.MP_METALLIC),
    ]
    for index, (expression_class, parameter_name, default_value, material_property) in enumerate(parameters):
        expression = material_editing.create_material_expression(material, expression_class, -400, index * 200)
        expression.set_editor_property("parameter_name", parameter_name)
        expression.set_editor_property("default_value", default_value)
        material_editing.connect_material_property(expression, "", material_property)
    try:
        material_editing.recompile_material(material)
    except RuntimeError as error:
        # A -nullrhi run has no renderer to compile shaders with; the saved graph compiles on first load and at cook
        log_step(f"note {BASE_MATERIAL_PATH} saved without compiling ({error})")
    editor_assets.save_loaded_asset(material, only_if_is_dirty=False)
    log_step(f"ok base material {BASE_MATERIAL_PATH}")
    return material


def build_materials(scene, asset_folder, level_name):
    """Makes one colour instance per entry of the scene's "materials"; returns them by name."""
    definitions = scene.get("materials") or {}
    if not definitions:
        return {}
    base_material = build_base_material()
    materials = {}
    for material_name, definition in definitions.items():
        instance_path = f"{asset_folder}/MI_{level_name}_{material_name}"
        instance = load_or_create_asset(instance_path, unreal.MaterialInstanceConstant, unreal.MaterialInstanceConstantFactoryNew())
        material_editing.set_material_instance_parent(instance, base_material)
        material_editing.set_material_instance_vector_parameter_value(instance, "Color", to_color(definition.get("color"), (0.5, 0.5, 0.5)))
        material_editing.set_material_instance_scalar_parameter_value(instance, "Roughness", float(definition.get("roughness", 0.6)))
        material_editing.set_material_instance_scalar_parameter_value(instance, "Metallic", float(definition.get("metallic", 0.0)))
        material_editing.update_material_instance(instance)
        editor_assets.save_loaded_asset(instance, only_if_is_dirty=False)
        materials[material_name] = instance
        log_step(f"ok material {instance_path}")
    return materials


def open_level(level_path, mode):
    """Opens the level: replace mode empties it (or creates it), edit mode keeps its actors (and creates it if missing)."""
    if editor_assets.does_asset_exist(level_path):
        if not level_editor.load_level(level_path):
            raise RuntimeError(f"could not open {level_path}")
        if mode == "replace":
            for actor in actor_editor.get_all_level_actors():
                actor_editor.destroy_actor(actor)
        return
    if not level_editor.new_level(level_path):
        raise RuntimeError(f"could not create {level_path}")


def remove_actors_by_label(labels):
    """Deletes every actor whose label is in labels; returns how many were deleted."""
    wanted = set(labels)
    removed = 0
    for actor in actor_editor.get_all_level_actors():
        if actor.get_actor_label() in wanted:
            actor_editor.destroy_actor(actor)
            removed += 1
    return removed


def resolve_material(material_reference, materials):
    """Returns the material a mesh entry names: a scene material name or a material asset path."""
    if material_reference in materials:
        return materials[material_reference]
    return load_required_asset(material_reference)


def spawn_actor(actor_class, definition):
    """Spawns actor_class at the definition's location and rotation, applying its scale."""
    actor = actor_editor.spawn_actor_from_class(actor_class, to_vector(definition.get("location")), to_rotator(definition.get("rotation")))
    if actor is None:
        raise RuntimeError(f"could not spawn {definition}")
    actor.set_actor_scale3d(to_scale(definition.get("scale")))
    return actor


def spawn_mesh(definition, materials):
    """A static mesh actor with an optional material."""
    mesh_reference = definition.get("mesh", "cube")
    mesh = load_required_asset(MESH_SHORTCUTS.get(mesh_reference, mesh_reference))
    material = resolve_material(definition["material"], materials) if definition.get("material") else None
    actor = spawn_actor(unreal.StaticMeshActor, definition)
    component = actor.static_mesh_component
    component.set_static_mesh(mesh)
    if material is not None:
        component.set_material(0, material)
    return actor


def spawn_sun(definition):
    """A directional light; rotation [-50, 30, 0] is a mid-morning sun."""
    definition = {"rotation": [-50.0, 30.0, 0.0], "location": [0, 0, 1000], **definition}
    actor = spawn_actor(unreal.DirectionalLight, definition)
    actor.light_component.set_intensity(float(definition.get("intensity", 8.0)))
    actor.light_component.set_light_color(to_color(definition.get("color")))
    return actor


def spawn_sky_light(definition):
    """A sky light captured once at load.

    Real-time capture needs a SkyAtmosphere, and the web renderers draw a SkyAtmosphere only through a sky mesh with an
    IsSky material (without one they print an on-screen warning), so scenes get their sky colour from height fog instead.
    """
    definition = {"location": [0, 0, 600], **definition}
    actor = spawn_actor(unreal.SkyLight, definition)
    actor.light_component.set_editor_property("real_time_capture", False)
    if "intensity" in definition:
        actor.light_component.set_intensity(float(definition["intensity"]))
    return actor


def spawn_fog(definition):
    """Exponential height fog, which also colours the horizon."""
    actor = spawn_actor(unreal.ExponentialHeightFog, definition)
    fog_component = actor.get_component_by_class(unreal.ExponentialHeightFogComponent)
    fog_component.set_fog_density(float(definition.get("density", 0.02)))
    fog_component.set_fog_inscattering_color(to_color(definition.get("color"), (0.45, 0.6, 0.85)))
    return actor


def spawn_local_light(actor_class, definition):
    """A point or spot light: intensity in candela, radius = attenuation radius in centimetres."""
    actor = spawn_actor(actor_class, definition)
    light = actor.light_component
    light.set_intensity(float(definition.get("intensity", 5000.0)))
    light.set_light_color(to_color(definition.get("color")))
    light.set_attenuation_radius(float(definition.get("radius", 1000.0)))
    if actor_class is unreal.SpotLight and "coneAngle" in definition:
        light.set_outer_cone_angle(float(definition["coneAngle"]))
    return actor


def spawn_camera(definition):
    """A camera that player 0 views through, filling any page size (no 16:9 letterbox)."""
    actor = spawn_actor(unreal.CameraActor, definition)
    if definition.get("player", True):
        actor.set_editor_property("auto_activate_for_player", unreal.AutoReceiveInput.PLAYER0)
    actor.camera_component.set_editor_property("constrain_aspect_ratio", False)
    if "fieldOfView" in definition:
        actor.camera_component.set_editor_property("field_of_view", float(definition["fieldOfView"]))
    return actor


def spawn_class(definition):
    """Any actor class (native or Blueprint), with optional editor properties."""
    class_path = definition.get("class", "")
    actor_class = unreal.load_class(None, class_path)
    if actor_class is None:
        raise RuntimeError(f"class not found: {class_path} (native: compile the editor target; Blueprint: end the path with _C)")
    actor = spawn_actor(actor_class, definition)
    for property_name, value in (definition.get("properties") or {}).items():
        actor.set_editor_property(property_name, value)
    return actor


def spawn_from_definition(definition, materials):
    """Spawns one scene entry by its type."""
    actor_type = definition.get("type", "mesh")
    if actor_type == "mesh":
        return spawn_mesh(definition, materials)
    if actor_type == "sun":
        return spawn_sun(definition)
    if actor_type == "skyLight":
        return spawn_sky_light(definition)
    if actor_type == "fog":
        return spawn_fog(definition)
    if actor_type == "pointLight":
        return spawn_local_light(unreal.PointLight, definition)
    if actor_type == "spotLight":
        return spawn_local_light(unreal.SpotLight, definition)
    if actor_type == "camera":
        return spawn_camera(definition)
    if actor_type == "playerStart":
        return spawn_actor(unreal.PlayerStart, definition)
    if actor_type == "class":
        return spawn_class(definition)
    raise RuntimeError(f'unknown actor type "{actor_type}" in {definition}')


def ensure_cooked(level_path):
    """Lists the level in MapsToCook (Config/DefaultGame.ini), so packaging cooks it and the bridge may open it."""
    config_path = os.path.join(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_config_dir()), "DefaultGame.ini")
    config_text = ""
    if os.path.exists(config_path):
        with open(config_path, encoding="utf-8") as config_file:
            config_text = config_file.read()
    if f'FilePath="{level_path}"' in config_text:
        return False
    cook_line = f'+MapsToCook=(FilePath="{level_path}")'
    if PACKAGING_SECTION in config_text:
        config_text = config_text.replace(PACKAGING_SECTION, f"{PACKAGING_SECTION}\n{cook_line}", 1)
    else:
        config_text = f"{config_text.rstrip()}\n\n{PACKAGING_SECTION}\n{cook_line}\n"
    with open(config_path, "w", encoding="utf-8") as config_file:
        config_file.write(config_text)
    return True


def main():
    """Builds the scene file's level and fails the run on the first error."""
    scene = read_scene_file()
    level_path = scene["level"]
    level_name = level_path.rsplit("/", 1)[1]
    mode = scene.get("mode", "replace")
    if mode not in ("replace", "edit"):
        raise RuntimeError(f'"mode" is "replace" or "edit", not "{mode}"')
    asset_folder = scene.get("assetFolder", f"{DEFAULT_ASSET_ROOT}/{level_name}")
    materials = build_materials(scene, asset_folder, level_name)
    open_level(level_path, mode)
    actors = scene.get("actors") or []
    labels_to_replace = [definition["name"] for definition in actors if definition.get("name")]
    removed = remove_actors_by_label(list(scene.get("remove") or []) + labels_to_replace)
    for definition in actors:
        actor = spawn_from_definition(definition, materials)
        if definition.get("name"):
            actor.set_actor_label(definition["name"])
        log_step(f"ok actor {actor.get_actor_label()} ({definition.get('type', 'mesh')})")
    if not level_editor.save_current_level():
        raise RuntimeError(f"could not save {level_path}")
    if scene.get("cook", True):
        cook_state = "added" if ensure_cooked(level_path) else "already-listed"
    else:
        cook_state = "skipped"
    total = len(actor_editor.get_all_level_actors())
    log_step(f"DONE ok level={level_path} mode={mode} added={len(actors)} removed={removed} total={total} cook={cook_state}")


try:
    main()
except Exception as error:
    unreal.log_error(f"BUILDLEVEL DONE failed: {error}")
    raise
