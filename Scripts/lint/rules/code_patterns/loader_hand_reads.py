"""
Scripts/lint/rules/code_patterns/loader_hand_reads.py

로더가 데이터 문서의 값을 손으로 읽는 모양을 막는다. 값은 `PROPERTY` 구조체 한 벌(`XMLFields` · `JSONFields`)로만 받는다(docs/agents/AssetLoading.md).
예외 표가 없다. 문서를 문서로 다루는 코드(출력이 글이나 트리인 코드)는 폴더로 갈린다:

- 가공 폴더: 경로 마디 `Serialization` · `Editor` 와 `Source/Dev/Tools/`. 여기서는 `XMLNode` · `JSONValue` 의 값 읽기가 정상이다.
- 나머지는 모두 로더다. 막는 모양 둘:
  1. XML: 원소의 속성 · 글을 직접 꺼내는 부르기(`XMLNode` 의 값 읽기, `XMLReadUtil` 의 속성 읽기, `XMLFields::findFieldText` · `findFieldChild`).
     원소를 훑고 넘기는 부르기(`children` · `findChild` · `getName`)는 값을 읽지 않아 보지 않는다.
  2. JSON: 엔진 데이터 문서(`JSONDocument` 기본 생성)를 파싱하는 부르기. 바깥 명세의 문서(JWT · 영수증 · 로그인 응답 · glTF)는 `JSONDocument{ TextCase::Exact }` 로 만들어
     형식이 이미 갈리므로 보지 않는다. 짓기만 하는 문서(`makeObject`)도 읽기가 아니다.

형식으로 못 막는 까닭: `XMLNode` · `JSONDocument` 는 가공 코드와 로더(원소를 `XMLFields` 에 넘긴다)가 함께 쓰는 공개 형식이고 두 폴더가 같은 DLL 에 있어, 값 읽기를
가공 폴더에만 열어 줄 접근 단위가 C++ 에 없다.
한 파일 안에서 판정하므로 헤더에 멤버로 든 문서(`_document`)를 다른 파일이 파싱하는 모양은 못 본다.

`py -3 -m Scripts lint code-patterns [--self-check]` 로 돌리고, 커밋 훅이 돌린다.
"""

from __future__ import annotations

import re
from typing import Mapping

from common.cpp_text import get_line_of
from common.project_constants import ENGINE_CPP_SUFFIXES
from common.project_paths import SKIP_THIRD_PARTY, SOURCE_ROOT
from lint.lint_rule import RulePart, SourceFile
from lint.lint_scope import LintScope

PROCESSING_PARTS = frozenset({"Serialization", "Editor"})   # 문서를 가공하는 코드의 폴더 마디
PROCESSING_ROOTS = ("Source/Dev/Tools/",)

XML_TYPE = re.compile(r"\bXML(?:Node|Document|Attribute|ReadUtil|Fields)\b")
# 이름만으로 원소의 값 읽기인 부르기. `XML…` 형식을 쓰는 파일에서만 본다(`AttributeSet::findAttribute` 같은 남의 이름과 가른다).
XML_VALUE_READ = re.compile(r"(?:\.|->)\s*(getAttributeText|findChildText|readAttributeInRange|readAttribute|readChild|getFirstAttribute|findAttribute)\s*(?:<[^;()]*>)?\s*\("
                            r"|\b(XMLReadUtil::read(?:Attribute|Flag)|XMLFields::findField(?:Text|Child))\s*(?:<[^;()]*>)?\s*\("
                            r"|\b(XMLAttribute)\b")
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

    def evaluate(self, scope: LintScope, found: Mapping[str, list[tuple[int, str]]]) -> list[str]:
        return [f"{path}:{line}: 로더가 문서의 값을 손으로 읽는다({name}) — 값은 `PROPERTY` 구조체로 받는다(`XMLFields` · `JSONFields`). "
                "출력이 글이나 트리인 가공 코드면 `Serialization/` 폴더로 옮기고, 바깥 명세의 JSON 이면 `JSONDocument{ TextCase::Exact }` 로 읽는다"
                for path, list_read in found.items() for line, name in list_read]

    def self_check(self) -> None:
        def names(text: str) -> list[str]:
            return [name for _, name in _find_hand_reads(SourceFile("Source/Engine/a.cpp", text).code)]

        for path in ("Source/Engine/Data/Serialization/XML/a.cpp", "Source/Editor/Panels/a.cpp", "Source/Game/Framework/Kits/X/Editor/a.cpp", "Source/Dev/Tools/Cook/a.cpp"):
            assert not self.selects(path), path
        for path in ("Source/Engine/Audio/a.cpp", "Source/Game/a.h", "Source/Dev/Engine/Net/a.cpp", "Source/Engine/Serialization.cpp"):
            assert self.selects(path), path
        for text, expected in (
                ('void f( const XMLNode& node ) { use( node.getAttributeText( "id" ) ); }', ["getAttributeText"]),
                ('void f( const XMLNode& node ) { use( node.readAttribute<int32>( "id", r, v, c ) ); }', ["readAttribute"]),
                ('void f( const XMLNode& row ) { (void)XMLReadUtil::readAttribute( row, "id", r, c, v ); }', ["XMLReadUtil::readAttribute"]),
                ('void f( const XMLNode& row ) { if ( row.hasAttribute( "id" ) ) g( row.getText() ); }', ["hasAttribute", "getText"]),
                ('void f( XMLDocument& d ) { g( d.getRoot().findChild( "a" ).getText() ); }', ["getText"]),
                ('void f( const XMLNode& node ) { for ( XMLAttribute a = node.getFirstAttribute(); a; a = a.getNext() ) {} }', ["XMLAttribute", "getFirstAttribute"]),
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
