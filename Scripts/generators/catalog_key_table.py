"""
Scripts/generators/catalog_key_table.py

카탈로그 키 표(`CatalogKeyTable.gen.h`)를 C++ 선언과 카탈로그 읽기 코드에서 만드는 생성기.
"""

from __future__ import annotations

import argparse
import re
from collections import defaultdict
from dataclasses import dataclass, field
from functools import cached_property
from pathlib import Path
from typing import Iterable, Mapping

from common.cpp_text import CPP_COMMENT, get_line_of, is_our_cpp, match_brace, match_paren, strip_code
from common.file_store import FileDigestCache, replace_text_atomically
from common.project_paths import DEV_FOLDER, EDITOR_FOLDER, SOURCE_ROOT
from common.reflection_schema import Schema, make_serialized_name, read_schema
from common.repo_index import compute_version
from common.run_process import ExitCode
from common.script_command import Command, ScriptContext
from generators.generator_output import GeneratorError, make_generated_header, write_generated_file


# ------------------------------------------------------------------------------
# 표의 다섯 종류는 모두 C++ 이 이미 말한다.
#
# - 칸(`Field`) · 구조체 칸(`Struct`) · 물려받음(`Derived`): 리플렉션 형식의 `PROPERTY` 칸 `CatalogKey<Tag>` 와 상속 목록.
# - 항목 종류(`CatalogKey`) · 정의 원소(`Element`): 카탈로그의 루트 읽기(`loadRoot`)가 "원소 이름 → 형식" 으로 적은 읽기 코드. 루트에서 부른 함수를 따라가며
#   어느 원소 경로에서 어느 형식을 읽는지 모은다.
#
# ReflectionParser 가 아니라 글을 읽는 까닭: 파서는 구성마다 짓는 모듈만 보고(서버는 클라이언트 모듈을 짓지 않는다) .cpp 몸통의 읽기 코드를 모른다. 표는 어느 구성에서나 같아야 한다.
# 읽기 코드의 새 꼴을 몰라 줄이 조용히 빠지지 않게, 키가 든 정의 · 키가 가리키는 정의를 읽는 곳 가운데 루트에서 닿지 않은 것과 형식 · 경로를 못 푼 것은 자리를 적고 멈춘다.
# ------------------------------------------------------------------------------
IDENTIFIER = r"[A-Za-z_]\w*"
CATALOG_KEY = re.compile(r"\bCatalogKey\s*<\s*(?:\w+::)*(\w+)\s*>")
ROOT_NAME = re.compile(r"\bkXMLRootName\s*=\s*\"(\w+)\"")
LOAD_CALL = re.compile(r"\bGameDataXML::loadFromAsset\s*\(")
CLASS_HEAD = re.compile(r"\b(?:class|struct)\s+(?:(?:SW_\w+|alignas\s*\([^()]*\)|\[\[[^\]]*\]\])\s+)*(\w+)\s*(?:final\s*)?(?::(?!:)(?P<bases>[^{;()]*))?\{")
FUNCTION_HEAD = re.compile(rf"(?:\b(?P<owner>{IDENTIFIER})\s*::\s*)?\b(?P<name>{IDENTIFIER})\s*\((?P<params>[^;{{}}]*?\bXML(?:Node|CatalogRoot|Document)\b[^;{{}}]*)\)\s*(?:const\s*)?(?:(?:override|final|noexcept)\s*)*\{{")
LAMBDA_HEAD = re.compile(r"(?<![\w\])>])\[[^\[\]\n;]*\]\s*(?:\((?P<params>(?:[^;{}()]|\([^;{}()]*\))*)\)\s*)?(?:mutable\s*)?(?:->\s*[\w:<>*&]+\s*)?\{")
NODE_TYPE = re.compile(r"\bXML(?:Node|CatalogRoot)\b")
EVENT = re.compile(rf"\bfor\s*\(\s*(?:const\s+)?(?:XMLNode|auto)\s*&?\s*(?P<loop>\w+)\s*:"
                   rf"|\bXMLNode\s*&?\s*(?P<node>\w+)\s*[={{(]"
                   rf"|(?P<call>{IDENTIFIER})\s*(?P<targs><(?:[^;(){{}}=<>]|<[^;(){{}}=<>]*>)*>)?\s*\(")
ROW = re.compile(r"\bof\s*<\s*&\s*(?P<member>[\w:]+)\s*(?:<\s*&\s*(?P<target>[\w:]+)[^>]*>)?\s*>\s*\(")
FIELD_ROW = re.compile(r"_elementRows\.add\w*\s*<\s*&\s*(?P<member>[\w:]+)\s*>\s*\(")
ID_ASSIGN = re.compile(r"(?<![\w.])(?P<target>\w+)\._id\s*=\s*(?P<source>\w+)(?:\._value)?\._id\s*;")
TYPED_LOCAL = re.compile(r"(?:\bauto\s*&?\s*\[\s*(?P<binding>\w+)[^\]]*\]|(?P<name>\w+))\s*=\s*[^;=]*?\bread\w*\s*<\s*(?P<type>[^;()&]*?)\s*>\s*\(")
FRAGMENT = re.compile(r"^\s*SW_GAME_ITEM_FRAGMENT\s*\(\s*(\w+)\s*,\s*(?:\w+::)*(\w+)\s*\)", re.M)
FRAGMENT_CATALOG, FRAGMENT_PARENT = "ItemCatalog", ("Item",)   # 조각은 아이템 카탈로그가 등록부의 이름으로 `<Item>` 의 자식을 읽는다
#: 함수 이름 → (노드 인자, 목적지 인자). 형식 인자가 있으면(`readDef<T>`) 그것이 형식이고 목적지는 보지 않는다.
TYPED_READ = {"readProperties": (0, None), "readPropertiesAndReport": (0, None), "readDef": (0, None), "readLeafDef": (0, None),
              "overlayProperties": (0, 1), "readInto": (0, 1)}
TABLE_READ = {"readChildren": 1, "readChildrenInTableOrder": 1, "readElement": 1, "readInDocumentOrder": 1, "readInTableOrder": 1}
KEYWORDS = frozenset({"if", "for", "while", "switch", "return", "sizeof", "static_cast", "catch", "defined", "decltype"})
OWN_READ = frozenset({"readDef", "readInto"})
CONTAINERS = frozenset({"vector", "GameCatalog", "optional", "EnumArray", "array", "map", "unordered_map", "hash_map", "PropertyReadResult"})
MAPS = frozenset({"map", "unordered_map", "hash_map"})
CONSTANT = re.compile(r"(?:\w+::)*k[A-Z]\w*")
CONTEXT_TYPES = frozenset({"ValidationContext", "XMLSourceText"})   # 읽기 함수가 목적지와 섞어 받는 인자의 형식
TYPE_PARAMETER = re.compile(r"T(?:[A-Z]\w*)?")
TYPE_BINDING = "typename "   # 형식 인자의 묶음은 이름 앞에 이것을 붙인다(변수 이름과 섞이지 않는다)
COMPONENT_BASE = "Component"
WILDCARD = "*"        # 이름을 묻지 않은 원소
UNKNOWN_ROOT = "?"    # 루트에서 닿지 않은 함수의 노드 인자

