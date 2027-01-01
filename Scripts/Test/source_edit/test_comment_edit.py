"""
Scripts/Test/source_edit/test_comment_edit.py

주석 찾기(`common/comment_text.py`)와 주석 수집 · 적용(`source_edit/comment_edit.py`) 검사 — 문자열 안의 주석 기호, 여러 줄 매크로, 줄끝 · BOM 보존, 코드를 바꾸는 고침의 거절.

실행: python -X utf8 Scripts/Test/source_edit/test_comment_edit.py (CTest `Scripts.CommentEdit`).
"""

from __future__ import annotations

import codecs
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.comment_text import find_comment_spans  # noqa: E402
from common.config_file import read_json  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file, write_fixture_json  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.run_process import ExitCode  # noqa: E402
from common.script_command import CommandError, ScriptContext  # noqa: E402
from lint.lint_rule import get_table_path  # noqa: E402
from source_edit.comment_edit import (SIGNAL_TABLE, ApplyResult, CommentBlock, CommentEditCommand, apply_entries, compute_digest, find_text_signals, is_editable, list_code_tokens,
                                      read_blocks, render_lines)  # noqa: E402

KEEP_MARKERS = read_json(SIGNAL_TABLE)["_keepMarkers"]

CPP_SAMPLE = r'''#pragma once
/**
 * @file Sample.h
 * @brief 머리말
 */

// 첫 줄 — "따옴표" 와 don't
// 둘째 줄
const char* pURL = "https://a//b /* 글 */"; // 뒤 주석
const char* pRaw = R"x(// 글
/* 글 */ " )x";   // raw 뒤
const int kBig = 1'000; // don't
const wchar_t kQuote = L'"'; // 접두사 뒤
#define SW_TWO( a ) \
    /* 매크로 안 */ \
    first( a );      \
    /* 여러 줄 \
       주석 */       \
    second( a ) /* 끝 */
void f( int a /*이름*/, int b );

namespace sw
{
    /** @brief 들여 쓴
     *
     *         문서 */
    int g();

    int h(); ///< 뒤 문서
             ///< 이어진 줄
}
'''
CMAKE_SAMPLE = '''# 머리말
set(url "https://a#b
# 글 안") # 뒤
set(raw [=[
# 글
]=])
#[[ 여러 줄
 주석 ]]
\tif(a)   # 탭 뒤
\tendif()
'''
PYTHON_SAMPLE = '''"""모듈 # 글"""
import re  # 뒤


def f(a):
    """
    문서

    둘째 단락
    """
    # 몸통
    # 이어진 줄
    text = "# 글"
    return f"{a} # 글" + """
# 글
"""


class C:
    """한 줄"""
'''
SAMPLES = {"a.h": CPP_SAMPLE, "a.hlsl": CPP_SAMPLE, "a.cmake": CMAKE_SAMPLE, "a.py": PYTHON_SAMPLE}


def _make_entries(path: str, text: str) -> list[dict]:
    return [{"file": path, "line": block.line, "declaration": block.declaration, "digest": compute_digest(block.lines), "text": list(block.lines)} for block in read_blocks(path, text)]


def _apply(path: str, text: str, map_text: dict[str, list[str]]) -> ApplyResult:
    """첫 줄이 열쇠로 시작하는 주석을 값으로 바꾼다."""
    list_entry = []
    for head, lines in map_text.items():
        entry = next(entry for entry in _make_entries(path, text) if entry["text"][0].startswith(head))
        list_entry.append({**entry, "text": lines})
    return apply_entries(path, text, list_entry, KEEP_MARKERS)


class CommentSpanTest(unittest.TestCase):
    def find_comments(self, path: str, text: str) -> list[str]:
        return [text[start:end] for start, end in find_comment_spans(path, text)]

    def test_cpp_literals_are_not_comments(self) -> None:
        self.assertEqual(self.find_comments("a.h", CPP_SAMPLE), [
            "/**\n * @file Sample.h\n * @brief 머리말\n */", "// 첫 줄 — \"따옴표\" 와 don't", "// 둘째 줄", "// 뒤 주석", "// raw 뒤", "// don't", "// 접두사 뒤", "/* 매크로 안 */",
            "/* 여러 줄 \\\n       주석 */", "/* 끝 */", "/*이름*/", "/** @brief 들여 쓴\n     *\n     *         문서 */", "///< 뒤 문서", "///< 이어진 줄"])

    def test_cmake_arguments_are_not_comments(self) -> None:
        self.assertEqual(self.find_comments("a.cmake", CMAKE_SAMPLE), ["# 머리말", "# 뒤", "#[[ 여러 줄\n 주석 ]]", "# 탭 뒤"])

    def test_python_strings_are_not_comments(self) -> None:
        self.assertEqual(self.find_comments("a.py", PYTHON_SAMPLE), ['"""모듈 # 글"""', "# 뒤", '"""\n    문서\n\n    둘째 단락\n    """', "# 몸통", "# 이어진 줄", '"""한 줄"""'])
        self.assertEqual(self.find_comments("a.py", '"a".join(x)\n"a" "b"\n'), [])   # 문자열로 시작하는 식은 독스트링이 아니다


