"""
Scripts/Test/verify/test_scenario_tools.py

시나리오 도구 검사 — 진 단계 이분 탐색, 결정성 확인, 골든 견주기 · 다시 뜨기, RenderDoc 캡처 읽기.

실행: python -X utf8 Scripts/Test/verify/test_scenario_tools.py (CTest `Scripts.ScenarioTools`).
"""

from __future__ import annotations

import ast
import contextlib
import enum
import io
import json
import numpy as np
import os
import shutil
import sys
import tempfile
import time
import types
import unittest
import zlib
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
from typing import Sequence
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.app_run import make_stage_report_path  # noqa: E402
from common.content_layout import (GOLDEN_ROOT, GoldenImageName, GoldenMetaError, make_golden_folder, make_golden_id, make_golden_path, make_meta_path,
                                   parse_golden_image, parse_mismatched_goldens, parse_mismatched_shots, parse_recorded_goldens, read_meta_scenario,
                                   read_scenario_name_text)  # noqa: E402
from common.fixture_files import run_fixture_git, write_fixture_file  # noqa: E402
from common.key_tables import ReportKey, ReportType, make_scenario_report, make_test_report  # noqa: E402
from common.project_constants import CONTENT_FOLDERS_FILE  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.run_process import ExitCode, ProcessResult  # noqa: E402
from common.script_command import CommandError  # noqa: E402
from verify import golden_review as inspect_module  # noqa: E402
from verify.golden_review import (REPLAY_SCRIPT, REQUEST_VARIABLE, Region, RenderDocInspectCommand, find_expect_image, find_latest_capture, find_replay_program,
                                  find_shot_path, format_report, make_regen_command, make_row, read_golden_source, read_ppm, record_mismatched_goldens, reduce_box,
                                  resolve_golden, run_replay, to_golden_path, write_png)  # noqa: E402
from verify.verify_record import PARENT_REPORT_NAME, ingest, open_database  # noqa: E402
from verify import scenario_bisect  # noqa: E402
from verify.scenario_bisect import SequenceResult, find_determinism_problems, list_stage_output_folders, make_sequence_command, make_stage_runs, takes_compared_photo  # noqa: E402
from verify.scenario_bisect import (bisect_stages, choose_split_chain_stages, describe_code_change, describe_result, describe_stage_failures, describe_stage_skip,
                                     find_first_bad_step, find_latest_per_backend_folder, list_advance_steps, minimize_stages, read_backend_chain_order,
                                     read_chain_failures, retry_failed_stages, select_failed_stages, stage_failed_in_reports, summarize_golden_margins)  # noqa: E402


# ------------------------------------------------------------------------------
# `scenario_bisect.py` 회귀 검사 — 이분 탐색 · 보고 판정 · 골든 여유, 진 단계 다시 돌기(--rerun-failed)가 고르는 백엔드 보고 폴더.
# ------------------------------------------------------------------------------
def _write_chain(folder: Path, stages_by_backend: dict[str, list[tuple[str, str | None]]], mtime: float, results: dict[str, str] | None = None) -> None:
    """per-backend 폴더 하나: 부모 보고(`parent.json`)와 백엔드마다 단계 보고(결과가 None 인 단계는 보고를 쓰지 않는다 — 죽은 자식)."""
    folder.mkdir(parents=True)
    list_backend = []
    for backend, list_stage in stages_by_backend.items():
        base = folder / f'{backend}.json'
        for index, (name, result) in enumerate(list_stage):
            if result is not None:
                make_stage_report_path(base, index, len(list_stage)).write_text(
                    json.dumps(make_scenario_report({'name': name, 'backend': backend, 'result': result, 'startedAtUnixMs': 1767229200000})), encoding='utf-8')
        list_backend.append({'name': backend, 'result': (results or {}).get(backend, 'passed'), 'exitCode': 0, 'log': '', 'report': str(base),
                             'startedAtUnixMs': 1767229100000, 'stages': [{'path': f'p/{name}.scenario.xml', 'name': name} for name, _ in list_stage]})
    (folder / PARENT_REPORT_NAME).write_text(json.dumps(make_test_report(ReportType.ScenarioParent, {'scenario': 'x', 'exitCode': 0}, list_backend)), encoding='utf-8')
    os.utime(folder, (mtime, mtime))


def _write_reports(folder: Path, names: list[str], mtime: float) -> None:
    _write_chain(folder, {'dx12': [(name, 'Passed') for name in names]}, mtime)


