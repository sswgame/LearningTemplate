"""
Scripts/common/script_command.py

명령의 기반과 명령 표, cmake 를 부르는 입구, WSL 경로 바꾸기.
"""

from __future__ import annotations

import abc
import argparse
import functools
import importlib
import json
import shutil
import sys
import textwrap
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Mapping, NoReturn, Sequence

from common.command_output import Problem, output
from common.run_process import ExitCode, ProcessResult, run_process
from common.git import get_main_working_tree
from common.project_constants import CMAKE_PRESETS_FILE
from common.project_paths import get_project_root


# ------------------------------------------------------------------------------
# 명령의 기반 — 명령 하나 = `Command` 하위 클래스 하나(언리얼 AutomationTool 의 BuildCommand, Django 의 management command 와 같은 모양)와 표 `COMMANDS` 의 한 줄.
#
# 표가 이름 → (모듈, 도움말)의 정본이다. 부른 명령의 모듈 하나만 import 하므로 명령을 더해도 다른 명령(커밋 훅 린트)이 느려지지 않고, 망가진 명령 하나가 나머지를 막지 않는다.
# 표가 없으면 명령마다 저장소의 스크립트 글을 모두 훑어야 하는데 빌드마다 도는 생성기에 105 ~ 160 ms 가 든다. 표에 없는 `Command` 클래스는 테스트(`Scripts.ScriptCommand`)가 잡는다.
# ------------------------------------------------------------------------------
class CommandError(Exception):
    """일이 실패했다 — 트레이스백 대신 문제 줄 하나와 FAILURE 로 끝난다. 고칠 파일을 알면 @p path · @p line 을 준다(편집기에서 그 줄로 넘어간다)."""

    def __init__(self, message: str, path: str = "", line: int = 1) -> None:
        super().__init__(f"{path}: {message}" if path else message)
        self.problem = Problem(message, path, line)


class CommandParser(argparse.ArgumentParser):
    """명령의 인자 파서 — 명령이 도는 동안 낸 사용법 오류(`self.parser.error`)도 문제 줄로 나온다."""

    def error(self, message: str) -> NoReturn:
        if not output.is_started:
            super().error(message)
        output.problem(Problem(message, fix=f"{self.prog} --help"))
        self.exit(ExitCode.USAGE_ERROR)


@dataclass(frozen=True)
class ScriptContext:
    """명령이 도는 저장소 — 루트를 스스로 찾지 않고 여기서 받는다."""

    root: Path   # 이 작업 폴더(워크트리면 그 워크트리)

    @functools.cached_property
    def main_root(self) -> Path:
        """메인 작업 폴더 — 빌드 산출물 · 검증 기록 · 이력이 있는 곳."""
        return get_main_working_tree(self.root)


class Command(abc.ABC):
    name: str   # `py -3 -m Scripts <name>` — `COMMANDS` 의 키
    parser: argparse.ArgumentParser   # `run` 이 인자 조합 오류를 알릴 때(`self.parser.error`)

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        """인자 선언(없으면 그대로 둔다)."""

    @abc.abstractmethod
    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        """일 하나 — 돌려준 값이 종료 코드다."""

    @classmethod
    def main(cls, argv: Sequence[str] | None = None) -> int:
        command = cls()
        # `--help` 의 꼬리 글은 명령 클래스의 docstring 이다(사용 예 · 판정 규칙). 파일 하나에 명령이 하나뿐이라 클래스에 적지 않은 것은 모듈 머리말을 쓴다.
        epilog = textwrap.dedent(cls.__doc__).strip("\n") if cls.__doc__ else sys.modules[cls.__module__].__doc__   # `inspect.cleandoc` 은 import 만 10 ms 다
        command.parser = CommandParser(prog=f"py -3 -m Scripts {cls.name}", description=COMMANDS[cls.name].help, epilog=epilog, formatter_class=argparse.RawDescriptionHelpFormatter)
        command.add_arguments(command.parser)
        command.parser.add_argument("--verbose", action="store_true", help="로그 파일 대신 화면에 모두 찍는다")
        args = command.parser.parse_args(argv)
        if not output.start(cls.name, args.verbose):
            with output.nest():
                return command._run_reported(args)
        code = ExitCode.FAILURE
        try:
            code = command._run_reported(args)
            return code
        except SystemExit as stopped:   # 설정 오류(`ConfigError`) · `sys.exit("까닭")` — 까닭은 파이썬이 stderr 에 찍는 대신 문제 줄로 낸다
            if stopped.code is None or isinstance(stopped.code, int):
                code = stopped.code or ExitCode.PASSED
                raise
            output.problem(stopped.code if isinstance(stopped.code, Problem) else Problem(str(stopped.code), code=cls.name))
            return code
        finally:
            output.finish(code == ExitCode.PASSED)

    def _run_reported(self, args: argparse.Namespace) -> int:
        try:
            return self.run(ScriptContext(get_project_root()), args)
        except CommandError as error:
            output.problem(error.problem._replace(code=self.name))
            return ExitCode.FAILURE


