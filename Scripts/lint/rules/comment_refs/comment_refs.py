"""
Scripts/lint/rules/comment_refs/comment_refs.py

주석이 백틱으로 가리키는 이름 · 경로가 저장소에 있는지 본다. 이름을 바꾸거나 지운 커밋이 다른 파일의 주석을 낡게 해도 컴파일러 · 빌드는 말하지 않는다.

외부 API · 상용 엔진 이름은 허용 목록이 아니라 꼴로 거른다. 저장소 것이라고 글자만으로 알 수 있는 것만 판정한다.
- 이름: `SW_X` · `sw_x` · `gv_x` · `kPascalCase` · `_camelCase`(안쪽에 대문자), 그리고 저장소가 정의한 형식의 `Owner::member`(`.` 구분자 · snake_case 멤버는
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
from typing import AbstractSet, Callable, Iterable, Mapping

from common import cpp_text
from common.content_roots import SOURCE, get_content_layout
from common.cpp_text import CPP_TOKEN
from common.git import run_git_bytes
from common.project_constants import CONTENT_FOLDERS_FILE
from common.project_paths import get_project_root
from lint.index_cache import open_facts
from lint.lint_rule import LintRule
from lint.lint_scope import LintScope, get_repo_digest, list_repo_files

LAYOUT = get_content_layout(get_project_root())
CLAIM_ROOTS = ("Source/", "Test/", "Scripts/", "cmake/", "CMakeLists.txt")   # 주석을 판정하는 곳
CPP_SUFFIXES = (".h", ".cpp", ".inl", ".xxx", ".hlsl", ".hlsli", ".js", ".in")
HASH_SUFFIXES = (".cmake", ".sh", ".toml", "CMakeLists.txt")
DATA_SUFFIXES = (".json",)
VOCABULARY_SKIP = ("Test/Golden/", "Scripts/lint/rules/comment_refs/comment_refs.py", "Scripts/lint/tests/test_comment_refs.py")
VOCABULARY_SKIP_NAMES = ("BannedNames.json", "Baseline.json")   # 옛 이름 · 지운 파일을 일부러 적는 표
KEEP_MARKER = "keep-old-name"

PATH_ROOTS = frozenset(("Source", "Test", "Scripts", "cmake", "Config", "docs", "Content", "ThirdParty", ".claude",
                        "Core", "Foundation", "Engine", "Editor", "Game", "Dev", "Host", "Programs"))

SPAN_PATTERN = re.compile(r"(?<!`)`([^`\n]+)`(?!`)")
PATH_PATTERN = re.compile(r"[\w.\-]+(?:/[\w.\-]+)+/?")
CHAIN_PATTERN = re.compile(r"[A-Za-z_]\w*(?:::~?[A-Za-z_]\w*)*", re.ASCII)   # `gv_이름` 의 한글은 이름이 아니다
OURS_PATTERN = re.compile(r"SW_[A-Z0-9_]*[A-Z0-9]|sw_[a-z0-9_]*[a-z0-9]|gv_\w+|k[A-Z][A-Za-z0-9]*|_(?:s_)?[a-z][a-z0-9]*[A-Z][A-Za-z0-9]*")
MEMBER_PATTERN = re.compile(r"_?[a-z][A-Za-z0-9]*|k[A-Z][A-Za-z0-9]*")
TYPE_PATTERN = re.compile(r"\b(enum(?:\s+class|\s+struct)?|class|struct|namespace)\s+(?:SW_\w+\s+)?([A-Z]\w*)\s*(?:final\s*)?(?:\{|:(?!:))")
WORD_PATTERN = re.compile(r"[A-Za-z_]\w*")
CMAKE_LINE_PATTERN = re.compile(r'((?:[^#"\\]|\\.|"(?:\\.|[^"\\])*")*)(#.*)?')


def _split_comments(path: str, text: str) -> tuple[str, list[tuple[int, str]]]:
    """(주석을 뺀 글, [(줄, 주석 한 줄)]). Python 은 docstring 도 주석이다."""
    list_comment: list[tuple[int, str]] = []
    if path.endswith(CPP_SUFFIXES):
        list_code: list[str] = []
        copied, line, counted = 0, 1, 0
        for match in CPP_TOKEN.finditer(text):
            if not match.group(0).startswith(("//", "/*")):
                continue
            line += text.count("\n", counted, match.start())
            counted = match.start()
            list_comment += [(line + offset, part) for offset, part in enumerate(match.group(0).split("\n"))]
            list_code.append(text[copied:match.start()])
            copied = match.end()
        list_code.append(text[copied:])
        return " ".join(list_code), list_comment
    if path.endswith(".py"):
        list_code = []
        previous = tokenize.NEWLINE
        try:
            for token in tokenize.generate_tokens(io.StringIO(text).readline):
                if token.type == tokenize.COMMENT or (token.type == tokenize.STRING and previous in (tokenize.NEWLINE, tokenize.INDENT, tokenize.DEDENT)):
                    list_comment += [(token.start[0] + offset, part) for offset, part in enumerate(token.string.split("\n"))]
                else:
                    list_code.append(token.string)
                if token.type not in (tokenize.COMMENT, tokenize.NL):
                    previous = token.type
        except (tokenize.TokenError, SyntaxError):
            return text, []   # 문법 오류는 파이썬 자신이 말한다
        return " ".join(list_code), list_comment
    if path.endswith(HASH_SUFFIXES):
        list_code = []
        for number, row in enumerate(text.split("\n"), 1):
            match = CMAKE_LINE_PATTERN.fullmatch(row)
            if match and match.group(2):
                list_comment.append((number, match.group(2)))
                list_code.append(match.group(1))
            else:
                list_code.append(row)
        return "\n".join(list_code), list_comment
    return text, []


def _is_vocabulary_path(path: str) -> bool:
    return (path.endswith((*CPP_SUFFIXES, ".py", *HASH_SUFFIXES, *DATA_SUFFIXES)) and not path.startswith(VOCABULARY_SKIP)
            and not path.endswith(VOCABULARY_SKIP_NAMES) and LAYOUT.find_path_kind(path) != SOURCE)   # 임포트 원본의 JSON 은 받은 데이터라 이름의 출처가 아니다


def _is_placeholder_part(span: str, start: int, end: int) -> bool:
    """`SW_DEFINE_*` · `_layer<N>Rule` 처럼 자리표시에 붙은 조각인가."""
    before, after = span[:start], span[end:]
    return (after.startswith(("*", "<", "{", "…", "_")) or before.endswith(("*", "}", "…"))
            or (before.endswith(">") and not before.endswith("->")))


def _find_claims(comments: Iterable[tuple[int, str]]) -> list[list]:
    """주석의 백틱 안에서 저장소 것이라 알 수 있는 가리킴 — [줄, 종류(name · member · path), owner, 이름]."""
    list_claim: list[list] = []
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
                    list_claim.append([line, "path", "", word.rstrip("/")])
            for match in CHAIN_PATTERN.finditer(span):
                list_part = match.group(0).replace("~", "").split("::")
                offset = match.start()
                for index, part in enumerate(list_part):
                    start = span.find(part, offset)
                    offset = start + len(part)
                    if _is_placeholder_part(span, start, offset):
                        continue
                    if OURS_PATTERN.fullmatch(part):
                        list_claim.append([line, "name", "", part])
                    elif index > 0 and (MEMBER_PATTERN.fullmatch(part) or (part[0].isupper() and "_" not in part)):
                        list_claim.append([line, "member", list_part[index - 1], part])
    return list_claim


def extract_facts(path: str, text: str) -> dict:
    code, comments = _split_comments(path, text)
    facts: dict = {"word": sorted(set(WORD_PATTERN.findall(code)))}
    if path.endswith(CPP_SUFFIXES):
        list_type = TYPE_PATTERN.findall(code)
        facts["type"] = sorted({name for _, name in list_type})
        facts["enum"] = sorted({name for kind, name in list_type if kind.startswith("enum")})
    if path.startswith(CLAIM_ROOTS):
        facts["claim"] = _find_claims(comments)
    return facts


def fold_tokens(path: str, facts: dict) -> list[str]:
    list_token = [f"{key}\t{name}" for key in ("word", "type", "enum") for name in facts.get(key, ())]
    list_token += [f"claim\t{path}\t{line}\t{kind}\t{owner}\t{name}" for line, kind, owner, name in facts.get("claim", ())]
    return list_token


def _make_path_index(list_alias: Iterable[str], set_claim: AbstractSet[str]) -> Callable[[str], bool]:
    """
    가리킨 경로가 저장소 경로(와 그 별칭)의 마디 경계 토막인지 묻는 함수. `Engine/Data` 는 `Source/Engine/Data/<이름>.h` 에 있고, 파일은 확장자 없이 줄기로도 가리킨다.
    가리킨 경로(@p set_claim)의 첫 마디로 시작하는 꼬리만 모아 정렬하고 앞머리를 이분 탐색한다. 경로마다 모든 토막을 집합에 넣던 때는(약 90 만 개) 커밋마다 약 1 초였다.
    """
    set_head = {claim.partition("/")[0] for claim in set_claim}
    if not set_head:
        return lambda name: False
    blob = "\n" + "\n".join(list_alias) + "\n"
    head_pattern = re.compile(r"(?<=[\n/])(?:" + "|".join(map(re.escape, sorted(set_head))) + ")/")
    list_tail = sorted(blob[match.start():blob.index("\n", match.end())] for match in head_pattern.finditer(blob))

    def has_path(name: str) -> bool:
        # 꼬리 자신 · 꼬리의 폴더 앞머리(`이름/`) · 확장자를 뗀 줄기(`이름.` — 첫 `.` 앞이라 점 없는 이름만)
        for prefix in (name, name + "/", *([name + "."] if "." not in name else [])):
            index = bisect.bisect_left(list_tail, prefix)
            if index < len(list_tail) and (list_tail[index] == name if prefix == name else list_tail[index].startswith(prefix)):
                return True
        return False

    return has_path


def find_missing(list_token: Iterable[str], list_repo: Iterable[str]) -> list[tuple[str, int, str, str, str]]:
    """저장소에 없는 가리킴 (파일, 줄, 종류, owner, 이름)."""
    map_known: dict[str, set[str]] = {"word": set(), "type": set(), "enum": set()}
    list_claim: list[tuple[str, int, str, str, str]] = []
    for token in list_token:
        row = token.split("\t")
        if row[0] == "claim":
            list_claim.append((row[1], int(row[2]), row[3], row[4], row[5]))
        else:
            map_known[row[0]].add(row[1])
    list_alias: list[str] = []   # 저장소 경로와 그 별칭(콘텐츠 id)
    for path in list_repo:
        map_known["word"].update(WORD_PATTERN.findall(path))
        list_path = [path]
        if (asset_id := LAYOUT.find_asset_id(path)) is not None:
            list_path.append(asset_id)   # 주석은 디스크 경로뿐 아니라 에셋 id 로도 가리킨다
        for alias in list_path:
            list_alias.append(alias)
    has_path = _make_path_index(list_alias, {claim[4] for claim in list_claim if claim[2] == "path"})

    def is_missing(kind: str, owner: str, name: str) -> bool:
        if kind == "path":
            return not has_path(name)
        if kind == "name":
            return name not in map_known["word"]
        if owner != "sw" and owner not in map_known["type"]:
            return False   # 저장소 것이 아닌 형식
        if not MEMBER_PATTERN.fullmatch(name) and owner not in map_known["enum"]:
            return False
        return name not in map_known["word"]

    return sorted(claim for claim in list_claim if is_missing(*claim[2:]))


def _list_ignored(root: Path, list_path: list[str]) -> set[str]:
    """git 이 무시하는 경로(산출물 · 로컬 상태) — 저장소에 없는 것이 맞다."""
    if not list_path:
        return set()
    return_code, output, error = run_git_bytes(["check-ignore", "-z", "--stdin"], cwd=root, input_bytes="\0".join(list_path).encode("utf-8"), hook_repository=False)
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
        if not scope.whole_repo and not any(_is_vocabulary_path(path) for path in (*scope.list_file, *scope.list_removed)):
            return []
        list_repo = list_repo_files(self.root)
        facts = open_facts(self.root, self.id, [__file__, cpp_text.__file__], [path for path in list_repo if _is_vocabulary_path(path)],
                           extract_facts, errors="ignore", contribute=fold_tokens)

        # 낱말 · 가리킴 토큰과 파일 목록이 그대로면(낱말을 더하거나 빼지 않은 커밋) 약 30 만 토큰을 다시 훑지 않는다.
        list_missing = self.remember(scope, "", (facts.digest, get_repo_digest(self.root)), lambda: find_missing(facts.summary, list_repo))
        # git 의 무시 목록(`.gitignore` 여럿 · `info/exclude` · 전역 설정)은 지문으로 다 담을 수 없어 기억 밖에서 늘 묻는다. 없는 경로가 없으면 git 을 띄우지 않는다.
        set_ignored = _list_ignored(self.root, sorted({name for _, _, kind, _, name in list_missing if kind == "path"}))
        return [f"{path}:{line}: 주석이 가리키는 `{f'{owner}::{name}' if owner else name}` 가 저장소에 없다 — 지금 이름 · 경로로 고치거나 문장을 지운다"
                f"(예시는 `<이름>`, 일부러 적는 옛 이름은 {KEEP_MARKER})"
                for path, line, kind, owner, name in list_missing if not (kind == "path" and name in set_ignored)]

    def self_check(self) -> None:
        source = ("class Widget : public Base { void draw(); }; enum class Mode { Fast };\n"
                  "// `Widget::draw` · `Widget::paint` · `Mode::Slow` · `Unity::Paint` · `Material.SetColor` · `_oldName` · `SW_GONE_*`\n")
        facts = extract_facts("Source/A/Widget.h", source)
        missing = find_missing(fold_tokens("Source/A/Widget.h", facts), ["Source/A/Widget.h"])
        assert [(owner, name) for _, _, _, owner, name in missing] == [("Mode", "Slow"), ("Widget", "paint"), ("", "_oldName")], missing
