"""
Scripts/verify/shipping_check.py

배포 이미지(실행 파일 + `Bin/Modules`)와 배포 `Bin` 에 남으면 안 되는 것을 찾는다 — 테스트용 전역 변수 이름 · 개발 등록 이름 · 빌드 기계의 저장소 경로 · 허용 목록 밖 DLL.
까닭과 판정 기준은 아래에 있다.

배포 구성 확인 — 배포 프리셋 둘(클라이언트 · 전용 서버)을 구성 · 빌드하고, 산출물을 잠깐 띄워 기동 · 종료를 본다.
배포 구성에는 테스트 장치(자동화 실행기 · 테스트용 전역 변수)가 없다 — 그래서 실행 인자로 조종하지 않고 운영과 같은 길(창 닫기 · 종료 신호)로 끝낸다.
통합 단계에서 한 번 돌린다(일상 개발 빌드는 Dev 프리셋이라 배포 구성의 컴파일 · 링크 · 쿠킹 결함이 여기서만 드러난다).

| 프리셋 | 띄우는 것 | 통과 |
| --- | --- | --- |
| `Ninja-Shipping`(플레이어 Client 배포본. Linux 호스트는 `Linux-Shipping` — 아래 `Ninja-Shipping` 줄도 같다) | `App -unattended` 가 주 창을 만들면 창을 닫는다(WM_CLOSE) | 그때까지 살아 있고 0 으로 끝난다 |
| `Ninja-Shipping` | `App -unattended` + 배포가 받지 않는 인자 전부(개발 표 `DevOnlyArgumentList.xxx` · `DevToolsArgumentList.xxx` · `FileServeArgumentList.xxx` — `-test` · `-scenario=x` · `-EnableEditor` · `-fileserve=x` …) | 0 이 아닌 코드로 곧 끝나고, 표준 오류에 그 인자마다 모르는 인자 오류가 있다(배포 구성은 그 철자를 등록하지 않는다) |
| `Ninja-Shipping-Server`(Linux 호스트는 `Linux-Shipping-Server`) | `Server -server-config=<운영 포트를 연 사본>` 이 `/readyz` 200 을 답하면 종료 신호(Windows Ctrl+Break · POSIX SIGTERM) | 그때까지 살아 있고 0 으로 끝난다 |
| `Ninja-Shipping-Server`(Windows, 관리자 권한) | `Server -service` 를 이 실행만의 이름으로 등록해 시작하고, RUNNING 이 되면 정지를 청한 뒤 등록을 지운다 | 종료 코드 0 으로 STOPPED 가 되고 등록이 남지 않는다. 권한이 없으면 등록하지 않고 SKIP 으로 적는다 |
| `Ninja-Shipping` | 리플레이 녹화: `App -unattended -replayRecord=<파일> -replayRecordTicks=<REPLAY_RECORD_TICKS>` 가 그 틱을 기록하고 스스로 끝난다 | 0 으로 끝나고 파일이 생겼다 |
| `Ninja-Shipping` | 리플레이 재생 검증: `App -unattended -replay=<녹화 파일> -replayExit` | 스스로 0 으로 끝난다(끝까지 기록과 같은 해시) |
| `Ninja-Shipping` | 리플레이 잘림 거절 · 판 거절: 끝을 자른 사본 · 판 칸을 올린 사본으로 같은 실행 | 11(`LoadError`)로 끝나고 로그에 그 거절 줄이 있다 |

`Ninja-Shipping-Client` 는 띄우지 않는다 — `Ninja-Shipping` 이 대상 종류를 비워 두면 정적 모듈 구성(배포는 늘 정적)은 Client 로 풀려
(`cmake/Modules/Config/BuildOptions.cmake` 의 SW_TARGET_TYPE), `SW_TARGET_TYPE=Client` 하나만 더한 그 프리셋은 같은 구성을 두 번 짓는다(병합 뒤 build 단계 29 분).

배포 `Bin` 에 허용 목록(`ALLOWED_SHIPPING_DLL_NAMES`) 밖의 `.dll` 이 있으면 실패다 — 배포는 실행 파일 하나에 정적으로 링크한다.

배포 실행 파일에 테스트용 전역 변수 이름(`SW_TEST_GLOBAL_VARIABLE` 의 `gv_…`)이 하나라도 남아 있으면 실패다 — 배포 구성에서 그 변수는 상수라
등록(이름 글)도 읽는 분기도 접혀 사라져야 한다. 남았다면 상수 접기가 안 되는 자리(주소를 넘기는 곳 · 쓰는 곳)이니 그 자리를 배포 구성에서 뺀다.
개발 등록(`SW_DEV_COMMAND` · `SW_AUTOMATION_*WATCH` · `SW_DEBUG_HUD_*`)의 이름 글도 같은 방식으로 본다. 런타임 소스가 같은 글을 쓰는 이름은 뺀다.
남았다면 개발 코드가 배포 링크에 든 것이다(Dev · Editor 종류 판정은 `Config/Build/DevFolders.json`).

이름 검사와 경로 검사는 우리가 지은 이미지(실행 파일 + `Bin/Modules`)를 본다. 그 이미지에 빌드 기계의 저장소 경로 글이 있으면 실패다.

배포 도메인(engine · common · 활성 게임)의 리다이렉트 표(에셋 id `<도메인>/redirects.xml`)가 그 도메인의 팩에 들어 있는지도 본다 — 빠지면 다른 에셋으로 대신한 GUID 가
배포본에서만 풀리지 않고, 색인은 표가 없는 도메인을 정상으로 본다.

개발 Release App 기동 확인(`preflight startup-check`, `run_startup_check`)도 같은 띄우기를 `_appStartupSeconds` 시한으로 쓴다(로그 `ShippingCheck.AppStartup.log`).

로그는 `build/<프리셋>/Testing/Logs/ShippingCheck.<이름>.log` 이다. 끝에 로그마다 [Error] · [Warning] 줄을 모아 찍는다 — 기대한 줄이 아닌 [Error] 가 있으면 실패다.

구획 차례: 결과 하나와 로그 줄 판정 → 이미지 · `Bin` 을 훑는 검사 → 띄우는 확인과 묶음 → 웹 묶음 확인(`web-package-check`).

사용법(명령은 묶음 검증의 하위 명령이다 — build 단계가 이것을 부른다):
    py -3 -m Scripts preflight shipping-check                 # 빌드 + 실행
    py -3 -m Scripts preflight shipping-check --skip-build    # 지어 둔 산출물만 띄운다

웹 묶음 확인(`web-package-check`) — Web-Shipping 묶음을 브라우저에서 띄워 기동 · WebGPU · 오류 없음 · 화면 · IDBFS 영속을 한 번에 본다 — 손 확인을 쌓지 않는 웹 확인 절차.

| 단계 | 하는 일 |
| --- | --- |
| package | `web-package` 와 같은 묶음 + 확인 페이지 `check.html`(배포 페이지 `index.html` 에 보고 스크립트만 더한 것) |
| serve | 교차 출처 격리 헤더를 주는 로컬 서버(`IsolatedRequestHandler`) + 보고 받는 끝점 `POST /__swcheck/<종류>` |
| run 1 | 브라우저(Chrome · Edge — `BROWSER_CANDIDATES`, 임시 프로필)로 `check.html?probe=write` — 오디오 워클릿이 첫 샘플을 꺼내면(`AUDIO_STARTED_LINE`, IDBFS 를 붙인 뒤 엔진이 돈다) 두 프레임 뒤 화면을 PNG 로 받고 IDBFS 에 표지 파일을 쓴다 |
| run 2 | 같은 프로필로 다시 띄워 `check.html?probe=read` — 앱이 IDBFS 를 붙인 뒤 표지를 읽어 run 1 의 값과 대조한다(새 세션에 영속 폴더가 살아 있다) |

판정(모두 지나야 통과): `navigator.gpu` 가 있다, 오류 줄(printErr · 창 오류 · 처리 안 된 거부)이 없다, 앱이 확인 전에 끝나지 않았고 시한 안에 확인을 마쳤다, 화면 PNG 를 받았다,
오디오 워클릿이 링에서 샘플을 꺼내기 시작했다(`AUDIO_STARTED_LINE` — 브라우저는 자동 재생 정책을 끄고 띄운다), run 2 가 run 1 의 표지를 읽었다. 로그 · 화면은 `<묶음>/check/` 에 남는다(`run1.log` · `run2.log` · `screen.png`).
입력은 `--scenario` 로 본다 — 배포 빌드에는 시나리오 실행기가 없어 개발 빌드(Web-Release, 시나리오를 담아 쿠킹한 팩)를 한 번 띄우고, 시나리오가 DOM 이벤트(`DispatchDOMEvent`)를 내
감시 값으로 판정한다. 앱의 종료 코드(`Config/Build/ProcessExitCodes.json`)가 0 이고 오류 줄이 없으면 통과다(건너뜀 13 도 실패 — 웹에서 볼 수 없었다는 뜻이다).
브라우저는 헤드리스(--headless=new --enable-unsafe-webgpu)로 띄운다. 페이지가 WebGPU 어댑터를 받았는지 알리고(`adapter` 보고), 헤드리스에서 못 받는 기계면
창을 띄워(headed) 처음부터 다시 돈다 — 손으로 `--headed` 를 고를 일이 없다(`--headed` 는 처음부터 창을 띄운다).

사용법:
    py -3 -m Scripts web-package-check
    py -3 -m Scripts web-package-check --skip-package --headed
    py -3 -m Scripts web-package-check --scenario dev/game/automation/testbed/web/dom_input.scenario.xml
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass, field, replace
import functools
import json
import os
from pathlib import Path
import re
import secrets
import shutil
import signal
import socket
import subprocess
import tempfile
import threading
import time
from typing import Callable
import urllib.request

from common.cpp_text import DEV_COMMAND, DEV_HUD, DEV_WATCH, find_dev_registrations
from common.host_platform import executable_name, is_windows_host
from common.project_constants import ENGINE_CPP_TABLE_SUFFIXES, HOST_SHIPPING_CLIENT_PRESET, SHIPPING_PRESETS, ENV_SW_USER_DATA_ROOT, GAME_NAME, HOST_SHIPPING_SERVER_PRESET, RELEASE_PRESET, WINDOWS_SHIPPING_SERVER_PRESET, WEB_RELEASE_PRESET
from common.project_paths import SOURCE_FOLDER, get_bin_dir, get_build_dir, is_test_path
from generators.config_headers import is_dev_type_path, load_tables
from common import app_run
from common.key_tables import AppExitCode, ScriptMember, read_script_time_limit
from common.run_process import ExitCode, run_process, spawn_process, wait_until, kill_process_tree
from common.config_file import require_config_copy
from common.app_run import free_port, make_server, read_request_body, serve_in_background
from common.script_command import run_cmake, Command, CommandError, ScriptContext
from assets.asset_guid import make_source_disk_path
from network_sessions.game_sessions import REPLAY_RECORD_TICKS, cut_replay_end
from assets.pack_files import PACK_FOLDER_NAME, PackIndexError, list_pack_name_of_game, list_sibling_packs, read_pack_paths
from packaging.build_package import IsolatedRequestHandler, INDEX_HTML, PACK_LOADER_NAME, PRESET_NAME, make_web_package


# ------------------------------------------------------------------------------
# 결과 하나와 로그 줄 판정
# ------------------------------------------------------------------------------
LOG_LINE_PATTERN = re.compile(r"\[(Error|Warning)\]")


@dataclass
class SmokeResult:
    """띄운 실행 하나의 결과."""

    name: str
    log_path: Path
    passed: bool
    reason: str
    list_expected_error: list[str] = field(default_factory=list)
    skipped: bool = False   # 이 기계에서 돌릴 수 없어 보지 않았다(까닭은 `reason`) — 통과로 찍지 않는다

    @property
    def label(self) -> str:
        return "SKIP" if self.skipped else "PASS" if self.passed else "FAIL"


def _count_log_lines(log_path: Path) -> dict[str, int]:
    """로그의 [Error] · [Warning] 줄(앞의 시각을 뗀 글)마다 나온 수. 로그가 없으면 빈 표다."""
    counts: dict[str, int] = {}
    if log_path.is_file() is False:
        return counts
    for line in log_path.read_text(encoding="utf-8", errors="replace").splitlines():
        if LOG_LINE_PATTERN.search(line):
            body = line.split("] ", 1)[1] if line.startswith("[") and "] " in line else line
            counts[body] = counts.get(body, 0) + 1
    return counts


def _is_expected_line(result: SmokeResult, body: str) -> bool:
    return any(expected in body for expected in result.list_expected_error)


def _count_unexpected_errors(result: SmokeResult) -> int:
    """기대하지 않은 [Error] 줄 수. 종료 코드가 0 이어도 이 수가 있으면 그 실행은 진 것이다(게임 인스턴스가 지고도 App 은 창을 닫으면 0 으로 끝난다)."""
    return sum(count for body, count in _count_log_lines(result.log_path).items() if "[Error]" in body and _is_expected_line(result, body) is False)


def evaluate_result(result: SmokeResult) -> SmokeResult:
    """종료 코드 판정에 로그의 기대하지 않은 [Error] 줄을 더한 결과. 결과 줄이 PASS 인데 묶음이 지는 일이 없게 한 곳에서 정한다."""
    unexpected_error_count = _count_unexpected_errors(result)
    if unexpected_error_count == 0:
        return result
    return replace(result, passed=False, reason=f"{result.reason}, but the log has {unexpected_error_count} unexpected [Error] lines")


def report_log_lines(result: SmokeResult) -> None:
    """로그의 [Error] · [Warning] 줄을 같은 줄끼리 세어 찍는다."""
    if result.log_path.is_file() is False:
        print(f"  (no log at {result.log_path})")
        return
    for body, count in sorted(_count_log_lines(result.log_path).items(), key=lambda item: -item[1]):
        print(f"  {count:4} {body}{'  (expected)' if _is_expected_line(result, body) else ''}")


# ------------------------------------------------------------------------------
# 배포 이미지 · Bin 에 남으면 안 되는 것
# ------------------------------------------------------------------------------
#: 테스트용 전역 변수 정의(`SW_TEST_GLOBAL_VARIABLE( 형, gv_이름, …)`) — 배포 실행 파일에 이 이름이 남으면 안 된다.
TEST_VARIABLE_PATTERN = re.compile(r"SW_TEST_GLOBAL_VARIABLE(?:_RANGE)?\(\s*[^,]+?,\s*(gv_\w+)")
#: 배포 실행 파일에 이름이 남으면 안 되는 개발 등록의 종류(개발 명령 · 감시 값 · 디버그 HUD) — 등록 줄 읽기는 린트 feature-refs 와 같은 `common.cpp_text.find_dev_registrations` 다.
#: 자동화 단계는 뺀다: 이름이 흔한 낱말(`Press` · `Fail`)이라 런타임 글과 겹쳐도 등록이 남은 것이 아니다.
ABSENT_DEV_REGISTRATION_TYPES = (DEV_COMMAND, DEV_WATCH, DEV_HUD)
#: 런타임 소스의 문자열 글 — 개발 등록 이름과 같은 글이면 실행 파일에 있어도 등록이 남은 것으로 보지 않는다.
STRING_LITERAL_PATTERN = re.compile(r'"((?:[^"\\\n]|\\.)*)"')   # 빈 글 `""` 도 먹어야 다음 글의 여는 따옴표를 닫는 따옴표로 읽지 않는다
#: 번역 키(`SW_LOCALIZED_MESSAGE( "Western", "Money" )` 는 `"Western" "." "Money"` 로 이어 붙인 글 `Western.Money` 다) — 감시 값 이름과 같은 꼴이라 런타임 글로 센다.
LOCALIZATION_KEY_PATTERN = re.compile(r'\bSW_LOC\w*\(\s*"([^"\\]+)"\s*,\s*"([^"\\]+)"')
#: 소스에 문자열 글이 없어도 배포 이미지에 있는 개발 등록 이름 — 이름 → 까닭.
NAMES_FROM_OTHER_TABLES = {
    "movement": "`FUNCTION` 매개변수 이름(`CommerceDemoComponent::moveCargo( int32 movement )`)을 리플렉션이 글로 싣는다",
    "audio": "정적으로 링크한 OpenSSL 의 OID 이름 표(X.500 속성 `audio`, `dITRedirect` 다음 줄)에 있다",
    "get": "개발 콘솔 `get` 을 등록 줄로 옮기기 전에 지은 배포 App · Server 의 문자열 표에도 `get` 이 홀로 있다(개발 등록이 남은 것이 아니다. 넣는 쪽은 확인하지 않았다)",
}
#: 이름을 훑는 소스(X 매크로 표 `.xxx` 도 런타임 글을 담는다).
#: 배포 `Bin` 에 남아도 되는 DLL 파일 이름(소문자). 비어 있다 — 더하려면 정적으로 링크할 수 없는 사유를 그 줄에 적는다.
ALLOWED_SHIPPING_DLL_NAMES: frozenset[str] = frozenset()


@dataclass(frozen=True)
class AbsentNames:
    """배포 실행 파일에 없어야 할 이름 — `Source/` 를 한 번 훑어 모은다(두 번 훑으면 그만큼 느리다)."""

    test_variables: list[str]      # `SW_TEST_GLOBAL_VARIABLE` 의 `gv_…`(.cpp)
    dev_registrations: list[str]   # 개발 명령 · 감시 값 · 디버그 HUD 의 등록 이름 가운데 런타임 소스에 같은 글이 없는 것


def collect_absent_names(project_root: Path) -> AbsentNames:
    """
    배포 구성은 개발 등록 매크로를 짓지 않으니 등록 이름 글도 배포 실행 파일에 없어야 한다. 다만 런타임 소스(Dev · Editor 종류 밖, DevFolders.json)가
    같은 글을 쓰면(`"object.destroy"` 게임 액션 · `"pause"` 기믹 인자) 실행 파일에 있어도 등록이 남은 것이 아니라 뺀다. 테스트 폴더는 배포 구성이 짓지 않는다.
    """
    tables = load_tables(project_root)
    set_test: set[str] = set()
    set_dev: set[str] = set()
    set_runtime_literal: set[str] = set()
    for path in (project_root / SOURCE_FOLDER).rglob("*"):
        if path.suffix not in ENGINE_CPP_TABLE_SUFFIXES or is_test_path(path.relative_to(project_root)):
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        if path.suffix == ".cpp":
            set_test.update(TEST_VARIABLE_PATTERN.findall(text))
        set_dev.update(registration.name for registration in find_dev_registrations(text) if registration.category in ABSENT_DEV_REGISTRATION_TYPES)
        if not is_dev_type_path(path.relative_to(project_root).as_posix(), tables):
            set_runtime_literal.update(STRING_LITERAL_PATTERN.findall(text))
            set_runtime_literal.update(f"{namespace}.{key}" for namespace, key in LOCALIZATION_KEY_PATTERN.findall(text))
    return AbsentNames(sorted(set_test), sorted(set_dev - set_runtime_literal - NAMES_FROM_OTHER_TABLES.keys()))


#: 실행 파일 안의 C 문자열 하나(앞이 글자가 아니고 NUL 로 끝나는 두 바이트 이상의 글). UTF-8 이름도 맞게 0x80 위 바이트를 글자로 센다.
C_STRING_PATTERN = re.compile(rb"(?<![\x20-\x7e\x80-\xff])([\x20-\x7e\x80-\xff]{2,})\x00")


def find_names_left(data: bytes, list_name: list[str], whole_string: bool) -> list[str]:
    """@p data 에 남은 @p list_name 의 이름. 이름마다 실행 파일 전체를 훑으면 이름 수 × 실행 파일 크기라 한 번만 훑는다.
    @p whole_string 이면 C 문자열 하나와 같은 이름만 남은 것이다(짧은 명령 이름 `help` 가 다른 글 속에 든 것은 아니다). 아니면 글 어디든 맞되 이름 전체여야 한다
    (배포에 남는 `gv_asyncComputeMinThreads` 는 테스트 변수 `gv_asyncCompute` 가 남은 것이 아니다)."""
    if not list_name:
        return []
    if whole_string:
        set_name = {name.encode("utf-8") for name in list_name}
        return sorted({text.decode("utf-8", errors="replace") for text in C_STRING_PATTERN.findall(data) if text in set_name})
    # 앞 글자는 식에 넣지 않고 찾은 자리에서 본다 — 식이 후방 탐색으로 시작하면 re 가 이름들의 공통 머리(`gv_`)로 건너뛰지 못해 바이트마다 맞춰 본다(50 MB 에 0.8 초 대 0.03 초).
    name_pattern = re.compile(rb"(?:" + b"|".join(re.escape(name.encode("utf-8")) for name in list_name) + rb")(?![A-Za-z0-9_])")
    set_left: set[str] = set()
    for match in name_pattern.finditer(data):
        previous = data[match.start() - 1:match.start()]
        if not (previous.isalnum() or previous == b"_"):
            set_left.add(match.group().decode("utf-8"))
    return sorted(set_left)


def list_shipping_binaries(project_root: Path) -> list[Path]:
    """배포 프리셋 둘에서 우리가 지은 이미지 — 실행 파일과 `Bin/Modules` 의 라이브러리(Windows 는 코드가 거기 있고 `App.exe` 는 부트스트랩이다).
    `Bin/ThirdParty` 는 vcpkg 산출물이라 뺀다. 없는 실행 파일도 목록에 남겨 부르는 쪽이 진다."""
    list_binary: list[Path] = []
    for preset, stem in zip(SHIPPING_PRESETS, ("App", "Server")):
        bin_dir = get_bin_dir(preset, project_root)
        list_binary.append(bin_dir / executable_name(stem))
        list_binary += sorted(path for path in (bin_dir / "Modules").rglob("*") if path.suffix in (".dll", ".so"))
    return list_binary


def find_root_paths(data: bytes, root: str) -> list[str]:
    """@p data 에 남은 저장소 루트 @p root 아래 경로 글(종류마다 하나씩). 구분자는 `/` · `\\`(겹친 것 포함), 대소문자는 무시하고, 좁은 글 · UTF-16LE(`_CRT_WIDE`)를 본다."""
    list_part = [part for part in re.split(r"[\\/]+", root) if part]
    set_found: set[str] = set()
    for encoding, separator, tail, end in (("utf-8", rb"[\\/]+", rb"[^\x00-\x1f\"]{0,80}", rb"(?![\w.-])"),
                                           ("utf-16-le", rb"(?:[\\/]\x00)+", rb"(?:[^\x00-\x1f\"]\x00){0,80}", rb"(?![\w.-]\x00)")):
        pattern = re.compile(separator.join(re.escape(part.encode(encoding)) for part in list_part) + end + tail, re.IGNORECASE)
        set_found.update(match.decode(encoding, errors="replace") for match in pattern.findall(data))
    return sorted(set_found)


@dataclass(frozen=True)
class ImageScan:
    """배포 이미지에 남으면 안 되는 것 한 가지."""

    name: str                                 # 결과 줄의 이름
    passed_reason: str
    find: Callable[[bytes], list[str]]        # 이미지 바이트 → 남은 것


def validate_shipping_images(project_root: Path) -> list[SmokeResult]:
    """
    배포 이미지에 테스트용 전역 변수 이름 · 개발 등록 이름 · 빌드 기계의 저장소 경로가 남지 않았는지 본다. 이미지는 한 번씩만 읽어 검사 셋이 같은 바이트를 본다(검사마다 읽으면 이미지를 세 번 연다).
    테스트용 전역 변수 이름(`gv_` 로 시작해 다른 글과 섞이지 않는다)은 글 어디에 있든 남은 것이고, 개발 등록 이름은 C 문자열 하나와 같아야 남은 것이다.
    저장소 경로는 `__FILE__` · `__builtin_FILE` 이 남긴다(cmake 의 -fmacro-prefix-map 이 상대 경로로 적는다).
    """
    names = collect_absent_names(project_root)
    root = str(project_root.resolve())
    list_scan = [ImageScan("NoTestVariables", f"{len(names.test_variables)} test variable names checked", lambda data: find_names_left(data, names.test_variables, False)),
                 ImageScan("NoDevRegistrations", f"{len(names.dev_registrations)} dev registration names checked", lambda data: find_names_left(data, names.dev_registrations, True)),
                 ImageScan("NoBuildMachinePaths", "no repository path in the shipping binaries", lambda data: find_root_paths(data, root))]
    list_left: list[list[str]] = [[] for _ in list_scan]
    for binary in list_shipping_binaries(project_root):
        if binary.is_file() is False:
            return [SmokeResult(scan.name, binary, False, f"{binary} is missing") for scan in list_scan]
        data = binary.read_bytes()
        for left, scan in zip(list_left, list_scan):
            left += [f"{binary.name}:{text}" for text in scan.find(data)]
    folder = get_bin_dir(HOST_SHIPPING_CLIENT_PRESET, project_root)
    return [SmokeResult(scan.name, folder, not left, scan.passed_reason if not left else f"{len(left)} left in the shipping binaries: {', '.join(left[:20])}")
            for left, scan in zip(list_left, list_scan)]


def find_unlisted_libraries(bin_dir: Path) -> list[str]:
    """@p bin_dir 아래의 `.dll` 가운데 허용 목록 밖의 것을 상대 경로로 돌려줍니다."""
    return sorted(path.relative_to(bin_dir).as_posix() for path in bin_dir.rglob("*")
                  if path.suffix.lower() == ".dll" and path.name.lower() not in ALLOWED_SHIPPING_DLL_NAMES)


def _validate_no_libraries(project_root: Path) -> SmokeResult:
    """배포 프리셋 둘의 `Bin` 에 허용 목록 밖의 DLL 이 없는지 본다."""
    list_left = [f"{preset}: {name}" for preset in SHIPPING_PRESETS for name in find_unlisted_libraries(get_bin_dir(preset, project_root))]
    reason = "no unlisted DLL in the shipping Bin folders" if not list_left else f"unlisted DLLs: {', '.join(list_left)}"
    return SmokeResult("NoLibraries", get_bin_dir(HOST_SHIPPING_CLIENT_PRESET, project_root), not list_left, reason)


# ------------------------------------------------------------------------------
# 띄우는 확인과 묶음
# ------------------------------------------------------------------------------
#: 배포 App 의 주 창 · 배포 서버의 준비(`/readyz` 200)를 기다리는 상한(초). 조건이 서면 곧바로 닫는다.
START_TIMEOUT_SECONDS = read_script_time_limit("_shippingStartSeconds")
#: 개발 Release App 이 주 창을 만들기까지의 상한(초). 주 창은 엔진 기동(모듈 라이브러리 로드 · 형식 등록, `ModuleLoadPhaseSubsystem`) 뒤에 생긴다.
#: 기동 교착(ecb5684ab8 — 등록이 잠금을 다시 잡아 2 시간 반 멈춤) · 등록 멈춤(0fec1ee2bf)을 뒤 테스트 시한(묶음마다 900 초)이 아니라 빌드 직후 여기서 잡는다.
STARTUP_TIMEOUT_SECONDS = read_script_time_limit("_appStartupSeconds")
#: 창을 닫은 뒤 · 서버 · 기동 오류 실행이 끝나기를 기다리는 시간(초).
EXIT_TIMEOUT_SECONDS = read_script_time_limit("_shippingExitSeconds")
#: 배포 App 주 창의 Win32 클래스(`Win32Window.cpp` 의 `lpszClassName`) — 스플래시 창(`SWSplashWindowClass`)과 가른다.
MAIN_WINDOW_CLASS = "SWEngineWindowClass_OWNDC"
#: 등록되지 않은 철자를 받았을 때 명령줄이 남기는 오류(`CommandLine::parseArgumentLine` — 뒤에 받은 키 `-name` 이 붙는다).
UNKNOWN_ARGUMENT_ERROR = "No argument matches"
#: 리플레이 실행이 스스로 끝나기를 기다리는 상한(초) — 기동과 녹화 길이를 덮는다. 끝나면 바로 돌아온다.
REPLAY_PLAY_TIMEOUT_SECONDS = START_TIMEOUT_SECONDS * 2 + EXIT_TIMEOUT_SECONDS
#: `.swreplay` 머리의 판 칸 위치(`ReplayFile` — `[표 SWRP][판 u32][빌드 id u64][CRC]`).
REPLAY_VERSION_OFFSET = 4
#: `-replay` 파일을 읽기 경계가 거절했을 때 리플레이 세션이 남기는 오류(`ReplaySubsystem::startLaunchRequest`).
REPLAY_REFUSED_ERROR = "-replay could not read"


# 빌드의 쿠킹 단계(CookAssets — cmake/Modules/Build/CookTargets.cmake 의 `-log-file`)가 남기는 로그 이름이다. 두 곳이 같은 이름을 쓴다.
COOK_LOG_NAME = "Cook.log"


def _find_cook_log_path(project_root: Path, preset: str) -> Path:
    return get_build_dir(preset, project_root) / "Testing" / "Logs" / COOK_LOG_NAME


def _report_cook_log(project_root: Path, preset: str) -> None:
    """실패했을 때 그 프리셋의 쿠킹 로그 [Error] · [Warning] 줄을 함께 찍는다 — 팩에 빠진 것(셰이더 바이너리)이 굽기에서 왔는지 본다."""
    cook_log = _find_cook_log_path(project_root, preset)
    print(f"[shipping-check] cook log of {preset}: {cook_log}", flush=True)
    report_log_lines(SmokeResult(f"Cook ({preset})", cook_log, True, ""))


def _make_log_path(project_root: Path, preset: str, name: str) -> Path:
    log_dir = get_build_dir(preset, project_root) / "Testing" / "Logs"
    log_dir.mkdir(parents=True, exist_ok=True)
    log_path = log_dir / f"ShippingCheck.{name}.log"
    # 지난 실행의 로그를 지운다 — 배포 로거는 경고 이상만 쓰고 쓸 줄이 없으면 파일을 만들지 않아, 남은 파일을 이번 결과로 읽게 된다.
    log_path.unlink(missing_ok=True)
    return log_path


def _make_run_environment(project_root: Path, preset: str) -> dict[str, str] | None:
    """배포본은 소스 트리를 읽지 않아 사용자 데이터 폴더에 쓴다 — 확인 실행은 빌드 폴더 아래로 돌려 사람의 것을 건드리지 않는다. 개발 프리셋은 그대로(None)다."""
    if preset not in SHIPPING_PRESETS:
        return None
    return {**os.environ, ENV_SW_USER_DATA_ROOT: str(get_build_dir(preset, project_root) / "Testing" / "UserData")}


def _build_preset(project_root: Path, preset: str) -> bool:
    """프리셋 하나를 구성하고 빌드한다(빌드에 쿠킹이 든다)."""
    for command in (["--preset", preset], ["--build", "--preset", preset]):
        print(f"[shipping-check] cmake {' '.join(command)}", flush=True)
        if run_cmake(command, cwd=project_root, capture=False).return_code != 0:
            print(f"[shipping-check] FAILED cmake {' '.join(command)}", flush=True)
            return False
    return True


def validate_build_folders(project_root: Path, preset: str) -> bool:
    """배포 빌드 폴더의 배치를 본다(낯선 맨 위 이름 · `Bin` 의 모듈 표 txt). 배포 구성에는 CTest 가 없어 여기가 유일한 검사다."""
    command = [f"-DBUILD_DIR={get_build_dir(preset, project_root)}", "-P", str(project_root / "cmake" / "ScriptMode" / "CheckBuildFolders.cmake")]
    passed = run_cmake(command, cwd=project_root, capture=False).return_code == 0
    if passed is False:
        print(f"[shipping-check] FAILED build layout of {preset}", flush=True)
    return passed


def _close_process_window(process: subprocess.Popen[bytes]) -> None:
    """창에 닫기를 보낸다 — 사용자가 창을 닫은 것과 같은 길(강제 종료가 아니다)."""
    if is_windows_host():
        run_process(["taskkill", "/PID", str(process.pid)])
    else:
        process.terminate()


def _has_main_window(pid: int) -> bool:
    """@p pid 가 주 창(`MAIN_WINDOW_CLASS`)을 만들었으면 참(Windows). 무인 실행은 화면 밖에 그려 창이 보이지 않으므로 보이는지는 묻지 않는다."""
    import ctypes
    from ctypes import wintypes
    user32 = ctypes.windll.user32
    found = []
    class_name = ctypes.create_unicode_buffer(256)

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def visit(hwnd: int, _: int) -> bool:
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user32.GetClassNameW(hwnd, class_name, len(class_name)) and class_name.value == MAIN_WINDOW_CLASS:
            found.append(hwnd)
            return False
        return True

    user32.EnumWindows(visit, 0)
    return bool(found)


def _wait_until_app_ready(process: subprocess.Popen[bytes], start_seconds: float) -> bool:
    """
    창 닫기를 받을 준비가 될 때까지 기다린다 — Windows 는 주 창이 생길 때다(엔진이 선 뒤 만든다, 닫기 요청이 그 창으로 간다).
    POSIX 는 종료 신호가 창 없이 닿으므로 기다릴 조건이 없다. 기동 · 첫 씬 · 틱이 도는지는 리플레이 녹화 줄(`REPLAY_RECORD_TICKS` 틱)이 본다.
    """
    if is_windows_host() is False:
        return process.poll() is None
    return wait_until(lambda: _has_main_window(process.pid), start_seconds, stop=lambda: process.poll() is not None)


def _launch_and_close_app(project_root: Path, name: str, list_extra: list[str], preset: str = HOST_SHIPPING_CLIENT_PRESET,
                          start_seconds: float = START_TIMEOUT_SECONDS) -> SmokeResult:
    """@p preset 의 App 을 @p list_extra 인자로 띄우고, 주 창이 @p start_seconds 안에 생기면 창을 닫아 정상 종료를 본다."""
    log_path = _make_log_path(project_root, preset, name)
    executable = get_bin_dir(preset, project_root) / executable_name("App")
    if executable.is_file() is False:
        return SmokeResult(f"{name} ({preset})", log_path, False, f"{executable} is missing")
    process = spawn_process([executable, app_run.flag("unattended"), app_run.option("log-file", log_path), *list_extra], cwd=project_root,
                            environment=_make_run_environment(project_root, preset))
    if _wait_until_app_ready(process, start_seconds) is False:
        if process.poll() is not None:
            return SmokeResult(name, log_path, False, f"exited early with {process.returncode}")
        process.kill()
        process.wait()
        return SmokeResult(name, log_path, False, f"made no main window within {start_seconds}s")
    _close_process_window(process)
    try:
        exit_code = process.wait(timeout=EXIT_TIMEOUT_SECONDS)
    except subprocess.TimeoutExpired:
        process.kill()
        return SmokeResult(name, log_path, False, f"did not exit within {EXIT_TIMEOUT_SECONDS}s after close")
    return SmokeResult(name, log_path, exit_code == 0, f"exit code {exit_code}")


def run_app(project_root: Path, preset: str = HOST_SHIPPING_CLIENT_PRESET) -> SmokeResult:
    """배포 App 을 띄우고, 살아 있는지 본 뒤 창을 닫아 정상 종료를 본다."""
    return _launch_and_close_app(project_root, "App", [], preset)


def _find_replay_path(project_root: Path, suffix: str = "") -> Path:
    """리플레이 줄의 파일. 녹화 줄이 쓰고 뒤 줄들이 읽거나(@p suffix 없음) 고친 사본을 둔다."""
    return get_build_dir(HOST_SHIPPING_CLIENT_PRESET, project_root) / "Testing" / "Logs" / f"ShippingCheck.replay{suffix}.swreplay"


def run_replay_record(project_root: Path) -> SmokeResult:
    """배포 App 이 `-replayRecord` 로 첫 씬부터 `REPLAY_RECORD_TICKS` 틱을 기록하고 그 파일을 쓴 뒤 0 으로 스스로 끝나는지 본다.

    벽시계로 기다렸다 닫으면 기동이 느린 기계에서 첫 키만 담긴 파일이 생겨 재생 줄이 졌다 — 틱 수로 끝낸다(`-replayRecordTicks`).
    """
    preset = HOST_SHIPPING_CLIENT_PRESET
    name = "ReplayRecord"
    log_path = _make_log_path(project_root, preset, name)
    executable = get_bin_dir(preset, project_root) / executable_name("App")
    if executable.is_file() is False:
        return SmokeResult(name, log_path, False, f"{executable} is missing")
    replay_path = _find_replay_path(project_root)
    replay_path.unlink(missing_ok=True)  # 지난 실행의 파일을 이번 기록으로 읽지 않게
    result = run_process([executable, app_run.flag("unattended"), app_run.option("log-file", log_path), app_run.option("replayRecord", replay_path),
                          app_run.option("replayRecordTicks", REPLAY_RECORD_TICKS)], cwd=project_root, timeout_seconds=REPLAY_PLAY_TIMEOUT_SECONDS,
                         environment=_make_run_environment(project_root, preset))
    written = replay_path.is_file() and replay_path.stat().st_size > 0
    passed = result.launched and not result.timed_out and result.return_code == AppExitCode.Passed and written
    reason = "timed out" if result.timed_out else f"exit code {result.return_code}"
    if written is False:
        reason += f", {replay_path} was not written"
    return SmokeResult(name, log_path, passed, reason)


def _run_replay_app(project_root: Path, name: str, replay_path: Path, expected_code: int, list_expected_error: list[str]) -> SmokeResult:
    """배포 App 을 `-replay` · `-replayExit` 로 띄워 스스로 끝나기를 기다린다. 종료 코드가 @p expected_code 이고 기대한 오류 글이 모두 로그에 있으면 통과다."""
    preset = HOST_SHIPPING_CLIENT_PRESET
    log_path = _make_log_path(project_root, preset, name)
    executable = get_bin_dir(preset, project_root) / executable_name("App")
    if executable.is_file() is False:
        return SmokeResult(name, log_path, False, f"{executable} is missing")
    if replay_path.is_file() is False:
        return SmokeResult(name, log_path, False, f"{replay_path} is missing (the ReplayRecord line writes it)")
    result = run_process([executable, app_run.flag("unattended"), app_run.option("log-file", log_path), app_run.option("replay", replay_path),
                          app_run.flag("replayExit")], cwd=project_root, timeout_seconds=REPLAY_PLAY_TIMEOUT_SECONDS,
                         environment=_make_run_environment(project_root, preset))
    log_text = log_path.read_text(encoding="utf-8", errors="replace") if log_path.is_file() else ""
    list_missing = [text for text in list_expected_error if text not in log_text]
    passed = result.launched and not result.timed_out and result.return_code == expected_code and not list_missing
    reason = "timed out" if result.timed_out else f"exit code {result.return_code} (expected {expected_code})"
    if list_missing:
        reason += f", log lacks: {' | '.join(list_missing)}"
    return SmokeResult(name, log_path, passed, reason, list_expected_error)


def run_replay_play(project_root: Path) -> SmokeResult:
    """녹화 줄의 파일을 틀어 끝까지 기록과 같은 해시로 돌고 0 으로 끝나는지 본다."""
    return _run_replay_app(project_root, "ReplayPlay", _find_replay_path(project_root), AppExitCode.Passed, [])


def _run_replay_copy(project_root: Path, name: str, suffix: str, alter: Callable[[bytearray], bytes], list_expected_error: list[str]) -> SmokeResult:
    """녹화 파일을 @p alter 로 고친 사본을 틀어, 읽기 경계가 거절하고 `LoadError` 로 끝나는지 본다."""
    source = _find_replay_path(project_root)
    if source.is_file() is False:
        return SmokeResult(name, source, False, f"{source} is missing (the ReplayRecord line writes it)")
    copy_path = _find_replay_path(project_root, suffix)
    copy_path.write_bytes(alter(bytearray(source.read_bytes())))
    return _run_replay_app(project_root, name, copy_path, AppExitCode.LoadError, list_expected_error)


def _raise_replay_version(data: bytearray) -> bytes:
    """머리의 판 칸(`[표 SWRP][판 u32]`, 리틀 엔디언)을 하나 올린다 — 새 빌드가 쓴 파일이다."""
    version = int.from_bytes(data[REPLAY_VERSION_OFFSET:REPLAY_VERSION_OFFSET + 4], "little")
    data[REPLAY_VERSION_OFFSET:REPLAY_VERSION_OFFSET + 4] = (version + 1).to_bytes(4, "little")
    return bytes(data)


def run_replay_truncated(project_root: Path) -> SmokeResult:
    return _run_replay_copy(project_root, "ReplayTruncated", ".truncated", cut_replay_end, ["is not read: the end mark is cut", REPLAY_REFUSED_ERROR])


def run_replay_newer_version(project_root: Path) -> SmokeResult:
    return _run_replay_copy(project_root, "ReplayNewerVersion", ".newer", _raise_replay_version, ["is not read: the bytes were written by a newer build", REPLAY_REFUSED_ERROR])


def _send_shutdown_signal(process: subprocess.Popen) -> None:
    """운영과 같은 종료 신호를 보낸다 — Windows 는 새 프로세스 그룹에 Ctrl+Break(콘솔 그룹 전체로 가지 않게), POSIX 는 SIGTERM."""
    if is_windows_host():
        os.kill(process.pid, signal.CTRL_BREAK_EVENT)
    else:
        process.send_signal(signal.SIGTERM)


def write_server_config_with_ops_port(project_root: Path, log_path: Path) -> tuple[Path, int]:
    """
    서버 설정(`Config/Server/<게임>.json`) 사본에 운영 포트(`_opsPort`, 루프백 빈 포트)를 연 파일을 로그 옆에 쓴다. 준비는 그 포트의 `/readyz` 로 본다
    (틱이 돌고 드레인 중이 아니면 200 — `ServiceHealthRegistry::isReadyLocked`). 배포 로거는 경고 이상만 써서 준비 줄을 기다릴 수 없다.
    """
    config = require_config_copy(project_root / "Config" / "Server" / f"{GAME_NAME}.json")
    port = free_port(socket.SOCK_STREAM)
    config[ScriptMember.ServerConfig._opsPort] = port
    config_path = log_path.with_suffix(".server.json")
    config_path.write_text(json.dumps(config, indent=4), encoding="utf-8")
    return config_path, port


_DIRECT_OPENER = urllib.request.build_opener(urllib.request.ProxyHandler({}))  # 루프백 탐침이 환경의 HTTP 프록시로 가지 않게


def _is_server_ready(port: int) -> bool:
    try:
        with _DIRECT_OPENER.open(f"http://127.0.0.1:{port}/readyz", timeout=1) as response:
            return response.status == 200
    except OSError:  # 아직 열지 않은 포트(연결 거부) · 준비 전(503 — HTTPError 도 OSError 다)
        return False


def run_server(project_root: Path) -> SmokeResult:
    """배포 서버를 띄우고, 준비(`/readyz` 200)가 되면 종료 신호를 보내 정상 종료를 본다."""
    preset = HOST_SHIPPING_SERVER_PRESET
    log_path = _make_log_path(project_root, preset, "Server")
    executable = get_bin_dir(preset, project_root) / executable_name("Server")
    if executable.is_file() is False:
        return SmokeResult("Server", log_path, False, f"{executable} is missing")
    config_path, ops_port = write_server_config_with_ops_port(project_root, log_path)
    creation_flags = subprocess.CREATE_NEW_PROCESS_GROUP if is_windows_host() else 0
    process = spawn_process([executable, app_run.option("log-file", log_path), app_run.option("server-config", config_path)], cwd=project_root,
                            environment=_make_run_environment(project_root, preset), creationflags=creation_flags)
    if wait_until(lambda: _is_server_ready(ops_port), START_TIMEOUT_SECONDS, stop=lambda: process.poll() is not None) is False:
        if process.poll() is not None:
            return SmokeResult("Server", log_path, False, f"exited early with {process.returncode}")
        process.kill()
        process.wait()
        return SmokeResult("Server", log_path, False, f"/readyz on port {ops_port} did not answer 200 within {START_TIMEOUT_SECONDS}s")
    _send_shutdown_signal(process)
    try:
        exit_code = process.wait(timeout=EXIT_TIMEOUT_SECONDS)
    except subprocess.TimeoutExpired:
        process.kill()
        return SmokeResult("Server", log_path, False, f"did not exit within {EXIT_TIMEOUT_SECONDS}s after the shutdown signal")
    return SmokeResult("Server", log_path, exit_code == 0, f"exit code {exit_code}")


#: `sc queryex` 의 상태 · 종료 코드 줄. `STATE` 칸 이름은 Windows 표시 언어로 번역되므로(한국어 `상태`) 번역되지 않는 상태 낱말로 찾는다.
SERVICE_STATE_PATTERN = re.compile(r":\s*\d\s+(STOPPED|START_PENDING|STOP_PENDING|RUNNING|CONTINUE_PENDING|PAUSE_PENDING|PAUSED)\b")
SERVICE_EXIT_CODE_PATTERN = re.compile(r"\b(WIN32|SERVICE)_EXIT_CODE\s*:\s*(\d+)")
#: 등록한 서비스가 도는 계정 — 기본값(LocalSystem)은 이 기계의 모든 권한이라 빌드 산출물을 그 계정으로 띄우지 않는다.
SERVICE_ACCOUNT = "NT AUTHORITY\\LocalService"


def parse_service_state(text: str) -> tuple[str, int]:
    """`sc queryex` 의 출력에서 (상태 낱말, 0 이 아닌 첫 종료 코드)를 뽑는다. 상태 줄이 없으면(등록이 없다) 빈 글이다."""
    state = SERVICE_STATE_PATTERN.search(text)
    list_code = [int(code) for _, code in SERVICE_EXIT_CODE_PATTERN.findall(text)]
    return (state.group(1) if state else ""), next((code for code in list_code if code != 0), 0)


def is_elevated() -> bool:
    import ctypes
    return bool(ctypes.windll.shell32.IsUserAnAdmin())


def _query_service(name: str) -> tuple[str, int]:
    return parse_service_state(run_process(["sc.exe", "queryex", name]).stdout)


def set_service_environment(name: str, project_root: Path, preset: str) -> None:
    """SCM 은 이 프로세스의 환경을 넘기지 않는다 — 사용자 데이터 폴더를 빌드 폴더 아래로 돌리는 값을 서비스 등록에 적는다."""
    import winreg
    value = f"{ENV_SW_USER_DATA_ROOT}={(_make_run_environment(project_root, preset) or {})[ENV_SW_USER_DATA_ROOT]}"
    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, rf"SYSTEM\CurrentControlSet\Services\{name}", 0, winreg.KEY_SET_VALUE) as key:
        winreg.SetValueEx(key, "Environment", 0, winreg.REG_MULTI_SZ, [value])


def _run_registered_service(name: str, project_root: Path) -> tuple[bool, str]:
    """등록해 둔 서비스를 시작 → RUNNING → 정지 → STOPPED 로 돌린다. (통과, 까닭)을 돌려준다."""
    set_service_environment(name, project_root, WINDOWS_SHIPPING_SERVER_PRESET)
    started = run_process(["sc.exe", "start", name])
    if started.return_code != 0:
        return False, f"sc start failed ({started.return_code}): {started.stdout.strip()}"
    if wait_until(lambda: _query_service(name)[0] == "RUNNING", START_TIMEOUT_SECONDS, stop=lambda: _query_service(name)[0] == "STOPPED") is False:
        state, exit_code = _query_service(name)
        return False, f"did not reach RUNNING within {START_TIMEOUT_SECONDS}s (state {state}, exit code {exit_code})"
    stopped = run_process(["sc.exe", "stop", name])
    if stopped.return_code != 0:
        return False, f"sc stop failed ({stopped.return_code}): {stopped.stdout.strip()}"
    if wait_until(lambda: _query_service(name)[0] == "STOPPED", EXIT_TIMEOUT_SECONDS) is False:
        return False, f"did not stop within {EXIT_TIMEOUT_SECONDS}s (state {_query_service(name)[0]})"
    exit_code = _query_service(name)[1]
    return exit_code == 0, f"RUNNING then STOPPED, exit code {exit_code}"


def run_windows_service(project_root: Path) -> SmokeResult:
    """배포 서버를 Windows 서비스로 등록해 시작 · 정지를 본다(`WindowsServiceHost`). 등록 이름은 이 실행만의 것이고, 어떻게 끝나든 지운다."""
    preset = WINDOWS_SHIPPING_SERVER_PRESET
    log_path = _make_log_path(project_root, preset, "WindowsService")
    if is_windows_host() is False or is_elevated() is False:
        reason = "Windows only" if is_windows_host() is False else "registering a service needs an elevated (administrator) shell"
        return SmokeResult("WindowsService", log_path, True, reason, skipped=True)
    executable = get_bin_dir(preset, project_root) / executable_name("Server")
    if executable.is_file() is False:
        return SmokeResult("WindowsService", log_path, False, f"{executable} is missing")
    config_path, _ = write_server_config_with_ops_port(project_root, log_path)
    name = f"SwServerShippingCheck-{os.getpid()}-{time.time_ns()}"
    command_line = subprocess.list2cmdline([str(executable), app_run.flag("service"), app_run.option("log-file", log_path),
                                            app_run.option("server-config", config_path)])
    created = run_process(["sc.exe", "create", name, "binPath=", command_line, "start=", "demand", "obj=", SERVICE_ACCOUNT])
    if created.return_code != 0:
        return SmokeResult("WindowsService", log_path, False, f"sc create failed ({created.return_code}): {created.stdout.strip()}")
    try:
        passed, reason = _run_registered_service(name, project_root)
    finally:
        if _query_service(name)[0] != "STOPPED":
            run_process(["sc.exe", "stop", name])   # 진 실행이 띄운 채 남긴 서버 — 멈추지 않으면 등록이 "삭제 예정" 으로 남는다
            wait_until(lambda: _query_service(name)[0] == "STOPPED", EXIT_TIMEOUT_SECONDS)
        deleted = run_process(["sc.exe", "delete", name])
    if deleted.return_code != 0:
        return SmokeResult("WindowsService", log_path, False, f"{reason}, but sc delete {name} failed ({deleted.return_code})")
    return SmokeResult("WindowsService", log_path, passed, reason)


def run_dev_arguments_rejected(project_root: Path) -> SmokeResult:
    """배포 App 이 개발 · 테스트 인자(개발 표 — 배포는 그 이미지를 링크하지 않는다) 철자를 모두 모르는 인자로 거절해 기동을 멈추는지 본다 — 조용히 받아 무시하지 않는다."""
    preset = HOST_SHIPPING_CLIENT_PRESET
    log_path = _make_log_path(project_root, preset, "DevArguments")
    executable = get_bin_dir(preset, project_root) / executable_name("App")
    if executable.is_file() is False:
        return SmokeResult("DevArguments", log_path, False, f"{executable} is missing")
    list_rejected = app_run.read_shipping_rejected_arguments()
    result = run_process([executable, app_run.flag("unattended"), app_run.option("log-file", log_path), *list_rejected], cwd=project_root,
                         timeout_seconds=EXIT_TIMEOUT_SECONDS, environment=_make_run_environment(project_root, preset))
    # 명령줄 오류는 로거보다 먼저라 표준 오류로 간다 — 그 글을 이 실행의 로그로 남겨 아래 줄 모음이 읽게 한다.
    log_path.write_text(result.stderr + result.stdout, encoding="utf-8")
    list_accepted = [argument for argument in list_rejected if f"{UNKNOWN_ARGUMENT_ERROR} {argument.split('=', 1)[0]} (" not in result.stderr]
    passed = result.launched and not result.timed_out and result.return_code != 0 and not list_accepted
    reason = f"exit code {result.return_code}, {len(list_rejected) - len(list_accepted)}/{len(list_rejected)} rejected"
    if list_accepted:
        reason += f", accepted: {' '.join(list_accepted[:20])}"
    return SmokeResult("DevArguments", log_path, passed, reason, [UNKNOWN_ARGUMENT_ERROR])


def find_missing_redirect_tables(project_root: Path, pack_dir: Path, list_pack_name: list[str]) -> tuple[int, list[str]]:
    """배포 도메인의 리다이렉트 표 수와, 그 도메인 팩(나눈 팩 포함)에 없는 표의 목록입니다. 팩 파일 이름의 줄기가 도메인이다."""
    table_count = 0
    list_missing: list[str] = []
    for pack_name in list_pack_name:
        domain = Path(pack_name).stem
        if (project_root / make_source_disk_path(f"{domain}/redirects.xml")).is_file() is False:
            continue
        table_count += 1
        set_path: set[str] = set()
        for pack in [pack_dir / pack_name, *list_sibling_packs(pack_dir, pack_name)]:
            set_path |= read_pack_paths(pack)
        if "redirects.xml" not in set_path:
            list_missing.append(f"{domain}/redirects.xml ({pack_name})")
    return table_count, list_missing


def validate_redirect_tables(project_root: Path) -> SmokeResult:
    """배포 프리셋 둘의 팩에 배포 도메인의 리다이렉트 표가 모두 들었는지 본다."""
    list_problem: list[str] = []
    table_count = 0
    for preset in SHIPPING_PRESETS:
        pack_dir = get_bin_dir(preset, project_root) / PACK_FOLDER_NAME
        try:
            list_pack_name = list_pack_name_of_game(project_root, GAME_NAME, include_automation=False)
            count, list_missing = find_missing_redirect_tables(project_root, pack_dir, list_pack_name)
            table_count += count
            list_problem += [f"{preset}: {missing}" for missing in list_missing]
        except (PackIndexError, OSError) as error:
            list_problem.append(f"{preset}: {error}")
    reason = f"{table_count} redirect tables are in the shipping packs" if not list_problem else f"not in the shipping packs: {', '.join(list_problem)}"
    return SmokeResult("RedirectTables", get_bin_dir(HOST_SHIPPING_CLIENT_PRESET, project_root) / PACK_FOLDER_NAME, not list_problem, reason)


def run_startup_check(project_root: Path, preset: str = RELEASE_PRESET) -> int:
    """`preflight startup-check` · `merge-branch` 가 셰이더를 구운 뒤 하는 확인 — 개발 App 이 모듈 형식 등록을 마치고 주 창을 만드는지만 본다(배포 확인과 같은 띄우기).
    배포 확인(정적 링크 배포본)은 모듈 DLL 을 올리지 않아 개발 빌드의 등록 길(`loadModuleLibraries` → `registerPendingTypes`)을 지나지 않는다."""
    result = _launch_and_close_app(project_root, "AppStartup", [], preset, STARTUP_TIMEOUT_SECONDS)
    print(f"[startup-check] {preset} App: {'PASS' if result.passed else 'FAIL'} - {result.reason} ({result.log_path})", flush=True)
    if result.passed is False:
        report_log_lines(result)
    return ExitCode.PASSED if result.passed else ExitCode.FAILURE


def run_shipping_check(project_root: Path, skip_build: bool) -> int:
    """`preflight shipping-check` 의 몸통 — 종료 코드를 돌려준다."""
    # 리플레이 넷은 이 차례로 돈다 — 녹화 줄이 쓴 파일을 뒤 셋이 읽는다.
    list_run = ((run_app, HOST_SHIPPING_CLIENT_PRESET), (run_server, HOST_SHIPPING_SERVER_PRESET), (run_windows_service, WINDOWS_SHIPPING_SERVER_PRESET), (run_dev_arguments_rejected, HOST_SHIPPING_CLIENT_PRESET),
                (run_replay_record, HOST_SHIPPING_CLIENT_PRESET), (run_replay_play, HOST_SHIPPING_CLIENT_PRESET), (run_replay_truncated, HOST_SHIPPING_CLIENT_PRESET),
                (run_replay_newer_version, HOST_SHIPPING_CLIENT_PRESET))
    if skip_build is False:
        list_failed_build = [preset for preset in dict.fromkeys(preset for _, preset in list_run) if _build_preset(project_root, preset) is False]
        if list_failed_build:
            print(f"[shipping-check] FAILED build: {', '.join(list_failed_build)}", flush=True)
            for preset in list_failed_build:
                _report_cook_log(project_root, preset)
            return ExitCode.FAILURE

    # `--skip-build`(build 단계가 지은 산출물)에서도 본다.
    all_passed = all([validate_build_folders(project_root, preset) for preset in dict.fromkeys(preset for _, preset in list_run)])
    for result in [*validate_shipping_images(project_root), validate_redirect_tables(project_root), _validate_no_libraries(project_root)]:
        print(f"[shipping-check] {result.name}: {'PASS' if result.passed else 'FAIL'} - {result.reason}", flush=True)
        all_passed = all_passed and result.passed
    list_failed_preset: list[str] = []
    for run, preset in list_run:
        result = evaluate_result(run(project_root))
        print(f"[shipping-check] {result.name}: {result.label} - {result.reason} ({result.log_path})", flush=True)
        if result.skipped:
            continue
        report_log_lines(result)
        if result.passed is False:
            all_passed = False
            list_failed_preset.append(preset)
    for preset in dict.fromkeys(list_failed_preset):
        _report_cook_log(project_root, preset)  # 실행이 진 까닭이 팩(빠진 셰이더 · 데이터)이면 굽기 로그에 그 줄이 있다
    return ExitCode.PASSED if all_passed else ExitCode.FAILURE


# ------------------------------------------------------------------------------
# web-package-check — 웹 묶음을 브라우저에서 띄운다
# ------------------------------------------------------------------------------
#: Chrome, 없으면 Edge(둘 다 Chromium 이라 같은 DevTools 프로토콜) — 임시 프로필로 띄운다.
BROWSER_CANDIDATES = (
    r"%ProgramFiles%\Google\Chrome\Application\chrome.exe",
    r"%ProgramFiles(x86)%\Google\Chrome\Application\chrome.exe",
    r"%LOCALAPPDATA%\Google\Chrome\Application\chrome.exe",
    r"%ProgramFiles(x86)%\Microsoft\Edge\Application\msedge.exe",
    r"%ProgramFiles%\Microsoft\Edge\Application\msedge.exe",
)

CHECK_PAGE_NAME = "check.html"
REPORT_PREFIX = "/__swcheck/"
DEFAULT_PORT = 8090
#: 표지 파일 — App.cpp 의 kWebPersistentRoot(IDBFS 마운트) 아래다. 두 곳이 같은 자리를 쓴다.
PROBE_PATH = "/persistent/.swwebcheck"
#: 브라우저가 페이지를 열고 보고를 마칠 때까지의 상한 — 묶음 내려받기 · wasm 컴파일 · IDBFS 읽기 · 오디오 시작. 확인은 오디오 시작 줄이 오면 곧바로 한다.
LOAD_ALLOWANCE_SECONDS = read_script_time_limit("_webLoadAllowanceSeconds")
#: 웹 오디오 백엔드(Engine/Audio/Web/WebAudioBackend.js)가 워클릿이 처음 샘플을 꺼냈을 때 Module.print 로 내는 줄의 앞머리 — 믹서 스레드 → 링 → 워클릿이 흐른다는 판정이다.
AUDIO_STARTED_LINE = "O [WebAudio] output started"
STOP_TIMEOUT_SECONDS = read_script_time_limit("_webStopSeconds")
#: Chromium 이 사용자 데이터 폴더를 쥐는 잠금 파일(Windows). 같은 프로필로 다시 띄우려면 앞 브라우저가 이것을 놓아야 한다.
PROFILE_LOCK_NAME = "lockfile"
#: 시나리오 실행은 개발 빌드다 — 배포 빌드(`PRESET_NAME`)에는 실행기도 시나리오 팩도 없다.
SCENARIO_PRESET_NAME = WEB_RELEASE_PRESET
#: 시나리오가 끝나기까지의 상한(초) — 시나리오의 프레임 시한이 먼저 진다. 이것은 앱이 멈춘 때의 끝이다.
SCENARIO_SECONDS = read_script_time_limit("_webScenarioSeconds")
#: 확인 페이지의 보고 스크립트. `probe` 쿼리가 run 1(write) · run 2(read)를 가른다. Module.FS 는 Web.cmake 의 EXPORTED_RUNTIME_METHODS 가 내보낸다.
REPORTER_SCRIPT = """<script>
(() => {{
    const probe = new URLSearchParams(location.search).get("probe");
    const post = (type, body) => fetch("{prefix}" + type, {{ method: "POST", body: body }});
    const print = Module.print;
    const printErr = Module.printErr;
    let checked = false;
    const check = async () => {{
        if (checked) return;
        checked = true;
        await new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve)));
        const blob = await new Promise((resolve) => Module.canvas.toBlob(resolve, "image/png"));
        if (blob) await post("screen", blob);
        if (probe === "write") {{
            const token = "{token}";
            Module.FS.writeFile("{probePath}", token);
            await new Promise((resolve) => Module.FS.syncfs(false, (error) => {{ post("probe", error ? "E " + error : "written " + token).then(resolve); }}));
        }} else {{
            let text = "missing";
            try {{ text = "read " + Module.FS.readFile("{probePath}", {{ encoding: "utf8" }}); }} catch (error) {{ }}
            await post("probe", text);
        }}
        post("done", "");
    }};
    Module.print = (text) => {{ print(text); post("log", "O " + text); if (text.startsWith("{audioStarted}")) check(); }};
    Module.printErr = (text) => {{ printErr(text); post("log", "E " + text); }};
    window.addEventListener("error", (event) => post("log", "E window: " + event.message));
    window.addEventListener("unhandledrejection", (event) => post("log", "E rejection: " + event.reason));
    Module.onExit = (code) => post("exit", "exit " + code);
    Module.onAbort = (what) => post("exit", "abort " + what);
    post("gpu", navigator.gpu ? "yes" : "no");
    (navigator.gpu ? navigator.gpu.requestAdapter() : Promise.resolve(null)).then((adapter) => post("adapter", adapter ? "yes" : "no"), () => post("adapter", "no"));
}})();
</script>
"""


#: 시나리오 확인 페이지의 보고 스크립트 — 앱 인자를 넘기고, 앱이 끝나면(종료 코드) 보고를 마친다.
SCENARIO_REPORTER_SCRIPT = """<script>
(() => {{
    const post = (type, body) => fetch("{prefix}" + type, {{ method: "POST", body: body }});
    const print = Module.print;
    const printErr = Module.printErr;
    Module.arguments = {arguments};
    Module.print = (text) => {{ print(text); post("log", "O " + text); }};
    Module.printErr = (text) => {{ printErr(text); post("log", "E " + text); }};
    window.addEventListener("error", (event) => post("log", "E window: " + event.message));
    window.addEventListener("unhandledrejection", (event) => post("log", "E rejection: " + event.reason));
    Module.onExit = (code) => post("exit", "exit " + code).then(() => post("done", ""));
    Module.onAbort = (what) => post("exit", "abort " + what).then(() => post("done", ""));
    post("gpu", navigator.gpu ? "yes" : "no");
    (navigator.gpu ? navigator.gpu.requestAdapter() : Promise.resolve(null)).then((adapter) => post("adapter", adapter ? "yes" : "no"), () => post("adapter", "no"));
}})();
</script>
"""


def _make_scenario_arguments(scenario: str) -> list[str]:
    """시나리오 하나를 돌리는 앱 인자다. 웹의 사용자 폴더는 페이지의 가상 폴더(임시 프로필)라 자동화 폴더 밖이어도 사람의 상태를 건드리지 않는다."""
    return [app_run.option("scenario", scenario), app_run.flag("unattended"), app_run.variable("gv_automationAllowOutsideUserData", "true")]


def _find_browser() -> str | None:
    for candidate in BROWSER_CANDIDATES:
        path = os.path.expandvars(candidate)
        if Path(path).is_file():
            return path
    return None


@dataclass
class RunReport:
    """한 번의 브라우저 실행이 보낸 보고입니다."""

    list_line: list[str] = field(default_factory=list)
    gpu: str = ""
    adapter: str = ""
    exit: str = ""
    probe: str = ""
    screen: bytes = b""
    done: threading.Event = field(default_factory=threading.Event)


class CheckRequestHandler(IsolatedRequestHandler):
    """정적 파일 + 보고 끝점 — 보고는 지금 실행의 `RunReport` 에 쌓는다."""

    report: RunReport = RunReport()
    log_access = False   # 요청마다의 접근 로그는 보고 줄을 가린다

    def do_POST(self) -> None:  # noqa: N802 — http.server 의 이름
        body = read_request_body(self)
        if body is None:
            return   # 400 · 413 을 보냈다
        category =self.path.removeprefix(REPORT_PREFIX) if self.path.startswith(REPORT_PREFIX) else ""
        report = CheckRequestHandler.report
        text = body.decode("utf-8", errors="replace")
        if category == "log":
            report.list_line.append(text)
        elif category == "gpu":
            report.gpu = text
        elif category == "adapter":
            report.adapter = text
        elif category == "exit":
            report.exit = text
        elif category == "probe":
            report.probe = text
        elif category == "screen":
            report.screen = body
        elif category == "done":
            report.done.set()
        else:
            self.send_error(404)
            return
        self.send_response(204)
        self.end_headers()


def write_check_page(folder: Path, game: str, token: str) -> None:
    reporter = REPORTER_SCRIPT.format(prefix=REPORT_PREFIX, token=token, probePath=PROBE_PATH, audioStarted=AUDIO_STARTED_LINE.removeprefix("O "))
    (folder / CHECK_PAGE_NAME).write_text(INDEX_HTML.format(title=f"{game} check", loader=PACK_LOADER_NAME, reporter=reporter), encoding="utf-8", newline="\n")


def write_scenario_page(folder: Path, game: str, scenario: str) -> None:
    reporter = SCENARIO_REPORTER_SCRIPT.format(prefix=REPORT_PREFIX, arguments=json.dumps(_make_scenario_arguments(scenario)))
    (folder / CHECK_PAGE_NAME).write_text(INDEX_HTML.format(title=f"{game} scenario", loader=PACK_LOADER_NAME, reporter=reporter), encoding="utf-8", newline="\n")


def _stop_process_tree(process: subprocess.Popen[bytes]) -> None:
    """띄운 브라우저와 그 자식(렌더러 · GPU 프로세스)을 PID 로 끝냅니다 — 자식이 남으면 다음 실행이 같은 프로필을 열지 못한다."""
    kill_process_tree(process)
    try:
        process.wait(timeout=STOP_TIMEOUT_SECONDS)
    except subprocess.TimeoutExpired:
        process.kill()


def _is_profile_locked(profile_dir: Path) -> bool:
    """Chromium 이 프로필의 `lockfile` 을 쥐고 있으면 참(Windows — 쥔 동안은 지울 수 없다). 지워지면 다음 실행이 같은 프로필을 연다."""
    try:
        (profile_dir / PROFILE_LOCK_NAME).unlink(missing_ok=True)
        return False
    except PermissionError:
        return True


def _wait_profile_released(profile_dir: Path) -> None:
    """끝낸 브라우저의 자식이 프로필 잠금을 놓을 때까지 기다린다. 시한을 넘기면 멈춘다 — 다음 실행이 프로필을 못 열어 엉뚱한 까닭으로 진다."""
    if wait_until(lambda: _is_profile_locked(profile_dir) is False, STOP_TIMEOUT_SECONDS) is False:
        raise CommandError(f"the browser kept {profile_dir / PROFILE_LOCK_NAME} for {STOP_TIMEOUT_SECONDS}s after it was stopped")


def _run_browser(browser: str, profile_dir: Path, url: str, headed: bool, timeout_seconds: int) -> RunReport:
    """브라우저 하나를 띄워 `done` 보고(또는 시한)까지 기다린 뒤 그 프로세스(PID)를 끝냅니다."""
    report = RunReport()
    CheckRequestHandler.report = report
    # 자동 재생 정책을 끈다 — 사용자 몸짓 없이도 AudioContext 가 돌아야 오디오 판정을 할 수 있다.
    command = [browser, f"--user-data-dir={profile_dir}", "--no-first-run", "--no-default-browser-check", "--enable-unsafe-webgpu", "--autoplay-policy=no-user-gesture-required"]
    if headed is False:
        command.append("--headless=new")
    process = spawn_process([*command, url])
    try:
        report.done.wait(timeout_seconds)
    finally:
        _stop_process_tree(process)
        _wait_profile_released(profile_dir)
    return report


def evaluate_run(name: str, report: RunReport) -> list[str]:
    """한 실행의 실패 까닭 목록입니다(비면 통과)."""
    list_failure: list[str] = []
    if report.done.is_set() is False:
        list_failure.append(f"{name}: the page did not finish the check in time")
    if report.gpu != "yes":
        list_failure.append(f"{name}: navigator.gpu is missing ({report.gpu or 'no report'})")
    elif report.adapter != "yes":
        list_failure.append(f"{name}: navigator.gpu.requestAdapter() gave no adapter ({report.adapter or 'no report'})")
    if report.exit:
        list_failure.append(f"{name}: the app ended during the check ({report.exit})")
    if any(line.startswith(AUDIO_STARTED_LINE) for line in report.list_line) is False:
        list_failure.append(f"{name}: the audio worklet never pulled samples from the mixer ring ('{AUDIO_STARTED_LINE[2:]}' missing)")
    list_failure.extend(f"{name}: {line[2:]}" for line in report.list_line if line.startswith("E "))
    return list_failure


def evaluate_scenario(report: RunReport) -> list[str]:
    """시나리오 실행의 실패 까닭 목록입니다(비면 통과)."""
    list_failure: list[str] = []
    if report.done.is_set() is False:
        list_failure.append("scenario: the app did not end in time")
    if report.gpu != "yes" or report.adapter != "yes":
        list_failure.append(f"scenario: no WebGPU adapter (navigator.gpu {report.gpu or 'no report'}, adapter {report.adapter or 'no report'})")
    if report.exit != "exit 0":
        list_failure.append(f"scenario: the app ended with '{report.exit or 'no report'}' (Config/Build/ProcessExitCodes.json)")
    list_failure.extend(f"scenario: {line[2:]}" for line in report.list_line if line.startswith("E "))
    return list_failure


def _print_result(game: str, list_failure: list[str], out_dir: Path) -> int:
    for failure in list_failure:
        print(f"[web-package-check] {failure}")
    status = "FAILED" if list_failure else "PASSED"
    print(f"[web-package-check] {status} {game} — logs in {out_dir}")
    return ExitCode.FAILURE if list_failure else ExitCode.PASSED


def _run_until_adapter(browser: str, profile: Path, url: str, headed: bool, timeout_seconds: int) -> tuple[RunReport, bool]:
    """한 번 띄우고, 헤드리스에서 어댑터를 못 받는 기계면 창을 띄워 다시 돕니다. 실제로 쓴 방식(창을 띄웠나)도 돌려줍니다."""
    report = _run_browser(browser, profile, url, headed, timeout_seconds)
    if headed is False and report.gpu == "yes" and report.adapter == "no":
        print("[web-package-check] headless WebGPU gave no adapter on this machine - running again with a browser window")
        headed = True
        report = _run_browser(browser, profile, url, headed, timeout_seconds)
    return report, headed


class WebCheckCommand(Command):
    name = "web-package-check"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--skip-package", action="store_true", help="묶음을 다시 만들지 않는다(build/Web-Shipping/Web/<게임> 을 그대로 쓴다)")
        parser.add_argument("--scenario", default="", help="시나리오 경로 — 개발 빌드(Web-Release)로 이 시나리오 하나를 돌려 종료 코드로 판정한다(입력)")
        parser.add_argument("--headed", action="store_true", help="처음부터 브라우저 창을 띄운다(헤드리스가 어댑터를 못 받으면 알아서 창으로 다시 돈다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        project_root = context.root
        build_dir = get_build_dir(SCENARIO_PRESET_NAME if args.scenario else PRESET_NAME, project_root).resolve()
        folder = build_dir / "Web" / GAME_NAME
        if args.skip_package is False:
            # 시나리오는 개발 빌드(자동화 실행기가 있다)로 돌린다 — 자동화 전용 팩(dev)의 시나리오 · 맵을 함께 담는다.
            make_web_package(GAME_NAME, build_dir, build_dir / "Bin" / PACK_FOLDER_NAME, folder, project_root, include_automation=bool(args.scenario))
        elif (folder / "App.wasm").is_file() is False:
            print(f"[web-package-check] FAILED {folder} has no package - run without --skip-package")
            return ExitCode.USAGE_ERROR
        browser = _find_browser()
        if browser is None:
            print("[web-package-check] FAILED Chrome or Edge not found (BROWSER_CANDIDATES)")
            return ExitCode.USAGE_ERROR

        token = secrets.token_hex(8)
        if args.scenario:
            write_scenario_page(folder, GAME_NAME, args.scenario)
        else:
            write_check_page(folder, GAME_NAME, token)
        out_dir = folder / "check"
        shutil.rmtree(out_dir, ignore_errors=True)
        out_dir.mkdir(parents=True)
        handler = functools.partial(CheckRequestHandler, directory=str(folder))
        server = make_server(handler, "127.0.0.1", DEFAULT_PORT)
        serve_in_background(server)
        list_failure: list[str] = []
        if args.scenario:
            try:
                with tempfile.TemporaryDirectory(prefix="swwebcheck-") as profile:
                    report, _ = _run_until_adapter(browser, Path(profile), f"http://localhost:{DEFAULT_PORT}/{CHECK_PAGE_NAME}", args.headed, SCENARIO_SECONDS)
            finally:
                server.shutdown()
                server.server_close()
            (out_dir / "scenario.log").write_text("\n".join(report.list_line) + "\n", encoding="utf-8", newline="\n")
            return _print_result(GAME_NAME, evaluate_scenario(report), out_dir)
        try:
            with tempfile.TemporaryDirectory(prefix="swwebcheck-") as profile:
                timeout_seconds = LOAD_ALLOWANCE_SECONDS
                base_url = f"http://localhost:{DEFAULT_PORT}/{CHECK_PAGE_NAME}"
                first, headed = _run_until_adapter(browser, Path(profile), f"{base_url}?probe=write", args.headed, timeout_seconds)
                second = _run_browser(browser, Path(profile), f"{base_url}?probe=read", headed, timeout_seconds)
        finally:
            server.shutdown()
            server.server_close()

        for name, report in (("run1", first), ("run2", second)):
            (out_dir / f"{name}.log").write_text("\n".join(report.list_line) + "\n", encoding="utf-8", newline="\n")
            list_failure.extend(evaluate_run(name, report))
        if first.screen:
            (out_dir / "screen.png").write_bytes(first.screen)
        else:
            list_failure.append("run1: no screen image (canvas.toBlob gave nothing)")
        if first.probe != f"written {token}":
            list_failure.append(f"run1: IDBFS write failed ({first.probe or 'no report'})")
        if second.probe != f"read {token}":
            list_failure.append(f"run2: IDBFS did not keep the marker across sessions ({second.probe or 'no report'})")

        return _print_result(GAME_NAME, list_failure, out_dir)
