"""
Scripts/lint/rules/docs_shape/docs_shape.py

문서(.md) 꼴 두 가지를 본다. 표는 `Scripts/lint/rules/docs_shape/DocsShape.json`.
- `_shapes`: 할 일 문서(`docs/NEXT.md`)에 규칙 · 결정 절, 진행 상태 표, 하지 않기로 한 목록의 꼴이 오면 옮길 곳을 알린다. docs 는 계획 · 할 일 · 규칙만이고 규칙은 `docs/agents/` 다(CLAUDE.md).
- `_links`: git 이 아는 .md 전부(ThirdParty 빼고)의 가리킴이 살아 있는지 본다. 마크다운 링크 `[..](경로#절)` 의 파일 · 절 머리, 백틱 안의 저장소 상대 경로,
  NEXT 의 절을 가리키는 글(`NEXT "절"` · `NEXT 의 절 이름 절`), 규칙 문서의 절을 가리키는 글(`[CppStyle](CppStyle.md) "절"` · `FolderLayout.md "절"`)이다.
  파일을 옮기거나 절 이름을 바꾸면 가리킴이 소리 없이 낡는다.
- `_links.index`: 목차 문서(`AGENTS.md`)가 규칙 폴더(`docs/agents/`)의 문서를 모두 가리키는지 본다. 목차에 없는 규칙 문서는 아무도 읽지 않는다.
왜 린트인가. 문서에 무엇을 적는지, 문서 글이 어느 파일을 가리키는지는 형식이 말하지 못한다.
"""

from __future__ import annotations

import bisect
import functools
import posixpath
import re
from typing import Callable, Iterable, Mapping, Sequence

from common.cpp_text import get_line_of
from common.project_constants import NEXT_DOCUMENT
from common.project_paths import SKIP_THIRD_PARTY
from lint.lint_rule import LintRule, SourceFile
from lint.lint_scope import LintScope, list_repo_files, read_text

_FENCE = re.compile(r"^\s*(```|~~~)")
_HEADING = re.compile(r"^#{1,6}\s+(.+?)\s*#*\s*$")
_LINK = re.compile(r"(?<!!)\[[^\]\n]*\]\(([^()\s]+)(?:\s+\"[^\"]*\")?\)")
_CODE_SPAN = re.compile(r"`([^`\n]+)`")
# NEXT 의 절 가리킴: `NEXT "절"` · `[NEXT](../NEXT.md) "절"` · `NEXT 의 「절」` · `NEXT 의 절 이름 절`
_NEXT_QUOTED = re.compile(r"NEXT(?:\.md)?(?:\]\([^)\s]*\))?`?(?:\s*의)?\s*[\"“「]([^\"”」\n]+)[\"”」]")
# 규칙 문서의 절 가리킴: `CppStyle "절"` · `CppStyle.md "절"` · `[CppStyle](CppStyle.md) 의 "절"`. 이름이 `docs/agents/` 의 문서가 아니면 판정에서 빠진다
_DOC_QUOTED = re.compile(r"\b([A-Z][A-Za-z]+)(?:\.md)?(?:\]\([^)\s]*\))?`?(?:\s*의)?\s*[\"“「]([^\"”」\n]+)[\"”」]")
RULE_FOLDER = "docs/agents/"
_NEXT_NAMED = re.compile(r"NEXT(?:\.md)?(?:\]\([^)\s]*\))?`?\s*의\s+([^\s\"“「`(]+(?:\s[^\s\"“「`(]+){0,3}?)\s+절")


def _find_document_shape_problems(path: str, text: str, shapes: Mapping[str, str]) -> list[str]:
    """문서 @p path 의 줄 가운데 `shapes`(줄 정규식 → 옮길 곳)에 맞는 줄마다 안내 하나."""
    list_problem: list[str] = []
    for pattern, hint in shapes.items():
        for match in re.finditer(pattern, text, re.M):
            line = get_line_of(text, match.start())
            list_problem.append(f"{path}:{line}: {hint}(DocsShape.json _shapes)")
    return list_problem


