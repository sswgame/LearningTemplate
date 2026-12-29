"""
Scripts/common/include_graph.py

컴파일 DB 와 include 관계 — tidy · clangd-db · 닿는 테스트 고르기가 쓰는 DB 읽기와 역 포함 표, 전이 include 닫힘.
"""

from __future__ import annotations

import contextlib
import hashlib
import heapq
import json
import os
import re
import threading
import time
from collections.abc import Iterator, Mapping, Sequence
from pathlib import Path

from common.config_file import read_json
from common.git import find_merge_base, list_changed_files, run_git
from common.host_platform import is_windows_host, list_platform_folders
from common.project_constants import DIR_BUILD, DIR_CACHE, PUSHED_BASE
from common.file_store import file_sha256, make_path_alternative, replace_text_atomically, to_cache_key
from common.project_paths import SOURCE_FOLDER, SOURCE_ROOT, TEST_FOLDER


# ------------------------------------------------------------------------------
# 본 트리 컴파일 DB(`build/<프리셋>/compile_commands.json`)를 읽기만 하는 `tidy` · `clangd-db` 가 쓰는 것(DB 읽기, 유니티 묶음 펼치기, 명령 고쳐 쓰기, 바뀐 C++ 파일, 건너뛴 파일 판정, 낮은 우선순위)과
# 닿는 테스트 고르기(`changed_tests` · `merge-branch`)도 함께 쓰는 역 포함 표.
# ------------------------------------------------------------------------------
#: 컴파일 DB 를 뜬 호스트의 플랫폼 폴더 — 나머지 플랫폼 폴더의 파일은 이 DB 에 없는 것이 맞다.
HOST_PLATFORM_FOLDER = "Windows"
#: 빌드가 컴파일하는 C++ 폴더. 테스트 TU(`Test/Unit/…`)도 모듈 대상(`<모듈>_layerN_objects`)에 들어 함께 컴파일되므로 역 포함 표(`make_include_index`)는 둘 다 본다.
BUILT_CXX_FOLDERS = (SOURCE_FOLDER, TEST_FOLDER)
#: 컴파일하지 않고 리플렉션 파서에만 넣는 사례 폴더(`Test/Integration/ReflectionParser/RunParserFixture.cmake`, 소문자). 여기 새 파일은 TU 에 닿지 않는 것이 맞다.
PARSER_FIXTURE_FOLDER = "test/integration/reflectionparser/fixtures/"
#: clang-tidy 가 보는 폴더. 검사 묶음과 `HeaderFilterRegex` 가 Source 만 겨눈다(`.clang-tidy`).
TIDY_FOLDERS = (SOURCE_FOLDER,)
SOURCE_EXTENSIONS = {".cpp", ".cc", ".cxx"}
HEADER_EXTENSIONS = {".h", ".hpp"}
#: 명령의 포함 폴더(-I · /I) — 붙여 쓴 꼴(`-ID:\…`)이다. 강제 포함은 `FORCED_INCLUDE_PATTERN`. /imsvc 시스템 폴더는 vcpkg 설치 상태 해시로 대신한다.
INCLUDE_DIR_PATTERN = re.compile(r'(?:^|\s)[-/](?:external:)?I("[^"]+"|\S+)')
#: PCH 를 쓰라는 clang-cl 플래그(/Yu<헤더> · /Fp<파일>) — 붙여 쓴 꼴이라 한 낱말이다.
PCH_USE_PATTERN = re.compile(r'\s/(Yu|Fp)("[^"]*"|\S*)')
#: 강제 포함 한 개(`/FI<경로>` · `-FI<경로>` · `/FI"<경로>"`, 붙여 쓴 꼴). 그룹은 따옴표째 경로라 `unquote_argument` 로 벗긴다. 앞 공백까지 먹어 `sub("")` 가 낱말째 지운다.
#: CMake 가 강제 포함하는 미리 컴파일 머리(`cmake_pch.hxx`)도 이 꼴이고, 담은 헤더를 본 트리의 절대 경로로 적는다(`_expand_pch_header`).
FORCED_INCLUDE_PATTERN = re.compile(r'(?:^|\s)[-/]FI("[^"]+"|\S+)')
PCH_HEADER_NAME = "cmake_pch.hxx"
#: 저장소 include 꼴(`#include "Core/…/X.h"` — `Source/` 기준 경로). 따옴표 include 를 읽는 곳(린트 · 가드 생성기 · 바뀐 시나리오 고르기)은 모두 이것을 쓴다.
#: 줄 안 공백만 본다(`\s` 는 앞 빈 줄까지 삼킨다).
QUOTED_INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*"([^"]+)"', re.MULTILINE)


