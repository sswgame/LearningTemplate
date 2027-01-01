"""
Scripts/packaging/output_compare.py

빌드 · 테스트가 통과해도 달라질 수 있는 산출물의 바이트를 기준값으로 떠 두고(`capture`) 두 기준값을 견준다(`compare`) — 대규모 파일 이동 · 개명 · 직렬화 · 리플렉션 개편의 앞뒤.

기준값 폴더: `Capture.json`(커밋) · `LayoutSchemas.txt`(네트워크 · 배치 직렬화의 칸 배치) · `StateLayouts.json`(상태 · 레코드의 판과 배치) · `Saves/`(시나리오가 쓴 리플레이 · 세이브 · 외형 · 하우징)
· `Cooked/`(쿠킹본) · `Packs/`(팩) · `Logs/`(견주지 않는다).
"""

from __future__ import annotations

import argparse
import functools
import json
import math
import os
import re
import shutil
import struct
import sys
import xml.etree.ElementTree as ElementTree
import zlib
from collections import Counter
from dataclasses import dataclass, field, replace
from itertools import zip_longest
from pathlib import Path
from typing import Callable, Iterable, Sequence

from assets.asset_guid import make_source_disk_path
from assets.pack_files import BUILD_RECORD_FILE_NAME, PACK_FOLDER_NAME, PackHeader, PackIndexError, read_pack_header
from common.app_run import flag, make_shader_warm_arguments, option, variable
from common.command_output import Severity, output
from common.git import list_tracked_files, list_tree_changes, read_head_commit
from common.host_platform import executable_name
from common.key_tables import StateLayoutKey
from common.project_constants import DIR_AUTOMATION, ENV_SW_USER_DATA_ROOT, RELEASE_PRESET
from common.project_paths import get_bin_dir, get_build_dir
from common.run_process import ExitCode, run_process
from common.script_command import Command, CommandError, ScriptContext, require_preset_build

CAPTURE_RECORD = "Capture.json"
LAYOUT_SCHEMAS = "LayoutSchemas.txt"
STATE_LAYOUTS = "StateLayouts.json"
SAVES_FOLDER = "Saves"
COOKED_FOLDER = "Cooked"
LOGS_FOLDER = "Logs"
DDC_FOLDER = "DDC"   # 굽는 동안만 있다
#: 저장 바이트를 파일로 남기는 시나리오(에셋 id) — 리플레이 키 스냅숏에는 그 모드의 상태 코덱 바이트가 모두 든다. 형식을 더 덮으려면 한 줄을 더한다.
LIST_SAVE_SCENARIO = (
    "dev/game/automation/ability_arena/ability_arena_replay_round_trip.scenario.xml",
    "dev/game/automation/battle_royale/battle_royale_replay.scenario.xml",
    "dev/game/automation/gameplay/housing.scenario.xml",
    "dev/game/automation/gameplay/inventory_replay_read_only.scenario.xml",
    "dev/game/automation/hub/minigame_save.scenario.xml",
    "dev/game/automation/rendering/save_travel.scenario.xml",
    "dev/game/automation/shooter_3d/shooter_3d_achievements.scenario.xml",
    "dev/game/automation/shooter_3d/shooter_3d_replay_round_trip.scenario.xml",
    "dev/game/automation/shooter_3d/showcase/customize_dye.scenario.xml",
    "dev/game/automation/velmora/velmora_replay_round_trip.scenario.xml",
    "dev/game/automation/wild_west/wild_west_autosave.scenario.xml",
)
#: 시나리오가 덮지 않는 모드의 상태 코덱은 미니게임마다 첫 씬부터 기록한 리플레이의 키 스냅숏이 덮는다.
MINIGAME_CATALOG_SUFFIX = ".minigames.xml"
MINIGAME_RECORD_TICKS = 60     # 키 간격 하나 — 첫 키와 그 뒤의 틱 해시가 담긴다
MINIGAME_SECONDS = 300.0       # 기록이 시작되지 않아 끝나지 않는 실행을 끊는 안전판
SAVE_SUFFIX = frozenset({".swreplay", ".swls", ".plot", ".appearance"})
SHOWN_PER_GROUP = 5   # 묶음마다 보일 차이 수(`--all` 이면 모두)
REFLECTED_TYPE_LIST = re.compile(r"Intermediate[\\/]Reflection[\\/]([^ :|\r\n]*)[\\/]ReflectedTypes\.list")


