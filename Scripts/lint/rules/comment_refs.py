"""
Scripts/lint/rules/comment_refs.py

주석이 백틱으로 가리키는 이름 · 경로가 저장소에 있는지 본다. 이름을 바꾸거나 지운 커밋이 다른 파일의 주석을 낡게 해도 컴파일러 · 빌드는 말하지 않는다.

외부 API · 상용 엔진 이름은 허용 목록이 아니라 꼴로 거른다. 저장소 것이라고 글자만으로 알 수 있는 것만 판정한다.
- 이름: `SW_X` · `sw_x` · `g_x` · `kPascalCase` · `_camelCase`(안쪽에 대문자), 그리고 저장소가 정의한 형식의 `Owner::member`(`.` 구분자 · snake_case 멤버는
  바깥 것, PascalCase 멤버는 저장소 enum 의 열거자만).
- 경로: 저장소 뿌리(`Source/` · `Scripts/` …)나 `Source` 층 폴더(`Engine/` …)로 시작하는 것, 그리고 `*.scenario.xml`. `.gen.` 생성물과 git 이 무시하는 경로는 뺀다.
판정하지 않는 것: 맨 PascalCase · camelCase 이름, 폴더 없는 파일 이름(바깥 헤더와 가를 수 없다).
예시는 `<이름>` 자리표시로 적는다(`_layer<N>Rule`, `Source/<폴더>/<이름>.h`). 옛 이름을 일부러 적는 줄은 `keep-old-name` 표지를 단다.

"있다" = 코드 · 설정 파일의 주석이 아닌 글(문자열 포함)이나 파일 경로에 그 낱말이 있다. 이름 이력 · 기준선 표와 이 규칙 · 테스트 자신은 어휘에서 뺀다.

`py -3 -m Scripts lint comment-refs [--self-check]` 로 돌리고, 커밋 훅이 돌린다.
"""

from __future__ import annotations

import bisect
import io
import re
import tokenize
from pathlib import Path
from typing import AbstractSet, Callable, Collection, Iterable, Mapping

from common import cpp_text
from common.content_layout import LAYOUT, SOURCE
from common.cpp_text import CPP_TOKEN
from common.git import run_git_bytes
from common.project_constants import CONTENT_FOLDERS_FILE
from common.repo_index import Facts, LintScope, get_repo_digest, list_repo_files, open_facts
from lint.lint_rule import LintRule

CLAIM_ROOTS = ("Source/", "Test/", "Scripts/", "cmake/", "CMakeLists.txt")   # 주석을 판정하는 곳
CPP_SUFFIXES = (".h", ".cpp", ".inl", ".xxx", ".hlsl", ".hlsli", ".js", ".in")
HASH_SUFFIXES = (".cmake", ".sh", ".toml", "CMakeLists.txt")
DATA_SUFFIXES = (".json",)
VOCABULARY_SKIP = ("Test/Golden/", "Scripts/lint/rules/comment_refs.py", "Scripts/Test/lint/test_comment_refs.py")
VOCABULARY_SKIP_NAMES = ("BannedNames.json", "Baseline.json")   # 옛 이름 · 지운 파일을 일부러 적는 표
KEEP_MARKER = "keep-old-name"

PATH_ROOTS = frozenset(("Source", "Test", "Scripts", "cmake", "Config", "docs", "Content", "ThirdParty", ".claude",
                        "Core", "Foundation", "Engine", "Editor", "Game", "Dev", "Host", "Programs"))

SPAN_PATTERN = re.compile(r"(?<!`)`([^`\n]+)`(?!`)")
PATH_PATTERN = re.compile(r"[\w.\-]+(?:/[\w.\-]+)+/?")
CHAIN_PATTERN = re.compile(r"[A-Za-z_]\w*(?:::~?[A-Za-z_]\w*)*", re.ASCII)   # `g_이름` 의 한글은 이름이 아니다
OURS_PATTERN = re.compile(r"SW_[A-Z0-9_]*[A-Z0-9]|sw_[a-z0-9_]*[a-z0-9]|g_[a-z]\w*|k[A-Z][A-Za-z0-9]*|_(?:s_)?[a-z][a-z0-9]*[A-Z][A-Za-z0-9]*")
MEMBER_PATTERN = re.compile(r"_?[a-z][A-Za-z0-9]*|k[A-Z][A-Za-z0-9]*")
TYPE_PATTERN = re.compile(r"\b(enum(?:\s+class|\s+struct)?|class|struct|namespace)\s+(?:SW_\w+\s+)?([A-Z]\w*)\s*(?:final\s*)?(?:\{|:(?!:))")
WORD_PATTERN = re.compile(r"[A-Za-z_]\w*")
CMAKE_LINE_PATTERN = re.compile(r'((?:[^#"\\]|\\.|"(?:\\.|[^"\\])*")*)(#.*)?')