def unquote_argument(text: str) -> str:
    """명령 인자 하나를 감싼 큰따옴표를 벗긴다(없으면 그대로)."""
    return text[1:-1] if len(text) >= 2 and text[0] == text[-1] == '"' else text


def _expand_pch_header(match: re.Match[str]) -> str:
    """`FORCED_INCLUDE_PATTERN` 의 `sub` 콜백 — 강제 포함한 `cmake_pch.hxx` 를 그 안의 헤더 강제 포함으로 바꾼다. 다른 강제 포함 · 아직 만들지 않은 PCH 는 그대로 둔다."""
    path = Path(unquote_argument(match.group(1)))
    if path.name != PCH_HEADER_NAME or not path.is_file():
        return match.group(0)
    flag = match.group(0)[:match.start(1) - match.start(0)]   # 앞 공백과 `/FI`
    return "".join(f"{flag}{header}" for header in QUOTED_INCLUDE.findall(path.read_text(encoding="utf-8", errors="replace")))


def expand_pch_headers(command: str) -> str:
    """명령의 PCH 강제 포함을 모두 담은 헤더로 푼다(`_expand_pch_header`)."""
    return FORCED_INCLUDE_PATTERN.sub(_expand_pch_header, command)


def rewrite_command(command: str, main_root: Path, tree_root: Path, list_carried: Sequence[str] = ()) -> str:
    """PCH 사용 플래그를 빼고, 워크트리면 본 트리 소스 경로(build · Tools 밖)를 이 트리로 바꾼다.
    @p list_carried(저장소 기준, `list_carried_inputs`)는 build 아래여도 이 트리에 사본이 있는 빌드 입력(생성 헤더)이라 함께 바꾼다."""
    command = PCH_USE_PATTERN.sub("", command)
    if main_root.resolve() == tree_root.resolve():
        return command
    command = expand_pch_headers(command)   # 담은 헤더를 직접 강제 포함해 아래에서 이 트리 것이 된다 — 그대로 두면 같은 헤더가 두 번 정의된다
    moved = r"(?!build[/\\]|Tools[/\\])"
    if list_carried:
        moved = f"(?:{moved}|{make_path_alternative(list_carried)})"
    for separator in ("/", "\\"):
        main_text = str(main_root).replace("\\", "/").replace("/", separator) + separator
        tree_text = str(tree_root).replace("\\", "/").replace("/", separator) + separator
        command = re.sub(re.escape(main_text) + moved, lambda _: tree_text, command, flags=re.IGNORECASE)
    return command


def find_missing_forced_headers(list_command: list[str], main_root: Path, tree_root: Path) -> list[str]:
    """워크트리에서 고쳐 쓴 명령(`rewrite_command`)의 강제 포함이 끌어오는 저장소 헤더 가운데 이 트리에 없는 것(정렬).

    PCH 를 푼 헤더와 빌드가 만든 층 pch(`<빌드>/…/pch.h`)는 본 트리를 구성한 커밋의 헤더를 적는다. 워크트리가 그보다 옛 커밋이면
    새 헤더(예: `Core/Base/PassKey.h`)가 이 트리에 없어 TU 마다 같은 이유로 진다 — 돌기 전에 한 번 보고 멈추게 한다.
    """
    source_dir = tree_root / SOURCE_FOLDER
    set_top = {path.name for path in source_dir.iterdir() if path.is_dir()} if source_dir.is_dir() else set()
    set_missing: set[str] = set()
    for forced in {unquote_argument(match) for command in list_command for match in FORCED_INCLUDE_PATTERN.findall(command)}:
        path = Path(forced)
        if not path.is_file():
            if path.is_relative_to(tree_root):
                set_missing.add(path.relative_to(tree_root).as_posix())
            continue
        if not path.resolve().is_relative_to(main_root.resolve() / "build"):
            continue
        for include in QUOTED_INCLUDE.findall(path.read_text(encoding="utf-8", errors="replace")):
            if include.split("/", 1)[0] in set_top and not (source_dir / include).is_file() and not (path.parent / include).is_file():
                set_missing.add(f"{SOURCE_ROOT}{include}")
    return sorted(set_missing)


