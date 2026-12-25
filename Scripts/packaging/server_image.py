#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
@file server_image.py
@brief 리눅스 전용 서버 패키지(`build-package --target Server` 의 폴더) + 운영 설정 하나를 배포 묶음(tar.gz + systemd 유닛)으로 만든다. 컨테이너 이미지는 선택이다.

| 단계 | 하는 일 |
| --- | --- |
| check | 묶을 서버 실행 파일로 `-check-config -server-config=<설정>` 을 돌린다 — 종료 0 이 아니면 멈춘다(11 = 잘못된 설정). 리눅스가 아니면 WSL 로 돌린다 |
| unit  | `swserver-<게임>.service` — 루트 아닌 사용자, 종료 신호(SIGTERM)로 드레인, 시한은 설정의 드레인 + 저장 시간보다 길게, 비밀은 `EnvironmentFile`(묶음에 없다) |
| tar   | `opt/swserver/<게임>/`(패키지) · `etc/swserver/<게임>.json`(설정)과 옆 `.online.json`(있으면) · `etc/systemd/system/<유닛>` · `etc/sysusers.d` · `etc/tmpfiles.d` 조각을 한 tar.gz 로 |
| image | `--image <태그>` 이면 `deploy/docker/Dockerfile` 로 `docker build`(선택) |

비밀(토큰 · 비밀번호 · 키)은 묶지 않는다 — 설정의 `*Environment` 칸이 가리키는 환경 변수를 `/etc/swserver/<게임>.env`(운영자가 두는 파일, 0600)가 준다.
설치(대상 기계, 루트): `tar -xzf <묶음> -C /` → `systemd-sysusers && systemd-tmpfiles --create` → `systemctl enable --now swserver-<게임>`. 가운데 줄이 서비스 사용자와
쓰기 폴더(그 게임의 데이터 폴더 — 아래에 산출물 폴더 · `Cache` · `State` 가 선다)를 만든다 — 유닛은 그 폴더만 쓸 수 있고(`ProtectSystem=strict`), 없으면 systemd 가 유닛을 띄우지 못한다.
언리얼 전용 서버 패키징(BuildCookRun -server) 뒤 운영이 따로 쓰는 유닛 · 이미지를, 같은 설정 검사를 지난 한 벌로 만든다.

사용법:
    py -3 -m Scripts server-image --package build/Cache/Packages/Hub-Server --config Config/Server/Hub.json
    py -3 -m Scripts server-image ... --image registry.example.com/hub-server:1.0.0

