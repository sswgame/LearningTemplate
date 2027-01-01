"""
Scripts/lint/rules/code_patterns.py

code-patterns 규칙과 그 갈래 — 손으로 적은 모양, ImGui 호출, 결과 형식, 가변 정적, 스레드 주인, 플랫폼 사슬, 도메인 이름, 로더의 손 읽기.
"""

from __future__ import annotations

import functools
import io
import re
import tokenize
from typing import Mapping, Sequence

from common.command_output import Problem
from common.content_layout import AUTOMATION, AUTOSAVE, load_domain_roles
from common.cpp_text import CPP_COMMENT, CPP_TOKEN, find_function_spans, get_line_of, is_our_cpp, match_body_open, match_brace, strip_code
from common.host_platform import PLATFORM_FOLDER_RULE, list_platform_folders
from common.project_constants import CONTENT_FOLDERS_FILE, CPP_PAIR_SUFFIXES, ENGINE_CPP_SUFFIXES
from common.project_paths import CODE_ROOTS, EDITOR_FOLDER, SKIP_THIRD_PARTY, SOURCE_ROOT, get_project_root, is_test_path
from common.repo_index import LintScope
from lint.lint_rule import ExceptionTable, LintRule, RulePart, SourceFile


# ------------------------------------------------------------------------------
# 공통 기반이 있는데 손으로 다시 적은 모양을 막는다. 기반을 만들어 일부만 옮겨 태우면 옛 모양이 남아 복사되는 것이 근본 원인이었다(2026-11-07 조사 `refactor_common.md`).
# 린트는 최후의 수단이다. 접근 제어 · 선언 막기로 막을 수 있는 모양은 코드로 옮겼다(2026-11-12): 다시 읽기 횟수 손 대조(`SharedAssetCache::getReloadCount` 비공개,
# `AssetReloadWatch` 만 friend), 타입 부모 사슬 손 걷기(`TypeInfo::DerivedCache::ParentLink::resolve` 비공개), 에디터 자동화 포인터 손 옮기기(`EditorAutomationInput::moveMouse` 비공개, 끌기는 `moveByOffset`).
# 남은 열은 항목마다 적은 까닭으로 형식이 말하지 못한다 — 합법인 C++ 의 글자 · 칸 이름 · 인자의 뜻이거나, 정당한 사용처가 여러 층에 걸쳐 friend 로 묶을 수 없다.
#
# 1. 철자 같은 열거 이름 표: 모든 case 가 열거자 철자 글을 돌려주는 switch. `ENUM()` + `EnumNameCache::getEnumName` 이 맡는다(`Core` 는 리플렉션 아래 층이라 보지 않는다).
#    형식으로 못 막는 까닭: switch 의 case 가 돌려주는 글의 내용이다.
# 2. 첫 컴포넌트 손 찾기: `if ( pFound == nullptr ) pFound = …` 람다. `AutomationComponentWatch::findFirst` 가 맡는다.
#    형식으로 못 막는 까닭: `forEachComponentOfType` 은 모든 순회가 쓰는 공개 함수이고, 걸리는 것은 람다 본문의 모양이다.
# 3. 스키마만 읽는 한 줄 검사 함수: `AutomationStepSchema::of<TParams>()` 가 맡는다.
#    형식으로 못 막는 까닭: `readProperties` 는 실행 함수도 쓰는 공개 함수이고, 걸리는 것은 "그것만 하는 함수" 라는 본문 모양이다.
# 4. 저장 글 칸 · 부모 차이 손 저장: `string _savedText` 는 `EditSnapshotHistory`, `DataInheritance::tryMakeDelta` 는 `AssetSaveUtil::saveDelta` 가 맡는다.
#    형식으로 못 막는 까닭: 칸 이름이고, `tryMakeDelta` 의 정당한 사용처(카탈로그 · 머티리얼 · 오디오 · 에디터 임포트)가 엔진과 에디터 층에 걸쳐 friend 로 묶으면 엔진이 에디터를 안다.
# 5. id 를 버리는 에셋 입구: 이름이 `load…` 인 입구(`loadFromAsset` · `loadFromFile` · `loadFromPack` · `load` …)가 에셋 글(`AssetIO::readTextAsset` · `readTextAssetOrLog`)을 읽은 뒤
#    id 없이 글 입구로 넘기면 덮어쓰기 층 · 다시 읽기 기록 · 접속 대조를 받지 못한다(조용히 빠진다). id 를 싣는 길(`AssetComposer::withAsset` ·
#    `DataDocumentUtil::parseAssetText` · `parseAssetRoot` · `loadAsset…`)을 지나거나, 읽은 id 변수를 그대로 다음 함수에 넘겨야 한다.
#    예전에는 이름 둘(`loadFromAsset` · `loadFromFile( const AssetID& )`)만 보아 다른 이름의 입구(타일맵 `load`)가 빠졌다. 입구는 이름이 아니라 "load 로 시작하고 에셋 글을 읽는다" 로 고른다.
#    형식으로 못 막는 까닭: 읽은 글과 id 가 같은 함수 안에서 이어지는지(자료 흐름)다.
# 6. 엔진 자식 손 명령: `Process::Command::at(` 은 `Process::Command::forEngineChild` 가 맡는다 — 자동화 실행의 자식에 `-unattended` 를 넘긴다.
#    빠지면 넷 플레이 클라이언트가 사람의 실행으로 떠 사양으로 품질을 골라 서버와 합성이 갈렸다. 엔진이 아닌 도구(Tracy · tint · 편집기)는 예외 표에 까닭과 함께.
#    형식으로 못 막는 까닭: 띄우는 실행 파일이 엔진인지는 실행 때의 값이고, 정당한 사용처(Core 테스트 실행기 · 엔진 · 에디터 도구)가 층에 걸쳐 Core 가 friend 로 알 수 없다.
# 7. 에디터의 콘텐츠 트리 손 훑기: 에디터 코드(`/Editor/` 아래)의 `FileUtil::collectFiles(` · `collectFolders(` 는 `EditorContentScan` 이 맡는다 —
#    원본 곁 서술(`.meta`)을 뺀다. 빠지면 서술 파일이 에셋 목록에 섞인다. 콘텐츠 트리 밖(산출물 · Config · 소스) 폴더는
#    예외 표에 `경로|첫 인자` 와 까닭으로 둔다. 쿠커 · 팩(`AssetPaths::collectContentFiles`)은 에디터 밖이라 보지 않는다(scratch 전체를 뺀다).
#    형식으로 못 막는 까닭: 걸리는 것은 훑는 폴더(첫 인자)가 콘텐츠 트리인지이고, 같은 함수로 트리 밖 폴더를 훑는 정당한 자리가 많다.
# 8. 이름 해시를 손으로 키로 쓰는 표: `hashed_string::getHash()`(32 비트) 결과를 맵 첨자 · `emplace` · `insert…` · `find` · `count` · `contains` · `tryClaim` 의
#    키로 넘기거나 `…key` · `…Key` · `…_id` 변수에 넣는 모양. 같은 해시의 두 이름을 가리지 못해 나중 것이 조용히 이긴다(감사 C-8) — 저장 · 조회 키는
#    `NameHashCollisionMap`(공용 충돌 검사 map)으로 넣는다. 섞기 · 씨앗 · `LogOnce` 처럼 겹쳐도 데이터가 바뀌지 않는 자리는 예외 표에 까닭과 함께 둔다.
#    형식으로 못 막는 까닭: `getHash()` 는 섞기 · 씨앗 · 직렬화가 쓰는 공개 함수이고, 걸리는 것은 그 값을 키로 쓰는지다.
#
# 9. 손으로 짝지은 상태 읽기 · 쓰기(옛 `state-shape`): 상태 바이트의 칸 차례는 `SW_DECLARE_STATE_IO()` 형식의 `serializeState( StateIO& io )` 한 곳에만 둔다
#    (2026-11-07 — 125 형식이 두 함수의 칸 순서를 사람이 맞췄다). 판정 둘:
#    (a) `writeState( Archive& …` · `readState( Archive& …` 의 선언과 .cpp 정의는 그 매크로만 낸다. 머리의 인라인 정의는 `StateIO` 입구로 넘길 때만 된다.
#    (b) 이름과 상관없이 상태 바이트를 다루는 함수(동사 `write` · `read` · `save` · `restore` · `load` · `capture` · `apply` · `append` 로 시작하고 `State` · `Key` 가 든 이름,
#        인자에 `Archive&` · `ByteReader&` · `ByteWriter&` · `vector<uint8>&` · `span<const uint8>` · `const uint8*`)의 본문이 칸을 손으로 쓰거나 읽으면
#        (`ByteOrderCodec::` · `.readUint32(` · `.writeFloat32(` · `<<` · `>>` 꼴) `StateIO` 선언(입구 · 선언 형식의 `writeState` · `readState` · `serializeState`)을 지나야 한다.
#        (a) 만 있을 때는 `writeSaveState` · `writeSimulationState` · 되감기 키(`captureKey`)의 손 짝이 이름이 달라 빠졌다. 예외 열쇠는 `경로|형식::함수`.
#    형식으로 못 막는 까닭: 상태 코덱(`ComponentStateCodec`)은 `serializeState` 만 받지만, `Archive` · `ByteReader` 는 엔진 곳곳(에셋 · 넷 패킷 · 캐시)의 바이트 그릇이라
#    그것으로 상태 칸을 손으로 맞추는 함수를 새로 짓는 것은 막지 못한다. 이름 거르기(`State` · `Key`) 없이 보면 에셋 · 넷 코덱 167 함수(52 파일)가 걸려 예외 표가 판정을 덮는다(2026-12-13 에 잰 수).
# 10. 프레임 함수 안의 리터럴 이름(옛 `frame-intern`): 틱 · 갱신 · 칠하기 함수(`onTick` · `tick…` · `update…` · `paint…`) 안의 `hashed_string( "글자" )` 는 프레임마다
#    글자 → FNV → 샤드 뮤텍스를 지난다 — 함수 안 `static const hashed_string` 이나 데이터 칸으로 옮긴다(`.cpp` 만 본다). 예외 열쇠는 `경로|함수`.
#    형식으로 못 막는 까닭: 리터럴 암시적 생성은 정상 코드이고, 자리마다 한 번 만드는 형식(C++20 고정 문자열 템플릿 인자)은 표준이 C++17 이라 미뤘다(2026-11-12).
# 11. 비우고 읽기: 읽기 함수(`load…` · `read…` · `parse…`) 안의 `*this = T{}` · `*this = {}`, 자기 `clear()` · `reset()` 부르기, 서로 다른 멤버 칸 둘 이상의
#    `_x.clear()`(칸을 하나씩 비우는 꼴. 하나뿐이면 흐름 읽기의 버퍼 비우기와 가리지 못해 보지 않는다). 앞에서 비우면 진 다시 읽기가 쓰던 값을 지우고, 실패 자리에서 비우면
#    대상이 부르기 전 값이 아니다. 새 값에 읽고 통과할 때만 옮기는 `StagedRead::into`(Core/Base/ReadResult.h)나 지역 값에 읽고 끝에서 옮기는 꼴로 쓴다
#    (언리얼 재가져오기가 실패하면 옛 에셋을 두는 것과 같다). 예외 열쇠는 `경로|형식::함수`, 대상이 부르기 전 값을 지킬 수 없는 자리(바이트 보관 버퍼 · 정점 짓기)만 까닭과 함께.
#    형식으로 못 막는 까닭: 기본값 대입은 리셋 함수(`reset` · `clear`)의 정상 코드이고, 걸리는 것은 그 대입이 읽기 함수 안에 있는지다.
# 12. 위젯 밖 DPI 배율 곱: `EditorThemeUtil::getDPIScale(` 을 테마 · 위젯 안(예외 표) 밖에서 부르는 꼴. 크기는 `EditorPx` · `EditorWidth` · `EditorHeight` · `EditorSize` 가
#    배율을 곱한다. 손으로 곱하면 빠뜨리거나 두 번 곱한다(InputMap 260 px · 목록 폭 200 px 가 배율 없이 남았다).
#    형식으로 못 막는 까닭: 배율을 정하는 쪽(ImGuiEditor)과 재는 테스트도 같은 공개 함수를 읽어야 하고, 층이 갈려 friend 로 묶을 수 없다.
# 13. 위젯 밖 크기 인자 ImGui 부르기: 에디터 코드(`/Editor/` 아래)가 `Shell/Widget` · `Shell/GUI` 밖에서 크기를 맨 float · `ImVec2` 로 받는 ImGui 함수
#    (`SetNextItemWidth` · `PushItemWidth` · `ProgressBar` · `PlotLines` · `PlotHistogram` · `Dummy` · `InvisibleButton` · `Image`)를 직접 부르는 꼴.
#    `EditorWidth::applyToNextItem` 과 `EditorWidgets::progressBar` · `plotLines` · `plotHistogram` · `dummy` · `invisibleButton` · `image` 가 `EditorWidth` · `EditorSize` 로 받는다.
#    형식으로 못 막는 까닭: 같은 함수를 `Shell/Widget` · `Shell/GUI` 의 위젯 파일 여럿(타임라인 · 곡선 · 노드 그래프 · 속성 그리드 · 크롬)이 불러, 파일 하나를 예외로 두는
#    `imgui_calls` 묶음이 아니라 폴더로 가른다.
# 14. 위젯 공개 헤더의 맨 float 크기: `Shell/Widget` · `Shell/GUI` 의 헤더(.h)에서 이름이 width · height · size · padding · rounding 으로 끝나는 `float32` 칸 · 인자.
#    크기를 받는 설명 구조체 칸과 함수 인자는 `EditorPx` · `EditorWidth` · `EditorHeight` · `EditorSize` 로 받는다. 맨 float 하나는 논리 px · 화면 px · 가중치를 가리지 못해
#    부르는 곳이 배율을 빠뜨렸다(토스트 둥글기 6 · 검색 오버레이 둥글기 8 · 들여쓰기 12 가 배율 없이 ImGui 로 갔다). 지난 프레임에 잰 값을 든 상태 · 바깥으로 내주는 콜백 인자 ·
#    글꼴 크기 · 월드 단위처럼 크기 요청이 아닌 칸은 예외 표에 `경로|이름` 과 까닭으로 둔다.
#    형식으로 못 막는 까닭: `float32` 는 칸 · 인자에 쓸 수 있는 형식이고, 걸리는 것은 그 이름이 화면 크기를 뜻하는지다.
# 15. 손으로 펼친 오류 글: 같은 부르기의 이웃 인자로 `message()`(· `messageText()`) 와 `detail()` 을 넘기는 꼴. 서식 글은 `%#` 에 `Error` 를 그대로 넘기고
#    (`formatString` 이 `문장: 대상` 으로 쓴다), 글로 들고 가면 `StringUtil::toString( const Error& )`, 감싸기는 `Error( type, "문장", 안쪽 )`, 맥락은 `prependDetail` 이다.
#    손으로 펼치면 자리마다 사이 글(` (…)` · ` - ` · `: `)과 순서가 갈렸다(2026-12 `error-text` 가 338 곳을 모았다). `Error` 생성자 · `toString` 정본만 두 칸을 따로 읽는다.
#    형식으로 못 막는 까닭: `message()` · `detail()` 은 분기 · 테스트가 쓰는 공개 함수이고, 걸리는 것은 두 값을 이웃 인자로 함께 넘기는지다.
# 16. 상태를 선언하고 코덱에 올리지 않은 컴포넌트: `SW_DECLARE_STATE_IO` 를 둔 컴포넌트는 `SW_COMPONENT_STATE_CODEC` 으로 올라야 세이브 · 핫 리로드 · 스트리밍에 실린다.
#    빠지면 컴파일 · 로그 없이 상태만 사라진다. 저장소 전체 검사(`lint --all`)에서만 본다.
#    형식으로 못 막는 까닭: 등록은 선언과 다른 번역 단위의 정적 객체라 컴파일러가 빠진 것을 모른다.
# 17. 기계의 경로 글: 드라이브 문자 · `/home/` · `/Users/` 로 시작하는 문자열 리터럴. 그 기계에만 있는 경로이고 배포 바이너리에 남는다.
#    경로는 `ProcessRoots` · `UserDataPath` · 설정에서 얻는다.
#    형식으로 못 막는 까닭: 걸리는 것은 문자열의 내용이다.
#
# 예외는 `Scripts/lint/tables/CodePatterns.json` 의 판정 칸(`_<판정>`)에 까닭과 함께 적는다. 까닭 빈 줄 · 낡은 예외(더는 없는 자리)는 표 형식(`lint_rule.ExceptionTable`)이 낸다.
# `py -3 -m Scripts lint code-patterns [--self-check]` 로 돌리고, 커밋 훅이 돌린다.
# ------------------------------------------------------------------------------
SECTIONS = ("_enumNameSwitch", "_firstComponent", "_oneLineValidator", "_savedText", "_makeDelta", "_assetEntrance", "_engineChildCommand", "_nameHashKey",
            "_editorContentScan", "_statePair", "_frameIntern", "_clearBeforeRead", "_dpiScale", "_imguiSize", "_widgetFloatSize", "_errorText", "_localPathLiteral")   # 판정(`_collect_violations` 의 규칙)마다 예외 칸 하나

SWITCH_PATTERN = re.compile(r"\bswitch\s*\([^\n]*\)\s*\{")
CASE_PATTERN = re.compile(r"\bcase\s+([\w:]+)\s*:\s*(?:\{\s*)?return\s+\"([^\"]*)\"")
ANY_CASE_PATTERN = re.compile(r"\bcase\s+[\w:]+\s*:")
DEFAULT_NULL_PATTERN = re.compile(r"\bdefault\s*:\s*return\s+nullptr")
FIRST_COMPONENT_PATTERN = re.compile(r"forEachComponentOfType<[^>]*>\([^\n]*\n\s*\{\s*\n\s*if \( pFound == nullptr \)\s*\n\s*pFound = ")
ONE_LINE_VALIDATOR_PATTERN = re.compile(
    r"expected<void>\s+(?:\w+::)?\w+\(\s*const AutomationStep& step\s*\)\s*\{\s*"
    r"const expected<\w+>\s+(\w+)\s*=\s*step\.readProperties<\w+>\(\s*\);\s*if \( \1\.has_value\(\) == false \)\s*return unexpected\( \1\.error\(\) \);\s*return \{\};\s*\}")
SAVED_TEXT_PATTERN = re.compile(r"^\s*string\s+_savedText\s*;", re.M)
MAKE_DELTA_PATTERN = re.compile(r"\bDataInheritance::tryMakeDelta\(")
READ_TEXT_ASSET_PATTERN = re.compile(r"\bAssetIO::readTextAsset(?:OrLog)?\(\s*(\w+)?")
ENGINE_CHILD_PATTERN = re.compile(r"\bProcess::Command::at\(")
DPI_SCALE_PATTERN = re.compile(r"\bEditorThemeUtil::getDPIScale\(")
IMGUI_SIZE_PATTERN = re.compile(r"\bImGui::(SetNextItemWidth|PushItemWidth|ProgressBar|PlotLines|PlotHistogram|Dummy|InvisibleButton|Image|ImageWithBg)\(")
IMGUI_SIZE_OWNERS = ("Source/Editor/Shell/Widget/", "Source/Editor/Shell/GUI/")   # 크기 형식을 ImGui 인자로 바꾸는 위젯 · 크롬
# 함수 이름(뒤에 `(`)은 아니다 — 잰 값을 돌려주는 `measure…` · `get…Width()` 는 화면 px 를 내준다.
WIDGET_FLOAT_SIZE_PATTERN = re.compile(r"\bfloat32\s+(_?\w*(?:[Ww]idth|[Hh]eight|[Ss]ize|[Pp]adding|[Rr]ounding))\b(?!\s*\()")
EDITOR_SCAN_PATTERN = re.compile(r"\bFileUtil::collect(?:Files|Folders)\(\s*((?:sw::)?FileUtil::toDiskPath\(\s*)?([^,]+?)\s*,")
# 첨자는 getHash() 로 끝나는 안쪽만(`list[ i ]._id.getHash()` 의 앞 첨자는 아니다), 호출은 첫 인자 안의 getHash() 만 본다.
NAME_HASH_KEY_PATTERN = re.compile(r"\[\s*[^\[\]\n]*\bgetHash\(\s*\)\s*\]|\b(?:emplace|try_emplace|insert|insert_or_assign|find|count|contains|tryClaim)\(\s*[^;\n]*?\bgetHash\(\s*\)|\b\w*(?:[Kk]ey|_id)\s*=\s*[^;=\n]*\bgetHash\(\s*\)")
ASSET_ENTRANCE_NAME = re.compile(r"\w+::load\w*")   # 에셋 입구 이름(정의는 FunctionSpans 가 찾는다)
ASSET_CARRIER_PATTERN = re.compile(r"withAsset\(|parseAssetText\(|parseAssetRoot\(|loadAsset(?:As)?\(|loadFromAsset\(")
STATE_ENTRY_FILE = "Source/Engine/Data/Serialization/Serializer/StateIO.h"   # 입구 자신
STATE_SIGNATURE = re.compile(r"\b(?:(\w+)\s*::\s*)?(writeState|readState)\s*\(\s*(?:sw::|::sw::)?Archive\s*&[^)]*\)\s*(?:const\s*)?(?:override\s*)?(?:=\s*0\s*)?([;{])")
STATE_ENTRY_CALL = re.compile(r"\bStateIO\s+\w+\s*\(|\bStateIO::(?:writeObject|readAtomic|readInPlace)\s*\(")
STATE_FUNCTION_NAME = re.compile(r"(?:\w+::)*(?:write|read|save|restore|load|capture|apply|append)\w*(?:State|Key)\w*")   # 상태 바이트 함수(정의는 FunctionSpans 가 찾는다)
STATE_FUNCTION_CALL = re.compile(r"\b(?:write|read|save|restore|load|capture|apply|append)\w*(?:State|Key)\w*\s*\(")
STATE_BYTE_PARAMETER = re.compile(r"\b(?:Archive|ByteReader|ByteWriter)\s*&|\bvector<\s*uint8\s*>\s*&|\bspan<\s*const\s+uint8\s*>|\bconst\s+uint8\s*\*")
HAND_FIELD_CODEC = re.compile(r"\bByteOrderCodec::|\.(?:read|write)(?:Uint|Int|Float|Bool|String|Count|Pod|Byte|View)\w*\s*\(|<<|>>")
STATE_DECLARATION_USE = re.compile(r"\bStateIO\b|\.writeState\s*\(|\.readState\s*\(|\bserializeState\s*\(")
FRAME_FUNCTION_NAME = re.compile(r"(?:\w+::)+(onTick|tick\w*|update\w*|paint\w*)")   # 프레임 함수 정의 이름(정의는 FunctionSpans 가 찾는다)
LITERAL_NAME = re.compile(r"hashed_string\s*[({]\s*\"")
READ_FUNCTION_NAME = re.compile(r"(?:\w+::)*(?:load|read|parse)\w*")   # 읽기 함수 정의 이름(정의는 FunctionSpans 가 찾는다)
# 자기를 비우는 꼴: `*this = T{}` · 자기 `clear()` · `reset()` 부르기(앞에 `.` · `->` 가 붙은 남의 것은 아니다).
CLEAR_SELF = re.compile(r"\*\s*this\s*=\s*(?:[\w:]+\s*)?\{\s*\}|(?<![\w.>:])(?:this\s*->\s*)?(?:clear|reset)\s*\(\s*\)\s*;")
# 멤버 칸을 하나씩 비우는 꼴: 서로 다른 `_x.clear()` 둘 이상. 하나뿐인 것은 흐름 읽기의 버퍼 비우기(줄 버퍼 · 패킷 버퍼)와 가리지 못해 보지 않는다.
CLEAR_MEMBER = re.compile(r"(?<![\w.>])(_\w+)\s*\.\s*clear\s*\(\s*\)")
# 오류 글 펼치기: `message()`(감싼 `string( … )` · `messageText()` 포함) 바로 뒤 인자가 `detail()` 로 끝나는 꼴. `error-text` 명령도 이 판정으로 센다.
ERROR_TEXT_PATTERN = re.compile(r"message(?:Text)?\s*\(\s*\)[\s)]*,[^,;]*?detail\s*\(\s*\)")
LOCAL_PATH_PATTERN = re.compile(r'"(?:[A-Za-z]:(?:/|\\\\)|/home/|/Users/)')   # 따옴표로 여는 글이 기계의 경로다(주석만 지운 코드에 쓴다)
STATE_FACTS = ("stateDeclared", "stateRegistered")
STATE_CLASS = re.compile(r"^\s*class\s+(?:SW_\w+\s+)?(\w+Component)\b(?!\s*;)", re.M)
STATE_DECLARE = re.compile(r"^\s*SW_DECLARE_(?:STATE_IO|DEFERRED_STATE_RESTORE)\s*\(", re.M)
STATE_REGISTRATION = re.compile(r"\bComponentStateCodec::make\s*<\s*(?:\w+::)*(\w+)\s*>|\bSW_COMPONENT_STATE_CODEC\w*\(\s*(?:\w+::)*(\w+)")


