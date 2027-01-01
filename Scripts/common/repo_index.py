"""
Scripts/common/repo_index.py

저장소 파일을 훑는 자리 — 볼 파일의 범위(스테이지 · 저장소 전체), Scripts 모듈의 import 닫힘, 파일마다 뽑은 사실의 캐시.
"""

from __future__ import annotations

import ast
import bisect
import collections
import concurrent.futures
import contextlib
import functools
import hashlib
import itertools
import json
import marshal
import operator
import os
import pickle
import re
import shutil
import sqlite3
import sys
import tempfile
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Callable, Iterable, Iterator, Mapping, Sequence

from common.command_output import Problem, Severity, output
from common.config_file import read_json
from common.git import get_main_working_tree, list_hook_repository_paths, read_blobs, run_git_bytes, run_git_in_hook_repository
from common.run_process import flat_map_in_interpreters
from common.project_constants import DIR_CACHE
from common.project_paths import collect_folders


# ------------------------------------------------------------------------------
# 규칙이 볼 파일 — 린트 규칙은 이 목록의 파일만 본다(`lint_rule.py`). 규칙은 저장소를 스스로 걷지 않고 이 목록에서 고른다.
#
# - 커밋 훅(`py -3 -m Scripts lint`): 스테이지된 파일(더하기 · 고치기)과 지운 파일(옮기기의 옛 자리 포함). 커밋 비용이 저장소 크기가 아니라
#   바뀐 양에 비례한다 — clang-tidy 를 바뀐 파일에만 돌리는 것, 언리얼 UBT 가 바뀐 모듈만 다시 짓는 것과 같다.
# - `--all`(묶음 검증): git 이 아는 저장소 전체(추적 + 무시되지 않은 새 파일). `whole_repo` 가 참이다.
#
# 저장소 전체를 봐야만 내릴 수 있는 판정(낡은 예외 · 기준선 줄)은 `whole_repo` 일 때만 낸다 — 바뀐 파일만 보고 "더는 안 쓰인다" 고 말할 수 없다.
# 여러 파일의 관계를 보는 규칙은 `repo_index` 로 저장소 전체 색인을 바뀐 파일만 다시 계산해 쓴다.
# ------------------------------------------------------------------------------
@functools.cache
def read_index_keys(project_root: Path) -> dict[str, str]:
    """인덱스(스테이지)의 경로 → 블롭 id(`ls-files -s`, 작업 트리를 걷지 않는다)."""
    map_key: dict[str, str] = {}
    for entry in list_hook_repository_paths(["ls-files", "-s"], cwd=project_root):
        head, _, path = entry.partition("\t")
        map_key[path] = head.split()[1]
    return map_key


@dataclass(frozen=True)
class CheckoutChanges:
    """작업 트리가 인덱스와 어떻게 다른가 — 저장소 목록 · 색인 키(`repo_index`) · 부분 스테이지 검사가 함께 쓴다."""
    set_changed: frozenset[str]     # 작업 트리가 인덱스와 다른 파일(지운 것 포함)
    set_deleted: frozenset[str]     # 인덱스에 있고 작업 트리에서 지운 파일
    set_untracked: frozenset[str]   # 무시되지 않은 새 파일
    map_staged: Mapping[str, str]   # 인덱스가 HEAD 와 다른 파일 → 변경 종류(`A` · `M` · `D` …). 옮기기는 지우기 + 더하기다


@functools.cache
def read_checkout_changes(project_root: Path) -> CheckoutChanges:
    """
    작업 트리를 `status` 한 번으로 걷는다. 따로 묻던 넷(ls-files --deleted · --others 두 번 · diff)은 작업 트리를 여러 번 걸어 커밋 훅 하나에 약 0.6 초였다.
    `--no-optional-locks` 는 status 가 인덱스를 고쳐 쓰지 않게 한다(커밋 중인 인덱스).
    """
    set_changed: set[str] = set()
    set_deleted: set[str] = set()
    set_untracked: set[str] = set()
    map_staged: dict[str, str] = {}
    for entry in list_hook_repository_paths(["--no-optional-locks", "status", "--porcelain=v1", "--untracked-files=all", "--no-renames"], cwd=project_root):
        code, path = entry[:2], entry[3:]   # `XY 경로` — X 는 인덱스 쪽, Y 는 작업 트리 쪽
        if code == "??":
            set_untracked.add(path)
            continue
        if code[0] != " ":
            map_staged[path] = code[0]
        if code[1] != " ":
            set_changed.add(path)
            if code[1] == "D":
                set_deleted.add(path)
    return CheckoutChanges(frozenset(set_changed), frozenset(set_deleted), frozenset(set_untracked), map_staged)


@functools.cache
def list_repo_files(project_root: Path) -> tuple[str, ...]:
    """git 이 아는 저장소 파일(추적 + 무시되지 않은 새 파일, 작업 트리에서 지운 것은 뺀다) — 저장소 기준 posix 경로, 정렬."""
    state = read_checkout_changes(project_root)
    # 인덱스는 이미 정렬돼 있다 — 집합으로 섞지 않고 순서대로 거르면 정렬이 거의 공짜다(경로 4 만 개)
    return tuple(sorted([*(path for path in read_index_keys(project_root) if path not in state.set_deleted), *state.set_untracked]))


def list_folder_files(project_root: Path, folder: str) -> tuple[str, ...]:
    """@p folder(`Source/` 처럼 `/` 로 끝난다) 아래의 저장소 파일, 정렬. 정렬된 목록에서 그 구간만 잘라 규칙마다 저장소 경로 4 만 개를 다시 거르지 않는다."""
    list_file = list_repo_files(project_root)
    start = bisect.bisect_left(list_file, folder)
    return list_file[start:bisect.bisect_left(list_file, folder[:-1] + chr(ord("/") + 1), start)]


@functools.cache
def get_repo_file_set(project_root: Path) -> frozenset[str]:
    """저장소 파일(`list_repo_files`)의 집합 — 경로 몇 개가 있는지 묻는 판정이 저마다 짓지 않게 한 번만 낸다."""
    return frozenset(list_repo_files(project_root))


@functools.cache
def list_repo_folders(project_root: Path) -> frozenset[str]:
    """저장소 파일(`list_repo_files`)이 든 폴더 모두(저장소 기준 posix 경로, 뿌리는 뺀다). 경로가 있는지 묻는 규칙이 파일마다 앞머리를 모두 잘라 붙이지 않게 한 번만 낸다."""
    return collect_folders(list_repo_files(project_root))


@functools.cache
def get_repo_digest(project_root: Path) -> str:
    """저장소 파일 목록(`list_repo_files`)의 지문 — 파일이 있는지에 달린 판정을 기억하는 열쇠(`repo_index.remember_result`)에 넣는다."""
    return hashlib.sha1("\n".join(list_repo_files(project_root)).encode("utf-8")).hexdigest()


@functools.cache
def get_index_digest(project_root: Path) -> str:
    """인덱스의 경로 목록 지문 — 어느 파일이 커밋돼 있는지에 달린 판정을 기억하는 열쇠다(내용만 고친 커밋은 그대로다)."""
    return hashlib.sha1("\n".join(read_index_keys(project_root)).encode("utf-8")).hexdigest()


def is_under(relative: str, roots: Sequence[str]) -> bool:
    return any(root == "" or relative == root or relative.startswith(root.rstrip("/") + "/") for root in roots)


@dataclass(frozen=True)
class LintScope:
    list_file: tuple[str, ...]      # 볼 파일(있는 것), 저장소 기준 posix 경로
    list_removed: tuple[str, ...]   # 이 커밋이 지우는 파일 — 역참조 규칙이 본다
    whole_repo: bool
    remembers: bool = True          # 거짓이면 판정 기억(`LintRule.remember`)을 쓰지 않는다 — 판정이 실제로 읽는 파일을 세는 `lint-shape`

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
    set_changed = {*list_hook_repository_paths(["diff", "--name-only", "HEAD"], cwd=project_root), *list_hook_repository_paths(["ls-files", "--others", "--exclude-standard"], cwd=project_root)}
    return LintScope(tuple(sorted(path for path in set_changed if (project_root / path).is_file())), (), False)


def _list_merge_parents(project_root: Path) -> list[str]:
    """병합 중이면 들여오는 커밋들(`MERGE_HEAD` 의 줄 — 문어발 병합은 여럿), 아니면 빈 목록."""
    result = run_git_in_hook_repository(["rev-parse", "--path-format=absolute", "--git-path", "MERGE_HEAD"], cwd=project_root)
    if result.return_code != 0:
        raise RuntimeError(f"git rev-parse --git-path MERGE_HEAD 실패: {result.stderr.strip()}")
    merge_head = Path(result.stdout.strip())
    return merge_head.read_text(encoding="utf-8").split() if merge_head.is_file() else []


def read_parent_texts(project_root: Path, relative: str) -> list[str | None]:
    """HEAD 와 (병합 중이면) 들여오는 커밋마다 @p relative 의 글 — 그 판에 없으면 None. 표의 어느 줄이 바뀌었는지 볼 때 쓴다."""
    list_spec = [f"{revision}:{relative}" for revision in ["HEAD", *_list_merge_parents(project_root)]]
    map_blob = read_blobs(project_root, list_spec)
    return [None if map_blob[spec] is None else map_blob[spec].decode("utf-8") for spec in list_spec]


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
    set_repo = get_repo_file_set(project_root)
    return sorted(path for path in set_found if path in set_repo)