ElementPath = tuple[str, ...]
Paths = frozenset[tuple[str, ElementPath]]   # (루트 이름, 루트 아래 경로)


@dataclass
class CatalogKeyRows:
    """표의 다섯 목록(정렬돼 있다). 줄의 칸 차례는 엔진의 줄 구조체와 같다."""

    targets: list[tuple[str, str, str, str]] = field(default_factory=list)   # tag, catalog, entry, targetKey
    fields: list[tuple[str, str, str]] = field(default_factory=list)         # owner, field, tag
    structs: list[tuple[str, str, str]] = field(default_factory=list)        # owner, field, type
    elements: list[tuple[str, str, str]] = field(default_factory=list)       # type, catalog, path
    derived: list[tuple[str, str]] = field(default_factory=list)             # type, base


@dataclass(frozen=True)
class Function:
    path: str
    owner: str
    name: str
    params: tuple[tuple[str, str], ...]   # (형식, 이름)
    start: int
    end: int


@dataclass(frozen=True)
class Binding:
    """이름 하나가 가리키는 원소 경로들(또는 글). 자리 [start, end) 에서만 산다."""

    name: str
    start: int
    end: int
    value: Paths | str


class SourceFile:
    """소스 파일 하나 — `raw` 는 원문, `code` 는 주석 · 문자열 · 전처리 줄을 같은 길이의 공백으로 지운 글이다."""

    def __init__(self, path: str, raw: str) -> None:
        self.path = path
        self.raw = raw

    @cached_property
    def code(self) -> str:
        return strip_code(self.raw)

    @cached_property
    def classes(self) -> list[tuple[str, str, int, int]]:
        """(이름, 상속 글, `{`, `}`) — 여는 자리 차례다."""
        return [(match.group(1), match.group("bases") or "", match.end() - 1, match_brace(self.code, match.end() - 1)) for match in CLASS_HEAD.finditer(self.code)]

    def find_enclosing_class(self, index: int) -> str:
        found = [name for name, _, start, end in self.classes if start < index < end]
        return found[-1] if found else ""

    def describe(self, index: int) -> str:
        return f"{self.path}:{get_line_of(self.raw, index)}"


def _split_arguments(code: str, open_index: int) -> list[tuple[int, int]]:
    """여는 괄호 @p open_index 의 인자 구간들. 꺾쇠는 형식 인자(`<…>` 안에 `;` · `(` 가 없다)만 센다."""
    close = match_paren(code, open_index)
    list_span: list[tuple[int, int]] = []
    depth, start = 0, open_index + 1
    for index in range(open_index + 1, close):
        char = code[index]
        depth += (char in "([{") - (char in ")]}")
        if char == "," and depth == 0 and code.count("<", start, index) <= code.count(">", start, index) - code.count("->", start, index):
            list_span.append((start, index))
            start = index + 1
    if code[start:close].strip():
        list_span.append((start, close))
    return list_span


def _split_template(text: str) -> tuple[str, list[str]]:
    """`vector<A, B>` → ("vector", ["A", "B"]). 이름공간 · `const` · 참조는 뗀다."""
    text = re.sub(r"\b(?:const|static|constexpr|mutable|typename)\b|[&*]", " ", text).strip()
    head, _, rest = text.partition("<")
    name = head.strip().split("::")[-1].strip()
    if not rest:
        return name, []
    depth, start, list_argument = 0, 0, []
    inner = rest[:rest.rfind(">")]
    for index, char in enumerate(inner):
        depth += (char == "<") - (char == ">")
        if char == "," and depth == 0:
            list_argument.append(inner[start:index].strip())
            start = index + 1
    return name, [*list_argument, inner[start:].strip()]


def _get_item_type(cpp_type: str) -> str:
    """읽기 목적지의 형식 @p cpp_type 이 품은 값의 형식 이름 — 목록 · 카탈로그 · 선택 값이면 그 원소다."""
    name, list_argument = _split_template(cpp_type)
    if name in CONTAINERS and list_argument:
        return _get_item_type(list_argument[-1] if name in MAPS else list_argument[0])
    return name


