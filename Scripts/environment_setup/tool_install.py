"""
Scripts/environment_setup/tool_install.py

없는 도구를 받아 `Tools/` 아래에 놓는다 — LLVM 최소 키트, vcpkg, 웹 · Android 플랫폼 SDK. 부르는 쪽은 `setup --install`(`setup.py`)이다.
"""

from __future__ import annotations

import contextlib
import os
import shutil
import sys
from pathlib import Path
from typing import Callable, Iterator

from common.config_file import read_json, require_config, require_value
from common.git import checkout_pin_commit, ensure_git_on_path, get_main_working_tree, require_commit_sha, run_git, run_git_or_raise
from common.host_platform import download_key, host_machine, is_windows_host, platform_key, platform_script_command, shared_library_names
from common.project_constants import (CMAKE_PRESETS_FILE, DIR_BUILD, ENV_SW_LLVM_AUTO_BOOTSTRAP, ENV_SW_VCPKG_AUTO_BOOTSTRAP, KEY_LIBCLANG_DLL_PATH,
                                      KEY_LLDB_ARCHIVE_SHA256, KEY_LLDB_ARCHIVE_URL, KEY_LLDB_PYTHON_EMBED_SHA256, KEY_LLDB_PYTHON_EMBED_URL, KEY_LLDB_PYTHON_VERSION,
                                      KEY_LLVM_AUTO_BOOTSTRAP, KEY_LLVM_DOWNLOAD_URLS, KEY_LLVM_PATH, KEY_LLVM_SEARCH_ROOTS, KEY_LLVM_SHA256, KEY_LLVM_TOOLS_SUBDIR,
                                      KEY_LLVM_VERSION, KEY_VCPKG_AUTO_BOOTSTRAP, KEY_VCPKG_GIT_URL, KEY_VCPKG_ROOT, KEY_VCPKG_SEARCH_ROOTS, KEY_VCPKG_TOOLS_SUBDIR)
from common.project_paths import get_project_root, normalize_path
from common.run_process import ProcessResult, run_process
from common.tool_download import (auto_bootstrap_enabled, ensure_cached_download, ensure_clang_format, extract_archive_safe, load_search_paths, record_engine_path,
                                  resolve_tools_subdir, tools_cache_dir)
from environment_setup.toolchain_detect import ToolDesc, find_first_existing_file, find_first_existing_file_recursive, find_tool_root, is_vcpkg_root


# ------------------------------------------------------------------------------
# LLVM 탐색 + (없으면) GitHub tar 로 Tools/LLVM 최소 키트 확보.
# Ninja/vcpkg 와 같이 find/setup 을 한 파일에 둡니다. 명령은 `py -3 -m Scripts setup --install` 이 부른다(setup.py).
#
# Windows 의 Tools/LLVM 에는 디버거(lldb.exe)와 그것이 부르는 Python 런타임(임베드 패키지)도 둔다 — 핫 리로드 뒤 브레이크포인트를
# 자동으로 확인하는 데 쓴다. 이미 있는 키트에 없는 파일만 더하므로 키트를 다시 풀지 않는다(다시 풀면 PCH 를 모두 버린다).
# ------------------------------------------------------------------------------
#!/usr/bin/env python3


# llvm-lib / llvm-ar 는 LTO 때문에 필요하다. clang 이 -flto 로 내는 .obj 는 LLVM 비트코드라
# MSVC lib.exe 가 못 읽고(LNK1107), 그러면 CMake 의 `check_ipo_supported` 가 실패해 IPO 가 통째로
# 꺼진다 — `SW_ENABLE_LTO=ON` 인데도 -flto 가 한 TU 에도 안 걸리고, 아무 오류도 나지 않는다.
_WIN_KEEP_BIN_EXES: set[str] = {
    "clang-cl.exe",
    "clang.exe",
    "clang++.exe",
    "clang-format.exe",
    "lld-link.exe",
    "lld.exe",
    "llvm-lib.exe",
    "llvm-rc.exe",
    "lldb.exe",  # 핫 리로드 디버그 확인(liblldb.dll 은 bin 의 DLL 로 이미 남는다) — _ensure_debugger
    "clang-tidy.exe",  # 정적 분석(`py -3 -m Scripts tidy`, 묶음 검증) — _ensure_bin_from_archive 가 이미 깐 키트에도 더한다
}
_POSIX_KEEP_BIN_NAMES: set[str] = {
    "clang",
    "clang++",
    "clang-cl",
    "clang-format",
    "clang-tidy",
    "lld",
    "ld.lld",
    "llvm-ar",
    "llvm-ranlib",
    "llvm-rc",
}
_TAR_KEEP_PREFIXES = (
    "bin/",
    "lib/clang/",
    "lib/libclang",
    "include/clang-c/",
)

# --- 1. LLVM 탐색 -----------------------------------------------------------

def find_lib_clang_dll_path(llvm_path: str) -> str:
    """
    LLVM 설치 경로를 기반으로 libclang(파서) 동적 라이브러리의 경로를 찾습니다.
    """
    lib_names = shared_library_names("libclang")

    # 받은 키트의 `bin` · `lib` · `lib64` 와 배포판 꾸러미의 멀티아치 폴더(`lib/<CPU>-linux-gnu`, Windows 에는 없는 폴더다). CPU 는 이 호스트의 것이다 —
    # x86_64 로 고정하면 ARM64 장비의 `/usr/lib/aarch64-linux-gnu/libclang-*.so` 를 못 찾는다. https://wiki.debian.org/Multiarch/Tuples
    search_dirs: list[Path] = []
    if llvm_path:
        root = Path(llvm_path)
        search_dirs = [root / "bin", root / "lib", root / "lib" / f"{host_machine()}-linux-gnu", root / "lib64"]

    found = find_first_existing_file(search_dirs, lib_names)
    if found:
        return normalize_path(found)
    for name in lib_names:
        which = shutil.which(name)
        if which:
            return normalize_path(which)
    if llvm_path:
        found = find_first_existing_file_recursive([Path(llvm_path)], lib_names)
        if found:
            return normalize_path(found)
        glob_matches: list[Path] = []
        for folder in search_dirs:
            if folder.is_dir() is False:
                continue
            glob_matches.extend(folder.glob("libclang.so*"))
            glob_matches.extend(folder.glob("libclang-*.so*"))
        for match in sorted(glob_matches):
            if match.is_file():
                return normalize_path(str(match))
    return ""