def _get_scan_key(match: re.Match[str]) -> str:
    """손 훑기 예외의 열쇠 — 첫 인자 글(첫 쉼표까지). 디스크 경로 감싸기(`toDiskPath( … )`)는 열쇠에 넣지 않는다(감싸기 전 열쇠 그대로)."""
    argument = match.group(2)
    if match.group(1) and argument.count(")") > argument.count("("):
        argument = argument[:argument.rindex(")")].rstrip()
    return argument

def _find_same_spelling_switches(code: str) -> list[str]:
    """모든 case 가 열거자 철자를 돌려주는 switch 의 열거 이름을 돌려준다. `default: return nullptr`(거르기)는 이름 표가 아니라 보지 않는다."""
    list_enum: list[str] = []
    for match in SWITCH_PATTERN.finditer(code):
        body = code[match.end() - 1:match_brace(code, match.end() - 1)]
        list_case = CASE_PATTERN.findall(body)
        if len(list_case) < 2 or len(list_case) != len(ANY_CASE_PATTERN.findall(body)) or DEFAULT_NULL_PATTERN.search(body):
            continue
        if all(case.split("::")[-1] == text for case, text in list_case):
            parts = list_case[0][0].split("::")
            list_enum.append(parts[-2] if len(parts) >= 2 else "?")
    return list_enum


def _find_id_dropping_entrances(code: str) -> list[str]:
    """글을 읽은 뒤 id 를 싣지 않는 에셋 입구(`형식::함수`)를 돌려준다."""
    list_entrance: list[str] = []
    for span in find_function_spans(code):
        if ASSET_ENTRANCE_NAME.fullmatch(span.name) is None:
            continue
        body = code[span.open_index:span.close_index]
        read_match = READ_TEXT_ASSET_PATTERN.search(body)
        if read_match is None or ASSET_CARRIER_PATTERN.search(body, read_match.end()):
            continue
        id_name = read_match.group(1)
        passes_id = id_name is not None and id_name != "AssetID" and re.search(rf"[(,]\s*{re.escape(id_name)}\s*[,)]", body[read_match.end():]) is not None
        if not passes_id:
            list_entrance.append(span.name)
    return list_entrance


def _find_state_pairs(code: str) -> list[tuple[int, str, str]]:
    """손으로 짝지은 `writeState` · `readState( Archive& )` 의 (줄, 함수, 설명) — @p code 는 주석 · 문자열 · 전처리 줄을 지운 글이다."""
    list_found: list[tuple[int, str, str]] = []
    for match in STATE_SIGNATURE.finditer(code):
        line = get_line_of(code, match.start())
        owner, name, end = match.group(1), match.group(2), match.group(3)
        if owner is not None or end == ";":
            list_found.append((line, name, f"손으로 짝지은 `{name}( Archive& )` — `SW_DECLARE_STATE_IO()` 와 `serializeState( StateIO& io )` 하나로 적는다"))
        elif STATE_ENTRY_CALL.search(code[match.end():match.end() + 200]) is None:
            list_found.append((line, name, f"인라인 `{name}( Archive& )` 는 `StateIO` 입구로만 넘긴다"))
    return list_found


def _find_hand_state_functions(code: str) -> list[tuple[int, str]]:
    """상태 바이트 함수 가운데 칸을 손으로 쓰거나 읽고 `StateIO` 선언을 지나지 않는 것의 (줄, 함수) — @p code 는 주석 · 문자열 · 전처리 줄을 지운 글이다."""
    list_found: list[tuple[int, str]] = []
    if STATE_FUNCTION_CALL.search(code) is None:
        return list_found   # 함수 범위 찾기는 비싸다 — 상태 함수 이름이 없는 파일은 건너뛴다
    for span in find_function_spans(code):
        if STATE_FUNCTION_NAME.fullmatch(span.name) is None:
            continue
        head_start = max(code.rfind(mark, 0, span.open_index) for mark in ";{}") + 1
        if STATE_BYTE_PARAMETER.search(code, head_start, span.open_index) is None:
            continue
        hand = HAND_FIELD_CODEC.search(code, span.open_index, span.close_index) is not None
        if hand and STATE_DECLARATION_USE.search(code, span.open_index, span.close_index) is None:
            list_found.append((get_line_of(code, span.open_index), span.name))
    return list_found


def _find_literal_names(code: str) -> list[tuple[str, str]]:
    """주석을 뺀 코드에서 프레임 함수 안 리터럴 이름의 (함수 이름, 줄) 을 돌려준다. `static` 줄은 한 번만 만들어지므로 뺀다."""
    list_found: list[tuple[str, str]] = []
    for span in find_function_spans(code):
        name_match = FRAME_FUNCTION_NAME.fullmatch(span.name)
        if name_match is None:
            continue
        for line in code[span.open_index + 1:span.close_index].split("\n"):
            if LITERAL_NAME.search(line) and "static" not in line:
                list_found.append((name_match.group(1), line.strip()))
    return list_found


def _find_clearing_reads(code: str) -> list[str]:
    """주석을 뺀 코드에서 자기를 비우는 읽기 함수 이름을 돌려준다(안의 람다가 비워도 그 함수다)."""
    def clears_self(start: int, end: int) -> bool:
        return CLEAR_SELF.search(code, start, end) is not None or len(set(CLEAR_MEMBER.findall(code, start, end))) >= 2
    return [span.name for span in find_function_spans(code) if READ_FUNCTION_NAME.fullmatch(span.name) and clears_self(span.open_index, span.close_index)]


def _find_state_facts(path: str, code: str) -> list[tuple[str, str, str]]:
    """상태를 선언한 컴포넌트(`stateDeclared`)와 코덱에 올린 컴포넌트(`stateRegistered`)를 (종류, 형식 이름, 경로) 로 돌려준다 — 위반이 아니라 저장소 전체 대조의 재료다."""
    list_class = list(STATE_CLASS.finditer(code))
    list_end = [match.start() for match in list_class[1:]] + [len(code)]
    facts = [("stateDeclared", match.group(1), path) for match, end in zip(list_class, list_end) if STATE_DECLARE.search(code, match.end(), end)]
    return facts + [("stateRegistered", match.group(1) or match.group(2), path) for match in STATE_REGISTRATION.finditer(code)]


def _find_unregistered_state(found: Mapping[str, list[tuple]]) -> list[Problem]:
    facts = [item for items in found.values() for item in items if item[0] in STATE_FACTS]
    registered = {name for category, name, _ in facts if category == "stateRegistered"}
    return [Problem(f"{name} 는 상태 직렬화를 선언했는데 코덱에 올리지 않아 상태가 조용히 빠진다 — 컴포넌트 .cpp 에 `SW_COMPONENT_STATE_CODEC( {name} )` 을 둔다", path)
            for category, name, path in facts if category == "stateDeclared" and name not in registered]


def _collect_violations(file: SourceFile) -> list[tuple[str, str, str, int]]:
    """파일 하나의 (규칙, 예외 열쇠, 설명, 줄) 들을 돌려준다 — 줄을 재지 않는 규칙은 1 이다."""
    path = file.path
    code = CPP_COMMENT.sub("", file.text)
    list_violation: list[tuple[str, str, str, int]] = []

    def record(rule: str, key: str, message: str, line: int = 1) -> None:
        list_violation.append((rule, key, message, line))

    if not path.startswith("Source/Core/"):
        for enum_name in _find_same_spelling_switches(code):
            record("enumNameSwitch", f"{path}|{enum_name}", f"철자 같은 열거 이름 표({enum_name}) — ENUM() + EnumNameCache::getEnumName")
    if FIRST_COMPONENT_PATTERN.search(code):
        record("firstComponent", path, "첫 컴포넌트 손 찾기 — AutomationComponentWatch::findFirst")
    if ONE_LINE_VALIDATOR_PATTERN.search(code):
        record("oneLineValidator", path, "스키마만 읽는 한 줄 검사 함수 — AutomationStepSchema::of<TParams>()")
    if SAVED_TEXT_PATTERN.search(code):
        record("savedText", path, "저장 글 칸 — EditSnapshotHistory")
    if LOCAL_PATH_PATTERN.search(code):
        record("localPathLiteral", path, "기계의 경로 글(드라이브 문자 · /home · /Users) — 배포 바이너리에 남는다. ProcessRoots · UserDataPath · 설정에서 얻는다")
    if MAKE_DELTA_PATTERN.search(code):
        record("makeDelta", path, "부모 차이 손 저장 — AssetSaveUtil::saveDelta")
    for entrance in _find_id_dropping_entrances(code):
        record("assetEntrance", f"{path}|{entrance}", f"id 를 버리는 에셋 입구({entrance}) — AssetComposer::withAsset · parseAssetText · parseAssetRoot")
    if ENGINE_CHILD_PATTERN.search(code):
        record("engineChildCommand", path, "Process::Command::at 손 명령 — 엔진 자식은 Process::Command::forEngineChild")
    if DPI_SCALE_PATTERN.search(code):
        record("dpiScale", path, "위젯 밖 DPI 배율 곱 — 크기는 EditorPx · EditorWidth · EditorHeight · EditorSize 로 넘긴다")
    if f"/{EDITOR_FOLDER}/" in path and not path.startswith(IMGUI_SIZE_OWNERS):
        for function in sorted(set(IMGUI_SIZE_PATTERN.findall(code))):
            record("imguiSize", f"{path}|{function}", f"위젯 밖 ImGui::{function} — 크기는 EditorWidth::applyToNextItem · EditorWidgets 의 EditorSize 판으로 넘긴다")
    if path.startswith(IMGUI_SIZE_OWNERS) and path.endswith(".h"):
        for name in sorted(set(WIDGET_FLOAT_SIZE_PATTERN.findall(code))):
            record("widgetFloatSize", f"{path}|{name}", f"위젯 공개 헤더의 맨 float 크기({name}) — EditorPx · EditorWidth · EditorHeight · EditorSize 로 받는다")
    if NAME_HASH_KEY_PATTERN.search(code):
        record("nameHashKey", path, "getHash() 를 손으로 키로 쓴다 — 저장 · 조회 키는 NameHashCollisionMap(같은 해시의 다른 이름을 거절)")
    if f"/{EDITOR_FOLDER}/" in path:
        for argument in sorted(set(_get_scan_key(match) for match in EDITOR_SCAN_PATTERN.finditer(code))):
            record("editorContentScan", f"{path}|{argument}", f"FileUtil 손 훑기({argument}) — 콘텐츠 트리는 EditorContentScan")
    if is_our_cpp(path) and path != STATE_ENTRY_FILE:
        for line, name, message in _find_state_pairs(file.code):
            record("statePair", f"{path}|{name}", message, line)
        for line, function in _find_hand_state_functions(file.code):
            record("statePair", f"{path}|{function}", f"상태 바이트 함수 {function} 가 칸을 손으로 맞춘다 — 값 형식에 `SW_DECLARE_STATE_IO()` 를 달고 그 `writeState` · `readState` 로 싣는다", line)
    if path.endswith(".cpp"):
        for function, line in _find_literal_names(code):
            record("frameIntern", f"{path}|{function}", f"프레임 함수({function})에서 리터럴로 이름을 만든다 — 함수 안 static const 로 옮긴다: {line}")
    for function in sorted(set(_find_clearing_reads(file.code))):   # 문자 상수 '{' 가 함수 끝을 밀지 않게 문자열까지 지운 글
        record("clearBeforeRead", f"{path}|{function}", f"읽기 함수({function})가 `*this` 를 기본값으로 비운다 — 진 다시 읽기가 쓰던 값을 지운다. StagedRead::into 나 지역 값에 읽고 끝에서 옮긴다")
    for match in ERROR_TEXT_PATTERN.finditer(file.code):
        record("errorText", path, "Error 를 message() · detail() 로 펼친다 — `%#` 에 Error 를, 글이면 StringUtil::toString( error ), 감싸기는 Error( type, \"문장\", 안쪽 ), 맥락은 prependDetail", get_line_of(file.code, match.start()))
    return list_violation


def _find_hand_written_problems(found: Mapping[str, list[tuple[str, str, str, int]]], table: ExceptionTable, whole_repo: bool = True) -> list[Problem]:
    list_problem = [Problem(f"{message} (예외는 {table.path} 의 _{rule} 에 '{key}' 와 까닭)", path, line)
                    for path, list_violation in found.items() for rule, key, message, line in list_violation if not table.allows("_" + rule, key)]
    return list_problem + table.list_problems(whole_repo)


