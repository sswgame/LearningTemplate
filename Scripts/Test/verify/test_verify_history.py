"""
테스트 이력(`verify_record.py` · `changed_tests.py`) — 실행 종류 · 표지(--since) · 흔들림 판정 · 단계 시간 · changed 단계.

실행: python -X utf8 Scripts/Test/verify/test_verify_history.py (CTest `Scripts.VerifyHistory`). 빌드 · git 을 띄우지 않는다.
"""

from __future__ import annotations

import datetime
import json
import sqlite3
import sys
import tempfile
import threading
from concurrent.futures import wait
from pathlib import Path
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.app_run import read_dash, read_value, replace_value  # noqa: E402
from common.key_tables import AppExitCode, ReportType, make_scenario_report, make_test_report  # noqa: E402
from common.fixture_files import write_fixture_json  # noqa: E402
from common.content_layout import GoldenMetaError, find_golden_scenario, make_meta_path  # noqa: E402
from common.run_process import ProcessResult  # noqa: E402
from assets.asset_guid import make_source_disk_path  # noqa: E402
from verify import changed_tests  # noqa: E402
from verify.changed_tests import ChangedFile, ChangedRow, ScenarioBatch, collect_pending_paths, narrow_to_dirty, ChangedRun, SINGLE_SCENARIO_TIMEOUT_SECONDS, decide_changed, fold_scenario_failures, fold_scenario_rows, format_changed_summary, format_changed_table, list_new_references, list_passed_batch_scenarios, make_row_failures, make_editor_unit_run, make_retry_batches, make_scenario_runs, make_stage_report_path, make_unit_runs, parse_branch, parse_name_status, read_batch_rows, read_unit_rows, run_in_slots, select_editor_files, select_scenarios, select_unit_tests  # noqa: E402
from verify.affected_tests import UnitReach  # noqa: E402
from verify.ctest_items import CTEST_DEFAULT_TIMEOUT_SECONDS, CtestItem, parse_ctest_items  # noqa: E402
from verify.verify_record import QuarantineEntry, SCHEMA, compute_costs, compute_percentile, compute_stats, decide_flaky, find_flaky, format_costs, ingest, make_ctest_exclude, open_database, parse_scenario_renames, read_parent_report, read_reports, record_stage, resolve_name, summarize_build, write_build_time  # noqa: E402


def _make_parent(scenario: str, exit_code: int, list_entry: list[dict]) -> dict:
    """부모 보고(종류 ScenarioParent) — 항목은 백엔드 자식(이름 = 백엔드)."""
    return make_test_report(ReportType.ScenarioParent, {"scenario": scenario, "exitCode": exit_code, "recordMismatches": [], "stageFailures": []}, list_entry)