def _read_clang_include_major(path: str) -> int:
    """lib/clang/<major>/include 디렉터리에서 가장 큰 Major 버전을 읽어 반환합니다."""
    clang_res = Path(path) / "lib" / "clang"
    if not clang_res.is_dir():
        return 0
    best = 0
    for sub in clang_res.iterdir():
        if not sub.is_dir() or not (sub / "include").is_dir():
            continue
        try:
            major = int(sub.name.split(".", 1)[0])
        except ValueError:
            continue
        if major > best:
            best = major
    return best

def _required_llvm_major() -> int:
    """
    Windows 는 `llvm_version` 의 메이저를 요구합니다. 그보다 낮으면 `setup --install` 이 `Tools/LLVM` 을 다시 풉니다(판을 올리면 옛 키트가 남지 않는다).
    MSVC STL 의 하한(STL1000)도 고정 판이 넘긴다. 다른 플랫폼은 기본 최소 키트만 만족하면 됩니다.
    """
    if is_windows_host():
        return int(str(load_search_paths()[KEY_LLVM_VERSION]).split(".", 1)[0])
    return 0

def is_minimal_llvm_root(path: str) -> bool:
    """
    지정된 디렉터리가 clang-cl/clang 컴파일러, libclang, 리소스 디렉터리 및 헤더를 포함하는
    최소 유효 LLVM 키트인지 검사합니다.
    """
    if not path:
        return False
    root = Path(path)
    if not root.is_dir():
        return False

    bin_dir = root / "bin"
    if is_windows_host():
        if not (bin_dir / "clang-cl.exe").is_file():
            return False
        # llvm-lib 도 "최소 유효" 의 일부다. 없으면 LTO 가 통째로 꺼진다 — 그것도 조용히
        # (자세한 이유는 _WIN_KEEP_BIN_EXES 주석). 이 검사에 넣어야 이미 설치된 트리도 복구된다.
        if not (bin_dir / "llvm-lib.exe").is_file():
            return False
        if not find_lib_clang_dll_path(str(root)):
            return False
        if not (root / "lib" / "libclang.lib").is_file():
            return False
        if not (root / "include" / "clang-c" / "Index.h").is_file():
            return False
    else:
        if not (bin_dir / "clang").is_file() and not (bin_dir / "clang-cl").is_file():
            return False
        # Windows 쪽 llvm-lib 과 같은 이유다 (위 주석). 리눅스는 증상만 다르다 —
        # CMake 가 IPO 정적 라이브러리를 CMAKE_<LANG>_COMPILER_AR 로 묶는데 그게 -NOTFOUND 가 된다.
        if not (bin_dir / "llvm-ar").is_file():
            return False
        if not find_lib_clang_dll_path(str(root)):
            return False
        if not (root / "include" / "clang-c" / "Index.h").is_file():
            return False

    clang_res = root / "lib" / "clang"
    if not clang_res.is_dir():
        return False
    if not any(sub.is_dir() and (sub / "include").is_dir() for sub in clang_res.iterdir()):
        return False

    need = _required_llvm_major()
    if need > 0:
        major = _read_clang_include_major(str(root))
        if major < need:
            return False
    return True

LLVM_TOOL_DESC = ToolDesc(
    name="Llvm",
    tools_subdir_key=KEY_LLVM_TOOLS_SUBDIR,
    search_roots_key=KEY_LLVM_SEARCH_ROOTS,
    bin_names=("clang-cl.exe", "clang-cl", "clang.exe", "clang"),
    env_vars=("LLVM_DIR", "LLVM_HOME", "LLVM_ROOT", "LLVM_PATH"),
    validate_func=lambda p: is_minimal_llvm_root(str(p)),
)


def _find_llvm_path() -> str:
    """
    환경변수 → 시스템 PATH → SearchPaths.json 탐색 루트 → Tools/LLVM 순서로 유효한 LLVM 키트를 찾습니다.
    """
    search = load_search_paths()
    if found := find_tool_root(LLVM_TOOL_DESC, search):
        return normalize_path(str(found))
    return ""

# --- 2. LLVM 부트스트랩 및 설치 --------------------------------------------

def _record(root: Path) -> str:
    resolved = record_engine_path(KEY_LLVM_PATH, root.resolve())
    libclang = find_lib_clang_dll_path(resolved)
    if libclang:
        record_engine_path(KEY_LIBCLANG_DLL_PATH, libclang)
    ensure_clang_format(resolved, allow_download=True)
    return resolved


def _replace_dir(src: Path, dest: Path) -> None:
    """
    src 디렉터리를 dest 디렉터리로 안전하게 교체합니다.
    (Windows 환경에서 프로세스가 폴더를 점유 중일 경우를 대비해 .old로 먼저 이름 변경 후 교체합니다.)
    """
    parent = dest.parent
    old = parent / f"{dest.name}.old"
    if old.exists():
        shutil.rmtree(old, ignore_errors=True)
        if old.exists():
            old = parent / f"{dest.name}.old.{os.getpid()}"

    if dest.exists():
        try:
            dest.rename(old)
        except OSError as exc:
            raise RuntimeError(
                f"점유 중인 '{dest}' 디렉터리를 이동할 수 없습니다 (clangd, clang-cl, IDE 등을 종료해주세요). "
                f"OS 오류: {exc}"
            ) from exc

    try:
        src.rename(dest)
    except OSError as exc:
        # 실패 시 롤백하여 기존 설치본을 복구합니다.
        if old.exists() and not dest.exists():
            try:
                old.rename(dest)
            except OSError:
                pass
        raise RuntimeError(
            f"'{src}' -> '{dest}' 이동 실패 (Tools 폴더를 점유 중인 프로세스를 닫아주세요). OS 오류: {exc}"
        ) from exc

    shutil.rmtree(old, ignore_errors=True)
    if old.exists():
        print(
            f"[Llvm] 경고: '{old}' 임시 폴더를 삭제할 수 없습니다 "
            "(파일이 아직 점유 중입니다. IDE나 clangd 종료 후 수동 삭제 가능합니다)."
        )

