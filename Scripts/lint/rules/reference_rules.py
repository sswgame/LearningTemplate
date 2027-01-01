"""
Scripts/lint/rules/reference_rules.py

가리키는 것이 있는지 보는 규칙 — 쿠킹 루트(`cooked-roots`), 기능 참조(`feature-refs`), 셰이더(`shaders`). 콘텐츠 폴더는 `verify/check_content.py` 가 본다.
"""

from __future__ import annotations

import hashlib
import json
import os
import re
from dataclasses import dataclass, field
from typing import Any, Callable, Iterable, Mapping, Sequence

from common import cpp_text, project_constants
from common.command_output import Problem, Severity
from common.config_file import read_json
from common.include_graph import QUOTED_INCLUDE
from common.content_layout import LAYOUT, find_scenario_uses
from common.cpp_text import (CPP_TOKEN, DEV_COMMAND, DEV_HUD, DEV_STEP, DEV_WATCH, DevRegistration, REFLECTED_ENTRY, find_dev_registrations, find_reflected_dev_entries,
                             get_line_of, is_reflection_input, match_brace, match_paren, read_xml_catalog_roots, strip_code)
from common.file_store import lock_shared_file
from common.project_constants import CONTENT_FOLDERS_FILE, ENGINE_CPP_TABLE_SUFFIXES, FILE_CATALOG_REFERENCE_TABLE, SHADER_SOURCE_EXTENSIONS, is_shader_source
from common.project_paths import CODE_ROOTS, SKIP_THIRD_PARTY, SOURCE_ROOT, TEST_ROOT, THIRD_PARTY_FOLDER, is_test_path
from common.repo_index import Facts, LintScope, compute_version, get_cache_root, get_repo_digest, list_repo_files, open_facts, read_text, write_json
from lint.lint_rule import ExceptionTable, LintRule, RulePart, SourceFile
from lint.rules import flag_pairs


def _find_repeated_cooked_rows(map_root: Mapping[str, list[str]], table_text: str) -> list[str]:
    set_cooked = set(re.findall(r'<Cooked root="(\w+)"', table_text))
    return [Problem(f"`<Cooked root=\"{root}\"/>` 줄을 지운다 — {path} 의 kXMLRootName 선언을 configure 가 쿠킹 루트로 굽는다(다시 적으면 겹친 줄이라 표가 읽히지 않는다)", FILE_CATALOG_REFERENCE_TABLE)
            for path, list_root in map_root.items() for root in list_root if root in set_cooked]


class CookedRootsRule(LintRule):
    """`XMLCatalog` 프레임의 루트를 쿠킹 줄로 다시 적었는가. 프레임 루트는 선언(`kXMLRootName`)을 configure 가 엔진에 굽고(`generators/cmake_tables.py`), 표에 겹쳐 적은 줄은
    실행해야(표 읽기 오류) 드러난다. shortcut: 헤더의 선언만 본다(.cpp 안에 선언한 프레임은 지금 없다). 생기면 `suffixes` 에 더한다."""

    id = "cooked-roots"
    group = "참조"
    blocks = "헤더가 선언한 쿠킹 루트를 표에 다시 적은 것"
    why_not_type = "표는 데이터라 컴파일러가 C++ 선언과 견주지 못한다"
    roots = (SOURCE_ROOT,)
    suffixes = (".h",)
    inputs = (FILE_CATALOG_REFERENCE_TABLE,)
    caches_inspect = True   # 소스 헤더를 모두 읽는 규칙이라 저장소 전체 실행이 결과를 다시 쓴다

    def inspect(self, file: SourceFile) -> list[str]:
        return read_xml_catalog_roots(file.text) or []   # 읽지 못한 선언은 configure 가 멈춘다

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        return _find_repeated_cooked_rows(found, read_text(self.root / FILE_CATALOG_REFERENCE_TABLE) or "") if found else []

    def self_check(self) -> None:
        assert len(_find_repeated_cooked_rows({"a.h": ["A", "B"]}, '<Cooked root="A"/><Cooked root="Chart"/>')) == 1
        assert read_xml_catalog_roots('    static constexpr const utf8* kXMLRootName = "A";\n * static constexpr const utf8* kXMLRootName = "Doc";\n') == ["A"]
        assert read_xml_catalog_roots("    static constexpr const utf8* kXMLRootName = kOther;\n") is None


# ------------------------------------------------------------------------------
# 만들어 두고 아무 데도 싣지 않은 기능을 잡는다 — 리플렉션 컴포넌트 · 감시 값 · 개발 명령마다 콘텐츠 · 시나리오 · 코드의 참조를 세어 0 이면 위반이다.
# 왜 린트인가. "쓰는 곳이 있다" 는 형식이 말할 수 없다(컴포넌트는 데이터가 이름으로 부른다). 그래서 이 틈만 글로 본다. 근본 원인은 기능을 "코드 + 단위 테스트" 까지만 만들고
# 사용처를 완료 조건에 두지 않은 것이다.
#
# - 컴포넌트: `REFLECT` 가 붙은 `*Component`(테스트 제외). 참조 = `Content` 글 파일의 그 이름, 코드(테스트 제외)의 `addComponent<이름>`, 그 이름을 기반으로 삼은 클래스.
# - 감시 값: `SW_AUTOMATION_*WATCH` 와 반사 메타데이터 `PROPERTY | FUNCTION( Watch = "이름" )`. 참조 = 시나리오의 `watch="이름"`, 등록 줄 밖 코드 · 스크립트의 `"이름"` 글자.
# - 개발 명령: `SW_DEV_*COMMAND` 와 `FUNCTION( DevCommand = "이름" )`. 참조 = 시나리오 `line="…"` 의 낱말, 등록 줄 밖 코드 · 스크립트 글자의 첫 낱말.
#   등록 줄은 `common.cpp_text.find_dev_registrations` 한 곳이 읽는다(설명 글의 `;` · 괄호에 끊기지 않는다). 정의한 파일의 글자는 그 이름의 참조가 아니다 —
#   명령의 답 글(`"cheat.heal healed …"`)이 제 명령을 쓰이는 것으로 만들었다.
# - 자동화 단계: `SW_AUTOMATION_STEP`. 참조 = 시나리오의 태그(`<이름 …>`, 주석 제외), 테스트 코드 글자 안의 태그.
# - 디버그 HUD 섹션 · 분류: `SW_DEBUG_HUD_SECTION | CATEGORY`. 참조 = 시나리오 `line="hud… <이름>"` 의 낱말(`hud.print` · `hud.csv` · `hud <분류> on`).
# - 등록 없는 명령 함수: 명령 모양(`static DevCommandResult f( const vector<string>& )`)의 함수가 그 파일에서 정의 말고 한 번도 불리지 않으면 위반이다 —
#   `*DevCommands.cpp` 를 기능 파일로 합칠 때(165e16647c) `SW_DEV_COMMAND` 줄만 빠져 치트 명령 아홉이 함수만 남았는데, 익명 구조체의 static 멤버는 컴파일러가 경고하지 않는다.
# - 낡은 기대 로그 id(방향이 거꾸로, 참조가 정의를 요구한다): `SW_EXPECT_LOG( "X" )` · 시나리오 `<ExpectLog id="X">` · `<AllowLog id="X">` 의 X 가 정의에 없으면 위반이다 —
#   id 를 바꾸거나 지우면 기대가 조용히 무의미해진다(`docs/agents/Testing.md` 시나리오). 정의 = 테스트 밖 C++ 의 id 모양(`영역.사건`) 글자 리터럴 전부(주석 · `SW_EXPECT_LOG` 인자 제외),
#   테스트(`is_test_path`) 안에서는 `SW_*_ID( "X"` 의 첫 인자. 로그 매크로만 보지 않는 까닭: id 는 `addErrorWithID` · `report` · `parseBoolToken` · `#define SW_LOG_ID_…` 같은 도우미를 거쳐
#   매크로에 닿아(`"" id` 이어 붙이기) 매크로 자리에는 이름만 남는다. 실행 중에 이어 붙인 id 는 리터럴이 없으니 예외 표(`_logIDs`)에 까닭과 함께 둔다.
#
# 예외는 데이터 한 곳(`Scripts/lint/tables/FeatureRefs.json`, 칸마다 이름 → 까닭)에 둔다. 까닭이 비었거나, 이제 참조가 생겼거나, 정의가 사라진 예외도 위반이다 — 표 형식(`lint_rule.ExceptionTable`)이 판정이 묻지 않은 줄을 낡은 예외로 낸다.
#
# `py -3 -m Scripts lint feature-refs [--self-check]` 로 돌리고, 커밋 훅이 돌린다.
# ------------------------------------------------------------------------------
RULE_ID = "feature-refs"
SECTIONS = ("_folders", "_components", "_watches", "_devCommands", "_steps", "_hudSections", "_logIDs")
CONTENT_EXTENSIONS = (".xml", ".json")
SCRIPT_EXTENSIONS = (".py", ".cmake", ".sh", ".txt")