def _describe_stale_build(list_missing: list[str], preset: str) -> str:
    """`find_missing_forced_headers` 결과를 멈추는 글 한 줄로."""
    return (f"본 트리 빌드(build/{preset})의 PCH 가 이 트리에 없는 헤더 {len(list_missing)}개를 강제 포함한다(예: {', '.join(list_missing[:3])}) — "
            "워크트리가 본 트리를 구성한 커밋보다 옛것이다. 최신 main 을 병합하거나 rebase 한 뒤 다시 돌린다")


def read_database(main_root: Path, preset: str) -> list[dict]:
    """본 트리 `build/<프리셋>/compile_commands.json` 의 항목 그대로. 없으면 RuntimeError(이 명령들은 빌드하지 않는다)."""
    database_path = main_root / "build" / preset / "compile_commands.json"
    if not database_path.is_file():
        raise RuntimeError(f"{database_path} 가 없다 — 본 트리를 `cmake --preset {preset}` 로 구성한 뒤 돌린다(이 명령은 빌드하지 않는다)")
    return read_json(database_path)


def list_compile_inputs(main_root: Path, preset: str) -> list[str]:
    """
    @p preset 컴파일 DB 의 포함 폴더(-I)와 강제 포함(/FI, PCH 는 담은 헤더로 푼 것) 가운데 본 트리 아래 것(저장소 기준 `/` 경로, 정렬, 다른 것 안에 든 것은 뺀다).
    TU 가 저장소 · 빌드 폴더의 어디를 읽는지는 이 DB 가 정본이라 고정한 트리에 풀 폴더와 사본을 둘 곳을 따로 적지 않는다.
    """
    prefix = main_root.resolve().as_posix().lower() + "/"
    set_path: set[str] = set()
    for entry in read_database(main_root, preset):
        command = expand_pch_headers(entry["command"])
        for found in (*INCLUDE_DIR_PATTERN.findall(command), *FORCED_INCLUDE_PATTERN.findall(command)):
            path = Path(entry["directory"], unquote_argument(found)).as_posix()
            if path.lower().startswith(prefix):
                set_path.add(path[len(prefix):].rstrip("/"))
    list_path: list[str] = []
    for path in sorted(set_path):
        if not any(path.startswith(f"{outer}/") for outer in list_path):
            list_path.append(path)
    return list_path


def list_carried_inputs(main_root: Path, tree_root: Path, preset: str) -> list[str]:
    """
    `list_compile_inputs` 가운데 빌드 폴더(`build/<preset>/`)의 것인데 @p tree_root 에 사본이 있는 것. git 이 모르는 입력이라 고정한 트리(`pinned_tree`)만 사본을 둔다 —
    빌드하지 않는 워크트리에는 없어 본 트리 것을 그대로 읽는다. 본 트리면 빈 목록이다.
    """
    if main_root.resolve() == tree_root.resolve():
        return []
    prefix = f"{DIR_BUILD}/{preset}/"
    return [path for path in list_compile_inputs(main_root, preset) if path.startswith(prefix) and (tree_root / path).exists()]


def _is_unity_entry(entry: dict) -> bool:
    """CMake 유니티 묶음 TU(`…/Unity/unity_*.cxx`)의 항목이면 True."""
    return "/unity/" in entry["file"].replace("\\", "/").lower()


def _expand_entry(entry: dict) -> list[str]:
    """
    컴파일 DB 항목이 담은 원본 파일들(본 트리 경로) — 묶음 TU 면 담은 파일, 아니면 자기 자신.
    묶음 파일이 없으면 RuntimeError 다(구성이 쓰다 말았거나 빌드 폴더를 지웠다). 빈 목록을 돌려주면 그 묶음의 원본이 말없이 빠진다.
    """
    file_path = entry["file"].replace("\\", "/")
    if not _is_unity_entry(entry):
        return [file_path]
    if not Path(file_path).is_file():
        raise RuntimeError(f"유니티 묶음 파일 {file_path} 가 없다 — 그 프리셋을 다시 구성한 뒤 돌린다")
    return [included.replace("\\", "/") for included in QUOTED_INCLUDE.findall(Path(file_path).read_text(encoding="utf-8", errors="replace"))]


