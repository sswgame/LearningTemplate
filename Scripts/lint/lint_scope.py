"""
Scripts/lint/lint_scope.py

규칙이 볼 파일 — 린트 규칙은 이 목록의 파일만 본다(`lint_rule.py`). 규칙은 저장소를 스스로 걷지 않고 이 목록에서 고른다.

- 커밋 훅(`py -3 -m Scripts lint`): 스테이지된 파일(더하기 · 고치기)과 지운 파일(옮기기의 옛 자리 포함). 커밋 비용이 저장소 크기가 아니라
  바뀐 양에 비례한다 — clang-tidy 를 바뀐 파일에만 돌리는 것, 언리얼 UBT 가 바뀐 모듈만 다시 짓는 것과 같다.
- `--all`(묶음 검증): git 이 아는 저장소 전체(추적 + 무시되지 않은 새 파일). `whole_repo` 가 참이다.

저장소 전체를 봐야만 내릴 수 있는 판정(낡은 예외 · 기준선 줄)은 `whole_repo` 일 때만 낸다 — 바뀐 파일만 보고 "더는 안 쓰인다" 고 말할 수 없다.
여러 파일의 관계를 보는 규칙은 `index_cache` 로 저장소 전체 색인을 바뀐 파일만 다시 계산해 쓴다.
"""

from __future__ import annotations

import functools
import os
import tempfile
from dataclasses import dataclass
from pathlib import Path
from typing import Iterable, Sequence

from common.git import run_git_bytes, run_git_in_hook_repository


def run_git_lines(project_root: Path, list_argument: list[str]) -> list[str]:
    """`-z` 로 찍은 git 경로 목록. 실패하면 멈춘다 — 빈 목록이면 커밋 훅이 검사 없이 통과한다."""
    result = run_git_in_hook_repository([*list_argument, "-z"], cwd=project_root)   # 커밋하는 인덱스(`git commit -a` 의 임시 인덱스 포함)를 본다
    if result.return_code != 0:
        raise RuntimeError(f"git {' '.join(list_argument)} 실패: {result.stderr.strip()}")
    return [path for path in result.stdout.split("\0") if path]


@functools.cache
def read_index_keys(project_root: Path) -> dict[str, str]:
    """인덱스(스테이지)의 경로 → 블롭 id(`ls-files -s`, 작업 트리를 걷지 않는다)."""
    map_key: dict[str, str] = {}
    for entry in run_git_lines(project_root, ["ls-files", "-s"]):
        head, _, path = entry.partition("\t")
        map_key[path] = head.split()[1]
    return map_key


@dataclass(frozen=True)
class CheckoutChanges:
    """작업 트리가 인덱스와 어떻게 다른가 — 저장소 목록 · 색인 키(`index_cache`) · 부분 스테이지 검사가 함께 쓴다."""
    set_changed: frozenset[str]     # 작업 트리가 인덱스와 다른 파일(지운 것 포함)
    set_deleted: frozenset[str]     # 인덱스에 있고 작업 트리에서 지운 파일
    set_untracked: frozenset[str]   # 무시되지 않은 새 파일


@functools.cache
def read_checkout_changes(project_root: Path) -> CheckoutChanges:
    """
    작업 트리를 `status` 한 번으로 걷는다. 따로 묻던 넷(ls-files --deleted · --others 두 번 · diff)은 작업 트리를 여러 번 걸어 커밋 훅 하나에 약 0.6 초였다.
    `--no-optional-locks` 는 status 가 인덱스를 고쳐 쓰지 않게 한다(커밋 중인 인덱스).
    """
    set_changed: set[str] = set()
    set_deleted: set[str] = set()
    set_untracked: set[str] = set()
    for entry in run_git_lines(project_root, ["--no-optional-locks", "status", "--porcelain=v1", "--untracked-files=all", "--no-renames"]):
        code, path = entry[:2], entry[3:]   # `XY 경로` — Y 는 작업 트리 쪽
        if code == "??":
            set_untracked.add(path)
        elif code[1] != " ":
            set_changed.add(path)
            if code[1] == "D":
                set_deleted.add(path)
    return CheckoutChanges(frozenset(set_changed), frozenset(set_deleted), frozenset(set_untracked))


