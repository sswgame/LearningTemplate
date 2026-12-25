"""
Scripts/common/python_packages.py

Scripts 가 쓰는 서드파티 파이썬 패키지(지금 numpy 하나)의 자리. `py -3 -m Scripts setup --install` 이 고정 휠을 `Tools/Python/<인터프리터>` 에 풀고,
`common/__init__.py` 가 그 폴더를 `sys.path` 앞에 올린다. 그래서 numpy 는 `common` 을 import 한 뒤에 import 한다.

모든 스크립트 프로세스가 이 모듈을 읽으므로 머리에서는 가벼운 것만 import 한다.

shortcut: 설치를 돌린 인터프리터 판에만 깔린다. CMake 의 Python3_EXECUTABLE 이 `py -3` 과 다른 판이면 그 파이썬으로 `-m Scripts setup --install` 을 한 번 더
돌려야 한다. 같은 일이 되풀이되면 configure 가 자기 인터프리터에 깔게 한다. 폴더 이름에 CPU 아키텍처가 없어 한 PC 의 x64 · ARM64 파이썬은 번갈아 다시 깐다.
"""

from __future__ import annotations

import sys
from pathlib import Path

from .host_platform import HOST
from .project_constants import DIR_PYTHON_PACKAGES, KEY_NUMPY_WHEEL_SHA256


def _package_dir() -> Path:
    """이 인터프리터의 패키지 폴더."""
    return Path(__file__).resolve().parents[2] / DIR_PYTHON_PACKAGES / f"{sys.implementation.cache_tag}-{HOST.key}"


def add_package_path() -> None:
    """깔린 패키지 폴더를 `sys.path` 앞에 올린다(전역에 깔린 다른 판이 고정 판을 가리지 않게)."""
    folder = _package_dir()
    if folder.is_dir():
        sys.path.insert(0, str(folder))


def _numpy_wheel_parts() -> list[str]:
    """이 인터프리터가 쓸 numpy 휠 이름의 조각. free-threaded 빌드(ABI `cp3XXt`)의 휠은 고정하지 않았다."""
    import sysconfig

    from .pypi_wheel import host_wheel_tags

    if sysconfig.get_config_var("Py_GIL_DISABLED"):
        raise RuntimeError(f"[Numpy] free-threaded 파이썬의 numpy 휠은 고정하지 않았다 ({sys.executable})")
    abi = f"cp{sys.version_info.major}{sys.version_info.minor}"
    return ["numpy-", f"-{abi}-{abi}-", *host_wheel_tags()]


def install_python_packages() -> Path:
    """고정 휠을 `_package_dir()` 에 푼다. 같은 휠이 이미 풀려 있으면 아무것도 하지 않는다."""
    import shutil

    from .pypi_wheel import download_pinned_wheel, find_pinned_wheel
    from .tool_download import extract_archive_safe
    from .toolchain_config import load_search_paths

    hash_by_name = load_search_paths()[KEY_NUMPY_WHEEL_SHA256]
    wheel_name = find_pinned_wheel(hash_by_name, _numpy_wheel_parts())
    folder = _package_dir()
    if (folder / wheel_name).is_file():   # 다 푼 뒤에 옮기므로 이 표시가 있으면 온전하다
        return folder
    wheel = download_pinned_wheel(wheel_name, hash_by_name[wheel_name], label="Numpy")
    staging = folder.with_name(f"_{folder.name}_staging")
    shutil.rmtree(staging, ignore_errors=True)
    extract_archive_safe(wheel, staging)
    (staging / wheel_name).touch()
    if folder.exists():
        shutil.rmtree(folder)
    staging.rename(folder)
    print(f"[Numpy] Installed {folder}")
    return folder
