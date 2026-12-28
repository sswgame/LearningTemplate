# -*- coding: utf-8 -*-
"""
SW Engine glTF 내보내기 — 고른 오브젝트 · 아마추어 · 애니메이션을 엔진 규약으로 `Content/game/hub/raw/models/<팩>/<이름>.glb` 에 내보내고,
`SOCKET_` 엠프티를 메시 옆 `<이름>.sockets.xml` 초안으로 쓰고, `App --import-models` 를 띄워 `.mesh` 로 임포트한다.

설치: Blender → Edit → Preferences → Add-ons → Install… 에서 이 폴더를 zip 으로 묶어 고르거나, 이 폴더를 Blender 의
`scripts/addons/` 에 링크한다.

이 파일만 bpy 를 쓴다. 규약 · 소켓 XML · 임포트 명령은 bpy 없는 모듈(`conventions` · `socket_xml` · `engine_import`)에 있다.
"""

from __future__ import annotations

from pathlib import Path
from typing import Sequence

import bpy
from bpy.props import BoolProperty, StringProperty
from bpy.types import AddonPreferences, Operator, Panel

from . import conventions, engine_import, socket_xml

bl_info = {
    "name": "SW Engine Exporter",
    "author": "SW Engine",
    "version": (1, 0, 0),
    "blender": (3, 6, 0),
    "location": "File > Export > SW Engine (.glb) · View3D > Sidebar > SW Engine",
    "description": "Export selection to glTF with SW Engine conventions, write a socket draft and import it into the engine",
    "category": "Import-Export",
}


class SwEngineExporterPreferences(AddonPreferences):
    bl_idname = __package__

    repository_root: StringProperty(name="Engine repository", subtype="DIR_PATH", description="Folder that holds Content/ and build/")
    app_path: StringProperty(name="App executable", subtype="FILE_PATH", description="Optional: App.exe to run --import-models with")

    def draw(self, context: bpy.types.Context) -> None:
        self.layout.prop(self, "repository_root")
        self.layout.prop(self, "app_path")


def _get_preferences(context: bpy.types.Context) -> SwEngineExporterPreferences:
    return context.preferences.addons[__package__].preferences


def _to_list_matrix(matrix: Sequence[Sequence[float]]) -> list[list[float]]:
    return [[float(matrix[row][column]) for column in range(4)] for row in range(4)]


def _collect_sockets(objects: Sequence[bpy.types.Object]) -> list[socket_xml.SocketDraft]:
    """고른 오브젝트(와 그 자식) 가운데 소켓 엠프티를 엔진 공간 소켓으로 바꿉니다. 부모 본이 있으면 본 기준, 없으면 뿌리 기준입니다."""
    sockets: list[socket_xml.SocketDraft] = []
    visited_names: set[str] = set()
    candidates = list(objects)
    for selected in objects:
        candidates.extend(selected.children_recursive)
    for candidate in candidates:
        if candidate.name in visited_names or candidate.type != "EMPTY":
            continue
        visited_names.add(candidate.name)
        if not conventions.is_socket_object_name(candidate.name, "sw_socket" in candidate.keys()):
            continue
        parent_bone = ""
        local_matrix = candidate.matrix_world
        if candidate.parent is not None and candidate.parent_type == "BONE" and candidate.parent.type == "ARMATURE":
            bone = candidate.parent.data.bones[candidate.parent_bone]
            bone_world = candidate.parent.matrix_world @ bone.matrix_local
            local_matrix = bone_world.inverted() @ candidate.matrix_world
            parent_bone = candidate.parent_bone
        socket_type = str(candidate.get("sw_socket_type", "Attach"))
        preview = str(candidate.get("sw_socket_preview", ""))
        sockets.append(socket_xml.make_socket_draft(candidate.name, parent_bone, _to_list_matrix(local_matrix), socket_type, preview))
    return sockets