@functools.cache
def list_repo_files(project_root: Path) -> tuple[str, ...]:
    """git 이 아는 저장소 파일(추적 + 무시되지 않은 새 파일, 작업 트리에서 지운 것은 뺀다) — 저장소 기준 posix 경로, 정렬."""
    state = read_checkout_changes(project_root)
    return tuple(sorted((read_index_keys(project_root).keys() - state.set_deleted) | state.set_untracked))


def is_under(relative: str, roots: Sequence[str]) -> bool:
    return any(root == "" or relative == root or relative.startswith(root.rstrip("/") + "/") for root in roots)


@dataclass(frozen=True)
class LintScope:
    list_file: tuple[str, ...]      # 볼 파일(있는 것), 저장소 기준 posix 경로
    list_removed: tuple[str, ...]   # 이 커밋이 지우는 파일 — 역참조 규칙이 본다
    whole_repo: bool

    def select(self, roots: Sequence[str] = ("",), suffixes: Sequence[str] = (), skip_parts: Sequence[str] = ()) -> list[str]:
        """`roots`(저장소 기준 폴더, `""` 은 전체) 아래, 접미사가 `suffixes`(비우면 모두)이고 `skip_parts` 마디가 없는 파일."""
        tuple_suffix = tuple(suffixes)
        return [path for path in self.list_file
                if is_under(path, roots) and (not tuple_suffix or path.endswith(tuple_suffix))
                and not (skip_parts and any(part in skip_parts for part in path.split("/")))]

    def touches(self, roots: Sequence[str], suffixes: Sequence[str] = (), files: Iterable[str] = ()) -> bool:
        """(`roots` 는 늘 적는다 — 기본이 저장소 전체이던 때 `files` 만 준 물음이 언제나 참이라, 커밋마다 저장소 전체에 clang-format 을 돌렸다.) 더하거나 고치거나 지운 파일 가운데 `roots` · `suffixes` 에 들거나 `files` 인 것이 있는가 — 색인 규칙이 돌지 정한다."""
        tuple_suffix = tuple(suffixes)
        set_file = set(files)
        return any(path in set_file or (is_under(path, roots) and (not tuple_suffix or path.endswith(tuple_suffix)))
                   for path in (*self.list_file, *self.list_removed))


def make_whole_scope(project_root: Path) -> LintScope:
    return LintScope(list_repo_files(project_root), (), True)


def make_changed_scope(project_root: Path) -> LintScope:
    """작업 트리가 HEAD 와 다른 파일과 새 파일 — `format` 의 기본 대상."""
    set_changed = {*run_git_lines(project_root, ["diff", "--name-only", "HEAD"]), *run_git_lines(project_root, ["ls-files", "--others", "--exclude-standard"])}
    return LintScope(tuple(sorted(path for path in set_changed if (project_root / path).is_file())), (), False)


def list_merge_parents(project_root: Path) -> list[str]:
    """병합 중이면 들여오는 커밋들(`MERGE_HEAD` 의 줄 — 문어발 병합은 여럿), 아니면 빈 목록."""
    result = run_git_in_hook_repository(["rev-parse", "--path-format=absolute", "--git-path", "MERGE_HEAD"], cwd=project_root)
    if result.return_code != 0:
        raise RuntimeError(f"git rev-parse --git-path MERGE_HEAD 실패: {result.stderr.strip()}")
    merge_head = Path(result.stdout.strip())
    return merge_head.read_text(encoding="utf-8").split() if merge_head.is_file() else []


def read_parent_texts(project_root: Path, relative: str) -> list[str | None]:
    """HEAD 와 (병합 중이면) 들여오는 커밋마다 @p relative 의 글 — 그 판에 없으면 None. 표의 어느 줄이 바뀌었는지 볼 때 쓴다."""
    list_revision = ["HEAD", *list_merge_parents(project_root)]
    request = "".join(f"{revision}:{relative}\n" for revision in list_revision).encode("utf-8")
    return_code, output, error_text = run_git_bytes(["cat-file", "--batch"], cwd=project_root, input_bytes=request, hook_repository=True)
    if return_code != 0:
        raise RuntimeError(f"git cat-file 실패: {error_text.strip()}")
    list_text: list[str | None] = []
    cursor = 0
    for _ in list_revision:
        header_end = output.index(b"\n", cursor)
        header = output[cursor:header_end].split()
        cursor = header_end + 1
        if len(header) == 3 and header[1] == b"blob":
            size = int(header[2])
            list_text.append(output[cursor:cursor + size].decode("utf-8"))
            cursor += size + 1
        else:
            list_text.append(None)
    return list_text