def split_unity_entry(entry: dict) -> list[dict]:
    """유니티 묶음 항목을 원본 하나씩의 항목으로 바꾼다(명령은 그대로, 원본 자리만). 묶음이 아니면 그대로다."""
    unity = entry["file"].replace("\\", "/")
    list_included = _expand_entry(entry)
    if list_included == [unity]:
        return [entry]
    list_entry = []
    for included in list_included:
        command = entry["command"]
        for separator in ("/", "\\"):
            command = command.replace(unity.replace("/", separator), included.replace("/", separator))
        list_entry.append({**entry, "file": included, "command": command})
    return list_entry


def expand_unity_entries(list_entry: list[dict]) -> list[dict]:
    """
    유니티 묶음 항목을 원본 하나씩의 항목으로 펼친 DB(`split_unity_entry`, 묶음 항목은 빠진다). 원본마다 항목은 하나이고, 개별 항목이 있으면 그것을 남긴다.
    묶음 파일이 없으면 RuntimeError(`_expand_entry`).
    """
    map_entry: dict[str, dict] = {}
    for entry in sorted(list_entry, key=_is_unity_entry):   # 안정 정렬이라 개별 항목이 먼저 자리를 잡는다(그 파일을 따로 짓는 명령이다)
        for split in split_unity_entry(entry):
            map_entry.setdefault(split["file"].replace("\\", "/").lower(), split)
    return list(map_entry.values())


def require_current_build(list_command: list[str], main_root: Path, tree_root: Path, preset: str) -> None:
    """워크트리에서 고쳐 쓴 명령의 강제 포함이 이 트리에 없는 헤더를 끌어오면 RuntimeError(`_describe_stale_build`). 본 트리면 보지 않는다."""
    if main_root.resolve() == tree_root.resolve():
        return
    list_missing = find_missing_forced_headers(list_command, main_root, tree_root)
    if list_missing:
        raise RuntimeError(_describe_stale_build(list_missing, preset))


def find_change_base(tree_root: Path, base: str) -> str:
    """
    `--changed` 가 견줄 갈라진 커밋. 기본 기준(origin/main)을 받았는데 main 이 아닌 갈래에 있으면 로컬 main 과 갈라진 커밋을 쓴다.
    작업자 갈래는 push 전 main 에서 갈라지므로, origin/main 과 견주면 아직 push 하지 않은 main 의 병합 전부가 갈래 몫으로 잡혀
    트리 전체를 다시 컴파일했다(2026-12-05, 작업자 여섯이 동시에 한 시간 넘게 막혔다).
    """
    if base == PUSHED_BASE:
        branch = run_git(["branch", "--show-current"], cwd=tree_root).stdout.strip()
        if branch not in ("", "main") and run_git(["rev-parse", "--verify", "-q", "main"], cwd=tree_root).return_code == 0:
            return find_merge_base(tree_root, "main")
    return find_merge_base(tree_root, base)


def changed_files(tree_root: Path, base: str, folders: Sequence[str] = TIDY_FOLDERS) -> list[Path]:
    """기준과 HEAD 가 갈라진 커밋에서 작업 트리까지 @p folders 아래 바뀐 C++ 파일(지운 것은 뺀다). 갈라진 뒤 기준에 들어온 남의 변화는 섞지 않는다."""
    return [tree_root / path for path in list_changed_files(tree_root, find_change_base(tree_root, base), pathspec=list(folders), diff_filter="ACM")
            if Path(path).suffix.lower() in SOURCE_EXTENSIONS | HEADER_EXTENSIONS]


def added_files(tree_root: Path, base: str, folders: Sequence[str] = TIDY_FOLDERS) -> set[str]:
    """기준과 갈라진 커밋에 없고 작업 트리에 새로 더한 @p folders 아래 파일(`Source/…` 꼴 소문자)."""
    return {path.lower() for path in list_changed_files(tree_root, find_change_base(tree_root, base), pathspec=list(folders), diff_filter="A")}


def read_other_platform_folders(tree_root: Path) -> set[str]:
    """호스트(Windows, 두 명령은 Windows 의 컴파일 DB 만 읽는다)가 아닌 플랫폼 폴더 이름. 목록은 대상 플랫폼 표(`TargetPlatform.cmake`)에서 읽는다."""
    return {name for name in list_platform_folders(tree_root) if name != HOST_PLATFORM_FOLDER}


