"""
Scripts/lint/rules/code_patterns/hand_written_patterns.py

공통 기반이 있는데 손으로 다시 적은 모양을 막는다. 기반을 만들어 일부만 옮겨 태우면 옛 모양이 남아 복사되는 것이 근본 원인이었다(2026-11-07 조사 `refactor_common.md`).
린트는 최후의 수단이다. 접근 제어 · 선언 막기로 막을 수 있는 모양은 코드로 옮겼다(2026-11-12): 다시 읽기 횟수 손 대조(`SharedAssetCache::getReloadCount` 비공개,
`AssetReloadWatch` 만 friend), 타입 부모 사슬 손 걷기(`TypeInfo::getParentType` 비공개), 에디터 자동화 포인터 손 옮기기(`EditorAutomationInput::moveMouse` 비공개, 끌기는 `moveByOffset`).
남은 열은 항목마다 적은 까닭으로 형식이 말하지 못한다 — 합법인 C++ 의 글자 · 칸 이름 · 인자의 뜻이거나, 정당한 사용처가 여러 층에 걸쳐 friend 로 묶을 수 없다.

1. 철자 같은 열거 이름 표: 모든 case 가 열거자 철자 글을 돌려주는 switch. `ENUM()` + `getEnumName` 이 맡는다(`Core` 는 리플렉션 아래 층이라 보지 않는다).
   형식으로 못 막는 까닭: switch 의 case 가 돌려주는 글의 내용이다.
2. 첫 컴포넌트 손 찾기: `if ( pFound == nullptr ) pFound = …` 람다. `AutomationComponentWatch::findFirst` 가 맡는다.
   형식으로 못 막는 까닭: `forEachComponentOfType` 은 모든 순회가 쓰는 공개 함수이고, 걸리는 것은 람다 본문의 모양이다.
3. 스키마만 읽는 한 줄 검사 함수: `AutomationStepSchema::of<TParams>()` 가 맡는다.
   형식으로 못 막는 까닭: `readProperties` 는 실행 함수도 쓰는 공개 함수이고, 걸리는 것은 "그것만 하는 함수" 라는 본문 모양이다.
4. 저장 글 칸 · 부모 차이 손 저장: `string _savedText` 는 `EditorDocumentState`, `DataInheritance::makeDelta` 는 `AssetComposer::saveDelta` 가 맡는다.
   형식으로 못 막는 까닭: 칸 이름이고, `makeDelta` 의 정당한 사용처(카탈로그 · 머티리얼 · 오디오 · 에디터 임포트)가 엔진과 에디터 층에 걸쳐 friend 로 묶으면 엔진이 에디터를 안다.
5. id 를 버리는 에셋 입구: 이름이 `load…` 인 입구(`loadFromAsset` · `loadFromFile` · `loadFromPack` · `load` …)가 에셋 글(`AssetIO::readTextAsset`)을 읽은 뒤
   id 없이 글 입구로 넘기면 덮어쓰기 층 · 다시 읽기 기록 · 접속 대조를 받지 못한다(조용히 빠진다). id 를 싣는 길(`AssetComposeContext::withAsset` ·
   `XMLDocument::parseAssetText` · `XMLReadUtil::parseAssetRoot` · `loadAsset…`)을 지나거나, 읽은 id 변수를 그대로 다음 함수에 넘겨야 한다.
   예전에는 이름 둘(`loadFromAsset` · `loadFromFile( const AssetID& )`)만 보아 다른 이름의 입구(타일맵 `load`)가 빠졌다. 입구는 이름이 아니라 "load 로 시작하고 에셋 글을 읽는다" 로 고른다.
   형식으로 못 막는 까닭: 읽은 글과 id 가 같은 함수 안에서 이어지는지(자료 흐름)다.
6. 엔진 자식 손 명령: `ProcessCommand::at(` 은 `ProcessCommand::forEngineChild` 가 맡는다 — 자동화 실행의 자식에 `-unattended` 를 넘긴다.
   빠지면 넷 플레이 클라이언트가 사람의 실행으로 떠 사양으로 품질을 골라 서버와 합성이 갈렸다. 엔진이 아닌 도구(Tracy · tint · 편집기)는 예외 표에 까닭과 함께.
   형식으로 못 막는 까닭: 띄우는 실행 파일이 엔진인지는 실행 때의 값이고, 정당한 사용처(Core 테스트 실행기 · 엔진 · 에디터 도구)가 층에 걸쳐 Core 가 friend 로 알 수 없다.
7. 에디터의 콘텐츠 트리 손 훑기: 에디터 코드(`/Editor/` 아래)의 `FileUtil::collectFiles(` · `collectFolders(` 는 `EditorContentScan` 이 맡는다 —
   원본 곁 서술(`.meta`)을 뺀다. 빠지면 서술 파일이 에셋 목록에 섞인다. 콘텐츠 트리 밖(산출물 · Config · 소스) 폴더는
   예외 표에 `경로|첫 인자` 와 까닭으로 둔다. 쿠커 · 팩(`AssetPaths::collectContentFiles`)은 에디터 밖이라 보지 않는다(scratch 전체를 뺀다).
   형식으로 못 막는 까닭: 걸리는 것은 훑는 폴더(첫 인자)가 콘텐츠 트리인지이고, 같은 함수로 트리 밖 폴더를 훑는 정당한 자리가 많다.
8. 이름 해시를 손으로 키로 쓰는 표: `hashed_string::getHash()`(32 비트) 결과를 맵 첨자 · `emplace` · `insert…` · `find` · `count` · `contains` · `tryClaim` 의
   키로 넘기거나 `…key` · `…Key` · `…_id` 변수에 넣는 모양. 같은 해시의 두 이름을 가리지 못해 나중 것이 조용히 이긴다(감사 C-8) — 저장 · 조회 키는
   `NameHashIndex`(공용 충돌 검사 색인)로 넣는다. 섞기 · 씨앗 · `LogOnce` 처럼 겹쳐도 데이터가 바뀌지 않는 자리는 예외 표에 까닭과 함께 둔다.
   형식으로 못 막는 까닭: `getHash()` 는 섞기 · 씨앗 · 직렬화가 쓰는 공개 함수이고, 걸리는 것은 그 값을 키로 쓰는지다.

9. 손으로 짝지은 상태 읽기 · 쓰기(옛 `state-shape`): 상태 바이트의 칸 차례는 `SW_DECLARE_STATE_IO()` 형식의 `serializeState( StateIO& io )` 한 곳에만 둔다
   (2026-11-07 — 125 형식이 두 함수의 칸 순서를 사람이 맞췄다). 판정 둘:
   (a) `writeState( Archive& …` · `readState( Archive& …` 의 선언과 .cpp 정의는 그 매크로만 낸다. 머리의 인라인 정의는 `StateIO` 입구로 넘길 때만 된다.
   (b) 이름과 상관없이 상태 바이트를 다루는 함수(동사 `write` · `read` · `save` · `restore` · `load` · `capture` · `apply` · `append` 로 시작하고 `State` · `Key` 가 든 이름,
       인자에 `Archive&` · `ByteReader&` · `ByteWriter&` · `vector<uint8>&` · `span<const uint8>` · `const uint8*`)의 본문이 칸을 손으로 쓰거나 읽으면
       (`ByteOrderCodec::` · `.readUint32(` · `.writeFloat32(` · `<<` · `>>` 꼴) `StateIO` 선언(입구 · 선언 형식의 `writeState` · `readState` · `serializeState`)을 지나야 한다.
       (a) 만 있을 때는 `writeSaveState` · `writeSimulationState` · 되감기 키(`captureKey`)의 손 짝이 이름이 달라 빠졌다. 예외 열쇠는 `경로|형식::함수`.
   형식으로 못 막는 까닭: 상태 코덱(`ComponentStateCodec`)은 `serializeState` 만 받지만, `Archive` · `ByteReader` 는 엔진 곳곳(에셋 · 넷 패킷 · 캐시)의 바이트 그릇이라
   그것으로 상태 칸을 손으로 맞추는 함수를 새로 짓는 것은 막지 못한다. 이름 거르기(`State` · `Key`) 없이 보면 에셋 · 넷 코덱 167 함수(52 파일)가 걸려 예외 표가 판정을 덮는다(2026-12-13 에 잰 수).
10. 프레임 함수 안의 리터럴 이름(옛 `frame-intern`): 틱 · 갱신 · 칠하기 함수(`onTick` · `tick…` · `update…` · `paint…`) 안의 `hashed_string( "글자" )` 는 프레임마다
   글자 → FNV → 샤드 뮤텍스를 지난다 — 함수 안 `static const hashed_string` 이나 데이터 칸으로 옮긴다(`.cpp` 만 본다). 예외 열쇠는 `경로|함수`.
   형식으로 못 막는 까닭: 리터럴 암시적 생성은 정상 코드이고, 자리마다 한 번 만드는 형식(C++20 고정 문자열 템플릿 인자)은 표준이 C++17 이라 미뤘다(2026-11-12).
11. 비우고 읽기: 읽기 함수(`load…` · `read…` · `parse…`) 안의 `*this = T{}` · `*this = {}`, 자기 `clear()` · `reset()` 부르기, 서로 다른 멤버 칸 둘 이상의
   `_x.clear()`(칸을 하나씩 비우는 꼴. 하나뿐이면 흐름 읽기의 버퍼 비우기와 가리지 못해 보지 않는다). 앞에서 비우면 진 다시 읽기가 쓰던 값을 지우고, 실패 자리에서 비우면
   대상이 부르기 전 값이 아니다. 새 값에 읽고 통과할 때만 옮기는 `StagedRead::into`(Core/Base/ReadResult.h)나 지역 값에 읽고 끝에서 옮기는 꼴로 쓴다
   (언리얼 재가져오기가 실패하면 옛 에셋을 두는 것과 같다). 예외 열쇠는 `경로|형식::함수`, 대상이 부르기 전 값을 지킬 수 없는 자리(바이트 보관 버퍼 · 정점 짓기)만 까닭과 함께.
   형식으로 못 막는 까닭: 기본값 대입은 리셋 함수(`reset` · `clear`)의 정상 코드이고, 걸리는 것은 그 대입이 읽기 함수 안에 있는지다.
12. 위젯 밖 DPI 배율 곱: `EditorThemeUtil::getDPIScale(` 을 테마 · 위젯 안(예외 표) 밖에서 부르는 꼴. 크기는 `EditorPx` · `EditorWidth` · `EditorHeight` · `EditorSize` 가
   배율을 곱한다. 손으로 곱하면 빠뜨리거나 두 번 곱한다(InputMap 260 px · 목록 폭 200 px 가 배율 없이 남았다).
   형식으로 못 막는 까닭: 배율을 정하는 쪽(ImGuiEditor)과 재는 테스트도 같은 공개 함수를 읽어야 하고, 층이 갈려 friend 로 묶을 수 없다.
13. 위젯 밖 크기 인자 ImGui 부르기: 에디터 코드(`/Editor/` 아래)가 `Common/Widgets` · `Common/GUI` 밖에서 크기를 맨 float · `ImVec2` 로 받는 ImGui 함수
   (`SetNextItemWidth` · `PushItemWidth` · `ProgressBar` · `PlotLines` · `PlotHistogram` · `Dummy` · `InvisibleButton` · `Image`)를 직접 부르는 꼴.
   `EditorWidth::applyToNextItem` 과 `EditorWidgets::progressBar` · `plotLines` · `plotHistogram` · `dummy` · `invisibleButton` · `image` 가 `EditorWidth` · `EditorSize` 로 받는다.
   형식으로 못 막는 까닭: 같은 함수를 `Common/Widgets` · `Common/GUI` 의 위젯 파일 여럿(타임라인 · 곡선 · 노드 그래프 · 속성 그리드 · 크롬)이 불러, 파일 하나를 예외로 두는
   `imgui_calls` 묶음이 아니라 폴더로 가른다.
14. 위젯 공개 헤더의 맨 float 크기: `Common/Widgets` · `Common/GUI` 의 헤더(.h)에서 이름이 width · height · size · padding · rounding 으로 끝나는 `float32` 칸 · 인자.
   크기를 받는 설명 구조체 칸과 함수 인자는 `EditorPx` · `EditorWidth` · `EditorHeight` · `EditorSize` 로 받는다. 맨 float 하나는 논리 px · 화면 px · 가중치를 가리지 못해
   부르는 곳이 배율을 빠뜨렸다(토스트 둥글기 6 · 검색 오버레이 둥글기 8 · 들여쓰기 12 가 배율 없이 ImGui 로 갔다). 지난 프레임에 잰 값을 든 상태 · 바깥으로 내주는 콜백 인자 ·
   글꼴 크기 · 월드 단위처럼 크기 요청이 아닌 칸은 예외 표에 `경로|이름` 과 까닭으로 둔다.
   형식으로 못 막는 까닭: `float32` 는 칸 · 인자에 쓸 수 있는 형식이고, 걸리는 것은 그 이름이 화면 크기를 뜻하는지다.
15. 손으로 펼친 오류 글: 같은 부르기의 이웃 인자로 `message()`(· `messageText()`) 와 `detail()` 을 넘기는 꼴. 서식 글은 `%#` 에 `Error` 를 그대로 넘기고
   (`formatString` 이 `문장: 대상` 으로 쓴다), 글로 들고 가면 `toString( const Error& )`, 감싸기는 `Error( kind, "문장", 안쪽 )`, 맥락은 `prependDetail` 이다.
   손으로 펼치면 자리마다 사이 글(` (…)` · ` - ` · `: `)과 순서가 갈렸다(2026-12 `error-text` 가 338 곳을 모았다). `Error` 생성자 · `toString` 정본만 두 칸을 따로 읽는다.
   형식으로 못 막는 까닭: `message()` · `detail()` 은 분기 · 테스트가 쓰는 공개 함수이고, 걸리는 것은 두 값을 이웃 인자로 함께 넘기는지다.
16. 상태를 선언하고 코덱에 올리지 않은 컴포넌트: `SW_DECLARE_STATE_IO*` 를 둔 컴포넌트는 `StatefulComponentAutoRegister` · `registerStatefulComponent` 로 올라야 세이브 · 핫 리로드 · 스트리밍에 실린다.
   빠지면 컴파일 · 로그 없이 상태만 사라진다. 저장소 전체 검사(`lint --all`)에서만 본다.
   형식으로 못 막는 까닭: 등록은 선언과 다른 번역 단위의 정적 객체라 컴파일러가 빠진 것을 모른다.
17. 기계의 경로 글: 드라이브 문자 · `/home/` · `/Users/` 로 시작하는 문자열 리터럴. 그 기계에만 있는 경로이고 배포 바이너리에 남는다.
   경로는 `ProcessRoots` · `UserDataPath` · 설정에서 얻는다.
   형식으로 못 막는 까닭: 걸리는 것은 문자열의 내용이다.

예외는 `Scripts/lint/rules/code_patterns/CodePatterns.json` 의 판정 칸(`_<판정>`)에 까닭과 함께 적는다. 까닭 빈 줄 · 낡은 예외(더는 없는 자리)는 표 형식(`rule_tables`)이 낸다.
`py -3 -m Scripts lint code-patterns [--self-check]` 로 돌리고, 커밋 훅이 돌린다.
"""

