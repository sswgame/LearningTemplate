"""
Scripts/lint/rules/flag_pairs.py

게임 플래그의 세움 · 읽음 짝 — 읽기만 하는 플래그(세우는 곳 0, 조건이 영원히 거짓이다)는 위반, 세우기만 하는 플래그(읽는 곳 0)는 경고다. `feature-refs` 가 저장소 전체 실행에서 부른다.

어느 쪽인지는 칸이 말한다: C++ 의 `FlagName` 칸마다 `PROPERTY( FlagUse = "Read" | "Set" | "ReadSet" )`(코드가 그 플래그로 하는 일). 칸을 더하면 그 한 곳만 적고, 빠뜨리면 이 검사가 멈춘다.
동작 · 조건 호출(`flag.set(x)` · `flag(x)`)은 그 등록(`SW_GAME_ACTION` · `SW_CONDITION`)의 칸에서 읽는다. 호출도 칸도 아닌 자리의 선언된 이름(조건식 `a && !b`)은 읽음이다.
코드가 이름 글자로 세우거나 읽는 플래그는 표(`*.flags.xml`)의 `codeUse` 에 적는다. 모드 팩(`Test/Mods`)은 기본 팩과 합쳐 본다. 시나리오의 감시(`Session.Flag`)는 테스트의 눈이라 읽음으로 치지 않는다.
"""

from __future__ import annotations

import re
import xml.etree.ElementTree as ElementTree
from dataclasses import dataclass, field
from pathlib import Path
from typing import Mapping, Sequence

from common.command_output import Problem, Severity
from common.project_paths import SOURCE_ROOT
from common.reflection_schema import read_schema
from common.repo_index import read_text

FLAG_USES = ("Read", "Set", "ReadSet")
CODE_MARKERS = ("REFLECT", "SW_GAME_ACTION", "SW_CONDITION")   # 형식의 칸과 동작 · 조건 등록이 있는 파일만 읽는다
DATA_ROOTS = ("Content/", "Test/Mods/")
FLAG_TABLE_SUFFIX = ".flags.xml"
SKIP_DATA_FOLDER = "/localization/"   # 번역 글의 낱말(`reported`)은 플래그를 읽지 않는다
IDENTITY_ATTRIBUTES = frozenset({"id", "_id", "name", "_name"})   # 제 이름을 적는 속성 — 플래그 이름과 같아도 읽는 것이 아니다(호출 `flag(x)` 만 센다)
# shortcut: 플래그 칸을 가진 기믹 노드는 `Flag` 하나다(세움). 다른 노드가 `GimmickParamType::Flag` 를 받으면 그 `flag=` 는 읽음으로 세어 "읽기만 한다" 로 드러난다 — 그때 노드 이름을 여기에 더한다.
GIMMICK_WRITE_NODE = "Flag"
GIMMICK_PARAM = re.compile(r"(?<![\w.])flag\s*=\s*([\w.]+)")
REGISTRATION = re.compile(r'\bSW_(?:GAME_ACTION\(\s*\w+\s*,\s*"(?P<action>[^"]+)"|CONDITION\(\s*(?P<condition>\w+))\s*,\s*(?P<params>\w+)\s*,')
TOKEN = re.compile(r"(?<![\w.])[A-Za-z_]\w*(?:\.\w+)*")
PLACE_LIMIT = 3


@dataclass
class FlagDeclarations:
    """C++ 에서 읽은 것 — 데이터 칸 이름 → (형식, 쓰임), 동작 · 조건 이름 → 그 칸의 (이름들, 쓰임) 차례."""

    by_data_name: dict[str, list[tuple[str, str]]] = field(default_factory=dict)
    type_names: dict[str, frozenset[str]] = field(default_factory=dict)   # 형식 → 데이터에 적히는 칸 이름(물려받은 칸 포함)
    calls: dict[str, list[tuple[tuple[str, ...], str]]] = field(default_factory=dict)
    problems: list[Problem] = field(default_factory=list)