# ------------------------------------------------------------------------------
# 이동 · 개명 목록 — 옛 쪽의 이름을 새 이름으로 바꿔 견준다. 새 꼴을 만들지 않고 옮기는 도구가 받은 표를 그대로 읽는다.
# ------------------------------------------------------------------------------
@dataclass
class RenameTable:
    """옛 이름 → 새 이름. 경로는 마디 경계, 식별자는 낱말 경계로만 맞춘다."""

    map_name: dict[str, str] = field(default_factory=dict)
    map_member: dict[tuple[str, str], str] = field(default_factory=dict)   # (형식 짧은 이름, 옛 칸) → 새 칸

    @staticmethod
    def load(paths: Iterable[Path]) -> RenameTable:
        """`.json` 은 `rename-symbol --pairs` 표, 그 밖은 `move-source --pairs-file`(`old=new`) · `move-asset --table`(`<옛 id> <새 id>`) 줄이다."""
        table = RenameTable()
        for path in paths:
            if path.suffix == ".json":
                for pair in json.loads(path.read_text(encoding="utf-8")):
                    owner, dot, member = pair["old"].rpartition(".")
                    if dot:   # `형식.칸` — 다른 형식의 같은 칸은 두므로 그 형식의 배치에만 쓴다
                        table.map_member[(owner.rsplit("::", 1)[-1], member)] = pair["new"].rpartition(".")[2]
                    else:
                        table.add(pair["old"], pair["new"])
                continue
            for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
                if not line.strip() or line.lstrip().startswith("#"):
                    continue
                parts = line.split("=") if "=" in line else line.split()
                if len(parts) != 2 or not all(part.strip() for part in parts):
                    raise CommandError(f"{path}:{number}: 'old=new' 나 '<옛 id> <새 id>' 가 아니다")
                table.add(parts[0].strip(), parts[1].strip())
        return table

    def add(self, old: str, new: str) -> None:
        old, new = old.strip("/"), new.strip("/")
        self.map_name[old] = new
        old_folder, old_slash, old_file = old.rpartition("/")
        new_folder, new_slash, new_file = new.rpartition("/")
        if "." in old_file and "." in new_file:   # 쿠킹본은 원본의 접미사를 바꾼다(`x.scene.xml` → `x.scene.bin` · `x.preload.json`)
            self.map_name[f"{old_folder}{old_slash}{old_file.partition('.')[0]}"] = f"{new_folder}{new_slash}{new_file.partition('.')[0]}"

    @functools.cached_property
    def pattern(self) -> re.Pattern[str] | None:
        if not self.map_name:
            return None
        names = sorted(self.map_name, key=len, reverse=True)   # 안쪽 폴더 · 파일이 바깥 폴더보다 먼저다
        paths = [re.escape(name) for name in names if "/" in name]
        words = [re.escape(name) for name in names if "/" not in name]
        list_branch = [rf"(?<![\w/])(?:{'|'.join(paths)})(?!\w)"] if paths else []
        list_branch += [rf"(?<!\w)(?:{'|'.join(words)})(?!\w)"] if words else []
        return re.compile("|".join(list_branch))

    def rename(self, text: str) -> str:
        return text if self.pattern is None else self.pattern.sub(lambda match: self.map_name[match.group()], text)

    def rename_layout(self, type_name: str, text: str) -> str:
        """형식 @p type_name 의 배치 글 — 그 형식의 칸 개명도 적용한다."""
        for (owner, old), new in self.map_member.items():
            if type_name.rsplit("::", 1)[-1] == owner:
                text = re.sub(rf"(?<!\w){re.escape(old)}(?!\w)", new, text)
        return self.rename(text)

    def find_name(self, data: bytes) -> str | None:
        """이진 @p data 안에 든 첫 옛 이름."""
        match = self.pattern.search(data.decode("latin-1")) if self.pattern is not None else None
        return match.group() if match is not None else None


# ------------------------------------------------------------------------------
# 견줄 항목 — 파일 · 팩 항목 · 배치 한 줄을 (묶음, 이름)으로 편다.
# ------------------------------------------------------------------------------
@dataclass(frozen=True)
class Item:
    group: str
    name: str
    read: Callable[[], bytes]
    identity: object = None    # 둘 다 있고 같으면 바이트를 읽지 않고 같다고 본다
    pack: str = ""             # 팩 항목이 든 팩


def _list_files(root: Path, folder: str) -> list[tuple[str, Path]]:
    base = root / folder
    return sorted((path.relative_to(base).as_posix(), path) for path in base.rglob("*") if path.is_file())


def _list_layout_items(root: Path) -> list[Item]:
    def make(group: str, name: str, text: str) -> Item:
        return Item(group, name, lambda: text.encode("utf-8"))

    items = []
    if (root / LAYOUT_SCHEMAS).is_file():
        for line in (root / LAYOUT_SCHEMAS).read_text(encoding="utf-8").splitlines():
            name, _, layout = line.partition(" | ")
            items.append(make(LAYOUT_SCHEMAS, name, layout))
    if (root / STATE_LAYOUTS).is_file():
        for section, rows in json.loads((root / STATE_LAYOUTS).read_text(encoding="utf-8")).items():
            items += [make(f"{STATE_LAYOUTS} {section}", name, f"판 {row[StateLayoutKey.version]} {row[StateLayoutKey.layout]}") for name, row in rows.items()]
    return items