class ReadTracer:
    """카탈로그 루트 읽기에서 부르는 함수를 따라가며 "원소 경로 → 읽는 형식" 을 모은다."""

    def __init__(self, map_source: Mapping[str, str], schema: Schema, set_watched: frozenset[str]) -> None:
        """@p set_watched 는 표에 줄이 생기는 형식(키를 든 정의 · 키가 가리키는 정의)이다. 이 형식을 읽는데 못 따라간 자리는 `gaps` 에 남는다."""
        self._schema = schema
        self._set_watched = set_watched
        self._files = {path: SourceFile(path, text) for path, text in sorted(map_source.items())}
        self._map_class: dict[str, list[SourceFile]] = defaultdict(list)
        for file in self._files.values():
            for match in CLASS_HEAD.finditer(file.raw):
                self._map_class[match.group(1)].append(file)
        self._map_function: dict[str, list[Function]] = defaultdict(list)
        for file in self._files.values():
            if "XMLNode" in file.raw or "XMLCatalogRoot" in file.raw:
                for function in _find_functions(file):
                    self._map_function[function.name].append(function)
        self._set_traced: set[tuple[Function, frozenset[Binding]]] = set()
        self._list_active: list[Function] = []                 # 지금 걷고 있는 함수들(바깥부터)
        self._map_site: dict[tuple[str, int], set[str]] = {}   # 읽기 자리 → 못 따라간 까닭(빈 집합이면 따라갔다)
        self.reads: set[tuple[str, str, ElementPath]] = set()         # (형식, 루트, 경로)
        self.id_source: dict[str, str] = {}                    # 정의 형식 → id 를 읽은 칸 묶음 형식
        self.root_folders: dict[str, str] = {}                 # 루트 이름 → 그 카탈로그를 선언한 폴더
        self._member_cache: dict[tuple[str, str], str | None] = {}

    # ── 루트 ──

    def run(self) -> None:
        for file in self._files.values():
            for name, _, start, end in (file.classes if "kXMLRootName" in file.raw else ()):
                root = ROOT_NAME.search(file.raw, start, end)
                if root is not None:
                    self.root_folders[root.group(1)] = file.path.rpartition("/")[0]
                    self._trace_root(root.group(1), name, "loadRoot")
            for match in LOAD_CALL.finditer(file.code) if "GameDataXML::loadFromAsset" in file.raw else ():
                list_argument = [file.raw[slice(*span)].strip() for span in _split_arguments(file.code, match.end() - 1)]
                member = re.fullmatch(r"&\s*(\w+)::(\w+)", list_argument[1]) if len(list_argument) > 2 else None
                root_name = self._read_string(file, list_argument[-1], None, 0) if member else None
                if member is not None and root_name is not None:
                    self._trace_root(root_name, member.group(1), member.group(2))
            for match in FRAGMENT.finditer(file.raw):
                self._record(match.group(2), frozenset({(FRAGMENT_CATALOG, (*FRAGMENT_PARENT, match.group(1)))}), file, match.start(2), own_read=True)
        for function in [function for list_function in self._map_function.values() for function in list_function]:
            if not any(NODE_TYPE.search(cpp_type) for cpp_type, _ in function.params):   # 문서를 받아 루트 이름으로 카탈로그를 고르는 함수
                self._trace(function, [])
        # 루트에서 닿지 않은 함수가 보는 형식을 읽으면 틈이다. 그 형식의 이름이 없는 함수는 볼 것이 없다.
        set_traced = {function for function, _ in self._set_traced}
        for function in [function for list_function in self._map_function.values() for function in list_function if function not in set_traced]:
            if self._uses_watched(function):
                self._trace_node(function, frozenset({(UNKNOWN_ROOT, ())}))

    def _uses_watched(self, function: Function) -> bool:
        return not self._set_watched.isdisjoint(re.findall(r"\w+", self._files[function.path].code[function.start:function.end]))

    @property
    def gaps(self) -> list[str]:
        """못 따라간 읽기 자리(`파일:줄: 까닭`)."""
        return [f"{self._files[path].describe(site)}: {reason}" for (path, site), set_reason in sorted(self._map_site.items()) for reason in sorted(set_reason)]

    def _trace_root(self, root_name: str, owner: str, method: str) -> None:
        for function in self._map_function.get(method, ()):
            if function.owner == owner:
                self._trace_node(function, frozenset({(root_name, ())}))

    # ── 함수 하나 ──

    def _trace(self, function: Function, list_binding: list[Binding]) -> None:
        key = (function, frozenset(list_binding))
        if key in self._set_traced:
            return
        if function in self._list_active:   # 자식을 같은 함수로 읽는 되풀이 원소 — 경로가 끝없이 깊어져 표에 적을 수 없다
            if self._uses_watched(function):
                self._map_site[function.path, function.start] = {f"{function.name} 이 저를 다시 불러 읽는 원소라 경로가 하나로 정해지지 않는다"}
            return
        self._set_traced.add(key)
        self._list_active.append(function)
        file = self._files[function.path]
        code = file.code
        scope = Scope(self, file, function, list(list_binding))
        list_lambda = _find_lambdas(file, function.start, function.end)
        list_skip = [(item.start, item.end) for item in list_lambda]
        position = function.start
        while (match := EVENT.search(code, position, function.end)) is not None:
            position = match.end()
            inside = next((end for start, end in list_skip if start < match.start() < end), None)
            if inside is not None:
                position = inside
                continue
            if match.group("loop"):
                self._bind_loop(scope, match)
            elif match.group("node"):
                self._bind_node(scope, match)
            elif match.group("call") not in KEYWORDS:
                self._visit_call(scope, match, list_lambda)
        for match in ID_ASSIGN.finditer(code, function.start, function.end):
            self._visit_id_assign(scope, match)
        self._list_active.pop()

    def _visit_id_assign(self, scope: Scope, match: re.Match[str]) -> None:
        """읽은 칸 묶음의 id 를 정의에 옮기는 줄(`def._id = params._id`) — 그 정의는 묶음을 읽은 원소의 것이다."""
        type_name = _get_item_type(scope.resolve_text_type(match.group("target"), match.start()) or "")
        list_source = [item for item in TYPED_LOCAL.finditer(scope.file.code, scope.function.start, match.start()) if match.group("source") in item.group("binding", "name")]
        source = list_source[-1] if list_source else None
        if type_name and source is not None:
            paths = scope.resolve_paths(*_split_arguments(scope.file.code, source.end() - 1)[0])
            self._record(type_name, paths, scope.file, match.start(), own_read=False)
            self.id_source[type_name] = _split_template(source.group("type"))[0]

    def _bind_loop(self, scope: Scope, match: re.Match[str]) -> None:
        code = scope.file.code
        close = match_paren(code, code.index("(", match.start()))
        paths = scope.resolve_paths(match.end(), close)
        if not paths:
            return
        name, end = match.group("loop"), scope.find_block_end(close + 1)
        scope.bindings.append(Binding(name, close, end, paths))
        if not any(WILDCARD in parts for _, parts in paths):
            return
        # `children()` 로 모두 돌며 이름으로 가르는 꼴 — 이름을 물은 갈래 안(또는 아니면 넘기는 줄 뒤)이 그 원소다
        for named in re.finditer(rf"\b{name}\s*\.\s*isNamed\s*\(", code[close:end]):
            start = close + named.start()
            named_close = match_paren(code, close + named.end() - 1)
            text = scope.resolve_string(close + named.end(), named_close)
            if text is None:
                continue
            value = frozenset((root, (*parts[:-1], text)) for root, parts in paths)
            negated = re.match(r"\s*==\s*false", code[named_close + 1:named_close + 20]) is not None
            condition_end = _find_condition_end(code, start)
            scope.bindings.append(Binding(name, condition_end if negated else start, end if negated else scope.find_block_end(condition_end + 1), value))

    def _bind_node(self, scope: Scope, match: re.Match[str]) -> None:
        code = scope.file.code
        opener = code[match.end() - 1]
        end = code.find(";", match.end()) if opener == "=" else (match_brace if opener == "{" else match_paren)(code, match.end() - 1)
        paths = scope.resolve_paths(match.end(), end)
        if paths:
            scope.bindings.append(Binding(match.group("node"), end, scope.find_scope_end(match.start()), paths))

    # ── 부름 ──

    def _visit_call(self, scope: Scope, match: re.Match[str], list_lambda: list[Function]) -> None:
        file, code = scope.file, scope.file.code
        name, list_span = match.group("call"), _split_arguments(code, match.end() - 1)
        template = _get_item_type(match.group("targs")[1:-1]) if match.group("targs") and not match.group("targs").strip("< ").startswith("&") else ""
        if list_span and (name in TYPED_READ or template in self._set_watched):   # 보는 형식을 형식 인자로 적은 부름은 이름을 몰라도 그 형식의 읽기다
            node_index, target_index = TYPED_READ.get(name, (0, None))
            paths = scope.resolve_paths(*list_span[node_index]) or (scope.resolve_owner_paths(match.start()) if template else frozenset())
            if template:
                self._record(scope.resolve_type_name(template, match.start()), paths, file, match.start(), own_read=name in OWN_READ)
                return
            if paths and target_index is not None:
                self._record(scope.find_target_type(list_span[target_index:]), paths, file, match.start(), own_read=name in OWN_READ)
                return
        if name in TABLE_READ and len(list_span) > TABLE_READ[name] + 1:
            node_span = list_span[TABLE_READ[name]]
            is_document = code[slice(*node_span)].rstrip().endswith(".getRoot()") and name == "readElement"   # 문서 루트를 표로 고른다 — 줄 이름이 루트 이름이다
            paths = frozenset() if is_document else scope.resolve_paths(*node_span)
            if paths or is_document:
                for table_span in list_span[TABLE_READ[name] + 1:]:
                    self._visit_table(scope, table_span, paths, is_element=name == "readElement")
                return
        if name == "readRoot" and len(list_span) >= 3 and match.group("targs"):
            paths = _append(scope.resolve_paths(*list_span[1]), scope.resolve_string(*list_span[2]))
            self._visit_member(scope, match.group("targs").strip("<>& \t"), paths, match.start())
            return
        if name == "readChildrenInto" and len(list_span) >= 4:
            paths = _append(scope.resolve_paths(*list_span[0]), scope.resolve_string(*list_span[1]))
            if not paths:
                return
            reader = None if _get_item_type(scope.resolve_type(*list_span[2]) or "") in CONTEXT_TYPES else list_span[3]
            self._record(scope.find_target_type(list_span[2:]), paths, file, match.start(), own_read=reader is None)
            if reader is not None:
                self._visit_reader(scope, reader, paths, list_lambda)
            return
        self._visit_function(scope, match, list_span, list_lambda)

    def _visit_table(self, scope: Scope, table_span: tuple[int, int], paths: Paths, is_element: bool) -> None:
        file, code = scope.file, scope.file.code
        text = code[slice(*table_span)]
        if "_elementRows" in text:
            owner = re.search(r"([\w.]+?)\s*(?:\.|->)\s*_elementRows", text)
            class_name = _get_item_type(scope.resolve_text_type(owner.group(1), table_span[0]) or "") if owner else scope.function.owner
            self._visit_field_rows(class_name, paths)
        for name in re.findall(r"\b(?!_)\w+", text):
            array = next((found for start, end in ((scope.function.start, table_span[0]), (0, len(code)))
                          if (found := re.compile(rf"\b{name}\s*\[[^\]]*\]\s*=\s*\{{").search(code, start, end))), None)
            if array is None:
                continue
            for row in ROW.finditer(code, array.end() - 1, match_brace(code, array.end() - 1)):
                element = scope.resolve_string(row.end(), match_paren(code, row.end() - 1))
                if not paths and element and row.group("target"):
                    owner, _, member = row.group("target").rpartition("::")
                    self._trace_root(element, _get_item_type(self.find_member_type(owner.split("::")[-1], member) or ""), "load")
                    continue
                self._visit_member(scope, row.group("member"), paths if is_element else _append(paths, element), row.start())

    def _visit_field_rows(self, class_name: str, paths: Paths) -> None:
        for file in self._map_class.get(class_name, ()):
            for name, _, start, end in file.classes:
                if name != class_name:
                    continue
                for row in FIELD_ROW.finditer(file.code, start, end):
                    element = self._read_string(file, file.raw[row.end():match_paren(file.code, row.end() - 1)], None, row.start())
                    member_type = self.find_member_type(class_name, row.group("member").split("::")[-1])
                    self._record(_get_item_type(member_type or ""), _append(paths, element), file, row.start(), own_read=True)

    def _visit_member(self, scope: Scope, member: str, paths: Paths, site: int) -> None:
        """표의 줄이 가리키는 멤버(`&형식::칸` · `&형식::함수`)로 @p paths 의 원소를 읽는다."""
        owner, _, name = member.rpartition("::")
        owner = scope.resolve_alias(owner.split("::")[-1]) if owner else scope.function.owner
        list_function = [item for item in self._map_function.get(name, ()) if item.owner == owner and (item.path == scope.file.path or owner != "")]
        for function in list_function:
            self._trace_node(function, paths)
        if not list_function:
            self._record(_get_item_type(self.find_member_type(owner, name) or ""), paths, scope.file, site, own_read=True)

    def _visit_reader(self, scope: Scope, reader: tuple[int, int], paths: Paths, list_lambda: list[Function]) -> None:
        """`readChildrenInto` 의 원소 읽기 — 그 자리의 람다, 이름 붙인 람다, 함수 포인터."""
        text = scope.file.code[slice(*reader)].strip().lstrip("&").strip()
        for item in list_lambda:
            if reader[0] <= item.start < reader[1] or item.name == text:
                self._trace_node(item, paths, scope.bindings)
                return
        owner, _, name = text.rpartition("::")
        for function in self._map_function.get(name, ()):
            if function.owner == (scope.resolve_alias(owner.split("::")[-1]) if owner else scope.function.owner):
                self._trace_node(function, paths)

    def _visit_function(self, scope: Scope, match: re.Match[str], list_span: list[tuple[int, int]], list_lambda: list[Function]) -> None:
        list_value: list[Paths | str | None] = [scope.resolve_paths(*span) or scope.resolve_string(*span) for span in list_span]
        if not any(isinstance(value, frozenset) for value in list_value):
            return
        name = match.group("call")
        for item in list_lambda:
            if item.name == name:
                self._trace_call(item, list_value, [], scope.bindings)
                return
        list_function = self._map_function.get(name, [])
        owner = scope.resolve_owner(match.start())
        if owner is None:
            list_near = [item for item in list_function if item.owner == scope.function.owner] or [item for item in list_function if item.path == scope.file.path]
        else:
            list_near = [item for item in list_function if item.owner in self.find_base_names(owner)]
        list_type = [_get_item_type(scope.resolve_type(*span) or "") for span in list_span]
        for function in list_near:
            if len(list_value) <= len(function.params):
                self._trace_call(function, list_value, list_type)

    def _trace_node(self, function: Function, paths: Paths, closure: Iterable[Binding] = ()) -> None:
        """원소 하나를 받는 읽기 함수 — 노드 인자의 자리는 표 읽기의 종류마다 다르다(`( reader, node, context )` · `( node, context )`)."""
        self._trace(function, [*closure, *(Binding(name, function.start, function.end, paths) for cpp_type, name in function.params if NODE_TYPE.search(cpp_type) and paths)])

    def _trace_call(self, function: Function, list_value: list[Paths | str | None], list_type: list[str], closure: Iterable[Binding] = ()) -> None:
        list_binding = [Binding(name, function.start, function.end, value) for (_, name), value in zip(function.params, list_value) if value]
        # 형식 인자로 받는 목적지(`template <typename TBlend> … TBlend& inoutBlend`)의 형식은 부르는 쪽이 안다
        list_binding += [Binding(TYPE_BINDING + name, function.start, function.end, cpp_type)
                         for (param_type, _), cpp_type in zip(function.params, list_type) if cpp_type and TYPE_PARAMETER.fullmatch(name := _get_item_type(param_type)) and name not in self._map_class]
        self._trace(function, [*closure, *list_binding])

    # ── 기록 ──

    def _record(self, type_name: str, paths: Paths, file: SourceFile, site: int, own_read: bool) -> None:
        """자리 @p site 가 @p paths 의 원소를 형식 @p type_name 으로 읽는다고 적는다."""
        known = frozenset((root, parts) for root, parts in paths if root != UNKNOWN_ROOT)
        key = (file.path, site)
        if not known:
            if type_name in self._set_watched:
                self._map_site.setdefault(key, {f"{type_name} 을 읽는데 어느 카탈로그 원소인지 따라가지 못했다"})
            return
        self._map_site[key] = set()
        if type_name not in self._schema.types and type_name not in self._map_class:
            self._map_site[key].add(f"읽는 형식을 알 수 없다('{type_name}')")
            return
        for root, parts in known:
            self._record_type(type_name, root, parts, ())
            if type_name in self._set_watched and WILDCARD in parts:
                self._map_site[key].add(f"{type_name} 을 읽는 원소의 이름을 묻는 자리를 찾지 못했다")
        if own_read:   # 스스로 읽는 정의(`XMLElementValueRead::HasOwnRead`)
            for function in self._map_function.get("load", ()):
                if function.owner == type_name:
                    self._trace_node(function, paths)

    def _record_type(self, type_name: str, root: str, parts: ElementPath, outer: ElementPath) -> None:
        if (type_name, root, parts) in self.reads:
            return
        self.reads.add((type_name, root, parts))
        # 스키마 읽기가 부모 아래에서 함께 읽는 자식 원소 칸 — 구조체 하나 · 감싼 목록(`ItemElement`) · 되풀이 목록(`XMLForm = Repeated`)
        for reflected in self._schema.chain(type_name):
            for item in reflected.fields:
                if item.item_type not in self._schema.types or item.item_type in (type_name, *outer):
                    continue
                name = item.name if item.explicit else make_serialized_name(item.member)
                self._record_type(item.item_type, root, (*parts, name, item.item_element) if item.is_container and item.item_element else (*parts, name), (*outer, type_name))

    # ── 형식 · 글 ──

    def find_base_names(self, class_name: str) -> list[str]:
        """@p class_name 과 그 바탕 형식 이름."""
        list_name = [class_name]
        for name in list_name:
            for file in self._map_class.get(name, ()):
                for found, bases, _, _ in file.classes:
                    if found == name:
                        list_name += [base for base in re.findall(r"(\w+)\s*(?:,|$)", re.sub(r"<[^{]*>", "", bases)) if base not in list_name]
        return list_name

    def find_catalog_base(self, class_name: str) -> str | None:
        """@p class_name 이 저를 채우는 카탈로그(`class LootCatalog : public GameCatalog<LootTableDef, …>`)면 그 바탕의 글이다."""
        list_bases = [bases for file in self._map_class.get(class_name, ()) for name, bases, _, _ in file.classes if name == class_name and "GameCatalog<" in bases]
        return list_bases[0][list_bases[0].index("GameCatalog<"):] if list_bases else None

    def find_member_type(self, class_name: str, member: str) -> str | None:
        key = (class_name, member)
        if key not in self._member_cache:
            self._member_cache[key] = self._search_member_type(class_name, member)
        return self._member_cache[key]

    def _search_member_type(self, class_name: str, member: str) -> str | None:
        pattern = re.compile(rf"(?P<type>[A-Za-z_][\w:]*(?:\s*<[^;{{}}()]*>)?\s*[&*]?)\s*\b{re.escape(member)}\s*(?=[;{{=:]|SW_)")
        for name in self.find_base_names(class_name):
            for file in self._map_class.get(name, ()):
                for found, _, start, end in file.classes:
                    if found == name and (match := next((item for item in pattern.finditer(file.code, start, end) if item.group("type").strip() != "return"), None)) is not None:
                        return match.group("type")
        return None

    def _read_string(self, file: SourceFile, text: str, scope: Scope | None, position: int) -> str | None:
        text = text.strip()
        literal = re.fullmatch(r'"([^"]*)"', text)
        if literal is not None:
            return literal.group(1)
        if scope is not None and (value := scope.find_binding(text, position)) is not None:
            return value if isinstance(value, str) else None
        if CONSTANT.fullmatch(text) is None:
            return None
        name = text.split("::")[-1]
        for candidate in [file, *(self._map_class.get(text.split("::")[-2], []) if "::" in text else [])]:
            found = re.search(rf'\b{name}\s*(?:=\s*|\{{\s*)"([^"]*)"', candidate.raw)
            if found is not None:
                return found.group(1)
        return None