def _invalidate_precompiled_headers(project_root: Path) -> int:
    """
    빌드 트리들의 PCH 를 지웁니다 (툴체인 교체 직후에만 부릅니다).

    LLVM 을 새로 깔면 `lib/clang/<major>/include` 의 헤더가 바뀌고, 그 순간 기존 PCH 는 전부
    쓸 수 없게 된다. 그런데 컴파일러 메시지는 "has been modified since the precompiled header
    was built" 뿐이라 원인도 조치도 안 알려 준다. 그래서 툴체인을 바꾼 쪽이 치운다.

    `.pch` 만 지우면 안 된다 — ninja 는 짝이 되는 `cmake_pch.cxx.obj` 가 최신이면 PCH 를 다시
    만들지 않고, 그것을 필요로 하는 TU 만 컴파일하다 "PCH file not found" 로 진다. 둘 다 지운다.
    """
    build_root = project_root / DIR_BUILD
    if build_root.is_dir() is False:
        return 0

    removed = 0
    # 지우는 것은 구성한 빌드 폴더 안뿐이다. `build/` 의 나머지(수십 GB 의 DDC, 지우면 잃는 State)는 훑지 않는다.
    list_folder = [child for child in build_root.iterdir() if (child / "CMakeCache.txt").is_file()]
    for folder in list_folder:
        for pattern in ("cmake_pch*.pch", "cmake_pch*.obj", "cmake_pch*.gch"):
            for stale in folder.rglob(pattern):
                try:
                    stale.unlink()
                    removed += 1
                except OSError:
                    pass
    return removed


def _extract_tar_minimal(archive: Path, dest_root_dir: Path) -> None:
    """
    LLVM 아카이브에서 빌드에 필요한 최소 구성 파일들만 임시 스테이징 폴더에 압축 해제한 뒤 destRootDir로 교체합니다.
    """
    parent = dest_root_dir.parent
    parent.mkdir(parents=True, exist_ok=True)
    staging_parent = parent / f".{dest_root_dir.name}_extract_{os.getpid()}"
    if staging_parent.exists():
        shutil.rmtree(staging_parent, ignore_errors=True)
    staging_parent.mkdir(parents=True, exist_ok=True)

    try:
        top_directory: str | None = None

        def _is_kit_member(name: str) -> bool:
            nonlocal top_directory
            parts = Path(name).parts
            if not parts:
                return False
            if top_directory is None:
                top_directory = parts[0]
            relative_member_path = "/".join(parts[1:]) if parts[0] == top_directory else name
            return any(relative_member_path == p.rstrip("/") or relative_member_path.startswith(p) for p in _TAR_KEEP_PREFIXES)

        print("[Llvm] Extracting archive members (minimal)...")
        count = extract_archive_safe(archive, staging_parent, _is_kit_member)
        print(f"[Llvm] Extracted {count} archive members")

        extracted_dir = staging_parent / (top_directory or "")
        if not extracted_dir.is_dir():
            raise RuntimeError(f"Extracted LLVM root not found under {staging_parent}")

        _replace_dir(extracted_dir, dest_root_dir)
    finally:
        shutil.rmtree(staging_parent, ignore_errors=True)

def _prune_bin(root: Path) -> None:
    bin_dir = root / "bin"
    if not bin_dir.is_dir():
        return
    if is_windows_host():
        for path in bin_dir.iterdir():
            lower = path.name.lower()
            if path.is_file() and lower.endswith(".exe") and path.name not in _WIN_KEEP_BIN_EXES:
                path.unlink(missing_ok=True)
            elif path.is_file() and lower.endswith((".pdb", ".txt", ".html")):
                path.unlink(missing_ok=True)
        return
    for path in bin_dir.iterdir():
        if not path.is_file():
            continue
        name = path.name
        if name in _POSIX_KEEP_BIN_NAMES or name.startswith("clang-"):
            # clang-format · clang-tidy 는 유지. clangd 등만 제거.
            if name.startswith(("clang-format", "clang-tidy")):
                continue
            if name.startswith(
                ("clangd", "clang-check", "clang-doc")
            ):
                path.unlink(missing_ok=True)
            continue
        if name.startswith(("lld", "ld.lld", "llvm-rc")):
            continue
        path.unlink(missing_ok=True)

def _prune_lib_include(root: Path) -> None:
    lib_dir = root / "lib"
    if lib_dir.is_dir():
        for path in list(lib_dir.iterdir()):
            if path.name == "clang" and path.is_dir():
                continue
            if path.is_file() and path.name.lower().startswith("libclang"):
                continue
            if path.is_dir():
                shutil.rmtree(path, ignore_errors=True)
            else:
                path.unlink(missing_ok=True)
    include_dir = root / "include"
    if include_dir.is_dir():
        for path in list(include_dir.iterdir()):
            if path.name == "clang-c" and path.is_dir():
                continue
            if path.is_dir():
                shutil.rmtree(path, ignore_errors=True)
            else:
                path.unlink(missing_ok=True)
    for drop_folder in ("share", "libexec", "msvc", "python", "tools", "local"):
        drop_path = root / drop_folder
        if drop_path.is_dir():
            shutil.rmtree(drop_path, ignore_errors=True)

def _ensure_bin_from_archive(root: Path, search: dict, file_name: str, debugger: bool = False) -> None:
    """
    키트의 bin 에 `file_name` 이 없으면 키트를 만든 같은 압축본(캐시)에서 그 한 파일만 꺼낸다 — 이미 설치된 트리도 복구된다.
    최소 키트 검사에 넣지 않는 까닭: 그 검사가 지면 키트를 통째로 다시 풀고 build/ 의 PCH 를 모두 버린다(빠진 도구 하나로 치르기엔 비싸다).
    """
    target = root / "bin" / file_name
    if target.is_file():
        return
    print(f"[Llvm] Adding {file_name} from the cached LLVM archive...")
    with _extract_from_kit_archive(root, search, lambda name: name.endswith(f"/bin/{file_name}"), debugger) as staging:
        source = next((path for path in staging.glob(f"*/bin/{file_name}") if path.is_file() and not path.is_symlink()), None)
        if source is None:
            raise RuntimeError(f"[Llvm] the LLVM archive has no regular file bin/{file_name}")
        shutil.move(str(source), str(target))
    target.chmod(target.stat().st_mode | 0o111)