ENTRY = struct.Struct("<QQIIII")   # PackFileEntryOnDisk
BLOCK = struct.Struct("<II")       # PackBlockEntryOnDisk
STORED = 1                         # PackEntryStorage::Stored
COMPRESSION_NONE, COMPRESSION_ZLIB = 0, 4   # CompressionCodecType


def _list_pack_items(root: Path, path: Path) -> list[Item]:
    """팩 @p path 의 항목(이름은 `<도메인>/<경로>`). 압축 전 크기와 블록 CRC 가 같으면 같은 내용이라 풀지 않는다. 읽을 수 없는 팩은 `PackIndexError`."""
    with path.open("rb") as file:
        header = read_pack_header(file, path)

        def read_at(offset: int, size: int) -> bytes:
            file.seek(offset)
            return file.read(size)

        index = read_at(header.index_offset, header.index_size)
        blocks = list(BLOCK.iter_unpack(read_at(header.block_table_offset, header.block_count * BLOCK.size)))
        pool = read_at(header.pool_offset, header.pool_size)
    domain = pool[:pool.index(b"\0")].decode("utf-8")
    pack_name = path.relative_to(root / PACK_FOLDER_NAME).as_posix()
    items = []
    for _, placement, _, size, first_block, name_offset in ENTRY.iter_unpack(index):
        name = pool[name_offset:pool.index(b"\0", name_offset)].decode("utf-8")
        list_block = blocks[first_block:first_block + math.ceil(size / header.block_size)]
        read = functools.partial(_read_pack_entry, path, header, placement, size, list_block)
        items.append(Item(PACK_FOLDER_NAME, f"{domain}/{name}" if domain else name, read, (size, tuple(crc for _, crc in list_block)), pack_name))
    format_text = f"판 {header.version} · 코덱 {header.compression} · 정렬 {header.sector_alignment} · 블록 {header.block_size}"
    return [*items, Item("팩 형식", format_text, lambda: b"")]


def _read_pack_entry(path: Path, header: PackHeader, placement: int, size: int, list_block: Sequence[tuple[int, int]]) -> bytes:
    """항목의 압축 전 바이트."""
    stored = placement >> 56 == STORED or header.compression == COMPRESSION_NONE
    if not stored and header.compression != COMPRESSION_ZLIB:
        raise CommandError(f"{path}: 코덱 {header.compression} 은 풀 줄 모른다 — Config/Engine/PackConfig.json 의 코덱이 바뀌었으면 여기에 더한다")
    with path.open("rb") as file:
        file.seek(placement & ((1 << 56) - 1))
        payload = file.read(list_block[-1][0] if list_block else 0)
    starts = [0, *(end for end, _ in list_block)]
    data = b"".join(payload[begin:end] if stored else zlib.decompress(payload[begin:end]) for begin, (end, _) in zip(starts, list_block))
    if len(data) != size:
        raise CommandError(f"{path}: 항목 크기가 색인과 다르다({len(data)} / {size})")
    return data


def _list_items(root: Path) -> dict[tuple[str, str], Item]:
    """기준값 폴더 @p root 의 항목 표. 여러 팩에 든 같은 이름은 팩 이름을 붙여 가른다."""
    if not (root / CAPTURE_RECORD).is_file():
        raise CommandError(f"{root} 는 capture 가 끝까지 뜬 폴더가 아니다({CAPTURE_RECORD} 가 없다)")
    items = _list_layout_items(root)
    for folder in (SAVES_FOLDER, COOKED_FOLDER):
        items += [Item(folder, name, path.read_bytes) for name, path in _list_files(root, folder)]
    for name, path in _list_files(root, PACK_FOLDER_NAME):
        items += _list_pack_items(root, path) if path.suffix == ".pack" else [Item(PACK_FOLDER_NAME, name, path.read_bytes)]
    count = Counter((item.group, item.name) for item in items)
    return {(item.group, f"{item.name} ({item.pack})" if item.pack and count[(item.group, item.name)] > 1 else item.name): item for item in items}