class Scope:
    """함수 하나를 읽는 동안의 이름 · 자리 풀이."""

    def __init__(self, tracer: ReadTracer, file: SourceFile, function: Function, bindings: list[Binding]) -> None:
        self.tracer = tracer
        self.file = file
        self.function = function
        self.bindings = bindings

    def find_binding(self, name: str, position: int) -> Paths | str | None:
        return next((binding.value for binding in reversed(self.bindings) if binding.name == name and binding.start <= position <= binding.end), None)

    def find_scope_end(self, position: int) -> int:
        """@p position 을 담은 중괄호 블록의 끝."""
        depth = 0
        for match in re.compile(r"[{}]").finditer(self.file.code, position, self.function.end):
            depth += 1 if match.group() == "{" else -1
            if depth < 0:
                return match.start()
        return self.function.end

    def find_block_end(self, position: int) -> int:
        """@p position 바로 뒤의 블록이나 문장 하나의 끝."""
        code = self.file.code
        opener = re.compile(r"\s*\{").match(code, position)
        return match_brace(code, opener.end() - 1) if opener else code.find(";", position)

    def resolve_paths(self, start: int, end: int) -> Paths:
        """식 [@p start, @p end) 이 가리키는 원소의 경로들. 모르면 빈 집합이다."""
        code = self.file.code
        while start < end and code[start].isspace():
            start += 1
        head = re.compile(r"\w+").match(code, start, end)
        value = self.find_binding(head.group(), start) if head else None
        if head is None or not isinstance(value, frozenset):
            return frozenset()
        position = head.end()
        while (step := re.compile(r"\s*\.\s*(\w+)\s*(\(?)").match(code, position, end)) is not None:
            position = step.end()
            if step.group(1) == "_node":
                continue
            if not step.group(2):
                return frozenset()
            close = match_paren(code, step.end() - 1)
            if step.group(1) in ("children", "findChild"):
                empty = not code[step.end():close].strip()
                name = WILDCARD if empty else self.resolve_string(step.end(), close)
                value = _append(value, name)
            elif step.group(1) not in ("findNextSibling",):
                return frozenset()
            position = close + 1
        return value if not code[position:end].strip() else frozenset()

    def resolve_string(self, start: int, end: int) -> str | None:
        return self.tracer._read_string(self.file, self.file.raw[start:end], self, start)

    def resolve_alias(self, name: str) -> str:
        found = re.search(rf"\busing\s+{re.escape(name)}\s*=\s*([\w:]+)\s*(?:;|<)", self.file.code) if name else None
        return found.group(1).split("::")[-1] if found else name

    def _read_owner_text(self, position: int) -> str:
        """부름 이름 앞의 객체 · 이름공간 글(`a._b.` · `Internal::`)."""
        found = re.compile(r"((?:[\w]+(?:\s*<[^;(){}]*>)?\s*(?:\.|->|::)\s*)+)$").search(self.file.code[max(self.function.start, position - 200):position])
        return found.group(1).strip() if found else ""

    def resolve_owner_paths(self, position: int) -> Paths:
        """`root.readProperties<T>( context )` 의 root."""
        text = self._read_owner_text(position).rstrip(".")
        value = self.find_binding(text, position)
        return value if isinstance(value, frozenset) else frozenset()

    def resolve_owner(self, position: int) -> str | None:
        """부름의 주인 형식 이름. 적지 않았으면 None, 적었는데 모르면 빈 글이다."""
        text = self._read_owner_text(position)
        if not text:
            return None
        if text.endswith("::"):
            return self.resolve_alias(_split_template(text[:-2])[0])
        return _get_item_type(self.resolve_text_type(text.removesuffix("->").removesuffix("."), position) or "")

    def find_target_type(self, list_span: list[tuple[int, int]]) -> str:
        """읽기 목적지의 원소 형식 — 문맥 · 원문 인자를 뺀 첫 인자의 것이다. 모르면 빈 글이다."""
        name = next((name for span in list_span if (name := _get_item_type(self.resolve_type(*span) or "")) not in CONTEXT_TYPES), "")
        return self.resolve_type_name(name, list_span[0][0])

    def resolve_type_name(self, name: str, position: int) -> str:
        """형식 이름 @p name 의 별칭(`using`)과 형식 인자를 푼다."""
        bound = self.find_binding(TYPE_BINDING + name, position)
        return bound if isinstance(bound, str) else self.resolve_alias(name)

    def resolve_type(self, start: int, end: int) -> str | None:
        return self.resolve_text_type(self.file.code[start:end], start)

    def resolve_text_type(self, text: str, position: int) -> str | None:
        """식 @p text(`a._b` · `*pX` · `_member`)의 형식 글. 모르면 None 이다."""
        if text.strip() == "*this":   # `class LootCatalog : public GameCatalog<LootTableDef, …>` 은 저에게 읽는다
            return self.tracer.find_catalog_base(self.function.owner) or self.function.owner
        list_part = re.split(r"\s*(?:\.|->)\s*", text.strip().lstrip("*&( ").rstrip(") "))
        if not all(re.fullmatch(r"\w+", part) for part in list_part):
            return None
        first = list_part[0]
        cpp_type = self._find_local_type(first, position) or self.tracer.find_member_type(self.function.owner, first)
        for part in list_part[1:]:
            if cpp_type is None:
                return None
            name, list_argument = _split_template(cpp_type)
            if name == "PropertyReadResult" and part == "_value":
                cpp_type = list_argument[0]
            elif name == "XMLCatalogEntryReader" and part == "_catalog":
                cpp_type = f"GameCatalog<{list_argument[0]}>"
            else:
                cpp_type = self.tracer.find_member_type(name, part)
        return cpp_type

    def _find_local_type(self, name: str, position: int) -> str | None:
        code = self.file.code
        found: str | None = next((cpp_type for cpp_type, param in self.function.params if param == name), None)
        for match in re.finditer(rf"\bauto\s*&?&?\s*\[(?P<list>[^\]]*)\]\s*=\s*(?P<value>[^;]*);|(?P<type>[A-Za-z_][\w:]*(?:\s*<[^;{{}}()]*>)?)\s*[&*]*\s+[&*]?\s*{name}\s*(?=[=;{{,)(:])", code[self.function.start:position]):
            if match.group("list") is not None:
                if match.group("list").split(",")[0].strip() == name and (read := re.search(r"\bread\w*\s*<\s*([^;()&]*?)\s*>\s*\(", match.group("value"))):
                    found = read.group(1)
            elif match.group("type") == "auto" or match.group("type") == "const auto":
                value = re.compile(r"\s*=\s*([^;]*);").match(code, self.function.start + match.end())
                if value and (read := re.search(r"\bread\w*\s*<\s*([^;()&]*?)\s*>\s*\(", value.group(1))):
                    found = f"PropertyReadResult<{read.group(1)}>"
            elif match.group("type") not in ("return", "else", "case", "const"):
                found = match.group("type")
        return found


