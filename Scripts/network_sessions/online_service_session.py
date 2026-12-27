"""
온라인 로컬 실행(ctest `Net.onlineService.run` · `Net.onlineService.external_store` · `Net.onlineService.people` · `Net.onlineService.lobby` · `Net.onlineService.appeal` · `Net.onlineService.room` · `Net.onlineService.channels` · `Net.onlineService.channelkick` · `Net.onlineService.raid` · `Net.onlineService.raid_coop` · `Net.onlineService.stranger_road`) —전용 서버와 게임 클라이언트를 여러 프로세스로 띄워 TLS 서비스 연결 · 공지(로그인 전) · 로그인 · 라이브 이벤트 · 우편함 호출 · 매칭 배정 · 순위표 제출과 조회를 끝까지 돌린다(온라인 조사 단계 1, K4).

  py -3 -m Scripts online-service-session run                                   # 기본: Hub, 메모리 저장소
  py -3 -m Scripts online-service-session run --server-config <서버 설정 경로>   # 저장소 · 캐시 · 키트 · 제공자를 그 설정이 고른다(sqlite · postgres · resp 도 같은 길)
  py -3 -m Scripts online-service-session external_store                         # run 과 같은 흐름을 SQLite 파일 저장소와 이 스크립트가 띄운 RESP 캐시 위에서(바깥 서비스 없이)
  py -3 -m Scripts online-service-session people                                 # 서버 하나 · 클라이언트 둘: 친구 신청 → 수락, 금화 거래 정산 → 모자란 거래는 잠글 때 거절
  py -3 -m Scripts online-service-session chat                                   # 서버 하나 · 클라이언트 둘: 말하기 · 귓속말 · 기록 · 신고 · 막기 · 채널 채팅 금지
  py -3 -m Scripts online-service-session friends                                # 서버 하나 · 클라이언트 둘: 활동 문구 · 친구 지우기 · 막은 상대의 신청 숨김
  py -3 -m Scripts online-service-session party                                  # 서버 하나 · 클라이언트 둘: 파티 초대 → 파티째 줄 서기 → 빠지기 → 추방
  py -3 -m Scripts online-service-session duplicate_login                        # 서버 하나 · 클라이언트 둘(같은 계정): 나중 로그인이 앞 세션을 밀어낸다
  py -3 -m Scripts online-service-session resume                                 # 서버 하나 · 클라이언트 하나: 끊었다 다시 붙으면 로그인 없이 토큰으로 돌아온다
  py -3 -m Scripts online-service-session channel_queue                          # 개발 설정(정원 1 채널)의 서버 하나 · 클라이언트 둘: 찬 채널 → 줄 → 자리가 나면 옮겨진다
  py -3 -m Scripts online-service-session maintenance                            # 서버 하나 · 클라이언트 하나: 공지 · 채널 점검 · 전체 점검 → 해제
  py -3 -m Scripts online-service-session drain                                  # 매치 서버 하나 · 클라이언트 하나: 관리 채널의 종료 요청 → 접속자를 기다림 → 기한 전에 끝남
  py -3 -m Scripts online-service-session admin_live                             # 채팅 짝(신고를 남긴다) 뒤에 에디터의 GM 도구를 서버의 GM 포트에 붙인다: 지급 → 롤백 · 역할 · 점검 · 공지 · 이벤트 · 신고
  py -3 -m Scripts online-service-session lobby                                  # 서버 하나 · 클라이언트 셋: 로비 만들기 → 투표 추방 → 방장 추방 → 재입장 거절 · 사유 표시
  py -3 -m Scripts online-service-session appeal                                 # 서버 하나 · 클라이언트 하나: 로그인 → 정지 → 재접속 거절 → 제재 조회 · 이의 신청 상한
  py -3 -m Scripts online-service-session channelkick                            # 서버 하나 · 클라이언트 둘: 채널 운영자 지정 → 추방 → 재입장 거절
  py -3 -m Scripts online-service-session raid                                   # 서버 종류 raid 서버 하나 · 클라이언트 둘: 다른 채널의 둘이 전용 인스턴스에 모였다 돌아오고 점수가 한 순위표에 실린다
  py -3 -m Scripts online-service-session raid_coop                              # 레이드의 둘이 같은 보스 체력을 보고, 첫 사람이 쓰러뜨린 적이 두 쪽에서 사라진다
  py -3 -m Scripts online-service-session stranger_road                          # 서버 종류 road 서버 하나 · 클라이언트 둘: 서버가 둘을 짝지어 동행 에너지 · 신호를 옮긴다
  py -3 -m Scripts online-service-session room                                  # 서버 하나 · 클라이언트 하나: 허브의 방 설정 초안 → 방 만들기 → 매치 서버가 설정을 적용

설정은 코드가 만들지 않고 파일을 쓴다(`Config/Server/Online/<게임>.json` 과 옆 `.online.json`) — 포트만 빈 것으로 바꾼 사본을 출력 폴더에 쓴다. 저장 키트(`Game_Server_SQLStore` · `Game_Server_CacheStore`)는 Hub 매니페스트가 켠다(`_listModuleOverride`).
`Config/Server/Online/Hub.external.json` 이 Postgres · RESP · 영수증 · 푸시를 모두 고른 견본이다 - 끝점과 환경 변수의 값은 운영자가 준다. 없으면 서버가 까닭을 남기고 기동하지 못한다.
서버는 매치 서버다(`gv_firstMinigame` 이 매치 맵을 첫 씬으로 띄운다). 매칭은 허브에서 매치형 미니게임(`shooter3d_match`)으로 들어가 선다 - 혼자 서는 모드(`arena_solo`)라 줄을 서면 바로 이 서버
(`_publicAddress` 로 디렉터리에 등록한 게임 서버)로 배정되고, 접속 티켓으로 그 게임 포트(암호화 UDP)에 붙은 뒤 매치에 들어간다. 나오면 서버가 순위표 `arena_kills` 에 점수를 내고, 클라이언트가 내는 점수는 거절된다.
판정: 값은 클라이언트 시나리오(`net_pair/online_run` · `people_first` · `people_second` · `lobby_owner` · `lobby_voter` · `lobby_target` · `appeal` · `online_room` · `channels` · `channel_operator` · `channel_target` · `raid_first` · `raid_second` · `raid_coop_first` · `raid_coop_second` · `stranger_first` · `stranger_second`)가 감시 값으로 본다. 여기는 종료 코드, 서버가 점수를 내고 저장한 사건(로그 id), 허용 밖 Error · Warning 줄을 본다.
허용: 개발 티켓 키 경고(기본 설정은 주 키를 두지 않고 개발 키로 티켓을 만든다).
"""

from __future__ import annotations

import argparse
import json
import re
import secrets
import socket
from collections.abc import Callable, Mapping
from pathlib import Path