# ------------------------------------------------------------------------------
# 실행마다 달라지는 값 — 같은 빌드의 실행 셋을 견주어 확인한 것만 뺀다(2027-01-01, Ninja-Release 시나리오 산출물).
#
# - 상태 스냅숏(`SWST`) 머리의 프로세스 토큰(`ObjectStateSerializer::getProcessToken`, 운영체제 난수): 같은 빌드의 리플레이 키 스냅숏이 이 8 바이트만 달랐다.
# - 스냅숏 머리의 저장 시각(`GameStateSnapshot` 의 `_savedTime`, 벽시계 유닉스 밀리초).
# - 리플레이 머리의 빌드 id(링크마다 바뀐다 — `ReplayFile.h`)와, 위 값이 든 몸의 CRC.
# 꼴이 지금 형식과 다르면 아무것도 빼지 않는다 — 형식이 바뀐 것을 가리지 않는다.
# ------------------------------------------------------------------------------
SNAPSHOT_TAG = b"SWST"
SAVED_TIME_RANGE = (1_577_836_800_000, 4_102_444_800_000)   # 2020 ~ 2100 년. 밖이면 시각 칸이 아니다
REPLAY_HEAD = struct.Struct("<4sIQI")
REPLAY_CHUNK = struct.Struct("<III")
REPLAY_END = struct.Struct("<4sII")
REPLAY_TRACKS = ("Intent", "FrameDelta", "Seed", "Arrival", "Restore", "KeySnapshot", "StateHash", "RawInput", "ObjectHashes")
KEY_SNAPSHOT_BODY = 8    # KeySnapshot 덩이에서 스냅숏이 시작하는 자리
STORE_HEADER_SIZE = 36   # LocalSealContext::kHeaderSize


def _mask_snapshot(data: bytes, start: int) -> bytes:
    """@p start 부터가 상태 스냅숏이면 프로세스 토큰과 저장 시각을 0 으로 덮는다(길이는 그대로 — 차이 위치가 파일의 위치다)."""
    if data[start:start + 4] != SNAPSHOT_TAG or len(data) < start + 16:
        return data
    masked = bytearray(data)
    masked[start + 8:start + 16] = bytes(8)
    offset = start + 16
    for _ in range(4):   # 씬 참조 · 콘텐츠 구성 글 · 미니게임 칸 · 월드 이동 상태 — 모두 `[길이 u32][바이트]`
        if offset + 4 > len(data):
            return bytes(masked)
        offset += 4 + struct.unpack_from("<I", data, offset)[0]
    offset += 8   # 플레이 시간
    if offset + 8 <= len(data) and SAVED_TIME_RANGE[0] <= struct.unpack_from("<Q", data, offset)[0] <= SAVED_TIME_RANGE[1]:
        masked[offset:offset + 8] = bytes(8)
    return bytes(masked)


def _split_replay(data: bytes) -> list[tuple[str, bytes]] | None:
    """리플레이를 덩이 목록으로. 지금 형식이 아니면 None."""
    if len(data) < REPLAY_HEAD.size + REPLAY_END.size:
        return None
    version = REPLAY_HEAD.unpack_from(data)[1]
    parts = [("머리", struct.pack("<I", version))]
    offset, end = REPLAY_HEAD.size, len(data) - REPLAY_END.size
    while offset < end:
        if offset + REPLAY_CHUNK.size > end:
            return None
        track, tick, size = REPLAY_CHUNK.unpack_from(data, offset)
        body = data[offset + REPLAY_CHUNK.size:offset + REPLAY_CHUNK.size + size]
        offset += REPLAY_CHUNK.size + size + 4   # 덩이 CRC
        track_name = REPLAY_TRACKS[track] if track < len(REPLAY_TRACKS) else f"트랙 {track}"
        parts.append((f"{track_name} 틱 {tick}", _mask_snapshot(body, KEY_SNAPSHOT_BODY)))
    return parts if offset == end else None


def _split_parts(data: bytes) -> list[tuple[str, bytes]]:
    """@p data 를 (자리 이름, 견줄 바이트)로 나눈다 — 실행마다 달라지는 값을 뺀다."""
    if data[:4] == b"SWRP":
        return _split_replay(data) or [("", data)]
    if data[:4] == b"SWLS" and data[STORE_HEADER_SIZE:STORE_HEADER_SIZE + 4] == SNAPSHOT_TAG:
        return [("", _mask_snapshot(data[:-4], STORE_HEADER_SIZE))]   # 끝 4 바이트는 토큰까지 센 CRC
    return [("", data)]


# ------------------------------------------------------------------------------
# 견주기
# ------------------------------------------------------------------------------
@dataclass(frozen=True)
class Difference:
    group: str
    data_format: str
    name: str
    detail: str


def _get_format(name: str, data: bytes) -> str:
    """형식 이름 — 이진의 네 글자 표, 없으면 파일 이름의 접미사."""
    tag = data[:4]
    if len(tag) == 4 and all(0x30 <= value <= 0x5A for value in tag) and tag.isalnum():
        return tag.decode("ascii")
    return "." + name.rpartition("/")[2].partition(".")[2].partition(" ")[0] if "." in name else ""