@contextlib.contextmanager
def _extract_from_kit_archive(root: Path, search: dict, select: Callable[[str], bool], debugger: bool = False) -> Iterator[Path]:
    """키트를 만든 압축본(@p debugger 면 lldb 압축본 — 공식 Windows 22 · 23 판에는 lldb 가 없다)에서 @p select 가 고른 항목만 임시 폴더에 풀어 넘기고, 끝나면 그 폴더를 지운다."""
    url = search[KEY_LLDB_ARCHIVE_URL] if debugger else search[KEY_LLVM_DOWNLOAD_URLS][download_key()]
    sha256 = search[KEY_LLDB_ARCHIVE_SHA256] if debugger else search[KEY_LLVM_SHA256][download_key()]
    archive = ensure_cached_download(url, tools_cache_dir() / url.rsplit("/", 1)[-1], sha256, label="Llvm")
    staging = root.parent / f".{root.name}_add_{os.getpid()}"
    shutil.rmtree(staging, ignore_errors=True)
    try:
        extract_archive_safe(archive, staging, select)
        yield staging
    finally:
        shutil.rmtree(staging, ignore_errors=True)


def clang_tidy_file_name() -> str:
    return "clang-tidy.exe" if is_windows_host() else "clang-tidy"


def _ensure_debugger(root: Path, search: dict) -> None:
    """
    Windows 키트(`Tools/LLVM`)에 lldb.exe 와 Python 런타임을 둔다. 없는 것만 더한다 — 키트를 다시 풀면 PCH 를 모두 버리므로 그 길로 가지 않는다.
    lldb.exe · liblldb.dll 은 `lldb_archive_url` 압축본에서 꺼낸다. liblldb.dll 이 python3XX.dll 을 import 해 python.org 임베드 패키지를 bin 에 푼다
    (python.exe · pythonw.exe 는 빼고 DLL · 표준 라이브러리 zip · ._pth · .pyd 만). 마지막에 `lldb --version` 이 돌아야 끝난다.
    파일 이름에 판이 없어, 꺼낸 압축본의 SHA-256 을 bin 에 적고 고정 값과 다르면 lldb 것만 지우고 다시 꺼낸다(RenderDoc · cmdline-tools 와 같은 방식).
    """
    bin_dir = root / "bin"
    stamp = bin_dir / ".sw_lldb_archive_sha256"
    if not stamp.is_file() or stamp.read_text(encoding="utf-8") != search[KEY_LLDB_ARCHIVE_SHA256]:
        for name in ("lldb.exe", "liblldb.dll"):
            (bin_dir / name).unlink(missing_ok=True)
        shutil.rmtree(root / "lib" / "site-packages" / "lldb", ignore_errors=True)
    _ensure_bin_from_archive(root, search, "liblldb.dll", debugger=True)
    _ensure_bin_from_archive(root, search, "lldb.exe", debugger=True)

    # lldb 의 파이썬 바인딩(`lib/site-packages/lldb` — `import lldb` 와 `command script import` 가 쓴다). liblldb.dll 이 bin 옆 `../lib/site-packages` 에서 찾는다.
    site_packages = root / "lib" / "site-packages"
    if not (site_packages / "lldb" / "__init__.py").is_file():
        print("[Llvm] Adding the lldb Python package from the cached LLVM archive...")
        with _extract_from_kit_archive(root, search, lambda name: "/lib/site-packages/" in name, debugger=True) as staging:
            for extracted in staging.glob("*/lib/site-packages"):
                shutil.copytree(extracted, site_packages, dirs_exist_ok=True)   # 링크는 따라가 보통 파일로 옮긴다
        if not (site_packages / "lldb" / "__init__.py").is_file():
            raise RuntimeError("[Llvm] the LLVM archive has no lib/site-packages/lldb")

    python_version = search[KEY_LLDB_PYTHON_VERSION]
    python_dll = "python" + "".join(python_version.split(".")[:2]) + ".dll"
    if not (bin_dir / python_dll).is_file():
        url = search[KEY_LLDB_PYTHON_EMBED_URL]
        archive = ensure_cached_download(url, tools_cache_dir() / url.rsplit("/", 1)[-1], search[KEY_LLDB_PYTHON_EMBED_SHA256], label="Llvm")
        staging = root / f".python_embed_{os.getpid()}"
        shutil.rmtree(staging, ignore_errors=True)
        extract_archive_safe(archive, staging)
        for path in staging.iterdir():
            if path.is_file() and path.name.lower() not in ("python.exe", "pythonw.exe"):
                shutil.copy2(path, bin_dir / path.name)
        shutil.rmtree(staging, ignore_errors=True)

    result = run_process([bin_dir / "lldb.exe", "--version"])
    if not result.succeeded:
        raise RuntimeError(f"[Llvm] {bin_dir / 'lldb.exe'} does not run ({result.return_code}): {result.stderr.strip()} — "
                           f"liblldb.dll needs {python_dll} ({KEY_LLDB_PYTHON_VERSION} in SearchPaths)")
    stamp.write_text(search[KEY_LLDB_ARCHIVE_SHA256], encoding="utf-8")
    print(f"[Llvm] Debugger ready: {result.stdout.strip()}")


