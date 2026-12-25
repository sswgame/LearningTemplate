"""
Scripts/lint/rules/naming_contracts/naming_contracts.py

함수 이름의 동사가 약속하는 것과 선언(반환 형식 · 인자 · const)이 어긋나면 막는다. 정본 규칙은 `docs/agents/NamingCpp.md` Function names 다.

왜 린트인가. 동사의 뜻은 형식이 모른다. `naming-words` 는 낱말이 표에 있는지만 봐서, 멈추지 않는 `require*` 와 실패하는 `get*` 처럼 낱말은 맞고
약속이 다른 이름이 통과했다.

꼴(선언만 보고 정할 수 있는 것):
- try-out — `get` · `find` · `make` · `compute` · `resolve` · `sample` 이 bool 을 돌려주고 값은 출력 인자(`outX` · `pOutX`)로 준다. `try*` 나 optional 이 맞다.
  입출력 인자(`inoutX`)만 있는 것은 고친 여부를 돌려주는 자리라 뺀다.
- mutable-query — `find` · `is` · `has` · `can` · `compute` · `count` · `get` · `peek` 로 시작하는 비 const 멤버 함수. 규칙이 허용하는 꼴은 `_allows_mutable` 이 뺀다.
- failing-require: `expected` · bool 을 돌려주는 `require*`. `require` 는 멈추고, 오류를 돌려주는 것은 `validate` 다.
- format-tag — 저장 형식 둘이 같은 네 글자 표(`FormatDesc` · `StateFormatDesc`)를 쓴다. 표가 같으면 서로의 바이트를 거절하지 못한다. 선언이 모듈마다 흩어져
  컴파일러가 함께 보지 못하므로 저장소 전체 색인으로 본다. 기준선이 없다(0 곳이 아니면 멈춘다).
- get-or-create — 이름에 `OrAdd` · `AndCache` 가 있거나 `find…Or(Create|Make|Insert|Load)` 다. 조회 표의 낱말은 `getOrCreate` 와 `acquire` 다.

이름은 처음 선언한 자리가 정하므로 `override` · `final` 선언은 세지 않는다. 형식 밖 정의(`형식::함수`)도 선언이 따로 있어 세지 않는다.
`finish*` 의 `begin*` 짝은 보지 않는다. 짝이 있는 범위는 begin/end 이고 finish 는 start 의 정상 끝이라(NamingCpp 흐름 동사) 짝이 없는 것이 맞다.

파일마다 꼴별 선언 수를 기준선(`Scripts/lint/rules/naming_contracts/NamingContractsBaseline.json`)에 두고 새 이름만 멈춘다.

    py -3 -m Scripts lint naming-contracts
    py -3 -m Scripts lint naming-contracts --ratchet          # 개명으로 줄어든 파일의 기준선을 낮춘다
    py -3 -m Scripts lint naming-contracts --accept <파일…>   # 그 파일의 기준선을 지금 수로(통합에서만)
    py -3 -m Scripts lint naming-contracts --self-check
"""

from __future__ import annotations

import collections
import re
from typing import Iterable, Mapping, NamedTuple

from common.cpp_text import strip_code
from common.project_constants import ENGINE_CPP_SUFFIXES
from common.project_paths import SKIP_THIRD_PARTY, SOURCE_ROOT
from lint.class_members import FunctionDeclaration, collect_functions
from lint.index_cache import open_facts
from lint.lint_rule import LintRule, SourceFile
from lint.lint_scope import LintScope, list_repo_files, read_staged_renames
from lint.rule_tables import Baseline

ADVICE = {
    "try-out": "bool 과 출력 인자로 답하면 try* 로 시작하거나 optional 을 돌려준다",
    "mutable-query": "묻는 이름인데 const 가 아니다. const 를 붙이거나 하는 일로 부른다(update · poll · acquire · getOrCreate · record)",
    "failing-require": "require 는 멈춘다. 오류를 돌려주면 validate*, 묻는 bool 이면 is* · has*",
    "get-or-create": "없으면 만드는 조회는 getOrCreate*, 읽어 와 공유하는 조회는 acquire*",
}
NAME_END = r"(?=[A-Z0-9]|$)"   # `getUp` 은 get 이고 `getaway` 는 아니다
TRY_VERB = re.compile(rf"(?:get|find|make|compute|resolve|sample){NAME_END}")
QUERY_VERB = re.compile(rf"(?:find|is|has|can|compute|count|get|peek){NAME_END}")
REQUIRE_VERB = re.compile(rf"require{NAME_END}")
GET_OR_CREATE_WORD = re.compile(rf"(?:OrAdd|AndCache|^find\w*?Or(?:Create|Make|Insert|Load)){NAME_END}")   # find 는 없을 수 있다는 약속이라 만드는 조회가 아니다
OUTPUT_PARAMETER = re.compile(r"[&*]\s*(?:out[A-Zb]\w*|pp?Out\w*)")   # NamingCpp Parameters 의 출력 인자 이름
MUTABLE_RESULT = re.compile(r"[iI]terator|_reference\b|\bspan\b|[a-z]View\b|^decltype|^auto\b")   # 값으로 돌려줘도 고칠 자리다(`AudioBlockView`). `string_view` 는 읽기만 한다
GET_OR_NAME = re.compile(r"(?:get|find)Or[A-Z]")
FORMAT_TAG = re.compile(r'^\s*(?:static\s+|inline\s+)*constexpr\s+(?:sw::)?(?:State)?FormatDesc\s+\w+\{\s*"(.{4})"', re.M)   # 줄 머리부터 맞춰 주석의 예를 뺀다


