"""
Scripts/generators/guard_files.py

층 가드 파일 쓰기 — `module_layer_guards.py` · `editor_layer_guards.py` 가 막는 헤더와 같은 경로의 `#error` 파일을 `<빌드>/generated/sw` 아래에 맞춘다.
파일 수가 많아 CMake 대신 여기서 쓴다. 가드마다 목록 스탬프가 같으면 파일을 건드리지 않아 configure 가 스탬프만 읽는다.
"""

from __future__ import annotations

import hashlib
import shutil
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from common.host_platform import is_windows_host
from generators.generator_output import GeneratorError

WRITE_THREADS = 16   # 가드 파일 쓰기를 겹치는 수(6,000 개 표본: 1 스레드 1.1 ms/파일, 16 스레드 0.2 ms/파일)
WINDOWS_MAX_PATH = 260  # LongPathsEnabled 가 꺼진 Windows 의 컴파일러는 이보다 긴 include 후보를 못 열어 가드 파일을 건너뛴다(가드가 조용히 풀린다)
HEADER_TOKEN = "@HEADER@"   # 가드 파일 내용 안에서 헤더 경로가 들어갈 자리


def write_guard_files(guard_dir: Path, guard_name: str, list_header: list[str], content: str, stamp_dir: Path | None = None) -> None:
    """가드 하나의 파일을 맞춘다. 파일 내용은 @p content 이고, 안의 `HEADER_TOKEN` 은 그 헤더 경로가 된다. 폴더에 있는 파일과 대조해 바뀐 파일만 더하고 지운다.

    헤더 하나가 늘거나 옮겨질 때마다 그 폴더를 막는 가드 전부를 폴더째 지우고 다시 쓰면(가드 101 개 · 파일 5 만여 개) 재구성 46 초 중 31 초가
    이 생성기였다. 그래서 문구가 바뀌었거나 스탬프 · 폴더가 없을 때만 통째로 다시 쓴다.

    지울 파일은 스탬프에 적은 지난 목록(문구 해시, 수, 헤더 줄)으로 정하고 폴더를 훑지 않는다. 가드 파일 8 만여 개를 매번 훑으면 run-generators 가
    바뀐 것 없는 configure 에서 75 초, 헤더 하나를 더한 configure 에서 59 초였다. 목록과 폴더가 어긋나는 길은 쓰다 멈춘 실행뿐이다(이 함수 말고는 가드 폴더를
    쓰지 않는다). 그래서 폴더를 고치기 전에 스탬프부터 지운다. 쓰다 멈춘 폴더는 스탬프가 없어 다음 실행이 폴더째 다시 쓴다.
    """
    guard_root = guard_dir / guard_name
    stamp_path = (guard_dir if stamp_dir is None else stamp_dir) / f"{guard_name}.stamp"
    content_digest = hashlib.sha256(content.encode("utf-8")).hexdigest()
    set_current = set(list_header)
    set_previous: set[str] | None = None
    if stamp_path.is_file() and guard_root.is_dir():
        list_stamp_line = stamp_path.read_text(encoding="utf-8").splitlines()
        # 수가 줄 수와 다르면(옛 꼴 · 잘린 스탬프) 지난 목록을 모르는 것이다
        if len(list_stamp_line) >= 2 and list_stamp_line[0] == content_digest and list_stamp_line[1].isdigit() and int(list_stamp_line[1]) == len(list_stamp_line) - 2:
            set_previous = set(list_stamp_line[2:])
            if set_previous == set_current:
                return
        stamp_path.unlink()
    if set_previous is None:
        if guard_root.exists():
            shutil.rmtree(guard_root)
        guard_root.mkdir(parents=True)
        set_previous = set()
    if is_windows_host():
        list_long = [header for header in set_current if len(str(guard_root / header)) >= WINDOWS_MAX_PATH]
        if list_long:
            raise GeneratorError(guard_root, f"가드 파일 경로가 {WINDOWS_MAX_PATH} 자를 넘는다({len(list_long)} 개, 예: {guard_root / max(list_long, key=len)}) — "
                                 "컴파일러가 못 열어 가드가 풀린다. 빌드 폴더를 얕은 경로에 두거나 헤더 경로를 줄이세요")
    for header in set_previous - set_current:
        (guard_root / header).unlink(missing_ok=True)
    set_folder: set[Path] = set()
    list_new = sorted(set_current - set_previous)
    for header in list_new:
        folder = (guard_root / header).parent
        if folder not in set_folder:
            folder.mkdir(parents=True, exist_ok=True)
            set_folder.add(folder)
    # 처음 구성은 빌드 폴더마다 수천 개를 쓴다. Windows 의 파일 만들기는 대부분 대기라 스레드로 겹치면 파일당 1.1 ms 가 0.2 ms 가 된다(2026-12-15).
    with ThreadPoolExecutor(WRITE_THREADS) as pool:
        list(pool.map(lambda header: (guard_root / header).write_text(content.replace(HEADER_TOKEN, header), encoding="utf-8"), list_new))
    stamp_path.parent.mkdir(parents=True, exist_ok=True)
    list_sorted = sorted(set_current)
    stamp_path.write_text("\n".join([content_digest, str(len(list_sorted)), *list_sorted]) + "\n", encoding="utf-8")


def write_guard_set(guard_dir: Path, map_guard: dict[str, tuple[list[str], str]], stamp_dir: Path | None = None) -> None:
    """가드 묶음(가드 이름 → (막는 헤더, 파일 내용))을 쓰고, 규칙에서 빠진 가드 폴더 · 스탬프를 지운다.

    지우는 자리는 이름에 `/` 가 있는 가드의 부모 폴더(`EditorLayerGuards` 류)뿐이다. @p guard_dir(`generated/sw`) 바로 밑은 다른 생성물(config)과 함께 쓴다.
    스탬프는 @p stamp_dir 에 둔다(없으면 가드 옆). `generated/` 에는 컴파일되는 파일만 두려고 `intermediate/` 를 준다.
    """
    stamp_dir = guard_dir if stamp_dir is None else stamp_dir
    map_keep: dict[str, set[str]] = {}
    for guard_name, (list_header, content) in map_guard.items():
        write_guard_files(guard_dir, guard_name, list_header, content, stamp_dir)
        parent, _, child = guard_name.rpartition("/")
        if parent:
            map_keep.setdefault(parent, set()).add(child)
    for parent, set_keep in map_keep.items():
        for folder in {guard_dir / parent, stamp_dir / parent}:
            if not folder.is_dir():
                continue
            for path in folder.iterdir():
                name = path.name.removesuffix(".stamp") if path.is_file() and path.suffix == ".stamp" else path.name
                if name in set_keep or not (path.is_dir() or path.suffix == ".stamp"):
                    continue
                if path.is_dir():
                    shutil.rmtree(path)
                else:
                    path.unlink()