def setup_llvm(allow_bootstrap: bool = False) -> str:
    """
    LLVM/Clang 경로를 탐색하거나, 누락되었을 경우 GitHub에서 다운로드하여 설치(Bootstrap)합니다.
    (Windows 환경에서 clang-cl 버전 검증 포함)
    """
    existing = _find_llvm_path()
    search = load_search_paths()
    tools = resolve_tools_subdir(KEY_LLVM_TOOLS_SUBDIR, search)
    if existing:
        print(f"[Llvm] Using existing LLVM kit: {existing}")
        if Path(existing).resolve() == tools.resolve():
            _ensure_bin_from_archive(tools, search, clang_tidy_file_name())
            if is_windows_host():
                _ensure_debugger(tools, search)
        return _record(Path(existing))

    # Tools/LLVM 이 낡았으면(VS18 STL 은 Clang 20 이 필요한데 19 가 있다) 바꾸기 전에 까닭을 적는다
    if tools.is_dir() and (tools / "bin" / "clang-cl.exe").is_file():
        major = _read_clang_include_major(str(tools))
        need = _required_llvm_major()
        if need > 0 and major > 0 and major < need:
            print(
                f"[Llvm] Tools/LLVM is Clang {major}; "
                f"SearchPaths llvm_version requires Clang {need}+ - re-bootstrapping"
            )

    if not auto_bootstrap_enabled(
        allow_bootstrap,
        KEY_LLVM_AUTO_BOOTSTRAP,
        ENV_SW_LLVM_AUTO_BOOTSTRAP,
        search=search,
    ):
        sys.stderr.write(
            "[Llvm] clang-cl/libclang not found (or too old for this STL). "
            "Run py -3 -m Scripts setup --install (or llvm_auto_bootstrap / SW_LLVM_AUTO_BOOTSTRAP).\n"
        )
        return ""

    url = search[KEY_LLVM_DOWNLOAD_URLS][download_key()]   # SearchPaths.defaults 의 필수 키 — 없으면 KeyError

    filename = url.rsplit("/", 1)[-1]
    if filename.lower().endswith(".exe") or not filename.endswith(
        (".tar.xz", ".tar.gz", ".tgz", ".tar.bz2", ".tar")
    ):
        sys.stderr.write(
            "[Llvm] Use GitHub clang+llvm-*-x86_64-pc-windows-msvc.tar.xz "
            "(NSIS .exe not supported).\n"
        )
        return ""

    # 부트스트랩을 허락받은 뒤의 받기 · 풀기 실패는 "LLVM 없음" 이 아니라 오류다 — 예외 그대로 멈춘다
    # (빈 문자열로 돌려주면 configure 가 LLVM 없이 다음 단계로 가서 엉뚱한 자리에서 깨진다).
    print(f"[Llvm] Bootstrapping minimal kit into {tools}")
    tools.parent.mkdir(parents=True, exist_ok=True)
    archive = ensure_cached_download(
        url, tools_cache_dir() / filename, search[KEY_LLVM_SHA256][download_key()], label="Llvm"
    )
    _extract_tar_minimal(archive, tools)
    print(f"[Llvm] Pruning to clang-cl/libclang kit under {tools}")
    _prune_bin(tools)
    _prune_lib_include(tools)
    if not is_minimal_llvm_root(str(tools)):
        raise RuntimeError(f"[Llvm] Minimal kit check failed under {tools}")
    print(f"[Llvm] Minimal kit ready: {tools}")
    # 헤더가 바뀌었으니 이 툴체인으로 만든 PCH 는 전부 못 쓴다 (헬퍼 독스트링 참고).
    stale_count = _invalidate_precompiled_headers(get_project_root())
    if stale_count > 0:
        print(f"[Llvm] Invalidated {stale_count} stale precompiled-header file(s) under build/")

    if is_windows_host():
        _ensure_debugger(tools, search)

    return _record(tools)


# ------------------------------------------------------------------------------
# vcpkg: VCPKG_ROOT → PATH → vcpkg_search_roots → Tools/vcpkg → opt-in clone. 명령은 `py -3 -m Scripts setup --install` 이 부른다(setup.py).
# ------------------------------------------------------------------------------
#!/usr/bin/env python3


VCPKG_TOOL_DESC = ToolDesc(
    name="Vcpkg",
    tools_subdir_key=KEY_VCPKG_TOOLS_SUBDIR,
    search_roots_key=KEY_VCPKG_SEARCH_ROOTS,
    bin_names=("vcpkg.exe", "vcpkg"),
    env_vars=("VCPKG_ROOT", "VCPKG_INSTALLATION_ROOT"),
    validate_func=is_vcpkg_root,
)


def resolve_vcpkg_commit(project_root: Path | None = None) -> str:
    """
    Tools/vcpkg 를 고정할 커밋 — 저장소 루트 `vcpkg.json` 의 `builtin-baseline` 하나다(기준선보다 오래된 체크아웃은 configure 가 "no version database entry" 로
    지고, 새 체크아웃은 PC 마다 다른 포트 판을 쓰게 된다). 비었거나 커밋 sha 가 아니면 멈춥니다(폴백 없음).
    """
    manifest_path = (project_root or get_project_root()) / "vcpkg.json"
    return require_commit_sha(read_json(manifest_path).get("builtin-baseline"), "Vcpkg")


def _remove_incomplete_vcpkg_tree(tools_dir: Path) -> None:
    """다운로드나 부트스트랩 도중 중단되어 불완전하게 남은 Tools/vcpkg 디렉터리를 삭제하여 정리합니다."""
    if not tools_dir.exists():
        return
    if is_vcpkg_root(tools_dir):
        return
    print(f"[Vcpkg] Removing incomplete vcpkg tree: {tools_dir}", file=sys.stderr)
    shutil.rmtree(tools_dir, ignore_errors=True)


def vcpkg_file_name() -> str:
    return "vcpkg.exe" if platform_key() == "windows" else "vcpkg"


def _has_vcpkg_executable(vcpkg_root: Path) -> bool:
    """
    이 OS 의 vcpkg 실행 파일(윈도우 `vcpkg.exe`, 그 밖 `vcpkg`)이 루트에 있는지 봅니다.

    `is_vcpkg_root` 는 `vcpkg.cmake` 만 본다 — 윈도우에서 부트스트랩한 트리를 리눅스에서 쓰면 그 파일은 있지만 리눅스 실행 파일은 없다.
    """
    return (vcpkg_root / vcpkg_file_name()).is_file()


def _read_vcpkg_tool_tag(vcpkg_root: Path) -> str:
    """이 트리의 포트 · 스크립트가 요구하는 vcpkg 실행 파일의 릴리스 태그(`scripts/vcpkg-tool-metadata.txt`)입니다. 없으면 멈춥니다(폴백 없음)."""
    path = vcpkg_root / "scripts/vcpkg-tool-metadata.txt"
    for line in path.read_text(encoding="utf-8").splitlines():
        key, _, value = line.partition("=")
        if key == "VCPKG_TOOL_RELEASE_TAG" and value:
            return value
    raise RuntimeError(f"[Vcpkg] {path} 에 VCPKG_TOOL_RELEASE_TAG 가 없다")