def make_staged_scope(project_root: Path) -> LintScope:
    """
    스테이지된 변경. 옮기기는 지우기 + 더하기로 본다(`--no-renames`) — 옮기며 고친 파일도 검사에서 빠지지 않는다.

    병합 중이면 스테이지 내용이 모든 부모와 다른 파일(손으로 푼 충돌 · 병합하며 고친 파일)만 본다 — 한쪽 부모와 같은 파일은 그 브랜치의 커밋에서
    이미 린트를 지났다. 두 브랜치가 따로는 맞고 합치면 어긋나는 의미 충돌(한쪽이 지운 이름을 다른 쪽이 새로 쓴다)은 묶음 검증 첫 단계 `lint --all` 이 본다.

    커밋 훅의 첫 물음이라 뒤의 규칙들이 함께 쓸 작업 트리 상태(`read_checkout_changes`)와 인덱스 키(`read_index_keys`)도 지금 것으로 같이 읽는다.
    git 다섯 번이 서로 기다리지 않아 동시에 띄운다(차례로 띄우면 약 0.34 초였다).
    """
    for cached in (read_checkout_changes, read_index_keys, list_repo_files, get_repo_file_set, list_repo_folders, get_repo_digest, get_index_digest):
        cached.cache_clear()
    with concurrent.futures.ThreadPoolExecutor() as pool:
        list_state = [pool.submit(read_checkout_changes, project_root), pool.submit(read_index_keys, project_root)]
        future_changed = pool.submit(list_hook_repository_paths, ["diff", "--cached", "--name-only", "--no-renames", "--diff-filter=ACM"], cwd=project_root)
        future_removed = pool.submit(list_hook_repository_paths, ["diff", "--cached", "--name-only", "--no-renames", "--diff-filter=D"], cwd=project_root)
        list_parent = _list_merge_parents(project_root)
        list_changed, list_removed = future_changed.result(), future_removed.result()
        for future in list_state:
            future.result()   # 실패는 여기서 올린다
    for parent in list_parent:
        set_differ = set(list_hook_repository_paths(["diff", "--cached", "--name-only", "--no-renames", parent], cwd=project_root))
        list_changed = [path for path in list_changed if path in set_differ]
        list_removed = [path for path in list_removed if path in set_differ]
    scope = LintScope(tuple(sorted(path for path in list_changed if (project_root / path).is_file())), tuple(sorted(list_removed)), False)
    _MAP_STAGED_FILES[project_root] = frozenset(scope.list_file)
    return scope