CLASS_PATTERN = re.compile(r'^\s*class\s+(?:SW_\w+\s+)?(\w+Component)\b[^;{]*?:\s*(?:public|private|protected)\s+([\w:]+)', re.M)
BASE_PATTERN = re.compile(r'^\s*(?:class|struct)\s+(?:SW_\w+\s+)?\w+\b[^;{(]*?:\s*(?:public|private|protected)\s+(?:\w+::)*(\w+Component)\b', re.M)
ADD_COMPONENT_PATTERN = re.compile(r'addComponent<\s*(?:\w+::)*(\w+Component)\s*>')
COMMAND_RUNNER_PATTERN =re.compile(r'static\s+DevCommandResult\s+(\w+)\(\s*const\s+vector<string>&\s*\w+\s*\)')
HUD_COMMAND_PREFIX = "hud"   # `hud` · `hud.print` · `hud.csv` · `hud.sort` — 뒤 낱말이 섹션 · 분류 이름이다
WORD_PATTERN = re.compile(r'[A-Za-z_]\w*')
LITERAL_PATTERN = re.compile(r'"([A-Za-z][\w.]*)(?:[ "])')
REFLECT_LOOK_BACK_LINES = 6
LOG_ID_SHAPE = re.compile(r'[A-Za-z]\w*(?:\.\w+)+')
LOG_ID_CALL_PATTERN = re.compile(r'\bSW_\w+_ID\(\s*"([^"]*)"')
EXPECT_LOG_PATTERN = re.compile(r'\bSW_EXPECT_LOG\(\s*"([^"]*)"\s*\)')


@dataclass
class Sources:
    """훑을 글 묶음 — 테스트가 파일 없이 넣을 수 있게 내용으로 든다."""

    dict_header: dict[str, str] = field(default_factory=dict)      # 경로 → 글(테스트 밖 C++)
    dict_test_code: dict[str, str] = field(default_factory=dict)    # 경로 → 글(테스트 C++)
    dict_content: dict[str, str] = field(default_factory=dict)     # 경로 → 글(Content 글 파일)
    dict_script: dict[str, str] = field(default_factory=dict)      # 경로 → 글(Scripts · Test/Integration · CMake)


def _classify_path(relative: str) -> str | None:
    """파일이 드는 묶음(`Sources` 의 칸 이름) — 훑지 않는 파일은 None."""
    suffix = os.path.splitext(relative)[1].lower()   # 저장소 파일 모두(약 1.7 만)를 커밋마다 고르므로 Path 를 만들지 않는다
    if suffix in ENGINE_CPP_TABLE_SUFFIXES and is_test_path(relative):
        return "dict_test_code"
    if relative.startswith(CODE_ROOTS) and suffix in ENGINE_CPP_TABLE_SUFFIXES:
        return "dict_header"
    if suffix in CONTENT_EXTENSIONS and LAYOUT.is_asset_path(relative):
        return "dict_content"
    if relative.startswith(("Scripts/", "Test/Integration/")) and suffix in SCRIPT_EXTENSIONS and relative not in ("Scripts/lint/rules/reference_rules.py", "Scripts/verify/check_content.py"):
        return "dict_script"
    return None


def _strip_registrations(text: str, list_registration: list[DevRegistration]) -> str:
    """등록 줄(@p list_registration 의 자리)과 반사 메타데이터를 뺀 글 — 등록 줄 안의 이름 · 사용법 글은 참조가 아니다."""
    list_piece: list[str] = []
    copied = 0
    for registration in list_registration:
        list_piece.append(text[copied:registration.start])
        copied = max(copied, registration.end)
    list_piece.append(text[copied:])
    return REFLECTED_ENTRY.sub("", "".join(list_piece))


def _find_hud_words(list_command_line: list[str]) -> list[str]:
    """시나리오 명령 줄에서 `hud…` 명령 뒤의 낱말 — 섹션 · 분류 이름이 여기 있다(다른 프로세스로 넘기는 줄 `netplay.command clients hud.print x` 도 같다)."""
    list_word: list[str] = []
    for line in list_command_line:
        list_part = line.split()
        hud_index = next((index for index, part in enumerate(list_part) if part.startswith(HUD_COMMAND_PREFIX)), None)
        if hud_index is not None:
            list_word += list_part[hud_index + 1:hud_index + 2]   # 첫 낱말만 — 뒤는 거르개 · 행 이름이다(`hud.print levels objects`)
    return list_word


def _extract_facts(bucket: str, path: str, text: str) -> dict[str, list[str]]:
    """파일 하나의 사실 — 정의(컴포넌트 · 감시 값 · 명령 · 단계 · HUD 섹션), 참조(컴포넌트 이름 · 글자 첫 낱말 · 시나리오 낱말 · 태그), 등록 없는 명령 함수. 색인(`repo_index`)에 둔다."""
    facts: dict[str, list[str]] = {}
    list_registration = find_dev_registrations(text) if bucket != "dict_content" else []
    if bucket == "dict_header":
        if is_reflection_input(path, text):   # 헤더 · .cpp(`<이름>.cpp.gen.inl`) — 생성 단계와 같은 판정
            facts["component"] = [match.group(1) for match in CLASS_PATTERN.finditer(text)
                                  if any("REFLECT(" in line for line in text[:match.start()].splitlines()[-REFLECT_LOOK_BACK_LINES:])]
        if not (path.endswith("AutomationWatchRegistration.h") or path.endswith("AutomationComponentWatch.h")):   # 매크로 정의 자체
            facts["watch"] = [registration.name for registration in list_registration if registration.category == DEV_WATCH] + find_reflected_dev_entries(text, "Watch")
            facts["command"] = [registration.name for registration in list_registration if registration.category == DEV_COMMAND] + find_reflected_dev_entries(text, "DevCommand")
            facts["step"] = [registration.name for registration in list_registration if registration.category == DEV_STEP]
            facts["hud"] = [registration.name for registration in list_registration if registration.category == DEV_HUD]
        facts["componentReference"] = ADD_COMPONENT_PATTERN.findall(text) + BASE_PATTERN.findall(text)
        facts["lostRunner"] = [match.group(1) for match in COMMAND_RUNNER_PATTERN.finditer(text) if len(re.findall(rf"\b{match.group(1)}\b", text)) < 2]
        facts["logID"] = sorted({body for match in CPP_TOKEN.finditer(EXPECT_LOG_PATTERN.sub("", text))
                                 if (body := match.group("body")) is not None and LOG_ID_SHAPE.fullmatch(body)})
    if bucket == "dict_test_code":
        facts["logID"] = LOG_ID_CALL_PATTERN.findall(text)   # 테스트가 스스로 내는 로그만 — 테스트 글자 표는 정의가 아니다
        facts["logReference"] = EXPECT_LOG_PATTERN.findall(text)
        # 테스트가 시나리오 글을 글자로 지어 단계를 돌린다(`"<Fail reason=…/>"` · 원시 문자열) — 글자 안의 태그만 본다(`vector<string>` 은 태그가 아니다).
        facts["stepUse"] = sorted({tag for match in CPP_TOKEN.finditer(text) if match.group(0)[0] in '"R' for tag in find_scenario_uses(match.group(0)).step})
    if bucket in ("dict_header", "dict_test_code", "dict_script"):
        facts["literal"] = sorted(set(LITERAL_PATTERN.findall(_strip_registrations(text, list_registration))))
    if bucket == "dict_content":
        facts["componentReference"] = sorted({word for word in WORD_PATTERN.findall(text) if word.endswith("Component")})
        if path.endswith(".scenario.xml"):
            uses = find_scenario_uses(text)
            facts["scenarioWatch"] = uses.watch
            facts["commandWord"] = [word for line in uses.command_line for word in line.split()]
            facts["hudWord"] = _find_hud_words(uses.command_line)
            facts["stepUse"] = sorted(set(uses.step))
            facts["logReference"] = uses.log_id
    return facts


DEFINE_KEYS = ("component", "watch", "command", "step", "hud", "logReference")   # 짝이 있어야 하는 이름(경로와 함께) — 로그 id 는 참조 쪽이 정의를 요구한다
COLLECT_KEYS = ("componentReference", "literal", "scenarioWatch", "commandWord", "stepUse", "hudWord", "logID")
OWN_LITERAL_KEYS = ("watch", "command")   # 이 정의의 이름과 같은 제 파일의 글자는 참조로 세지 않는다


