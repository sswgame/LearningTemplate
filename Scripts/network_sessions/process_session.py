"""
여러 프로세스(전용 서버 · 게임 클라이언트 · 호스트)를 한 번에 띄워 시나리오를 돌리는 묶음 실행기 — 온라인 · 락스텝 · 파괴 복제 · 텔레메트리 실행기가 이것 위에 선다.

언리얼 Gauntlet(서버 · 클라이언트 역할을 띄우고 로그를 모아 판정)과 유니티 Multiplayer Play Mode 의 자리다. 실행기마다 손으로 짜던 다섯 가지를 여기 하나로 둔다:
- 빌드 산출물 찾기: `build/<프리셋>/Bin` 의 실행 파일, 없으면 "그 프리셋을 먼저 지어라" 로 멈춘다(`require`).
- 띄우기: 표준 출력 · 오류를 프로세스마다 로그 파일 하나로, 표준 입력은 개발 명령 줄용 파이프로(`start`). 함께 도는 참가자는 한꺼번에 띄워 기동 대기를 겹친다(`start_together`).
- 시나리오: 클라이언트를 시나리오로 띄우고(`start_scenario`) 값 판정은 시나리오가 한다 — 실행기는 종료 코드 · 보고 JSON(`scenario_problems` · `records`)만 본다.
- 기다리기: 로그에 그 id 의 줄이 나오거나 프로세스가 끝날 때까지, 시간 제한과 함께(`ChildProcess.wait_for_log` — 글 정규식으로 기다리는 길은 없다).
- 포트: 포트는 `common/app_run.free_port` 로 받는다 — 고정 포트는 나란히 도는 실행 · 사람의 서버와 겹친다.
- 멈추기: 표준 입력 `quit` 로 정상 종료를 청하고, 시간을 넘기면 죽인다. 묶음을 나갈 때 남은 프로세스는 모두 멈춘다(`with` 블록).
- 판정 출력: `[태그] FAIL: …` · 로그 경로 · OK 한 줄 · 종료 코드(`report`). 로그 줄 읽기(id · 수준 · JSON 본문)는 `common/app_run.py`.
"""

from __future__ import annotations

import math
import os
import shutil
import socket
import subprocess
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Mapping, Sequence

from common import app_run
from common.project_constants import DIR_AUTOMATION, ENV_SW_USER_DATA_ROOT, RELEASE_PRESET
from common.key_tables import ReportKey, read_script_time_limit
from common.run_process import ExitCode, kill_process_tree, spawn_process, wait_until
from common.script_command import CommandError
from common.host_platform import executable_name
from common.app_run import PASSED_RESULTS, SERVER_ON_SHARED_HOST_LOG_IDS, count_id, free_port, problem_lines, read_log, read_stage_runs
from common.project_paths import get_bin_dir
from network_sessions.frame_barrier import FrameBarrier

NET_LISTENING_ID = "NetSessionSubsystem.NetSessionListeningUDP"  # 서버(리슨 호스트)가 게임 UDP 포트를 열었다
DEFAULT_PRESET = RELEASE_PRESET  # 손으로 부를 때의 build/<프리셋>/Bin (ctest 는 제 빌드 폴더를 준다 — Test/Integration/Net)
PAIR_SCENARIO_FOLDER = "dev/game/automation/testbed/net_pair"  # 서버 · 클라이언트 짝 세션이 함께 쓰는 시나리오 폴더
HUB_SERVER_CONFIG = "Config/Server/Online/Hub.json"  # 온라인 서버 세션이 사본을 뜨는 서버 설정(옆 `.online.json` 과 한 벌)
MATCH_MINIGAME = "shooter3d_match"  # 매치 서버의 첫 씬이자 클라이언트가 줄을 서는 매치형 미니게임
SESSION_EVENT_SECONDS = read_script_time_limit("_sessionEventWaitSeconds")  # 서버 기동 · 로그 사건을 기다리는 최대 초
_PAIR_SECONDS = read_script_time_limit("_serverClientPairSeconds")  # 서버 · 클라이언트 짝에서 서버가 서기를 · 끝나기를 기다리는 최대 초
SESSION_SCENARIO_SECONDS = read_script_time_limit("_sessionScenarioSeconds")  # 시나리오 하나가 끝나기를 기다리는 최대 초
_FRAME_STALL_SECONDS = read_script_time_limit("_sessionFrameStallSeconds")     # 프레임 장벽에서 한 참가자가 남을 세워 둘 수 있는 최대 초(첫 참가는 씬 로드를 안는다)
_POLL_SECONDS = 0.25  # 로그 줄을 다시 읽는 간격
_UNHANDLED_LOG_SHOWN = 5  # 진 시나리오 보고에서 판정 출력에 옮길 처리 안 된 경고 · 오류 줄 수