def _read_text(data: bytes) -> str | None:
    if b"\0" in data:
        return None
    try:
        return data.decode("utf-8")
    except UnicodeDecodeError:
        return None


def _find_first_difference(old: Sequence, new: Sequence) -> int:
    """처음 다른 자리(한쪽이 다른 쪽의 앞부분이면 짧은 쪽의 길이)."""
    low, high = 0, min(len(old), len(new))
    while low < high:   # 앞부분이 같은지를 반씩 좁힌다 — 큰 파일을 바이트마다 돌지 않는다
        middle = (low + high + 1) // 2
        if old[low:middle] == new[low:middle]:
            low = middle
        else:
            high = middle - 1
    return low


def _describe_text(old: str, new: str) -> str:
    list_old, list_new = old.split("\n"), new.split("\n")
    line = _find_first_difference(list_old, list_new)
    old_line, new_line = (lines[line] if line < len(lines) else "(끝)" for lines in (list_old, list_new))
    begin = max(0, _find_first_difference(old_line, new_line) - 20)
    return f"줄 {line + 1}: '{old_line[begin:begin + 80].strip()}' -> '{new_line[begin:begin + 80].strip()}'"


def _describe_binary(old: bytes, new: bytes, renames: RenameTable) -> str | None:
    """처음 다른 자리. 실행마다 달라지는 값만 다르면 None."""
    pairs = [pair for pair in zip_longest(_split_parts(old), _split_parts(new)) if pair[0] != pair[1]]
    if not pairs:
        return None
    old_part, new_part = pairs[0]
    if old_part is None or new_part is None or old_part[0] != new_part[0]:
        return f"덩이 차례가 다르다: {old_part[0] if old_part else '(끝)'} -> {new_part[0] if new_part else '(끝)'}"
    (label, old_bytes), (_, new_bytes) = old_part, new_part
    offset = _find_first_difference(old_bytes, new_bytes)
    detail = f"{label + ' ' if label else ''}0x{offset:X}: {old_bytes[offset:offset + 8].hex(' ') or '(끝)'} -> {new_bytes[offset:offset + 8].hex(' ') or '(끝)'}"
    if len(old_bytes) != len(new_bytes):
        detail += f", {len(old_bytes)} -> {len(new_bytes)} 바이트"
    if label:   # 상태 해시 덩이가 그대로면 게임 상태는 같고 저장 바이트(런타임 id 포함)만 바뀐 것이다
        count = Counter((old_part or new_part)[0].partition(" ")[0] for old_part, new_part in pairs)
        detail += f", 다른 덩이 {' · '.join(f'{name} {value}' for name, value in count.items())}"
    if (name := renames.find_name(old_bytes)) is not None:
        detail += f", 옛 바이트에 이동 목록의 '{name}' 이 들어 있다(이진 안의 이름은 바꿔 견주지 않는다)"
    return detail


def _compare_item(group: str, name: str, old: Item, new: Item, renames: RenameTable) -> Difference | None:
    if old.identity is not None and old.identity == new.identity:
        return None
    old_data, new_data = old.read(), new.read()
    if old_data == new_data:
        return None
    old_text, new_text = _read_text(old_data), _read_text(new_data)
    if old_text is not None and new_text is not None:
        old_text = renames.rename_layout(old.name, old_text) if group.startswith((LAYOUT_SCHEMAS, STATE_LAYOUTS)) else renames.rename(old_text)
        detail = _describe_text(old_text, new_text) if old_text != new_text else None
    else:
        detail = _describe_binary(old_data, new_data, renames)
    return Difference(group, _get_format(name, new_data), name, detail) if detail is not None else None


@dataclass(frozen=True)
class CompareResult:
    item_count: int
    differences: list[Difference]
    moved_pack_count: int   # 내용은 그대로이고 다른 팩에 든 항목


def compare_captures(old_root: Path, new_root: Path, renames: RenameTable) -> CompareResult:
    """두 기준값 폴더를 견준다. 옛 쪽의 이름 · 글은 @p renames 로 바꾼 뒤 본다."""
    map_old: dict[tuple[str, str], Item] = {}
    for (group, name), item in _list_items(old_root).items():
        key = (group, renames.rename(name))
        if key in map_old:
            raise CommandError(f"이동 목록을 적용하면 {group} 의 '{name}' 과 '{map_old[key].name}' 이 한 이름('{key[1]}')이 된다")
        map_old[key] = item
    map_new = _list_items(new_root)
    differences, moved_pack_count = [], 0
    for key in sorted(map_old.keys() | map_new.keys()):
        old, new = map_old.get(key), map_new.get(key)
        if old is None or new is None:
            differences.append(Difference(key[0], _get_format(key[1], b""), key[1], "새로 생겼다" if old is None else "없어졌다"))
            continue
        moved_pack_count += old.pack != new.pack
        if (difference := _compare_item(*key, old, new, renames)) is not None:
            differences.append(difference)
    return CompareResult(len(map_old.keys() | map_new.keys()), differences, moved_pack_count)


