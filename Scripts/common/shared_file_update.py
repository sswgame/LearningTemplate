"""
여러 프로세스가 함께 갱신하는 파일(빌드 폴더마다 도는 생성기가 같은 저장소 파일을 고친다)의 읽기-고치기-쓰기 한 벌.

- 잠금: 갱신 전체(읽기 → 합치기 → 쓰기)를 프로세스 사이 배타 잠금 하나로 묶는다. 잠금 파일은 OS 임시 폴더에 대상 경로의 해시로 둔다 —
  저장소를 더럽히지 않고, 같은 대상이면 어느 빌드 폴더에서 불러도 같은 잠금이다. Windows 는 `msvcrt.locking`, 그 밖은 `fcntl.flock` 이다.
- 원자 교체: 같은 폴더의 임시 파일에 다 쓴 뒤 `os.replace` 로 바꾼다. 읽는 쪽(린트 · `move-asset`)은 반쯤 쓴 파일을 보지 않는다.

언리얼 UBT 가 공유 매니페스트를 뮤텍스로 감싸고 임시 파일 → 이름 바꾸기로 쓰는 것과 같은 자리다(기억에 의존한 비교).
"""

from __future__ import annotations

import contextlib
import hashlib
import os
import stat
import tempfile
from pathlib import Path
from typing import IO, Callable, Iterator

from common.condition_wait import wait_until
from common.host_platform import is_windows_host

LOCK_TIMEOUT_SECONDS = 300.0
NEW_FILE_MODE = 0o644   # 새 파일의 권한 — open() 의 0666 에 흔한 umask 022 를 뺀 값(umask 를 읽으려면 바꿔야 해서 스레드에 안전하지 않다)
REPLACE_TIMEOUT_SECONDS = 10.0  # Windows 는 대상을 연 프로세스(잠금 없이 읽는 쪽 · 백신 · 색인기)가 있으면 이름 바꾸기를 막는다 — 곧 풀리는 공유 위반이다


@contextlib.contextmanager
def lock_shared_file(path: Path) -> Iterator[None]:
    """@p path 의 갱신 잠금을 쥔다. 다른 프로세스가 쥐고 있으면 풀릴 때까지 기다리고, `LOCK_TIMEOUT_SECONDS` 를 넘으면 오류로 멈춘다(잠금을 건너뛰지 않는다)."""
    key = hashlib.sha1(str(Path(path).resolve()).lower().encode("utf-8")).hexdigest()[:16]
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
    """
    @p text 를 같은 폴더의 임시 파일에 다 쓰고 @p path 로 바꾼다(반쯤 쓴 파일이 보이지 않는다). 줄 끝은 @p newline(기본 LF, None 은 플랫폼 줄 끝)이다.
    mkstemp 의 임시 파일은 0600 이라 이름만 바꾸면 원본의 권한(실행 비트 · 남이 읽기)을 잃는다. 원본이 있으면 그 권한을, 없으면 0644 를 준다.
    """
    path = Path(path)
    descriptor, temporary_name = tempfile.mkstemp(prefix=f".{path.name}.", suffix=".tmp", dir=path.parent)
    try:
        with os.fdopen(descriptor, "w", encoding="utf-8", newline=newline) as file:
            file.write(text)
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