class CommentBlockTest(unittest.TestCase):
    def find_block(self, path: str, head: str) -> CommentBlock:
        return next(block for block in read_blocks(path, SAMPLES[path]) if block.lines[0].startswith(head))

    def test_blocks_describe_their_code(self) -> None:
        first = self.find_block("a.h", "// 첫 줄")
        self.assertEqual((first.type, first.placement, len(first.lines)), ("plain", "own", 2))
        self.assertTrue(first.declaration.startswith("const char* pURL"), first.declaration)
        self.assertEqual(self.find_block("a.h", "/**").type, "file")
        self.assertEqual(self.find_block("a.h", "/*이름").placement, "inline")
        trailing = self.find_block("a.h", "///< 뒤")
        self.assertEqual((trailing.type, trailing.placement, trailing.lines, trailing.declaration), ("doc", "trailing", ["///< 뒤 문서", "///< 이어진 줄"], "int h();"))
        self.assertEqual(self.find_block("a.py", '"""모듈').type, "file")
        document = self.find_block("a.py", '"""')
        self.assertEqual(document.type, "file")
        body = read_blocks("a.py", PYTHON_SAMPLE)[2]
        self.assertEqual((body.type, body.declaration, body.lines[1], body.code_lines), ("doc", "def f(a):", "문서", (11, 16)))

    def test_signals(self) -> None:
        table = read_json(SIGNAL_TABLE)
        text = "// 예전에는 표를 따로 두었다(사용자 결정 2026-12-28). 약 3 ms 였다. 표가 있었다. " + "가" * 200 + "\nint a;\n"
        self.assertEqual(set(find_text_signals(read_blocks("a.h", text)[0], table)), {"long", "date", "decision", "history", "measure", "story"})
        self.assertEqual(find_text_signals(read_blocks("a.h", "// 셰이더는 값을 읽는다\nint a;\n")[0], table), {})


class RoundTripTest(unittest.TestCase):
    def test_unchanged_entries_keep_every_byte(self) -> None:
        for path, sample in SAMPLES.items():
            for text in (sample, sample.replace("\n", "\r\n"), sample.rstrip("\n"), sample.replace("// 둘째 줄\n", "// 둘째 줄\r\n")):
                result = apply_entries(path, text, _make_entries(path, text), KEEP_MARKERS)
                self.assertEqual((result.text, result.changed, result.removed, result.problems), (text, 0, 0, []), path)
                for block in read_blocks(path, text):
                    self.assertEqual(render_lines(block, block.lines), text[block.start:block.end])

    def test_removing_every_comment_keeps_the_code(self) -> None:
        for path, text in SAMPLES.items():
            result = apply_entries(path, text, [{**entry, "text": []} for entry in _make_entries(path, text) if not entry["text"][0].startswith('"""한 줄')], KEEP_MARKERS)
            self.assertEqual(result.problems, [], path)
            self.assertEqual(list_code_tokens(path, result.text), list_code_tokens(path, text))
            self.assertNotIn("뒤 주석", result.text)
            self.assertIn("글", result.text)   # 문자열 안은 그대로다


