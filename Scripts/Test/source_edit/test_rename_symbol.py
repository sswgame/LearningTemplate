"""
Scripts/Test/source_edit/test_rename_symbol.py

이름 바꾸기(`rename-symbol`)와 데이터에 적힌 리플렉션 이름(`serialized_rename.py`) 검사.

실행: python -X utf8 Scripts/Test/source_edit/test_rename_symbol.py (CTest `Scripts.RenameSymbol`).
"""

from __future__ import annotations

import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common import script_command as command  # noqa: E402
from common.fixture_files import write_fixture_file  # noqa: E402
from common.git import run_git_or_raise  # noqa: E402
from common.layer_rules import GRID_FILE, MODULE_ROOT_FOLDER, TARGET_LAYERS_FILE, get_layer_table_path  # noqa: E402
from environment_setup import toolchain_detect  # noqa: E402
from lint.lint_rule import BANNED_NAMES_END_TEXT  # noqa: E402
from lint.rules.naming_rules import find_banned_names_cycle_problem, find_banned_names_end_problem  # noqa: E402
from source_edit import rename_symbol  # noqa: E402
from source_edit.move_source import BANNED_NAMES_PATH, dump_naming_table, rewrite_rename_target, rewrite_unmarked_lines  # noqa: E402
from source_edit.rename_symbol import RenameSymbolCommand  # noqa: E402
from common.reflection_schema import make_serialized_name, read_schema  # noqa: E402
from source_edit.rename_table import TableRow, write_rename_table  # noqa: E402
from source_edit.serialized_rename import make_field_rename, replace_serialized_name  # noqa: E402
from source_edit.text_readers import find_text_reader_problems  # noqa: E402


# ------------------------------------------------------------------------------
# 이름 바꾸기 도구의 안전 규칙 회귀 검사 — 임시 git 저장소에서 돌린다.
#
# - C 계열 · 파이썬 소스의 문자열 안은 기본으로 건너뛰고, `--include-strings` 면 함께 바꾼다.
# - 새 이름이 코드에 이미 있으면 멈추고, `--force` 면 바꾼다.
# - 짧거나 흔한 이름(낱말 하나 · 6 글자 미만)은 거절한다.
# - 옛 이름을 `_bannedNames` 에 올린다(까닭과 날짜를 적는다). 새 이름이 표의 옛 이름이면 거절하고, 되돌리기는 반대 방향 줄을 지운다.
# - 형식 이름과 같은 줄기의 파일(`Old.h` · `TestOld.cpp`)을 `git mv` 로 옮긴다. 옮길 자리가 이미 있으면 아무 파일도 바꾸지 않고, 적용 중 실패하면 되돌린다.
# - `--reapply` 는 새 이름이 이미 있어도 남은 옛 이름을 마저 바꾼다(병합 뒤 다시 돌리기).
# - `keep-old-name` 표지가 있는 줄은 그대로 둔다.
# - 쌍의 `paths` 범위는 그 접두 아래만 바꾸고, 흔한 이름도 받고, 옛 이름을 막지 않는다.
# - 뒤에 `/` 가 오는 낱말(경로의 폴더 이름)은 바꾸지 않는다.
# - 리플렉션 칸의 개명은 데이터에서 그 형식의 원소만 바꾸고, 형식을 정할 수 없거나 바꾼 뒤 읽는 곳이 없는 이름이 남으면 아무것도 바꾸지 않는다.
# - 개명 표(.tsv) 하나의 `형식.칸` · 좁힌 줄 · 저장소 전체 줄을 한 번에 적용하고, 겹침 · 빈 새 이름 · 옮겨 못 찾은 파일 · 까닭 없이 남은 옛 이름이 있으면 아무것도 바꾸지 않는다.
# - 경로 줄(`Source/…`)은 이름 줄과 한 표에 섞어도 파일마다 최종 자리 하나로 옮기고, 옮긴 뒤 없어진 경로 · 이름이 남은 글을 알린다.
# - 셰이더 코드의 같은 철자는 멈추고(`--include-shader-code` · `"shaders": true` 면 바꾼다), 셰이더 주석과 공유 선언 헤더는 바꾼다.
# ------------------------------------------------------------------------------
def _run_rename(root: Path, list_argument: list[str]) -> int:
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

    def test_python_literal_spans_follow_tokenize_lines(self) -> None:
        """폼 피드 · 줄 구분 문자(\\x0c · \\u2028)가 든 파이썬 글에서도 리터럴 구간이 그 리터럴 자리다(splitlines 로 줄 머리를 세면 뒤 줄이 밀렸다)."""
        for text in ('x = 1\x0c\ny = "OldName"\n', 'x = "a b"\ny = "OldName"\n'):
            spans = rename_symbol.find_literal_spans(Path("a.py"), text)
            self.assertIn('"OldName"', [text[begin:end] for begin, end in spans], repr(text))

    def test_marked_lines_stay(self) -> None:
        """표지 줄은 지키고 나머지 줄은 바꾸는지 본다."""
        rename = lambda part: part.replace("OldName", "NewName")  # noqa: E731
        text = "use `OldName`\nnot `OldName` <!-- keep-old-name -->\n`OldName` again\n"
        assert rewrite_unmarked_lines(text, rename) == "use `NewName`\nnot `OldName` <!-- keep-old-name -->\n`NewName` again\n"
        assert rewrite_unmarked_lines("`OldName`", rename) == "`NewName`"
        table = dump_naming_table({"_comment": "OldName", "_bannedNames": {"OldName": "OldName — x"}})
        assert json.loads(rewrite_rename_target(BANNED_NAMES_PATH, table, rename)) == {"_comment": "OldName", "_bannedNames": {"OldName": "NewName — x", "~": BANNED_NAMES_END_TEXT}}
        assert rewrite_rename_target("Scripts/lint/tables/NamingWords.json", '{"_keep": {"OldName": "y"}}', rename) == '{"_keep": {"NewName": "y"}}'
        assert rewrite_rename_target("Scripts/lint/tables/CodePatterns.json", "OldName", rename) == "NewName"

    def test_schema_reads_declarations(self) -> None:
        """실제 사례(e15f47d876): 사진 단계의 `_b` 멤버로 옮긴 개명이 시나리오 13 개의 옛 속성 이름을 남겼다. 선언에서 읽은 칸이 이전 · 검사의 바탕이다."""
        assert make_serialized_name("_bRequiresForeground") == "requiresForeground" and make_serialized_name("_fileName") == "fileName"
        assert make_serialized_name("_bias") == "bias" and make_serialized_name("_b") == "b" and make_serialized_name("clips") == "clips"
        schema = read_schema({"Source/Shot.h": (
            "#define PROPERTY( ... )\n"
            "REFLECT()\nstruct SW_API Shot final : public Base<int>, IStep\n{\n"
            "    // PROPERTY() 설명 속 _notAField;\n"
            "    PROPERTY( Required )\n    string _fileName;\n"
            "    PROPERTY( Min = min( 0, 1 ) )\n    bool32 _bHoldFrame : 1;\n"
            "    PROPERTY( Name = \"clips\", Alias = \"clip\" )\n    vector<Clip> _listClipName{};\n"
            "    PROPERTY( NoSave )\n    uint32 _cacheStamp;\n"   # 칸 없는 상태 선언 — 데이터에 이름이 없다
            "    float32 _plainField;\n};\n"
            # 실제 사례(38724f6c69d): 테스트 접근용 반사를 데이터 형식으로 읽어 JSON 맵 열쇠 "Mesh" · 손으로 쓴 `<VisemeTrack>` 을 모르는 칸이라 했다
            "REFLECT( DevReflect )\nclass Probe\n{\n    PROPERTY( NoSave )\n    uint32 _cursor;\n};\n"
            # 값 하나로 싣는 형식은 글 하나로 적혀 데이터에 그 이름의 원소 · 칸이 없다. 글자가 겹치는 다른 키(`DisplayName = "Value"`)는 빼는 까닭이 아니다
            "REFLECT( Category = \"Core\", Value )\nstruct Handle\n{\n    uint64 _id;\n};\n"
            "REFLECT( DisplayName = \"a, Value\" )\nstruct Labeled\n{\n    PROPERTY()\n    Handle _target;\n};\n"
            "ENUM()\nenum class Mode : uint8\n{\n    Fast ENUMERATOR( Meta = \"a, b\", Data = { max( 1, 2 ),\n        \"}, c\" } ) = 1,\n    Slow,\n};\n")})
        assert set(schema.types) == {"Shot", "Labeled"}, schema.types.keys()
        shot = schema.types["Shot"]
        assert shot.bases == ["Base", "IStep"], shot
        assert [item.data_names for item in shot.fields] == [("_fileName", "fileName"), ("_bHoldFrame", "holdFrame"), ("clips", "clips", "clip")], shot.fields
        assert shot.fields[2].is_container and shot.fields[2].item_type == "Clip"
        assert schema.enums["Mode"].values == ["Fast", "Slow"], schema.enums
        # `Name =` 을 적은 칸 · 리플렉션이 아닌 멤버의 개명은 데이터에 할 일이 없다
        assert make_field_rename(schema, "_listClipName", "_listClipTitle") is None and make_field_rename(schema, "_plainField", "_simpleField") is None

    def test_schema_flattens_nested_struct_members(self) -> None:
        """`PROPERTY( Flatten )` 구조체의 칸은 그 자리의 바깥 칸이다. 데이터가 바깥 원소에 적으므로 안쪽 형식으로 고른 개명도 바깥 이름을 바꾼다."""
        schema = read_schema({"Source/Player.h": (
            "REFLECT()\nclass Player\n{\n"
            "    REFLECT()\n    struct Setup\n    {\n        PROPERTY( Min = 0 )\n        float32 _reach;\n        PROPERTY( NoSave )\n        float32 _cache;\n    };\n"
            "    PROPERTY()\n    float32 _speed;\n    PROPERTY( Flatten )\n    Setup _setup{};\n    PROPERTY()\n    float32 _arc;\n};\n")})
        assert [item.member for item in schema.types["Player"].fields] == ["_speed", "_reach", "_arc"], schema.types["Player"].fields
        assert [item.member for item in schema.types["Setup"].fields] == ["_reach"] and schema.types["Player"].flattened == ["Setup"]
        assert make_field_rename(schema, "_reach", "_range").targets == {"Player", "Setup"}

    def test_schema_reads_list_macro_enumerators(self) -> None:
        """실제 사례(w-enumtables · w-expansion 병합): 열거자를 목록 매크로로 내자 `ArenaUnitType` · `WesternInteractionType` 의 데이터 값 39 곳이 "값이 아니다" 로 걸렸다."""
        schema = read_schema({"Source/Type.h": (
            "#define SW_UNIT_TYPE_LIST( X ) \\\n"
            "    X( Player, 1, makeColor( 1, 2 ) ) /* 조종자 */ \\\n"
            "    X( Grunt, 2, makeColor( 3, 4 ) )\n"
            "#define SW_UNIT_TYPE_ENUMERATOR( id, cost, color ) id,\n"
            "ENUM()\nenum class UnitType : uint8\n{\n"
            "    SW_UNIT_TYPE_LIST( SW_UNIT_TYPE_ENUMERATOR )\n"
            "#undef SW_UNIT_TYPE_ENUMERATOR\n"
            "    Count\n};\n"
            "ENUM()\nenum class Slot : uint8\n{\n"
            "#define SW_SLOT_ENUMERATOR( type, name ) name,\n"
            "    SW_SLOT_LIST( SW_SLOT_ENUMERATOR )\n"   # 목록이 다른 파일에 있다 — 펴지 않아 그 열거형을 적은 데이터는 검사에 걸린다(조용히 지나가지 않는다)
            "};\n")})
        assert schema.enums["UnitType"].values == ["Player", "Grunt", "Count"], schema.enums["UnitType"]
        assert schema.enums["Slot"].values == ["SW_SLOT_LIST"], schema.enums["Slot"]
        # 실제 사례(패스 종류 표의 XML 이전): 표가 적는 `EngineConstant` · `EngineTextureRole` 의 목록은 셰이더와 함께 읽는 .hlsli 에 있다
        shared = {"Content/shared/slots.hlsli": "// 칸 목록\n#define SW_SLOT_LIST( X ) \\\n    X( float4, BloomParams ) \\\n    X( float4x4, ViewProjection )\n"}
        source = {"Source/Slot.h": "#define SW_SLOT_ENUMERATOR( type, name ) name,\nENUM()\nenum class Slot : uint8\n{\n    SW_SLOT_LIST( SW_SLOT_ENUMERATOR )\n    Count\n};\n"}
        assert read_schema(source, shared).enums["Slot"].values == ["BloomParams", "ViewProjection", "Count"]

    def test_schema_reads_list_macro_members(self) -> None:
        """실제 사례(감시 값 비교): 열거자와 그 값을 든 칸을 한 목록에서 내면 형식 몸통에 칸 선언 글자가 없다. 펴지 않으면 시나리오의 `equals` · `near` 가 "선언에 없는 이름" 이다."""
        schema = read_schema({"Source/Expect.h": (
            "#define SW_RULE_LIST( X ) \\\n"
            "    X( Equals, equals, optional<string>, \"==\", () ) \\\n"
            "    X( IsAsset, isAsset, DataPath, nullptr, ( Tooltip = \"Asset (guid:...), or a scene\", Alias = \"asset\" ) )\n"
            "REFLECT()\nstruct Expect\n{\n"
            "    PROPERTY()\n    optional<float32> _tolerance{};\n"
            "#define SW_RULE_FIELD( id, name, Type, prefix, propertyArguments ) \\\n"
            "    PROPERTY propertyArguments \\\n"
            "    Type _##name{};\n"
            "    SW_RULE_LIST( SW_RULE_FIELD )\n"
            "#undef SW_RULE_FIELD\n"
            "#define SW_RULE_NAME( id, name, Type, prefix, propertyArguments ) #name,\n"
            "    static constexpr const char* kArrName[] = { SW_RULE_LIST( SW_RULE_NAME ) };\n"   # 칸을 내지 않는 줄 매크로는 펴지 않는다
            "};\n")})
        fields = schema.types["Expect"].fields
        assert [item.data_names for item in fields] == [("_tolerance", "tolerance"), ("_equals", "equals"), ("_isAsset", "isAsset", "asset")], fields
        assert fields[1].item_type == "string" and fields[2].cpp_type == "DataPath", fields

    def test_serialized_names_in_code_text(self) -> None:
        """코드 · 문서 글은 직렬화 이름이 적히는 꼴만 바꾼다."""
        pair = ("fileName", "outputPath")
        assert replace_serialized_name('find( "fileName" ); parse( "Shot fileName=a" ); string fileName = "a"; if ( fileName == b )', *pair) == (
            'find( "outputPath" ); parse( "Shot outputPath=a" ); string fileName = "a"; if ( fileName == b )', 2)
        assert replace_serialized_name("the fileName of a shot", *pair) == ("the fileName of a shot", 0), "글 속 낱말은 남긴다"


