"""
묶음 검증 기록(`verify_record.py`) — 단계 건너뛰기 판정 · 진 테스트 이어 돌기 판정 · pre-push 게이트 · 실패 요약 · 진행 줄, 그리고 설치하는 pre-push 훅이 검사 뒤 Git LFS 로 넘기는지.

실행: python -X utf8 Scripts/verify/tests/test_verify_record.py (CTest `Scripts.VerifyRecord`). git 은 추적 파일 목록과 훅 테스트의 임시 저장소에만 쓴다.
"""

from __future__ import annotations

import contextlib
import io
import re
import shutil
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Callable
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from verify.verify_record import (  # noqa: E402
    FAILED_TESTS_FILE, FAILURES_HEAD, FAILURES_SEEN, FAILURES_TABLE, OK_FILE, STAGES_FILE, VerifyFailure, append_failures, decide_scope_base, decide_skip, find_unverified_pushes, format_duration,
    clear_stage, format_remaining, is_non_input, find_resume_point, list_resume_records, LoadGroupRecord, read_failed_tests, read_load_groups, read_passed_stages, read_stages, update_load_groups, reset_failures, run_failures, write_failed_tests, write_ok, write_stage,
)
from verify import verify_record  # noqa: E402
from environment_setup.git_hooks import install_pre_commit_hook  # noqa: E402
from common.verify_config import read_verify_list  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.run_process import run_process  # noqa: E402
from common.script_command import COMMANDS, CommandError  # noqa: E402
from common.git import list_tracked_files, run_git_or_raise  # noqa: E402


