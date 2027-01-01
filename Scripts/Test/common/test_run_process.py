"""
Scripts/Test/common/test_run_process.py

프로세스 · 바깥 도구 입구 검사 — 자식 프로세스 띄우기(`run_process.py`), App 실행 인자 · 로그 읽기(`app_run.py`), git 입구(`git.py`), 도구 받기(`tool_download.py`).

실행: python -X utf8 Scripts/Test/common/test_run_process.py (CTest `Scripts.RunProcess`).
"""

from __future__ import annotations

import hashlib
import io
import os
import socket
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import unittest
import zipfile
from email.message import Message
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

import common  # noqa: E402
from common import app_run, run_process as run_process_module, tool_download  # noqa: E402
from common.app_run import (AppArgumentError, MAX_REQUEST_BODY_BYTES, expand_response_files, flag, make_stage_run_command, option, parse_argument_lines,
                            read_argument_table, read_chain_stages, read_dash, read_global_variable_names, read_json_object, read_request_body,
                            read_shipping_rejected_arguments, read_stage_report, read_value, replace_value, pack_response_file, variable, without)  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.git import (checkout_pin_commit, list_changed_files, list_tracked_files, list_tree_changes, make_hook_environment, move_tracked_file, read_head_commit,
                        require_commit_sha, run_git_or_raise, search_tracked_files)  # noqa: E402
from common.host_platform import is_windows_host  # noqa: E402
from common.key_tables import CookContractConfig  # noqa: E402
from common.project_constants import KEY_NUMPY_WHEEL_SHA256, MINIMUM_PYTHON_VERSION  # noqa: E402
from common.run_process import flat_map_in_interpreters, map_in_threads, run_until_non_zero, spawn_process  # noqa: E402
from common.tool_download import (archive_member_target, download_url, ensure_cached_download, extract_archive_safe, find_pinned_wheel, load_search_paths, require_sha256)  # noqa: E402


# ------------------------------------------------------------------------------
# 프로세스 띄우기 · 나란히 돌리기(`common/run_process.py`)의 회귀 검사.
# ------------------------------------------------------------------------------
# run_process 의 회귀 검사: 줄마다 부르는 함수(`on_line`)가 예외로 나가면 자식 트리를 끝낸 뒤 예외를 그대로 낸다.
class FakeProcess:
    """줄 둘을 내고 기다리면 끝나지 않는 자식(끝내기를 받았는지만 적는다)."""

    def __init__(self) -> None:
        self.stdout = io.BytesIO(b"first\nsecond\n")
        self.returncode: int | None = None
        self.killed = False

    def __enter__(self) -> "FakeProcess":
        return self

    def __exit__(self, *_: object) -> None:
        if not self.killed:
            raise AssertionError("트리를 끝내지 않고 Popen.__exit__ 의 wait 에 들어갔다(실제 자식이면 여기서 멈춘다)")

    def wait(self) -> int:
        self.returncode = 0
        return 0


class MemoryLimitTest(unittest.TestCase):
    @unittest.skipUnless(is_windows_host(), "Linux 는 cgroup 을 밖에서 건다")
    def test_child_inherits_the_commit_limit(self) -> None:
        """상한을 건 프로세스가 띄운 자식에서 상한보다 큰 할당은 실패하고 작은 할당은 된다."""
        child = "import sys\nfor size in (50, 900):\n    try:\n        bytearray(size << 20); print(size)\n    except MemoryError:\n        print('over')"
        scripts_dir = str(Path(__file__).resolve().parents[3] / "Scripts")
        parent = f"import subprocess, sys\nsys.path.insert(0, {scripts_dir!r})\nfrom common.host_platform import limit_process_memory\n" \
                 f"limit_process_memory(400 << 20)\nsubprocess.run([sys.executable, '-c', {child!r}], check=True)"
        result = run_process_module.run_process([sys.executable, "-X", "utf8", "-c", parent], timeout_seconds=60)
        self.assertEqual((result.return_code, result.stdout.split()), (0, ["50", "over"]), result.stderr)


