"""
Scripts/source_edit/text_readers.py

코드 · 데이터의 이름을 글로 읽는 자리가 지금 이름과 맞는지 본다. 선언을 모르는 낱말 치환이 한쪽만 바꾸면 컴파일 · 린트가 모른 채 남는 곳이다
(`rename-symbol --verify` 와 개명 전 검사가 쓴다).

- 현지화 프로젝트의 에셋 규칙(`attribute=` · `elements`)이 요소마다 데이터에 한 번은 걸린다.
- 현지화 호출의 인자 이름이 그 원문의 자리표시자다.
- `Tools/` TypeScript 가 글로 읽는 C++ 상수(`kName`)와 원소 이름(`'_name'`)이 C++ · 데이터에 있다.
- `Source/` JSON 설정의 값 키가 리플렉션 칸의 데이터 이름이다.
- 파서 사례의 `EXPECT-ERROR` 글이 파서의 글자열에 있다.
"""

from __future__ import annotations

import bisect
import re
from typing import Iterator, Mapping

from common.cpp_text import CPP_COMMENT_PATTERN, CPP_LITERAL_PATTERN, blank_text
from common.module_manifest import MANIFEST_SUFFIX
from common.project_constants import ENGINE_CPP_TABLE_SUFFIXES
from common.project_paths import SOURCE_ROOT
from common.reflection_schema import Schema
from source_edit.serialized_rename import COMMON_NAMES, Element, format_place, parse_data

#: 주석 · 문자열 · 문장 끝. 차례대로 맞춰 글자열 안의 `;` 는 문장 끝이 아니다.
CPP_TOKEN = re.compile(rf"(?P<comment>{CPP_COMMENT_PATTERN})|(?P<literal>{CPP_LITERAL_PATTERN})|(?P<end>[;{{}}])", re.S)
STRING_PART = re.compile(r'"((?:\\.|[^"\\])*)"')
LOCALIZED_CALL = re.compile(r'\bSW_(?:LOCFORMAT|LOCKEYFORMAT|LOCALIZED_MESSAGE)\s*\(\s*"([^"]*)"\s*,\s*"([^"]*)"(?:\s*,\s*((?:"(?:\\.|[^"\\])*"\s*)+))?')
TEXT_ARGUMENT = re.compile(r'\.add(?:Text|Key|Integer|Decimal|DateTime|UnixTime|Value)\s*\(\s*"(\w+)"')
PLACEHOLDER = re.compile(r"\{\s*(\w+)\s*[,}]")

JS_CONSTANT = re.compile(r"(?<![\w.$])k[A-Z]\w*")
JS_DECLARED = re.compile(r"\b(?:const|let|var|static|readonly|function|class)\s+(k[A-Z]\w*)|\b(k[A-Z]\w*)\s*(?::|=(?!=))")
JS_IMPORTED = re.compile(r"\bimport\s+(?:type\s+)?\{([^{}]*)\}\s*from\b")
JS_ELEMENT_NAME = re.compile(r"""["'`]<?(_[A-Za-z]\w*)["'`>]""")
JS_MEMBER = re.compile(r"(?:this\.|^[ \t]*(?:async[ \t]+)?)(_\w+)", re.M)
DATA_KEY = re.compile(r'<(_\w+)|"(_\w+)"\s*:|\s(_\w+)="')

PARSER_ROOT = "Source/Programs/ReflectionParser/"
PARSER_FIXTURE_ROOT = "Test/Integration/ReflectionParser/Fixtures/"
EXPECT_ERROR = re.compile(r"^// EXPECT-ERROR: (.*?)[ \t]*$", re.M)
#: 기대 글에서 실행 때 채우는 부분(따옴표 안 · 한정 이름 · 수 · 식별자) — 글자열에 그대로 있지 않다.
RUNTIME_PART = re.compile(r"""'[^']*'?|"[^"]*"|\S*(?:::|\d|_|<|>|\(\))\S*""")
EXPECT_WORD_COUNT = 3   # 이어진 낱말 셋이 글자열에 있어야 한다. 둘은 옛 낱말 하나를 놓치고, 넷부터는 여러 글자열을 이어 만든 글이 걸린다


