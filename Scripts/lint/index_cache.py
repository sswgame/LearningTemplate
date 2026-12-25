"""
Scripts/lint/index_cache.py

여러 파일의 관계를 보는 규칙(층 순환 · 참조 0 · 호출 그래프 · 생성 표 · 에셋 역참조)의 저장소 전체 색인 — 파일마다 뽑은 사실을 내용 해시를 키로
두고, 해시가 바뀐 파일만 다시 뽑는다. 판정은 늘 저장소 전체 사실로 내리므로 커밋 훅과 `--all` 의 결과가 같다. 언리얼 UBT 의 makefile 캐시(바뀐
것만 다시 훑는다)와 같은 방식이다.

저장은 메인 작업 폴더의 `build/Cache/Lint/<이름>/<판>/` 한 폴더이고 워크트리들이 함께 쓴다(`get_cache_root`). 워크트리마다 따로 두면 새 워크트리의 첫 커밋이
저장소 전체를 다시 뽑아 층 규칙 하나가 수백 초를 썼다. 커밋 훅이 바뀐 파일 수에 비례해 읽게 나눈다:
- `facts.sqlite`(`FactsStore`): (경로, 내용 키) → 사실. 바뀐 파일 · 지운 파일 · 물은 파일(`want`)의 줄만 읽고, 줄은 쓴 뒤 바뀌지 않는다. 다른 워크트리가 이미 뽑은
  내용은 뽑지 않고 읽는다. 경로 해시로 나눈 JSON 조각 256 개이던 때는 파일 500 개가 바뀌면 조각 220 개를 통째로 읽고 썼다(comment-refs 에서 1.5 초).
- `manifest-<작업 폴더 해시>.marshal`(`_get_manifest_name`): 이 트리의 경로 → 내용 키와 요약(`contribute` 토큰의 수). 늘 읽는다. 작업 폴더마다 하나라 다른 워크트리의
  커밋 훅이 내 manifest 를 제 트리로 덮지 않는다(하나를 함께 쓰면 데운 뒤에도 트리가 다른 파일 수천 개를 다시 뽑아 커밋 훅의 모양 검사 `lint-shape` 가 졌다).
  제 manifest 가 없는 새 워크트리는 가장 최근의 다른 manifest 에서 시작한다. 하루 동안 쓰지 않은 남의 manifest(지운 워크트리의 것)는 쓸 때 지운다.
- `build/Cache/Lint/remembered/<규칙>-manifest-<작업 폴더 해시>.json`: 판정 기억(`remember_result`)의 열쇠와 결과. 하루 동안 다시 쓰지 않은 것은 다른 기억을 쓸 때 지운다.
- 요약: 판정에 저장소 전체 합이 필요한 규칙은 사실 대신 파일마다의 토큰(`contribute`)을 접은 수를 읽는다. 사실이 바뀐 파일의 옛 토큰과 새 토큰의 차이만 더하고 뺀다.
  호출 그래프처럼 접기 어려운 판정도 요약 + 증분 판정으로 한다(shaders 의 killOrder).

- 키는 git 블롭 id 다: 작업 트리가 인덱스와 같은 파일은 인덱스 블롭 id(`git ls-files -s`), 다른 파일 · 새 파일만 읽어 같은 식(`blob <크기>\0` + 내용의 sha1)으로 낸다.
  같은 내용이면 스테이지했든 안 했든 키가 같아, 커밋 훅(스테이지됨)과 손 린트(스테이지 전)가 번갈아 돌아도 서로의 사실을 낡았다고 보지 않는다.
  다시 뽑을 글도 인덱스와 같은 파일은 블롭으로 읽는다(`_read_working_tree`).
- 판은 기반 모듈(`FRAMEWORK_MODULES`)의 import 를 따라가지 않는다.
- 규칙 모듈과 그것이 import 하는 모듈 · 뽑기가 읽는 표 · 이 파일 · 파이썬 판의 해시가 판이다(뽑는 법이 바뀌면 새 판 폴더) — 판 번호를 손으로 올리지 않는다.
  워크트리마다 Scripts 가 달라도 판 폴더가 나뉘어 섞이지 않는다. 하루 동안 쓰지 않은 판 폴더는 새 판을 지을 때 지운다.
- 캐시는 파생물이다. manifest 가 가리키는 옛 사실이 없으면 요약을 처음부터 다시 접고, 저장에 없는 사실은 소스에서 다시 뽑는다(정답은 늘 소스다).
"""

