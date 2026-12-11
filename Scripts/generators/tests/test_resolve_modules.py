"""
빌드 쪽 모듈 해석(`Scripts/generators/resolve_modules.py`) 회귀 검사.

- 정적 모듈 구성은 고른 RHI 백엔드 하나만 켠다. 동적 구성은 모두 켠다.
- 키트의 클라이언트 모듈(`Game_Client_<X>`)은 전용 서버 구성에서 꺼지고 공유 키트(`Game_<X>`)는 켜진다. 실제 매니페스트의 `_listTarget` 으로 본다.
- 게임이 공유 키트 `Game_<X>` 만 의존해도 짝(`Game_Client_<X>` · `Game_Server_<X>`)은 쓰는 키트다(정적 구성이 짝을 빼던 회귀).
- 키트 · 게임의 모듈 폴더(`<키트>/` · Runtime · Client · Server · Editor)가 모듈 이름 · 종류를 정하고, 다르면 구성을 세운다.
- 쓰지 않아 뺀 키트의 에디터 확장도 빠지고, 뺀 키트에 기대는 매니페스트는 `Bin/Modules` 카탈로그에서 빠진다.
- 빠진 · 꺼진 의존과 순환은 구성을 세운다. 저장소의 실제 매니페스트도 한 번 해석한다.

실행: python -X utf8 Scripts/generators/tests/test_resolve_modules.py (CTest `Scripts.ResolveModules`).
"""

from __future__ import annotations

import json
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.module_manifest import ModuleManifest, find_folder_problem, read_module_manifests  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from generators.generator_output import GeneratorError  # noqa: E402
from generators.resolve_modules import BuildModuleContext, make_cmake_text, resolve_build_modules  # noqa: E402

DEV_CLIENT = BuildModuleContext("Windows", "Dev", "Client", "Hub")


def make(name: str, kind: str, dependencies: tuple[str, ...] = (), targets: tuple[str, ...] = ("Client",), overrides: tuple[tuple[str, bool], ...] = (),
         configurations: tuple[str, ...] = ("Dev", "Shipping")) -> ModuleManifest:
    return ModuleManifest(Path(f"Source/{name}/{name}.module.json"), name, kind, name, "1.0.0", ("Windows", "Linux"), configurations, targets, True,
                          dependencies, tuple("0.0.0" for _ in dependencies), overrides)


def project(*dependencies: str, overrides: tuple[tuple[str, bool], ...] = ()) -> ModuleManifest:
    return make("SWGame", "Game", dependencies, targets=("Client", "Server"), overrides=overrides)


class StaticRHIActivationTest(unittest.TestCase):
    MANIFESTS = [project(), make("RHI_Vulkan", "RHI"), make("RHI_DX12", "RHI"), make("Game_Kit", "Kit")]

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
        list_manifest = [project(), make("Game_Shared", "Kit", targets=targets(self.KIT / "Game_TacticsSRPG.module.json")),
                         make("Game_Client_Shared", "Kit", targets=targets(self.KIT / "Client/Game_Client_TacticsSRPG.module.json"))]
        server = resolve_build_modules(list_manifest, BuildModuleContext("Windows", "Dev", "Server", "Hub"))
        self.assertEqual((server.map_reason.get("Game_Shared"), server.map_reason.get("Game_Client_Shared")), (None, "not built for the Server target"))
        self.assertLessEqual({"Game_Shared", "Game_Client_Shared"}, set(resolve_build_modules(list_manifest, DEV_CLIENT).list_active))