class RunProcessTest(unittest.TestCase):
    def test_on_line_exception_kills_the_tree_before_leaving(self) -> None:
        process = FakeProcess()

        def kill(target: FakeProcess) -> None:
            target.killed = True

        def on_line(line: str) -> None:
            raise RuntimeError(f"줄 처리 실패: {line}")

        with tempfile.TemporaryDirectory() as folder, \
                mock.patch.object(run_process_module, "spawn_process", return_value=process), \
                mock.patch.object(run_process_module, "kill_process_tree", side_effect=kill) as kill_tree:
            with self.assertRaisesRegex(RuntimeError, "first"):
                run_process_module.run_process(["child"], log=Path(folder) / "child.log", on_line=on_line)
        kill_tree.assert_called_once_with(process)


# parallel 의 회귀 검사: 스레드 풀 결과는 입력 차례, 예외는 그대로, 0 아닌 첫 결과는 입력 차례로 고른다.
def _fail_on_two(item: int) -> int:
    if item == 2:
        raise ValueError(item)
    return item


class ParallelTest(unittest.TestCase):
    def test_threads_keep_input_order(self) -> None:
        # 앞 항목이 늦게 끝나도 결과는 입력 차례다
        self.assertEqual(list(map_in_threads(lambda item: (time.sleep(0.05 * (3 - item)), item)[1], range(4), 4)), [0, 1, 2, 3])
        self.assertEqual(list(map_in_threads(lambda item: item, [], 0)), [])

    def test_thread_exception_reaches_caller(self) -> None:
        with self.assertRaises(ValueError):
            list(map_in_threads(_fail_on_two, range(4), 2))

    def test_first_non_zero_in_input_order(self) -> None:
        self.assertEqual(run_until_non_zero(lambda item: item, [0, 0, 7, 3], worker_count=4), 7)
        self.assertEqual(run_until_non_zero(lambda item: item, [0, 0]), 0)

    def test_small_flat_map_runs_in_process(self) -> None:
        self.assertEqual(flat_map_in_interpreters(lambda item: [item, item], [1, 2]), [1, 1, 2, 2])


# flat_map_in_interpreters 의 회귀 검사 — 풀을 띄울 만큼 많으면 하위 인터프리터에서 돌고 결과 차례를 지킨다.
class InterpreterPoolTest(unittest.TestCase):
    def test_results_keep_item_order(self) -> None:
        result = flat_map_in_interpreters(str.split, [f"{index} x" for index in range(8)], worker_count=2, items_per_worker=1)
        self.assertEqual(result, [part for index in range(8) for part in (str(index), "x")])