from common.config_file import require_config_copy
from common.script_command import Command, ScriptContext
from common import app_run
from common.run_process import ExitCode
from common.app_run import SERVER_ON_SHARED_HOST_LOG_IDS, free_port
from common.project_paths import get_project_root
from common.key_tables import ScriptMember
from network_sessions.process_session import (DEFAULT_PRESET, HUB_SERVER_CONFIG, MATCH_MINIGAME, PAIR_SCENARIO_FOLDER, SESSION_EVENT_SECONDS, SESSION_SCENARIO_SECONDS, ChildProcess,
                                              MultiProcessSession, finish_session)
from network_sessions.network_test_items import CtestItem
from network_sessions.resp_cache_server import RESPCacheServer

_RUN_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/online_run.scenario.xml"
_PEOPLE_SCENARIOS = (f"{PAIR_SCENARIO_FOLDER}/people_first.scenario.xml", f"{PAIR_SCENARIO_FOLDER}/people_second.scenario.xml")
# 로비의 세 계정(방장 · 투표자 · 대상, 비밀번호는 `<계정>_pw_1`) — 실행기가 서버 설정 사본의 개발 계정 시드에만 더한다. 저장소 설정에는 넣지 않는다.
_LOBBY_ACCOUNTS = ("hub_lobby1", "hub_lobby2", "hub_lobby3")
_LOBBY_SCENARIOS = tuple(f"{PAIR_SCENARIO_FOLDER}/lobby_{role}.scenario.xml" for role in ("owner", "voter", "target"))
_LOBBY_ENTERED_ID = "Hub.LobbyEntered"
_APPEAL_ACCOUNT = "hub_appeal1"
_APPEAL_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/appeal.scenario.xml"
_ROOM_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/online_room.scenario.xml"
_CHANNEL_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/channels.scenario.xml"
_RAID_SCENARIOS = tuple(f"{PAIR_SCENARIO_FOLDER}/raid_{role}.scenario.xml" for role in ("first", "second"))
_RAID_COOP_SCENARIOS = tuple(f"{PAIR_SCENARIO_FOLDER}/raid_coop_{role}.scenario.xml" for role in ("first", "second"))
_RAID_BOSS, _RAID_BOSS_HIT = "Trilobite", 1000  # boss_arena.scene.xml 의 `_bossKind` 프리셋과 실행기가 깎는 체력(남는 200 은 시나리오가 본다)
_RAID_ADD = "QuadShell"
_RAID_MINIGAME = "shooter3d_raid"
_RAID_SERVER_KIND = "raid"
_STRANGER_SCENARIOS = tuple(f"{PAIR_SCENARIO_FOLDER}/stranger_{role}.scenario.xml" for role in ("first", "second"))
_STRANGER_MINIGAME = "shooter3d_stranger_road"
_STRANGER_SERVER_KIND = "road"
_WORLD_BOSS_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/world_boss_schedule.scenario.xml"
# 채널 운영자와 추방 대상(비밀번호는 `<계정>_pw_1`) — 로비 계정과 같이 서버 설정 사본에만 더한다.
_CHANNEL_ACCOUNTS = ("hub_chan1", "hub_chan2")
_CHANNEL_KICK_SCENARIOS = tuple(f"{PAIR_SCENARIO_FOLDER}/channel_{role}.scenario.xml" for role in ("operator", "target"))
_CHAT_SCENARIOS = tuple(f"{PAIR_SCENARIO_FOLDER}/chat_{role}.scenario.xml" for role in ("first", "second"))
_FRIENDS_SCENARIOS = tuple(f"{PAIR_SCENARIO_FOLDER}/friend_manage_{role}.scenario.xml" for role in ("first", "second"))
_DUPLICATE_LOGIN_SCENARIOS = tuple(f"{PAIR_SCENARIO_FOLDER}/duplicate_login_{role}.scenario.xml" for role in ("first", "second"))
_CHANNEL_QUEUE_SCENARIOS = tuple(f"{PAIR_SCENARIO_FOLDER}/channel_queue_{role}.scenario.xml" for role in ("first", "second"))
_RESUME_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/resume.scenario.xml"
_MAINTENANCE_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/maintenance.scenario.xml"
_SERVER_EXIT_SCENARIO = f"{PAIR_SCENARIO_FOLDER}/drain.scenario.xml"
_DEV_SERVER_CONFIG = "Config/Server/Online/Hub.dev.json"   # 정원 1 인 채널 · 가짜 영수증 제공자를 둔 개발 설정
_SERVER_EXIT_WAIT_SECONDS = 180    # 서버가 접속자를 기다리는 기한 — 클라이언트가 나간 뒤 이보다 훨씬 먼저 끝나야 한다
_SERVER_EXIT_LEAVE_SECONDS = 60
# GM 도구(에디터)의 시나리오와 두 계정 — id 를 정한 시드라 첫 관리자를 id 로 심는다. 계정 · 관리자 · 비밀번호는 서버 설정 사본에만 있다(비밀번호는 실행마다 새로 만든다).
_ADMIN_SCENARIO = "dev/editor/automation/engine/editor/net_pair/admin_live.scenario.xml"
_ADMIN_ACCOUNT, _ADMIN_ACCOUNT_ID = "hub_gm1", 0x9001
_ADMIN_TARGET_ACCOUNT, _ADMIN_TARGET_ID = "hub_gmtarget1", 0x9002   # 시나리오가 이 id(16 진 9002)를 적는다
_PARTY_SCENARIOS = tuple(f"{PAIR_SCENARIO_FOLDER}/party_{role}.scenario.xml" for role in ("first", "second"))
_ALLOWED_IDS = frozenset({"LoginTicketKey.AccountKitNoTicketKeySecretEnvironment"}) | SERVER_ON_SHARED_HOST_LOG_IDS

