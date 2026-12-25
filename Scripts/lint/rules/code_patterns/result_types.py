"""
Scripts/lint/rules/code_patterns/result_types.py

결과 형식 래칫. 값 또는 실패 이유는 `sw::expected<T, E>` 한 벌(`Core/Base/expected.h`, "없음이 정상" 은 `sw::optional<T>`)로 돌려준다 —
규칙은 `docs/agents/CppStyle.md Errors`. 이 검사는 옛 모양 넷을 센다:

- `std-optional`: `std::optional` · `std::nullopt` 직접 사용(주석 · 문자열 · 전처리 줄은 세지 않는다).
- `out-error`: `string& outError` · `string& outReason`(`sw::string&` · `outErrorText` 처럼 이름이 이어져도) 출력 인자 모양.
- `out-error-pointer`: 같은 결함의 포인터 철자 `string* pOutError` · `pOutReason` · `pOutMessage`(널이면 이유를 버린다 — 2026-11-09, 참조형만 세던 사이 남은 자리).
- `out-text-on-failure`: 이름은 달라도(`outReply` · `outDescription` · `outPreview` …) 실패 까닭을 싣는 글 출력 인자 — 그 인자에 쓴 문장 바로 뒤가
  `return false` · `nullptr` · `nullopt` · `unexpected` · 실패 열거 값인 정의를 센다(판정은 `_count_failure_only_text`).

왜 린트인가. 형식(`sw::expected`)은 새 함수가 옛 모양을 쓰지 못하게 막지 못한다 — `std::optional` 도 `string&` 도 언어가 준다. 그래서 모든 파일이
0 이어야 하고, 예외는 `Scripts/lint/rules/code_patterns/CodePatterns.json` 의 `_exemptions`(`경로|종류` → 까닭)에만 둔다. 예전에는 Core 밖 파일마다 종류별 수를
기준선에 두는 래칫이었다 — 옮김이 끝나 기준선이 비었으므로(2026-11-21) 기준선 · `--ratchet` · `--accept` 를 지우고 Core 와 같은 규칙 하나로 둔다.

    py -3 -m Scripts lint code-patterns [--self-check]
"""

from __future__ import annotations

import re
from typing import Mapping

from common.project_paths import CODE_ROOTS, SKIP_THIRD_PARTY
from common.project_constants import ENGINE_CPP_SUFFIXES
from common.cpp_text import BODY_OPEN, find_param_list_end, match_brace, strip_code
from lint.lint_rule import RulePart, SourceFile
from lint.lint_scope import LintScope
from lint.rule_tables import ExceptionTable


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
        opening = BODY_OPEN.match(code, find_param_list_end(code, match.end()) + 1)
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


def _count_kinds(code: str) -> dict[str, int]:
    """주석 · 문자열을 지운 코드에서 종류별 수입니다(0 인 종류는 적지 않는다)."""
    counts = {kind: len(pattern.findall(code)) for kind, pattern in PATTERN.items()}
    counts["out-text-on-failure"] = _count_failure_only_text(code)
    return {kind: count for kind, count in counts.items() if count > 0}


def _find_problems(found: Mapping[str, Mapping[str, int]], table: ExceptionTable, whole_repo: bool) -> list[str]:
    """어느 파일이나 0 이어야 한다(예외 `경로|종류` 말고)."""
    list_problem = [f"{path}: {kind} {count} — 0 이어야 한다: {ADVICE[kind]}" for path, counts in found.items() for kind, count in counts.items()
                    if not table.allows("_exemptions", f"{path}|{kind}")]
    return list_problem + table.list_problems(whole_repo)


class ResultTypesPart(RulePart):
    key = "resultTypes"

    roots = CODE_ROOTS
    suffixes = ENGINE_CPP_SUFFIXES
    skip_parts = SKIP_THIRD_PARTY

    def inspect(self, file: SourceFile) -> dict[str, int]:
        return _count_kinds(file.code)

    def evaluate(self, scope: LintScope, found: Mapping[str, Mapping[str, int]]) -> list[str]:
        return _find_problems(found, self.load_exceptions("_exemptions"), scope.whole_repo)

    def self_check(self) -> None:
        def count_text(text: str) -> dict[str, int]:
            return _count_kinds(strip_code(text))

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
        assert _find_problems({"Source/Engine/A.cpp": {}}, exemptions, False) == [], "zero passes"
        assert len(_find_problems({"Source/Engine/A.cpp": {"std-optional": 1}}, exemptions, False)) == 1, "any count outside Core fails"
        assert len(_find_problems({"Source/Core/X.h": {"out-error-pointer": 2}}, exemptions, False)) == 1, "any count in Core fails"
        assert _find_problems({"Source/Core/Base/expected.h": {"std-optional": 4}}, exemptions, False) == [], "an exempt kind passes"
        assert len(_find_problems({"Source/Core/Base/expected.h": {"out-error": 1}}, exemptions, False)) == 1, "an exemption covers only its kind"