def _fold_tokens(path: str, facts: dict[str, list[str]]) -> list[str]:
    """파일 하나의 사실을 판정이 쓰는 토큰으로 — 정의(이름 · 경로), 참조 낱말(경로 없이), 등록 없는 명령 함수(경로 · 차례). 요약은 이 토큰의 수다."""
    list_token = [f"D	{key}	{name}	{path}" for key in DEFINE_KEYS for name in facts.get(key, ())]   # 탭으로 가른다 — 이름 · 경로에 탭은 없다
    # 정의한 파일의 글자는 그 이름의 참조가 아니다 — 명령의 답 글이 제 이름으로 시작해도(`"cheat.heal healed …"`) 부르는 곳이 생긴 것이 아니다.
    set_own_name = {name for key in OWN_LITERAL_KEYS for name in facts.get(key, ())}
    for key in COLLECT_KEYS:
        set_name = set(facts.get(key, ()))
        if key == "literal":
            set_name -= set_own_name
        list_token += [f"C	{key}	{name}" for name in sorted(set_name)]
    list_token += [f"L	{path}	{index}	{name}" for index, name in enumerate(facts.get("lostRunner", ()))]
    return list_token


def _evaluate_facts(map_fact: dict[str, dict[str, list[str]]], table: ExceptionTable) -> list[Problem]:
    """저장소 전체 사실(경로 → 사실, 경로 순)로 참조 0 을 가린다 — 자체 검사의 입구. 커밋 훅은 접은 요약(`_evaluate_summary`)을 쓴다."""
    return _evaluate_summary([token for path, facts in sorted(map_fact.items()) for token in _fold_tokens(path, facts)], table)


def _evaluate_summary(list_token: Iterable[str], table: ExceptionTable) -> list[Problem]:
    """요약 토큰으로 참조 0 을 가린다 — 참조는 어느 파일에서 와도 되므로 판정은 늘 전체(의 요약)로 낸다."""
    map_define: dict[str, dict[str, str]] = {key: {} for key in DEFINE_KEYS}
    map_collect: dict[str, set[str]] = {key: set() for key in COLLECT_KEYS}
    list_lost: list[tuple[str, int, str]] = []
    for token in list_token:
        row = token.split("	")
        if row[0] == "D":
            _, key, name, path = row
            map_define[key][name] = max(path, map_define[key].get(name, path))   # 같은 이름은 경로 순으로 뒤 파일이 이긴다
        elif row[0] == "C":
            map_collect[row[1]].add(row[2])
        else:
            list_lost.append((row[1], int(row[2]), row[3]))

    def collect(key: str) -> set[str]:
        return map_collect[key]

    def define(key: str) -> dict[str, str]:
        return map_define[key]

    list_problem: list[Problem] = []
    dict_component = define("component")
    set_component_reference = collect("componentReference")
    for name, path in sorted(dict_component.items()):
        if name in set_component_reference or table.allows("_components", name):
            continue
        folder = next((folder for folder in table.get("_folders") if path.startswith(folder + "/")), None)
        if folder is not None:
            table.mark_used("_folders", folder)
            continue
        list_problem.append(Problem(f"컴포넌트 {name} 를 콘텐츠도 코드도 쓰지 않는다 — 배치하거나 {table.hint('_components')}", path))

    dict_watch = define("watch")
    dict_command = define("command")
    set_literal = collect("literal")
    set_watch_reference = collect("scenarioWatch") | set_literal
    set_command_reference = collect("commandWord") | set_literal
    for name, path in sorted(dict_watch.items()):
        if name not in set_watch_reference and not table.allows("_watches", name):
            list_problem.append(Problem(f"감시 값 {name} 를 아무도 읽지 않는다 — 판정에 쓰거나 지우거나 {table.hint('_watches')}", path))
    for name, path in sorted(dict_command.items()):
        if name not in set_command_reference and not table.allows("_devCommands", name):
            list_problem.append(Problem(f"개발 명령 {name} 를 자동화가 부르지 않는다 — 시나리오로 잇거나 {table.hint('_devCommands')}", path))
    set_step_reference = collect("stepUse")
    for name, path in sorted(define("step").items()):
        if name not in set_step_reference and not table.allows("_steps", name):
            list_problem.append(Problem(f"자동화 단계 {name} 를 쓰는 시나리오 · 테스트가 없다 — 쓰는 시나리오를 두거나 지우거나 {table.hint('_steps')}", path))
    set_hud_reference = collect("hudWord")
    for name, path in sorted(define("hud").items()):
        if name not in set_hud_reference and not table.allows("_hudSections", name):
            list_problem.append(Problem(f"디버그 HUD 섹션 {name} 를 찍는 시나리오가 없다 — `hud.print {name}` 로 잇거나 {table.hint('_hudSections')}", path))
    dict_log_reference = define("logReference")
    set_log_id = collect("logID")
    for name, path in sorted(dict_log_reference.items()):
        if name not in set_log_id and not table.allows("_logIDs", name):
            list_problem.append(Problem(f"기대 로그 id {name} 를 내는 코드가 없다(바꿨거나 지웠다) — 지금 id 로 고치거나 기대를 지우거나 {table.hint('_logIDs')}", path))
    for path, _, name in sorted(list_lost):
        list_problem.append(Problem(f"명령 함수 {name} 를 등록(SW_DEV_COMMAND)도 호출도 하지 않는다 — 등록 줄을 되살리거나 함수를 지운다", path))
    # 참조는 어느 파일에서 와도 되므로 판정은 늘 전체 요약이다. 낡은 줄(이제 참조 · 정의가 생겼거나 이름이 사라진 줄)도 늘 센다.
    return list_problem + table.list_problems(whole_repo=True)


def find_feature_ref_problems(sources: Sources, table: ExceptionTable) -> list[Problem]:
    map_fact = {path: _extract_facts(bucket, path, text) for bucket in ("dict_header", "dict_test_code", "dict_content", "dict_script")
               for path, text in getattr(sources, bucket).items()}
    return _evaluate_facts(map_fact, table)


def make_table(**sections: dict[str, str]) -> ExceptionTable:
    """판정 테스트의 표 — 빠진 칸은 빈 칸이다."""
    return ExceptionTable.make(RULE_ID, **{**{section: {} for section in SECTIONS}, **sections})