@dataclass(frozen=True)
class CommandEntry:
    """아직 import 하지 않은 명령 하나."""

    module: str
    help: str   # `--help` 에 찍히는 한 줄


#: 이름 → 명령. 폴더 차례 · 이름 차례로 적는다.
COMMANDS: dict[str, CommandEntry] = {
    "asset-ids": CommandEntry("assets.asset_reference_scan", "에셋 정체성(GUID — 곁 .meta) 검사, --fix 로 없는 GUID 만들기 · 짝 잃은 .meta 다시 붙이기 · 복사본 새 GUID, --rewrite-references 로 경로 참조를 guid: 로"),
    "bake-dye-masks": CommandEntry("assets.bake_assets", "옷 아틀라스의 천 · 가죽 · 금속 염색 마스크를 DDS 로 굽는다(--preview 로 눈 확인용 PNG)"),
    "bake-face-masks": CommandEntry("assets.bake_assets", "얼굴의 주근깨 · 홍조 · 입술 · 속눈썹 마스크를 DDS 로 굽는다(--out 폴더, 자체 제작 CC0)"),
    "bake-tone-lut": CommandEntry("assets.bake_assets", "톤 곡선(ACES 근사 · AgX · 받은 3D LUT)을 ToneCurve::LUT 이 읽는 LUT 띠 PNG 로 굽는다(--curve · --size 또는 --dds, --out)"),
    "decompress-sources": CommandEntry("assets.import_assets", "압축해 둔 임포트 원본(App --compress-sources)을 Blender 같은 바깥 도구가 열 수 있는 날 파일로 되돌린다(파일 · 폴더 경로, glTF 의 곁 파일도 함께)"),
    "import-assets": CommandEntry("assets.import_assets", "App 으로 원본을 임포트하고, 손 에셋을 덮게 되면 목록을 보이고 덮을지 묻는다(터미널이 아니면 목록만 대고 실패한다)"),
    "import-outputs": CommandEntry("assets.import_assets", "임포트 산출물과 원본 .meta 산출물 표의 어긋남(원본 없는 산출물 · 파일 없는 표 줄 · 표에 없는 산출물)을 보이고, 터미널이면 지울지 묻는다"),
    "make-ltc-table": CommandEntry("assets.make_ltc_table", "면광원 LTC 표(64 x 64)를 GGX 엽에 다시 맞춰 Source/Engine/Rendering/Renderer/Lighting/LTCTableData.generated.inl 에 쓴다"),
    "make-sky-hdri-prefabs": CommandEntry("assets.bake_assets", "HDRI 하늘 프리팹 · radiancemap 을 다시 짓는다(원본 .hdr 을 바꾼 뒤)"),
    "move-asset": CommandEntry("assets.move_asset", "에셋 파일 · 폴더를 옮기고 경로 칸(Config/Dev/AssetReferenceFields.json)의 참조를 고친다(에셋 id old new)"),
    "require-content-modules": CommandEntry("assets.pack_files", "게임 콘텐츠가 쓰는 형식의 모듈이 게임 매니페스트 의존 안인지 본다(빌드 단계)"),
    "rewrite-localization": CommandEntry("assets.rewrite_localization", "현지화 표(원문 · 번역 · 번역 메모리 · PO)를 글 수집 꼴(키 순서 · sourceHash)로 다시 쓴다"),
    "sort-pack-manifest": CommandEntry("assets.pack_files", "팩 매니페스트(*.pack.xml)의 <Data> 줄을 owner(없으면 앞) · GUID 순으로 다시 놓는다"),
    "clangd-db": CommandEntry("environment_setup.workspace_care", "clangd 컴파일 DB(build/compile_commands.json)를 프리셋 DB 에서 유니티 묶음을 펼쳐 만든다"),
    "clean-dev-caches": CommandEntry("environment_setup.workspace_care", "개발 캐시(DDC 버킷 · TidyCache · ShaderSyntaxCache · IncludeIndexCache)를 DevConfig._cacheEviction 의 나이 · 상한으로 정리한다(LRU, 연 파일은 건너뜀) — --dry-run 은 셈만"),
    "clean-workspace": CommandEntry("environment_setup.clean_workspace", "합쳐진 워크트리 · 로컬 갈래와 이 저장소의 도구가 남긴 임시 폴더의 목록 · 크기를 낸다 — --remove 를 주면 지운다"),
    "commit-message": CommandEntry("environment_setup.commit_message", "커밋 메시지 양식(정본: environment_setup/commit_message.py)을 보고 일시 · 위치를 채운다 — git commit-msg 훅이 부른다"),
    "find-git-locks": CommandEntry("environment_setup.workspace_care", "강제로 끝난 git 이 남긴 빈 잠금 파일(index.lock 등)을 찾는다 — --remove 는 연 프로세스가 없는 빈 것만 지운다"),
    "setup": CommandEntry("environment_setup.setup", "개발 PC 설치 입구 — 도구체인 탐색 · 캐시, git 훅, 프리셋 대조(--install: LLVM · vcpkg · RenderDoc · numpy 받기, --platform web|android|all: 플랫폼 SDK 받기)"),
    "asset-reference-field-list": CommandEntry("generators.build_steps", "파서가 쓴 경로 칸 목록을 경로 칸 표로 모은다(빌드 단계)"),
    "catalog-key-table": CommandEntry("generators.catalog_key_table", "카탈로그 키 표(CatalogKey<Tag> 칸 → 카탈로그 원소)를 C++ 선언에서 만들어 헤더로 쓴다(빌드 단계)"),
    "inheritance-rule-table": CommandEntry("generators.inheritance_rule_table", "리플렉션 형식의 상속 합치기 규칙 표를 C++ 선언에서 만들어 헤더로 쓴다(빌드 단계)"),
    "client-only-types": CommandEntry("generators.build_steps", "전용 서버가 짓지 않는 소스의 리플렉션 형식 이름 표를 쓴다(서버 구성 빌드가 부른다)"),
    "cook-code-digest": CommandEntry("generators.build_steps", "쿠커 코드 지문과 셰이더 컴파일러 버전을 C++ 헤더로 쓴다(빌드 단계)"),
    "cook-if-inputs-changed": CommandEntry("generators.build_steps", "쿠킹 입력 · 출력 지문이 같으면 쿠킹 명령을 건너뛴다(빌드 단계)"),
    "engine-abi-digest": CommandEntry("generators.build_steps", "Core · Engine 헤더 다이제스트(핫 리로드 ABI 대조)를 쓴다(빌드 단계)"),
    "project-constants-cmake": CommandEntry("generators.cmake_tables", "project_constants.py → CMake set() 목록(LoadConfigConstants.cmake 가 project() 앞에서 부른다)"),
    "resolve-modules": CommandEntry("generators.resolve_modules", "모듈 매니페스트를 이 구성으로 해석해 ModuleResolution.cmake 와 모듈 표를 쓴다(run-generators 와 에디터 모듈 창이 부른다)"),
    "run-generators": CommandEntry("generators.run_generators", "configure 의 파이썬 단계(setup · 생성기 · 모듈 해석)를 한 프로세스로 돈다(GenerateConfigConstants.cmake 가 부른다)"),
    "third-party-notices": CommandEntry("generators.third_party_notices", "vcpkg 설치 트리의 copyright 를 모아 서드파티 고지 파일을 쓴다(빌드 단계)"),
    "convention-audit": CommandEntry("lint.rules.convention_rules", "규칙 문서의 줄마다 강제 · 기계 검출 · 사람 판정을 세고 기계 검출의 위반을 파일:줄로 낸다(--summary 수만, --lines 규칙 줄과 지문)"),
    "format": CommandEntry("lint.lint", "clang-format(C++ 는 include 순서 포함, 셰이더) · vcpkg format-manifest(vcpkg.json) — 린트 format 의 고치는 명령"),
    "lint": CommandEntry("lint.lint", "린트 — 인자 없음: 커밋 훅(스테이지된 파일), --all: 저장소 전체, --list: 규칙 목록, <규칙 id>: 규칙 하나"),
    "shader-syntax-check": CommandEntry("lint.tool_checks", "바뀐 셰이더를 쿠커와 같은 인자로 dxc · fxc 에 넣어 컴파일만 해 본다(빌드 없이, 본 트리 App 의 컴파일 계획) — --changed [기준] · --files · --formats · --variants cover|all · --plan · --jobs"),
    "tidy": CommandEntry("lint.tool_checks", "clang-tidy 병렬 실행 · 검사별 집계(본 트리 컴파일 DB 를 읽기만 한다) — 인자 없음: 전체, --changed [기준]: 바뀐 파일만(묶음 검증), --files: 지정 파일"),
    "destruction-session": CommandEntry("network_sessions.game_sessions", "파괴 복제 실제 세션 확인 — 서버 · 클라이언트 두 프로세스의 구조 해시 맞대기(run · late_join · compare)"),
    "hide-seek-session": CommandEntry("network_sessions.game_sessions", "칠하기 숨바꼭질 2 인 — dev/game/maps/gameplay/hide_seek 를 호스트 · 클라이언트 두 프로세스로 띄워 입력 · 몸 · 붓칠 복제를 본다(run)"),
    "hub-match-session": CommandEntry("network_sessions.game_sessions", "허브 판 넷 2 프로세스 — 호스트 · 클라이언트를 띄워 배틀로얄 자기장 · 메카 아레나 · 비대칭 호러 스냅샷 · 격투 롤백 · 공격로 대전 · 구역 생존 명령 · 협동 수집 음성 · 초원 마을 협동 자리 · 레이드 판 · 숨은 역할의 가린 판이 건너가는지 본다"),
    "local-store-session": CommandEntry("network_sessions.game_sessions", "로컬 저장 변조 거절 로컬 실행 — 게임이 남긴 고스트 기록 파일을 한 바이트 고치고 다시 띄워 거절하는지 본다(ghost)"),
    "lockstep-session": CommandEntry("network_sessions.game_sessions", "락스텝 2 인 대전 — RTS 매치 미니게임(Hub starskirmish) 호스트 · 클라이언트 두 프로세스가 명령만 나눠 같은 판을 비동기 없이 도는지 본다(run)"),
    "login-connect-session": CommandEntry("network_sessions.login_connect_session", "두 프로세스 온라인 접속 시나리오 — 서버 · 클라이언트로 로그인 → 게임 접속 티켓 → 암호화 UDP 접속(mmo · match · overrun · floor · respawn · kick · room · bots · cards · cards_return · mod_refusal)"),
    "online-service-session": CommandEntry("network_sessions.online_service_session", "온라인 로컬 실행 — 전용 서버와 게임 클라이언트를 띄워 로그인 → 키트 호출까지 돈다. 저장소 · 키트 · 제공자는 --server-config 가 고른다(run · external_store · people · chat · friends · party · duplicate_login · resume · channel_queue · maintenance · drain · lobby · appeal · room · channels · channelkick · raid · raid_coop · stranger_road · world_boss · admin_live)"),
    "paired-animation-session": CommandEntry("network_sessions.game_sessions", "페어드 애니메이션 복제 실제 세션 확인 — 서버 · 클라이언트 두 프로세스의 세션 사건 맞대기(run · compare)"),
    "replay-session": CommandEntry("network_sessions.game_sessions", "전용 서버의 명령줄 리플레이 확인 — 기록 · 재생 · 잘린 기록 · 쓸 수 없는 경로를 차례로 띄워 종료 코드를 본다(run)"),
    "squad-guild-session": CommandEntry("network_sessions.game_sessions", "길드 협동 보스의 서버 판정 2 인 — dev/game/maps/gameplay/squad_battle 을 호스트 · 클라이언트 두 프로세스로 띄워 버튼 기록 재실행 · 순위 · 입장 횟수를 본다(run)"),
    "telemetry-session": CommandEntry("network_sessions.game_sessions", "텔레메트리 · 크래시 업로드 로컬 실행 — 루프백 HTTP 수신기와 게임 네 번으로 동의한 스풀 파일 · 일부러 낸 크래시의 묶음이 거절 뒤에도 남아 HTTP 로 오는지 본다(run)"),
    "build-package": CommandEntry("packaging.build_package", "Shipping 빌드 · 쿠킹 · 스테이징으로 배포 패키지 하나를 만든다(--platform Desktop · Web · Android, 웹은 --serve 로 로컬 서버까지)"),
    "output-compare": CommandEntry("packaging.output_compare", "구운 에셋 · 저장 · 리플레이 · 상태 배치의 바이트를 기준값으로 뜨고(capture) 두 기준값을 견준다(compare) — 대규모 이동 · 개명 · 직렬화 개편의 앞뒤"),
    "pack-file-server": CommandEntry("packaging.server_image", "장치 대상으로 쿠킹한 팩 폴더를 읽기 전용 HTTP 로 내준다(개발 전용 — 장치는 App -fileserve=<주소>, 기본 127.0.0.1:1112 + adb reverse)"),
    "serialization-compat-check": CommandEntry("packaging.serialization_compat_check", "저장 형식(꾸미기 스키마 · 상태 배치 · 레코드 형식)을 출시 스냅숏과 견준다 — 출시 뒤 판을 올리지 않은 바뀜은 실패(쿠킹이 먼저 돈다), --fix 는 추론할 수 있는 제거 단계를 적고, accept 는 스냅숏을 쓴다"),
    "server-image": CommandEntry("packaging.server_image", "리눅스 서버 패키지 + 운영 설정을 배포 tar.gz(systemd 유닛)로 묶는다 — 묶을 서버로 -check-config 를 먼저 돌린다"),
    "vscode-extension": CommandEntry("packaging.vscode_extension", "Tools/vscode-extension 을 컴파일해 테스트 · 패키징(VSIX) · 설치한다 — Node.js · npm 이 있어야 한다"),
    "comment-edit": CommandEntry("source_edit.comment_edit", "주석을 의심 신호(길이 · 날짜 · 이력 · 없는 이름 · 낡음)와 함께 JSON 으로 모으고(collect), 고친 JSON 을 코드 토큰이 그대로일 때만 소스에 쓴다(apply)"),
    "create-kit": CommandEntry("source_edit.create_kit", "키트 뼈대를 만들고 중앙 표에 줄을 더한다(--group <묶음 폴더>). Feature/Online 은 Runtime · Server 로 나뉜 온라인 키트다"),
    "error-text": CommandEntry("source_edit.cpp_rewrites", "Error 를 문장 · 대상으로 펼친 서식(`\"%# (%#)\", e.message(), e.detail()`)을 `\"%#\", e` 로 바꾼다([--dry-run] [경로 …]) — 못 바꾼 자리는 줄과 까닭을 찍는다"),
    "merge-namespaces": CommandEntry("source_edit.cpp_rewrites", "한 파일의 여러 `namespace sw` 블록을 하나로 합친다([--dry-run] [--list] [경로 …]) — 뜻이 바뀌는 틈은 두고 까닭별로 센다"),
    "move-source": CommandEntry("source_edit.move_source", "소스 파일 · 폴더를 옮기고 include · CMake · 문서 참조를 고친다(Source 기준 old=new)"),
    "naming-census": CommandEntry("source_edit.name_reports", "Source 의 모든 이름(형식 · 함수 · 멤버 · 상수 · 매크로 · 파일 · 폴더)을 낱말로 쪼개 종류별로 · 개념표의 동의어마다 센다(--out <폴더>). --audit 는 이름 규칙을 어긴 선언 · 파일 · 폴더와 사람이 정할 후보를 rename-symbol 이 읽는 개명 표(.tsv)로 낸다(--group · --paths · --rows)"),
    "new-api-names": CommandEntry("source_edit.name_reports", "묶음이 새로 들인 함수 이름을 검토 목록으로 내고 갈래 사이 같은 새 이름(함수 · 멤버 · 등록 이름 · Config 키)을 찾는다(--base <묶음 시작> [브랜치 …]) — 통합 검토용"),
    "rename-symbol": CommandEntry("source_edit.rename_symbol", "식별자 이름과 파일 · 폴더 자리를 코드 · 데이터 · 설정 · 문서에서 한 번에 바꾼다(Old=New · 옛 경로=새 경로 또는 --pairs 표(.tsv · .json · .txt), --reapply) — 문자열 안 · 흔한 이름 · 이미 있는 새 이름은 멈추고, 옛 이름은 금지 이름 표에 올린다"),
    "build-time": CommandEntry("verify.build_time", "지은 프리셋의 빌드 시간(.ninja_log)과 헤더를 고칠 때 다시 짓는 양(.ninja_deps)을 요약하고 앞 측정이나 지정한 측정과 견준다(빌드는 돌리지 않는다. --measured · --against · --out)"),
    "check-content": CommandEntry("verify.check_content", "콘텐츠 폴더 규칙(FolderLayout 5 절) 검사 — 정체성 · 참조 · 자리 · 이름 · 층 · 모양 · 팩 · 출처와 라이선스 · 원본 압축 · 현지화(--staged: 커밋 훅, --ratchet: 기준선 낮추기)"),
    "golden-review": CommandEntry("verify.golden_review", "진 골든의 옛 그림 · 새 그림 · 차이(×6)를 영역대로 잘라 5 줄씩 PNG 로 그린다(판정은 사람이, --old 는 다시 뜬 뒤 견주기)"),
    "hot-reload-debug-check": CommandEntry("verify.hot_reload_debug_check", "핫 리로드 디버그 확인 — 디버거(lldb)가 붙은 채 모듈을 다시 지어 올리고 중단점이 새 모듈에서 멈추는지 본다(--variant code · layout)"),
    "linux-verify": CommandEntry("verify.linux_verify", "Linux 빌드 · 체인 · 새니타이저 · 골든 입구(WSL 클론: setup · all · build · chain · stages · rerun · sanitize · goldens …, 서버 장비: server)"),
    "load-budget": CommandEntry("verify.load_budget", "부하 측정 보고를 예산(Scripts/verify/LoadBudgets.json)과 견준다(check) · 여러 번 돌린 중앙값으로 빈 예산을 채운다(fill) · 사양 층의 품질과 메모리 상한으로 돌린다(profile) · 긴 실행의 메모리를 본다(soak) · 측정 폴더의 표를 쓰고 앞 측정과 견준다(report)"),
    "merge-branch": CommandEntry("verify.merge_branch", "작업자 갈래를 하나씩 합치고 Release 증분 빌드 뒤 바뀐 테스트와 바뀐 소스를 포함하는 테스트를 돈다(@last · @since:<커밋> 은 빌드 · 테스트만)"),
    "next-doc": CommandEntry("verify.next_doc", "할 일 문서 docs/NEXT.md — add(줄 넣기 · 덧붙이기, 린트 · 커밋 · 병합 대기열) · check-done(끝났다고 적힌 줄, 묶음 검증 시작) · find-stale(낡은 줄 후보)"),
    "preflight": CommandEntry("verify.preflight", "묶음 끝 검증(입구는 bash Scripts/verify/preflight.sh 하나) — 린트 · 빌드 · 단위 · 바뀐 것이 닿는 체인 · Linux, 끝 줄 WINDOWS_OK=<sha> · VERIFIED=<sha>(--from · --full · --no-linux · --record · --show · --dry-run)"),
    "regen-goldens": CommandEntry("verify.golden_review", "체인을 돌려 허용치를 넘은 골든의 .ppm 만 지우고 -scenario-record-missing-golden 으로 다시 뜬다(.golden.json 은 둔다)"),
    "render-doc-inspect": CommandEntry("verify.golden_review", "RenderDoc 캡처(.rdc)를 qrenderdoc 내장 파이썬으로 읽어 패스(마커) · 드로우 수 · 이벤트 목록을 찍고 마지막 드로우의 렌더 타깃을 PNG 로 낸다(--events · --vertices · --png)"),
    "scenario-bisect": CommandEntry("verify.scenario_bisect", "시나리오 체인의 진 단계를 혼자 → 앞 단계를 붙여 → 이분 탐색으로 다시 돈다(--rerun-failed 는 마지막 보고에서 고른다)"),
    "struct-padding": CommandEntry("verify.struct_padding", "칸 순서만 바꾸면 작아지는 형식을 libclang 으로 잰다(본 트리 컴파일 DB 를 읽기만 한다, --folders 로 폴더만) — 둔 형식과 까닭은 StructPadding.json. 몇 분 걸려 손으로 돌린다"),
    "verify-history": CommandEntry("verify.verify_history", "검증 기록 · 테스트 이력(sqlite) — ingest · report(흔들림 · p95 추세) · flaky(끝 줄 FLAKY=) · stage(단계 시간) · changed · skip · pass · clear · ok(build/Verify/ok) · failed(진 ctest 이름) · pre-push(git 게이트) · failures(실패 요약)"),
    "watch-scenarios": CommandEntry("verify.golden_review", "사람이 보면서 시나리오를 돌린다(창을 띄운다 — 판정은 무인 실행과 같다). --stages 는 편집기 체인(automation/engine/editor)의 단계 이름 묶음"),
    "web-package-check": CommandEntry("verify.shipping_check", "Web-Shipping 묶음을 브라우저(헤드리스 Chrome · Edge)에서 두 번 띄워 기동 · WebGPU · 오류 없음 · 화면 PNG · IDBFS 영속을 본다(게임은 GAME_NAME)"),
}


