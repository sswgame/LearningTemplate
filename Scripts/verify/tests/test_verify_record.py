"""
묶음 검증 기록(`verify_record.py`) — 단계 건너뛰기 판정 · 진 테스트만 다시 돌기 판정 · pre-push 게이트 · 실패 요약 · 진행 줄, 그리고 설치하는 pre-push 훅이 검사 뒤 Git LFS 로 넘기는지.

실행: python -X utf8 Scripts/verify/tests/test_verify_record.py (CTest `Scripts.VerifyRecord`). git 을 띄우지 않는다.
"""

from __future__ import annotations

import contextlib
import io
import shutil
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from verify.verify_record import (  # noqa: E402
    FAILED_TESTS_FILE, FAILURES_HEAD, FAILURES_TABLE, OK_FILE, STAGES_FILE, VerifyFailure, append_failures, decide_rerun, decide_scope_base, decide_skip, find_unverified_pushes, format_duration,
    clear_stage, format_remaining, is_non_input, plan_rerun, read_failed_tests, read_stages, reset_failures, run_failures, write_failed_tests, write_ok, write_stage,
)
from setup.git_hooks import install_pre_commit_hook  # noqa: E402
from common.verify_config import read_verify_list  # noqa: E402
from common.run_process import run_process  # noqa: E402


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
        prefixes = ["docs/", ".claude/skills/", "CLAUDE.md"]
        assert is_non_input("docs/NEXT.md", prefixes) and is_non_input("CLAUDE.md", prefixes)
        assert not is_non_input("docs.txt", prefixes) and not is_non_input("Source/CLAUDE.md", prefixes), "파일 줄은 그 경로 하나만"
        assert decide_skip("cpu", "b" * 40, {"cpu": "a" * 40}, ["docs/x.md", ".claude/skills/p/SKILL.md"], prefixes)[0]
        assert not decide_skip("cpu", "b" * 40, {"cpu": "a" * 40}, ["docs/x.md", "Source/a.cpp"], prefixes)[0], "입력이 하나라도 바뀌면 돈다"
        assert not decide_skip("cpu", "b" * 40, {}, [], prefixes)[0], "기록이 없으면 돈다"
        assert not decide_skip("cpu", "b" * 40, {"cpu": "a" * 40}, None, prefixes)[0], "견주지 못하면 돈다"
        assert decide_skip("cpu", "a" * 40, {"cpu": "a" * 40}, None, prefixes)[0], "같은 커밋은 건너뛴다"
        # build 의 하위 일(preflight_run `_is_step_covered`) — 저장소 목록으로. 린트 기준선만 바뀐 커밋은 통과한 빌드를 다시 돌지 않는다(2026-11-30 3f83874e94)
        list_real = read_verify_list("_nonInputPaths", Path(__file__).resolve().parents[3])
        record = {"build.Ninja-Release": "a" * 40}
        assert decide_skip("build.Ninja-Release", "b" * 40, record, ["Config/Rules/Lint/MagicLiteralsBaseline.json"], list_real)[0]
        assert not decide_skip("build.Ninja-Release", "b" * 40, record, ["Config/Rules/Lint/MagicLiteralsBaseline.json", "Source/a.cpp"], list_real)[0]
        assert not decide_skip("build.Ninja-Release", "b" * 40, record, ["Config/Rules/Layers/EngineLayers.toml"], list_real)[0], "구성이 읽는 표는 입력이다"
        protected = ["refs/heads/main"]
        good, bad = "a" * 40, "b" * 40
        assert find_unverified_pushes([f"refs/heads/w {good} refs/heads/main {bad}"], good, protected) == []
        assert len(find_unverified_pushes([f"refs/heads/w {bad} refs/heads/main {good}"], good, protected)) == 1
        assert len(find_unverified_pushes([f"(delete) {'0' * 40} refs/heads/main {good}"], good, protected)) == 1, "보호 ref 지우기는 막는다"
        assert find_unverified_pushes([f"refs/heads/w {bad} refs/heads/w {good}"], good, protected) == [], "보호하지 않는 ref 는 보지 않는다"
        assert len(find_unverified_pushes([f"refs/heads/w {bad} refs/heads/main {good}"], "", protected)) == 1, "기록이 없으면 막는다"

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
        self.assertEqual((quarantine.item, quarantine.rerun), ("Config/Rules/TestSelection/Quarantine.json", "bash Scripts/verify/preflight.sh --dry-run"))
        self.assertEqual([format_duration(seconds) for seconds in (5, 65, 3725)], ["5초", "1분 05초", "1시간 02분"])
        self.assertEqual((format_remaining(0, 4, 10), format_remaining(1, 4, 10), format_remaining(4, 4, 10)), ("", "30초", ""))

    @staticmethod
    def capture(function, *arguments) -> list[str]:
        stream = io.StringIO()
        with contextlib.redirect_stdout(stream):
            function(*arguments)
        return stream.getvalue().splitlines()

    def test_rerun_failed_only_when_changes_touch_failed_tests_only(self) -> None:
        base, before = "a" * 40, ["build", "changed", "cpu"]
        failure = {"sha": base, "tests": ["Scenario.login", "UnitTests.3"]}
        stages = {"build": base, "changed": base, "cpu": base, "gpu-release": "c" * 40}
        prefixes, patterns = ["docs/"], ["Content/*.scenario.xml", "Source/*/Tests/*", "Scripts/sessions/*"]

        def decide(changed: list[str] | None, record: dict | None = failure, map_stage: dict[str, str] = stages) -> tuple[list[str], str, str]:
            return decide_rerun("gpu-release", record, map_stage, before, changed, prefixes, patterns)

        allowed = ["Scripts/sessions/login_connect_session.py", "Content/playground/a/b.scenario.xml", "Source/Engine/Net/Tests/TestA.cpp", "docs/NEXT.md"]
        self.assertEqual(decide(allowed)[:2], (["Scenario.login", "UnitTests.3"], base), "진 것만 고른다")
        self.assertEqual(decide([])[0], ["Scenario.login", "UnitTests.3"], "진 커밋 그대로여도 진 것만")
        for changed in (["Source/Engine/Net/NetDriver.cpp"], [*allowed, "Shaders/a.hlsl"], ["Config/Engine.json"], ["Scripts/generate/engine_abi_digest.py"]):
            with self.subTest(changed=changed):
                tests, _, reason = decide(changed)
                self.assertEqual(tests, [], "비테스트 소스 · 셰이더 · 설정 · 빌드 스크립트가 바뀌면 거절한다")
                self.assertIn(changed[-1], reason)
        self.assertEqual(decide(allowed, None)[0], [], "진 기록이 없으면 거절")
        self.assertEqual(decide(allowed, {"sha": base, "tests": []})[0], [])
        behind = {**{key: value for key, value in stages.items() if key != "changed"}, "build": "b" * 40}
        tests, _, reason = decide(allowed, map_stage=behind)
        self.assertEqual(tests, [], "앞 단계가 진 커밋에서 통과하지 않았고 면제 기록도 없으면 거절")
        self.assertIn(f"build: 기록이 {'b' * 10} 이고 진 실행의 면제 기록에 없다", reason)
        self.assertIn("changed: 기록 없음", reason)
        self.assertIn("preflight.sh --from build --no-linux", reason, "가장 앞의 빠진 단계부터 다시 돌라고 안내한다")
        skipped = {**failure, "skipped": {"build": "b" * 40, "changed": ""}}
        tests, _, reason = decide(allowed, skipped, behind)
        self.assertEqual(tests, ["Scenario.login", "UnitTests.3"], "진 실행이 --from 으로 면제한 앞 단계는 통과로 본다(2026-11-29 build 거절)")
        self.assertIn(f"build 는 진 실행이 --from 으로 면제(기록 {'b' * 10})", reason)
        self.assertEqual(decide(["Source/Engine/Net/NetDriver.cpp"], skipped, behind)[0], [], "면제가 있어도 진 커밋 뒤 바뀐 파일은 판정한다")
        self.assertEqual(decide(allowed, {**failure, "skipped": {"build": "b" * 40}}, behind)[0], [], "면제하지 않은 앞 단계(changed)가 빠지면 거절")
        self.assertEqual(decide(None)[0], [], "견주지 못하면 거절")

    def test_record_files_round_trip_and_plan_rerun(self) -> None:
        """기록 파일 쓰기 · 읽기와 plan_rerun 을 임시 폴더 · 가짜 git 으로. 진 실행의 면제가 다음 --rerun-failed 까지 이어진다."""
        base, head, old = "a" * 40, "c" * 40, "b" * 40
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            config = {"_nonInputPaths": ["docs/"], "_rerunFailedPaths": ["Content/*.scenario.xml"]}
            changed = ["Content/a.scenario.xml"]
            with mock.patch("verify.verify_record.get_main_working_tree", return_value=root), \
                    mock.patch("verify.verify_record.read_verify_list", side_effect=lambda key, _: config[key]), \
                    mock.patch("verify.verify_record.list_changed_files", side_effect=lambda _, start, end: changed if (start, end) == (base, head) else ["Source/x.cpp"]):
                for stage in ("build", "changed"):
                    write_stage(root, stage, old)
                write_stage(root, "cpu", base)
                self.assertEqual(read_stages(root), {"build": old, "changed": old, "cpu": base})
                write_stage(root, "build.Ninja-Release", base)
                clear_stage(root, "build.Ninja-Release")
                clear_stage(root, "build.Ninja-Release")   # 없는 기록을 지워도 된다
                self.assertEqual(read_stages(root), {"build": old, "changed": old, "cpu": base}, "다시 도는 하위 일은 옛 기록을 지운다")
                write_failed_tests(root, "gpu-release", base, ["UnitTests.3", "Scenario.login", "UnitTests.3"], ["build", "changed"])
                self.assertEqual(read_failed_tests(root)["gpu-release"], {"sha": base, "tests": ["Scenario.login", "UnitTests.3"], "skipped": {"build": old, "changed": old}})
                targets = [(["cpu.nogpu", "cpu.server"], ["build", "changed"]), (["gpu-release"], ["build", "changed", "cpu"]), (["linux"], ["build", "changed", "cpu", "gpu-release"])]
                self.assertEqual(plan_rerun(root, head, targets)[:2], ({"gpu-release": ("Scenario.login", "UnitTests.3")}, base))
                write_failed_tests(root, "cpu.server", base, ["SessionTest.Login"], ["build", "changed"])
                self.assertEqual(plan_rerun(root, head, targets)[:2], ({"cpu.nogpu": (), "cpu.server": ("SessionTest.Login",)}, base),
                                 "server unit 만 져도 cpu 를 고르고, 이름이 없는 칸은 빈 이름으로 함께 돌려준다")
                write_failed_tests(root, "cpu.nogpu", base, ["UnitTests.7"], ["build", "changed"])
                self.assertEqual(plan_rerun(root, head, targets)[:2], ({"cpu.nogpu": ("UnitTests.7",), "cpu.server": ("SessionTest.Login",)}, base), "단계 차례에서 가장 앞 단계의 칸을 모두 고른다")
                write_failed_tests(root, "cpu.server", old, ["SessionTest.Login"], ["build", "changed"])
                tests, _, reason = plan_rerun(root, head, targets)
                self.assertEqual(tests, {}, "한 단계의 칸끼리 진 커밋이 다르면 거절")
                self.assertIn("칸마다 진 커밋이 다르다", reason)
                write_failed_tests(root, "cpu.server", base, [])
                write_failed_tests(root, "cpu.nogpu", base, [])
                changed = ["Source/x.cpp"]
                self.assertEqual(plan_rerun(root, head, targets)[0], {}, "진 커밋 뒤 소스가 바뀌면 거절")
                write_failed_tests(root, "gpu-release", base, [])
                self.assertEqual(read_failed_tests(root), {}, "통과하면 칸을 지운다")
                tests, _, reason = plan_rerun(root, head, targets)
                self.assertEqual(tests, {}, "칸이 모두 비면 거절")
                self.assertIn("cpu.nogpu · cpu.server · gpu-release · linux: 진 테스트 기록이 없다", reason)
                write_ok(root, head)
                self.assertEqual((root / OK_FILE).read_text(encoding="utf-8"), head + "\n")
                self.assertEqual(sorted(path.name for path in (root / STAGES_FILE).parent.iterdir()), sorted([STAGES_FILE.name, FAILED_TESTS_FILE.name, OK_FILE.name]), "임시 파일이 남지 않는다")
                (root / STAGES_FILE).write_text('{"build": "', encoding="utf-8")   # 반쯤 쓴 기록
                with self.assertRaisesRegex(SystemExit, "verify.stages.json 가 깨졌다"):
                    read_stages(root)
                with self.assertRaises(SystemExit):
                    write_stage(root, "cpu", head)
                self.assertEqual((root / STAGES_FILE).read_text(encoding="utf-8"), '{"build": "', "깨진 기록을 빈 것으로 덮지 않는다")

    def test_pre_push_hook_checks_then_hands_refs_to_lfs(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / ".git").mkdir()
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