# ------------------------------------------------------------------------------
# App 을 띄우고 결과를 읽는 자리(`common/app_run.py`)의 회귀 검사.
# ------------------------------------------------------------------------------
# App 명령줄 인자 만들기(`app_run.py`) 회귀 검사 — 인자 표에 없는 인자 · 값 없는 인자를 거절하고, 체인 명령에서 빼고 읽는다.
class AppArgumentsTest(unittest.TestCase):
    def test_arguments(self) -> None:
        assert read_argument_table()['scenario'] is True and read_argument_table()['unattended'] is False
        rejected = read_shipping_rejected_arguments()
        assert '-test' in rejected and '-EnableEditor' in rejected and '-unattended' not in rejected and '-log-file=x' not in rejected
        assert flag('scenario-keep-going') == '-scenario-keep-going'
        assert option('scenario', 'a,b') == '-scenario=a,b'
        assert 'gv_scenarioWallScale' in read_global_variable_names()
        for bad in (lambda: flag('scenario'), lambda: option('unattended', 1), lambda: flag('no-such-argument'), lambda: variable('gv_noSuchVariable', 1)):
            try:
                bad()
            except AppArgumentError:
                continue
            raise AssertionError('잘못된 인자가 통과했다')
        command = ['App', '-scenario=a,b', '-unattended', '-scenario-backends=all', '-log-file=x']
        assert without(command, 'unattended', 'scenario-backends') == ['App', '-scenario=a,b', '-log-file=x']
        assert read_chain_stages(command) == ['a', 'b']
        unit = ['App', '--test', '--test-source=A/', '-log-file=x']
        assert read_dash(unit, 'test') == '--' and read_dash(['Bot', '-test'], 'test') == '-' and read_dash(['App', '--test-source=A/'], 'test') == '-'
        assert read_value(unit, 'test-source') == 'A/' and read_value(unit, 'test-report') is None
        assert replace_value(unit, 'test-source', 'B/', '--') == ['App', '--test', '-log-file=x', '--test-source=B/'], '두 대시 인자도 빼고 끝에 둔다'

    def test_response_file_has_one_argument_per_line(self) -> None:
        """ctest 의 체인 항목은 시나리오 목록을 `@파일` 로 준다. 펼치지 않으면 체인의 시나리오가 하나도 없는 것으로 읽힌다."""
        with tempfile.TemporaryDirectory() as folder:
            args = Path(folder) / 'Scenario.hub.args'
            args.write_text('-scenario=a,b\r\n\n', encoding='utf-8')
            command = expand_response_files(['App', '-EnableEditor', f'@{args}', '-unattended'])
        assert command == ['App', '-EnableEditor', '-scenario=a,b', '-unattended'], command
        assert read_chain_stages(command) == ['a', 'b']

    def test_long_scenario_list_moves_to_a_response_file(self) -> None:
        """허브 체인의 시나리오 목록(40,000 자)은 Windows 명령줄 한도를 넘어 `regen-goldens hub` 가 앱을 띄우지 못했다. 파일로 옮긴 명령을 펼치면 원래 명령이다."""
        short = ['App', '-scenario=a,b', '-unattended']
        long = ['App', '-scenario=' + ','.join(f'dev/game/automation/stage_{index}.scenario.xml' for index in range(1000)), '-unattended']
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(app_run, 'is_windows_host', return_value=True):
            assert pack_response_file(short, folder) == short
            packed = pack_response_file(long, folder)
            assert sum(map(len, packed)) < 1000 and expand_response_files(packed) == long

    def test_rhi_backend_arguments_are_read(self) -> None:
        """RHI 백엔드 인자는 `SW_RHI_BACKEND_TABLE` 이 펼친다. 쓰는 구성 · 기본값은 그 #define 에서, 철자는 쿠킹 표에서 온다."""
        text = ('SW_REGISTER_ARGUMENT( Unattended, false, "unattended" )\n'
                '#define SW_REGISTER_RHI_BACKEND_ARGUMENT( Backend, ShaderFolder, Argument, CommandLineName, ... ) SW_REGISTER_ARGUMENT( Argument, false, CommandLineName )\n'
                'SW_RHI_BACKEND_TABLE( SW_REGISTER_RHI_BACKEND_ARGUMENT )\n')
        assert parse_argument_lines(text, ['dx12', 'vk']) == (('unattended', False, 'All'), ('dx12', False, 'All'), ('vk', False, 'All'))
        with self.assertRaises(AppArgumentError):
            parse_argument_lines(text.replace('#define SW_REGISTER_RHI_BACKEND_ARGUMENT', '#define SW_OTHER'), ['dx12'])
        for backend in CookContractConfig.load().list_backend:
            assert read_argument_table()[backend.command_line_name] is False, backend.command_line_name
        assert flag(CookContractConfig.load().default_backend.command_line_name).startswith('-')

    def test_layer_tables_are_read_with_their_scope(self) -> None:
        """층 표의 줄은 견본 값 · 범위 · 암시 칸이 뒤에 붙어도 철자와 값 모양을 읽고, 받는 범위는 표가 정한다(개발 표만 배포가 거절한다)."""
        text = ('SW_REGISTER_ARGUMENT( PortraitSize, 256, "portrait-size", 16, 4096 )\n'
                'SW_REGISTER_ARGUMENT( Scenario, "", "scenario", CommandLineOption::RunMode::Unattended )\n'
                'SW_REGISTER_ARGUMENT( CookDLC, "", "cook-dlc", CommandLineOption::TextRule::NonEmpty )\n'
                'SW_REGISTER_ARGUMENT( CookedDir, CommandLineDiskPath{}, "cooked-dir" )\n'
                'SW_REGISTER_ARGUMENT( TestRepeat, 1, "test-repeat", 1, std::numeric_limits<int32>::max() )\n'
                'SW_REGISTER_ARGUMENT( CookAll, false, "cook-all" )\n')
        assert parse_argument_lines(text, [], 'Dev') == (('portrait-size', True, 'Dev'), ('scenario', True, 'Dev'), ('cook-dlc', True, 'Dev'), ('cooked-dir', True, 'Dev'), ('test-repeat', True, 'Dev'), ('cook-all', False, 'Dev'))
        rejected = read_shipping_rejected_arguments()
        assert '-scenario=x' in rejected and '-rhi-validation' in rejected and '-cook-all' in rejected
        assert '-fileserve=x' in rejected, '장치 개발 표(AndroidDev)의 인자도 배포 App 이 거절해야 한다'
        assert '-server-config=x' not in rejected and '-check-config' not in rejected, '서버 표는 서버 실행 파일이 받는다'
        assert read_argument_table()['server-config'] is True and read_argument_table()['check-config'] is False

    def test_stage_run_command_is_the_one_drop_list(self) -> None:
        """체인 명령을 단계 묶음으로 바꾸는 곳은 하나다. 나누기 · 나누기 위치 · 보고 · 로그를 모두 빼고 새로 준다."""
        chain = ['App', '-EnableEditor', '-scenario=a,b,c', '-scenario-keep-going', '-scenario-backends=all', '-scenario-backend-split=all', '-scenario-backend-split-offset=1',
                 '-log-file=L/c.log', '-scenario-report=R/old.json', '-unattended']
        command = make_stage_run_command(chain, ['b'], 'vk', report='R/r.json', log_file='L/b.log')
        assert command == ['App', '-EnableEditor', '-unattended', '-scenario=b', '-scenario-keep-going', '-scenario-backends=vk', '-scenario-report=R/r.json', '-log-file=L/b.log'], command
        split = make_stage_run_command(chain, ['a'], None, keep_split=True)
        assert read_value(split, 'scenario-backend-split') == 'all' and read_value(split, 'scenario-backend-split-offset') == '1' and read_value(split, 'scenario-backends') == 'all', split
        with self.assertRaises(AppArgumentError):
            make_stage_run_command(chain, ['a'], 'vk', keep_split=True)
        every_backend = make_stage_run_command(chain, ['a', 'c'], None)
        assert read_value(every_backend, 'scenario-backends') == 'all' and every_backend.count('-scenario-backends=all') == 1, '백엔드를 주지 않으면 체인의 백엔드 목록 그대로'
        assert read_value(every_backend, 'scenario-backend-split-offset') is None, every_backend
        assert read_value(every_backend, 'log-file') is None and read_value(every_backend, 'scenario') == 'a,c', every_backend
        # 한 몫만 도는 항목(체인을 ctest 항목 둘로 가른 것)의 묶음은 두 몫을 다 돈다 — 값을 그대로 두면 다른 몫의 시나리오가 돌지 않고 통과로 적힌다
        for part in ('every-backend', 'one-backend'):
            part_chain = ['App', '-scenario=a,b', '-scenario-backends=all', f'-scenario-backend-split={part}', '-scenario-backend-slots=2']
            whole = make_stage_run_command(part_chain, ['a', 'b'], None, keep_split=True)
            assert whole == ['App', '-scenario-backends=all', '-scenario-backend-split=independent', '-scenario-backend-slots=2', '-scenario=a,b', '-scenario-keep-going'], whole
            assert read_value(make_stage_run_command(part_chain, ['a'], 'vk'), 'scenario-backend-split') is None