class FeatureRefsRule(LintRule):
    id = "feature-refs"
    group = "참조"
    blocks = "참조 0 인 컴포넌트 · 감시 값 · 개발 명령 · 자동화 단계 · 디버그 HUD 섹션, 정의 없는 기대 로그 id, 읽기만 하고 아무도 세우지 않는 게임 플래그"
    why_not_type = "쓰는 곳 · 내는 곳이 있는지는 형식이 말하지 못한다"
    tables = ("",)
    result_inputs = (CONTENT_FOLDERS_FILE,)   # `_classify_path` 가 `LAYOUT` 으로 콘텐츠 에셋을 가린다. 표의 주인은 check-content 라 판에만 넣는다

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        """커밋 훅은 훑는 파일이 바뀌었을 때만 돈다(지운 파일 포함 — 참조를 지우면 참조 0 이 생긴다)."""
        if not scope.whole_repo and not any(_classify_path(path) for path in (*scope.list_file, *scope.list_removed)):
            return []
        # 저장소에 있는 파일만 본다(git 이 아는 파일 — 빌드 산출물 · 임포트 산출물을 줍지 않는다). 내용이 바뀐 파일만 다시 읽고(`repo_index`), 판정은 접은 토큰만 읽는다.
        # 훑을 파일은 경로만으로 정해져 파일 목록이 그대로인 커밋은 지난번 목록을 꺼낸다 — 저장소 2 만 2 천 경로를 커밋마다 가리는 데 30 ~ 60 ms 였다(2026-12-28).
        list_path = self.remember(scope, "paths", (get_repo_digest(self.root),), lambda: [path for path in list_repo_files(self.root) if _classify_path(path) is not None])
        facts = open_facts(self.root, "feature-refs", [__file__, cpp_text.__file__, project_constants.__file__, str(LAYOUT.table_path)], list_path,
                           lambda path, text: _extract_facts(_classify_path(path), path, text), errors="ignore", contribute=_fold_tokens)
        # 정의 · 참조 토큰과 예외 표(규칙의 판)가 그대로면 다시 가리지 않는다.
        list_problem = self.remember(scope, "", (facts.digest,), lambda: _evaluate_summary(list(facts.summary), self.load_exceptions(*SECTIONS)))
        if not scope.whole_repo:
            return list_problem
        # 플래그의 세움 · 읽음 짝은 데이터와 선언 전부를 봐야 안다 — 묶음 검증(`lint --all`)에서만 돈다. 세우기만 하는 플래그는 알리기만 한다.
        return list_problem + flag_pairs.find_repo_flag_problems(self.root, list_repo_files(self.root))

    def self_check(self) -> None:
        """규칙 자체의 테스트 — 저장소를 읽지 않는다."""
        sources = Sources()
        sources.dict_header["Source/A/Used.h"] = 'REFLECT( Category = "A" )\nclass SW_API UsedComponent : public Component\n{\n};\n'
        sources.dict_header["Source/A/Lonely.h"] = 'REFLECT()\nclass SW_API LonelyComponent : public Component\n{\n};\n'
        sources.dict_header["Source/A/Base.h"] = 'REFLECT()\nclass SW_API BaseThingComponent : public Component\n{\n};\nclass DerivedOne : public BaseThingComponent\n{\n};\n'
        sources.dict_header["Source/A/Plain.h"] = 'class SW_API PlainComponent : public Component\n{\n};\n'
        sources.dict_header["Source/A/Coded.h"] = 'REFLECT()\nclass CodedComponent : public Component\n{\n};\n'
        sources.dict_header["Source/A/Spawner.cpp"] = 'void f( GameObject& o ) { o.addComponent<CodedComponent>(); }\n'
        sources.dict_header["Source/A/W.cpp"] = ('SW_AUTOMATION_WATCH( a, "A.Read", "tip", &read );\nSW_AUTOMATION_WALL_WATCH( b,\n "A.Unread", "tip", &read );\n'
                                                'SW_DEV_COMMAND( c, "cmd.used", "cmd.used", "tip", &run );\nSW_DEV_COMMAND( d, "cmd.alone", "cmd.alone <x>",\n "tip", &run );\n'
                                                'SW_DEV_COMMAND( e, "cmd.sent", "cmd.sent", "tip", &run );\n'
                                                # 설명 글의 `;` · 괄호에 등록 줄이 끊기지 않는다(끊기면 정의로 세지 않아 참조 0 이 통과했다). 씬 명령도 명령이다.
                                                'SW_AUTOMATION_WATCH( s, "A.Semicolon", "shown; -1 when closed (see)", &read );\n'
                                                'SW_DEV_COMMAND( sc, "cmd.scene", "cmd.scene", "tip", &run );\n'
                                                # 정의한 파일의 답 글은 제 명령의 참조가 아니다.
                                                'SW_DEV_COMMAND( r, "cmd.reply", "cmd.reply", "tip", &run );\nDevCommandResult reply() { return ok( "cmd.reply done" ); }\n'
                                                'SW_AUTOMATION_STEP( u, "UsedStep", &run, schema, desc, Simulation );\nSW_AUTOMATION_STEP( v, "LonelyStep", &run, schema, desc, Simulation );\n'
                                                'SW_AUTOMATION_STEP( t, "TestedStep", &run, schema, desc, Simulation );\n'
                                                'SW_DEBUG_HUD_SECTION( h, "usedhud", "Used", 0, 0, &draw );\nSW_DEBUG_HUD_CATEGORY( i, "lonelyhud", "Lonely", 0, 0, &draw, nullptr, nullptr );\n')
        sources.dict_header["Source/A/Sender.cpp"] = 'void g() { send( "cmd.sent 1" ); }\n'   # 다른 파일이 보내는 명령은 쓰이는 것이다
        sources.dict_test_code["Test/Unit/A/TestStep.cpp"] = 'void t() { run( "<TestedStep frames=\\"1\\"/>" ); vector<LonelyStep> list; }\n'
        sources.dict_header["Source/A/Cmd.cpp"] = ('struct I { static DevCommandResult runLost( const vector<string>& listArgument ) { return string{}; }\n'
                                                  ' static DevCommandResult runKept( const vector<string>& listArgument ) { return string{}; } };\n'
                                                  'SW_DEV_COMMAND( k, "cmd.kept", "cmd.kept", "tip", &I::runKept );\n')
        # 반사 메타데이터도 정의다. 툴팁 글 안의 괄호에 덩이가 끊기지 않고, 덩이 안의 이름 글자는 참조로 세지 않는다.
        sources.dict_header["Source/A/Reflected.h"] = ('PROPERTY( NoSave, Tooltip = "count (of things)", Watch = "A.Field" )\nuint32 _count;\n'
                                                      'FUNCTION( DevCommand = "cmd.reflected", Tooltip = "t" )\nvoid run();\n'
                                                      'FUNCTION( Watch = "A.Lonely", Tooltip = "t" )\nuint32 get() const;\n')
        sources.dict_content["Content/x.scene.xml"] = "<UsedComponent/>\n"
        sources.dict_content["Content/x.scenario.xml"] = ('<Expect watch="A.Read" equals="1"/>\n<Expect watch="A.Field" equals="1"/>\n'
                                                          '<DevCommand line="netplay.command clients cmd.used 3"/>\n<DevCommand line="cmd.kept"/>\n'
                                                          '<UsedStep frames="1"/>\n<!-- <LonelyStep/> 는 주석이라 쓰는 것이 아니다 -->\n<DevCommand line="hud.print usedhud"/>\n')

        empty = make_table()
        list_problem = find_feature_ref_problems(sources, empty)
        list_expected = ("runLost", "LonelyComponent", "A.Unread", "cmd.alone", "A.Lonely", "cmd.reflected", "A.Semicolon", "cmd.scene", "cmd.reply", "LonelyStep", "lonelyhud")
        assert len(list_problem) == len(list_expected), list_problem
        for expected in list_expected:
            assert any(expected in str(line) for line in list_problem), (expected, list_problem)

        # 예외: 까닭과 함께면 받고, 낡은 줄은 위반이다.
        assert [line for line in find_feature_ref_problems(sources, make_table(_folders={"Source/A": "x"}, _watches={"A.Unread": "x", "A.Lonely": "x", "A.Semicolon": "x"},
                                                                    _devCommands={"cmd.alone": "x", "cmd.reflected": "x", "cmd.scene": "x", "cmd.reply": "x"},
                                                                    _steps={"LonelyStep": "x"}, _hudSections={"lonelyhud": "x"})) if "runLost" not in str(line)] == []
        list_stale = find_feature_ref_problems(sources, make_table(_components={"LonelyComponent": "", "UsedComponent": "x", "GoneComponent": "x"}, _watches={"A.Unread": "x"}, _devCommands={"cmd.alone": "x"}))
        assert sum("까닭이 비었다" in str(line) for line in list_stale) == 1, list_stale
        assert sorted(line.message.split("'")[1] for line in list_stale if "낡은 예외" in str(line)) == ["GoneComponent", "UsedComponent"], list_stale   # 이제 참조가 있다 · 정의가 없다


# ------------------------------------------------------------------------------
# 셰이더(`is_shader_source`, Content · Source)의 모양 — 1 · 2 번 갈래는 같은 셰이더 글(주석 · 전처리 줄을 같은 길이의 공백으로 지운 코드, `common/cpp_text.strip_code`)을 본다.
#
# 1. 겹친 조건 사슬(`branchChains`): `if ( a && b ) { … } else if ( a ) { … }` 처럼 앞 갈래의 `&&` 조건과 같은 항을 뒤 `else if` 가 다시 묻는 사슬.
#    NVIDIA GL(ARB_gl_spirv)은 DXC 가 낸 이 모양의 SPIR-V 를 잘못 컴파일해 a 가 거짓인 점도 a 쪽 갈래를 탔다 — 캐스케이드 상자 밖 바닥이 어두웠고 같은 SPIR-V 의
#    Vulkan 은 맞았다(커밋 46c0d6ad17). 고치는 모양은 겹친 분기다: `if ( a ) { if ( b ) { … } else { … } }`. 조건은 맨 바깥 `&&` 로 나눈 항으로 본다.
# 2. 버린 뒤 미분(`killOrder`): 픽셀 버리기(`clip` · `discard` · `SW_APPEARANCE_CLIP`) 뒤에 미분을 쓰는 읽기(암묵 밉 `Sample` · `SampleBias` · `SampleCmp`, `ddx` · `ddy` ·
#    `fwidth`)가 오는 함수. Vulkan 1.2 타깃의 `clip` 은 OpKill 이라 버린 픽셀이 쿼드 이웃의 미분에서 빠져 이웃의 밉 선택이 틀린다(binding.hlsli 8-1 절).
#    1.3 의 demote 를 요구하지 않으려고 순서로 막는다. 미분 · 버리기를 부르는 함수는 셰이더 전체의 호출 닫힘이라 저장소 전체 색인(바뀐 파일만 다시 뽑는다)으로 판정한다.
#    이름은 `::` 뒤의 마지막 이름으로 본다 — 같은 이름의 정의가 여럿(`#if` 갈래)이면 하나라도 쓰면 쓴다고 본다. 전처리 갈래는 보지 않는다(보수적).
#
# 3. C++ · 셰이더 경계(`includeBoundary`): C++ 와 함께 컴파일하는 셰이더 헤더는 `Content/engine/resource/shaders/shared/` 에만 둔다(언리얼의 Shaders/Shared 와 같은 자리).
#    C++ 는 `"shared/…"` 의 셰이더 헤더만 include 하고, shared 의 파일은 shared 만 include 하며, shared 밖의 `.h` 를 include 하는 셰이더 파일은 바닥 파일(`shader_shared.h`) 하나다.
# 4. 이름 꼴(`names`): 구조체 · 필드 · 함수 · include 가드의 철자(docs/agents/NamingCpp.md "HLSL"). C++ 이름은 린트 `naming-words` 가 보지만 셰이더는 읽지 않는다.
# 5. 바인딩 갈래(`bindingBranch`): 바인딩 방식 · 단계 텍스처 한도의 매크로(`SW_NATIVE_BINDLESS` · `SW_STAGE_TEXTURE_UNIT_LIMIT`)로 가르는 전처리 줄은 `binding/` 과 `common/common.hlsli` 에만 둔다.
#    기능 셰이더가 그 매크로로 갈라 `return 1` 을 적으면 그 백엔드에서 기능이 아무 말 없이 꺼진다(가상 그림자 · 물 잔물결이 DX11 · GL 에서 그랬다). 기능 셰이더는 기능 이름(`SW_SURFACE_READS_*`)을 본다.
#
# 왜 형식이 아니라 린트인가. HLSL 에는 분기 모양 · "이 함수는 미분을 쓴다" 를 형식으로 적을 자리가 없고, C++ 와 셰이더가 include 디렉터리 하나를 함께 써 컴파일러는 경계를 모른다.
# 매크로는 include 한 파일 모두에 보이고, 끝에서 `#undef` 하면 밖의 `defined( … )` 가 오류 없이 거짓이 되어 5 번을 오히려 숨긴다.
#
#   py -3 -m Scripts lint shaders [--self-check]
# ------------------------------------------------------------------------------
EXTENSIONS = (*sorted(SHADER_SOURCE_EXTENSIONS), ".h")   # `.h` 는 `shared/` 의 것만 셰이더라 `is_shader_source` 로 한 번 더 가린다
SHARED_FOLDER = "Content/engine/resource/shaders/shared/"