def run_command(name: str, argv: Sequence[str]) -> int:
    """표의 명령 하나를 이 프로세스에서 돈다(그 모듈만 import 한다). 표에 없는 이름은 멈춘다."""
    if name not in COMMANDS:
        raise CommandError(f"명령 '{name}' 이 표에 없다")
    module = importlib.import_module(COMMANDS[name].module)
    return next(value for value in vars(module).values() if isinstance(value, type) and issubclass(value, Command) and getattr(value, "name", None) == name).main(argv)


# ------------------------------------------------------------------------------
# cmake 구성 · 빌드의 입구 — 워크트리에서는 멈추고(빌드는 메인 작업 폴더 하나), 지어 둔 App 을 돌리기 전 증분 빌드를 한다.
# ------------------------------------------------------------------------------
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


def collect_preset_variables(list_preset: Sequence[Mapping[str, Any]], preset_name: str) -> dict[str, Any]:
    """구성 프리셋 @p preset_name 의 cacheVariables 를 상속(`inherits` — 글 하나 또는 목록, 앞의 부모가 이긴다) 사슬을 따라 모은다. 자식 값이 부모를 덮는다(CMake 프리셋 규칙)."""
    by_name = {entry.get("name"): entry for entry in list_preset}

    def collect(name: str, visiting: tuple[str, ...]) -> dict[str, Any]:
        if name in visiting:
            raise CommandError(f"{CMAKE_PRESETS_FILE}: preset '{name}' inherits itself ({' -> '.join(visiting + (name,))})")
        preset = by_name.get(name)
        if preset is None:
            raise CommandError(f"{CMAKE_PRESETS_FILE}: no configure preset '{name}'")
        parents = preset.get("inherits", [])
        list_parent = [parents] if isinstance(parents, str) else list(parents)
        merged: dict[str, Any] = {}
        for parent in reversed(list_parent):  # 앞의 부모가 뒤의 부모를 이긴다
            merged.update(collect(parent, visiting + (name,)))
        merged.update(preset.get("cacheVariables", {}))
        return merged

    return collect(preset_name, ())