class VerifyHistoryTest(unittest.TestCase):
    def test_changed_selection(self) -> None:
        list_changed = parse_name_status("A\tTest/Unit/Engine/Foo/TestFoo.cpp\nM\tSource/Engine/Foo/Foo.cpp\nD\tSource/Gone.cpp\n"
                                         "M\tSource/Engine/Bar/Deep/Bar.cpp\nM\tTest/Unit/Editor/Panel/TestPanel.cpp\n"
                                         "A\tTest/Unit/Engine/Foo/Snapshots/FooTest.case.greeting.txt\nM\tSource/Engine/NoTests/X.cpp\n"
                                         "A\tTest/Unit/Game/Framework/Kits/Feature/Inv/TestInv.cpp\nM\tTest/Unit/Host/Server/TestServerOnly.cpp\n"
                                         "A\tContent/game/hub/dev/automation/g/new.scenario.xml\nM\tTest/Integration/Scenario/Fixtures/golden/dev/game/automation/g/game.g.old.view.shot.dx12.ppm\n"
                                         "M\tContent/game/hub/dev/automation/engine/rhi_swap/x.scenario.xml\nA\tContent/game/hub/dev/automation/g/sequence/pair.1.scenario.xml\n")
        assert [changed.status for changed in list_changed].count("A") == 5 and all(changed.path != "Source/Gone.cpp" for changed in list_changed), "지운 파일은 돌 것이 없다"
        # 옮기기(R100) · 옮기며 고치기(R087) · 복사(C100)는 새 경로의 바뀐 것이다 — 새것이면 새 시나리오의 결정성 실행에 든다
        list_moved = parse_name_status("R100\tContent/game/hub/dev/automation/old/a.scenario.xml\tContent/game/hub/dev/automation/new/a.scenario.xml\n"
                                       "R087\tContent/game/hub/dev/automation/old/b.scenario.xml\tContent/game/hub/dev/automation/new/b.scenario.xml\n"
                                       "C100\tContent/game/hub/dev/automation/old/c.scenario.xml\tContent/game/hub/dev/automation/new/c.scenario.xml\n")
        assert [(changed.status, changed.path) for changed in list_moved] == [("M", "Content/game/hub/dev/automation/new/a.scenario.xml"), ("M", "Content/game/hub/dev/automation/new/b.scenario.xml"),
                                                                             ("M", "Content/game/hub/dev/automation/new/c.scenario.xml")], list_moved
        # 닿음(`affected_tests.find_dependent_tests`)은 포함 관계로 센다 — 여기서는 그 결과를 손으로 준다
        map_reach = {"Test/Unit/Engine/Bar/TestBar.cpp": UnitReach(2, "Source/Engine/Bar/Deep/Bar.cpp", False), "Test/Unit/Engine/Baz/TestBaz.cpp": UnitReach(1, "Source/Engine/Foo/Foo.cpp", False),
                     "Test/Unit/Editor/Panel/TestPanel2.cpp": UnitReach(1, "Source/Engine/Foo/Foo.cpp", False),
                     "Test/Unit/Engine/Foo/TestFooBench.cpp": UnitReach(1, "Source/Engine/Foo/Foo.cpp", False)}
        # 케이스가 모두 꺼진 벤치 TU 는 `--test-run-disabled` 없이 아무것도 돌지 않아(NO_TESTS) 바뀌어도 · 닿아도 고르지 않는다. 하나라도 켜진 TU 는 고른다.
        bench_case = 'SW_TEST_CASE( FooBench, Cost, ._pTags = "bench", ._pDisabledReason = "bench" )\n{\n}\n'
        map_text = {"Test/Unit/Engine/Foo/TestFooBench.cpp": bench_case, "Test/Unit/Engine/Foo/TestFooMixed.cpp": bench_case + "SW_TEST_CASE( FooMixed, Runs )\n{\n}\n"}
        list_changed += parse_name_status("M\tTest/Unit/Engine/Foo/TestFooBench.cpp\nM\tTest/Unit/Engine/Foo/TestFooMixed.cpp\n")
        def read_text(path: str) -> str:
            return map_text.get(path, "SW_TEST_CASE( S, N )\n{\n}\n")

        map_folder, unit_selection = select_unit_tests(list_changed, map_reach, read_text)
        assert sorted(map_folder) == ["Source/Engine/Bar/TestBar.cpp", "Source/Engine/Baz/TestBaz.cpp", "Source/Engine/Foo/", "Source/Engine/Foo/TestFoo.cpp",
                                      "Source/Engine/Foo/TestFooMixed.cpp", "Source/Game/Framework/Kits/Feature/Inv/TestInv.cpp"], map_folder   # 에디터 · 서버 실행 파일 케이스는 빠진다
        assert unit_selection.dependent == ["Source/Engine/Baz/TestBaz.cpp", "Source/Engine/Bar/TestBar.cpp"], "가까운 차례"
        assert [changed.path for changed in map_folder["Source/Engine/Bar/TestBar.cpp"]] == ["Source/Engine/Bar/Deep/Bar.cpp"], "닿게 한 바뀐 파일"
        assert map_folder["Source/Engine/Foo/"][0].path.endswith(".txt"), "스냅숏은 케이스 파일 옆 폴더"
        _, limited = select_unit_tests(list_changed, map_reach, read_text, limit=1)
        assert limited.count_dropped() == 1 and limited.list_run()[-1] == "Source/Engine/Baz/TestBaz.cpp", limited

        # 골든의 시나리오는 메타의 `scenario` 칸이다(파일 이름 앞머리 `game.g.old` · `game.g.old.view` 로 짐작하지 않는다)
        golden = "Test/Integration/Scenario/Fixtures/golden/dev/game/automation/g/game.g.old.view.shot.dx12.ppm"
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            meta = root / make_meta_path(golden)
            meta.parent.mkdir(parents=True)
            (root / "Content/game/hub/dev/automation/g").mkdir(parents=True)
            (root / "Content/game/hub/dev/automation/g/old.view.scenario.xml").write_text('<Scenario name="game.g.old.view"/>', encoding="utf-8")
            meta.write_text('{\n    "scenario": "dev/game/automation/g/old.view.scenario.xml",\n    "backend": "dx12"\n}\n', encoding="utf-8")
            assert find_golden_scenario(root, golden) == "Content/game/hub/dev/automation/g/old.view.scenario.xml"
            map_scenario = select_scenarios(list_changed, lambda path: find_golden_scenario(root, path))
            meta.write_text('{\n    "backend": "dx12"\n}\n', encoding="utf-8")
            with self.assertRaises(GoldenMetaError, msg="시나리오 칸이 없는 메타는 이름으로 대신 고르지 않는다"):
                find_golden_scenario(root, golden)
            meta.unlink()
            with self.assertRaises(GoldenMetaError, msg="메타가 없는 골든"):
                find_golden_scenario(root, golden)
            meta.write_text('{\n    "scenario": "dev/game/automation/g/gone.scenario.xml"\n}\n', encoding="utf-8")
            with self.assertRaises(GoldenMetaError, msg="메타가 가리키는 시나리오가 없다(옮겼는데 메타가 따라가지 않았다)"):
                find_golden_scenario(root, golden)
        assert sorted(map_scenario) == ["dev/game/automation/engine/rhi_swap/x.scenario.xml", "dev/game/automation/g/new.scenario.xml", "dev/game/automation/g/old.view.scenario.xml",
                                        "dev/game/automation/g/sequence/pair.1.scenario.xml"], map_scenario

        def read_no_text(path: str) -> str:
            return ""
        assert [changed.path for changed in select_editor_files(list_changed, read_no_text)] == ["Test/Unit/Editor/Panel/TestPanel.cpp"], "에디터 소스"
        header_changed = [ChangedFile("M", "Source/Engine/Foo/Light.h"), ChangedFile("M", "Source/Engine/Foo/Plain.h"), ChangedFile("M", "Source/Engine/Foo/Light.cpp"),
                          ChangedFile("M", "Source/Engine/Foo/Hidden.cpp")]
        header_text = {"Source/Engine/Foo/Light.h": 'x\n    REFLECT( Meta = "Icon=Curve" )\n', "Source/Engine/Foo/Plain.h": "// REFLECT( 주석 )\n", "Source/Engine/Foo/Light.cpp": "void f();\n",
                       "Source/Engine/Foo/Hidden.cpp": 'REFLECT( Meta = "Icon=Curve" )\nclass HiddenComponent : public Component\n{\n};\n#include "Hidden.cpp.gen.inl"\n'}
        assert [changed.path for changed in select_editor_files(header_changed, lambda path: header_text[path])] == ["Source/Engine/Foo/Light.h", "Source/Engine/Foo/Hidden.cpp"], \
            "메타만 바뀐 엔진 헤더 · .cpp 안의 리플렉션 형식(.cpp.gen.inl)"
        editor_changed = [ChangedFile("M", path) for path in ("Source/Game/Framework/Plugin/Editor/X.cpp", "Content/game/hub/dev/automation/g/editor/e.scenario.xml",
                                                              "Content/editor/resource/fonts/i.glyphs.xml", "Test/Integration/Scenario/Fixtures/golden/dev/game/automation/g/editor/e.dx12.ppm")]
        assert len(select_editor_files(editor_changed, read_no_text)) == 3, "편집기 확장 · 편집기 시나리오 · 에디터 데이터(골든은 아니다)"
        # 에디터 단위 항목은 라벨로 고른다 — 이름이 바뀌어도(EditorUnit) 고르고, 이름만 같은 라벨 없는 항목은 고르지 않는다
        editor_item = CtestItem("EditorUnit", ("App.exe", "--test-editor", "-unattended", "-log-file=L/E.log", "--test-report=R/E.json"), "B/Bin", labels=("nogpu", "unit-editor"))
        editor_run = make_editor_unit_run([editor_item, CtestItem("UnitTests.Editor", ("App.exe",), "B/Bin", labels=("nogpu",))], editor_changed, Path("O"))
        assert editor_run is not None and "--test-editor" in editor_run.command, editor_run
        assert f"--test-report={Path('O') / 'EditorUnit.json'}" in editor_run.command and "--record-missing-snapshots" in editor_run.command, editor_run.command
        assert make_editor_unit_run([editor_item], [], Path("O")) is None, "에디터 쪽이 그대로면 돌지 않는다"
        with self.assertRaises(RuntimeError, msg="라벨 항목이 둘이면 어느 것인지 짐작하지 않는다"):
            make_editor_unit_run([editor_item, editor_item], editor_changed, Path("O"))
        assert make_unit_runs([editor_item], {"Source/Engine/Foo/": list_changed[:1]}, Path("O")) == [], "에디터 항목은 기능 폴더를 받지 않는다"

        unit_labels = {"name": "LABELS", "value": ["nogpu", "unit"]}
        shown = json.dumps({"tests": [
            {"name": "UnitTests", "command": ["App.exe", "--test", "-unattended", "-log-file=L/UnitTests.log", "--test-report=R/UnitTests.json"],
             "properties": [{"name": "WORKING_DIRECTORY", "value": "B/Bin"}, {"name": "TIMEOUT", "value": 600.0}, unit_labels]},
            {"name": "UnitTests.OtherWorkingFolder", "command": ["App.exe", "--test", "--test-filter=FileSystemTest.*"], "properties": [unit_labels]},
            {"name": "UnitTests.Rpg", "command": ["App.exe", "--test", "--test-source=Source/Game/Framework/Kits/Feature/Inv/,Source/Game/Samples/Rpg/"], "properties": [unit_labels]},
            {"name": "UnitTests.OnlineKits", "command": ["Bot.exe", "-test", "-test-source=Source/Game/Framework/Kits/Online/"], "properties": [unit_labels]},
            {"name": "UnitTests.NotUnit", "command": ["App.exe", "--test"], "properties": [{"name": "LABELS", "value": ["nogpu"]}]},   # 이름만 단위 꼴 — 라벨이 없으면 고르지 않는다
            {"name": "Scenario.g", "command": ["App.exe", "-scenario=dev/game/automation/g/first.scenario.xml,dev/game/automation/g/new.scenario.xml", "-scenario-keep-going",
                                               "-scenario-backends=all", "-scenario-backend-split=independent", "-unattended", "-log-file=L/Scenario.g.log"]},
            {"name": "Scenario.g.sequence.pair", "command": ["cmake", "-DAPP=App.exe",
                                                             "-DSCENARIOS=dev/game/automation/g/sequence/pair.1.scenario.xml,dev/game/automation/g/sequence/pair.2.scenario.xml",
                                                             "-P", "Run.cmake"],
             "properties": [{"name": "TIMEOUT", "value": 600}]},
            {"name": "Disabled"}]})
        list_item = parse_ctest_items(shown)
        assert [item.name for item in list_item][-1] == "Scenario.g.sequence.pair" and list_item[0].working_directory == "B/Bin"
        assert list_item[0].labels == ("nogpu", "unit"), list_item[0]
        assert list_item[0].timeout_seconds == 600 and list_item[1].timeout_seconds == CTEST_DEFAULT_TIMEOUT_SECONDS, "시한은 ctest TIMEOUT, 없으면 ctest 기본"
        by_item = {run.item: run for run in make_unit_runs(list_item, map_folder, Path("O"))}
        assert sorted(by_item) == ["UnitTests", "UnitTests.Rpg"], by_item   # 거르개 항목은 빠지고, 온라인 키트는 바뀐 폴더가 없다
        assert sorted(read_value(by_item["UnitTests"].command, "test-source").split(",")) == ["Source/Engine/Bar/TestBar.cpp", "Source/Engine/Baz/TestBaz.cpp",
                                                                                              "Source/Engine/Foo/", "Source/Engine/Foo/TestFoo.cpp", "Source/Engine/Foo/TestFooMixed.cpp"]
        assert read_value(by_item["UnitTests.Rpg"].command, "test-source") == "Source/Game/Framework/Kits/Feature/Inv/TestInv.cpp", "게임 항목은 제 폴더 아래 것만"
        unit_command = by_item["UnitTests"].command
        assert "--record-missing-snapshots" in unit_command and f"--test-report={Path('O') / 'UnitTests.json'}" in unit_command
        assert f"-log-file={Path('O') / 'UnitTests.log'}" in unit_command and "-log-file=L/UnitTests.log" not in unit_command
        assert replace_value(["Bot.exe", "-test", "-test-source=A/"], "test-source", "B/", read_dash(["Bot.exe", "-test"], "test"))[-1] == "-test-source=B/", "봇은 대시 하나"

        map_many = {f"Source/Engine/Many/TestCase{index:04}.cpp": list_changed[:1] for index in range(1500)}
        list_whole = make_unit_runs(list_item, map_many, Path("O"))
        assert [run.item for run in list_whole] == ["UnitTests"] and read_value(list_whole[0].command, "test-source") is None, "명령줄 한도를 넘으면 좁히지 않는다"

        list_scenario_run, list_batch, list_row = make_scenario_runs(list_item, {key: value for key, value in map_scenario.items() if "old.view" not in key},
                                                                     Path("B"), Path("O"), lambda path: "w-x", map_manual={"dev/game/automation/engine/rhi_swap/x.scenario.xml": "까닭"})
        _, _, list_lost_row = make_scenario_runs(list_item, {"dev/game/automation/engine/rhi_swap/x.scenario.xml": map_scenario["dev/game/automation/engine/rhi_swap/x.scenario.xml"]},
                                                 Path("B"), Path("O"), lambda path: "w-x")
        assert [row.category for row in list_lost_row] == ["NotRun"], "어느 항목도 띄우지 않는 시나리오는 실패다"
        net_item = CtestItem("Net.x", ("py",), "", 30)
        list_net_run, _, list_net_row = make_scenario_runs([net_item], {key: map_scenario["dev/game/automation/engine/rhi_swap/x.scenario.xml"] for key in ("a.scenario.xml", "b.scenario.xml")},
                                                           Path("B"), Path("O"), lambda path: "w-x", map_net={"a.scenario.xml": "Net.x", "b.scenario.xml": "Net.x"})
        assert [run.item for run in list_net_run] == ["Net.x"] and not list_net_row, "여러 프로세스 항목은 한 번만 돈다"
        # 음성 시나리오: ctest 가 실패 이유 글(PASS_REGULAR_EXPRESSION)로 판정한다. 묶음으로 돌면 보고의 "Failed" 를 실패로 적는다
        negative_shown = json.dumps({"tests": [
            {"name": "Scenario.n", "command": ["App.exe", "-scenario=dev/engine/automation/engine/negative/n.scenario.xml"],
             "properties": [{"name": "PASS_REGULAR_EXPRESSION", "value": ["<CaptureWindow> #[0-9]+: the window is not in front"]}, {"name": "TIMEOUT", "value": 300},
                            {"name": "RUN_SERIAL", "value": True}, {"name": "PROCESSORS", "value": 4}]},
            {"name": "Scenario.w", "command": ["App.exe", "-scenario=dev/engine/automation/engine/negative/w.scenario.xml"], "properties": [{"name": "WILL_FAIL", "value": True}]}]})
        list_negative_item = parse_ctest_items(negative_shown)
        assert [item.evaluated_by_output for item in list_negative_item] == [True, True] and not list_item[0].evaluated_by_output, "출력 판정 · 반대 판정을 읽는다"
        assert [(item.slots, item.is_serial) for item in list_negative_item] == [(4, True), (1, False)], "ctest 의 슬롯 · 혼자 돌기"
        list_negative_run, list_negative_batch, list_negative_row = make_scenario_runs(
            list_negative_item, {key: map_scenario["dev/game/automation/engine/rhi_swap/x.scenario.xml"] for key in ("dev/engine/automation/engine/negative/n.scenario.xml", "dev/engine/automation/engine/negative/w.scenario.xml")},
            Path("B"), Path("O"), lambda path: "w-x")
        assert not list_negative_batch and not list_negative_row, "출력 판정 항목은 묶지 않는다"
        assert [run.command for run in list_negative_run] == [["ctest", "-R", f"^Scenario\\.{name}$", "-FA", ".*", "--output-on-failure"] for name in "nw"], list_negative_run
        assert list_negative_run[0].timeout_seconds == 300 and list_negative_run[0].whole_test == "Scenario.n", "시한 · 통째로 돈 항목은 ctest 의 것"
        [new_batch] = list_batch
        command = new_batch.command
        assert read_value(command, "scenario") == "dev/game/automation/g/new.scenario.xml" and read_value(command, "scenario-backends") == "all"
        assert read_value(command, "scenario-backend-split") == "independent" and command.count("-scenario-keep-going") == 1, "새 시나리오도 항목의 나누기대로(나머지 백엔드는 주기 검증), 앞 것이 져도 뒤 것까지 돈다"
        assert "-scenario-record-missing-golden" in command and read_value(command, "scenario-report") == str(new_batch.folder / "report.json"), command
        assert any(run.command[0] == "ctest" and "^Scenario\\.g\\.sequence\\.pair$" in run.command and run.timeout_seconds == 600 for run in list_scenario_run), "쌍은 ctest 항목 그대로"
        pair_path = "dev/game/automation/g/sequence/pair.{}.scenario.xml"
        list_pair_run, _, _ = make_scenario_runs(list_item, {pair_path.format(number): [ChangedFile("M", f"Content/{number}")] for number in (1, 2)}, Path("B"), Path("O"), lambda path: "w-x")
        assert [(run.item, [changed.path for changed in run.files]) for run in list_pair_run] == [("Scenario.g.sequence.pair", ["Content/1", "Content/2"])], \
            "시나리오 둘을 띄우는 항목은 한 번만 돈다 — 두 번 띄우면 겹쳐 돌 때 상태 폴더를 함께 쓴다"
        assert new_batch.timeout_seconds == SINGLE_SCENARIO_TIMEOUT_SECONDS, "체인에서 꺼낸 하나"
        assert [row.item for row in list_row] == ["dev/game/automation/engine/rhi_swap/x.scenario.xml"] and list_row[0].category == "", "까닭이 적힌 것은 실패가 아니다"
        chain_item = next(item for item in list_item if "dev/game/automation/g/new.scenario.xml" in (read_value(item.command, "scenario") or "").split(","))
        quarantined = {chain_item.name: QuarantineEntry(chain_item.name, "흔들림", datetime.date(2099, 1, 1))}
        list_scenario_run_q, list_batch_q, list_row_q = make_scenario_runs(list_item, {key: value for key, value in map_scenario.items() if key == "dev/game/automation/g/new.scenario.xml"},
                                                                           Path("B"), Path("O"), lambda path: "w-x", quarantined)
        assert not list_scenario_run_q and not list_batch_q and len(list_row_q) == 1 and list_row_q[0].category == "" and "격리" in list_row_q[0].reason, "격리한 항목은 돌지 않고 표에 사유를 남긴다"

        def make_report(backend: str, result: str, category: str = "", step: str = "", reason: str = "") -> dict:
            return {"name": "s", "backend": backend, "result": result, "startedAtUnixMs": 1, "failureType": category, "step": step, "reason": reason}
        premise = fold_scenario_failures([make_report(backend, "Failed", "Assertion", "#3", "PiP equal") for backend in ("dx11", "dx12", "vk", "gl")])
        assert premise == [("Assertion", "PiP equal", "전제")], premise
        # 모든 백엔드가 건너뛴 새 시나리오는 통과가 아니다(needsModule 이 꺼진 모듈 — editor.net_sequence 가 "통과" 로 적혔다)
        skipped_rows = fold_scenario_rows("s", "새것", "b", {"dx12": {"result": "Skipped", "reason": "needsModule: X is not loaded"}, "vk": {"result": "Skipped", "reason": "needsModule: X is not loaded"}})
        assert [row.category for row in skipped_rows] == ["NotRun"], skipped_rows
        partial_rows = fold_scenario_rows("s", "새것", "b", {"dx12": {"result": "Passed"}, "gl": {"result": "Skipped", "reason": "no GL"}})
        assert partial_rows[0].category == "" and "건너뜀: gl" in partial_rows[0].reason, partial_rows
        # 보고를 낸 자식은 이름이 부모와 달라도 크래시가 아니다. 실제 산출물은 부모가 명령줄 이름(vk)과 자식 보고 경로를, 자식 보고가 RHI 이름(Vulkan)을 적는다.
        # 자식 보고는 이름이 아니라 부모가 적은 report 경로로 찾는다(4d8e0bd4f0 — 이름을 견주면 통과한 백엔드까지 Crash 로 셌다).
        with tempfile.TemporaryDirectory() as folder:
            child_path = Path(folder) / "p.vk.json"
            child_path.write_text(json.dumps(make_scenario_report({"name": "p", "backend": "Vulkan", "result": "Passed", "startedAtUnixMs": 80})), encoding="utf-8")
            passed_parent = Path(folder) / "p.json"
            passed_parent.write_text(json.dumps(_make_parent("p/p.scenario.xml", 0, [
                {"name": "vk", "result": "passed", "exitCode": 0, "log": "", "report": str(child_path), "startedAtUnixMs": 79,
                 "stages": [{"path": "p/p.scenario.xml", "name": "p"}]}])), encoding="utf-8")
            [passed_run] = read_parent_report(passed_parent)
            assert passed_run.stages[0].report is not None and passed_run.stages[0].report["result"] == "Passed", passed_run
            # 단계 보고는 통과인데 자식이 종료 중에 졌다(종료 중 Error → 15). 단계 표도 진 것으로 세야 한다.
            passed_parent.write_text(json.dumps(_make_parent("p/p.scenario.xml", 15, [
                {"name": "vk", "result": "unhandledLog", "exitCode": 15, "log": "", "report": str(child_path), "startedAtUnixMs": 79,
                 "stages": [{"path": "p/p.scenario.xml", "name": "p"}]}])), encoding="utf-8")
            [shutdown_run] = read_parent_report(passed_parent)
            assert shutdown_run.stages[0].report is not None and shutdown_run.stages[0].report["result"] == "Crash", shutdown_run
            assert "종료 중에 졌다(unhandledLog, 종료 코드 15)" in shutdown_run.stages[0].report["reason"], shutdown_run
        # dx11 만 건너뜀 보고를 내고 나머지가 보고 없이 죽으면 NotRun 이 아니라 백엔드마다 Crash 다(pass_visibility · vfx_gpu_mesh_slots).
        # 백엔드 · 단계 목록은 부모 보고에서 읽는다(read_parent_report) — changed · 이력 쌓기 · 다시 돌기가 같은 함수다.
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            crash_log = root / "s.dx12.log"
            crash_log.write_text("-------------- crash report files -------------\nC:/run/crash_abc.dmp\nC:/run/crash_abc.txt\n", encoding="utf-8")
            (root / "s.dx11.json").write_text(json.dumps(make_scenario_report({"name": "s", "backend": "dx11", "result": "Skipped", "reason": "no DX11 feature", "startedAtUnixMs": 50})), encoding="utf-8")

            def make_entry(backend: str, result: str, exit_code: int, log: str = "", stages: tuple[str, ...] = ("s",)) -> dict:
                return {"name": backend, "result": result, "exitCode": exit_code, "log": log, "report": str(root / f"s.{backend}.json"), "startedAtUnixMs": 40,
                        "stages": [{"path": f"p/{name}.scenario.xml", "name": name} for name in stages]}
            parent_path = root / "s.json"
            parent_path.write_text(json.dumps(_make_parent("p/s.scenario.xml", 1, [
                make_entry("dx11", "skipped", 13), make_entry("dx12", "crashed", -1073741819, str(crash_log)), make_entry("vk", "crashed", -1073741819, str(root / "none.log")),
                make_entry("gl", "backendUnavailable", 77)])), encoding="utf-8")
            by_backend = {run.backend: run.stages[0].report for run in read_parent_report(parent_path) if run.stages[0].report is not None}
            assert sorted(by_backend) == ["dx11", "dx12", "vk"], by_backend
            crash_rows = fold_scenario_rows("s", "새것", "b", by_backend)
            assert [row.category for row in crash_rows] == ["Crash", "Crash"], crash_rows
            assert "C:/run/crash_abc.dmp" in crash_rows[0].reason and str(crash_log) in crash_rows[0].reason and "덤프 없음" in crash_rows[1].reason, crash_rows
            assert decide_changed(crash_rows, [], "abc") == "CHANGED_FAILED"
            # 이력 쌓기도 같은 실행을 본다: 죽은 백엔드는 Crash 로 쌓이고, 부모가 맡긴 단계의 보고는 두 번 세지 않는다.
            # 부모 없이 혼자 돈 보고는 그대로 들고, 앞 단계가 지고 멈춘 체인(failed)의 빠진 단계는 크래시가 아니다.
            (root / "solo").mkdir()
            (root / "solo" / "r.json").write_text(json.dumps(make_scenario_report({"name": "r", "backend": "dx12", "result": "Passed", "startedAtUnixMs": 60})), encoding="utf-8")
            (root / "halt").mkdir()
            (root / "halt" / "h.vk.1.json").write_text(json.dumps(make_scenario_report({"name": "h1", "backend": "vk", "result": "Failed", "startedAtUnixMs": 70})), encoding="utf-8")
            halted = make_entry("vk", "failed", 10, stages=("h1", "h2"))
            halted["report"] = str(root / "halt" / "h.vk.json")
            (root / "halt" / "h.json").write_text(json.dumps(_make_parent("p/h1.scenario.xml,p/h2.scenario.xml", 10, [halted])), encoding="utf-8")
            list_report = read_reports([root])
            assert sorted((report["name"], report["backend"], report["result"]) for report in list_report) == [
                ("h1", "vk", "Failed"), ("r", "dx12", "Passed"), ("s", "dx11", "Skipped"), ("s", "dx12", "Crash"), ("s", "vk", "Crash")], list_report
            connection = sqlite3.connect(":memory:")
            connection.executescript(SCHEMA)
            assert ingest(connection, list_report, "c", "verify") == 5
            assert connection.execute("SELECT COUNT(*) FROM run WHERE result = 'Crash' AND startedAtUnixMs = 40").fetchone()[0] == 2, "죽은 단계는 띄운 시각을 열쇠로 쌓인다"
            old_parent = root / "old" / "o.json"
            old_parent.parent.mkdir()
            old_parent.write_text(json.dumps({"scenario": "x", "backends": [{"backend": "dx12", "result": "crashed"}]}), encoding="utf-8")
            with self.assertRaises(ValueError):
                read_parent_report(old_parent)   # 옛 앱의 부모 보고는 짐작하지 않고 멈춘다
        single = fold_scenario_failures([make_report("dx11", "Passed"), make_report("vk", "Failed", "GoldenMismatch", "#5", "1.2% differing"), make_report("gl", "Skipped")])
        assert single == [("GoldenMismatch", "1.2% differing", "백엔드 vk")], single
        assert parse_branch("Merge branch 'w-st5'") == "w-st5" and parse_branch("Merge branch 'w-a' into main") == "w-a"
        assert parse_branch("ST-1: 고친다").startswith("(직접) ")

        unit_run = ChangedRun("UnitTests", [ChangedFile("A", "Test/Unit/Engine/Foo/TestFoo.cpp")], [], "", Path("O/none.json"), 1,
                              result=ProcessResult(return_code=1, stdout="TEST_RESULT=NO_TESTS run=0 failed=0 skipped=0\n"))
        [no_tests] = read_unit_rows(unit_run, {}, lambda path: "w-u")
        assert no_tests.category == "NO_TESTS" and no_tests.change == "새것" and no_tests.branch == "w-u", no_tests
        timeout_run = ChangedRun("UnitTests", [ChangedFile("A", "Test/Unit/Engine/Foo/TestFoo.cpp")], [], "", Path("O/none.json"), 1,
                                 result=ProcessResult(return_code=AppExitCode.TimedOut, stdout="[ RUN      ] Foo.slow\n\n[ TIMEOUT  ] Foo.slow did not finish within 30000 ms - the run stops here\n"
                                                                             "TEST_RESULT=TIMEOUT run=3 failed=1 skipped=0\n"))
        [timed_out] = read_unit_rows(timeout_run, {}, lambda path: "w-u")
        assert timed_out.category == "TIMEOUT" and "Foo.slow did not finish" in timed_out.reason, "보고 없이 끊긴 실행도 멈춘 케이스를 적는다"
        with tempfile.TemporaryDirectory() as temporary:
            report_path = Path(temporary) / "UnitTests.json"
            report_path.write_text(json.dumps(make_test_report(ReportType.UnitTest, {"runCount": 2}, [
                {"name": "Foo.new", "file": "D:/repo/Test/Unit/Engine/Foo/TestFoo.cpp", "result": "Failed", "failureType": "SnapshotMissing",
                 "failures": ["TestFoo.cpp(9): no snapshot yet: recorded x"]},
                {"name": "Foo.old", "file": "D:/repo/Test/Unit/Engine/Foo/TestFoo.cpp", "result": "Passed", "failureType": "", "failures": []}])),
                encoding="utf-8")
            snapshot_run = ChangedRun("UnitTests", list_changed[:1], [], "", report_path, 1, result=ProcessResult(return_code=1))
            [missing] = read_unit_rows(snapshot_run, {changed.path: changed for changed in list_changed}, lambda path: "w-s")
        assert missing == ChangedRow("UnitTests: Foo.new", "새것", "MissingBaseline", "TestFoo.cpp(9): no snapshot yet: recorded x", "w-s"), missing
        rows = [ChangedRow("a", "새것", "", "통과", "w"), ChangedRow("b|c", "바뀐 것", "MissingBaseline", "no golden", "w")]
        table = format_changed_table(rows)
        assert table[0] == "| 항목 | 새것/바뀐 것 | 실패 종류 | 까닭 | 갈래 |" and table[3] == "| b\\|c | 바뀐 것 | MissingBaseline | no golden | w |", table
        summary = format_changed_summary([*rows, ChangedRow("q", "새것", "", "격리 `X` — r (만료 2030-01-01)", "w")])
        assert summary == [*format_changed_table(rows[1:]), "[Changed] 진 것 1 · 통과 1 · 돌지 않음 1 - 실패 요약 build/Verify/failures.md"], "표는 진 줄만, 나머지는 수"
        assert format_changed_summary(rows[:1]) == ["[Changed] 진 것 0 · 통과 1 · 돌지 않음 0"]
        [crash_failure] = make_row_failures([rows[0], ChangedRow("s", "새것", "Crash", "[백엔드 dx12] 보고 없이 끝났다 — 덤프 C:/run/a.dmp · 로그 C:/run/a.log", "w")], "p.log", "App.exe -scenario=s")
        assert (crash_failure.stage, crash_failure.backend, crash_failure.dump, crash_failure.log, crash_failure.rerun) == ("changed", "dx12", "C:/run/a.dmp", "p.log", "App.exe -scenario=s"), crash_failure
        assert make_row_failures([ChangedRow("s", "새것", "GoldenMismatch", "[전제] differs", "w")], "", "")[0].backend == "전제"
        assert list_new_references("?? Test/Integration/Scenario/Fixtures/golden/dev/game/automation/g/new.v.dx12.ppm\n?? x\n M Source/a.cpp\n"
                                   "?? Source/E/Tests/Snapshots/A.b.txt\n?? Content/game/hub/dev/automation/g/golden/old.v.dx12.ppm\n") == \
            ["Source/E/Tests/Snapshots/A.b.txt", "Test/Integration/Scenario/Fixtures/golden/dev/game/automation/g/new.v.dx12.ppm"]
        assert decide_changed(rows[:1], [], "abc") == "CHANGED_OK=abc"
        assert decide_changed(rows, [], "abc") == "CHANGED_FAILED" and decide_changed(rows[:1], ["x"], "abc") == "CHANGED_FAILED", "실패 · 처음 쓴 기준 파일은 멈춘다"

    def test_changed_scenario_batches(self) -> None:
        """같은 항목의 시나리오를 한 프로세스로 묶고, 표 · Crash 판정은 시나리오마다 나눈다. 중간에 죽은 자식의 남은 단계는 그 백엔드에서 다시 돈다."""
        item = CtestItem("Scenario.c", ("App.exe", "-scenario=p/a.scenario.xml,p/b.scenario.xml,p/c.scenario.xml", "-scenario-keep-going", "-scenario-backends=all",
                                        "-scenario-backend-slots=1", "-unattended", "-log-file=L/c.log"), "B/Bin", 900)
        changed = [ChangedFile("A", "Content/p/x.scenario.xml")]
        map_scenario = {f"p/{name}.scenario.xml": changed for name in ("c", "a", "b")}
        _, list_pair, _ = make_scenario_runs([item], map_scenario, Path("B"), Path("O"), lambda path: "w", batch_size=2)
        assert [read_value(batch.command, "scenario") for batch in list_pair] == ["p/a.scenario.xml,p/b.scenario.xml", "p/c.scenario.xml"], "체인 순서로 묶는다"
        assert read_value(list_pair[0].command, "scenario-backend-slots") == "1", "슬롯은 항목 것 그대로"
        assert list_pair[0].timeout_seconds == SINGLE_SCENARIO_TIMEOUT_SECONDS + 300 and list_pair[1].timeout_seconds == SINGLE_SCENARIO_TIMEOUT_SECONDS
        assert make_stage_report_path(Path("F/report.vk.json"), 1, 3) == Path("F/report.vk.2.json") and make_stage_report_path(Path("F/report.vk.json"), 0, 1) == Path("F/report.vk.json")

        def stage(name: str, backend: str, result: str = "Passed") -> dict:
            return make_scenario_report({"name": name, "backend": backend, "result": result, "startedAtUnixMs": 1, "failureType": "", "step": "", "reason": ""})

        with tempfile.TemporaryDirectory() as temporary:
            _, [batch], _ = make_scenario_runs([item], map_scenario, Path("B"), Path(temporary), lambda path: "w", batch_size=3)
            folder = batch.folder
            # dx12 자식은 b 에서 죽었고(a 보고만), vk 는 셋 다 통과했다
            def entry(backend: str, result: str, exit_code: int | None, report_folder: Path, names: str) -> dict:
                return {"name": backend, "result": result, "exitCode": exit_code, "log": "", "report": str(report_folder / f"report.{backend}.json"), "startedAtUnixMs": 1,
                        "stages": [{"path": f"p/{name}.scenario.xml", "name": name} for name in names]}

            write_fixture_json(folder / "report.json", _make_parent("p/a.scenario.xml,p/b.scenario.xml,p/c.scenario.xml", 1, [
                entry("dx12", "crashed", -1073741819, folder, "abc"), entry("vk", "passed", 0, folder, "abc")]))
            write_fixture_json(folder / "report.dx12.1.json", stage("a", "DirectX12"))
            for index, name in enumerate("abc"):
                write_fixture_json(folder / f"report.vk.{index + 1}.json", stage(name, "Vulkan"))
            batch.result = ProcessResult(return_code=1)
            [retry] = make_retry_batches(batch)
            assert read_value(retry.command, "scenario") == "p/c.scenario.xml" and read_value(retry.command, "scenario-backends") == "dx12", "죽은 단계 다음부터 그 백엔드만"
            write_fixture_json(retry.folder / "report.json", _make_parent("p/c.scenario.xml", 0, [entry("dx12", "passed", 0, retry.folder, "c")]))
            write_fixture_json(retry.folder / "report.dx12.json", stage("c", "DirectX12"))
            retry.result = ProcessResult(return_code=0)
            assert make_retry_batches(retry) == []
            batch.list_retry = [retry]
            rows = read_batch_rows(batch, lambda path: "w")
            assert [(row.item, row.category) for row in rows] == [("p/a.scenario.xml", ""), ("p/b.scenario.xml", "Crash"), ("p/c.scenario.xml", "")], rows
            assert "dx12" in rows[1].reason and "dx12" in rows[2].reason and "vk" in rows[2].reason, rows   # 줄의 백엔드는 부모가 적은 명령줄 이름이다

            # 단계 보고가 모두 통과여도 백엔드 사이 기록이 다르면 그 시나리오가 진다(통과로 적으면 같은 sha 의 gpu-release 가 그 단계를 뺀다)
            _, [mismatch], _ = make_scenario_runs([item], map_scenario, Path("B"), Path(temporary) / "mismatch", lambda path: "w", batch_size=3)
            parent = _make_parent("p/a.scenario.xml,p/b.scenario.xml,p/c.scenario.xml", 10, [entry(backend, "passed", 0, mismatch.folder, "abc") for backend in ("dx12", "vk")])
            parent["run"]["recordMismatches"] = ["p/b.scenario.xml: record #1 'frame 3 Score': dx12=1 vk=2"]
            write_fixture_json(mismatch.folder / "report.json", parent)
            for index, name in enumerate("abc"):
                write_fixture_json(mismatch.folder / f"report.dx12.{index + 1}.json", stage(name, "DirectX12"))
                write_fixture_json(mismatch.folder / f"report.vk.{index + 1}.json", stage(name, "Vulkan"))
            mismatch.result = ProcessResult(return_code=10)
            mismatch_rows = read_batch_rows(mismatch, lambda path: "w")
            assert [(row.item, row.category) for row in mismatch_rows] == [("p/a.scenario.xml", ""), ("p/b.scenario.xml", "RecordMismatch"), ("p/c.scenario.xml", "")], mismatch_rows
            assert list_passed_batch_scenarios([mismatch], {id(mismatch): mismatch_rows}) == ["p/a.scenario.xml", "p/c.scenario.xml"]

            # 초기화에서 끝난 백엔드는 다시 돌지 않고 모든 단계를 그 까닭으로 적는다(벌칸 레이어가 열리지 않을 때 시나리오 수만큼 겹쳐 돌았다)
            _, [dead], _ = make_scenario_runs([item], map_scenario, Path("B"), Path(temporary) / "dead", lambda path: "w", batch_size=3)
            write_fixture_json(dead.folder / "report.json", _make_parent("p/a.scenario.xml,p/b.scenario.xml,p/c.scenario.xml", 1, [
                entry("dx12", "passed", 0, dead.folder, "abc"), entry("vk", "initializationFailed", 17, dead.folder, "abc")]))
            for index, name in enumerate("abc"):
                write_fixture_json(dead.folder / f"report.dx12.{index + 1}.json", stage(name, "DirectX12"))
            dead.result = ProcessResult(return_code=1)
            assert make_retry_batches(dead) == []
            dead_rows = read_batch_rows(dead, lambda path: "w")
            assert [(row.item, row.category) for row in dead_rows] == [(f"p/{name}.scenario.xml", "Crash") for name in "abc"], dead_rows
            write_fixture_json(dead.folder / "report.json", _make_parent("p/a.scenario.xml,p/b.scenario.xml,p/c.scenario.xml", 1, [entry("vk", "initializationFailed", 17, dead.folder, "abc")]))
            assert make_retry_batches(dead) == [], "모든 백엔드가 초기화에서 끝났다"

            # 부모가 시한에 끊겼다(자식을 띄울 때 쓴 보고가 남는다) — 처음 빠진 단계는 Hang, 뒤 단계는 다시 돌기가 맡는다
            _, [cut], _ = make_scenario_runs([item], {"p/a.scenario.xml": changed, "p/b.scenario.xml": changed}, Path("B"), Path(temporary) / "cut", lambda path: "w", batch_size=2)
            write_fixture_json(cut.folder / "report.json", _make_parent("p/a.scenario.xml,p/b.scenario.xml", 10, [entry("vk", "unfinished", None, cut.folder, "ab")]))
            write_fixture_json(cut.folder / "report.vk.1.json", stage("a", "Vulkan"))
            cut.result = ProcessResult(return_code=-1, timed_out=True)
            assert make_retry_batches(cut) == [], "끊긴 단계가 마지막이면 다시 돌 것이 없다"
            cut_rows = read_batch_rows(cut, lambda path: "w")
            assert [(row.item, row.category) for row in cut_rows] == [("p/a.scenario.xml", ""), ("p/b.scenario.xml", "Hang")], cut_rows

            # 백엔드를 고르지 않은 체인(창 닫기 같은 한 백엔드 시나리오)은 부모 없이 단계 보고 하나를 report.json 에 남긴다 — 다시 돌 것이 없다
            _, [single], _ = make_scenario_runs([item], {"p/a.scenario.xml": changed}, Path("B"), Path(temporary) / "single", lambda path: "w", batch_size=1)
            write_fixture_json(single.folder / "report.json", stage("a", "DirectX12"))
            single.result = ProcessResult(return_code=1)
            assert make_retry_batches(single) == [], "단계 보고 하나를 부모 보고로 읽다 멈추지 않는다"
            single_rows = read_batch_rows(single, lambda path: "w")
            assert [(row.item, row.category) for row in single_rows] == [("p/a.scenario.xml", "")], "통과한 한 백엔드 체인을 '보고가 없다' 로 세지 않는다"

    def test_changed_scenarios_keep_declared_split(self) -> None:
        """새 · 바뀐 시나리오는 체인의 백엔드 나누기대로(판정이 백엔드에 달린 것은 App 이 나누기에서도 모두에게 준다), --full 과 주기 검증은 모든 백엔드에서 돈다. 나눈 자식의 단계는 부모 보고가 적은 그 자식의 목록으로 읽는다."""
        list_path = [f"dev/game/automation/p/{name}.scenario.xml" for name in "abcd"]
        item = CtestItem("Scenario.s", ("App.exe", f"-scenario={','.join(list_path)}", "-scenario-backends=all", "-scenario-backend-split=independent", "-unattended"), "B/Bin", 900)
        map_changed = {path: [ChangedFile("M", make_source_disk_path(path))] for path in list_path}
        map_changed[list_path[1]] = [ChangedFile("A", make_source_disk_path(list_path[1]))]
        map_changed[list_path[2]] = [ChangedFile("A", "Test/Integration/Scenario/Fixtures/golden/p/c.dx12.ppm")]   # 골든만 새것이면 바뀐 것이다

        def make_batches(folder: Path, map_scenario: dict[str, list[ChangedFile]], every_backend: bool = False) -> list[ScenarioBatch]:
            return make_scenario_runs([item], map_scenario, Path("B"), folder, lambda path: "w", batch_size=4, every_backend=every_backend)[1]

        def list_split(list_batch: list[ScenarioBatch]) -> list[tuple[str | None, str | None]]:
            return [(read_value(batch.command, "scenario"), read_value(batch.command, "scenario-backend-split")) for batch in list_batch]

        list_batch = make_batches(Path("O"), map_changed)
        assert list_split(list_batch) == [(",".join(list_path), "independent")], "새 시나리오(b)도 나누기가 남는다 — 따로 묶어 모든 백엔드로 돌지 않는다"
        list_small = make_scenario_runs([item], map_changed, Path("B"), Path("O"), lambda path: "w", batch_size=3)[1]
        assert list_split(list_small) == [(",".join(list_path[:3]), "independent"), (list_path[3], "independent")] and len({batch.folder for batch in list_small}) == 2, "묶음마다 제 폴더"
        assert list_split(make_batches(Path("O"), map_changed, every_backend=True)) == [(",".join(list_path), None)], "--full · 주기 검증은 나누지 않는다"
        # 체인을 두 몫(모든 백엔드 · 하나씩)의 ctest 항목으로 가른 구성: 같은 목록을 든 항목이 둘이어도 묶음은 하나이고 두 몫을 다 돈다
        every_part = CtestItem("Scenario.s", (*item.command[:-2], "-scenario-backend-split=every-backend", "-unattended"), "B/Bin", 900, slots=4)
        one_part = CtestItem("Scenario.s.onebackend", (*item.command[:-2], "-scenario-backend-split=one-backend", "-scenario-backend-slots=2", "-unattended"), "B/Bin", 900, slots=2)
        list_part_batch = make_scenario_runs([every_part, one_part], map_changed, Path("B"), Path("O"), lambda path: "w", batch_size=4)[1]
        assert list_split(list_part_batch) == [(",".join(list_path), "independent")] and list_part_batch[0].item is every_part, "먼저 등록한 항목 하나로 묶고 나누기는 independent 다"

        def write_stage(path: Path, name: str, backend: str, result: str = "Passed") -> None:
            write_fixture_json(path, make_scenario_report({"name": name, "backend": backend, "result": result, "startedAtUnixMs": 1, "failureType": "", "step": "", "reason": ""}))

        def make_entry(folder: Path, backend: str, result: str, exit_code: int, names: str) -> dict:
            return {"name": backend, "result": result, "exitCode": exit_code, "log": "", "report": str(folder / f"report.{backend}.json") if names else "", "startedAtUnixMs": 1,
                    "stages": [{"path": f"dev/game/automation/p/{name}.scenario.xml", "name": name} for name in names]}

        map_known = {path: [ChangedFile("M", make_source_disk_path(path))] for path in list_path}
        with tempfile.TemporaryDirectory() as temporary:
            # a 는 네 백엔드에 달린 시나리오, b · c · d 는 하나씩. dx11 은 a 에서 죽어 b 를 못 돌았고 vk 는 d 하나만 졌다. gl 은 맡은 것이 없다
            [batch] = make_batches(Path(temporary), map_known)
            write_fixture_json(batch.folder / "report.json", _make_parent(",".join(list_path), 1, [
                make_entry(batch.folder, "dx11", "crashed", -1073741819, "ab"), make_entry(batch.folder, "dx12", "passed", 0, "ac"),
                make_entry(batch.folder, "vk", "failed", 10, "d"), make_entry(batch.folder, "gl", "skipped", 13, "")]))
            write_stage(batch.folder / "report.dx12.1.json", "a", "DirectX12")
            write_stage(batch.folder / "report.dx12.2.json", "c", "DirectX12")
            write_stage(batch.folder / "report.vk.json", "d", "Vulkan", "Failed")   # 단계가 하나인 자식의 보고에는 번호가 없다
            batch.result = ProcessResult(return_code=1)
            [retry] = make_retry_batches(batch)
            assert list_split([retry]) == [(list_path[1], None)] and read_value(retry.command, "scenario-backends") == "dx11", "죽은 자식이 맡았던 나머지만 그 백엔드에서"
            write_fixture_json(retry.folder / "report.json", _make_parent(list_path[1], 0, [make_entry(retry.folder, "dx11", "passed", 0, "b")]))
            write_stage(retry.folder / "report.dx11.json", "b", "DirectX11")
            retry.result = ProcessResult(return_code=0)
            batch.list_retry = [retry]
            rows = read_batch_rows(batch, lambda path: "w")
            assert [(row.item, bool(row.category)) for row in rows] == [(list_path[0], True), (list_path[1], False), (list_path[2], False), (list_path[3], True)], rows
            assert rows[1].reason == "통과 — dx11" and rows[2].reason == "통과 — dx12" and rows[0].category == "Crash", rows

            # 초기화에서 끝난 백엔드는 제가 맡은 시나리오만 진다
            [dead] = make_batches(Path(temporary) / "dead", map_known)
            write_fixture_json(dead.folder / "report.json", _make_parent(",".join(list_path), 1, [
                make_entry(dead.folder, "dx12", "passed", 0, "ac"), make_entry(dead.folder, "vk", "initializationFailed", 17, "bd")]))
            write_stage(dead.folder / "report.dx12.1.json", "a", "DirectX12")
            write_stage(dead.folder / "report.dx12.2.json", "c", "DirectX12")
            assert make_retry_batches(dead) == []
            assert [row.category for row in read_batch_rows(dead, lambda path: "w")] == ["", "Crash", "", "Crash"]

    def test_changed_runs_overlap_like_ctest(self) -> None:
        """CMake 선언대로 겹친다 — 슬롯이 남으면 다른 항목과, 백엔드마다 실행하는 체인은 저 자신과도. 혼자 돌기 · 잠금 · DEPENDS · 슬롯 부족은 겹치지 않는다. 모두 한 번씩 돈다."""
        backends = ("App.exe", "-scenario-backends=all")

        def make_item(name: str, slots: int = 1, command: tuple[str, ...] = (), **options: object) -> CtestItem:
            return CtestItem(name, command, "", slots=slots, **options)

        def run(list_item: list[CtestItem], slot_count: int) -> tuple[set[frozenset[str]], int]:
            """(함께 돈 이름 쌍, 함께 돈 최대 슬롯)."""
            lock, list_running, list_seen, set_pair, peak = threading.Lock(), [], [], set(), [0]
            # 한 차례에 띄운 실행은 모두 시작한 뒤에 함께 놓아 준다. 잠(0.05 초)으로 겹침을 기다리면 부하가 걸린 기계에서 먼저 띄운 실행이 끝난 뒤에야 다음 실행이 시작해 겹친 쌍이 빠졌다.
            registered, list_release, set_launched = threading.Semaphore(0), [threading.Event()], set()

            def execute(job: int) -> None:
                with lock:
                    release = list_release[-1]
                    item = list_item[job]
                    list_seen.append(job)
                    set_pair.update(frozenset((item.name, other.name)) for other in list_running)
                    list_running.append(item)
                    peak[0] = max(peak[0], sum(other.slots for other in list_running))
                registered.release()
                release.wait()
                with lock:
                    list_running.remove(item)

            def wait_after_start(map_running: dict, return_when: str) -> object:
                for future in map_running.keys() - set_launched:
                    set_launched.add(future)
                    registered.acquire()
                with lock:
                    list_release[-1].set()
                    list_release.append(threading.Event())
                return wait(map_running, return_when=return_when)

            with mock.patch.object(changed_tests, "wait", wait_after_start):
                run_in_slots(range(len(list_item)), list_item.__getitem__, slot_count, execute)
            assert sorted(list_seen) == list(range(len(list_item))), "빠지거나 두 번 돈 것이 없다"
            return set_pair, peak[0]

        def pair(first: str, second: str) -> frozenset[str]:
            return frozenset((first, second))

        hub = make_item("hub", 4, backends)
        set_pair, peak = run([hub, hub, hub, make_item("desktop", is_serial=True), make_item("shooter")], 8)
        assert pair("hub", "hub") in set_pair and peak == 8, (set_pair, peak)
        assert not any("desktop" in names for names in set_pair), set_pair
        sequential = make_item("shooter", command=(*backends, "-scenario-backend-slots=1"))
        state = make_item("sequence", command=("cmake", "-P", "Run.cmake"))
        set_pair, _ = run([sequential, sequential, state, state], 8)
        assert set_pair == {pair("shooter", "sequence")}, ("차례 체인 · 상태 폴더를 쓰는 항목은 저 자신과 겹치지 않는다", set_pair)
        set_pair, _ = run([make_item("a", locks=("port",)), make_item("b", locks=("port",)), make_item("cook"), make_item("c", depends=("cook",))], 8)
        assert set_pair.isdisjoint({pair("a", "b"), pair("cook", "c")}) and pair("a", "cook") in set_pair, set_pair
        _, peak = run([hub, make_item("editor", 4, backends), make_item("small")], 1)
        assert peak == 4, "슬롯이 모자라도 하나씩은 돈다"

        def fail(job: int) -> None:
            raise RuntimeError(f"job {job}")
        with self.assertRaisesRegex(RuntimeError, "job 0"):
            run_in_slots([0], [hub].__getitem__, 6, fail)

        shown = json.dumps({"tests": [{"name": "t", "command": ["App"], "properties": [{"name": "RESOURCE_LOCK", "value": ["port"]}, {"name": "DEPENDS", "value": ["cook"]}]}]})
        assert [(item.locks, item.depends) for item in parse_ctest_items(shown)] == [(("port",), ("cook",))]

    def test_changed_batch_backend_split(self) -> None:
        """백엔드 나누기를 지킨 묶음: 단계는 자식 목록의 자리가 아니라 부모 보고가 적은 경로로 찾고, 다시 돌기는 그 자식이 맡은 것만 돈다."""
        item = CtestItem("Scenario.c", ("App.exe", "-scenario=p/a.scenario.xml,p/b.scenario.xml,p/c.scenario.xml,p/d.scenario.xml", "-scenario-keep-going", "-scenario-backends=all",
                                        "-scenario-backend-split=independent"), "B/Bin", 1200)
        changed = [ChangedFile("M", "Content/p/x.scenario.xml")]

        def entry(backend: str, result: str, exit_code: int, report_folder: Path, names: str) -> dict:
            return {"name": backend, "result": result, "exitCode": exit_code, "log": "", "report": str(report_folder / f"report.{backend}.json"), "startedAtUnixMs": 1,
                    "stages": [{"path": f"p/{name}.scenario.xml", "name": name} for name in names]}

        def stage(name: str) -> dict:
            return make_scenario_report({"name": name, "backend": "x", "result": "Passed", "startedAtUnixMs": 1, "failureType": "", "step": "", "reason": ""})

        with tempfile.TemporaryDirectory() as temporary:
            _, [batch], _ = make_scenario_runs([item], {f"p/{name}.scenario.xml": changed for name in "abcd"}, Path("B"), Path(temporary), lambda path: "w", batch_size=4)
            # a 는 모든 백엔드, b · d 는 dx12, c 는 vk. gl 은 이 기계에서 열리지 않고 dx11 은 맡은 것이 a 뿐이다. dx12 는 b 에서 죽었다
            write_fixture_json(batch.folder / "report.json", _make_parent("p/a.scenario.xml,p/b.scenario.xml,p/c.scenario.xml,p/d.scenario.xml", 1, [
                entry("dx11", "passed", 0, batch.folder, "a"), entry("dx12", "crashed", -1073741819, batch.folder, "abd"), entry("vk", "passed", 0, batch.folder, "ac"),
                entry("gl", "backendUnavailable", 77, batch.folder, "a")]))
            write_fixture_json(batch.folder / "report.dx11.json", stage("a"))   # 맡은 것이 하나면 번호가 없다
            write_fixture_json(batch.folder / "report.dx12.1.json", stage("a"))
            write_fixture_json(batch.folder / "report.vk.1.json", stage("a"))
            write_fixture_json(batch.folder / "report.vk.2.json", stage("c"))
            batch.result = ProcessResult(return_code=1)
            [retry] = make_retry_batches(batch)
            assert read_value(retry.command, "scenario") == "p/d.scenario.xml" and read_value(retry.command, "scenario-backends") == "dx12", "죽은 자식이 맡은 남은 단계만"
            assert read_value(retry.command, "scenario-backend-split") is None, "한 백엔드로 다시 돌 때는 나누지 않는다"
            write_fixture_json(retry.folder / "report.json", _make_parent("p/d.scenario.xml", 0, [entry("dx12", "passed", 0, retry.folder, "d")]))
            write_fixture_json(retry.folder / "report.dx12.json", stage("d"))
            retry.result = ProcessResult(return_code=0)
            batch.list_retry = [retry]
            rows = read_batch_rows(batch, lambda path: "w")
            assert [(row.item, row.category, row.reason.split(" — ")[-1]) for row in rows if row.category == ""] == [
                ("p/a.scenario.xml", "", "dx11,dx12,vk"), ("p/c.scenario.xml", "", "vk"), ("p/d.scenario.xml", "", "dx12")], rows
            assert [(row.item, row.category) for row in rows if row.category] == [("p/b.scenario.xml", "Crash")], rows

            # 맡은 백엔드를 열 수 없으면 한 번도 돌지 않은 것이다 — 통과로 세지 않는다
            _, [closed], _ = make_scenario_runs([item], {"p/a.scenario.xml": changed}, Path("B"), Path(temporary) / "closed", lambda path: "w", batch_size=4)
            write_fixture_json(closed.folder / "report.json", _make_parent("p/a.scenario.xml", 77, [entry("gl", "backendUnavailable", 77, closed.folder, "a")]))
            closed.result = ProcessResult(return_code=77)
            [closed_row] = read_batch_rows(closed, lambda path: "w")
            assert closed_row.category == "NotRun" and "gl" in closed_row.reason and make_retry_batches(closed) == [], closed_row

    def test_changed_incremental(self) -> None:
        """앞 실행의 진 기록: 앞 실행 뒤 바뀐 파일과 못 끝낸 몫만 보고, 기록이 없거나 어긋나면 전부 본다. 진 실행의 파일만 못 끝낸 몫이 된다."""
        file_a, file_b, file_c = (ChangedFile("M", f"Source/{name}.cpp") for name in "ABC")
        list_all = [file_a, file_b, file_c]
        record = ("sha1", ("Source/B.cpp",))
        assert narrow_to_dirty(list_all, None, None) == (list_all, ""), "기록이 없으면 전부다"
        assert narrow_to_dirty(list_all, record, None)[0] == list_all, "기준 · 계보가 어긋나(list_since 가 None)면 전부다"
        narrowed, note = narrow_to_dirty(list_all, record, ["Source/C.cpp"])
        assert narrowed == [file_b, file_c] and "전부 보려면 --full" in note, "앞 실행 뒤 바뀐 것(C)과 못 끝낸 몫(B)만 남고 A 는 앞 실행에서 통과해 빠진다"
        assert narrow_to_dirty(list_all, ("sha1", ()), [])[0] == [], "통과로 끝났고 그 뒤 바뀐 것이 없으면 볼 것이 없다"
        assert narrow_to_dirty([file_a], ("sha1", ()), ["Source/Gone.cpp"])[0] == [], "기준 뒤 바뀐 목록에 없는 파일은 되살리지 않는다"

        item = CtestItem("Scenario.p", ("App", "-scenario=a,b"), "B")
        passed_run = ChangedRun("UnitTests", [file_a], [], "B", Path("o"), 1)
        failed_run = ChangedRun("p/b.scenario.xml", [file_b], [], "B", Path("o"), 1)
        batch = ScenarioBatch(item, [("p/a.scenario.xml", [file_c]), ("p/b.scenario.xml", [file_c])], [], Path("f"), 1)
        failed_row = ChangedRow("p/b.scenario.xml", "바뀐 것", "Crash", "x", "w")
        map_row = {id(passed_run): [ChangedRow("UnitTests", "바뀐 것", "", "", "w")], id(failed_run): [failed_row], id(batch): [failed_row]}
        assert collect_pending_paths([passed_run, failed_run], [batch], map_row) == ["Source/B.cpp", "Source/C.cpp"], "진 줄이 있는 실행과 묶음을 고른 파일만이다(통과한 실행의 A 는 뺀다)"
        assert collect_pending_paths([passed_run], [], map_row) == [], "다 통과면 못 끝낸 몫이 없다"

    def test_build_time_summary(self) -> None:
        """그래프의 산출물마다 마지막 기록만, 산출물 여럿인 명령은 한 번만 세고, 차이는 같은 프리셋의 앞 커밋과 낸다."""
        targets = ("Source/Core/CMakeFiles/Core.dir/A.cpp.obj: CXX_COMPILER__Core_unscanned_Release\n"
                   "Source/Engine/CMakeFiles/Engine.dir/cmake_pch.cxx.pch: CXX_COMPILER__Engine_unscanned_Release\n"
                   "Bin/Engine.dll: CXX_SHARED_LIBRARY_LINKER__Engine_Release\n"
                   "Intermediate/Lib/Engine.lib: CXX_SHARED_LIBRARY_LINKER__Engine_Release\n"
                   "table.json: CUSTOM_COMMAND\n"
                   "clean: CLEAN\n")
        log = ("# ninja log v7\n"
               "0\t9000\t1\tSource/Core/CMakeFiles/Core.dir/A.cpp.obj\taa\n"
               "0\t2000\t2\tSource/Core/CMakeFiles/Core.dir/A.cpp.obj\taa\n"
               "0\t3000\t1\tSource/Engine/CMakeFiles/Engine.dir/cmake_pch.cxx.pch\tbb\n"
               "5\t8005\t1\tBin/Engine.dll\tcc\n"
               "5\t8005\t1\tIntermediate/Lib/Engine.lib\tcc\n"
               "0\t500\t1\ttable.json\tdd\n"
               "0\t7000\t1\tSource/Core/CMakeFiles/Core.dir/Deleted.cpp.obj\tee\n")
        summary = summarize_build(log, targets)
        self.assertEqual(summary["totals"], {"compile": [5000, 2], "link": [8000, 1], "other": [500, 1]}, "다시 지은 기록이 이기고 지운 소스는 빠진다")
        self.assertEqual(summary["targets"], {"Core": 2000, "Engine": 3000})
        self.assertEqual(summary["units"], {"Engine/cmake_pch.cxx": 3000, "Core/A.cpp": 2000})

        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            (root / "build/P").mkdir(parents=True)
            ninja_log = root / "build/P/.ninja_log"
            summary_log = root / "build/P/Testing/Logs/verify.buildtime.log"
            ninja_log.write_text(log, encoding="utf-8")
            self.assertIn("앞 요약 없음", write_build_time(root, "P", "a", targets))
            ninja_log.write_text(log + "0\t6000\t3\tSource/Core/CMakeFiles/Core.dir/A.cpp.obj\taa\n", encoding="utf-8")
            for attempt in range(2):   # 같은 커밋을 다시 지어도 견주는 상대는 앞 커밋이다
                line = write_build_time(root, "P", "b", targets)
                self.assertIn("컴파일 9.0 초 (+4.0) 2 개 (+0)", line, f"{attempt}")
            text = summary_log.read_text(encoding="utf-8")
            self.assertIn("(+4.0)  Core/A.cpp", text)
            self.assertIn("[타깃 차이 상위]\n      +4.0  Core\n", text, "바뀌지 않은 타깃은 차이 목록에 없다")
            (root / "build/Q").mkdir()
            (root / "build/Q/.ninja_log").write_text(log, encoding="utf-8")
            self.assertIn("앞 요약 없음", write_build_time(root, "Q", "c", targets), "프리셋끼리 견주지 않는다")

    def test_open_database_renames_old_run_type_column(self) -> None:
        """옛 열 이름으로 쌓인 이력은 잃지 않고 열 이름만 바뀐다."""
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "history.sqlite"
            old = sqlite3.connect(path)
            old.executescript(SCHEMA.replace("runType", "runKind"))
            old.execute("INSERT INTO run VALUES ('s', 'dx12', '', 'Passed', 0, 1, 1, 'c1', 'verify')")
            old.commit()
            old.close()
            connection = open_database(path)
            assert list(connection.execute("SELECT runType FROM run")) == [("verify",)]
            connection.close()

    def test_types_flaky_and_slow(self) -> None:
        """실행 종류 · 흔들림 · 느려짐 · 단계 시간."""
        connection = sqlite3.connect(":memory:")
        connection.executescript(SCHEMA)
        old = [{"name": "s", "result": "Failed", "startedAtUnixMs": 10, "backend": "dx12"}]
        new = [{"name": "s", "result": result, "startedAtUnixMs": started, "backend": "dx12"} for result, started in (("Passed", 100), ("Failed", 101))]
        assert ingest(connection, old + new, "c1", "verify", since_unix_ms=100) == 3
        assert sorted(connection.execute("SELECT commitSha, runType FROM run")) == [("", "manual"), ("c1", "verify"), ("c1", "verify")], "표지 앞의 보고는 손 실행"
        flaky, group_count = find_flaky(connection, 20, set())
        assert flaky == [("s", "dx12", "c1")] and group_count == 1, (flaky, group_count)
        assert find_flaky(connection, 20, {"s"})[0] == [], "격리한 이름은 빠진다"
        assert decide_flaky(flaky, group_count, 0.01, 20)[0] is False and decide_flaky([], 100, 0.01, 20) == (True, "FLAKY=0 rate=0.00% limit=1.00% groups=100 commits<=20")
        assert ingest(connection, [{"name": "s", "result": "Failed", "startedAtUnixMs": 200, "backend": "dx12"}], "c2", "rerun") == 1
        assert find_flaky(connection, 20, set())[1] == 1, "다시 돌리기는 흔들림 판정에 들지 않는다"
        record_stage(connection, "cpu", "c", "passed", 100.0, 1)
        assert connection.execute("SELECT seconds FROM stage WHERE name = 'cpu'").fetchall() == [(100.0,)]

    def test_statistics_and_costs(self) -> None:
        connection = sqlite3.connect(":memory:")
        connection.executescript(SCHEMA)
        list_report = [{"name": "a", "result": result, "startedAtUnixMs": index, "milliseconds": wall, "backend": "dx12"}
                      for index, (result, wall) in enumerate([("Passed", 100), ("Failed", 4), ("Passed", 100), ("Passed", 100),
                                                              ("Passed", 300), ("Passed", 300), ("Passed", 300)])]
        assert ingest(connection, list_report, "abc", "verify") == 7 and ingest(connection, list_report, "abc", "verify") == 0, "같은 보고는 한 번만"
        [stats] = compute_stats(connection, 3)
        assert stats.failures == 1 and abs(stats.flakiness - 2 / 6) < 1e-9, "흔들림 = 바뀐 횟수 / (실행 - 1)"
        assert stats.get_trend() == 3.0, "통과한 실행만 반으로 나눈 최근 p95 / 앞 p95 — 4 ms 에 진 실행은 앞 절반을 끌어내리지 않는다"
        # 손 실행은 다른 코드 · 부하에서 돌아 통계에 넣지 않는다.
        assert ingest(connection, [{"name": "a", "result": "Failed", "startedAtUnixMs": 100, "milliseconds": 1, "backend": "dx12"}], "", "manual") == 1
        assert compute_stats(connection, 3) == [stats], "손 실행은 빠진다"
        # 통과가 절반마다 `MIN_TREND_SAMPLES` 보다 적으면 추세를 내지 않는다(x5209 처럼 표본 하나가 추세가 된다).
        list_few = [{"name": "c", "result": "Passed", "startedAtUnixMs": index, "milliseconds": wall} for index, wall in enumerate([4, 20000, 21000])]
        assert ingest(connection, list_few, "abc", "verify") == 3
        [few_stats] = [stats for stats in compute_stats(connection, 3) if stats.name == "c"]
        assert few_stats.get_trend() is None
        # 건너뜀(환경이 없다 — 시나리오 `Skipped`, 단위 테스트 `SW_TEST_SKIP`)은 실패로도 흔들림으로도 세지 않는다.
        list_skip = [{"name": "b", "result": result, "startedAtUnixMs": index, "milliseconds": 10}
                     for index, result in enumerate(["Passed", "Skipped", "Passed", "Skipped"])]
        assert ingest(connection, list_skip, "abc", "verify") == 4
        [skip_stats] = [stats for stats in compute_stats(connection, 3) if stats.name == "b"]
        assert skip_stats.failures == 0 and skip_stats.flakiness == 0.0, "건너뜀은 실패가 아니다"
        # 팩을 옮기며 바뀐 이름(empty → playground → testbed)은 지금 이름 하나로 모인다.
        list_renamed = [{"name": name, "result": "Passed", "startedAtUnixMs": 1000 + index, "milliseconds": 10, "backend": "vk"}
                        for index, name in enumerate(["game.empty.s", "game.playground.s", "game.testbed.s"])]
        assert ingest(connection, list_renamed, "abc", "verify") == 3
        log_text = ("\0aaa\ndiff --git a/Content/game/hub/dev/automation/empty/s.scenario.xml b/Content/game/hub/dev/automation/playground/s.scenario.xml\n"
                    "@@ -1 +1 @@\n-<Scenario name=\"game.empty.s\">\n+<Scenario name=\"game.playground.s\">\n"
                    "\0bbb\ndiff --git a/Content/game/hub/dev/automation/playground/s.scenario.xml b/Content/game/hub/dev/automation/testbed/s.scenario.xml\n"
                    "@@ -1 +1 @@\n-<Scenario name=\"game.playground.s\" timeout=\"1\">\n+<Scenario name=\"game.testbed.s\" timeout=\"1\">\n")
        map_rename = parse_scenario_renames(log_text)
        assert map_rename == {"game.empty.s": "game.playground.s", "game.playground.s": "game.testbed.s"}, map_rename
        assert resolve_name({"x": "y", "y": "x"}, "x") == "y", "되돌린 바꿈에서 멈춘다"
        [renamed_stats] = [stats for stats in compute_stats(connection, 3, map_rename) if stats.backend == "vk"]
        assert (renamed_stats.name, renamed_stats.runs) == ("game.testbed.s", 3), renamed_stats
        assert compute_percentile([1, 2, 3, 4, 5, 6, 7, 8, 9, 10], 0.95) == 10.0
        # 가장 가까운 순위 = ceil(비율 × n). 은행가 반올림은 홀수 정수 순위(0.5 × 10 = 5, 0.1 × 10 = 1)에서 한 칸 위를 골랐다.
        assert compute_percentile([1, 2, 3, 4, 5, 6, 7, 8, 9, 10], 0.5) == 5.0
        assert compute_percentile([1, 2, 3, 4, 5, 6, 7, 8, 9, 10], 0.1) == 1.0
        assert compute_percentile(list(range(1, 101)), 0.07) == 7.0, "부동소수 꼬리(7.000000000000001)로 한 칸 올라가지 않는다"
        assert make_ctest_exclude([QuarantineEntry("Scenario.a.b", "r", datetime.date(2030, 1, 1))]) == r"^Scenario\.a\.b$"

    def test_scenario_costs(self) -> None:
        """시나리오의 검증 비용 = 백엔드마다 통과한 실행의 p50 을 더한 값. 진 실행 · 손 실행 · 창 밖 커밋은 뺀다."""
        connection = sqlite3.connect(":memory:")
        connection.executescript(SCHEMA)

        def make_runs(name: str, backend: str, started: int, list_wall: list[int], result: str = "Passed") -> list[dict]:
            return [{"name": name, "result": result, "startedAtUnixMs": started + index, "milliseconds": wall, "backend": backend} for index, wall in enumerate(list_wall)]

        ingest(connection, make_runs("long", "dx12", 0, [900000, 900000, 900000]), "old", "verify")   # 창 밖(가장 오래된 커밋) — 창을 보이며 돈 실행처럼 몇 배 느린 값
        ingest(connection, make_runs("long", "dx12", 100, [60000, 62000, 61000]) + make_runs("long", "vk", 200, [59000]) + make_runs("short", "dx12", 300, [3000]), "c1", "verify")
        ingest(connection, make_runs("long", "vk", 400, [4], "Failed") + make_runs("short", "vk", 500, [2000]), "c2", "verify")
        ingest(connection, make_runs("short", "dx12", 600, [500000]), "", "manual")
        list_cost = compute_costs(connection, 2)
        assert [(cost.name, cost.backends, cost.milliseconds) for cost in list_cost] == [("long", 2, 61000.0 + 59000.0), ("short", 2, 3000.0 + 2000.0)], list_cost
        assert compute_costs(connection, 3)[0].milliseconds == 62000.0 + 59000.0, "창을 넓히면 옛 커밋의 값이 p50 에 든다(여섯 값의 셋째)"
        list_line = format_costs(list_cost, 1)
        assert len(list_line) == 2 and list_line[0].endswith("long") and "x2" in list_line[0] and "96.0%" in list_line[0], list_line
        assert list_line[1] == "COST 합 2.1 분 · 시나리오 2 · 여러 백엔드 2 개 2.1 분 · 백엔드 하나 0 개 0.0 분", list_line
        assert format_costs([], 5) == ["COST 합 0.0 분 · 시나리오 0 · 여러 백엔드 0 개 0.0 분 · 백엔드 하나 0 개 0.0 분"]


if __name__ == "__main__":
    unittest.main()