class FindLatestPerBackendFolderTest(unittest.TestCase):
    def test_a_later_run_of_another_chain_sharing_a_stage_is_not_chosen(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            now = time.time()
            _write_reports(root / 'kitmodulereload' / 'per-backend-1', ['editor.bug_report', 'kitmodulereload'], now - 100)
            _write_reports(root / 'kitmodulereload' / 'per-backend-2', ['game.simulation.boat', 'kitmodulereload'], now)
            chosen = find_latest_per_backend_folder(root, {'editor.bug_report', 'kitmodulereload'}, root / 'no-chain.log')
            self.assertEqual(chosen, root / 'kitmodulereload' / 'per-backend-1')

    def test_no_matching_folder_is_none(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            _write_reports(root / 'x' / 'per-backend-1', ['game.simulation.boat'], time.time())
            self.assertIsNone(find_latest_per_backend_folder(root, {'editor.bug_report'}, root / 'no-chain.log'))


class RetryFailedStagesTest(unittest.TestCase):
    def test_code_change_is_seen_from_commit_and_files(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)

            def commit(text: str, moment: str) -> None:
                write_fixture_file(root / 'a.txt', text)
                run_fixture_git(root, 'add', '.')
                with mock.patch.dict(os.environ, {'GIT_AUTHOR_DATE': moment, 'GIT_COMMITTER_DATE': moment}):
                    run_fixture_git(root, 'commit', '-qm', text)

            run_fixture_git(root, 'init', '-q', '-b', 'main')
            commit('one', '2026-01-01T00:00:00+0000')
            report = {'name': 's', 'backend': 'vk', 'result': 'Failed', 'startedAtUnixMs': 1767229200000}   # 2026-01-01T01:00:00Z
            self.assertIsNone(describe_code_change([report], root))
            connection = open_database(root / 'history.sqlite')
            ingest(connection, [report], 'f' * 40, 'verify')
            self.assertIn('ffffffffff', describe_code_change([report], root, connection), '이력이 붙인 커밋이 지금과 다르다')
            connection.close()
            commit('two', '2026-01-01T02:00:00+0000')
            self.assertIn('지금은', describe_code_change([report], root), '보고 뒤에 커밋했다')
            late = {**report, 'startedAtUnixMs': 1767240000000}   # 커밋 둘 뒤(2026-01-01T04:00:00Z)
            self.assertIsNone(describe_code_change([late], root))
            (root / 'a.txt').write_text('three', encoding='utf-8')
            self.assertIn('a.txt', describe_code_change([late], root), '보고 뒤에 고친 파일')

    def test_stage_passed_alone_after_change_is_not_searched(self) -> None:
        for change, want_runs, want_code in (('보고는 a, 지금은 b', 1, 0), (None, 2, 0)):
            list_run: list[int] = []

            def run(stage_paths: list[str], stage: str, backend: str) -> bool:
                list_run.append(len(stage_paths))
                return False   # 늘 통과

            with mock.patch('verify.scenario_bisect.read_scenario_name', side_effect=lambda path: path):
                self.assertEqual(retry_failed_stages(['x', 'y'], [('vk', 'y')], run, change), want_code)
            self.assertEqual(len(list_run), want_runs, (change, list_run))

    def test_full_prefix_runs_once(self) -> None:
        """앞 단계를 모두 붙인 실행(가장 긴 묶음)은 한 번만 돈다 — 이분 탐색의 첫 걸음과 같은 실행이다."""
        list_run: list[int] = []

        def run(stage_paths: list[str], stage: str, backend: str) -> bool:
            list_run.append(len(stage_paths))
            return 'c' in stage_paths[:-1]   # 혼자는 통과, 앞에 c 가 있으면 진다

        with mock.patch('verify.scenario_bisect.read_scenario_name', side_effect=lambda path: path):
            self.assertEqual(retry_failed_stages(['a', 'b', 'c', 'y'], [('vk', 'y')], run, None), 1)
        self.assertEqual(list_run.count(4), 1, list_run)


class SelectDeterminismStagesTest(unittest.TestCase):
    def test_split_chain_uses_backend_log_order_or_target_alone(self) -> None:
        """나눠 주는 체인은 ctest 목록의 이웃을 앞 단계로 쓰지 않는다. 백엔드 로그에 있으면 그 순서, 없으면 대상 하나만."""
        from verify.changed_tests import DETERMINISM_BACKEND, select_determinism_stages
        from verify.ctest_items import CtestItem
        with tempfile.TemporaryDirectory() as temp, mock.patch('verify.scenario_bisect.read_scenario_name', side_effect=lambda path: 'g.' + path.split('.')[0]):
            build_dir = Path(temp)
            plain = CtestItem('Scenario.c', ('App.exe', '-scenario=a.scenario.xml,new.scenario.xml,b.scenario.xml'), '')
            assert select_determinism_stages(plain, 'new.scenario.xml', 'g.new', build_dir) == (['a.scenario.xml', 'new.scenario.xml', 'b.scenario.xml'], 1, '')
            split = CtestItem('Scenario.c', ('App.exe', '-scenario=a.scenario.xml,new.scenario.xml,b.scenario.xml', '-scenario-backend-split=independent'), '')
            paths, index, note = select_determinism_stages(split, 'new.scenario.xml', 'g.new', build_dir)
            assert (paths, index) == (['new.scenario.xml'], 0) and '짐작하지 않는다' in note, (paths, index, note)
            log = build_dir / 'Testing' / 'Logs' / f'Scenario.c.{DETERMINISM_BACKEND}.log'
            log.parent.mkdir(parents=True)
            log.write_text('x loaded from b.scenario.xml\ny loaded from new.scenario.xml\n', encoding='utf-8')
            assert select_determinism_stages(split, 'new.scenario.xml', 'g.new', build_dir) == (['b.scenario.xml', 'new.scenario.xml'], 1, '')


class ScenarioRunsTest(unittest.TestCase):
    def test_bisect_reports_and_golden_margins(self) -> None:
        reports = [
            {'goldenSamples': [{'golden': 'a', 'differingFraction': 0.002, 'meanDistance': 0.0001, 'largestDeepRegionPixels': 4, 'maxDifferingFraction': 0.01, 'maxMeanDistance': 0.005, 'maxDeepRegionPixels': 16}]},
            {'goldenSamples': [{'golden': 'a', 'differingFraction': 0.001, 'meanDistance': 0.0001, 'largestDeepRegionPixels': 8, 'maxDifferingFraction': 0.01, 'maxMeanDistance': 0.005, 'maxDeepRegionPixels': 16},
                               {'golden': 'b', 'differingFraction': 0.0, 'meanDistance': 0.0, 'largestDeepRegionPixels': 0, 'maxDifferingFraction': 0.01, 'maxMeanDistance': 0.005, 'maxDeepRegionPixels': 16}]},
            {'records': []},
        ]
        rows = summarize_golden_margins(reports)
        assert [row['golden'] for row in rows] == ['a', 'b'], rows
        assert rows[0]['runs'] == 2 and rows[0]['largestDeepRegionPixels'] == 8 and rows[0]['differingFraction'] == 0.002, rows[0]
        assert rows[0]['margin'] == 2.0, rows[0]   # 덩어리 16 / 8 이 가장 작은 여유
        assert rows[1]['margin'] == float('inf'), rows[1]

        stages = [f's{i}' for i in range(10)]
        for first_bad in range(10):
            calls: list[list[str]] = []

            def fails(prefix: list[str], first_bad: int = first_bad) -> bool:
                calls.append(prefix)
                return stages[first_bad] in prefix
            assert find_first_bad_step(stages, fails) == first_bad, first_bad
            assert len(calls) <= 1 + 4, len(calls)   # log2(10) 올림 + 처음 한 번
        assert find_first_bad_step(stages, lambda prefix: False) is None
        sample_log = '\n'.join(['x loaded from engine/a.scenario.xml (3 step(s))', 'y loaded from engine/b.scenario.xml', 'z loaded from engine/a.scenario.xml'])
        assert read_backend_chain_order(sample_log) == ['engine/a.scenario.xml', 'engine/b.scenario.xml']
        # 나눠 주는 체인: 대상이 로그에 있으면 로그 순서, ctest 목록에만 있으면 결정성은 대상 하나만 돌고 이분 탐색은 멈춘다.
        name_of = {'a.xml': 'g.a', 'b.xml': 'g.b', 'new.xml': 'g.new'}.__getitem__
        assert choose_split_chain_stages(['a.xml', 'b.xml'], ['a.xml', 'new.xml', 'b.xml'], 'b', True, name_of) == (['a.xml', 'b.xml'], '')
        paths, note = choose_split_chain_stages(['a.xml', 'b.xml'], ['a.xml', 'new.xml', 'b.xml'], 'new', True, name_of)
        assert paths == ['new.xml'] and 'new.xml' in note, (paths, note)
        assert choose_split_chain_stages([], ['a.xml', 'new.xml'], 'new', True, name_of)[0] == ['new.xml'], '로그가 없어도 결정성은 돈다'
        with self.assertRaises(SystemExit):
            choose_split_chain_stages(['a.xml'], ['a.xml', 'new.xml'], 'new', False, name_of)
        assert choose_split_chain_stages(['a.xml'], ['a.xml'], 'zzz', True, name_of) == (['a.xml'], ''), '어디에도 없으면 resolve_target 몫'
        assert choose_split_chain_stages(['gone.xml', 'a.xml', 'b.xml'], ['a.xml', 'b.xml'], 'b', True, name_of) == (['a.xml', 'b.xml'], ''), '옛 로그의 없는 경로는 읽지 않는다'
        assert minimize_stages(stages, lambda prefix: 's0' in prefix and 's4' in prefix and 's7' in prefix) == ['s0', 's4', 's7']
        # Windows · Linux 공용 뒤쪽: 시작 단계 혼자로 지면 거기서 멈추고, 아니면 최소 묶음까지 간다. 재현 안 되면 1.
        with contextlib.redirect_stdout(io.StringIO()) as output:
            assert bisect_stages(stages, lambda prefix: 's3' in prefix) == 0
            assert '지는 최소 묶음' not in output.getvalue(), output.getvalue()
            assert bisect_stages(stages, lambda prefix: 's3' in prefix and 's6' in prefix) == 0
            assert '지는 최소 묶음: s3, s6' in output.getvalue(), output.getvalue()
            assert bisect_stages(stages, lambda prefix: False) == 1
        assert stage_failed_in_reports([{'name': 'a', 'result': 'Passed'}], 'a') is False
        assert stage_failed_in_reports([{'name': 'a', 'result': 'Failed'}], 'a') is True
        assert stage_failed_in_reports([{'name': 'b', 'result': 'Passed'}], 'a') is True, '보고 없는 단계는 짐'
        # 판정 한 줄 — 실행기의 판정 값(종류 · 까닭)을 그대로 잇는다. 끝 단계 이름(`<Pass/>`)이 까닭이 되는 일이 없다.
        failed_report = {'name': 'a', 'result': 'Failed', 'reason': 'frame 5 <Expect> #3: got 2', 'failureType': 'Assertion', 'step': ''}
        assert describe_result(failed_report) == 'Assertion - frame 5 <Expect> #3: got 2', describe_result(failed_report)
        assert describe_result({'name': 'a', 'result': 'TimedOut', 'reason': 'hang', 'failureType': 'Hang', 'step': 's'}) == 'Hang - hang'
        assert describe_result({'name': 'a', 'result': 'Failed', 'reason': 'old'}) == 'Failed - old', '판정 칸이 없는 옛 보고'
        assert describe_stage_failures([failed_report, dict(failed_report)], 'a') == 'Assertion - frame 5 <Expect> #3: got 2', '같은 판정은 한 번'
        assert describe_stage_failures([{'name': 'b', 'result': 'Passed'}], 'a').startswith('보고 없음')
        # 진 단계 고르기: 보고 없는 단계(크래시 · 행)도 진 것이고, 백엔드마다 따로 본다.
        list_report = [('dx12', {'name': 'a', 'result': 'Passed'}), ('dx12', {'name': 'b', 'result': 'Failed'}), ('vk', {'name': 'a', 'result': 'Skipped'})]
        assert select_failed_stages({'dx12': ['a', 'b', 'c'], 'vk': ['a', 'b']}, list_report) == [('dx12', 'b'), ('dx12', 'c'), ('vk', 'b')]
        assert select_failed_stages({'dx12': ['a']}, list_report) == []
        # 체인 보고 폴더 고르기 · 진 단계: 체인 로그보다 늦은 혼자 실행은 빼고, 백엔드 · 단계 목록은 부모 보고에서 읽는다.
        # 첫 단계 전에 죽은 백엔드(gl)는 보고 폴더에 아무것도 남기지 않는다 — 보고 파일로 세면 빠졌다.
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            now = time.time()
            chain_folder = root / 'a' / 'per-backend-1'
            _write_chain(chain_folder, {'dx12': [('a', 'Passed'), ('b', 'Passed')], 'vk': [('a', 'Passed'), ('b', None)], 'gl': [('a', None), ('b', None)],
                                        'dx11': [('a', None), ('b', None)]}, now - 100, {'vk': 'crashed', 'gl': 'crashed', 'dx11': 'backendUnavailable'})
            _write_chain(root / 'a' / 'per-backend-2', {'dx12': [('a', 'Passed')]}, now)
            _write_chain(root / 'b' / 'per-backend-3', {'dx12': [('b', 'Passed')]}, now - 200)
            old_folder = root / 'a' / 'per-backend-0'   # 부모 보고가 없는 옛 앱의 폴더는 고르지 않는다
            old_folder.mkdir(parents=True)
            (old_folder / 'dx12.json').write_text(json.dumps({'name': 'a', 'result': 'Failed', 'startedAtUnixMs': 1}), encoding='utf-8')
            os.utime(old_folder, (now - 95, now - 95))
            chain_log = root / 'Scenario.c.log'
            chain_log.write_text('', encoding='utf-8')
            os.utime(chain_log, (now - 90, now - 90))
            assert find_latest_per_backend_folder(root, {'a', 'b'}, chain_log) == chain_folder
            failed, list_chain_report = read_chain_failures(chain_folder / PARENT_REPORT_NAME)
            assert failed == [('vk', 'b'), ('gl', 'a'), ('gl', 'b')], failed
            assert [(report['backend'], report['name']) for report in list_chain_report if report['result'] == 'Crash'] == [('vk', 'b'), ('gl', 'a')], list_chain_report
            assert describe_stage_failures(list_chain_report, 'b').startswith('Crash - 보고 없이 끝났다(crashed'), describe_stage_failures(list_chain_report, 'b')
        # 진행 분류: 뒤가 Expect watch 면 condition(같은 줄 주석이 까닭을 적었으면 judged), 사진이면 photo, 그 밖 other. render="true" 를 따로 적는다. 주석 안의 진행 · 조건 대기(WaitUntil)는 세지 않는다.
        advances = list_advance_steps('<Scenario name="x"><!-- <AdvanceSimulation frames="9"/> --><AdvanceSimulation frames="2"/><Expect watch="A" equals="1"/>'
                                 '<AdvanceSimulation frames="600"/><Screenshot name="s"/><WaitUntil watch="B" atLeast="1"/><AdvanceSimulation frames="5" render="true"/><Click x="1"/>'
                                 '<AdvanceSimulation frames="7"/>\n<AdvanceSimulation frames="30"/> <!-- 시간이 내용 -->\n<Expect watch="A" equals="1"/>'
                                 '<AdvanceSimulation frames="4"/>\n<!-- 다음 줄 주석은 까닭이 아니다 -->\n<Expect watch="A" equals="1"/></Scenario>')
        assert [(row['frames'], row['render'], row['next'], row['type']) for row in advances] == [
            (2, False, 'Expect', 'condition'), (600, False, 'Screenshot', 'photo'), (5, True, 'Click', 'other'), (7, False, 'AdvanceSimulation', 'other'),
            (30, False, 'Expect', 'judged'), (4, False, 'Expect', 'condition')], advances


# ------------------------------------------------------------------------------
# scenario_bisect 회귀 검사 — 돌릴 차례, 바이트 비교, 진 실행 · 사진 없는 시나리오를 통과로 치지 않는 것.
# ------------------------------------------------------------------------------
class FakeApp:
    """
    단계마다 산출물 폴더 하나를 만드는 가짜 앱 — `contents` 가 그 단계에서 찍는 사진의 내용을 정한다. `skip_reason` 이 있으면 대상 단계가 모두 건너뛴다(`<SkipUnless>`).
    `stray` 가 있으면 도는 사이 같은 시나리오 폴더에 다른 실행의 산출물 폴더가 하나 생긴다(그 내용의 사진과 함께).
    """

    def __init__(self, root: Path, contents: list[bytes | None], skip_reason: str = "", stray: bytes | None = None) -> None:
        self._root = root
        self._contents = list(contents)
        self._count = 0
        self._skip_reason = skip_reason
        self._stray = stray
        self.launches = 0

    def run(self, list_stage: Sequence[str]) -> SequenceResult:
        self.launches += 1
        list_folder: list[Path] = []
        for stage in list_stage:
            if stage != "target":
                continue
            self._count += 1
            folder = self._root / "name" / str(self._count)
            folder.mkdir(parents=True)
            content = self._contents.pop(0)
            if content is not None:
                (folder / "view.ppm").write_bytes(content)
            if not self._skip_reason:
                list_folder.append(folder)
        if self._stray is not None:
            write_fixture_file(self._root / "name" / "other-run" / "view.ppm", self._stray.decode())
        return SequenceResult(skip_reason=self._skip_reason, list_output_folder=tuple(list_folder))


class ScenarioDeterminismTest(unittest.TestCase):
    def list_problems(self, contents: list[bytes | None], skip_reason: str = "", stray: bytes | None = None) -> list[str]:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            return find_determinism_problems(["before", "target"], 1, FakeApp(root, contents, skip_reason, stray).run).problems

    def test_stage_runs_place_the_chain_neighbor_before_the_last(self) -> None:
        self.assertEqual(make_stage_runs(["a", "b", "c"], 1), (["b", "b", "a", "b"], ["혼자", "두 번 이어", "앞 단계 하나"]))
        self.assertEqual(make_stage_runs(["a", "b"], 0)[0], ["a", "a", "b", "a"])
        self.assertEqual(make_stage_runs(["a"], 0), (["a", "a"], ["혼자", "두 번 이어"]))

    def test_one_launch_per_scenario(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            app = FakeApp(Path(temporary), [b"x", b"x", b"x"])
            self.assertEqual(find_determinism_problems(["before", "target"], 1, app.run).problems, [])
            self.assertEqual(app.launches, 1, "혼자 · 두 번 이어 · 앞 단계 하나를 한 기동으로 돈다")

    def test_same_bytes_pass(self) -> None:
        self.assertEqual(self.list_problems([b"x", b"x", b"x"]), [])

    def test_one_different_photo_is_named(self) -> None:
        list_problem = self.list_problems([b"x", b"x", b"y"])
        self.assertEqual(len(list_problem), 1)
        self.assertIn("view.ppm", list_problem[0])
        self.assertIn("앞 단계 하나", list_problem[0])

    def test_folder_of_another_run_is_not_read(self) -> None:
        """도는 사이 같은 시나리오 폴더에 다른 실행(손으로 띄운 판정 · 묶음 검증)이 폴더를 만들어도 판정은 제 보고가 적은 폴더만 본다."""
        self.assertEqual(self.list_problems([b"x", b"x", b"x"], stray=b"y"), [])

    def test_report_without_output_folder_is_a_problem(self) -> None:
        """보고가 폴더를 적지 않았으면(옛 앱 · 행 감시) 폴더를 짐작하지 않고 진다."""
        list_problem = find_determinism_problems(["before", "target"], 1, lambda list_stage: SequenceResult()).problems
        self.assertEqual(len(list_problem), 1)
        self.assertIn(ReportKey.outputFolder, list_problem[0])

    def test_output_folders_follow_the_run_order(self) -> None:
        def report(name: str, started: int, folder: str, result: str = "Passed") -> dict:
            return {ReportKey.name: name, ReportKey.result: result, ReportKey.startedAtUnixMs: started, ReportKey.outputFolder: folder}
        list_report = [report("target", 30, "c"), report("before", 20, "x"), report("target", 10, "a"), report("target", 15, "", "Failed"), report("target", 40, "s", "Skipped")]
        self.assertEqual(list_stage_output_folders(list_report, "target"), (Path("a"), Path("c")))

    def test_scenario_without_images_is_not_a_pass(self) -> None:
        self.assertEqual(len(self.list_problems([None, None, None])), 1)

    def test_editor_ui_capture_is_not_compared(self) -> None:
        """에디터 창 캡처(`.png`)에는 출력 로그의 시각이 찍혀 실행마다 다르다 — `<Screenshot>` 사진만 견준다."""
        with tempfile.TemporaryDirectory() as temporary:
            list_folder = [Path(temporary) / name for name in ("first", "second")]
            for folder in list_folder:
                write_fixture_file(folder / "view.ppm", "같은 사진")
                write_fixture_file(folder / "editor.png", folder.name)
            verdict = find_determinism_problems(["target"], 0, lambda list_stage: SequenceResult(list_output_folder=tuple(list_folder)))
        self.assertEqual(verdict.problems, [])

    def test_only_photo_steps_select_a_scenario(self) -> None:
        self.assertTrue(takes_compared_photo('<Scenario name="a"><Screenshot file="a.ppm"/></Scenario>'))
        self.assertFalse(takes_compared_photo('<!-- `<Screenshot>` 은 주 출력만 담는다 -->\n<Scenario name="a"><CaptureEditorUI file="a.png"/></Scenario>'))
        self.assertFalse(takes_compared_photo('<Scenario name="a"><ExpectImagesDiffer first="a.png" second="b.png"/></Scenario>'))

    def run_determinism_command(self, scenario_text: str) -> tuple[int, str, int]:
        """`scenario-bisect <체인> <단계> --determinism` 을 가짜 앱으로 돌린 (종료 코드, 출력, 앱을 띄운 횟수)."""
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            write_fixture_file(root / "stage.scenario.xml", scenario_text)
            app = FakeApp(root / "out", [b"x", b"x"])
            output = io.StringIO()
            with mock.patch.multiple(scenario_bisect, REPO=root, make_scenario_path=lambda path: path, require_preset_build=mock.DEFAULT, make_run_report_folder=mock.DEFAULT,
                                     make_runner=lambda *arguments: lambda list_stage: app.run(["target"] * len(list_stage))), \
                 mock.patch.multiple(scenario_bisect.app_run, find_chain_command=lambda *arguments: ["App"], read_chain_stages=lambda command: ["stage.scenario.xml"]), \
                 redirect_stdout(output):
                exit_code = scenario_bisect.ScenarioBisectCommand.main(["chain", "stage", "--determinism"])
            return exit_code, output.getvalue(), app.launches

    def test_command_does_not_launch_a_stage_without_compared_photos(self) -> None:
        """손으로 부른 판정도 주기 검증처럼 사진 단계로 먼저 가린다 — 견줄 사진이 없는 `ui_capture` 가 "앞 단계에 따라 다르다" 로 졌다."""
        exit_code, output, launches = self.run_determinism_command('<Scenario name="stage"><CaptureEditorUI file="a.png"/></Scenario>')
        self.assertEqual((exit_code, launches), (0, 0))
        self.assertIn("결정성 비교 대상이 아니다", output)
        self.assertNotIn("앞 단계에 따라 다르다", output)
        exit_code, output, launches = self.run_determinism_command('<Scenario name="stage"><Screenshot file="a.ppm"/></Scenario>')
        self.assertEqual((exit_code, launches), (0, 1), output)

    def test_skipped_scenario_passes_with_its_reason(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            verdict = find_determinism_problems(["before", "target"], 1, FakeApp(root, [None, None, None], "no HDR10").run)
        self.assertEqual(verdict.problems, [], "이 기기가 받지 않아 건너뛴 시나리오는 견줄 사진이 없어도 지지 않는다")
        self.assertIn("no HDR10", verdict.note)

    def test_stage_skip_is_read_only_when_every_report_skipped(self) -> None:
        skipped = {"name": "s", "result": "Skipped", "reason": "no HDR10"}
        self.assertEqual(describe_stage_skip([skipped, dict(skipped)], "s"), "no HDR10")
        self.assertEqual(describe_stage_skip([skipped, {"name": "s", "result": "Passed"}], "s"), "", "한 번이라도 돌았으면 사진을 견준다")
        self.assertEqual(describe_stage_skip([], "s"), "")

    def test_command_runs_one_backend(self) -> None:
        chain = ["App.exe", "-scenario=first.scenario.xml,second.scenario.xml", "-scenario-backends=all", "-scenario-backend-split=independent", "-scenario-keep-going"]
        command = make_sequence_command(chain, ["second.scenario.xml", "second.scenario.xml"], "dx12", Path("r.json"), Path("p.log"))
        self.assertIn("-scenario=second.scenario.xml,second.scenario.xml", command)
        self.assertIn("-scenario-backends=dx12", command)
        self.assertFalse(any("split" in part for part in command))
        self.assertEqual(command.count("-scenario-keep-going"), 1, "앞 단계가 져도 대상 단계가 돈다")

    def test_failed_run_is_not_compared(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            verdict = find_determinism_problems(["target"], 0, lambda list_stage: SequenceResult(problem="GoldenMismatch"))
            self.assertIn("GoldenMismatch", verdict.problems[0])


# ------------------------------------------------------------------------------
# `golden-review` 회귀 검사. 영역 읽기, 자르기 화소 좌표(엔진 `AutomationImage::reduce` 와 같은 식), 상자 평균, 시나리오에서 영역 찾기, PPM · PNG 쓰기.
# ------------------------------------------------------------------------------
# numpy 는 common 뒤에 — common 이 `setup --install` 이 깐 패키지 폴더를 sys.path 에 올린다

GOLDEN = "fixture/golden/dev/game/automation/p/game.p.view.sky.dx12.ppm"
GOLDEN_PATH = f"{GOLDEN_ROOT}/dev/game/automation/p/game.p.view.sky.dx12.ppm"
SCENARIO = """<Scenario name="game.p.view">
  <Steps>
    <ExpectImage golden="ground" file="ground.ppm"/>
    <expectimage Golden="sky" File="shots/sky.ppm" Region="0.25, 0, 0.75 ,0.5"/>
  </Steps>
</Scenario>"""


class GoldenReviewTest(unittest.TestCase):
    def test_region_parse(self) -> None:
        self.assertEqual(Region.parse("0.25, 0, 0.75 ,0.5"), Region(0.25, 0.0, 0.75, 0.5))
        for text in ("0,0,1", "0,0,1,1.5", "0.5,0,0.5,1", "a,0,1,1", "0,0.6,1,0.4"):
            with self.assertRaises(CommandError, msg=text):
                Region.parse(text)

    def test_region_pixels(self) -> None:
        self.assertEqual(Region().to_pixels(1920, 1080), (0, 0, 1920, 1080))
        self.assertEqual(Region(0.25, 0.0, 0.75, 0.5).to_pixels(8, 6), (2, 0, 6, 3))
        self.assertEqual(Region(0.1, 0.1, 0.33, 0.9).to_pixels(10, 10), (1, 1, 3, 9), "시작은 내림, 끝은 반올림")
        with self.assertRaises(CommandError):
            Region(0.0, 0.0, 0.01, 1.0).to_pixels(10, 10)

    def test_reduce_box_crops_first(self) -> None:
        image = np.zeros((4, 8, 3), dtype=np.uint8)
        image[:, 4:] = 200          # 오른쪽 절반만 밝다
        image[0, 4] = (0, 100, 255)
        whole = reduce_box(image, (0, 0, 8, 4), 2, 1)
        self.assertEqual(whole.shape, (1, 2, 3))
        self.assertEqual(whole[0, 0].tolist(), [0, 0, 0])
        self.assertEqual(whole[0, 1].tolist(), [188, 194, 203], "16 화소 평균, 반올림")
        cropped = reduce_box(image, Region(0.5, 0.0, 1.0, 0.5).to_pixels(8, 4), 2, 1)
        self.assertEqual(cropped[0].tolist(), [[150, 175, 214], [200, 200, 200]], "영역 안에서만 평균한다")

    def test_reduce_box_larger_size(self) -> None:
        image = np.arange(2 * 2 * 3, dtype=np.uint8).reshape(2, 2, 3)
        self.assertTrue(np.array_equal(reduce_box(image, (0, 0, 2, 2), 2, 2), image))
        self.assertEqual(reduce_box(image, (0, 0, 2, 2), 4, 3).shape, (3, 4, 3))

    def test_mismatch_line_gives_shot_and_golden(self) -> None:
        line = f"step 3: differs from its golden: shots/sky.ppm vs {GOLDEN}: 2.1% differing (at most 0.5%)"
        self.assertEqual(parse_mismatched_shots(line), {GOLDEN: "shots/sky.ppm"})
        self.assertEqual(parse_mismatched_goldens(line), {GOLDEN})

    def test_shot_is_read_from_the_golden_run(self) -> None:
        """그림은 그 골든을 견준 실행의 산출물 폴더에서 읽는다 — 같은 시나리오를 더 늦게 돈 다른 백엔드의 같은 이름 그림을 고르지 않는다."""
        root = get_project_root()
        with tempfile.TemporaryDirectory() as temp:
            def report(backend: str, started: int) -> dict:
                folder = Path(temp) / backend
                write_fixture_file(folder / "shots/sky.ppm", backend)
                return {ReportKey.startedAtUnixMs: started, ReportKey.outputFolder: str(folder), ReportKey.goldenSamples: [{ReportKey.golden: GOLDEN.replace(".dx12.", f".{backend}.")}]}
            list_report = [report("dx12", 10), report("vk", 20), {ReportKey.startedAtUnixMs: 30, ReportKey.outputFolder: "", ReportKey.goldenSamples: [{ReportKey.golden: GOLDEN}]}]
            self.assertEqual(find_shot_path(root, list_report, GOLDEN_PATH, "shots/sky.ppm").read_text(encoding="utf-8"), "dx12")
            self.assertEqual(find_shot_path(root, list_report, GOLDEN_PATH.replace(".dx12.", ".vk."), "shots/sky.ppm").read_text(encoding="utf-8"), "vk")
            with self.assertRaises(CommandError):   # 견준 보고가 없는 골든은 다른 실행의 그림으로 때우지 않는다
                find_shot_path(root, list_report, GOLDEN_PATH.replace(".dx12.", ".gl."), "shots/sky.ppm")
            with self.assertRaises(CommandError):
                find_shot_path(root, list_report, GOLDEN_PATH, "shots/missing.ppm")

    def test_expect_image_ignores_case(self) -> None:
        self.assertEqual(find_expect_image(SCENARIO, "sky"), {"golden": "sky", "file": "shots/sky.ppm", "region": "0.25, 0, 0.75 ,0.5"})
        self.assertIsNone(find_expect_image(SCENARIO, "missing"))

    def test_golden_source_from_meta(self) -> None:
        # 시나리오는 골든 메타의 `scenario` 칸이 정한다(파일 이름 앞머리로 짐작하지 않는다)
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "Content/game/hub/dev/automation/p").mkdir(parents=True)
            (root / "Content/game/hub/dev/automation/p/view.scenario.xml").write_text(SCENARIO, encoding="utf-8")
            (root / GOLDEN_PATH).parent.mkdir(parents=True)
            for golden_name in ("sky", "none"):
                (root / make_meta_path(GOLDEN_PATH.replace(".sky.", f".{golden_name}."))).write_text('{\n    "scenario": "dev/game/automation/p/view.scenario.xml"\n}\n', encoding="utf-8")
            source = read_golden_source(root, GOLDEN_PATH)
            self.assertEqual((source.scenario_name, source.expect["region"]), ("game.p.view", "0.25, 0, 0.75 ,0.5"))
            no_meta = f"{GOLDEN_ROOT}/dev/game/automation/p/game.p.view.ground.dx12.ppm"
            for golden_path in (f"{GOLDEN_ROOT}/dev/game/automation/p/game.p.view.none.dx12.ppm", "Content/game/hub/dev/automation/p/golden/game.p.view.sky.dx12.ppm", no_meta):
                with self.assertRaises(CommandError, msg=golden_path):
                    read_golden_source(root, golden_path)

    def test_golden_argument(self) -> None:
        root = get_project_root()
        self.assertEqual(to_golden_path(root, GOLDEN), GOLDEN_PATH)
        self.assertEqual(to_golden_path(root, GOLDEN_PATH), GOLDEN_PATH)
        self.assertEqual(to_golden_path(root, str(root / GOLDEN_PATH)), GOLDEN_PATH)
        with self.assertRaises(CommandError):
            to_golden_path(root, "dev/game/automation/p/golden/game.p.view.sky.dx12.ppm")
        with tempfile.TemporaryDirectory() as outside, self.assertRaises(CommandError):   # 저장소 밖 절대 경로는 ValueError 트레이스백이 아니라 명령 실패다
            to_golden_path(root, str(Path(outside) / "a.ppm"))

    def test_ppm_and_png_files(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            ppm = Path(temp) / "a.ppm"
            ppm.write_bytes(b"P6\n2 1\n255\n" + bytes([1, 2, 3, 4, 5, 6]))
            image = read_ppm(ppm)
            self.assertEqual(image.tolist(), [[[1, 2, 3], [4, 5, 6]]])
            ppm.write_bytes(b"P6\n2 1\n255\n" + bytes([1, 2]))
            with self.assertRaises(CommandError):
                read_ppm(ppm)
            png = Path(temp) / "a.png"
            row = make_row(image, image)
            write_png(png, row)
            data = png.read_bytes()
            self.assertTrue(data.startswith(b"\x89PNG\r\n\x1a\n"))
            idat = data[data.index(b"IDAT") + 4:data.index(b"IEND") - 8]
            self.assertEqual(len(zlib.decompress(idat)), row.shape[0] * (1 + row.shape[1] * 3))


# ------------------------------------------------------------------------------
# `common/content_layout.py` 와 `regen-goldens` 회귀 검사. 골든 이름 나누기, 엔진 id ↔ 저장소 경로, 실패 줄 읽기(이름 안 `.ppm`), 확인 · 지우기 · 기록 차례.
# ------------------------------------------------------------------------------
REGEN_GOLDEN = "fixture/golden/dev/game/automation/p/game.p.ppmat_shot.view.dx12.ppm"
REGEN_GOLDEN_PATH = f"{GOLDEN_ROOT}/dev/game/automation/p/game.p.ppmat_shot.view.dx12.ppm"


def _mismatch_line(golden: str) -> str:
    return (f"[Scenario] step 3 failed: differs from its golden: C:/My Shots/view.ppm vs {golden}: 2.1% differing (at most 0.5%), "
            "mean distance 0.01 (at most 0.02), largest deep region 40 px (at most 64) - fail\n")


class GoldenNamesTest(unittest.TestCase):
    def test_parse_golden_image(self) -> None:
        self.assertEqual(parse_golden_image("a/golden/s.n.vk.linux.ppm"), GoldenImageName("a/golden/s.n", "vk", "Linux"))
        self.assertEqual(parse_golden_image("a/golden/s.ppmat_n.dx12.ppm"), GoldenImageName("a/golden/s.ppmat_n", "dx12", "Windows"))
        self.assertIsNone(parse_golden_image("a/golden/s.n.dx12.golden.json"))
        self.assertEqual(make_meta_path("a/golden/s.n.dx12.ppm"), "a/golden/s.n.dx12.golden.json")

    def test_id_and_path(self) -> None:
        # 엔진 id(픽스처 도메인) ↔ 저장소 경로(Test/…/Fixtures/golden). 시나리오 옆 옛 자리는 골든이 아니다.
        root = get_project_root()
        self.assertEqual(make_golden_path(root, REGEN_GOLDEN), REGEN_GOLDEN_PATH)
        self.assertEqual(make_golden_id(root, REGEN_GOLDEN_PATH), REGEN_GOLDEN)
        self.assertIsNone(make_golden_path(root, "dev/game/automation/p/golden/game.p.view.dx12.ppm"))
        self.assertIsNone(make_golden_id(root, "Content/game/hub/dev/automation/p/golden/game.p.view.dx12.ppm"))
        self.assertEqual(make_golden_folder("Content/game/hub/dev/automation/p/view.scenario.xml"), f"{GOLDEN_ROOT}/dev/game/automation/p")
        with self.assertRaises(ValueError):
            make_golden_folder("Test/x/view.scenario.xml")

    def test_scenario_name(self) -> None:
        self.assertEqual(read_scenario_name_text('<Scenario version="0" name="game.p.view">'), "game.p.view")
        self.assertEqual(read_scenario_name_text("<Scenario name = 'editor.e'>"), "editor.e")
        self.assertIsNone(read_scenario_name_text("<Scenario version='0'>"))

    def test_meta_declares_the_scenario(self) -> None:
        self.assertEqual(read_meta_scenario('{\n    "scenario": "dev/game/automation/x/a.scenario.xml",\n    "backend": "vk"\n}\n', "m"), "dev/game/automation/x/a.scenario.xml")
        for text in ('{"backend": "vk"}', '{"scenario": ""}', "[]", "not json"):
            with self.assertRaises(GoldenMetaError, msg=text):
                read_meta_scenario(text, "m")

    def test_mismatch_inside_ppm_name(self) -> None:
        # 이름 안의 `.ppm`(ppmat_)에서 끊으면 없는 파일을 지우고 진 골든은 남는다. 찍은 파일 경로의 공백도 견딘다.
        text = _mismatch_line(REGEN_GOLDEN) + _mismatch_line(REGEN_GOLDEN)
        self.assertEqual(parse_mismatched_goldens(text), {REGEN_GOLDEN})
        recorded = f"no golden {REGEN_GOLDEN} yet - recorded it now; review the image, commit it and run again without recording"
        self.assertEqual(parse_recorded_goldens(recorded), {REGEN_GOLDEN})
        self.assertEqual(parse_recorded_goldens(f"no golden {REGEN_GOLDEN} yet - run with -scenario-record-missing-golden"), set())


class RegenGoldensTest(unittest.TestCase):
    def setUp(self) -> None:
        self.folder = tempfile.TemporaryDirectory()
        self.root = Path(self.folder.name)
        (self.root / CONTENT_FOLDERS_FILE).parent.mkdir(parents=True)
        shutil.copyfile(get_project_root() / CONTENT_FOLDERS_FILE, self.root / CONTENT_FOLDERS_FILE)   # 픽스처 도메인 이름은 저장소 표가 정한다
        self.image = self.root / REGEN_GOLDEN_PATH
        self.image.parent.mkdir(parents=True)
        self.image.write_bytes(b"old")
        self.meta = self.root / make_meta_path(REGEN_GOLDEN_PATH)
        self.meta.write_text("{}", encoding="utf-8")

    def tearDown(self) -> None:
        self.folder.cleanup()

    def test_mismatched_image_only_is_recorded(self) -> None:
        calls: list[tuple[int, bool]] = []
        extra = "fixture/golden/dev/game/automation/p/game.p.view.new.dx12.ppm"
        extra_path = self.root / str(make_golden_path(self.root, extra))

        def run_chain(round_number: int, record: bool) -> tuple[int, str]:
            calls.append((round_number, record))
            if record:
                self.assertFalse(self.image.exists(), "기록 전에 진 그림을 지운다")
                self.assertTrue(self.meta.exists(), ".golden.json 은 남긴다")
                self.image.write_bytes(b"new")
                extra_path.write_bytes(b"x")
                return 1, f"no golden {REGEN_GOLDEN} yet - recorded it now\nno golden {extra} yet - recorded it now\n"
            return (1, _mismatch_line(REGEN_GOLDEN)) if round_number == 1 else (0, "")

        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(record_mismatched_goldens(run_chain, self.root, 3), 0)
        self.assertEqual(calls, [(1, False), (1, True), (2, False)])
        self.assertEqual(self.image.read_bytes(), b"new")
        self.assertFalse(extra_path.exists(), "원래 없던 골든은 뜨지 않는다")

    def test_chain_failure_without_mismatch_is_not_done(self) -> None:
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(record_mismatched_goldens(lambda round_number, record: (1, ""), self.root, 3), 1)
        self.assertEqual(self.image.read_bytes(), b"old")

    def test_gives_up_after_rounds(self) -> None:
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(record_mismatched_goldens(lambda round_number, record: (1, "" if record else _mismatch_line(REGEN_GOLDEN)), self.root, 2), 1)

    def test_rejects_paths_outside_golden_folder(self) -> None:
        for golden_id in ("game/p/scene.ppm", "dev/game/automation/p/golden/a.dx12.ppm", "fixture/golden/../../x/a.ppm", "fixture/golden/game/p/a.golden.json",
                          "fixture/osfiledrop/notes.ppm"):
            with self.assertRaises(CommandError, msg=golden_id):
                resolve_golden(self.root, golden_id)
        self.assertEqual(resolve_golden(self.root, REGEN_GOLDEN), self.image.resolve())

    def test_command(self) -> None:
        chain = ["App", "-unattended", "-scenario=a.scenario.xml,b.scenario.xml", "-scenario-backends=dx12,vk", "-log-file=x.log"]
        command = make_regen_command(chain, None, Path("out"), record=True)
        self.assertIn("-scenario-backends=dx12,vk", command)
        self.assertNotIn("-log-file=x.log", command)
        self.assertEqual(command[-1], "-scenario-record-missing-golden")
        command = make_regen_command(chain, "vk", Path("out"), record=False)
        self.assertIn("-scenario-backends=vk", command)
        self.assertNotIn("-scenario-record-missing-golden", command)


# ------------------------------------------------------------------------------
# `render-doc-inspect` 회귀 검사. 인자 오류, qrenderdoc · 캡처가 없을 때, 시간 초과 · 결과 없음 · 스크립트 오류에서 멈추는지, 결과를 줄로 찍는지,
# qrenderdoc 안에서 도는 리플레이 스크립트가 액션 트리를 모으고 PNG 를 쓰는지(가짜 renderdoc 모듈).
# ------------------------------------------------------------------------------
RESULT = {"error": None, "png": None, "png_error": None, "api": "GraphicsAPI.D3D12", "event_count": 9, "draw_count": 2,
          "list_action": [[1, 0, "Frame"], [4, 1, "Draw"], [9, 1, "Draw"]], "list_marker": [[1, 0, "Frame", 2, 100, 1200]],
          "uncounted_draw": 1, "last_draw": [9, "Draw"]}


class ActionFlags(enum.IntFlag):
    NoFlags = 0
    Drawcall = 1
    PushMarker = 2


def _make_action(event_id: int, name: str, flags: ActionFlags, children: list[types.SimpleNamespace] | None = None, output: str = "rt") -> types.SimpleNamespace:
    """`ActionDescription` 흉내 — 칸과 메서드 이름은 RenderDoc API 철자다."""
    return types.SimpleNamespace(eventId=event_id, flags=flags, children=children or [], outputs=(output,), GetName=lambda structured: name)


def _make_controller(list_action: list[types.SimpleNamespace]) -> mock.MagicMock:
    """`ReplayController` 흉내. SaveTexture 는 받은 경로에 파일을 쓴다."""
    controller = mock.MagicMock()
    controller.GetRootActions.return_value = list_action
    controller.GetAPIProperties.return_value = types.SimpleNamespace(pipelineType="GraphicsAPI.Vulkan")
    controller.SaveTexture.side_effect = lambda save, path: (Path(path).write_bytes(b"png"), "Succeeded")[1]
    return controller


def _make_fake_module(controller: mock.MagicMock) -> types.ModuleType:
    """리플레이 스크립트가 쓰는 만큼만 흉내 낸 renderdoc 모듈."""
    module = types.ModuleType("renderdoc")
    capture = mock.MagicMock()
    capture.OpenFile.return_value = "Succeeded"
    capture.LocalReplaySupport.return_value = "Supported"
    capture.OpenCapture.return_value = ("Succeeded", controller)
    module.OpenCaptureFile = lambda: capture
    module.ActionFlags = ActionFlags
    module.ResultCode = types.SimpleNamespace(Succeeded="Succeeded")
    module.ReplaySupport = types.SimpleNamespace(Unsupported="Unsupported")
    module.ResourceId = types.SimpleNamespace(Null=lambda: "null")
    module.ReplayOptions = object
    module.TextureSave = lambda: types.SimpleNamespace(slice=types.SimpleNamespace())
    module.AlphaMapping = types.SimpleNamespace(Preserve="Preserve")
    module.GPUCounter = types.SimpleNamespace(VSInvocations="VSInvocations")
    module.FileType = types.SimpleNamespace(PNG="PNG")
    return module


class RenderDocInspectTest(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self._root = Path(folder.name)

    def _run_command(self, argv: list[str]) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err), mock.patch("common.script_command.get_project_root", return_value=self._root), \
                mock.patch("common.script_command.get_main_working_tree", return_value=self._root):
            code = RenderDocInspectCommand.main(argv)
        return code, out.getvalue(), err.getvalue()

    def test_bad_arguments_stop(self) -> None:
        for argv in (["--timeout", "0"], ["--png", "out.jpg"]):
            with self.assertRaises(SystemExit, msg=argv), redirect_stderr(io.StringIO()):
                RenderDocInspectCommand.main(argv)

    def test_missing_replay_program_stops(self) -> None:
        with mock.patch.object(inspect_module, "is_windows_host", return_value=True), \
                mock.patch.object(inspect_module, "load_search_paths", return_value={"renderdoc_tools_subdir": "Tools/RenderDoc"}):
            with self.assertRaisesRegex(CommandError, "setup --install"):
                find_replay_program(self._root)
        with mock.patch.object(inspect_module, "is_windows_host", return_value=False), mock.patch.object(inspect_module.shutil, "which", return_value=None):
            with self.assertRaisesRegex(CommandError, "PATH"):
                find_replay_program(self._root)

    def test_latest_capture_over_presets(self) -> None:
        with self.assertRaisesRegex(CommandError, "-renderdoc"):
            find_latest_capture(self._root, None)
        release = self._root / "build" / "Ninja-Release" / "Bin" / "RenderDoc"
        debug = self._root / "build" / "Ninja-Debug" / "Bin" / "RenderDoc"
        old, new = release / "capture_frame10.rdc", debug / "capture_frame20.rdc"
        for path, when in ((old, 1000), (new, 2000)):
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"")
            os.utime(path, (when, when))
        (debug / "other.rdc").write_bytes(b"")
        self.assertEqual(find_latest_capture(self._root, None), new)
        self.assertEqual(find_latest_capture(self._root, "Ninja-Release"), old)
        with self.assertRaisesRegex(CommandError, "Ninja-Shipping"):
            find_latest_capture(self._root, "Ninja-Shipping")

    def test_missing_capture_file_stops(self) -> None:
        with mock.patch.object(inspect_module, "find_replay_program", return_value=self._root / "qrenderdoc.exe"):
            code, _, err = self._run_command([str(self._root / "none.rdc")])
        self.assertEqual(code, ExitCode.FAILURE)
        self.assertIn("캡처 파일이 없다", err)

    def _replay_with(self, process: ProcessResult, result: dict | None) -> dict:
        def fake_run(command: list, **kwargs: object) -> ProcessResult:
            request = json.loads(Path(kwargs["environment"][REQUEST_VARIABLE]).read_text(encoding="utf-8"))
            self.assertEqual(command[1], "--py")
            self.assertTrue(Path(command[2]).is_file())
            if result is not None:
                Path(request["result"]).write_text(json.dumps(result), encoding="utf-8")
            return process
        with mock.patch.object(inspect_module, "run_process", fake_run):
            return run_replay(self._root / "qrenderdoc.exe", self._root / "a.rdc", None, False, 5)

    def test_replay_failures_stop(self) -> None:
        with self.assertRaisesRegex(CommandError, "분석 동의 창 같은 UI 창"):
            self._replay_with(ProcessResult(return_code=-1, timed_out=True), None)
        with self.assertRaisesRegex(CommandError, "띄우지 못했다"):
            self._replay_with(ProcessResult(return_code=-1, stderr="실행 파일을 띄우지 못했다", launched=False), None)
        with self.assertRaisesRegex(CommandError, "결과를 남기지 않았다"):
            self._replay_with(ProcessResult(return_code=0), None)
        with self.assertRaisesRegex(CommandError, "RuntimeError"):
            self._replay_with(ProcessResult(return_code=0), {**RESULT, "error": "Traceback\nRuntimeError: 캡처를 열지 못했다"})
        self.assertEqual(self._replay_with(ProcessResult(return_code=0), RESULT)["draw_count"], 2)

    def test_report_lines(self) -> None:
        lines = format_report(Path("a.rdc"), RESULT, show_events=True, show_vertices=False)
        self.assertIn("  API GraphicsAPI.D3D12 · 이벤트 9 · 액션 3 · 드로우 2", lines)
        self.assertIn("  1: Frame (드로우 2)", lines)
        self.assertIn("    9: Draw", lines)
        self.assertEqual(lines[-1], "마지막 드로우 9: Draw")
        self.assertNotIn("액션", format_report(Path("a.rdc"), RESULT, show_events=False, show_vertices=False))
        with_vertices = format_report(Path("a.rdc"), RESULT, show_events=False, show_vertices=True)
        self.assertIn("  1: Frame (드로우 2 · 정점 100 · 1200 B · 정점당 12.0 B)", with_vertices)
        self.assertIn("정점 수를 세지 못한 드로우 1", with_vertices)

    def test_replay_script_parses_as_python_3_8(self) -> None:
        ast.parse(REPLAY_SCRIPT, feature_version=(3, 8))   # qrenderdoc 내장 파이썬 판

    def _exec_replay_script(self, controller: mock.MagicMock | None, png: str, vertices: bool = False) -> dict:
        """controller 가 None 이면 renderdoc 모듈을 import 하지 못하는 qrenderdoc 이다."""
        request = self._root / "request.json"
        result = self._root / "result.json"
        request.write_text(json.dumps({"capture": "a.rdc", "png": png, "vertices": vertices, "result": str(result)}), encoding="utf-8")
        module = _make_fake_module(controller) if controller is not None else None   # sys.modules 의 None 은 import 를 ImportError 로 막는다
        with mock.patch.dict(sys.modules, {"renderdoc": module}), mock.patch.dict(os.environ, {REQUEST_VARIABLE: str(request)}):
            with self.assertRaises(SystemExit) as stop:
                exec(compile(REPLAY_SCRIPT, "replay.py", "exec"), {"__name__": "__main__"})
        self.assertEqual(stop.exception.code, 0)
        return json.loads(result.read_text(encoding="utf-8"))

    def test_replay_script_reads_tree_and_saves_png(self) -> None:
        tree = [_make_action(1, "Frame", ActionFlags.PushMarker, [
            _make_action(2, "Shadow", ActionFlags.PushMarker, [_make_action(3, "Draw", ActionFlags.Drawcall)]),
            _make_action(5, "Draw", ActionFlags.Drawcall),
            _make_action(7, "Clear", ActionFlags.NoFlags)])]
        controller = _make_controller(tree)
        png = self._root / "out.png"
        result = self._exec_replay_script(controller, str(png))
        self.assertIsNone(result["error"])
        self.assertEqual(result["draw_count"], 2)
        self.assertEqual(result["event_count"], 7)
        self.assertEqual(result["list_marker"], [[1, 0, "Frame", 2, 0, 0], [2, 1, "Shadow", 1, 0, 0]])
        self.assertEqual(result["last_draw"], [5, "Draw"])
        controller.SetFrameEvent.assert_called_once_with(5, True)
        controller.Shutdown.assert_called_once_with()
        self.assertEqual(result["png"], str(png))
        self.assertTrue(png.is_file())

    def test_replay_script_measures_vertex_bytes(self) -> None:
        """그림자 드로우는 위치 스트림만, 본 패스 드로우는 속성 스트림까지 읽는다. 인스턴스 스트림(슬롯 1)과 카운터가 없는 드로우는 세지 않는다."""
        controller = _make_controller([
            _make_action(1, "Shadow", ActionFlags.PushMarker, [_make_action(2, "Draw", ActionFlags.Drawcall)]),
            _make_action(3, "Main", ActionFlags.PushMarker, [_make_action(4, "Draw", ActionFlags.Drawcall), _make_action(5, "Draw", ActionFlags.Drawcall)])])

        def make_input(slot: int, used: bool = True) -> types.SimpleNamespace:
            return types.SimpleNamespace(vertexBuffer=slot, used=used, perInstance=slot == 1)
        inputs = {2: [make_input(0), make_input(1), make_input(2, used=False)], 4: [make_input(0), make_input(1), make_input(2), make_input(2)]}
        pipeline = mock.MagicMock()
        pipeline.GetVBuffers.return_value = [types.SimpleNamespace(byteStride=stride) for stride in (12, 4, 24)]
        controller.GetPipelineState.return_value = pipeline
        controller.SetFrameEvent.side_effect = lambda event_id, force: setattr(pipeline.GetVertexInputs, "return_value", inputs[event_id])
        controller.EnumerateCounters.return_value = ["VSInvocations"]
        controller.FetchCounters.return_value = [types.SimpleNamespace(eventId=event_id, value=types.SimpleNamespace(u64=100)) for event_id in (2, 4)]
        result = self._exec_replay_script(controller, "", vertices=True)
        self.assertIsNone(result["error"])
        self.assertEqual(result["list_marker"], [[1, 0, "Shadow", 1, 100, 1200], [3, 0, "Main", 2, 100, 3600]])
        self.assertEqual(result["uncounted_draw"], 1)
        controller.EnumerateCounters.return_value = []
        self.assertIn("세지 못한다", self._exec_replay_script(controller, "", vertices=True)["error"])

    def test_replay_script_reports_errors_and_exits(self) -> None:
        result = self._exec_replay_script(_make_controller([_make_action(1, "Draw", ActionFlags.Drawcall, output="null")]), str(self._root / "out.png"))
        self.assertIsNone(result["png"])
        self.assertIn("색 출력이 없다", result["png_error"])
        broken = _make_controller([])
        broken.GetRootActions.side_effect = RuntimeError("부서짐")
        self.assertIn("부서짐", self._exec_replay_script(broken, "")["error"])
        broken.Shutdown.assert_called_once_with()
        self.assertIn("import of renderdoc", self._exec_replay_script(None, "")["error"])


if __name__ == "__main__":
    unittest.main()