def _split_comments(path: str, text: str) -> tuple[str, list[tuple[int, str]]]:
    """(주석을 뺀 글, [(줄, 주석 한 줄)]). Python 은 docstring 도 주석이다."""
    comments: list[tuple[int, str]] = []
    if path.endswith(CPP_SUFFIXES):
        codes: list[str] = []
        copied, line, counted = 0, 1, 0
        for match in CPP_TOKEN.finditer(text):
            if not match.group(0).startswith(("//", "/*")):
                continue
            line += text.count("\n", counted, match.start())
            counted = match.start()
            comments += [(line + offset, part) for offset, part in enumerate(match.group(0).split("\n"))]
            codes.append(text[copied:match.start()])
            copied = match.end()
        codes.append(text[copied:])
        return " ".join(codes), comments
    if path.endswith(".py"):
        codes = []
        previous = tokenize.NEWLINE
        try:
            for token in tokenize.generate_tokens(io.StringIO(text).readline):
                if token.type == tokenize.COMMENT or (token.type == tokenize.STRING and previous in (tokenize.NEWLINE, tokenize.INDENT, tokenize.DEDENT)):
                    comments += [(token.start[0] + offset, part) for offset, part in enumerate(token.string.split("\n"))]
                else:
                    codes.append(token.string)
                if token.type not in (tokenize.COMMENT, tokenize.NL):
                    previous = token.type
        except (tokenize.TokenError, SyntaxError):
            return text, []   # 문법 오류는 파이썬 자신이 말한다
        return " ".join(codes), comments
    if path.endswith(HASH_SUFFIXES):
        codes = []
        for number, row in enumerate(text.split("\n"), 1):
            match = CMAKE_LINE_PATTERN.fullmatch(row)
            if match and match.group(2):
                comments.append((number, match.group(2)))
                codes.append(match.group(1))
            else:
                codes.append(row)
        return "\n".join(codes), comments
    return text, []


def _is_vocabulary_path(path: str) -> bool:
    return (path.endswith((*CPP_SUFFIXES, ".py", *HASH_SUFFIXES, *DATA_SUFFIXES)) and not path.startswith(VOCABULARY_SKIP)
            and not path.endswith(VOCABULARY_SKIP_NAMES) and LAYOUT.find_path_type(path) != SOURCE)   # 임포트 원본의 JSON 은 받은 데이터라 이름의 출처가 아니다


def _is_placeholder_part(span: str, start: int, end: int) -> bool:
    """`SW_DEFINE_*` · `_layer<N>Rule` 처럼 자리표시에 붙은 조각인가."""
    before, after = span[:start], span[end:]
    return (after.startswith(("*", "<", "{", "…", "_")) or before.endswith(("*", "}", "…"))
            or (before.endswith(">") and not before.endswith("->")))


def _find_claims(comments: Iterable[tuple[int, str]]) -> list[list]:
    """주석의 백틱 안에서 저장소 것이라 알 수 있는 가리킴 — [줄, 종류(name · member · path), owner, 이름]."""
    claims: list[list] = []
    for line, comment in comments:
        if "`" not in comment or KEEP_MARKER in comment:
            continue
        for span_match in SPAN_PATTERN.finditer(comment):
            span = span_match.group(1)
            for word in span.split():
                word = re.sub(r":\d+$", "", word.strip("\"'()[],;:"))
                if not PATH_PATTERN.fullmatch(word) or ".gen." in word or "..." in word:
                    continue
                if word.split("/")[0] in PATH_ROOTS or word.endswith(".scenario.xml"):
                    claims.append([line, "path", "", word.rstrip("/")])
            for match in CHAIN_PATTERN.finditer(span):
                list_part = match.group(0).replace("~", "").split("::")
                offset = match.start()
                for index, part in enumerate(list_part):
                    start = span.find(part, offset)
                    offset = start + len(part)
                    if _is_placeholder_part(span, start, offset):
                        continue
                    if OURS_PATTERN.fullmatch(part):
                        claims.append([line, "name", "", part])
                    elif index > 0 and (MEMBER_PATTERN.fullmatch(part) or (part[0].isupper() and "_" not in part)):
                        claims.append([line, "member", list_part[index - 1], part])
    return claims