def _make_anchor(heading: str) -> str:
    """GitHub 식 절 앵커 — 소문자, 낱말 글자 · `-` · 공백만 남기고 공백은 `-`."""
    return re.sub(r"[^\w\- ]", "", heading.strip().lower()).replace(" ", "-")


def scan_document(path: str, text: str, roots: Sequence[str]) -> tuple[list[tuple[int, str, str, str]], list[str]]:
    """
    문서 @p path 를 한 번 훑어 (가리킴, 절 머리 글). 가리킴은 (줄, 종류, 저장소 기준 경로, 절)이고 종류는 `link`(마크다운 링크) · `path`(백틱 경로) ·
    `next`(NEXT 의 절) · `section`(규칙 문서의 절 — 없는 문서 이름이면 판정이 건너뛴다)다. 코드 울타리 안은 예시라 보지 않는다. 같은 문서 안 앵커 링크의 파일은 `path` 자신이다.
    줄마다 정규식을 돌기 전에 글자 하나로 거른다(문서 전체 약 640 KB 를 커밋 훅 예산 안에 훑는다).
    """
    list_reference: list[tuple[int, str, str, str]] = []
    list_heading: list[str] = []
    folder = posixpath.dirname(path)
    tuple_root = tuple(roots)
    in_fence = False
    for number, line in enumerate(text.split("\n"), 1):
        if "```" in line or "~~~" in line:
            if _FENCE.match(line):
                in_fence = not in_fence
                continue
        if in_fence:
            continue
        if line.startswith("#") and (match := _HEADING.match(line)):
            list_heading.append(match.group(1))
        if "](" in line:
            list_reference += _find_links(number, line, path, folder)
        if "`" in line and tuple_root:
            for match in _CODE_SPAN.finditer(line):
                for token in match.group(1).split():
                    token = token.strip("\"'()[],;")
                    if token.startswith(tuple_root):
                        list_reference.append((number, "path", re.sub(r"[:#].*$", "", token), ""))
        if "NEXT" in line:
            for pattern in (_NEXT_QUOTED, _NEXT_NAMED):
                for match in pattern.finditer(line):
                    list_reference.append((number, "next", NEXT_DOCUMENT, match.group(1).strip()))
        if "\"" in line or "“" in line or "「" in line:
            for match in _DOC_QUOTED.finditer(line):
                if match.group(1) != "NEXT":
                    list_reference.append((number, "section", f"{RULE_FOLDER}{match.group(1)}.md", match.group(2).strip()))
    return list_reference, list_heading


def _find_links(number: int, line: str, path: str, folder: str) -> list[tuple[int, str, str, str]]:
    list_reference: list[tuple[int, str, str, str]] = []
    for match in _LINK.finditer(line):
        target, _, anchor = match.group(1).partition("#")
        if re.match(r"^[a-z][a-z0-9+.-]*:", target, re.I):   # http: · mailto: · vscode: …
            continue
        resolved = path if not target else posixpath.normpath(target.lstrip("/") if target.startswith("/") else posixpath.join(folder, target))
        list_reference.append((number, "link", resolved, anchor))
    return list_reference


def exists_in(list_repo: Sequence[str], target: str) -> bool:
    """정렬된 저장소 파일 목록 @p list_repo 에 파일 @p target 이 있거나, 폴더면 그 아래 파일이 있는가(이분 탐색)."""
    stem = target.rstrip("/")
    for key in (stem, stem + "/"):
        index = bisect.bisect_left(list_repo, key)
        if index < len(list_repo) and (list_repo[index] == stem or list_repo[index].startswith(stem + "/")):
            return True
    return False