# stage_report 의 회귀 검사: 단계 보고 자리의 파일이 UTF-8 이 아니거나(크래시한 자식이 남긴 조각) 깨진 JSON 이면 보고 없음(None)으로 읽고 트레이스백으로 죽지 않는다.
class StageReportTest(unittest.TestCase):
    def test_unreadable_report_reads_as_missing(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "report.json"
            for data in (b"\xff\xfe{\x00", b'{"name": ', b"[1, 2]"):
                with self.subTest(data=data):
                    path.write_bytes(data)
                    self.assertIsNone(read_json_object(path))
                    self.assertIsNone(read_stage_report(path))
            self.assertIsNone(read_json_object(Path(folder) / "none.json"))
            path.write_text('{"type": "Other"}', encoding="utf-8")
            self.assertEqual(read_json_object(path), {"type": "Other"})


# http_server 의 회귀 검사: 본문 읽기가 `Content-Length` 를 10 진 숫자 · 상한 안으로만 받는다. 음수(`-1` 은 연결이 닫힐 때까지 읽기) · 숫자 아닌 값 · 상한 넘는 값은
# 읽지 않고 400 · 413 을 보낸다.
class FakeHandler:
    """`read_request_body` 가 쓰는 칸만 가진 처리기."""

    def __init__(self, length: str | None, body: bytes = b"") -> None:
        self.headers = Message()
        if length is not None:
            self.headers["Content-Length"] = length
        self.rfile = io.BytesIO(body)
        self.close_connection = False
        self.list_error: list[int] = []

    def send_error(self, code: int) -> None:
        self.list_error.append(code)


class HttpServerTest(unittest.TestCase):
    def test_body_length_is_checked_before_reading(self) -> None:
        self.assertEqual(read_request_body(FakeHandler("3", b"abcdef")), b"abc")
        self.assertEqual(read_request_body(FakeHandler(None, b"abc")), b"")
        for length, code in (("-1", 400), ("1_0", 400), ("x", 400), ("", 400), (str(MAX_REQUEST_BODY_BYTES + 1), 413)):
            with self.subTest(length=length):
                handler = FakeHandler(length, b"abc")
                self.assertIsNone(read_request_body(handler))
                self.assertEqual(handler.list_error, [code])
                self.assertTrue(handler.close_connection)
                self.assertEqual(handler.rfile.tell(), 0)

    def test_caller_sets_the_body_limit(self) -> None:
        self.assertEqual(read_request_body(FakeHandler("3", b"abc"), max_bytes=3), b"abc")
        handler = FakeHandler("4", b"abcd")
        self.assertIsNone(read_request_body(handler, max_bytes=3))
        self.assertEqual(handler.list_error, [413])


# ------------------------------------------------------------------------------
# git 부르기(`common/git.py`)와 환경 변수 떼기(`common/__init__.py`)의 회귀 검사.
# ------------------------------------------------------------------------------
# git 저장소 환경 변수 떼기(`common/__init__.py`) — 떼는 이름이 git 의 `rev-parse --local-env-vars` 와 같고, 커밋 훅 환경은 떼어 둔 값을 되돌린다.
# `common.git` 의 질문 함수(sha · 추적 파일 · 바뀐 파일 · grep · mv)는 임시 저장소에서 본다.
class GitEnvironmentTest(unittest.TestCase):
    def test_names_match_git(self) -> None:
        self.assertEqual(set(run_git_or_raise(["rev-parse", "--local-env-vars"]).split()), set(common.REPOSITORY_ENVIRONMENT_NAMES))

    def test_read_only_git_takes_no_index_lock(self) -> None:
        self.assertEqual(os.environ["GIT_OPTIONAL_LOCKS"], "0")
        self.assertEqual(make_hook_environment()["GIT_OPTIONAL_LOCKS"], "0")

    def test_hook_environment_keeps_removed_names(self) -> None:
        self.assertFalse(any(name in os.environ for name in common.REPOSITORY_ENVIRONMENT_NAMES))
        common.HOOK_GIT_ENVIRONMENT["GIT_INDEX_FILE"] = "x/index"
        try:
            self.assertEqual(make_hook_environment()["GIT_INDEX_FILE"], "x/index")
            self.assertNotIn("GIT_INDEX_FILE", os.environ)
        finally:
            del common.HOOK_GIT_ENVIRONMENT["GIT_INDEX_FILE"]


class GitQueryTest(unittest.TestCase):
    """`common.git` 의 질문 함수 — 한글 경로가 따옴표 없이 나오고, 맞는 줄 없는 grep 은 빈 글이다."""

    def test_queries_on_a_scratch_repository(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            run_fixture_git(root, "init", "-q")
            write_fixture_file(root / "가.txt", "a\n")
            run_fixture_git(root, "add", "-A")
            run_fixture_git(root, "commit", "-q", "-m", "a")
            first = read_head_commit(root)
            self.assertEqual(list_tracked_files(root), ["가.txt"])
            self.assertEqual(search_tracked_files(root, "-l", "없는글"), "")
            move_tracked_file(root, "가.txt", "새/나.txt")
            run_fixture_git(root, "commit", "-q", "-m", "b")
            self.assertEqual(sorted(list_changed_files(root, first, "HEAD")), ["가.txt", "새/나.txt"])
            self.assertEqual(list_changed_files(root, first, "HEAD", diff_filter="A"), ["새/나.txt"])
            self.assertEqual(list_tree_changes(root), [])
            write_fixture_file(root / "새/나.txt", "b\n")
            write_fixture_file(root / "notes/new.txt", "c\n")
            self.assertEqual(len(list_tree_changes(root)), 2)   # 고친 파일과 새 파일
            self.assertEqual(list_tree_changes(root, "notes", "없는 폴더"), ["?? notes/"])
            with self.assertRaises(RuntimeError):
                search_tracked_files(root, "--없는-옵션")


# git 고정 커밋(`common/git.py` 의 `require_commit_sha` · `checkout_pin_commit`) 회귀 검사 — 태그 · 빈 값은 받지 않고, 받은 뒤 HEAD 가 고정 커밋이 아니면 멈춘다.
class GitPinTest(unittest.TestCase):
    def test_commit_must_be_a_full_sha(self) -> None:
        self.assertEqual(require_commit_sha("ABCDEF0123456789abcdef0123456789ABCDEF01 ", "Test"), "abcdef0123456789abcdef0123456789abcdef01")
        for value in (None, "", "6.0.13", "main", "abc123", "g" * 40):
            with self.assertRaises(RuntimeError, msg=repr(value)):
                require_commit_sha(value, "Test")

    def test_fetch_by_commit_and_check_head(self) -> None:
        with tempfile.TemporaryDirectory(prefix="swgitpin-") as folder:
            source, clone = Path(folder) / "source", Path(folder) / "clone"
            run_git_or_raise(["init", "-q", str(source)])
            run_git_or_raise(["-C", str(source), "config", "uploadpack.allowReachableSHA1InWant", "true"])
            list_commit = []
            for index in range(2):
                (source / "a.txt").write_text(str(index), encoding="utf-8")
                run_git_or_raise(["-C", str(source), "add", "a.txt"])
                run_fixture_git(source, "commit", "-q", "--no-verify", "-m", str(index))
                list_commit.append(run_git_or_raise(["-C", str(source), "rev-parse", "HEAD"]).strip())

            run_git_or_raise(["init", "-q", str(clone)])
            run_git_or_raise(["-C", str(clone), "remote", "add", "origin", source.as_uri()])
            checkout_pin_commit(clone, list_commit[0], shallow=True)   # 끝 커밋이 아닌 앞 커밋도 sha 로 받는다
            self.assertEqual((clone / "a.txt").read_text(encoding="utf-8"), "0")
            checkout_pin_commit(clone, list_commit[0], shallow=True)   # 이미 맞으면 그대로
            with self.assertRaises(RuntimeError):
                checkout_pin_commit(clone, "0" * 40, shallow=True)   # 원본에 없는 커밋

            run_git_or_raise(["-C", str(clone), "config", "core.autocrlf", "false"])
            (clone / "a.txt").write_bytes(b"line\n")
            run_git_or_raise(["-C", str(clone), "add", "a.txt"])
            run_fixture_git(clone, "commit", "-q", "--no-verify", "-m", "line")
            (clone / "a.txt").write_bytes(b"line\r\n")
            checkout_pin_commit(clone, list_commit[0], shallow=True)   # 줄 끝만 다른 파일은 옮기기를 막지 않는다
            self.assertEqual((clone / "a.txt").read_text(encoding="utf-8"), "0")
            run_git_or_raise(["-C", str(clone), "fetch", "-q", "origin", list_commit[1]])
            (clone / "a.txt").write_bytes(b"edited")
            with self.assertRaises(RuntimeError):
                checkout_pin_commit(clone, list_commit[1], shallow=True)   # 내용이 바뀐 파일은 덮어쓰지 않는다
            self.assertEqual((clone / "a.txt").read_text(encoding="utf-8"), "edited")


# ------------------------------------------------------------------------------
# 도구 내려받기(`common/tool_download.py`)의 회귀 검사.
# ------------------------------------------------------------------------------
# 도구 내려받기(`common/tool_download.py`) 회귀 검사 — 압축 항목이 풀 폴더 밖을 가리키면 풀지 않고 멈추고, 받은 파일의 SHA-256 이 고정 값과 다르면 지우고 멈춘다.
def _can_symlink(folder: Path) -> bool:
    try:
        os.symlink("target", folder / "probe")
    except (OSError, NotImplementedError):
        return False
    (folder / "probe").unlink()
    return True


def _write_tar(path: Path, list_member: list[tuple[str, bytes | None, str | None]]) -> None:
    """(이름, 내용, 링크 대상) — 링크 대상이 있으면 심볼릭 링크, 내용이 None 이면 폴더."""
    with tarfile.open(path, "w:gz") as archive:
        for name, data, link in list_member:
            info = tarfile.TarInfo(name)
            if link is not None:
                info.type, info.linkname = tarfile.SYMTYPE, link
                archive.addfile(info)
            elif data is None:
                info.type, info.mode = tarfile.DIRTYPE, 0o755
                archive.addfile(info)
            else:
                info.size = len(data)
                archive.addfile(info, io.BytesIO(data))


class ArchiveTest(unittest.TestCase):
    def setUp(self) -> None:
        self._folder = tempfile.TemporaryDirectory(prefix="swtooldownload-")
        self.folder = Path(self._folder.name)
        self.dest = self.folder / "out"
        self.dest.mkdir()

    def tearDown(self) -> None:
        self._folder.cleanup()

    def test_member_names_cannot_leave_the_folder(self) -> None:
        root = self.dest.resolve()
        self.assertEqual(archive_member_target("bin/clang", root), root / "bin" / "clang")
        for name in ("../x", "a/../../x", "/etc/passwd", "\\Windows\\x", "C:/x", "a\\..\\..\\x"):
            with self.assertRaises(RuntimeError, msg=name):
                archive_member_target(name, root)

    def test_zip_with_one_bad_member_writes_nothing(self) -> None:
        archive = self.folder / "a.zip"
        with zipfile.ZipFile(archive, "w") as handle:
            handle.writestr("ok.txt", "ok")
            handle.writestr("../evil.txt", "evil")
        with self.assertRaises(RuntimeError):
            extract_archive_safe(archive, self.dest)
        self.assertEqual(list(self.dest.iterdir()), [])
        self.assertFalse((self.folder / "evil.txt").exists())

    def test_tar_stops_on_traversal_absolute_and_outward_links(self) -> None:
        list_case = ([("../evil", b"x", None)], [("/abs", b"x", None)], [("link", None, "/etc")], [("a/link", None, "../../outside")],
                     [("a", None, "."), ("b", None, "a/..")],   # 글자로는 안쪽이지만 `a` 를 지나면 뿌리의 부모다
                     [("a", None, "."), ("a/x", b"x", None)])
        for list_member in list_case:
            archive = self.folder / "bad.tar.gz"
            _write_tar(archive, [("ok.txt", b"ok", None), *list_member])
            with self.assertRaises(RuntimeError, msg=repr(list_member)):
                extract_archive_safe(archive, self.dest)
            self.assertEqual(list(self.dest.iterdir()), [], "위험 항목이 있으면 앞의 안전한 항목도 풀지 않는다")

    def test_tar_writes_selected_files_and_inside_links(self) -> None:
        archive = self.folder / "good.tar.gz"
        list_member: list[tuple[str, bytes | None, str | None]] = [("kit", None, None), ("kit/bin", None, None), ("kit/bin/clang", b"clang", None), ("kit/doc.txt", b"doc", None)]
        has_link = _can_symlink(self.folder)
        if has_link:
            list_member.append(("kit/bin/clang++", None, "clang"))
        _write_tar(archive, list_member)
        count = extract_archive_safe(archive, self.dest, lambda name: not name.endswith(".txt"))
        self.assertEqual(count, len(list_member) - 1)
        self.assertEqual((self.dest / "kit" / "bin" / "clang").read_bytes(), b"clang")
        self.assertFalse((self.dest / "kit" / "doc.txt").exists())
        if has_link:
            self.assertEqual((self.dest / "kit" / "bin" / "clang++").read_bytes(), b"clang")

    def test_tar_link_through_earlier_link_is_caught(self) -> None:
        archive = self.folder / "chain.tar.gz"
        # `a/b` → `..` 는 안쪽(뿌리)이지만, 그 뒤 `a/b/l` → `../x` 는 실제로 뿌리 밖이다. 이름만 보면 `a/x` 라 안쪽으로 보인다.
        _write_tar(archive, [("a", None, None), ("a/b", None, ".."), ("a/b/l", None, "../x")])
        with self.assertRaises(RuntimeError):
            extract_archive_safe(archive, self.dest)
        self.assertEqual(list(self.dest.iterdir()), [])


class PinnedHashTest(unittest.TestCase):
    def test_download_is_checked_against_the_pin(self) -> None:
        with tempfile.TemporaryDirectory(prefix="swtooldownload-") as folder:
            dest = Path(folder) / "tool.zip"
            good = hashlib.sha256(b"good").hexdigest()

            def fake_download(url: str, dest_path: Path, *, label: str) -> None:
                dest_path.write_bytes(b"tampered")
            with mock.patch.object(tool_download, "download_url", fake_download):
                with self.assertRaises(RuntimeError):
                    ensure_cached_download("https://example.invalid/tool.zip", dest, good)
                self.assertFalse(dest.exists(), "다른 해시의 파일은 지운다")

            dest.write_bytes(b"good")
            with mock.patch.object(tool_download, "download_url", side_effect=AssertionError("캐시가 맞으면 받지 않는다")):
                self.assertEqual(ensure_cached_download("https://example.invalid/tool.zip", dest, good.upper()), dest)

    def test_download_stops_on_a_silent_or_short_response(self) -> None:
        with socket.create_server(("127.0.0.1", 0)) as server, tempfile.TemporaryDirectory(prefix="swtooldownload-") as folder:
            url = f"http://127.0.0.1:{server.getsockname()[1]}/tool.zip"
            dest = Path(folder) / "tool.zip"
            # 연결은 받지만 답하지 않는 서버
            with mock.patch.object(tool_download, "DOWNLOAD_STALL_TIMEOUT_SECONDS", 0.2), mock.patch.dict(os.environ, {"no_proxy": "*"}):
                with self.assertRaises(OSError):
                    download_url(url, dest)
            server.accept()[0].close()

            def answer_short() -> None:
                connection = server.accept()[0]
                connection.recv(4096)
                connection.sendall(b"HTTP/1.0 200 OK\r\nContent-Length: 10\r\n\r\nabc")
                connection.close()
            thread = threading.Thread(target=answer_short)
            thread.start()
            with mock.patch.dict(os.environ, {"no_proxy": "*"}), self.assertRaisesRegex(RuntimeError, "3 of 10"):
                download_url(url, dest)
            thread.join()

    def test_missing_or_malformed_pin_stops(self) -> None:
        for value in (None, "", "abc", "g" * 64):
            with self.assertRaises(RuntimeError, msg=repr(value)):
                require_sha256(value, "Test")


# 고정 휠 고르기 회귀 검사 — 지원하는 파이썬 판 · 플랫폼마다 numpy 휠이 정확히 하나 고정돼 있다.
LIST_PLATFORM = (["win_amd64"], ["win_arm64"], ["manylinux", "x86_64"], ["manylinux", "aarch64"])


class NumpyWheelTest(unittest.TestCase):
    def test_every_supported_interpreter_has_one_pinned_wheel(self) -> None:
        hash_by_name = load_search_paths()[KEY_NUMPY_WHEEL_SHA256]
        for minor in range(MINIMUM_PYTHON_VERSION[1], 16):
            for list_tag in LIST_PLATFORM:
                name = find_pinned_wheel(hash_by_name, ["numpy-", f"-cp3{minor}-cp3{minor}-", *list_tag])
                self.assertRegex(hash_by_name[name], r"^[0-9a-f]{64}$", name)

    def test_unpinned_interpreter_stops(self) -> None:
        hash_by_name = load_search_paths()[KEY_NUMPY_WHEEL_SHA256]
        for abi in ("cp310", "cp315t", "cp316"):
            with self.assertRaises(RuntimeError, msg=abi):
                find_pinned_wheel(hash_by_name, ["numpy-", f"-cp315-{abi}-", "win_amd64"])


if __name__ == "__main__":
    unittest.main()
