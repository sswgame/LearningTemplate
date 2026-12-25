"""
텔레메트리 · 크래시 업로드 로컬 실행(ctest `Net.telemetry.run`) — 루프백 HTTP 수신기를 띄우고 게임을 네 번 띄워, 동의한 텔레메트리 스풀 파일과 크래시 묶음이 실제 HTTP 로 오는지 본다(H1).

  py -3 -m Scripts telemetry-session run                 # 게임은 활성 게임(Hub), 프리셋 Ninja-Release

끝점은 gamesettings 칸(`_telemetryUploadEndpoint` · `_crashUploadEndpoint`)이고 저장소의 팩은 적지 않는다 - 이 스크립트는 `-gv_telemetryUploadEndpoint` ·
`-gv_crashUploadEndpoint` 로 수신기를 가리킨다. 사용자 설정은 `-gv_userSettingsFile` 로 출력 폴더에 따로 두어 사람의 동의 설정을 바꾸지 않는다.
1 회: 동의를 켜고(`settings.apply telemetry.enabled=true`) 끝낸다. 종료가 업로더를 떼며 스풀 파일을 닫아 보낸다(`TelemetrySubsystem::releaseUploader`).
     로그의 크래시 보고 줄(id `TelemetryUploadSubsystem.CrashReportsSent`, 본문 JSON)에서 묶음 폴더를 읽는다.
크래시: `-gv_crashTest=1` 로 렌더러가 선 뒤 일부러 죽인다. 시나리오는 제 프로세스가 죽으면 판정을 남기지 못해 이 세션이 본다.
2 회: 수신기가 `/crash` 를 503 으로 거절한다. 기동이 지난 크래시를 묶어 올리지만, 묶음은 보낼 줄(queued)에 시도 수 1 로 남아야 한다.
3 회: 수신기가 받는다. 그 폴더에 가짜 묶음도 하나 두고 띄운다. 기동이 전용 스레드로 둘을 올린다(`TelemetryUploadSubsystem`).
판정: 수신기가 `/telemetry` 로 문맥 줄과 `session.start` 를 담은 ndjson 을, `/crash` 로 두 묶음 세션의 multipart(진짜 크래시는 크래시 본문까지)를 받았고, 크래시 실행을 뺀 세 로그에
허용 밖 `[Error]` · `[Warning]` 이 없다.
"""

from __future__ import annotations

import argparse
import json
import shutil
import threading
from dataclasses import dataclass, field
from pathlib import Path

from common.script_command import Command, ScriptContext
from common import app_arguments
from common.exit_code import ExitCode
from common.http_server import QuietRequestHandler, make_server, read_request_body, serve_in_background
from common.log_lines import count_id, payloads, problem_lines, read_log
from common.project_constants import DIR_AUTOMATION, ENV_SW_USER_DATA_ROOT
from common.script_read_keys import CrashReportManifestKey, CrashReportsSentKey
from network_sessions.process_session import DEFAULT_PRESET, SESSION_EVENT_SECONDS, MultiProcessSession, report
from network_sessions.network_test_items import CtestItem

_RUN_ITEM = CtestItem(("telemetry-session", "run"), 400)
CTEST_ITEMS = (_RUN_ITEM,)

_TELEMETRY_LINKED_ID = "TelemetryUploadSubsystem.TelemetryLinked"
_CRASH_SENT_ID = "TelemetryUploadSubsystem.CrashReportsSent"  # 본문 JSON(CrashReportsSentKey)
_MAIN_LOOP_ID = "App.EnteringAppMainLoop"  # 기동을 마치고 프레임 루프에 들었다(`DevToolsModule::onMainLoopEntered`) — 무인 실행은 주 창을 띄우지 않아 창 줄이 없다
_CONSENT_GIVEN_ID = "Telemetry.TelemetryConsentGivenSession"
_FAKE_SESSION = "telemetrylocalrun"
_CRASH_KIND_ACCESS_VIOLATION = "1"  # C++ `CrashInjectionKind::AccessViolation`
_REFUSED_STATUS = 503


@dataclass
class ReceivedRequest:
    path: str
    headers: dict[str, str]
    body: bytes
    accepted: bool = True


