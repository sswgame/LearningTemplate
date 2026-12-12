"""
이름 바꾸기 도구의 안전 규칙 회귀 검사 — 임시 git 저장소에서 돌린다.

- C 계열 · 파이썬 소스의 문자열 안은 기본으로 건너뛰고, `--include-strings` 면 함께 바꾼다.
- 새 이름이 코드에 이미 있으면 멈추고, `--force` 면 바꾼다.
- 짧거나 흔한 이름(낱말 하나 · 6 글자 미만)은 거절한다.
- 옛 이름을 `_bannedNames` 에 올린다(까닭과 날짜를 적는다). 새 이름이 표의 옛 이름이면 거절하고, 되돌리기는 반대 방향 줄을 지운다.
- 형식 이름과 같은 줄기의 파일(`Old.h` · `TestOld.cpp`)을 `git mv` 로 옮긴다. 옮길 자리가 이미 있으면 아무 파일도 바꾸지 않고, 적용 중 실패하면 되돌린다.
- `--reapply` 는 새 이름이 이미 있어도 남은 옛 이름을 마저 바꾼다(병합 뒤 다시 돌리기).
- `keep-old-name` 표지가 있는 줄은 그대로 둔다.
- 쌍의 `paths` 범위는 그 접두 아래만 바꾸고, 흔한 이름도 받고, 옛 이름을 막지 않는다.
- 뒤에 `/` 가 오는 낱말(경로의 폴더 이름)은 바꾸지 않는다.
- 셰이더 코드의 같은 철자는 멈추고(`--include-shader-code` · `"shaders": true` 면 바꾼다), 셰이더 주석과 공유 선언 헤더는 바꾼다.

실행: python -X utf8 Scripts/refactor/tests/test_rename_symbol.py (CTest `Scripts.RenameSymbol`). 저장소를 읽지 않는다(임시 git 저장소를 테스트가 만든다).
"""

from __future__ import annotations

import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common import script_command as command  # noqa: E402
from common.git import run_git_or_raise  # noqa: E402
from lint.rules.naming_words import BANNED_NAMES_END_TEXT, find_banned_names_cycle_problem, find_banned_names_end_problem  # noqa: E402
from refactor.rename_scan import BANNED_NAMES_PATH, dump_naming_table, rewrite_rename_target, rewrite_unmarked_lines  # noqa: E402
from refactor.serialized_rename import add_duration_units, collect_reflected_properties, make_serialized_name, plan_serialized_rename, replace_serialized_name  # noqa: E402
from refactor import rename_symbol  # noqa: E402
from environment_setup import toolchain_detect  # noqa: E402


def run_rename(root: Path, list_argument: list[str]) -> int:
    """도구를 @p root 저장소에서 돌린다. 이름 기준선 낮추기 · clang-format 은 이 저장소의 린트라 건너뛰고, 바깥 헤더는 임시 저장소의 ThirdParty/ 만 본다."""
    with mock.patch.object(command, "get_project_root", return_value=root), mock.patch.object(rename_symbol, "format_changed", return_value=0), \
            mock.patch.object(toolchain_detect, "find_windows_sdk_path", return_value=("", "")):
        return int(rename_symbol.RenameSymbolCommand.main(list_argument))