def exclude_unstable(result: CompareResult, old_root: Path, repeat_root: Path, renames: RenameTable) -> tuple[CompareResult, list[str]]:
    """옛 커밋을 두 번 뜬 @p old_root · @p repeat_root 사이에서도 다른 항목을 @p result 에서 뺀다. (남은 결과, 뺀 이름)."""
    unstable = {(row.group, renames.rename(row.name)) for row in compare_captures(old_root, repeat_root, RenameTable()).differences}
    kept = [row for row in result.differences if (row.group, row.name) not in unstable]
    return replace(result, differences=kept), sorted(f"{group}/{name}" for group, name in unstable)


def _print_result(result: CompareResult, show_all: bool) -> None:
    map_group: dict[tuple[str, str], list[Difference]] = {}
    for difference in result.differences:
        map_group.setdefault((difference.group, difference.data_format), []).append(difference)
    for (group, data_format), rows in map_group.items():
        output.data(f"{group}{' ' + data_format if data_format else ''}: {len(rows)} 개")
        for row in rows if show_all else rows[:SHOWN_PER_GROUP]:
            output.data(f"  {row.name} - {row.detail}")
        if not show_all and len(rows) > SHOWN_PER_GROUP:
            output.data(f"  … {len(rows) - SHOWN_PER_GROUP} 개 더(--all)")
    if result.moved_pack_count:
        output.data(f"다른 팩으로 옮겨 담긴 항목 {result.moved_pack_count} 개(차이로 세지 않는다 — 청크 팩 이름은 씬 이름에서 나온다)")
    output.add_summary(f"항목 {result.item_count} 개 가운데 {len(result.differences)} 개가 다르다")


