"""
Scripts/Test/verify/test_check_content.py

콘텐츠 폴더 검사(`check-content`) — 출처 기록 · 라이선스 · 원본 압축의 판정과 기준선, 커밋 훅(`lint`)이 이 명령을 부르는 길.
옮겨 온 갈래(정체성 · 참조 · 자리 · 이름 · 층 · 모양 · 팩 · 컴포넌트 키)의 표본은 규칙의 자체 검사(`ContentRule.self_check`)에 있고, 린트 테스트 `test_every_rule_passes_its_self_check` 와 이 명령의 저장소 전체 실행이 돈다.

실행: python -X utf8 Scripts/Test/verify/test_check_content.py (CTest `Scripts.CheckContent`).
"""

from __future__ import annotations

import contextlib
import io
import json
import random
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.command_output import Problem  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.project_constants import DEV_CONFIG_FILE  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.repo_index import LintScope, clear_read_cache, make_staged_scope, make_whole_scope  # noqa: E402
from common.run_process import ExitCode  # noqa: E402
from common.script_command import run_command  # noqa: E402
from lint import lint  # noqa: E402
from lint.lint_rule import get_table_path  # noqa: E402
from verify import check_content  # noqa: E402
from verify.check_content import CompressedSourcePart, ContentRule, CreditsPart  # noqa: E402

CREDITS = "Content/common/resource/credits.md"
MODEL = "Content/common/raw/models/pack/a.glb"
HEAD = "# 팩\n\n| 파일 | 원본 | 라이선스 |\n| --- | --- | --- |\n"
WHOLE_ROW = (f"| `raw/common/models/pack/*.glb` | A(<https://a.example/pack>) — 2026-01-02 받음, SHA-256 `{'0a' * 32}`, "
             "<https://a.example/LICENSE.txt> | CC0 1.0 |\n")