def _read_declarations(map_code: Mapping[str, str]) -> FlagDeclarations:
    """C++ 글(경로 → 글)에서 `FlagName` 칸의 쓰임과 플래그 칸을 받는 동작 · 조건을 읽는다."""
    schema = read_schema(map_code)
    fields = FlagDeclarations()
    list_registration = [match for path in sorted(map_code) for match in REGISTRATION.finditer(map_code[path]) if match.group("params") in schema.types]
    set_params = {match.group("params") for match in list_registration}
    for reflected in schema.types.values():
        for item in reflected.fields:
            if item.item_type != "FlagName":
                continue
            if item.flag_use not in FLAG_USES:
                fields.problems.append(Problem(f"{reflected.name}::{item.member} 에 `PROPERTY( FlagUse = \"Read\" | \"Set\" | \"ReadSet\" )` 가 없다 — 코드가 이 플래그로 하는 일을 적는다", reflected.path))
            elif reflected.name not in set_params:   # 호출 칸은 호출 자리에서만 온다 — 속성 이름이 같은 다른 원소의 후보가 아니다
                fields.type_names[reflected.name] = frozenset(name for owner in schema.chain(reflected.name) for other in owner.fields for name in other.data_names)
                for name in set(item.data_names):
                    fields.by_data_name.setdefault(name, []).append((reflected.name, item.flag_use))
    for match in list_registration:
        params = schema.types[match.group("params")]
        if any(item.item_type == "FlagName" for item in params.fields):
            fields.calls[match.group("action") or match.group("condition")] = [(item.data_names, item.flag_use if item.item_type == "FlagName" else "") for item in params.fields]
    return fields


def _find_param_use(list_param: Sequence[tuple[tuple[str, ...], str]], name: str) -> str:
    return next((use for data_names, use in list_param if name in data_names), "")


def _resolve_field_use(tag: str, attributes: Mapping[str, str], attribute: str, fields: FlagDeclarations) -> str | None:
    """
    속성 이름이 같은 칸들이 다르게 쓰면 원소의 속성을 가장 많이 가진 형식으로 좁히고(`<Plate flag gold high tool>` → `AdventurePuzzleDef`), 그래도 갈리면 원소 이름이 형식 이름에 든 것으로
    좁힌다(`<Letter>` → `FarmLetterDef`). 하나로 모이지 않으면 None.
    """
    candidates = fields.by_data_name[attribute]
    if len({use for _, use in candidates}) > 1:
        most = max(len(attributes.keys() & fields.type_names[type_name]) for type_name, _ in candidates)
        candidates = [(type_name, use) for type_name, use in candidates if len(attributes.keys() & fields.type_names[type_name]) == most]
    uses = {use for _, use in candidates}
    if len(uses) > 1:
        uses = {use for type_name, use in candidates if tag.lstrip("_").lower() in type_name.lower()}
    return uses.pop() if len(uses) == 1 else None


def _scan_value(path: str, tag: str, attributes: Mapping[str, str], attribute: str, value: str, fields: FlagDeclarations, call_pattern: re.Pattern[str] | None,
                set_declared: set[str], list_problem: list[Problem]) -> list[tuple[str, str]]:
    """속성 하나(본문은 @p attribute 가 빈 글)에 적힌 선언된 플래그마다 (이름, 쓰임)."""
    list_use: list[tuple[str, str]] = []
    if call_pattern is not None:
        def take_call(match: re.Match[str]) -> str:
            list_param = fields.calls[match.group(1)]
            for index, argument in enumerate(match.group(2).split(",")):
                key, equals, text = argument.partition("=")
                use = _find_param_use(list_param, key.strip()) if equals else list_param[index][1] if index < len(list_param) else ""
                flag = (text if equals else argument).strip().strip("'\"")
                if use and flag in set_declared:
                    list_use.append((flag, use))
            return " "
        value = call_pattern.sub(take_call, value)
    if (attributes.get("type") or attributes.get("_type")) == GIMMICK_WRITE_NODE and attribute in ("params", "_params"):
        list_use += [(flag, "Set") for flag in GIMMICK_PARAM.findall(value) if flag in set_declared]
        value = GIMMICK_PARAM.sub(" ", value)
    list_flag = [] if attribute in IDENTITY_ATTRIBUTES else [flag for flag in TOKEN.findall(value) if flag in set_declared]
    if not list_flag:
        return list_use
    action = next((text for text in attributes.values() if text in fields.calls), None)   # 행동 트리 `<Action task="flag.set" flag="x"/>`
    use = _find_param_use(fields.calls[action], attribute) if action else ""
    if not use and attribute == "flag" and (attributes.get("type") or attributes.get("_type")) == GIMMICK_WRITE_NODE:
        use = "Set"
    if not use and attribute in fields.by_data_name:
        use = _resolve_field_use(tag, attributes, attribute, fields)
        if use is None:
            list_problem.append(Problem(f"<{tag} {attribute}=\"{value}\">: 같은 이름의 `FlagName` 칸 {', '.join(sorted({name for name, _ in fields.by_data_name[attribute]}))} 가 "
                                        f"다르게 쓰여 가를 수 없다 — 원소 이름을 형식 이름에 맞춘다", path))
            return list_use
    return list_use + [(flag, use or "Read") for flag in list_flag]