_RUN_ITEM = CtestItem(("online-service-session", "run"), 900, (_RUN_SCENARIO,))
_EXTERNAL_STORE_ITEM = CtestItem(("online-service-session", "external_store"), 900)   # `run` 의 시나리오를 다시 돈다(시나리오는 항목 하나가 적는다)
_PEOPLE_ITEM = CtestItem(("online-service-session", "people"), 900, _PEOPLE_SCENARIOS, processes=3)
_LOBBY_ITEM = CtestItem(("online-service-session", "lobby"), 900, _LOBBY_SCENARIOS, processes=4)
_APPEAL_ITEM = CtestItem(("online-service-session", "appeal"), 900, (_APPEAL_SCENARIO,))
_ROOM_ITEM = CtestItem(("online-service-session", "room"), 900, (_ROOM_SCENARIO,))
_CHANNEL_ITEM = CtestItem(("online-service-session", "channels"), 900, (_CHANNEL_SCENARIO,))
_CHANNEL_KICK_ITEM = CtestItem(("online-service-session", "channelkick"), 900, _CHANNEL_KICK_SCENARIOS, processes=3)
_RAID_ITEM = CtestItem(("online-service-session", "raid"), 900, _RAID_SCENARIOS, processes=3)
_RAID_COOP_ITEM = CtestItem(("online-service-session", "raid_coop"), 900, _RAID_COOP_SCENARIOS, processes=3)
_STRANGER_ITEM = CtestItem(("online-service-session", "stranger_road"), 900, _STRANGER_SCENARIOS, processes=3)
_WORLD_BOSS_ITEM = CtestItem(("online-service-session", "world_boss"), 900, (_WORLD_BOSS_SCENARIO,))
_CHAT_ITEM = CtestItem(("online-service-session", "chat"), 900, _CHAT_SCENARIOS, processes=3)
_FRIENDS_ITEM = CtestItem(("online-service-session", "friends"), 900, _FRIENDS_SCENARIOS, processes=3)
_PARTY_ITEM = CtestItem(("online-service-session", "party"), 900, _PARTY_SCENARIOS, processes=3)
_DUPLICATE_LOGIN_ITEM = CtestItem(("online-service-session", "duplicate_login"), 900, _DUPLICATE_LOGIN_SCENARIOS, processes=3)
_CHANNEL_QUEUE_ITEM = CtestItem(("online-service-session", "channel_queue"), 900, _CHANNEL_QUEUE_SCENARIOS, processes=3)
_RESUME_ITEM = CtestItem(("online-service-session", "resume"), 900, (_RESUME_SCENARIO,))
_MAINTENANCE_ITEM = CtestItem(("online-service-session", "maintenance"), 900, (_MAINTENANCE_SCENARIO,))
_ADMIN_ITEM = CtestItem(("online-service-session", "admin_live"), 1500, (_ADMIN_SCENARIO,), processes=3)   # 신고를 남기는 채팅 짝도 띄우지만 그 시나리오의 주인은 `chat` 항목이다(시나리오 → 항목은 하나)
_SERVER_EXIT_ITEM = CtestItem(("online-service-session", "drain"), 900, (_SERVER_EXIT_SCENARIO,))
CTEST_ITEMS = (_ADMIN_ITEM, _DUPLICATE_LOGIN_ITEM, _RESUME_ITEM, _CHANNEL_QUEUE_ITEM, _MAINTENANCE_ITEM, _SERVER_EXIT_ITEM, _CHAT_ITEM, _FRIENDS_ITEM, _PARTY_ITEM, _RUN_ITEM, _EXTERNAL_STORE_ITEM, _PEOPLE_ITEM, _LOBBY_ITEM, _APPEAL_ITEM, _ROOM_ITEM, _CHANNEL_ITEM, _CHANNEL_KICK_ITEM, _RAID_ITEM, _RAID_COOP_ITEM, _STRANGER_ITEM, _WORLD_BOSS_ITEM)


def write_server_config(out_dir: Path, server_config: Path, extra_accounts: tuple[str, ...] = (), request_burst: int = 0, server_kind: str = "",
                        store: dict | None = None, cache: dict | None = None,
                        server_fields: Mapping[str, object] | None = None, edit_kits: Callable[[dict], None] | None = None) -> tuple[Path, int]:
    """@p server_config 와 옆 `.online.json` 을 @p out_dir 에 베끼며 게임 · 서비스 · GM 포트를 빈 것으로 바꾸고 사본의 개발 계정 시드에 @p extra_accounts 를 더한다. @p request_burst 가 0 이 아니면 사본의 로그인 전 요청 · 로그인 시도 버스트를 그 값으로 올린다. @p server_kind 가 비지 않으면 사본의 서버 종류를 바꾼다(전용 인스턴스). @p store · @p cache 를 주면 사본의 저장소 · 캐시 줄을 모두 그것으로 바꾼다. @p server_fields 는 서버 설정 사본에 덮는 칸이고 @p edit_kits 는 키트 설정(`_mapKit`) 사본을 고친다. (사본 경로, 서비스 포트)."""
    field, online_field, account_field, seed_field = ScriptMember.ServerConfig, ScriptMember.OnlineServerConfig, ScriptMember.AccountKitConfig, ScriptMember.AccountSeedEntry
    config = require_config_copy(server_config)
    config[field._gamePort] = free_port(socket.SOCK_DGRAM)
    config[field._servicePort] = free_port(socket.SOCK_STREAM)
    config[field._adminServicePort] = free_port(socket.SOCK_STREAM)   # `_base` 에만 적힌 칸은 여기서 보이지 않으므로 조건 없이 덮는다
    for map_field, entry in ((field._mapStore, store), (field._mapCache, cache)):
        if entry is not None:
            config[map_field] = dict.fromkeys(config[map_field], entry)
    config.update(server_fields or {})
    copied = out_dir / server_config.name
    copied.write_text(json.dumps(config, indent=4), encoding="utf-8")
    online = server_config.with_suffix(".online.json")
    kits = require_config_copy(online)
    if server_kind:
        kits[online_field._serverKind] = server_kind
    if extra_accounts:
        kits[online_field._mapKit]["account"][account_field._listSeedTestAccount].extend({seed_field._loginName: name, seed_field._password: f"{name}_pw_1"} for name in extra_accounts)
    if request_burst:
        kits[online_field._requestBurstPerRemote] = request_burst
        kits[online_field._mapKit]["account"][account_field._login][ScriptMember.LoginSettings._attemptBurst] = request_burst
    if edit_kits:   # 이 실행만의 키트 설정(`_mapKit`)
        edit_kits(kits[online_field._mapKit])
    (out_dir / online.name).write_text(json.dumps(kits, indent=4), encoding="utf-8")
    return copied, config[field._servicePort]


def _start_server(group: MultiProcessSession, server_exe: Path, server_config: str, *extra: str, extra_accounts: tuple[str, ...] = (),
                  request_burst: int = 0, server_kind: str = "", store: dict | None = None, cache: dict | None = None,
                  server_fields: Mapping[str, object] | None = None, environment: Mapping[str, str] | None = None, edit_kits: Callable[[dict], None] | None = None) -> tuple[ChildProcess, int] | None:
    copied, service_port = write_server_config(group.out_dir, (get_project_root() / server_config).resolve(), extra_accounts, request_burst, server_kind,
                                               store, cache, server_fields, edit_kits)
    server = group.start("server", [server_exe, app_run.option("server-config", copied), *extra], environment=environment)
    if not server.wait_for_log("OnlineServerRuntime.OnlineServicesListeningPort", SESSION_EVENT_SECONDS):
        group.fail(f"the server never opened its service port (log: {server.log})")
        return None
    return server, service_port


def _finish(server: ChildProcess, list_client: list[ChildProcess], problems: list[str], ok_message: str) -> int:
    return finish_session("online-service-session", [server], list_client, problems, ok_message, server_allowed_ids=_ALLOWED_IDS, client_allowed_ids=_ALLOWED_IDS)


def _run(argument: argparse.Namespace) -> int:
    return _run_login_to_leaderboard(argument, _RUN_ITEM, "OnlineLocalRun", None)


def _run_external_store(argument: argparse.Namespace) -> int:
    """`run` 과 같은 흐름을 SQL 저장소(SQLite 파일)와 RESP 캐시 위에서 돈다 - 키트의 SQL 구현과 캐시 위 서버 버스가 실제 드라이버를 지난다."""
    with RESPCacheServer() as cache_server:
        return _run_login_to_leaderboard(argument, _EXTERNAL_STORE_ITEM, "OnlineLocalRun/external_store", cache_server)