class ApplyTest(unittest.TestCase):
    def test_edit_keeps_indent_and_newline(self) -> None:
        text = CPP_SAMPLE.replace("\n", "\r\n")
        result = _apply("a.h", text, {"/** @brief 들여": ["/**", " * @brief 새 글", " */"], "///< 뒤": ["///< 하나", "///< 둘", "///< 셋"]})
        self.assertEqual((result.changed, result.problems), (2, []))
        self.assertIn("{\r\n    /**\r\n     * @brief 새 글\r\n     */\r\n    int g();", result.text)
        self.assertIn("    int h(); ///< 하나\r\n             ///< 둘\r\n             ///< 셋\r\n}", result.text)
        self.assertNotIn("\n", result.text.replace("\r\n", ""))

    def test_removal_leaves_no_gap(self) -> None:
        cases = {"int a;\n\n// 지움\n\nint b;\n": "int a;\n\nint b;\n", "{\n    // 지움\n\n    int b;\n}\n": "{\n    int b;\n}\n", "// 지움\nint b;\n": "int b;\n",
                 "int a; // 지움\nint b;\n": "int a;\nint b;\n", "f( /*지움*/ true );\n": "f( true );\n", "int/*지움*/a;\n": "int a;\n", "int a;\n\n// 지움\n": "int a;\n",
                 "// 지움\n\n// 지움\n\nint b;\n": "int b;\n", "#define A \\\n    f(); \\\n    /* 지움 */\nint b;\n": "#define A \\\n    f(); \\\n\nint b;\n",
                 "#define A \\\n    /* 지움 */ \\\n    f();\nint b;\n": "#define A \\\n    f();\nint b;\n"}
        for text, want in cases.items():
            result = apply_entries("a.h", text, [{**entry, "text": []} for entry in _make_entries("a.h", text)], KEEP_MARKERS)
            self.assertEqual((result.text, result.problems), (want, []), repr(text))

    def test_code_change_is_refused(self) -> None:
        for head, lines in {"/*이름": ["// 줄 주석"], "// 뒤 주석": ["// 뒤 \\"], "/* 매크로": ["// 매크로"], "// 첫": ["첫 줄"], "/* 끝": ["/* 끝"]}.items():
            result = _apply("a.h", CPP_SAMPLE, {head: lines, "///< 뒤": ["///< 고침"]})
            self.assertEqual((len(result.problems), result.changed), (1, 1), (head, result.problems))   # 나머지 고침은 적용한다
            self.assertEqual(list_code_tokens("a.h", result.text), list_code_tokens("a.h", CPP_SAMPLE))
        self.assertEqual(_apply("a.h", CPP_SAMPLE, {"/* 여러": ["/* 여러 줄", "주석 */"]}).problems, [])   # 주석은 전처리 줄을 끊지 않아 `\\` 가 없어도 같은 코드다
        self.assertEqual(len(_apply("a.py", PYTHON_SAMPLE, {'"""한 줄': []}).problems), 1)   # 몸통이 독스트링뿐이라 지우면 문법이 깨진다
        self.assertEqual(len(_apply("a.py", PYTHON_SAMPLE, {'"""한 줄': ["# 한 줄"]}).problems), 1)
        self.assertEqual(len(_apply("a.cmake", CMAKE_SAMPLE, {"# 탭": ["endif()"]}).problems), 1)

    def test_tool_markers_stay(self) -> None:
        text = "// NOLINTNEXTLINE(sw-bool-flag): 긴 까닭 이야기\nbool a;\n"
        self.assertEqual(len(_apply("a.h", text, {"//": []}).problems), 1)
        self.assertEqual(_apply("a.h", text, {"//": ["// NOLINTNEXTLINE(sw-bool-flag): 까닭"]}).problems, [])
        self.assertEqual(len(_apply("a.py", "#!/usr/bin/env python3\nx = 1\n", {"#!": ["# x"]}).problems), 1)

    def test_blocks_are_found_again_by_their_text(self) -> None:
        text = "// 하나\nint a;\n\n// 같음\nint b;\n\n// 같음\nint c;\n"
        edited = [{**entry, "text": [f"// 새 {entry['declaration']}"]} for entry in _make_entries("a.h", text)]
        moved = apply_entries("a.h", "int z;\n\n" + text, edited, KEEP_MARKERS)   # 줄이 밀려도 선언으로 가른다
        self.assertEqual((moved.text, moved.problems), ("int z;\n\n// 새 int a\nint a;\n\n// 새 int b\nint b;\n\n// 새 int c\nint c;\n", []))
        stale = apply_entries("a.h", text.replace("// 하나", "// 그사이 고침"), edited, KEEP_MARKERS)
        self.assertEqual([line for line, _ in stale.problems], [1])
        self.assertTrue(stale.text.startswith("// 그사이 고침\n"))
        ambiguous = apply_entries("a.h", "int z;\n" + text.replace("int c", "int b"), edited, KEEP_MARKERS)
        self.assertEqual([line for line, _ in ambiguous.problems], [4, 7])


