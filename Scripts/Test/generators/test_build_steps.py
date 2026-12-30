"""
Scripts/Test/generators/test_build_steps.py

빌드 단계가 부르는 생성 명령(`build_steps.py` — 경로 칸 표 · 클라이언트 전용 형식 · 쿠커 코드 지문 · 입력이 바뀌었을 때만 쿠킹)과 서드파티 고지, 모듈 해석(`resolve-modules`) 검사.

실행: python -X utf8 Scripts/Test/generators/test_build_steps.py (CTest `Scripts.BuildSteps`).
"""

from __future__ import annotations

import concurrent.futures
import json
import multiprocessing
import os
import re
import sys
import tempfile
import unittest
from dataclasses import replace
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.config_file import ConfigError  # noqa: E402
from common.file_store import FileDigestCache  # noqa: E402
from common.key_tables import CookContractConfig, GeneratedFileKey  # noqa: E402
from common.module_manifest import (DEFAULT_VERSION, ModuleManifest, add_default_dependencies, add_game_kit_dependencies, find_folder_problem, find_genre_dependency_problem, is_game_kit, read_module_manifest,
                                    read_module_manifests)  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.script_command import CommandError  # noqa: E402
from generators.build_steps import (CookIfInputsChangedCommand, GENERATOR_PATH, REFLECTED_TYPE, compute_digest, compute_inputs_digest, drop_removed_games,
                                    make_cook_code_header, make_tool_version_text, merge_owners, read_built_owners, split_commands, update_table, write_table)  # noqa: E402
from generators.generator_output import GeneratorError  # noqa: E402
from generators.resolve_modules import (BuildModuleContext, apply_toggle, make_cmake_text, make_header_text, make_table_lines, resolve_build_modules,
                                        resolve_static_rhi_backend)  # noqa: E402
from generators.third_party_notices import collect_content_credits, make_notice_text  # noqa: E402


# ------------------------------------------------------------------------------
# AssetReferenceFieldList 회귀 검사 — 여러 빌드 폴더가 같은 표를 동시에 갱신해도 서로 다른 주인의 줄을 잃지 않는다(잠금 + 원자 교체).
# ------------------------------------------------------------------------------
OWNER_COUNT = 12


def _update_one_owner(arguments: tuple[str, int]) -> bool:
    """자식 프로세스 하나 — 주인 하나의 줄을 갈아 끼운다(빌드 폴더 하나의 생성 단계)."""
    table_path, owner_index = arguments
    return update_table(Path(table_path), {f"game:owner{owner_index}": ({f"Type{owner_index}._field"}, set())}, {f"owner{index}" for index in range(OWNER_COUNT)})


