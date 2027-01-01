"""
Scripts/Test/packaging/test_output_compare.py

산출물 바이트 대조(`output_compare.py`) 검사 — 같음 · 다름 · 이동 목록, 팩 항목, 실행마다 달라지는 값 빼기, 기준값을 뜨지 않는 조건.

실행: python -X utf8 Scripts/Test/packaging/test_output_compare.py (CTest `Scripts.OutputCompare`).
"""

from __future__ import annotations

import contextlib
import io
import json
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from assets.asset_guid import make_source_disk_path  # noqa: E402
from assets.pack_files import FLAG_HAS_STRING_POOL, HEADER, MAGIC  # noqa: E402
from common.project_constants import ENV_SW_USER_DATA_ROOT  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.run_process import ExitCode, ProcessResult  # noqa: E402
from common.script_command import CommandError  # noqa: E402
from packaging import output_compare  # noqa: E402
from packaging.output_compare import CAPTURE_RECORD, LIST_SAVE_SCENARIO, CompareResult, OutputCompareCommand, RenameTable, capture_outputs, compare_captures, exclude_unstable  # noqa: E402

BLOCK_SIZE = 64


def _make_pack(domain: str, entries: dict[str, bytes]) -> bytes:
    """압축 전 `BLOCK_SIZE` 블록을 zlib 로 담은 팩(C++ `PackHeader.h` 의 배치)."""
    payload, index, blocks, pool = b"", b"", b"", domain.encode() + b"\0"
    first_block = 0
    for name, data in entries.items():
        begin, end = len(payload), 0
        pieces = [data[offset:offset + BLOCK_SIZE] for offset in range(0, len(data), BLOCK_SIZE)]
        for piece in pieces:
            stored = zlib.compress(piece)
            payload, end = payload + stored, end + len(stored)
            blocks += struct.pack("<II", end, zlib.crc32(piece))
        index += struct.pack("<QQIIII", 0, begin, end, len(data), first_block, len(pool))
        first_block += len(pieces)
        pool += name.encode() + b"\0"
    block_offset = len(payload) + len(index)
    header = HEADER.pack(MAGIC, 0, 0, output_compare.COMPRESSION_ZLIB, 0, 4096, FLAG_HAS_STRING_POOL, len(entries), len(payload), len(index), block_offset + len(blocks), len(pool),
                         len(payload), block_offset, 0, first_block, BLOCK_SIZE, 0, b"")
    return payload + index + blocks + pool + header


def _make_snapshot(token: int, saved_time: int, body: bytes) -> bytes:
    scene = b"guid:00"
    return (struct.pack("<4sIQ", b"SWST", 0, token) + struct.pack("<I", len(scene)) + scene + bytes(12) + struct.pack("<dQ", 1.5, saved_time) + body)


def _make_replay(build_id: int, token: int, body: bytes, state_hash: bytes = b"12345678") -> bytes:
    data = struct.pack("<4sIQI", b"SWRP", 0, build_id, build_id & 0xFFFF)
    chunks = [(5, 0, bytes(8) + _make_snapshot(token, 0, body)), (6, 0, state_hash)]
    for track, tick, chunk in chunks:
        data += struct.pack("<III", track, tick, len(chunk)) + chunk + struct.pack("<I", zlib.crc32(chunk))
    return data + struct.pack("<4sII", b"SWRE", len(chunks), 0)


def _make_store(snapshot: bytes) -> bytes:
    data = b"SWLS" + bytes(32) + snapshot
    return data + struct.pack("<I", zlib.crc32(data))