def is_vcpkg_executable_current(vcpkg_root: Path) -> bool:
    """실행 파일이 트리가 요구하는 판인지 봅니다 — 기준선을 옮기면 트리만 새것이 되고 실행 파일은 옛 판으로 남습니다."""
    if not _has_vcpkg_executable(vcpkg_root):
        return False
    return f"version {_read_vcpkg_tool_tag(vcpkg_root)}-" in run_process([str(vcpkg_root / vcpkg_file_name()), "version"]).stdout


def find_vcpkg_executable() -> Path | None:
    """
    이 OS 의 vcpkg 실행 파일 — 설치 · 부트스트랩하지 않고 찾기만 한다(포맷 검사가 부른다). `find_tool_root` 의 순서, 없으면 메인 작업 폴더의 `Tools/vcpkg`
    (연결된 워크트리에는 Tools 가 없고, 빌드 도구는 메인 작업 폴더 하나에만 깐다).
    """
    search = load_search_paths()
    list_root = [find_tool_root(VCPKG_TOOL_DESC, search), get_main_working_tree(get_project_root()) / str(search[KEY_VCPKG_TOOLS_SUBDIR])]
    for root in list_root:
        if root is not None and _has_vcpkg_executable(Path(root)):
            return Path(root) / vcpkg_file_name()
    return None


def _run_bootstrap_script(vcpkg_root: Path) -> bool:
    """이미 있는 vcpkg 트리에서 이 OS 의 bootstrap 스크립트만 돌립니다(클론 · 지우기 없음). 성공하면 True 입니다."""
    bootstrap = vcpkg_root / ("bootstrap-vcpkg.bat" if platform_key() == "windows" else "bootstrap-vcpkg.sh")
    if not bootstrap.is_file():
        sys.stderr.write(f"[Vcpkg Error] bootstrap script missing: {bootstrap}\n")
        return False
    print(f"[Vcpkg] Running {bootstrap.name} in {vcpkg_root} (no current vcpkg executable for this OS)...", file=sys.stderr)
    process = run_process(platform_script_command(bootstrap), cwd=vcpkg_root)
    if process.return_code != 0 or not _has_vcpkg_executable(vcpkg_root):
        sys.stderr.write(f"[Vcpkg Error] bootstrap failed (exit {process.return_code}):\n"
                         f"{process.stderr.strip() or process.stdout.strip()}\n")
        return False
    return True


def _bootstrap_vcpkg(tools_dir: Path, git_url: str, git_commit: str, git_exe: str) -> bool:
    """
    vcpkg Git 저장소를 Tools/vcpkg로 클론하고 bootstrap 스크립트를 실행하여 빌드 환경을 구축합니다.

    Returns:
        부트스트랩 성공 시 True, 실패 시 False
    """
    tools_dir.parent.mkdir(parents=True, exist_ok=True)
    _remove_incomplete_vcpkg_tree(tools_dir)

    print(f"[Vcpkg] Cloning into {tools_dir}...", file=sys.stderr)
    print(f"[Vcpkg] Using git: {git_exe}", file=sys.stderr)

    clone = run_git(["clone", git_url, str(tools_dir)])
    if clone.return_code != 0:
        sys.stderr.write(
            f"[Vcpkg Error] git clone failed:\n{clone.stderr.strip() or clone.stdout.strip()}\n"
        )
        _remove_incomplete_vcpkg_tree(tools_dir)
        return False

    try:
        checkout_pin_commit(tools_dir, git_commit, shallow=False)   # 판 데이터베이스가 git 이력을 읽으므로 얕게 받지 않는다
    except RuntimeError as error:
        sys.stderr.write(f"[Vcpkg Error] {error}\n")
        _remove_incomplete_vcpkg_tree(tools_dir)
        return False

    bootstrap_name = "bootstrap-vcpkg.bat" if platform_key() == "windows" else "bootstrap-vcpkg.sh"
    bootstrap = tools_dir / bootstrap_name
    bootstrap_cmd = platform_script_command(bootstrap)

    if not bootstrap.is_file():
        sys.stderr.write(f"[Vcpkg Error] bootstrap script missing: {bootstrap}\n")
        _remove_incomplete_vcpkg_tree(tools_dir)
        return False

    print(f"[Vcpkg] Running {bootstrap.name}...", file=sys.stderr)
    bootstrap_process = run_process(bootstrap_cmd, cwd=tools_dir)
    if bootstrap_process.return_code != 0:
        sys.stderr.write(
            f"[Vcpkg Error] bootstrap failed (exit {bootstrap_process.return_code}):\n"
            f"{bootstrap_process.stderr.strip() or bootstrap_process.stdout.strip()}\n"
        )
        _remove_incomplete_vcpkg_tree(tools_dir)
        return False

    if not is_vcpkg_root(tools_dir):
        sys.stderr.write("[Vcpkg Error] bootstrap finished but vcpkg.cmake is missing.\n")
        _remove_incomplete_vcpkg_tree(tools_dir)
        return False
    return True