def validate_skipped(tag: str, list_wanted: list[str], list_skipped: list[str], unit_count: int, set_added: set[str],
                  other_platform_folders: set[str]) -> tuple[list[str], bool]:
    """
    고른 파일(@p list_wanted, `Source/…`) 가운데 TU 에 닿지 못한 것(@p list_skipped)을 세어 끝에 찍을 줄과 진 여부를 돌려준다.
    다른 플랫폼 폴더 아래 파일은 이 구성이 짓지 않아 따로 센다. 지는 경우는 둘이다: 새로 더한 파일(@p set_added)이 건너뛰었거나,
    다른 플랫폼 밖에 볼 파일이 있는데 TU 가 0 개다. 건너뜀 줄만 찍고 통과하면 새 소스가 한 번도 검사되지 않는다.
    """
    def is_other_platform(relative: str) -> bool:
        return bool(other_platform_folders.intersection(Path(relative).parent.parts))

    list_other = [path for path in list_skipped if is_other_platform(path)]
    list_missed = [path for path in list_skipped if not is_other_platform(path)]
    list_added = [path for path in list_missed if path.lower() in set_added and not path.lower().startswith(PARSER_FIXTURE_FOLDER)]
    wanted_count = sum(not is_other_platform(path) for path in list_wanted)
    no_unit = wanted_count > 0 and unit_count == 0
    failed = bool(list_added) or no_unit
    if not list_skipped and not no_unit:
        return [], False
    list_line = [f"[{tag}] {'FAIL' if failed else '알림'} — 고른 파일 {len(list_wanted)}개 가운데 건너뜀 {len(list_missed)}개(새 파일 {len(list_added)}개), "
                 f"다른 플랫폼 폴더 {len(list_other)}개, 돈 TU {unit_count}개"]
    list_line += [f"  새 파일이 어느 TU 에도 닿지 않는다: {path}" for path in list_added]
    if no_unit:
        list_line.append(f"  볼 파일이 {wanted_count}개인데 TU 가 0 개다")
    return list_line, failed


#: 이만큼 최근에 고친 파일은 include 목록을 캐시에 두지 않는다(git 의 "racy" 항목). 같은 시각 칸 안에서 크기가 같게 또 고치면 시각 · 크기로는 모른다.
INCLUDE_CACHE_RACY_NS = 2_000_000_000
#: 역 포함 표 캐시 항목 꼴의 판 — 항목 칸과 include 글 다루기를 정하는 이 파일의 내용 해시다. 손으로 올리는 수는 올리기를 잊으면 옛 목록을 말없이 썼다.
INCLUDE_CACHE_FORMAT = file_sha256(Path(__file__))
#: 도구 캐시 폴더(`build/Cache/<도구>Cache`) 아래 역 포함 표 캐시 폴더 이름.
INCLUDE_INDEX_FOLDER_NAME = "include-index"
#: 결과 캐시가 없는 도구(`merge-branch`)의 역 포함 표 캐시(본 트리 기준, `clean-dev-caches` 가 `DevConfig._cacheEviction` 으로 정리한다).
INCLUDE_INDEX_CACHE_DIR = Path(DIR_CACHE) / "IncludeIndexCache"


def iterate_files(folder: Path, set_extension: set[str]) -> Iterator[os.DirEntry[str]]:
    """@p folder 아래 확장자가 @p set_extension 에 드는 파일(심볼릭 링크 폴더는 따라가지 않는다). Windows 의 `DirEntry.stat` 은 폴더 목록에서 와 파일을 열지 않는다."""
    with os.scandir(folder) as iterator:
        for entry in iterator:
            if entry.is_dir(follow_symlinks=False):
                yield from iterate_files(Path(entry.path), set_extension)
            elif os.path.splitext(entry.name)[1].lower() in set_extension and entry.is_file():
                yield entry