# ------------------------------------------------------------------------------
# 기준값 뜨기
# ------------------------------------------------------------------------------
class OutputCapture:
    """`capture` 한 번 — 지은 App 하나로 산출물을 @p out 에 쓴다."""

    def __init__(self, root: Path, preset: str, out: Path) -> None:
        self.root = root
        self.build_dir = get_build_dir(preset, root)
        self.bin_dir = get_bin_dir(preset, root)
        self.automation_dir = self.bin_dir / DIR_AUTOMATION
        self.out = out
        self.list_failed_minigame: list[str] = []

    def run_app(self, name: str, *arguments: str, environment: dict[str, str] | None = None, timeout_seconds: float | None = None) -> None:
        """App 을 한 번 돌린다. 0 으로 끝나지 않으면 `CommandError`."""
        output.step(f"App: {name}")
        logs = self.out / LOGS_FOLDER
        command = [self.bin_dir / executable_name("App"), *arguments, option("log-file", (logs / f"{name}.log").as_posix())]
        result = run_process(command, cwd=self.bin_dir, environment=environment, log=logs / f"{name}.out.txt", timeout_seconds=timeout_seconds)
        if not result.succeeded:
            raise CommandError(f"App 이 {name} 에서 졌다({'시한 초과' if result.timed_out else f'종료 코드 {result.return_code}'}) — {logs / name}.log")

    def write_layouts(self) -> None:
        """생성된 배치 글과 App 이 쓰는 상태 배치. 지금 빌드 그래프에 있는 모듈의 글만 모은다 — 중간 폴더에는 없어진 모듈의 옛 글이 남는다."""
        folders = sorted(set(REFLECTED_TYPE_LIST.findall((self.build_dir / "build.ninja").read_text(encoding="utf-8"))))
        paths = [self.build_dir / "Intermediate" / "Reflection" / folder / "LayoutSchemas.gen.txt" for folder in folders]
        lines = {line for path in paths if path.is_file() for line in path.read_text(encoding="utf-8").splitlines() if line}
        if not lines:
            raise CommandError(f"{self.build_dir} 에서 LayoutSchemas.gen.txt 를 하나도 찾지 못했다")
        (self.out / LAYOUT_SCHEMAS).write_text("\n".join(sorted(lines)) + "\n", encoding="utf-8")
        self.run_app("StateLayouts", option("write-state-layouts", (self.out / STATE_LAYOUTS).as_posix(), "--"), flag("unattended"))

    def write_saves(self) -> None:
        """시나리오마다 App 하나를 띄워 그 실행이 쓴 저장 파일을 모은다. 체인으로 돌리면 앞 단계가 쓴 런타임 id 만큼 바이트가 달라진다."""
        for scenario in LIST_SAVE_SCENARIO:
            name = scenario.rpartition("/")[2].partition(".")[0]
            user_data = self.automation_dir / "UserData" / "OutputCompare" / name   # App 은 자동화 폴더 밖의 사용자 데이터를 거절한다
            shutil.rmtree(user_data, ignore_errors=True)
            user_data.mkdir(parents=True)
            before = self._list_scenario_files()
            self.run_app(name, option("scenario", scenario), flag("dx12"), flag("unattended"), variable("gv_userSettingsFile", (user_data / "usersettings" / "usersettings.json").as_posix()),
                         environment={**os.environ, ENV_SW_USER_DATA_ROOT: str(user_data)})
            saved = {path.relative_to(user_data).as_posix(): path for path in user_data.rglob("*") if path.suffix in SAVE_SUFFIX}
            saved |= {Path(*path.relative_to(self.automation_dir).parts[2:]).as_posix(): path for path in self._list_scenario_files() - before}   # `<시나리오>/<pid>/` 를 뗀다
            if not saved:
                raise CommandError(f"시나리오 {scenario} 가 저장 파일({' · '.join(sorted(SAVE_SUFFIX))})을 하나도 남기지 않았다")
            for file_name, path in saved.items():
                target = self.out / SAVES_FOLDER / name / file_name
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(path, target)

    def write_minigame_replays(self, names: Iterable[str]) -> None:
        """미니게임마다 첫 씬부터 `MINIGAME_RECORD_TICKS` 틱을 기록한다. 기록하지 못한 미니게임(기록 중에 씬을 바꾸는 것 등)은 이름을 남기고 잇는다 — 견줄 때 두 쪽에 모두 없으면 차이가 아니다."""
        for name in names:
            path = self.out / SAVES_FOLDER / "minigames" / f"{name}.swreplay"
            path.parent.mkdir(parents=True, exist_ok=True)
            try:
                self.run_app(f"minigame_{name}", variable("gv_firstMinigame", name), variable("gv_hubAutoPlay", 0), variable("gv_fixedFrameDelta", 1 / 60), option("replayRecord", path.as_posix()),
                             option("replayRecordTicks", MINIGAME_RECORD_TICKS), flag("dx12"), flag("unattended"), timeout_seconds=MINIGAME_SECONDS)
            except CommandError as error:
                output.problem(error.problem._replace(severity=Severity.WARNING))
                self.list_failed_minigame.append(name)

    def _list_scenario_files(self) -> set[Path]:
        """시나리오 산출물 폴더(`<Automation>/<시나리오>/<pid>/`)의 저장 파일. 지금 없는 pid 의 폴더만 새로 생긴다."""
        return {path for path in self.automation_dir.glob("*/*/*") if path.suffix in SAVE_SUFFIX and path.relative_to(self.automation_dir).parts[0] not in ("Runs", "UserData")}

    def cook(self) -> None:
        """빈 DDC 로 처음부터 굽는다 — 공용 DDC 를 쓰면 쿠커 코드 지문(`Config/Build/CookCodeInputs.json`) 밖의 직렬화 코드가 바뀐 것을 옛 쿠킹본이 가린다."""
        ddc = self.out / DDC_FOLDER
        self.run_app("Cook", flag("cook-all", "--"), option("cooked-dir", (self.out / COOKED_FOLDER).as_posix(), "--"), option("pack-dir", (self.out / PACK_FOLDER_NAME).as_posix(), "--"),
                     option("ddc-dir", ddc.as_posix()), flag("dx12"), flag("unattended"))
        shutil.rmtree(ddc)

    def run(self, minigames: Iterable[str]) -> None:
        # 짧은 것부터 — 지면 굽기 전에 안다
        self.write_layouts()
        self.run_app("ShaderWarm", *make_shader_warm_arguments())
        self.write_saves()
        self.write_minigame_replays(minigames)
        self.cook()


def _read_minigame_names(root: Path) -> list[str]:
    """추적하는 미니게임 카탈로그(`*.minigames.xml`)의 이름을 사전 순으로."""
    paths = [root / path for path in list_tracked_files(root, "Content") if path.endswith(MINIGAME_CATALOG_SUFFIX)]
    names = sorted(element.attrib["name"] for path in paths for element in ElementTree.parse(path).getroot().iter("Minigame"))
    if not names:
        raise CommandError(f"Content 에서 미니게임 카탈로그({MINIGAME_CATALOG_SUFFIX})를 찾지 못했다")
    return names