게임 이름(설치 폴더 · 유닛 이름)은 `project_constants.GAME_NAME` 이다.
"""

from __future__ import annotations

import argparse
import re
import tarfile
import tempfile
from pathlib import Path, PurePosixPath

from common.config_file import CONFIG_BASE_KEY, require_config
from common.script_command import Command, CommandError, ScriptContext
from common.exit_code import ExitCode
from common.host_platform import is_windows_host
from common.wsl_path import to_wsl_path
from common.project_paths import get_project_root
from common.project_constants import DIR_CACHE, ENV_SW_USER_DATA_ROOT, GAME_NAME
from common.run_process import run_process
from common.script_read_keys import ScriptMember

SERVER_EXECUTABLE = "Server"
INSTALL_ROOT = PurePosixPath("/opt/swserver")
CONFIG_ROOT = PurePosixPath("/etc/swserver")
UNIT_ROOT = PurePosixPath("/etc/systemd/system")
USER_FRAGMENT_ROOT = PurePosixPath("/etc/sysusers.d")
FOLDER_FRAGMENT_ROOT = PurePosixPath("/etc/tmpfiles.d")
SERVICE_USER = "swserver"
#: 설정의 드레인 · 저장 시간 위에 더하는 여유(초) — systemd 가 SIGKILL 로 드레인을 끊지 않게.
STOP_MARGIN_SECONDS = 30
DOCKERFILE = Path("deploy") / "docker" / "Dockerfile"


class ServerImageError(CommandError):
    """단계 하나가 실패했다. 메시지가 `[server-image] FAILED` 줄의 이유다."""


#: 게임 이름은 systemd 유닛 이름 · 설치 폴더 · tar 경로에 그대로 들어간다. `/` · `..` · 줄바꿈 · `=` 같은 글자를 막으려고 이 꼴만 받는다.
GAME_NAME_PATTERN = re.compile(r"[A-Za-z0-9][A-Za-z0-9_-]{0,63}")


def require_game_name(game: str) -> str:
    """@p game 이 `GAME_NAME_PATTERN` 에 맞으면 그대로 돌려주고, 아니면 멈춘다(유닛 글 · 루트 tar 경로를 만들기 전에)."""
    if GAME_NAME_PATTERN.fullmatch(game) is None:
        raise ServerImageError(f"게임 이름은 영문 · 숫자 · '_' · '-' 로 64 자까지다(첫 글자는 영문 · 숫자): {game!r}")
    return game


def _user_data_folder_name(game: str) -> str:
    """사용자 데이터 뿌리 아래 게임 폴더 이름 — 엔진 `UserDataPath` 의 `makeFolderName` 과 같이 소문자다. 데이터와 산출물 폴더 · `Cache` · `State` 가 함께 든다."""
    return require_game_name(game).lower()


def read_stop_seconds(config: dict) -> int:
    """systemd `TimeoutStopSec` — 드레인 + 저장 + 여유. 두 칸이 없으면 멈춘다(서버 설정 스키마의 필수 운영 값이다)."""
    try:
        return int(config[ScriptMember.ServerConfig._drainWait]) + int(config[ScriptMember.ServerConfig._shutdownGrace]) + STOP_MARGIN_SECONDS
    except (KeyError, TypeError, ValueError) as exception:
        raise ServerImageError(f"설정에 {ScriptMember.ServerConfig._drainWait} · {ScriptMember.ServerConfig._shutdownGrace} 정수가 있어야 한다 ({exception!r})") from exception


def make_unit_text(game: str, stop_seconds: int) -> str:
    """systemd 유닛 글. 경로는 묶음의 설치 자리와 같다."""
    install_dir = INSTALL_ROOT / require_game_name(game)
    return f"""[Unit]
Description={game} dedicated server
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
User={SERVICE_USER}
Group={SERVICE_USER}
WorkingDirectory={install_dir}
ExecStart={install_dir / SERVER_EXECUTABLE} -server-config={CONFIG_ROOT / (game + '.json')}
# 비밀(토큰 · 비밀번호)은 운영자가 둔 파일에서만 온다 — 없으면 기동하지 않는다(서버가 빈 토큰으로 뜨지 않는 것과 같은 규칙).
EnvironmentFile={CONFIG_ROOT / (game + '.env')}
# 배포본은 사용자 데이터 뿌리 아래 게임 폴더(`<뿌리>/<게임 소문자>`)에 데이터와 산출물 폴더 · `Cache` · `State` 를 함께 쓴다(UserDataPath · ProcessRoots::findInstalledDataFolder). 뿌리를 설치 폴더로 주어 아래 쓰기 폴더가 곧 그 게임 폴더다.
Environment={ENV_SW_USER_DATA_ROOT}={install_dir}
KillSignal=SIGTERM
TimeoutStopSec={stop_seconds}
Restart=on-failure
RestartSec=5
NoNewPrivileges=true
ProtectSystem=strict
ProtectHome=true
PrivateTmp=true
ReadWritePaths={install_dir / _user_data_folder_name(game)}

[Install]
WantedBy=multi-user.target
"""


def _make_service_user_text() -> str:
    """서비스 사용자를 만드는 sysusers.d 조각(같은 이름의 그룹도 생긴다). https://www.freedesktop.org/software/systemd/man/latest/sysusers.d.html"""
    return f'u {SERVICE_USER} - "SW Engine dedicated server" {INSTALL_ROOT}\n'


