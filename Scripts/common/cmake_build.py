"""
cmake 구성 · 빌드의 입구 — 워크트리에서는 멈추고(빌드는 메인 작업 폴더 하나), 지어 둔 App 을 돌리기 전 증분 빌드를 한다.
"""

from __future__ import annotations

import functools
import json
import shutil
from pathlib import Path
from typing import Sequence

from common.project_constants import CMAKE_PRESETS_FILE
from common.run_process import ProcessResult, run_process
from common.script_command import CommandError


@functools.lru_cache(maxsize=None)
def read_preset_names(project_root: Path, section: str) -> frozenset[str]:
    """`CMakePresets.json` 의 @p section(`configurePresets` · `buildPresets`)에 있는 프리셋 이름(hidden 은 뺀다)."""
    data = json.loads((project_root / CMAKE_PRESETS_FILE).read_text(encoding="utf-8"))
    return frozenset(entry["name"] for entry in data[section] if not entry.get("hidden"))


def require_preset(name: str, section: str, project_root: Path) -> None:
    """@p name 이 @p section 에 없으면 이름과 있는 목록을 적고 멈춘다. cmake 의 "No such preset" 보다 먼저, 무엇이 빠졌는지 알린다."""
    names = read_preset_names(project_root, section)
    if name not in names:
        raise CommandError(f"{CMAKE_PRESETS_FILE} 의 {section} 에 '{name}' 이 없다(있는 것: {', '.join(sorted(names))})")


def find_preset_argument(list_argument: Sequence[str | Path]) -> tuple[str, str] | None:
    """cmake 인자에서 (프리셋 이름, 그 이름을 찾을 절)입니다. `--build` 가 있으면 빌드 프리셋, 없으면 구성 프리셋이다. 프리셋을 쓰지 않으면 None."""
    parts = [str(part) for part in list_argument]
    section = "buildPresets" if "--build" in parts else "configurePresets"
    for index, part in enumerate(parts):
        if part == "--preset" and index + 1 < len(parts):
            return parts[index + 1], section
        if part.startswith("--preset="):
            return part.removeprefix("--preset="), section
    return None


def run_cmake(list_argument: Sequence[str | Path], *, cwd: Path, capture: bool = True) -> ProcessResult:
    """
    cmake 구성 · 빌드의 입구(`cmake --preset` · `cmake --build --preset`). 연결된 워크트리(`.git` 이 파일)에서는 멈춘다 — 빌드는 메인 작업 폴더
    하나에서만 한다(공용 vcpkg · 디스크가 겹친다, 사용자 지시 2026-11-12). 작업자는 코드 → 린트 → 커밋만 하고, 컴파일 · 실행은 통합이 본 트리에서 한다.
    프리셋을 쓰면 그 이름이 `CMakePresets.json` 에 있는지 먼저 본다.
    """
    if (cwd / ".git").is_file():
        raise CommandError(f"워크트리({cwd})에서 cmake {' '.join(str(part) for part in list_argument)} 를 시작하지 않는다 — 빌드 · 구성은 메인 작업 폴더에서만")
    preset = find_preset_argument(list_argument)
    if preset is not None:
        require_preset(*preset, cwd)
    return run_process([find_cmake(), *list_argument], cwd=cwd, capture=capture)


@functools.lru_cache(maxsize=None)
def find_cmake() -> str:
    """PATH 의 cmake 실행 파일. 구성 · 빌드(`run_cmake`)와 `cmake -P` 로 함수를 부르는 스크립트 테스트가 같은 cmake 를 쓴다. 없으면 멈춘다."""
    path = shutil.which("cmake")
    if path is None:
        raise CommandError("PATH 에 cmake 가 없다 — CMake 를 설치하고 bin 폴더를 PATH 에 넣는다")
    return path


def require_preset_build(preset: str, *, cwd: Path) -> None:
    """
    지어 둔 App 으로 무엇을 돌리기 전에 `preset` 을 증분 빌드한다(바뀐 것이 없으면 몇 초). 짓지 않으면 고친 코드 대신 옛 바이너리가 돌아 고친 단계가 다시 지거나,
    모듈 리로드처럼 소스와 바이너리를 견주는 시나리오가 거짓으로 진다(preflight.sh --from 과 같은 틈). 지면 멈춘다 — 반쯤 지은 바이너리로 돌리지 않는다.
    """
    print(f"{preset} 증분 빌드", flush=True)
    result = run_cmake(["--build", "--preset", preset], cwd=cwd)
    if not result.succeeded:
        raise CommandError("\n".join([line for line in result.stdout.splitlines() if "error" in line or "FAILED" in line][:30] + [f"{preset} 빌드 실패 — 고친 뒤 다시 돌린다"]))
