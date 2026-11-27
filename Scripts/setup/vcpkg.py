#!/usr/bin/env python3
"""
Scripts/setup/vcpkg.py

vcpkg: VCPKG_ROOT → PATH → vcpkg_search_roots → Tools/vcpkg → opt-in clone.

  python3 Scripts/setup/vcpkg.py
  python3 Scripts/setup/vcpkg.py --install
"""

from __future__ import annotations

import argparse
import json
import shutil
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from common.command import Command, ScriptContext  # noqa: E402
from common.tool_download import resolve_tools_subdir
from common.toolchain_config import auto_bootstrap_enabled, load_search_paths, record_engine_path
from common.project_constants import (
    ENV_SW_VCPKG_AUTO_BOOTSTRAP,
    KEY_VCPKG_AUTO_BOOTSTRAP,
    KEY_VCPKG_GIT_COMMIT,
    KEY_VCPKG_GIT_URL,
    KEY_VCPKG_ROOT,
    KEY_VCPKG_SEARCH_ROOTS,
    KEY_VCPKG_TOOLS_SUBDIR,
)
from common.git import checkout_pin_commit, ensure_git_on_path, get_main_working_tree, require_commit_sha, run_git
from common.host_platform import platform_key, platform_script_command
from common.paths import get_project_root
from common.run_process import run_process
from common.tool_search import is_vcpkg_root
from setup.toolchain_detect import ToolDesc, find_tool_root
from common.exit_code import ExitCode  # noqa: E402

VCPKG_TOOL_DESC = ToolDesc(
    name="Vcpkg",
    tools_subdir_key=KEY_VCPKG_TOOLS_SUBDIR,
    search_roots_key=KEY_VCPKG_SEARCH_ROOTS,
    bin_names=("vcpkg.exe", "vcpkg"),
    env_vars=("VCPKG_ROOT", "VCPKG_INSTALLATION_ROOT"),
    validate_func=is_vcpkg_root,
)


def _resolve_vcpkg_commit(search: dict) -> str:
    """
    Tools/vcpkg 를 고정할 커밋입니다. `vcpkg_git_commit` 이 비었거나 커밋 sha 가 아니면 멈춥니다(폴백 없음).
    저장소 루트 `vcpkg.json` 의 `builtin-baseline` 과 다르면 멈춥니다. 기준선보다 오래된 체크아웃은 configure 가 "no version database entry" 로 지고,
    새 체크아웃은 PC 마다 다른 포트 판을 쓰게 되므로 둘을 함께 올립니다.
    """
    commit = require_commit_sha(search.get(KEY_VCPKG_GIT_COMMIT), "Vcpkg")
    manifest_path = Path(__file__).resolve().parents[2] / "vcpkg.json"
    baseline = str(json.loads(manifest_path.read_text(encoding="utf-8"))["builtin-baseline"]).strip().lower()
    if commit != baseline:
        raise RuntimeError(f"[Vcpkg] {KEY_VCPKG_GIT_COMMIT} ({commit}) differs from vcpkg.json builtin-baseline ({baseline}) — bump both together")
    return commit


def _remove_incomplete_vcpkg_tree(tools_dir: Path) -> None:
    """다운로드나 부트스트랩 도중 중단되어 불완전하게 남은 Tools/vcpkg 디렉터리를 삭제하여 정리합니다."""
    if not tools_dir.exists():
        return
    if is_vcpkg_root(tools_dir):
        return
    print(f"[Vcpkg] Removing incomplete vcpkg tree: {tools_dir}", file=sys.stderr)
    shutil.rmtree(tools_dir, ignore_errors=True)


def _vcpkg_file_name() -> str:
    return "vcpkg.exe" if platform_key() == "windows" else "vcpkg"


def has_vcpkg_executable(vcpkg_root: Path) -> bool:
    """
    이 OS 의 vcpkg 실행 파일(윈도우 `vcpkg.exe`, 그 밖 `vcpkg`)이 루트에 있는지 봅니다.

    `is_vcpkg_root` 는 `vcpkg.cmake` 만 본다 — 윈도우에서 부트스트랩한 트리를 리눅스에서 쓰면 그 파일은 있지만 리눅스 실행 파일은 없다.
    """
    return (vcpkg_root / _vcpkg_file_name()).is_file()


def find_vcpkg_executable() -> Path | None:
    """
    이 OS 의 vcpkg 실행 파일 — 설치 · 부트스트랩하지 않고 찾기만 한다(포맷 검사가 부른다). `find_tool_root` 의 순서, 없으면 메인 작업 폴더의 `Tools/vcpkg`
    (연결된 워크트리에는 Tools 가 없고, 빌드 도구는 메인 작업 폴더 하나에만 깐다).
    """
    search = load_search_paths()
    list_root = [find_tool_root(VCPKG_TOOL_DESC, search), get_main_working_tree(get_project_root()) / str(search[KEY_VCPKG_TOOLS_SUBDIR])]
    for root in list_root:
        if root is not None and has_vcpkg_executable(Path(root)):
            return Path(root) / _vcpkg_file_name()
    return None