def find_flag_problems(map_code: Mapping[str, str], map_data: Mapping[str, str]) -> list[Problem]:
    """위반과 경고(세우기만 하는 플래그). @p map_data 는 플래그 표(`*.flags.xml`)와 데이터 XML(시나리오 제외)의 경로 → 글."""
    fields = _read_declarations(map_code)
    list_problem = list(fields.problems)
    map_table: dict[str, str] = {}   # 플래그 → 선언한 표
    map_set: dict[str, list[str]] = {}
    map_read: dict[str, list[str]] = {}
    map_root: dict[str, ElementTree.Element] = {}
    for path in sorted(map_data):
        if not path.endswith(FLAG_TABLE_SUFFIX):
            continue
        for entry in ElementTree.fromstring(map_data[path]).iter("Flag"):
            name, code_use = entry.get("name", ""), entry.get("codeUse")
            map_table.setdefault(name, path)
            if code_use is None:
                continue
            if code_use not in FLAG_USES:
                list_problem.append(Problem(f"플래그 `{name}` 의 codeUse=\"{code_use}\" 는 {' · '.join(FLAG_USES)} 가 아니다", path))
                continue
            for map_use in ([map_read] if "Read" in code_use else []) + ([map_set] if "Set" in code_use else []):
                map_use.setdefault(name, []).append("코드")
    set_declared = set(map_table)
    if not set_declared:
        return list_problem
    call_pattern = re.compile(r"(?<![\w.])(" + "|".join(re.escape(name) for name in sorted(fields.calls, key=len, reverse=True)) + r")\s*\(([^()]*)\)") if fields.calls else None
    for path in sorted(map_data):
        if path.endswith(FLAG_TABLE_SUFFIX) or not any(name in map_data[path] for name in set_declared):   # 플래그가 없는 파일은 XML 로 풀지 않는다
            continue
        try:
            map_root[path] = ElementTree.fromstring(map_data[path])
        except ElementTree.ParseError as error:
            list_problem.append(Problem(f"XML 을 풀지 못해 플래그 짝을 볼 수 없다 — {error}", path))
    for path, root in map_root.items():
        for element in root.iter():
            for attribute, value in [*element.attrib.items(), ("", element.text or "")]:
                for flag, use in _scan_value(path, element.tag, element.attrib, attribute, value, fields, call_pattern, set_declared, list_problem):
                    place = f"{path} <{element.tag}{' ' + attribute if attribute else ''}>"
                    for map_use in ([map_read] if "Read" in use else []) + ([map_set] if "Set" in use else []):
                        map_use.setdefault(flag, []).append(place)

    def list_places(places: Sequence[str]) -> str:
        unique = list(dict.fromkeys(places))
        return ", ".join(unique[:PLACE_LIMIT]) + (f" 외 {len(unique) - PLACE_LIMIT}" if len(unique) > PLACE_LIMIT else "")

    list_problem += [Problem(f"플래그 `{name}` 를 읽기만 한다 — 세우는 데이터가 없어 조건이 늘 거짓이다(읽는 곳: {list_places(map_read[name])}). "
                             f"세우는 곳을 두거나, 코드가 세우면 `codeUse=\"Set\"` 을 적거나, 선언과 읽는 곳을 지운다", map_table[name]) for name in sorted(map_read.keys() - map_set.keys())]
    list_problem += [Problem(f"플래그 `{name}` 를 세우기만 한다 — 읽는 조건 · 칸이 없다(세우는 곳: {list_places(map_set[name])})", map_table[name], severity=Severity.WARNING)
                     for name in sorted(map_set.keys() - map_read.keys())]
    return list_problem


def find_repo_flag_problems(root: Path, list_path: Sequence[str]) -> list[Problem]:
    """저장소 파일 목록 @p list_path 에서 C++ 선언과 데이터를 골라 `find_flag_problems` 를 돈다."""
    map_code = {path: text for path in list_path if path.startswith(SOURCE_ROOT) and path.endswith((".h", ".cpp"))
                for text in [read_text(root / path, errors="ignore") or ""] if any(marker in text for marker in CODE_MARKERS)}
    map_data = {path: read_text(root / path, encoding="utf-8-sig", errors="ignore") or "" for path in list_path
                if path.startswith(DATA_ROOTS) and path.endswith(".xml") and not path.endswith(".scenario.xml") and SKIP_DATA_FOLDER not in path}
    return find_flag_problems(map_code, map_data)