from __future__ import annotations

import re
from typing import Mapping
from common.project_constants import ENGINE_CPP_SUFFIXES
from common.project_paths import SKIP_THIRD_PARTY, SOURCE_ROOT

from common.cpp_text import CPP_COMMENT, get_line_of, is_our_cpp, match_brace, strip_code
from lint.function_spans import find_function_spans
from lint.lint_rule import RulePart, SourceFile
from lint.lint_scope import LintScope
from lint.rule_tables import ExceptionTable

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
MAKE_DELTA_PATTERN = re.compile(r"\bDataInheritance::makeDelta\(")
READ_TEXT_ASSET_PATTERN = re.compile(r"\bAssetIO::readTextAsset\(\s*(\w+)?")
ENGINE_CHILD_PATTERN = re.compile(r"\bProcessCommand::at\(")
DPI_SCALE_PATTERN = re.compile(r"\bEditorThemeUtil::getDPIScale\(")
IMGUI_SIZE_PATTERN = re.compile(r"\bImGui::(SetNextItemWidth|PushItemWidth|ProgressBar|PlotLines|PlotHistogram|Dummy|InvisibleButton|Image|ImageWithBg)\(")
IMGUI_SIZE_OWNERS = ("Source/Editor/Common/Widgets/", "Source/Editor/Common/GUI/")   # 크기 형식을 ImGui 인자로 바꾸는 위젯 · 크롬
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
STATE_DECLARE = re.compile(r"^\s*SW_DECLARE_(?:STATE_IO\w*|DEFERRED_STATE_RESTORE)\s*\(", re.M)
STATE_REGISTRATION = re.compile(r"\b(?:StatefulComponentAutoRegister|registerStatefulComponent|ComponentStateCodec::make)\s*<\s*(?:\w+::)*(\w+)\s*>|\bSW_COMPONENT_STATE_CODEC\w*\(\s*(?:\w+::)*(\w+)")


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