class HandWrittenPart(RulePart):
    key = "handWritten"

    roots = (SOURCE_ROOT,)
    suffixes = ENGINE_CPP_SUFFIXES
    skip_parts = SKIP_THIRD_PARTY
    skip_tests = True

    def inspect(self, file: SourceFile) -> list[tuple]:
        return _collect_violations(file) + _find_state_facts(file.path, file.code)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[tuple]]) -> list[Problem]:
        violations = {path: [item for item in items if item[0] not in STATE_FACTS] for path, items in found.items()}
        # 선언은 헤더, 등록은 다른 파일이라 저장소 전체를 볼 때만 판정한다(일부만 보면 거짓 양성이다).
        unregistered = _find_unregistered_state(found) if scope.whole_repo else []
        return _find_hand_written_problems(violations, self.load_exceptions(*SECTIONS), scope.whole_repo) + unregistered

    def self_check(self) -> None:
        def violations(path: str, text: str) -> list[tuple[str, str, str, int]]:
            return _collect_violations(SourceFile(path, text))

        def problems(path: str, text: str, **sections: dict[str, str]) -> list[Problem]:
            return _find_hand_written_problems({path: violations(path, text)}, ExceptionTable.make(self.id, **{**{section: {} for section in SECTIONS}, **sections}))

        same = 'const utf8* f( Type k ) { switch ( k )\n{\ncase Type::Aa: return "Aa";\ncase Type::Bb: return "Bb";\n}\n}'
        other = 'const utf8* f( Type k ) { switch ( k )\n{\ncase Type::Aa: return "aa";\ncase Type::Bb: return "Bb";\n}\n}'
        filtered = 'const utf8* f( Type k ) { switch ( k )\n{\ncase Type::Aa: return "Aa";\ncase Type::Bb: return "Bb";\ndefault: return nullptr;\n}\n}'
        assert _find_same_spelling_switches(same) == ["Type"]
        assert _find_same_spelling_switches(other) == []
        assert _find_same_spelling_switches(filtered) == []
        assert len(problems("Source/A/a.cpp", same)) == 1
        assert problems("Source/Core/a.cpp", same) == []
        assert problems("Source/A/a.cpp", same, _enumNameSwitch={"Source/A/a.cpp|Type": "이유"}) == []
        stale = problems("Source/A/a.cpp", "int x;", _enumNameSwitch={"Source/A/a.cpp|Type": "이유"})
        assert len(stale) == 1 and "낡은" in str(stale[0]), stale
        validator = ("static expected<void> validateX( const AutomationStep& step )\n{\n    const expected<MyParams> read = step.readProperties<MyParams>();\n"
                     "    if ( read.has_value() == false )\n        return unexpected( read.error() );\n    return {};\n}")
        assert [v[0] for v in violations("Source/A/a.cpp", validator)] == ["oneLineValidator"]
        dropping ="bool A::loadFromAsset( const AssetID& assetID )\n{\n    string text;\n    if ( AssetIO::readTextAsset( assetID, text ) == false )\n        return false;\n    return loadFromDetachedText( text, assetID.view() );\n}"
        carrying = dropping.replace("loadFromDetachedText( text, assetID.view() )", "loadComposed( text, assetID.view(), AssetComposer::forType( *StaticType() ).withAsset( assetID ) )")
        assert _find_id_dropping_entrances(dropping) == ["A::loadFromAsset"], _find_id_dropping_entrances(dropping)
        assert _find_id_dropping_entrances(carrying) == []
        logging = dropping.replace("readTextAsset( assetID, text )", "readTextAssetOrLog( assetID, \"표\", text )")
        assert _find_id_dropping_entrances(logging) == ["A::loadFromAsset"], "로그까지 하는 읽기도 같은 입구다"
        other_name = "bool B::loadFromPack( const DataPath& root )\n{\n    string text;\n    if ( AssetIO::readTextAsset( AssetID{ path }, text ) == false )\n        return false;\n    return loadFromDetachedText( text, path );\n}"
        assert _find_id_dropping_entrances(other_name) == ["B::loadFromPack"], "이름이 loadFromAsset 이 아니어도 입구다"
        passing = "bool C::loadDesc( const AssetID& assetID )\n{\n    string text;\n    if ( AssetIO::readTextAsset( assetID, text ) == false )\n        return false;\n    return parseDesc( assetID.view(), assetID, text );\n}"
        assert _find_id_dropping_entrances(passing) == [], "읽은 id 를 그대로 넘기면 싣는 것이다"
        calling = "void D::f()\n{\n    if ( E::loadThing( x ) )\n    {\n        AssetIO::readTextAsset( AssetID{ p }, t );\n    }\n}"
        assert _find_id_dropping_entrances(calling) == [], "호출은 입구가 아니다"
        child = "const Process::Command command = Process::Command::at( *executable, std::move( listArgument ) );"
        assert [v[0] for v in violations("Source/Editor/a.cpp", child)] == ["engineChildCommand"]
        assert violations("Source/Editor/a.cpp", "Process::Command::forEngineChild( parent, path, {} );") == []
        scan = "(void)FileUtil::collectFiles( contentRoot, \"\", listFile, true );"
        assert [v[1] for v in violations("Source/Editor/a.cpp", scan)] == ["Source/Editor/a.cpp|contentRoot"]
        assert violations("Source/Engine/a.cpp", scan) == [], "에디터 밖(쿠커 · 엔진)은 보지 않는다"
        assert violations("Source/Editor/a.cpp", "(void)EditorContentScan::collectFiles( root, root, \"\", listFile, true );") == []
        assert [v[0] for v in violations("Source/A/a.cpp", "_mapByHash[name.getHash()] = value;")] == ["nameHashKey"]
        assert [v[0] for v in violations("Source/A/a.cpp", "map.emplace( name.getHash(), value );")] == ["nameHashKey"]
        assert [v[0] for v in violations("Source/A/a.cpp", "const uint64 key = name.getHash();")] == ["nameHashKey"]
        assert violations("Source/A/a.cpp", "if ( list[ index ]._id.getHash() == other ) {}") == [], "앞 첨자는 키가 아니다"
        assert violations("Source/A/a.cpp", "(void)index.assign( name.view(), name.getHash() );") == [], "공용 색인으로 넣는 것은 걸리지 않는다"
        sized = "ImGui::ProgressBar( value, ImVec2( -1.0f, 0.0f ) );"
        assert [v[1] for v in violations("Source/Editor/Panels/a.cpp", sized)] == ["Source/Editor/Panels/a.cpp|ProgressBar"]
        assert violations("Source/Editor/Shell/Widget/a.cpp", sized) == [] and violations("Source/Engine/a.cpp", sized) == [], "위젯 안 · 에디터 밖은 보지 않는다"
        float_size = "struct D { float32 _rounding{ 8.0f }; float32 measureWidth( float32 columns ); void f( float32 maxWidth ); float32 sizeRatio; };"
        assert [v[1] for v in violations("Source/Editor/Shell/GUI/a.h", float_size)] == ["Source/Editor/Shell/GUI/a.h|_rounding", "Source/Editor/Shell/GUI/a.h|maxWidth"]
        assert violations("Source/Editor/Shell/GUI/a.cpp", float_size) == [] and violations("Source/Editor/Panels/a.h", float_size) == [], "위젯 폴더의 헤더만 본다"
        # 손으로 짝지은 상태 읽기 · 쓰기(옛 state-shape)
        assert len(_find_state_pairs(strip_code("void A::writeState( Archive& outArchive ) const\n{\n}\n"))) == 1
        assert len(_find_state_pairs(strip_code("bool A::readState( sw::Archive& archive )\n{\n}\n"))) == 1
        assert len(_find_state_pairs(strip_code("void writeState( Archive& outArchive ) const;\n"))) == 1
        assert len(_find_state_pairs(strip_code("void writeState( Archive& outArchive ) const { outArchive << _x; }\n"))) == 1
        assert _find_state_pairs(strip_code("void writeState( Archive& outArchive ) const { StateIO::writeObject( *this, outArchive ); }\n")) == []
        assert _find_state_pairs(strip_code("bool readState( Archive& archive, const C& c )\n{\n    StateIO io( archive );\n    return io.isOk();\n}\n")) == []
        assert _find_state_pairs(strip_code("void A::serializeState( StateIO& io )\n{\n}\nSW_DECLARE_STATE_IO();\n")) == []
        assert _find_state_pairs(strip_code("// void writeState( Archive& outArchive ) const;\n")) == []
        assert _find_state_pairs(strip_code("void writeState( BitWriter& writer ) const;\n")) == []
        pair = "void A::writeState( Archive& outArchive ) const\n{\n}\n"
        assert [v[1] for v in violations("Source/A/a.cpp", pair)] == ["Source/A/a.cpp|writeState"]
        assert violations(STATE_ENTRY_FILE, pair) == [] and violations("Source/ThirdParty/x/a.cpp", pair) == [], "입구 자신 · 남의 코드는 보지 않는다"
        hand_write = "bool A::writeSimulationState( vector<uint8>& outBytes ) const\n{\n    ByteOrderCodec::appendUint32( outBytes, _value );\n    return true;\n}\n"
        hand_read = "bool A::restoreSimulationState( span<const uint8> bytes, const Context& context )\n{\n    ByteReader reader{ bytes.data(), bytes.size() };\n    _value = reader.readUint32();\n    return reader.isFullyRead();\n}\n"
        hand_key = "bool B::captureKey( vector<uint8>& outBytes )\n{\n    ByteOrderCodec::appendUint32( outBytes, _tick );\n    return true;\n}\n"
        assert [v[1] for v in violations("Source/A/a.cpp", hand_write + hand_read)] == ["Source/A/a.cpp|A::writeSimulationState", "Source/A/a.cpp|A::restoreSimulationState"], \
            "이름이 writeState 가 아닌 손 짝도 잡아야 한다"
        assert [v[1] for v in violations("Source/A/a.cpp", hand_key)] == ["Source/A/a.cpp|B::captureKey"], "되감기 키의 손 쓰기도 잡아야 한다"
        declared = ("bool A::writeSimulationState( vector<uint8>& outBytes ) const\n{\n    Archive arch;\n    state.writeState( arch );\n    arch.writeData( outBytes );\n    return true;\n}\n"
                    "bool A::restoreSimulationState( span<const uint8> bytes, const Context& context )\n{\n    Archive arch( bytes.data(), bytes.size() );\n    return state.readState( arch );\n}\n")
        assert violations("Source/A/a.cpp", declared) == [], "StateIO 선언 형식으로 싣는 함수는 통과해야 한다"
        delegating = "bool M::writeSimulationState( vector<uint8>& outBytes ) const\n{\n    return Chunks::write( list, outBytes );\n}\n"
        codec = "bool MeshFormat::readMesh( ByteReader& reader )\n{\n    _count = reader.readUint32();\n    return true;\n}\n"
        assert violations("Source/A/a.cpp", delegating) == [] and violations("Source/A/a.cpp", codec) == [], "넘기기만 하는 함수 · 상태가 아닌 코덱은 보지 않는다"
        assert problems("Source/A/a.cpp", hand_key, _statePair={"Source/A/a.cpp|B::captureKey": "까닭"}) == [], "예외는 통과해야 한다"
        # 프레임 함수 안의 리터럴 이름(옛 frame-intern)
        tick = 'void Foo::onTick( float32 deltaTime )\n{\n    use( hashed_string( "A" ) );\n}\n'
        assert [v[1] for v in violations("Source/A/a.cpp", tick)] == ["Source/A/a.cpp|onTick"], "틱 안의 리터럴은 잡아야 한다"
        assert problems("Source/A/a.cpp", tick, _frameIntern={"Source/A/a.cpp|onTick": "까닭"}) == [], "예외는 통과해야 한다"
        assert violations("Source/A/a.h", tick) == [], "머리는 보지 않는다"
        clean = 'void Foo::onTick( float32 deltaTime )\n{\n    static const hashed_string s_name( "A" );\n    use( s_name );\n}\nvoid Foo::load()\n{\n    use( hashed_string( "B" ) );\n}\n'
        assert violations("Source/A/a.cpp", clean) == [], "static 과 프레임 밖 함수는 통과해야 한다"
        assert violations("Source/A/a.cpp", 'void Foo::updateView()\n{\n    // hashed_string( "A" )\n}\n') == [], "주석은 통과해야 한다"
        # 비우고 읽기
        cleared = "bool Foo::loadFromMemory( const vector<uint8>& bytes )\n{\n    *this = Foo{};\n    return read( bytes );\n}\n"
        assert [v[1] for v in violations("Source/A/a.cpp", cleared)] == ["Source/A/a.cpp|Foo::loadFromMemory"], "읽기 앞의 비우기는 잡아야 한다"
        failed = "expected<void> Foo::parse( string_view text )\n{\n    if ( ok( text ) == false )\n    {\n        *this = {};\n        return unexpected( e );\n    }\n    return {};\n}\n"
        assert [v[0] for v in violations("Source/A/a.cpp", failed)] == ["clearBeforeRead"], "실패 자리의 `*this = {}` 도 잡아야 한다"
        assert problems("Source/A/a.cpp", cleared, _clearBeforeRead={"Source/A/a.cpp|Foo::loadFromMemory": "까닭"}) == [], "예외는 통과해야 한다"
        staged = "bool Foo::loadFromAsset( const AssetID& id )\n{\n    return StagedRead::into( *this, [&]( Foo& staged ) { return staged.read( id ); } );\n}\n"
        reset = "void Foo::reset()\n{\n    *this = Foo{};\n}\n"
        assert violations("Source/A/a.cpp", staged) == [] and violations("Source/A/a.cpp", reset) == [], "새 값 읽기 · 리셋 함수는 통과해야 한다"
        self_clear = "bool Foo::loadFromXML( const XMLNode& root )\n{\n    clear();\n    return readRows( root );\n}\n"
        assert [v[0] for v in violations("Source/A/a.cpp", self_clear)] == ["clearBeforeRead"], "자기 clear() 뒤 읽기는 잡아야 한다"
        members = "bool Foo::readRoot( const XMLNode& root )\n{\n    _listA.clear();\n    _mapB.clear();\n    return fill( root );\n}\n"
        assert [v[0] for v in violations("Source/A/a.cpp", members)] == ["clearBeforeRead"], "칸을 하나씩 비우는 꼴은 잡아야 한다"
        one_buffer = "bool Foo::readLine( string& outLine )\n{\n    _pending.clear();\n    other.clear();\n    staged._listA.clear();\n    pOut->_listB.clear();\n    return next( outLine );\n}\n"
        assert violations("Source/A/a.cpp", one_buffer) == [], "버퍼 하나 · 남의 칸 · 지역 값 비우기는 통과해야 한다"
        # 손으로 펼친 오류 글
        for spread in ('SW_LOG_ERROR_ID( "A.B", "x %# (%#)", e.message(), e.detail() );',
                       'f( "%# (%#)", string( r.error().message() ), string( r.error().detail() ) );',
                       'return unexpected( Error{ e.type(), e.messageText(), where }.appendDetail( ": " ).appendDetail( e.detail() ) );'):
            assert [v[0] for v in violations("Source/A/a.cpp", spread)] == ["errorText"], spread
        for folded in ('SW_LOG_ERROR_ID( "A.B", "x %#", e );', 'string text( error.message() );\nif ( error.detail().empty() == false ) {}',
                       'Error{ type, pMessage, cause.message() }', '// "%# (%#)", e.message(), e.detail()', 'f( e.message(), "a, b", e.detail() );'):
            assert violations("Source/A/a.cpp", folded) == [], folded
        # 기계의 경로 글
        for local in ('f( "D:/Repo/a.txt" );', 'f( "c:\\\\temp\\\\a" );', 'f( L"/home/u/a" );', 'f( "/Users/u/a" );'):
            assert [v[0] for v in violations("Source/A/a.cpp", local)] == ["localPathLiteral"], local
        for portable in ('f( "https://example.com/a" );', 'f( "Source/A/a.cpp" );', '// "D:/Repo"', 'f( "%s:\\n" );', 'f( "/homepage" );'):
            assert violations("Source/A/a.cpp", portable) == [], portable
        # 상태를 선언하고 코덱에 올리지 않은 컴포넌트
        declaring = "class SW_GAME_API ABComponent : public Component\n{\n    SW_DECLARE_STATE_IO( StateReadMode::InPlace );\n};\n"
        declared = _find_state_facts("Source/A/a.h", declaring)
        assert len(_find_unregistered_state({"Source/A/a.h": declared})) == 1
        for registration in ('const ComponentStateCodec s_r = ComponentStateCodec::make<ABComponent>( "ABComponent" );', "SW_COMPONENT_STATE_CODEC( ABComponent )"):
            assert _find_unregistered_state({"Source/A/a.h": declared, "Source/A/a.cpp": _find_state_facts("Source/A/a.cpp", registration)}) == [], registration
        assert _find_state_facts("Source/A/a.h", "class ABComponent;\nstruct V\n{\n    SW_DECLARE_STATE_IO();\n};\n") == [], "앞 선언 · 값 형식은 컴포넌트가 아니다"


# ------------------------------------------------------------------------------
# 에디터 코드(`/Editor/` 아래)가 ImGui 의 입력 · 팝업 · 툴팁 · 끌어 놓기 함수, 이름표 받는 위젯, 손으로 짝 맞추는 Push · Begin, 노드 캔버스 지우기 구간을 직접 부르는 꼴을 막는다.
# 묶음마다 그 함수를 감싸는 파일만 받지 않는다(`IMGUI_CALL_OWNERS`) — 한 묶음의 감싼 파일도 다른 묶음은 부르지 못한다.
# 형식으로 못 막는 까닭: ImGui 는 외부 라이브러리의 자유 함수다. 다시 선언해 `[[deprecated]]` 로 막는 가드 헤더는 강제 include 를 요구하고(없애기로 했다), 선언 서명이 글자까지
# 맞아야 해서 ImGui 를 올려 서명이 바뀌면 새 오버로드 선언이 되어 금지가 조용히 풀린다. 이름으로 보면 오버로드 · 서명과 무관하다.
#
#   py -3 -m Scripts lint code-patterns [--self-check]
# ------------------------------------------------------------------------------
# 묶음 → 그 함수를 감싸는 파일(직접 불러도 되는 곳)
IMGUI_CALL_OWNERS = {
    "input": ("Source/Editor/Shell/Input/EditorInputGUI.cpp", "Source/Editor/Shell/Backend/ImGuiKeyForward.cpp"),
    "widget": ("Source/Editor/Shell/Widget/EditorWidgets.cpp",),
    "chrome": ("Source/Editor/Shell/GUI/EditorChrome.cpp",),   # 묶음 · 끄기 · 들여쓰기를 감싸는 형식(EditorChrome · ScopedEditorChrome)의 파일
    "nodeGraph": ("Source/Editor/Shell/Widget/EditorNodeGraph.cpp",),
}

# (묶음, 대신 쓸 것, `ImGui::` 함수 이름들)
IMGUI_BANNED = (
    ("input", "에디터 입력 맵(EditorInputActionSubsystem)이나 EditorInputGUI(Shell/Input)",
        "IsKeyPressed IsKeyDown IsKeyReleased IsKeyChordPressed Shortcut IsMouseClicked IsMouseReleased IsMouseDoubleClicked IsItemClicked BeginPopupContextItem "
        "BeginPopupContextWindow BeginPopupContextVoid OpenPopup OpenPopupOnItemClick BeginDragDropSource SetDragDropPayload BeginDragDropTarget AcceptDragDropPayload "
        "EndDragDropSource EndDragDropTarget OpenPopupEx BeginDragDropTargetCustom BeginDragDropTargetViewport "),
    ("input", "EditorInputGUI::beginPopup · beginSizedPopup · beginModal(ScopedEditorPopup 가 닫는다)",
        "BeginPopup BeginPopupModal EndPopup BeginPopupEx BeginPopupMenuEx "),
    ("input", "EditorWidgets::drawTooltip · showTooltip, EditorInputGUI::beginItemTooltip · beginTooltip",
        "BeginTooltip BeginItemTooltip EndTooltip SetTooltip SetTooltipV SetItemTooltip SetItemTooltipV BeginTooltipEx "),
    ("widget", "EditorWidgets 의 inputInt · dragFloat · sliderFloat · combo · beginCombo …('##' EditorWidgets::WidgetID)",
        "BeginCombo EndCombo Combo DragFloat DragFloat2 DragFloat3 DragFloat4 DragFloatRange2 DragInt DragInt2 DragInt3 DragInt4 DragIntRange2 DragScalar DragScalarN SliderFloat "
        "SliderFloat2 SliderFloat3 SliderFloat4 SliderAngle SliderInt SliderInt2 SliderInt3 SliderInt4 SliderScalar SliderScalarN VSliderFloat VSliderInt VSliderScalar InputText "
        "InputTextMultiline InputTextWithHint InputFloat InputFloat2 InputFloat3 InputFloat4 InputInt InputInt2 InputInt3 InputInt4 InputDouble InputScalar InputScalarN ColorEdit3 "
        "ColorEdit4 ColorPicker3 ColorPicker4 BeginListBox EndListBox ListBox InputTextEx TempInputText TempInputScalar "),
    ("widget", "EditorWidgets::beginHeaderTable · beginTable(ScopedEditorTable 가 닫는다)",
        "BeginTable EndTable BeginTableEx TableSetupColumn "),
    ("widget", "EditorWidgets::drawButton(EditorWidgets::ButtonDesc)",
        "Button SmallButton ArrowButton ImageButton ButtonEx ImageButtonEx ArrowButtonEx "),
    ("widget", "EditorWidgets::drawToggle(EditorWidgets::ToggleDesc)",
        "Checkbox CheckboxFlags RadioButton "),
    ("widget", "EditorWidgets::drawSelectable · drawMenuItem(명령은 EditorCommandGUI::drawCommandMenuItem)",
        "Selectable MenuItem MenuItemEx "),
    ("widget", "EditorWidgets::drawTreeNode · beginMenu · beginMainMenuBar",
        "TreeNode TreeNodeV TreeNodeEx TreeNodeExV TreePush TreePop CollapsingHeader BeginMenu EndMenu BeginMainMenuBar EndMainMenuBar TreeNodeBehavior TreePushOverrideID "
        "BeginMenuEx "),
    ("widget", "EditorWidgets::beginTabBar · beginTabItem",
        "BeginTabBar EndTabBar BeginTabItem EndTabItem "),
    ("widget", "ScopedEditorStyle(begin · end 를 나누면 pushDetached · popDetached)",
        "PushStyleColor PopStyleColor PushStyleVar PushStyleVarX PushStyleVarY PopStyleVar PushFont PopFont PushTextWrapPos PopTextWrapPos PushItemWidth PopItemWidth "
        "PushMultiItemsWidths "),
    ("widget", "EditorWidgets::beginChild · EditorChrome::beginSection",
        "BeginChild EndChild BeginChildEx "),
    ("widget", "ScopedEditorID(PushID 와 같은 인자)",
        "PushID PopID PushOverrideID "),
    ("chrome", "EditorChrome::beginGroup · beginDisabled · beginIndent",
        "BeginGroup EndGroup BeginDisabled EndDisabled Indent Unindent "),
)

IMGUI_PATTERNS = tuple((group, hint, re.compile(r"\bImGui\s*::\s*(" + "|".join(names.split()) + r")\b")) for group, hint, names in IMGUI_BANNED) + (
    ("nodeGraph", "EditorNodeGraph::collectRemovals", re.compile(r"\b(BeginDelete)\s*\(")),)
# 이름 앞의 `ImGui::` 를 없애는 꼴 — 위 판정이 보지 못한다.
IMGUI_ALIAS_PATTERN = re.compile(r"\busing\s+namespace\s+(?:::)?ImGui\b|\bnamespace\s+\w+\s*=\s*(?:::)?ImGui\b|\busing\s+(?:::)?ImGui\s*::|\bnamespace\s+ImGui\s*\{")


def _find_imgui_call_problems(path: str, text: str) -> list[Problem]:
    code = CPP_COMMENT.sub(lambda match: "\n" * match.group(0).count("\n"), text)   # 줄 번호를 지킨다. 전처리 줄(매크로 몸)은 남긴다
    list_problem = [Problem(f"ImGui::{match.group(1)} 를 직접 부른다 — {hint}", path, get_line_of(code, match.start()))
                    for group, hint, pattern in IMGUI_PATTERNS if path not in IMGUI_CALL_OWNERS[group] for match in pattern.finditer(code)]
    return list_problem + [Problem("ImGui 이름공간을 연다 — `ImGui::` 를 붙여 부른다(금지 판정이 그 접두를 본다)", path, get_line_of(code, match.start()))
                           for match in IMGUI_ALIAS_PATTERN.finditer(code)]


class ImGuiCallsPart(RulePart):
    key = "imguiCalls"

    roots = (SOURCE_ROOT,)
    suffixes = ENGINE_CPP_SUFFIXES
    skip_parts = SKIP_THIRD_PARTY
    skip_tests = True

    def inspect(self, file: SourceFile) -> list[Problem]:
        return _find_imgui_call_problems(file.path, file.text) if f"/{EDITOR_FOLDER}/" in file.path else []

    def evaluate(self, scope: LintScope, found: Mapping[str, list[Problem]]) -> list[Problem]:
        missing = [Problem("없는 파일 — IMGUI_CALL_OWNERS 를 고친다", owner) for owners in IMGUI_CALL_OWNERS.values() for owner in owners if not (self.root / owner).is_file()]
        return [problem for list_found in found.values() for problem in list_found] + missing

    def self_check(self) -> None:
        panel = "Source/Editor/Panels/a.cpp"
        for call in ("ImGui::IsKeyDown( k );", "ImGui::OpenPopup( id );", "ImGui::BeginTooltip();", "ImGui::Button( l );", "ImGui::PushID( 1 );", "auto f = &ImGui::Checkbox;", "ed::BeginDelete();"):
            assert len(_find_imgui_call_problems(panel, call)) == 1, call
        input_file, widget_file, node_file = IMGUI_CALL_OWNERS["input"][0], IMGUI_CALL_OWNERS["widget"][0], IMGUI_CALL_OWNERS["nodeGraph"][0]
        assert _find_imgui_call_problems(input_file, "ImGui::IsKeyDown( k );") == [] and len(_find_imgui_call_problems(input_file, "ImGui::Button( l );")) == 1, "입력 어댑터는 위젯을 못 부른다"
        assert _find_imgui_call_problems(widget_file, "ImGui::Button( l );") == [] and len(_find_imgui_call_problems(widget_file, "ImGui::IsKeyDown( k );")) == 1, "위젯 파일은 입력을 못 읽는다"
        assert _find_imgui_call_problems(node_file, "ed::BeginDelete();") == [] and len(_find_imgui_call_problems(node_file, "ImGui::Button( l );")) == 1
        for alias in ("using namespace ImGui;", "namespace gui = ImGui;", "using ImGui::Button;", "namespace ImGui {"):
            assert _find_imgui_call_problems(panel, alias), alias
        assert _find_imgui_call_problems(panel, "// ImGui::Button\n/* ImGui::PushID */\nImGui::InvisibleButton( l, s ); EditorWidgets::drawButton( d ); ImGui::ComboBoxLike();") == []
        assert len(_find_imgui_call_problems(panel, "#define SW_X() ImGui::Button( \"a\" )")) == 1, "매크로 몸도 본다"