class CompareTest(unittest.TestCase):
    def setUp(self) -> None:
        folder = tempfile.TemporaryDirectory(prefix="swoutputcompare-")
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def _write(self, side: str, files: dict[str, bytes | str]) -> Path:
        root = self.root / side
        for name, data in {CAPTURE_RECORD: "{}", **files}.items():
            path = root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data.encode("utf-8") if isinstance(data, str) else data)
        return root

    def _compare(self, old: dict[str, bytes | str], new: dict[str, bytes | str], rename_files: dict[str, str] | None = None) -> CompareResult:
        paths = []
        for name, text in (rename_files or {}).items():
            paths.append(self.root / name)
            paths[-1].write_text(text, encoding="utf-8")
        return compare_captures(self._write("old", old), self._write("new", new), RenameTable.load(paths))

    def _details(self, result: CompareResult) -> dict[str, str]:
        return {row.name: row.detail for row in result.differences}

    def test_same_output_has_no_difference(self) -> None:
        files = {"Cooked/game/a.scene.bin": b"SBIN\0\1", "StateLayouts.json": json.dumps({"states": {"sw::A": {"version": 1, "layout": "_x:int32;"}}}), "LayoutSchemas.txt": "sw::A | T=sw::A|\n",
                 "Packs/game/game.pack": _make_pack("game", {"a.txt": b"x" * 200})}
        result = self._compare(files, {**files, "Logs/Cook.log": "다른 글"})
        self.assertEqual([], result.differences)
        self.assertEqual(5, result.item_count)   # 쿠킹본 · 상태 · 배치 · 팩 항목 · 팩 형식

    def test_difference_names_the_first_byte(self) -> None:
        result = self._compare({"Cooked/game/a.scene.bin": b"SBIN\0\1\2\3", "Cooked/game/gone.bin": b"\0"}, {"Cooked/game/a.scene.bin": b"SBIN\0\1\7\3\4", "Cooked/game/new.bin": b"\0"})
        details = self._details(result)
        self.assertTrue(details["game/a.scene.bin"].startswith("0x6: 02 03 -> 07 03 04, 8 -> 9 바이트"), details)
        self.assertEqual(("없어졌다", "새로 생겼다"), (details["game/gone.bin"], details["game/new.bin"]))
        self.assertEqual("SBIN", result.differences[0].data_format)

    def test_layout_difference_names_the_type(self) -> None:
        def make(layout: str) -> str:
            return json.dumps({"states": {"sw::A": {"version": 0, "layout": layout}}})

        details = self._details(self._compare({"StateLayouts.json": make("_x:int32;_y:int32;")}, {"StateLayouts.json": make("_y:int32;_x:int32;")}))
        self.assertEqual({"sw::A"}, set(details))

    def test_moved_asset_is_the_same_output(self) -> None:
        old = {"Cooked/game/maps/kart/track.scene.bin": b"\0\1", "Cooked/game/maps/kart/track.preload.json": '["game/maps/kart/track.scene.xml", "game/maps/kart_old/b.dds"]',
               "Packs/game/game.pack": _make_pack("game", {"maps/kart/track.scene.bin": b"\0\1"})}
        new = {"Cooked/game/maps/race/loop.scene.bin": b"\0\1", "Cooked/game/maps/race/loop.preload.json": '["game/maps/race/loop.scene.xml", "game/maps/kart_old/b.dds"]',
               "Packs/game/game.pack": _make_pack("game", {"maps/race/loop.scene.bin": b"\0\1"})}
        table = "# 에셋 옮기기\ngame/maps/kart game/maps/race\ngame/maps/kart/track.scene.xml game/maps/race/loop.scene.xml\n"
        self.assertEqual([], self._compare(old, new, {"assets.txt": table}).differences)
        self.assertEqual(6, len(self._compare(old, new).differences), "목록이 없으면 옮긴 것이 모두 없어지고 새로 생긴다")

    def test_renamed_type_and_member(self) -> None:
        def make(name: str, layout: str) -> dict[str, str]:
            return {"StateLayouts.json": json.dumps({"states": {name: {"version": 0, "layout": layout}, "sw::Other": {"version": 0, "layout": "_old:int32;"}}})}

        pairs = json.dumps([{"old": "Foo", "new": "Bar"}, {"old": "Foo._old", "new": "_new"}])
        old, new = make("sw::Foo", "_old:int32;_list:[Foo];_foo:FooKind;"), make("sw::Bar", "_new:int32;_list:[Bar];_foo:FooKind;")
        self.assertEqual([], self._compare(old, new, {"pairs.json": pairs}).differences)

    def test_old_name_inside_binary_is_reported(self) -> None:
        old, new = {"Cooked/a.bin": b"\0\1\x0agame/maps/a\0"}, {"Cooked/a.bin": b"\0\1\x0agame/maps/b\0"}
        details = self._details(self._compare(old, new, {"assets.txt": "game/maps/a=game/maps/b\n"}))
        self.assertIn("이동 목록의 'game/maps/a'", details["a.bin"])

    def test_two_names_mapped_to_one_are_refused(self) -> None:
        with self.assertRaises(CommandError):
            self._compare({"Cooked/a/x.bin": b"1", "Cooked/b/x.bin": b"2"}, {}, {"pairs.txt": "a/x.bin b/x.bin\n"})

    def test_pack_entry_content_is_compared_unpacked(self) -> None:
        data = bytes(range(200))
        changed = data[:150] + b"\xff" + data[151:]
        result = self._compare({"Packs/game/game.pack": _make_pack("game", {"maps/a.bin": data, "b.txt": b"same"})}, {"Packs/game/game.pack": _make_pack("game", {"b.txt": b"same", "maps/a.bin": changed})})
        self.assertEqual({"game/maps/a.bin"}, set(self._details(result)), "자리가 바뀐 항목은 차이가 아니다")
        self.assertIn("0x96: 96", result.differences[0].detail)

    def test_entry_in_another_pack_is_counted_apart(self) -> None:
        old = {"Packs/game/game.pack": _make_pack("game", {"a.txt": b"1", "b.txt": b"2"}), "Packs/chunks/game.x.0.pack": _make_pack("game", {"c.txt": b"3"})}
        new = {"Packs/game/game.pack": _make_pack("game", {"a.txt": b"1"}), "Packs/chunks/game.x.0.pack": _make_pack("game", {"c.txt": b"3", "b.txt": b"2"})}
        result = self._compare(old, new)
        self.assertEqual(([], 1), (result.differences, result.moved_pack_count))

    def test_run_dependent_values_are_left_out(self) -> None:
        saved = 1_798_000_000_000
        old = {"Saves/r/a.swreplay": _make_replay(1, 11, b"state"), "Saves/s/slot0.swls": _make_store(_make_snapshot(11, saved, b"state"))}
        new = {"Saves/r/a.swreplay": _make_replay(2, 22, b"state"), "Saves/s/slot0.swls": _make_store(_make_snapshot(22, saved + 5000, b"state"))}
        self.assertEqual([], self._compare(old, new).differences)

    def test_run_dependent_values_hide_nothing_else(self) -> None:
        saved = 1_798_000_000_000
        old = {"Saves/r/a.swreplay": _make_replay(1, 11, b"state"), "Saves/s/slot0.swls": _make_store(_make_snapshot(11, saved, b"state"))}
        new = {"Saves/r/a.swreplay": _make_replay(1, 11, b"stats"), "Saves/s/slot0.swls": _make_store(_make_snapshot(11, saved, b"stats"))}
        details = self._details(self._compare(old, new))
        self.assertTrue(details["r/a.swreplay"].startswith("KeySnapshot 틱 0 0x"), details)
        self.assertTrue(details["r/a.swreplay"].endswith("다른 덩이 KeySnapshot 1"), details)
        self.assertEqual({"r/a.swreplay", "s/slot0.swls"}, set(details))
        broken = _make_replay(1, 11, b"state") + b"\0"   # 형식이 바뀌어 덩이로 읽지 못하면 바이트 그대로 견준다
        details = self._details(self._compare({"Saves/r/a.swreplay": broken}, {"Saves/r/a.swreplay": _make_replay(2, 11, b"state") + b"\0"}))
        self.assertTrue(details["r/a.swreplay"].startswith("0x8: 01"), details)

    def test_unstable_item_is_left_out_by_the_repeat(self) -> None:
        renames = RenameTable()
        renames.add("a", "b")
        old, repeat = self._write("old", {"Cooked/a/x.bin": b"\0\1", "Cooked/a/y.bin": b"\0\1"}), self._write("repeat", {"Cooked/a/x.bin": b"\0\2", "Cooked/a/y.bin": b"\0\1"})
        new = self._write("new", {"Cooked/b/x.bin": b"\0\3", "Cooked/b/y.bin": b"\0\3"})
        result, unstable = exclude_unstable(compare_captures(old, new, renames), old, repeat, renames)
        self.assertEqual((["b/y.bin"], ["Cooked/b/x.bin"]), ([row.name for row in result.differences], unstable))

    def test_unfinished_capture_is_refused(self) -> None:
        (self.root / "empty").mkdir()
        with self.assertRaises(CommandError):
            compare_captures(self.root / "empty", self.root / "empty", RenameTable())

    def test_exit_code(self) -> None:
        old, new = self._write("old", {"Cooked/a.bin": b"\0"}), self._write("new", {"Cooked/a.bin": b"\1"})
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(ExitCode.PASSED, OutputCompareCommand.main(["compare", str(old), str(old)]))
            self.assertEqual(ExitCode.FAILURE, OutputCompareCommand.main(["compare", str(old), str(new)]))