class IncludeIndex:
    """@p roots(보통 `Source/`, 닿는 테스트 고르기는 `Test/` 도) 아래 파일의 역 포함 표(include 글 → 그 글을 적은 파일). 짝 .cpp 가 없는 헤더를 포함하는 TU 를 찾는다. 처음 물을 때 한 번 훑는다.
    @p cache_folder 를 주면 파일마다 (고친 시각, 크기, include 글)을 그 폴더에 뿌리별로 남겨, 다음에는 시각 · 크기가 바뀐 파일만 다시 읽는다(ninja 의 mtime 판정).
    파일 7700 개를 모두 여는 데 3~5 s, 다른 작업자의 컴파일과 디스크를 나눌 때는 몇 분이 걸렸고, 폴더 목록과 stat 만은 0.2 s 였다(2026-12-13)."""

    def __init__(self, *roots: Path, cache_folder: Path | None = None) -> None:
        self._roots = roots
        # 뿌리와 함께 include 를 읽는 꼴(정규식 · 칸 순서)도 이름에 넣는다. 꼴이 바뀌면 옛 목록을 믿지 않고 새 파일로 다시 읽는다.
        roots_digest = hashlib.sha256(repr([INCLUDE_CACHE_FORMAT, QUOTED_INCLUDE.pattern, *(str(root) for root in roots)]).encode("utf-8")).hexdigest()[:16]
        self._cache_file = None if cache_folder is None else cache_folder / f"{roots_digest}.json"
        self._map_includer: dict[str, list[Path]] | None = None

    def _read_includes(self) -> dict[str, list]:
        """파일 경로 → [고친 시각 ns, 크기, include 글 목록]. 캐시에서 시각 · 크기가 같은 것은 다시 읽지 않는다."""
        map_cached: dict[str, list] = {}
        if self._cache_file is not None:
            with contextlib.suppress(OSError, ValueError):
                map_cached = read_json(self._cache_file)
        racy_after = time.time_ns() - INCLUDE_CACHE_RACY_NS
        map_file: dict[str, list] = {}
        for entry in (entry for root in self._roots if root.is_dir() for entry in iterate_files(root, SOURCE_EXTENSIONS | HEADER_EXTENSIONS)):
            stat = entry.stat()
            cached = map_cached.get(entry.path)
            if cached is not None and cached[0] == stat.st_mtime_ns and cached[1] == stat.st_size:
                map_file[entry.path] = cached
                continue
            list_include = QUOTED_INCLUDE.findall(Path(entry.path).read_text(encoding="utf-8", errors="replace"))
            map_file[entry.path] = [stat.st_mtime_ns if stat.st_mtime_ns < racy_after else -1, stat.st_size, list_include]
        if self._cache_file is not None and map_file != map_cached:
            self._cache_file.parent.mkdir(parents=True, exist_ok=True)
            replace_text_atomically(self._cache_file, json.dumps(map_file))
        return map_file

    def get_including_files(self, include_key: str) -> list[Path]:
        if self._map_includer is None:
            self._map_includer = {}
            for path, (_, _, list_include) in self._read_includes().items():
                for included in list_include:
                    self._map_includer.setdefault(included.replace("\\", "/").lower(), []).append(Path(path))
        return self._map_includer.get(include_key.lower(), [])

    def find_including_units(self, map_start: Mapping[str, tuple[int, str]], tree_root: Path, set_visited: set[str] | None = None) -> dict[str, tuple[int, str]]:
        """@p map_start(헤더 `Source/…` · `Test/…` → (거리, 출발 꼬리표))를 다른 헤더를 거쳐서라도 포함하는 .cpp(@p tree_root 기준 경로) → 가장 가까운 (거리, 꼬리표).
        포함 하나를 건널 때마다 거리가 1 늘고, 거리 차례로 훑어 처음 닿은 것이 가장 가깝다. 이 표는 @p tree_root 아래 뿌리로 지은 것이어야 한다.
        @p set_visited 를 주면 지난 헤더(출발 헤더 포함, 소문자)를 담는다 — `#include` 글이 아니라 강제 포함(/FI, pch)으로 TU 에 닿는 헤더를 부르는 쪽이 가린다."""
        list_heap = [(distance, path, tag) for path, (distance, tag) in map_start.items()]
        heapq.heapify(list_heap)
        set_visited = set() if set_visited is None else set_visited
        map_unit: dict[str, tuple[int, str]] = {}
        while list_heap:
            distance, current, tag = heapq.heappop(list_heap)
            if current.lower() in set_visited:
                continue
            set_visited.add(current.lower())
            for includer in self.get_including_files(current.split("/", 1)[1]):
                relative = includer.relative_to(tree_root).as_posix()
                if includer.suffix.lower() in SOURCE_EXTENSIONS:
                    map_unit.setdefault(relative, (distance + 1, tag))
                else:
                    heapq.heappush(list_heap, (distance + 1, relative, tag))
        return map_unit