class AssetReferenceFieldListTest(unittest.TestCase):
    def test_parallel_updates_keep_every_owner(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            table_path = Path(folder) / "AssetReferenceFields.generated.json"
            table_path.write_text(json.dumps({"listOwner": [{"owner": "", "listProperty": ["Engine._path"]}]}) + "\n", encoding="utf-8")
            context = multiprocessing.get_context("spawn")
            with concurrent.futures.ProcessPoolExecutor(max_workers=OWNER_COUNT, mp_context=context) as pool:
                list(pool.map(_update_one_owner, [(str(table_path), index) for index in range(OWNER_COUNT)]))
            list_owner = json.loads(table_path.read_text(encoding="utf-8"))["listOwner"]
            set_owner = {entry["owner"] for entry in list_owner}
            self.assertEqual(set_owner, {""} | {f"game:owner{index}" for index in range(OWNER_COUNT)})
            self.assertEqual([path.name for path in Path(folder).iterdir()], [table_path.name])  # 임시 파일이 남지 않는다

    def test_unchanged_table_is_not_rewritten(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            table_path = Path(folder) / "AssetReferenceFields.generated.json"
            table_path.write_text(json.dumps({"listOwner": []}) + "\n", encoding="utf-8")
            self.assertTrue(update_table(table_path, {"game:a": ({"A._x"}, set())}, {"a"}))
            self.assertFalse(update_table(table_path, {"game:a": ({"A._x"}, set())}, {"a"}))

    def test_first_write_and_add_only(self) -> None:
        """빌드 폴더의 표는 첫 빌드에 없다. 서버 구성(add_only)은 클라이언트가 쓴 칸을 지우지 않는다."""
        with tempfile.TemporaryDirectory() as folder:
            table_path = Path(folder) / "build" / "table.json"
            self.assertTrue(update_table(table_path, {"game:a": ({"A._x", "A._render"}, {"A._render"})}, {"a"}))
            self.assertFalse(update_table(table_path, {"game:a": ({"A._x"}, set())}, {"a"}, add_only=True))
            self.assertTrue(update_table(table_path, {"game:a": ({"A._x"}, set())}, {"a"}))
            self.assertEqual(json.loads(table_path.read_text(encoding="utf-8"))["listOwner"], [{"owner": "game:a", "listProperty": ["A._x"]}])

    def test_table_of_older_key_shape_is_rebuilt(self) -> None:
        """키 이름을 바꾸기 전 빌드가 남긴 표(`listField` · `owners`)는 읽다 멈추지 않고 이 구성의 줄로 다시 쓴다."""
        with tempfile.TemporaryDirectory() as folder:
            table_path = Path(folder) / "table.json"
            for old_table in ({"listOwner": [{"owner": "game:a", "listField": ["A._old"]}]}, {"owners": [{"owner": "game:a", "properties": ["A._old"]}]}):
                table_path.write_text(json.dumps(old_table) + "\n", encoding="utf-8")
                self.assertTrue(update_table(table_path, {"game:a": ({"A._x"}, set())}, {"a"}, add_only=True))
                self.assertEqual(json.loads(table_path.read_text(encoding="utf-8"))["listOwner"], [{"owner": "game:a", "listProperty": ["A._x"]}])

    def test_table_carries_the_generated_marker(self) -> None:
        """표는 머리 칸 `_generated` 로 생성물임을 적는다 — 편집기 · 훅이 파일 이름 대신 이 칸을 본다."""
        with tempfile.TemporaryDirectory() as folder:
            table_path = Path(folder) / "table.json"
            table_path.write_text(json.dumps({"listOwner": []}) + "\n", encoding="utf-8")
            self.assertTrue(update_table(table_path, {"game:a": ({"A._x"}, set())}, {"a"}))
            self.assertEqual(json.loads(table_path.read_text(encoding="utf-8"))[GeneratedFileKey._generated], GENERATOR_PATH)

    def test_rows_of_removed_games_are_dropped(self) -> None:
        list_owner = [{"owner": ""}, {"owner": "Game_Kit"}, {"owner": "game:Kept"}, {"owner": "game:Removed"}]
        self.assertEqual([entry["owner"] for entry in drop_removed_games(list_owner, {"Kept"})], ["", "Game_Kit", "game:Kept"])

    def test_field_names_are_sorted_and_old_columns_go(self) -> None:
        """경로 칸 이름을 주인마다 한 목록으로 적고, 이 구성이 짓지 않은 주인의 옛 꼴별 칸도 떨군다."""
        with tempfile.TemporaryDirectory() as folder:
            list_path = Path(folder) / "AssetReferenceFields.list"
            list_path.write_text("_mesh\tMesh\tread\n_base\t-\tread\n_mesh\tMesh\tread\n", encoding="utf-8")
            inputs_path = Path(folder) / "inputs.txt"
            inputs_path.write_text(f"game:a\t{list_path}\n", encoding="utf-8")
            list_owner = merge_owners([{"owner": "game:b", "listProperty": ["_x"], "listTextField": ["_y"]}, {"owner": "game:c", "listProperty": []}], read_built_owners(inputs_path))
            self.assertEqual(list_owner, [{"owner": "game:a", "listProperty": ["_base", "_mesh"]}, {"owner": "game:b", "listProperty": ["_x"]}])

    def test_write_targets_come_from_the_use_column(self) -> None:
        """쓰는 자리(`write`)는 경로 칸 목록에도 남고 따로 한 목록이 된다. 이 구성이 짓지 않은 주인의 쓰는 자리 목록은 그대로다."""
        with tempfile.TemporaryDirectory() as folder:
            list_path = Path(folder) / "AssetReferenceFields.list"
            list_path.write_text("_outputFolder\t-\twrite\noutputFolder\t-\twrite\n_mesh\tMesh\tread\n", encoding="utf-8")
            inputs_path = Path(folder) / "inputs.txt"
            inputs_path.write_text(f"game:a\t{list_path}\n", encoding="utf-8")
            list_owner = merge_owners([{"owner": "game:b", "listProperty": ["_x", "_y"], "listWriteTargetProperty": ["_y"]}], read_built_owners(inputs_path))
            self.assertEqual(list_owner, [
                {"owner": "game:a", "listProperty": ["_mesh", "_outputFolder", "outputFolder"], "listWriteTargetProperty": ["_outputFolder", "outputFolder"]},
                {"owner": "game:b", "listProperty": ["_x", "_y"], "listWriteTargetProperty": ["_y"]},
            ])

    def test_lines_of_other_parser_versions_are_refused(self) -> None:
        """두 열 줄(옛 파서)과 모르는 쓰임은 짐작해 읽지 않는다."""
        for text in ("_mesh\tMesh\n", "_mesh\tMesh\tref\n", "_mesh\tMesh\tread\textra\n"):
            with self.subTest(text=text), tempfile.TemporaryDirectory() as folder:
                list_path = Path(folder) / "AssetReferenceFields.list"
                list_path.write_text(text, encoding="utf-8")
                inputs_path = Path(folder) / "inputs.txt"
                inputs_path.write_text(f"game:a\t{list_path}\n", encoding="utf-8")
                with self.assertRaises(ValueError):
                    read_built_owners(inputs_path)


# ------------------------------------------------------------------------------
# ClientOnlyTypes 생성 검사 — 리플렉션 형식만 이름을 뽑고, 같은 글이면 표를 다시 쓰지 않는다(Engine 의 .cpp 가 다시 컴파일되지 않는다).
# ------------------------------------------------------------------------------
HEADER = "REFLECT( Component )\nclass SW_API HudComponent : public Component\n{\n};\nREFLECT()\nstruct Marker\n{\n};\nclass NotReflected\n{\n};\n"


class ClientOnlyTypesTest(unittest.TestCase):
    def test_reflected_types_only(self) -> None:
        self.assertEqual(REFLECTED_TYPE.findall(HEADER), ["HudComponent", "Marker"])

    def test_value_types_are_listed(self) -> None:
        """값 형식(`REFLECT( Value )`)도 서버가 모르는 형식이다 — 빠지면 씬의 그 칸이 "이름을 바꾼 형식" 으로 읽힌다."""
        self.assertEqual(REFLECTED_TYPE.findall("REFLECT( Value )\nstruct SW_API SoundHandle\n{\n};\n"), ["SoundHandle"])

    def test_multi_line_reflect_arguments(self) -> None:
        header = 'REFLECT( Category = "Kit", DisplayName = "Avatar (client)",\n         Tooltip = "two lines" )\nclass SW_KIT_CLIENT_API AvatarComponent : public Component\n{\n};\n'
        self.assertEqual(REFLECTED_TYPE.findall(header), ["AvatarComponent"])

    def test_table_is_sorted_and_kept_when_unchanged(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "B.h").write_text(HEADER, encoding="utf-8")
            (root / "A.h").write_text("REFLECT()\nstruct Alpha\n{\n};\nREFLECT()\nstruct Marker\n{\n};\n", encoding="utf-8")
            output = root / "Bin" / "ClientOnlyTypeNames.gen.h"
            self.assertEqual(write_table([root / "B.h", root / "A.h"], output), 3)
            text = output.read_text(encoding="utf-8")
            self.assertEqual(re.findall(r'^\s+"(\w+)",$', text, re.M), ["Alpha", "HudComponent", "Marker"])
            self.assertIn("nullptr,", text)
            os.utime(output, (0, 0))
            write_table([root / "A.h", root / "B.h"], output)
            self.assertEqual(output.stat().st_mtime, 0, "같은 글이면 표를 다시 쓰지 않는다")

    def test_unread_reflect_stops(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            header = Path(folder) / "Odd.h"
            header.write_text("REFLECT() class Odd\n{\n};\n" + HEADER, encoding="utf-8")
            with self.assertRaisesRegex(CommandError, "Odd.h:1 "):
                write_table([header], Path(folder) / "ClientOnlyTypeNames.gen.h")

    def test_missing_header_stops(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            with self.assertRaises(OSError):
                write_table([Path(folder) / "Missing.h"], Path(folder) / "ClientOnlyTypeNames.gen.h")


# ------------------------------------------------------------------------------
# cook_code_digest 회귀 검사 — 셰이더 도구 버전 글이 DXC 와 Tint(dawn) 판을 모두 싣고, 하나라도 설치 기록에 없으면 오류다.
# 설치 기록은 쿠킹하는 트리플릿의 깔린 핵심 단락만 읽는다: 다른 트리플릿 · 지운 판(`not-installed`) · 기능 단락의 줄은 판이 아니고, 포트 판(`Port-Version`)은 판에 붙는다.
# ------------------------------------------------------------------------------
TRIPLET = "x64-windows"
MANIFEST = Path(__file__).resolve().parents[3] / "vcpkg.json"   # 실제 매니페스트 — 어느 트리플릿에 셰이더 도구를 까는지가 답이다
STATUS_TEXT = (
    "Package: directx-dxc\nVersion: 2025-02-20\nArchitecture: x64-windows\nStatus: install ok installed\n\n"
    "Package: dawn\nVersion: 20250621.085109\nArchitecture: x64-windows\nStatus: install ok installed\n\n"
    "Package: dawn\nFeature: tint-tools\nArchitecture: x64-windows\nStatus: install ok installed\n"
)
# 지운 옛 판 · 다른 트리플릿 판이 앞에 남은 기록(vcpkg 는 단락을 지우지 않고 상태만 바꾼다), 깔린 판은 포트 판이 붙는다
NOISY_STATUS_TEXT = (
    "Package: directx-dxc\nVersion: 2024-01-01\nArchitecture: x64-windows\nStatus: purge ok not-installed\n\n"
    "Package: directx-dxc\nVersion: 2023-05-05\nArchitecture: x64-linux\nStatus: install ok installed\n\n"
    "Package: directx-dxc\nVersion: 2025-02-20\nPort-Version: 2\nArchitecture: x64-windows\nStatus: install ok installed\n\n"
    "Package: dawn\nVersion: 20250621.085109\nPort-Version: 0\nArchitecture: x64-windows\nStatus: install ok installed\n"
)


def _write_status(folder: str, text: str) -> Path:
    status_path = Path(folder) / "status"
    status_path.write_text(text, encoding="utf-8")
    return status_path


class CookCodeDigestTest(unittest.TestCase):
    def test_tool_version_carries_dxc_and_tint(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            version = make_tool_version_text(_write_status(folder, STATUS_TEXT), TRIPLET, MANIFEST)
        self.assertEqual("directx-dxc 2025-02-20; dawn 20250621.085109", version)
        self.assertIn(f'kShaderCompilerVersion = "{version}"', make_cook_code_header({}, version))

    def test_reads_only_the_installed_paragraph_of_the_cooking_triplet(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            version = make_tool_version_text(_write_status(folder, NOISY_STATUS_TEXT), TRIPLET, MANIFEST)
        self.assertEqual("directx-dxc 2025-02-20#2; dawn 20250621.085109", version)

    def test_missing_tint_fails(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            status_path = _write_status(folder, "Package: directx-dxc\nVersion: 2025-02-20\nArchitecture: x64-windows\nStatus: install ok installed\n")
            with self.assertRaises(ValueError):
                make_tool_version_text(status_path, TRIPLET, MANIFEST)
            with self.assertRaises(ValueError):   # 다른 트리플릿에만 깔렸으면 없는 것이다
                make_tool_version_text(_write_status(folder, STATUS_TEXT), "x64-linux", MANIFEST)

    def test_package_the_manifest_leaves_out_reads_none(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            version = make_tool_version_text(_write_status(folder, STATUS_TEXT), "arm64-linux", MANIFEST)
        self.assertEqual("directx-dxc none; dawn none", version)

    def test_compile_flags_leave_the_shader_digest_alone(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            flags_path = root / "cmake" / "Toolchain" / "CompilerClang.cmake"
            flags_path.parent.mkdir(parents=True)
            flags_path.write_text("-ffp-contract=fast\n", encoding="utf-8")
            (root / "vcpkg.json").write_text("{}\n", encoding="utf-8")
            (root / "cooker.cpp").write_text("int x;\n", encoding="utf-8")
            before = compute_digest(root, "TextureImport", ["cooker.cpp"], FileDigestCache(root / "cache_before.json"))
            shader_before = compute_digest(root, "ShaderCompiler", ["cooker.cpp"], FileDigestCache(root / "cache_shader_before.json"))
            flags_path.write_text("-ffp-contract=off\n", encoding="utf-8")
            after = compute_digest(root, "TextureImport", ["cooker.cpp"], FileDigestCache(root / "cache_after.json"))
            shader_after = compute_digest(root, "ShaderCompiler", ["cooker.cpp"], FileDigestCache(root / "cache_shader_after.json"))
        self.assertNotEqual(before, after)
        self.assertEqual(shader_before, shader_after)

    def test_dependency_resolution_scripts_leave_every_digest_alone(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for relative in ("cmake/Toolchain/CompilerClang.cmake", "cmake/Toolchain/Vcpkg.cmake", "vcpkg.json", "cooker.cpp"):
                (root / relative).parent.mkdir(parents=True, exist_ok=True)
                (root / relative).write_text("x\n", encoding="utf-8")
            before = compute_digest(root, "TextureImport", ["cooker.cpp"], FileDigestCache(root / "cache_before.json"))
            (root / "cmake/Toolchain/Vcpkg.cmake").write_text("lock\n", encoding="utf-8")
            after = compute_digest(root, "TextureImport", ["cooker.cpp"], FileDigestCache(root / "cache_after.json"))
        self.assertEqual(before, after)


# ------------------------------------------------------------------------------
# 쿠킹 입력 지문 도구(`build_steps.py`) 회귀 검사 — 같으면 건너뛰고, 입력 · 실행 파일 · 출력이 바뀌면 다시 돌고, 실패한 뒤에는 반드시 다시 돈다.
# ------------------------------------------------------------------------------
def _touch_later(path: Path, text: str) -> None:
    """내용을 쓰고 수정 시각을 1 초 미룬다 — 같은 시각 칸에 떨어져 바뀜을 놓치지 않게."""
    path.write_text(text, encoding="utf-8")
    stat = path.stat()
    os.utime(path, ns=(stat.st_atime_ns, stat.st_mtime_ns + 1_000_000_000))


class CookIfInputsChangedTest(unittest.TestCase):
    def setUp(self) -> None:
        self._folder = tempfile.TemporaryDirectory()
        self.root = Path(self._folder.name)
        (self.root / "Content").mkdir()
        (self.root / "Bin" / "Logs").mkdir(parents=True)
        (self.root / "Content" / "a.xml").write_text("a", encoding="utf-8")
        (self.root / "Bin" / "App.exe").write_text("app", encoding="utf-8")
        self.counter = self.root / "count.txt"
        self.output = self.root / "Packs"

    def tearDown(self) -> None:
        self._folder.cleanup()

    def cook(self, exit_code: int = 0) -> int:
        # 명령: 출력 폴더에 팩을 쓰고 실행 횟수를 센다.
        script = (
            "import pathlib,sys;"
            f"p=pathlib.Path(r'{self.output}');p.mkdir(exist_ok=True);(p/'game.pak').write_text('pak',encoding='utf-8');"
            f"c=pathlib.Path(r'{self.counter}');c.write_text(str(int(c.read_text(encoding='utf-8')) + 1 if c.exists() else 1),encoding='utf-8');"
            f"sys.exit({exit_code})"
        )
        return CookIfInputsChangedCommand.main(["--stamp", str(self.root / "Cook.inputs"), "--input", str(self.root / "Content"),
                     "--binaries", str(self.root / "Bin"), "--output", str(self.output), "--", sys.executable, "-c", script])

    def runs(self) -> int:
        return int(self.counter.read_text(encoding="utf-8")) if self.counter.exists() else 0

    def test_skips_when_unchanged_and_runs_on_changes(self) -> None:
        self.assertEqual(self.cook(), 0)
        self.assertEqual(self.cook(), 0)
        self.assertEqual(self.runs(), 1)   # 두 번째는 건너뛴다
        (self.root / "Bin" / "run.log").write_text("log", encoding="utf-8")
        self.cook()
        self.assertEqual(self.runs(), 1)   # 실행 파일 폴더의 로그는 쿠커가 아니다
        _touch_later(self.root / "Content" / "a.xml", "changed")
        self.cook()
        self.assertEqual(self.runs(), 2)   # 입력이 바뀌었다
        _touch_later(self.root / "Bin" / "App.exe", "relinked")
        self.cook()
        self.assertEqual(self.runs(), 3)   # 쿠커가 바뀌었다
        (self.output / "game.pak").unlink()
        self.cook()
        self.assertEqual(self.runs(), 4)   # 출력을 지웠다
        (self.root / "Content" / "new.xml").write_text("n", encoding="utf-8")
        self.cook()
        self.assertEqual(self.runs(), 5)   # 새 입력 파일

    def test_binary_folder_ignores_runtime_folders(self) -> None:
        before = compute_inputs_digest([], [self.root / "Bin"])
        (self.root / "Bin" / "log.txt").write_text("run", encoding="utf-8")
        self.assertEqual(before, compute_inputs_digest([], [self.root / "Bin"]))

    def test_missing_binary_folder_equals_empty_folder(self) -> None:
        """없는 실행 파일 폴더는 빈 폴더와 같은 지문이다 — 배포 구성이 만들지 않는 `Bin/ThirdParty` 가 생기거나 지워져도 다시 굽지 않고, 쿠커 파일이 놓이면 바뀐다."""
        third_party = self.root / "Bin" / "ThirdParty"
        missing = compute_inputs_digest([], [self.root / "Bin", third_party])
        third_party.mkdir()
        self.assertEqual(missing, compute_inputs_digest([], [self.root / "Bin", third_party]))
        (third_party / "dxcompiler.dll").write_text("dxc", encoding="utf-8")
        self.assertNotEqual(missing, compute_inputs_digest([], [self.root / "Bin", third_party]))

    def test_failure_runs_again_next_time(self) -> None:
        self.assertNotEqual(self.cook(exit_code=3), 0)
        self.assertFalse((self.root / "Cook.inputs").exists())
        self.cook()
        self.assertEqual(self.runs(), 2)

    def test_split_commands(self) -> None:
        self.assertEqual(split_commands(["a", "b", "--then", "c"]), [["a", "b"], ["c"]])
        with self.assertRaises(ValueError):
            split_commands(["a", "--then"])


# ------------------------------------------------------------------------------
# 서드파티 고지의 콘텐츠 절 검사 — 배포 도메인의 출처 문서만 모으고(`dev/` 는 뺀다), 라이선스 전문이 고지에 그대로 실린다. 저장소의 OFL 글꼴 고지도 한 번 본다.
# ------------------------------------------------------------------------------
class ThirdPartyNoticesTest(unittest.TestCase):
    def test_shipped_domains_are_collected_and_dev_is_not(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for relative in ("engine/resource", "engine/dev", "game/hub/resource"):
                (root / relative).mkdir(parents=True)
                (root / relative / "credits.md").write_text(f"license of {relative}\n", encoding="utf-8")
            list_credits = collect_content_credits(root)
            self.assertEqual([domain for domain, _ in list_credits], ["engine", "game/hub"])
            text = make_notice_text([], root, (), list_credits)
        self.assertIn("license of engine/resource", text)
        self.assertIn("license of game/hub/resource", text)
        self.assertNotIn("license of engine/dev", text)

    def test_folder_without_credits_is_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as folder, self.assertRaises(GeneratorError):
            collect_content_credits(Path(folder))

    def test_repository_font_license_is_collected(self) -> None:
        text = make_notice_text([], Path(), (), collect_content_credits(get_project_root() / "Content"))
        self.assertIn("Reserved Font Name 'Pretendard'", text)
        self.assertIn("SIL OPEN FONT LICENSE Version 1.1 - 26 February 2007", text)


# ------------------------------------------------------------------------------
# 빌드 쪽 모듈 해석(`Scripts/generators/resolve_modules.py`) 회귀 검사.
#
# - 정적 모듈 구성은 고른 RHI 백엔드 하나만 켠다. 동적 구성은 모두 켠다. `auto` 는 쿠킹 표의 플랫폼 기본으로 풀리고, 표에 없는 이름 · 플랫폼은 멈춘다.
# - 키트의 클라이언트 모듈(`Game_Client_<X>`)은 전용 서버 구성에서 꺼지고 공유 키트(`Game_<X>`)는 켜진다. 실제 매니페스트를 읽은 대상으로 본다.
# - 게임이 공유 키트 `Game_<X>` 만 의존해도 짝(`Game_Client_<X>` · `Game_Server_<X>`)은 쓰는 키트다(정적 구성이 짝을 빼던 회귀).
# - 키트의 모듈 폴더(`<키트>/` · Runtime · Client · Server · Editor)가 이름 · 종류 · 구성 · 대상 · 늘 있는 의존을 정하고, 매니페스트가 그것을 적으면 구성을 세운다. 키트 밖은 폴더와 다른 이름이 선다.
# - 쓰지 않아 뺀 키트의 에디터 확장도 빠지고, 뺀 키트에 기대는 매니페스트는 모듈 표에서 빠진다.
# - 켜짐의 까닭(기본 · 프로젝트 · 플랫폼 · 구성 · 대상)과 따라 꺼지는 확장, 모듈 표의 글, 미리 보기의 켜기 / 끄기를 본다.
# - 빠진 · 꺼진 의존과 순환은 구성을 세운다. 저장소의 실제 매니페스트도 한 번 해석한다.
# ------------------------------------------------------------------------------
DEV_CLIENT = BuildModuleContext("Windows", "Dev", "Client", "Hub")


def _make(name: str, category: str, dependencies: tuple[str, ...] = (), targets: tuple[str, ...] = ("Client",), overrides: tuple[tuple[str, bool], ...] = (),
          configurations: tuple[str, ...] = ("Dev", "Shipping")) -> ModuleManifest:
    return ModuleManifest(Path(f"Source/{name}/{name}.module.json"), name, category, name, "1.0.0", ("Windows", "Linux"), configurations, targets, True,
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
    def test_dedicated_server_skips_the_tactics_client_module(self) -> None:
        map_target = {manifest.name: manifest.list_target for manifest in read_module_manifests(get_project_root() / "Source")}
        list_manifest = [_project(), _make("Game_Shared", "Kit", targets=map_target["Game_TacticsSRPG"]),
                         _make("Game_Client_Shared", "Kit", targets=map_target["Game_Client_TacticsSRPG"])]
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
        project = next(manifest for manifest in list_manifest if manifest.category == "Game")
        written = [row["_name"] for row in json.loads(project.path.read_text(encoding="utf-8"))["_listDependency"]]
        set_kit = {manifest.name for manifest in list_manifest if is_game_kit(manifest.name, manifest.category)}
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

    def test_dev_only_module_and_old_dependency(self) -> None:
        list_manifest = [_project(), _make("GameFramework", "GameFramework"), _make("GameFrameworkDev", "DevFeature", ("GameFramework",), configurations=("Dev",))]
        self.assertIn("GameFrameworkDev", resolve_build_modules(list_manifest, DEV_CLIENT).list_load_order)
        shipping = resolve_build_modules(list_manifest, BuildModuleContext("Windows", "Shipping", "Client", "Hub"))
        self.assertEqual(shipping.map_reason["GameFrameworkDev"], "not built for Shipping")
        old = [_project(), replace(_make("A", "Kit", ("B",)), list_dependency_min_version=("2.0.0",)), _make("B", "Kit")]
        with self.assertRaisesRegex(GeneratorError, "2.0.0 or later"):
            resolve_build_modules(old, DEV_CLIENT)

    def test_nothing_else_depends_on_a_dev_feature(self) -> None:
        # 개발 기능에 의존한 모듈은 그 리로드에 딸려 내려간다 — GameFrameworkDev 를 에디터 확장 넷이 의존해 리로드할 수 없던 꼴이다.
        list_feature = [_make("GameFramework", "GameFramework"), _make("GameFrameworkDev", "DevFeature", ("GameFramework",), configurations=("Dev",))]
        for category in ("Kit", "EditorExtension", "DevFeature"):
            with self.subTest(category=category), self.assertRaisesRegex(GeneratorError, "GameFrameworkDev"):
                resolve_build_modules([_project(), *list_feature, _make("User", category, ("GameFrameworkDev",), configurations=("Dev",))], DEV_CLIENT)

    def test_repository_game_framework_dev_is_a_dev_feature(self) -> None:
        map_manifest = {manifest.name: manifest for manifest in read_module_manifests(get_project_root() / "Source")}
        self.assertEqual(map_manifest["GameFrameworkDev"].category, "DevFeature")
        self.assertEqual([name for name, manifest in map_manifest.items() if "GameFrameworkDev" in manifest.list_dependency], [])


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
        for name, category, folder in (("Game_Rhythm", "Kit", kit), ("Game_Rhythm", "Kit", f"{kit}/Runtime"), ("Game_Client_Rhythm", "Kit", f"{kit}/Client"),
                                   ("Game_Server_Rhythm", "Kit", f"{kit}/Server"), ("Game_EditorPlugin_Rhythm", "EditorExtension", f"{kit}/Editor"),
                                   ("Game_EditorPlugin_Tools", "EditorExtension", "Game/Framework/Plugin/Editor/Tools"), ("SWGame", "Game", "Game/Samples/Hub"),
                                   ("EditorModule", "Editor", "Editor")):
            with self.subTest(folder=folder):
                self.assertIsNone(find_folder_problem(name, category, folder))
        # 양성: 표 밖 하위 폴더 · 플러그인의 폴더와 다른 이름 · 키트 밖 Kit · 게임 폴더 밖 Game
        for name, category, folder in (("Game_Rhythm", "Kit", f"{kit}/Shared"), ("Game_Tools", "EditorExtension", "Game/Framework/Plugin/Editor/Tools"),
                                   ("Game_Rhythm", "Kit", "Game/Framework/Kits/Genre/Rhythm"),
                                   ("Game_Rhythm", "Kit", "Game/Framework/Runtime/Rhythm"), ("SWGame", "Game", "Game/Samples/Hub/Online")):
            with self.subTest(folder=folder, name=name):
                self.assertIsNotNone(find_folder_problem(name, category, folder))

    def test_genre_kit_depends_on_its_genre_base_only(self) -> None:
        genre = "Game/Framework/Kits/Genre/Action"
        for name, folder, dependency in (("Game_Arena", f"{genre}/Arena", "Game_ActionBase"), ("Game_Client_Arena", f"{genre}/Arena/Client", "Game_Arena"),
                                         ("Game_Client_Arena", f"{genre}/Arena/Client", "Game_Client_ActionBase"), ("Game_EditorPlugin_Arena", f"{genre}/Arena/Editor", "Game_Arena"),
                                         ("Game_Client_ActionBase", f"{genre}/ActionBase/Client", "Game_ActionBase"), ("Game_Arena", f"{genre}/Arena", "GameFramework"),
                                         ("Game_Login", "Game/Framework/Kits/Feature/Online/Login", "Game_OnlineCore")):
            with self.subTest(name=name, dependency=dependency):
                self.assertIsNone(find_genre_dependency_problem(name, folder, (dependency,)))
        # 양성: 옆 키트 · 다른 장르의 바탕 · 바탕 → 키트 · 공유 모듈 → 클라이언트 짝
        for name, folder, dependency in (("Game_Arena", f"{genre}/Arena", "Game_ActionCombat"), ("Game_Arena", f"{genre}/Arena", "Game_RPGBase"),
                                         ("Game_ActionBase", f"{genre}/ActionBase", "Game_Arena"), ("Game_Arena", f"{genre}/Arena", "Game_Client_Arena")):
            with self.subTest(name=name, dependency=dependency):
                self.assertIn(dependency, find_genre_dependency_problem(name, folder, (dependency,)) or "")


class ManifestDefaultTest(unittest.TestCase):
    def test_version_and_enabled_are_optional_and_still_checked(self) -> None:
        words = {"TYPES": ["Kit"], "TARGETS": ["Client", "Server"], "PLATFORMS": ["Windows"], "CONFIGURATIONS": ["Dev", "Shipping"]}
        with tempfile.TemporaryDirectory() as folder:
            source_dir = Path(folder)
            path = source_dir / "Game/Framework/Kits/Genre/Casual/Rhythm/Game_Rhythm.module.json"
            path.parent.mkdir(parents=True)
            data: dict = {}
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
            client.write_text(json.dumps({"_bGameDependency": False}), encoding="utf-8")
            with self.assertRaisesRegex(ConfigError, "_bGameDependency"):
                read_module_manifest(client, source_dir, words)


class KitFolderDefaultTest(unittest.TestCase):
    WORDS = {"TYPES": ["Kit", "EditorExtension"], "TARGETS": ["Client", "Server"], "PLATFORMS": ["Windows"], "CONFIGURATIONS": ["Dev", "Shipping"]}
    KIT = "Game/Framework/Kits/Feature/World/Fishing"

    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.source_dir = Path(folder.name)

    def read(self, folder: str, name: str, data: dict) -> ModuleManifest:
        path = self.source_dir / folder / f"{name}.module.json"
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(data), encoding="utf-8")
        return read_module_manifest(path, self.source_dir, self.WORDS)

    def test_folder_fills_name_type_configuration_target_and_default_dependencies(self) -> None:
        extra = {"_listDependency": [{"_name": "Game_Extra"}]}
        list_manifest = add_default_dependencies([
            self.read(self.KIT, "Game_Fishing", {}), self.read(f"{self.KIT}/Client", "Game_Client_Fishing", extra),
            self.read(f"{self.KIT}/Server", "Game_Server_Fishing", {}), self.read(f"{self.KIT}/Editor", "Game_EditorPlugin_Fishing", {}),
            self.read("Game/Framework/Kits/Feature/Online/Alone/Server", "Game_Server_Alone", {})])   # 공유 모듈이 없는 키트
        columns = [(manifest.name, manifest.category, manifest.list_configuration, manifest.list_target, manifest.list_dependency) for manifest in list_manifest]
        both = ("Dev", "Shipping")
        self.assertEqual(columns, [
            ("Game_Fishing", "Kit", both, ("Client", "Server"), ("GameFramework",)),
            ("Game_Client_Fishing", "Kit", both, ("Client",), ("GameFramework", "Game_Extra", "Game_Fishing")),
            ("Game_Server_Fishing", "Kit", both, ("Server",), ("GameFramework", "Game_Fishing")),
            ("Game_EditorPlugin_Fishing", "EditorExtension", ("Dev",), ("Client",), ("EditorModule", "Game_Fishing")),
            ("Game_Server_Alone", "Kit", both, ("Server",), ("GameFramework",))])

    def test_writing_a_filled_value_stops(self) -> None:
        folder = f"{self.KIT}/Client"
        for data in ({"_name": "Game_Client_Fishing"}, {"_type": "Kit"}, {"_listConfiguration": ["Dev"]}, {"_listTarget": ["Client"]},
                     {"_listDependency": [{"_name": "GameFramework"}]}, {"_listDependency": [{"_name": "Game_Fishing"}]}):
            with self.subTest(data=data), self.assertRaisesRegex(ConfigError, "적지 않는다"):
                self.read(folder, "Game_Client_Fishing", data)
        # 판을 물을 때만 늘 있는 의존을 적는다 — 채운 것과 겹치지 않는다
        manifest = self.read(folder, "Game_Client_Fishing", {"_listDependency": [{"_name": "GameFramework", "_minVersion": "2.0.0"}]})
        self.assertEqual((manifest.list_dependency, manifest.list_dependency_min_version), (("GameFramework",), ("2.0.0",)))

    def test_wrong_folder_or_file_name_stops(self) -> None:
        with self.assertRaisesRegex(ConfigError, "키트 모듈 폴더는"):
            self.read(f"{self.KIT}/Shared", "Game_Fishing", {})
        with self.assertRaisesRegex(ConfigError, "Game_Client_Fishing.module.json"):
            self.read(f"{self.KIT}/Client", "Game_Fishing", {})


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