# ------------------------------------------------------------------------------
# 결과 형식 래칫. 값 또는 실패 이유는 `sw::expected<T, E>` 한 벌(`Core/Base/expected.h`, "없음이 정상" 은 `sw::optional<T>`)로 돌려준다 —
# 규칙은 `docs/agents/CppStyle.md Errors`. 이 검사는 옛 모양 넷을 센다:
#
# - `std-optional`: `std::optional` · `std::nullopt` 직접 사용(주석 · 문자열 · 전처리 줄은 세지 않는다).
# - `out-error`: `string& outError` · `string& outReason`(`sw::string&` · `outErrorText` 처럼 이름이 이어져도) 출력 인자 모양.
# - `out-error-pointer`: 같은 결함의 포인터 철자 `string* pOutError` · `pOutReason` · `pOutMessage`(널이면 이유를 버린다 — 2026-11-09, 참조형만 세던 사이 남은 자리).
# - `out-text-on-failure`: 이름은 달라도(`outReply` · `outDescription` · `outPreview` …) 실패 까닭을 싣는 글 출력 인자 — 그 인자에 쓴 문장 바로 뒤가
#   `return false` · `nullptr` · `nullopt` · `unexpected` · 실패 열거 값인 정의를 센다(판정은 `_count_failure_only_text`).
#
# 왜 린트인가. 형식(`sw::expected`)은 새 함수가 옛 모양을 쓰지 못하게 막지 못한다 — `std::optional` 도 `string&` 도 언어가 준다. 그래서 모든 파일이
# 0 이어야 하고, 예외는 `Scripts/lint/tables/CodePatterns.json` 의 `_exemptions`(`경로|종류` → 까닭)에만 둔다. 예전에는 Core 밖 파일마다 종류별 수를
# 기준선에 두는 래칫이었다 — 옮김이 끝나 기준선이 비었으므로(2026-11-21) 기준선 · `--ratchet` · `--accept` 를 지우고 Core 와 같은 규칙 하나로 둔다.
#
#     py -3 -m Scripts lint code-patterns [--self-check]
# ------------------------------------------------------------------------------
PATTERN = {
    "std-optional": re.compile(r"\bstd\s*::\s*(?:optional\b|nullopt\b|nullopt_t\b)"),
    "out-error": re.compile(r"\b(?:sw\s*::\s*)?string\s*&\s*out\w*(?:Error|Reason)\w*\b"),
    "out-error-pointer": re.compile(r"\b(?:sw\s*::\s*)?string\s*\*\s*pOut\w*(?:Error|Reason|Message)\w*\b"),
}
# out-text-on-failure: 이름이 이유를 말하지 않는 `string& outX` 정의(이유 이름은 위 out-error 가 센다)
OUT_TEXT_PARAM = re.compile(r"\b(?:sw\s*::\s*)?string\s*&\s*(out\w+)\s*(?=[,)])")
REASON_NAME = re.compile(r"Error|Reason|Message")
REPLY_NAME = re.compile(r"Reply")  # 성공 답과 실패 까닭을 한 칸에 싣는 이름(넘기기만 해도 세는 아래 (2) · (3) 을 이 이름으로 좁힌다)
# 실패 반환: false · nullptr · nullopt · unexpected 와 실패를 뜻하는 열거 값(`return DevConsoleResult::Failed;` — 2026-12-02 열거 결과 + 답 칸이 빠져나갔다)
FAILURE_RETURN = re.compile(r"(?:\s*\})*\s*return\s+(?:false\b|nullptr\b|(?:std\s*::\s*|sw\s*::\s*)?nullopt\b|(?:sw\s*::\s*)?unexpected\b"
                            r"|\w+\s*::\s*(?:Failed|Failure|Error|Invalid\w*|Unknown\w*|NotFound)\b)")
ADVICE = {
    "std-optional": "`sw::optional<T>`(없음이 정상) 이나 `sw::expected<T, E>`(이유가 둘 이상)로 — docs/agents/CppStyle.md Errors",
    "out-error": "`bool f( …, string& outError )` 대신 `sw::expected<T>` · `sw::expected<void>` 를 돌려준다 — docs/agents/CppStyle.md Errors",
    "out-error-pointer": "`bool f( …, string* pOutError = nullptr )` 도 같은 결함이다 — `sw::expected<T>` 를 돌려주고 부르는 쪽이 버릴지 정한다(docs/agents/CppStyle.md Errors)",
    "out-text-on-failure": "실패 때만 쓰는 글 출력 인자는 이유다 — `sw::expected<T>`(또는 `expected<T, DomainError>`)의 오류로 돌려준다(docs/agents/CppStyle.md Errors)",
}


def _is_failure_only_write(body: str, write: re.Match[str]) -> bool:
    """쓰기 문장 바로 다음 문장이 실패 반환인지 봅니다(사이의 `}` 는 건너뛴다)."""
    semicolon = body.find(";", write.end())
    return semicolon >= 0 and FAILURE_RETURN.match(body, semicolon + 1) is not None


def _find_return_head(code: str, param_index: int) -> str:
    """인자 @p param_index 가 든 인자 목록 `(` 앞의 선언 머리(반환 형식 · 이름)입니다."""
    depth = 0
    position = param_index - 1
    while position >= 0:
        if code[position] == ")":
            depth += 1
        elif code[position] == "(":
            if depth == 0:
                break
            depth -= 1
        position -= 1
    start = max(code.rfind(";", 0, position), code.rfind("{", 0, position), code.rfind("}", 0, position)) + 1
    return code[start:max(position, 0)]


def _count_failure_only_text(code: str) -> int:
    """실패를 글 출력 인자 `string& outX` 로 알리는 함수 정의 수입니다(선언은 세지 않는다).

    셋 중 하나면 센다. (1) 이름과 상관없이 그 인자에 글을 쓴 문장 바로 뒤가 실패 반환이다(성공 쪽에도 쓰는 `outDescription` · `outPreview` 처럼
    성공 답과 실패 까닭을 한 칸에 싣는 꼴 — 2026-12-02 이름에 Reply 가 없어 빠져나갔다). 값 출력(`readTextFile( …, string& outText )`)은 성공 때만
    쓰고 실패 앞에서는 비우기(`clear()`)나 안쪽 읽기에 넘기기만 하므로 걸리지 않는다. (2) 이름에 `Reply` 가 든 인자이고 `bool` 을 돌려주며 실패
    반환 바로 앞에서 그 인자를 넘긴다. (3) 이름에 `Reply` 가 든 인자이고 포인터를 돌려주며 그 인자를 쓰거나 넘긴다(nullptr 과 까닭을 따로 돌려주는
    찾기 도우미 — 쓰기 뒤가 `return pFound;` 라 (1) 이 못 본다). (2) · (3) 을 이름으로 좁힌 까닭: 값 출력도 안쪽 읽기에 넘긴 뒤 실패를 돌려준다.
    못 보는 꼴: 쓰기 뒤가 계산한 bool(`return head == "OK";`)인 함수는 성공 · 실패를 글자로 가를 수 없어 리뷰가 본다.
    """
    count = 0
    for match in OUT_TEXT_PARAM.finditer(code):
        name = match.group(1)
        if REASON_NAME.search(name):
            continue
        opening = match_body_open(code, match.end())
        if opening is None:
            continue
        body = code[opening.end() - 1:match_brace(code, opening.end() - 1)]
        list_write = list(re.finditer(r"(?<![\w.>])" + name + r"\s*(?:=(?!=)|\+=|\.\s*(?:append|assign|push_back)\s*\()", body))
        list_pass = list(re.finditer(r"[(,]\s*" + name + r"\s*[,)]", body))
        head = _find_return_head(code, match.start())
        is_reply = REPLY_NAME.search(name) is not None
        if is_reply and re.search(r"\*\s*(?:[\w:]+\s*::\s*)?\w+\s*$", head) and (list_write or list_pass):
            count += 1
        elif any(_is_failure_only_write(body, write) for write in list_write):
            count += 1
        elif is_reply and re.search(r"\bbool\s+(?:[\w:]+\s*::\s*)?\w+\s*$", head) and any(_is_failure_only_write(body, use) for use in list_pass):
            count += 1
    return count


def _count_types(code: str) -> dict[str, int]:
    """주석 · 문자열을 지운 코드에서 종류별 수입니다(0 인 종류는 적지 않는다)."""
    counts = {category: len(pattern.findall(code)) for category, pattern in PATTERN.items()}
    counts["out-text-on-failure"] = _count_failure_only_text(code)
    return {category: count for category, count in counts.items() if count > 0}


def _find_result_type_problems(found: Mapping[str, Mapping[str, int]], table: ExceptionTable, whole_repo: bool) -> list[Problem]:
    """어느 파일이나 0 이어야 한다(예외 `경로|종류` 말고)."""
    list_problem = [Problem(f"{category} {count} — 0 이어야 한다: {ADVICE[category]}", path) for path, counts in found.items() for category, count in counts.items()
                    if not table.allows("_exemptions", f"{path}|{category}")]
    return list_problem + table.list_problems(whole_repo)


class ResultTypesPart(RulePart):
    key = "resultTypes"

    roots = CODE_ROOTS
    suffixes = ENGINE_CPP_SUFFIXES
    skip_parts = SKIP_THIRD_PARTY

    def inspect(self, file: SourceFile) -> dict[str, int]:
        return _count_types(file.code)

    def evaluate(self, scope: LintScope, found: Mapping[str, Mapping[str, int]]) -> list[Problem]:
        return _find_result_type_problems(found, self.load_exceptions("_exemptions"), scope.whole_repo)

    def self_check(self) -> None:
        def count_text(text: str) -> dict[str, int]:
            return _count_types(strip_code(text))

        assert count_text("std::optional<int32> find();") == {"std-optional": 1}, "std::optional is counted"
        assert count_text("return std::nullopt;") == {"std-optional": 1}, "std::nullopt is counted"
        assert count_text("sw::optional<int32> find(); // std::optional was here\nconst char* p = \"std::optional\";") == {}, "comments, strings and sw::optional are not counted"
        assert count_text("#include <optional>\n") == {}, "the include line is not counted"
        assert count_text("bool parse( string_view text, string& outError );") == {"out-error": 1}, "string& outError is counted"
        assert count_text("bool gate( sw::string_view path, sw::string& outReason );") == {"out-error": 1}, "sw::string& outReason is counted"
        assert count_text("bool take( StreamCloseReason& outReason );") == {}, "an enum out parameter is not counted"
        assert count_text("void f( string& outText );") == {}, "other string outputs are not counted"
        assert count_text("bool load( string_view text, string* pOutError = nullptr );") == {"out-error-pointer": 1}, "string* pOutError is counted"
        assert count_text("bool decode( sw::string* pOutReason ); void g( string* pOutMessage );") == {"out-error-pointer": 2}, "pOutReason · pOutMessage are counted"
        assert count_text("bool resolve( string* pOutAbsPath );") == {}, "a pointer to a value output is not counted"
        failure_only = "bool find( int32 id, string& outReply )\n{\n    if ( id < 0 )\n    {\n        outReply = \"bad id\";\n        return false;\n    }\n    return true;\n}\n"
        assert count_text(failure_only) == {"out-text-on-failure": 1}, "a text output written only before `return false` is counted"
        assert count_text("Item* pick( string& outUnknown ) { if ( a ) { outUnknown = name; return nullptr; } return p; }") == {"out-text-on-failure": 1}, "`return nullptr` is a failure return"
        both_sides = "bool run( string& outReply )\n{\n    if ( a )\n    {\n        outReply = \"no\";\n        return false;\n    }\n    outReply = \"done\";\n    return true;\n}\n"
        assert count_text(both_sides) == {"out-text-on-failure": 1}, "a bool function that also writes the reply before `return false` is counted"
        assert count_text("bool run( string& outReply ) { if ( a ) { outReply = \"no\"; return false; } return inner( outReply ); }") == {"out-text-on-failure": 1}, "a bool failure write is counted even when the text is passed on"
        assert count_text("bool run( string& outText ) { outText = \"done\"; return true; }") == {}, "a bool function writing only on success is not counted"
        assert count_text("void f( string& outText ) { if ( a ) { outText = \"no\"; return; } outText = \"x\"; }") == {}, "a void function is not counted"
        assert count_text("Grabber* find( string& outReply ) { Grabber* p = get(); if ( p == nullptr ) outReply = \"none\"; return p; }") == {"out-text-on-failure": 1}, "a pointer finder with a text output is counted"
        assert count_text("static T* find( const string& name, string& outReply ) { if ( ok ) return p; say( outReply, name ); return nullptr; }") == {"out-text-on-failure": 1}, "a pointer finder passing its text output on is counted"
        assert count_text("int32 f( string& outText ) { if ( a ) { outText = \"no\"; } return n; }") == {}, "a write not followed by a failure return in a non-bool function is not counted"
        assert count_text("bool run( string& outReply );") == {}, "a declaration is not counted"
        assert count_text("bool apply( Doc& doc, string& outDescription ) { if ( a ) { outDescription = \"none\"; return false; } outDescription = \"Edited\"; return true; }") == {"out-text-on-failure": 1}, "any name written before `return false` is counted"
        assert count_text("Result execute( string& outAnswer ) { if ( a ) { outAnswer = \"usage\"; return Result::Failed; } outAnswer = \"ok\"; return Result::Ok; }") == {"out-text-on-failure": 1}, "a failure enum value is a failure return"
        assert count_text("Result f( string& outText ) { if ( a ) return Result::Empty; outText = \"x\"; return Result::Ok; }") == {}, "a write before a success enum value is not counted"
        value_output = "bool readTextFile( const Path& path, string& outText ) { outText.clear(); if ( open( path ) == false ) return false; if ( read( path, outText ) == false ) { outText.clear(); return false; } return true; }"
        assert count_text(value_output) == {}, "a value output cleared or passed to a reader before `return false` is not counted"
        assert count_text("bool load( string& outText ) { if ( readAll( outText ) == false ) return false; outText += \"\\n\"; return true; }") == {}, "a value output written only on success is not counted"
        exemptions = ExceptionTable.make(self.id, _exemptions={"Source/Core/Base/expected.h|std-optional": "bridge"})
        assert _find_result_type_problems({"Source/Engine/A.cpp": {}}, exemptions, False) == [], "zero passes"
        assert len(_find_result_type_problems({"Source/Engine/A.cpp": {"std-optional": 1}}, exemptions, False)) == 1, "any count outside Core fails"
        assert len(_find_result_type_problems({"Source/Core/X.h": {"out-error-pointer": 2}}, exemptions, False)) == 1, "any count in Core fails"
        assert _find_result_type_problems({"Source/Core/Base/expected.h": {"std-optional": 4}}, exemptions, False) == [], "an exempt type passes"
        assert len(_find_result_type_problems({"Source/Core/Base/expected.h": {"out-error": 1}}, exemptions, False)) == 1, "an exemption covers only its type"


# ------------------------------------------------------------------------------
# 가변 정적 저장소(함수 정적 변수, 이름공간 범위(익명 이름공간 · `static` · 이름 있는 이름공간)의 변수, 클래스의 `static` 데이터 멤버)를 두지 않는다.
# 정적 등록 공통 틀(`SW_DEFINE_REGISTRY` · `SW_DEFINE_SUBSCRIPTION_TARGET`)과 예외 표 `Scripts/lint/tables/CodePatterns.json` 의 자리만 허용한다.
#
# 왜 린트인가. 가변 정적은 합법 C++ 이라 형식으로 막지 못한다. 그런데 함수 정적이든 파일 범위든 가변 정적은 싱글턴이다(사용자 지적 2026-11-08 —
# 함수 정적을 익명 이름공간 · atomic 전역으로 옮기는 것은 자리만 바꾼 같은 싱글턴이다): 런타임 상태 · 정책 · 신호 · 번호 발급기가 엔진 · 에디터 범위 밖에
# 숨어 엔진을 다시 세워도 남고, 테스트가 서로 섞이고, 누가 쓰는지 보이지 않는다. 그런 값은 주인 객체(서비스 · 매니저 · 디바이스 · 레지스트리)의 멤버다.
# 한 번 알리는 깃발은 `SW_LOG_*_ONCE_ID`. 다른 TU · DLL 의 정적 등록자가 범위보다 먼저 쓰는 정적 등록 목록 · 칸만 공통 틀로 쓴다(언리얼 compiled-in 등록과
# 같은 자리). 그 매크로들은 함수 정적을 `#define` 안에 두므로 이 검사에 잡히지 않는다 — 다른 매크로가 같은 일을 하지 않게 매크로 본문은 `MACRO_ALLOWED_FILES` 만 허용한다.
#
# const 라도 호출로 짓는 값은 본다. 함수 안 `static const T s = f()`(처음 부르는 스레드가 짓는다)와 이름공간 범위 `const T g = f()`(main 전 동적 초기화, TU 사이 차례가 없다)다.
# 클래스 정적 멤버도 같다. 클래스 안 `inline static const T x = f()` 와 바깥 정의 `const T C::x = f()` 는 이름공간 범위 상수와 같은 때 짓는다.
# 설정 파일 읽기가 이 꼴로 숨으면 렌더 스레드 · 워커가 디스크를 읽고 엔진을 다시 세워도 옛 값이 남는다. 상수만으로 짓는 표는 예외 표에 까닭을 적는다.
#
# 허용(가변이 아니다):`const` · `constexpr` 값(포인터면 포인터 자체가 const), 참조, `thread_local`(스레드 자기 칸 — 공유 상태가 아니다), 함수 선언, `extern` 선언(정의 쪽을 본다).
# 예외 표(`_statics`: `경로|이름` → 까닭)는 까닭이 필수다. 할당 · 엔진보다 먼저 도는 침입형 등록 머리도 틀(`SW_DEFINE_REGISTRY`)로 두므로, 정말 프로세스 수명인 바닥(크래시 처리기 버퍼 ·
# 퓨텍스 버킷 · 플랫폼 진입점의 앱 자리)만 적는다. 항목은 `파일` + `이름`(변수 이름)이고, 이름이 소스에서 사라진 항목도 오류다(표가 썩지 않게).
#
# 정적 접근자(단일체 창구)도 본다. 값을 서비스 범위 · 저장소에 두면 위 검사는 비켜 가지만, 문맥 없이 어디서나 닿는 창구는 싱글턴과 같다 — 누가 쓰는지, 언제 사라지는지
# 서명에 보이지 않는다(에디터에 `static X& get()` 여섯과 `getEditorState<T>()` 형식 서른여섯이 그렇게 쌓였다). 이름이 아니라 모양을 본다. 인자가 없는 것만이다.
# - 자기 형식의 가변 참조를 돌려주는 정적 멤버: 이름과 무관하다(`static T& get()` · `instance()` · `anything()`).
# - 자기 형식의 const 참조를 돌려주는 정적 멤버(헤더만): 상수 값(`getDefault` · `getEmpty` · `none`, `CONSTANT_NAME`)이 아니면 이름과 무관하다. const 라도 지금 걸린 값을 어디서나 읽는 창구다.
# - 자기 형식의 포인터 · 스마트 포인터를 돌려주는 정적 멤버: 공장(`create`)이 같은 모양이라 `SINGLETON_NAME` 이름만 본다.
#   `…Subsystem` 의 포인터는 이름과 무관하게 본다. 서브시스템은 `findSubsystem<T>()` · `findInEditorScope<T>()` 하나로 찾는다.
# - 남의 형식의 참조 · 포인터를 돌려주는 정적 멤버(헤더만): `SINGLETON_NAME` 이름만 본다(`ASettings::get()` 이 `const BSettings&` 를 준다 — 자기 형식만 보던 검사를 비켜 갔다). constexpr 표와 글 포인터는 상수 값이다.
# - 형식 인자가 든 형식의 참조 · 포인터를 돌려주는 정적 · 자유 함수 템플릿 `template <typename T> T& f()` · `const Wrapper<T>& f()`: 아무 형식이나 대면 전역 값이 생기는 저장소의 창구다.
# 접근 구역은 가리지 않는다(자기 형식을 숨은 구역에서 내주어도 저장소는 문맥 없이 닿는다). 남의 형식을 돌려주는 모양만 public 구역에서 본다 — 닫힌 구역의 그 모양은 에디터 ViewModel 의 찾기 도우미(EditorUI.md)다.
# 정적 등록 칸의 확장점 `static I* find()` 는 자기 층 아래의 서비스 범위가 없는 자리라 이름 `find` 의 포인터는 보지 않는다.
# 소유 범위의 찾기 창구(`getSubsystem<T>()` 따위)는 위 모양을 대신하는 정식 길이라 예외가 아니다. 정의 자리 `SERVICE_LOOKUP_DEFINITIONS` 의 정적 함수 템플릿 하나씩만 지나가고,
# 같은 이름이라도 다른 파일 · 다른 형식의 멤버 · 자유 함수는 걸린다. 자리에서 정의가 사라져도 오류다.
# 프로세스 바닥과 문맥 인자가 없는 자리만 예외 표 `_staticAccessors`(`경로|형식::함수`, 자유 함수는 `경로|함수`)에 까닭과 함께 둔다.
#
# `py -3 -m Scripts lint code-patterns [--self-check]` 로 돌리고, 커밋 훅이 돌린다.
# ------------------------------------------------------------------------------
# 함수 정적을 매크로 본문에 둘 수 있는 곳(두 틀의 정의 매크로)
MACRO_ALLOWED_FILES = ("Source/Core/Registry/RegistrationUtil.h", "Source/Core/Delegate/Subscription.h")
# 소유 범위의 찾기 창구를 정의하는 곳(헤더 → 그 범위 형식의 정적 함수 템플릿). 엔진(`EngineScopeUtil`)과 에디터(`EditorSubsystem::findSubsystem`)의 창구는 반환이 추론(`auto*`)이라 이 판정에 걸리지 않는다
SERVICE_LOOKUP_DEFINITIONS: dict[str, tuple[str, ...]] = {
    "Source/Editor/Base/EditorSubsystem.h": ("EditorSubsystem::findInEditorScope", "EditorSubsystem::getInEditorScope"),
    "Source/Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h": ("GameInstanceSubsystem::findSubsystem", "GameInstanceSubsystem::getSubsystem"),
}
NAMESPACE_HEAD = re.compile(r"(?:\bnamespace\b[^;{}()]*|extern\s+\"C\"\s*)$")
CLASS_HEAD = re.compile(r"\b(?:class|struct|union)\b[^;{}()]*$")
ENUM_HEAD = re.compile(r"\benum\b[^;{}()]*$")
FUNCTION_HEAD = re.compile(r"(\)|\bconst|\bnoexcept|\boverride|\bfinal|\bmutable|->\s*[\w:<>*&, ]+|\btry)\s*$")
INIT_LIST_HEAD = re.compile(r"\)\s*:\s*[\w:]+\s*[({]")
LEADING_MACRO = re.compile(r"^(?:[A-Z][A-Z0-9_]+\s*\((?:[^()]|\([^()]*\))*\)\s*)+")
LEADING_ATTRIBUTE = re.compile(r"^(?:\[\[[^\[\]]*\]\]\s*)+")  # `[[maybe_unused]] static …` 도 같은 선언이다. 떼지 않으면 `static` · `const` 로 시작하는 꼴만 보는 검사를 비켜 간다
SKIP_HEAD = re.compile(r"^(using|typedef|template|friend|extern|namespace|class|struct|union|enum|return|operator)\b")
CLASS_NAME = re.compile(r"\b(class|struct|union)\s+(?:alignas\s*\([^()]*\)\s*)?((?:\w+\s+)*?)(\w+)\s*(?:final\b)?\s*(?::(?!:)|$)")
ACCESSOR_HEAD = re.compile(r"^(?P<returned>.*[\w>&*\s])\b(?P<name>\w+)\s*\(\s*\)\s*(?:noexcept\b)?\s*$")
ACCESSOR_TEMPLATE = re.compile(r"^template\s*<(?P<parameters>[^<>]*)>\s*(?P<rest>.*)$")
# 단일체 창구의 이름. 상수 값과 공장이 같은 모양인 자리(const 참조 · 포인터)에서만 쓴다
SINGLETON_NAME = re.compile(r"^(?:get|find|instance|shared|global|singleton)$|(?:Instance|Shared|Global|Singleton|Active|Current|Bound|Running|Listening)$")
POINTER_FIND_NAME = re.compile(r"^find$")  # `static T* find()` 는 정적 등록 칸(I…Hook)의 찾기와 같은 모양이라 서브시스템만 본다
FACTORY_NAME = re.compile(r"^(?:create|make|acquire|load)")
CONSTANT_NAME = re.compile(r"^(?:none|null|identity|(?:get)?(?:Default|Empty|Builtin|BuiltIn|None|Null|Invalid|Identity)\w*|of)$")  # 자기 형식의 const 참조로 돌려주는 상수 값의 이름
ACCESS_LABEL = re.compile(r"\b(public|private|protected)\s*:(?!:)")
HEADER_SUFFIXES = (".h", ".inl")
WHERE_TEXT = {"function": "함수 정적", "namespace": "이름공간 범위", "class": "클래스 static 데이터 멤버", "deferred": "함수 정적 지연 초기화", "dynamic": "이름공간 범위 · 클래스 정적 멤버 동적 초기화"}


