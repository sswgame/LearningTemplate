"""
`scenario_reports.py` 회귀 검사 — 이분 탐색 · 보고 판정 · 골든 여유, 진 단계 다시 돌기(--rerun-failed)가 고르는 백엔드 보고 폴더.

실행: python -X utf8 Scripts/verify/tests/test_scenario_bisect.py (CTest `Scripts.ScenarioBisect`). 임시 폴더만 쓴다.
"""

from __future__ import annotations

import contextlib
import io
import json
import os
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.automation_report_keys import ReportKind, make_scenario_report, make_test_report  # noqa: E402
from common.git import run_git_or_raise  # noqa: E402
from common.stage_report import make_stage_report_path  # noqa: E402
from verify.history_store import PARENT_REPORT_NAME, ingest, open_database  # noqa: E402
from verify.scenario_reports import (  # noqa: E402
    bisect_stages, choose_split_chain_stages, describe_code_change, describe_result, describe_stage_failures, find_first_bad_step, find_latest_per_backend_folder, list_advance_steps, minimize_stages, read_backend_chain_order, read_chain_failures, retry_failed_stages, select_failed_stages, stage_failed_in_reports, summarize_golden_margins,
)


def write_chain(folder: Path, stages_by_backend: dict[str, list[tuple[str, str | None]]], mtime: float, results: dict[str, str] | None = None) -> None:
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
    (folder / PARENT_REPORT_NAME).write_text(json.dumps(make_test_report(ReportKind.ScenarioParent, {'scenario': 'x', 'exitCode': 0}, list_backend)), encoding='utf-8')
    os.utime(folder, (mtime, mtime))


def write_reports(folder: Path, names: list[str], mtime: float) -> None:
    write_chain(folder, {'dx12': [(name, 'Passed') for name in names]}, mtime)


class FindLatestPerBackendFolderTest(unittest.TestCase):
    def test_a_later_run_of_another_chain_sharing_a_stage_is_not_chosen(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            now = time.time()
            write_reports(root / 'kitmodulereload' / 'per-backend-1', ['editor.bugreport', 'kitmodulereload'], now - 100)
            write_reports(root / 'kitmodulereload' / 'per-backend-2', ['game.testbed.boat', 'kitmodulereload'], now)
            chosen = find_latest_per_backend_folder(root, {'editor.bugreport', 'kitmodulereload'}, root / 'no-chain.log')
            self.assertEqual(chosen, root / 'kitmodulereload' / 'per-backend-1')

    def test_no_matching_folder_is_none(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            write_reports(root / 'x' / 'per-backend-1', ['game.testbed.boat'], time.time())
            self.assertIsNone(find_latest_per_backend_folder(root, {'editor.bugreport'}, root / 'no-chain.log'))


class RetryFailedStagesTest(unittest.TestCase):
    def test_code_change_is_seen_from_commit_and_files(self) -> None:
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)

            def git(*list_argument: str) -> None:
                run_git_or_raise(['-c', 'user.name=t', '-c', 'user.email=t@localhost', '-c', 'core.autocrlf=false', *list_argument], cwd=root)

            def commit(text: str, moment: str) -> None:
                (root / 'a.txt').write_text(text, encoding='utf-8')
                git('add', '.')
                with mock.patch.dict(os.environ, {'GIT_AUTHOR_DATE': moment, 'GIT_COMMITTER_DATE': moment}):
                    git('commit', '-qm', text)

            git('init', '-q', '-b', 'main')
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

            with mock.patch('verify.scenario_reports.read_scenario_name', side_effect=lambda path: path):
                self.assertEqual(retry_failed_stages(['x', 'y'], [('vk', 'y')], run, change), want_code)
            self.assertEqual(len(list_run), want_runs, (change, list_run))

    def test_full_prefix_runs_once(self) -> None:
        """앞 단계를 모두 붙인 실행(가장 긴 묶음)은 한 번만 돈다 — 이분 탐색의 첫 걸음과 같은 실행이다."""
        list_run: list[int] = []

        def run(stage_paths: list[str], stage: str, backend: str) -> bool:
            list_run.append(len(stage_paths))
            return 'c' in stage_paths[:-1]   # 혼자는 통과, 앞에 c 가 있으면 진다

        with mock.patch('verify.scenario_reports.read_scenario_name', side_effect=lambda path: path):
            self.assertEqual(retry_failed_stages(['a', 'b', 'c', 'y'], [('vk', 'y')], run, None), 1)
        self.assertEqual(list_run.count(4), 1, list_run)


class SelectDeterminismStagesTest(unittest.TestCase):
    def test_split_chain_uses_backend_log_order_or_target_alone(self) -> None:
        """나눠 주는 체인은 ctest 목록의 이웃을 앞 단계로 쓰지 않는다. 백엔드 로그에 있으면 그 순서, 없으면 대상 하나만."""
        from verify.changed_tests import DETERMINISM_BACKEND, CtestItem, select_determinism_stages
        with tempfile.TemporaryDirectory() as temp, mock.patch('verify.scenario_reports.read_scenario_name', side_effect=lambda path: 'g.' + path.split('.')[0]):
            build_dir = Path(temp)
            plain = CtestItem('Scenario.c', ('App.exe', '-scenario=a.scenario.xml,new.scenario.xml,b.scenario.xml'), '')
            assert select_determinism_stages(plain, 'new.scenario.xml', 'g.new', build_dir) == (['a.scenario.xml', 'new.scenario.xml', 'b.scenario.xml'], 1, '')
            split = CtestItem('Scenario.c', ('App.exe', '-scenario=a.scenario.xml,new.scenario.xml,b.scenario.xml', '-scenario-backend-split'), '')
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
        failed_report = {'name': 'a', 'result': 'Failed', 'reason': 'frame 5 <Expect> #3: got 2', 'failureKind': 'Assertion', 'step': ''}
        assert describe_result(failed_report) == 'Assertion - frame 5 <Expect> #3: got 2', describe_result(failed_report)
        assert describe_result({'name': 'a', 'result': 'TimedOut', 'reason': 'hang', 'failureKind': 'Hang', 'step': 's'}) == 'Hang - hang'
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
            write_chain(chain_folder, {'dx12': [('a', 'Passed'), ('b', 'Passed')], 'vk': [('a', 'Passed'), ('b', None)], 'gl': [('a', None), ('b', None)],
                                       'dx11': [('a', None), ('b', None)]}, now - 100, {'vk': 'crashed', 'gl': 'crashed', 'dx11': 'backendUnavailable'})
            write_chain(root / 'a' / 'per-backend-2', {'dx12': [('a', 'Passed')]}, now)
            write_chain(root / 'b' / 'per-backend-3', {'dx12': [('b', 'Passed')]}, now - 200)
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
        assert [(row['frames'], row['render'], row['next'], row['kind']) for row in advances] == [
            (2, False, 'Expect', 'condition'), (600, False, 'Screenshot', 'photo'), (5, True, 'Click', 'other'), (7, False, 'AdvanceSimulation', 'other'),
            (30, False, 'Expect', 'judged'), (4, False, 'Expect', 'condition')], advances


if __name__ == '__main__':
    unittest.main()