def capture_outputs(root: Path, preset: str, out: Path) -> None:
    if out.exists() and any(out.iterdir()):
        raise CommandError(f"{out} 가 비어 있지 않다 — 기준값은 덮어쓰지 않는다")
    changes = list_tree_changes(root)
    if changes:
        raise CommandError(f"작업 트리에 커밋하지 않은 변경 {len(changes)} 개가 있다(예: {changes[0]}) — 기준값은 커밋의 산출물이다")
    missing = [scenario for scenario in LIST_SAVE_SCENARIO if not (root / make_source_disk_path(scenario)).is_file()]
    if missing:
        raise CommandError(f"시나리오 {missing[0]} 가 없다 — 옮겼으면 {Path(__file__).name} 의 LIST_SAVE_SCENARIO 를 고친다")
    require_preset_build(preset, cwd=root)
    out.mkdir(parents=True, exist_ok=True)
    capture = OutputCapture(root, preset, out)
    capture.run(_read_minigame_names(root))
    if capture.list_failed_minigame:
        output.add_summary(f"기록하지 못한 미니게임 {len(capture.list_failed_minigame)} 개: {' · '.join(capture.list_failed_minigame)}")
    (out / CAPTURE_RECORD).write_text(json.dumps({"commit": read_head_commit(root), "preset": preset, "failed_minigames": capture.list_failed_minigame}, indent=4) + "\n", encoding="utf-8")   # 마지막에 쓴다 — 없으면 덜 뜬 폴더다


class OutputCompareCommand(Command):
    """
    기준값을 뜬다(프리셋을 증분 빌드하고 App 을 돌린다 — 빌드하는 작업 폴더에서만. 다른 App 이 같은 Bin 에서 돌지 않을 때):
      py -3 -m Scripts output-compare capture <기준 폴더> [--preset Ninja-Release]

    두 기준값을 견준다(App 을 띄우지 않는다). 다르면 종료 코드 1:
      py -3 -m Scripts output-compare compare <옛 폴더> <새 폴더> [--repeat <옛 커밋을 한 번 더 뜬 폴더>] [--renames <표> …] [--all]

    같은 커밋을 두 번 떠서 견주면 실행마다 달라지는 항목이 나온다. 그 항목은 판정할 수 없으므로 --repeat 로 빼고 수와 이름을 적는다.
    --renames 는 옮기는 도구에 준 표를 그대로 받는다: move-source --pairs-file(old=new), move-asset --table(<옛 id> <새 id>), rename-symbol --pairs(.json).
    """

    name = "output-compare"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        modes = parser.add_subparsers(dest="mode", required=True)
        capture = modes.add_parser("capture", help="지금 커밋의 산출물을 기준 폴더에 뜬다")
        capture.add_argument("out", type=Path, help="기준 폴더(없거나 비어 있어야 한다)")
        capture.add_argument("--preset", default=RELEASE_PRESET, help=f"App 을 지을 프리셋(기본 {RELEASE_PRESET})")
        compare = modes.add_parser("compare", help="두 기준 폴더를 견준다")
        compare.add_argument("old", type=Path, help="옛 기준 폴더")
        compare.add_argument("new", type=Path, help="새 기준 폴더")
        compare.add_argument("--repeat", type=Path, help="옛 커밋을 한 번 더 뜬 폴더 — 옛 폴더와 이 폴더 사이에서도 다른 항목은 판정에서 뺀다")
        compare.add_argument("--renames", type=Path, nargs="+", default=[], help="옛 이름 → 새 이름 표(옮기는 도구에 준 표 그대로)")
        compare.add_argument("--all", action="store_true", help=f"차이를 모두 보인다(기본은 형식마다 {SHOWN_PER_GROUP} 개)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.mode == "capture":
            capture_outputs(context.root, args.preset, args.out.resolve())
            output.add_summary(f"{args.out.as_posix()} 에 떴다")
            return ExitCode.PASSED
        try:
            renames = RenameTable.load(args.renames)
            result, unstable = compare_captures(args.old, args.new, renames), []
            if args.repeat is not None:
                result, unstable = exclude_unstable(result, args.old, args.repeat, renames)
        except PackIndexError as error:
            raise CommandError(str(error)) from error
        _print_result(result, args.all)
        if unstable:
            output.data(f"같은 커밋에서도 달라 판정하지 않은 항목 {len(unstable)} 개: {' · '.join(unstable if args.all else unstable[:SHOWN_PER_GROUP])}{'' if args.all or len(unstable) <= SHOWN_PER_GROUP else ' …'}")
        return ExitCode.FAILURE if result.differences else ExitCode.PASSED


if __name__ == "__main__":
    sys.exit(OutputCompareCommand.main())