class RenameRuleTest(unittest.TestCase):
    def test_pair_and_text_rules(self) -> None:
        # 예시 이름은 이 도구의 치환이 다시 바꾸지 않게 표지를 단다.
        assert rename_symbol.validate_pair("isCursorCaptured", "shouldShowCursor") is None  # keep-old-name
        assert rename_symbol.validate_pair("reads", "uses") is not None, "낱말 하나는 거절"
        assert rename_symbol.validate_pair("reads", "uses", allow_common_name=True) is None
        assert rename_symbol.validate_pair("When", "Condition") is not None, "흔한 이름은 거절"
        assert rename_symbol.validate_pair("_bNot", "_bNegate") is None, "멤버 머리 이름은 낱말 하나여도 받는다"
        assert rename_symbol.validate_pair("swText", "text", rename_symbol.CMAKE_SCOPE) is None, "CMake 낙타 지역 변수는 짧아도 받는다"
        assert rename_symbol.validate_pair("target", "goal", rename_symbol.CMAKE_SCOPE) is not None, "CMake 소문자 한 낱말은 명령 · 키워드와 겹친다"
        text, count = rename_symbol.replace_word("isCursorCaptured(); bool isCursorCapturedLater; x.isCursorCaptured", "isCursorCaptured", "shouldShowCursor")  # keep-old-name
        assert count == 2 and "isCursorCapturedLater" in text, (text, count)
        source = 'Ogg a; // Ogg "x\nf( "Ogg", R"(Ogg)", \'"\' ); /* Ogg */ Ogg b;\n#include "A/Ogg.h"\nOgg c; // keep-old-name\n'
        rewritten, skipped = rename_symbol.rename_in_text(Path("a.cpp"), "a.cpp", source, "Ogg", "OGG", False)
        assert rewritten == 'OGG a; // OGG "x\nf( "Ogg", R"(Ogg)", \'"\' ); /* OGG */ OGG b;\n#include "A/OGG.h"\nOgg c; // keep-old-name\n', rewritten
        assert skipped == 2, skipped
        python = "def runOgg():  # Ogg\n    return f\"Ogg {Ogg}\" + 'Ogg' + Ogg + \"\"\"\nOgg\n\"\"\"\n"
        rewritten, skipped = rename_symbol.rename_in_text(Path("a.py"), "a.py", python, "Ogg", "OGG", False)
        assert rewritten == "def runOgg():  # Ogg\n    return f\"Ogg {OGG}\" + 'Ogg' + OGG + \"\"\"\nOgg\n\"\"\"\n", rewritten   # 이름 토큰만 — 여러 줄 문자열 · 주석은 지킨다
        assert skipped == 4, skipped
        # 폴더 이름과 같은 형식 이름: 경로의 폴더 낱말은 두고 파일 낱말 · 코드만 바꾼다
        rewritten, _ = rename_symbol.rename_in_text(Path("a.cpp"), "a.cpp", '#include "A/FooPanel/FooPanel.h"\nFooPanel* p; x = a / FooPanel::k;\n', "FooPanel", "FooPanelView", True)
        assert rewritten == '#include "A/FooPanel/FooPanelView.h"\nFooPanelView* p; x = a / FooPanelView::k;\n', rewritten
        assert rename_symbol.is_cmake_file(Path("cmake/A.cmake")) and rename_symbol.is_cmake_file(Path("Source/CMakeLists.txt")) and not rename_symbol.is_cmake_file(Path("Source/A.cpp"))

    def test_external_index_keeps_declarations_only(self) -> None:
        """바깥 헤더 색인은 선언 이름만 담는다. 매개변수 이름(pSrc · val · argIndex)까지 담으면 우리 이름의 개명이 거짓으로 거절된다."""
        header = ("#define IM_MAX(A, B) (((A) >= (B)) ? (A) : (B))\n"
                  "struct ImGuiIO { ImVec2 MousePos; void (*SetClipboardFn)(void* userData, const char* text); };\n"
                  "struct alignas(16) Packed { int packedField; };\n"
                  "enum Blend { SrcAlpha = 1 };\n"
                  "void Copy(const float* pSrc, int val, unsigned argIndex[2], std::vector<int> items = {});\n"
                  "DECLARE_HANDLE(HWND);\n"
                  "inline int Twice(int count) const { int localValue = count * 2; return localValue; }\n"
                  "int afterBody;\n"
                  "struct Json { Json(size_t cnt, const Json& value) : m_data{ cnt, value }, m_next(cnt) { int localInit = 0; } Json* m_next; };\n"
                  "auto Distance(const_iterator other) const -> difference_type { size_type position = 0; return position; }\n"
                  "BOOL CharToOemA(_In_ LPCSTR pSource, _Out_writes_(strlen(pSource)) LPSTR pDestination);\n"
                  "int afterTrailing;\n")
        names = rename_symbol.collect_external_declaration_names(header)
        assert {"IM_MAX", "ImGuiIO", "ImVec2", "MousePos", "SetClipboardFn", "Packed", "packedField", "Blend", "SrcAlpha", "Copy", "HWND", "Twice",
                "afterBody", "Json", "m_next", "Distance", "CharToOemA", "afterTrailing"} <= names, names
        parameters_and_locals = {"pSrc", "val", "argIndex", "items", "count", "localValue", "userData", "text", "A", "B", "cnt", "value", "localInit",
                                 "other", "position", "pSource", "pDestination"}
        assert not names & parameters_and_locals, names & parameters_and_locals

    def test_marked_lines_stay(self) -> None:
        """표지 줄은 지키고 나머지 줄은 바꾸는지 본다."""
        rename = lambda part: part.replace("OldName", "NewName")  # noqa: E731
        text = "use `OldName`\nnot `OldName` <!-- keep-old-name -->\n`OldName` again\n"
        assert rewrite_unmarked_lines(text, rename) == "use `NewName`\nnot `OldName` <!-- keep-old-name -->\n`NewName` again\n"
        assert rewrite_unmarked_lines("`OldName`", rename) == "`NewName`"
        table = dump_naming_table({"_comment": "OldName", "_bannedNames": {"OldName": "OldName — x"}})
        assert json.loads(rewrite_rename_target(BANNED_NAMES_PATH, table, rename)) == {"_comment": "OldName", "_bannedNames": {"OldName": "NewName — x", "~": BANNED_NAMES_END_TEXT}}
        assert rewrite_rename_target("Config/Rules/Lint/NamingWords.json", '{"_keep": {"OldName": "y"}}', rename) == '{"_keep": {"NewName": "y"}}'
        assert rewrite_rename_target("Config/Rules/Lint/CodePatterns.json", "OldName", rename) == "NewName"

    def test_serialized_names_follow(self) -> None:
        """실제 사례(e15f47d876): 사진 단계의 `_b` 멤버로 옮긴 개명이 시나리오 13 개의 옛 속성 이름을 남겼다(그 멤버는 뒤에 `stability` 글 칸이 되었다)."""
        assert make_serialized_name("_bRequiresForeground") == "requiresForeground" and make_serialized_name("_fileName") == "fileName"
        assert make_serialized_name("_bias") == "bias" and make_serialized_name("_b") == "b" and make_serialized_name("clips") == "clips"
        header = (
            "#define PROPERTY( ... )\n"
            "struct Shot\n{\n"
            "    // PROPERTY() 설명 속 _notAField;\n"
            "    PROPERTY( Required )\n    string _fileName;\n"
            "    PROPERTY( Min = min( 0, 1 ) )\n    bool32 _bHoldFrame : 1;\n"
            "    PROPERTY( Name = \"clips\" )\n    vector<string> _listClipName{};\n"
            "    PROPERTY()\n    AssetRef<Texture>* _pMainTexture{ nullptr };\n"
            "    PROPERTY( Transient )\n    uint32 _cacheStamp;\n    PROPERTY( CustomState )\n    uint32 _stepIndex;\n"   # 칸 없는 상태 선언 — 데이터에 이름이 없다
            "    float32 _plainField;\n};\n"
            "struct Other\n{\n    PROPERTY()\n    float32 _holdFrame;\n};\n"
        )
        properties = collect_reflected_properties({"Shot.h": header})
        assert properties == {"_fileName": [("Shot.h", "fileName")], "_bHoldFrame": [("Shot.h", "holdFrame")], "clips": [("Shot.h", "clips")],
                          "_pMainTexture": [("Shot.h", "pMainTexture")], "_holdFrame": [("Shot.h", "holdFrame")]}, properties
        data = {"a.scenario.xml": '<Shot fileName="a.ppm" holdFrame="true" otherFileName="x"><fileName>b</fileName></Shot>',
                "Steps.cpp": 'find( "fileName" ); parse( "Shot fileName=a" ); string fileName = "a"; if ( fileName == b )',
                "notes.md": "the fileName of a shot"}
        pair, problems = plan_serialized_rename(properties, data, "_fileName", "_outputPath")
        assert pair == ("fileName", "outputPath") and not problems, (pair, problems)
        assert replace_serialized_name(data["a.scenario.xml"], *pair) == ('<Shot outputPath="a.ppm" holdFrame="true" otherFileName="x"><outputPath>b</outputPath></Shot>', 3)
        assert replace_serialized_name(data["Steps.cpp"], *pair) == ('find( "outputPath" ); parse( "Shot outputPath=a" ); string fileName = "a"; if ( fileName == b )', 2)
        assert replace_serialized_name(data["notes.md"], *pair) == (data["notes.md"], 0), "글 속 낱말은 남긴다"
        # XML 은 `=` 둘레를 띄워도 속성이다 — 코드의 `string fileName = "a"` 는 변수라 바꾸지 않는다
        assert replace_serialized_name('<Shot fileName = "a.ppm"/>', *pair, path="a.scenario.xml") == ('<Shot outputPath = "a.ppm"/>', 1)
        assert replace_serialized_name('string fileName = "a";', *pair, path="Steps.cpp") == ('string fileName = "a";', 0)
        assert plan_serialized_rename(properties, {"b.xml": '<Shot fileName ="x"/>'}, "_fileName", "_outputPath") == (("fileName", "outputPath"), [])
        # 병합 뒤 다시 돌리기: 선언은 이미 새 이름이다
        renamed = collect_reflected_properties({"Shot.h": header.replace("_fileName", "_outputPath")})
        assert plan_serialized_rename(renamed, data, "_fileName", "_outputPath") == (("fileName", "outputPath"), [])
        # 겹침: `_bHoldFrame` 과 `_holdFrame` 이 같은 속성 이름이다 — 조용히 바꾸지 않고 멈춘다
        pair, problems = plan_serialized_rename(properties, data, "_bHoldFrame", "_bFreezeFrame")
        assert pair is None and len(problems) == 1 and "_holdFrame(Shot.h)" in problems[0] and "a.scenario.xml" in problems[0], problems
        # 데이터에 쓰인 곳이 없거나, 이름을 직접 적었거나(`Name =`), 리플렉션 칸이 아니면 할 일이 없다
        assert plan_serialized_rename(properties, {"notes.md": "holdFrame"}, "_bHoldFrame", "_bFreezeFrame") == (None, [])
        assert plan_serialized_rename(properties, {"a.xml": '<A clips="x" listClipName="y" plainField="1"/>'}, "_listClipName", "_listClipTitle") == (None, [])
        assert plan_serialized_rename(properties, {"a.xml": '<A plainField="1"/>'}, "_plainField", "_simpleField") == (None, [])
        # 흔한 낱말(한 낱말 · 짧은 이름)은 손으로 읽는 속성과 가릴 수 없다
        common = collect_reflected_properties({"T.h": "PROPERTY()\nfloat32 _tolerance;"})
        pair, problems = plan_serialized_rename(common, {"a.xml": '<Expect tolerance="1"/>'}, "_tolerance", "_errorMargin")
        assert pair is None and len(problems) == 1, problems

    def test_add_duration_units(self) -> None:
        header = (
            "struct Shot\n{\n"
            "    PROPERTY()\n    Duration _waitMs{};\n"
            "    PROPERTY( Required, Tooltip = \"닫는 괄호 ) 와 // 가 든 글\" )\n    Duration _reopenSeconds{ Duration::fromSeconds( 1 ) };\n"
            "    PROPERTY( Name = \"frameNs\" )\n    optional<Duration> _frame{};\n"
            "    PROPERTY( Min = 0 )\n    vector<Duration> _listStepMilliseconds{};\n"
            "    PROPERTY( Units = s )\n    Duration _limitSeconds{};\n"
            "    PROPERTY( Transient )\n    Duration _cache;\n"
            "    PROPERTY()\n    EffectDurationPolicy _policy{};\n"
            "    // PROPERTY()\n    Duration _plainMs;\n};\n"
        )
        text, list_added, list_problem = add_duration_units(header)
        assert list_problem == [], list_problem
        assert [entry.split(": ")[1] for entry in list_added] == ["_waitMs → ms", "_reopenSeconds → s", "frameNs → ns", "_listStepMilliseconds → ms"], list_added
        assert "PROPERTY( Units = ms )\n    Duration _waitMs" in text, text
        assert "가 든 글\", Units = s )\n    Duration _reopenSeconds" in text, text
        assert "PROPERTY( Name = \"frameNs\", Units = ns )" in text and "PROPERTY( Min = 0, Units = ms )" in text, text
        assert "PROPERTY( Units = s )\n    Duration _limitSeconds" in text and "PROPERTY( Transient )\n    Duration _cache" in text, text
        assert "PROPERTY()\n    EffectDurationPolicy" in text and "// PROPERTY()\n    Duration _plainMs" in text, text
        # 접미가 없거나 이름과 다른 Units 를 적은 칸은 고치지 않고 알린다
        _, list_added, list_problem = add_duration_units("PROPERTY()\nDuration _timeout;\nPROPERTY( Units = ms )\nDuration _waitSeconds;\n")
        assert list_added == [] and len(list_problem) == 2, list_problem