def _append(paths: Paths, name: str | None) -> Paths:
    """경로마다 원소 이름을 잇는다. 이름을 못 풀었으면 빈 집합이다(그 자리의 읽기는 닿지 않은 것으로 남는다)."""
    return frozenset((root, (*parts, name)) for root, parts in paths) if name else frozenset()


def _find_condition_end(code: str, position: int) -> int:
    """@p position 을 담은 `if ( … )` 의 닫는 괄호."""
    depth = 0
    for match in re.compile(r"[()]").finditer(code, position):
        depth += 1 if match.group() == "(" else -1
        if depth < 0:
            return match.start()
    return position


def _read_params(text: str) -> tuple[tuple[str, str], ...]:
    list_param = []
    depth, start = 0, 0
    for index, char in enumerate(text + ","):
        depth += (char in "<([{") - (char in ">)]}")
        if char == "," and depth == 0:
            part = re.sub(r"=.*", "", text[start:index], flags=re.S).strip()
            start = index + 1
            name = re.search(r"(\w+)\s*(?:\[\w*\])?$", part)
            if name is not None:
                list_param.append((part[:name.start()].strip(), name.group(1)))
    return tuple(list_param)


def _find_functions(file: SourceFile) -> list[Function]:
    list_function = []
    for match in FUNCTION_HEAD.finditer(file.code):
        open_index = match.end() - 1
        if match.group("name") in KEYWORDS:
            continue
        # 인자 목록을 여는 괄호가 이 이름의 것인지 본다(앞의 다른 부름을 함께 삼킨 짝이면 버린다)
        paren = file.code.index("(", match.start("name"))
        if match_paren(file.code, paren) != match.end("params"):
            continue
        owner = match.group("owner") or file.find_enclosing_class(match.start())
        list_function.append(Function(file.path, owner, match.group("name"), _read_params(match.group("params")), open_index, match_brace(file.code, open_index)))
    return list_function