def _flatten_declaration(rest: str) -> str:
    """배열 크기 · 템플릿 인자를 접습니다(그 안의 * · ( 는 이 변수의 것이 아니다)."""
    flat = re.sub(r"\[[^\]]*\]", "[]", " ".join(rest.split()))
    while re.search(r"<[^<>]*>", flat):
        flat = re.sub(r"<[^<>]*>", "T", flat)
    return flat


def _declarator_of(statement: str) -> str:
    """첫 = · { · ( 앞의 선언자 부분입니다."""
    return re.split(r"[=({]", _flatten_declaration(statement), maxsplit=1)[0]


def _declared_name(statement: str) -> str:
    """선언 문장의 변수 이름입니다(선언자의 마지막 식별자)."""
    m = re.search(r"(\w+)(\s*\[\])*\s*$", _declarator_of(statement))
    return m.group(1) if m else ""


def _is_mutable_static(statement: str) -> bool:
    """`static ...` 문장 하나가 가변 정적 변수 선언이면 true 입니다."""
    m = re.match(r"static\s+(.*)", statement, re.S)
    if m is None or statement.startswith(("static_assert", "static_cast")):
        return False
    rest = re.sub(r"^inline\s+", "", " ".join(m.group(1).split()))
    if re.match(r"(constexpr|thread_local|consteval|constinit\s+const)\b", rest):
        return False
    flat = _flatten_declaration(rest)
    first = re.search(r"[=({]", flat)
    if first is not None and first.group(0) == "(":   # 함수 선언(괄호 생성자 변수는 쓰지 않는다 — 중괄호 초기화가 저장소 관례)
        return False
    declarator = flat[:first.start()] if first else flat
    if not re.search(r"[\w>*&]\s+[*&]*\s*\w+(\s*\[\])*\s*$|[*&]\s*\w+(\s*\[\])*\s*$", declarator):  # 형식 + 이름 꼴이 아니다
        return False
    if re.search(r"&\s*\w+\s*$", declarator):          # 참조는 다시 묶을 수 없다
        return False
    if re.search(r"\*\s*const\s+\w+(\s*\[\])*\s*$", declarator):  # T* const x
        return False
    if "*" not in declarator and re.search(r"(^|\s)const(\s|$)", declarator):  # const T x
        return False
    return True


def _brace_body(code: str, start: int) -> str:
    """@p start 의 `{` 부터 짝이 맞는 `}` 까지의 글입니다."""
    depth = 0
    for index in range(start, len(code)):
        depth += {"{": 1, "}": -1}.get(code[index], 0)
        if depth == 0:
            return code[start:index + 1]
    return code[start:]


def _is_deferred_static(statement: str) -> bool:
    """`static const` 값이 호출로 초기화되면 true 입니다(함수 안이면 처음 부르는 스레드가, 이름공간 범위면 동적 초기화가 값을 짓는다). 가변 정적은 `_is_mutable_static` 이 본다."""
    if not re.match(r"static\s+(?:inline\s+)?const\b", statement) or _is_mutable_static(statement):
        return False
    flat = _flatten_declaration(re.sub(r"^static\s+", "", statement))
    first = re.search(r"[=({]", flat)
    if first is None or first.group(0) == "(":
        return False
    initializer = flat[first.end():].lstrip()
    if initializer.startswith("["):  # 람다는 바로 불러야(`}(`) 값을 짓는다. 함수 객체만 두면 상수다
        return re.search(r"\}\s*\(", initializer) is not None
    return "(" in initializer


def _is_dynamic_namespace_constant(statement: str) -> bool:
    """이름공간 범위의 `const T g = f()` 꼴이면 true 입니다. 동적 초기화라 정적 초기화 차례에 다른 TU 의 값이나 설정 파일을 읽는다."""
    s = LEADING_ATTRIBUTE.sub("", LEADING_MACRO.sub("", " ".join(statement.split())))
    if s == "" or SKIP_HEAD.match(s):
        return False
    s = re.sub(r"^(?:(?:static|inline)\s+)+", "", s)
    return _is_deferred_static("static " + s)  # 클래스 정적 멤버의 바깥 정의 `const T C::x = f()` 도 동적 초기화다. 클래스 안 선언은 const 라 거기서는 못 잡는다


def _is_mutable_namespace_variable(statement: str) -> bool:
    """이름공간 범위의 문장 하나가 가변 변수 정의면 true 입니다(`static` 이 없어도 — 익명 이름공간 · 이름 있는 이름공간의 전역)."""
    s = LEADING_ATTRIBUTE.sub("", LEADING_MACRO.sub("", " ".join(statement.split())))
    if s == "" or SKIP_HEAD.match(s) or s.startswith(("static_assert", "static_cast")):
        return False
    s = re.sub(r"^(?:(?:static|inline)\s+)+", "", s)
    if re.search(r"::\s*~?\w+(\s*\[\])*\s*$", _declarator_of(s)):
        return False  # 클래스 정적 멤버의 바깥 정의 — 클래스 안 선언 쪽을 본다
    return _is_mutable_static("static " + s)


def _find_mutable_statics(code: str) -> list[tuple[int, str, str, str]]:
    """가변 정적 저장소 선언을 (줄, 자리, 이름, 문장) 으로 돌려줍니다. 자리는 function · namespace · class 입니다 — @p code 는 주석 · 문자열 · 전처리 줄을 지운 글입니다."""
    stack: list[tuple[str, str]] = []   # (블록 종류, 블록 앞 머리)
    starts: list[int] = []              # 블록 `{` 자리(stack 과 짝)
    head = ""                           # 지금 깊이에서 마지막 ; · 블록 이후 쌓인 글
    found: list[tuple[int, str, str, str]] = []
    last = 0

    def report(where: str, statement: str, offset: int) -> None:
        flat = " ".join(statement.split())
        body = LEADING_MACRO.sub("", flat)
        body = re.sub(r"^(?:(?:static|inline)\s+)+", "", body)
        found.append((get_line_of(code, offset),where, _declared_name(body), flat[:160]))

    for m in re.finditer(r"[{};]", code):
        ch = m.group(0)
        segment = code[last:m.start()]
        head += segment
        in_function = any(category == "function" for category, _ in stack)
        at_scope = not in_function and all(category in ("namespace", "class") for category, _ in stack)
        if in_function:
            statement = LEADING_ATTRIBUTE.sub("", (head if ch == "{" else segment).strip())
            where = ""
            if statement.startswith("static"):
                deferred_text = statement
                if ch == "{":  # `static const T s{ f() }` · 람다 `= []() { … }()` 는 { 뒤를 문장 끝까지 함께 본다
                    body = _brace_body(code, m.start())
                    deferred_text += body + code[m.start() + len(body):].split(";", 1)[0]
                where = "function" if _is_mutable_static(statement) else "deferred" if _is_deferred_static(deferred_text) else ""
            if where:
                offset = m.start() - len(segment) + (len(segment) - len(segment.lstrip()))
                if ch == "{":
                    offset = m.start() - len(head) + (len(head) - len(head.lstrip()))
                report(where, statement, offset)
        elif at_scope and ch == ";":
            body = re.sub(r"^\s*(?:(?:public|private|protected)\s*:\s*)+", "", head)
            statement = body.strip()
            offset = m.start() - len(body) + (len(body) - len(body.lstrip()))
            innermost = stack[-1][0] if stack else "namespace"
            if innermost == "class":
                mm = re.search(r"(?:^|[\s:)])((?:inline\s+)?static\s+.*)$", statement, re.S)
                if mm and _is_mutable_static(re.sub(r"^inline\s+", "", mm.group(1))):
                    report("class", mm.group(1), offset)
                elif mm and _is_deferred_static(re.sub(r"^inline\s+", "", mm.group(1))):  # `inline static const T x = f()`
                    report("dynamic", mm.group(1), offset)
            elif _is_mutable_namespace_variable(statement):
                report("namespace", statement, offset)
            elif innermost == "namespace" and _is_dynamic_namespace_constant(statement):
                report("dynamic", statement, offset)
        if ch == "{":
            pre = head.rstrip()
            tail = pre.split(";")[-1].strip()
            if in_function:
                category = "init" if re.search(r"(=|\breturn|[\w>\]])\s*$", pre) and not FUNCTION_HEAD.search(pre) else "function"
                if re.search(r"\b(if|for|while|switch|do|else|try|catch)\b[^;]*$", pre) or pre.endswith(")") or pre == "":
                    category = "function"
            elif NAMESPACE_HEAD.search(tail):
                category = "namespace"
            elif ENUM_HEAD.search(tail):
                category = "enum"
            elif CLASS_HEAD.search(tail):
                category = "class"
            elif FUNCTION_HEAD.search(pre) or (INIT_LIST_HEAD.search(pre) and pre.endswith(("}", ")"))):
                category = "function"
            else:
                category = "init"
            stack.append((category, head))
            starts.append(m.start())
            head = ""
        elif ch == "}":
            if stack:
                category, before = stack.pop()
                start = starts.pop()
                at_outer = all(outer in ("namespace", "class") for outer, _ in stack)
                if category == "init":
                    head = before + (code[start:m.end()] if at_outer else "{...}")  # 이름공간 범위 `const T g{ f() }` 는 중괄호 안의 호출을 본다
                elif at_outer and re.search(r"=\s*\[[^\]]*\][^=;{}]*$", before):
                    head = before + "{...}"  # 이름공간 범위 람다 초기화 `= []() { … }()` 는 문장을 잇는다
                else:
                    head = ""
            else:
                head = ""
        else:  # ;
            head = ""
        last = m.end()
    return found


def _class_name_of(head: str) -> str:
    """클래스 블록 앞 머리의 형식 이름입니다(템플릿 머리 · 내보내기 매크로 · `final` · 기반은 뺀다)."""
    flat = " ".join(head.split())
    while re.search(r"<[^<>]*>", flat):
        flat = re.sub(r"<[^<>]*>", "", flat)
    m = CLASS_NAME.search(flat.split(";")[-1])
    return m.group(3) if m else ""


def _has_private_default(head: str) -> bool:
    """클래스 블록의 기본 접근 구역이 private 이면(`class`) true 입니다."""
    flat = " ".join(head.split())
    while re.search(r"<[^<>]*>", flat):
        flat = re.sub(r"<[^<>]*>", "", flat)
    m = CLASS_NAME.search(flat.split(";")[-1])
    return m is not None and m.group(1) == "class"


def _classify_accessor(statement: str, owner: str) -> tuple[str, str]:
    """인자 없는 선언 · 정의 머리 @p statement 가 단일체 창구면 (모양, 함수 이름), 아니면 빈 글 둘입니다. 모양은 own · own-const · keyed · foreign 입니다. @p owner 는 감싼 형식의 이름(이름공간이면 빈 글)."""
    none = ("", "")
    m = ACCESSOR_HEAD.match(re.sub(r"\[\[[^\[\]]*\]\]", " ", " ".join(statement.split())))
    if m is None:
        return none
    name, returned = m.group("name"), " ".join(m.group("returned").split())
    list_parameter: list[str] = []
    template = ACCESSOR_TEMPLATE.match(returned)
    if template is not None:
        list_parameter = re.findall(r"\b(?:typename|class)\s+(\w+)", template.group("parameters"))
        returned = template.group("rest")
    if "=" in returned:
        return none
    is_static = re.search(r"\bstatic\b", returned) is not None
    is_constexpr = re.search(r"\bconstexpr\b", returned) is not None
    returned = re.sub(r"\b(?:static|inline|constexpr|[A-Z][A-Z0-9_]*_(?:API|INLINE))\b", " ", returned)
    returned = re.sub(r"\s*([&*<>])\s*", r"\1", " ".join(returned.split()))
    if owner != "" and not is_static:
        return none
    if FACTORY_NAME.search(name) is None and any(re.search(rf"\b{parameter}\b.*[&*]$", returned) for parameter in list_parameter):
        return "keyed", name
    if owner == "":
        return none
    own = rf"(?:\w+::)*{owner}(?:<[^&*]*>)?"
    if re.fullmatch(rf"{own}&", returned):
        return "own", name
    if re.fullmatch(rf"const {own}&", returned):
        return ("own-const", name) if CONSTANT_NAME.search(name) is None else none
    if re.fullmatch(rf"(?:const )?{own}\*|(?:\w+::)*(?:unique|shared|weak)_ptr<(?:const )?{own}>", returned) and FACTORY_NAME.search(name) is None:
        if owner.endswith("Subsystem") or (SINGLETON_NAME.search(name) and POINTER_FIND_NAME.search(name) is None):
            return "own", name
        return none
    # 남의 형식을 돌려주는 창구. 글 · 바이트 포인터는 상수 값이다
    if not is_constexpr and SINGLETON_NAME.search(name) and POINTER_FIND_NAME.search(name) is None and re.search(r"(?:[&*]|_ptr<.*>)$", returned) and re.search(r"\b(?:utf8|char|void|byte)\*$", returned) is None:
        return "foreign", name
    return none


def _find_static_accessors(code: str) -> list[tuple[int, str, str, str]]:
    """단일체 창구인 정적 접근자를 (줄, 모양, `형식::함수`, 문장) 으로 돌려줍니다. 함수 몸 안은 보지 않습니다 — @p code 는 주석 · 문자열 · 전처리 줄을 지운 글입니다."""
    stack: list[tuple[str, str, bool]] = []   # (블록 종류, 형식 이름, 지금 접근 구역이 public 인가)
    found: list[tuple[int, str, str, str]] = []
    last = 0
    for m in re.finditer(r"[{};]", code):
        ch = m.group(0)
        segment = code[last:m.start()]
        last = m.end()
        list_label = ACCESS_LABEL.findall(segment) if stack and stack[-1][0] == "class" else []
        if list_label:
            stack[-1] = (*stack[-1][:2], list_label[-1] == "public")
        if ch == "}":
            if stack:
                stack.pop()
            continue
        if any(category == "other" for category, _, _ in stack):
            if ch == "{":
                stack.append(("other", "", True))
            continue
        statement = re.sub(r"^\s*(?:(?:public|private|protected)\s*:\s*)+", "", segment).strip()
        owner = stack[-1][1] if stack else ""
        shape, name = _classify_accessor(statement, owner)
        if shape != "" and (shape != "foreign" or all(is_public for _, _, is_public in stack)):
            offset = m.start() - len(segment) + segment.rfind(name)
            found.append((get_line_of(code, offset), shape, f"{owner}::{name}" if owner else name, " ".join(statement.split())[:160]))
        if ch == "{":
            if NAMESPACE_HEAD.search(statement):
                stack.append(("namespace", "", True))
            elif CLASS_HEAD.search(statement) and not ENUM_HEAD.search(statement) and _class_name_of(statement):
                stack.append(("class", _class_name_of(statement), not _has_private_default(statement)))
            else:
                stack.append(("other", "", True))
    return found


def _drop_lookup_definitions(path: str, list_accessor: list[tuple[int, str, str, str]]) -> list[tuple[int, str, str, str]]:
    """찾기 창구의 정의(`SERVICE_LOOKUP_DEFINITIONS`)를 이름마다 처음 하나만 뺍니다. 정의가 없는 이름은 `lookup` 으로 돌려줍니다."""
    list_missing = list(SERVICE_LOOKUP_DEFINITIONS.get(path, ()))
    list_kept: list[tuple[int, str, str, str]] = []
    for accessor in list_accessor:
        _, shape, name, _ = accessor
        if shape == "keyed" and name in list_missing:
            list_missing.remove(name)
        else:
            list_kept.append(accessor)
    return list_kept + [(1, "lookup", name, "") for name in list_missing]


def _find_macro_statics(text: str) -> list[int]:
    """매크로 본문이 함수 정적 가변 변수를 두는 줄."""
    return [get_line_of(text, m.start()) for m in re.finditer(r"(?m)^[ \t]*#\s*define\b(?:.*\\\n)*.*", text)
            if re.search(r"\bstatic\b(?!_assert|_cast)\s+(?!constexpr|const\b|inline\b)[\w:<>]+[^;\\]*\bs_\w+", m.group(0)) and "{" in m.group(0) and re.search(r"\)\s*\\?\s*\{", m.group(0))]


def _find_mutable_static_problems(found: Mapping[str, list[tuple[int, str, str, str]]], table: ExceptionTable, whole_repo: bool) -> list[Problem]:
    """찾은 정적 저장소 · 접근자 가운데 예외 표에 없는 것과 낡은 예외 줄입니다."""
    list_problem: list[Problem] = []
    for path, list_static in found.items():
        for line, where, name, statement in list_static:
            if where == "macro":
                list_problem.append(Problem("매크로 본문의 함수 정적 가변 변수 — 정적 등록은 공통 틀 매크로(SW_DEFINE_REGISTRY · SW_DEFINE_SUBSCRIPTION_TARGET)를 감싼다", path, line))
            elif where == "lookup":
                list_problem.append(Problem(f"찾기 창구 `{name}` 의 정의가 없다 — 옮기거나 지웠으면 code_patterns.py 의 SERVICE_LOOKUP_DEFINITIONS 를 함께 고친다", path, line))
            elif where == "accessor":
                if not table.allows("_staticAccessors", f"{path}|{name}"):
                    list_problem.append(Problem(f"단일체 창구 `{statement}` — 값은 주인(패널 · 도구 · 서브시스템 · 컨텍스트)의 멤버로 두고 참조로 넘긴다. 범위가 소유한 서비스는 getSubsystem<T>() · "
                                                f"findSubsystem<T>()(에디터 View 는 findInEditorScope<T>())로 찾는다. 정말 프로세스 바닥이면 {table.hint('_staticAccessors')}", path, line))
            elif where in ("deferred", "dynamic") and not table.allows("_statics", f"{path}|{name}"):
                when = "처음 부르는 스레드가" if where == "deferred" else "정적 초기화 차례(main 전, TU 순서 없음)에"
                list_problem.append(Problem(f"{WHERE_TEXT[where]} `{statement}` — {when} 값을 읽는다(설정 파일이면 렌더 스레드 · 워커가 디스크를 읽고, 엔진을 다시 세워도 옛 값이 남는다). "
                                            f"엔진 기본값은 EngineDefaultSettings, 기동 전 · 도구 값은 호스트의 초기화 단계가 읽어 주인(서비스 · 서브시스템)이 쥔다. 상수 표 · OS 함수 찾기면 {table.hint('_statics')}", path, line))
            elif where not in ("deferred", "dynamic") and not table.allows("_statics", f"{path}|{name}"):
                list_problem.append(Problem(f"{WHERE_TEXT[where]} 가변 변수 `{statement}` — 주인 객체(서비스 · 매니저 · 디바이스 · 레지스트리)의 멤버로, 정적 등록이면 SW_DEFINE_REGISTRY · SW_DEFINE_SUBSCRIPTION_TARGET 으로, 정말 프로세스 바닥이면 {table.hint('_statics')}", path, line))
    return list_problem + table.list_problems(whole_repo)


