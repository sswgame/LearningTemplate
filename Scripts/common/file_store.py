"""
Scripts/common/file_store.py

파일에 남기는 것 — 내용 지문, 여러 프로세스가 함께 고치는 파일의 잠금과 원자 교체, 통과한 검사 결과의 캐시, 빌드 지문 생성기의 파일 지문 캐시.
"""

from __future__ import annotations

import contextlib
import hashlib
import json
import os
import re
import stat
import sys
import tempfile
import threading
import types
from collections.abc import Sequence
from pathlib import Path
from typing import IO, Callable, Iterable, Iterator

from common.run_process import wait_until
from common.config_file import read_json
from common.host_platform import is_windows_host


# ------------------------------------------------------------------------------
# 파일 내용 SHA-256 한 곳 — 내려받은 도구 검증(`tool_download`) · 결과 캐시 키(`file_store` · `tidy`) · 결정성 비교(`scenario_bisect`)가 함께 쓴다.
# ------------------------------------------------------------------------------
def file_sha256(path: Path) -> str:
    """파일 내용의 SHA-256 을 소문자 16진수 64 자로 돌려준다(큰 파일도 조각으로 읽는다)."""
    with path.open("rb") as handle:
        return hashlib.file_digest(handle, "sha256").hexdigest()


# ------------------------------------------------------------------------------
# 여러 프로세스가 함께 갱신하는 파일(빌드 폴더마다 도는 생성기가 같은 저장소 파일을 고친다)의 읽기-고치기-쓰기 한 벌.
#
# - 잠금: 갱신 전체(읽기 → 합치기 → 쓰기)를 프로세스 사이 배타 잠금 하나로 묶는다. 잠금 파일은 OS 임시 폴더에 대상 경로 해시의 앞 두 자리로 둔다 —
#   저장소를 더럽히지 않고, 같은 대상이면 어느 빌드 폴더에서 불러도 같은 잠금이다. Windows 는 `msvcrt.locking`, 그 밖은 `fcntl.flock` 이다.
#   잠금 파일은 지우지 않는다(지우면 기다리던 쪽과 새로 온 쪽이 다른 파일을 잠근다). 그래서 대상마다 두지 않고 256 개로 묶는다 — 테스트가 임시 경로를
#   쓸 때마다 새 파일이 생겨 31 만 개가 쌓였다. 묶음이 같은 두 대상을 겹쳐 잠그면 자기를 기다리므로, 잠금 안에서 다른 잠금을 잡지 않는다.
# - 원자 교체: 같은 폴더의 임시 파일에 다 쓴 뒤 `os.replace` 로 바꾼다. 읽는 쪽(린트 · `move-asset`)은 반쯤 쓴 파일을 보지 않는다.
#
# 언리얼 UBT 가 공유 매니페스트를 뮤텍스로 감싸고 임시 파일 → 이름 바꾸기로 쓰는 것과 같은 자리다(기억에 의존한 비교).
# ------------------------------------------------------------------------------
LOCK_TIMEOUT_SECONDS = 300.0
NEW_FILE_MODE = 0o644   # 새 파일의 권한 — open() 의 0666 에 흔한 umask 022 를 뺀 값(umask 를 읽으려면 바꿔야 해서 스레드에 안전하지 않다)
REPLACE_TIMEOUT_SECONDS = 10.0  # Windows 는 대상을 연 프로세스(잠금 없이 읽는 쪽 · 백신 · 색인기)가 있으면 이름 바꾸기를 막는다 — 곧 풀리는 공유 위반이다


@contextlib.contextmanager
def lock_shared_file(path: Path) -> Iterator[None]:
    """@p path 의 갱신 잠금을 쥔다. 다른 프로세스가 쥐고 있으면 풀릴 때까지 기다리고, `LOCK_TIMEOUT_SECONDS` 를 넘으면 오류로 멈춘다(잠금을 건너뛰지 않는다)."""
    key = hashlib.sha1(str(Path(path).resolve()).lower().encode("utf-8")).hexdigest()[:2]
    lock_path = Path(tempfile.gettempdir()) / f"sw-shared-{key}.lock"
    with open(lock_path, "a+b") as lock_file:
        if not wait_until(lambda: try_lock_file(lock_file), LOCK_TIMEOUT_SECONDS):
            raise TimeoutError(f"{path}: could not take the update lock {lock_path} within {LOCK_TIMEOUT_SECONDS:.0f} s")
        try:
            yield
        finally:
            unlock_file(lock_file)