def read_preset_variables(project_root: Path, preset_name: str) -> dict[str, Any]:
    """@p project_root 의 `CMakePresets.json` 에서 구성 프리셋 @p preset_name 이 주는 캐시 값이다."""
    return collect_preset_variables(json.loads((project_root / CMAKE_PRESETS_FILE).read_text(encoding="utf-8"))["configurePresets"], preset_name)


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


def run_cmake(list_argument: Sequence[str | Path], *, cwd: Path) -> ProcessResult:
    """
    cmake 구성 · 빌드의 입구(`cmake --preset` · `cmake --build --preset`). 연결된 워크트리(`.git` 이 파일)에서는 멈춘다 — 빌드는 메인 작업 폴더
    하나에서만 한다(공용 vcpkg · 디스크가 겹친다, 사용자 지시 2026-11-12). 작업자는 코드 → 린트 → 커밋만 하고, 컴파일 · 실행은 통합이 본 트리에서 한다.
    프리셋을 쓰면 그 이름이 `CMakePresets.json` 에 있는지 먼저 본다. 출력은 로그로 가고 컴파일러의 오류 줄만 화면에 오른다(`output.run_child`).
    """
    if (cwd / ".git").is_file():
        raise CommandError(f"워크트리({cwd})에서 cmake {' '.join(str(part) for part in list_argument)} 를 시작하지 않는다 — 빌드 · 구성은 메인 작업 폴더에서만")
    preset = find_preset_argument(list_argument)
    if preset is not None:
        require_preset(*preset, cwd)
    return output.run_child([find_cmake(), *list_argument], cwd=cwd)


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
    if not run_cmake(["--build", "--preset", preset], cwd=cwd).succeeded:
        raise CommandError(f"{preset} 빌드 실패 — 고친 뒤 다시 돌린다")