IF_PATTERN = re.compile(r"\bif\s*\(")
ELSE_PATTERN = re.compile(r"\s*else\b")
ELSE_IF_PATTERN = re.compile(r"\s*else\s+(?:SW_\w+\s+)?if\s*\(")
FUNCTION_PATTERN = re.compile(r"(?:^|[;}\n])[ \t]*(?:static[ \t]+|inline[ \t]+|precise[ \t]+)*[\w:<>,]+[ \t]+([A-Za-z_][\w:]*)[ \t]*\(([^;{}()]|\([^;{}()]*\))*\)\s*(?::\s*\w+\s*|SW_RETURN_SEMANTIC\s*\(\s*\w+\s*\)\s*)?\{")
DERIVATIVE_PATTERN = re.compile(r"\.(?:Sample|SampleBias|SampleCmp)\s*\(|\b(?:ddx|ddy|ddx_coarse|ddy_coarse|ddx_fine|ddy_fine|fwidth)\s*\(")
KILL_PATTERN = re.compile(r"\bclip\s*\(|\bdiscard\b|\bSW_APPEARANCE_CLIP\s*\(")
CALL_PATTERN = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
KEYWORDS = {"if", "for", "while", "switch", "return", "clip", "discard"}


def _skip_statement(code: str, index: int) -> int:
    """@p index 에서 시작하는 문장(블록 · 한 줄 · 겹친 if 사슬)의 끝 다음 자리를 돌려준다."""
    while index < len(code) and code[index].isspace():
        index += 1
    if index < len(code) and code[index] == "{":
        return match_brace(code, index) + 1
    match = re.compile(r"(?:SW_\w+\s+)?if\s*\(").match(code, index)
    if match:
        index = _skip_statement(code, match_paren(code, match.end() - 1) + 1)
        if ELSE_PATTERN.match(code, index):
            return _skip_statement(code, ELSE_PATTERN.match(code, index).end())
        return index
    depth = 0
    while index < len(code):
        if code[index] in "([":
            depth += 1
        elif code[index] in ")]":
            depth -= 1
        elif code[index] == ";" and depth == 0:
            return index + 1
        index += 1
    return index


def _strip_outer(term: str) -> str:
    term = re.sub(r"\s+", "", term)
    while term.startswith("(") and match_paren(term, 0) == len(term) - 1:
        term = term[1:-1]
    return term


def _split_conjuncts(condition: str) -> list[str]:
    condition = _strip_outer(condition)
    list_term: list[str] = []
    depth = 0
    start = 0
    for index, char in enumerate(condition):
        if char in "([":
            depth += 1
        elif char in ")]":
            depth -= 1
        elif depth == 0 and condition.startswith("&&", index):
            list_term.append(condition[start:index])
            start = index + 2
    list_term.append(condition[start:])
    if any("||" in term and _strip_outer(term) == term for term in list_term):
        return [condition]  # 맨 바깥에 || 가 있으면 && 항으로 나누지 않는다
    return [_strip_outer(term) for term in list_term]


def _find_problems_in_text(path: str, text: str) -> list[Problem]:
    code = strip_code(text)
    list_problem: list[Problem] = []
    set_else_if_start: set[int] = set()
    for match in IF_PATTERN.finditer(code):
        if match.start() in set_else_if_start:
            continue
        list_condition: list[list[str]] = []
        open_index = match.end() - 1
        while True:
            close_index = match_paren(code, open_index)
            list_term = _split_conjuncts(code[open_index + 1:close_index])
            shared = next((term for earlier in list_condition if len(earlier) > 1 for term in list_term if term in earlier), None)
            if shared is not None:
                line = get_line_of(code, open_index)
                list_problem.append(Problem(f"else if 가 앞 갈래의 && 항 `{shared}` 를 다시 묻는다 — NVIDIA GL(ARB_gl_spirv)이 이 모양을 잘못 컴파일한다(46c0d6ad17). "
                                   f"`if ( {shared} ) {{ if ( 나머지 ) … else … }}` 로 겹친다", path, line))
            list_condition.append(list_term)
            next_match = ELSE_IF_PATTERN.match(code, _skip_statement(code, close_index + 1))
            if not next_match:
                break
            if_start = IF_PATTERN.search(code, next_match.start())
            set_else_if_start.add(if_start.start())
            open_index = next_match.end() - 1
    return list_problem


class ShaderPart(RulePart):
    """셰이더 소스를 파일마다 보는 갈래."""

    roots = ("Content/", SOURCE_ROOT)
    suffixes = EXTENSIONS
    skip_parts = SKIP_THIRD_PARTY

    def selects(self, path: str) -> bool:
        return super().selects(path) and is_shader_source(path)


class BranchChainPart(ShaderPart):
    key = "branchChains"

    def inspect(self, file: SourceFile) -> list[Problem]:
        return _find_problems_in_text(file.path, file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[Problem]]) -> list[Problem]:
        return [problem for list_found in found.values() for problem in list_found]

    def self_check(self) -> None:
        bad = "float f( bool a, bool b )\n{\n    float x = 0;\n    if ( a && b )\n    {\n        x = 1;\n    }\n    else if ( a )\n        x = 2;\n    return x;\n}\n"
        bad_branch = "void f() { SW_BRANCH if ( ( inside ) && usesSoft() ) { x = 1; } else if ( c ) { } else SW_BRANCH if ( inside ) { x = 2; } }"
        bad_nested = "void f() { if ( a && b ) { if ( c ) { x = 1; } else { x = 3; } } else if ( b && d ) { x = 2; } }"
        good = "void f() { SW_BRANCH if ( a ) { SW_BRANCH if ( b ) { x = 1; } else { x = 2; } } }"
        good_or = "void f() { if ( a || b && c ) { x = 1; } else if ( a ) { x = 2; } }"
        good_separate = "void f() { if ( a && b ) { x = 1; } if ( a ) { x = 2; } }"
        good_single = "void f() { if ( a ) { x = 1; } else if ( a && b ) { x = 2; } }"
        assert len(_find_problems_in_text("a.hlsl", bad)) == 1, _find_problems_in_text("a.hlsl", bad)
        assert ":8:" in str(_find_problems_in_text("a.hlsl", bad)[0])
        assert len(_find_problems_in_text("a.hlsl", bad_branch)) == 1, _find_problems_in_text("a.hlsl", bad_branch)
        assert len(_find_problems_in_text("a.hlsl", bad_nested)) == 1, _find_problems_in_text("a.hlsl", bad_nested)
        for text in (good, good_or, good_separate, good_single, "// if ( a && b ) {} else if ( a ) {}\n"):
            assert _find_problems_in_text("a.hlsl", text) == [], (text, _find_problems_in_text("a.hlsl", text))


def _collect_functions(path: str, text: str) -> list[tuple[str, str, str]]:
    """글 하나의 (경로, 마지막 이름, 본문) 들을 돌려준다. 전처리 줄은 지운다(갈래를 모두 본문으로 본다)."""
    code = strip_code(text)
    list_function: list[tuple[str, str, str]] = []
    for match in FUNCTION_PATTERN.finditer(code):
        name = match.group(1).split("::")[-1]
        if name in KEYWORDS:
            continue
        open_index = match.end() - 1
        list_function.append((path, name, code[open_index + 1:match_brace(code, open_index)]))
    return list_function


