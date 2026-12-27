#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Scripts/common/host_platform.py

스크립트가 도는 호스트 OS 의 한 자리다. 실행 파일 · 공유 라이브러리 이름, 표의 플랫폼 열쇠는 여기 표에서 읽는다.

왜 한 자리인가. 스크립트마다 `sys.platform == "win32"` · `os.name` · `platform.system()` 을 따로 물으면 `else` 가 "Windows 가 아니면 Linux" 를
가정해, 표에 없는 호스트(macOS 등)에서 Linux 가지를 조용히 탔다. 호스트는 이 표의 줄만 될 수 있고 없으면 들여올 때 멈춘다 —
그래서 `is_windows_host()` 의 `else` 는 표의 나머지 줄(지금 Linux)이다. 다른 곳에서 OS 를 직접 물으면 린트(`platform_chains.py`)가 막는다.
CMake 쪽의 같은 자리는 `cmake/Modules/Config/TargetPlatform.cmake` 의 플랫폼 표다(대상 플랫폼 `SW_PLATFORM_NAME`).
"""

from __future__ import annotations

import os
import re
import sys
from dataclasses import dataclass
from pathlib import Path


@dataclass(frozen=True)
class HostTraits:
    """호스트 OS 한 줄."""
    name: str                   # 사람이 읽는 이름("Windows" · "Linux")
    key: str                    # 설정 표(SearchPaths.json 등)의 열쇠("windows" · "linux")
    executable_suffix: str       # 실행 파일 접미사
    shared_library_prefix: str    # 공유 라이브러리 접두사(POSIX 의 lib)
    shared_library_suffix: str    # 공유 라이브러리 확장자
    path_separator: str          # 환경 변수 PATH 의 구분자


# 열쇠는 `sys.platform` 이다. `platform.system()` 은 Windows 의 Python 3.12+ 에서 WMI 를 거쳐 import 마다 느리다.
MAP_HOST_TRAITS: dict[str, HostTraits] = {
    "win32": HostTraits("Windows", "windows", ".exe", "", ".dll", ";"),
    "linux": HostTraits("Linux", "linux", "", "lib", ".so", ":"),
}


def _resolve_host_traits() -> HostTraits:
    """지금 호스트의 줄이다. 표에 없으면 멈춘다(폴백하지 않는다)."""
    system_name = sys.platform
    if system_name not in MAP_HOST_TRAITS:
        raise RuntimeError(f"[HostPlatform] 지원하지 않는 호스트 OS '{system_name}' — Scripts/common/host_platform.py 표에 줄을 더한다")
    return MAP_HOST_TRAITS[system_name]


HOST: HostTraits = _resolve_host_traits()


def is_windows_host() -> bool:
    """Windows 호스트면 True 다. 아니면 표의 나머지 줄(Linux)이다."""
    return HOST.name == "Windows"


def host_machine() -> str:
    """호스트 CPU 아키텍처(소문자: `amd64` · `arm64` · `x86_64` · `aarch64`). 환경에 없으면 멈춘다."""
    # `platform.machine()` 은 Windows 에서 WMI 를 물어 50~150 ms 걸린다. 표준 라이브러리도 WMI 가 없을 때 이 환경 변수를 읽는다.
    if is_windows_host():
        return os.environ["PROCESSOR_ARCHITECTURE"].lower()
    return os.uname().machine.lower()


def read_available_commit_bytes() -> int:
    """
    남은 커밋 메모리(바이트). Windows 는 커밋 한도에서 이미 커밋된 양을 뺀 값(GlobalMemoryStatusEx 의 ullAvailPageFile)이다. 할당은 물리 RAM 이 남아도
    커밋 한도에서 진다. Linux 는 /proc/meminfo 의 MemAvailable 이다. 못 읽으면 멈춘다.
    """
    if is_windows_host():
        import ctypes

        class MemoryStatusEx(ctypes.Structure):
            _fields_ = [("dwLength", ctypes.c_ulong), ("dwMemoryLoad", ctypes.c_ulong), *((name, ctypes.c_ulonglong) for name in (
                "ullTotalPhys", "ullAvailPhys", "ullTotalPageFile", "ullAvailPageFile", "ullTotalVirtual", "ullAvailVirtual", "ullAvailExtendedVirtual"))]

        status = MemoryStatusEx()
        status.dwLength = ctypes.sizeof(MemoryStatusEx)
        if not ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status)):
            raise RuntimeError(f"[HostPlatform] GlobalMemoryStatusEx 가 졌다(오류 {ctypes.GetLastError()})")
        return status.ullAvailPageFile
    for line in Path("/proc/meminfo").read_text(encoding="utf-8").splitlines():
        if line.startswith("MemAvailable:"):
            return int(line.split()[1]) * 1024
    raise RuntimeError("[HostPlatform] /proc/meminfo 에 MemAvailable 이 없다")


def limit_process_memory(limit_bytes: int) -> None:
    """
    이 프로세스와 앞으로 띄울 자식마다의 커밋 한도를 @p limit_bytes 로 묶는다(되돌리지 못한다). 넘는 할당은 실패한다. 엔진은 이 한도를 기기 메모리로 읽는다(C++ `JobObjectLimit::readMemoryLimit`).
    자식을 띄운 뒤 넣으면 그 사이의 할당이 새므로, 이 프로세스가 먼저 들어가 물려준다.
    출처: https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-jobobject_basic_limit_information (JOB_OBJECT_LIMIT_PROCESS_MEMORY 는 확장 구조체가 필요하다)
    """
    if not is_windows_host():
        # rlimit 은 엔진이 읽지 않고 주소 예약까지 센다. cgroup 은 권한이 있는 쪽이 만들어야 해서 밖에서 건다.
        raise RuntimeError("[HostPlatform] Linux 의 메모리 상한은 cgroup 으로 건다 - `systemd-run --user --scope -p MemoryMax=<바이트> <명령>`")
    import ctypes
    from ctypes import wintypes

    class BasicLimit(ctypes.Structure):
        _fields_ = [("PerProcessUserTimeLimit", ctypes.c_int64), ("PerJobUserTimeLimit", ctypes.c_int64), ("LimitFlags", wintypes.DWORD), ("MinimumWorkingSetSize", ctypes.c_size_t),
                    ("MaximumWorkingSetSize", ctypes.c_size_t), ("ActiveProcessLimit", wintypes.DWORD), ("Affinity", ctypes.c_size_t), ("PriorityClass", wintypes.DWORD), ("SchedulingClass", wintypes.DWORD)]

    class ExtendedLimit(ctypes.Structure):
        _fields_ = [("BasicLimitInformation", BasicLimit), ("IoInfo", ctypes.c_uint64 * 6), ("ProcessMemoryLimit", ctypes.c_size_t), ("JobMemoryLimit", ctypes.c_size_t),
                    ("PeakProcessMemoryUsed", ctypes.c_size_t), ("PeakJobMemoryUsed", ctypes.c_size_t)]

    limit_process_memory_flag, extended_limit_class = 0x00000100, 9
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.CreateJobObjectW.restype = kernel32.GetCurrentProcess.restype = wintypes.HANDLE
    kernel32.CreateJobObjectW.argtypes = (ctypes.c_void_p, wintypes.LPCWSTR)
    kernel32.SetInformationJobObject.argtypes = (wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD)
    kernel32.AssignProcessToJobObject.argtypes = (wintypes.HANDLE, wintypes.HANDLE)
    limit = ExtendedLimit()
    limit.BasicLimitInformation.LimitFlags = limit_process_memory_flag
    limit.ProcessMemoryLimit = limit_bytes
    job = kernel32.CreateJobObjectW(None, None)   # 닫지 않는다. 안의 프로세스가 끝나면 함께 사라진다
    if not job or not kernel32.SetInformationJobObject(job, extended_limit_class, ctypes.byref(limit), ctypes.sizeof(limit)) \
            or not kernel32.AssignProcessToJobObject(job, kernel32.GetCurrentProcess()):
        raise RuntimeError(f"[HostPlatform] 메모리 상한 {limit_bytes} 바이트를 걸지 못했다(오류 {ctypes.get_last_error()})")


def is_process_alive(pid: int) -> bool:
    """
    @p pid 의 프로세스가 아직 돌면 True 다. 있는지 모르면(권한 없음 · 0 이하 pid) 도는 것으로 본다. 지우기 판정이 남의 것을 건드리지 않는 쪽으로 틀리게 하려는 것이다.
    Windows 의 `os.kill(pid, 0)` 은 묻지 않고 끝내므로 핸들의 신호 상태로 본다. pid 는 OS 가 다시 쓰므로 True 는 "그 프로세스" 가 살았다는 뜻이 아니다.
    """
    if pid <= 0:
        return True
    if is_windows_host():
        import ctypes

        kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
        synchronize, error_invalid_parameter, wait_timeout = 0x00100000, 87, 0x102
        handle = kernel32.OpenProcess(synchronize, False, pid)
        if not handle:
            return ctypes.get_last_error() != error_invalid_parameter   # 87 은 그런 pid 가 없다. 나머지(거절)는 있다
        try:
            return kernel32.WaitForSingleObject(handle, 0) == wait_timeout
        finally:
            kernel32.CloseHandle(handle)
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    return True


def create_named_semaphore(name: str, count: int) -> int:
    """이름 있는 세마포어를 @p count 개가 찬 채로 만들고 그 핸들을 돌려준다(Windows). 핸들은 닫지 않는다. 이 프로세스가 끝나면 OS 가 닫고 이름도 사라진다."""
    import ctypes

    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.CreateSemaphoreW.restype = ctypes.c_void_p
    kernel32.CreateSemaphoreW.argtypes = (ctypes.c_void_p, ctypes.c_long, ctypes.c_long, ctypes.c_wchar_p)
    handle = kernel32.CreateSemaphoreW(None, count, count, name)
    if not handle:
        raise RuntimeError(f"[HostPlatform] CreateSemaphoreW({name}) 가 졌다(오류 {ctypes.get_last_error()})")
    return handle


def executable_name(stem: str) -> str:
    """호스트의 실행 파일 이름(`App` → `App.exe`)."""
    return f"{stem}{HOST.executable_suffix}"


def platform_key() -> str:
    """
    현재 시스템에 대한 플랫폼 키('windows', 'linux')를 반환합니다.
    """
    return HOST.key


#: Linux 의 CPU(`uname -m`) → 받는 도구 표의 열쇠. 표에 없는 CPU 는 x64 판으로 대신하지 않고 멈춘다.
MAP_LINUX_DOWNLOAD_KEY: dict[str, str] = {"x86_64": "linux", "amd64": "linux", "aarch64": "linux-arm64", "arm64": "linux-arm64"}


def download_key() -> str:
    """받는 도구(LLVM · Ninja) 표의 열쇠입니다. Linux 는 CPU 마다 판이 갈리고(`linux` = x86_64, `linux-arm64`), Windows 는 `windows` 하나입니다(Windows ARM 은 대상이 아니다)."""
    if is_windows_host():
        return HOST.key
    machine = host_machine()
    if machine not in MAP_LINUX_DOWNLOAD_KEY:
        raise RuntimeError(f"[HostPlatform] 지원하지 않는 Linux CPU '{machine}' — Scripts/common/host_platform.py MAP_LINUX_DOWNLOAD_KEY")
    return MAP_LINUX_DOWNLOAD_KEY[machine]


def shared_library_names(base_name: str) -> list[str]:
    """
    플랫폼별 동적 라이브러리 파일명 목록을 반환합니다 (.dll, .so).
    """
    if is_windows_host():
        return [f"{base_name}{HOST.shared_library_suffix}"]
    name = base_name if base_name.startswith(HOST.shared_library_prefix) else f"{HOST.shared_library_prefix}{base_name}"
    return [f"{name}{HOST.shared_library_suffix}", f"{name}{HOST.shared_library_suffix}.1"]


def platform_script_command(script_path: str | Path) -> list[str]:
    """
    플랫폼별 쉘 스크립트 실행 명령어 리스트를 반환합니다 (Windows: cmd /c, POSIX: bash).
    """
    resolved = str(script_path)
    if is_windows_host():
        return ["cmd", "/c", resolved]  # .bat · .cmd 는 cmd 만 돌린다(CreateProcess 가 직접 띄우지 못한다)
    return ["bash", resolved]


# 빌드 플랫폼의 정본은 CMake 다 — 이름은 플랫폼 툴체인 파일의 `SW_PLATFORM_NAME="…"`(C++ `sw::build::kPlatformName`), 폴더는 대상 플랫폼 표(`TargetPlatform.cmake`)의 끝 칸.
# 스크립트는 그 글을 읽는다. 따로 표를 두면 `LinuxKernel/` 처럼 한쪽에만 생긴 폴더를 린트 · 문법 검사가 모른다.
PLATFORM_TOOLCHAIN_FOLDER = Path("cmake") / "Toolchain" / "Platform"
PLATFORM_FOLDER_RULE = Path("cmake") / "Modules" / "Config" / "TargetPlatform.cmake"


def list_platform_names(project_root: Path) -> frozenset[str]:
    """빌드 플랫폼 이름(`Windows` · `Linux` · `Android` · `Web`). 하나도 못 읽으면 멈춘다."""
    names = frozenset(name for path in sorted((project_root / PLATFORM_TOOLCHAIN_FOLDER).glob("*.cmake"))
                      for name in re.findall(r'SW_PLATFORM_NAME="(\w+)"', path.read_text(encoding="utf-8")))
    if not names:
        raise RuntimeError(f"{PLATFORM_TOOLCHAIN_FOLDER}: SW_PLATFORM_NAME 정의를 하나도 읽지 못했다 — 꼴이 바뀌었으면 list_platform_names 를 고친다")
    return names


def list_platform_folders(project_root: Path) -> tuple[str, ...]:
    """플랫폼 폴더 이름(`Windows/` · `Posix/` · `LinuxKernel/` …) — 그 구성에서만 짓는 폴더. 표의 줄(`"<이름>|<시스템>|<triplet OS>|<ON·OFF>|<폴더,…>"`)마다 끝 칸을 모으고, 못 읽으면 멈춘다."""
    rows = re.findall(r'^\s*"\w+\|\w+\|\w+\|(?:ON|OFF)\|([\w,]+)"$', (project_root / PLATFORM_FOLDER_RULE).read_text(encoding="utf-8"), re.M)
    folders = tuple(dict.fromkeys(folder for row in rows for folder in row.split(",")))
    if not folders:
        raise RuntimeError(f"{PLATFORM_FOLDER_RULE}: 플랫폼 폴더 규칙을 하나도 읽지 못했다 — 꼴이 바뀌었으면 list_platform_folders 를 고친다")
    return folders