def _read_values(element: Element, text: str) -> dict[str, str]:
    """속성 이름 → 첫 값의 글."""
    return {attribute.name: text[slice(*attribute.value_spans[0])] for attribute in element.attributes}


def _find_rule_problems(map_text: Mapping[str, str]) -> Iterator[str]:
    map_root: dict[str, Element | None] = {}
    for path, text in sorted(map_text.items()):
        if not path.endswith(".locproject.xml") or (project := parse_data(path, text)) is None:
            continue
        for rule in (element for element in project.iterate() if element.tag == "rule"):
            values = _read_values(rule, text)
            suffix, name = values.get("files", "").lower(), values.get("attribute", "")
            missing = {text[slice(*span)].strip() for item in rule.iterate() if item.tag == "item" for span in item.text_spans}
            for other, data in map_text.items():
                if not missing or not suffix or not other.startswith("Content/") or not other.lower().endswith(suffix):
                    continue
                if other not in map_root:
                    map_root[other] = parse_data(other, data)
                if (root := map_root[other]) is not None:
                    missing -= {element.tag for element in root.iterate() if any(attribute.name == name for attribute in element.attributes)}
            for tag in sorted(missing):
                yield format_place(path, text, rule.position, f"현지화 규칙 {suffix} 의 <{tag}> {name} 이 어느 데이터에도 없다")


def _find_argument_problems(map_text: Mapping[str, str]) -> Iterator[str]:
    """shortcut: 인자를 잇는 문장과 그 앞 문장에 호출이 있는 것만 본다 — 인자 목록을 다른 곳에서 지어 넘기는 호출은 놓친다. 늘면 문화권 테스트로 옮긴다."""
    map_source: dict[str, str] = {}
    for path, text in map_text.items():
        if path.endswith(".strings.xml") and (table := parse_data(path, text)) is not None:
            for entry in table.iterate():
                values = _read_values(entry, text)
                if "key" in values and "source" in values:
                    map_source[values["key"]] = values["source"]
    for path, text in sorted(map_text.items()):
        if not path.startswith(SOURCE_ROOT) or not path.endswith(ENGINE_CPP_TABLE_SUFFIXES) or "SW_LOC" not in text:
            continue
        code = CPP_TOKEN.sub(lambda match: blank_text(match.group()) if match.lastgroup == "comment" else match.group(), text)
        list_end = [match.start() for match in CPP_TOKEN.finditer(code) if match.lastgroup == "end"]
        for argument in TEXT_ARGUMENT.finditer(code):
            index = bisect.bisect_left(list_end, argument.start())
            start = list_end[index - 2] + 1 if index >= 2 else 0
            list_source = ["".join(STRING_PART.findall(call.group(3))) if call.group(3) else map_source.get(f"{call.group(1)}.{call.group(2)}")
                           for call in LOCALIZED_CALL.finditer(code, start, argument.start())]
            if list_source and None not in list_source and not any(argument.group(1) in PLACEHOLDER.findall(source) for source in list_source):
                yield format_place(path, text, argument.start(), f"현지화 인자 '{argument.group(1)}' 가 원문 {list_source} 의 자리표시자에 없다")


def _find_declared(script: str) -> set[str]:
    """TypeScript 글이 선언하거나 `import` 로 받은 `kName`."""
    declared = {name for found in JS_DECLARED.findall(script) for name in found if name}
    declared.update(name for found in JS_IMPORTED.findall(script) for name in re.findall(r"\w+", found))
    return declared