class UsedKitPairTest(unittest.TestCase):
    PRUNE = BuildModuleContext("Windows", "Dev", "Game", "Hub", prune_unused_kits=True)

    def test_shared_kit_dependency_keeps_its_pair_modules(self) -> None:
        list_manifest = [project("Game_Tactics"), make("Game_Tactics", "Kit"), make("Game_Client_Tactics", "Kit"), make("Game_Server_Tactics", "Kit", targets=("Server",))]
        self.assertEqual(resolve_build_modules(list_manifest, self.PRUNE).list_unused, [])

    def test_unused_kit_takes_its_pair_and_extension_out_of_the_catalog(self) -> None:
        # Game_Solo 는 짝 매니페스트가 없다. Game_Idle 은 쓰지 않으니 짝 · 에디터 확장(그 확장에 기대는 확장까지)도 쓰지 않는다.
        # 클라이언트 구성에서 대상이 맞지 않아 꺼진 Game_Server_Idle 은 뺀 키트에 기대므로 카탈로그에서 빠진다.
        list_manifest = [project("Game_Solo"), make("Game_Solo", "Kit"), make("Game_Idle", "Kit"), make("Game_Client_Idle", "Kit"), make("EditorModule", "Editor", configurations=("Dev",)),
                         make("Game_EditorPlugin_Idle", "EditorExtension", ("EditorModule", "Game_Idle"), configurations=("Dev",)),
                         make("Game_EditorPlugin_IdleMore", "EditorExtension", ("EditorModule", "Game_EditorPlugin_Idle"), configurations=("Dev",)),
                         make("Game_Server_Idle", "Kit", ("Game_Idle",), targets=("Server",)),
                         make("DevFeature_Idle", "DevFeature", ("Game_Idle",), configurations=("Dev",))]
        resolution = resolve_build_modules(list_manifest, BuildModuleContext("Windows", "Dev", "Client", "Hub", prune_unused_kits=True))
        # 개발 기능도 확장처럼 쓰는 쪽이 아니다 — 키트를 살리지 않고 따라 빠진다.
        self.assertEqual(resolution.list_unused, ["Game_Client_Idle", "Game_Idle", "Game_EditorPlugin_Idle", "Game_EditorPlugin_IdleMore", "DevFeature_Idle"])
        self.assertTrue(resolution.map_reason["Game_EditorPlugin_IdleMore"].startswith("needs Game_EditorPlugin_Idle"), resolution.map_reason)
        self.assertEqual(resolution.map_reason["Game_Server_Idle"], "not built for the Client target")
        self.assertEqual(resolution.list_catalog, ["SWGame", "Game_Solo", "EditorModule"])
        self.assertEqual(resolution.list_load_order, ["EditorModule", "Game_Solo", "SWGame"])


class BrokenGraphTest(unittest.TestCase):
    def test_missing_inactive_dependency_and_cycle_stop_configure(self) -> None:
        cases = {"no manifest": [project("Game_Gone")],
                 "is disabled by the project": [project("Game_Off", overrides=(("Game_Off", False),)), make("Game_Off", "Kit")],
                 "cycle": [project(), make("Game_A", "Kit", ("Game_B",)), make("Game_B", "Kit", ("Game_A",))],
                 "unknown module": [project(overrides=(("Game_Nowhere", True),))]}
        for expected, list_manifest in cases.items():
            with self.subTest(case=expected), self.assertRaises(GeneratorError) as context:
                resolve_build_modules(list_manifest, DEV_CLIENT)
            self.assertIn(expected, str(context.exception))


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


class RepositoryManifestTest(unittest.TestCase):
    def test_repository_resolves_for_the_dev_game_build(self) -> None:
        list_manifest = read_module_manifests(get_project_root() / "Source")
        resolution = resolve_build_modules(list_manifest, BuildModuleContext("Windows", "Dev", "Game", "Hub", prune_unused_kits=True))
        self.assertIn("SWGame", resolution.list_load_order)
        self.assertLess(resolution.list_load_order.index("GameFramework"), resolution.list_load_order.index("SWGame"))
        self.assertIn('set_property(GLOBAL PROPERTY SW_MODULE_SWGame_ACTIVE "ON")', make_cmake_text(list_manifest, resolution))


if __name__ == "__main__":
    unittest.main()