def list_files_with_text(project_root: Path, set_text: set[str]) -> list[str]:
    """
    저장소 파일(`list_repo_files`) 가운데 경로나 글에 @p set_text 의 하나가 든 것. 인덱스와 같은 파일은 `git grep --cached` 한 번으로 블롭을 훑고
    (갓 만든 워크트리에서 파일마다 여는 값을 치르지 않는다), 작업 트리가 다른 파일 · 새 파일만 읽는다.
    """
    if not set_text:
        return []
    state = read_checkout_changes(project_root)
    set_dirty = state.set_changed | state.set_untracked
    set_found: set[str] = set()
    with tempfile.TemporaryDirectory() as folder:
        pattern_path = Path(folder) / "patterns.txt"
        pattern_path.write_text("".join(f"{text}\n" for text in sorted(set_text)), encoding="utf-8")
        result = run_git_in_hook_repository(["grep", "--cached", "-l", "-z", "-F", "-f", str(pattern_path)], cwd=project_root)
    if result.return_code not in (0, 1):   # 1 은 맞는 파일이 없다
        raise RuntimeError(f"git grep 실패: {result.stderr.strip()}")
    set_found.update(path for path in result.stdout.split("\0") if path and path not in set_dirty)
    for path in list_repo_files(project_root):
        if path in set_dirty:
            text = read_text(project_root / path, errors="replace")
            if text is not None and any(item in text for item in set_text):
                set_found.add(path)
        if any(item in path for item in set_text):
            set_found.add(path)
    set_repo = set(list_repo_files(project_root))
    return sorted(path for path in set_found if path in set_repo)


def make_staged_scope(project_root: Path) -> LintScope:
    """
    스테이지된 변경. 옮기기는 지우기 + 더하기로 본다(`--no-renames`) — 옮기며 고친 파일도 검사에서 빠지지 않는다.

    병합 중이면 스테이지 내용이 모든 부모와 다른 파일(손으로 푼 충돌 · 병합하며 고친 파일)만 본다 — 한쪽 부모와 같은 파일은 그 브랜치의 커밋에서
    이미 린트를 지났다. 두 브랜치가 따로는 맞고 합치면 어긋나는 의미 충돌(한쪽이 지운 이름을 다른 쪽이 새로 쓴다)은 묶음 검증 첫 단계 `lint --all` 이 본다.
    """
    list_changed = run_git_lines(project_root, ["diff", "--cached", "--name-only", "--no-renames", "--diff-filter=ACM"])
    list_removed = run_git_lines(project_root, ["diff", "--cached", "--name-only", "--no-renames", "--diff-filter=D"])
    for parent in list_merge_parents(project_root):
        set_differ = set(run_git_lines(project_root, ["diff", "--cached", "--name-only", "--no-renames", parent]))
        list_changed = [path for path in list_changed if path in set_differ]
        list_removed = [path for path in list_removed if path in set_differ]
    return LintScope(tuple(sorted(path for path in list_changed if (project_root / path).is_file())), tuple(sorted(list_removed)), False)


def read_staged_renames(project_root: Path, scope: LintScope) -> dict[str, str]:
    """
    staged 이름 바꾸기의 새 경로 → 옛 경로입니다(옮긴 파일은 옛 경로의 기준선을 이어받는다). 저장소 전체 범위는 빈 표다(옛 경로의 기준선은 `list_missing` 이 낸다).
    범위는 옮기기를 지우기 + 더하기로 담으므로(`make_staged_scope` 의 `--no-renames`) 지운 파일이 없으면 git 을 부르지 않는다. 기준선 규칙 셋이 커밋마다
    이름 바꾸기 찾기(`-M`)를 따로 띄워 규칙마다 0.3~0.5 초를 썼다.
    """
    return _read_staged_renames(project_root) if scope.list_removed and not scope.whole_repo else {}


@functools.cache
def _read_staged_renames(project_root: Path) -> dict[str, str]:
    result = run_git_in_hook_repository(["diff", "--cached", "--name-status", "-M"], cwd=project_root)
    if result.return_code != 0:
        raise RuntimeError(f"git diff --cached --name-status 실패: {result.stderr.strip()}")
    map_old: dict[str, str] = {}
    for line in result.stdout.splitlines():
        list_part = line.split("\t")
        if len(list_part) == 3 and list_part[0].startswith("R"):
            map_old[list_part[2]] = list_part[1]
    return map_old