def find_reference_problems(path: str, references: Iterable[tuple[int, str, str, str]], list_repo: Sequence[str],
                            get_heading_list: Callable[[str], list[str]], skips: Sequence[str]) -> list[str]:
    """
    가리킴마다 파일(폴더면 그 아래 파일 하나라도) · 절 머리가 있는지. @p list_repo 는 정렬된 저장소 파일, @p get_heading_list 는 경로 → 절 머리 목록,
    @p skips 는 건너뛸 경로 정규식(글롭 · 자리표시 · 생성물).
    """
    list_problem: list[str] = []
    for line, kind, target, section in references:
        where = f"{path}:{line}"
        if kind == "section" and exists_in(list_repo, target) is False:
            continue   # 규칙 문서 이름이 아닌 낱말 뒤의 따옴표다
        if kind not in ("next", "section") and any(re.search(skip, target) for skip in skips):
            continue
        if not exists_in(list_repo, target):
            list_problem.append(f"{where}: `{target}` 가 저장소에 없다 — 옮겼으면 새 경로로, 지웠으면 가리킴을 지운다(DocsShape.json _links)")
            continue
        if not section or not target.endswith(".md"):
            continue
        list_heading = get_heading_list(target)
        if kind == "link" and section not in {_make_anchor(heading) for heading in list_heading}:
            list_problem.append(f"{where}: `{target}#{section}` 의 절이 없다(DocsShape.json _links)")
        elif kind == "next" and not any(section in heading for heading in list_heading):
            list_problem.append(f"{where}: NEXT 에 \"{section}\" 절이 없다 — 지금 절 이름으로 고치거나 가리킴을 지운다(DocsShape.json _links)")
        elif kind == "section" and not any(section in heading for heading in list_heading):
            list_problem.append(f"{where}: `{target}` 에 \"{section}\" 절이 없다 — 지금 절 이름으로 고치거나 가리킴을 지운다(DocsShape.json _links)")
    return list_problem


def find_index_problems(index_path: str, index_references: Iterable[tuple[int, str, str, str]], list_repo: Sequence[str], folder: str) -> list[str]:
    """목차 문서 @p index_path 의 링크가 @p folder 의 .md 를 모두 가리키는지. 빠진 문서마다 안내 하나."""
    linked = {target for _, kind, target, _ in index_references if kind == "link"}
    return [f"{index_path}: `{document}` 를 목차 표가 가리키지 않는다 — 언제 읽는지 한 줄을 표에 더한다(DocsShape.json _links.index)"
            for document in list_repo if document.startswith(folder) and document.endswith(".md") and "/" not in document[len(folder):] and document not in linked]