class CaptureTest(unittest.TestCase):
    def test_existing_baseline_is_kept(self) -> None:
        with tempfile.TemporaryDirectory(prefix="swoutputcompare-") as folder:
            (Path(folder) / CAPTURE_RECORD).write_text("{}", encoding="utf-8")
            with self.assertRaises(CommandError), mock.patch.object(output_compare, "require_preset_build") as build:
                capture_outputs(get_project_root(), "Ninja-Release", Path(folder))
            build.assert_not_called()

    def test_capture_writes_every_part(self) -> None:
        """App 자리에 산출물을 쓰는 대역을 둔다 — 인자 철자는 `app_run` 이 C++ 인자 표로 확인한다."""
        commands: list[list[str]] = []

        def run_app(command: list, *, environment: dict[str, str] | None, **_: object) -> ProcessResult:
            arguments = [str(part) for part in command[1:]]
            commands.append(arguments)
            values = dict(argument.lstrip("-").partition("=")[::2] for argument in arguments)
            if "write-state-layouts" in values:
                Path(values["write-state-layouts"]).write_text('{"states": {}}', encoding="utf-8")
            if "scenario" in values:
                (automation / "game.x" / values["scenario"].rpartition("/")[2] / "a.swreplay").parent.mkdir(parents=True)
                (automation / "game.x" / values["scenario"].rpartition("/")[2] / "a.swreplay").write_bytes(b"1")
                (Path(environment[ENV_SW_USER_DATA_ROOT]) / "slot0.swls").write_bytes(b"2")
            if "replayRecord" in values:
                if values["gv_firstMinigame"] == "broken":
                    return ProcessResult(10)
                Path(values["replayRecord"]).write_bytes(b"3")
            if "cook-all" in values:
                for folder in ("cooked-dir", "pack-dir", "ddc-dir"):
                    Path(values[folder]).mkdir()
            return ProcessResult(0)

        with tempfile.TemporaryDirectory(prefix="swoutputcompare-") as folder:
            root, out = Path(folder) / "repo", Path(folder) / "out"
            out.mkdir()
            capture = output_compare.OutputCapture(root, "Ninja-Release", out)
            automation = capture.automation_dir
            reflection = capture.build_dir / "Intermediate" / "Reflection"
            for module, text in {"Engine/Core": "sw::B | T=sw::B|\nsw::A | T=sw::A|\n", "Gone": "sw::Gone | T=sw::Gone|\n"}.items():
                (reflection / module).mkdir(parents=True)
                (reflection / module / "LayoutSchemas.gen.txt").write_text(text, encoding="utf-8")
            (capture.build_dir / "build.ninja").write_text("build Intermediate\\Reflection\\Engine\\Core\\ReflectedTypes.list: x\n", encoding="utf-8")
            with mock.patch.object(output_compare, "run_process", run_app), contextlib.redirect_stdout(io.StringIO()):
                capture.run(["alpha", "broken"])
            self.assertEqual(["sw::A | T=sw::A|", "sw::B | T=sw::B|"], (out / "LayoutSchemas.txt").read_text(encoding="utf-8").splitlines(), "그래프에 없는 모듈의 옛 글은 뺀다")
            name = LIST_SAVE_SCENARIO[0].rpartition("/")[2].partition(".")[0]
            self.assertEqual({"a.swreplay", "slot0.swls"}, {path.name for path in (out / "Saves" / name).iterdir()})
            self.assertFalse((out / "DDC").exists())
            self.assertEqual(["alpha.swreplay"], [path.name for path in (out / "Saves" / "minigames").iterdir()])
            self.assertEqual(["broken"], capture.list_failed_minigame, "기록하지 못한 미니게임은 나머지를 막지 않는다")
        self.assertEqual(len(LIST_SAVE_SCENARIO) + 5, len(commands))   # 상태 배치 · 셰이더 · 시나리오마다 · 미니게임 둘 · 굽기

    def test_save_scenario_files_are_in_the_repository(self) -> None:
        for scenario in LIST_SAVE_SCENARIO:
            self.assertTrue((get_project_root() / make_source_disk_path(scenario)).is_file(), f"{scenario} - 옮겼으면 LIST_SAVE_SCENARIO 를 고친다")


if __name__ == "__main__":
    unittest.main()