class MutableStaticsPart(RulePart):
    key = "mutableStatics"

    roots = (SOURCE_ROOT,)
    suffixes = ENGINE_CPP_SUFFIXES
    skip_parts = SKIP_THIRD_PARTY
    skip_tests = True

    def inspect(self, file: SourceFile) -> list[tuple[int, str, str, str]]:
        list_macro = [] if file.path in MACRO_ALLOWED_FILES else _find_macro_statics(file.text)
        list_accessor = [(line, "lookup" if shape == "lookup" else "accessor", name, statement)
                         for line, shape, name, statement in _drop_lookup_definitions(file.path, _find_static_accessors(file.code))
                         if shape not in ("own-const", "foreign") or file.path.endswith(HEADER_SUFFIXES)]  # `.cpp` 안의 const 표(이름 해시 묶음)는 그 파일 밖에서 보이지 않는다
        return _find_mutable_statics(file.code) + list_accessor + [(line, "macro", "", "") for line in list_macro]

    def evaluate(self, scope: LintScope, found: Mapping[str, list[tuple[int, str, str, str]]]) -> list[Problem]:
        table = self.load_exceptions("_statics", "_staticAccessors")
        list_gone = [path for path in SERVICE_LOOKUP_DEFINITIONS if not (get_project_root() / path).is_file()] if scope.whole_repo else []
        return _find_mutable_static_problems(found, table, scope.whole_repo) + [Problem("찾기 창구 헤더가 없다 — code_patterns.py 의 SERVICE_LOOKUP_DEFINITIONS 를 함께 고친다", path, 1) for path in list_gone]

    def self_check(self) -> None:
        def statics(code: str) -> list[str]:
            return [s for _, where, _, s in _find_mutable_statics(strip_code(code)) if where == "function"]

        def scoped(code: str) -> list[tuple[str, str]]:
            return [(where, name) for _, where, name, _ in _find_mutable_statics(strip_code(code)) if where != "function"]

        assert statics("int f() { static int s_x = 0; return ++s_x; }") == ["static int s_x = 0"]
        assert statics("int f() { static const int s_x = 3; return s_x; }") == []
        assert statics("int f() { static constexpr int kX = 3; return kX; }") == []
        assert statics("int f() { static const char* s_p = \"a\"; return 0; }") == ["static const char* s_p = \" \""]
        assert statics("int f() { static const char* const s_p = nullptr; return 0; }") == []
        assert statics("T& f() { static T& s_r = g(); return s_r; }") == []
        assert statics("void f() { static thread_local int t_x; }") == []
        assert statics("A::A() : _a{ 0 }, _b{} { static uint64 s_next = 1; _a = s_next++; }") == ["static uint64 s_next = 1"]
        assert statics("void f() { if ( x ) { static Registry s_registry{ 1 }; } }") == ["static Registry s_registry"]
        assert statics("void f() { struct L { static void g() { } }; }") == []
        assert statics("void f() { auto l = []() { static int s_y; }; }") == ["static int s_y"]
        assert statics("void f() { static const T* const s_arr[static_cast<uint32>( E::Count )] = { a }; }") == []
        assert statics("void f() { static const vector<T*> s_empty; }") == []
        assert statics("void f() { static_assert( true ); int x = static_cast<int>( 1.0 ); }") == []
        assert statics("#define M() static int s_hidden;\nvoid f() {}") == []
        assert statics("void f() { [[maybe_unused]] static int s_x = 0; }") == ["static int s_x = 0"]
        # 함수 정적 지연 초기화(const 지만 처음 부르는 스레드가 호출로 짓는다)
        def deferred(code: str) -> list[str]:
            return [name for _, where, name, _ in _find_mutable_statics(strip_code(code)) if where == "deferred"]

        assert deferred("const T& f() { static const T s_rules = load(); return s_rules; }") == ["s_rules"]
        assert deferred("const T& f() { static const T s_table = []() { T t; return t; }(); return s_table; }") == ["s_table"]
        assert deferred("void f() { static const T s_x{ make( 1 ) }; }") == ["s_x"]
        assert deferred("void f() { static const auto& s_r = get(); }") == ["s_r"]
        assert deferred("void f() { static const int s_x = 3; static const T s_y{ 1, 2 }; static constexpr int kZ = g(); }") == []
        assert deferred("struct A { static const T& get( int x ); };") == []
        assert deferred("void f() { static const auto s_f = []( int x ) { return g( x ); }; }") == []
        assert deferred("void f() { [[maybe_unused]] static const bool s_b = []() { return true; }(); }") == ["s_b"]
        # 이름공간 범위 동적 초기화(`const T g = f()` — 정적 초기화 차례에 값을 짓는다)
        def dynamic(code: str) -> list[str]:
            return [name for _, where, name, _ in _find_mutable_statics(strip_code(code)) if where == "dynamic"]

        assert dynamic("namespace n { const T g_rules = load(); }") == ["g_rules"]
        assert dynamic("namespace { const T kTable{ make( 1 ) }; static const auto& s_r = get(); }") == ["kTable", "s_r"]
        assert dynamic("namespace n { const T g_t = []() { T t; t.f(); return t; }(); int h(); }") == ["g_t"]
        assert dynamic("namespace n { const int kA = 1; const T kB{ 1, 2 }; constexpr T kC = make(); const auto kF = []() { return g(); }; }") == []
        assert dynamic("extern const T g_x; namespace n { struct S { static const T& get(); }; }") == []
        # 클래스 정적 멤버의 바깥 정의 · 클래스 안 inline static const
        assert dynamic("const T A::s_member = load(); namespace n { const T B::kTable{ make( 1 ) }; }") == ["s_member", "kTable"]
        assert dynamic("struct A { inline static const T s_rules = load(); static inline const T s_t = []() { return T{}; }(); };") == ["s_rules", "s_t"]
        assert dynamic("const int A::kX = 3; constexpr T A::kY = make(); const T A::kZ{ 1, 2 }; int A::s_n = f();") == []
        assert dynamic("struct A { inline static const int kX = 3; static const int kY; static constexpr T kZ = make(); inline static const T kW{ 1 }; };") == []
        assert dynamic("void f() { const T x = load(); }") == []
        assert dynamic("namespace n { [[maybe_unused]] const bool g_b = []() { return true; }(); }") == ["g_b"]
        # 이름공간 범위 · 클래스 정적 데이터 멤버
        assert scoped("namespace n { static int s_file = 0; }") == [("namespace", "s_file")]
        assert scoped("namespace { atomic<uint64> s_next{ 1 }; }") == [("namespace", "s_next")]
        assert scoped("namespace n { int g_count; vector<int> g_list; }") == [("namespace", "g_count"), ("namespace", "g_list")]
        assert scoped("namespace n { const int kA = 1; constexpr int kB = 2; extern int g_x; inline constexpr int kC = 3; const char* const kP = nullptr; }") == []
        assert scoped("namespace n { void f( int a ); int g(); using X = int; template<typename T> T h(); }") == []
        assert scoped("namespace n { class A; enum class E { A, B }; struct S { int _x; }; }") == []
        assert scoped("struct A { static int s_member; static const int kX; static constexpr int kY = 1; static void f() noexcept; static T* g( int x ); int _n; };") == [("class", "s_member")]
        assert scoped("class A { public: inline static atomic<int*> s_p{ nullptr }; };") == [("class", "s_p")]
        assert scoped("int A::s_member = 0;") == []
        assert scoped("namespace n { SW_DECLARE_THING( X ); thread_local int t_x; int& r = g(); }") == []
        assert scoped("namespace n { const char* s_name = nullptr; }") == [("namespace", "s_name")]
        assert scoped("namespace n { T s_table[] = { 1, 2 }; }") == [("namespace", "s_table")]
        # 단일체 창구(정적 접근자)
        def accessors(code: str) -> list[tuple[str, str]]:
            return [(shape, name) for _, shape, name, _ in _find_static_accessors(strip_code(code))]

        assert accessors("namespace n { class SW_API A final : public B { public: static A& get(); }; }") == [("own", "A::get")]
        assert accessors("struct A { [[nodiscard]] static A& anything() { return g(); } };") == [("own", "A::anything")]
        assert accessors("template <typename T> class A { static A& instance(); static A<T>& shared() noexcept; };") == [("own", "A::instance"), ("own", "A::shared")]
        assert accessors("struct A { static const A& get(); static const A& gather(); static const A& getDefault(); static const A& none(); };") == [("own-const", "A::get"), ("own-const", "A::gather")]
        assert accessors("struct A { static A* getInstance(); static unique_ptr<A> create(); static shared_ptr<A> shared(); static A* find(); static A* parse(); };") == [("own", "A::getInstance"), ("own", "A::shared")]
        assert accessors("struct ASubsystem { static ASubsystem* find(); static unique_ptr<ASubsystem> createNull(); };") == [("own", "ASubsystem::find")]
        assert accessors("struct A { A& get(); static A& at( int i ); static B& getB(); static List<const A>& getEntries(); A& operator=( const A& ) = delete; static A f(); };") == []
        assert accessors("namespace n { template <typename TState> TState& getEditorState() { return g<TState>(); } }") == [("keyed", "getEditorState")]
        assert accessors("struct W { template <typename T, bool bOpen = true> static const T* findPanel(); };") == [("keyed", "W::findPanel")]
        assert accessors("struct L { template <class T> static T* find(); template <class T> T& get() const; template <class T> static T* create(); };") == [("keyed", "L::find")]
        assert accessors("template <typename T> const W<T>& getScope(); struct L { template <typename T> static W<T>* findScope(); };") == [("keyed", "getScope"), ("keyed", "L::findScope")]
        # 남의 형식을 돌려주는 창구 · 접근 구역
        assert accessors("struct A { static const B& get(); static B* findActive(); static shared_ptr<const B> getShared(); };") == [("foreign", "A::get"), ("foreign", "A::findActive"), ("foreign", "A::getShared")]
        assert accessors("struct A { static B* find(); static B getCurrent(); static const utf8* getActive(); static constexpr const B& get(); static const vector<B>& getEntries(); };") == []
        assert accessors("class A { static A& get(); public: static A& shared(); protected: static const B& getCurrent(); };") == [("own", "A::get"), ("own", "A::shared")]
        assert accessors("class A { struct B { static X& get(); }; public: struct C { static X& get(); }; };") == [("foreign", "C::get")]
        assert accessors("template <typename T, bool bOpen = true> T parse(); template <typename T> vector<T>& f( int a ); void g() { struct A { static A& get(); }; }") == []
        table = ExceptionTable.make("code-patterns", _statics={}, _staticAccessors={"Source/A.h|A::get": "까닭"})
        problems = _find_mutable_static_problems({"Source/A.h": [(1, "accessor", "A::get", "static A& get()")], "Source/B.h": [(2, "accessor", "B::get", "static B& get()")]}, table, whole_repo=True)
        assert len(problems) == 1 and (problems[0].path, problems[0].line) == ("Source/B.h", 2) and problems[0].message.startswith("단일체 창구")

        # 찾기 창구의 정의 자리: 그 헤더에서 범위 형식의 정적 함수 템플릿 하나씩만 지나간다
        def filtered(path: str, code: str) -> list[tuple[str, str]]:
            return [(shape, name) for _, shape, name, _ in _drop_lookup_definitions(path, _find_static_accessors(strip_code(code)))]

        lookup_header = "Source/Game/Framework/Runtime/Base/Subsystem/GameInstanceSubsystem.h"
        lookup_pair = "template <class T> static T* findSubsystem() { return g<T>(); } template <class T> static T& getSubsystem() { return *g<T>(); }"
        lookup_owner = f"class GameInstanceSubsystem {{ public: {lookup_pair} }};"
        assert filtered(lookup_header, lookup_owner) == []
        assert filtered("Source/Engine/Base/Other.h", lookup_owner) == [("keyed", "GameInstanceSubsystem::findSubsystem"), ("keyed", "GameInstanceSubsystem::getSubsystem")]
        assert filtered(lookup_header, f"{lookup_owner} struct A {{ template <class T> static T* findSubsystem(); static A& get(); }}; template <class T> T& getSubsystem();") == [
            ("keyed", "A::findSubsystem"), ("own", "A::get"), ("keyed", "getSubsystem")]
        assert filtered(lookup_header, "class GameInstanceSubsystem { public: template <class T> static T* findSubsystem(); };") == [("lookup", "GameInstanceSubsystem::getSubsystem")]
        problems = _find_mutable_static_problems({lookup_header: [(1, "lookup", "GameInstanceSubsystem::getSubsystem", "")]}, ExceptionTable.make("code-patterns", _statics={}, _staticAccessors={}), whole_repo=False)
        assert len(problems) == 1 and "정의가 없다" in str(problems[0])


# ------------------------------------------------------------------------------
# 엔진 스레드 형식(`sw::thread` · `DedicatedWorker`)을 거치지 않고 표준 · OS 함수로 스레드를 바로 만드는 파일을 허용 목록(`Scripts/lint/tables/CodePatterns.json` 의 `_owners`)과 맞춘다.
#
# 왜 린트인가. 엔진 스레드를 누가 만드는지는 형식이 막는다 — `sw::thread` 생성자와 `DedicatedWorker::start` 는 열쇠(`ThreadCreationKey`,
# `Core/Concurrency/thread.h`)를 받고 열쇠는 그 헤더의 친구(주인)만 만든다. 남은 틈은 표준 · OS 이름(`std::thread` · `std::async` · `CreateThread` ·
# `pthread_create`)이다 — 우리가 정의하지 않은 이름이라 형식으로 막을 수 없고, 모든 TU 가 거치는 `PlatformOSHeaders.h` 에서 `#pragma GCC poison` 으로 막으면
# 뒤에 오는 표준 헤더(`<thread>` 의 gthr)까지 멈춘다. 그래서 이 모양만 목록과 맞춘다.
#
# - 모양: `std::thread`(형식으로 쓰는 곳 — `std::thread::id` 는 아니다) · `std::jthread` · `std::async` · `CreateThread` · `_beginthreadex` · `pthread_create`. 주석 · 문자열은 보지 않는다.
# - 목록의 키는 확장자 없는 경로(`.h` · `.cpp` 둘 다 맞는다)다. 까닭 빈 줄 · 더는 그 모양을 쓰지 않는 줄은 표 형식(`lint_rule.ExceptionTable`)이 낸다.
# - 테스트(`is_test_path`)는 경합을 일부러 만들므로 보지 않는다.
#
# `py -3 -m Scripts lint code-patterns [--self-check]` 로 돌리고, 커밋 훅이 돌린다.
# ------------------------------------------------------------------------------
THREAD_SHAPE = re.compile(r"\bstd::thread\b(?!\s*::)|\bstd::jthread\b|\bstd::async\s*\(|\bCreateThread\s*\(|\b_beginthreadex\s*\(|\bpthread_create\s*\(")
PREFILTER = ("std::thread", "std::jthread", "std::async", "CreateThread", "_beginthreadex", "pthread_create")


def _find_thread_lines(file: SourceFile) -> list[int]:
    """스레드를 만드는 모양이 있는 줄 번호(1 부터). 주석 · 문자열은 뺀다."""
    if not any(word in file.text for word in PREFILTER):
        return []
    return [index + 1 for index, line in enumerate(file.code.split("\n")) if THREAD_SHAPE.search(line)]


def _to_owner_key(relative: str) -> str:
    """`Source/<폴더>/<이름>.cpp` → `Source/<폴더>/<이름>` — 목록은 헤더와 본문을 한 주인으로 본다."""
    return relative.rsplit(".", 1)[0]


def _find_thread_owner_problems(found: Mapping[str, list[int]], table: ExceptionTable, whole_repo: bool = True) -> list[Problem]:
    list_problem = [Problem("표준 · OS 함수로 스레드를 바로 만든다 — 계산 · 짧은 IO 는 `EngineThreadAccess::parallelFor` · 태스크 · 스테이지로,"
                            f" OS 를 막고 기다려야 하면 `sw::thread`(주인은 `ThreadCreationKey` 의 친구)로 만든다(그래도 표준 형식이 꼭 있어야 하면 {table.hint('_owners')})", path, list_line[0])
                    for path, list_line in found.items() if not table.allows("_owners", _to_owner_key(path))]
    return list_problem + table.list_problems(whole_repo)


class ThreadOwnersPart(RulePart):
    key = "threadOwners"

    roots = (SOURCE_ROOT,)
    suffixes = CPP_PAIR_SUFFIXES
    skip_tests = True

    def inspect(self, file: SourceFile) -> list[int]:
        return _find_thread_lines(file)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[int]]) -> list[Problem]:
        return _find_thread_owner_problems(found, self.load_exceptions("_owners"), scope.whole_repo)

    def self_check(self) -> None:
        def find_case_problems(path: str, text: str, *list_owner: str) -> list[Problem]:
            list_line = _find_thread_lines(SourceFile(path, text))
            return _find_thread_owner_problems({path: list_line} if list_line else {}, ExceptionTable.make(self.id, _owners={owner: "까닭" for owner in list_owner}))

        bad = "void A::start()\n{\n    std::thread worker( &A::run, this );\n}\n"
        assert len(find_case_problems("Source/A.cpp", bad)) == 1, "목록 밖 스레드는 잡아야 한다"
        assert find_case_problems("Source/A.cpp", bad, "Source/A") == [], "목록의 주인은 통과해야 한다"
        keyed = "void A::start()\n{\n    _thread = sw::thread( ThreadCreationKey{}, &A::run, this );\n}\n"
        assert find_case_problems("Source/A.cpp", keyed) == [], "엔진 스레드 형식은 열쇠가 막는다(린트가 보지 않는다)"
        raw = "HANDLE h = CreateThread( nullptr, 0, &run, nullptr, 0, nullptr );\n"
        assert len(find_case_problems("Source/A.cpp", raw)) == 1, "OS 함수도 스레드를 만든다"
        identity = "bool A::isOwner() const { return _owner == std::this_thread::get_id(); }\natomic<std::thread::id> _owner;\n"
        assert find_case_problems("Source/A.cpp", identity) == [], "스레드 번호만 쓰는 곳은 스레드를 만들지 않는다"
        comment = "// std::thread( &A::run, this ) 는 쓰지 않는다\nconst char* p = \"std::thread\";\n"
        assert find_case_problems("Source/A.cpp", comment) == [], "주석 · 문자열은 통과해야 한다"
        stale = find_case_problems("Source/A.cpp", "void f();\n", "Source/A")
        assert len(stale) == 1 and "낡은 예외 _owners 'Source/A'" in str(stale[0]), "더는 스레드를 만들지 않는 항목은 낡은 예외다"


# ------------------------------------------------------------------------------
# 플랫폼 `#if` 사슬의 모양을 본다.
#
# 왜 린트인가. 전처리 갈래는 형식으로 막을 수 없다. `#if Windows #else` 는 "Windows 가 아니면 POSIX" 를 가정하고, `#if Windows #elif Linux` 뒤에 `#else` 가 없으면 새 플랫폼에서 몸이 조용히
# 비어, 새 플랫폼이 컴파일은 되고 틀린 가지를 타며 찾는 길이 런타임 실패뿐이다(2026-11-07 조사 — 92 + 24 곳). 언리얼 `PLATFORM_*` 처럼 빠진 플랫폼은 컴파일 오류로 낸다.
#
# 규칙:
# 1. 첫 조건이 플랫폼 매크로뿐인 사슬에 갈래가 둘 이상이면 끝은 `#else` + `#error` 다. 몸이 하나뿐인 `#if`(한 플랫폼만의 include · 파일 전체 가드)는 괜찮다.
# 2. `!defined( SW_PLATFORM_* )` 를 쓰지 않는다. 부정은 새 플랫폼까지 삼킨다. Windows 가 아닌 곳은 `SW_PLATFORM_POSIX` 다.
#
# 첫 조건에 다른 매크로가 섞인 사슬(`SW_PLATFORM_LINUX && SW_WITH_WAYLAND`, 내장 함수 고르기)은 기능 검사라 보지 않는다.
# 예외는 `Scripts/lint/tables/CodePatterns.json` 에 이유와 함께 적는다(데스크톱 전용 폴더 · 플랫폼 폴더 · 매크로 검사 파일).
#
# CMake(`*.cmake` · `CMakeLists.txt`, ThirdParty 제외)도 같은 규칙이다 — `if(WIN32) … else()` 의 `else()` 가 몸을 가지면 Android · Emscripten 이 Linux 가지를
# 조용히 탄다. 플랫폼 검사(`WIN32` · `UNIX` · `CMAKE_SYSTEM_NAME STREQUAL` · `SW_PLATFORM_NAME STREQUAL` · 호스트 `CMAKE_HOST_*`)만으로 된 첫 조건의
# 사슬은 `else()` + `sw_log(<단계> FATAL_ERROR …)` 로 끝나고, 부정(`NOT WIN32`)만으로 된 조건은 `return()` · `FATAL_ERROR` 만 거는 가드일 때만 쓴다.
# POSIX 계열은 `UNIX` · `CMAKE_HOST_UNIX` 로 이름을 적는다. 다른 변수가 섞인 조건(`WIN32 AND NOT SW_SHIPPING_BUILD`)은 기능 검사라 보지 않는다.
#
# 스크립트(`Scripts/**.py` · `.claude/hooks/*.py`)는 git 을 `common/git.py` 입구로만 띄운다(물려받은
# 저장소 환경 변수를 뺀다). 셸(`Scripts/**.sh`)과 CMake 는 git 을 띄우지 않는다(`execute_process` · `find_package(Git)` — 파이썬 단계로).
# 스크립트는 호스트 OS 를 `common/host_platform.py` 의 표에서만 읽는다 — `sys.platform` · `os.name` · `platform.system()` 을
# 다른 곳에서 물으면 `else` 가 "Windows 아니면 Linux" 가 된다. 표는 모르는 호스트에서 들여올 때 멈춘다.
# `Scripts/**.py` 는 자식 프로세스를 `common/run_process.py`(run_process · spawn_process)로만 띄운다(`docs/agents/CppStyle.md` Existing facilities 의 Python `subprocess`).
# 곳마다 `subprocess.run` 을 부르면 출력을 시스템 코드 페이지로 읽고, 실행 파일이 없을 때 곳마다 다르게 죽는다. 입구 구현과 Scripts 를 들여올 수 없는 글은
# `Scripts/lint/tables/CodePatterns.json` 의 `_processEntrance`(경로 → 까닭)다. `.claude/hooks/` 는 Scripts 를 들여오지 않는 따로 된 프로그램이라 보지 않는다.
#
# `py -3 -m Scripts lint code-patterns [--self-check]` 로 돌리고, 커밋 훅이 돌린다.
# ------------------------------------------------------------------------------
DIRECTIVE = re.compile(r"^\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)$")
PLATFORM_ONLY = re.compile(r"^!?defined\( SW_PLATFORM_\w+ \)(?: \|\| !?defined\( SW_PLATFORM_\w+ \))*$")
NEGATED = re.compile(r"!\s*defined\(\s*SW_PLATFORM_\w+\s*\)")


