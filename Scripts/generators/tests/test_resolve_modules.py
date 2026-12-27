"""
빌드 쪽 모듈 해석(`Scripts/generators/resolve_modules.py`) 회귀 검사.

- 정적 모듈 구성은 고른 RHI 백엔드 하나만 켠다. 동적 구성은 모두 켠다. `auto` 는 쿠킹 표의 플랫폼 기본으로 풀리고, 표에 없는 이름 · 플랫폼은 멈춘다.
- 키트의 클라이언트 모듈(`Game_Client_<X>`)은 전용 서버 구성에서 꺼지고 공유 키트(`Game_<X>`)는 켜진다. 실제 매니페스트의 `_listTarget` 으로 본다.
- 게임이 공유 키트 `Game_<X>` 만 의존해도 짝(`Game_Client_<X>` · `Game_Server_<X>`)은 쓰는 키트다(정적 구성이 짝을 빼던 회귀).
- 키트 · 게임의 모듈 폴더(`<키트>/` · Runtime · Client · Server · Editor)가 모듈 이름 · 종류를 정하고, 다르면 구성을 세운다.
- 쓰지 않아 뺀 키트의 에디터 확장도 빠지고, 뺀 키트에 기대는 매니페스트는 모듈 표에서 빠진다.
- 켜짐의 까닭(기본 · 프로젝트 · 플랫폼 · 구성 · 대상)과 따라 꺼지는 확장, 모듈 표의 글, 미리 보기의 켜기 / 끄기를 본다.
- 빠진 · 꺼진 의존과 순환은 구성을 세운다. 저장소의 실제 매니페스트도 한 번 해석한다.

실행: python -X utf8 Scripts/generators/tests/test_resolve_modules.py (CTest `Scripts.ResolveModules`).
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from dataclasses import replace
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.config_file import ConfigError  # noqa: E402
from common.module_manifest import (DEFAULT_VERSION, ModuleManifest, add_game_kit_dependencies, find_folder_problem, is_game_kit, read_module_manifest,  # noqa: E402
                                    read_module_manifests)
from common.project_paths import get_project_root  # noqa: E402
from generators.generator_output import GeneratorError  # noqa: E402
from common.key_tables import CookContractConfig  # noqa: E402
from generators.resolve_modules import (BuildModuleContext, apply_toggle, make_cmake_text, make_header_text, make_table_lines, resolve_build_modules,  # noqa: E402
                                        resolve_static_rhi_backend)

DEV_CLIENT = BuildModuleContext("Windows", "Dev", "Client", "Hub")


def _make(name: str, kind: str, dependencies: tuple[str, ...] = (), targets: tuple[str, ...] = ("Client",), overrides: tuple[tuple[str, bool], ...] = (),
          configurations: tuple[str, ...] = ("Dev", "Shipping")) -> ModuleManifest:
    return ModuleManifest(Path(f"Source/{name}/{name}.module.json"), name, kind, name, "1.0.0", ("Windows", "Linux"), configurations, targets, True,
                          dependencies, tuple("0.0.0" for _ in dependencies), overrides)


def _project(*dependencies: str, overrides: tuple[tuple[str, bool], ...] = ()) -> ModuleManifest:
    return _make("SWGame", "Game", dependencies, targets=("Client", "Server"), overrides=overrides)


class StaticRHIActivationTest(unittest.TestCase):
    MANIFESTS = [_project(), _make("RHI_Vulkan", "RHI"), _make("RHI_DX12", "RHI"), _make("Game_Kit", "Kit")]

    def test_static_keeps_only_the_linked_backend(self) -> None:
        context = BuildModuleContext("Windows", "Shipping", "Client", "Hub", "Vulkan", "RHI_Vulkan")
        resolution = resolve_build_modules(self.MANIFESTS, context)
        self.assertIn("RHI_Vulkan", resolution.list_active)
        self.assertTrue(resolution.map_reason["RHI_DX12"].startswith("not the linked RHI backend"), resolution.map_reason)
        self.assertIn("Game_Kit", resolution.list_active)
        self.assertEqual(resolution.list_catalog, [])

    def test_dynamic_keeps_every_backend(self) -> None:
        resolution = resolve_build_modules(self.MANIFESTS, DEV_CLIENT)
        self.assertLessEqual({"RHI_Vulkan", "RHI_DX12"}, set(resolution.list_active))

    def test_auto_is_the_platform_default_of_the_cook_contract(self) -> None:
        contract = CookContractConfig.load(get_project_root())
        for platform, default in contract.map_default_backend_by_platform.items():
            with self.subTest(platform=platform):
                name, module = resolve_static_rhi_backend(platform, "auto", contract)
                self.assertEqual(name, default)
                self.assertEqual(module, next(backend.module_name for backend in contract.list_backend if backend.name == default))
        self.assertEqual(resolve_static_rhi_backend("Windows", "Vulkan", contract), ("Vulkan", "RHI_Vulkan"))   # 고른 이름은 플랫폼 기본을 이긴다

    def test_unknown_backend_name_or_platform_stops_configure(self) -> None:
        contract = CookContractConfig.load(get_project_root())
        for platform, requested in (("Windows", "dx12"), ("Windows", "vulkan"), ("Console", "auto")):   # 명령줄 이름 · 소문자 · 표에 없는 플랫폼
            with self.subTest(platform=platform, requested=requested), self.assertRaises(GeneratorError):
                resolve_static_rhi_backend(platform, requested, contract)

    def test_cmake_table_carries_the_resolved_backend(self) -> None:
        static = BuildModuleContext("Windows", "Shipping", "Client", "Hub", "Vulkan", "RHI_Vulkan")
        self.assertIn('set(SW_SHIPPING_RHI_BACKEND "Vulkan")', make_cmake_text(self.MANIFESTS, static, resolve_build_modules(self.MANIFESTS, static)))
        self.assertIn('set(SW_SHIPPING_RHI_BACKEND "")', make_cmake_text(self.MANIFESTS, DEV_CLIENT, resolve_build_modules(self.MANIFESTS, DEV_CLIENT)))


class ClientKitModuleTest(unittest.TestCase):
    KITS = get_project_root() / "Source/Game/Framework/Kits"
    KIT = KITS / "Genre/Strategy/TacticsSRPG"

    @staticmethod
    def targets(path: Path) -> tuple[str, ...]:
        return tuple(json.loads(path.read_text(encoding="utf-8"))["_listTarget"])

    def test_every_client_kit_targets_only_the_client(self) -> None:
        list_manifest = sorted(self.KITS.rglob("Client/*.module.json"))   # 폴더가 대상을 정한다(`find_folder_problem`)
        self.assertTrue(list_manifest)
        for manifest in list_manifest:
            with self.subTest(manifest=manifest.name):
                self.assertEqual(self.targets(manifest), ("Client",))

    def test_dedicated_server_skips_the_tactics_client_module(self) -> None:
        targets = self.targets
        list_manifest = [_project(), _make("Game_Shared", "Kit", targets=targets(self.KIT / "Game_TacticsSRPG.module.json")),
                         _make("Game_Client_Shared", "Kit", targets=targets(self.KIT / "Client/Game_Client_TacticsSRPG.module.json"))]
        server = resolve_build_modules(list_manifest, BuildModuleContext("Windows", "Dev", "Server", "Hub"))
        self.assertEqual((server.map_reason.get("Game_Shared"), server.map_reason.get("Game_Client_Shared")), (None, "not built for the Server target"))
        self.assertLessEqual({"Game_Shared", "Game_Client_Shared"}, set(resolve_build_modules(list_manifest, DEV_CLIENT).list_active))


class UsedKitPairTest(unittest.TestCase):
    PRUNE = BuildModuleContext("Windows", "Dev", "Game", "Hub", prune_unused_kits=True)

    def test_shared_kit_dependency_keeps_its_pair_modules(self) -> None:
        list_manifest = [_project("Game_Tactics"), _make("Game_Tactics", "Kit"), _make("Game_Client_Tactics", "Kit"), _make("Game_Server_Tactics", "Kit", targets=("Server",))]
        self.assertEqual(resolve_build_modules(list_manifest, self.PRUNE).list_unused, [])

    def test_unused_kit_takes_its_pair_and_extension_out_of_the_catalog(self) -> None:
        # Game_Solo 는 짝 매니페스트가 없다. Game_Idle 은 쓰지 않으니 짝 · 에디터 확장(그 확장에 기대는 확장까지)도 쓰지 않는다.
        # 클라이언트 구성에서 대상이 맞지 않아 꺼진 Game_Server_Idle 은 뺀 키트에 기대므로 카탈로그에서 빠진다.
        list_manifest = [_project("Game_Solo"), _make("Game_Solo", "Kit"), _make("Game_Idle", "Kit"), _make("Game_Client_Idle", "Kit"), _make("EditorModule", "Editor", configurations=("Dev",)),
                         _make("Game_EditorPlugin_Idle", "EditorExtension", ("EditorModule", "Game_Idle"), configurations=("Dev",)),
                         _make("Game_EditorPlugin_IdleMore", "EditorExtension", ("EditorModule", "Game_EditorPlugin_Idle"), configurations=("Dev",)),
                         _make("Game_Server_Idle", "Kit", ("Game_Idle",), targets=("Server",)),
                         _make("DevFeature_Idle", "DevFeature", ("Game_Idle",), configurations=("Dev",))]
        resolution = resolve_build_modules(list_manifest, BuildModuleContext("Windows", "Dev", "Client", "Hub", prune_unused_kits=True))
        # 개발 기능도 확장처럼 쓰는 쪽이 아니다 — 키트를 살리지 않고 따라 빠진다.
        self.assertEqual(resolution.list_unused, ["Game_Client_Idle", "Game_Idle", "Game_EditorPlugin_Idle", "Game_EditorPlugin_IdleMore", "DevFeature_Idle"])
        self.assertTrue(resolution.map_reason["Game_EditorPlugin_IdleMore"].startswith("needs Game_EditorPlugin_Idle"), resolution.map_reason)
        self.assertEqual(resolution.map_reason["Game_Server_Idle"], "not built for the Client target")
        self.assertEqual(resolution.list_catalog, ["SWGame", "Game_Solo", "EditorModule"])
        self.assertEqual(resolution.list_load_order, ["EditorModule", "Game_Solo", "SWGame"])


class GameKitDependencyTest(unittest.TestCase):
    def test_game_depends_on_every_shared_kit_not_excluded(self) -> None:
        list_manifest = add_game_kit_dependencies([
            _project("GameFramework"), _make("GameFramework", "GameFramework"), _make("Game_Beta", "Kit"), _make("Game_Alpha", "Kit"),
            replace(_make("Game_Tool", "Kit"), game_dependency=False), _make("Game_Server_Alpha", "Kit", ("Game_Alpha",), targets=("Server",)), _make("Game_Client_Alpha", "Kit", ("Game_Alpha",))])
        project = list_manifest[0]
        self.assertEqual(project.list_dependency, ("GameFramework", "Game_Alpha", "Game_Beta"))   # 적은 것 뒤에 이름 순 — 서버 · 클라이언트 짝과 뺀 키트는 아니다
        self.assertEqual(len(project.list_dependency_min_version), len(project.list_dependency))
        self.assertEqual([manifest.list_dependency for manifest in list_manifest[1:4]], [(), (), ()])   # 게임 밖 모듈의 의존은 그대로다
        # 쓰지 않는 키트 빼기는 게임 의존이 아닌 키트만 뺀다(짝은 공유 키트를 따라 남는다)
        self.assertEqual(resolve_build_modules(list_manifest, UsedKitPairTest.PRUNE).list_unused, ["Game_Tool"])

    def test_inactive_kit_names_its_own_manifest_as_the_place_to_fix(self) -> None:
        list_manifest = add_game_kit_dependencies([_project(), _make("Game_ServerSide", "Kit", targets=("Server",))])
        with self.assertRaisesRegex(GeneratorError, "not built for the Client target.*Game_ServerSide.module.json.*_bGameDependency"):
            resolve_build_modules(list_manifest, DEV_CLIENT)

    def test_repository_game_lists_no_kit_and_depends_on_every_kit(self) -> None:
        list_manifest = read_module_manifests(get_project_root() / "Source")
        project = next(manifest for manifest in list_manifest if manifest.kind == "Game")
        written = [row["_name"] for row in json.loads(project.path.read_text(encoding="utf-8"))["_listDependency"]]
        set_kit = {manifest.name for manifest in list_manifest if is_game_kit(manifest.name, manifest.kind)}
        self.assertEqual(set_kit.intersection(written), set())   # 적으면 `read_module_manifests` 가 멈춘다
        set_excluded = {manifest.name for manifest in list_manifest if manifest.name in set_kit and manifest.game_dependency is False}
        self.assertEqual(set_kit.difference(project.list_dependency), set_excluded)
        self.assertEqual(set_excluded, {"Game_Admin", "Game_SQLStore"})   # 게임 의존에서 빼는 키트를 늘리면 여기서 함께 본다


class BrokenGraphTest(unittest.TestCase):
    def test_missing_inactive_dependency_and_cycle_stop_configure(self) -> None:
        cases = {"no manifest": [_project("Game_Gone")],
                 "is disabled by the project": [_project("Game_Off", overrides=(("Game_Off", False),)), _make("Game_Off", "Kit")],
                 "cycle": [_project(), _make("Game_A", "Kit", ("Game_B",)), _make("Game_B", "Kit", ("Game_A",))],
                 "unknown module": [_project(overrides=(("Game_Nowhere", True),))]}
        for expected, list_manifest in cases.items():
            with self.subTest(case=expected), self.assertRaises(GeneratorError) as context:
                resolve_build_modules(list_manifest, DEV_CLIENT)
            self.assertIn(expected, str(context.exception))


class ActivationReasonTest(unittest.TestCase):
    def test_default_project_platform_configuration_and_target(self) -> None:
        linux_only = replace(_make("LinuxOnly", "Kit"), list_platform=("Linux",))
        list_manifest = [replace(_project(overrides=(("Asked", False), ("Extra", True))), enabled_by_default=False), linux_only,
                         _make("ShipOnly", "Kit", configurations=("Shipping",)), _make("ServerOnly", "Kit", targets=("Server",)),
                         replace(_make("DefaultOff", "Kit"), enabled_by_default=False), _make("Asked", "Kit"), replace(_make("Extra", "Kit"), enabled_by_default=False)]
        resolution = resolve_build_modules(list_manifest, DEV_CLIENT)
        self.assertEqual(sorted(resolution.list_active), ["Extra", "SWGame"])   # 프로젝트는 늘 켜지고, 덮어쓰기가 기본을 이긴다
        self.assertEqual(resolution.map_reason, {"LinuxOnly": "not available on Windows", "ShipOnly": "not built for Dev", "ServerOnly": "not built for the Client target",
                                                 "DefaultOff": "disabled by default", "Asked": "disabled by the project"})

    def test_followers_turn_off_with_their_dependency_in_any_order(self) -> None:
        list_manifest = [_project(), _make("ExtFirst", "EditorExtension", ("ExtSecond",)), _make("ExtSecond", "EditorExtension", ("KitOff",)),
                         _make("DevFeature_Kit", "DevFeature", ("KitOff",)), replace(_make("KitOff", "Kit"), enabled_by_default=False)]
        resolution = resolve_build_modules(list_manifest, DEV_CLIENT)
        self.assertEqual(resolution.list_active, ["SWGame"])
        for name in ("ExtFirst", "ExtSecond", "DevFeature_Kit"):
            self.assertTrue(resolution.map_reason[name].startswith("needs "), resolution.map_reason)

    def test_dev_only_shared_module_and_old_dependency(self) -> None:
        list_manifest = [_project(), _make("GameFramework", "GameFramework"), _make("GameFrameworkDev", "GameFramework", ("GameFramework",), configurations=("Dev",))]
        self.assertIn("GameFrameworkDev", resolve_build_modules(list_manifest, DEV_CLIENT).list_load_order)
        shipping = resolve_build_modules(list_manifest, BuildModuleContext("Windows", "Shipping", "Client", "Hub"))
        self.assertEqual(shipping.map_reason["GameFrameworkDev"], "not built for Shipping")
        old = [_project(), replace(_make("A", "Kit", ("B",)), list_dependency_min_version=("2.0.0",)), _make("B", "Kit")]
        with self.assertRaisesRegex(GeneratorError, "2.0.0 or later"):
            resolve_build_modules(old, DEV_CLIENT)


class ModuleTableTest(unittest.TestCase):
    MANIFESTS = [_project("Base"), _make("Base", "Kit", targets=("Client", "Server")), _make("Ui", "Kit", ("Base",)), replace(_make("Off", "Kit"), enabled_by_default=False)]

    def module_columns(self, list_manifest: list[ModuleManifest]) -> dict[str, list[str]]:
        context = BuildModuleContext("Windows", "Dev", "Game", "Hub")
        text = make_table_lines(list_manifest, context, resolve_build_modules(list_manifest, context))
        self.assertTrue(text[0].startswith("resolve\t"), text[0])
        return {fields[1]: fields for fields in (line.split("\t") for line in text[1:])}

    def test_table_orders_by_load_and_records_server_reasons(self) -> None:
        fields = self.module_columns(self.MANIFESTS)
        self.assertEqual(list(fields), ["Base", "SWGame", "Ui", "Off"])
        self.assertEqual({len(value) for value in fields.values()}, {10})
        self.assertEqual(fields["Ui"][6:9], ["Base", "", "not built for the Server target"])

    def test_header_quotes_each_line_and_static_builds_have_no_table(self) -> None:
        text = make_header_text(['module\ta "b" C:\\d'])
        self.assertIn('"module\\ta \\"b\\" C:\\\\d",', text)
        context = BuildModuleContext("Windows", "Shipping", "Client", "Hub", "DX12", "RHI_DX12")
        self.assertEqual(make_table_lines(self.MANIFESTS, context, resolve_build_modules(self.MANIFESTS, context)), [])

    def test_toggle_overrides_the_project(self) -> None:
        fields = self.module_columns(apply_toggle(self.MANIFESTS, "Off=on"))
        self.assertEqual(fields["Off"][5], "1")
        self.assertEqual(fields["Off"][7], "")
        with self.assertRaisesRegex(GeneratorError, "disabled by the project"):
            self.module_columns(apply_toggle(self.MANIFESTS, "Base=off"))
        with self.assertRaisesRegex(GeneratorError, "on|off"):
            apply_toggle(self.MANIFESTS, "Base")


class ModuleFolderRuleTest(unittest.TestCase):
    def test_folder_decides_the_module_name(self) -> None:
        kit = "Game/Framework/Kits/Genre/Casual/Rhythm"
        for name, kind, folder in (("Game_Rhythm", "Kit", kit), ("Game_Rhythm", "Kit", f"{kit}/Runtime"), ("Game_Client_Rhythm", "Kit", f"{kit}/Client"),
                                   ("Game_Server_Rhythm", "Kit", f"{kit}/Server"), ("Game_EditorPlugin_Rhythm", "EditorExtension", f"{kit}/Editor"),
                                   ("Game_EditorPlugin_Tools", "EditorExtension", "Game/Framework/Plugin/Editor/Tools"), ("SWGame", "Game", "Game/Samples/Hub"),
                                   ("EditorModule", "Editor", "Editor")):
            with self.subTest(folder=folder):
                self.assertIsNone(find_folder_problem(name, kind, folder))
        # 양성: 표 밖 하위 폴더 · 폴더와 다른 이름 · 종류 · 다른 접두 · 키트 밖 Kit · 게임 폴더 밖 Game
        for name, kind, folder in (("Game_Rhythm", "Kit", f"{kit}/Shared"), ("Game_Rhythm", "Kit", f"{kit}/Client"), ("Kit_Rhythm", "Kit", kit),
                                   ("Game_EditorPlugin_Rhythm", "Kit", f"{kit}/Editor"), ("Game_Rhythm", "Kit", "Game/Framework/Kits/Genre/Rhythm"),
                                   ("Game_Rhythm", "Kit", "Game/Framework/Runtime/Rhythm"), ("SWGame", "Game", "Game/Samples/Hub/Online")):
            with self.subTest(folder=folder, name=name):
                self.assertIsNotNone(find_folder_problem(name, kind, folder))


class ManifestDefaultTest(unittest.TestCase):
    def test_version_and_enabled_are_optional_and_still_checked(self) -> None:
        words = {"KINDS": ["Kit"], "TARGETS": ["Client", "Server"], "PLATFORMS": ["Windows"], "CONFIGURATIONS": ["Dev"]}
        with tempfile.TemporaryDirectory() as folder:
            source_dir = Path(folder)
            path = source_dir / "Game/Framework/Kits/Genre/Casual/Rhythm/Game_Rhythm.module.json"
            path.parent.mkdir(parents=True)
            data = {"_name": "Game_Rhythm", "_kind": "Kit", "_listConfiguration": ["Dev"], "_listTarget": ["Client"]}
            path.write_text(json.dumps(data), encoding="utf-8")
            manifest = read_module_manifest(path, source_dir, words)
            self.assertEqual((manifest.version, manifest.enabled_by_default), (DEFAULT_VERSION, True))
            path.write_text(json.dumps(data | {"_version": "2.1.0", "_bEnabledByDefault": False}), encoding="utf-8")
            manifest = read_module_manifest(path, source_dir, words)
            self.assertEqual((manifest.version, manifest.enabled_by_default), ("2.1.0", False))
            path.write_text(json.dumps(data | {"_version": "2"}), encoding="utf-8")
            with self.assertRaisesRegex(ConfigError, "_version"):
                read_module_manifest(path, source_dir, words)
            # 게임 의존 여부는 키트 공유 모듈만 적는다(기본 true)
            self.assertTrue(manifest.game_dependency)
            path.write_text(json.dumps(data | {"_bGameDependency": False}), encoding="utf-8")
            self.assertFalse(read_module_manifest(path, source_dir, words).game_dependency)
            client = path.parent / "Client/Game_Client_Rhythm.module.json"
            client.parent.mkdir()
            client.write_text(json.dumps(data | {"_name": "Game_Client_Rhythm", "_bGameDependency": False}), encoding="utf-8")
            with self.assertRaisesRegex(ConfigError, "_bGameDependency"):
                read_module_manifest(client, source_dir, words)


class RepositoryManifestTest(unittest.TestCase):
    def test_module_folder_is_written_from_the_cmake_root(self) -> None:
        text = make_cmake_text(ModuleTableTest.MANIFESTS, DEV_CLIENT, resolve_build_modules(ModuleTableTest.MANIFESTS, DEV_CLIENT))
        self.assertIn('set_property(GLOBAL PROPERTY SW_MODULE_Base_DIR "${CMAKE_SOURCE_DIR}/Source/Base")', text)

    def test_repository_resolves_for_the_dev_game_build(self) -> None:
        list_manifest = read_module_manifests(get_project_root() / "Source")
        resolution = resolve_build_modules(list_manifest, BuildModuleContext("Windows", "Dev", "Game", "Hub", prune_unused_kits=True))
        self.assertIn("SWGame", resolution.list_load_order)
        self.assertLess(resolution.list_load_order.index("GameFramework"), resolution.list_load_order.index("SWGame"))
        self.assertIn('set_property(GLOBAL PROPERTY SW_MODULE_SWGame_ACTIVE "ON")', make_cmake_text(list_manifest, DEV_CLIENT, resolution))


if __name__ == "__main__":
    unittest.main()