def list_staged_with_unstaged_changes(project_root: Path, scope: LintScope) -> list[str]:
    """
    스테이지 파일 가운데 작업 폴더에 스테이지 안 된 변경이 더 있는 것. 규칙은 작업 폴더 글을 읽으므로(`read_bytes`) 이런 파일은 커밋할 내용이 아닌 글로
    판정된다 — 일부만 스테이지한 작업자의 커밋을 린트가 다른 상태로 본다. 인덱스 블롭을 읽게 바꾸는 대신 멈춘다(커밋 훅의 읽기 경로를 둘로 두지 않는다).
    `git commit -a` 의 임시 인덱스(`GIT_INDEX_FILE`)는 작업 폴더와 같아 빈 목록이다.
    """
    read_checkout_changes.cache_clear()   # 커밋 훅의 첫 물음이라 지금 작업 트리를 읽고, 뒤의 규칙들은 이 읽기를 함께 쓴다
    set_unstaged = read_checkout_changes(project_root).set_changed
    return [path for path in scope.list_file if path in set_unstaged]


def make_file_scope(project_root: Path, list_file_argument: Iterable[str]) -> LintScope:
    """규칙 모듈의 `--files` · `--accept` — 절대 · 상대 경로를 저장소 기준으로 푼다(폴더는 그 아래 파일, 저장소 밖 · 없는 파일은 뺀다)."""
    resolved_root = project_root.resolve()
    list_file: set[str] = set()
    for item in list_file_argument:
        path = Path(item)
        path = (project_root / path if not path.is_absolute() and (project_root / path).exists() else path).resolve()
        try:
            relative = path.relative_to(resolved_root).as_posix()
        except ValueError:
            continue
        if path.is_file():
            list_file.add(relative)
        elif path.is_dir():   # 기준선 `--accept <폴더>` — 그 아래 git 이 아는 파일
            prefix = "" if relative == "." else relative + "/"
            list_file.update(file for file in list_repo_files(project_root) if file.startswith(prefix))
    return LintScope(tuple(sorted(list_file)), (), False)


@functools.lru_cache(maxsize=4096)
def _read_bytes(key: str) -> bytes | None:
    try:
        return Path(key).read_bytes()
    except FileNotFoundError:
        return None


def read_bytes(path: Path | str) -> bytes | None:
    """
    파일 바이트(없으면 None, 그 밖의 OSError 는 올린다). 규칙은 파일 내용을 이것(`SourceFile` · `read_text` · `read_texts`)이나 `index_cache` 로만 얻는다 — 커밋 훅은
    규칙 스물 몇 개가 같은 스테이지 파일을 보므로 한 번 읽어 함께 쓴다. `lint.find_read_bound_problems` 가 스테이지 파일 하나에 모든 규칙이 연 파일이 그 파일
    한 번뿐인지 본다(직접 `read_text` 하면 두 번째 열기로 걸린다). 크기 한도는 `--all` 이 저장소 전체를 붙잡지 않게 둔다(커밋 훅의 스테이지는 다 담는다).
    """
    return _read_bytes(os.path.normcase(os.path.abspath(path)))


def read_text(path: Path | str, errors: str = "strict", encoding: str = "utf-8") -> str | None:
    """`Path.read_text` 와 같은 글(줄 끝은 LF 로). 못 읽거나(지웠거나 OSError) `errors="strict"` 에서 UTF-8 이 아니면 None."""
    try:
        data = read_bytes(path)
        return None if data is None else data.decode(encoding, errors).replace("\r\n", "\n").replace("\r", "\n")
    except (OSError, UnicodeDecodeError):
        return None


def clear_read_cache() -> None:
    """읽은 바이트를 잊는다 — `lint.find_read_bound_problems` 가 파일을 실제로 여는지 세기 전에 부른다."""
    _read_bytes.cache_clear()


def read_texts(project_root: Path, list_relative: Iterable[str], errors: str = "strict") -> list[tuple[str, str]]:
    """(경로, 글) 목록. 못 읽는 파일(지웠거나 UTF-8 이 아니면 — `errors="strict"` 일 때)은 건너뛴다(규칙들이 저장소를 걸을 때와 같다)."""
    list_source: list[tuple[str, str]] = []
    for relative in list_relative:
        text = read_text(project_root / relative, errors)
        if text is not None:
            list_source.append((relative, text))
    return list_source