from __future__ import annotations

import collections
import contextlib
import functools
import hashlib
import json
import marshal
import os
import pickle
import shutil
import sqlite3
import sys
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable, Iterable, Mapping, Sequence

from common.config_file import read_json
from common.git import get_main_working_tree, read_blobs, run_git_bytes
from common.parallel import flat_map_in_processes
from common.project_constants import DIR_CACHE
from lint.lint_scope import read_bytes, read_index_keys, read_text, read_checkout_changes
from lint.module_imports import SCRIPTS_DIR, list_imported_module_files

CACHE_FOLDER = f"{DIR_CACHE}/Lint"   # 메인 작업 폴더 기준
# 판에 파일만 넣고 import 는 따라가지 않는 기반 모듈 — 범위 · 캐시 · git 을 다루고 뽑기(글 → 사실)는 부르지 않는다. 따라가면 기반이 쓰는 표 형식
# (`rule_tables.py`) · 프로세스 풀(`parallel.py`) 한 줄에도 색인 규칙의 판이 모두 바뀌어 그 커밋이 저장소 전체를 다시 뽑는다.
FRAMEWORK_MODULES = frozenset({"lint.index_cache", "lint.lint_rule", "lint.lint_scope", "common.git"})
STALE_VERSION_SECONDS = 24 * 3600  # 쓰지 않은 판 폴더 · 남의 manifest 를 지우기까지
FACTS_FILE = "facts.sqlite"
MANIFEST_PREFIX = "manifest-"
MANIFEST_SUFFIX = ".marshal"      # marshal 형식은 파이썬 판마다 다를 수 있다. 읽지 못하면 깨진 manifest 로 보고 다시 짓는다(캐시는 파생물)
MANIFEST_ERRORS = (OSError, ValueError, EOFError, TypeError, KeyError)


@functools.cache
def get_cache_root(project_root: Path) -> Path:
    """사실 캐시 뿌리 — 메인 작업 폴더의 `build/Cache/Lint`. 워크트리들이 함께 쓴다(사실의 열쇠가 내용이라 겹쳐 써도 어긋나지 않는다)."""
    return get_main_working_tree(project_root) / CACHE_FOLDER


@functools.cache
def _get_manifest_name(project_root: Path) -> str:
    """이 작업 폴더의 manifest 파일 이름. 워크트리마다 다르다(Windows 경로라 대소문자를 접는다)."""
    return f"{MANIFEST_PREFIX}{hashlib.sha1(str(project_root.resolve()).lower().encode('utf-8')).hexdigest()[:12]}{MANIFEST_SUFFIX}"