def _find_lambdas(file: SourceFile, start: int, end: int) -> list[Function]:
    """[@p start, @p end) 안의 바깥 람다들. 이름은 `const auto name = [ … ]` 의 name 이다."""
    list_function: list[Function] = []
    position = start
    while (match := LAMBDA_HEAD.search(file.code, position, end)) is not None:
        close = match_brace(file.code, match.end() - 1)
        named = re.search(r"\b(\w+)\s*=\s*$", file.code[max(start, match.start() - 120):match.start()])
        list_function.append(Function(file.path, file.find_enclosing_class(start) or "", named.group(1) if named else "", _read_params(match.group("params") or ""), match.end() - 1, close))
        position = close
    return list_function


def _find_key_tags(schema: Schema) -> dict[tuple[str, str], str]:
    """(형식, 칸 이름) → 키가 가리키는 항목 종류. `CatalogKey<Tag>` 를 값 · 목록 · 사전 값으로 든 칸이다."""
    return {(name, item.name): match.group(1) for name, reflected in schema.types.items() for item in reflected.fields if (match := CATALOG_KEY.search(item.cpp_type)) is not None}


def _find_carriers(schema: Schema, set_owner: set[str]) -> set[str]:
    """키를 든 형식 — 제 칸 · 구조체 칸 · 물려받은 칸 어느 것으로든 든 것(목록에 든 구조체는 원소 이름이 형식 이름이라 따로 찾아져 세지 않는다)."""
    set_carrier = set(set_owner)
    count = 0
    while count != len(set_carrier):
        count = len(set_carrier)
        set_carrier |= {name for name, reflected in schema.types.items()
                        if any(base in set_carrier for base in reflected.bases) or any(item.item_type in set_carrier and not item.is_container for item in reflected.fields)}
    return set_carrier