@dataclass
class Sink:
    """루프백 수신기가 받은 요청입니다. 수신 스레드가 붙이고 판정이 읽는다. `refuse_crash` 인 동안 `/crash` 를 503 으로 거절한다."""

    list_request: list[ReceivedRequest] = field(default_factory=list)
    refuse_crash: bool = False
    lock: threading.Lock = field(default_factory=threading.Lock)

    def add(self, request: ReceivedRequest) -> None:
        with self.lock:
            self.list_request.append(request)

    def find(self, path: str) -> list[ReceivedRequest]:
        with self.lock:
            return [request for request in self.list_request if request.path == path]


_MAX_REPORT_BYTES = 256 * 1024 * 1024   # 업로더의 파일당 상한과 같다(Debug 덤프는 공용 상한 64 MB 에 가깝다)


def _make_handler(sink: Sink) -> type[QuietRequestHandler]:
    class Handler(QuietRequestHandler):
        def do_POST(self) -> None:  # noqa: N802 - http.server 의 이름이다
            body = read_request_body(self, _MAX_REPORT_BYTES)
            if body is None:
                return   # 400 · 413 을 보냈다
            accepted = not (sink.refuse_crash and self.path == "/crash")
            sink.add(ReceivedRequest(self.path, {key: value for key, value in self.headers.items()}, body, accepted))
            self.send_response(200 if accepted else _REFUSED_STATUS)
            self.send_header("Content-Length", "0")
            self.end_headers()

    return Handler


def _find_run_problems(sink: Sink, crash_session: str, list_log_text: list[str]) -> list[str]:
    """받은 요청과 세 로그를 판정한다. 규칙은 파일 머리말을 본다."""
    problems: list[str] = []
    list_telemetry = sink.find("/telemetry")
    if not list_telemetry:
        problems.append("the sink got no telemetry POST - the uploader was not linked or the spool file was not closed at shutdown")
    elif not any(b"session.start" in request.body for request in list_telemetry):
        problems.append("no telemetry POST carried session.start - consent did not reach the telemetry service")
    list_crash = sink.find("/crash")
    for session in (_FAKE_SESSION, crash_session):
        list_mine = [request for request in list_crash if request.accepted and session.encode("utf-8") in request.body]
        if len(list_mine) != 1:
            problems.append(f"the sink accepted {len(list_mine)} crash POST(s) for the queued bundle '{session}' - expected exactly 1")
        elif b"attachment_crash.txt" not in list_mine[0].body:
            problems.append(f"the crash POST for '{session}' carried no crash.txt")
    if not any(request.accepted is False and crash_session.encode("utf-8") in request.body for request in list_crash):
        problems.append(f"the crash bundle '{crash_session}' was not tried while the sink refused it")
    for index, text in enumerate(list_log_text):
        if count_id(text, _TELEMETRY_LINKED_ID) == 0:
            problems.append(f"run {index + 1}: no telemetry link line - TelemetryUploadSubsystem did not take the endpoint")
        problems += problem_lines(f"run {index + 1}", text)
    return problems