@dataclass(frozen=True)
class Launch:
    """띄울 프로세스 하나 — `MultiProcessSession.start_together` 가 여럿을 한꺼번에 띄운다."""

    name: str                                      # 로그 파일 · 메시지 · 프레임 장벽의 이름
    command: Sequence[str | Path]
    environment: Mapping[str, str] | None = None   # 이 프로세스의 환경 위에 더한다
    stdin: bool = True                             # 표준 입력을 개발 명령 줄용 파이프로 연다
    report_path: Path | None = None                # 시나리오 보고(시나리오로 띄웠을 때)
    scenario: str = ""                             # 시나리오 에셋 경로(시나리오로 띄웠을 때)
    ready_log_id: str = ""                         # 이 줄이 로그에 나와야 선 것이다(서버가 포트를 연 줄). 비면 기다리지 않는다


class ChildProcess:
    """
    묶음이 띄운 프로세스 하나 — 이름(로그 · 메시지에 쓴다), 로그 파일, 표준 입력 파이프, 시나리오 보고(시나리오로 띄웠을 때).

    같은 묶음의 다른 프로세스가 뜻밖에 끝나면(`find_lost_peer`) 기다리기는 곧바로 그친다 — 상대가 죽은 실행은 어차피 졌는데 남은 쪽이 제 시한(몇 분)을 다 쓰지 않게 한다.
    """

    def __init__(self, name: str, process: subprocess.Popen, log: Path, report_path: Path | None = None, list_peer: Sequence[ChildProcess] = (), scenario: str = "",
                 deadline: float = math.inf, barrier: FrameBarrier | None = None) -> None:
        self.name = name
        self.deadline = deadline                 # 묶음의 마감(monotonic 초) — 기다림은 저마다의 시한과 이것 가운데 이른 쪽에서 그친다
        self.process = process
        self.log = log
        self.report_path = report_path
        self.scenario = scenario                 # 시나리오 에셋 경로(시나리오로 띄웠을 때)
        self.started_at_unix_ms = int(time.time() * 1000)   # 보고 없이 끝났을 때 지은 보고의 시작 시각
        self.stop_requested = False              # 실행기가 멈추게 했다 — 그 뒤의 끝남은 뜻밖이 아니다
        self.lost_peer: ChildProcess | None = None   # 이 프로세스를 멈추게 한, 먼저 끝난 상대
        self._list_peer = list_peer
        self._barrier = barrier

    @property
    def return_code(self) -> int | None:
        return self.process.returncode

    def ended_early(self) -> bool:
        """실행기가 멈추지 않았는데 끝났다 — 시나리오는 지거나 크래시한 것(종료 코드 0 이 아님), 시나리오 없는 프로세스(서버)는 끝난 것 자체다."""
        code = self.process.poll()
        return code is not None and not self.stop_requested and (code != 0 or self.report_path is None)

    def find_lost_peer(self) -> ChildProcess | None:
        """같은 묶음에서 뜻밖에 끝난 다른 프로세스. 없으면 None."""
        return next((peer for peer in self._list_peer if peer is not self and peer.ended_early()), None)

    def text(self) -> str:
        return read_log(self.log)

    def count_log(self, log_id: str) -> int:
        return count_id(self.text(), log_id)

    def send(self, line: str) -> None:
        """표준 입력으로 개발 명령 한 줄을 보낸다. 프로세스가 이미 끝났으면 OSError 다."""
        if self.process.stdin is None:
            raise OSError(f"{self.name}: 표준 입력 파이프 없이 띄웠다")
        self.process.stdin.write((line + "\n").encode("utf-8"))
        self.process.stdin.flush()

    def send_if_running(self, line: str) -> None:
        """다른 프로세스의 사건을 잇는 명령 — 받는 쪽이 이미 끝났으면 아무것도 하지 않는다(그 프로세스의 종료 코드가 판정한다)."""
        try:
            self.send(line)
        except OSError:
            pass

    def wait_for_log(self, log_id: str, timeout_seconds: float, count: int = 1, *, while_running: ChildProcess | None = None) -> bool:
        """로그에 id 가 @p log_id 인 줄이 @p count 개 나오면 참, 이 프로세스(또는 @p while_running)가 먼저 끝나거나 묶음의 다른 프로세스가 뜻밖에 끝나거나 시간을 넘기면 거짓.
        프레임 장벽에서는 줄을 다시 읽는 간격이 시뮬레이션 시간이다 — 벽시계로 쉬면 그동안 시나리오의 시한이 먼저 지난다."""
        try:
            return wait_until(lambda: self.count_log(log_id) >= count, self.clamp_to_deadline(timeout_seconds), poll_seconds=_POLL_SECONDS,
                              stop=lambda: any(process.process.poll() is not None for process in (self, while_running) if process is not None) or self.find_lost_peer() is not None,
                              sleep=time.sleep if self._barrier is None else self._barrier.advance)
        finally:
            if self._barrier is not None:
                self._barrier.clear_limit()

    def scenario_report(self) -> dict:
        """
        시나리오 보고 JSON(`-scenario-report`). 시나리오 없이 띄웠으면 빈 보고. 띄운 단계 하나 대 보고로 읽는다(`read_stage_runs`, 체인 부모 보고와 같은 함수):
        보고 없이 끝났거나 형식이 다르면 지은 `Crash` 보고라, 종료 코드 0 이어도 통과로 세지 않는다.
        """
        if self.report_path is None:
            return {}
        entry = {ReportKey.name: "", ReportKey.result: "", ReportKey.exitCode: self.return_code, ReportKey.log: str(self.log), ReportKey.report: str(self.report_path),
                 ReportKey.startedAtUnixMs: self.started_at_unix_ms, ReportKey.stages: [{ReportKey.path: self.scenario, ReportKey.name: self.name}]}
        return read_stage_runs(entry)[0].report or {}

    def records(self) -> dict[str, float]:
        """시나리오의 `<Record watch>` 값들(보고의 `records[]` — `{frame, watch, value, measured}`). 감시 값 이름 → 마지막 값."""
        return {record[ReportKey.watch]: float(record[ReportKey.value]) for record in self.scenario_report().get(ReportKey.records, [])}

    def scenario_problems(self) -> list[str]:
        """시나리오로 띄운 프로세스가 통과하지 않은 까닭(통과면 빈 목록)."""
        report = self.scenario_report()
        if self.return_code == 0 and (self.report_path is None or report.get(ReportKey.result) in PASSED_RESULTS):
            return []
        if self.lost_peer is not None:
            peer = self.lost_peer
            return [f"{self.name} was stopped because {peer.name} ended first with code {peer.return_code} (log: {peer.log})"]
        problems = [f"{self.name} exited with code {self.return_code}: {report.get(ReportKey.failureKind) or 'no report'} {report.get(ReportKey.reason, '')} at {report.get(ReportKey.step, '?')} (log: {self.log})"]
        # 시한으로 진 실행은 까닭이 경고 줄에 있다(매칭 실패 · 접속 실패). 다음 실행이 폴더를 비우므로 ctest 출력에 함께 남긴다.
        list_unhandled = report.get(ReportKey.unhandledLogs) or []
        problems += [f"{self.name} log: {line}" for line in list_unhandled[:_UNHANDLED_LOG_SHOWN]]
        if len(list_unhandled) > _UNHANDLED_LOG_SHOWN:
            problems.append(f"{self.name} log: ... {len(list_unhandled) - _UNHANDLED_LOG_SHOWN} more unhandled line(s) in {self.report_path}")
        return problems

    def clamp_to_deadline(self, timeout_seconds: float) -> float:
        """@p timeout_seconds 를 묶음 마감까지 남은 초로 자른다(0 아래로는 내리지 않는다)."""
        return max(0.0, min(timeout_seconds, self.deadline - time.monotonic()))

    def wait(self, timeout_seconds: float) -> bool:
        """스스로 끝나기를 기다린다. 묶음의 다른 프로세스가 뜻밖에 끝나면 이쪽도 멈추고(`lost_peer`) 거짓, 시간(또는 묶음 마감)을 넘기면 죽이고 거짓.
        프레임 장벽에서는 이 프로세스가 끝난 시각에 나머지를 세운다(`FrameBarrier.hold_after`) — 다음 기다리기 · 띄우기 · 멈추기가 푼다. 결과가 이 스크립트가 종료를 알아채는 벽시계 시각에 달리지 않게."""
        if self._barrier is not None and self.process.poll() is None:
            self._barrier.hold_after(self.name)
        deadline = time.monotonic() + self.clamp_to_deadline(timeout_seconds)
        while time.monotonic() < deadline:
            try:
                self.process.wait(timeout=_POLL_SECONDS)
                return True
            except subprocess.TimeoutExpired:
                self.lost_peer = self.find_lost_peer()
            if self.lost_peer is not None:
                self.stop(quit_line=False, timeout_seconds=10)
                return False
        if self.process.poll() is not None:
            return True   # 마감이 지나 남은 시간이 0 이어도 이미 끝난 프로세스는 끝난 것이다
        print(f"{self.name}: {timeout_seconds:g} 초 시한 또는 묶음 마감에 닿아 프로세스 트리를 끝낸다 (log: {self.log})")
        self.stop_requested = True
        kill_process_tree(self.process)   # 세션 자식이 띄운 자손도 남기지 않는다
        self.process.wait()
        return False

    def stop(self, quit_line: bool = True, timeout_seconds: float = 20.0) -> None:
        """정상 종료를 청한다(@p quit_line 이면 표준 입력 `quit`, 아니면 terminate). 시간을 넘기면 죽인다."""
        if self.process.poll() is not None:
            return
        self.stop_requested = True
        try:
            if quit_line and self.process.stdin is not None:
                self.send("quit")
            else:
                self.process.terminate()
            if self._barrier is not None:
                self._barrier.clear_limit()   # 청을 읽을 프레임을 준다
            self.process.wait(timeout=timeout_seconds)
        except (subprocess.TimeoutExpired, OSError):
            kill_process_tree(self.process)
            self.process.wait()