def collect_rows(map_source: Mapping[str, str]) -> CatalogKeyRows:
    """소스 글(저장소 기준 경로 → 글)에서 표의 다섯 목록을 만든다. 읽지 못한 자리가 있으면 `GeneratorError` 다."""
    schema = read_schema(map_source)
    map_field_tag = _find_key_tags(schema)
    set_carrier = _find_carriers(schema, {owner for owner, _ in map_field_tag})
    tracer = ReadTracer(map_source, schema, frozenset(set_carrier | set(map_field_tag.values())))
    tracer.run()
    if tracer.gaps:
        raise GeneratorError(__name__.rpartition(".")[2], "카탈로그 읽기 코드를 따라가지 못한 자리가 있다 - 아는 꼴로 읽거나 추적기에 꼴을 더한다\n  " + "\n  ".join(tracer.gaps))
    rows = CatalogKeyRows()
    rows.fields = sorted((owner, name, tag) for (owner, name), tag in map_field_tag.items())
    rows.structs = sorted((name, item.name, item.item_type) for name, reflected in schema.types.items() for item in reflected.fields if item.item_type in set_carrier and not item.is_container)
    rows.derived = sorted((name, base) for name, reflected in schema.types.items() for base in reflected.bases if base in set_carrier)
    rows.elements = sorted((name, root, "/".join(parts)) for name, root, parts in tracer.reads if name in set_carrier and parts)
    # 키를 든 형식은 원소 이름이 형식 이름인 것(컴포넌트 · 목록에 든 구조체) · 구조체 칸 · 카탈로그 원소 가운데 하나다. 어디에도 없으면 읽는 자리를 놓친 것이다.
    set_placed = {name for name, _, _ in rows.elements} | {item.item_type for reflected in schema.types.values() for item in reflected.fields}
    for owner in sorted({owner for owner, _ in map_field_tag} - set_placed):
        if not any(COMPONENT_BASE in reflected.bases for reflected in schema.chain(owner)):
            raise GeneratorError(schema.types[owner].path, f"{owner} 의 CatalogKey 칸을 적는 데이터를 찾지 못했다 - 컴포넌트도, 다른 형식의 칸도, 카탈로그가 읽는 원소도 아니다")
    rows.targets = sorted({_make_target(tracer, schema, tag, owner) for owner, _, tag in rows.fields})
    return rows


def _make_target(tracer: ReadTracer, schema: Schema, tag: str, owner: str) -> tuple[str, str, str, str]:
    """항목 종류 @p tag 의 줄. 여러 카탈로그가 같은 정의를 읽으면 @p owner 가 보는 것 — 제 키트의 카탈로그, 없으면 키트 밖(런타임 층)의 것이다."""
    list_read = sorted((root, parts) for name, root, parts in tracer.reads if name == tag)
    list_entry = [(root, parts) for root, parts in list_read if not any(other == root and parts != outer and parts[:len(outer)] == outer for other, outer in list_read)]
    folder = schema.types[owner].path.rpartition("/")[0] + "/"
    if len(list_entry) > 1:
        list_entry = [item for item in list_entry if folder.startswith(tracer.root_folders.get(item[0], "?") + "/")] or [item for item in list_entry if "/Kits/" not in tracer.root_folders.get(item[0], "")]
    if len(list_entry) != 1:
        raise GeneratorError(schema.types[owner].path, f"CatalogKey<{tag}> 가 가리키는 카탈로그 원소가 하나로 정해지지 않는다({list_read or '읽는 카탈로그를 찾지 못했다'})")
    source = tracer.id_source.get(tag, tag)
    found = next((item for reflected in schema.chain(source) for item in reflected.fields if item.member == "_id"), None)
    if found is None:
        raise GeneratorError(schema.types[owner].path, f"CatalogKey<{tag}> 의 정의를 읽는 형식 {source} 에 id 칸(`_id`)이 없다")
    return tag, list_entry[0][0], "/".join(list_entry[0][1]), found.name if found.explicit else make_serialized_name(found.member)