def _find_platform_chain_problems(path: str, text: str) -> list[Problem]:
    """글 하나의 사슬 모양 위반을 돌려준다."""
    list_problem: list[Problem] = []
    lines = text.split("\n")
    stack: list[list[tuple[str, str, int]]] = []
    for line_number, line in enumerate(lines, 1):
        match = DIRECTIVE.match(line)
        if match is None:
            continue
        keyword = match.group(1)
        condition = match.group(2).split("//")[0].strip()
        # `#ifdef X` · `#ifndef X` 는 `#if defined( X )` · `#if !defined( X )` 와 같은 사슬이다 — 맨 이름 그대로 두면 두 규칙 모두 빠져나간다
        if keyword in ("ifdef", "ifndef"):
            condition = f"{'!' if keyword == 'ifndef' else ''}defined( {condition} )"
        if keyword in ("if", "ifdef", "ifndef", "elif") and NEGATED.search(condition):
            list_problem.append(Problem("`!defined( SW_PLATFORM_* )` 는 새 플랫폼까지 삼킨다 — SW_PLATFORM_POSIX 나 플랫폼을 이름으로 적는다", path, line_number))
        if keyword in ("if", "ifdef", "ifndef"):
            stack.append([(keyword, condition, line_number)])
        elif keyword in ("elif", "else"):
            if stack:
                stack[-1].append((keyword, condition, line_number))
        elif stack:
            chain = stack.pop()
            if len(chain) < 2 or PLATFORM_ONLY.match(chain[0][1]) is None:
                continue
            last = chain[-1]
            if last[0] != "else":
                list_problem.append(Problem("플랫폼 사슬에 `#else` 가 없어 새 플랫폼에서 몸이 조용히 빈다 — `#else` + `#error` 로 끝낸다", path, chain[0][2]))
            elif not any(body.lstrip().startswith("#error") for body in lines[last[2]:line_number - 1]):
                list_problem.append(Problem("플랫폼 사슬의 `#else` 가 몸을 가진다(남은 플랫폼을 가정한다) — `#elif defined( SW_PLATFORM_POSIX )` 처럼 이름으로 적고 `#else` + `#error` 로 끝낸다", path, last[2]))
    return list_problem


def _is_exempt(path: str, table: ExceptionTable, platform_folders: Sequence[str]) -> bool:
    if table.allows_prefix("_exemptPaths", path):
        return True
    return any(part in platform_folders for part in path.split("/")[:-1])


# 여러 줄에 걸친 `if(` 도 사슬의 짝을 맞추려고 여는 줄만 본다 — 닫는 괄호가 없는 조건은 플랫폼 검사로 읽히지 않아 건너뛴다.
CMAKE_DIRECTIVE = re.compile(r"^\s*(if|elseif|else|endif)\s*\((?:(.*)\)\s*(?:#.*)?$|(.*)$)", re.I)
CMAKE_PLATFORM_ATOM = re.compile(
    r'^(?:NOT\s+)?(?:WIN32|UNIX|APPLE|ANDROID|EMSCRIPTEN|CMAKE_HOST_WIN32|CMAKE_HOST_UNIX|CMAKE_HOST_APPLE'
    r'|(?:CMAKE_SYSTEM_NAME|CMAKE_HOST_SYSTEM_NAME|SW_PLATFORM_NAME)\s+STREQUAL\s+"\w*")$')
CMAKE_GUARD_BODY = re.compile(r"^\s*(?:return\(\)|sw_log\(\s*\w+\s+FATAL_ERROR\b.*|#.*|)\s*$")
CMAKE_FATAL = re.compile(r"^\s*sw_log\(\s*\w+\s+FATAL_ERROR\b")
PYTHON_HOST_QUERY = re.compile(r"\bsys\.platform\b|\bos\.name\b|\bplatform\.system\(\)")
PYTHON_HOST_TABLE = "Scripts/common/host_platform.py"
# git 을 자식 프로세스로 직접 띄우는 줄(리스트 인자 · 셸 글) — 입구 `common/git.py`(run_git · run_git_in_hook_repository · run_git_bytes)만 띄운다.
PYTHON_DIRECT_GIT = re.compile(r"\b(?:subprocess\.(?:run|call|check_call|check_output|Popen)|Popen|shell)\s*\(\s*(?:\[\s*(?:[\"']git[\"']|gitExe\b|resolveGitExecutable\b)|f?[\"'][^\"']*\bgit\s)")
PYTHON_GIT_ENTRANCE = "Scripts/common/git.py"
# 자식 프로세스를 직접 띄우는 줄 — 입구 `common/run_process.py` 만 띄운다(형식 주석 `subprocess.Popen[bytes]` · 상수 `subprocess.PIPE` 는 부르지 않아 빠진다).
PYTHON_DIRECT_PROCESS = re.compile(r"\b(?:subprocess\.(?:run|call|check_call|check_output|Popen|getoutput|getstatusoutput)|os\.(?:system|popen))\s*\(")
PROCESS_PROBLEM = "자식 프로세스를 직접 띄운다"
# 셸: 명령 자리(줄 머리 · `;` `&` `|` `(` `$(` 뒤)의 `git`. 셸은 git 을 띄우지 않는다(파이썬 단계로 옮긴다).
SHELL_DIRECT_GIT = re.compile(r"(?:^|[;&|(]|\$\()\s*(?:command\s+)?git\s")
# CMake: 구성 중 git 을 띄우는 자리(`execute_process` · `add_custom_command` · `add_custom_target` 의 git · GIT_EXECUTABLE, find_package(Git)).
# 지금 CMake 는 git 을 띄우지 않는다 — 필요해지면 환경을 비우는 함수 하나를 cmake 쪽에 두고 이 예외에 그 파일을 적는다.
CMAKE_DIRECT_GIT = re.compile(r"\b(?:execute_process|add_custom_command|add_custom_target)\s*\((?:[^()]|\([^()]*\))*?\b(?:git|GIT_EXECUTABLE)\b|\bfind_package\s*\(\s*Git\b", re.I | re.S)
GIT_HINT = "물려받은 GIT_DIR · GIT_INDEX_FILE 을 빼는 입구를 거친다 — 커밋 훅이 넘긴 환경을 물려받으면 다른 저장소를 가리킨 git 이 훅의 저장소를 건드린다"


def _is_cmake_platform_only(condition: str) -> bool:
    """`OR` 로 이은 원자가 모두 플랫폼 검사면 True 다(다른 변수가 섞이면 기능 검사라 보지 않는다)."""
    list_atom = [atom.strip() for atom in re.split(r"\s+OR\s+", condition.strip())]
    return bool(list_atom) and all(CMAKE_PLATFORM_ATOM.match(atom) for atom in list_atom)


def _find_cmake_problems_in_text(path: str, text: str) -> list[Problem]:
    """CMake 글 하나의 플랫폼 사슬 위반을 돌려준다."""
    list_problem: list[Problem] = []
    lines = text.split("\n")
    stack: list[list[tuple[str, str, int]]] = []
    for line_number, line in enumerate(lines, 1):
        match = CMAKE_DIRECTIVE.match(line)
        if match is None:
            continue
        keyword = match.group(1).lower()
        condition = match.group(2) if match.group(2) is not None else f"<multi-line> {match.group(3)}"
        if keyword == "if":
            stack.append([(keyword, condition, line_number)])
        elif keyword in ("elseif", "else"):
            if stack:
                stack[-1].append((keyword, condition, line_number))
        elif stack:
            chain = stack.pop()
            first = chain[0]
            if not _is_cmake_platform_only(first[1]):
                continue
            if first[1].strip().startswith("NOT") and len(chain) == 1:
                if not all(CMAKE_GUARD_BODY.match(body) for body in lines[first[2]:line_number - 1]):
                    list_problem.append(Problem("플랫폼 부정(`if(NOT WIN32)`)이 몸을 가진다(남은 플랫폼을 가정한다) — 플랫폼을 이름으로 적고 `else()` + `sw_log(<단계> FATAL_ERROR …)` 로 끝낸다", path, first[2]))
                continue
            if len(chain) < 2:
                continue
            last = chain[-1]
            if last[0] != "else":
                list_problem.append(Problem("플랫폼 사슬에 `else()` 가 없어 새 플랫폼에서 몸이 조용히 빈다 — `else()` + `sw_log(<단계> FATAL_ERROR …)` 로 끝낸다", path, first[2]))
            elif not any(CMAKE_FATAL.match(body) for body in lines[last[2]:line_number - 1]):
                list_problem.append(Problem("플랫폼 사슬의 `else()` 가 몸을 가진다(남은 플랫폼을 가정한다) — `elseif(UNIX)` 처럼 이름으로 적고 `else()` + `sw_log(<단계> FATAL_ERROR …)` 로 끝낸다", path, last[2]))
    return list_problem


def _find_python_problems_in_text(path: str, text: str) -> list[Problem]:
    """스크립트 하나가 호스트 OS 를 표 밖에서 묻는 줄을 돌려준다."""
    if path == "Scripts/lint/rules/code_patterns.py":   # 이 린트(질의 낱말을 글로 든다)
        return []
    list_problem: list[Problem] = []
    for line_number, line in enumerate(text.split("\n"), 1):
        code = line.split("#")[0]
        if path != PYTHON_HOST_TABLE and PYTHON_HOST_QUERY.search(code):
            list_problem.append(Problem("호스트 OS 를 직접 묻는다 — `common/host_platform.py`(isWindowsHost · kHost · executableName)를 쓴다", path, line_number))
        if path != PYTHON_GIT_ENTRANCE and PYTHON_DIRECT_GIT.search(code):
            list_problem.append(Problem("git 을 직접 띄운다 — `common/git.py` 의 runGit(물려받은 GIT_DIR · GIT_INDEX_FILE 을 뺀다)을 쓴다. 커밋 훅이 넘긴"
                               " 환경을 물려받으면 다른 저장소를 가리킨 명령이 훅의 저장소를 건드린다", path, line_number))
        elif path.startswith("Scripts/") and PYTHON_DIRECT_PROCESS.search(code):
            list_problem.append(Problem(f"{PROCESS_PROBLEM} — `common/run_process.py` 의 run_process(기다림) · spawn_process(기다리지 않음)를 쓴다(UTF-8 출력,"
                               " 못 띄움을 결과 칸으로). 입구 구현이면 Scripts/lint/tables/CodePatterns.json 의 _processEntrance 에 까닭과 함께 적는다", path, line_number))
    return list_problem


def _is_build_file(path: str) -> bool:
    """CMake · 스크립트 파일(뿌리 CMakeLists.txt, cmake/*.cmake, Source 의 CMakeLists.txt, Scripts 와 그 테스트의 .py · .sh, .claude/hooks 의 .py)."""
    return (path == "CMakeLists.txt" or (path.startswith("cmake/") and path.endswith(".cmake"))
            or (path.startswith(CODE_ROOTS) and path.endswith("/CMakeLists.txt"))
            or (path.startswith(("Scripts/", ".claude/hooks/")) and path.endswith(".py") and "/__pycache__/" not in path)
            or (path.startswith("Scripts/") and path.endswith(".sh")))


def _find_shell_problems_in_text(path: str, text: str) -> list[Problem]:
    """셸 스크립트 하나가 git 을 띄우는 줄."""
    return [Problem(f"셸이 git 을 띄운다 — 파이썬 Scripts 의 runGit 을 부르는 단계로 옮긴다({GIT_HINT})", path, line_number)
            for line_number, line in enumerate(text.split("\n"), 1) if SHELL_DIRECT_GIT.search(line.split("#")[0])]


def _find_cmake_git_problems_in_text(path: str, text: str) -> list[Problem]:
    """CMake 글 하나가 git 을 띄우는 자리."""
    code = "\n".join(line.split("#")[0] for line in text.split("\n"))
    return [Problem(f"CMake 가 git 을 띄운다 — 파이썬 Scripts 의 runGit 을 부르는 단계로 옮긴다({GIT_HINT})", path, get_line_of(code, match.start()))
            for match in CMAKE_DIRECT_GIT.finditer(code)]


def _find_build_problems(path: str, text: str) -> list[Problem]:
    if path.endswith(".py"):
        return _find_python_problems_in_text(path, text)
    if path.endswith(".sh"):
        return _find_shell_problems_in_text(path, text)
    return _find_cmake_problems_in_text(path, text) + _find_cmake_git_problems_in_text(path, text)


class PlatformChainsPart(RulePart):
    key = "platformChains"

    def selects(self, path: str) -> bool:
        return (path.startswith(CODE_ROOTS) and path.endswith(ENGINE_CPP_SUFFIXES)) or _is_build_file(path)

    def inspect(self, file: SourceFile) -> list[Problem]:
        if _is_build_file(file.path):
            return _find_build_problems(file.path, file.text)
        return _find_platform_chain_problems(file.path, file.text) if "SW_PLATFORM_" in file.text else []

    def evaluate(self, scope: LintScope, found: Mapping[str, list[Problem]]) -> list[Problem]:
        table = self.load_exceptions("_exemptPaths", "_processEntrance")
        platform_folders = list_platform_folders(self.root)
        # 예외는 걸린 것이 있는 파일에만 묻는다 — 그래야 아무것도 막지 않는 앞머리 줄이 낡은 줄로 남는다
        list_problem = [problem for path, list_found in found.items() if list_found and (_is_build_file(path) or not _is_exempt(path, table, platform_folders))
                        for problem in list_found if PROCESS_PROBLEM not in Problem(*problem).message or table.allows("_processEntrance", path) is False]
        return list_problem + table.list_problems(scope.whole_repo)

    def self_check(self) -> None:
        table = ExceptionTable.make(self.id, _exemptPaths={"Source/Editor/": "이유"})
        folders = ["Linux"]
        error = '#else\n    #error "Unsupported platform"\n#endif\n'
        clean = (
            "#if defined( SW_PLATFORM_WINDOWS )\nint a;\n#endif\n"
            + "#if defined( SW_PLATFORM_WINDOWS )\nint a;\n#elif defined( SW_PLATFORM_POSIX )\nint b;\n" + error
            + "#if defined( SW_PLATFORM_LINUX ) && defined( SW_WITH_WAYLAND )\nint a;\n#else\nint b;\n#endif\n"
            + "#if defined( SW_DEBUG )\nint a;\n#else\nint b;\n#endif\n"
        )
        assert _find_platform_chain_problems("Source/a.cpp", clean) == [], "허용 모양은 통과해야 한다"
        assert len(_find_platform_chain_problems("Source/a.cpp", "#if defined( SW_PLATFORM_WINDOWS )\nint a;\n#else\nint b;\n#endif\n")) == 1, "#else 몸"
        assert len(_find_platform_chain_problems("Source/a.cpp", "#if defined( SW_PLATFORM_WINDOWS )\nint a;\n#elif defined( SW_PLATFORM_LINUX )\nint b;\n#endif\n")) == 1, "#else 없음"
        assert len(_find_platform_chain_problems("Source/a.cpp", "#if !defined( SW_PLATFORM_WINDOWS )\nint a;\n#endif\n")) == 1, "부정"
        assert len(_find_platform_chain_problems("Source/a.cpp", "#ifndef SW_PLATFORM_WINDOWS\nint a;\n#endif\n")) == 1, "#ifndef 부정"
        assert len(_find_platform_chain_problems("Source/a.cpp", "#ifdef SW_PLATFORM_WINDOWS\nint a;\n#else\nint b;\n#endif\n")) == 1, "#ifdef 의 #else 몸"
        assert _find_platform_chain_problems("Source/a.cpp", "#ifdef SW_PLATFORM_WINDOWS\nint a;\n#elif defined( SW_PLATFORM_POSIX )\nint b;\n" + error) == [], "#ifdef 허용 모양"
        assert _find_platform_chain_problems("Source/a.cpp", "#ifndef SW_ENGINE_A_H\n#define SW_ENGINE_A_H\n#endif\n") == [], "플랫폼 밖 #ifndef(include 가드)"
        assert _is_exempt("Source/Editor/a.cpp", table, folders) and _is_exempt("Source/Engine/Linux/a.cpp", table, folders) and not _is_exempt("Source/Engine/a.cpp", table, folders), "예외 폴더"
        fatal = 'else()\n\tsw_log(Build FATAL_ERROR "x")\nendif()\n'
        clean_cmake = (
            "if(WIN32)\n\tset(a 1)\nendif()\n"
            + "if(WIN32)\n\tset(a 1)\nelseif(UNIX)\n\tset(a 2)\n" + fatal
            + "if(NOT WIN32)\n\treturn()\nendif()\n"
            + "if(WIN32 AND NOT SW_SHIPPING_BUILD)\n\tset(a 1)\nelse()\n\tset(a 2)\nendif()\n"
            + 'if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")\n\treturn()\nendif()\n'
        )
        assert _find_build_problems("cmake/a.cmake", clean_cmake) == [], "CMake 허용 모양은 통과해야 한다"
        assert len(_find_build_problems("cmake/a.cmake", "if(WIN32)\n\tset(a 1)\nelse()\n\tset(a 2)\nendif()\n")) == 1, "CMake else 몸"
        assert len(_find_build_problems("cmake/a.cmake", 'if(WIN32)\n\tset(a 1)\nelseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")\n\tset(a 2)\nendif()\n')) == 1, "CMake else 없음"
        assert len(_find_build_problems("cmake/a.cmake", "if(NOT WIN32)\n\tset(a 1)\nendif()\n")) == 1, "CMake 부정 몸"
        assert len(_find_build_problems("Scripts/a.py", 'x = sys.platform == "win32"\n')) == 1, "스크립트 직접 질의"
        assert _find_build_problems(PYTHON_HOST_TABLE, "platform.system()\n") == [], "호스트 표 자체"
        assert len(_find_build_problems("Scripts/a.py", "subprocess.run(['git', 'mv', a, b], cwd=root)\n")) == 1, "git 직접 띄우기"
        assert len(_find_build_problems("Scripts/a.py", "x = subprocess.check_output([\"git\", \"rev-parse\"])\n")) == 1, "git 직접 띄우기(큰따옴표)"
        assert len(_find_build_problems("Scripts/a.py", "shell(f'cd {CLONE} && git fetch -q')\n")) == 1, "셸 글 안의 git"
        assert len(_find_build_problems("Scripts/a.py", "shell(f'git -C {CLONE} log')\n")) == 1, "셸 글 git"
        assert all(PROCESS_PROBLEM in problem.message for problem in _find_build_problems(PYTHON_GIT_ENTRANCE, "subprocess.run([gitExe, 'status'])\n")), "git 입구 자체(프로세스 입구 예외는 표가 본다)"
        assert _find_build_problems("Scripts/a.py", "runGit(['mv', a, b], cwd=root)\n") == [], "입구를 거친 git"
        assert len(_find_build_problems("Scripts/a.sh", "SHA=$(git rev-parse HEAD)\n")) == 1, "셸 $( git"
        assert len(_find_build_problems("Scripts/a.sh", "cd x && git status\n")) == 1, "셸 && git"
        assert _find_build_problems("Scripts/a.sh", "# git push\necho \"use .gitignore\"\n") == [], "셸 주석 · 낱말 안 git"
        assert len(_find_build_problems("cmake/a.cmake", "execute_process(\n\tCOMMAND ${GIT_EXECUTABLE} rev-parse HEAD\n\tOUTPUT_VARIABLE x)\n")) == 1, "CMake execute_process git"
        assert len(_find_build_problems("cmake/a.cmake", "find_package(Git REQUIRED)\n")) == 1, "CMake find_package(Git)"
        assert _find_build_problems("cmake/a.cmake", "# execute_process(COMMAND git status)\nexecute_process(COMMAND python x.py)\n") == [], "CMake 주석 · git 없는 execute_process"
        assert len(_find_build_problems(".claude/hooks/a.py", "subprocess.run(['git', 'status'])\n")) == 1, "훅의 git 직접 띄우기"
        assert len(_find_build_problems("Scripts/a.py", "result = subprocess.run([cmake, '-P', script], capture_output=True)\n")) == 1, "자식 프로세스 직접 띄우기"
        assert len(_find_build_problems("Scripts/a.py", "process = subprocess.Popen(command)\nos.system('ls')\n")) == 2, "Popen · os.system"
        assert _find_build_problems("Scripts/a.py", "def stop(process: subprocess.Popen[bytes]) -> None:\n    run_process([cmake, '-P', script], stdout=subprocess.PIPE)\n") == [], "형식 주석 · 상수 · 입구"
        assert _find_build_problems(".claude/hooks/a.py", "subprocess.run([sys.executable, 'x.py'])\n") == [], "훅은 Scripts 를 들여오지 않는다"


# ------------------------------------------------------------------------------
# id 도메인 이름(`scratch` · 원본 뿌리 · `automation` · `autosave`)을 코드가 글자로 적은 자리를 찾는다.
#
# 왜 린트인가. 이름은 `Config/Build/ContentFolders.json` 의 `_typeFolders` · `_domainRoles` 표 하나가 정하고, C++ 은 `AssetPaths::getDomainName( AssetDomainRole::… )`,
# 파이썬은 `common.content_layout.load_domain_roles` 로만 묻는다. 그래도 문자열 리터럴 `"scratch/…"` 는 형식이 막지 못한다(어느 글이 도메인 이름인지 컴파일러는 모른다).
# 상수 이름은 금지 이름 표가 막고, 이 갈래는 리터럴 글을 막는다.
#
# - 보는 모양: 따옴표 바로 뒤가 도메인 이름 그대로이거나 `이름/` 으로 시작하는 리터럴. 주석은 보지 않는다.
# - `automation` · `autosave` 는 메타 키 · 환경설정 이름 같은 다른 뜻으로 흔히 쓰여 `이름/` 꼴(경로)만 본다. 나머지 역할은 이름 그대로도 본다.
# - 보는 곳: Source 의 C++ 와 Scripts 의 .py. 테스트(`is_test_path` — 스크립트 테스트는 `Scripts/Test/`)는 기대 값을 글자로 적어 두므로 보지 않는다.
# - 같은 낱말의 다른 뜻(애니메이션 코덱 이름 `raw` 등)은 `Scripts/lint/tables/CodePatterns.json` 의 `_domainName`(`경로|리터럴` → 까닭)에 적는다.
#
# `py -3 -m Scripts lint code-patterns [--self-check]` 로 돌리고, 커밋 훅이 돌린다.
# ------------------------------------------------------------------------------
PATH_ONLY_ROLES = frozenset({AUTOMATION, AUTOSAVE})   # 다른 뜻으로 흔한 낱말 — 경로 꼴만 본다
PYTHON_STRING_HEAD = re.compile(r"^[rRbBuUfF]*('''|\"\"\"|'|\")")
FORMAT_TEXT_START = getattr(tokenize, "FSTRING_START", -1)   # 3.12 미만에는 없다(f 글이 STRING 하나다)
FORMAT_TEXT_PIECE = getattr(tokenize, "FSTRING_MIDDLE", -1)