class MultiProcessSession:
    """
    한 실행의 프로세스 묶음 — `with MultiProcessSession(...) as group:` 안에서 띄우고, 블록을 나가면 남은 프로세스를 멈추고 로그 파일을 닫는다.

    - `tag`      : 메시지 머리(`[login-connect-session]`).
    - `preset`   : 실행 파일을 찾는 빌드 프리셋(`build/<프리셋>/Bin`).
    - `out_name` : 로그 · 설정을 쓰는 폴더(`<Bin>/Automation/<out_name>`). `clean` 이면 비우고 시작한다.
    - `budget_seconds` : 묶음 전체의 마감(초, 보통 그 ctest 항목의 `CtestItem.session_seconds`). 기다림마다 시한을 따로 두면 합이 ctest TIMEOUT 을 넘었다.
    - `frame_barrier` : 참이면 띄우는 프로세스(`App` · `Server`)가 모두 고정 프레임 시간으로 프레임 장벽에 맞춰 전속으로 돈다(`frame_barrier.py`). 만료 · 저장 시각도 장벽의 시계를 읽는다.
    """

    def __init__(self, tag: str, preset: str, out_name: str, *, budget_seconds: float, clean: bool = False, frame_barrier: bool = False) -> None:
        self.tag = tag
        self.barrier = FrameBarrier(stall_seconds=_FRAME_STALL_SECONDS) if frame_barrier else None
        self.clock = time.monotonic if self.barrier is None else self.barrier.clock   # 띄운 프로세스들의 시계(초) — 세션이 함께 띄운 도우미의 만료가 읽는다
        self.deadline = time.monotonic() + budget_seconds
        self.preset = preset
        self.bin_dir = get_bin_dir(preset)
        self.out_dir = self.bin_dir / DIR_AUTOMATION / out_name
        if clean and self.out_dir.exists():
            shutil.rmtree(self.out_dir)
        self.out_dir.mkdir(parents=True, exist_ok=True)
        self._list_process: list[ChildProcess] = []
        self._list_log_file: list = []

    def __enter__(self) -> MultiProcessSession:
        return self

    def __exit__(self, *_exc: object) -> None:
        for child in reversed(self._list_process):
            child.stop(quit_line=False, timeout_seconds=10)
        for log_file in self._list_log_file:
            log_file.close()
        if self.barrier is not None:
            self.barrier.close()

    def require(self, *stems: str) -> list[Path] | None:
        """실행 파일들(`Server` · `App`)의 경로. 하나라도 없으면 까닭을 찍고 None."""
        list_path = [self.bin_dir / executable_name(stem) for stem in stems]
        for path in list_path:
            if not path.exists():
                print(f"[{self.tag}] FAIL: {path} does not exist - build the '{self.preset}' preset first")
                return None
        return list_path

    def make_scenario_launch(self, name: str, app: Path, scenario: str, variables: Mapping[str, object] | None = None, *,
                             environment: Mapping[str, str] | None = None, arguments: Sequence[str] = ()) -> Launch:
        """
        @p app 을 시나리오 @p scenario(에셋 경로)로 띄우는 계획이다. 보고는 `<out_dir>/<name>.report.json`. 표준 입력 줄을 개발 명령으로 받고(실행기가 다른 프로세스의 사건을 잇는다) 로그를 줄마다 내보낸다 — 그러지 않으면 `wait_for_log` 가 찾는 줄이 버퍼에 남아 다음 몇 KB 가 쌓일 때까지 보이지 않는다.
        무인 실행의 사용자 데이터는 프로세스마다 Automation 아래 제 폴더다 — 밖을 가리키면 App 이 시작을 거절한다(`AutomationUserDataRoot`). 여러 실행이 나눠 쓰려면 `make_shared_user_data` 의 폴더를 @p environment 로 준다.
        설정 파일 자리(`gv_userSettingsFile`)는 받지 않는다. 주지 않으면 App 이 실행마다 새 자리를 잡는데, 묶음의 출력 폴더를 가리키면 그 옆의 플랫폼 저장(`platform/<게임>`)을
        두 프로세스가 함께 쓰고 다음 실행까지 남겨, 앞선 실행의 진행으로 판정이 통과한다.
        """
        if "gv_userSettingsFile" in (variables or {}):
            raise ValueError(f"{name}: start_scenario 에 gv_userSettingsFile 을 주지 않는다 - 무인 실행이 실행마다 새 자리를 잡는다")
        report_path = self.out_dir / f"{name}.report.json"
        report_path.unlink(missing_ok=True)
        command = [app, app_run.option("scenario", scenario), app_run.option("scenario-report", report_path), app_run.flag("unattended"), *arguments]
        command += app_run.variables({**(variables or {}), "gv_standardInputCommands": 1})
        return Launch(name, command, environment, report_path=report_path, scenario=scenario)

    def start_scenario(self, name: str, app: Path, scenario: str, variables: Mapping[str, object] | None = None, **options: Any) -> ChildProcess:
        """`make_scenario_launch` 의 프로세스 하나를 띄운다(@p options 는 그 함수의 나머지 인자)."""
        return self.start_together(self.make_scenario_launch(name, app, scenario, variables, **options))[0]

    def make_shared_user_data(self) -> Path:
        """차례로 띄우는 실행들이 함께 쓸 빈 사용자 데이터 뿌리 — 앞 실행이 쓴 파일을 다음 실행이 읽는다. App 은 `<Bin>/Automation/UserData/` 밖의 뿌리를 거절한다(`AutomationUserDataRoot`)."""
        user_data_root = self.bin_dir / DIR_AUTOMATION / "UserData" / self.tag
        shutil.rmtree(user_data_root, ignore_errors=True)
        user_data_root.mkdir(parents=True)
        return user_data_root

    def start(self, name: str, command: Sequence[str | Path], **fields: Any) -> ChildProcess:
        """
        @p command 를 `Bin` 에서 띄운다(@p fields 는 `Launch` 의 나머지 칸). 출력은 `<out_dir>/<name>.log` 다.
        사용자 데이터 폴더를 주지 않으면 프로세스마다 빈 제 폴더(`Bin/Automation/UserData/<out_name>/<name>`)를 준다. `out_name` 은 하위 폴더까지 그대로 쓴다 — 끝 이름만 쓰면 나란히 도는 `NetPairRun/room` 과 `OnlineLocalRun/room` 이 한 폴더를 지우고 쓴다. 공용 폴더를 쓰면 앞선 실행(다른 판의 빌드)이
        남긴 세이브를 읽어 결과가 앞선 실행에 달린다(online-service-session 서버가 옛 자동 저장 칸을 Corrupt 로 읽었다).
        """
        return self.start_together(Launch(name, command, **fields))[0]

    def start_together(self, *launches: Launch) -> list[ChildProcess]:
        """
        @p launches 를 모두 프레임 장벽에 적은 뒤 한꺼번에 띄우고, 준비 줄(`Launch.ready_log_id`)을 적은 것마다 그 줄을 기다린다. 줄이 나오지 않으면 `CommandError` 다.
        차례로 띄우면 뒤의 것이 뜨는 몇 초 동안 앞의 것이 장벽에 서 있다. 함께 띄우면 그 기동이 겹친다.
        차례는 장벽이 지킨다: 모두 붙기 전에는 아무도 프레임을 돌지 못하고, 전용 서버는 포트를 연 뒤에야 첫 프레임을 보고한다(`ServerApp::initialize` 가 준비 줄까지 남긴 뒤 루프에 든다).
        그래서 시나리오 걸음으로 접속하는 클라이언트(`online.connect` · `net.ticketconnect`)는 서버와 함께 띄워도 열린 포트만 본다. 장벽이 없으면 그 보장이 없어 여럿을 받지 않는다.
        실행 인자로 접속하는 클라이언트(`gv_netConnectAddress`)는 첫 보고 앞인 기동 중에 접속을 걸어 장벽이 차례를 지켜 주지 않는다. 리슨 호스트와 짝인 것만 함께 띄운다(둘 다 App 이라 기동이 같고,
        늦은 호스트는 클라이언트의 다시 시도가 받는다 — `NetSessionSubsystem::reportConnectResult`). 앞 프로세스의 사건 뒤에 들어와야 하는 프로세스(들어온 차례가 판정인 것)는 그 사건을 본 뒤 따로 띄운다.
        """
        if self.barrier is None and len(launches) > 1:
            raise ValueError(f"{', '.join(launch.name for launch in launches)}: 프레임 장벽이 없는 묶음은 함께 띄우지 않는다 - 먼저 뜬 쪽이 상대가 서기를 기다리지 않는다")
        # 모두 적은 뒤에 띄운다 — 먼저 붙은 쪽이 혼자 앞서 가지 않고 모두 같은 시각에서 시작한다. 띄운 뒤에는 죽음을 프로세스로 본다.
        list_unix_time = [None if self.barrier is None else self.barrier.expect(launch.name) for launch in launches]
        list_child = [self._spawn(launch, unix_time) for launch, unix_time in zip(launches, list_unix_time)]
        for launch, child in zip(launches, list_child):
            if launch.ready_log_id and not child.wait_for_log(launch.ready_log_id, SESSION_EVENT_SECONDS):
                lost = child.find_lost_peer()
                why = f"log: {child.log}" if lost is None else f"{lost.name} ended first with code {lost.return_code}, log: {lost.log}"
                raise CommandError(f"{child.name} never logged {launch.ready_log_id} - it did not start ({why})")
        return list_child

    def _spawn(self, launch: Launch, barrier_unix_time: int | None) -> ChildProcess:
        """@p launch 하나를 띄운다. @p barrier_unix_time 은 프레임 장벽이 이 참가자에게 준 시작 시각이다(장벽이 없으면 None)."""
        name = launch.name
        environment = dict(launch.environment or {})
        if ENV_SW_USER_DATA_ROOT not in environment:
            user_data_root = self.bin_dir / DIR_AUTOMATION / "UserData" / self.out_dir.relative_to(self.bin_dir / DIR_AUTOMATION) / name
            shutil.rmtree(user_data_root, ignore_errors=True)
            user_data_root.mkdir(parents=True)
            environment[ENV_SW_USER_DATA_ROOT] = str(user_data_root)
        list_argument = [str(part) for part in launch.command]
        if self.barrier is not None:
            list_argument += app_run.variables({"gv_frameBarrierAddress": self.barrier.address, "gv_frameBarrierName": name, "gv_frameBarrierUnixTime": barrier_unix_time})
        print(f"[{self.tag}] {name}: {' '.join(list_argument)}")
        log = self.out_dir / f"{name}.log"
        log_file = log.open("wb")
        self._list_log_file.append(log_file)
        process = spawn_process(list_argument, cwd=self.bin_dir, environment={**os.environ, **environment},
                                stdin=subprocess.PIPE if launch.stdin else None, stdout=log_file, stderr=subprocess.STDOUT)
        if self.barrier is not None:
            self.barrier.watch(name, lambda: process.poll() is None)
        child = ChildProcess(name, process, log, launch.report_path, self._list_process, launch.scenario, self.deadline, self.barrier)
        self._list_process.append(child)
        return child

    def run_server_client_pair(self, server_exe: Path, client_exe: Path, scene: str, server_ticks: int, client_scenario: str = "") -> tuple[ChildProcess, ChildProcess] | None:
        """
        씬 @p scene 을 전용 서버(@p server_ticks 틱 뒤 스스로 끝난다)와 거기에 붙은 클라이언트로 띄워 끝까지 돈다. 두 로그를 맞대는 확인이 쓴다. 서지 않거나 끝나지 않으면 까닭을 찍고 None.
        클라이언트는 시나리오 없이 떠 숨은 창이라 배경 프레임 상한에 묶인다 — 프레임 장벽에서 서버까지 그 속도로 끌려가지 않게 전속을 준다.
        shortcut: 클라이언트가 실행 인자로 기동 중에 접속해 장벽이 차례를 지켜 주지 않으므로 서버가 포트를 연 뒤에 띄운다(기동 3 초쯤이 겹치지 않는다), 서버보다 먼저 건 접속을 재 본 뒤 `start_together` 로 옮긴다.
        """
        port = free_port(socket.SOCK_DGRAM)
        first_scene = app_run.variable("gv_firstScene", scene)
        server = self.start("server", [server_exe, first_scene, app_run.variable("gv_netListenPort", port), app_run.variable("gv_serverExitAfterTicks", server_ticks)], stdin=bool(client_scenario))
        if not server.wait_for_log(NET_LISTENING_ID, _PAIR_SECONDS):
            self.fail(f"the server never opened its port (log: {server.log})")
            return None
        address = f"127.0.0.1:{port}"
        if client_scenario:
            # 클라이언트 쪽 값은 시나리오 @p client_scenario 가 판정하고 스스로 끝난다(`pair_problems` 가 그 보고를 읽는다). 장벽이 그 시각에 서버를 세우므로(`ChildProcess.wait`)
            # 서버는 틱 상한까지 돌지 않고 `quit` 으로 닫는다. 틱 상한은 시나리오가 끝나지 않을 때의 마감으로 남는다(서버가 먼저 끝나면 클라이언트가 진다).
            client = self.start_scenario("client", client_exe, client_scenario, {"gv_firstScene": scene, "gv_netConnectAddress": address})
            client.wait(SESSION_SCENARIO_SECONDS)
            server.stop()
            return server, client
        # 정상 종료(`quit`)로 닫는다 - 프로세스를 끊으면 아직 파일에 내리지 않은 로그 끝(마지막 사건들)이 사라진다.
        client = self.start("client", [client_exe, app_run.flag("unattended"), first_scene, app_run.variable("gv_standardInputCommands", 1), app_run.variable("gv_framePacing", "FullSpeed"),
                                       app_run.variable("gv_netConnectAddress", address)])
        if not server.wait(_PAIR_SECONDS):  # 서버는 틱 상한에 스스로 끝난다
            self.fail(f"the server did not finish within {_PAIR_SECONDS} s")
            return None
        client.stop()  # 클라이언트는 자동 종료 인자가 없어 서버가 끝난 뒤 닫는다
        return server, client

    def fail(self, message: str) -> int:
        print(f"[{self.tag}] FAIL: {message}")
        return int(ExitCode.FAILURE)


