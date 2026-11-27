"""
텔레메트리 · 크래시 업로드 로컬 실행(ctest `Net.telemetry.run`) — 루프백 HTTP 수신기를 띄우고 게임을 두 번 띄워, 동의한 텔레메트리 스풀 파일과 보낼 줄의 크래시 묶음이 실제 HTTP 로 오는지 본다(H1).

  py -3 -m Scripts telemetry-session run                 # 기본: Playground, Ninja-Release
  py -3 -m Scripts telemetry-session run --game NileCity

끝점은 gamesettings 칸(`_telemetryUploadEndpoint` · `_crashUploadEndpoint`)이고 저장소의 팩은 적지 않는다 - 이 스크립트는 `-gv_telemetryUploadEndpoint` ·
`-gv_crashUploadEndpoint` 로 수신기를 가리킨다. 사용자 설정은 `-gv_userSettingsFile` 로 출력 폴더에 따로 두어 사람의 동의 설정을 바꾸지 않는다.
1 회: 동의를 켜고(`settings.apply telemetry.enabled=true`) 끝낸다. 종료가 업로더를 떼며 스풀 파일을 닫아 보낸다(`TelemetrySubsystem::releaseUploader`).
     로그의 크래시 보고 줄(id `TelemetryUploadSubsystem.CrashReportsSent`, 본문 JSON)에서 묶음 폴더를 읽는다.
2 회: 그 폴더에 보낼 줄(queued)의 가짜 묶음을 하나 두고 띄운다. 기동이 전용 스레드로 묶음을 올린다(`TelemetryUploadSubsystem`).
판정: 수신기가 `/telemetry` 로 문맥 줄과 `session.start` 를 담은 ndjson 을, `/crash` 로 그 묶음 세션의 multipart 를 받았고, 두 로그에 허용 밖 `[Error]` · `[Warning]` 이 없다.
"""

from __future__ import annotations

import argparse
import json
import shutil
import threading
import time
from dataclasses import dataclass, field
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from common.command import Command, ScriptContext
from common import app_arguments
from common.exit_code import ExitCode
from common.time_limits import read_script_time_limit
from common.log_lines import count_id, payloads, problem_lines, read_log
from common.process_session import DEFAULT_PRESET, USER_DATA_ROOT_ENVIRONMENT, MultiProcessSession, report
from sessions.ctest_items import CtestItem

CTEST_ITEMS = (CtestItem(("telemetry-session", "run"), 400),)

_TELEMETRY_LINKED_ID = "TelemetryUploadSubsystem.TelemetryLinked"
_CRASH_SENT_ID = "TelemetryUploadSubsystem.CrashReportsSent"  # 본문 JSON: sent · folder
_FAKE_SESSION = "telemetrylocalrun"
_CLIENT_DELAY_SECONDS = 8.0  # 기동 줄을 본 뒤 명령을 보낼 때까지
_TIMEOUT_SECONDS = read_script_time_limit("_sessionEventWaitSeconds")  # 기동 줄을 기다리는 최대 초


@dataclass
class ReceivedRequest:
    path: str
    headers: dict[str, str]
    body: bytes


@dataclass
class Sink:
    """루프백 수신기가 받은 요청입니다. 수신 스레드가 붙이고 판정이 읽는다."""

    list_request: list[ReceivedRequest] = field(default_factory=list)
    lock: threading.Lock = field(default_factory=threading.Lock)

    def add(self, request: ReceivedRequest) -> None:
        with self.lock:
            self.list_request.append(request)

    def find(self, path: str) -> list[ReceivedRequest]:
        with self.lock:
            return [request for request in self.list_request if request.path == path]


def _make_handler(sink: Sink) -> type[BaseHTTPRequestHandler]:
    class Handler(BaseHTTPRequestHandler):
        def do_POST(self) -> None:  # noqa: N802 - http.server 의 이름이다
            length = int(self.headers.get("Content-Length", "0"))
            sink.add(ReceivedRequest(self.path, {key: value for key, value in self.headers.items()}, self.rfile.read(length)))
            self.send_response(200)
            self.send_header("Content-Length", "0")
            self.end_headers()

        def log_message(self, format: str, *args: object) -> None:  # noqa: A002 - 기반 서명이다
            return

    return Handler


def find_run_problems(sink: Sink, list_log_text: list[str]) -> list[str]:
    """받은 요청과 두 로그를 판정한다. 규칙은 파일 머리말을 본다."""
    problems: list[str] = []
    list_telemetry = sink.find("/telemetry")
    if not list_telemetry:
        problems.append("the sink got no telemetry POST - the uploader was not linked or the spool file was not closed at shutdown")
    elif not any(b"session.start" in request.body for request in list_telemetry):
        problems.append("no telemetry POST carried session.start - consent did not reach the telemetry service")
    list_crash = sink.find("/crash")
    if not any(_FAKE_SESSION.encode("utf-8") in request.body for request in list_crash):
        problems.append(f"the sink got no crash POST for the queued bundle '{_FAKE_SESSION}'")
    for index, text in enumerate(list_log_text):
        if count_id(text, _TELEMETRY_LINKED_ID) == 0:
            problems.append(f"run {index + 1}: no telemetry link line - TelemetryUploadSubsystem did not take the endpoint")
        problems += problem_lines(f"run {index + 1}", text)
    return problems