def _close_over(list_function: list[tuple[str, str, str]], pattern: re.Pattern) -> set[str]:
    """본문에 @p pattern 이 있거나 그런 함수를 부르는 함수 이름의 닫힘이다."""
    set_name = {name for _, name, body in list_function if pattern.search(body)}
    changed = True
    while changed:
        changed = False
        for _, name, body in list_function:
            if name in set_name:
                continue
            if any(call in set_name for call in CALL_PATTERN.findall(body)):
                set_name.add(name)
                changed = True
    return set_name


def _find_first_kill(body: str, set_kill: set[str]) -> int:
    first = len(body)
    match = KILL_PATTERN.search(body)
    if match:
        first = match.start()
    for call in CALL_PATTERN.finditer(body):
        if call.group(1) in set_kill and call.start() < first:
            first = call.start()
    return first if first < len(body) else -1


def _find_problems(list_source: Iterable[tuple[str, str]]) -> list[Problem]:
    return _find_problems_in_functions([function for path, text in list_source for function in _collect_functions(path, text)])


def _evaluate_function(path: str, name: str, body: str, set_kill: set[str], set_derivative: set[str]) -> Problem | None:
    """함수 하나의 위반(없으면 None) — 버리기 · 미분 닫힘(`set_kill` · `set_derivative`)과 그 함수 본문만 본다."""
    kill_index = _find_first_kill(body, set_kill)
    if kill_index < 0:
        return None
    rest = body[kill_index:]
    # 버리기 자신은 건너뛴다. `discard` 는 괄호 없는 문장이라 낱말만 — 뒤의 첫 `(` 까지 건너뛰면 `discard; … .Sample(` 의 미분 읽기를 삼킨다
    rest = rest[len("discard"):] if re.match(r"discard\b", rest) else rest[rest.find("(") + 1:] if rest[:1].isalpha() else rest
    derivative = DERIVATIVE_PATTERN.search(rest)
    late_call = next((call.group(1) for call in CALL_PATTERN.finditer(rest) if call.group(1) in set_derivative and call.group(1) != name), None)
    if not (derivative or late_call):
        return None
    what = derivative.group(0).strip() if derivative else f"{late_call}()"
    return Problem(f"{name} 이 픽셀을 버린 뒤 미분을 쓰는 읽기({what})를 한다 — 버리기를 출력을 다 만든 뒤로 옮긴다(binding.hlsli 8-1 절)", path)


def _find_problems_in_functions(list_function: list[tuple[str, str, str]]) -> list[Problem]:
    """(경로, 이름, 몸) 목록 — 버리기 · 미분을 부르는 함수 닫힘은 파일을 건너므로 셰이더 전체를 넘긴다(자체 검사의 입구)."""
    set_derivative = _close_over(list_function, DERIVATIVE_PATTERN)
    set_kill = _close_over(list_function, KILL_PATTERN)
    return [problem for path, name, body in list_function if (problem := _evaluate_function(path, name, body, set_kill, set_derivative)) is not None]


def _fold_functions(path: str, list_function: list[list[str]]) -> list[str]:
    """파일 하나의 함수마다 요약 토큰 — (경로, 차례, 이름, 본문 해시, 직접 버리기, 직접 미분, 부르는 이름들). 본문은 사실에만 둔다."""
    return ["\t".join([path, str(index), name, hashlib.sha1(body.encode("utf-8")).hexdigest()[:16], "1" if KILL_PATTERN.search(body) else "0",
                       "1" if DERIVATIVE_PATTERN.search(body) else "0", ",".join(sorted(set(CALL_PATTERN.findall(body))))])
            for index, (name, body) in enumerate(list_function)]


@dataclass(frozen=True)
class FunctionRow:
    path: str
    index: int
    name: str
    body_hash: str
    has_kill: bool
    has_derivative: bool
    set_call: frozenset[str]


def _parse_row(token: str) -> FunctionRow:
    path, index, name, body_hash, kill, derivative, calls = token.split("\t")
    return FunctionRow(path, int(index), name, body_hash, kill == "1", derivative == "1", frozenset(calls.split(",")) - {""})


def _close_over_rows(list_row: list[FunctionRow], is_direct: Callable[[FunctionRow], bool]) -> set[str]:
    """`_close_over` 와 같은 닫힘을 역방향 간선(부르는 이름 → 그 이름을 부르는 함수 이름)으로 — 본문 없이 요약만으로."""
    map_caller: dict[str, set[str]] = {}
    for row in list_row:
        for call in row.set_call:
            map_caller.setdefault(call, set()).add(row.name)
    set_name = {row.name for row in list_row if is_direct(row)}
    list_pending = list(set_name)
    while list_pending:
        for caller in map_caller.get(list_pending.pop(), ()):
            if caller not in set_name:
                set_name.add(caller)
                list_pending.append(caller)
    return set_name


def _evaluate_incremental(list_row: list[FunctionRow], map_cached: Mapping[str, Any], read_bodies: Callable[[list[str]], dict[str, list[list[str]]]],
                     list_path_order: Sequence[str]) -> tuple[list[Problem], dict[str, Any]]:
    """
    요약(함수마다의 행)으로 닫힘을 내고, 버리기에 닿는 함수(직접 버리거나 버리는 이름을 부른다)만 판정한다. 판정은 (경로, 차례, 이름, 본문 해시, 부르는 이름 중 닫힘에 든 것)을
    열쇠로 `map_cached` 에서 꺼내고, 없을 때만 그 파일의 본문(`read_bodies`)을 읽는다 — 바뀐 파일의 함수와, 닫힘 소속이 바뀐 이름을 부르는 함수만 다시 판정한다.
    돌려주는 것은 (문제, 새 판정 캐시).
    """
    set_kill = _close_over_rows(list_row, lambda row: row.has_kill)
    set_derivative = _close_over_rows(list_row, lambda row: row.has_derivative)
    map_key: dict[str, FunctionRow] = {}
    for row in list_row:
        if row.has_kill or row.set_call & set_kill:
            map_key[json.dumps([row.path, row.index, row.name, row.body_hash, sorted(row.set_call & set_kill), sorted(row.set_call & set_derivative)])] = row
    list_miss = sorted({row.path for key, row in map_key.items() if key not in map_cached})
    map_body = read_bodies(list_miss) if list_miss else {}
    map_result: dict[str, Any] = {}   # 열쇠 → 문제(캐시에서 꺼내면 리스트) 또는 빈 글
    for key, row in map_key.items():
        if key in map_cached:
            map_result[key] = map_cached[key]
        else:
            name, body = map_body[row.path][row.index]
            map_result[key] = _evaluate_function(row.path, name, body, set_kill, set_derivative) or ""
    map_order = {path: order for order, path in enumerate(list_path_order)}
    list_problem = [Problem(*map_result[key]) for key, row in sorted(map_key.items(), key=lambda item: (map_order.get(item[1].path, len(map_order)), item[1].path, item[1].index))
                   if map_result[key]]
    return list_problem, map_result