def _make_name_patterns(map_name: Mapping[str, str]) -> tuple[frozenset[str], tuple[str, ...]]:
    """(그대로 맞출 이름, `이름/` 앞머리) — 역할 → 이름 표에서 만든다."""
    exact = frozenset(name for role, name in map_name.items() if role not in PATH_ONLY_ROLES and "/" not in name)
    prefixes = tuple(sorted({name + "/" for name in map_name.values()}))
    return exact, prefixes


def _match_literal(body: str, exact: frozenset[str], prefixes: tuple[str, ...]) -> str:
    """리터럴 글 @p body 가 걸리면 걸린 도메인 글(이름 · `이름/`), 아니면 빈 글."""
    if body in exact:
        return body
    return next((prefix for prefix in prefixes if body.startswith(prefix)), "")


def _find_cpp_literals(text: str, exact: frozenset[str], prefixes: tuple[str, ...]) -> list[tuple[int, str]]:
    """C++ 글의 (줄, 걸린 글). 주석 · 문자 상수는 건너뛰고 문자열 글(`body`)만 본다."""
    list_hit: list[tuple[int, str]] = []
    for match in CPP_TOKEN.finditer(text):
        body = match.group("body")
        hit = _match_literal(body, exact, prefixes) if body is not None else ""
        if hit:
            list_hit.append((get_line_of(text, match.start()), hit))
    return list_hit


def _find_python_literals(text: str, exact: frozenset[str], prefixes: tuple[str, ...]) -> list[tuple[int, str]]:
    """파이썬 글의 (줄, 걸린 글). 문자열 토큰만 본다(주석은 토큰이 다르다). 토큰으로 읽지 못하는 글은 빈 목록이다(구문 오류는 다른 검사가 낸다)."""
    list_hit: list[tuple[int, str]] = []
    previous_type = tokenize.ENCODING
    try:
        for token in tokenize.generate_tokens(io.StringIO(text).readline):
            hit = ""
            if token.type == tokenize.STRING and (head := PYTHON_STRING_HEAD.match(token.string)) is not None:
                hit = _match_literal(token.string[head.end():len(token.string) - len(head.group(1))], exact, prefixes)
            elif token.type == FORMAT_TEXT_PIECE and previous_type == FORMAT_TEXT_START:
                # 3.12 부터 f 글은 토막 토큰이다 — 첫 토막의 앞머리만 본다(`{…}` 가 뒤에 오면 이름 그대로인지 모른다)
                hit = next((prefix for prefix in prefixes if token.string.startswith(prefix)), "")
            if hit:
                list_hit.append((token.start[0], hit))
            previous_type = token.type
    except (tokenize.TokenError, SyntaxError):
        return []
    return list_hit


def _find_domain_name_problems(found: Mapping[str, list[tuple[int, str]]], table: ExceptionTable, whole_repo: bool = True) -> list[Problem]:
    list_problem = [Problem(f"도메인 이름 '{hit}' 를 글자로 적었다 — C++ 은 `AssetPaths::getDomainName( AssetDomainRole::… )`, 파이썬은 "
                            f"`common.content_layout.load_domain_roles` 로 묻는다(이름은 Config/Build/ContentFolders.json 의 _typeFolders · _domainRoles 하나다."
                            f" 같은 낱말의 다른 뜻이면 {table.hint('_domainName')})", path, line)
                    for path, list_hit in found.items() for line, hit in list_hit if not table.allows("_domainName", f"{path}|{hit}")]
    return list_problem + table.list_problems(whole_repo)


class DomainNamesPart(RulePart):
    key = "domainNames"

    def selects(self, path: str) -> bool:
        in_cpp = path.startswith(SOURCE_ROOT) and path.endswith(CPP_PAIR_SUFFIXES)
        in_python = path.startswith("Scripts/") and path.endswith(".py")
        return (in_cpp or in_python) and not is_test_path(path)

    @functools.cached_property
    def name_patterns(self) -> tuple[frozenset[str], tuple[str, ...]]:
        return _make_name_patterns(load_domain_roles(self.root))

    def inspect(self, file: SourceFile) -> list[tuple[int, str]]:
        exact, prefixes = self.name_patterns
        # 따옴표 바로 뒤의 이름만 걸리므로 그 모양이 없는 파일은 토큰으로 나누지 않는다(`raw` 는 `draw` 안에도 있어 낱말만 보면 거의 모든 파일을 나눈다)
        if not any(quote + name.rstrip("/") in file.text for name in prefixes for quote in ("\"", "'")):
            return []
        if file.path.endswith(".py"):
            return _find_python_literals(file.text, exact, prefixes)
        return _find_cpp_literals(file.text, exact, prefixes)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[tuple[int, str]]]) -> list[Problem]:
        return _find_domain_name_problems(found, self.load_exceptions("_domainName"), scope.whole_repo)

    def self_check(self) -> None:
        # 저장소 표를 읽지 않는다 — 가짜 이름으로 짠다.
        exact, prefixes = _make_name_patterns({"Scratch": "tmpa", "ImportSource": "srcb", "ImportScratch": "tmpa/imp", AUTOMATION: "keepc", AUTOSAVE: "autod"})
        assert exact == frozenset({"tmpa", "srcb"}) and prefixes == ("autod/", "keepc/", "srcb/", "tmpa/", "tmpa/imp/"), (exact, prefixes)
        cpp = ('const char* a = "tmpa";\n'
               'string b = "tmpa/imp/x";\n'
               '// "srcb/c" 는 주석이다\n'
               'f( "keepc" ); g( "keepc/x" );\n'
               'h( "tmpax" ); k( "srcb" );\n')
        assert _find_cpp_literals(cpp, exact, prefixes) == [(1, "tmpa"), (2, "tmpa/"), (4, "keepc/"), (5, "srcb")], _find_cpp_literals(cpp, exact, prefixes)
        python = ('A = "tmpa"\n'
                  "B = f'srcb/{x}'\n"
                  '# "autod/x" 주석\n'
                  'C = ("autod", "autod/y", "tmpab")\n')
        assert _find_python_literals(python, exact, prefixes) == [(1, "tmpa"), (2, "srcb/"), (4, "autod/")], _find_python_literals(python, exact, prefixes)
        table = ExceptionTable.make(self.id, _domainName={"Source/A.h|srcb": "다른 뜻"})
        assert _find_domain_name_problems({"Source/A.h": [(3, "srcb")]}, table) == [], "예외 줄은 통과한다"
        assert len(_find_domain_name_problems({"Source/B.h": [(3, "srcb")]}, ExceptionTable.make(self.id, _domainName={}))) == 1, "예외 밖은 걸린다"
        stale = _find_domain_name_problems({}, ExceptionTable.make(self.id, _domainName={"Source/A.h|srcb": "다른 뜻"}))
        assert len(stale) == 1 and "낡은 예외" in str(stale[0]), "더는 걸리지 않는 줄은 낡은 예외다"


# ------------------------------------------------------------------------------
# 로더가 데이터 문서의 값을 손으로 읽는 모양을 막는다. 값은 `PROPERTY` 구조체 한 벌(`XMLFields` · `JSONFields`)로만 받는다(docs/agents/AssetLoading.md).
# 예외 표가 없다. 문서를 문서로 다루는 코드(출력이 글이나 트리인 코드)는 폴더로 갈린다:
#
# - 가공 폴더: 경로 마디 `Serialization` · `Editor` 와 문서를 굽거나 쓰는 DevTools 폴더(`PROCESSING_ROOTS`). 여기서는 `XMLNode` · `JSONValue` 의 값 읽기가 정상이다.
# - 나머지는 모두 로더다. 막는 모양 둘:
#   1. XML: 원소의 속성 · 글을 직접 꺼내는 부르기(`XMLNode` 의 값 읽기, `XMLReadUtil` 의 속성 읽기, `XMLFields::findFieldText` · `findFieldChild`).
#      원소를 훑고 넘기는 부르기(`children` · `findChild` · `getName`)는 값을 읽지 않아 보지 않는다.
#   2. JSON: 엔진 데이터 문서(`JSONDocument` 기본 생성)를 파싱하는 부르기. 바깥 명세의 문서(JWT · 영수증 · 로그인 응답 · glTF)는 `JSONDocument{ TextCase::Exact }` 로 만들어
#      형식이 이미 갈리므로 보지 않는다. 짓기만 하는 문서(`makeObject`)도 읽기가 아니다.
#
# 형식으로 못 막는 까닭: `XMLNode` · `JSONDocument` 는 가공 코드와 로더(원소를 `XMLFields` 에 넘긴다)가 함께 쓰는 공개 형식이고 두 폴더가 같은 DLL 에 있어, 값 읽기를
# 가공 폴더에만 열어 줄 접근 단위가 C++ 에 없다.
# 한 파일 안에서 판정하므로 헤더에 멤버로 든 문서(`_document`)를 다른 파일이 파싱하는 모양은 못 본다.
#
# `py -3 -m Scripts lint code-patterns [--self-check]` 로 돌리고, 커밋 훅이 돌린다.
# ------------------------------------------------------------------------------
PROCESSING_PARTS = frozenset({"Serialization", "Editor"})   # 문서를 가공하는 코드의 폴더 마디
PROCESSING_ROOTS = tuple(f"Source/Dev/Tools/{folder}/" for folder in ("Asset", "Automation", "Client/UI", "Cook"))   # 문서를 굽거나 쓰는 도구 폴더. 나머지 DevTools(회선 프리셋 표 …)는 로더다

XML_TYPE = re.compile(r"\bXML(?:Node|Document|Attribute|ReadUtil|Fields)\b")
# 이름만으로 원소의 값 읽기인 부르기. `XML…` 형식을 쓰는 파일에서만 본다(`AttributeSet::findAttribute` 같은 남의 이름과 가른다).
XML_VALUE_READ = re.compile(r"(?:\.|->)\s*(getAttributeText|findChildText|readAttributeInRange|readAttribute|readChild|getFirstAttribute|findAttribute)\s*(?:<[^;()]*>)?\s*\("
                            r"|\b(XMLReadUtil::read(?:Attribute|Flag)|XMLFields::findField(?:Text|Child))\s*(?:<[^;()]*>)?\s*\("
                            r"|\b(XMLNode::Attribute)\b")   # pugixml 래퍼 형식
XML_NODE_NAME = re.compile(r"\bXMLNode\s*(?:&\s*)?(\w+)\s*(?=[=;,){(:])")
# 다른 형식도 쓰는 이름이라 받는 쪽이 `XMLNode` 변수이거나 원소를 돌려주는 부르기일 때만 본다.
XML_SHARED_READ = re.compile(r"(?:\b(\w+)|\b(?:getRoot|findChild|findNextSibling)\s*\([^()]*\))\s*\.\s*(getText|hasAttribute)\s*\(")

JSON_DOCUMENT = re.compile(r"\bJSONDocument\s*(?:&\s*)?(\w+)\s*(\{\s*TextCase::Exact\s*\}|\(\s*TextCase::Exact\s*\))?")
JSON_DOCUMENT_LIST = re.compile(r"<\s*JSONDocument\s*>\s*(?:&\s*)?(\w+)")
JSON_PARSE = re.compile(r"\b(\w+)\s*(?:\[[^\]]*\]|\.\s*back\(\s*\))?\s*(?:\.|->)\s*(parse|tryParse|loadAsset|loadFromFile)\s*\(")


def _is_processing_path(path: str) -> bool:
    """문서를 가공하는 코드의 폴더인가."""
    return path.startswith(PROCESSING_ROOTS) or not PROCESSING_PARTS.isdisjoint(path.split("/")[:-1])


def _find_hand_reads(code: str) -> list[tuple[int, str]]:
    """로더 글에서 손 읽기의 (줄, 부른 이름) — @p code 는 주석 · 문자열 · 전처리 줄을 지운 글이다."""
    found: list[tuple[int, str]] = []
    if XML_TYPE.search(code):
        found += [(match.start(), next(name for name in match.groups() if name)) for match in XML_VALUE_READ.finditer(code)]
        set_node = set(XML_NODE_NAME.findall(code))
        found += [(match.start(), match.group(2)) for match in XML_SHARED_READ.finditer(code) if match.group(1) is None or match.group(1) in set_node]
    if "JSONDocument" in code:
        # 같은 이름을 한 파일에서 바깥 문서와 엔진 문서에 함께 쓸 수 있다. 부르기 바로 앞의 선언이 그 문서의 형식이다.
        list_declared = sorted([(match.start(), match.group(1), match.group(2) is not None) for match in JSON_DOCUMENT.finditer(code)]
                               + [(match.start(), match.group(1), False) for match in JSON_DOCUMENT_LIST.finditer(code)])
        for match in JSON_PARSE.finditer(code):
            list_exact = [exact for start, name, exact in list_declared if name == match.group(1) and start < match.start()]
            if list_exact and not list_exact[-1]:
                found.append((match.start(), f"JSONDocument::{match.group(2)}"))
    return [(get_line_of(code, start), name) for start, name in sorted(found)]


class LoaderHandReadsPart(RulePart):
    key = "loaderHandReads"

    roots = (SOURCE_ROOT,)
    suffixes = ENGINE_CPP_SUFFIXES
    skip_parts = SKIP_THIRD_PARTY
    skip_tests = True

    def selects(self, path: str) -> bool:
        return super().selects(path) and not _is_processing_path(path)

    def inspect(self, file: SourceFile) -> list[tuple[int, str]]:
        return _find_hand_reads(file.code)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[tuple[int, str]]]) -> list[Problem]:
        return [Problem(f"로더가 문서의 값을 손으로 읽는다({name}) — 값은 `PROPERTY` 구조체로 받는다(`XMLFields` · `JSONFields`). "
                        "출력이 글이나 트리인 가공 코드면 `Serialization/` 폴더로 옮기고, 바깥 명세의 JSON 이면 `JSONDocument{ TextCase::Exact }` 로 읽는다", path, line)
                for path, list_read in found.items() for line, name in list_read]

    def self_check(self) -> None:
        def names(text: str) -> list[str]:
            return [name for _, name in _find_hand_reads(SourceFile("Source/Engine/a.cpp", text).code)]

        for path in ("Source/Engine/Data/Serialization/XML/a.cpp", "Source/Editor/Panels/a.cpp", "Source/Game/Framework/Kits/X/Editor/a.cpp", "Source/Dev/Tools/Cook/a.cpp"):
            assert not self.selects(path), path
        for path in ("Source/Engine/Audio/a.cpp", "Source/Game/a.h", "Source/Dev/Tools/Network/a.cpp", "Source/Engine/Serialization.cpp"):
            assert self.selects(path), path
        for text, expected in (
                ('void f( const XMLNode& node ) { use( node.getAttributeText( "id" ) ); }', ["getAttributeText"]),
                ('void f( const XMLNode& node ) { use( node.readAttribute<int32>( "id", r, v, c ) ); }', ["readAttribute"]),
                ('void f( const XMLNode& row ) { (void)XMLReadUtil::readAttribute( row, "id", r, c, v ); }', ["XMLReadUtil::readAttribute"]),
                ('void f( const XMLNode& row ) { if ( row.hasAttribute( "id" ) ) g( row.getText() ); }', ["hasAttribute", "getText"]),
                ('void f( XMLDocument& d ) { g( d.getRoot().findChild( "a" ).getText() ); }', ["getText"]),
                ('void f( const XMLNode& node ) { for ( XMLNode::Attribute a = node.getFirstAttribute(); a; a = a.getNext() ) {} }', ["XMLNode::Attribute", "getFirstAttribute"]),
                ('void f( const XMLNode& node ) { g( XMLFields::findFieldText( node, def, def._id ) ); }', ["XMLFields::findFieldText"]),
                ('void f() { JSONDocument document;\nif ( document.parse( text ) ) {} }', ["JSONDocument::parse"]),
                ('bool f( JSONDocument& outDocument ) { return outDocument.loadAsset( id ); }', ["JSONDocument::loadAsset"]),
                ('void f() { vector<JSONDocument> list; JSONDocument& layer = list.emplace_back(); (void)layer.tryParse( t ); }', ["JSONDocument::tryParse"]),
                ('void f() { JSONDocument d{ TextCase::Exact }; (void)d.parse( t ); }\nvoid g() { JSONDocument d; (void)d.parse( t ); }', ["JSONDocument::parse"])):
            assert names(text) == expected, (text, names(text))
        for text in ('void f( const XMLNode& node ) { auto [def, bValid] = XMLFields::readProperties<Def>( node, context ); }',
                     'void f( const XMLNode& root ) { for ( const XMLNode row : root.children( "Row" ) ) { if ( row.isNamed( "A" ) ) g( row ); } }',
                     'void f( const AttributeSet& set ) { g( set.findAttribute( id ) ); }',
                     'void f( const XMLNode& node, const Label& label ) { g( label.getText() ); }',
                     'void f() { JSONDocument document{ TextCase::Exact };\nif ( document.parse( text ) ) {} }',
                     'void f() { JSONDocument document; document.makeObject().set( "a" ).setInt( 1 ); g( document.dump() ); }',
                     '// node.getAttributeText( "id" ) 를 쓰지 않는다\nvoid f( const XMLNode& node );',
                     'void f() { auto [def, bValid] = JSONFields::readText<Def>( text, path ); }'):
            assert names(text) == [], (text, names(text))


# ------------------------------------------------------------------------------
# 「모양 패턴 + 까닭 있는 예외 표」 판정 — 갈래(이 파일이 import 하는 모듈)마다 C++ 글에서 막을 모양을 찾고, 예외는 표 하나(`Scripts/lint/tables/CodePatterns.json`)의
# 갈래 칸에 줄마다 까닭과 함께 둔다. 까닭 빈 줄 · 낡은 예외는 표 형식(`lint_rule.ExceptionTable`)이 낸다. 갈래:
# - `handWritten`: 공통 기반을 두고 손으로 적은 모양(열거 이름 표 · id 를 버리는 입구 · 손으로 짝지은 writeState · readState( Archive& ) · 프레임 함수 안의 리터럴 hashed_string …)
# - `imguiCalls`: 에디터 코드가 ImGui 입력 · 위젯 · Push/Begin 함수를 감싼 파일 밖에서 직접 부르는 모양
# - `resultTypes`: std::optional · string& outError 모양(어디서나 0 — 예외는 까닭과 함께)
# - `mutableStatics`: 주인 객체 밖의 가변 정적 저장소(감춘 싱글턴)와 문맥 없이 닿는 단일체 창구(`static T& get()` · `template <T> T& f()`)
# - `threadOwners`: 표준 · OS 함수로 스레드를 바로 만드는 파일(엔진 스레드는 ThreadCreationKey 가 막는다)
# - `platformChains`: 빠진 플랫폼을 컴파일 오류로 내지 않는 #if 사슬
# - `loaderHandReads`: 로더가 데이터 문서(XML · JSON)의 값을 손으로 읽는 모양(예외 없음 — 가공 코드는 폴더로 갈린다)
# - `domainNames`: id 도메인 이름(`ContentFolders.json` 의 `_typeFolders` · `_domainRoles`)을 글자로 적은 C++ · 파이썬 리터럴
#
#   py -3 -m Scripts lint code-patterns [--self-check]
# ------------------------------------------------------------------------------
class CodePatternsRule(LintRule):
    id = "code-patterns"
    group = "모양"
    blocks = ("손으로 적은 모양(열거 이름 표 · id 를 버리는 입구 · 손 짝 writeState · readState · 프레임 함수 안의 리터럴 이름 …) · std::optional · string& outError · "
              "주인 밖 가변 정적 · 단일체 창구(static T& get()) · 표준 · OS 스레드 직접 만들기 · 빠진 플랫폼을 오류로 내지 않는 #if 사슬 · 도메인 이름 리터럴 · "
              "로더의 문서 값 손 읽기")
    why_not_type = ("칸 이름 · switch 글자 · 부른 함수 · 언어가 주는 모양 · 합법인 정적 · 우리가 정의하지 않은 표준 · OS 이름 · 전처리 갈래 · "
                    "어느 리터럴이 도메인 이름인지 · 문서를 읽는 파일이 로더인지 가공 코드인지는 형식이 말하지 못한다")
    tables = ("",)
    # 플랫폼 폴더 목록은 빌드 규칙에서 읽는다. domainNames 갈래도 ContentFolders.json 을 읽지만 입력으로 선언하지 않는다(lint-shape: 표 하나는 규칙 하나의 입력,
    # 주인은 assets). 그래서 표만 바꾼 커밋의 바뀐 범위 실행은 이 갈래를 다시 돌리지 않는다
    # shortcut: 선언 없는 입력, assets 규칙이 예외 표를 갖게 되면 이 갈래를 그쪽으로 옮긴다
    inputs = (PLATFORM_FOLDER_RULE.as_posix(),)
    caches_inspect = True
    result_inputs = (CONTENT_FOLDERS_FILE,)   # domainNames 갈래가 읽는다(위 shortcut). 결과 캐시의 판에는 넣는다
    parts = (HandWrittenPart, ImGuiCallsPart, ResultTypesPart, MutableStaticsPart, ThreadOwnersPart, PlatformChainsPart, DomainNamesPart, LoaderHandReadsPart)