def make_include_index(tree_root: Path, cache_folder: Path | None = None) -> IncludeIndex:
    """빌드가 컴파일하는 폴더(`BUILT_CXX_FOLDERS`) 전부의 역 포함 표. 테스트 TU 도 Source 헤더를 include 한다. @p cache_folder 는 `IncludeIndex` 와 같다."""
    return IncludeIndex(*(tree_root / folder for folder in BUILT_CXX_FOLDERS), cache_folder=cache_folder)


def lower_priority(idle: bool = False) -> None:
    """
    이 프로세스(와 우선순위를 물려받는 자식)를 낮춘다 — 겹쳐 도는 빌드 · 테스트가 CPU 를 먼저 받는다.

    `idle` 은 결과를 기다리는 사람이 없는 뒤 작업(push 를 막지 않는 clang-tidy)이 쓴다. 빌드 · 테스트가 쓰고 남은 CPU 만 받는다.
    작업자가 기다리는 구문 검사는 낮추기만 한다(유휴로 두면 빌드가 도는 동안 멈춘다).
    """
    if is_windows_host():
        import ctypes  # 여기서만 쓴다. 모듈 머리에 두면 QUOTED_INCLUDE 하나를 쓰는 린트 규칙도 ctypes import 값을 치른다
        idle_priority_class, below_normal_priority_class = 0x40, 0x4000
        ctypes.windll.kernel32.SetPriorityClass(ctypes.windll.kernel32.GetCurrentProcess(), idle_priority_class if idle else below_normal_priority_class)
    else:
        os.nice(19 if idle else 10)


# ------------------------------------------------------------------------------
# 전이 include 닫힘(파일과 그것이 거쳐서라도 포함하는 파일)을 한 곳에서 계산한다. tidy 결과 캐시 키(C++ TU)와 shader-syntax-check 의
# 바뀐 셰이더 고르기 · fxc 의존 목록(HLSL)이 함께 쓴다. 조건부 include 도 모두 따라가 넘치게 잡는다.
# ------------------------------------------------------------------------------
#: 따옴표 · 꺾쇠 · 매크로(`#include MACRO`) 포함. 매크로 포함은 풀 수 없어 닫힘이 닫히지 않는다.
ANY_INCLUDE_PATTERN = re.compile(r'^[ \t]*#[ \t]*include[ \t]*(?:"([^"]+)"|<([^>]+)>|(\S.*))', re.MULTILINE)