#: 뿌리 → 이번 커밋 훅이 보는 파일(`make_staged_scope`, `read_index_blobs` 가 파일에서 읽는다). 병합 커밋은 손으로 푼 파일만 든다 — 병합이 방금 쓴 나머지 파일은
#: 처음 여는 값이 커서 블롭으로 읽는다.
_MAP_STAGED_FILES: dict[Path, frozenset[str]] = {}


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
    `git commit -a` 의 임시 인덱스(`GIT_INDEX_FILE`)는 작업 폴더와 같아 빈 목록이다. 작업 트리 상태는 @p scope 를 만들 때(`make_staged_scope`) 읽은 것이다.
    """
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
def _read_cached_bytes(key: str) -> bytes | None:
    try:
        return Path(key).read_bytes()
    except FileNotFoundError:
        return None


def read_bytes(path: Path | str) -> bytes | None:
    """
    파일 바이트(없으면 None, 그 밖의 OSError 는 올린다). 규칙은 파일 내용을 이것(`SourceFile` · `read_text` · `read_texts`)이나 `repo_index` 로만 얻는다 — 커밋 훅은
    규칙 스물 몇 개가 같은 스테이지 파일을 보므로 한 번 읽어 함께 쓴다. `lint.find_read_bound_problems` 가 스테이지 파일 하나에 모든 규칙이 연 파일이 그 파일
    한 번뿐인지 본다(직접 `read_text` 하면 두 번째 열기로 걸린다). 크기 한도는 `--all` 이 저장소 전체를 붙잡지 않게 둔다(커밋 훅의 스테이지는 다 담는다).
    """
    # 규칙마다 부르는 자리라 abspath 로 둔다(pathlib 은 4 배: 1.6 만 경로 23 → 93 ms).
    return _read_cached_bytes(os.path.normcase(os.path.abspath(path)))


def read_text(path: Path | str, errors: str = "strict", encoding: str = "utf-8") -> str | None:
    """`Path.read_text` 와 같은 글(줄 끝은 LF 로). 못 읽거나(지웠거나 OSError) `errors="strict"` 에서 UTF-8 이 아니면 None."""
    try:
        data = read_bytes(path)
        return None if data is None else data.decode(encoding, errors).replace("\r\n", "\n").replace("\r", "\n")
    except (OSError, UnicodeDecodeError):
        return None


def clear_read_cache() -> None:
    """읽은 바이트를 잊는다 — `lint.find_read_bound_problems` 가 파일을 실제로 여는지 세기 전에 부른다."""
    _read_cached_bytes.cache_clear()


def read_texts(project_root: Path, list_relative: Iterable[str], errors: str = "strict") -> list[tuple[str, str]]:
    """(경로, 글) 목록. 못 읽는 파일(지웠거나 UTF-8 이 아니면 — `errors="strict"` 일 때)은 건너뛴다(규칙들이 저장소를 걸을 때와 같다)."""
    list_source: list[tuple[str, str]] = []
    for relative in list_relative:
        text = read_text(project_root / relative, errors)
        if text is not None:
            list_source.append((relative, text))
    return list_source


# ------------------------------------------------------------------------------
# Scripts 안 모듈이 거쳐서라도 import 하는 모듈의 파일 — 규칙의 기반(`lint_rule.py`)은 규칙의 입력을, 사실 캐시(`repo_index.py`)는 뽑는 법의 판을 이것으로 정한다.
# `lint_rule.py` 에 두면 사실 캐시가 규칙의 기반을 import 해, 기반을 고쳐도 모든 규칙의 캐시가 버려져 저장소 전체를 다시 읽었다.
# ------------------------------------------------------------------------------
SCRIPTS_DIR = Path(__file__).resolve().parents[1]


# 절대 import 줄(들여 쓴 함수 안 import 포함). AST 로 컴파일하면 커밋 훅마다 모듈 200 개에 약 130 ms 가 들어 줄 글로 읽는다. `extract_imports_ast` 의 답을
# 모두 담는지는 테스트가 본다. 글 안의 import 글을 더 잡는 것은 Scripts 모듈이 아니면 버려지고, 맞아도 색인을 한 번 더 만들 뿐이다.
IMPORT_LINE = re.compile(r"^[ \t]*(?:from[ \t]+(\w[\w.]*)[ \t]+import[ \t]+(\([^)]*\)|[^\n#]*)|import[ \t]+([^\n#]*))", re.MULTILINE)


def extract_imports(text: str) -> list[str]:
    """글 하나가 바로 import 하는 이름들 — `from a import b` 는 `a` 와 `a.b`(하위 모듈일 수 있다), `import a as x` 는 `a`."""
    list_name: list[str] = []
    for match in IMPORT_LINE.finditer(text):
        module, names, plain = match.groups()
        # 괄호 안 줄 주석을 지우고 쉼표로 나눈 뒤 `a as x` 의 앞 낱말만 쓴다.
        body = " ".join(line.split("#")[0] for line in (names or plain).strip("()").replace("\\", " ").splitlines())
        list_alias = [part.split()[0] for part in body.split(",") if part.split()]
        list_name.extend([module, *(f"{module}.{alias}" for alias in list_alias)] if module else list_alias)
    return list_name


def extract_imports_ast(text: str) -> list[str]:
    """`extract_imports` 의 기준 답 — 테스트만 쓴다."""
    list_name: list[str] = []
    for node in ast.walk(ast.parse(text)):
        if isinstance(node, ast.ImportFrom) and node.module and node.level == 0:
            list_name.append(node.module)
            list_name.extend(f"{node.module}.{alias.name}" for alias in node.names)
        elif isinstance(node, ast.Import):
            list_name.extend(alias.name for alias in node.names)
    return list_name


@functools.cache
def read_modules() -> dict[str, tuple[bytes, tuple[str, ...]]]:
    """
    Scripts 의 모듈 파일(저장소 기준) → (내용 sha1, 바로 import 하는 이름들). (mtime, 크기)가 지난번과 같은 파일은 열지 않는다(`file_store.FileDigestCache` 와 같은 판정) —
    규칙의 판을 내려고 커밋 훅마다 모듈 수십 개를 열고 있는지 수백 번 묻는 데 40 ms 를 넘게 썼다. mtime 은 체크아웃마다 달라 저장은 이 체크아웃의 `build/Cache/Lint` 다.
    """
    store = ResultStore(SCRIPTS_DIR.parent / CACHE_FOLDER / "modules", hashlib.sha1(Path(__file__).read_bytes()).hexdigest())
    map_module: dict[str, tuple[bytes, tuple[str, ...]]] = {}
    list_pending = [str(SCRIPTS_DIR)]
    while list_pending:
        for entry in os.scandir(list_pending.pop()):
            if entry.is_dir():
                if entry.name != "__pycache__":
                    list_pending.append(entry.path)
            elif entry.name.endswith(".py"):
                relative = SCRIPTS_DIR.name + entry.path[len(str(SCRIPTS_DIR)):].replace(os.sep, "/")
                status = entry.stat()
                key = f"{status.st_mtime_ns}:{status.st_size}"
                if (found := store.find(relative, key)) is None:
                    data = Path(entry.path).read_bytes()
                    found = ((hashlib.sha1(data).digest(), tuple(extract_imports(data.decode("utf-8").replace("\r\n", "\n")))),)
                    store.record(relative, key, found[0])
                map_module[relative] = found[0]
    store.save()
    return map_module


@functools.cache
def list_module_files(module_name: str) -> tuple[str, ...]:
    """Scripts 안 모듈 이름의 파일(`x.py` · `x/__init__.py`, 저장소 기준), 밖이면 비었다."""
    base = f"{SCRIPTS_DIR.name}/{module_name.replace('.', '/')}"
    return tuple(path for path in (f"{base}.py", f"{base}/__init__.py") if path in read_modules())


@functools.cache
def list_imported_module_files(module_name: str, set_leaf: frozenset[str] = frozenset()) -> tuple[str, ...]:
    """
    `moduleName`(`lint.rules.cpp_statements`)과 그것이 거쳐서라도 import 하는 Scripts 안 모듈의 파일(저장소 기준) — 손으로 적은 의존 목록은 낡는다.
    @p set_leaf 의 모듈은 파일만 넣고 그 import 는 따라가지 않는다.
    """
    set_seen: set[str] = set()
    list_pending = [module_name]
    while list_pending:
        name = list_pending.pop()
        if name in set_seen:
            continue
        list_file = list_module_files(name)
        if not list_file:
            continue   # 표준 · 외부 모듈
        set_seen.add(name)
        if name not in set_leaf:
            list_pending.extend(read_modules()[list_file[0]][1])
    return tuple(sorted(path for name in set_seen for path in list_module_files(name)))


def get_module_file(module_name: str) -> str:
    """`lint.rules.cpp_statements` → `Scripts/lint/rules/cpp_statements.py`(저장소 기준)."""
    return (SCRIPTS_DIR / (module_name.replace(".", "/") + ".py")).relative_to(SCRIPTS_DIR.parent).as_posix()


# ------------------------------------------------------------------------------
# 여러 파일의 관계를 보는 규칙(층 순환 · 참조 0 · 호출 그래프 · 생성 표 · 에셋 역참조)의 저장소 전체 색인 — 파일마다 뽑은 사실을 내용 해시를 키로
# 두고, 해시가 바뀐 파일만 다시 뽑는다. 판정은 늘 저장소 전체 사실로 내리므로 커밋 훅과 `--all` 의 결과가 같다. 언리얼 UBT 의 makefile 캐시(바뀐
# 것만 다시 훑는다)와 같은 방식이다.
#
# 저장은 메인 작업 폴더의 `build/Cache/Lint/<이름>/<판>/facts.sqlite` 하나이고 워크트리들이 함께 쓴다(`get_cache_root`, `FactsStore`). 워크트리마다 따로 두면 새 워크트리의
# 첫 커밋이 저장소 전체를 다시 뽑아 층 규칙 하나가 수백 초를 썼다. 커밋 훅이 바뀐 파일 수에 비례해 읽고 쓰게 표 셋으로 나눈다:
# - `fact`: (경로, 내용 키) → 사실. 바뀐 파일 · 지운 파일 · 물은 파일(`want`)의 줄만 읽고, 줄은 쓴 뒤 바뀌지 않는다. 다른 워크트리가 이미 뽑은 내용은 뽑지 않고 읽는다.
# - `tree` · `paths`: 작업 폴더마다 한 줄씩 — 그 트리의 내용 키와 요약의 지문(`tree`), 경로 목록(`paths`). 늘 읽는다. 경로와 키를 같은 차례의 글 둘로 두어, 지난 린트 뒤
#   바뀐 것은 글 둘의 비교로 걸러지고(그대로면 풀지 않는다) 내용만 고친 커밋은 키 글만 다시 쓴다(경로 → 키 사전 한 덩어리를 색인마다 풀고 다시 짓던 때는 파일 1 만 1 천
#   개에 색인 하나 13 ms 였다). 작업 폴더마다 따로라 다른 워크트리의 커밋 훅이 내 트리를 제 것으로
#   덮지 않는다. 제 줄이 없는 새 워크트리는 가장 최근에 쓴 다른 줄에서 시작한다. 하루 동안 쓰지 않은 남의 줄은 쓸 때 지우고, 폴더가 없어진 줄(지운 워크트리의 것)은
#   새 워크트리가 제 줄을 만들 때 지운다.
# - `summary`: (트리, 토큰) → 수. 판정에 저장소 전체 합이 필요한 규칙은 사실 대신 파일마다의 토큰(`contribute`)을 접은 수를 읽는다. 사실이 바뀐 파일의 옛 토큰과
#   새 토큰에서 수가 달라진 토큰의 줄만 읽고 쓴다. 요약 전체는 규칙이 처음 물을 때만 읽는다(`Facts.summary`) — 지문이 그대로라 판정을 기억에서 꺼내는 커밋은 읽지 않는다.
# - `snapshot`: 트리마다 요약 전체를 한 덩어리로 둔 것. 요약 전체는 이 덩어리에 그 뒤 바뀐 줄(`dirty`)만 얹어 읽는다 — 줄을 모두 읽으면 줄마다 약 3 µs 라
#   토큰 7 만 개가 200 ms 다. 바뀐 줄이 있을 때 읽은 쪽이 덩어리를 다시 쓴다(`FactsStore.compact`). 덩어리가 상했으면 줄에서 읽는다(줄이 정본이다).
#   요약을 트리와 한 파일(manifest)에 통째로 두던 때는 파일 하나를 고친 커밋이 색인마다 그 파일을 다 읽고 다시 썼다(comment-refs 는 토큰 30 만 개 · 11 MB 로 약 200 ms).
#   호출 그래프처럼 접기 어려운 판정도 요약 + 증분 판정으로 한다(shaders 의 killOrder).
# - `build/Cache/Lint/remembered/<규칙>-<작업 폴더 해시>.json`: 판정 기억(`remember_result`)의 열쇠와 결과. 하루 동안 다시 쓰지 않은 것은 다른 기억을 쓸 때 지운다.
#
# - 키는 git 블롭 id 다: 작업 트리가 인덱스와 같은 파일은 인덱스 블롭 id(`git ls-files -s`), 다른 파일 · 새 파일만 읽어 같은 식(`blob <크기>\0` + 내용의 sha1)으로 낸다.
#   같은 내용이면 스테이지했든 안 했든 키가 같아, 커밋 훅(스테이지됨)과 손 린트(스테이지 전)가 번갈아 돌아도 서로의 사실을 낡았다고 보지 않는다.
#   다시 뽑을 글도 인덱스와 같은 파일은 블롭으로 읽는다(`_read_working_tree`).
# - 판은 기반 모듈(`FRAMEWORK_MODULES`)의 import 를 따라가지 않는다.
# - 규칙 모듈과 그것이 import 하는 모듈 · 뽑기가 읽는 표 · 이 파일 · 파이썬 판의 해시가 판이다(뽑는 법이 바뀌면 새 판 폴더) — 판 번호를 손으로 올리지 않는다.
#   워크트리마다 Scripts 가 달라도 판 폴더가 나뉘어 섞이지 않는다. 하루 동안 쓰지 않은 판 폴더는 새 판을 지을 때 지운다.
# - 캐시는 파생물이다. 트리 줄이 가리키는 옛 사실이 없으면 요약을 처음부터 다시 접고, 저장에 없는 사실은 소스에서 다시 뽑는다(정답은 늘 소스다).
# ------------------------------------------------------------------------------
CACHE_FOLDER = f"{DIR_CACHE}/Lint"   # 메인 작업 폴더 기준
# 판에 파일만 넣고 import 는 따라가지 않는 기반 모듈 — 범위 · 캐시 · git 을 다루고 뽑기(글 → 사실)는 부르지 않는다. 따라가면 기반이 쓰는 표 형식
# (`lint_rule.py`) · 프로세스 풀(`run_process.py`) 한 줄에도 색인 규칙의 판이 모두 바뀌어 그 커밋이 저장소 전체를 다시 뽑는다.
FRAMEWORK_MODULES = frozenset({"common.repo_index", "lint.lint_rule", "common.git"})
STALE_VERSION_SECONDS = 24 * 3600  # 쓰지 않은 판 폴더 · 남의 트리 줄을 지우기까지
FACTS_FILE = "facts.sqlite"
TREE_ERRORS = (ValueError, EOFError, TypeError, KeyError)   # 상한 트리 줄 · 요약 줄. 요약 덩어리의 marshal 형식은 파이썬 판마다 다를 수 있어 읽지 못하면 없는 줄로 본다(캐시는 파생물)


@functools.cache
def get_cache_root(project_root: Path) -> Path:
    """사실 캐시 뿌리 — 메인 작업 폴더의 `build/Cache/Lint`. 워크트리들이 함께 쓴다(사실의 열쇠가 내용이라 겹쳐 써도 어긋나지 않는다)."""
    return get_main_working_tree(project_root) / CACHE_FOLDER


@functools.cache
def _get_tree_folder(project_root: Path) -> str:
    """이 작업 폴더의 경로 — 트리 줄의 이름이다. 워크트리마다 다르고, 이 폴더가 없어진 줄은 지운 워크트리가 남긴 것이다(`FactsStore._write_tree` 가 지운다)."""
    return os.path.normcase(str(project_root.resolve()))


@functools.cache
def _get_tree_name(project_root: Path) -> str:
    """이 작업 폴더의 짧은 이름(경로 해시) — 판정 기억의 파일 이름에 쓴다."""
    return hashlib.sha1(_get_tree_folder(project_root).encode("utf-8")).hexdigest()[:12]


def get_index_keys(project_root: Path) -> dict[str, str]:
    """인덱스(스테이지)의 경로 → 블롭 id."""
    return read_index_keys(project_root)


@functools.cache
def get_dirty_files(project_root: Path) -> frozenset[str]:
    """작업 트리가 인덱스와 다른 파일과 새 파일 — 이 파일만 내용을 읽어 키를 낸다."""
    state = read_checkout_changes(project_root)
    return state.set_changed | state.set_untracked


@functools.cache
def get_working_tree_key(project_root: Path, relative: str) -> str | None:
    """작업 트리 파일의 내용 키(없으면 None). 인덱스와 같은 파일은 블롭 id, 다르거나 git 이 모르는 파일은 읽어서 낸 블롭 id — 물은 파일만 읽는다(새 파일이 많아도 모두 읽지 않는다)."""
    if relative not in get_dirty_files(project_root) and (key := get_index_keys(project_root).get(relative)) is not None:
        return key
    try:
        data = read_bytes(project_root / relative)
    except OSError:
        return None
    return None if data is None else compute_blob_id(data)


def compute_blob_id(data: bytes) -> str:
    """`git hash-object` 와 같은 블롭 id. 저장소가 `eol=lf` 라 작업 트리 바이트가 블롭 내용이다(변환이 다른 파일은 그 파일만 다시 뽑는다)."""
    return hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest()


def decode_text(data: bytes, errors: str) -> str | None:
    """`repo_index.read_text` 와 같은 글(UTF-8, 줄 끝은 LF). `errors="strict"` 에서 UTF-8 이 아니면 None."""
    try:
        return data.decode("utf-8", errors).replace("\r\n", "\n").replace("\r", "\n")
    except UnicodeDecodeError:
        return None


def _list_converted_files(project_root: Path, list_relative: list[str]) -> set[str]:
    """체크아웃이 바이트를 바꾸는 파일(`filter` — Git LFS · `working-tree-encoding` · `eol=crlf`) — 블롭과 작업 트리 바이트가 다르다."""
    request = "".join(f"{path}\0" for path in list_relative).encode("utf-8")
    return_code, output, error_text = run_git_bytes(["check-attr", "--stdin", "-z", "filter", "working-tree-encoding", "eol"], cwd=project_root, input_bytes=request,
                                                    hook_repository=True)
    if return_code != 0:
        raise RuntimeError(f"git check-attr 실패: {error_text.strip()}")
    list_field = output.decode("utf-8").split("\0")
    return {list_field[index] for index in range(0, len(list_field) - 2, 3)
            if (list_field[index + 2] == "crlf" if list_field[index + 1] == "eol" else list_field[index + 2] not in ("unspecified", "unset"))}


def read_index_blobs(project_root: Path, list_relative: list[str]) -> dict[str, bytes]:
    """
    인덱스 블롭의 바이트 — 작업 트리가 인덱스와 같은 파일이면 작업 트리 바이트와 같다(저장소가 `eol=lf`).
    체크아웃이 바이트를 바꾸는 파일(`_list_converted_files`)과 읽지 못한 경로는 빠진다. `git cat-file --batch` 한 프로세스가 팩에서 읽는다 — 갓 만든 워크트리는
    파일마다 처음 여는 데 약 24 ms(Windows 실시간 검사)가 들어 7,500 파일을 여는 데만 180 초였다.

    커밋 훅이 보는 파일(`make_staged_scope`)은 방금 손댔고 규칙이 어차피 여는 것이라 파일에서 읽는다 — 블롭 id 가 인덱스와 같은 바이트만 받는다. 남은 것이 없으면
    git 을 띄우지 않는다. 두 번(check-attr · cat-file) 띄우는 값이 색인마다 약 70 ms 라 C++ 커밋의 층 규칙이 그것만으로 280 ms 였다(2027-01-01).
    """
    map_data: dict[str, bytes] = {}
    for path in _MAP_STAGED_FILES.get(project_root, frozenset()).intersection(list_relative):
        data = read_bytes(project_root / path)
        if data is not None and compute_blob_id(data) == get_index_keys(project_root).get(path):
            map_data[path] = data
    list_blob = [path for path in list_relative if path not in map_data]
    if not list_blob:
        return map_data
    set_converted = _list_converted_files(project_root, list_blob)
    map_blob = read_blobs(project_root, [f":{path}" for path in list_blob if path not in set_converted])
    map_data.update((spec[1:], data) for spec, data in map_blob.items() if data is not None)
    return map_data


def _read_working_tree(project_root: Path, list_relative: list[str], errors: str) -> dict[str, str | None]:
    """작업 트리 글 — 인덱스와 같은 파일은 블롭(`read_index_blobs`)으로, 바뀐 · 새 파일만 연다. 못 읽는 파일은 None(규칙이 저장소를 걸을 때처럼 건너뛴다)."""
    set_dirty = get_dirty_files(project_root)
    map_data = read_index_blobs(project_root, [relative for relative in list_relative if relative not in set_dirty])
    return {relative: decode_text(map_data[relative], errors) if relative in map_data else read_text(project_root / relative, errors) for relative in list_relative}


@functools.cache
def digest_file(path: Path) -> bytes:
    """
    파일 바이트의 sha1. 판(`compute_version` · `LintRule.result_version`)은 규칙마다 따로 내는데 import 닫힘이 거의 겹쳐, 커밋 훅 하나가 같은 모듈 파일
    수십 개를 색인 수만큼 다시 읽고 해시했다(색인 하나에 약 80 ms). 한 번의 린트는 프로세스 하나라 파일마다 한 번이면 된다. Scripts 의 모듈은 열지 않고 `read_modules` 의 것을 준다.
    """
    text, scripts = str(path), str(SCRIPTS_DIR)
    if text.startswith(scripts + os.sep) and (module := read_modules().get(SCRIPTS_DIR.name + text[len(scripts):].replace(os.sep, "/"))) is not None:
        return module[0]
    return hashlib.sha1(path.read_bytes()).digest()


@functools.cache
def _resolve_path(file: str) -> Path:
    """색인 여럿이 같은 규칙 모듈 · 표를 판에 넣는다. `resolve` 는 파일을 열어(Windows) 부를 때마다 약 1 ms 다."""
    return Path(file).resolve()


def compute_version(list_version_file: Iterable[str]) -> str:
    """뽑는 법을 정하는 파일들의 해시 — Scripts 의 모듈은 그것이 import 하는 모듈까지 넣는다(도우미 모듈이 바뀌어도 다시 뽑는다)."""
    return _compute_version(tuple(str(file) for file in list_version_file))


@functools.cache
def _compute_version(list_version_file: tuple[str, ...]) -> str:
    set_path: set[Path] = {Path(__file__).resolve()}
    for file in list_version_file:
        path = _resolve_path(file)
        if path.suffix == ".py" and SCRIPTS_DIR in path.parents:
            module_name = path.relative_to(SCRIPTS_DIR).with_suffix("").as_posix().replace("/", ".")
            set_path.update(SCRIPTS_DIR.parent / relative for relative in list_imported_module_files(module_name, FRAMEWORK_MODULES))
        else:
            set_path.add(path)
    digest = hashlib.sha1(sys.version.encode("utf-8"))   # 구문 오류의 글 · marshal 꼴이 파이썬 판을 따른다
    for path in sorted(set_path):
        digest.update(digest_file(path))
    return digest.hexdigest()


class Facts:
    """`open_facts` 의 답."""

    def __init__(self, map_fact: dict[str, Any], digest: int, read_summary: Callable[[], collections.Counter[str]]) -> None:
        self.map_fact = map_fact   # 물은 경로(`want`)의 사실, `listRelative` 순
        # 요약에 있는 토큰의 지문(토큰 해시의 합) — 토큰이 생기거나 없어질 때만 바뀌고 수가 바뀌는 것은 담지 않는다. 토큰이 있는지만 보는 판정을 기억하는 열쇠다
        # (`remember_result`). 토큰의 수를 보는 판정의 열쇠로는 쓰지 못한다.
        self.digest = digest
        self._read_summary = read_summary

    @functools.cached_property
    def summary(self) -> collections.Counter[str]:
        """`contribute` 토큰의 수(0 은 없다). 처음 물을 때 저장에서 읽는다 — 지문만 보는 판정은 읽지 않는다."""
        return self._read_summary()


class CacheBrokenError(Exception):
    """저장의 요약을 이번 차이에 쓸 수 없다(뺄 옛 사실이 없다 · 수가 음수가 된다 · 그 사이 다른 프로세스가 트리 줄을 고쳤다) — 요약을 처음부터 다시 접는다."""


def _make_checked_bytes(data: bytes) -> bytes:
    """내용의 sha1 을 앞에 붙인다. marshal · pickle 은 체크섬이 없어 상한 글도 풀리고, 틀린 답이 되거나 읽은 뒤의 해석에서 예외가 난다."""
    return hashlib.sha1(data).digest() + data


def _read_checked_bytes(stored: bytes) -> bytes:
    """`_make_checked_bytes` 이 싼 내용. 상했으면 ValueError."""
    size = hashlib.sha1().digest_size
    if hashlib.sha1(stored[size:]).digest() != stored[:size]:
        raise ValueError("상한 캐시 내용")
    return stored[size:]


def _hash_token(token: str) -> int:
    """요약 토큰 하나의 64 비트 해시. 내장 `hash` 는 프로세스마다 다르다."""
    return int.from_bytes(hashlib.blake2b(token.encode("utf-8"), digest_size=8).digest(), "little")


def _hash_row(token: str) -> bytes:
    """요약 줄의 열쇠 — 토큰이 사실 하나를 통째로 담으면(`fold_facts`) 수 KB 라 토큰 대신 128 비트 해시로 찾는다."""
    return hashlib.blake2b(token.encode("utf-8"), digest_size=16).digest()


DIGEST_MASK = (1 << 64) - 1


def _digest_tokens(tokens: Iterable[str]) -> int:
    """있는 토큰들의 지문(`Facts.digest`)."""
    return sum(_hash_token(token) for token in tokens) & DIGEST_MASK


def _count_token_changes(list_new: Iterable[Iterable[str]], list_old: Iterable[Iterable[str]]) -> dict[str, int]:
    """새 토큰 묶음들과 옛 토큰 묶음들에서 수가 달라진 토큰 → 늘거나 준 수. 파일을 고쳐도 토큰은 대부분 그대로라 대개 비거나 몇 개다."""
    changed: collections.Counter[str] = collections.Counter()
    for tokens in list_new:
        changed.update(tokens)
    for tokens in list_old:
        changed.subtract(tokens)
    return {token: difference for token, difference in changed.items() if difference}


def _apply_token_changes(digest: int, map_change: Mapping[str, int], map_before: Mapping[str, int]) -> tuple[int, dict[str, int]]:
    """토큰의 옛 수(@p map_before, 없으면 0)에 차이를 더한 (새 지문, 토큰 → 새 수). 음수가 되면 요약에 접은 것과 다시 뽑은 사실이 다른 것이다 — 틀린 수를 남기지 않고 처음부터 접는다."""
    map_after: dict[str, int] = {}
    for token, difference in map_change.items():
        before = map_before.get(token, 0)
        after = before + difference
        if after < 0:
            raise CacheBrokenError(token)
        if (before == 0) != (after == 0):
            digest = (digest + (_hash_token(token) if after else -_hash_token(token))) & DIGEST_MASK
        map_after[token] = after
    return digest, map_after


@dataclass
class _Tree:
    """저장의 `tree` 줄 하나 — 한 작업 폴더의 트리(경로 → 내용 키)와 그 요약의 지문."""

    id: int | None = None       # 줄 번호(None 이면 저장에 아직 줄이 없다)
    stamp: int = 0              # 쓴 때(ns). 읽은 뒤 다른 프로세스가 고쳤는지와 오래 쓰지 않았는지를 함께 본다
    paths: bytes = b""          # 경로 목록(`_pack`)
    keys: bytes = b""           # `paths` 와 같은 차례의 내용 키(`_pack`)
    digest: int = 0
    is_own: bool = False        # 이 작업 폴더의 줄인가(거짓이면 시작점으로 삼은 다른 작업 폴더의 줄)


@dataclass
class _TreeChange:
    """쓰기 한 번이 이 작업 폴더의 트리 줄 · 요약에 할 일. 사실 쓰기와 한 트랜잭션이라 트리 줄이 사실보다 앞서가지 않는다."""

    name: str                                         # 이 작업 폴더(`_get_tree_folder`)
    base: _Tree                                       # 견준 줄
    paths: bytes                                      # 새 트리의 경로(`_Tree.paths`)
    keys: bytes                                       # 새 트리의 내용 키(`_Tree.keys`)
    map_change: Mapping[str, int]                     # 수가 달라진 토큰 → 늘거나 준 수
    summary: collections.Counter[str] | None = None   # 처음부터 접은 요약 — 있으면 저장의 요약을 통째로 바꾼다
    tree: _Tree | None = None                         # 쓴 뒤의 줄(`FactsStore.write` 가 채운다)


def _pack(items: Iterable[str]) -> bytes:
    """트리 줄의 글 하나. NUL 은 경로에도 블롭 id 에도 없다."""
    return "\0".join(items).encode("utf-8")


def _unpack(packed: bytes) -> list[str]:
    return packed.decode("utf-8").split("\0") if packed else []


def _find_tree_changes(base: _Tree, map_current: Mapping[str, str], paths: bytes, keys: bytes) -> tuple[list[str], dict[str, str]]:
    """
    @p base 뒤 바뀐 것 — (새로 있거나 키가 다른 경로(@p map_current 차례), 없어졌거나 키가 다른 경로 → 옛 키). @p paths · @p keys 는 @p map_current 을 `_pack` 한 것이다.
    파일 집합이 그대로인 커밋(대부분)은 키만 자리마다 견주고, 파일이 늘거나 준 커밋만 옛 트리를 사전으로 편다.
    """
    if base.paths == paths:
        if base.keys == keys:
            return [], {}
        list_old = _unpack(base.keys)
        map_old = dict(itertools.compress(zip(map_current, list_old), map(operator.ne, list_old, map_current.values())))
        return list(map_old), map_old
    map_base = dict(zip(_unpack(base.paths), _unpack(base.keys)))
    return ([path for path, key in map_current.items() if map_base.get(path) != key],
            {path: key for path, key in map_base.items() if map_current.get(path) != key})


SCHEMA = ("CREATE TABLE IF NOT EXISTS fact(path TEXT, key TEXT, fact TEXT, PRIMARY KEY(path, key))",
          "CREATE TABLE IF NOT EXISTS tree(id INTEGER PRIMARY KEY, name TEXT UNIQUE, stamp INTEGER, digest TEXT, keys BLOB)",
          "CREATE TABLE IF NOT EXISTS paths(tree INTEGER PRIMARY KEY, paths BLOB)",   # 내용 키만 바뀐 커밋이 다시 쓰지 않게 따로 둔다
          # dirty: `snapshot` 을 쓴 뒤 바뀐 줄. 그 사이 없어진 토큰은 수 0 인 줄로 남아 덩어리에서 빼라고 알린다
          "CREATE TABLE IF NOT EXISTS summary(tree INTEGER, hash BLOB, token TEXT, count INTEGER, dirty INTEGER, PRIMARY KEY(tree, hash)) WITHOUT ROWID",
          "CREATE INDEX IF NOT EXISTS summary_dirty ON summary(tree) WHERE dirty",
          "CREATE TABLE IF NOT EXISTS snapshot(tree INTEGER PRIMARY KEY, summary BLOB)")
# 바뀐 줄만 묻는 자리 — 색인을 짚지 않으면 sqlite 가 주 키로 트리의 요약 줄을 모두 훑는다(토큰 6 만 8 천 개에 14 ms, 짚으면 0.1 ms)
DIRTY_ROWS = "summary INDEXED BY summary_dirty WHERE tree = ? AND dirty"


class FactsStore:
    """
    색인 하나의 sqlite 파일 — 사실 `(경로, 내용 키) → JSON 글`, 작업 폴더마다의 트리 줄, 요약(머리 글의 표 셋). 워크트리 여럿의 린트가 함께 읽고 쓴다: WAL 이라
    쓰는 중에도 읽고, 다른 프로세스가 쓰는 중이면 기다리지 않고 쓰기를 건너뛴다(새 판만 기다린다). 건너뛴 사실은 이 프로세스의 다음 읽기 · 쓰기가 쓰고, 건너뛴 트리 줄은
    다음 실행이 같은 차이를 다시 낸다. 읽지 못하는 것은 없는 것으로 답한다 — 부른 쪽이 소스에서 다시 뽑는다.
    연결은 `keep_open` 블록이나 호출 하나가 끝나면 닫는다(Windows 에서 연 파일은 판 폴더를 지우지 못하게 한다).
    shortcut: 한 판 안에서 지난 내용의 사실 줄은 지우지 않는다. 판이 하루 넘게 살며 파일이 커져 느려지면 트리 줄들이 가리키지 않는 줄을 지운다.
    """

    validates_summary = False   # `validate_stored_summaries` 블록 안에서만 참

    def __init__(self, path: Path) -> None:
        self.path = path
        self.map_unsaved: dict[tuple[str, str], str] = {}
        self._reader: sqlite3.Connection | None = None
        self._keeps_open = False

    @contextlib.contextmanager
    def keep_open(self) -> Iterator[None]:
        """블록 안의 읽기가 연결 하나를 함께 쓴다 — 읽기마다 열고 닫으면 한 번에 약 2.5 ms 다."""
        self._keeps_open = True
        try:
            yield
        finally:
            self._keeps_open = False
            self._close_reader()

    def _close_reader(self) -> None:
        if self._reader is not None:
            self._reader.close()
            self._reader = None

    def _query(self, run: Callable[[sqlite3.Connection], Any], missing: Any) -> Any:
        """읽기 하나. 파일이 없거나 잠겼거나 아직 표가 없으면 @p missing, 상했으면 파일을 지우고 @p missing."""
        if not self.path.is_file():
            return missing
        try:
            if self._reader is None:
                self._reader = sqlite3.connect(self.path, isolation_level=None)
                self._reader.text_factory = bytes   # 상한 글을 sqlite3 가 OperationalError(잠김과 같은 형식)로 내지 않게 한다
            return run(self._reader)
        except sqlite3.OperationalError:
            return missing
        except (sqlite3.DatabaseError, *TREE_ERRORS):   # TypeError: 상한 줄이 글 대신 NULL · 수를 준다
            self._remove()
            return missing
        finally:
            if not self._keeps_open:
                self._close_reader()

    def read(self, list_row: Sequence[tuple[str, str]]) -> dict[str, Any]:
        """(경로, 내용 키)마다의 사실, 경로 → 사실. 없는 줄은 빠진다."""
        map_fact = {row[0]: json.loads(self.map_unsaved[row]) for row in list_row if row in self.map_unsaved}
        list_saved = [row for row in list_row if row not in self.map_unsaved]

        def run(connection: sqlite3.Connection) -> dict[str, Any]:
            map_found: dict[str, Any] = {}
            for row in list_saved:
                found = connection.execute("SELECT fact FROM fact WHERE path = ? AND key = ?", row).fetchone()
                if found is not None:
                    map_found[row[0]] = json.loads(found[0])   # sqlite 는 본문 체크섬이 없어 상한 줄도 오류 없이 준다
            return map_found

        if list_saved:
            map_fact.update(self._query(run, {}))
        return map_fact

    def read_wanted(self, list_row: Sequence[tuple[str, str]]) -> dict[str, Any]:
        """
        `read` 인데 부른 쪽이 달라고 한 줄(`open_facts` 의 `want`)이다 — 읽기 한도 검사(`lint.find_read_bound_problems`)는 이것만 센다. 색인을 트리에 맞추는
        읽기의 수는 저장의 상태(식은 색인 · 다른 프로세스의 쓰기 · 지운 트리 줄)를 따라 같은 코드 · 같은 트리에서도 달라진다.
        """
        return self.read(list_row)

    def _query_snapshot(self, run: Callable[[sqlite3.Connection], Any], missing: Any) -> Any:
        """`_query` 인데 @p run 의 문장들이 한 판을 본다 — 그 사이 다른 프로세스가 지운 줄을 상한 저장으로 보지 않는다."""
        def run_in_snapshot(connection: sqlite3.Connection) -> Any:
            connection.execute("BEGIN")
            try:
                return run(connection)
            finally:
                connection.execute("ROLLBACK")

        return self._query(run_in_snapshot, missing)

    def read_tree(self, name: str) -> _Tree | None:
        """작업 폴더 @p name 의 트리 줄. 없거나 상했으면 가장 최근에 쓴 다른 작업 폴더의 줄(새 워크트리의 시작점), 그것도 없으면 None."""
        def run(connection: sqlite3.Connection) -> _Tree | None:
            # 줄 번호만 먼저 차례 짓는다 — 트리 덩어리(줄마다 약 1 MB)를 정렬에 싣지 않는다
            for (row_id,) in connection.execute("SELECT id FROM tree ORDER BY name != ?, stamp DESC", (name,)).fetchall():
                row_name, stamp, digest, keys = connection.execute("SELECT name, stamp, digest, keys FROM tree WHERE id = ?", (row_id,)).fetchone()
                found = connection.execute("SELECT paths FROM paths WHERE tree = ?", (row_id,)).fetchone()
                try:   # 경로 줄이 없으면 TypeError
                    return _Tree(row_id, stamp, _read_checked_bytes(found[0]), _read_checked_bytes(keys), int(digest), row_name.decode("utf-8") == name)
                except TREE_ERRORS:
                    continue
            return None

        return self._query_snapshot(run, None)

    @staticmethod
    def _select_counts(connection: sqlite3.Connection, tree_id: int, tokens: Iterable[str]) -> dict[str, int]:
        """@p tokens 가운데 요약에 있는 것의 수. 열쇠가 같은데 토큰이 다르면(상했거나 해시가 겹쳤다) CacheBrokenError."""
        map_count: dict[str, int] = {}
        for token in tokens:
            found = connection.execute("SELECT token, count FROM summary WHERE tree = ? AND hash = ?", (tree_id, _hash_row(token))).fetchone()
            if found is not None:
                if found[0] != token.encode("utf-8"):
                    raise CacheBrokenError(token)
                map_count[token] = found[1]
        return map_count

    def _read_at(self, tree: _Tree, run: Callable[[sqlite3.Connection], Any]) -> Any:
        """@p tree 줄을 읽은 때 그대로인 저장에서 @p run 의 답. 그 뒤 줄이 바뀌었거나(다른 프로세스) 읽지 못하면 None."""
        def run_if_unchanged(connection: sqlite3.Connection) -> Any:
            return run(connection) if connection.execute("SELECT stamp FROM tree WHERE id = ?", (tree.id,)).fetchone() == (tree.stamp,) else None

        return self._query_snapshot(run_if_unchanged, None)

    def read_counts(self, tree: _Tree, tokens: Iterable[str]) -> dict[str, int] | None:
        """@p tree 줄의 요약에서 @p tokens 의 수(없는 토큰은 빠지거나 0). 읽지 못하면 None."""
        return {} if tree.id is None else self._read_at(tree, lambda connection: self._select_counts(connection, tree.id, tokens))

    def read_summary(self, tree: _Tree) -> tuple[dict[str, int], bool] | None:
        """@p tree 줄의 (요약 전체, 덩어리를 다시 써야 하는가 — `compact`). 덩어리에 그 뒤 바뀐 줄을 얹고, 덩어리가 없거나 상했으면 줄을 모두 읽는다. 읽지 못하면 None."""
        if tree.id is None:
            return {}, False

        def run(connection: sqlite3.Connection) -> tuple[dict[str, int], bool]:
            found = connection.execute("SELECT summary FROM snapshot WHERE tree = ?", (tree.id,)).fetchone()
            try:
                summary: dict[str, int] = marshal.loads(_read_checked_bytes(found[0]))   # 없으면 TypeError
            except TREE_ERRORS:
                return {token.decode("utf-8"): count for token, count in connection.execute("SELECT token, count FROM summary WHERE tree = ? AND count > 0", (tree.id,))}, True
            list_dirty = connection.execute(f"SELECT token, count FROM {DIRTY_ROWS}", (tree.id,)).fetchall()
            for token, count in list_dirty:
                if count:
                    summary[token.decode("utf-8")] = count
                else:
                    summary.pop(token.decode("utf-8"), None)
            return summary, bool(list_dirty)

        return self._read_at(tree, run)

    def compact(self, tree: _Tree, summary: Mapping[str, int]) -> None:
        """@p tree 줄의 요약 전체(@p summary — 방금 `read_summary` 가 준 것)를 덩어리로 쓰고 바뀐 줄 표시를 지운다. 줄이 그 사이 바뀌었거나 다른 프로세스가 쓰는 중이면 건너뛴다."""
        def run(connection: sqlite3.Connection) -> None:
            if connection.execute("SELECT stamp FROM tree WHERE id = ?", (tree.id,)).fetchone() == (tree.stamp,):
                self._write_snapshot(connection, tree.id, summary)

        self._run_write(run, wait_for_lock=False)

    @staticmethod
    def _write_snapshot(connection: sqlite3.Connection, tree_id: int, summary: Mapping[str, int]) -> None:
        connection.execute("INSERT OR REPLACE INTO snapshot VALUES(?, ?)", (tree_id, _make_checked_bytes(marshal.dumps(dict(summary)))))
        connection.execute(f"DELETE FROM {DIRTY_ROWS} AND count = 0", (tree_id,))
        connection.execute("UPDATE summary INDEXED BY summary_dirty SET dirty = 0 WHERE tree = ? AND dirty", (tree_id,))

    def _run_write(self, run: Callable[[sqlite3.Connection], Any], *, wait_for_lock: bool) -> bool:
        """쓰기 트랜잭션 하나. 다른 프로세스가 쓰는 중이라 건너뛰었으면 거짓(@p wait_for_lock 은 sqlite3 의 기본 시한만큼 기다린다). @p run 이 올린 예외는 아무것도 쓰지 않고 올린다."""
        self.path.parent.mkdir(parents=True, exist_ok=True)
        try:
            with contextlib.closing(sqlite3.connect(self.path, isolation_level=None, **({} if wait_for_lock else {"timeout": 0}))) as connection:
                connection.text_factory = bytes
                connection.execute("PRAGMA journal_mode = WAL")
                # fsync 를 하지 않는다. NORMAL 은 쓰기마다 fsync 가 세 번(새 WAL 머리 · 닫을 때 체크포인트의 WAL 과 본문)이라 색인 하나에 14 ms, 커밋 훅 하나가 쓰는
                # 색인 열 개에 140 ms(빌드와 겹치면 190 ~ 600 ms)였다(2026-12-28). 프로세스가 죽어도 WAL 의 프레임 체크섬이 트랜잭션을 지키고, 운영체제가 죽거나 전원이
                # 나가 상한 파일은 지우고 다시 짓는다(`_remove`). 캐시는 파생물이다(ccache · ESLint 캐시 · 언리얼 DDC 도 fsync 하지 않는다).
                connection.execute("PRAGMA synchronous = OFF")
                connection.execute("BEGIN IMMEDIATE")
                try:
                    for statement in SCHEMA:
                        connection.execute(statement)
                    run(connection)
                    connection.execute("COMMIT")
                finally:
                    if connection.in_transaction:
                        connection.execute("ROLLBACK")
        except sqlite3.OperationalError:
            return False
        except sqlite3.DatabaseError:
            self._remove()
            return False
        return True

    def write(self, map_row: Mapping[tuple[str, str], Any], *, wait_for_lock: bool = False, change: _TreeChange | None = None) -> bool:
        """
        사실을 더하고 @p change 가 있으면 트리 줄 · 요약을 한 트랜잭션으로 고친다(`change.tree` 에 쓴 줄). 다른 프로세스가 쓰는 중이라 건너뛰었으면 거짓.
        @p wait_for_lock 은 sqlite3 의 기본 시한만큼 기다린다 — 저장소 전체를 뽑은 결과를 버리면 다음 실행이 다시 뽑는다.
        요약을 쓸 수 없으면(CacheBrokenError) 아무것도 쓰지 않고 올린다.
        """
        self.map_unsaved.update((row, json.dumps(fact, ensure_ascii=False, separators=(",", ":"))) for row, fact in map_row.items())
        if not self.map_unsaved and change is None:
            with contextlib.suppress(OSError):
                os.utime(self.path)   # 읽기만 하는 판도 쓰는 판이다 — 다른 워크트리의 새 판이 낡았다고 지우지 않게(`_remove_stale_versions`)
            return True
        list_tree: list[_Tree] = []

        def run(connection: sqlite3.Connection) -> None:
            connection.executemany("INSERT OR IGNORE INTO fact VALUES(?, ?, ?)", ((path, key, text) for (path, key), text in self.map_unsaved.items()))
            if change is not None:
                list_tree.append(self._write_tree(connection, change))

        if not self._run_write(run, wait_for_lock=wait_for_lock):
            return False
        self.map_unsaved.clear()
        if change is not None:
            change.tree = list_tree[0]
        return True

    def _write_tree(self, connection: sqlite3.Connection, change: _TreeChange) -> _Tree:
        """쓰기 트랜잭션 안: 이 작업 폴더의 요약에 토큰 차이만 더하고 빼고(또는 통째로 바꾸고) 트리 줄을 쓴다."""
        base = change.base
        # 견준 줄이 읽은 뒤 바뀌었으면 차이를 그 요약에 더할 수 없다(같은 작업 폴더의 린트 둘이 함께 돌 때)
        if change.summary is None and base.id is not None and connection.execute("SELECT stamp FROM tree WHERE id = ?", (base.id,)).fetchone() != (base.stamp,):
            raise CacheBrokenError(change.name)
        found = connection.execute("SELECT id FROM tree WHERE name = ?", (change.name,)).fetchone()
        own = found[0] if found is not None else connection.execute("INSERT INTO tree(name) VALUES(?)", (change.name,)).lastrowid
        if change.summary is not None or not base.is_own:
            connection.execute("DELETE FROM summary WHERE tree = ?", (own,))
            connection.execute("DELETE FROM snapshot WHERE tree = ?", (own,))
        if change.summary is not None:
            connection.executemany("INSERT INTO summary VALUES(?, ?, ?, ?, 0)", ((own, _hash_row(token), token, count) for token, count in change.summary.items()))
            self._write_snapshot(connection, own, change.summary)
            digest = _digest_tokens(change.summary)
        else:
            if not base.is_own and base.id is not None:   # 새 워크트리 — 시작점의 요약을 제 것으로 베낀 뒤 차이를 낸다
                connection.execute("INSERT INTO summary SELECT ?, hash, token, count, dirty FROM summary WHERE tree = ?", (own, base.id))
                connection.execute("INSERT INTO snapshot SELECT ?, summary FROM snapshot WHERE tree = ?", (own, base.id))
            digest, map_after = _apply_token_changes(base.digest, change.map_change, self._select_counts(connection, own, change.map_change))
            connection.executemany("INSERT OR REPLACE INTO summary VALUES(?, ?, ?, ?, 1)", ((own, _hash_row(token), token, count) for token, count in map_after.items()))
        stamp = time.time_ns()
        connection.execute("UPDATE tree SET stamp = ?, digest = ?, keys = ? WHERE id = ?", (stamp, str(digest), _make_checked_bytes(change.keys), own))
        # 견준 줄이 제 것이고 그대로일 때만(위 stamp 검사) 저장의 경로가 `base.paths` 다. 처음부터 접은 쓰기는 검사를 건너뛰므로 늘 쓴다
        if change.summary is not None or not base.is_own or change.paths != base.paths:
            connection.execute("INSERT OR REPLACE INTO paths VALUES(?, ?)", (own, _make_checked_bytes(change.paths)))
        # 남의 줄은 하루 동안 쓰지 않았으면 지우고, 폴더가 없어진 줄(지운 워크트리)은 새 작업 폴더가 제 줄을 만들 때 지운다. 줄마다 요약 한 벌이 딸려 있어
        # 지운 워크트리의 줄이 하루씩 남으면 저장이 그만큼 커진다(comment-refs 한 판에 줄 52 개 가운데 42 개가 지운 워크트리의 것이었고 요약 1,240 만 줄 · 1.6 GB, 2026-12-28).
        for stale, folder, written in connection.execute("SELECT id, name, stamp FROM tree WHERE id != ?", (own,)).fetchall():
            is_removed = found is None and not Path(folder.decode("utf-8")).is_dir()
            if written < stamp - STALE_VERSION_SECONDS * 10**9 or is_removed:
                for table, column in (("summary", "tree"), ("snapshot", "tree"), ("paths", "tree"), ("tree", "id")):
                    connection.execute(f"DELETE FROM {table} WHERE {column} = ?", (stale,))
        return _Tree(own, stamp, change.paths, change.keys, digest, True)

    def _remove(self) -> None:
        """깨진 파일을 지운다. 옛 WAL 이 남으면 새 파일에 되감기므로 함께 지운다."""
        self._close_reader()
        for suffix in ("-wal", "-shm", ""):
            with contextlib.suppress(OSError):   # 다른 프로세스가 열고 있다
                os.unlink(f"{self.path}{suffix}")


@contextlib.contextmanager
def validate_stored_summaries(enabled: bool) -> Iterator[None]:
    """
    블록 안의 `open_facts` 는 저장한 요약을 믿지 않고 사실에서 다시 접어 견주고, 다르면 한 줄을 내고 다시 쓴다(`lint --all`). fsync 를 하지 않아
    (`FactsStore._run_write`) 정전 뒤에는 sqlite 구조는 멀쩡한데 요약 · 트리 줄만 옛 판일 수 있고, 요약 줄에는 체크섬이 없어 읽기만으로는 모른다.
    견주는 것은 이 작업 폴더의 트리 줄이다.
    """
    FactsStore.validates_summary = enabled
    try:
        yield
    finally:
        FactsStore.validates_summary = False


@functools.cache
def get_facts_store(path: Path) -> FactsStore:
    """프로세스에 저장 하나 — 쓰기를 건너뛴 사실을 같은 색인을 다시 여는 호출이 쓴다."""
    return FactsStore(path)


def write_json(path: Path, value: Any) -> bool:
    return _write_bytes(path, json.dumps(value, ensure_ascii=False).encode("utf-8"))


def _write_bytes(path: Path, data: bytes) -> bool:
    """반쯤 쓴 파일을 읽지 않게 임시 파일에 쓰고 바꿔 단다. 다른 프로세스가 그 파일을 열고 있어 바꿔 달지 못하면(Windows) 거짓 — 캐시 갱신 한 번만 건너뛴다."""
    temporary = path.with_suffix(f".{os.getpid()}.tmp")
    temporary.write_bytes(data)
    try:
        os.replace(temporary, path)
    except PermissionError:
        temporary.unlink(missing_ok=True)
        return False
    return True


def _write_checked(path: Path, data: bytes) -> bool:
    """`_write_bytes` 에 내용의 sha1 을 앞에 붙인다(`_make_checked_bytes`)."""
    return _write_bytes(path, _make_checked_bytes(data))


def _read_checked(path: Path) -> bytes:
    """`_write_checked` 가 쓴 내용. 상했으면 ValueError."""
    return _read_checked_bytes(path.read_bytes())


def _remove_stale_versions(store: Path, current: str) -> None:
    """이름 폴더에서 오래 쓰지 않은 다른 판 폴더를 지운다. 쓴 때는 폴더 안 파일(사실 저장과 그 WAL, 옛 꼴의 manifest) 가운데 가장 최근 것이다."""
    limit = time.time() - STALE_VERSION_SECONDS
    for entry in os.scandir(store):
        if entry.is_dir() and entry.name != current:
            try:
                written = max((child.stat().st_mtime for child in os.scandir(entry.path)), default=entry.stat().st_mtime)   # 비었으면 지금 짓는 중일 수 있다
            except OSError:
                continue   # 훑는 사이 다른 프로세스가 지웠다
            if written < limit:
                shutil.rmtree(entry.path, ignore_errors=True)


def _extract_job(extract: Callable[[str, str], Any], item: tuple[str, str]) -> list[tuple[str, Any]]:
    """풀의 자식이 도는 일 하나(피클하려고 모듈 최상위에 둔다)."""
    return [(item[0], extract(*item))]


def open_facts(project_root: Path, name: str, list_version_file: Sequence[str], list_relative: Iterable[str], extract: Callable[[str, str], Any], *,
              errors: str = "strict", map_key: dict[str, str] | None = None,
              read_texts: Callable[[list[str]], dict[str, str | None]] | None = None,
              want: Iterable[str] = (),
              contribute: Callable[[str, Any], Iterable[str]] | None = None,
              in_interpreters: bool = False) -> Facts:
    """
    `listRelative` 의 파일마다 `extract(경로, 글)` 의 결과(JSON 으로 쓸 수 있는 값)를 색인하고, `want` 의 사실과 요약을 돌려준다. 못 읽은 파일은 빠진다.

    - `list_version_file`: 뽑는 법을 정하는 파일(부르는 규칙 모듈 `__file__`, 뽑기가 읽는 표) — 하나라도 바뀌면 다시 뽑는다.
    - 기본은 작업 트리 내용이고, 인덱스 내용을 보려면 `mapKey` · `read_texts` 를 함께 넘긴다.
    - `want`: 사실을 돌려받을 경로(그 줄만 읽는다). 저장소 전체가 필요한 판정은 요약(`contribute`)으로 낸다.
    - `contribute(경로, 사실)`: 요약에 더할 토큰 — 판정이 이것만으로 나면 사실을 읽지 않는다.
    - `in_interpreters`: 저장소 전체를 뽑을 때(판이 바뀐 첫 실행) 하위 인터프리터로 나눈다. @p extract 가 모듈 최상위 함수일 때만 준다(피클한다). 바뀐 파일 500 개는 이 프로세스에서
      뽑는 1 초보다 풀을 띄우고 기다리는 3 초가 길어 나누지 않는다.
    """
    list_relative = list(list_relative)
    if read_texts is None:
        read_texts = functools.partial(_read_working_tree, project_root, errors=errors)
    version = compute_version(list_version_file)
    folder = get_cache_root(project_root) / name / version
    store = get_facts_store(folder / FACTS_FILE)
    map_current = _list_current_keys(project_root, list_relative) if map_key is None else {relative: map_key[relative] for relative in list_relative if relative in map_key}
    paths, keys, file_count = _pack(map_current), _pack(map_current.values()), len(map_current)
    set_want = set(want)
    with store.keep_open():
        base = store.read_tree(_get_tree_folder(project_root))
        is_new_version = base is None
        base = base or _Tree()
        list_changed, map_replaced = _find_tree_changes(base, map_current, paths, keys)
        set_changed = set(list_changed)
        list_needed = [path for path in map_current if path in set_want or path in set_changed] if set_want else list_changed
        map_old = map_replaced if contribute is not None else {}
        map_fact = store.read_wanted([(path, map_current[path]) for path in list_needed if path in set_want])
        map_fact.update(store.read([(path, map_current[path]) for path in list_needed if path not in set_want]))
        map_old_fact = store.read(list(map_old.items()))
    map_extracted = _extract_missing(map_current, list_needed, map_fact, extract, read_texts, in_interpreters and is_new_version)

    def fold_all() -> collections.Counter[str]:
        """요약을 처음부터 접는다 — 저장의 요약을 이번 차이에 쓸 수 없을 때."""
        map_fact.update(store.read([(path, map_current[path]) for path in map_current if path not in map_fact]))
        map_extracted.update(_extract_missing(map_current, list(map_current), map_fact, extract, read_texts, in_interpreters))
        return collections.Counter(token for path in map_current for token in contribute(path, map_fact[path]))

    summary: collections.Counter[str] | None = None   # 처음부터 접은 요약(그때만 통째로 안다)
    map_change: dict[str, int] = {}
    if contribute is not None:
        if len(map_old_fact) != len(map_old):   # 뺄 옛 사실이 저장에 없다
            summary = fold_all()
        else:
            map_change = _count_token_changes((contribute(path, map_fact[path]) for path in map_fact if path in set_changed),
                                              (contribute(path, fact) for path, fact in map_old_fact.items()))
            if base.id is None:   # 견줄 줄이 없으면 차이가 요약 전체다 — 줄마다 옛 수를 묻지 않고 통째로 쓴다(토큰 30 만 개에 26 초였다)
                summary, map_change = collections.Counter(map_change), {}

    def write() -> _Tree | None:
        """사실 · 요약의 차이 · 트리 줄을 쓴 뒤의 이 트리 줄(바뀐 것이 없으면 견준 줄). 다른 프로세스가 쓰는 중이라 건너뛰었으면 None."""
        # 견준 줄이 남의 것이면 트리가 같아도 제 줄을 쓴다. 쓰지 않으면 시작점("가장 최근에 쓴 다른 줄")이 다른 워크트리의 다음 쓰기로 바뀌어, 데운 뒤에도 차이를 다시 읽는다.
        now = (paths, keys) if len(map_current) == file_count else (_pack(map_current), _pack(map_current.values()))   # 못 읽은 파일은 `map_current` 에서 빠졌다
        needs_write = now != (base.paths, base.keys) or summary is not None or not base.is_own
        change = _TreeChange(_get_tree_folder(project_root), base, *now, map_change, summary) if needs_write else None
        if not store.write({(path, map_current[path]): fact for path, fact in map_extracted.items()}, wait_for_lock=is_new_version, change=change):
            return None
        return base if change is None else change.tree

    try:
        tree = write()
    except CacheBrokenError:
        summary = fold_all()
        tree = write()
    if tree is not None and is_new_version:
        _remove_stale_versions(folder.parent, version)

    # 쓰지 못했으면 이번 답만 메모리에서 낸다 — 견준 줄의 요약에 차이를 얹는다. 다음 실행이 같은 차이를 다시 낸다.
    map_pending: dict[str, int] = {}
    if tree is not None:
        digest = tree.digest
    else:
        digest = base.digest
        if summary is None and map_change:
            try:
                map_before = store.read_counts(base, map_change)
                if map_before is None:
                    raise CacheBrokenError(name)
                digest, map_pending = _apply_token_changes(base.digest, map_change, map_before)
            except CacheBrokenError:
                summary = fold_all()
        if summary is not None:
            digest = _digest_tokens(summary)

    if store.validates_summary and contribute is not None and summary is None:
        summary = fold_all()
        digest = _digest_tokens(summary)
        found = store.read_summary(tree) if tree is not None else None   # 쓰지 못했거나 그 사이 줄이 바뀌었으면 견주지 않고 접은 것만 쓴다
        if found is not None and (collections.Counter(found[0]) != summary or tree.digest != digest):
            output.problem(Problem(f"{name}: 저장한 요약이 사실에서 접은 것과 달라 다시 지었다(정전 뒤라면 옛 페이지가 남은 것이다)", severity=Severity.WARNING, code="lint-index"))
            store.write({}, wait_for_lock=True, change=_TreeChange(_get_tree_folder(project_root), tree, _pack(map_current), _pack(map_current.values()), {}, summary))

    def read_summary() -> collections.Counter[str]:
        if contribute is None:
            return collections.Counter()
        if summary is not None:
            return summary
        found = store.read_summary(tree or base)
        if found is None:   # 그 사이 다른 프로세스가 줄을 고쳤거나 읽지 못했다
            return fold_all()
        stored, is_scattered = found
        if is_scattered and not map_pending:
            store.compact(tree or base, stored)
        stored.update(map_pending)
        return collections.Counter({token: count for token, count in stored.items() if count})

    return Facts({path: map_fact[path] for path in list_relative if path in set_want and path in map_fact}, digest, read_summary)


def _list_current_keys(project_root: Path, list_relative: list[str]) -> dict[str, str]:
    """
    @p list_relative 의 작업 트리 내용 키(없는 파일은 빠진다), 같은 차례. 인덱스와 같은 파일(거의 모두)의 키는 인덱스 표에서 한 번에 옮기고, 바뀐 · 새 파일만
    `get_working_tree_key` 로 낸다. 파일마다 그 함수를 처음 부르면 2.4 µs 라 파일 1 만 1 천 개인 색인 하나에 27 ms 였다(2026-12-28).
    """
    index_keys = get_index_keys(project_root)
    map_key: dict[str, str | None] = dict(zip(list_relative, map(index_keys.get, list_relative)))
    for path in map_key.keys() & get_dirty_files(project_root):
        map_key[path] = None
    if None in map_key.values():
        for path in [path for path, key in map_key.items() if key is None]:
            key = get_working_tree_key(project_root, path)
            if key is None:
                del map_key[path]
            else:
                map_key[path] = key
    return map_key


def _extract_missing(map_current: dict[str, str], list_path: list[str], map_fact: dict[str, Any], extract: Callable[[str, str], Any],
                     read_texts: Callable[[list[str]], dict[str, str | None]], in_interpreters: bool) -> dict[str, Any]:
    """@p list_path 가운데 @p map_fact 에 없는 것을 소스에서 뽑아 @p map_fact 에 더한다 — 새로 뽑은 것을 돌려준다. 못 읽은 파일은 @p map_current 에서 뺀다."""
    list_missing = [path for path in list_path if path not in map_fact]
    if not list_missing:
        return {}
    map_text = read_texts(list_missing)
    list_item = [(path, text) for path in list_missing if (text := map_text.get(path)) is not None]
    map_extracted = dict(flat_map_in_interpreters(functools.partial(_extract_job, extract), list_item, worker_count=None if in_interpreters else 1))
    for path in list_missing:
        if path not in map_extracted:
            del map_current[path]
    map_fact.update(map_extracted)
    return map_extracted


def fold_facts(path: str, fact: Any) -> list[str]:
    """
    `open_facts` 의 `contribute` — 파일의 사실 하나를 요약 토큰 하나(JSON `[경로, 사실]`)로 접는다. 판정에 저장소 전체의 사실이 그대로 필요한 규칙
    (다른 파일이 부르는가 · include 그래프)이 쓴다. 규칙마다 토큰 꼴을 지어 접고 되펴던 것을 한 자리로 모았다. 사실이 없는(None) 파일은 빠진다.
    """
    return [] if fact is None else [json.dumps([path, fact], ensure_ascii=False, separators=(",", ":"))]


def expand_facts(summary: Iterable[str]) -> dict[str, Any]:
    """`fold_facts` 로 접은 요약을 (경로 → 사실, 경로 순)으로 편다. 사실을 읽지 않는다."""
    return dict(sorted((json.loads(token) for token in summary), key=lambda pair: pair[0]))


REMEMBERED_FOLDER = "remembered"


def _remove_old_siblings(own_path: Path) -> None:
    """@p own_path 와 같은 폴더에서 하루 동안 쓰지 않은 다른 파일을 지운다. 아직 쓰는 것을 지워도 한 번 다시 낼 뿐이다."""
    limit = time.time() - STALE_VERSION_SECONDS
    for entry in os.scandir(own_path.parent):
        try:
            if entry.name != own_path.name and entry.stat().st_mtime < limit:
                os.unlink(entry.path)
        except OSError:
            pass   # 다른 프로세스가 지금 쓰거나 지웠다


def remember_result(project_root: Path, name: str, list_input: Sequence[object], evaluate: Callable[[], list[Any]]) -> list[Any]:
    """
    판정 @p evaluate 의 결과를 입력의 지문으로 기억한다. 저장소 전체의 사실로 내는 판정(include 그래프 · 호출 범위)은 커밋 훅마다 다시 내면 초 단위인데,
    입력(요약 지문 `Facts.digest` · 규칙의 판 · 저장소 파일 목록 · 표)은 대부분의 커밋에서 그대로다(ESLint `--cache`, 언리얼 UBT 의 makefile 캐시와 같은 방식).
    @p list_input 은 판정이 읽는 것 모두의 지문이어야 한다. 하나를 빠뜨리면 낡은 판정이 남으므로, 저장소 전체 실행(`lint --all`)은 기억을 쓰지 않고 늘 다시 낸다
    (`LintRule.remember`). 기억은 작업 폴더마다 하나(지난번 것)만 둔다.
    """
    key = hashlib.sha1(repr(tuple(list_input)).encode("utf-8")).hexdigest()
    path = get_cache_root(project_root) / REMEMBERED_FOLDER / f"{name}-{_get_tree_name(project_root)}.json"
    try:
        document = read_json(path)
        if document["key"] == key:
            return document["problems"]
    except (OSError, ValueError, KeyError, TypeError):
        pass   # 없거나 깨졌다 — 다시 낸다
    list_problem = evaluate()
    path.parent.mkdir(parents=True, exist_ok=True)
    write_json(path, {"key": key, "problems": list_problem})
    _remove_old_siblings(path)
    return list_problem


RESULT_SUFFIX = ".pickle"   # 결과에 규칙의 데이터 클래스(`Row` · `LiteralRow`)가 들어 JSON · marshal 로는 쓰지 못한다. 읽는 것은 이 캐시를 쓴 린트 자신이다


class ResultStore:
    """
    파일마다 낸 결과(규칙의 `inspect`)를 내용 키(블롭 id)로 두는 저장 — 저장소 전체 실행(`lint --all`)이 바뀐 파일만 다시 본다(ESLint `--cache`,
    언리얼 UBT 의 makefile 캐시와 같은 방식). 판(@p version)은 결과를 정하는 입력 모두의 해시라 입력이 바뀌면 새 파일에서 처음부터 짓는다.
    `build/Cache/Lint/<이름>/<판>.pickle` 하나를 통째로 읽고 쓰므로 파일 몇 개만 보는 커밋 훅은 쓰지 않는다. 저장은 이번 실행이 물은 파일만 남긴다.
    결과가 없는 파일(거짓 값)도 둔다. 다시 볼 일이 없다는 것도 결과다.
    `common.file_store.ResultCache`(키마다 파일)와 따로 둔 까닭: 결과 약 3 만 4 천 개를 하나씩 열면 한 번에 약 4 ms 라 얻은 시간을 되잃는다.
    """

    def __init__(self, folder: Path, version: str) -> None:
        self.path = folder / f"{version}{RESULT_SUFFIX}"
        try:
            self.map_old: dict[str, tuple[str, Any]] = pickle.loads(_read_checked(self.path))
        except (OSError, EOFError, ValueError, TypeError, AttributeError, ImportError, pickle.UnpicklingError):
            self.map_old = {}   # 없거나 깨졌다 — 캐시는 파생물이라 처음부터 짓는다
        self.map_new: dict[str, tuple[str, Any]] = {}

    def find(self, relative: str, key: str) -> tuple[Any] | None:
        """@p relative 의 결과(내용 키가 @p key 와 같을 때, 한 칸 튜플 — 결과 자신이 거짓 값일 수 있다). 없으면 None."""
        entry = self.map_old.get(relative)
        if entry is None or entry[0] != key:
            return None
        self.map_new[relative] = entry
        return (entry[1],)

    def record(self, relative: str, key: str, value: Any) -> None:
        self.map_new[relative] = (key, value)

    def save(self) -> None:
        """바뀌었으면 쓰고, 같은 이름 폴더에서 하루 동안 쓰지 않은 다른 판은 지운다. 바뀌지 않았으면 쓴 때만 새로 한다(다른 워크트리가 낡았다고 지우지 않게)."""
        self.path.parent.mkdir(parents=True, exist_ok=True)
        if self.map_new == self.map_old and self.path.is_file():
            os.utime(self.path)
            return
        _write_checked(self.path, pickle.dumps(self.map_new, protocol=pickle.HIGHEST_PROTOCOL))
        _remove_old_siblings(self.path)