class DocsShapeRule(LintRule):
    id = "docs-shape"
    group = "경계"
    blocks = "할 일 문서의 규칙 · 결정 · 진행 상태 꼴, 문서의 낡은 링크 · 경로 · 절 가리킴"
    why_not_type = "문서에 무엇을 적는지, 문서 글이 어느 파일을 가리키는지는 형식이 아니다"
    tables = ("",)
    roots = ("",)
    suffixes = (".md",)
    skip_parts = SKIP_THIRD_PARTY
    caches_inspect = True   # 문서 글과 표(`_links.roots` · `_shapes`)만 읽는다. 가리킨 파일이 있는지는 `evaluate` 가 본다

    @functools.cached_property
    def table(self) -> dict:
        return self.read_table()   # 문서마다 표를 다시 읽지 않는다

    def inspect(self, file: SourceFile) -> dict:
        table = self.table
        list_reference, list_heading = scan_document(file.path, file.text, table["_links"]["roots"])
        return {"references": list_reference, "heading": list_heading,
                "shapes": _find_document_shape_problems(file.path, file.text, table["_shapes"].get(file.path, {}))}

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[str]:
        if not found and not scope.list_removed:
            return []   # 볼 문서 · 지운 파일이 없으면 저장소 목록(git ls-files)을 만들지 않는다(layers 와 같은 길)
        table = self.table
        list_repo = list_repo_files(self.root)   # git ls-files 한 번(캐시), 정렬된 목록

        def get_heading_list(target: str) -> list[str]:
            if target in found:
                return found[target]["heading"]
            text = read_text(self.root / target)   # 커밋 훅: 스테이지 밖 문서는 절을 가리킬 때만 읽는다
            return scan_document(target, text, ())[1] if text is not None else []

        list_problem: list[str] = []
        for path, value in found.items():
            list_problem += value["shapes"]
            list_problem += find_reference_problems(path, value["references"], list_repo, get_heading_list, table["_links"]["skip"])
        if not scope.whole_repo:
            list_problem += self.find_unchanged_document_problems(scope, found, list_repo, get_heading_list)
        index = table["_links"]["index"]
        if scope.whole_repo or any(path == index["document"] or path.startswith(index["folder"]) for path in found):
            if index["document"] in found:
                index_references = found[index["document"]]["references"]
            else:
                text = read_text(self.root / index["document"])
                index_references = scan_document(index["document"], text, ())[0] if text is not None else []
            list_problem += find_index_problems(index["document"], index_references, list_repo, index["folder"])
        return list_problem

    def find_unchanged_document_problems(self, scope: LintScope, found: Mapping[str, object], list_repo: Sequence[str],
                                         get_heading_list: Callable[[str], list[str]]) -> list[str]:
        """
        커밋 훅: 이 커밋이 지운 파일 · 고친 문서(절 머리)를 가리키는 스테이지 밖 문서의 낡은 가리킴. 바뀌지 않은 문서는 범위에 없어, 파일을 지우거나
        절 이름을 바꾼 커밋이 다른 문서의 가리킴을 낡게 만들어도 묶음 검증(`--all`)까지 지나갔다. 가리키는 쪽 문서는 대상 줄기 낱말이 든 것만 연다.
        """
        set_target = {*scope.list_removed, *found}
        if not set_target:
            return []
        list_stem = sorted({posixpath.basename(target).split(".")[0] for target in set_target})

        def is_affected(target: str) -> bool:
            folder = target.rstrip("/") + "/"
            return target in set_target or any(removed.startswith(folder) for removed in scope.list_removed)

        list_problem: list[str] = []
        for path in list_repo:
            if path in found or not self.selects(path):
                continue
            text = read_text(self.root / path)
            if text is None or not any(stem in text for stem in list_stem):
                continue
            list_reference = [reference for reference in scan_document(path, text, self.table["_links"]["roots"])[0] if is_affected(reference[2])]
            list_problem += find_reference_problems(path, list_reference, list_repo, get_heading_list, self.table["_links"]["skip"])
        return list_problem

    def self_check(self) -> None:
        shapes ={"^#{2,}\\s.*지킬 결정": "agents 로", "남김\\s*[(:]": "커밋으로"}
        assert _find_document_shape_problems("docs/NEXT.md", "# 할 일\n\n## 지킬 결정\n- a. 남김(까닭)\n", shapes) == [   # 양성: 머리말 · 목록 꼴, 줄 번호
            "docs/NEXT.md:3: agents 로(DocsShape.json _shapes)",
            "docs/NEXT.md:4: 커밋으로(DocsShape.json _shapes)"]
        assert _find_document_shape_problems("docs/NEXT.md", "## 0.1 통합\n- 결정을 지킬 곳을 본다. 남긴 몫\n", shapes) == []   # 음성: 머리말이 아닌 줄 · 다른 활용
        assert _make_anchor("2. 결함 수정") == "2-결함-수정" and _make_anchor("A · B") == "a--b"
        text = "[a](../NEXT.md#2-결함-수정) `Scripts/x.py:3` [NEXT](../NEXT.md) \"결함\"\n```\n`Source/gone.h`\n```\n"
        assert find_index_problems("AGENTS.md", [(1, "link", "docs/agents/A.md", "")], ["docs/agents/A.md", "docs/agents/B.md", "docs/agents/x/C.md"], "docs/agents/") == [
            "AGENTS.md: `docs/agents/B.md` 를 목차 표가 가리키지 않는다 — 언제 읽는지 한 줄을 표에 더한다(DocsShape.json _links.index)"]
        assert scan_document("docs/agents/A.md", text, ("Source/", "Scripts/"))[0] == [
            (1, "link", "docs/NEXT.md", "2-결함-수정"), (1, "link", "docs/NEXT.md", ""), (1, "path", "Scripts/x.py", ""), (1, "next", "docs/NEXT.md", "결함")]