def _make_writable_folder_text(game: str) -> str:
    """쓰기 폴더를 서비스 사용자 것으로 만드는 tmpfiles.d 조각. https://www.freedesktop.org/software/systemd/man/latest/tmpfiles.d.html"""
    return f"d {INSTALL_ROOT / require_game_name(game) / _user_data_folder_name(game)} 0750 {SERVICE_USER} {SERVICE_USER} -\n"


def _run_config_check(package_dir: Path, config_path: Path) -> None:
    """묶을 실행 파일로 설정을 검사한다. 리눅스 실행 파일이므로 윈도우에서는 WSL 로 돈다 — 둘 다 없으면 멈춘다(검사 없이 묶지 않는다)."""
    executable = package_dir / SERVER_EXECUTABLE
    if is_windows_host():
        command = ["wsl.exe", "--", to_wsl_path(executable), "-check-config", f"-server-config={to_wsl_path(config_path)}"]
    else:
        command = [str(executable), "-check-config", f"-server-config={config_path.resolve()}"]
    result = run_process(command, cwd=package_dir, capture=False)
    if not result.launched:
        raise ServerImageError(f"설정 검사를 돌리지 못했다: {result.stderr}")
    if result.return_code != 0:
        raise ServerImageError(f"설정 검사 실패(종료 {result.return_code} — 11 은 잘못된 설정): {config_path}")


def write_archive(out_path: Path, package_dir: Path, config_path: Path, game: str, unit_text: str) -> None:
    """@p config_path 와 옆 `.online.json`(있으면 — `_bOnlineServices` 서버는 그것 없이 기동하지 못한다)을 함께 묶는다."""
    require_game_name(game)
    list_config = [(config_path, f"{game}.json")]
    online_path = config_path.with_suffix(".online.json")
    if online_path.is_file():
        list_config.append((online_path, f"{game}.online.json"))
    for path, _ in list_config:
        if CONFIG_BASE_KEY in require_config(path):
            raise ServerImageError(f"`{CONFIG_BASE_KEY}` 를 쓰는 설정은 묶지 않는다 — 바탕 파일은 대상 기계에 없어 서버가 기동하지 못한다. 바탕의 칸을 합친 파일 하나로 준다: {path}")
    map_text = {
        UNIT_ROOT / f"swserver-{game}.service": unit_text,
        USER_FRAGMENT_ROOT / f"{SERVICE_USER}.conf": _make_service_user_text(),
        FOLDER_FRAGMENT_ROOT / f"swserver-{game}.conf": _make_writable_folder_text(game),
    }
    install_arcname = str((INSTALL_ROOT / game).relative_to("/"))
    executable_arcname = f"{install_arcname}/{SERVER_EXECUTABLE}"
    with tempfile.TemporaryDirectory(prefix="swserverimage-") as folder:
        with tarfile.open(out_path, "w:gz") as archive:
            def set_mode(info: tarfile.TarInfo) -> tarfile.TarInfo:
                # 호스트 파일의 모드를 옮기지 않는다. Windows 에서 묶으면 0777 · 0666 이라 `tar -xzf … -C /` 가 /opt · /etc 에 누구나 쓰는 파일을 둔다.
                info.uid = info.gid = 0
                info.uname = info.gname = "root"
                if info.isdir():
                    info.mode = 0o755
                elif info.isfile():
                    info.mode = 0o755 if info.name == executable_arcname else 0o644
                return info
            archive.add(package_dir, arcname=install_arcname, filter=set_mode)
            for path, name in list_config:
                archive.add(path, arcname=str((CONFIG_ROOT / name).relative_to("/")), filter=set_mode)
            for index, (path, text) in enumerate(map_text.items()):
                text_file = Path(folder) / str(index)
                text_file.write_text(text, encoding="utf-8", newline="\n")
                archive.add(text_file, arcname=str(path.relative_to("/")), filter=set_mode)