class ContractRow(NamedTuple):
    kind: str
    label: str   # `형식::함수`
    line: int


def _allows_mutable(function: FunctionDeclaration) -> bool:
    """비 const 여도 되는 조회인가. 고칠 자리를 내주는 것(비 const 참조 · 포인터 · 반복자), 이름이 만들기까지 말하는 것(`getOrCreate`), 파생 칸을 다시 채우는 void `compute`(NamingCpp 값 계산)다."""
    result = function.result
    gives_mutable = (re.search(r"[&*]", result) is not None and not result.startswith("const ")) or MUTABLE_RESULT.search(result) is not None
    return gives_mutable or GET_OR_NAME.match(function.name) is not None or (result == "void" and function.name.startswith("compute"))


def _classify_function(function: FunctionDeclaration) -> list[str]:
    """선언 하나가 어긴 꼴."""
    name, result = function.name, function.result
    if re.search(r"\b(?:override|final|delete)\b", function.tail):
        return []
    list_kind: list[str] = []
    if result == "bool" and TRY_VERB.match(name) and any(OUTPUT_PARAMETER.search(parameter) for parameter in function.parameters):
        list_kind.append("try-out")
    elif function.owner and not function.is_static and QUERY_VERB.match(name) and re.search(r"\bconst\b", function.tail) is None and not _allows_mutable(function):
        list_kind.append("mutable-query")   # try-out 을 고치면 이름이 try* 가 되어 이 꼴에서도 빠진다. 선언 하나를 두 번 세지 않는다
    if REQUIRE_VERB.match(name) and result.split("::")[-1] in ("bool", "expected"):
        list_kind.append("failing-require")
    if GET_OR_CREATE_WORD.search(name):
        list_kind.append("get-or-create")
    return list_kind


def _find_contract_rows(code: str) -> list[ContractRow]:
    """@p code(주석 · 문자열 · 전처리 줄을 지운 글)의 어긋난 선언."""
    return [ContractRow(kind, f"{function.owner}::{function.name}" if function.owner else function.name, function.line)
            for function in collect_functions(code) for kind in _classify_function(function)]


def _find_shared_format_tags(list_token: Iterable[str]) -> list[str]:
    """`표<탭>경로` 토큰 가운데 두 번 넘게 선언한 표의 위반 줄."""
    map_path: dict[str, list[str]] = collections.defaultdict(list)
    for token in list_token:
        tag, path = token.split("\t")
        map_path[tag].append(path)
    return [f"{' · '.join(sorted(list_path))}: [format-tag] 저장 형식 표 {tag} 를 함께 쓴다 — 한쪽에 쓰지 않은 네 글자를 준다(Source/Engine/Base/FormatDesc.h)"
            for tag, list_path in sorted(map_path.items()) if len(list_path) > 1]