class IncludeClosure:
    """포함 닫힘을 (경로, 내용 해시) 목록으로 낸다. 파일 읽기 · 포함 풀기 · 강제 포함(PCH 헤더)의 닫힘은 한 실행 안에서 한 번씩만 한다.

    경로는 `to_cache_key`(normcase · normpath) 꼴 글자다. 찾는 차례는 따옴표 포함이면 포함한 파일의 폴더, 그다음 포함 폴더 목록이다(MSVC · clang · dxc 와 같다).
    포함 폴더에서 찾지 못한 것은 시스템 헤더로 보고 닫힘에 넣지 않는다."""

    def __init__(self) -> None:
        self._map_digest: dict[str, str] = {}
        self._map_include: dict[str, list[tuple[str, bool, bool]]] = {}   # 경로 → (글, 따옴표인가, 매크로인가)
        self._map_dirs_id: dict[tuple[str, ...], int] = {}
        self._map_children: dict[tuple[str, int], list[str] | None] = {}
        self._map_root_closure: dict[tuple[str, int], frozenset[str] | None] = {}
        self._map_is_file: dict[tuple[str, str], bool] = {}
        self._lock = threading.Lock()

    def _is_file(self, directory: str, spec: str) -> bool:
        """포함 폴더 @p directory 에 @p spec 이 있나. 헤더 · 포함 폴더 목록마다 같은 (폴더, 글) 을 다시 물어, tidy 키 계산 시간의 절반 가까이가 파일 존재 확인이었다(TU 221 개에 72 만 번)."""
        # 이 클래스의 join · isfile · dirname 은 os.path 로 둔다 — pathlib 은 존재 확인이 1.7 배(3 천 헤더 21 → 35 ms), 이어 붙이기가 4 배다.
        key = (directory, spec)
        if key not in self._map_is_file:
            self._map_is_file[key] = os.path.isfile(os.path.join(directory, spec))
        return self._map_is_file[key]

    def _children(self, path: str, include_dirs: tuple[str, ...], dirs_id: int) -> list[str] | None:
        """@p path 가 포함하는 파일 중 찾은 것. 매크로 포함이 있으면 None."""
        key = (path, dirs_id)
        if key not in self._map_children:
            if path not in self._map_digest:
                data = Path(path).read_bytes()
                self._map_digest[path] = hashlib.sha256(data).hexdigest()   # file_sha256 과 같은 값. 포함을 읽느라 이미 든 바이트로 잰다
                self._map_include[path] = [(quoted or angled or other.strip(), bool(quoted), bool(other))
                                           for quoted, angled, other in ANY_INCLUDE_PATTERN.findall(data.decode("utf-8", errors="replace"))]
            list_child: list[str] | None = []
            includer_dir = os.path.dirname(path)
            for spec, quoted, is_macro in self._map_include[path]:
                if is_macro:
                    list_child = None
                    break
                candidates = ([includer_dir] if quoted else []) + list(include_dirs)
                resolved = next((to_cache_key(os.path.join(d, spec)) for d in candidates if self._is_file(d, spec)), None)
                if resolved is not None:
                    list_child.append(resolved)
            self._map_children[key] = list_child
        return self._map_children[key]

    def _traverse(self, path: str, include_dirs: tuple[str, ...], dirs_id: int, seen: set[str]) -> bool:
        """@p seen 에 @p path 의 닫힘을 더한다(이미 든 것 아래는 닫혀 있어 내려가지 않는다). 매크로 포함을 만나면 거짓."""
        list_pending = [path]
        while list_pending:
            current = list_pending.pop()
            if current in seen:
                continue
            seen.add(current)
            list_child = self._children(current, include_dirs, dirs_id)
            if list_child is None:
                return False
            list_pending.extend(child for child in list_child if child not in seen)
        return True

    def collect(self, file_path: str, list_forced: list[str], include_dirs: tuple[str, ...]) -> list[tuple[str, str]] | None:
        """
        @p file_path 와 강제 포함(@p list_forced)의 닫힘을 (경로, 해시) 경로 순으로. @p include_dirs 는 `to_cache_key` 꼴이다. 풀린 경로가 키에 들어가므로
        앞 폴더에 같은 이름 헤더가 새로 생겨도 다음 실행의 키가 바뀐다. 매크로 포함을 만나면 None(풀 수 없어 키가 닫히지 않는다).
        """
        with self._lock:   # shader-syntax-check 는 작업 스레드마다 부른다. 폴더 목록 번호(len 으로 매긴다)가 겹치면 다른 목록의 풀이를 나눠 쓴다
            return self._collect(file_path, list_forced, include_dirs)

    def _collect(self, file_path: str, list_forced: list[str], include_dirs: tuple[str, ...]) -> list[tuple[str, str]] | None:
        dirs_id = self._map_dirs_id.setdefault(include_dirs, len(self._map_dirs_id))
        seen: set[str] = set()
        for forced in map(to_cache_key, list_forced):
            key = (forced, dirs_id)
            if key not in self._map_root_closure:
                closure: set[str] = set()
                self._map_root_closure[key] = frozenset(closure) if self._traverse(forced, include_dirs, dirs_id, closure) else None
            if self._map_root_closure[key] is None:
                return None
            seen |= self._map_root_closure[key]
        if not self._traverse(to_cache_key(file_path), include_dirs, dirs_id, seen):
            return None
        return sorted((path, self._map_digest[path]) for path in seen)

    def collect_paths(self, file_path: Path, list_include_dir: list[Path]) -> set[str] | None:
        """강제 포함 없이 @p file_path 의 닫힘 경로(`to_cache_key` 꼴)만. 매크로 포함을 만나면 None."""
        list_file = self.collect(str(file_path), [], tuple(to_cache_key(str(folder)) for folder in list_include_dir))
        return None if list_file is None else {path for path, _ in list_file}