def find_external_store_problems(database: Path, command_counts: Mapping[str, int]) -> list[str]:
    """서버가 설정한 바깥 저장소를 정말 썼는지 - 설정이 먹지 않아 메모리로 돌면 흐름만으로는 통과한다. 버스는 기동 때 채널을 구독한다."""
    problems = []
    if not database.is_file() or database.stat().st_size == 0:
        problems.append(f"the server wrote no SQL store at {database}")
    problems += [f"the server never sent {name} to the cache server" for name in ("GET", "SUBSCRIBE") if command_counts.get(name, 0) == 0]
    return problems


def _run_login_to_leaderboard(argument: argparse.Namespace, item: CtestItem, out_name: str, cache_server: RESPCacheServer | None) -> int:
    """로그인 → 우편 → 매칭 → 서버 점수 → 순위표. @p cache_server 를 주면 서버 설정의 저장소를 새 SQLite 파일로, 캐시를 그 서버로 바꾼다."""
    problems: list[str] = []
    with MultiProcessSession("online-service-session", argument.preset, out_name, clean=cache_server is not None, budget_seconds=item.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        database = group.out_dir / "online.sqlite"
        store = cache = None
        if cache_server is not None:
            store_field = ScriptMember.ServerStoreEntry
            store = {store_field._driver: "sqlite", store_field._connection: database.as_posix()}
            cache = cache_server.make_config_entry("online", group.clock)
        started = _start_server(group, list_exe[0], argument.server_config, app_run.variable("gv_firstMinigame", MATCH_MINIGAME), store=store, cache=cache)
        if started is None:
            return int(ExitCode.FAILURE)
        server, service_port = started
        client = group.start_scenario("client", list_exe[1], _RUN_SCENARIO, {"gv_onlineServerAddress": f"127.0.0.1:{service_port}"})
        # 서버가 점수를 저장한 뒤라야 순위표에 있다 — 그 사건을 보고 순위표를 읽게 한다(값은 시나리오가 본다). 클라이언트가 먼저 끝났으면 기다리지 않는다.
        if server.wait_for_log("Leaderboard.ServerScoreStored", SESSION_SCENARIO_SECONDS, while_running=client):
            client.send_if_running("hub.online.topkills")
        else:
            problems.append("the match server did not store the score of the player who left")
        client.wait(SESSION_SCENARIO_SECONDS)
        server.stop()
    if server.count_log("Shooter.MatchScoreReported") == 0:
        problems.append("the match server did not submit the score of the player who left")
    if cache_server is not None:
        problems += find_external_store_problems(database, cache_server.state.command_counts)
    return _finish(server, [client], problems,
                   "TLS service connection -> service status -> login -> live events -> mailbox -> match server -> server score -> leaderboard finished with no unexpected errors or warnings")


def _run_people(argument: argparse.Namespace) -> int:
    problems: list[str] = []
    with MultiProcessSession("online-service-session", argument.preset, "OnlineLocalRun/people", budget_seconds=_PEOPLE_ITEM.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        started = _start_server(group, list_exe[0], argument.server_config)
        if started is None:
            return int(ExitCode.FAILURE)
        server, service_port = started
        variables = {"gv_onlineServerAddress": f"127.0.0.1:{service_port}"}
        first = group.start_scenario("client1", list_exe[1], _PEOPLE_SCENARIOS[0], variables)
        second = group.start_scenario("client2", list_exe[1], _PEOPLE_SCENARIOS[1], variables)
        # 장비 개체와 금화 우편은 접속한 계정에게만 간다 — 로그인을 보고 서버 콘솔로 넣고, 저장된 뒤 받는 쪽이 목록을 다시 읽게 한다(값은 시나리오가 본다).
        if first.wait_for_log("Hub.OnlineLoggedIn", SESSION_SCENARIO_SECONDS):
            server.send_if_running("hub.online.sendequipment hub_dev blade_rune:2:gem_nova,gem_ward:free blade_master:0:-:bound")
            if not server.wait_for_log("Hub.OnlineEquipmentSent", SESSION_EVENT_SECONDS):
                problems.append("the server did not mint the equipment")
            server.send_if_running("hub.online.sendmail 100 hub_dev")
            if server.wait_for_log("Hub.OnlineSelfMailSent", SESSION_EVENT_SECONDS):
                first.send_if_running("hub.online.listmail")
            else:
                problems.append("the server did not store the gold mail")
        for client in (first, second):
            client.wait(SESSION_SCENARIO_SECONDS)
        server.stop()
    return _finish(server, [first, second], problems, "friend request -> accept -> list, gold trade settled, equipment trade settled with its state (bound and borrowed refused), short trade refused, no unexpected errors or warnings")


def _run_lobby(argument: argparse.Namespace) -> int:
    problems: list[str] = []
    with MultiProcessSession("online-service-session", argument.preset, "OnlineLocalRun/lobby", budget_seconds=_LOBBY_ITEM.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        started = _start_server(group, list_exe[0], argument.server_config, extra_accounts=_LOBBY_ACCOUNTS)
        if started is None:
            return int(ExitCode.FAILURE)
        server, service_port = started
        variables = {"gv_onlineServerAddress": f"127.0.0.1:{service_port}"}
        # 멤버 번호(방장 0, 투표자 1, 대상 2)는 들어온 차례다 — 앞 사람이 로비에 든 것을 보고 다음을 띄운다.
        list_client: list[ChildProcess] = []
        for index, scenario in enumerate(_LOBBY_SCENARIOS):
            client = group.start_scenario(f"client{index + 1}", list_exe[1], scenario, variables)
            list_client.append(client)
            if index + 1 < len(_LOBBY_SCENARIOS) and not client.wait_for_log(_LOBBY_ENTERED_ID, SESSION_SCENARIO_SECONDS):
                problems.append(f"{client.name} never entered the lobby")
                break
        if not problems:
            for client in list_client[1:]:
                client.wait(SESSION_SCENARIO_SECONDS)
            list_client[0].send_if_running("hub.online.lobby leave")  # 재입장 거절을 본 뒤에야 방장이 로비를 닫는다
        list_client[0].wait(SESSION_SCENARIO_SECONDS)
        server.stop()
    return _finish(server, list_client, problems, "lobby create -> join -> vote kick -> owner kick -> rejoin refused with the reason shown, no unexpected errors or warnings")


def _run_appeal(argument: argparse.Namespace) -> int:
    problems: list[str] = []
    with MultiProcessSession("online-service-session", argument.preset, "OnlineLocalRun/appeal", budget_seconds=_APPEAL_ITEM.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        # 한 주소에서 로그인 · 재접속 · 조회 · 신청 넷을 몇 초에 보낸다. 운영 창(버스트의 절반)을 넘으므로 이 실행의 사본만 올린다.
        started = _start_server(group, list_exe[0], argument.server_config, extra_accounts=(_APPEAL_ACCOUNT,), request_burst=40)
        if started is None:
            return int(ExitCode.FAILURE)
        server, service_port = started
        client = group.start_scenario("client", list_exe[1], _APPEAL_SCENARIO, {"gv_onlineServerAddress": f"127.0.0.1:{service_port}"})
        # 정지는 로그인한 뒤에 건다(그때는 시드 계정이 확실히 있다). 저장된 것을 보고 다시 접속시키면 자동 재접속이 거절된다.
        if client.wait_for_log("Hub.OnlineLoggedIn", SESSION_SCENARIO_SECONDS):
            server.send_if_running(f"hub.online.suspend {_APPEAL_ACCOUNT}")
            if server.wait_for_log("Hub.OnlineSuspended", SESSION_EVENT_SECONDS):
                client.send_if_running("online.connect")
            else:
                problems.append("the server did not store the suspension")
        client.wait(SESSION_SCENARIO_SECONDS)
        server.stop()
    return _finish(server, [client], problems, "login -> suspended -> resume refused -> sanction read -> appeals up to the cap, no unexpected errors or warnings")


def _run_room(argument: argparse.Namespace) -> int:
    problems: list[str] = []
    with MultiProcessSession("online-service-session", argument.preset, "OnlineLocalRun/room", budget_seconds=_ROOM_ITEM.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        started = _start_server(group, list_exe[0], argument.server_config, app_run.variable("gv_firstMinigame", MATCH_MINIGAME))
        if started is None:
            return int(ExitCode.FAILURE)
        server, service_port = started
        client = group.start_scenario("client", list_exe[1], _ROOM_SCENARIO, {"gv_onlineServerAddress": f"127.0.0.1:{service_port}"})
        client.wait(SESSION_SCENARIO_SECONDS)
        server.stop()
    if server.count_log("Shooter.RoomRuleApplied") == 0:
        problems.append("the match server did not apply the room settings of the lobby")
    if server.count_log("Shooter.MatchScoreReported") != 0:
        problems.append("the match server ranked the score of a room that changed the rules")
    return _finish(server, [client], problems, "room draft -> lobby -> match server applies the room rules with no unexpected errors or warnings")


def _run_channels(argument: argparse.Namespace) -> int:
    with MultiProcessSession("online-service-session", argument.preset, "OnlineLocalRun/channels", budget_seconds=_CHANNEL_ITEM.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        started = _start_server(group, list_exe[0], argument.server_config)
        if started is None:
            return int(ExitCode.FAILURE)
        server, service_port = started
        client = group.start_scenario("client", list_exe[1], _CHANNEL_SCENARIO, {"gv_onlineServerAddress": f"127.0.0.1:{service_port}"})
        client.wait(SESSION_SCENARIO_SECONDS)
        server.stop()
    return _finish(server, [client], [], "channel list -> move -> condition refused -> unknown refused -> leave, no unexpected errors or warnings")


def _run_channel_kick(argument: argparse.Namespace) -> int:
    problems: list[str] = []
    with MultiProcessSession("online-service-session", argument.preset, "OnlineLocalRun/channelkick", budget_seconds=_CHANNEL_KICK_ITEM.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        started = _start_server(group, list_exe[0], argument.server_config, extra_accounts=_CHANNEL_ACCOUNTS)
        if started is None:
            return int(ExitCode.FAILURE)
        server, service_port = started
        variables = {"gv_onlineServerAddress": f"127.0.0.1:{service_port}"}
        list_client = [group.start_scenario(f"client{index + 1}", list_exe[1], scenario, variables)
                       for index, scenario in enumerate(_CHANNEL_KICK_SCENARIOS)]
        # 둘이 채널에 앉은 것을 서버 로그로 본 뒤에 운영자를 지정하고, 저장된 것을 본 뒤에 추방을 넣는다.
        if server.wait_for_log("ServerDirectory.ChannelMoved", SESSION_SCENARIO_SECONDS, count=2):
            server.send_if_running(f"hub.online.channeloperator {_CHANNEL_ACCOUNTS[0]} 1 {_CHANNEL_ACCOUNTS[1]}")
            stored = server.wait_for_log("Hub.OnlineChannelOperator", SESSION_EVENT_SECONDS)
            found = re.search(r"target id ([0-9a-f]{16})", server.text()) if stored else None
            if found:
                list_client[0].send_if_running(f"hub.online.channel kick {found.group(1)}")
            else:
                problems.append("the server did not store the channel operator")
        else:
            problems.append("both players did not enter the channel")
        for client in list_client:
            client.wait(SESSION_SCENARIO_SECONDS)
        server.stop()
    return _finish(server, list_client, problems, "channel operator assigned -> kick -> rejoin refused, no unexpected errors or warnings")


def _relay_raid_scores(server: ChildProcess, list_client: list[ChildProcess]) -> list[str]:
    # 둘째는 두 쪽이 서로를 본 뒤에 나온다 — 먼저 나오면 첫 사람이 볼 몸이 없다.
    if not all(client.wait_for_log("Automation.Record", SESSION_SCENARIO_SECONDS) for client in list_client):
        return ["the two players did not both see each other in the raid instance"]
    list_client[1].send_if_running("minigame.quit")
    # 두 사람의 점수가 저장된 뒤라야 순위표에 둘이 있다.
    if not server.wait_for_log("Leaderboard.ServerScoreStored", SESSION_SCENARIO_SECONDS, count=2, while_running=list_client[0]):
        return ["the raid server did not store both scores"]
    list_client[0].send_if_running("hub.online.topkills raid_kills")
    return []


def _relay_raid_fight(server: ChildProcess, list_client: list[ChildProcess]) -> list[str]:
    """두 사람이 같은 값을 본 것(시나리오의 `<Record>` 줄)을 확인하고 다음 사건을 서버에 넣는다 — 가득 찬 보스 → 보스를 깎는다 → 졸개를 세운다(첫 사람이 이때부터 쏜다)."""
    steps = (("cheat.shooter.god", f"combat.hit {_RAID_BOSS} Body {_RAID_BOSS_HIT}"), (f"shooter.spawn ShooterGameMode {_RAID_ADD} 0 4",))
    for count, lines in enumerate(steps, 1):
        if not all(client.wait_for_log("Automation.Record", SESSION_SCENARIO_SECONDS, count) for client in list_client):
            return [f"the two players did not both reach raid step {count}"]
        for line in lines:
            server.send_if_running(line)
    return []


def _run_raid(argument: argparse.Namespace) -> int:
    return _run_raid_pair(argument, _RAID_ITEM, _RAID_SCENARIOS, (), _relay_raid_scores,
                          "two channels -> one raid instance -> back to their channels -> one leaderboard, no unexpected errors or warnings")


def _run_raid_coop(argument: argparse.Namespace) -> int:
    # 감독의 적을 끈다 — 보스와 실행기가 세운 졸개뿐이라 이름과 수가 정해진다.
    return _run_raid_pair(argument, _RAID_COOP_ITEM, _RAID_COOP_SCENARIOS, (app_run.variable("gv_shooterNoEnemies", 1),), _relay_raid_fight,
                          "two players see the same boss health -> the enemies one of them kills are gone for both, no unexpected errors or warnings")


def _run_raid_pair(argument: argparse.Namespace, item: CtestItem, scenarios: tuple[str, ...], server_arguments: tuple[str, ...],
                   relay: Callable[[ChildProcess, list[ChildProcess]], list[str]], ok_message: str) -> int:
    """전용 레이드 서버 하나와 두 클라이언트를 돌린다. @p relay 가 프로세스 사이의 사건을 잇고 문제를 돌려준다."""
    with MultiProcessSession("online-service-session", argument.preset, f"OnlineLocalRun/{argument.mode}", budget_seconds=item.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        started = _start_server(group, list_exe[0], argument.server_config, app_run.variable("gv_firstMinigame", _RAID_MINIGAME), *server_arguments, server_kind=_RAID_SERVER_KIND)
        if started is None:
            return int(ExitCode.FAILURE)
        server, service_port = started
        variables = {"gv_onlineServerAddress": f"127.0.0.1:{service_port}"}
        list_client = [group.start_scenario(f"client{index + 1}", list_exe[1], scenario, variables) for index, scenario in enumerate(scenarios)]
        problems = relay(server, list_client)
        for client in list_client:
            client.wait(SESSION_SCENARIO_SECONDS)
        server.stop()
    return _finish(server, list_client, problems, ok_message)


def _run_stranger_road(argument: argparse.Namespace) -> int:
    problems: list[str] = []
    with MultiProcessSession("online-service-session", argument.preset, "OnlineLocalRun/stranger_road", budget_seconds=_STRANGER_ITEM.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        started = _start_server(group, list_exe[0], argument.server_config, app_run.variable("gv_firstMinigame", _STRANGER_MINIGAME), server_kind=_STRANGER_SERVER_KIND)
        if started is None:
            return int(ExitCode.FAILURE)
        server, service_port = started
        variables = {"gv_onlineServerAddress": f"127.0.0.1:{service_port}"}
        list_client = [group.start_scenario(f"client{index + 1}", list_exe[1], scenario, variables) for index, scenario in enumerate(_STRANGER_SCENARIOS)]
        for client in list_client:
            client.wait(SESSION_SCENARIO_SECONDS)
        server.stop()
    return _finish(server, list_client, problems, "two strangers matched -> paired by the server -> shared energy and pings -> unpaired when one leaves, no unexpected errors or warnings")


def _run_world_boss(argument: argparse.Namespace) -> int:
    problems: list[str] = []
    with MultiProcessSession("online-service-session", argument.preset, "OnlineLocalRun/world_boss", budget_seconds=_WORLD_BOSS_ITEM.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        started = _start_server(group, list_exe[0], argument.server_config)
        if started is None:
            return int(ExitCode.FAILURE)
        server, service_port = started
        client = group.start_scenario("client", list_exe[1], _WORLD_BOSS_SCENARIO, {"gv_onlineServerAddress": f"127.0.0.1:{service_port}"})
        # 닫힌 동안의 거절을 본 뒤에 연다.
        if client.wait_for_log("Hub.OnlineQueueClosed", SESSION_SCENARIO_SECONDS):
            server.send_if_running("liveops.openevent channel_bonus 30")
            server.send_if_running("liveops.openevent world_boss 30")
        else:
            problems.append("the closed world boss queue was not refused")
        client.wait(SESSION_SCENARIO_SECONDS)
        server.stop()
    return _finish(server, [client], problems, "closed schedule refused -> events opened -> queue accepted and channel experience doubled, no unexpected errors or warnings")


def _run_two(argument: argparse.Namespace, item: CtestItem, drive: Callable[[ChildProcess, ChildProcess, ChildProcess], str], ok_message: str, second_after_log: str = "",
             server_config: str = "", edit_kits: Callable[[dict], None] | None = None) -> int:
    """시드 계정 둘의 클라이언트를 서버 하나에 붙여 @p item 의 시나리오 둘을 돌린다. @p drive(서버, 첫째, 둘째)는 서로 볼 수 없는 자리를 로그로 잇고 문제(없으면 빈 글)를 돌려준다. @p second_after_log 를 주면 첫째가 그 로그를 남긴 뒤에 둘째를 띄운다. @p server_config 를 주면 인자의 설정 대신 그것을 쓴다. @p edit_kits 는 키트 설정 사본을 고친다."""
    problems: list[str] = []
    mode = item.arguments[1]
    with MultiProcessSession("online-service-session", argument.preset, f"OnlineLocalRun/{mode}", budget_seconds=item.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        started = _start_server(group, list_exe[0], server_config or argument.server_config, edit_kits=edit_kits)
        if started is None:
            return int(ExitCode.FAILURE)
        server, service_port = started
        variables = {"gv_onlineServerAddress": f"127.0.0.1:{service_port}"}
        list_client = [group.start_scenario("client1", list_exe[1], item.scenarios[0], variables)]
        if second_after_log and not list_client[0].wait_for_log(second_after_log, SESSION_SCENARIO_SECONDS):
            problems.append(f"the first client never logged {second_after_log}")
        else:
            list_client.append(group.start_scenario("client2", list_exe[1], item.scenarios[1], variables))
            problem = drive(server, *list_client)
            if problem:
                problems.append(problem)
        for client in list_client:
            client.wait(SESSION_SCENARIO_SECONDS)
        server.stop()
    return _finish(server, list_client, problems, ok_message)


_ADMIN_TOKEN_ENVIRONMENT = "SW_ADMIN_CHANNEL_TOKEN"   # `ServerConfig::_adminChannelTokenEnvironment` 의 기본값
_NEXT_STEP_LINE = "hub.online.servicestatus"   # 상대의 일이 끝났다는 신호 — 시나리오는 그 답의 로그(`Hub.OnlineServiceStatus`)를 기다린다


def _allow_fast_chat(kits: dict) -> None:
    """말하기 창(버스트의 절반)을 넓힌다. 짝은 몇 초에 여섯 마디를 하므로 운영 창(2 마디 / 2 초)에 걸린다."""
    kits["chat"][ScriptMember.ChatKitConfig._spam][ScriptMember.ChatSpamConfig._burstCount] = 40


def _drive_chat(server: ChildProcess, first: ChildProcess, second: ChildProcess) -> str:
    # 첫째의 답: 들어가기 · hello · unseen · welcome. 셋째(unseen)를 본 뒤에야 둘째가 막음을 푼다.
    if not first.wait_for_log("Hub.ChatStepAnswered", SESSION_SCENARIO_SECONDS, count=3):
        return "the first player did not talk while blocked"
    second.send_if_running(_NEXT_STEP_LINE)
    if not first.wait_for_log("Hub.ChatStepAnswered", SESSION_SCENARIO_SECONDS, count=4):
        return "the first player did not talk after the unblock"
    server.send_if_running("hub.online.channeloperator hub_dev 1 hub_dev2")
    stored = server.wait_for_log("Hub.OnlineChannelOperator", SESSION_EVENT_SECONDS)
    found = re.search(r"target id ([0-9a-f]{16})", server.text()) if stored else None
    if not found:
        return "the server did not store the channel operator"
    first.send_if_running(f"hub.online.channel mute {found.group(1)} 60")
    first.send_if_running(_NEXT_STEP_LINE)
    return ""


def _drive_friends(server: ChildProcess, first: ChildProcess, second: ChildProcess) -> str:
    if not first.wait_for_log("Hub.PeerLinks", SESSION_SCENARIO_SECONDS):
        return "the first player did not block the second"
    second.send_if_running("hub.online.friend request hub_dev")
    if not second.wait_for_log("Hub.FriendRequested", SESSION_EVENT_SECONDS):
        return "the friend request to the player who blocked was not answered"
    first.send_if_running(_NEXT_STEP_LINE)
    return ""


def _drive_duplicate_login(server: ChildProcess, first: ChildProcess, second: ChildProcess) -> str:
    if not first.wait_for_log("Hub.OnlineServiceStatus", SESSION_SCENARIO_SECONDS):
        return "the first player was not pushed out by the second login"
    second.send_if_running(_NEXT_STEP_LINE)   # 밀려난 쪽이 다시 붙은 뒤에도 나중 로그인이 살아 있는지 본다
    return ""


def _drive_channel_queue(server: ChildProcess, first: ChildProcess, second: ChildProcess) -> str:
    if not second.wait_for_log("Hub.OnlineServiceStatus", SESSION_SCENARIO_SECONDS):
        return "the second player was not queued for the full channel"
    first.send_if_running(_NEXT_STEP_LINE)
    return ""


def _run_duplicate_login(argument: argparse.Namespace) -> int:
    return _run_two(argument, _DUPLICATE_LOGIN_ITEM, _drive_duplicate_login, "same account logs in twice -> the first session is revoked with its reason, no unexpected errors or warnings",
                    second_after_log="Hub.OnlineLoggedIn")


def _run_resume(argument: argparse.Namespace) -> int:
    problems: list[str] = []
    with MultiProcessSession("online-service-session", argument.preset, "OnlineLocalRun/resume", budget_seconds=_RESUME_ITEM.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        started = _start_server(group, list_exe[0], argument.server_config)
        if started is None:
            return int(ExitCode.FAILURE)
        server, service_port = started
        client = group.start_scenario("client", list_exe[1], _RESUME_SCENARIO, {"gv_onlineServerAddress": f"127.0.0.1:{service_port}"})
        # 금화 우편은 접속한 계정에게만 간다 — 로그인한 뒤, 그리고 토큰으로 돌아온 뒤에 하나씩 보낸다.
        for count, (client_log, amount) in enumerate((("Hub.OnlineLoggedIn", 50), ("Hub.OnlineServiceStatus", 25)), start=1):
            if not client.wait_for_log(client_log, SESSION_SCENARIO_SECONDS):
                problems.append(f"the client never logged {client_log}")
                break
            server.send_if_running(f"hub.online.sendmail {amount} hub_dev")
            if not server.wait_for_log("Hub.OnlineSelfMailSent", SESSION_EVENT_SECONDS, count=count):
                problems.append(f"the server did not store gold mail {count}")
                break
            client.send_if_running("hub.online.listmail")
        client.wait(SESSION_SCENARIO_SECONDS)
        server.stop()
    return _finish(server, [client], problems, "login -> disconnect -> reconnect -> resumed by token with the same wallet, no unexpected errors or warnings")


def _run_channel_queue(argument: argparse.Namespace) -> int:
    return _run_two(argument, _CHANNEL_QUEUE_ITEM, _drive_channel_queue, "full channel -> queued -> seat freed -> moved by the server, no unexpected errors or warnings",
                    second_after_log="Hub.OnlineServiceStatus", server_config=_DEV_SERVER_CONFIG)


def _run_maintenance(argument: argparse.Namespace) -> int:
    problems: list[str] = []
    with MultiProcessSession("online-service-session", argument.preset, "OnlineLocalRun/maintenance", budget_seconds=_MAINTENANCE_ITEM.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        started = _start_server(group, list_exe[0], argument.server_config)
        if started is None:
            return int(ExitCode.FAILURE)
        server, service_port = started
        client = group.start_scenario("client", list_exe[1], _MAINTENANCE_SCENARIO, {"gv_onlineServerAddress": f"127.0.0.1:{service_port}"})
        # 클라이언트의 걸음(서비스 상태를 물은 수)마다 서버 콘솔에 넣는 명령
        steps = (("liveops.announce Maintenance", "liveops.maintenance on channel-1 10"), ("liveops.maintenance on all 10",),
                 ("liveops.maintenance off all", "liveops.maintenance off channel-1", "liveops.announce off"))
        for index, lines in enumerate(steps, start=1):
            if not client.wait_for_log("Hub.OnlineServiceStatus", SESSION_SCENARIO_SECONDS, count=index):
                problems.append(f"the client did not reach maintenance step {index}")
                break
            for line in lines:
                server.send_if_running(line)
        client.wait(SESSION_SCENARIO_SECONDS)
        server.stop()
    return _finish(server, [client], problems, "announcement and maintenance pushed -> channel emptied -> entry refused -> reopened, no unexpected errors or warnings")


def _request_admin_channel(port: int, token: str, command: str) -> str:
    """서버 관리 채널(`ServerAdminChannel`, 루프백)에 한 줄을 보내고 답의 첫 줄을 돌려준다. 닿지 못하면 빈 글이다."""
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=SESSION_EVENT_SECONDS) as channel:
            channel.sendall(f"{token} {command}\n".encode("utf-8"))
            return channel.makefile("r", encoding="utf-8").readline().strip()
    except OSError:
        return ""


def _run_server_exit(argument: argparse.Namespace) -> int:
    problems: list[str] = []
    field = ScriptMember.ServerConfig
    admin_port, token = free_port(socket.SOCK_STREAM), secrets.token_hex(16)   # 토큰은 이 실행의 환경 변수에만 있다
    with MultiProcessSession("online-service-session", argument.preset, "OnlineLocalRun/drain", budget_seconds=_SERVER_EXIT_ITEM.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        started = _start_server(group, list_exe[0], argument.server_config, app_run.variable("gv_firstMinigame", MATCH_MINIGAME),
                                server_fields={field._adminChannelPort: admin_port, field._drainWait: _SERVER_EXIT_WAIT_SECONDS}, environment={_ADMIN_TOKEN_ENVIRONMENT: token})
        if started is None:
            return int(ExitCode.FAILURE)
        server, service_port = started
        client = group.start_scenario("client", list_exe[1], _SERVER_EXIT_SCENARIO, {"gv_onlineServerAddress": f"127.0.0.1:{service_port}"})
        if client.wait_for_log("Hub.OnlineServiceStatus", SESSION_SCENARIO_SECONDS):
            server.stop_requested = True   # 이제부터 서버가 스스로 끝나는 것은 뜻밖이 아니다
            reply = _request_admin_channel(admin_port, token, "shutdown")
            if not reply.startswith("OK"):
                problems.append(f"the admin channel did not accept the shutdown ({reply or 'no answer'})")
        else:
            problems.append("the client never entered the match")
        client.wait(SESSION_SCENARIO_SECONDS)
        if not server.wait(_SERVER_EXIT_LEAVE_SECONDS):
            problems.append(f"the server was still running {_SERVER_EXIT_LEAVE_SECONDS} seconds after the last player left")
    problems += [f"the server log has no '{log_id}' line" for log_id in ("Server.DrainingWaitingUpConnections", "Leaderboard.ServerScoreStored", "Server.DedicatedServerShutdownComplete")
                 if server.count_log(log_id) == 0]
    return _finish(server, [client], problems, "shutdown requested on the admin channel -> player told -> match finished and scored -> server left before its deadline, no unexpected errors or warnings")


def _run_admin_live(argument: argparse.Namespace) -> int:
    problems: list[str] = []
    account_field, seed_field = ScriptMember.AccountKitConfig, ScriptMember.AccountSeedEntry
    admin_field, admin_seed_field = ScriptMember.AdminKitConfig, ScriptMember.AdminSeedEntry
    password, admin_port = secrets.token_hex(16), free_port(socket.SOCK_STREAM)

    def seed_admin(kits: dict) -> None:
        _allow_fast_chat(kits)
        kits["account"][account_field._listSeedTestAccount].extend({seed_field._loginName: name, seed_field._password: password, seed_field._accountID: account_id}
                                                                   for name, account_id in ((_ADMIN_ACCOUNT, _ADMIN_ACCOUNT_ID), (_ADMIN_TARGET_ACCOUNT, _ADMIN_TARGET_ID)))
        kits["admin"][admin_field._listSeedAdmin] = [{admin_seed_field._accountID: _ADMIN_ACCOUNT_ID, admin_seed_field._role: "Super"}]

    with MultiProcessSession("online-service-session", argument.preset, "OnlineLocalRun/admin_live", budget_seconds=_ADMIN_ITEM.session_seconds, frame_barrier=True) as group:
        list_exe = group.require("Server", "App")
        if list_exe is None:
            return int(ExitCode.USAGE_ERROR)
        started = _start_server(group, list_exe[0], argument.server_config, server_fields={ScriptMember.ServerConfig._adminServicePort: admin_port}, edit_kits=seed_admin)
        if started is None:
            return int(ExitCode.FAILURE)
        server, service_port = started
        variables = {"gv_onlineServerAddress": f"127.0.0.1:{service_port}"}
        # 처리할 신고 하나는 채팅 짝이 남긴다. 고칠 이벤트 하나는 서버 콘솔이 연다.
        list_client = [group.start_scenario("client1", list_exe[1], _CHAT_SCENARIOS[0], variables)]
        if list_client[0].wait_for_log("Hub.ChatStepAnswered", SESSION_SCENARIO_SECONDS):
            list_client.append(group.start_scenario("client2", list_exe[1], _CHAT_SCENARIOS[1], variables))
            problem = _drive_chat(server, *list_client)
            if problem:
                problems.append(problem)
        else:
            problems.append("the first chat client never talked")
        for client in list_client:
            client.wait(SESSION_SCENARIO_SECONDS)
        server.send_if_running("liveops.openevent channel_bonus 30")
        editor = group.start_scenario("editor", list_exe[1], _ADMIN_SCENARIO, arguments=(app_run.flag("EnableEditor"),))
        list_client.append(editor)
        if editor.wait_for_log("Admin.PanelOpened", SESSION_SCENARIO_SECONDS):
            editor.send_if_running(f"admin.connect 127.0.0.1:{admin_port} {_ADMIN_ACCOUNT} {password}")
        else:
            problems.append("the editor never opened the GM tool")
        editor.wait(SESSION_SCENARIO_SECONDS)
        server.stop()
    return _finish(server, list_client, problems, "GM login -> grant -> rollback -> channel operator -> maintenance -> announcement -> live event -> report, no unexpected errors or warnings")


def _run_chat(argument: argparse.Namespace) -> int:
    return _run_two(argument, _CHAT_ITEM, _drive_chat, "talk -> whisper -> history -> report -> block hides -> unblock -> channel mute, no unexpected errors or warnings", second_after_log="Hub.ChatStepAnswered", edit_kits=_allow_fast_chat)


def _run_friends(argument: argparse.Namespace) -> int:
    return _run_two(argument, _FRIENDS_ITEM, _drive_friends, "presence seen both ways -> friend removed -> blocked request hidden, no unexpected errors or warnings")


def _run_party(argument: argparse.Namespace) -> int:
    return _run_two(argument, _PARTY_ITEM, lambda server, first, second: "", "party invite -> accept -> queue as a party -> leave the queue -> kick, no unexpected errors or warnings")


class OnlineServiceSessionCommand(Command):
    name = "online-service-session"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("mode", choices=("run", "external_store", "people", "chat", "friends", "party", "duplicate_login", "resume", "channel_queue", "maintenance", "drain", "lobby", "appeal", "room", "channels", "channelkick", "raid", "raid_coop", "stranger_road", "world_boss", "admin_live"),
                            help="run: 로그인 → 우편 목록 → 매칭 → 순위표, external_store: run 을 SQLite 파일 · RESP 캐시 위에서, people: 클라이언트 둘의 친구 · 거래, chat: 채팅 · 막기 · 채팅 금지, friends: 친구 지우기 · 막기 · 활동 문구, party: 파티로 줄 서기, duplicate_login: 같은 계정의 두 번째 로그인, resume: 토큰 재접속, channel_queue: 찬 채널의 대기열, maintenance: 점검 · 공지, drain: 접속자를 기다리는 서버 종료, lobby: 클라이언트 셋의 로비 추방, appeal: 정지 계정의 이의 신청, room: 방 설정으로 방을 만들어 매치 서버가 적용, channels: 게임 채널 목록 · 이동 · 거절, channelkick: 채널 운영자의 추방, raid: 다른 채널의 둘이 전용 레이드 인스턴스에 다녀온다, raid_coop: 레이드의 둘이 같은 보스 체력 · 같은 적을 본다, stranger_road: 낯선 두 사람을 서버가 짝지어 동행, world_boss: 월드 보스 · 채널 경험치 일정의 닫힘 · 열림, admin_live: 에디터의 GM 도구를 서버에 붙인다")
        parser.add_argument("--server-config", default=HUB_SERVER_CONFIG, help="서버 설정(옆 .online.json 과 함께) — 저장소 · 키트 · 제공자를 고른다(people 은 시드 계정 둘이 있어야 한다)")
        parser.add_argument("--preset", default=DEFAULT_PRESET, help="빌드 프리셋(build/<프리셋>/Bin 의 Server · App 을 쓴다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        run_mode = {"run": _run, "external_store": _run_external_store, "people": _run_people, "chat": _run_chat, "friends": _run_friends, "party": _run_party, "duplicate_login": _run_duplicate_login, "resume": _run_resume, "channel_queue": _run_channel_queue, "maintenance": _run_maintenance, "drain": _run_server_exit, "lobby": _run_lobby, "appeal": _run_appeal, "room": _run_room, "channels": _run_channels,
                    "channelkick": _run_channel_kick, "raid": _run_raid, "raid_coop": _run_raid_coop, "stranger_road": _run_stranger_road, "world_boss": _run_world_boss, "admin_live": _run_admin_live}
        return run_mode[args.mode](args)