class CommandTest(unittest.TestCase):
    """임시 저장소에서 수집 → 적용을 끝까지 돈다."""

    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        run_fixture_git(self.root, "init", "-q")
        banned = get_table_path("naming-words", "BannedNames")
        write_fixture_json(self.root / banned, {**read_json(get_project_root() / banned), "_bannedNames": {"OldThing": "NewThing — 개명"}})
        self.source = self.root / "Source/Core/A.h"
        self.source.parent.mkdir(parents=True)
        self.source.write_bytes(codecs.BOM_UTF8 + "// `OldThing` 과 `_goneValue` 를 `std::move` 한다\r\nint a;\r\n\r\n// 그대로\u2028 줄 가름 글자\r\nint b;\r\n".encode("utf-8"))
        write_fixture_file(self.root / "Scripts/b.py", "# 둘째\nx = 1\n")
        write_fixture_file(self.root / "ThirdParty/c.h", "// 바깥\n")
        self.commit("2026-01-01T00:00:00")

    def commit(self, date: str) -> None:
        run_fixture_git(self.root, "add", ".")
        run_fixture_git(self.root, "commit", "-q", "-m", "t", f"--date={date}")

    def run_command(self, *list_argument: str) -> int:
        import argparse
        command = CommentEditCommand()
        command.parser = argparse.ArgumentParser()
        command.add_arguments(command.parser)
        return command.run(ScriptContext(self.root), command.parser.parse_args(list_argument))

    def read_entries(self, folder: Path) -> list[dict]:
        return [entry for file in sorted(folder.glob("*.json")) for entry in read_json(file)]

    def test_collect_edit_apply(self) -> None:
        out = self.root / "build/out"
        before = self.source.read_bytes()
        self.assertEqual(self.run_command("collect", "--out", str(out), "--max-blocks", "1"), ExitCode.PASSED)
        list_entry = self.read_entries(out)
        self.assertEqual([(entry["file"], entry["line"]) for entry in list_entry], [("Scripts/b.py", 1), ("Source/Core/A.h", 1), ("Source/Core/A.h", 4)])
        self.assertEqual(len(list(out.glob("*.json"))), 2)   # 소스 파일 하나의 항목은 가르지 않는다
        self.assertEqual(list_entry[1]["signals"], {"missing_name": ["OldThing → NewThing — 개명", "_goneValue"]})
        with self.assertRaises(CommandError):
            self.run_command("collect", "--out", str(out))   # 고치던 폴더를 덮지 않는다
        self.assertEqual(self.run_command("apply", str(out)), ExitCode.PASSED)
        self.assertEqual(self.source.read_bytes(), before)
        list_entry[1]["text"] = ["// 새 글"]
        edited = write_fixture_json(self.root / "build/edited.json", list_entry)
        self.assertEqual(self.run_command("apply", str(edited), "--dry-run"), ExitCode.PASSED)
        self.assertEqual(self.source.read_bytes(), before)
        self.assertEqual(self.run_command("apply", str(edited)), ExitCode.PASSED)
        self.assertEqual(self.source.read_bytes(), codecs.BOM_UTF8 + "// 새 글\r\nint a;\r\n\r\n// 그대로\u2028 줄 가름 글자\r\nint b;\r\n".encode("utf-8"))
        self.assertEqual(self.run_command("apply", str(edited)), ExitCode.FAILURE)   # 이미 고친 블록은 원문이 바뀐 것이다

    def test_paths_outside_the_repository_are_refused(self) -> None:
        for path in ("../A.h", "ThirdParty/c.h", "Source/Core/None.h"):
            self.assertFalse(is_editable(path) and (self.root / path).is_file())
            entry = {"file": path, "line": 1, "declaration": "", "digest": compute_digest(["// 바깥"]), "text": []}
            self.assertEqual(self.run_command("apply", str(write_fixture_json(self.root / "build/bad.json", [entry]))), ExitCode.FAILURE)
        self.assertEqual((self.root / "ThirdParty/c.h").read_text(encoding="utf-8"), "// 바깥\n")
        with self.assertRaises(CommandError):
            self.run_command("apply", str(write_fixture_json(self.root / "build/bad.json", [{"file": "Scripts/b.py"}])))

    def test_filters_and_outdated(self) -> None:
        self.source.write_bytes(self.source.read_bytes().replace(b"int b;", b"int64 c;"))
        self.commit("2026-03-01T00:00:00")
        out = self.root / "build/out"
        self.assertEqual(self.run_command("collect", "Source", "--signal", "outdated", "--out", str(out)), ExitCode.PASSED)
        self.assertEqual([(entry["line"], entry["signals"]) for entry in self.read_entries(out)], [(4, {"outdated": "1/1줄, 59일"})])


if __name__ == "__main__":
    unittest.main()