# ------------------------------------------------------------------------------
# 헤더와 빌드 단계
# ------------------------------------------------------------------------------
# 표가 볼 글의 표지 — 헤더는 모두 본다(칸 · 상속의 형식이 어느 헤더에나 있다). 표지가 없는 .cpp 는 카탈로그를 읽지도 리플렉션 형식을 적지도 않는다.
SOURCE_MARKER = re.compile(r"^#pragma once\b|\bREFLECT\s*\(|\bXML(?:Node|CatalogRoot|Document)\b|\bloadFromAsset\b|\bSW_GAME_ITEM_FRAGMENT\b", re.M)
SKIP_SOURCE = re.compile(rf"^{SOURCE_ROOT}(?:{EDITOR_FOLDER}|{DEV_FOLDER})/|/{EDITOR_FOLDER}/")   # 에디터 · 개발 도구의 형식은 배포 데이터에 적히지 않는다(이름이 겹치는 형식을 부른다)
ARRAYS = (("targets", "DataCatalogKeyTarget", "kArrCatalogKeyTarget"), ("fields", "DataCatalogKeyField", "kArrCatalogKeyField"),
          ("structs", "DataCatalogKeyStruct", "kArrCatalogKeyStruct"), ("elements", "DataCatalogKeyElement", "kArrCatalogKeyElement"),
          ("derived", "DataCatalogKeyDerived", "kArrCatalogKeyDerived"))   # `CatalogKeyRows` 의 목록 → 줄 구조체 · 배열 이름. 차례는 `DataCatalogKeyRows` 의 칸 차례다


def is_table_source(relative: str) -> bool:
    """저장소 기준 경로 @p relative 가 표를 만들 때 보는 소스인지."""
    return relative.startswith(SOURCE_ROOT) and is_our_cpp(relative) and SKIP_SOURCE.search(relative) is None


def make_header_text(rows: CatalogKeyRows) -> str:
    list_block = []
    for attribute, type_name, array_name in ARRAYS:
        list_row = getattr(rows, attribute)
        if not list_row:   # 길이가 0 인 배열은 C++ 이 받지 않는다
            raise GeneratorError(__file__, f"{type_name} 줄이 하나도 없다 - 소스 목록이 비었거나 읽기 꼴이 통째로 바뀌었다")
        text = "".join("        { " + ", ".join(f'"{cell}"' for cell in row) + " },\n" for row in list_row)
        list_block.append(f"    inline constexpr {type_name} {array_name}[] = {{\n{text}    }};\n")
    return make_generated_header(__file__, "Source/ 의 `CatalogKey<Tag>` 칸 · 상속 · 카탈로그 읽기 코드", """
#include "Engine/Data/Serialization/Inherit/DataCatalogReferenceRules.h"

namespace sw::config
{
""" + "\n".join(list_block) + f"""
    inline constexpr DataCatalogKeyRows kCatalogKeyRows{{ {", ".join(array_name for _, _, array_name in ARRAYS)} }};
}} // namespace sw::config
""")


def _normalize_digest_source(content: bytes) -> bytes:
    """지문에 넣는 글 — 주석 · 빈칸은 빼고, 표가 보지 않는 .cpp 는 무엇을 고쳐도 같은 지문이다."""
    text = content.decode("utf-8")
    return " ".join(CPP_COMMENT.sub(" ", text).split()).encode("utf-8") if SOURCE_MARKER.search(text) else b""


class CatalogKeyTableCommand(Command):
    """
    카탈로그 키 표 — `CatalogKey<Tag>` 칸이 어느 카탈로그 원소를 가리키는지 — 를 C++ 선언과 카탈로그 읽기 코드에서 만들어 C++ 헤더로 쓴다.

    - 누가 쓰는가: Engine 빌드(`Source/Engine/CMakeLists.txt`)가 부르고 `DataCatalogReferenceRules::load` 가 Engine 이미지에 구운 표를 읽는다. 쿠킹은 게임 모듈을 올리기 전에 돌아
      리플렉션을 볼 수 없다. 키 칸을 더할 때 고치는 곳은 그 선언 하나다. 손으로 적던 표 354 줄이 선언과 어긋난 채 빠진 줄은 쿠킹이 조용히 보지 않았다.
    - 읽기 코드를 따라가지 못하면 자리를 적고 멈춘다(빠진 표로 대신하지 않는다).
    - 표를 만드는 데 10 초쯤 들어 볼 소스의 지문(주석 제외)과 만드는 코드가 지난번과 같으면 건너뛴다. 카탈로그를 읽지 않는 .cpp 는 지문에 들지 않는다.

      python -m Scripts catalog-key-table --sources <소스 목록 파일> --output <빌드>/CatalogKeyTable.gen.h --cache <빌드 트리 안 json>
    """

    name = "catalog-key-table"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--sources", type=Path, required=True, help="Source/ 의 헤더 · .cpp 를 저장소 기준 경로로 한 줄에 하나씩 적은 파일(볼 것은 명령이 고른다)")
        parser.add_argument("--output", type=Path, required=True, help="쓸 C++ 헤더(Engine 의 CatalogKeyTable.gen.h)")
        parser.add_argument("--cache", type=Path, required=True, help="파일 지문 캐시(빌드 트리 안 JSON)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        list_relative = sorted(filter(is_table_source, args.sources.read_text(encoding="utf-8").splitlines()))
        cache = FileDigestCache(args.cache, _normalize_digest_source)
        stamp = compute_version([__file__]) + cache.tree_digest(context.root, list_relative).hex()
        cache.save()
        stamp_path = args.cache.with_suffix(".stamp")
        if args.output.is_file() and stamp_path.is_file() and stamp_path.read_text(encoding="ascii") == stamp:
            return ExitCode.PASSED
        map_text = {relative: (context.root / relative).read_text(encoding="utf-8") for relative in list_relative}
        rows = collect_rows({relative: text for relative, text in map_text.items() if SOURCE_MARKER.search(text)})
        write_generated_file(args.output, make_header_text(rows), tag="CatalogKeyTable", newline="\n", report_unchanged=False)
        replace_text_atomically(stamp_path, stamp)
        return ExitCode.PASSED