class RenameSymbolTest(unittest.TestCase):
    def setUp(self) -> None:
        self._folder = tempfile.TemporaryDirectory()
        self._pairs_folder = tempfile.TemporaryDirectory()   # 쌍 표는 저장소 밖에만 둔다
        self.root = Path(self._folder.name)
        self.write(BANNED_NAMES_PATH, json.dumps({"_comment": "테스트 표", "_bannedNames": {}}, indent=2) + "\n")
        self.write("Source/Engine/OldWidgetPanel.h", 'struct OldWidgetPanel {};\nconst char* kName = "OldWidgetPanel";\n')
        self.write("Test/Unit/Engine/TestOldWidgetPanel.cpp", '#include "Engine/OldWidgetPanel.h"\nOldWidgetPanel g_panel;\n')
        self.write("docs/Note.md", "`OldWidgetPanel` 를 쓴다.\n옛 이름 `OldWidgetPanel` <!-- keep-old-name -->\n")
        run_git_or_raise(["init", "-q"], cwd=self.root)
        run_git_or_raise(["add", "-A"], cwd=self.root)

    def tearDown(self) -> None:
        self._folder.cleanup()
        self._pairs_folder.cleanup()

    def write(self, relative: str, text: str) -> None:
        write_fixture_file(self.root / relative, text)

    def read(self, relative: str) -> str:
        return (self.root / relative).read_text(encoding="utf-8")

    def write_pairs(self, list_pair: list[dict]) -> str:
        path = Path(self._pairs_folder.name) / "pairs.json"
        path.write_text(json.dumps(list_pair), encoding="utf-8")
        return str(path)

    # ── 한 쌍 도구에서 온 규칙 ──

    def test_strings_are_skipped_by_default(self) -> None:
        self.assertEqual(_run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel"]), 0)
        header = (self.root / "Source/Engine/OldWidgetPanel.h").read_text(encoding="utf-8") if (self.root / "Source/Engine/OldWidgetPanel.h").exists() else \
            self.read("Source/Engine/NewWidgetPanel.h")
        self.assertIn("struct NewWidgetPanel", header)
        self.assertIn('"OldWidgetPanel"', header)

    def test_include_strings_changes_literals_too(self) -> None:
        self.assertEqual(_run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel", "--include-strings"]), 0)
        header = next(self.root.glob("Source/Engine/*WidgetPanel.h")).read_text(encoding="utf-8")
        self.assertIn('"NewWidgetPanel"', header)

    def test_existing_new_name_stops_unless_forced(self) -> None:
        self.write("Source/Engine/Other.cpp", "int NewWidgetPanel = 0;\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertNotEqual(_run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel"]), 0)
        self.assertIn("struct OldWidgetPanel", self.read("Source/Engine/OldWidgetPanel.h"))
        self.assertEqual(_run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel", "--force"]), 0)
        self.assertIn("struct NewWidgetPanel", next(self.root.glob("Source/Engine/*WidgetPanel.h")).read_text(encoding="utf-8"))

    def test_marked_lines_keep_the_old_name(self) -> None:
        self.assertEqual(_run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel"]), 0)
        self.assertEqual(self.read("docs/Note.md"), "`NewWidgetPanel` 를 쓴다.\n옛 이름 `OldWidgetPanel` <!-- keep-old-name -->\n")

    # ── 쌍 표 도구에서 온 규칙 ──

    def test_short_or_common_names_are_refused(self) -> None:
        self.write("Source/Engine/Short.cpp", "int reads = 0;\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertNotEqual(_run_rename(self.root, ["--pairs", self.write_pairs([{"old": "reads", "new": "uses", "why": "t"}])]), 0)
        self.assertIn("int reads", self.read("Source/Engine/Short.cpp"))

    def test_paths_limit_the_rename(self) -> None:
        self.write("Source/Engine/Short.cpp", "int reads = 0;\n// https://example.org/reads/x\n")
        self.write("Source/Other/Short.cpp", "int reads = 1;\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        pairs = self.write_pairs([{"old": "reads", "new": "uses", "why": "t", "ban": False, "paths": ["Source/Engine/Short.cpp"]}])
        self.assertEqual(_run_rename(self.root, ["--pairs", pairs]), 0)
        self.assertEqual(self.read("Source/Engine/Short.cpp"), "int uses = 0;\n// https://example.org/reads/x\n")   # 주소 안은 그대로
        self.assertEqual(self.read("Source/Other/Short.cpp"), "int reads = 1;\n")

    def test_external_names_stay(self) -> None:
        self.write("Source/Engine/Jolt.h", "#include <Jolt/Physics/OldWidgetPanel.h>\nJPH::OldWidgetPanel a; JPH::Body::OldWidgetPanel b; sw::OldWidgetPanel c;\n")
        self.write("ThirdParty/lib/src/OldWidgetPanel.cpp", "int OldWidgetPanel;\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertEqual(_run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel"]), 0)
        self.assertEqual(self.read("Source/Engine/Jolt.h"),
                         "#include <Jolt/Physics/OldWidgetPanel.h>\nJPH::OldWidgetPanel a; JPH::Body::OldWidgetPanel b; sw::NewWidgetPanel c;\n")   # 바깥 이름공간 · <…> include 는 그대로
        self.assertEqual(self.read("ThirdParty/lib/src/OldWidgetPanel.cpp"), "int OldWidgetPanel;\n")   # 서드파티 소스는 남의 코드

    def test_external_header_spelling_is_refused(self) -> None:
        """실제 사례(0b6c27f0b7): ImGuiIO 필드 MousePos 를 우리 이름으로 알고 io.MousePos 까지 바꿨다."""
        self.write("ThirdParty/imgui/include/imgui.h", "struct ImGuiIO { ImVec2 MousePos; }; // OtherCursorPos 는 주석이다\nint pos;\n")
        self.write("Source/Editor/Input.cpp", "struct Cursor { float _mousePos; };\nvoid f( ImGuiIO& io, Cursor& c ) { c._mousePos = io.MousePos.x; float MousePos = 0; }\n")
        self.write("Source/Editor/Local.cpp", "void g( ImGuiIO* io ) { int pos = io->pos + 1; return pos; }\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertNotEqual(_run_rename(self.root, ["MousePos=MousePosition"]), 0)
        self.assertIn("io.MousePos", self.read("Source/Editor/Input.cpp"))
        # 주석 속 낱말은 바깥 이름이 아니고, 우리 형식 멤버는 바꾼다
        self.assertEqual(_run_rename(self.root, ["OtherCursorPos=OtherCursorPosition", "_mousePos=_mousePosition"]), 0)
        self.assertIn("c._mousePosition = io.MousePos.x", self.read("Source/Editor/Input.cpp"))
        # paths 범위의 지역 이름은 바꾸되 바깥 형식의 멤버 접근 자리는 둔다
        pairs = self.write_pairs([{"old": "pos", "new": "position", "why": "t", "paths": ["Source/Editor/Local.cpp"]}])
        self.assertEqual(_run_rename(self.root, ["--pairs", pairs]), 0)
        self.assertEqual(self.read("Source/Editor/Local.cpp"), "void g( ImGuiIO* io ) { int position = io->pos + 1; return position; }\n")
        self.assertIn('"MousePos": "ThirdParty/imgui/include/imgui.h"',
                      (self.root / rename_symbol.EXTERNAL_INDEX_PATH).read_text(encoding="utf-8"), "색인은 캐시에 남는다")
        # 깊은 폴더의 헤더만 바뀌어도 내용 해시로 색인을 다시 만든다(폴더 시각은 움직이지 않는다)
        self.write("Source/Editor/Deep.cpp", "struct Deep { int _deepField; }; void h( Deep& d ) { d._deepField = 0; }\n")
        self.write("ThirdParty/imgui/include/imgui.h", "struct ImGuiIO { ImVec2 MousePos; int _deepField; };\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertNotEqual(_run_rename(self.root, ["_deepField=_deepMember"]), 0)
        # externalName 으로 바꾼 바깥 철자는 금지 이름 표에 올리지 않는다
        self.assertEqual(_run_rename(self.root, ["--pairs", self.write_pairs([{"old": "_deepField", "new": "_deepMember", "why": "t", "externalName": True}])]), 0)
        self.assertIn("d._deepMember = 0", self.read("Source/Editor/Deep.cpp"))
        self.assertNotIn("_deepField", json.loads(self.read(BANNED_NAMES_PATH))["_bannedNames"])

    def test_old_name_is_banned_with_reason(self) -> None:
        self.assertEqual(_run_rename(self.root, ["--pairs", self.write_pairs([{"old": "OldWidgetPanel", "new": "NewWidgetPanel", "why": "패널 이름"}])]), 0)
        banned = json.loads(self.read(BANNED_NAMES_PATH))["_bannedNames"]
        self.assertIn("OldWidgetPanel", banned)
        self.assertIn("NewWidgetPanel", banned["OldWidgetPanel"])
        self.assertIn("패널 이름", banned["OldWidgetPanel"])

    def test_banned_names_go_above_end_marker(self) -> None:
        """새 줄은 끝 표지 위에 들어가고, 두 번 더해도 표지가 맨 끝 줄이며 JSON 으로 읽힌다(2026-11-29 개명 도구가 표지 뒤에 두 번 붙였다)."""
        self.write(BANNED_NAMES_PATH, json.dumps({"_comment": "테스트 표", "_bannedNames": {"Gone": "Here — x", "~": "끝"}}, ensure_ascii=False, indent=2) + "\n")
        self.write("Source/Engine/OldWidgetThing.h", "struct OldWidgetThing {};\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertEqual(_run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel"]), 0)
        self.assertEqual(_run_rename(self.root, ["OldWidgetThing=NewWidgetThing"]), 0)
        text = self.read(BANNED_NAMES_PATH)
        banned = json.loads(text)["_bannedNames"]
        self.assertEqual(list(banned), ["Gone", "OldWidgetPanel", "OldWidgetThing", "~"])
        self.assertEqual(banned["~"], "끝", "표지 글은 지킨다")
        self.assertEqual(find_banned_names_end_problem(banned), [])
        self.assertTrue(text.endswith('"~": "끝"\n  }\n}\n'), text)

    def test_files_named_after_the_type_move(self) -> None:
        self.assertEqual(_run_rename(self.root, ["--pairs", self.write_pairs([{"old": "OldWidgetPanel", "new": "NewWidgetPanel", "why": "t"}])]), 0)
        self.assertTrue((self.root / "Source/Engine/NewWidgetPanel.h").is_file())
        self.assertTrue((self.root / "Test/Unit/Engine/TestNewWidgetPanel.cpp").is_file())
        self.assertFalse((self.root / "Source/Engine/OldWidgetPanel.h").exists())
        self.assertIn('#include "Engine/NewWidgetPanel.h"', self.read("Test/Unit/Engine/TestNewWidgetPanel.cpp"))

    def test_module_manifest_moves_with_its_name(self) -> None:
        """매니페스트는 파일 이름이 `_name` 과 같아야 한다 — 줄기(`Old_Kit.module`)가 이름과 달라도 함께 옮긴다."""
        self.write("Source/Game/Old_Kit/Old_Kit.module.json", '{ "_name": "Old_Kit" }\n')
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertEqual(_run_rename(self.root, ["--pairs", self.write_pairs([{"old": "Old_Kit", "new": "New_Kit", "why": "t", "ban": False}])]), 0)
        self.assertEqual(self.read("Source/Game/Old_Kit/New_Kit.module.json"), '{ "_name": "New_Kit" }\n')
        self.assertFalse((self.root / "Source/Game/Old_Kit/Old_Kit.module.json").exists())

    def test_occupied_move_target_changes_nothing(self) -> None:
        self.write("Source/Engine/NewWidgetPanel.h", "struct Unrelated {};\n")   # 옮길 자리에 다른 파일이 있다(새 이름은 코드에 없다)
        run_git_or_raise(["add", "-A"], cwd=self.root)
        before = {path: path.read_bytes() for path in self.root.rglob("*") if path.is_file() and path.relative_to(self.root).parts[0] not in (".git", "build")}
        self.assertNotEqual(_run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel"]), 0)
        after = {path: path.read_bytes() for path in self.root.rglob("*") if path.is_file() and path.relative_to(self.root).parts[0] not in (".git", "build")}
        self.assertEqual(before, after, "계획에서 멈추면 내용 · 금지 이름 표 · 파일 위치 모두 그대로다")

    def test_failed_apply_rolls_back(self) -> None:
        before = {path: path.read_bytes() for path in self.root.rglob("*") if path.is_file() and path.relative_to(self.root).parts[0] not in (".git", "build")}
        with mock.patch.object(rename_symbol, "write_naming_table", side_effect=ValueError("깨진 표")):
            self.assertNotEqual(_run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel"]), 0)
        after = {path: path.read_bytes() for path in self.root.rglob("*") if path.is_file() and path.relative_to(self.root).parts[0] not in (".git", "build")}
        self.assertEqual(before, after, "적용 중 실패하면 옮긴 파일 · 바꾼 글을 되돌린다")

    def test_paths_scope_renames_only_under_the_prefix(self) -> None:
        self.write("Source/Editor/Panel.cpp", "int settings = 0;\n")
        self.write("Source/Engine/Config.cpp", "int settings = 0;\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        pairs = self.write_pairs([{"old": "settings", "new": "preferences", "why": "t", "paths": ["Source/Editor/"]}])
        self.assertEqual(_run_rename(self.root, ["--pairs", pairs]), 0)
        self.assertEqual(self.read("Source/Editor/Panel.cpp"), "int preferences = 0;\n")
        self.assertEqual(self.read("Source/Engine/Config.cpp"), "int settings = 0;\n")
        self.assertNotIn("settings", json.loads(self.read(BANNED_NAMES_PATH))["_bannedNames"], "paths 범위의 옛 이름은 막지 않는다")
        # 범위 밖 형식의 같은 이름 리플렉션 칸은 이 개명의 직렬화 이름이 아니다
        self.write("Source/Engine/Store.h", "struct Store { PROPERTY() int _stamp; };\n")
        self.write("Source/Editor/Digest.cpp", "struct Digest { int _stamp; };\n")
        self.write("Content/a.xml", '<Store stamp="1"/>\n')
        run_git_or_raise(["add", "-A"], cwd=self.root)
        pairs = self.write_pairs([{"old": "_stamp", "new": "_digest", "why": "t", "paths": ["Source/Editor/"]}])
        self.assertEqual(_run_rename(self.root, ["--pairs", pairs]), 0)
        self.assertEqual(self.read("Source/Editor/Digest.cpp"), "struct Digest { int _digest; };\n")
        self.assertEqual(self.read("Content/a.xml"), '<Store stamp="1"/>\n')

    # ── 데이터 이전 ──

    def write_catalogs(self) -> None:
        """칸 이름 `_radius` · `_speed` 를 함께 쓰는 형식 셋 — 씬에 저장되는 컴포넌트, 손으로 읽는 카탈로그 둘(칸은 include 한 헤더에만 있다)."""
        self.write("Source/Engine/Light.h", "REFLECT()\nclass LightComponent : public Component\n{\n    PROPERTY()\n    float32 _radius{};\n    PROPERTY()\n    Falloff _falloff{};\n"
                                            "    PROPERTY()\n    vector<Ring> _listRing{};\n};\n"
                                            "ENUM()\nenum class Falloff\n{\n    Linear,\n    Sharp,\n};\n"
                                            "REFLECT()\nstruct Ring\n{\n    PROPERTY()\n    float32 _radius{};\n};\n")
        self.write("Source/Game/MonsterDef.h", "REFLECT()\nstruct MonsterDef\n{\n    PROPERTY()\n    float32 _radius{};\n    PROPERTY()\n    float32 _speed{};\n};\n")
        self.write("Source/Game/MonsterCatalog.cpp", '#include "Game/MonsterDef.h"\nElement::of<&MonsterCatalog::_monster>( "Monster" );\n')
        self.write("Source/Game/Trap.cpp", 'REFLECT()\nstruct TrapDef\n{\n    PROPERTY()\n    float32 _radius{};\n    PROPERTY()\n    int32 _damage{};\n};\nread<TrapDef>( "Trap" );\n')
        self.write("Content/a.scene.xml", '<!-- radius 설명 -->\n<Scene>\n  <LightComponent _radius="1"   _falloff="Sharp"><_listRing><item _radius="2"/></_listRing></LightComponent>\n'
                                          "</Scene>\n")
        self.write("Content/a.monsters.xml", '<MonsterCatalog>\n  <Monster id="wolf" radius="3" speed="4"/>\n</MonsterCatalog>\n')
        self.write("Content/a.traps.xml", '<TrapCatalog><Trap radius="5" damage="6"/></TrapCatalog>\n')
        run_git_or_raise(["add", "-A"], cwd=self.root)

    def read_tree(self) -> dict[Path, bytes]:
        return {path: path.read_bytes() for path in self.root.rglob("*") if path.is_file() and path.relative_to(self.root).parts[0] not in (".git", "build")}

    def test_field_rename_changes_only_its_type(self) -> None:
        """같은 이름의 칸을 가진 형식이 여럿이어도 그 형식의 원소만 바뀐다 — 저장된 컴포넌트, 그 안의 목록 원소, 손으로 읽는 카탈로그."""
        self.write_catalogs()
        self.assertEqual(_run_rename(self.root, ["LightComponent._radius=_range"]), 0)
        self.assertEqual(self.read("Content/a.scene.xml"), '<!-- radius 설명 -->\n<Scene>\n  <LightComponent _range="1"   _falloff="Sharp"><_listRing><item _radius="2"/></_listRing></LightComponent>\n'
                                                           "</Scene>\n", "주석 · 서식 · 다른 형식의 원소는 그대로다")
        self.assertIn('radius="3"', self.read("Content/a.monsters.xml"))
        self.assertEqual(self.read("Source/Engine/Light.h").count("_radius"), 1, "같은 파일의 다른 형식 칸은 그대로다")
        # 손으로 읽는 원소: 칸의 형식을 원소 이름을 적은 파일이 아니라 include 한 헤더가 적는다
        self.assertEqual(_run_rename(self.root, ["MonsterDef._radius=_bodyRadius"]), 0)
        self.assertEqual(self.read("Content/a.monsters.xml"), '<MonsterCatalog>\n  <Monster id="wolf" bodyRadius="3" speed="4"/>\n</MonsterCatalog>\n')
        self.assertEqual(self.read("Content/a.traps.xml"), '<TrapCatalog><Trap radius="5" damage="6"/></TrapCatalog>\n')
        self.assertEqual(_run_rename(self.root, ["--verify"]), 0)

    def test_pairs_in_one_header_and_enum_value(self) -> None:
        """한 헤더의 두 형식을 한 표로 바꿔도 앞선 쌍이 민 본문 자리를 다시 찾고, 열거형 값은 그 열거형 칸에서만 바뀐다."""
        self.write_catalogs()
        pairs = self.write_pairs([{"old": "LightComponent._radius", "new": "_attenuationRange"}, {"old": "Ring._radius", "new": "_ringSize"}, {"old": "Falloff.Sharp", "new": "Steep"}])
        self.assertEqual(_run_rename(self.root, ["--pairs", pairs]), 0)
        header = self.read("Source/Engine/Light.h")
        self.assertIn("float32 _attenuationRange{};", header)
        self.assertIn("struct Ring\n{\n    PROPERTY()\n    float32 _ringSize{};", header)
        self.assertIn("    Steep,", header)
        self.assertIn('<LightComponent _attenuationRange="1"   _falloff="Steep"><_listRing><item _ringSize="2"/>', self.read("Content/a.scene.xml"))

    def test_enum_value_rename_reaches_its_list_macro(self) -> None:
        """열거자를 목록 매크로로 내는 열거형의 값 개명은 목록 줄의 열거자 칸을 고친다(몸통에는 열거자 글자가 없다). 같은 낱말을 적은 다른 칸 · 주석 · 다른 열거형은 그대로다.
        목록이 셰이더와 함께 읽는 .hlsli 에 있어도 같다."""
        self.write("Source/Engine/Type.h", "#define SW_UNIT_TYPE_LIST( X ) \\\n"
                                           "    X( Grunt, Tier::Grunt, makeColor( 1, 2 ) ) /* Grunt 설명 */ \\\n"
                                           "    X( Boss, Tier::Boss, makeColor( 3, 4 ) )\n"
                                           "#define SW_UNIT_TYPE_ENUMERATOR( id, tier, color ) id,\n"
                                           "ENUM()\nenum class UnitType : uint8\n{\n    SW_UNIT_TYPE_LIST( SW_UNIT_TYPE_ENUMERATOR )\n#undef SW_UNIT_TYPE_ENUMERATOR\n    Count\n};\n"
                                           "ENUM()\nenum class Tier : uint8\n{\n    Grunt,\n    Boss,\n};\n"
                                           "#define SW_SLOT_ENUMERATOR( type, name ) name,\n"
                                           "ENUM()\nenum class Slot : uint8\n{\n    SW_SLOT_LIST( SW_SLOT_ENUMERATOR )\n    Count\n};\n"
                                           "REFLECT()\nclass UnitComponent : public Component\n{\n    PROPERTY()\n    UnitType _type{};\n    PROPERTY()\n    Slot _slot{};\n};\n")
        self.write("Content/shared/slots.hlsli", "// 칸 목록\n#define SW_SLOT_LIST( X ) \\\n    X( float4, BloomParams ) \\\n    X( float4x4, ViewProjection )\n")
        self.write("Content/a.scene.xml", '<Scene>\n  <UnitComponent _type="Grunt" _slot="BloomParams"/>\n</Scene>\n')
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertEqual(_run_rename(self.root, ["UnitType.Grunt=Minion"]), 0)
        header = self.read("Source/Engine/Type.h")
        self.assertIn("X( Minion, Tier::Grunt, makeColor( 1, 2 ) ) /* Grunt 설명 */", header)
        self.assertIn("enum class Tier : uint8\n{\n    Grunt,", header)
        self.assertEqual(_run_rename(self.root, ["Slot.BloomParams=BloomLevels"]), 0)
        self.assertIn("X( float4, BloomLevels )", self.read("Content/shared/slots.hlsli"))
        self.assertEqual(self.read("Content/a.scene.xml"), '<Scene>\n  <UnitComponent _type="Minion" _slot="BloomLevels"/>\n</Scene>\n')
        self.assertEqual(_run_rename(self.root, ["--verify"]), 0)

    def test_unresolved_element_changes_nothing_until_bound(self) -> None:
        """한 파일이 두 형식을 알고 원소가 어느 쪽인지 말해 주지 않으면 자리를 알리고 멈춘다. `--bind` 가 정해 준다."""
        self.write_catalogs()
        self.write("Source/Game/Zone.cpp", '#include "Game/MonsterDef.h"\nREFLECT()\nstruct ZoneDef\n{\n    PROPERTY()\n    float32 _radius{};\n};\nread<ZoneDef, MonsterDef>( "Zone" );\n')
        self.write("Content/a.zones.xml", '<ZoneCatalog><Zone radius="7"/></ZoneCatalog>\n')
        run_git_or_raise(["add", "-A"], cwd=self.root)
        before = self.read_tree()
        with mock.patch("sys.stdout", new_callable=io.StringIO) as stdout:
            self.assertNotEqual(_run_rename(self.root, ["ZoneDef._radius=_extent"]), 0)
        self.assertIn("Content/a.zones.xml:1", stdout.getvalue())
        self.assertEqual(before, self.read_tree())
        self.assertEqual(_run_rename(self.root, ["ZoneDef._radius=_extent", "--bind", "ZoneCatalog/Zone=ZoneDef"]), 0)
        self.assertIn('<Zone extent="7"/>', self.read("Content/a.zones.xml"))

    def test_orphaned_data_name_is_refused(self) -> None:
        """이전하지 못한 이름이 남으면(여기서는 `--bind =-` 로 잘못 두었다) 바꾼 뒤의 전수 검사가 멈춘다. `--verify` 는 손으로 고친 선언 · 데이터의 어긋남을 찾는다."""
        self.write_catalogs()
        before = self.read_tree()
        with mock.patch("sys.stdout", new_callable=io.StringIO) as stdout:
            self.assertNotEqual(_run_rename(self.root, ["MonsterDef._speed=_walkSpeed", "--bind", "MonsterCatalog/Monster=-"]), 0)
        self.assertIn("Content/a.monsters.xml:2", stdout.getvalue())
        self.assertEqual(before, self.read_tree())
        self.assertEqual(_run_rename(self.root, ["--verify"]), 0)
        self.write("Source/Game/MonsterDef.h", self.read("Source/Game/MonsterDef.h").replace("_radius", "_bodyRadius"))   # 도구 없이 바꿨다
        self.write("Content/b.scene.xml", '<Scene><LightComponent _falloff="Blurry"/></Scene>\n')
        run_git_or_raise(["add", "-A"], cwd=self.root)
        with mock.patch("sys.stdout", new_callable=io.StringIO) as stdout:
            self.assertNotEqual(_run_rename(self.root, ["--verify"]), 0)
        self.assertIn("'radius'", stdout.getvalue())   # 다른 형식(TrapDef)이 같은 이름을 가져도 이 원소가 읽는 이름이 아니다
        self.assertIn("'Blurry'", stdout.getvalue())

    def test_config_json_and_binding_follow(self) -> None:
        """파일 이름이 형식 이름이 아닌 설정 JSON 은 키로 뿌리 형식을 정하고, UI 바인딩 식의 칸 이름도 함께 바뀐다."""
        self.write("Source/Engine/ServerConfig.h", "REFLECT()\nstruct ServerConfig\n{\n    PROPERTY()\n    int32 _maxPlayer{};\n    PROPERTY()\n    Limits _limits{};\n};\n"
                                                   "REFLECT()\nstruct Limits\n{\n    PROPERTY()\n    int32 _retryCount{};\n};\n"
                                                   "REFLECT()\nstruct OtherLimits\n{\n    PROPERTY()\n    int32 _retryCount{};\n};\n")
        self.write("Config/Server/Hub.json", '{\n    "_maxPlayer": 8, // 한 판\n    "_limits": { "_retryCount": 3 }\n}\n')
        self.write("Content/hud.ui.xml", '<Canvas text="{bind:_maxPlayer}"/>\n')
        self.write("Source/Engine/Canvas.cpp", 'read( "Canvas", "text" );\n')
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertEqual(_run_rename(self.root, ["Limits._retryCount=_attemptCount", "ServerConfig._maxPlayer=_playerLimit"]), 0)
        self.assertEqual(self.read("Config/Server/Hub.json"), '{\n    "_playerLimit": 8, // 한 판\n    "_limits": { "_attemptCount": 3 }\n}\n')
        self.assertEqual(self.read("Content/hud.ui.xml"), '<Canvas text="{bind:_playerLimit}"/>\n')
        self.write("Content/hud.ui.xml", '<Canvas text="{bind:_maxPlayer}"/>\n')
        with mock.patch("sys.stdout", new_callable=io.StringIO) as stdout:
            self.assertNotEqual(_run_rename(self.root, ["--verify"]), 0)
        self.assertIn("바인딩 '_maxPlayer'", stdout.getvalue())

    def test_reapply_finishes_after_a_merge(self) -> None:
        self.write("Source/Engine/Merged.cpp", "NewWidgetPanel a; OldWidgetPanel b;\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        pairs = self.write_pairs([{"old": "OldWidgetPanel", "new": "NewWidgetPanel", "why": "t"}])
        self.assertNotEqual(_run_rename(self.root, ["--pairs", pairs]), 0)
        self.assertEqual(_run_rename(self.root, ["--pairs", pairs, "--reapply"]), 0)
        self.assertEqual(self.read("Source/Engine/Merged.cpp"), "NewWidgetPanel a; NewWidgetPanel b;\n")
        self.assertIn("OldWidgetPanel", json.loads(self.read(BANNED_NAMES_PATH))["_bannedNames"], "적용한 쌍은 금지 이름 표에 남는다")

    def test_pair_table_inside_the_repository_is_refused(self) -> None:
        self.write("Config/pairs.json", json.dumps([{"old": "OldWidgetPanel", "new": "NewWidgetPanel", "why": "t"}]))
        self.assertNotEqual(_run_rename(self.root, ["--pairs", str(self.root / "Config" / "pairs.json")]), 0)
        self.assertIn("OldWidgetPanel", self.read("Source/Engine/OldWidgetPanel.h"), "멈추면 아무것도 바꾸지 않는다")

    def test_shader_code_with_the_same_spelling_stops(self) -> None:
        """1c98cada06: C++ 의 XML 읽기 개명이 GPU 버퍼 원소를 읽는 셰이더 함수까지 바꿨다. 셰이더 코드는 멈추고, 주석 · 공유 선언은 바꾼다."""
        self.write("Source/Engine/Probe.cpp", "void readOldWidget();\n")
        self.write("Content/shaders/probe.hlsli", "// C++ readOldWidget 과 짝\nfloat4 readOldWidget( uint index );\n")
        self.write("Content/shaders/note.hlsl", "// readOldWidget 을 C++ 가 부른다\nfloat4 main() : SV_Target { return 0; }\n")
        self.write("Content/shaders/shared.hlsli", '#include "shader_shared.h"\nSW_SHADER_SHARED_DEFINITION void readOldWidget();\n')
        run_git_or_raise(["add", "-A"], cwd=self.root)
        before = {path: path.read_bytes() for path in self.root.rglob("*") if path.is_file() and path.relative_to(self.root).parts[0] not in (".git", "build")}
        with mock.patch("sys.stdout", new_callable=io.StringIO) as stdout:
            self.assertNotEqual(_run_rename(self.root, ["readOldWidget=readNewWidget"]), 0)
        self.assertIn("Content/shaders/probe.hlsli:2", stdout.getvalue())
        self.assertNotIn("note.hlsl", stdout.getvalue(), "셰이더 주석은 멈추지 않는다")
        self.assertNotIn("shared.hlsli", stdout.getvalue(), "공유 선언은 C++ 와 같은 이름이다")
        after = {path: path.read_bytes() for path in self.root.rglob("*") if path.is_file() and path.relative_to(self.root).parts[0] not in (".git", "build")}
        self.assertEqual(before, after, "멈추면 아무 파일도 바꾸지 않는다")
        # 셰이더 코드를 치우면 주석 · 공유 선언은 C++ 와 함께 바뀐다
        self.write("Content/shaders/probe.hlsli", "// C++ readOldWidget 과 짝\nfloat4 readElement( uint index );\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertEqual(_run_rename(self.root, ["readOldWidget=readNewWidget", "--no-ban"]), 0)
        self.assertEqual(self.read("Content/shaders/probe.hlsli"), "// C++ readNewWidget 과 짝\nfloat4 readElement( uint index );\n")
        self.assertEqual(self.read("Content/shaders/note.hlsl"), "// readNewWidget 을 C++ 가 부른다\nfloat4 main() : SV_Target { return 0; }\n")
        self.assertEqual(self.read("Content/shaders/shared.hlsli"), '#include "shader_shared.h"\nSW_SHADER_SHARED_DEFINITION void readNewWidget();\n')

    def test_shader_code_renames_when_asked(self) -> None:
        self.write("Content/shaders/probe.hlsli", "float4 readOldWidget( uint index );\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertEqual(_run_rename(self.root, ["readOldWidget=readNewWidget", "--include-shader-code"]), 0)
        self.assertEqual(self.read("Content/shaders/probe.hlsli"), "float4 readNewWidget( uint index );\n")
        pairs = self.write_pairs([{"old": "readNewWidget", "new": "readOtherWidget", "why": "t", "shaders": True}])
        self.assertEqual(_run_rename(self.root, ["--pairs", pairs]), 0)
        self.assertEqual(self.read("Content/shaders/probe.hlsli"), "float4 readOtherWidget( uint index );\n")

    def test_banned_new_name_is_refused_except_revert(self) -> None:
        """금지 표의 옛 이름으로 바꾸면 거절하고, 되돌리기(그 줄이 지금 이름을 가리킨다)는 받아 반대 방향 줄을 지운다 — 표에 A → B → A 고리를 남기지 않는다."""
        self.assertEqual(_run_rename(self.root, ["OldWidgetPanel=NewWidgetPanel"]), 0)
        table = json.loads(self.read(BANNED_NAMES_PATH))
        table["_bannedNames"]["GoneWidgetPanel"] = "OtherWidgetPanel — 다른 이름으로 바꿨다"
        self.write(BANNED_NAMES_PATH, dump_naming_table(table))
        run_git_or_raise(["add", "-A"], cwd=self.root)
        with mock.patch("sys.stdout", new_callable=io.StringIO) as stdout:
            self.assertNotEqual(_run_rename(self.root, ["NewWidgetPanel=GoneWidgetPanel"]), 0)
        self.assertIn("금지 이름 표", stdout.getvalue())
        self.assertIn("struct NewWidgetPanel", self.read("Source/Engine/NewWidgetPanel.h"))
        self.assertEqual(_run_rename(self.root, ["NewWidgetPanel=OldWidgetPanel", "--force"]), 0)   # 되돌리기 — 헤더 문자열에 옛 철자가 남아 겹침 검사를 끈다
        self.assertIn("struct OldWidgetPanel", self.read("Source/Engine/OldWidgetPanel.h"))
        banned = json.loads(self.read(BANNED_NAMES_PATH))["_bannedNames"]
        self.assertNotIn("OldWidgetPanel", banned)
        self.assertTrue(banned["NewWidgetPanel"].startswith("OldWidgetPanel — "))
        self.assertEqual(find_banned_names_cycle_problem(banned), [])

    def test_reverse_pair_is_a_table_problem(self) -> None:
        self.assertEqual(len(find_banned_names_cycle_problem({"OldWidgetPanel": "NewWidgetPanel — a", "NewWidgetPanel": "OldWidgetPanel — b"})), 1)
        self.assertEqual(len(find_banned_names_cycle_problem({"OldA": "OldB — a", "OldB": "OldC — b", "OldC": "OldA — c"})), 1)
        self.assertEqual(find_banned_names_cycle_problem({"OldA": "OldB — a", "OldB": "NewC — b"}), [])

    def test_why_in_guide_form_is_not_prefixed_twice(self) -> None:
        """쌍 표의 까닭이 이미 `새 이름 — 까닭` 꼴이면 새 이름을 다시 붙이지 않는다."""
        pairs = self.write_pairs([{"old": "OldWidgetPanel", "new": "NewWidgetPanel", "why": "NewWidgetPanel — 패널 이름"}])
        self.assertEqual(_run_rename(self.root, ["--pairs", pairs]), 0)
        self.assertEqual(json.loads(self.read(BANNED_NAMES_PATH))["_bannedNames"]["OldWidgetPanel"], "NewWidgetPanel — 패널 이름")

    def test_reapply_reads_the_banned_names_table(self) -> None:
        self.assertEqual(_run_rename(self.root, ["--pairs", self.write_pairs([{"old": "OldWidgetPanel", "new": "NewWidgetPanel", "why": "패널 이름"}])]), 0)
        self.write("Source/Engine/Merged.cpp", "OldWidgetPanel b;\n")   # 옛 바탕 갈래가 옛 이름을 다시 들여왔다
        table = json.loads(self.read(BANNED_NAMES_PATH))
        table["_bannedNames"]["OldWidgetThing"] = "NewWidgetThing — 새 끝점이 옛 철자를 다시 쓴다. reapply 하지 않는다(2026-11-28)"
        self.write(BANNED_NAMES_PATH, dump_naming_table(table))
        self.write("Source/Engine/Thing.cpp", "OldWidgetThing c;\n")
        run_git_or_raise(["add", "-A"], cwd=self.root)
        self.assertEqual(_run_rename(self.root, ["--reapply"]), 0)
        self.assertEqual(self.read("Source/Engine/Merged.cpp"), "NewWidgetPanel b;\n")
        self.assertEqual(self.read("Source/Engine/Thing.cpp"), "OldWidgetThing c;\n", "reapply 하지 않는다 줄은 건너뛴다")


# ------------------------------------------------------------------------------
# 데이터 문서(Content · Config)에 적힌 이름이 모두 지금 선언과 맞는지 — 칸 · 열거형 값 · `형식._칸` · 손으로 읽는 원소의 속성.
#
# 씬 · 프리팹 읽기는 모르는 이름을 경고만 하고 넘기므로, 선언을 손으로 바꾸면 그 값을 쓰는 화면이 고장 날 때까지 모른다. 지면 개명을
# `py -3 -m Scripts rename-symbol 형식._옛칸=_새칸` 으로 다시 하거나 데이터를 고친다.
# ------------------------------------------------------------------------------
class RenameTableFixture(unittest.TestCase):
    """임시 저장소에 개명 표 하나를 적용한다."""

    def setUp(self) -> None:
        self._folder = tempfile.TemporaryDirectory()
        self._table_folder = tempfile.TemporaryDirectory()
        self.root = Path(self._folder.name)
        self.write(BANNED_NAMES_PATH, json.dumps({"_comment": "테스트 표", "_bannedNames": {}}, indent=2) + "\n")
        self.write("Source/Engine/OldPool.h", "struct OldPool\n{\n    int oldTake();\n    int _poolSlot{ 0 };\n};\n")
        self.write("Source/Engine/OldPool.cpp", '#include "Engine/OldPool.h"\nint OldPool::oldTake() { return _poolSlot; }\n')
        self.write("Source/Engine/Queue.h", "struct Queue\n{\n    int oldTake();\n};\n")
        self.write("Source/Engine/Light.h", "REFLECT()\nstruct Light\n{\n    PROPERTY()\n    int _gaugeWidth{};\n};\nREFLECT()\nstruct Rig\n{\n    PROPERTY()\n    int _gaugeWidth{};\n};\n")
        self.write("Content/a.xml", '<Root><Light _gaugeWidth="1"/><Rig _gaugeWidth="2"/></Root>\n')
        run_git_or_raise(["init", "-q"], cwd=self.root)
        run_git_or_raise(["add", "-A"], cwd=self.root)

    def tearDown(self) -> None:
        self._folder.cleanup()
        self._table_folder.cleanup()

    def write(self, relative: str, text: str) -> None:
        write_fixture_file(self.root / relative, text)

    def read(self, relative: str) -> str:
        return (self.root / relative).read_text(encoding="utf-8")

    def rename(self, list_row: list[TableRow], *list_argument: str) -> tuple[int, str]:
        """표를 적용한 (종료 코드, 화면 글)."""
        run_git_or_raise(["add", "-A"], cwd=self.root)
        table = Path(self._table_folder.name) / "names.tsv"
        write_rename_table(table, list_row)
        output = io.StringIO()
        with contextlib.redirect_stdout(output), contextlib.redirect_stderr(output):
            code = _run_rename(self.root, ["--pairs", str(table), *list_argument])
        return code, output.getvalue()

    def assert_refused(self, list_row: list[TableRow], expected: str) -> None:
        code, output = self.rename(list_row)
        self.assertNotEqual(code, 0, output)
        self.assertIn(expected, output)
        self.assertEqual(run_git_or_raise(["diff", "--name-only"], cwd=self.root), "", "거절하면 아무 파일도 바꾸지 않는다")


class RenameTableTest(RenameTableFixture):
    """사람이 새 이름을 채운 표 하나를 나눠 돌리지 않고 적용한다."""

    def test_one_table_applies_every_row_type(self) -> None:
        """같은 옛 이름의 `형식.칸` 둘, 옮겨질 파일로 좁힌 줄, 형식 이름이 한 표에 있어도 한 번에 끝난다(예전에는 세 번으로 나눠 돌리고 --reapply 로 메웠다)."""
        code, output = self.rename([TableRow("OldPool", "NewPool"), TableRow("oldTake", "newTake", "Source/Engine/OldPool.h;Source/Engine/OldPool.cpp"),
                                    TableRow("Light._gaugeWidth", "_gaugeLevel"), TableRow("Rig._gaugeWidth", "_gaugeRow"), TableRow("_poolSlot", "_poolIndex"), TableRow("Queue", "=")])
        self.assertEqual(code, 0, output)
        self.assertEqual(self.read("Source/Engine/NewPool.cpp"), '#include "Engine/NewPool.h"\nint NewPool::newTake() { return _poolIndex; }\n')
        self.assertIn("oldTake", self.read("Source/Engine/Queue.h"), "좁힌 줄은 다른 파일의 같은 이름을 두고 바꾼다")
        self.assertEqual(self.read("Content/a.xml"), '<Root><Light _gaugeLevel="1"/><Rig _gaugeRow="2"/></Root>\n')
        self.assertEqual(set(json.loads(self.read(BANNED_NAMES_PATH))["_bannedNames"]) - {"~"}, {"OldPool", "_poolSlot"})

    def test_moved_file_is_found_by_its_name(self) -> None:
        code, output = self.rename([TableRow("oldTake", "newTake", "Source/Old/Folder/Queue.h;Source/Old/Gone.h")])
        self.assertEqual(code, 0, output)
        self.assertIn("    Source/Old/Gone.h: ", output)
        self.assertIn("newTake", self.read("Source/Engine/Queue.h"))

    def test_swapped_names_do_not_chain(self) -> None:
        self.write("Source/Engine/Swap.cpp", "int firstValue = 1; int secondValue = 2;\n")
        code, output = self.rename([TableRow("firstValue", "secondValue", "Source/Engine/Swap.cpp"), TableRow("secondValue", "firstValue", "Source/Engine/Swap.cpp")])
        self.assertEqual(code, 0, output)
        self.assertEqual(self.read("Source/Engine/Swap.cpp"), "int secondValue = 1; int firstValue = 2;\n")

    def test_problems_stop_the_whole_table(self) -> None:
        good = TableRow("_poolSlot", "_poolIndex")
        self.assert_refused([good, TableRow("oldTake")], "names.tsv:3: 'oldTake' 의 새 이름이 비었다")
        self.assert_refused([good, TableRow("oldTake", "newTake", "Source/Engine/Light.h")], "적힌 파일에는 없고")
        self.assert_refused([good, TableRow("oldTake", "newTake", "Source/Engine/Gone.h")], "적힌 파일이 모두 없는데")
        self.assert_refused([good, TableRow("oldTake", "otherTake", "Source/Engine/Queue.h"), TableRow("oldTake", "newTake", "Source/Engine")], "같은 파일의 같은 이름을")
        self.assert_refused([TableRow("oldTake", "_poolSlot", "Source/Engine/Queue.h"), good], "저장소 전체 쌍이 다시 바꾼다")

    def test_clash_is_decided_by_scope(self) -> None:
        """다른 형식이 이미 쓰는 새 이름은 받고, 제 형식 · 기반 형식 · 제 함수가 쓰는 것은 거절한다. 기반의 이름을 파생과 합치면 컴파일되고 자기를 부른다(`Subscription::Target`)."""
        self.write("Source/Engine/Derived.h", "struct DerivedPool : public OldPool\n{\n    int otherTake();\n};\n")
        self.write("Source/Engine/Local.cpp", "void run( int elapsed )\n{\n    int duration = elapsed;\n}\n")
        self.assert_refused([TableRow("oldTake", "otherTake")], "Source/Engine/OldPool.h:3: DerivedPool 에 'otherTake' 이 이미 있다")
        self.assert_refused([TableRow("duration", "elapsed", "Source/Engine/Local.cpp")], "Source/Engine/Local.cpp:3")
        self.write("Source/Engine/Derived.h", "struct OtherPool\n{\n    int otherTake();\n};\n")
        code, output = self.rename([TableRow("oldTake", "otherTake")])
        self.assertEqual(code, 0, output)

    def test_names_for_people_are_reported(self) -> None:
        """문자열로 부르는 이름, 손으로 고칠 파일, 적힌 파일 밖의 사용처, 함께 바뀌는 다른 형식의 같은 이름을 `파일:줄` 로 알린다."""
        self.write("Source/Engine/User.cpp", 'OldPool pool;\nauto a = pool.oldTake();\nauto b = Method{ "oldTake" };\n')
        code, output = self.rename([TableRow("oldTake", "newTake", "Source/Engine/OldPool.h;Source/Engine/OldPool.cpp;Source/Engine/Queue.h", owners="OldPool")], "--dry-run")
        self.assertEqual(code, 0, output)
        self.assertIn("    Source/Engine/User.cpp: ", output)
        self.assertIn("    Source/Engine/Queue.h:3: ", output)
        code, output = self.rename([TableRow("oldTake", "newTake", by_hand="Source/Engine/Queue.h")])
        self.assertEqual(code, 0, output)
        self.assertIn("    Source/Engine/User.cpp:3: ", output)
        self.assertIn("    Source/Engine/Queue.h: ", output)
        self.assertIn("oldTake", self.read("Source/Engine/Queue.h"))

    def test_silently_kept_name_is_a_failure(self) -> None:
        with mock.patch.object(rename_symbol, "rename_words_in_text", side_effect=lambda path, relative, text, *_: (text, [])):
            self.assert_refused([TableRow("_poolSlot", "_poolIndex")], "까닭 없이 남았다")


class PathTableTest(RenameTableFixture):
    """형식 · 파일 · 폴더를 한 표에 섞어 적는다."""

    def setUp(self) -> None:
        super().setUp()
        self.write("Scripts/common/layer_rules.py", "MODULE_ROOT_FOLDER = {}\n")
        self.write("Scripts/lint/rules/layers.py", "NAME_GUARDS = {}\n")
        self.write(".clang-format", "")
        for path in (*(get_layer_table_path(module, self.root) for module in MODULE_ROOT_FOLDER), self.root / TARGET_LAYERS_FILE, self.root / GRID_FILE):
            write_fixture_file(path, "")
        write_fixture_file(get_layer_table_path("Engine", self.root), '[layer]\n"Pool" = 1\n')
        self.write("Source/Engine/Pool/OldWidget.h", "/** @file OldWidget.h */\nstruct OldWidget\n{\n};\n")
        self.write("Source/Engine/Pool/OldWidget.cpp", '#include "OldWidget.h"\n#include "Engine/Pool/Helper.h"\n#include "OldWidget.cpp.gen.inl"\n')
        self.write("Source/Engine/Pool/Helper.h", "struct Helper\n{\n};\n")
        self.write("Test/Unit/Engine/Pool/TestOldWidget.cpp", '#include "Engine/Pool/OldWidget.h"\nOldWidget widget;\n')
        self.write("docs/guide.md", "`Source/Engine/Pool/OldWidget.h` 와 `Engine/Pool` 폴더, `Pool/OldWidget.h`.\n")

    def list_files(self) -> set[str]:
        return {path.relative_to(self.root).as_posix() for path in self.root.rglob("*") if path.is_file() and path.suffix in (".h", ".cpp")}

    def test_type_row_renames_its_files(self) -> None:
        code, output = self.rename([TableRow("OldWidget", "NewWidget")])
        self.assertEqual(code, 0, output)
        self.assertLessEqual({"Source/Engine/Pool/NewWidget.h", "Source/Engine/Pool/NewWidget.cpp", "Test/Unit/Engine/Pool/TestNewWidget.cpp"}, self.list_files())
        self.assertIn('#include "NewWidget.cpp.gen.inl"', self.read("Source/Engine/Pool/NewWidget.cpp"))

    def test_file_row_renames_one_file(self) -> None:
        """파일 이름만 바꾸면 include · @file · 생성 본문 include 가 따라가고, 파일 이름과 어긋난 형식 이름을 알린다."""
        code, output = self.rename([TableRow("Source/Engine/Pool/OldWidget.h", "Gadget.h"), TableRow("Source/Engine/Pool/OldWidget.cpp", "Gadget.cpp")])
        self.assertEqual(code, 0, output)
        self.assertEqual(self.read("Source/Engine/Pool/Gadget.cpp").splitlines()[1:], ['#include "Engine/Pool/Helper.h"', '#include "Gadget.cpp.gen.inl"'])
        self.assertIn('#include "Engine/Pool/Gadget.h"\nOldWidget widget;', self.read("Test/Unit/Engine/Pool/TestOldWidget.cpp"))
        self.assertIn("@file Gadget.h", self.read("Source/Engine/Pool/Gadget.h"))
        self.assertIn("파일은 Gadget, 형식은 OldWidget", output)

    def test_folder_row_moves_every_file(self) -> None:
        code, output = self.rename([TableRow("Source/Engine/Pool", "Cache")])
        self.assertEqual(code, 0, output)
        self.assertFalse((self.root / "Source/Engine/Pool").exists(), "빈 옛 폴더를 남기지 않는다")
        self.assertIn('#include "Engine/Cache/Helper.h"', self.read("Source/Engine/Cache/OldWidget.cpp"))
        self.assertIn('"Cache" = 1', get_layer_table_path("Engine", self.root).read_text(encoding="utf-8"))
        self.assertEqual(self.read("docs/guide.md"), "`Source/Engine/Cache/OldWidget.h` 와 `Engine/Cache` 폴더, `Pool/OldWidget.h`.\n")
        self.assertIn("docs/guide.md:1: Pool/OldWidget.h → Source/Engine/Cache/OldWidget.h", output)

    def test_mixed_rows_reach_one_final_place(self) -> None:
        """형식 · 파일 · 폴더 줄이 같은 파일에 겹쳐도 차례대로 옮긴 결과와 같다. 줄의 차례는 상관없다."""
        list_row = [TableRow("Source/Engine/Pool", "Source/Engine/Store/Cache"), TableRow("Source/Engine/Pool/Helper.h", "Source/Engine/Base/Helper.h"), TableRow("OldWidget", "NewWidget"),
                    TableRow("Test/Unit/Engine/Pool/TestOldWidget.cpp", "TestGadget.cpp"), TableRow("Test/Unit/Engine/Pool", "Test/Unit/Engine/Store/Cache")]
        for rows in (list_row, list_row[::-1]):
            code, output = self.rename(rows, "--dry-run")
            self.assertEqual(code, 0, output)
            self.assertEqual(run_git_or_raise(["diff", "--name-only"], cwd=self.root), "")
        code, output = self.rename(list_row)
        self.assertEqual(code, 0, output)
        self.assertLessEqual({"Source/Engine/Store/Cache/NewWidget.h", "Source/Engine/Store/Cache/NewWidget.cpp", "Source/Engine/Base/Helper.h", "Test/Unit/Engine/Store/Cache/TestGadget.cpp"}, self.list_files())
        self.assertEqual(self.read("Test/Unit/Engine/Store/Cache/TestGadget.cpp"), '#include "Engine/Store/Cache/NewWidget.h"\nNewWidget widget;\n')
        self.assertIn('#include "Engine/Base/Helper.h"', self.read("Source/Engine/Store/Cache/NewWidget.cpp"))
        self.assertIn("파일 줄은 TestGadget.cpp, 형식 쌍은 TestNewWidget.cpp", output)

    def test_new_name_written_by_a_path_row_is_not_a_clash(self) -> None:
        """JSON 쌍은 새 이름의 철자가 이미 있으면 거절한다. 이동 표가 적은 새 파일 이름은 그 이름이 쓰이는 것이 아니다."""
        run_git_or_raise(["add", "-A"], cwd=self.root)
        names, moves = (Path(self._table_folder.name) / name for name in ("names.json", "moves.txt"))
        names.write_text(json.dumps([{"old": "OldWidget", "new": "NewWidget", "ban": False}]), encoding="utf-8")
        moves.write_text("".join(f"Source/Engine/Pool/OldWidget.{suffix}=Source/Engine/View/NewWidget.{suffix}\n" for suffix in ("h", "cpp")), encoding="utf-8")
        with contextlib.redirect_stdout(io.StringIO()) as output, contextlib.redirect_stderr(output):
            code = _run_rename(self.root, ["--pairs", str(names), "--pairs", str(moves)])
        self.assertEqual(code, 0, output.getvalue())
        self.assertIn('#include "Engine/View/NewWidget.h"', self.read("Test/Unit/Engine/Pool/TestNewWidget.cpp"))

    def test_path_problems_stop_the_whole_table(self) -> None:
        good = TableRow("OldWidget", "NewWidget")
        self.write("Source/Engine/Pool/NewWidget.h", "")
        self.assert_refused([good], "옮길 자리 Source/Engine/Pool/NewWidget.h 에 파일이 이미 있다")
        (self.root / "Source/Engine/Pool/NewWidget.h").unlink()
        self.assert_refused([good, TableRow("Source/Engine/Gone.h", "There.h")], "names.tsv:3: Source/Engine/Gone.h → Source/Engine/There.h: 옮길 Source/Engine/Gone.h 이 추적 파일 · 폴더에 없다")
        self.assert_refused([TableRow("Source/Engine/Pool/Helper.h", "Same.h"), TableRow("Source/Engine/Pool/OldWidget.h", "Same.h")], "가 같은 Source/Engine/Pool/Same.h 로 간다")
        self.assert_refused([TableRow("Source/Engine/Pool", "One"), TableRow("Source/Engine/Pool/", "Two")], "같은 경로를 다른 줄이 다른 자리로")
        self.assert_refused([good, TableRow("Source/Engine/Pool/Helper.h", "OldWidget.hpp")], "다른 쌍의 옛 이름 OldWidget")
        self.assert_refused([good, TableRow("Source/Engine/Pool", "../Outside/")], "저장소 기준의 서로 다른 두 경로가 아니다")
        self.assert_refused([good, TableRow("Source/Engine/Pool/Helper.h", "Content/Helper.h")], "서로의 자리로 옮기지 않는다")
        code, output = self.rename([TableRow("Source/Engine/Moved.h", "Source/Engine/Pool/Helper.h")], "--dry-run")
        self.assertEqual(code, 0, output)   # 한 번 적용한 표를 다시 주면 알리고 지나간다

    def test_text_with_old_names_is_reported(self) -> None:
        """파일 · 폴더 이름을 적은 문자열과, 데이터의 같은 글만 바뀌는 문자열은 컴파일이 잡지 못한다."""
        self.write("Scripts/tool.py", 'FOLDER = ROOT / "Engine" / "Pool"\n')
        self.write("Source/Engine/Log.cpp", 'void log()\n{\n    write( "Editor.OldWidget", "OldWidget is open" );\n    add( "State: Old OldWidget\\n" );\n}\n')
        self.write("Content/b.po", "State: Old OldWidget\n")
        self.write("Content/b.xml", '<Root key="Editor.OldWidget"/>\n')
        self.write("Config/OldWidget.json", "{}\n")
        rows = [TableRow("OldWidget", "NewWidget"), TableRow("Source/Engine/Pool", "Cache")]
        code, output = self.rename(rows, "--dry-run")
        self.assertEqual(code, 0, output)
        self.assertIn(f"{rename_symbol.DATA_STRING}: 2\n    Source/Engine/Log.cpp:3: ", output)
        self.assertIn(f"{rename_symbol.PATH_NAME_LEFT}: 1\n    Scripts/tool.py:1: Engine/Pool → Source/Engine/Cache\n", output)
        self.assertIn(f"{rename_symbol.STALE_PATH_NAME}: 1\n    Config/OldWidget.json: OldWidget", output)
        code, output = self.rename(rows, "--include-strings")
        self.assertEqual(code, 0, output)
        self.assertIn('"Editor.NewWidget"', self.read("Source/Engine/Log.cpp"))
        self.assertNotIn(rename_symbol.DATA_STRING, output)

    def test_content_rows_use_the_asset_plan(self) -> None:
        row = TableRow("Content/game/hub/resource/maps/old.scene.xml", "new.scene.xml")
        with mock.patch.object(rename_symbol, "plan_asset_moves", side_effect=ValueError("옮길 수 없다")):
            self.assert_refused([TableRow("OldWidget", "NewWidget"), row], "에셋 줄: 옮길 수 없다")
        with mock.patch.object(rename_symbol, "plan_asset_moves", return_value=("config", "plan")) as plan, mock.patch.object(rename_symbol, "apply_asset_moves", return_value=[]) as apply:
            code, output = self.rename([TableRow("OldWidget", "NewWidget"), row])
        self.assertEqual(code, 0, output)
        plan.assert_called_once_with(self.root, [("game/maps/old.scene.xml", "game/maps/new.scene.xml")])
        apply.assert_called_once_with(self.root, "config", "plan", False)


class TextReaderTest(unittest.TestCase):
    """이름을 글로 읽는 자리(`text_readers.py`). 사례마다 개명 뒤 빌드 · 테스트에서야 드러난 것이다."""

    def _find(self, map_text: dict[str, str]) -> list[str]:
        schema = read_schema({"Source/Entry.h": "#define PROPERTY( ... )\nREFLECT()\nstruct Entry\n{\n    PROPERTY()\n    string _type;\n    PROPERTY()\n    vector<Entry> _listProvider;\n};\n"})
        return find_text_reader_problems(schema, map_text)

    def test_localization_rule_must_hit_data(self) -> None:
        """34228342b47: 데이터의 속성은 `choiceList` 인데 현지화 규칙은 `choices` 를 가리켰다."""
        project = '<LocalizationProject>\n<assetRules><rule files=".rules.xml" attribute="{}"><elements><item>Rule</item></elements></rule></assetRules>\n</LocalizationProject>'
        data = {"Content/hub.rules.xml": '<Rules><Rule choices="a, b"/></Rules>'}   # keep-old-name
        assert self._find({"Content/hub.locproject.xml": project.format("choices"), **data}) == []   # keep-old-name
        problem, = self._find({"Content/hub.locproject.xml": project.format("choiceList"), **data})
        assert problem.startswith("Content/hub.locproject.xml:2: ") and "<Rule> choiceList" in problem, problem

    def test_localization_argument_must_be_a_placeholder(self) -> None:
        """ad69057795f: 원문은 `{kind}` 인데 코드의 인자 이름만 `"type"` 이 됐다. 인라인 원문 · 키로 찾는 원문 · 앞 문장의 메시지."""
        table = {"Content/localization/a.strings.xml": '<StringTable><entries><entry key="Case.Cell" source="{kind} {x}"/></entries></StringTable>'}
        inline = 'f( SW_LOCFORMAT( "Ed", "Add", "Add a {kind} track; {count, plural, one {#} other {#}}", TextArgumentList().addText( "%s", name ).addInteger( "count", 1 ) ) );\n'
        chained = 'LocalizedMessage label = SW_LOCALIZED_MESSAGE( "Case", "Cell" );\nlabel.addKey( "%s", key ).addInteger( "x", 1 );\n'
        for code in (inline, chained):
            assert self._find({"Source/A.cpp": code % "kind", **table}) == [], code
            problem, = self._find({"Source/A.cpp": code % "type", **table})
            assert "'type'" in problem, problem
        assert self._find({"Source/A.cpp": 'arguments.addText( "type", name );\n', **table}) == []   # 메시지를 모르면 보지 않는다

    def test_tool_scripts_read_existing_names(self) -> None:
        """1bdb1e1da17: `Tools` 의 확장이 정규식 · 원소 이름으로 읽던 C++ 상수와 파이프라인 원소가 옛 글로 남았다."""
        data = {"Source/Packs.h": "constexpr const utf8* kArrSharedPack[] = {};\n", "Content/a.xml": "<a><_listPermutation/></a>"}
        script = "import { kShared } from './B';\nconst kOwn = 1;\nconst match = /\\b%s\\[\\]/.exec(text);\nif (element.name === '%s') use(kOwn, kShared, this._timer, '_timer');\n"
        assert self._find({"Tools/a/Source/A.ts": script % ("kArrSharedPack", "_listPermutation"), **data}) == []
        list_problem = self._find({"Tools/a/Source/A.ts": script % ("kSharedPacks", "_permutations"), **data})
        assert len(list_problem) == 2 and "kSharedPacks" in list_problem[0] and "_permutations" in list_problem[1], list_problem

    def test_source_settings_keys_have_a_field(self) -> None:
        """01b6575f1a6: 칸은 `_type` 이 됐는데 `Source/` 의 영수증 제공자 파일 키는 `"kind"` 로 남았다. 객체 값의 키는 맵 열쇠다."""
        path = "Source/Programs/Bot/Bot.receipts.json"
        assert self._find({path: '{ "providers": [ { "type": "fake" } ], "kits": { "chat": {} } }'}) == []
        problem, = self._find({path: '{ "providers": [ { "kind": "fake" } ] }'})
        assert "'kind'" in problem, problem

    def test_parser_fixture_text_is_written_by_the_parser(self) -> None:
        """01b6575f1a6: 사례의 기대 글은 `container type` 이 됐는데 파서의 글자열은 `container kind` 로 남았다."""
        parser = {"Source/Programs/ReflectionParser/Parse/A.cpp": 'reason.appendFormat( "on \'%#\' needs a container "\n    "kind (Sequence or Map)", name );\n'}
        fixture = "Test/Integration/ReflectionParser/Fixtures/Bad.h"
        assert self._find({fixture: "// EXPECT-ERROR: needs a container kind (Sequence or Map)\n", **parser}) == []
        problem, = self._find({fixture: "// EXPECT-ERROR: needs a container type (Sequence or Map)\n", **parser})
        assert "a container type" in problem, problem


class DataNamesTest(unittest.TestCase):
    def test_every_data_name_matches_its_declaration(self) -> None:
        self.assertEqual(int(RenameSymbolCommand.main(["--verify"])), 0, "위 자리의 이름을 읽는 칸 · 코드가 없다")


if __name__ == "__main__":
    unittest.main()