class SW_OT_export_engine_gltf(Operator):
    """Export the selection to Content/game/hub/raw/models/<pack> as glTF with SW Engine conventions"""

    bl_idname = "sw_engine.export_gltf"
    bl_label = "Export to SW Engine"
    bl_options = {"REGISTER"}

    pack_name: StringProperty(name="Pack", default="empty", description="Model folder under Content/game/hub/raw/models, or 'engine'")
    asset_name: StringProperty(name="Asset name", default="", description="Defaults to the active object's name")
    export_animations: BoolProperty(name="Animations", default=True)
    run_import: BoolProperty(name="Import into the engine", default=True, description="Run App --import-models after exporting")

    def invoke(self, context: bpy.types.Context, event: bpy.types.Event) -> set[str]:
        if not self.asset_name and context.active_object is not None:
            self.asset_name = context.active_object.name
        return context.window_manager.invoke_props_dialog(self)

    def execute(self, context: bpy.types.Context) -> set[str]:
        preferences = _get_preferences(context)
        repository_root = bpy.path.abspath(preferences.repository_root).rstrip("/\\")
        if not repository_root or not Path(repository_root, "Content").is_dir():
            self.report({"ERROR"}, "Set the engine repository (the folder with Content/) in the add-on preferences")
            return {"CANCELLED"}
        selected_objects = list(context.selected_objects)
        if not selected_objects:
            self.report({"ERROR"}, "Select the objects to export")
            return {"CANCELLED"}
        try:
            paths = conventions.make_export_paths(repository_root, self.pack_name, self.asset_name or selected_objects[0].name)
            sockets = _collect_sockets(selected_objects)
        except ValueError as error:
            self.report({"ERROR"}, str(error))
            return {"CANCELLED"}

        Path(paths["source"]).parent.mkdir(parents=True, exist_ok=True)
        # 축 · 단위: glTF 내보내기의 Y-up 변환을 쓰고 엔진 임포터가 X 를 뒤집는다(conventions 머리말). 소켓 엠프티는 메시에 넣지 않는다.
        bpy.ops.export_scene.gltf(
            filepath=paths["source"],
            export_format="GLB",
            use_selection=True,
            export_yup=True,
            export_apply=True,
            export_animations=self.export_animations,
            export_skins=True,
            export_cameras=False,
            export_lights=False,
        )
        written = socket_xml.write_socket_xml_if_missing(paths["sockets"], sockets)
        socket_note = f", {len(sockets)} socket(s) -> {paths['sockets']}" if written else (
            f", sockets kept ({paths['sockets']} exists)" if sockets else "")
        self.report({"INFO"}, f"Exported {paths['source']}{socket_note}")

        if self.run_import:
            app_path = engine_import.find_app_executable(repository_root, bpy.path.abspath(preferences.app_path) if preferences.app_path else "")
            if not app_path:
                self.report({"WARNING"}, "App was not found (build Ninja-Debug first) - run App --import-models yourself")
                return {"FINISHED"}
            process = engine_import.start_import(app_path)
            output, _ = process.communicate()
            clean, lines = engine_import.summarize_import_output(output)
            for line in lines:
                self.report({"INFO"} if clean else {"WARNING"}, line)
            if process.returncode != 0 or not clean:
                self.report({"ERROR"}, f"App --import-models failed (exit {process.returncode}) - see the lines above")
                return {"CANCELLED"}
            self.report({"INFO"}, f"Imported: {paths['meshID']}")
        return {"FINISHED"}


class SW_PT_engine_exporter(Panel):
    bl_label = "SW Engine"
    bl_space_type = "VIEW_3D"
    bl_region_type = "UI"
    bl_category = "SW Engine"

    def draw(self, context: bpy.types.Context) -> None:
        self.layout.operator(SW_OT_export_engine_gltf.bl_idname, icon="EXPORT")
        self.layout.label(text="Sockets: empties named SOCKET_<Name>")


def _draw_export_menu(self: bpy.types.Menu, context: bpy.types.Context) -> None:
    self.layout.operator(SW_OT_export_engine_gltf.bl_idname, text="SW Engine (.glb)")


_CLASSES = (SwEngineExporterPreferences, SW_OT_export_engine_gltf, SW_PT_engine_exporter)


def register() -> None:
    for cls in _CLASSES:
        bpy.utils.register_class(cls)
    bpy.types.TOPBAR_MT_file_export.append(_draw_export_menu)


def unregister() -> None:
    bpy.types.TOPBAR_MT_file_export.remove(_draw_export_menu)
    for cls in reversed(_CLASSES):
        bpy.utils.unregister_class(cls)