def pair_problems(server: ChildProcess, client: ChildProcess) -> list[str]:
    """`run_server_client_pair` 로 돈 짝의 끝 — 로그를 맞댄 결과가 맞아도 어느 쪽이 0 으로 끝나지 않았거나(크래시 · 죽임) 서버가 경고를 남겼으면 진 실행이다.
    시나리오로 띄운 클라이언트는 그 보고가 판정한다(통과가 아니면 까닭 줄)."""
    problems = [f"the {process.name} exited with code {process.return_code} (log: {process.log})" for process in (server, client) if process.return_code != 0 and process.report_path is None]
    if client.report_path is not None:
        problems += client.scenario_problems()
    return problems + problem_lines(server.name, server.text(), SERVER_ON_SHARED_HOST_LOG_IDS)


def finish_session(tag: str, list_server: Sequence[ChildProcess], list_client: Sequence[ChildProcess], problems: list[str], ok_message: str, *,
                   server_allowed_ids: frozenset[str] = SERVER_ON_SHARED_HOST_LOG_IDS, client_allowed_ids: frozenset[str] | None = None) -> int:
    """
    서버 · 클라이언트를 띄운 세션의 판정 — 시나리오 판정, 서버 종료 코드, 서버 로그의 문제 줄을 모아 `report` 한다.
    클라이언트 로그는 시나리오가 판정하므로(선언하지 않은 경고는 UnhandledLog, `AllowLog` 는 허용) @p client_allowed_ids 를 줄 때만 다시 훑는다.
    """
    for client in list_client:
        problems += client.scenario_problems()
    for server in list_server:
        if server.return_code != 0:
            problems.append(f"the {server.name} server exited with code {server.return_code} (log: {server.log})")
    for server in list_server:
        problems += problem_lines(server.name, server.text(), server_allowed_ids)
    if client_allowed_ids is not None:
        for client in list_client:
            problems += problem_lines(client.name, client.text(), client_allowed_ids)
    return report(tag, problems, [process.log for process in (*list_server, *list_client)], ok_message)


def report(tag: str, problems: Sequence[str], logs: Sequence[Path], ok_message: str) -> int:
    """판정을 찍고 종료 코드를 돌려준다 — 문제마다 FAIL 한 줄, 로그 경로, 문제가 없으면 OK 한 줄."""
    for problem in problems:
        print(f"[{tag}] FAIL: {problem}")
    if logs:
        print(f"[{tag}] logs: {' '.join(str(log) for log in logs)}")
    if problems:
        return int(ExitCode.FAILURE)
    print(f"[{tag}] OK: {ok_message}")
    return int(ExitCode.PASSED)