def try_lock_file(lock_file: IO[bytes]) -> bool:
    """열린 잠금 파일의 첫 바이트를 배타로 잠근다. 다른 프로세스가 쥐고 있으면 False."""
    if is_windows_host():
        import msvcrt
        lock_file.seek(0)
        try:
            msvcrt.locking(lock_file.fileno(), msvcrt.LK_NBLCK, 1)
            return True
        except OSError:
            return False
    import fcntl
    try:
        fcntl.flock(lock_file.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        return True
    except OSError:
        return False


def unlock_file(lock_file: IO[bytes]) -> None:
    if is_windows_host():
        import msvcrt
        lock_file.seek(0)
        msvcrt.locking(lock_file.fileno(), msvcrt.LK_UNLCK, 1)
        return
    import fcntl
    fcntl.flock(lock_file.fileno(), fcntl.LOCK_UN)


def replace_text_atomically(path: Path, text: str, newline: str | None = "\n") -> None:
    """@p text 를 UTF-8 로 원자 교체한다(`replace_bytes_atomically`). 줄 끝은 @p newline(기본 LF, None 은 플랫폼 줄 끝)이다."""
    replace_bytes_atomically(path, (text if newline in ("", "\n") else text.replace("\n", newline or os.linesep)).encode("utf-8"))


def replace_bytes_atomically(path: Path, data: bytes) -> None:
    """
    @p data 를 같은 폴더의 임시 파일에 다 쓰고 @p path 로 바꾼다(반쯤 쓴 파일이 보이지 않는다).
    mkstemp 의 임시 파일은 0600 이라 이름만 바꾸면 원본의 권한(실행 비트 · 남이 읽기)을 잃는다. 원본이 있으면 그 권한을, 없으면 0644 를 준다.
    """
    path = Path(path)
    descriptor, temporary_name = tempfile.mkstemp(prefix=f".{path.name}.", suffix=".tmp", dir=path.parent)
    try:
        with os.fdopen(descriptor, "wb") as file:
            file.write(data)
        try:
            mode = stat.S_IMODE(path.stat().st_mode)
        except FileNotFoundError:
            mode = NEW_FILE_MODE
        os.chmod(temporary_name, mode)
        _replace_when_released(temporary_name, path)
    except BaseException:
        with contextlib.suppress(OSError):
            os.remove(temporary_name)
        raise


def _replace_when_released(source: str, target: Path) -> None:
    """`os.replace` 를 하되, Windows 의 공유 위반(PermissionError)은 대상을 연 쪽이 닫을 때까지 `REPLACE_TIMEOUT_SECONDS` 안에서 다시 한다.
    시한을 넘으면 그 오류를 그대로 낸다(쓰기를 건너뛰지 않는다). 언리얼 `IFileManager::Move` 도 공유 위반을 재시도한다."""
    def try_replace() -> bool:
        try:
            os.replace(source, target)
            return True
        except PermissionError:
            if is_windows_host() is False:
                raise
            return False

    if not wait_until(try_replace, REPLACE_TIMEOUT_SECONDS):
        os.replace(source, target)   # 시한을 넘겼다 — 마지막 시도의 오류를 그대로 낸다


def update_shared_text_file(path: Path, update: Callable[[str], str]) -> bool:
    """
    잠금 안에서 @p path 를 읽어 @p update(지금 글) 로 새 글을 만들고, 바뀌었을 때만 원자 교체로 쓴다. 썼으면 True. 파일이 없으면 지금 글은 빈 글이고 새로 만든다.
    다른 프로세스의 갱신 사이에 읽고 쓰므로 서로 다른 칸을 고친 둘이 서로의 갱신을 잃지 않는다.
    """
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with lock_shared_file(path):
        current = path.read_text(encoding="utf-8") if path.is_file() else ""
        updated = update(current)
        if updated == current:
            return False
        replace_text_atomically(path, updated)
        return True


# ------------------------------------------------------------------------------
# 통과한 검사 결과의 캐시(ccache 꼴). `tidy` · `shader-syntax-check` 가 함께 쓴다. 캐시 폴더는 본 트리 `build/Cache/` 아래라 워크트리도 같은 캐시를 읽는다.
#
# 키 재료의 경로는 자리표시자로 바꿔 둔다(이 트리, 워크트리도 본 트리 것을 쓰는 build · Tools, 부르는 쪽이 더한 임시 폴더). 그래서 같은 내용의 두 트리는 같은 키를 낸다.
# 항목은 두 꼴이다.
# - 출력(`read` · `write`): 키가 입력 전체를 담는다(tidy 는 포함 닫힘을 미리 훑어 키에 넣는다). 통과한 TU 의 출력 글을 둔다.
# - 의존 목록(`is_passed` · `record_passed`): 키는 도구 · 명령만 담고, 컴파일러가 낸 "읽은 파일" 목록과 그 내용 해시를 항목에 둔다(ccache depend 모드 ·
#   ninja deps). 목록의 파일이 모두 같은 내용이면 적중이다. 같은 명령에 내용이 다른 트리 몇 개가 번갈아 와도 맞도록 목록을 `MANIFEST_ENTRY_LIMIT` 개까지 둔다.
#   여러 항목이 같이 읽는 파일 묶음(PCH 헤더 수백 개)은 내용 주소 묶음 파일 하나에 두고 항목은 그 해시만 적는다(`SET_ENTRY_NAME`). 묶음은 한 실행에서 한 번만 대조한다.
# 통과만 적는다. 진 것은 고친 뒤 늘 다시 돌아야 한다. 정리는 `clean-dev-caches` 가 맡는다(`Config/Dev/DevConfig.json:_cacheEviction`).
# shortcut: 의존 목록은 읽은 파일만 담아, 앞 포함 폴더에 같은 이름 헤더가 새로 생겨 찾는 자리가 바뀌는 경우는 못 본다. 그 꼴의 거짓 통과가 나오면 포함 폴더 목록을 키에 넣는다.
# ------------------------------------------------------------------------------
#: 명령 하나에 둘 의존 목록 수. 본 트리와 워크트리 몇 개가 같은 명령을 서로 다른 내용으로 번갈아 돌린다.
MANIFEST_ENTRY_LIMIT = 4
TREE_PLACEHOLDER = "<SW_TREE>"
MAIN_PLACEHOLDER = "<SW_MAIN>"
#: 의존 목록에서 묶음 파일(`<해시>.set.json`)을 가리키는 칸의 이름 자리. 값은 묶음 해시다.
SET_ENTRY_NAME = "<SW_SET>"


def _root_pattern(root: Path) -> str:
    """@p root 를 대소문자 · 구분자(`/` · `\\`)를 가리지 않고 찾는 꼴. 뒤가 구분자 · 따옴표 · 공백 · 끝일 때만 맞아 `…/tree2` 의 앞머리는 `…/tree` 가 아니다."""
    return r"[/\\]".join(map(re.escape, root.as_posix().rstrip("/").split("/"))) + r'(?=[/\\"\s]|$)'


def make_path_alternative(list_relative: Sequence[str]) -> str:
    """저장소 기준 `/` 경로들 가운데 하나가 통째로(폴더면 그 아래 포함) 여기서 시작하는지 보는 앞보기 꼴. 구분자는 `/` · `\\` 둘 다다."""
    return "(?=(?:" + "|".join(r"[/\\]".join(map(re.escape, relative.split("/"))) for relative in list_relative) + r")(?![\w.-]))"


def to_cache_key(path: str) -> str:
    return os.path.normcase(os.path.normpath(path))


class ResultCache:
    """@p cache_dir 아래의 결과 캐시. 파일 해시는 한 실행 안에서 경로마다 한 번만 잰다(검사 도중 입력이 바뀌지 않는다고 본다)."""

    def __init__(self, cache_dir: Path, tree_root: Path, main_root: Path) -> None:
        self.cache_dir = cache_dir
        self._tree_root = tree_root
        self._main_root = main_root
        self._map_root: dict[str, Path] = {}
        self._carried_pattern = ""   # 이 트리에 사본을 둔 본 트리 빌드 입력(`set_carried`)
        self._map_digest: dict[str, str | None] = {}
        self._map_current_set: dict[str, bool] = {}

    def set_root(self, placeholder: str, root: Path) -> None:
        """@p root(임시 작업 폴더 · 워크트리 가드 폴더처럼 실행마다 이름이 다른 곳)를 @p placeholder 로 바꿔 적는다. 트리 경로보다 먼저 바꾼다."""
        self._map_root[placeholder] = root

    def set_carried(self, list_relative: Sequence[str]) -> None:
        """@p list_relative(저장소 기준)는 본 트리 빌드 입력의 사본이 이 트리에 있는 곳이다(고정한 트리의 생성 헤더) — 본 트리 것과 같은 자리표시자로 적어 두 트리의 키가 같게 한다."""
        self._carried_pattern = make_path_alternative(list_relative) if list_relative else ""

    def to_placeholder(self, text: str) -> str:
        """경로를 자리표시자로 바꾼다. 더한 폴더, 본 트리의 build · Tools(워크트리도 본 트리 것을 쓴다), 이 트리 경로 차례다."""
        for placeholder, root in self._map_root.items():
            text = re.sub(_root_pattern(root), lambda _, p=placeholder: p, text, flags=re.IGNORECASE)
        text = re.sub(_root_pattern(self._main_root) + r"(?=[/\\](?:build|tools)(?:[/\\]|$))", lambda _: MAIN_PLACEHOLDER, text, flags=re.IGNORECASE)
        if self._carried_pattern:
            text = re.sub(_root_pattern(self._tree_root) + rf"(?=[/\\]{self._carried_pattern})", lambda _: MAIN_PLACEHOLDER, text, flags=re.IGNORECASE)
        return re.sub(_root_pattern(self._tree_root), lambda _: TREE_PLACEHOLDER, text, flags=re.IGNORECASE)

    def from_placeholder(self, text: str) -> str:
        text = text.replace(MAIN_PLACEHOLDER, str(self._main_root)).replace(TREE_PLACEHOLDER, str(self._tree_root))
        for placeholder, root in self._map_root.items():
            text = text.replace(placeholder, str(root))
        return text

    def make_key(self, *list_part: str) -> str:
        """키 재료(도구 판 · 명령 · 원본 경로 등)를 자리표시자 꼴로 바꿔 해시한다."""
        return hashlib.sha256(self.to_placeholder("\n".join(list_part)).encode("utf-8")).hexdigest()

    def digest(self, path: str) -> str | None:
        """파일 내용 해시. 없으면 None."""
        if path not in self._map_digest:
            try:
                self._map_digest[path] = file_sha256(Path(path))
            except OSError:
                self._map_digest[path] = None
        return self._map_digest[path]

    def _path(self, key: str, suffix: str) -> Path:
        return self.cache_dir / key[:2] / f"{key}{suffix}"

    def _write_text(self, path: Path, text: str) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        temporary = path.with_suffix(f".{os.getpid()}.{threading.get_ident()}.tmp")
        temporary.write_text(text, encoding="utf-8")
        os.replace(temporary, path)   # 두 실행 · 두 스레드가 같은 키를 써도 반쯤 쓴 파일을 읽지 않는다

    def read(self, key: str) -> str | None:
        """출력 항목. 없으면 None. 적중은 정리(`clean-dev-caches`)의 "마지막 사용" 시각을 올린다."""
        path = self._path(key, ".txt")
        if not path.is_file():
            return None
        os.utime(path)
        return self.from_placeholder(path.read_text(encoding="utf-8"))

    def write(self, key: str, output: str) -> None:
        self._write_text(self._path(key, ".txt"), self.to_placeholder(output))

    def is_passed(self, key: str) -> bool:
        """@p key 의 의존 목록 가운데 하나라도 파일이 모두 지금 내용과 같으면 참이다."""
        path = self._path(key, ".json")
        try:
            list_entry = read_json(path)
        except (OSError, ValueError):
            return False
        for list_file in list_entry:
            if all(self._is_current(name, file_digest) for name, file_digest in list_file):
                os.utime(path)
                return True
        return False

    def _is_current(self, name: str, file_digest: str) -> bool:
        if name != SET_ENTRY_NAME:
            return self.digest(self.from_placeholder(name)) == file_digest
        if file_digest not in self._map_current_set:
            path = self._path(file_digest, ".set.json")
            try:
                list_file = read_json(path)
            except (OSError, ValueError):
                list_file = None
            current = list_file is not None and all(self.digest(self.from_placeholder(name)) == digest for name, digest in list_file)
            if current:
                os.utime(path)   # 정리의 "마지막 사용" — 묶음을 쓰는 항목보다 먼저 지워지지 않게
            self._map_current_set[file_digest] = current
        return self._map_current_set[file_digest]

    def _make_file_list(self, list_dependency: Sequence[str]) -> list[list[str]] | None:
        """(자리표시자 경로, 내용 해시) 목록. 그새 사라진 파일이 있으면 None."""
        list_file: list[list[str]] = []
        for name in sorted({to_cache_key(path) for path in list_dependency}):
            file_digest = self.digest(name)
            if file_digest is None:
                return None
            list_file.append([self.to_placeholder(name), file_digest])
        return list_file

    def record_passed(self, key: str, list_dependency: Sequence[str], list_shared: Sequence[str] = ()) -> None:
        """통과한 실행이 읽은 파일 @p list_dependency 를 @p key 의 의존 목록 맨 앞에 더한다. 그새 사라진 파일이 있으면 적지 않는다.
        @p list_shared 는 다른 항목도 같이 읽는 파일(PCH 헤더)이라 묶음 파일 하나에 두고 해시만 적는다."""
        list_file = self._make_file_list(list_dependency)
        list_shared_file = self._make_file_list(list_shared) if list_shared else []
        if list_file is None or list_shared_file is None:
            return
        if list_shared_file:
            text = json.dumps(list_shared_file)
            set_key = hashlib.sha256(text.encode("utf-8")).hexdigest()
            if not self._path(set_key, ".set.json").is_file():
                self._write_text(self._path(set_key, ".set.json"), text)
            list_file.append([SET_ENTRY_NAME, set_key])
        path = self._path(key, ".json")
        with lock_shared_file(path):   # 여러 워크트리가 같은 키를 고친다. 잠금이 없으면 한쪽이 더한 목록을 다른 쪽이 덮어쓴다
            try:
                list_entry = read_json(path)
            except (OSError, ValueError):
                list_entry = []
            list_entry = [list_file, *(entry for entry in list_entry if entry != list_file)][:MANIFEST_ENTRY_LIMIT]
            self._write_text(path, json.dumps(list_entry))


# ------------------------------------------------------------------------------
# 파일 내용 지문의 캐시 — 빌드마다 도는 지문 생성기(`generators/build_steps.py` 의 쿠커 코드 지문 · 엔진 ABI 다이제스트)가 같이 쓴다.
#
# 그 생성기들은 헤더 하나만 바뀌어도 트리 전체(수천 파일)를 읽어 해시했다 — 고친 파일 수가 아니라 트리 크기에 비례하는 모양이다.
# 파일마다 (mtime, 크기) → 내용 SHA-1 을 빌드 트리의 JSON 에 두고, 둘 중 하나라도 다른 파일만 다시 읽는다. 지문에 넣을 것만 남기는 변환(`normalize`)을 줄 수 있다. 지문은 경로와 파일 SHA-1 을
# 차례로 넣은 SHA-1 이라 캐시가 있든 없든 같은 값이다. 내용은 줄 끝을 LF 로 맞춰 해시한다(체크아웃마다 다른 CRLF 가 지문을 바꾸지 않게).
# ------------------------------------------------------------------------------
def hash_digest_code(normalize: Callable[[bytes], bytes] | None) -> str:
    """
    캐시에 담는 지문을 정하는 코드의 해시 — 이 파일, 변환 @p normalize 를 정의한 파일, 변환이 이름으로 닿는 Scripts 의 함수 · 클래스 · 모듈 파일.
    손으로 올리는 판 번호는 변환만 고치고 올리기를 잊으면 옛 지문을 말없이 썼다. import 닫힘 전체(`repo_index.compute_version`)는 빌드마다 도는 생성기에
    0.1 ~ 0.4 초가 들어(2026-12-28 측정) 변환이 실제로 닿는 파일만 본다. 코드가 없는 변환(내장 함수 · partial)은 무엇이 바뀌었는지 알 수 없어 받지 않는다(AttributeError).
    """
    scripts_root = Path(__file__).resolve().parents[1]
    set_file = {Path(__file__).resolve()}
    list_pending: list[object] = []
    if normalize is not None:
        set_file.add(Path(normalize.__code__.co_filename).resolve())
        list_pending.append(normalize)
    set_seen: set[int] = set()
    while list_pending:
        item = list_pending.pop()
        if id(item) in set_seen:
            continue
        set_seen.add(id(item))
        module = item if isinstance(item, types.ModuleType) else sys.modules.get(getattr(item, "__module__", None) or "")
        file = getattr(module, "__file__", None)
        if file is None or scripts_root not in Path(file).resolve().parents:
            continue   # 표준 라이브러리 · 내장 · 값
        set_file.add(Path(file).resolve())
        code = getattr(item, "__code__", None)
        if code is not None:
            list_pending += [item.__globals__[name] for name in code.co_names if name in item.__globals__]
    digest = hashlib.sha1()
    for path in sorted(set_file):
        digest.update(path.read_bytes().replace(b"\r\n", b"\n"))
    return digest.hexdigest()


class FileDigestCache:
    """`cachePath`(빌드 트리 안 JSON)에 파일별 지문을 둔다. 지문을 정하는 코드가 다르거나 깨진 캐시는 비운 채 시작한다(캐시일 뿐 정본이 아니다)."""

    def __init__(self, cache_path: Path, normalize: Callable[[bytes], bytes] | None = None) -> None:
        self._cache_path = cache_path
        self._normalize = normalize
        self._version = hash_digest_code(normalize)
        self._map_entry: dict[str, list] = {}
        self._map_used: dict[str, list] = {}
        try:
            data = read_json(cache_path)
            if data.get("version") == self._version and isinstance(data.get("files"), dict):
                self._map_entry = data["files"]
        except (OSError, ValueError, AttributeError):
            pass

    def file_digest(self, absolute_path: Path, key: str) -> str:
        """파일 내용(줄 끝 LF)의 SHA-1. (mtime, 크기)가 캐시와 같으면 읽지 않는다."""
        status = os.stat(absolute_path)
        entry = self._map_entry.get(key)
        if entry is None or entry[0] != status.st_mtime_ns or entry[1] != status.st_size:
            content = absolute_path.read_bytes().replace(b"\r\n", b"\n")
            if self._normalize is not None:
                content = self._normalize(content)
            entry = [status.st_mtime_ns, status.st_size, hashlib.sha1(content).hexdigest()]
        self._map_used[key] = entry
        return entry[2]

    def tree_digest(self, repository_root: Path, list_relative_path: Iterable[str]) -> bytes:
        """경로(저장소 기준, 정렬된 순서 그대로)와 파일 지문을 차례로 넣은 SHA-1(바이트)."""
        digest = hashlib.sha1()
        for relative_path in list_relative_path:
            digest.update(relative_path.encode("utf-8"))
            digest.update(b"\0")
            digest.update(self.file_digest(repository_root / relative_path, relative_path).encode("ascii"))
            digest.update(b"\0")
        return digest.digest()

    def save(self) -> None:
        """이번에 본 파일만 남겨 쓴다(지운 파일의 줄이 쌓이지 않게). 바뀌지 않았으면 쓰지 않는다. 임시 파일을 옮겨 써 반쯤 쓴 캐시가 남지 않는다."""
        if self._map_used == self._map_entry:
            return
        self._cache_path.parent.mkdir(parents=True, exist_ok=True)
        temporary_path = self._cache_path.with_suffix(self._cache_path.suffix + ".tmp")
        temporary_path.write_text(json.dumps({"version": self._version, "files": self._map_used}), encoding="utf-8")
        os.replace(temporary_path, self._cache_path)