def _find_tool_problems(schema: Schema, map_text: Mapping[str, str]) -> Iterator[str]:
    list_script = sorted((path, text) for path, text in map_text.items() if path.startswith("Tools/") and path.endswith(".ts"))
    if not list_script:
        return
    constants = {word for path, text in map_text.items() if path.startswith(SOURCE_ROOT) and path.endswith(ENGINE_CPP_TABLE_SUFFIXES)
                 for word in re.findall(r"\bk[A-Z]\w*", text)}
    names = set(schema.field_names)
    names.update(key.lower() for path, text in map_text.items() if path.startswith(("Content/", "Config/", SOURCE_ROOT)) and path.endswith((".xml", ".json", ".material"))
                 for found in DATA_KEY.findall(text) for key in found if key)
    # 테스트 밖 글이 선언한 이름은 어느 파일이 적어도 확장의 것이다. 테스트의 선언은 표본 C++ 글일 수 있어 그 파일에서만 본다
    shared = {name for path, text in list_script if "/Tests/" not in path for name in _find_declared(text)}
    for path, text in list_script:
        code = text.replace(r"\b", "  ")   # 정규식의 낱말 경계가 뒤 이름에 붙어 읽히지 않게
        declared = shared | _find_declared(code)
        for match in JS_CONSTANT.finditer(code):
            if match.group() not in declared and match.group() not in constants:
                yield format_place(path, text, match.start(), f"확장이 읽는 C++ 상수 '{match.group()}' 가 Source 에 없다")
        if "/Tests/" in path:   # 테스트의 표본 데이터는 지어낸 이름을 쓴다
            continue
        members = set(JS_MEMBER.findall(text))
        for match in JS_ELEMENT_NAME.finditer(text):
            if match.group(1) not in members and match.group(1).lower() not in names:
                yield format_place(path, text, match.start(), f"확장이 읽는 원소 이름 '{match.group(1)}' 이 데이터 · 리플렉션 칸에 없다")


def _find_config_key_problems(schema: Schema, map_text: Mapping[str, str]) -> Iterator[str]:
    for path, text in sorted(map_text.items()):
        if not path.startswith(SOURCE_ROOT) or not path.endswith(".json") or path.endswith(MANIFEST_SUFFIX):
            continue
        if (root := parse_data(path, text)) is None:
            yield format_place(path, text, 0, "문서를 읽지 못했다")
            continue
        for element in root.iterate():
            for attribute in element.attributes:   # 객체 값의 키(맵 열쇠 — 키트 이름)는 값 자리가 없다
                if attribute.value_spans and attribute.name.lower() not in COMMON_NAMES and attribute.name.lower() not in schema.field_names:
                    yield format_place(path, text, attribute.name_span[0], f"설정 키 '{attribute.name}' 를 읽는 리플렉션 칸이 없다")


def _join_literals(text: str) -> Iterator[str]:
    """C++ 글의 글자열. 공백만 사이에 둔 이웃 글자열은 컴파일러처럼 하나로 잇는다."""
    joined, end = "", 0
    for match in CPP_TOKEN.finditer(text):
        literal = match.group("literal")
        if literal is None or not literal.startswith('"'):
            continue
        if joined and text[end:match.start()].strip():
            yield joined
            joined = ""
        joined, end = joined + literal[1:-1], match.end()
    yield joined


def _find_expected_problems(map_text: Mapping[str, str]) -> Iterator[str]:
    list_fixture = sorted((path, text) for path, text in map_text.items() if path.startswith(PARSER_FIXTURE_ROOT))
    if not list_fixture:
        return
    written = " | ".join(" ".join(re.findall(r"[A-Za-z]+", part)) for path, text in map_text.items() if path.startswith(PARSER_ROOT)
                         for literal in _join_literals(text) for part in literal.split("%#"))
    written = f" {written} "
    for path, text in list_fixture:
        for match in EXPECT_ERROR.finditer(text):
            for part in RUNTIME_PART.split(match.group(1)):
                words = re.findall(r"[A-Za-z]+", part)
                list_run = (" ".join(words[index:index + EXPECT_WORD_COUNT]) for index in range(len(words) - EXPECT_WORD_COUNT + 1))
                if (stale := next((run for run in list_run if f" {run} " not in written), None)) is not None:
                    yield format_place(path, text, match.start(), f"기대 글의 '{stale}' 가 파서 글자열에 없다")
                    break


def find_text_reader_problems(schema: Schema, map_text: Mapping[str, str]) -> list[str]:
    """이름을 글로 읽는 자리 가운데 지금 이름과 어긋난 것(`파일:줄: 설명`). @p map_text 는 저장소 기준 경로 → 글이다."""
    return [*_find_rule_problems(map_text), *_find_argument_problems(map_text), *_find_tool_problems(schema, map_text),
            *_find_config_key_problems(schema, map_text), *_find_expected_problems(map_text)]