class CheckContentTest(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        run_fixture_git(self.root, "init", "-q")
        self.write_baseline({})
        for path in (get_table_path("check-content", ""), DEV_CONFIG_FILE):
            write_fixture_file(self.root / path, (get_project_root() / path).read_text(encoding="utf-8"))

    def write_baseline(self, files: dict[str, dict[str, int]]) -> None:
        write_fixture_file(self.root / get_table_path("check-content", "Baseline"), json.dumps({"_comment": "테스트 표", "_files": files}))

    def evaluate(self, part_type: type, is_staged: bool = False) -> list[str]:
        run_fixture_git(self.root, "add", "-A")
        clear_read_cache()
        staged = make_staged_scope(self.root)   # 이 프로세스가 기억한 인덱스도 지금 것으로 바꾼다
        part = next(part for part in ContentRule(self.root).list_part if isinstance(part, part_type))
        return part.evaluate(staged if is_staged else make_whole_scope(self.root), {})

    def test_whole_credit_row_passes(self) -> None:
        write_fixture_file(self.root / MODEL, "x")
        write_fixture_file(self.root / CREDITS, HEAD + WHOLE_ROW)
        for is_staged in (False, True):
            self.assertEqual(self.evaluate(CreditsPart, is_staged), [])

    def test_each_missing_field_is_reported(self) -> None:
        write_fixture_file(self.root / MODEL, "x")
        for removed, want in (("2026-01-02 받음, ", "받은 날짜"), (f"SHA-256 `{'0a' * 32}`, ", "SHA-256"), ("<https://a.example/LICENSE.txt>", "라이선스 URL")):
            with self.subTest(want=want):
                write_fixture_file(self.root / CREDITS, HEAD + WHOLE_ROW.replace(removed, ""))
                list_problem = self.evaluate(CreditsPart)
                self.assertEqual(len(list_problem), 1, list_problem)
                self.assertIn(f"{CREDITS}:5: error: 빠진 칸 — {want}(", str(list_problem[0]))
        write_fixture_file(self.root / CREDITS, HEAD + "| `raw/common/models/pack/*.glb` | 손으로 받음 | CC0 1.0 |\n")
        self.assertEqual(len(self.evaluate(CreditsPart)), 4, "주소도 없으면 네 칸이 모두 빠졌다")
        write_fixture_file(self.root / CREDITS, HEAD + "| `raw/common/models/pack/*.glb` | 이 저장소에서 생성 | 이 저장소 |\n")
        self.assertEqual(self.evaluate(CreditsPart), [], "저장소가 만든 것에는 받은 기록이 없다")

    def test_section_head_applies_to_its_rows(self) -> None:
        write_fixture_file(self.root / MODEL, "x")
        write_fixture_file(self.root / CREDITS, "# 팩\n\n## 묶음(2026-01-02 받음)\n\n`raw/common/models/pack/` 다. CC0 1.0(<https://creativecommons.org/publicdomain/zero/1.0/>).\n\n"
                                                f"| 파일 | 원본 | SHA-256 |\n| --- | --- | --- |\n| `a.glb` | <https://a.example/a> | `{'0a' * 32}` |\n")
        self.assertEqual(self.evaluate(CreditsPart), [])

    def test_license_outside_the_table_is_never_in_the_baseline(self) -> None:
        write_fixture_file(self.root / MODEL, "x")
        self.write_baseline({CREDITS: {"creditLicense": 9, "creditDate": 9}})
        for name, want in (("CC-BY 4.0", "금지한 라이선스 'CC-BY'"), ("CC BY-NC 3.0", "금지한 라이선스 'CC BY'"), ("OGA-BY 3.0", "금지한 라이선스 'OGA-BY'"), ("QAL v1.0", "금지한 라이선스 'QAL'"),
                           ("무료", "허용한 라이선스가 아니다('무료')"), ("", "허용한 라이선스가 아니다")):
            with self.subTest(license=name):
                write_fixture_file(self.root / CREDITS, HEAD + WHOLE_ROW.replace("CC0 1.0 |", f"{name} |"))
                self.assertTrue(any(want in problem.message for problem in self.evaluate(CreditsPart, is_staged=True)))
        write_fixture_file(self.root / "Content/common/resource/audio.sources.json", json.dumps({"packs": [{"folder": "sounds/p", "license": "CC-BY 4.0", "files": []}]}))
        write_fixture_file(self.root / CREDITS, HEAD + WHOLE_ROW)
        self.assertTrue(any(problem.path.endswith("audio.sources.json") and problem.message.startswith("packs[0]: 금지한 라이선스") for problem in self.evaluate(CreditsPart)))

    def test_asset_without_a_row_is_reported(self) -> None:
        write_fixture_file(self.root / CREDITS, HEAD + WHOLE_ROW)
        run_fixture_git(self.root, "add", "-A")
        run_fixture_git(self.root, "commit", "-q", "-m", "t")
        sound = "Content/common/resource/sounds/p/b.ogg"
        for path in (MODEL, "Content/common/raw/models/other/b.glb", sound, "Content/common/resource/models/pack/a.mesh"):
            write_fixture_file(self.root / path, "x")
        list_problem = self.evaluate(CreditsPart, is_staged=True)
        self.assertEqual([problem.path for problem in list_problem], ["Content/common/raw/models/other/b.glb", sound])
        self.write_baseline({sound: {"uncredited": 1}, "Content/common/raw/models/other/b.glb": {"uncredited": 1}})
        self.assertEqual(self.evaluate(CreditsPart, is_staged=True), [], "기준선에 있던 것은 지난다")
        write_fixture_file(self.root / CREDITS, HEAD + WHOLE_ROW + WHOLE_ROW.replace("raw/common/models/pack/*.glb", "sounds/p/*.ogg"))
        self.assertIn("py -3 -m Scripts check-content --ratchet", "\n".join(map(str, self.evaluate(CreditsPart))), "고치면 기준선을 낮추라고 한다")

    def test_raw_source_of_a_compressed_extension_is_reported(self) -> None:
        plain = b"vertex " * 4096
        for path, data in ((MODEL, plain), ("Content/common/raw/models/pack/packed.glb", b"SWCS" + plain), ("Content/common/raw/models/pack/pointer.glb", b"version https://git-lfs.github.com/spec/v1\n" * 9),
                           ("Content/common/raw/models/pack/random.bin", random.Random(1).randbytes(8192)), ("Content/common/raw/models/pack/empty.bin", b""),
                           ("Content/common/raw/textures/pack/a.png", plain), ("Content/common/resource/models/pack/a.glb", plain)):
            (self.root / path).parent.mkdir(parents=True, exist_ok=True)
            (self.root / path).write_bytes(data)
        list_problem = self.evaluate(CompressedSourcePart)
        self.assertEqual([problem.path for problem in list_problem], [MODEL])
        self.write_baseline({MODEL: {"uncompressed": 1}})
        self.assertEqual(self.evaluate(CompressedSourcePart), [])
        (self.root / MODEL).write_bytes(b"SWCS" + plain)
        self.assertIn("uncompressed 1 -> 0", self.evaluate(CompressedSourcePart)[0].message)

    def test_commit_hook_runs_this_command(self) -> None:
        """훅은 인자 없는 `lint` 하나만 부른다 — 린트가 통과하든 지든 콘텐츠 검사가 돌고 그 실패가 커밋을 막는다."""
        for lint_code, content_code, want in ((0, 0, 0), (0, 1, 1), (1, 0, 1)):
            with self.subTest(lint=lint_code, content=content_code), mock.patch.object(lint, "run_rules", return_value=lint_code != 0), \
                    mock.patch.object(lint, "make_staged_scope", return_value=LintScope(("a.txt",), (), False)), \
                    mock.patch.object(lint, "list_staged_with_unstaged_changes", return_value=[]), contextlib.redirect_stdout(io.StringIO()), \
                    mock.patch.object(lint, "run_command", return_value=content_code) as run:
                self.assertEqual(run_command("lint", []), want)
                run.assert_called_once_with("check-content", ["--staged"])

    def test_command_fails_on_rule_and_localization_problems(self) -> None:
        for has_errors, list_problem, want in ((False, [], ExitCode.PASSED), (True, [], ExitCode.FAILURE), (False, [Problem("다르다", "po")], ExitCode.FAILURE)):
            with self.subTest(rule=has_errors, localization=list_problem), mock.patch.object(check_content, "run_rules", return_value=has_errors), \
                    mock.patch.object(check_content, "find_localization_problems", return_value=list_problem), contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(run_command("check-content", []), want)


if __name__ == "__main__":
    unittest.main()