def _find_unregistered_state(found: Mapping[str, list[tuple[str, str, str]]]) -> list[str]:
    facts = [item for items in found.values() for item in items]
    registered = {name for kind, name, _ in facts if kind == "stateRegistered"}
    return [f"{path}: {name} 는 상태 직렬화를 선언했는데 코덱에 올리지 않아 상태가 조용히 빠진다 — 컴포넌트 .cpp 에 `StatefulComponentAutoRegister<{name}>` 를 둔다"
            for kind, name, path in facts if kind == "stateDeclared" and name not in registered]


def _collect_violations(file: SourceFile) -> list[tuple[str, str, str]]:
    """파일 하나의 (규칙, 예외 열쇠, 설명) 들을 돌려준다."""
    path = file.path
    code = CPP_COMMENT.sub("", file.text)
    list_violation: list[tuple[str, str, str]] = []
    if not path.startswith("Source/Core/"):
        for enum_name in _find_same_spelling_switches(code):
            list_violation.append(("enumNameSwitch", f"{path}|{enum_name}", f"철자 같은 열거 이름 표({enum_name}) — ENUM() + getEnumName"))
    if FIRST_COMPONENT_PATTERN.search(code):
        list_violation.append(("firstComponent", path, "첫 컴포넌트 손 찾기 — AutomationComponentWatch::findFirst"))
    if ONE_LINE_VALIDATOR_PATTERN.search(code):
        list_violation.append(("oneLineValidator", path, "스키마만 읽는 한 줄 검사 함수 — AutomationStepSchema::of<TParams>()"))
    if SAVED_TEXT_PATTERN.search(code):
        list_violation.append(("savedText", path, "저장 글 칸 — EditorDocumentState"))
    if LOCAL_PATH_PATTERN.search(code):
        list_violation.append(("localPathLiteral", path, "기계의 경로 글(드라이브 문자 · /home · /Users) — 배포 바이너리에 남는다. ProcessRoots · UserDataPath · 설정에서 얻는다"))
    if MAKE_DELTA_PATTERN.search(code):
        list_violation.append(("makeDelta", path, "부모 차이 손 저장 — AssetComposer::saveDelta"))
    for entrance in _find_id_dropping_entrances(code):
        list_violation.append(("assetEntrance", f"{path}|{entrance}", f"id 를 버리는 에셋 입구({entrance}) — AssetComposeContext::withAsset · parseAssetText · parseAssetRoot"))
    if ENGINE_CHILD_PATTERN.search(code):
        list_violation.append(("engineChildCommand", path, "ProcessCommand::at 손 명령 — 엔진 자식은 ProcessCommand::forEngineChild"))
    if DPI_SCALE_PATTERN.search(code):
        list_violation.append(("dpiScale", path, "위젯 밖 DPI 배율 곱 — 크기는 EditorPx · EditorWidth · EditorHeight · EditorSize 로 넘긴다"))
    if "/Editor/" in path and not path.startswith(IMGUI_SIZE_OWNERS):
        for function in sorted(set(IMGUI_SIZE_PATTERN.findall(code))):
            list_violation.append(("imguiSize", f"{path}|{function}", f"위젯 밖 ImGui::{function} — 크기는 EditorWidth::applyToNextItem · EditorWidgets 의 EditorSize 판으로 넘긴다"))
    if path.startswith(IMGUI_SIZE_OWNERS) and path.endswith(".h"):
        for name in sorted(set(WIDGET_FLOAT_SIZE_PATTERN.findall(code))):
            list_violation.append(("widgetFloatSize", f"{path}|{name}", f"위젯 공개 헤더의 맨 float 크기({name}) — EditorPx · EditorWidth · EditorHeight · EditorSize 로 받는다"))
    if NAME_HASH_KEY_PATTERN.search(code):
        list_violation.append(("nameHashKey", path, "getHash() 를 손으로 키로 쓴다 — 저장 · 조회 키는 NameHashIndex(같은 해시의 다른 이름을 거절)"))
    if "/Editor/" in path:
        for argument in sorted(set(_get_scan_key(match) for match in EDITOR_SCAN_PATTERN.finditer(code))):
            list_violation.append(("editorContentScan", f"{path}|{argument}", f"FileUtil 손 훑기({argument}) — 콘텐츠 트리는 EditorContentScan"))
    if is_our_cpp(path) and path != STATE_ENTRY_FILE:
        for line, name, message in _find_state_pairs(file.code):
            list_violation.append(("statePair", f"{path}|{name}", f"{line}줄: {message}"))
        for line, function in _find_hand_state_functions(file.code):
            list_violation.append(("statePair", f"{path}|{function}", f"{line}줄: 상태 바이트 함수 {function} 가 칸을 손으로 맞춘다 — 값 형식에 `SW_DECLARE_STATE_IO()` 를 달고 그 `writeState` · `readState` 로 싣는다"))
    if path.endswith(".cpp"):
        for function, line in _find_literal_names(code):
            list_violation.append(("frameIntern", f"{path}|{function}", f"프레임 함수({function})에서 리터럴로 이름을 만든다 — 함수 안 static const 로 옮긴다: {line}"))
    for function in sorted(set(_find_clearing_reads(file.code))):   # 문자 상수 '{' 가 함수 끝을 밀지 않게 문자열까지 지운 글
        list_violation.append(("clearBeforeRead", f"{path}|{function}", f"읽기 함수({function})가 `*this` 를 기본값으로 비운다 — 진 다시 읽기가 쓰던 값을 지운다. StagedRead::into 나 지역 값에 읽고 끝에서 옮긴다"))
    for match in ERROR_TEXT_PATTERN.finditer(file.code):
        list_violation.append(("errorText", path, f"{get_line_of(file.code, match.start())}줄: Error 를 message() · detail() 로 펼친다 — `%#` 에 Error 를, 글이면 toString( error ), 감싸기는 Error( kind, \"문장\", 안쪽 ), 맥락은 prependDetail"))
    return list_violation