def extract_facts(path: str, text: str) -> dict:
    code, comments = _split_comments(path, text)
    facts: dict = {"word": sorted(set(WORD_PATTERN.findall(code)))}
    if path.endswith(CPP_SUFFIXES):
        type_list = TYPE_PATTERN.findall(code)
        facts["type"] = sorted({name for _, name in type_list})
        facts["enum"] = sorted({name for category, name in type_list if category.startswith("enum")})
    if path.startswith(CLAIM_ROOTS):
        facts["claim"] = _find_claims(comments)
    return facts


def fold_tokens(path: str, facts: dict) -> list[str]:
    """요약 토큰. 가리킴의 줄은 담지 않는다 — 줄만 밀린 커밋에 판정을 다시 내지 않고, 줄은 걸린 것만 사실에서 찾는다(`find_claim_lines`)."""
    token_list = [f"{key}\t{name}" for key in ("word", "type", "enum") for name in facts.get(key, ())]
    token_list += [f"claim\t{path}\t{category}\t{owner}\t{name}" for _, category, owner, name in facts.get("claim", ())]
    return token_list


def _make_path_index(aliases: Iterable[str], claim_set: AbstractSet[str]) -> Callable[[str], bool]:
    """
    가리킨 경로가 저장소 경로(와 그 별칭)의 마디 경계 토막인지 묻는 함수. `Engine/Data` 는 `Source/Engine/Data/<이름>.h` 에 있고, 파일은 확장자 없이 줄기로도 가리킨다.
    가리킨 경로(@p claim_set)의 첫 마디로 시작하는 꼬리만 모아 정렬하고 앞머리를 이분 탐색한다. 경로마다 모든 토막을 집합에 넣던 때는(약 90 만 개) 커밋마다 약 1 초였다.
    """
    head_set = {claim.partition("/")[0] for claim in claim_set}
    if not head_set:
        return lambda name: False
    blob = "\n" + "\n".join(aliases) + "\n"
    head_pattern = re.compile(r"(?<=[\n/])(?:" + "|".join(map(re.escape, sorted(head_set))) + ")/")
    tails = sorted(blob[match.start():blob.index("\n", match.end())] for match in head_pattern.finditer(blob))

    def has_path(name: str) -> bool:
        # 꼬리 자신 · 꼬리의 폴더 앞머리(`이름/`) · 확장자를 뗀 줄기(`이름.` — 첫 `.` 앞이라 점 없는 이름만)
        for prefix in (name, name + "/", *([name + "."] if "." not in name else [])):
            index = bisect.bisect_left(tails, prefix)
            if index < len(tails) and (tails[index] == name if prefix == name else tails[index].startswith(prefix)):
                return True
        return False

    return has_path


def find_missing(tokens: Collection[str], repos: Collection[str]) -> list[tuple[str, str, str, str]]:
    """저장소에 없는 가리킴 (파일, 종류, owner, 이름). @p tokens 는 요약(`fold_tokens`)이고 `in` 이 빨라야 한다(집합 · 사전)."""
    word_list: list[tuple[str, ...]] = []   # 코드에 그 낱말이 없는 것
    path_list: list[tuple[str, ...]] = []
    for token in tokens:
        if not token.startswith("claim\t"):
            continue
        claim = tuple(token.split("\t")[1:])
        _, category, owner, name = claim
        if category == "path":
            path_list.append(claim)
        elif f"word\t{name}" not in tokens:
            if category == "member" and owner != "sw" and f"type\t{owner}" not in tokens:
                continue   # 저장소 것이 아닌 형식
            if category == "member" and not MEMBER_PATTERN.fullmatch(name) and f"enum\t{owner}" not in tokens:
                continue
            word_list.append(claim)
    if word_list:   # 파일 경로의 낱말도 있는 이름이다
        path_word_set = set(WORD_PATTERN.findall("\n".join(repos)))
        word_list = [claim for claim in word_list if claim[3] not in path_word_set]
    if path_list:
        has_path = _make_path_index(repos, {claim[3] for claim in path_list})
        path_list = [claim for claim in path_list if not has_path(claim[3])]
    if path_list:   # 주석은 디스크 경로뿐 아니라 에셋 id 로도 가리킨다
        has_path = _make_path_index([asset_id for path in repos if (asset_id := LAYOUT.find_asset_id(path)) is not None], {claim[3] for claim in path_list})
        path_list = [claim for claim in path_list if not has_path(claim[3])]
    return sorted([*word_list, *path_list])