def setup_vcpkg(allow_bootstrap: bool = False) -> Path | None:
    """
    시스템 또는 프로젝트 내에서 vcpkg 경로를 탐색하고, 필요한 경우 새로 부트스트랩합니다.

    Args:
        allow_bootstrap: True일 경우 vcpkg가 없으면 Tools/vcpkg에 자동으로 clone 및 빌드합니다.
            False여도 SearchPaths.vcpkg_auto_bootstrap / SW_VCPKG_AUTO_BOOTSTRAP 이면 허용됩니다.

    Returns:
        탐색된 vcpkg 경로(Path 객체). 찾지 못한 경우 None을 반환합니다.
    """
    search = load_search_paths()
    tools_dir = resolve_tools_subdir(KEY_VCPKG_TOOLS_SUBDIR, search)
    if found_root := find_tool_root(VCPKG_TOOL_DESC, search):
        if found_root == tools_dir:
            git_commit = resolve_vcpkg_commit()
            if ensure_git_on_path() is None:
                raise RuntimeError(f"[Vcpkg] git not found — cannot check that {tools_dir} is at {git_commit}")
            checkout_pin_commit(tools_dir, git_commit, shallow=False)
            print(f"[Vcpkg] Using project kit: {tools_dir}", file=sys.stderr)
        # 다른 OS 에서 부트스트랩한 트리면 이 OS 의 실행 파일이 없다. 설치를 요청받았으면 그 자리에서 부트스트랩하고, 아니면 알리기만 한다
        # (CMake 툴체인이 configure 때 스스로 부트스트랩한다). 프로젝트가 고정한 트리는 실행 파일의 판도 맞춘다(바깥 vcpkg 는 사용자의 것이라 건드리지 않는다).
        is_usable = is_vcpkg_executable_current(tools_dir) if found_root == tools_dir else _has_vcpkg_executable(Path(found_root))
        if not is_usable:
            if auto_bootstrap_enabled(allow_bootstrap, KEY_VCPKG_AUTO_BOOTSTRAP, ENV_SW_VCPKG_AUTO_BOOTSTRAP, search=search):
                if not _run_bootstrap_script(Path(found_root)):
                    return None
            else:
                sys.stderr.write(f"[Vcpkg] {found_root} has no current vcpkg executable for this OS — "
                                 "run py -3 -m Scripts setup --install to bootstrap it here (CMake configure also bootstraps it).\n")
        return Path(record_engine_path(KEY_VCPKG_ROOT, found_root))

    if not auto_bootstrap_enabled(
        allow_bootstrap,
        KEY_VCPKG_AUTO_BOOTSTRAP,
        ENV_SW_VCPKG_AUTO_BOOTSTRAP,
        search=search,
    ):
        sys.stderr.write(
            "[Vcpkg] vcpkg not found. Set VCPKG_ROOT, use Tools/vcpkg, "
            "or py -3 -m Scripts setup --install / vcpkg_auto_bootstrap / SW_VCPKG_AUTO_BOOTSTRAP.\n"
        )
        return None

    git_exe = ensure_git_on_path()
    if git_exe is None:
        sys.stderr.write(
            "[Vcpkg Error] git not found on PATH (or typical Git for Windows locations).\n"
            "  Install Git for Windows, or add git to PATH, then re-run CMake configure / "
            "py -3 -m Scripts setup --install.\n"
        )
        return None

    git_url = str(search[KEY_VCPKG_GIT_URL])
    git_commit = resolve_vcpkg_commit()
    if not _bootstrap_vcpkg(tools_dir, git_url, git_commit, git_exe):
        return None
    return Path(record_engine_path(KEY_VCPKG_ROOT, tools_dir))


# ------------------------------------------------------------------------------
# 웹 · Android 빌드 도구를 Tools/ 아래에 받는다(LLVM · Ninja 와 같은 자리, .gitignore 대상).
# 판과 주소는 Config/Environment/SearchPaths.defaults.json 이 정본이다.
#
#   py -3 -m Scripts setup --platform web|android|all   # 명령은 setup 하나다(setup.py)
#
# 라이브러리(Dawn · Tint)는 여기가 아니라 ThirdParty/dawn 이 vcpkg 로 받는다.
# 프리셋은 JSON 이라 이 설정을 읽지 못한다. NDK 판이 경로에 한 번 더 적히므로 `setup` 이 돌 때마다 둘이 같은지 본다(require_presets_match).
# ------------------------------------------------------------------------------
#!/usr/bin/env python3


PRESET_FILE = get_project_root() / CMAKE_PRESETS_FILE


def _find_jdk_home(root: Path) -> Path | None:
    """@p root 아래 다 푼 JDK 의 홈(`<판 폴더>`, `lib/modules` 가 있다). 없으면 None."""
    return next((modules.parents[1] for modules in sorted(root.glob("*/lib/modules")) if modules.is_file()), None)


def _require_succeeded(result: ProcessResult, what: str) -> None:
    """설치 명령이 지면 멈춘다(`check=True` 와 같은 자리, 반만 깔린 도구로 빌드하지 않는다)."""
    if not result.succeeded:
        raise RuntimeError(f"[PlatformSdk] {what} 실패(종료 {result.return_code}) {result.stderr}".rstrip())