def _write_fake_crash_report(reports_folder: Path) -> Path:
    """보낼 줄(queued)의 묶음 하나를 둔다. 매니페스트 모양은 `CrashReportSubsystem::createReportFolder` 과 같다(파일은 글 하나)."""
    bundle = reports_folder / f"crash_{_FAKE_SESSION}"
    bundle.mkdir(parents=True, exist_ok=True)
    (bundle / "crash.txt").write_text("reason : TelemetryLocalRun fake crash\n", encoding="utf-8")
    manifest = {
        CrashReportManifestKey.schema: 1,
        CrashReportManifestKey.session: _FAKE_SESSION,
        CrashReportManifestKey.crashTime: 0,
        CrashReportManifestKey.reason: "TelemetryLocalRun fake crash",
        CrashReportManifestKey.files: [{CrashReportManifestKey.name: "crash.txt", CrashReportManifestKey.bytes: (bundle / "crash.txt").stat().st_size}],
        CrashReportManifestKey.breadcrumbCount: 0,
        CrashReportManifestKey.attempts: 0,
        CrashReportManifestKey.state: "queued",
    }
    (bundle / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    return bundle


def _make_app_command(group: MultiProcessSession, app_exe: Path, port: int) -> list[str | Path]:
    return [
        app_exe,
        app_arguments.flag("unattended"),
        app_arguments.variable("gv_standardInputCommands", "1"),
        app_arguments.variable("gv_userSettingsFile", group.out_dir / "usersettings.json"),
        app_arguments.variable("gv_telemetryUploadEndpoint", f"http://127.0.0.1:{port}/telemetry"),
        app_arguments.variable("gv_crashUploadEndpoint", f"http://127.0.0.1:{port}/crash"),
    ]


def _run_until_crash(group: MultiProcessSession, app_exe: Path, port: int, environment: dict[str, str], problems: list[str]) -> Path:
    """게임을 띄워 일부러 죽인다. 죽지 않으면 @p problems 에 더한다."""
    client = group.start("crash", [*_make_app_command(group, app_exe, port), app_arguments.variable("gv_crashTest", _CRASH_KIND_ACCESS_VIOLATION)], environment=environment)
    client.stop_requested = True  # 죽는 것이 이 실행의 할 일이다 — 뒤 실행의 기다림이 이 끝남을 잃은 상대로 보고 그치지 않게 한다
    if not client.wait(SESSION_EVENT_SECONDS):
        problems.append(f"the crash run did not end within {SESSION_EVENT_SECONDS}s (log: {client.log})")
    elif client.return_code == 0:
        problems.append(f"the crash run exited with code 0 - the crash was not injected (log: {client.log})")
    return client.log


def _read_manifests(reports_folder: Path) -> dict[str, dict]:
    """묶음 폴더의 매니페스트들(세션 id → 본문)."""
    list_manifest = [json.loads(path.read_text(encoding="utf-8")) for path in reports_folder.glob("crash_*/manifest.json")]
    return {manifest[CrashReportManifestKey.session]: manifest for manifest in list_manifest}


def find_refused_report(before: dict[str, dict], after: dict[str, dict], problems: list[str]) -> str:
    """크래시 뒤 새로 생긴 묶음의 세션 id(없으면 빈 글). 거절당한 묶음이 보낼 줄에 시도 수 1 로 남지 않았으면 @p problems 에 더한다."""
    list_new = sorted(set(after) - set(before))
    if len(list_new) != 1:
        problems.append(f"the run after the crash bundled {len(list_new)} new crash report(s) - expected exactly 1")
        return ""
    manifest = after[list_new[0]]
    state, attempts = manifest[CrashReportManifestKey.state], manifest[CrashReportManifestKey.attempts]
    if (state, attempts) != ("queued", 1):
        problems.append(f"the refused crash bundle '{list_new[0]}' is '{state}' after {attempts} attempt(s) - expected 'queued' after 1")
    return list_new[0]


def run_once(group: MultiProcessSession, app_exe: Path, port: int, index: int, consent: bool, environment: dict[str, str], problems: list[str]) -> Path:
    """게임을 한 번 띄워 끝낸다. 기다린 줄이 오지 않거나 명령을 받기 전에 끝났으면 @p problems 에 더한다(찍기만 하면 판정이 통과로 끝났다)."""
    client = group.start(f"run{index}", _make_app_command(group, app_exe, port), environment=environment)
    # 프레임 루프에 들면 게임 인스턴스 · 동의 설정 연결이 서 있고, 루프가 표준 입력 줄을 개발 콘솔로 넘긴다.
    for log_id in (_CRASH_SENT_ID, _MAIN_LOOP_ID):
        if not client.wait_for_log(log_id, SESSION_EVENT_SECONDS):
            problems.append(f"run {index} logged no {log_id} line within {SESSION_EVENT_SECONDS}s (log: {client.log})")
            client.stop()
            return client.log
    if consent:
        try:
            # 크래시 보고 동의의 기본은 local 이라, 주지 않으면 다음 기동이 보낼 줄의 묶음을 도로 거둔다(`applyConsentToExisting`).
            client.send("settings.apply telemetry.crashReports=send")
            client.send("settings.apply telemetry.enabled=true")
        except OSError:
            problems.append(f"run {index} exited before it took the commands (log: {client.log})")
        # 동의 줄은 session.start 를 기록한 뒤에 나온다(`TelemetrySubsystem::setConsent` 의 미룬 로그) — 그 뒤 종료가 스풀 파일을 닫아 보낸다.
        if not client.wait_for_log(_CONSENT_GIVEN_ID, SESSION_EVENT_SECONDS):
            problems.append(f"run {index} logged no {_CONSENT_GIVEN_ID} line within {SESSION_EVENT_SECONDS}s (log: {client.log})")
    client.stop()
    return client.log


def _run(argument: argparse.Namespace) -> int:
    run_problems: list[str] = []
    with MultiProcessSession("telemetry-session", argument.preset, "TelemetryLocalRun", clean=True, budget_seconds=_RUN_ITEM.session_seconds) as group:
        list_exe = group.require("App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        app_exe = list_exe[0]
        # 무인 실행(-unattended)의 사용자 데이터 뿌리 — 네 실행이 같은 크래시 묶음 폴더를 봐야 하므로 프로세스마다 새 폴더(기본)가 아니라 하나를 함께 쓴다.
        # 뿌리는 `<Bin>/Automation/UserData/` 아래여야 한다(App 이 밖이면 거절한다 `AutomationUserDataRoot`, 순서 시나리오의 `RunStateDirPair.cmake` 와 같다).
        user_data_root = group.bin_dir / DIR_AUTOMATION / "UserData" / "telemetry-session"
        if user_data_root.exists():
            shutil.rmtree(user_data_root)
        user_data_root.mkdir(parents=True)
        environment = {ENV_SW_USER_DATA_ROOT: str(user_data_root)}
        sink = Sink()
        server = make_server(_make_handler(sink), "127.0.0.1", 0)
        serve_in_background(server)
        port = server.server_address[1]
        list_log: list[Path] = []
        bundle: Path | None = None
        crash_session = ""
        crash_log: Path | None = None
        try:
            list_log.append(run_once(group, app_exe, port, 1, True, environment, run_problems))
            sent = payloads(read_log(list_log[0]), _CRASH_SENT_ID)
            if not sent:
                return group.fail(f"run 1 logged no crash report line - the crash uploader was not linked (log: {list_log[0]})")
            reports_folder = Path(sent[0][CrashReportsSentKey.folder])
            before = _read_manifests(reports_folder)
            crash_log = _run_until_crash(group, app_exe, port, environment, run_problems)
            sink.refuse_crash = True
            list_log.append(run_once(group, app_exe, port, 2, False, environment, run_problems))
            sink.refuse_crash = False
            crash_session = find_refused_report(before, _read_manifests(reports_folder), run_problems)
            if not crash_session:
                return report("telemetry-session", run_problems, [*list_log, crash_log], "")
            bundle = _write_fake_crash_report(reports_folder)
            list_log.append(run_once(group, app_exe, port, 3, False, environment, run_problems))
        finally:
            server.shutdown()
            if bundle is not None:
                shutil.rmtree(bundle, ignore_errors=True)
    return report("telemetry-session", run_problems + _find_run_problems(sink, crash_session, [read_log(log) for log in list_log]), [*list_log, crash_log],
                  "telemetry spool file and crash bundles (a real crash kept across a refused upload) reached the loopback sink over HTTP")


class TelemetrySessionCommand(Command):
    name = "telemetry-session"
    help = "텔레메트리 · 크래시 업로드 로컬 실행 — 루프백 HTTP 수신기와 게임 네 번으로 동의한 스풀 파일 · 일부러 낸 크래시의 묶음이 거절 뒤에도 남아 HTTP 로 오는지 본다(run)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("mode", choices=("run",), help="수신기를 띄우고 게임을 네 번 띄워 텔레메트리 · 크래시 업로드를 본다")
        parser.add_argument("--preset", default=DEFAULT_PRESET, help="빌드 프리셋(build/<프리셋>/Bin 의 App 을 쓴다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        return _run(args)