def _find_problems(found: Mapping[str, list[tuple[str, str, str]]], table: ExceptionTable, whole_repo: bool = True) -> list[str]:
    list_problem = [f"{path}: {message} (예외는 {table.path} 의 _{rule} 에 '{key}' 와 까닭)"
                    for path, list_violation in found.items() for rule, key, message in list_violation if not table.allows("_" + rule, key)]
    return list_problem + table.list_problems(whole_repo)


class HandWrittenPart(RulePart):
    key = "handWritten"

    roots = (SOURCE_ROOT,)
    suffixes = ENGINE_CPP_SUFFIXES
    skip_parts = SKIP_THIRD_PARTY
    skip_tests = True

    def inspect(self, file: SourceFile) -> list[tuple[str, str, str]]:
        return _collect_violations(file) + _find_state_facts(file.path, file.code)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[tuple[str, str, str]]]) -> list[str]:
        violations = {path: [item for item in items if item[0] not in STATE_FACTS] for path, items in found.items()}
        # 선언은 헤더, 등록은 다른 파일이라 저장소 전체를 볼 때만 판정한다(일부만 보면 거짓 양성이다).
        unregistered = _find_unregistered_state(found) if scope.whole_repo else []
        return _find_problems(violations, self.load_exceptions(*SECTIONS), scope.whole_repo) + unregistered

    def self_check(self) -> None:
        def violations(path: str, text: str) -> list[tuple[str, str, str]]:
            return _collect_violations(SourceFile(path, text))

        def problems(path: str, text: str, **sections: dict[str, str]) -> list[str]:
            return _find_problems({path: violations(path, text)}, ExceptionTable.make(self.id, **{**{section: {} for section in SECTIONS}, **sections}))

        same = 'const utf8* f( Kind k ) { switch ( k )\n{\ncase Kind::Aa: return "Aa";\ncase Kind::Bb: return "Bb";\n}\n}'
        other = 'const utf8* f( Kind k ) { switch ( k )\n{\ncase Kind::Aa: return "aa";\ncase Kind::Bb: return "Bb";\n}\n}'
        filtered = 'const utf8* f( Kind k ) { switch ( k )\n{\ncase Kind::Aa: return "Aa";\ncase Kind::Bb: return "Bb";\ndefault: return nullptr;\n}\n}'
        assert _find_same_spelling_switches(same) == ["Kind"]
        assert _find_same_spelling_switches(other) == []
        assert _find_same_spelling_switches(filtered) == []
        assert len(problems("Source/A/a.cpp", same)) == 1
        assert problems("Source/Core/a.cpp", same) == []
        assert problems("Source/A/a.cpp", same, _enumNameSwitch={"Source/A/a.cpp|Kind": "이유"}) == []
        stale = problems("Source/A/a.cpp", "int x;", _enumNameSwitch={"Source/A/a.cpp|Kind": "이유"})
        assert len(stale) == 1 and "낡은" in stale[0], stale
        validator = ("static expected<void> validateX( const AutomationStep& step )\n{\n    const expected<MyParams> read = step.readProperties<MyParams>();\n"
                     "    if ( read.has_value() == false )\n        return unexpected( read.error() );\n    return {};\n}")
        assert [v[0] for v in violations("Source/A/a.cpp", validator)] == ["oneLineValidator"]
        dropping ="bool A::loadFromAsset( const AssetID& assetID )\n{\n    string text;\n    if ( AssetIO::readTextAsset( assetID, text ) == false )\n        return false;\n    return loadFromDetachedText( text, assetID.view() );\n}"
        carrying = dropping.replace("loadFromDetachedText( text, assetID.view() )", "loadComposed( text, assetID.view(), AssetComposeContext::forType( *StaticType() ).withAsset( assetID ) )")
        assert _find_id_dropping_entrances(dropping) == ["A::loadFromAsset"], _find_id_dropping_entrances(dropping)
        assert _find_id_dropping_entrances(carrying) == []
        other_name = "bool B::loadFromPack( const DataPath& root )\n{\n    string text;\n    if ( AssetIO::readTextAsset( AssetID{ path }, text ) == false )\n        return false;\n    return loadFromDetachedText( text, path );\n}"
        assert _find_id_dropping_entrances(other_name) == ["B::loadFromPack"], "이름이 loadFromAsset 이 아니어도 입구다"
        passing = "bool C::loadDesc( const AssetID& assetID )\n{\n    string text;\n    if ( AssetIO::readTextAsset( assetID, text ) == false )\n        return false;\n    return parseDesc( assetID.view(), assetID, text );\n}"
        assert _find_id_dropping_entrances(passing) == [], "읽은 id 를 그대로 넘기면 싣는 것이다"
        calling = "void D::f()\n{\n    if ( E::loadThing( x ) )\n    {\n        AssetIO::readTextAsset( AssetID{ p }, t );\n    }\n}"
        assert _find_id_dropping_entrances(calling) == [], "호출은 입구가 아니다"
        child = "const ProcessCommand command = ProcessCommand::at( *executable, std::move( listArgument ) );"
        assert [v[0] for v in violations("Source/Editor/a.cpp", child)] == ["engineChildCommand"]
        assert violations("Source/Editor/a.cpp", "ProcessCommand::forEngineChild( parent, path, {} );") == []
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
        assert violations("Source/Editor/Common/Widgets/a.cpp", sized) == [] and violations("Source/Engine/a.cpp", sized) == [], "위젯 안 · 에디터 밖은 보지 않는다"
        floatSize = "struct D { float32 _rounding{ 8.0f }; float32 measureWidth( float32 columns ); void f( float32 maxWidth ); float32 sizeRatio; };"
        assert [v[1] for v in violations("Source/Editor/Common/GUI/a.h", floatSize)] == ["Source/Editor/Common/GUI/a.h|_rounding", "Source/Editor/Common/GUI/a.h|maxWidth"]
        assert violations("Source/Editor/Common/GUI/a.cpp", floatSize) == [] and violations("Source/Editor/Panels/a.h", floatSize) == [], "위젯 폴더의 헤더만 본다"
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
                       'return unexpected( Error{ e.kind(), e.messageText(), where }.appendDetail( ": " ).appendDetail( e.detail() ) );'):
            assert [v[0] for v in violations("Source/A/a.cpp", spread)] == ["errorText"], spread
        for folded in ('SW_LOG_ERROR_ID( "A.B", "x %#", e );', 'string text( error.message() );\nif ( error.detail().empty() == false ) {}',
                       'Error{ kind, pMessage, cause.message() }', '// "%# (%#)", e.message(), e.detail()', 'f( e.message(), "a, b", e.detail() );'):
            assert violations("Source/A/a.cpp", folded) == [], folded
        # 기계의 경로 글
        for local in ('f( "D:/Repo/a.txt" );', 'f( "c:\\\\temp\\\\a" );', 'f( L"/home/u/a" );', 'f( "/Users/u/a" );'):
            assert [v[0] for v in violations("Source/A/a.cpp", local)] == ["localPathLiteral"], local
        for portable in ('f( "https://example.com/a" );', 'f( "Source/A/a.cpp" );', '// "D:/Repo"', 'f( "%s:\\n" );', 'f( "/homepage" );'):
            assert violations("Source/A/a.cpp", portable) == [], portable
        # 상태를 선언하고 코덱에 올리지 않은 컴포넌트
        declaring = "class SW_GAME_API ABComponent : public Component\n{\n    SW_DECLARE_STATE_IO_IN_PLACE();\n};\n"
        declared = _find_state_facts("Source/A/a.h", declaring)
        assert len(_find_unregistered_state({"Source/A/a.h": declared})) == 1
        for registration in ('const StatefulComponentAutoRegister<ABComponent> s_r{ "ABComponent" };', "getStateSnapshot().registerStatefulComponent<sw::ABComponent>();"):
            assert _find_unregistered_state({"Source/A/a.h": declared, "Source/A/a.cpp": _find_state_facts("Source/A/a.cpp", registration)}) == [], registration
        assert _find_state_facts("Source/A/a.h", "class ABComponent;\nstruct V\n{\n    SW_DECLARE_STATE_IO();\n};\n") == [], "앞 선언 · 값 형식은 컴포넌트가 아니다"