def _is_manifest_file(file_name: str) -> bool:
    return file_name.startswith(MANIFEST_PREFIX) and file_name.endswith(MANIFEST_SUFFIX)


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
    """`lint_scope.read_text` 와 같은 글(UTF-8, 줄 끝은 LF). `errors="strict"` 에서 UTF-8 이 아니면 None."""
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
    """
    if not list_relative:
        return {}
    set_converted = _list_converted_files(project_root, list_relative)
    map_blob = read_blobs(project_root, [f":{path}" for path in list_relative if path not in set_converted])
    return {spec[1:]: data for spec, data in map_blob.items() if data is not None}


def _read_working_tree(project_root: Path, list_relative: list[str], errors: str) -> dict[str, str | None]:
    """작업 트리 글 — 인덱스와 같은 파일은 블롭(`read_index_blobs`)으로, 바뀐 · 새 파일만 연다. 못 읽는 파일은 None(규칙이 저장소를 걸을 때처럼 건너뛴다)."""
    set_dirty = get_dirty_files(project_root)
    map_data = read_index_blobs(project_root, [relative for relative in list_relative if relative not in set_dirty])
    return {relative: decode_text(map_data[relative], errors) if relative in map_data else read_text(project_root / relative, errors) for relative in list_relative}


@functools.cache
def digest_file(path: Path) -> bytes:
    """
    파일 바이트의 sha1. 판(`compute_version` · `LintRule.result_version`)은 규칙마다 따로 내는데 import 닫힘이 거의 겹쳐, 커밋 훅 하나가 같은 모듈 파일
    수십 개를 색인 수만큼 다시 읽고 해시했다(색인 하나에 약 80 ms). 한 번의 린트는 프로세스 하나라 파일마다 한 번이면 된다.
    """
    return hashlib.sha1(path.read_bytes()).digest()


def compute_version(list_version_file: Iterable[str]) -> str:
    """뽑는 법을 정하는 파일들의 해시 — Scripts 의 모듈은 그것이 import 하는 모듈까지 넣는다(도우미 모듈이 바뀌어도 다시 뽑는다)."""
    return _compute_version(tuple(str(file) for file in list_version_file))


@functools.cache
def _compute_version(list_version_file: tuple[str, ...]) -> str:
    set_path: set[Path] = {Path(__file__).resolve()}
    for file in list_version_file:
        path = Path(file).resolve()
        if path.suffix == ".py" and SCRIPTS_DIR in path.parents:
            module_name = path.relative_to(SCRIPTS_DIR).with_suffix("").as_posix().replace("/", ".")
            set_path.update(SCRIPTS_DIR.parent / relative for relative in list_imported_module_files(module_name, FRAMEWORK_MODULES))
        else:
            set_path.add(path)
    digest = hashlib.sha1(sys.version.encode("utf-8"))   # 구문 오류의 글 · marshal 꼴이 파이썬 판을 따른다
    for path in sorted(set_path):
        digest.update(digest_file(path))
    return digest.hexdigest()


def _hash_token(token: str) -> int:
    """요약 토큰 하나의 64 비트 해시. 내장 `hash` 는 프로세스마다 다르다."""
    return int.from_bytes(hashlib.blake2b(token.encode("utf-8"), digest_size=8).digest(), "little")


DIGEST_MASK = (1 << 64) - 1


@dataclass
class Facts:
    map_fact: dict[str, Any]                    # 물은 경로(`want`)의 사실, `listRelative` 순
    summary: collections.Counter[str]          # `contribute` 토큰의 수(0 은 없다)
    # 요약에 있는 토큰의 지문(토큰 해시의 합) — 토큰이 생기거나 없어질 때만 바뀌고 수가 바뀌는 것은 담지 않는다. 토큰이 있는지만 보는 판정을 기억하는 열쇠다
    # (`remember_result`). 토큰의 수를 보는 판정의 열쇠로는 쓰지 못한다.
    digest: int = 0


class CacheBrokenError(Exception):
    """manifest 의 요약에서 뺄 옛 사실이 저장에 없다 — 요약을 처음부터 다시 접는다."""


class FactsStore:
    """
    (경로, 내용 키) → 사실(JSON 글)의 sqlite 파일 하나. 워크트리 여럿의 린트가 함께 읽고 쓴다: WAL 이라 쓰는 중에도 읽고, 다른 프로세스가 쓰는 중이면 기다리지 않고
    쓰기를 건너뛴다(새 판만 기다린다). 건너뛴 사실은 이 프로세스의 다음 읽기 · 쓰기가 쓴다. 읽지 못하는 것은 없는 것으로 답한다 — 부른 쪽이 소스에서 다시 뽑는다.
    연결은 부를 때마다 닫는다(Windows 에서 연 파일은 판 폴더를 지우지 못하게 한다).
    shortcut: 한 판 안에서 지난 내용의 줄은 지우지 않는다. 판이 하루 넘게 살며 파일이 커져 느려지면 manifest 들이 가리키지 않는 줄을 지운다.
    """

    def __init__(self, path: Path) -> None:
        self.path = path
        self.map_unsaved: dict[tuple[str, str], str] = {}

    def read(self, list_row: Sequence[tuple[str, str]]) -> dict[str, Any]:
        """(경로, 내용 키)마다의 사실, 경로 → 사실. 없는 줄은 빠진다."""
        map_fact = {row[0]: json.loads(self.map_unsaved[row]) for row in list_row if row in self.map_unsaved}
        list_saved = [row for row in list_row if row not in self.map_unsaved]
        if list_saved and self.path.is_file():
            try:
                with contextlib.closing(sqlite3.connect(self.path)) as connection:
                    connection.text_factory = bytes   # 상한 글을 sqlite3 가 OperationalError(잠김과 같은 형식)로 내지 않게 한다
                    for row in list_saved:
                        found = connection.execute("SELECT fact FROM fact WHERE path = ? AND key = ?", row).fetchone()
                        if found is not None:
                            map_fact[row[0]] = json.loads(found[0])   # sqlite 는 본문 체크섬이 없어 상한 줄도 오류 없이 준다
            except sqlite3.OperationalError:
                pass   # 잠겼거나 아직 표가 없다
            except (sqlite3.DatabaseError, ValueError, TypeError):   # TypeError: 상한 줄이 글 대신 NULL · 수를 준다
                self._remove()
        return map_fact

    def write(self, map_row: Mapping[tuple[str, str], Any], *, wait_for_lock: bool = False) -> bool:
        """
        사실을 더한다. 다른 프로세스가 쓰는 중이라 건너뛰었으면 거짓. @p wait_for_lock 은 sqlite3 의 기본 시한만큼 기다린다 — 저장소 전체를 뽑은 결과를
        버리면 다음 실행이 다시 뽑는다.
        """
        self.map_unsaved.update((row, json.dumps(fact, ensure_ascii=False, separators=(",", ":"))) for row, fact in map_row.items())
        if not self.map_unsaved:
            return True
        self.path.parent.mkdir(parents=True, exist_ok=True)
        try:
            with contextlib.closing(sqlite3.connect(self.path, **({} if wait_for_lock else {"timeout": 0}))) as connection:
                connection.execute("PRAGMA journal_mode = WAL")
                connection.execute("PRAGMA synchronous = NORMAL")   # WAL 에서는 정전에도 깨지지 않고 마지막 쓰기만 잃는다
                connection.execute("CREATE TABLE IF NOT EXISTS fact(path TEXT, key TEXT, fact TEXT, PRIMARY KEY(path, key))")
                with connection:
                    connection.executemany("INSERT OR IGNORE INTO fact VALUES(?, ?, ?)", ((path, key, text) for (path, key), text in self.map_unsaved.items()))
        except sqlite3.OperationalError:
            return False
        except sqlite3.DatabaseError:
            self._remove()
            return False
        self.map_unsaved.clear()
        return True

    def _remove(self) -> None:
        """깨진 파일을 지운다. 옛 WAL 이 남으면 새 파일에 되감기므로 함께 지운다."""
        for suffix in ("-wal", "-shm", ""):
            with contextlib.suppress(OSError):   # 다른 프로세스가 열고 있다
                os.unlink(f"{self.path}{suffix}")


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
    """`_write_bytes` 에 내용의 sha1 을 앞에 붙인다. marshal · pickle 은 체크섬이 없어 상한 글도 풀리고, 틀린 답이 되거나 읽은 뒤의 해석에서 예외가 난다."""
    return _write_bytes(path, hashlib.sha1(data).digest() + data)


def _read_checked(path: Path) -> bytes:
    """`_write_checked` 가 쓴 내용. 상했으면 ValueError."""
    stored = path.read_bytes()
    size = hashlib.sha1().digest_size
    if hashlib.sha1(stored[size:]).digest() != stored[:size]:
        raise ValueError(f"상한 캐시 파일: {path}")
    return stored[size:]


def _list_manifests(folder: Path) -> list[os.DirEntry]:
    """판 폴더의 manifest 들, 최근에 쓴 것부터. 훑는 사이 지워진 파일은 빠진다."""
    list_entry: list[tuple[float, os.DirEntry]] = []
    for entry in os.scandir(folder):
        if _is_manifest_file(entry.name):
            try:
                list_entry.append((entry.stat().st_mtime, entry))
            except OSError:
                pass
    return [entry for _, entry in sorted(list_entry, key=lambda pair: pair[0], reverse=True)]


@dataclass
class _Manifest:
    """한 작업 폴더의 트리(경로 → 내용 키)와 그 사실을 접은 요약."""

    map_key: dict[str, str] = field(default_factory=dict)
    summary: collections.Counter[str] = field(default_factory=collections.Counter)
    digest: int = 0

    def add_tokens(self, list_new: Iterable[Iterable[str]], list_old: Iterable[Iterable[str]]) -> None:
        """새 토큰 묶음들과 옛 토큰 묶음들의 차이만 요약에 반영한다 — 파일을 고쳐도 토큰은 대부분 그대로다."""
        added: collections.Counter[str] = collections.Counter()
        removed: collections.Counter[str] = collections.Counter()
        for tokens in list_new:
            added.update(tokens)
        for tokens in list_old:
            removed.update(tokens)
        for token in added.keys() | removed.keys():
            before = self.summary.get(token, 0)
            after = before + added.get(token, 0) - removed.get(token, 0)
            if after < 0:   # 같은 (경로, 키)를 다시 뽑은 사실이 요약에 접은 것과 다를 때만 — 틀린 수를 남기지 않고 처음부터 접는다
                raise CacheBrokenError(token)
            if (before == 0) != (after == 0):
                self.digest = (self.digest + (_hash_token(token) if after else -_hash_token(token))) & DIGEST_MASK
            if after:
                self.summary[token] = after
            elif before:
                del self.summary[token]


def _read_manifest(folder: Path, own_name: str) -> _Manifest | None:
    """제 manifest. 없거나 깨졌으면 가장 최근의 다른 manifest(새 워크트리), 그것도 없으면 None."""
    list_path = [folder / own_name]
    if not (folder / own_name).is_file() and folder.is_dir():
        list_path += [Path(entry.path) for entry in _list_manifests(folder) if entry.name != own_name]
    for path in list_path:
        try:
            document = marshal.loads(_read_checked(path))
            return _Manifest(document["keys"], collections.Counter(document["summary"]), document["digest"])
        except MANIFEST_ERRORS:
            continue
    return None


def _remove_stale_versions(store: Path, current: str) -> None:
    """이름 폴더에서 오래 쓰지 않은 다른 판 폴더를 지운다."""
    limit = time.time() - STALE_VERSION_SECONDS
    for entry in os.scandir(store):
        if entry.is_dir() and entry.name != current:
            list_manifest = _list_manifests(Path(entry.path))
            if (list_manifest[0].stat().st_mtime if list_manifest else entry.stat().st_mtime) < limit:   # manifest 가 없으면 지금 짓는 중일 수 있다
                shutil.rmtree(entry.path, ignore_errors=True)


def _extract_job(extract: Callable[[str, str], Any], item: tuple[str, str]) -> list[tuple[str, Any]]:
    """풀의 자식이 도는 일 하나(피클하려고 모듈 최상위에 둔다)."""
    return [(item[0], extract(*item))]


def open_facts(project_root: Path, name: str, list_version_file: Sequence[str], list_relative: Iterable[str], extract: Callable[[str, str], Any], *,
              errors: str = "strict", map_key: dict[str, str] | None = None,
              read_texts: Callable[[list[str]], dict[str, str | None]] | None = None,
              want: Iterable[str] = (),
              contribute: Callable[[str, Any], Iterable[str]] | None = None,
              in_processes: bool = False) -> Facts:
    """
    `listRelative` 의 파일마다 `extract(경로, 글)` 의 결과(JSON 으로 쓸 수 있는 값)를 색인하고, `want` 의 사실과 요약을 돌려준다. 못 읽은 파일은 빠진다.

    - `list_version_file`: 뽑는 법을 정하는 파일(부르는 규칙 모듈 `__file__`, 뽑기가 읽는 표) — 하나라도 바뀌면 다시 뽑는다.
    - 기본은 작업 트리 내용이고, 인덱스 내용을 보려면 `mapKey` · `read_texts` 를 함께 넘긴다.
    - `want`: 사실을 돌려받을 경로(그 줄만 읽는다). 저장소 전체가 필요한 판정은 요약(`contribute`)으로 낸다.
    - `contribute(경로, 사실)`: 요약에 더할 토큰 — 판정이 이것만으로 나면 사실을 읽지 않는다.
    - `in_processes`: 저장소 전체를 뽑을 때(판이 바뀐 첫 실행) 프로세스로 나눈다. @p extract 가 모듈 최상위 함수일 때만 준다(피클한다). 바뀐 파일 500 개는 이 프로세스에서
      뽑는 1 초보다 풀을 띄우고 기다리는 3 초가 길어 나누지 않는다.
    """
    list_relative = list(list_relative)
    if map_key is None:
        map_key = {relative: key for relative in list_relative if (key := get_working_tree_key(project_root, relative)) is not None}
    if read_texts is None:
        read_texts = functools.partial(_read_working_tree, project_root, errors=errors)
    version = compute_version(list_version_file)
    folder = get_cache_root(project_root) / name / version
    manifest_name = _get_manifest_name(project_root)
    store = get_facts_store(folder / FACTS_FILE)
    manifest = _read_manifest(folder, manifest_name)
    is_new_version = manifest is None
    manifest = manifest or _Manifest()

    map_current = {relative: map_key[relative] for relative in list_relative if relative in map_key}
    set_want = set(want)
    list_needed = [path for path, key in map_current.items() if path in set_want or manifest.map_key.get(path) != key]
    map_fact, map_extracted = _collect_facts(store, map_current, list_needed, extract, read_texts, in_processes and is_new_version)
    if contribute is not None:
        map_old = {path: key for path, key in manifest.map_key.items() if map_current.get(path) != key}
        try:
            map_old_fact = store.read(list(map_old.items()))
            if len(map_old_fact) != len(map_old):
                raise CacheBrokenError(name)
            manifest.add_tokens((contribute(path, map_fact[path]) for path in map_fact if manifest.map_key.get(path) != map_current[path]),
                                (contribute(path, fact) for path, fact in map_old_fact.items()))
        except CacheBrokenError:
            map_fact, map_more = _collect_facts(store, map_current, list(map_current), extract, read_texts, in_processes, map_fact)
            map_extracted.update(map_more)
            manifest = _Manifest()
            manifest.add_tokens((contribute(path, fact) for path, fact in map_fact.items()), ())

    # 사실을 먼저 쓴다. 사실을 못 썼으면 manifest 도 두고 다음 실행이 같은 차이를 다시 낸다 — 앞서가면 다음 실행이 뺄 옛 사실을 찾지 못한다.
    if store.write({(path, map_current[path]): fact for path, fact in map_extracted.items()}, wait_for_lock=is_new_version) and map_current != manifest.map_key:
        folder.mkdir(parents=True, exist_ok=True)
        document = {"keys": map_current, "summary": dict(manifest.summary), "digest": manifest.digest}
        if _write_checked(folder / manifest_name, marshal.dumps(document)):
            _remove_old_siblings(folder / manifest_name, MANIFEST_PREFIX)
        if is_new_version:
            _remove_stale_versions(folder.parent, version)
    return Facts({path: map_fact[path] for path in list_relative if path in set_want and path in map_fact}, manifest.summary, manifest.digest)


def _collect_facts(store: FactsStore, map_current: dict[str, str], list_path: list[str], extract: Callable[[str, str], Any],
                   read_texts: Callable[[list[str]], dict[str, str | None]], in_processes: bool, map_known: Mapping[str, Any] | None = None) -> tuple[dict[str, Any], dict[str, Any]]:
    """
    @p list_path 의 (사실, 그 가운데 소스에서 새로 뽑은 것). 저장(다른 워크트리가 뽑은 것 포함)에 없는 것만 뽑는다. 못 읽은 파일은 @p map_current 에서 뺀다.
    """
    map_fact = dict(map_known or {})
    map_fact.update(store.read([(path, map_current[path]) for path in list_path if path not in map_fact]))
    list_missing = [path for path in list_path if path not in map_fact]
    if not list_missing:
        return map_fact, {}
    map_text = read_texts(list_missing)
    list_item = [(path, text) for path in list_missing if (text := map_text.get(path)) is not None]
    map_extracted = dict(flat_map_in_processes(functools.partial(_extract_job, extract), list_item, worker_count=None if in_processes else 1))
    for path in list_missing:
        if path not in map_extracted:
            del map_current[path]
    map_fact.update(map_extracted)
    return map_fact, map_extracted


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


def _remove_old_siblings(own_path: Path, prefix: str = "") -> None:
    """@p own_path 와 같은 폴더에서 이름이 @p prefix 로 시작하고 하루 동안 쓰지 않은 다른 파일을 지운다. 아직 쓰는 것을 지워도 한 번 다시 낼 뿐이다."""
    limit = time.time() - STALE_VERSION_SECONDS
    for entry in os.scandir(own_path.parent):
        try:
            if entry.name != own_path.name and entry.name.startswith(prefix) and entry.stat().st_mtime < limit:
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
    path = get_cache_root(project_root) / REMEMBERED_FOLDER / f"{name}-{_get_manifest_name(project_root).removesuffix(MANIFEST_SUFFIX)}.json"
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
    `common.result_cache.ResultCache`(키마다 파일)와 따로 둔 까닭: 결과 약 3 만 4 천 개를 하나씩 열면 한 번에 약 4 ms 라 얻은 시간을 되잃는다.
    """

    def __init__(self, project_root: Path, name: str, version: str) -> None:
        self.path = get_cache_root(project_root) / name / f"{version}{RESULT_SUFFIX}"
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