class VerifyRecordTest(unittest.TestCase):
    def test_scope_base_is_newest_passed_commit_between_pushed_and_head(self) -> None:
        # 이력 old → o(origin/main) → a → b → h(HEAD). 갈래 x 는 o 에서 갈라져 h 의 조상이 아니다. 값은 그 커밋의 조상(자신 포함) 모음이다.
        map_ancestor = {"old": {"old"}, "o": {"old", "o"}, "a": {"old", "o", "a"}, "b": {"old", "o", "a", "b"}, "h": {"old", "o", "a", "b", "h"}, "x": {"old", "o", "x"}}

        def decide(map_stage: dict[str, str], *records: str) -> tuple[str, str]:
            return decide_scope_base(map_stage, records, "o", "h", lambda ancestor, descendant: ancestor in map_ancestor[descendant])

        self.assertEqual(decide({}, "tidy")[0], "o", "기록이 없으면 push 한 커밋")
        self.assertEqual(decide({"tidy": "a"}, "tidy")[0], "a")
        self.assertEqual(decide({"tidy": "old"}, "tidy")[0], "o", "push 한 커밋보다 앞선 기록은 범위를 넓힌다")
        self.assertEqual(decide({"tidy": "x"}, "tidy")[0], "o", "HEAD 의 조상이 아닌 기록(다른 갈래 · 되감은 커밋)은 쓰지 않는다")
        self.assertEqual(decide({"changed": "a", "gpu-release": "b"}, "changed", "gpu-release")[0], "b", "여러 기록 가운데 가장 새것")
        self.assertEqual(decide({"changed": "b", "gpu-release": "a"}, "changed", "gpu-release")[0], "b")
        self.assertEqual(decide({"tidy": "b", "build": "h"}, "tidy")[0], "b", "다른 단계의 기록은 보지 않는다")
        self.assertIn("tidy 가 b", decide({"tidy": "b"}, "tidy")[1])

    def test_skip_and_push_checks(self) -> None:
        prefixes = ["docs/", ".claude/skills/", ".gitignore"]
        assert is_non_input("docs/NEXT.md", prefixes) and is_non_input(".gitignore", prefixes)
        assert is_non_input("Content/common/resource/credits.md", prefixes), "문서는 목록 밖 폴더에서도 입력이 아니다"
        assert not is_non_input("docs.txt", prefixes) and not is_non_input("Source/.gitignore", prefixes), "파일 줄은 그 경로 하나만"
        assert decide_skip("cpu", "b" * 40, {"cpu": "a" * 40}, ["docs/x.md", ".claude/skills/p/SKILL.md"], prefixes)[0]
        assert not decide_skip("cpu", "b" * 40, {"cpu": "a" * 40}, ["docs/x.md", "Source/a.cpp"], prefixes)[0], "입력이 하나라도 바뀌면 돈다"
        assert not decide_skip("cpu", "b" * 40, {}, [], prefixes)[0], "기록이 없으면 돈다"
        assert not decide_skip("cpu", "b" * 40, {"cpu": "a" * 40}, None, prefixes)[0], "견주지 못하면 돈다"
        assert decide_skip("cpu", "a" * 40, {"cpu": "a" * 40}, None, prefixes)[0], "같은 커밋은 건너뛴다"
        glob = ["Scripts/lint/**/*.json"]
        assert is_non_input("Scripts/lint/tables/LayersBaseline.json", glob)
        assert not is_non_input("Scripts/lint/rules/layers.py", glob) and not is_non_input("Scripts/verify/Verify.json", glob), "글롭은 적은 모양만 덮는다"
        # build 의 하위 일(preflight_run `_is_step_covered`) — 저장소 목록으로. 린트 기준선만 바뀐 커밋은 통과한 빌드를 다시 돌지 않는다(2026-11-30 3f83874e94)
        list_real = read_verify_list("_nonInputPaths", get_project_root())
        record = {"build.Ninja-Release": "a" * 40}
        assert decide_skip("build.Ninja-Release", "b" * 40, record, ["Scripts/lint/tables/MagicLiteralsBaseline.json"], list_real)[0]
        assert not decide_skip("build.Ninja-Release", "b" * 40, record, ["Scripts/lint/tables/MagicLiteralsBaseline.json", "Source/a.cpp"], list_real)[0]
        assert not decide_skip("build.Ninja-Release", "b" * 40, record, ["Config/Build/Layers/EngineLayers.toml"], list_real)[0], "구성이 읽는 표는 입력이다"
        assert not decide_skip("build.Ninja-Release", "b" * 40, record, ["Config/Build/ContentFolders.json"], list_real)[0], "구성이 생성 헤더를 짓는 표다"
        assert decide_skip("build.Ninja-Release", "b" * 40, record, ["Content/common/resource/credits.md", "Test/Integration/README.md"], list_real)[0], "문서는 어느 폴더든 입력이 아니다"
        protected = ["refs/heads/main"]
        good, bad = "a" * 40, "b" * 40
        assert find_unverified_pushes([f"refs/heads/w {good} refs/heads/main {bad}"], good, protected) == []
        assert len(find_unverified_pushes([f"refs/heads/w {bad} refs/heads/main {good}"], good, protected)) == 1
        assert len(find_unverified_pushes([f"(delete) {'0' * 40} refs/heads/main {good}"], good, protected)) == 1, "보호 ref 지우기는 막는다"
        assert find_unverified_pushes([f"refs/heads/w {bad} refs/heads/w {good}"], good, protected) == [], "보호하지 않는 ref 는 보지 않는다"
        assert len(find_unverified_pushes([f"refs/heads/w {bad} refs/heads/main {good}"], "", protected)) == 1, "기록이 없으면 막는다"
        line = f"refs/heads/w {bad} refs/heads/main {good}"
        assert find_unverified_pushes([line], good, protected, lambda sha: sha == bad) == [], "검증한 커밋의 후손 중 입력이 아닌 파일만 바뀐 것은 덮는다"
        assert len(find_unverified_pushes([line], good, protected, lambda sha: False)) == 1, "덮지 못하면 막는다"

    def test_verify_script_change_runs_only_stages_using_it(self) -> None:
        """검증 스크립트만 바뀐 커밋은 그 스크립트를 실행하는 단계만 다시 돈다. 단계가 쓰는 최상위 정의가 그대로면 파일이 바뀌어도 그 단계의 입력이 아니다
        (`verify_record._read_stage_scripts`). 판정은 진짜 `read_skip_decision` 과 이 저장소의 단계 표 · 스크립트다(기록 파일 · git 만 가짜)."""
        root, old, sha = get_project_root(), "b" * 40, "a" * 40
        list_record = ["build", "build.shipping", "changed", "cpu", "cpu.server", "gpu-release", "load", "linux", "periodic"]
        stages, context, budget, test = (f"Scripts/verify/{name}" for name in ("preflight_stages.py", "stage_context.py", "load_budget.py", "tests/test_preflight.py"))

        def list_rerun(path: str, mark: str | None) -> list[str]:
            """통과한 커밋 뒤 @p path 하나만 바뀌었을 때 다시 도는 기록. 옛 글은 지금 글의 @p mark 줄 아래에 줄 하나가 더 있던 것이다(None 이면 옛 판에 없던 파일)."""
            text = (root / path).read_text(encoding="utf-8")
            before = None if mark is None else text.replace(mark, f"{mark}    old_line = 1\n" if mark.endswith(":\n") else f"{mark}# 옛 주석\n")
            self.assertNotEqual(before, text, mark)
            map_blob = {f"{sha}:{path}": text.encode("utf-8"), f"{old}:{path}": None if before is None else before.encode("utf-8")}
            with mock.patch.object(verify_record, "get_main_working_tree", return_value=root), mock.patch.object(verify_record, "read_stages", return_value=dict.fromkeys(list_record, old)), \
                    mock.patch.object(verify_record, "list_changed_between", return_value=(path,)), \
                    mock.patch.object(verify_record, "read_blobs", side_effect=lambda cwd, list_spec: {spec: map_blob[spec] for spec in list_spec}):
                return [record for record in list_record if not verify_record.read_skip_decision(root, record, sha)[0]]

        self.assertEqual(list_rerun(stages, "class LoadStage(Stage):\n"), ["load", "periodic"], "load 단계만 고치면 build · cpu · gpu-release 는 건너뛴다(주기 검증은 load 를 부른다)")
        rerun = list_rerun(stages, "class ShippingBuildJob(Job):\n")
        self.assertLessEqual({"build", "build.shipping"}, set(rerun), "build 의 갈래를 고치면 build 와 그 하위 일이 다시 돈다")
        self.assertFalse({"changed", "gpu-release", "load", "linux"} & set(rerun), rerun)
        self.assertEqual(list_rerun(stages, "from __future__ import annotations\n"), [], "주석만 바뀐 파일은 어느 단계의 입력도 아니다")
        self.assertEqual(list_rerun(context, "class StageContext:\n"), list_record, "모든 단계가 쓰는 정의를 고치면 다 돈다")
        self.assertEqual(list_rerun(budget, None), ["load", "periodic"], "`load-budget` 은 load 만 띄운다")
        self.assertEqual(list_rerun(test, None), ["gpu-release"], "스크립트 자체 테스트는 Release ctest 만 돈다(`Stage.script_inputs`)")
        self.assertIn("linux", list_rerun("Scripts/verify/linux_verify.py", None))
        self.assertIn("build", list_rerun("Scripts/verify/shipping_check.py", None), "`preflight shipping-check` 가 부른다")
        self.assertEqual(list_rerun("Scripts/verify/__init__.py", None), list_record, "패키지 표지는 가리지 않는다")

    def test_only_verify_folder_runs_verify_commands(self) -> None:
        """`_read_stage_scripts` 는 Scripts/verify 의 코드만 따라간다. 그 폴더의 명령을 다른 폴더의 스크립트나 CMake(빌드 · ctest 항목)가 부르게 되면 그 단계의 입력을 놓치므로 여기서 진다
        (그때는 부르는 쪽을 뿌리에 더한다)."""
        root = get_project_root()
        names = "|".join(re.escape(name) for name, entry in COMMANDS.items() if entry.module.startswith("verify."))
        literal, cmake_call = re.compile(rf"""["'](?:{names})["']"""), re.compile(rf"""(?:Scripts"?[\s;]+|sw_run_scripts_command\(\s*)(?:{names})\b""")
        list_script = [path for path in list_tracked_files(root, "Scripts/*.py") if not path.startswith(verify_record.VERIFY_SCRIPT_FOLDER) and "/tests/" not in path]
        list_found = [path for path in list_script if path != "Scripts/common/script_command.py" and literal.search((root / path).read_text(encoding="utf-8"))]
        for path in list_tracked_files(root, "*.cmake", "*CMakeLists.txt"):
            list_code = [line.split("#")[0] for line in (root / path).read_bytes().decode("utf-8", "replace").splitlines()]
            list_found += [path] if any(cmake_call.search(line) for line in list_code) else []
        self.assertEqual(list_found, [])

    def test_failure_row_keeps_every_cell_on_one_line_and_broken_seen_count_stops(self) -> None:
        row = VerifyFailure("changed", "a\nb", "Crash", "r", "dx12", "x\n.log", "", "10:00:00", "App.exe\n-x").format_row()
        self.assertEqual(row, "| 10:00:00 | changed | a b | dx12 | Crash | r | x .log | - | App.exe -x |", "항목 · 로그 · 명령의 줄바꿈이 표 줄을 가르지 않는다(자르지는 않는다)")
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            reset_failures(root)
            with mock.patch("verify.verify_record.get_main_working_tree", return_value=root):
                self.capture(run_failures, root, True)
                self.assertEqual((root / FAILURES_SEEN).read_text(encoding="utf-8"), "0", "본 줄 수는 원자 교체로 쓴다")
                (root / FAILURES_SEEN).write_text("", encoding="utf-8")
                with self.assertRaises(CommandError, msg="깨진 줄 수는 0 으로 읽지 않고 까닭과 함께 멈춘다"):
                    self.capture(run_failures, root, True)

    def test_failure_summary_shows_new_lines_only(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            reset_failures(root)
            append_failures(root, [VerifyFailure("changed", "a|b", "Crash", "보고 없이 끝났다\n둘째 줄", "dx12", "x.log", "c.dmp", "10:00:00", "App.exe -s=a | b")])
            with mock.patch("verify.verify_record.get_main_working_tree", return_value=root):
                self.assertEqual(self.capture(run_failures, root, True), ["| 시각 | 단계 | 항목 | 백엔드 | 종류 | 까닭 | 로그 | 덤프 | 다시 돌릴 명령 |", FAILURES_HEAD[1],
                                                                          "| 10:00:00 | changed | a\\|b | dx12 | Crash | 보고 없이 끝났다 | x.log | c.dmp | App.exe -s=a \\| b |",
                                                                          f"실패 1 건 (새것 1) — {root / FAILURES_TABLE}"])
                append_failures(root, [VerifyFailure("gpu-release", "Scenario.x", "Failed", "ctest Failed", time="10:01:00")])
                self.assertEqual(self.capture(run_failures, root, True)[2:], ["| 10:01:00 | gpu-release | Scenario.x | - | Failed | ctest Failed | - | - | - |",
                                                                              f"실패 2 건 (새것 1) — {root / FAILURES_TABLE}"], "본 줄은 다시 찍지 않는다")
                self.assertEqual(self.capture(run_failures, root, True), [f"실패 2 건 (새것 0) — {root / FAILURES_TABLE}"])
                self.assertEqual(len(self.capture(run_failures, root, False)), 5, "--new 없이는 모두")
                reset_failures(root)
                self.assertEqual(self.capture(run_failures, root, True), [f"실패 0 건 (새것 0) — {root / FAILURES_TABLE}"], "비우면 본 줄 수도 처음부터")
            self.assertEqual((root / FAILURES_TABLE).read_text(encoding="utf-8").splitlines(), list(FAILURES_HEAD))
        failure = VerifyFailure.from_report("gpu-release", {"name": "game.s", "result": "Failed", "backend": "Vulkan", "reason": "r",
                                                            "reproduce": "App.exe \"-log-file=D:/nowhere/s.log\" -vk"})
        self.assertEqual((failure.item, failure.kind, failure.reason, failure.log, failure.dump), ("game.s", "Failed", "r", "D:/nowhere/s.log", ""))
        self.assertEqual(failure.rerun, "App.exe \"-log-file=D:/nowhere/s.log\" -vk", "다시 돌릴 명령은 보고의 재현 명령")
        self.assertEqual(VerifyFailure.from_report("linux", {"name": "s", "result": "Failed"}, "py -3 -m Scripts linux-verify rerun editor").rerun, "py -3 -m Scripts linux-verify rerun editor")
        [quarantine] = VerifyFailure.from_quarantine_problems("quarantine", ["Net.x: 만료 2026-11-01 이 지났다"])
        self.assertEqual((quarantine.item, quarantine.rerun), ("Scripts/verify/Quarantine.json", "bash Scripts/verify/preflight.sh --dry-run"))
        self.assertEqual([format_duration(seconds) for seconds in (5, 65, 3725)], ["5초", "1분 05초", "1시간 02분"])
        self.assertEqual((format_remaining(0, 4, 10), format_remaining(1, 4, 10), format_remaining(4, 4, 10)), ("", "30초", ""))

    @staticmethod
    def capture(function: Callable[..., object], *arguments: object) -> list[str]:
        stream = io.StringIO()
        with contextlib.redirect_stdout(stream):
            function(*arguments)
        return stream.getvalue().splitlines()

    def test_resume_needs_failed_commit_between_floor_and_head(self) -> None:
        """이어 돌 기록: 진 이름이 있고 진 커밋이 범위 기준의 자손이면서 HEAD 의 조상인 칸만이다. 소스가 바뀌었는지는 보지 않는다."""
        # 이력 old → o(범위 기준) → a(진 커밋) → h(HEAD). 갈래 x 는 o 에서 갈라져 h 의 조상이 아니다.
        map_ancestor = {"old": {"old"}, "o": {"old", "o"}, "a": {"old", "o", "a"}, "h": {"old", "o", "a", "h"}, "x": {"old", "o", "x"}}

        def fake_git(arguments: list[str], cwd: Path | None = None) -> mock.Mock:
            _, _, ancestor, descendant = arguments
            return mock.Mock(return_code=0 if ancestor in map_ancestor[descendant] else 1)

        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            with mock.patch("verify.verify_record.get_main_working_tree", return_value=root), mock.patch("verify.verify_record.run_git", side_effect=fake_git):
                write_failed_tests(root, "cpu.nogpu", "a", ["UnitTests.3", "UnitTests.3"])
                write_failed_tests(root, "cpu.server", "x", ["SessionTest.Login"])
                write_failed_tests(root, "gpu-release", "old", ["Scenario.login"])
                write_failed_tests(root, "linux", "a", ["unit"])
                self.assertEqual(list_resume_records(root, "h", "cpu", "o"), {"cpu.nogpu": ("a", ("UnitTests.3",))}, "다른 갈래(x)의 진 커밋 · 같은 단계가 아닌 칸은 잇지 않는다")
                self.assertEqual(list_resume_records(root, "h", "gpu-release", "o"), {}, "범위 기준보다 앞선 진 커밋은 옛 실행의 것이다")
                self.assertEqual(list_resume_records(root, "h", "gpu-release", "old"), {"gpu-release": ("old", ("Scenario.login",))})
                self.assertEqual(find_resume_point(root, "h", "linux", "o"), ("a", ("unit",)))
                self.assertIsNone(find_resume_point(root, "h", "cpu", "o"), "칸 이름이 정확히 같을 때만 한 칸을 돌려준다")
                write_failed_tests(root, "linux", "a", [])
                self.assertIsNone(find_resume_point(root, "h", "linux", "o"), "통과하면 칸을 지운다")

    def test_record_files_round_trip(self) -> None:
        """기록 파일 쓰기 · 읽기를 임시 폴더로. 깨진 기록은 빈 것으로 덮지 않는다."""
        base, head, old = "a" * 40, "c" * 40, "b" * 40
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            with mock.patch("verify.verify_record.get_main_working_tree", return_value=root):
                for stage in ("build", "changed"):
                    write_stage(root, stage, old)
                write_stage(root, "cpu", base)
                self.assertEqual(read_stages(root), {"build": old, "changed": old, "cpu": base})
                write_stage(root, "build.Ninja-Release", base)
                clear_stage(root, "build.Ninja-Release")
                clear_stage(root, "build.Ninja-Release")   # 없는 기록을 지워도 된다
                self.assertEqual(read_stages(root), {"build": old, "changed": old, "cpu": base}, "다시 도는 하위 일은 옛 기록을 지운다")
                write_failed_tests(root, "gpu-release", base, ["UnitTests.3", "Scenario.login", "UnitTests.3"])
                self.assertEqual(read_failed_tests(root)["gpu-release"], {"sha": base, "tests": ["Scenario.login", "UnitTests.3"]})
                self.assertEqual(read_passed_stages(root, "gpu-release", base), (), "통과한 단계를 적지 않은 기록은 체인을 통째로 돌게 한다")
                write_failed_tests(root, "gpu-release", base, ["Scenario.hub"], ["game/b.scenario.xml", "game/a.scenario.xml", "game/b.scenario.xml"])
                self.assertEqual(read_failed_tests(root)["gpu-release"], {"sha": base, "tests": ["Scenario.hub"], "passed_stages": ["game/a.scenario.xml", "game/b.scenario.xml"]})
                self.assertEqual(read_passed_stages(root, "gpu-release", base), ("game/a.scenario.xml", "game/b.scenario.xml"))
                self.assertEqual(read_passed_stages(root, "gpu-release", head), (), "통과한 단계는 그 진 커밋에 묶인다 - 다른 커밋의 기록으로 단계를 빼지 않는다")
                self.assertEqual(read_passed_stages(root, "linux", base), (), "다른 칸의 기록을 읽지 않는다")
                write_failed_tests(root, "gpu-release", head, ["Scenario.hub"])
                self.assertEqual(read_passed_stages(root, "gpu-release", head), (), "다시 진 실행이 통과한 단계를 적지 않으면 앞 기록의 단계가 남지 않는다")
                write_failed_tests(root, "gpu-release", base, [], ["game/a.scenario.xml"])
                self.assertEqual(read_failed_tests(root), {}, "통과하면 칸을 지운다")
                write_ok(root, head)
                self.assertEqual((root / OK_FILE).read_text(encoding="utf-8"), head + "\n")
                self.assertEqual(sorted(path.name for path in (root / STAGES_FILE).parent.iterdir()), sorted([STAGES_FILE.name, FAILED_TESTS_FILE.name, OK_FILE.name]), "임시 파일이 남지 않는다")
                (root / STAGES_FILE).write_text('{"build": "', encoding="utf-8")   # 반쯤 쓴 기록
                with self.assertRaisesRegex(CommandError, "stages.json 가 깨졌다"):
                    read_stages(root)
                with self.assertRaises(CommandError):
                    write_stage(root, "cpu", head)
                self.assertEqual((root / STAGES_FILE).read_text(encoding="utf-8"), '{"build": "', "깨진 기록을 빈 것으로 덮지 않는다")

    def test_load_groups_round_trip(self) -> None:
        with tempfile.TemporaryDirectory() as folder, mock.patch("verify.verify_record.get_main_working_tree", return_value=Path(folder)):
            self.assertEqual(read_load_groups(Path(folder)), {})
            record = LoadGroupRecord(2, True, {"S.load.a.x1": 12.5})
            update_load_groups(Path(folder), lambda map_record: map_record.update({"S.load.a": record, "S.load.b": LoadGroupRecord()}))
            update_load_groups(Path(folder), lambda map_record: map_record.pop("S.load.b"))
            self.assertEqual(read_load_groups(Path(folder)), {"S.load.a": record})

    def test_pre_push_hook_checks_then_hands_refs_to_lfs(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_git_or_raise(["init", "--quiet"], cwd=root)   # 훅 폴더를 `git rev-parse` 로 묻는다 — 빈 `.git` 폴더로는 저장소가 아니다
            self.assertTrue(install_pre_commit_hook(root))
            script = (root / ".git" / "hooks" / "pre-push").read_text(encoding="utf-8")
        self.assertIn('/../Scripts"\n', script)   # 입구 하나(`<python> <저장소>/Scripts <명령>`)
        self.assertIn('"$scripts" verify-history pre-push || exit 1', script)
        self.assertLess(script.index("pre-push || exit 1"), script.index("git lfs pre-push"), "검사가 LFS 업로드보다 먼저")
        bash = shutil.which("bash")
        if bash is not None:
            self.assertEqual(run_process([bash, "-n"], input_text=script).return_code, 0, "sh 문법")


if __name__ == "__main__":
    unittest.main()