class RenameSymbolTest(unittest.TestCase):
    def setUp(self) -> None:
        self._folder = tempfile.TemporaryDirectory()
        self._pairs_folder = tempfile.TemporaryDirectory()   # 쌍 표는 저장소 밖에만 둔다
        self.root = Path(self._folder.name)
        self.write(BANNED_NAMES_PATH, json.dumps({"_comment": "시험 표", "_bannedNames": {}}, indent=2) + "\n")
        self.write("Source/Engine/OldWidgetPanel.h", 'struct OldWidgetPanel {};\nconst char* kName = "OldWidgetPanel";\n')
        self.write("Source/Engine/Tests/TestOldWidgetPanel.cpp", '#include "Engine/OldWidgetPanel.h"\nOldWidgetPanel g_panel;\n')
        self.write("docs/Note.md", "`OldWidgetPanel` 를 쓴다.\n옛 이름 `OldWidgetPanel` <!-- keep-old-name -->\n")
        run_git_or_raise(["init", "-q"], cwd=self.root)
        run_git_or_raise(["add", "-A"], cwd=self.root)

    def tearDown(self) -> None:
        self._folder.cleanup()
        self._pairs_folder.cleanup()

    def write(self, relative: str, text: str) -> None:
        path = self.root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")

    def read(self, relative: str) -> str:
        return (self.root / relative).read_text(encoding="utf-8")

    def write_pairs(self, list_pair: list[dict]) -> str:
        path = Path(self._pairs_folder.name) / "pairs.json"
        path.write_text(json.dumps(list_pair), encoding="utf-8")
        return str(path)

    # ── 한 쌍 도구에서 온 규칙 ──

    def test_strings_are_skipped_by_default(self) -> None:
        self.assertEqual(run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel"]), 0)
        header = (self.root / "Source/Engine/OldWidgetPanel.h").read_text(encoding="utf-8") if (self.root / "Source/Engine/OldWidgetPanel.h").exists() else \
            self.read("Source/Engine/NewWidgetPanel.h")
        self.assertIn("struct NewWidgetPanel", header)
        self.assertIn('"OldWidgetPanel"', header)

    def test_include_strings_changes_literals_too(self) -> None:
        self.assertEqual(run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel", "--include-strings"]), 0)
        header = next(self.root.glob("Source/Engine/*WidgetPanel.h")).read_text(encoding="utf-8")
        self.assertIn('"NewWidgetPanel"', header)

    def test_existing_new_name_stops_unless_forced(self) -> None:
        self.write("Source/Engine/Other.cpp", "int NewWidgetPanel = 0;\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertNotEqual(run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel"]), 0)
        self.assertIn("struct OldWidgetPanel", self.read("Source/Engine/OldWidgetPanel.h"))
        self.assertEqual(run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel", "--force"]), 0)
        self.assertIn("struct NewWidgetPanel", next(self.root.glob("Source/Engine/*WidgetPanel.h")).read_text(encoding="utf-8"))

    def test_marked_lines_keep_the_old_name(self) -> None:
        self.assertEqual(run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel"]), 0)
        self.assertEqual(self.read("docs/Note.md"), "`NewWidgetPanel` 를 쓴다.\n옛 이름 `OldWidgetPanel` <!-- keep-old-name -->\n")

    # ── 쌍 표 도구에서 온 규칙 ──

    def test_short_or_common_names_are_refused(self) -> None:
        self.write("Source/Engine/Short.cpp", "int reads = 0;\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertNotEqual(run_rename(self.root, ["--pairs", self.write_pairs([{"old": "reads", "new": "uses", "why": "t"}])]), 0)
        self.assertIn("int reads", self.read("Source/Engine/Short.cpp"))

    def test_paths_limit_the_rename(self) -> None:
        self.write("Source/Engine/Short.cpp", "int reads = 0;\n// https://example.org/reads/x\n")
        self.write("Source/Other/Short.cpp", "int reads = 1;\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        pairs = self.write_pairs([{"old": "reads", "new": "uses", "why": "t", "ban": False, "paths": ["Source/Engine/Short.cpp"]}])
        self.assertEqual(run_rename(self.root, ["--pairs", pairs]), 0)
        self.assertEqual(self.read("Source/Engine/Short.cpp"), "int uses = 0;\n// https://example.org/reads/x\n")   # 주소 안은 그대로
        self.assertEqual(self.read("Source/Other/Short.cpp"), "int reads = 1;\n")

    def test_external_names_stay(self) -> None:
        self.write("Source/Engine/Jolt.h", "#include <Jolt/Physics/OldWidgetPanel.h>\nJPH::OldWidgetPanel a; JPH::Body::OldWidgetPanel b; sw::OldWidgetPanel c;\n")
        self.write("ThirdParty/lib/src/OldWidgetPanel.cpp", "int OldWidgetPanel;\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertEqual(run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel"]), 0)
        self.assertEqual(self.read("Source/Engine/Jolt.h"),
                         "#include <Jolt/Physics/OldWidgetPanel.h>\nJPH::OldWidgetPanel a; JPH::Body::OldWidgetPanel b; sw::NewWidgetPanel c;\n")   # 바깥 이름공간 · <…> include 는 그대로
        self.assertEqual(self.read("ThirdParty/lib/src/OldWidgetPanel.cpp"), "int OldWidgetPanel;\n")   # 서드파티 소스는 남의 코드

    def test_external_header_spelling_is_refused(self) -> None:
        """실제 사례(0b6c27f0b7): ImGuiIO 필드 MousePos 를 우리 이름으로 알고 io.MousePos 까지 바꿨다."""
        self.write("ThirdParty/imgui/include/imgui.h", "struct ImGuiIO { ImVec2 MousePos; }; // OtherCursorPos 는 주석이다\nint pos;\n")
        self.write("Source/Editor/Input.cpp", "struct Cursor { float _mousePos; };\nvoid f( ImGuiIO& io, Cursor& c ) { c._mousePos = io.MousePos.x; float MousePos = 0; }\n")
        self.write("Source/Editor/Local.cpp", "void g( ImGuiIO* io ) { int pos = io->pos + 1; return pos; }\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertNotEqual(run_rename(self.root, ["MousePos=MousePosition"]), 0)
        self.assertIn("io.MousePos", self.read("Source/Editor/Input.cpp"))
        # 주석 속 낱말은 바깥 이름이 아니고, 우리 형식 멤버는 바꾼다
        self.assertEqual(run_rename(self.root, ["OtherCursorPos=OtherCursorPosition", "_mousePos=_mousePosition"]), 0)
        self.assertIn("c._mousePosition = io.MousePos.x", self.read("Source/Editor/Input.cpp"))
        # paths 범위의 지역 이름은 바꾸되 바깥 형식의 멤버 접근 자리는 둔다
        pairs = self.write_pairs([{"old": "pos", "new": "position", "why": "t", "paths": ["Source/Editor/Local.cpp"]}])
        self.assertEqual(run_rename(self.root, ["--pairs", pairs]), 0)
        self.assertEqual(self.read("Source/Editor/Local.cpp"), "void g( ImGuiIO* io ) { int position = io->pos + 1; return position; }\n")
        self.assertIn('"MousePos": "ThirdParty/imgui/include/imgui.h"',
                      (self.root / rename_symbol.EXTERNAL_INDEX_PATH).read_text(encoding="utf-8"), "색인은 캐시에 남는다")
        # 깊은 폴더의 헤더만 바뀌어도 내용 해시로 색인을 다시 만든다(폴더 시각은 움직이지 않는다)
        self.write("Source/Editor/Deep.cpp", "struct Deep { int _deepField; }; void h( Deep& d ) { d._deepField = 0; }\n")
        self.write("ThirdParty/imgui/include/imgui.h", "struct ImGuiIO { ImVec2 MousePos; int _deepField; };\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertNotEqual(run_rename(self.root, ["_deepField=_deepMember"]), 0)
        # externalName 으로 바꾼 바깥 철자는 금지 이름 표에 올리지 않는다
        self.assertEqual(run_rename(self.root, ["--pairs", self.write_pairs([{"old": "_deepField", "new": "_deepMember", "why": "t", "externalName": True}])]), 0)
        self.assertIn("d._deepMember = 0", self.read("Source/Editor/Deep.cpp"))
        self.assertNotIn("_deepField", json.loads(self.read(BANNED_NAMES_PATH))["_bannedNames"])

    def test_old_name_is_banned_with_reason(self) -> None:
        self.assertEqual(run_rename(self.root, ["--pairs", self.write_pairs([{"old": "OldWidgetPanel", "new": "NewWidgetPanel", "why": "패널 이름"}])]), 0)
        banned = json.loads(self.read(BANNED_NAMES_PATH))["_bannedNames"]
        self.assertIn("OldWidgetPanel", banned)
        self.assertIn("NewWidgetPanel", banned["OldWidgetPanel"])
        self.assertIn("패널 이름", banned["OldWidgetPanel"])

    def test_banned_names_go_above_end_marker(self) -> None:
        """새 줄은 끝 표지 위에 들어가고, 두 번 더해도 표지가 맨 끝 줄이며 JSON 으로 읽힌다(2026-11-29 개명 도구가 표지 뒤에 두 번 붙였다)."""
        self.write(BANNED_NAMES_PATH, json.dumps({"_comment": "시험 표", "_bannedNames": {"Gone": "Here — x", "~": "끝"}}, ensure_ascii=False, indent=2) + "\n")
        self.write("Source/Engine/OldWidgetThing.h", "struct OldWidgetThing {};\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertEqual(run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel"]), 0)
        self.assertEqual(run_rename(self.root, ["OldWidgetThing=NewWidgetThing"]), 0)
        text = self.read(BANNED_NAMES_PATH)
        banned = json.loads(text)["_bannedNames"]
        self.assertEqual(list(banned), ["Gone", "OldWidgetPanel", "OldWidgetThing", "~"])
        self.assertEqual(banned["~"], "끝", "표지 글은 지킨다")
        self.assertEqual(find_banned_names_end_problem(banned), [])
        self.assertTrue(text.endswith('"~": "끝"\n  }\n}\n'), text)

    def test_files_named_after_the_type_move(self) -> None:
        self.assertEqual(run_rename(self.root, ["--pairs", self.write_pairs([{"old": "OldWidgetPanel", "new": "NewWidgetPanel", "why": "t"}])]), 0)
        self.assertTrue((self.root / "Source/Engine/NewWidgetPanel.h").is_file())
        self.assertTrue((self.root / "Source/Engine/Tests/TestNewWidgetPanel.cpp").is_file())
        self.assertFalse((self.root / "Source/Engine/OldWidgetPanel.h").exists())
        self.assertIn('#include "Engine/NewWidgetPanel.h"', self.read("Source/Engine/Tests/TestNewWidgetPanel.cpp"))

    def test_module_manifest_moves_with_its_name(self) -> None:
        """매니페스트는 파일 이름이 `_name` 과 같아야 한다 — 줄기(`Old_Kit.module`)가 이름과 달라도 함께 옮긴다."""
        self.write("Source/Game/Old_Kit/Old_Kit.module.json", '{ "_name": "Old_Kit" }\n')
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertEqual(run_rename(self.root, ["--pairs", self.write_pairs([{"old": "Old_Kit", "new": "New_Kit", "why": "t", "ban": False}])]), 0)
        self.assertEqual(self.read("Source/Game/Old_Kit/New_Kit.module.json"), '{ "_name": "New_Kit" }\n')
        self.assertFalse((self.root / "Source/Game/Old_Kit/Old_Kit.module.json").exists())

    def test_occupied_move_target_changes_nothing(self) -> None:
        self.write("Source/Engine/NewWidgetPanel.h", "struct Unrelated {};\n")   # 옮길 자리에 다른 파일이 있다(새 이름은 코드에 없다)
        run_git_or_raise(["add", "-A"], cwd=self.root)
        before = {path: path.read_bytes() for path in self.root.rglob("*") if path.is_file() and path.relative_to(self.root).parts[0] not in (".git", "build")}
        self.assertNotEqual(run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel"]), 0)
        after = {path: path.read_bytes() for path in self.root.rglob("*") if path.is_file() and path.relative_to(self.root).parts[0] not in (".git", "build")}
        self.assertEqual(before, after, "계획에서 멈추면 내용 · 금지 이름 표 · 파일 위치 모두 그대로다")

    def test_failed_apply_rolls_back(self) -> None:
        before = {path: path.read_bytes() for path in self.root.rglob("*") if path.is_file() and path.relative_to(self.root).parts[0] not in (".git", "build")}
        with mock.patch.object(rename_symbol, "write_naming_table", side_effect=ValueError("깨진 표")):
            self.assertNotEqual(run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel"]), 0)
        after = {path: path.read_bytes() for path in self.root.rglob("*") if path.is_file() and path.relative_to(self.root).parts[0] not in (".git", "build")}
        self.assertEqual(before, after, "적용 중 실패하면 옮긴 파일 · 바꾼 글을 되돌린다")

    def test_paths_scope_renames_only_under_the_prefix(self) -> None:
        self.write("Source/Editor/Panel.cpp", "int settings = 0;\n")
        self.write("Source/Engine/Config.cpp", "int settings = 0;\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        pairs = self.write_pairs([{"old": "settings", "new": "preferences", "why": "t", "paths": ["Source/Editor/"]}])
        self.assertEqual(run_rename(self.root, ["--pairs", pairs]), 0)
        self.assertEqual(self.read("Source/Editor/Panel.cpp"), "int preferences = 0;\n")
        self.assertEqual(self.read("Source/Engine/Config.cpp"), "int settings = 0;\n")
        self.assertNotIn("settings", json.loads(self.read(BANNED_NAMES_PATH))["_bannedNames"], "paths 범위의 옛 이름은 막지 않는다")
        # 범위 밖 형식의 같은 이름 리플렉션 칸은 이 개명의 직렬화 이름이 아니다
        self.write("Source/Engine/Store.h", "struct Store { PROPERTY() int _stamp; };\n")
        self.write("Source/Editor/Digest.cpp", "struct Digest { int _stamp; };\n")
        self.write("Content/a.xml", '<Store stamp="1"/>\n')
        run_git_or_raise(["add", "-A"], cwd=self.root)
        pairs = self.write_pairs([{"old": "_stamp", "new": "_digest", "why": "t", "paths": ["Source/Editor/"]}])
        self.assertEqual(run_rename(self.root, ["--pairs", pairs]), 0)
        self.assertEqual(self.read("Source/Editor/Digest.cpp"), "struct Digest { int _digest; };\n")
        self.assertEqual(self.read("Content/a.xml"), '<Store stamp="1"/>\n')

    def test_reapply_finishes_after_a_merge(self) -> None:
        self.write("Source/Engine/Merged.cpp", "NewWidgetPanel a; OldWidgetPanel b;\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        pairs = self.write_pairs([{"old": "OldWidgetPanel", "new": "NewWidgetPanel", "why": "t"}])
        self.assertNotEqual(run_rename(self.root, ["--pairs", pairs]), 0)
        self.assertEqual(run_rename(self.root, ["--pairs", pairs, "--reapply"]), 0)
        self.assertEqual(self.read("Source/Engine/Merged.cpp"), "NewWidgetPanel a; NewWidgetPanel b;\n")
        self.assertIn("OldWidgetPanel", json.loads(self.read(BANNED_NAMES_PATH))["_bannedNames"], "적용한 쌍은 금지 이름 표에 남는다")

    def test_pair_table_inside_the_repository_is_refused(self) -> None:
        self.write("Config/pairs.json", json.dumps([{"old": "OldWidgetPanel", "new": "NewWidgetPanel", "why": "t"}]))
        with self.assertRaises(SystemExit):
            run_rename(self.root, ["--pairs", str(self.root / "Config" / "pairs.json")])
        self.assertIn("OldWidgetPanel", self.read("Source/Engine/OldWidgetPanel.h"), "멈추면 아무것도 바꾸지 않는다")

    def test_shader_code_with_the_same_spelling_stops(self) -> None:
        """1c98cada06: C++ 의 XML 읽기 개명이 GPU 버퍼 원소를 읽는 셰이더 함수까지 바꿨다. 셰이더 코드는 멈추고, 주석 · 공유 선언은 바꾼다."""
        self.write("Source/Engine/Probe.cpp", "void readOldWidget();\n")
        self.write("Content/shaders/probe.hlsli", "// C++ readOldWidget 과 짝\nfloat4 readOldWidget( uint index );\n")
        self.write("Content/shaders/note.hlsl", "// readOldWidget 을 C++ 가 부른다\nfloat4 main() : SV_Target { return 0; }\n")
        self.write("Content/shaders/shared.hlsli", '#include "shader_shared.hlsli"\nSW_SHADER_SHARED_DEFINITION void readOldWidget();\n')
        run_git_or_raise(["add", "-A"], cwd=self.root)
        before = {path: path.read_bytes() for path in self.root.rglob("*") if path.is_file() and path.relative_to(self.root).parts[0] not in (".git", "build")}
        with mock.patch("sys.stderr", new_callable=io.StringIO) as stderr:
            self.assertNotEqual(run_rename(self.root, ["readOldWidget=readNewWidget"]), 0)
        self.assertIn("Content/shaders/probe.hlsli:2", stderr.getvalue())
        self.assertNotIn("note.hlsl", stderr.getvalue(), "셰이더 주석은 멈추지 않는다")
        self.assertNotIn("shared.hlsli", stderr.getvalue(), "공유 선언은 C++ 와 같은 이름이다")
        after = {path: path.read_bytes() for path in self.root.rglob("*") if path.is_file() and path.relative_to(self.root).parts[0] not in (".git", "build")}
        self.assertEqual(before, after, "멈추면 아무 파일도 바꾸지 않는다")
        # 셰이더 코드를 치우면 주석 · 공유 선언은 C++ 와 함께 바뀐다
        self.write("Content/shaders/probe.hlsli", "// C++ readOldWidget 과 짝\nfloat4 readElement( uint index );\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertEqual(run_rename(self.root, ["readOldWidget=readNewWidget", "--no-ban"]), 0)
        self.assertEqual(self.read("Content/shaders/probe.hlsli"), "// C++ readNewWidget 과 짝\nfloat4 readElement( uint index );\n")
        self.assertEqual(self.read("Content/shaders/note.hlsl"), "// readNewWidget 을 C++ 가 부른다\nfloat4 main() : SV_Target { return 0; }\n")
        self.assertEqual(self.read("Content/shaders/shared.hlsli"), '#include "shader_shared.hlsli"\nSW_SHADER_SHARED_DEFINITION void readNewWidget();\n')

    def test_shader_code_renames_when_asked(self) -> None:
        self.write("Content/shaders/probe.hlsli", "float4 readOldWidget( uint index );\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertEqual(run_rename(self.root, ["readOldWidget=readNewWidget", "--include-shader-code"]), 0)
        self.assertEqual(self.read("Content/shaders/probe.hlsli"), "float4 readNewWidget( uint index );\n")
        pairs = self.write_pairs([{"old": "readNewWidget", "new": "readOtherWidget", "why": "t", "shaders": True}])
        self.assertEqual(run_rename(self.root, ["--pairs", pairs]), 0)
        self.assertEqual(self.read("Content/shaders/probe.hlsli"), "float4 readOtherWidget( uint index );\n")

    def test_banned_new_name_is_refused_except_revert(self) -> None:
        """금지 표의 옛 이름으로 바꾸면 거절하고, 되돌리기(그 줄이 지금 이름을 가리킨다)는 받아 반대 방향 줄을 지운다 — 표에 A → B → A 고리를 남기지 않는다."""
        self.assertEqual(run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel"]), 0)
        table = json.loads(self.read(BANNED_NAMES_PATH))
        table["_bannedNames"]["GoneWidgetPanel"] = "OtherWidgetPanel — 다른 이름으로 바꿨다"
        self.write(BANNED_NAMES_PATH, dump_naming_table(table))
        run_git_or_raise(["add", "-A"], cwd=self.root)
        with mock.patch("sys.stderr", new_callable=io.StringIO) as stderr:
            self.assertNotEqual(run_rename(self.root, ["NewWidgetPanel=GoneWidgetPanel"]), 0)
        self.assertIn("금지 이름 표", stderr.getvalue())
        self.assertIn("struct NewWidgetPanel", self.read("Source/Engine/NewWidgetPanel.h"))
        self.assertEqual(run_rename(self.root, ["NewWidgetPanel=OldWidgetPanel", "--force"]), 0)   # 되돌리기 — 헤더 문자열에 옛 철자가 남아 겹침 검사를 끈다
        self.assertIn("struct OldWidgetPanel", self.read("Source/Engine/OldWidgetPanel.h"))
        banned = json.loads(self.read(BANNED_NAMES_PATH))["_bannedNames"]
        self.assertNotIn("OldWidgetPanel", banned)
        self.assertTrue(banned["NewWidgetPanel"].startswith("OldWidgetPanel — "))
        self.assertEqual(find_banned_names_cycle_problem(banned), [])

    def test_reverse_pair_is_a_table_problem(self) -> None:
        self.assertEqual(len(find_banned_names_cycle_problem({"OldWidgetPanel": "NewWidgetPanel — a", "NewWidgetPanel": "OldWidgetPanel — b"})), 1)
        self.assertEqual(len(find_banned_names_cycle_problem({"OldA": "OldB — a", "OldB": "OldC — b", "OldC": "OldA — c"})), 1)
        self.assertEqual(find_banned_names_cycle_problem({"OldA": "OldB — a", "OldB": "NewC — b"}), [])

    def test_reapply_reads_the_banned_names_table(self) -> None:
        self.assertEqual(run_rename(self.root, ["--pairs", self.write_pairs([{"old": "OldWidgetPanel", "new": "NewWidgetPanel", "why": "패널 이름"}])]), 0)
        self.write("Source/Engine/Merged.cpp", "OldWidgetPanel b;\n")   # 옛 바탕 갈래가 옛 이름을 다시 들여왔다
        table = json.loads(self.read(BANNED_NAMES_PATH))
        table["_bannedNames"]["OldWidgetThing"] = "NewWidgetThing — 새 끝점이 옛 철자를 다시 쓴다. reapply 하지 않는다(2026-11-28)"
        self.write(BANNED_NAMES_PATH, dump_naming_table(table))
        self.write("Source/Engine/Thing.cpp", "OldWidgetThing c;\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertEqual(run_rename(self.root, ["--reapply"]), 0)
        self.assertEqual(self.read("Source/Engine/Merged.cpp"), "NewWidgetPanel b;\n")
        self.assertEqual(self.read("Source/Engine/Thing.cpp"), "OldWidgetThing c;\n", "reapply 하지 않는다 줄은 건너뛴다")


if __name__ == "__main__":
    unittest.main()
