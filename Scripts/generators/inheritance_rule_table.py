"""
Scripts/generators/inheritance_rule_table.py

리플렉션 형식의 상속 합치기 규칙 표(`InheritanceRuleTable.gen.h`)를 C++ 선언에서 만드는 생성기.
"""

from __future__ import annotations

import argparse
import hashlib
import re
from typing import Mapping

from common.cpp_text import is_our_cpp
from common.project_paths import SOURCE_ROOT
from common.reflection_schema import Field, Schema, read_schema
from common.script_command import Command, ScriptContext
from generators.generator_output import GeneratorError, add_source_table_arguments, make_generated_header, run_source_table


# ------------------------------------------------------------------------------
# 표는 `DataInheritanceSchema::makeFromType`(Source/Engine/Data/Serialization/Inherit/DataInheritance.cpp)이 리플렉션에서 만드는 규칙과 같다.
# 팩 쿠커는 대상마다 올리는 모듈과 짓는 형식이 달라(서버는 Server 대상 모듈만 올리고 Renderer 를 짓지 않는다) 리플렉션 대신 선언의 글을 읽는다.
# 두 쪽이 같은지는 `AssetComposerTest.DeclaredRulesMatchReflection` 이 본다. 합치는 규칙을 바꾸면 그 함수와 여기를 함께 고친다.
#
# 줄은 (형식, 칸, 열쇠, 칸의 형식)이다. 구조체 칸은 열쇠가 비고, 글이 열쇠인 글 목록은 칸의 형식이 빈다. 합칠 칸이 없는 형식도 빈 줄 하나를 둔다
# — 그 형식의 `_base` 파일은 속성을 덮고 목록을 통째로 바꾼다.
# ------------------------------------------------------------------------------
REFLECT_MARKER = re.compile(r"\bREFLECT\s*\(")   # 표가 볼 글의 표지
#: 글 처리기를 스스로 등록하는 형식(`SecretText`)은 칸이 있어도 데이터에 글 하나로 적혀 안쪽을 합치지 않는다(`ValueSerializer::findNestedObjectType` 이 nullptr).
TEXT_VALUE_MARKER = "static void registerSerializeHandler("
TEXT_KEY = "#text"   # `DataInheritanceSchema::kTextKey`
BARE_TYPE = re.compile(r"(?:const\s+)?(?:\w+::)*(\w+)\s*&?")
#: 원소를 차례로 드는 컨테이너 — 리플렉션의 `ContainerCategory::Sequence`(`optional` 도 원소 하나짜리 시퀀스다). 사전은 규칙에 들지 않는다.
SEQUENCE_TYPE = re.compile(r"(?:const\s+)?(?:\w+::)*(?:vector|array|deque|set|unordered_set|optional|EnumArray|RingBuffer)\s*<(.*)>\s*&?")
CONTAINER_HEAD = re.compile(r"(?:const\s+)?(?:\w+::)*(?:vector|array|deque|set|unordered_set|optional|EnumArray|RingBuffer|map|unordered_map|hash_map)\s*<")

Row = tuple[str, str, str, str]   # (형식, 칸, 열쇠, 칸의 형식)


def _read_rule_schema(map_source: Mapping[str, str]) -> Schema:
    """합칠 칸을 가진 형식만 담은 스키마. 글 하나로 적히는 형식(`TEXT_VALUE_MARKER`)은 뺀다."""
    schema = read_schema(map_source)
    schema.types = {name: item for name, item in schema.types.items() if TEXT_VALUE_MARKER not in map_source[item.path][item.body[0]:item.body[1]]}
    return schema


def _split_element(cpp_type: str) -> str | None:
    """시퀀스 컨테이너 @p cpp_type 의 원소 형식 글. 시퀀스가 아니거나 원소가 다시 컨테이너면(평평한 시퀀스가 아니다) None 이다."""
    match = SEQUENCE_TYPE.fullmatch(cpp_type)
    if match is None:
        return None
    text, depth = match.group(1), 0
    for index, char in enumerate(text):
        depth += (char == "<") - (char == ">")
        if char == "," and depth == 0:
            text = text[:index]
            break
    text = text.strip()
    return None if CONTAINER_HEAD.match(text) else text


def _find_struct(schema: Schema, cpp_type: str) -> str:
    """@p cpp_type 이 리플렉션 구조체 값이면 그 이름. 포인터 · 스마트 포인터 · 컨테이너 · 열거형은 빈 글이다."""
    match = BARE_TYPE.fullmatch(cpp_type)
    return match.group(1) if match is not None and match.group(1) in schema.types else ""