def _write_fake_bundle(reports_folder: Path) -> Path:
    """보낼 줄(queued)의 묶음 하나를 둔다. 매니페스트 모양은 `CrashReportSubsystem::createBundle` 과 같다(파일은 글 하나)."""
    bundle = reports_folder / f"crash_{_FAKE_SESSION}"
    bundle.mkdir(parents=True, exist_ok=True)
    (bundle / "crash.txt").write_text("reason : TelemetryLocalRun fake crash\n", encoding="utf-8")
    manifest = {
        "schema": 1,
        "session": _FAKE_SESSION,
        "crashTime": 0,
        "reason": "TelemetryLocalRun fake crash",
        "files": [{"name": "crash.txt", "bytes": (bundle / "crash.txt").stat().st_size}],
        "breadcrumbCount": 0,
        "attempts": 0,
        "state": "queued",
    }
    (bundle / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    return bundle


def _run_once(argument: argparse.Namespace, group: MultiProcessSession, app_exe: Path, port: int, index: int, consent: bool, environment: dict[str, str]) -> Path:
    client = group.start(f"run{index}", [
        app_exe,
        app_arguments.option("game", argument.game),
        app_arguments.flag("unattended"),
        app_arguments.variable("gv_standardInputCommands", "1"),
        app_arguments.variable("gv_userSettingsFile", group.out_dir / "usersettings.json"),
        app_arguments.variable("gv_telemetryUploadEndpoint", f"http://127.0.0.1:{port}/telemetry"),
        app_arguments.variable("gv_crashUploadEndpoint", f"http://127.0.0.1:{port}/crash"),
    ], environment=environment)
    client.wait_for_log(_CRASH_SENT_ID, _TIMEOUT_SECONDS)
    time.sleep(_CLIENT_DELAY_SECONDS)  # 게임 인스턴스가 서고 표준 입력 명령을 받을 때까지
    try:
        if consent:
            client.send("settings.apply telemetry.enabled=true")
            time.sleep(2.0)  # 동의가 session.start 를 남길 때까지
    except OSError:
        print(f"[telemetry-session] FAIL: run {index} exited before it took the commands (log: {client.log})")
    client.stop()
    return client.log


def _run(argument: argparse.Namespace) -> int:
    with MultiProcessSession("telemetry-session", argument.preset, "TelemetryLocalRun", clean=True) as group:
        list_exe = group.require("App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        app_exe = list_exe[0]
        # 무인 실행(-unattended)의 사용자 데이터 뿌리 — 두 실행이 같은 크래시 묶음 폴더를 봐야 하므로 프로세스마다 새 폴더(기본)가 아니라 하나를 함께 쓴다.
        # 뿌리는 `<Bin>/Saved/Automation/UserData/` 아래여야 한다(App 이 밖이면 거절한다 `AutomationUserDataRoot`, 순서 시나리오의 `RunStateDirPair.cmake` 와 같다).
        user_data_root = group.bin_dir / "Saved" / "Automation" / "UserData" / "telemetry-session"
        if user_data_root.exists():
            shutil.rmtree(user_data_root)
        user_data_root.mkdir(parents=True)
        environment = {USER_DATA_ROOT_ENVIRONMENT: str(user_data_root)}
        sink = Sink()
        server = ThreadingHTTPServer(("127.0.0.1", 0), _make_handler(sink))
        threading.Thread(target=server.serve_forever, daemon=True).start()
        port = server.server_address[1]
        list_log: list[Path] = []
        bundle: Path | None = None
        try:
            list_log.append(_run_once(argument, group, app_exe, port, 1, True, environment))
            sent = payloads(read_log(list_log[0]), _CRASH_SENT_ID)
            if not sent:
                return group.fail(f"run 1 logged no crash report line - the crash uploader was not linked (log: {list_log[0]})")
            bundle = _write_fake_bundle(Path(sent[0]["folder"]))
            list_log.append(_run_once(argument, group, app_exe, port, 2, False, environment))
        finally:
            server.shutdown()
            if bundle is not None:
                shutil.rmtree(bundle, ignore_errors=True)
    return report("telemetry-session", find_run_problems(sink, [read_log(log) for log in list_log]), list_log, "telemetry spool file and queued crash bundle reached the loopback sink over HTTP")


class TelemetrySessionCommand(Command):
    name = "telemetry-session"
    help = "텔레메트리 · 크래시 업로드 로컬 실행 — 루프백 HTTP 수신기와 게임 두 번으로 동의한 스풀 파일 · 보낼 줄의 크래시 묶음이 HTTP 로 오는지 본다(run)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("mode", choices=("run",), help="수신기를 띄우고 게임을 두 번 띄워 텔레메트리 · 크래시 업로드를 본다")
        parser.add_argument("--game", default="Playground", help="게임 이름")
        parser.add_argument("--preset", default=DEFAULT_PRESET, help="빌드 프리셋(build/<프리셋>/Bin 의 App 을 쓴다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        return _run(args)