class PlatformSdk:
    """설정 한 벌(SearchPaths)을 읽어 웹 · Android 도구를 받는다. 값이 없으면 KeyError 로 멈춘다(폴백 없음)."""

    def __init__(self) -> None:
        self._search = load_search_paths()
        # 받는 표의 열쇠는 LLVM · Ninja 와 같다 — Linux 는 CPU 마다 갈린다. JDK · Android 명령줄 도구는 x64 판만 있어 ARM64 Linux 에서는 x64 것을 받지 않고 `require` 가 멈춘다.
        self._host_key = download_key()

    def require(self, key: str) -> str:
        value = self._search.get(key)
        if not value:
            raise KeyError(f"[Config Error] Missing required key '{key}' in SearchPaths config")
        if isinstance(value, dict):
            value = value.get(self._host_key)
            if not value:
                raise KeyError(f"[Config Error] '{key}' has no '{self._host_key}' entry")
        return str(value)

    def install_web(self) -> Path:
        root = resolve_tools_subdir("emsdk_tools_subdir", self._search)
        version = self.require("emsdk_version")
        commit = require_commit_sha(self.require("emsdk_git_commit"), "PlatformSdk")
        if not (root / ".git").is_dir():
            root.mkdir(parents=True, exist_ok=True)
            run_git_or_raise(["init", "-q", str(root)])
            run_git_or_raise(["-C", str(root), "remote", "add", "origin", self.require("emsdk_git_url")])
        checkout_pin_commit(root, commit, shallow=True)
        tool = str(root / ("emsdk.bat" if is_windows_host() else "emsdk"))
        for action in ("install", "activate"):
            _require_succeeded(run_process([tool, action, version], cwd=root, capture=False), f"emsdk {action} {version}")
        print(f"[PlatformSdk] emsdk {version}: {root}")
        return root

    def install_jdk(self) -> Path:
        """
        `Tools/<jdk>` 에 JDK 를 받아 그 홈(`<판 폴더>`)을 돌려준다. 빈 임시 폴더에 다 푼 뒤 이름을 바꿔 옮긴다(`setup_render_doc` 과 같다) — 제자리에 풀다 끊기면
        `bin/java` 만 있는 반쪽 JDK 가 남고, `bin/java` 로 판정하면 다음 실행이 그것을 설치로 본다. 설치 판정은 다 푼 JDK 에만 있는 `lib/modules` 다.
        """
        root = resolve_tools_subdir("jdk_tools_subdir", self._search)
        folder_name = f"jdk-{self.require('jdk_version')}"   # Temurin 압축의 맨 위 폴더 이름
        if (home := _find_jdk_home(root)) is not None and home.name == folder_name:
            return home
        if root.exists() and any(root.iterdir()):   # 사람이 둔 것일 수 있다 — 지우지 않고 멈춘다
            raise RuntimeError(f"[PlatformSdk] {root} 가 있지만 다 푼 {folder_name}(lib/modules)가 없습니다. 폴더를 치운 뒤 다시 설치하세요")
        url = self.require("jdk_download_urls")
        archive = ensure_cached_download(url, tools_cache_dir() / f"jdk-{self.require('jdk_version').replace('+', '_')}-{self._host_key}{'.zip' if is_windows_host() else '.tar.gz'}",
                                         self.require("jdk_sha256"), label="JDK")
        staging = root.with_name(f"_{root.name}_staging")   # 같은 볼륨이라 rename 이 한 번에 옮긴다
        shutil.rmtree(staging, ignore_errors=True)
        extract_archive_safe(archive, staging)
        if _find_jdk_home(staging) is None:
            raise RuntimeError(f"[PlatformSdk] JDK 압축에 <판>/lib/modules 가 없습니다: {archive}")
        if root.exists():
            root.rmdir()   # 위에서 빈 폴더임을 봤다
        staging.rename(root)
        return _find_jdk_home(root)

    def install_android(self) -> Path:
        java_home = self.install_jdk()
        root = resolve_tools_subdir("android_sdk_tools_subdir", self._search)
        latest = root / "cmdline-tools" / "latest"
        # 폴더 이름(`latest`)에 판이 없어, 푼 압축본의 SHA-256 을 안에 적고 고정 값과 견준다.
        archive_sha256 = self.require("android_cmdline_tools_sha256")
        stamp = latest / ".sw_archive_sha256"
        if latest.is_dir() and (not stamp.is_file() or stamp.read_text(encoding="utf-8") != archive_sha256):
            raise RuntimeError(f"[PlatformSdk] {latest} 는 고정한 cmdline-tools 판이 아닙니다. 폴더를 치운 뒤 다시 설치하세요")
        if not latest.is_dir():
            archive = ensure_cached_download(self.require("android_cmdline_tools_urls"), tools_cache_dir() / f"android-cmdline-tools-{self._host_key}.zip",
                                             archive_sha256, label="Android")
            staging = root / "cmdline-tools" / "_staging"
            shutil.rmtree(staging, ignore_errors=True)
            extract_archive_safe(archive, staging)
            (staging / "cmdline-tools" / stamp.name).write_text(archive_sha256, encoding="utf-8")
            (staging / "cmdline-tools").rename(latest)
            shutil.rmtree(staging, ignore_errors=True)
        # sdkmanager 는 Android CLI(`android sdk`)로 넘기는 껍데기가 됐고, Windows 배치 인자 분리가 `ndk;<판>` 의 `;` 를 끊어 "not found" 를 내고도 0 으로 끝났다.
        # 새 CLI 를 셸 없이 부르고(꾸러미 경로는 `/`), 끝나면 폴더를 대조한다 — 종료 코드만 믿지 않는다.
        android_cli = latest / "bin" / ("android.exe" if is_windows_host() else "android")
        env = dict(os.environ, JAVA_HOME=str(java_home))
        packages = {
            f"ndk/{self.require('android_ndk_version')}": root / "ndk" / self.require("android_ndk_version"),
            f"platforms/android-{self.require('android_platform')}": root / "platforms" / f"android-{self.require('android_platform')}",
            f"build-tools/{self.require('android_build_tools')}": root / "build-tools" / self.require("android_build_tools"),
            "platform-tools": root / "platform-tools",
        }
        _require_succeeded(run_process([android_cli, f"--sdk={root}", "sdk", "install", *packages], capture=False, environment=env), "android sdk install")
        missing = [name for name, folder in packages.items() if not folder.is_dir()]
        if missing:
            raise RuntimeError(f"[PlatformSdk] Android packages not installed after `android sdk install`: {', '.join(missing)}")
        print(f"[PlatformSdk] Android SDK: {root} (NDK {self.require('android_ndk_version')}, JDK {java_home})")
        return root


    def require_presets_match(self) -> None:
        """프리셋의 Tools 경로가 설정의 판 · 폴더와 같은지 봅니다. 다르면 ValueError 로 멈춘다(엉뚱한 NDK · emsdk 로 짓지 않게)."""
        list_preset = require_value(require_config(PRESET_FILE), "configurePresets", list, PRESET_FILE)
        presets = {preset["name"]: preset for preset in list_preset}
        ndk_home = f"${{sourceDir}}/{self.require('android_sdk_tools_subdir')}/ndk/{self.require('android_ndk_version')}"
        emsdk_home = f"${{sourceDir}}/{self.require('emsdk_tools_subdir')}"
        list_expected = [
            ("Android-Shipping", "environment", "ANDROID_NDK_HOME", ndk_home),
            ("Web-Shipping", "environment", "EMSDK", emsdk_home),
        ]
        list_mismatch = []
        for preset_name, section, key, expected in list_expected:
            actual = presets[preset_name][section][key]
            if actual != expected:
                list_mismatch.append(f"{preset_name}.{section}.{key} = {actual} (expected {expected})")
        if list_mismatch:
            raise ValueError("[PlatformSdk] CMakePresets.json does not match Config/Environment/SearchPaths: " + "; ".join(list_mismatch))
        print("[PlatformSdk] presets match the configured emsdk · NDK")