class KillOrderPart(RulePart):
    key = "killOrder"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        """
        Content · Source 의 셰이더 함수 — 함수마다의 요약 행(`_fold_functions`)만 읽어 버리기 · 미분 닫힘을 내고(역방향 간선), 버리기에 닿는 함수의 판정은
        `result.json` 에 둔다. 본문(사실)은 판정이 없는(바뀐 파일 · 닫힘 소속이 바뀐 이름을 부르는) 함수의 파일만 읽는다(`_evaluate_incremental`).
        """
        if not scope.whole_repo and not any(is_shader_source(path) for path in (*scope.list_file, *scope.list_removed)):
            return []
        list_path = [path for path in list_repo_files(self.root)
                    if path.startswith(("Content/", SOURCE_ROOT)) and is_shader_source(path) and THIRD_PARTY_FOLDER not in path.split("/")]

        def open_functions(want: Iterable[str]) -> Facts:
            return open_facts(self.root, "shaders-kill-order", [__file__], list_path, lambda path, text: [[name, body] for _, name, body in _collect_functions(path, text)],
                             want=want, contribute=_fold_functions)

        list_row = [_parse_row(token) for token in open_functions(()).summary]
        version = compute_version([__file__])   # 판정 글이 바뀌면 캐시한 판정을 버린다
        # 판 폴더 안에 둔다(사실과 같은 판). 판마다 한 파일이면 이 파일이 다른 워크트리와 판이 갈릴 때 서로 덮어써 매번 모두 다시 판정했다.
        result_path = get_cache_root(self.root) / "shaders-kill-order" / version / "results.cache"
        with lock_shared_file(result_path):   # 워크트리끼리 같은 파일을 읽고 고쳐 쓴다. 잠금 밖이면 겹친 실행이 서로 더한 판정을 지운다
            try:
                document = read_json(result_path)
                map_cached = document["results"] if document.get("version") == version else {}
            except (OSError, ValueError, KeyError):
                map_cached = {}
            list_problem, map_result = _evaluate_incremental(list_row, map_cached, lambda list_miss: open_functions(list_miss).map_fact, list_path)
            # 열쇠가 내용이라 다른 작업 폴더의 판정을 남긴다 — 이 트리 것만 쓰면 서로 지워 본문을 다시 읽는다.
            # shortcut: 한 판 안에서 지난 내용의 판정은 지우지 않는다(사실 줄과 같다). 파일이 커져 느려지면 지운다.
            map_merged = {**map_cached, **map_result}
            if map_merged != map_cached:
                result_path.parent.mkdir(parents=True, exist_ok=True)
                write_json(result_path, {"version": version, "results": map_merged})
        return list_problem

    def self_check(self) -> None:
        helper = "float4 readAlbedo( float2 uv )\n{\n    return g_Albedo.Sample( g_Sampler, uv );\n}\n"
        killer = "static void Appearance::clipDither( float a, float2 p )\n{\n    clip( a - 0.5f );\n}\n"
        bad = helper + killer + "float4 PSMain( float2 uv : TEXCOORD0 ) SW_RETURN_SEMANTIC( SV_Target )\n{\n    Appearance::clipDither( 0.5f, uv );\n    return readAlbedo( uv );\n}\n"
        good = helper + killer + "float4 PSMain( float2 uv : TEXCOORD0 ) SW_RETURN_SEMANTIC( SV_Target )\n{\n    const float4 albedo = readAlbedo( uv );\n    Appearance::clipDither( 0.5f, uv );\n    return albedo;\n}\n"
        direct = "float4 PSMain( float2 uv : TEXCOORD0 ) SW_RETURN_SEMANTIC( SV_Target )\n{\n    clip( uv.x - 0.5f );\n    return float4( ddx( uv ), 0.0f, 1.0f );\n}\n"
        level = "float4 PSMain( float2 uv : TEXCOORD0 ) SW_RETURN_SEMANTIC( SV_Target )\n{\n    discard;\n    return g_Albedo.SampleLevel( g_Sampler, uv, 0.0f );\n}\n"
        assert len(_find_problems([("a.hlsl", bad)])) == 1, _find_problems([("a.hlsl", bad)])
        assert _find_problems([("a.hlsl", good)]) == [], _find_problems([("a.hlsl", good)])
        assert len(_find_problems([("a.hlsl", direct)])) == 1
        assert _find_problems([("a.hlsl", level)]) == []  # 밉을 적은 읽기는 미분을 쓰지 않는다
        discard = level.replace("SampleLevel( g_Sampler, uv, 0.0f )", "Sample( g_Sampler, uv )")
        assert len(_find_problems([("a.hlsl", discard)])) == 1, "discard 뒤의 첫 괄호가 미분 읽기여도 잡는다"
        assert _find_problems([("a.hlsl", "// clip( x ); g.Sample( s, uv );\nfloat f() { return 1.0f; }\n")]) == []
        # 요약 + 판정 캐시(증분)가 전체 판정과 같다 — 처음(캐시 없음), 그대로(본문을 읽지 않는다), 버리기 함수를 고친 뒤(그 이름을 부르는 함수만 다시 판정).
        map_source = {"a.hlsl": helper + killer, "b.hlsl": "float4 PSMain( float2 uv : TEXCOORD0 ) SW_RETURN_SEMANTIC( SV_Target )\n{\n    Appearance::clipDither( 0.5f, uv );\n    return readAlbedo( uv );\n}\n",
                     "c.hlsl": good.replace("PSMain", "PSGood"), "d.hlsl": direct}

        def incremental(map_text: dict[str, str], map_cached: dict[str, Any]) -> tuple[list[Problem], dict[str, Any], list[str]]:
            map_fact = {path: [[name, body] for _, name, body in _collect_functions(path, text)] for path, text in map_text.items()}
            list_read: list[str] = []
            list_row = [_parse_row(token) for path in sorted(map_fact) for token in _fold_functions(path, map_fact[path])]
            list_problem, map_result = _evaluate_incremental(list_row, map_cached, lambda list_miss: (list_read.extend(list_miss), {path: map_fact[path] for path in list_miss})[1], sorted(map_text))
            assert list_problem == _find_problems(sorted(map_text.items())), (list_problem, _find_problems(sorted(map_text.items())))
            return list_problem, map_result, list_read

        list_problem, map_cached, list_read = incremental(map_source, {})
        assert len(list_problem) == 2 and list_read, list_problem
        assert incremental(map_source, map_cached)[2] == [], "바뀐 것이 없으면 본문을 읽지 않는다"
        map_split = {"h.hlsl": helper, "k.hlsl": killer, "p.hlsl": map_source["b.hlsl"], "d.hlsl": direct}
        _, map_cached, _ = incremental(map_split, {})
        list_problem, _, list_read = incremental(dict(map_split, **{"h.hlsl": helper.replace("g_Albedo.Sample( g_Sampler, uv )", "float4( uv, 0.0f, 1.0f )")}), map_cached)
        assert list_read == ["p.hlsl"] and len(list_problem) == 1, (list_read, list_problem)   # 미분 닫힘에서 빠진 이름을 부르는 함수의 파일만 다시 읽는다


SHARED_FLOOR = SHARED_FOLDER + "common/shader_shared.h"


def _find_boundary_problems(path: str, text: str) -> list[Problem]:
    """include 줄 하나마다 경계를 본다. 주석 처리한 include 는 줄 머리가 `#` 이 아니라 걸리지 않는다."""
    is_shader = is_shader_source(path)
    list_problem: list[Problem] = []
    for match in QUOTED_INCLUDE.finditer(text):
        target = match.group(1)
        line = get_line_of(text, match.start())
        if target.endswith(".hlsli") and not target.startswith("shared/") and (not is_shader or path.startswith(SHARED_FOLDER)):
            who = "shared 헤더" if is_shader else "C++"
            list_problem.append(Problem(f'{who} 가 shared 밖의 셰이더 헤더 `{target}` 을 include 한다 — 함께 컴파일하는 선언 · 식은 {SHARED_FOLDER} 에 두고 "shared/…" 로 include 한다', path, line))
        elif is_shader and target.endswith(".h") and not target.startswith("shared/") and path != SHARED_FLOOR:
            list_problem.append(Problem(f"셰이더가 C++ 헤더 `{target}` 를 include 한다 — C++ 판 형식 · 내장 함수는 ShaderInterop.h 에 두고 {SHARED_FLOOR} 만 include 한다", path, line))
    return list_problem


class IncludeBoundaryPart(RulePart):
    key = "includeBoundary"
    roots = ("Content/", SOURCE_ROOT, TEST_ROOT)
    suffixes = EXTENSIONS + (".cpp", ".inl")
    skip_parts = SKIP_THIRD_PARTY

    def inspect(self, file: SourceFile) -> list[Problem]:
        return _find_boundary_problems(file.path, file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[Problem]]) -> list[Problem]:
        return [problem for list_found in found.values() for problem in list_found]

    def self_check(self) -> None:
        include = '#include "{}"\n'.format
        for path, target in (("Source/a.cpp", "light_grid.hlsli"), ("Test/a.h", "binding/binding.hlsli"), (SHARED_FOLDER + "a.h", "common.hlsli"),
                             (SHARED_FOLDER + "a.h", "Core/Math/VectorMath.h"), ("Content/engine/resource/shaders/a.hlsl", "Core/Base/TypeAliases.h")):
            assert len(_find_boundary_problems(path, include(target))) == 1, (path, target)
        for path, target in (("Source/a.cpp", "shared/lighting/light_data.h"), ("Source/a.cpp", "Core/Math/VectorMath.h"), (SHARED_FOLDER + "a.hlsli", "shared/common/hash.hlsli"),
                             (SHARED_FOLDER + "a.h", "shared/lighting/light_data.h"),
                             (SHARED_FLOOR, "Engine/Rendering/Graphics/Shader/ShaderInterop.h"), ("Content/engine/resource/shaders/a.hlsl", "common.hlsli")):
            assert _find_boundary_problems(path, include(target)) == [], (path, target)
        assert _find_boundary_problems("Source/a.cpp", '// #include "light_grid.hlsli"\n') == []