def _run_bootstrap_script(vcpkg_root: Path) -> bool:
    """이미 있는 vcpkg 트리에서 이 OS 의 bootstrap 스크립트만 돌립니다(클론 · 지우기 없음). 성공하면 True 입니다."""
    bootstrap = vcpkg_root / ("bootstrap-vcpkg.bat" if platform_key() == "windows" else "bootstrap-vcpkg.sh")
    if not bootstrap.is_file():
        sys.stderr.write(f"[Vcpkg Error] bootstrap script missing: {bootstrap}\n")
        return False
    print(f"[Vcpkg] Running {bootstrap.name} in {vcpkg_root} (no vcpkg executable for this OS)...", file=sys.stderr)
    process = run_process(platform_script_command(bootstrap), cwd=vcpkg_root)
    if process.return_code != 0 or not has_vcpkg_executable(vcpkg_root):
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
            False여도 search_paths.vcpkg_auto_bootstrap / SW_VCPKG_AUTO_BOOTSTRAP 이면 허용됩니다.

    Returns:
        탐색된 vcpkg 경로(Path 객체). 찾지 못한 경우 None을 반환합니다.
    """
    search = load_search_paths()
    tools_dir = resolve_tools_subdir(KEY_VCPKG_TOOLS_SUBDIR, search)
    if found_root := find_tool_root(VCPKG_TOOL_DESC, search):
        if found_root == tools_dir:
            git_commit = _resolve_vcpkg_commit(search)
            if ensure_git_on_path() is None:
                raise RuntimeError(f"[Vcpkg] git not found — cannot check that {tools_dir} is at {git_commit}")
            checkout_pin_commit(tools_dir, git_commit, shallow=False)
            print(f"[Vcpkg] Using project kit: {tools_dir}", file=sys.stderr)
        # 다른 OS 에서 부트스트랩한 트리면 이 OS 의 실행 파일이 없다. 설치를 요청받았으면 그 자리에서 부트스트랩하고, 아니면 알리기만 한다
        # (CMake 툴체인이 configure 때 스스로 부트스트랩한다).
        if not has_vcpkg_executable(Path(found_root)):
            if auto_bootstrap_enabled(allow_bootstrap, KEY_VCPKG_AUTO_BOOTSTRAP, ENV_SW_VCPKG_AUTO_BOOTSTRAP, search=search):
                if not _run_bootstrap_script(Path(found_root)):
                    return None
            else:
                sys.stderr.write(f"[Vcpkg] {found_root} has no vcpkg executable for this OS — "
                                 "run with --install to bootstrap it here (CMake configure also bootstraps it).\n")
        return Path(record_engine_path(KEY_VCPKG_ROOT, found_root))

    if not auto_bootstrap_enabled(
        allow_bootstrap,
        KEY_VCPKG_AUTO_BOOTSTRAP,
        ENV_SW_VCPKG_AUTO_BOOTSTRAP,
        search=search,
    ):
        sys.stderr.write(
            "[Vcpkg] vcpkg not found. Set VCPKG_ROOT, use Tools/vcpkg, "
            "or --install / vcpkg_auto_bootstrap / SW_VCPKG_AUTO_BOOTSTRAP.\n"
        )
        return None

    git_exe = ensure_git_on_path()
    if git_exe is None:
        sys.stderr.write(
            "[Vcpkg Error] git not found on PATH (or typical Git for Windows locations).\n"
            "  Install Git for Windows, or add git to PATH, then re-run CMake configure / "
            "Scripts/setup/vcpkg.py --install.\n"
        )
        return None

    git_url = str(search[KEY_VCPKG_GIT_URL])
    git_commit = _resolve_vcpkg_commit(search)
    if not _bootstrap_vcpkg(tools_dir, git_url, git_commit, git_exe):
        return None
    return Path(record_engine_path(KEY_VCPKG_ROOT, tools_dir))


class VcpkgCommand(Command):
    name = "vcpkg"
    help = "vcpkg 탐색 및 부트스트랩"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument(
            "--install",
            action="store_true",
            help="If not found, git clone + bootstrap under Tools/vcpkg",
        )

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        resolved_path = setup_vcpkg(allow_bootstrap=args.install)
        if resolved_path:
            print(resolved_path.as_posix())
            return ExitCode.PASSED
        sys.stderr.write("[Vcpkg Error] vcpkg not found\n")
        return ExitCode.FAILURE


if __name__ == "__main__":
    sys.exit(VcpkgCommand.main())