def _collect_members(schema: Schema, type_name: str) -> list[Field]:
    """@p type_name 의 칸(바탕 형식의 것부터)."""
    return [item for reflected in reversed(list(schema.chain(type_name))) for item in reflected.fields]


def _find_key(schema: Schema, type_name: str) -> str:
    """목록 원소 형식의 열쇠 칸 이름(`PropertySerializer::findListKey`). 글 목록 칸의 InheritKey 는 그 목록 안의 열쇠라 세지 않는다."""
    return next((item.name for item in _collect_members(schema, type_name) if item.inherit_key and not (item.is_array or CONTAINER_HEAD.match(item.cpp_type))), "")


def _make_rows(schema: Schema, type_name: str) -> list[Row]:
    list_row: list[Row] = []
    for item in _collect_members(schema, type_name):
        element = item.cpp_type if item.is_array else _split_element(item.cpp_type)
        if element is None:
            if struct := _find_struct(schema, item.cpp_type):
                list_row.append((type_name, item.name, "", struct))
            continue
        struct = _find_struct(schema, element)
        if not struct and item.inherit_key:
            list_row.append((type_name, item.name, TEXT_KEY, ""))
        elif struct and (key := _find_key(schema, struct)):
            list_row.append((type_name, item.name, key, struct))
    return list_row or [(type_name, "", "", "")]


def collect_rules(map_source: Mapping[str, str]) -> list[Row]:
    """소스 글(저장소 기준 경로 → 글)의 모든 리플렉션 형식의 규칙 줄. 형식 이름 차례다(C++ 가 이진 탐색한다).

    문서의 루트 이름은 형식 이름 하나라, 같은 이름의 두 형식이 규칙이 다르면 `GeneratorError` 다."""
    schema = _read_rule_schema(map_source)
    list_row = [row for type_name in sorted(schema.types) for row in _make_rows(schema, type_name)]
    for path, text in map_source.items():
        for name, reflected in _read_rule_schema({path: text}).types.items():
            if reflected.path == schema.types[name].path:
                continue
            shadow = Schema()
            shadow.types = {**schema.types, name: reflected}
            if _make_rows(shadow, name) != _make_rows(schema, name):
                raise GeneratorError(reflected.path, f"{name} 이 {schema.types[name].path} 의 형식과 이름이 같은데 상속 합치기 규칙이 다르다 - 한쪽 이름을 바꾼다")
    return list_row


def make_header_text(list_row: list[Row]) -> str:
    if not list_row:   # 길이가 0 인 배열은 C++ 이 받지 않는다
        raise GeneratorError(__file__, "상속 규칙 줄이 하나도 없다 - 소스 목록이 비었다")
    text = "".join("        { " + ", ".join(f'"{cell}"' for cell in row) + " },\n" for row in list_row)
    digest = hashlib.sha1(text.encode("utf-8")).hexdigest()[:16]
    return make_generated_header(__file__, "Source/ 의 리플렉션 형식 선언(`PROPERTY( InheritKey )` · 구조체 칸)", f"""
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"

namespace sw::config
{{
    inline constexpr DataInheritanceRuleRow kArrInheritanceRule[] = {{
{text}    }};
    inline constexpr uint64 kInheritanceRuleDigest = 0x{digest}ull;
}} // namespace sw::config
""")


def is_table_source(relative: str) -> bool:
    """저장소 기준 경로 @p relative 가 표를 만들 때 보는 소스인지."""
    return relative.startswith(SOURCE_ROOT) and is_our_cpp(relative)


class InheritanceRuleTableCommand(Command):
    """
    상속 합치기 규칙 표 — 리플렉션 형식마다 `_base` 파일을 칸 · 목록 원소 단위로 합치는 규칙 — 를 C++ 선언에서 만들어 C++ 헤더로 쓴다.

    - 누가 쓰는가: Engine 빌드(`Source/Engine/CMakeLists.txt`)가 부르고 `DataInheritanceSchema::findDeclared` 가 Engine 이미지에 구운 표를 읽는다. 열쇠 칸을 더할 때 고치는 곳은
      그 `PROPERTY( InheritKey )` 하나다. 손으로 적던 `<Document>` 표는 선언을 다시 적었다.

      python -m Scripts inheritance-rule-table --sources <소스 목록 파일> --output <빌드>/InheritanceRuleTable.gen.h --cache <빌드 트리 안 json>
    """

    name = "inheritance-rule-table"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        add_source_table_arguments(parser)

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        return run_source_table(context, args, script=__file__, tag="InheritanceRuleTable", marker=REFLECT_MARKER, is_source=is_table_source,
                                make_text=lambda map_source: make_header_text(collect_rules(map_source)))