# ------------------------------------------------------------------------------
# Windows 경로를 WSL 경로로 바꾼다 — 서버 배포 묶음의 설정 검사(`packaging/server_image.py`)와 Linux 검증(`verify/linux_verify.py`)이 함께 쓴다.
# `/mnt/<드라이브>` 를 직접 짓지 않고 배포판의 `wslpath -a` 에 묻는다. 마운트 자리를 바꾼 배포판(`/etc/wsl.conf` 의 `root`)과 UNC 경로도 맞게 바뀐다.
# ------------------------------------------------------------------------------
def to_wsl_path(windows_path: Path, distro: str | None = None, env: Mapping[str, str] | None = None) -> str:
    """@p distro 가 없으면 기본 배포판에 묻는다. 못 바꾸면 멈춘다(고정 경로로 대신하지 않는다)."""
    command = ["wsl.exe", *(["-d", distro] if distro else []), "--", "wslpath", "-a", windows_path.resolve().as_posix()]
    result = run_process(command, environment=env)
    if not result.launched:
        raise CommandError(f"wslpath 를 띄우지 못했다({windows_path}): {result.stderr}")
    converted = result.stdout.strip()
    if result.return_code != 0 or not converted.startswith("/"):
        raise CommandError(f"wslpath 가 {windows_path} 를 바꾸지 못했다 ({result.stderr.strip()})")
    return converted