_STRUCT_RE = re.compile(r"\bstruct\s+(\w+)[^{;()]*\{")
_FIELD_RE = re.compile(r"[\w>]\s+(\w+)\s*(?:\[[^\]]*\]\s*)*(?::\s*\w+\s*)?$")
_MACRO_USE_RE = re.compile(r"\bSW_\w+")   # 필드 뒤의 초깃값 매크로(`SW_SHADER_SHARED_VALUE_INIT`)
_FUNCTION_RE = re.compile(r"^[ \t]*(?:(?:static|inline|precise)\s+)*[A-Za-z_]\w*(?:<[^<>;]*>)?\s+(?:\w+::)?(\w+)\s*\([^;{}]*\)\s*(?::\s*\w+\s*)?\{", re.MULTILINE)
_GUARD_RE = re.compile(r"#\s*ifndef\s+(\w+)\s*\n\s*#\s*define\s+\1\b")
_TYPE_NAME_RE = re.compile(r"[A-Z][A-Za-z0-9]*")
_FIELD_NAME_RE = re.compile(r"_[a-z]\w*")
_FUNCTION_NAME_RE = re.compile(r"[a-z][A-Za-z0-9]*|[VHDGPCAM]S[A-Z]\w*|[A-Z]\w*Main|SW_[A-Z0-9_]+")   # 진입점은 파이프라인 XML 이 문자열로 부르고, `SW_NUMTHREADS( … )` 줄은 매크로다
_MAP_GUARD_NAME_RE = {".hlsli": re.compile(r"SW_[A-Z0-9_]+_HLSLI"), ".h": re.compile(r"SW_[A-Z0-9_]+_H")}


def _find_name_problems(path: str, text: str) -> list[Problem]:
    """이름 꼴이 어긋난 선언을 "파일:줄: 까닭" 줄로 돌려준다."""
    code = strip_code(text)
    list_problem: list[Problem] = []

    def require_shape(shape: re.Pattern, name: str, index: int, reason: str) -> None:
        if shape.fullmatch(name) is None:
            list_problem.append(Problem(f"'{name}' — {reason}", path, get_line_of(text, index)))

    for found in _STRUCT_RE.finditer(code):
        require_shape(_TYPE_NAME_RE, found[1], found.start(1), "형식은 PascalCase 다")
        offset, end = found.end(), match_brace(code, found.end() - 1)
        for statement in _blank_nested(code[offset:end]).split(";")[:-1]:
            field = _FIELD_RE.search(_MACRO_USE_RE.sub(lambda macro: " " * len(macro[0]), statement).rstrip())
            if field is not None:
                require_shape(_FIELD_NAME_RE, field[1], offset + field.start(1), "구조체 필드는 _camelCase 다")
            offset += len(statement) + 1
    for found in _FUNCTION_RE.finditer(code):
        if found[1] not in ("if", "for", "while", "switch"):
            require_shape(_FUNCTION_NAME_RE, found[1], found.start(1), "함수는 camelCase, 진입점은 단계 이름(`VSMain`)이다")
    guard_name = _MAP_GUARD_NAME_RE.get(os.path.splitext(path)[1])
    if guard_name is not None:
        guard = _GUARD_RE.search(text)
        require_shape(guard_name, guard[1] if guard is not None else "", guard.start(1) if guard is not None else 0, "include 가드는 SW_<분야>_<파일>_HLSLI(`.h` 는 _H)다")
    return list_problem


def _blank_nested(body: str) -> str:
    """구조체 몸통에서 안쪽 중괄호(멤버 함수 몸통)를 같은 길이로 지우고, 닫는 자리는 문장 끝(`;`)으로 바꾼다."""
    list_character: list[str] = []
    depth = 0
    for character in body:
        depth += character == "{"
        depth -= character == "}"
        is_close = character == "}" and depth == 0
        list_character.append(";" if is_close else " " if depth > 0 and character != "\n" else character)
    return "".join(list_character)


class NamePart(ShaderPart):
    key = "names"
    skip_parts = SKIP_THIRD_PARTY | {"material_graph"}   # 머티리얼 그래프가 짓는 생성물이다

    def inspect(self, file: SourceFile) -> list[Problem]:
        return _find_name_problems(file.path, file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[Problem]]) -> list[Problem]:
        return [problem for list_problem in found.values() for problem in list_problem]

    def self_check(self) -> None:
        clean = ("#ifndef SW_COMMON_A_HLSLI\n#define SW_COMMON_A_HLSLI\nstruct InstanceData : Base\n{\n    float3 _position : POSITION;\n    float _arrWeight[4];\n    uint _slot SW_VALUE_INIT;\n"
                 "    static InstanceData load( uint slot );\n    float get()\n    {\n        float value = 1.0;\n        return value;\n    }\n    uint _count;\n};\n"
                 "InstanceData InstanceData::load( uint slot )\n{\n    if ( slot )\n    {\n    }\n}\nfloat4 PSMain( Varyings input ) : SV_Target\n{\n}\n#endif\n")
        assert _find_name_problems("a.hlsli", clean) == [], _find_name_problems("a.hlsli", clean)
        for bad, word in (("struct instance_t\n{\n};\n", "PascalCase"), ("struct A\n{\n    float get()\n    {\n    }\n    float position;\n};\n", "_camelCase"),
                          ("float LoadDepth( float2 uv )\n{\n}\n", "진입점")):
            list_problem = _find_name_problems("a.hlsl", bad)
            assert len(list_problem) == 1 and word in str(list_problem[0]), (bad, list_problem)
        assert len(_find_name_problems("a.hlsli", "float get()\n{\n}\n")) == 1
        assert len(_find_name_problems("a.h", clean)) == 1 and _find_name_problems("a.h", clean.replace("_HLSLI", "_H")) == []


_BINDING_BRANCH_RE = re.compile(r"^[ \t]*#[ \t]*(?:el)?if[^\n]*?\b(SW_NATIVE_BINDLESS|SW_STAGE_TEXTURE_UNIT_LIMIT)\b", re.M)
_BINDING_BRANCH_HOMES = ("Content/engine/resource/shaders/binding/", "Content/engine/resource/shaders/common/common.hlsli")


def _find_binding_branch_problems(path: str, text: str) -> list[Problem]:
    """바인딩 방식 · 텍스처 한도로 가르는 전처리 줄을 "파일:줄: 까닭" 으로 돌려준다. 줄 끝 주석은 보지 않는다."""
    if path.startswith(_BINDING_BRANCH_HOMES):
        return []
    code = re.sub(r"//[^\n]*", "", text)
    return [Problem(f"`{found[1]}` 로 가른다 — 백엔드마다 다른 바인딩은 binding/ 의 함수가 풀고, 텍스처 한도로 빠지는 읽기는 common.hlsli 예산의 "
                    "기능 이름(SW_SURFACE_READS_*)으로 가른다", path, get_line_of(code, found.start(1))) for found in _BINDING_BRANCH_RE.finditer(code)]


class BindingBranchPart(ShaderPart):
    key = "bindingBranch"

    def inspect(self, file: SourceFile) -> list[Problem]:
        return _find_binding_branch_problems(file.path, file.text)

    def evaluate(self, scope: LintScope, found: Mapping[str, list[Problem]]) -> list[Problem]:
        return [problem for list_problem in found.values() for problem in list_problem]

    def self_check(self) -> None:
        shader = "Content/engine/resource/shaders/lighting/lighting.hlsli"
        for bad in ("#if defined( SW_NATIVE_BINDLESS )\n", "    #elif SW_STAGE_TEXTURE_UNIT_LIMIT <= 16\n", "#ifdef SW_NATIVE_BINDLESS\n", "# ifndef SW_NATIVE_BINDLESS\n"):
            assert len(_find_binding_branch_problems(shader, bad)) == 1, bad
            for home in _BINDING_BRANCH_HOMES:
                assert _find_binding_branch_problems(home if home.endswith(".hlsli") else home + "binding_texture.hlsli", bad) == [], (home, bad)
        assert _find_binding_branch_problems(shader, "#if defined( SW_SURFACE_READS_VIRTUAL_SHADOW ) // SW_NATIVE_BINDLESS 가 아니다\n") == []


class ShadersRule(LintRule):
    id = "shaders"
    caches_inspect = True   # inspect 하는 갈래(분기 사슬 · include 경계 · 이름 꼴 · 바인딩 갈래)는 파일 글만 본다. 저장소 전체 실행이 C++ · 셰이더 약 1.5 만 파일을 매번 다시 읽고 훑었다
    group = "셰이더"
    blocks = "`if ( a && b ) … else if ( a )` 사슬(NVIDIA GL 오컴파일) · 픽셀 버리기(clip · discard) 뒤의 미분 읽기 · shared 밖 셰이더 헤더의 C++ include · 바닥 파일 밖 셰이더의 C++ 헤더 include · 구조체 · 필드 · 함수 · include 가드의 이름 꼴 · binding/ 밖에서 바인딩 방식 · 텍스처 한도로 가르는 전처리 줄"
    why_not_type = "HLSL 에 분기 모양 · 미분을 쓰는 함수를 적을 형식이 없고, C++ 와 셰이더가 include 디렉터리를 함께 쓰며, 이름 꼴은 컴파일러가 보지 않고, 매크로는 include 한 파일 모두에 보인다"
    parts = (BranchChainPart, KillOrderPart, IncludeBoundaryPart, NamePart, BindingBranchPart)