def find_claim_lines(list_missing: Iterable[tuple[str, str, str, str]], fact_map: Mapping[str, dict]) -> list[tuple[str, int, str, str, str]]:
    """걸린 가리킴마다 그것이 적힌 줄 모두 (파일, 줄, 종류, owner, 이름). @p fact_map 는 걸린 파일의 사실(`extract_facts`)이다."""
    missing_set = set(list_missing)
    return sorted({(path, line, category, owner, name) for path in {claim[0] for claim in missing_set} for line, category, owner, name in fact_map[path]["claim"]
                   if (path, category, owner, name) in missing_set})


def _list_ignored(root: Path, path_list: list[str]) -> set[str]:
    """git 이 무시하는 경로(산출물 · 로컬 상태) — 저장소에 없는 것이 맞다."""
    if not path_list:
        return set()
    return_code, output, error = run_git_bytes(["check-ignore", "-z", "--stdin"], cwd=root, input_bytes="\0".join(path_list).encode("utf-8"), hook_repository=False)
    if return_code not in (0, 1):
        raise RuntimeError(f"git check-ignore 실패: {error.strip()}")
    return set(output.decode("utf-8").split("\0"))


class CommentRefsRule(LintRule):
    id = "comment-refs"
    group = "참조"
    blocks = "주석의 백틱이 가리키는데 저장소에 없는 이름 · 경로"
    why_not_type = "주석 글이 가리키는 것은 컴파일러가 보지 않는다"
    result_inputs = (CONTENT_FOLDERS_FILE,)   # `LAYOUT` 이 에셋 id 를 이 표로 낸다. 표의 주인은 assets 규칙이라 `inputs` 가 아니라 판에만 넣는다

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        """커밋 훅은 어휘 파일이 바뀌었을 때만 돈다. 지운 심볼은 바뀌지 않은 파일의 주석을 낡게 하므로 판정은 늘 저장소 전체다."""
        if not scope.whole_repo and not any(_is_vocabulary_path(path) for path in (*scope.file_list, *scope.removed_list)):
            return []
        repos = list_repo_files(self.root)
        # 어휘 파일은 경로만으로 정해져 파일 목록이 그대로인 커밋은 지난번 목록을 꺼낸다(저장소 2 만 2 천 경로를 커밋마다 가리는 데 10 ~ 20 ms 였다, 2026-12-28).
        vocabularies = self.remember(scope, "paths", (get_repo_digest(self.root),), lambda: [path for path in repos if _is_vocabulary_path(path)])

        def open_vocabulary(want: Iterable[str]) -> Facts:
            return open_facts(self.root, self.id, [__file__, cpp_text.__file__], vocabularies, extract_facts, errors="ignore", want=want, contribute=fold_tokens, in_processes=True)

        facts = open_vocabulary(())
        # 있는 낱말 · 가리킴과 파일 목록이 그대로면(낱말을 처음 더하거나 마지막 것을 빼지 않은 커밋) 약 30 만 토큰을 다시 훑지 않는다.
        list_missing = [tuple(row) for row in self.remember(scope, "", (facts.digest, get_repo_digest(self.root)), lambda: find_missing(facts.summary, repos))]
        # git 의 무시 목록(`.gitignore` 여럿 · `info/exclude` · 전역 설정)은 지문으로 다 담을 수 없어 기억 밖에서 늘 묻는다. 없는 경로가 없으면 git 을 띄우지 않는다.
        ignored_set = _list_ignored(self.root, sorted({name for _, category, _, name in list_missing if category == "path"}))
        list_missing = [row for row in list_missing if not (row[1] == "path" and row[3] in ignored_set)]
        if not list_missing:
            return []
        fact_map = open_vocabulary({row[0] for row in list_missing}).fact_map   # 걸린 때만 — 줄 번호를 낸다
        return [f"{path}:{line}: 주석이 가리키는 `{f'{owner}::{name}' if owner else name}` 가 저장소에 없다 — 지금 이름 · 경로로 고치거나 문장을 지운다"
                f"(예시는 `<이름>`, 일부러 적는 옛 이름은 {KEEP_MARKER})"
                for path, line, _, owner, name in find_claim_lines(list_missing, fact_map)]

    def self_check(self) -> None:
        source = ("class Widget : public Base { void draw(); }; enum class Mode { Fast };\n"
                  "// `Widget::draw` · `Widget::paint` · `Mode::Slow` · `Unity::Paint` · `Material.SetColor` · `_oldName` · `SW_GONE_*`\n")
        facts = extract_facts("Source/A/Widget.h", source)
        missing = find_missing(set(fold_tokens("Source/A/Widget.h", facts)), ["Source/A/Widget.h"])
        assert [(owner, name) for _, _, owner, name in missing] == [("Mode", "Slow"), ("Widget", "paint"), ("", "_oldName")], missing