class NamingContractsRule(LintRule):
    id = "naming-contracts"
    group = "이름"
    blocks = "동사의 약속과 어긋난 선언(실패하는 get · find, 비 const 조회, 멈추지 않는 require, OrAdd · AndCache)이 파일마다 늘어남, 저장 형식 둘이 같은 네 글자 표를 씀"
    why_not_type = "동사의 뜻은 형식이 모르고, 흩어진 선언의 겹침은 컴파일러가 함께 보지 못한다"
    tables = ("Baseline",)
    caches_inspect = True
    baseline_comment = ("naming-contracts 의 기준선. 파일 → 꼴 → 선언 수. 규칙을 세울 때 있던 이름만 둔다. "
                        "줄면 `py -3 -m Scripts lint naming-contracts --ratchet`, 올리는 것은 통합의 `--accept <파일 · 폴더>` 뿐이다(손으로 고치지 않는다).")

    roots = (SOURCE_ROOT,)   # 테스트 픽스처는 시뮬레이션을 돌려 세는 도우미(`countEvents`)라 const 일 수 없고 API 도 아니다
    suffixes = ENGINE_CPP_SUFFIXES
    skip_parts = SKIP_THIRD_PARTY | {"Generated"}

    def inspect(self, file: SourceFile) -> list[ContractRow]:
        return _find_contract_rows(file.code)

    def count_baseline(self, scope: LintScope, found: Mapping[str, list[ContractRow]]) -> dict[str, dict[str, int]]:
        return {path: dict(sorted(collections.Counter(row.kind for row in rows).items())) for path, rows in found.items()}

    def evaluate(self, scope: LintScope, found: Mapping[str, list[ContractRow]]) -> list[str]:
        baseline = Baseline.load(self.root, self.id)
        list_path = [path for path in scope.list_file if self.selects(path)]
        map_old = read_staged_renames(self.root, scope) if list_path else {}
        list_problem: list[str] = []
        for path, kind, limit, count in baseline.find_changes(self.count_baseline(scope, found), list_path, map_old):
            if count > limit:
                list_problem += [f"{path}:{row.line}: [{kind}] {row.label} ({limit} -> {count}) — {ADVICE[kind]}(docs/agents/NamingCpp.md)" for row in found[path] if row.kind == kind]
            else:
                list_problem.append(baseline.describe_lowered(path, kind, limit, count, self.id))
        if scope.whole_repo or list_path:
            list_problem += self._find_format_tag_problems()
        return list_problem + (baseline.list_missing(set(scope.list_file)) if scope.whole_repo else [])

    def _find_format_tag_problems(self) -> list[str]:
        """커밋 훅도 저장소 전체의 표로 본다. 색인은 바뀐 파일만 다시 읽는다. 표 하나를 한 파일이 두 번 선언해도 토큰의 수로 센다."""
        list_path = [path for path in list_repo_files(self.root) if self.selects(path)]
        summary = open_facts(self.root, "format-tags", [__file__], list_path, lambda _, text: FORMAT_TAG.findall(text), errors="ignore",
                             contribute=lambda path, list_tag: [f"{tag}\t{path}" for tag in list_tag]).summary
        return _find_shared_format_tags(summary.elements())

    def self_check(self) -> None:
        code = (' * 예: `static constexpr StateFormatDesc kStateFormat{ "INVT" };`\n    static constexpr StateFormatDesc kStateFormat{ "INVT" };\n'
                'inline constexpr FormatDesc  kPack{ "SWPK", 1 };\nstatic constexpr StateFormatDesc kSteps{ "AREA", kArrStep };\n')
        assert FORMAT_TAG.findall(code) == ["INVT", "SWPK", "AREA"], FORMAT_TAG.findall(code)
        assert len(_find_shared_format_tags(["INVT\ta.h", "INVT\tb.h", "SWPK\ta.h"])) == 1

        def labels(code: str) -> set[tuple[str, str]]:
            return {(row.kind, row.label) for row in _find_contract_rows(strip_code(code))}

        bad = ("namespace sw {\nstruct Foo {\n    [[nodiscard]] bool getValue( int32 id, float3& outValue ) const;\n    static bool makeKey( uint8* pOutKey );\n"
               "    bool isReady() { return _b = true; }\n    const vector<int32>& getRows();\n    SW_API virtual int32 countRows() = 0;\n    uint32 findOrAddSlot( int32 id ) const;\n};\n"
               "bool findHit( const vector<pair<int32, int32>>& listRow, Hit& outHit );\nexpected<void, Error> requireWritable( const Path& path );\nshared_ptr<Foo> loadAndCache( string_view path );\n}\n")
        assert labels(bad) == {("try-out", "Foo::getValue"), ("try-out", "Foo::makeKey"), ("mutable-query", "Foo::isReady"), ("mutable-query", "Foo::getRows"), ("mutable-query", "Foo::countRows"),
                               ("get-or-create", "Foo::findOrAddSlot"), ("try-out", "findHit"), ("failing-require", "requireWritable"), ("get-or-create", "loadAndCache")}, labels(bad)
        assert labels("Foo* findOrCreateFoo( int32 id );\n") == {("get-or-create", "findOrCreateFoo")}
        assert labels("Foo* getOrCreateFoo( int32 id );\nbool isFindOrCreate();\nFoo* findOrNull( int32 id );\n") == set()
        clean = ("struct Foo : Base {\n    Foo() : _x{ 1 } { }\n    bool tryGetValue( float3& outValue ) const;\n    bool getValue( float3& outValue ) const override;\n    vector<int32>& getRows();\n    Foo* findFoo();\n"
                 "    iterator find( int32 key );\n    uint32 getOrCreateSlot( int32 id );\n    void computeNormals();\n    bool resolveHit( float3& inoutPosition ) const;\n    static int32 getCount();\n"
                 "    bool issueTicket( Ticket& outTicket );\n    bool requiresLock() const;\n    void requireOpen() const;\n    int32 getSize() const noexcept { if ( isEmpty() ) { return getOther( _x ); } return 0; }\n};\n"
                 "bool Foo::getValue( float3& outValue ) const { bool findLocal( float3& outX ); return true; }\nvoid run() { struct Local { bool isOpen(); }; }\n")
        assert labels(clean) == set(), labels(clean)