#: ELF 헤더 `e_machine` → 컨테이너 플랫폼(EM_X86_64=62, EM_AARCH64=183). https://gabi.xinuos.com/elf/a-emachine.html
MAP_ELF_MACHINE_PLATFORM: dict[int, str] = {62: "linux/amd64", 183: "linux/arm64"}


def read_image_platform(executable: Path) -> str:
    """묶는 실행 파일의 CPU 로 `docker build --platform` 값을 정한다. 빌드하는 호스트가 아니라 담는 바이너리가 답이다. 다른 형식 · CPU 면 멈춘다."""
    with executable.open("rb") as handle:
        header = handle.read(20)
    # e_ident: 매직 4 바이트, 5 번째가 EI_DATA(1 = 리틀 엔디언). e_machine 은 18 바이트 자리의 2 바이트다.
    machine = int.from_bytes(header[18:20], "little") if len(header) == 20 and header[:4] == b"\x7fELF" and header[5] == 1 else None
    platform = MAP_ELF_MACHINE_PLATFORM.get(machine)
    if platform is None:
        raise ServerImageError(f"x86-64 · AArch64 리눅스 ELF 가 아니다: {executable} (e_machine={machine})")
    return platform


def _build_image(project_root: Path, package_dir: Path, tag: str, base_image: str | None) -> None:
    command = ["docker", "build", "--platform", read_image_platform(package_dir / SERVER_EXECUTABLE), "-f", str(project_root / DOCKERFILE), "-t", tag]
    if base_image:
        command += ["--build-arg", f"BASE_IMAGE={base_image}"]
    command.append(str(package_dir))
    if not run_process(command, capture=False).succeeded:
        raise ServerImageError(f"docker build 실패: {tag}")


def _make_server_image(package_dir: Path, config_path: Path, game: str, out_dir: Path, image_tag: str | None, base_image: str | None = None) -> Path:
    require_game_name(game)
    if (package_dir / SERVER_EXECUTABLE).is_file() is False:
        raise ServerImageError(f"서버 패키지에 `{SERVER_EXECUTABLE}` 가 없다: {package_dir} — `build-package --target Server` 의 리눅스 패키지 폴더를 준다")
    config = require_config(config_path)
    stop_seconds = read_stop_seconds(config)
    _run_config_check(package_dir, config_path)
    out_dir.mkdir(parents=True, exist_ok=True)
    out_path = out_dir / f"{game}-server.tar.gz"
    write_archive(out_path, package_dir, config_path, game, make_unit_text(game, stop_seconds))
    if image_tag:
        _build_image(get_project_root(), package_dir, image_tag, base_image)
    return out_path


class ServerImageCommand(Command):
    name = "server-image"
    help = "리눅스 서버 패키지 + 운영 설정을 배포 tar.gz(systemd 유닛)로 묶는다 — 묶을 서버로 -check-config 를 먼저 돌린다(--image 면 컨테이너 이미지도)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--package", type=Path, required=True, help="`build-package --target Server` 가 만든 리눅스 서버 패키지 폴더")
        parser.add_argument("--config", type=Path, required=True, help="운영 설정(ServerConfig JSON) — 비밀은 넣지 않는다")
        parser.add_argument("--image", help="docker 이미지 태그 — 주면 deploy/docker/Dockerfile 로 이미지도 짓는다")
        parser.add_argument("--base-image", help="이미지의 바탕(기본 debian:trixie-slim). 빌드한 배포판의 glibc 가 더 새로우면 그 배포판을 준다(예: ubuntu:26.04)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        out_path = _make_server_image(args.package, args.config, GAME_NAME, context.root / DIR_CACHE / "ServerImages", args.image, args.base_image)
        print(f"[server-image] OK: {out_path}")
        return ExitCode.PASSED
