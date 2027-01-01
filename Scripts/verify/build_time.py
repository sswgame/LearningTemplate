"""
Scripts/verify/build_time.py

빌드 시간 요약 — 지은 프리셋의 `.ninja_log`(명령마다 걸린 시간)와 `.ninja_deps`(목적 파일마다 읽은 헤더)를 읽는다. 빌드를 돌리지 않고 빌드 폴더에 쓰지 않는다
(`ninja -t deps` 는 로그를 다시 압축할 수 있어 쓰지 않고 파일을 바로 읽는다. `ninja -t targets` 는 build.ninja 만 읽는다).

묶음 검증은 프리셋 빌드가 통과할 때마다 요약을 이력(build/State/TestHistory/history.sqlite 의 표 `build`)에 쌓는다(`write_build_time`). 명령은 지금 로그를 요약해 앞 측정과 견준다.
값은 산출물마다 마지막 기록의 태스크 시간이다. 겹쳐 도는 부하 속의 값이라 벽시계보다 크고, 이번에 다시 짓지 않은 산출물은 앞 기록 그대로다.

  py -3 -m Scripts build-time                                       # 로그가 있는 프리셋 전부. 견주는 것은 이력의 다른 커밋 가운데 마지막 측정
  py -3 -m Scripts build-time Ninja-Debug --against <측정>          # 지금 로그와 그 측정
  py -3 -m Scripts build-time --measured <측정> --against <측정>    # 지정한 두 측정(앞 것이 새것)

<측정> 은 이력의 커밋(앞자리)이거나 이 명령이 --out 에 쓴 폴더다. 헤더 표의 차이는 폴더끼리만 난다(이력에는 헤더를 남기지 않는다).
화면에는 프리셋별 합과 큰 차이만 찍고, 타깃 · 번역 단위 · 링크 · 생성 단계 · 헤더 표는 --out 의 build_time.md 에 쓴다. 같은 폴더의 <프리셋>.json 이 다음에 견줄 측정이다.
"""

from __future__ import annotations

import argparse
import contextlib
import json
import re
import sqlite3
import statistics
import struct
import time
from collections import Counter
from dataclasses import dataclass
from pathlib import Path
from typing import Mapping, Sequence

from common.command_output import format_table_row, output
from common.git import read_head_commit, run_git_or_raise
from common.project_constants import ALL_PRESETS, DIR_BUILD, KEY_NINJA_PATH
from common.project_paths import SOURCE_FOLDER, SOURCE_ROOT, TEST_FOLDER, TEST_ROOT, get_build_dir
from common.run_process import ExitCode, run_process
from common.script_command import Command, CommandError, ScriptContext
from common.tool_download import load_toolchain_config
from verify.verify_record import DEFAULT_DATABASE, make_one_line, open_database


# ------------------------------------------------------------------------------
# 요약(.ninja_log)
# ------------------------------------------------------------------------------
NINJA_LOG = ".ninja_log"
NINJA_DEPS = ".ninja_deps"
MAX_BUILD_TIME_LINES = 15       # 요약에 찍는 타깃 · 번역 단위 · 차이 줄 수
MAX_STORED_BUILD_UNITS = 200    # 이력에 남기는 번역 단위 · 링크 · 생성 단계 수(큰 것부터) — 다음 요약이 차이를 이 안에서 낸다
NINJA_OBJECT = re.compile(r"(?:^|/)CMakeFiles/([^/]+)\.dir/(.+?)(?:\.obj|\.o|\.pch|\.gch|\.res)?$")   # (타깃, 번역 단위)
BUILD_EDGE_TYPES = (("compile", "컴파일"), ("link", "링크"), ("other", "그 밖"))
# 컴파일 가운데 따로 세는 몫(산출물 경로로 가른다). 서로 겹친다 — 유니티 묶음의 테스트는 둘 다에 든다.
COMPILE_PARTS = (("pch", "PCH", re.compile(r"/cmake_pch\.")), ("unity", "유니티", re.compile(r"/Unity/")), ("test", "테스트", re.compile(r"unity_Test_|/__/Test/|^Test/")))
SUMMARY_SECTIONS = (("targets", "타깃"), ("units", "TU"), ("links", "링크"), ("others", "생성 · 그 밖"))   # 이름 → ms 인 칸


@dataclass(frozen=True)
class BuildEdge:
    """빌드 그래프의 명령 하나와 마지막으로 돈 시간."""

    edge_type: str    # `BUILD_EDGE_TYPES` 의 이름
    output: str       # 빌드 폴더 기준 경로(`_name_outputs`)
    milliseconds: int


def _name_outputs(list_output: Sequence[str]) -> str:
    """
    명령 하나의 이름 — 재구성은 `build.ninja`, 산출물이 하나 · 둘(dll + lib)이면 이름 차례의 첫째(로그의 줄 차례는 재압축에 바뀐다), 셋 이상(리플렉션 파서 · 생성기)이면 가장 많이 쓴 폴더다.
    파서의 첫 산출물 이름은 형식을 하나 더하면 바뀌어 앞 측정과 견줄 수 없다.
    """
    if "build.ninja" in list_output:
        return "build.ninja"
    if len(list_output) < 3:
        return min(list_output)
    map_folder = Counter(output.rpartition("/")[0] for output in list_output)
    return f"{min(map_folder, key=lambda folder: (-map_folder[folder], folder))}/"


def read_build_edges(log_text: str, targets_text: str, build_folder: Path) -> list[BuildEdge]:
    """
    `.ninja_log` 의 산출물마다 마지막 기록. 지금 그래프의 산출물(@p targets_text 는 `ninja -t targets all` 의 `<산출물>: <규칙>` 줄)만 센다 —
    지우거나 이름을 바꾼 소스의 기록은 재압축 때까지 로그에 남는다. 산출물이 여럿인 명령은 (시작, 끝, 명령 해시)가 같아 한 번만 센다.
    """
    map_rule = dict(line.rsplit(": ", 1) for line in targets_text.splitlines() if ": " in line)
    map_latest: dict[str, tuple[str, str, str]] = {}
    for line in log_text.splitlines():
        list_field = line.split("\t")   # 시작 ms · 끝 ms · mtime · 산출물 · 명령 해시
        if len(list_field) == 5 and list_field[3] in map_rule:
            map_latest[list_field[3]] = (list_field[0], list_field[1], list_field[4])
    map_output: dict[tuple[str, str, str], list[str]] = {}
    for output, command in map_latest.items():
        map_output.setdefault(command, []).append(output)
    prefix = f"{build_folder.as_posix()}/"   # 생성 단계의 산출물은 절대 경로로 적힌다
    return [BuildEdge("compile" if "_COMPILER__" in map_rule[list_output[0]] else "link" if "_LINKER__" in map_rule[list_output[0]] else "other",
                      _name_outputs([output.removeprefix(prefix) for output in list_output]), int(end) - int(start)) for (start, end, _), list_output in map_output.items()]


def summarize_build(list_edge: Sequence[BuildEdge]) -> dict:
    """명령들의 요약(ms) — 종류마다 합과 수, 컴파일의 중앙값과 몫(`COMPILE_PARTS`), 타깃마다 컴파일 합, 번역 단위 · 링크 · 생성 단계는 큰 것부터 `MAX_STORED_BUILD_UNITS` 개."""
    def sum_edges(list_part: Sequence[BuildEdge]) -> list[int]:
        return [sum(edge.milliseconds for edge in list_part), len(list_part)]

    def keep_largest(list_named: Sequence[tuple[str, int]]) -> dict[str, int]:
        map_milliseconds: Counter[str] = Counter()
        for name, milliseconds in list_named:
            map_milliseconds[name] += milliseconds
        return dict(sorted(map_milliseconds.items(), key=lambda item: (-item[1], item[0]))[:MAX_STORED_BUILD_UNITS])

    map_type = {edge_type: [edge for edge in list_edge if edge.edge_type == edge_type] for edge_type, _ in BUILD_EDGE_TYPES}
    list_compile = map_type["compile"]
    map_target: Counter[str] = Counter()
    list_unit: list[tuple[str, int]] = []
    for edge in list_compile:
        match = NINJA_OBJECT.search(edge.output)
        target, unit = (match[1], match[2]) if match else ("?", edge.output)
        map_target[target] += edge.milliseconds
        list_unit.append((f"{target}/{unit}", edge.milliseconds))
    return {"totals": {edge_type: sum_edges(list_part) for edge_type, list_part in map_type.items()},
            "parts": {part: sum_edges([edge for edge in list_compile if pattern.search(edge.output)]) for part, _, pattern in COMPILE_PARTS},
            "compile_median": statistics.median(edge.milliseconds for edge in list_compile) if list_compile else 0,
            "targets": dict(map_target), "units": keep_largest(list_unit),
            **{section: keep_largest([(edge.output, edge.milliseconds) for edge in map_type[edge_type]]) for section, edge_type in (("links", "link"), ("others", "other"))}}


def _list_changes(summary: Mapping, previous: Mapping, section: str) -> list[tuple[int, str]]:
    """@p section 칸의 (차이 ms, 이름), 큰 것부터. 타깃은 전부를 남기므로 한쪽에 없으면 0 이고, 나머지는 큰 것만 남기므로 두 쪽에 다 있는 것만 견준다."""
    after, before = summary[section], previous[section]
    names = {*after, *before} if section == "targets" else set(after) & set(before)
    return sorted(((after.get(name, 0) - before.get(name, 0), name) for name in names if after.get(name, 0) != before.get(name, 0)), key=lambda item: (-abs(item[0]), item[1]))


def _format_build_time(preset: str, summary: dict, previous: dict | None) -> list[str]:
    """첫 줄은 합계 한 줄(검증 출력), 나머지는 칸마다(`SUMMARY_SECTIONS`) 상위와 타깃 차이(요약 로그). @p previous 가 있으면 값마다 차이를 붙인다."""
    def make_delta(milliseconds: int, before: int | None) -> str:
        return "" if before is None else f" ({(milliseconds - before) / 1000:+.1f})"

    list_part: list[str] = []
    for edge_type, label in BUILD_EDGE_TYPES:
        milliseconds, count = summary["totals"][edge_type]
        before_ms, before_count = previous["totals"][edge_type] if previous else (None, None)
        count_delta = "" if before_count is None else f" ({count - before_count:+d})"
        list_part.append(f"{label} {milliseconds / 1000:.1f} 초{make_delta(milliseconds, before_ms)} {count} 개{count_delta}")
    list_line = [f"{preset} 빌드 시간(산출물마다 마지막 기록의 태스크 초{'' if previous else ', 앞 요약 없음'}): {' · '.join(list_part)}"]
    for section, title in SUMMARY_SECTIONS:
        list_line.append(f"[{title} 상위]")
        for name, milliseconds in sorted(summary[section].items(), key=lambda item: (-item[1], item[0]))[:MAX_BUILD_TIME_LINES]:
            before = previous[section].get(name) if previous else None
            missing = " (앞 요약에 없음)" if previous and before is None else ""
            list_line.append(f"  {milliseconds / 1000:8.1f}{make_delta(milliseconds, before)}{missing}  {name}")
    if previous:
        list_changed = _list_changes(summary, previous, "targets")[:MAX_BUILD_TIME_LINES]
        list_line.append(f"[타깃 차이 상위]{'' if list_changed else ' 없음'}")
        list_line.extend(f"  {delta / 1000:+8.1f}  {name}" for delta, name in list_changed)
    return list_line


# ------------------------------------------------------------------------------
# 이력
# ------------------------------------------------------------------------------
def read_ninja_targets(project_root: Path, preset: str, timeout_seconds: float | None = None) -> str:
    """`ninja -t targets all` 의 출력 — 지금 그래프의 산출물과 규칙. 툴체인 캐시는 @p project_root(빌드 폴더가 있는 메인 작업 폴더)의 것이다."""
    config = load_toolchain_config(project_root)
    if config is None:
        raise CommandError("툴체인 캐시가 없다 - `py -3 -m Scripts setup --install` 을 먼저 돌린다")
    listed = run_process([config[KEY_NINJA_PATH], "-C", get_build_dir(preset, project_root), "-t", "targets", "all"], timeout_seconds=timeout_seconds)
    if not listed.succeeded:
        raise CommandError(f"ninja -t targets exit={listed.return_code} {make_one_line(listed.stderr or listed.stdout)}")
    return listed.stdout


def _read_previous(connection: sqlite3.Connection, preset: str, commit_sha: str) -> tuple[str, dict] | None:
    """견줄 앞 측정 (커밋, 요약) — 같은 프리셋의 다른 커밋 가운데 마지막 것이다(같은 커밋을 다시 지어도 견주는 상대가 바뀌지 않는다). 칸이 다른 옛 요약은 건너뛴다."""
    for sha, text in connection.execute("SELECT commitSha, summary FROM build WHERE preset = ? AND commitSha != ? ORDER BY recordedAtUnixMs DESC", (preset, commit_sha)):
        if (summary := json.loads(text)).keys() >= {section for section, _ in SUMMARY_SECTIONS}:
            return sha[:10], summary
    return None


def write_build_time(project_root: Path, preset: str, commit_sha: str, targets_text: str) -> str:
    """지은 프리셋의 `.ninja_log` 를 요약해 이력에 쌓고 `Testing/Logs/verify.buildtime.log` 에 적는다. 검증 출력에 찍을 한 줄을 돌려준다."""
    build_folder = get_build_dir(preset, project_root)
    summary = summarize_build(read_build_edges((build_folder / NINJA_LOG).read_text(encoding="utf-8", errors="replace"), targets_text, build_folder))
    with contextlib.closing(open_database(project_root / DEFAULT_DATABASE)) as connection:
        previous = _read_previous(connection, preset, commit_sha)
        connection.execute("INSERT OR REPLACE INTO build VALUES (?, ?, ?, ?)", (preset, commit_sha, json.dumps(summary), int(time.time() * 1000)))
        connection.commit()
    list_line = _format_build_time(preset, summary, previous and previous[1])
    log = build_folder / "Testing" / "Logs" / "verify.buildtime.log"
    log.parent.mkdir(parents=True, exist_ok=True)
    log.write_text("".join(f"{line}\n" for line in list_line), encoding="utf-8")
    return f"{list_line[0]} - {log.relative_to(project_root).as_posix()}"


# ------------------------------------------------------------------------------
# 헤더를 고칠 때 다시 짓는 양(.ninja_deps)
# ------------------------------------------------------------------------------
DEPS_SIGNATURE = b"# ninjadeps\n"
DEPS_VERSION = 4
DEPS_RECORD_FLAG = 0x80000000            # 기록 크기의 맨 위 비트 — 1 이면 의존 기록, 0 이면 경로 기록
HEADER_SUFFIXES = (".h", ".hpp", ".inl")
FANOUT_SHARES = (0.9, 0.5, 0.25, 0.1)    # 헤더 하나가 번역 단위의 이만큼 이상을 다시 짓게 하는 수를 센다. 마지막 값보다 좁게 퍼진 헤더는 표에 적지 않는다
CHURN_DAYS = 30


def read_ninja_deps(data: bytes) -> dict[str, list[str]]:
    """
    `.ninja_deps` 의 산출물마다 마지막 의존 목록(적힌 경로 그대로). 형식은 ninja `src/deps_log.h` 다: 머리 `# ninjadeps` 와 판, 그 뒤 4 바이트 크기로 시작하는 기록의 이어짐.
    짓는 도중 · 끊긴 빌드의 반쯤 쓴 마지막 기록은 ninja 처럼 버린다. 모르는 판이면 멈춘다.
    """
    header_size = len(DEPS_SIGNATURE) + 4
    if not data.startswith(DEPS_SIGNATURE) or len(data) < header_size or (version := struct.unpack_from("<i", data, len(DEPS_SIGNATURE))[0]) != DEPS_VERSION:
        raise CommandError(f"{NINJA_DEPS} 가 판 {DEPS_VERSION} 이 아니다({version if data.startswith(DEPS_SIGNATURE) and len(data) >= header_size else '머리가 다르다'}) - ninja 를 올렸으면 읽기를 맞춘다")
    list_path: list[str] = []
    map_deps: dict[int, tuple[int, ...]] = {}
    position = header_size
    while position + 4 <= len(data):
        size = struct.unpack_from("<I", data, position)[0]
        position += 4
        is_deps, size = bool(size & DEPS_RECORD_FLAG), size & ~DEPS_RECORD_FLAG
        if position + size > len(data):
            break
        if is_deps:
            numbers = struct.unpack_from(f"<{size // 4}i", data, position)   # 산출물 번호 · mtime(둘) · 입력 번호 …
            map_deps[numbers[0]] = numbers[3:]
        else:
            list_path.append(data[position:position + size - 4].rstrip(b"\0").decode("utf-8", errors="replace"))   # 끝 4 바이트는 번호의 검사 값이다
        position += size
    return {list_path[output]: [list_path[index] for index in list_input] for output, list_input in map_deps.items()}


def compute_header_fanout(map_deps: Mapping[str, Sequence[str]], list_edge: Sequence[BuildEdge], project_root: Path, preset: str) -> dict[str, list[int]]:
    """`Source` · `Test` · `build`(생성 · vcpkg) 아래 헤더(저장소 기준 경로)마다 [그 헤더를 읽는 번역 단위 수, 그것들의 컴파일 ms 합]. PCH 로 받은 헤더도 목적 파일의 의존에 적혀 있다."""
    root, build_prefix, list_root = f"{project_root.as_posix()}/", f"{DIR_BUILD}/{preset}/", (SOURCE_ROOT, TEST_ROOT, f"{DIR_BUILD}/")
    map_header: dict[str, str] = {}    # 적힌 경로 → 저장소 기준(헤더가 아니거나 그 밖의 것이면 빈 글)

    def to_header(path: str) -> str:
        text = path.replace("\\", "/")
        if not text.endswith(HEADER_SUFFIXES):
            return ""
        if text[:len(root)].lower() == root.lower():
            return text[len(root):] if text[len(root):].startswith(list_root) else ""
        return "" if Path(text).is_absolute() else build_prefix + text

    map_count: Counter[str] = Counter()
    map_milliseconds: Counter[str] = Counter()
    for edge in list_edge:
        if edge.edge_type != "compile":
            continue
        set_header: set[str] = set()
        for path in map_deps.get(edge.output, ()):
            header = map_header.get(path)
            if header is None:
                header = map_header[path] = to_header(path)
            set_header.add(header)
        for header in set_header - {""}:
            map_count[header] += 1
            map_milliseconds[header] += edge.milliseconds
    return {header: [count, map_milliseconds[header]] for header, count in sorted(map_count.items())}


def parse_header_commits(log_text: str) -> list[set[str]]:
    """`git log --format=%x00 --name-only` 에서 파일을 바꾼 커밋마다 고친 헤더(없으면 빈 것)."""
    return [{path for path in list_path if path.endswith(HEADER_SUFFIXES)} for block in log_text.split("\0") if (list_path := block.split("\n")) and any(list_path)]


def format_fanout(summary: Mapping, previous: Mapping | None, list_commit: Sequence[set[str]]) -> list[str]:
    """헤더마다 다시 짓는 번역 단위 수와 태스크 초. @p list_commit 은 최근 `CHURN_DAYS` 일의 커밋마다 고친 헤더다(개명 전 경로의 커밋은 세지 않는다)."""
    map_header, unit_count = summary["headers"], summary["totals"]["compile"][1]
    map_before = (previous or {}).get("headers", {})
    map_churn = Counter(header for commit in list_commit for header in commit)

    def format_row(header: str) -> str:
        count, milliseconds = map_header[header]
        delta = f" ({count - map_before[header][0]:+d})" if header in map_before else ""
        return f"  {count:6d}{delta} TU  {milliseconds / 1000:8.0f} 초  커밋 {map_churn[header]:3d}  {header}"

    def count_wide(share: float) -> int:
        return sum(count >= share * unit_count for count, _ in map_header.values())

    def count_wide_commits(share: float) -> int:
        return sum(any(map_header.get(header, (0, 0))[0] >= share * unit_count for header in commit) for commit in list_commit)

    list_wide = [header for header, (count, _) in map_header.items() if count >= FANOUT_SHARES[-1] * unit_count]
    list_frequent = sorted((header for header in map_header if map_churn[header]), key=lambda header: (-map_churn[header] * map_header[header][1], header))[:MAX_BUILD_TIME_LINES * 2]
    return [f"[헤더를 고칠 때] 헤더 {len(map_header)} 개(Source · Test · 생성 · vcpkg) 가운데 TU 의 " + " · ".join(f"{share:.0%} 이상 {count_wide(share)}" for share in FANOUT_SHARES),
            f"  최근 {CHURN_DAYS} 일 커밋 {len(list_commit)} 개 가운데 그런 헤더를 고친 것 " + " · ".join(f"{share:.0%} {count_wide_commits(share)}" for share in FANOUT_SHARES),
            "[자주 고치고 넓게 퍼지는 헤더(커밋 수 × 초)]", *map(format_row, list_frequent),
            f"[넓게 퍼지는 헤더(TU 의 {FANOUT_SHARES[-1]:.0%} 이상)]", *map(format_row, sorted(list_wide, key=lambda header: (-map_header[header][1], header)))]


# ------------------------------------------------------------------------------
# build-time 명령
# ------------------------------------------------------------------------------
REPORT_FOLDER = Path(DIR_BUILD) / "build-time"
REPORT_NAME = "build_time.md"
MAX_SHOWN_CHANGES = 5           # 화면에 찍는 프리셋마다의 차이 수


def _make_totals_table(list_row: Sequence[tuple[str, str, dict, dict | None]]) -> list[str]:
    """프리셋별 합의 markdown 표. 괄호는 견준 측정과의 차이다."""
    def make_cell(summary: dict, previous: dict | None, group: str, name: str) -> str:
        milliseconds, count = summary[group][name]
        if previous is None:
            return f"{count:,} / {milliseconds / 1000:,.0f}"
        before_ms, before_count = previous[group][name]
        count_delta = f" ({count - before_count:+,})" if count != before_count else ""
        time_delta = f" ({(milliseconds - before_ms) / 1000:+,.0f})" if milliseconds != before_ms else ""
        return f"{count:,}{count_delta} / {milliseconds / 1000:,.0f}{time_delta}"

    list_line = [format_table_row(["프리셋", "측정", "컴파일 TU / 초", "TU 중앙값", "링크 수 / 초", "생성 · 그 밖 수 / 초", *(f"{label} TU / 초" for _, label, _ in COMPILE_PARTS)]),
                 format_table_row(["---", "---", *(["---:"] * (4 + len(COMPILE_PARTS)))])]
    for preset, label, summary, previous in list_row:
        cells = [make_cell(summary, previous, "totals", edge_type) for edge_type, _ in BUILD_EDGE_TYPES]
        cells.insert(1, f"{summary['compile_median'] / 1000:.1f}")
        list_line.append(format_table_row([preset, label, *cells, *(make_cell(summary, previous, "parts", part) for part, _, _ in COMPILE_PARTS)]))
    return list_line


def _make_change_lines(preset: str, label: str, summary: dict, previous: dict) -> list[str]:
    """화면에 찍을 큰 차이 — 칸마다 하나의 목록으로 모아 큰 것부터."""
    list_change = sorted(((delta, f"{title} {name}") for section, title in SUMMARY_SECTIONS for delta, name in _list_changes(summary, previous, section)), key=lambda item: (-abs(item[0]), item[1]))
    return [f"{preset} 큰 차이({label} 대비, 초){'' if list_change else ' 없음'}", *(f"  {delta / 1000:+8.1f}  {text}" for delta, text in list_change[:MAX_SHOWN_CHANGES])]


class BuildTimeCommand(Command):
    name = "build-time"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("presets", nargs="*", metavar="프리셋", help="없으면 로그(측정 폴더면 그 안의 요약)가 있는 프리셋 전부")
        parser.add_argument("--measured", metavar="측정", help="지금 로그 대신 볼 측정(이력의 커밋 앞자리 · 이 명령이 쓴 폴더)")
        parser.add_argument("--against", metavar="측정", help="견줄 측정(없으면 이력의 다른 커밋 가운데 마지막)")
        parser.add_argument("--out", type=Path, help=f"전체 표({REPORT_NAME})와 요약(<프리셋>.json)을 쓸 폴더(없으면 이 작업 폴더의 {REPORT_FOLDER.as_posix()})")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        main_root, out = context.main_root, (args.out or context.root / REPORT_FOLDER).resolve()
        head = read_head_commit(main_root)
        list_row: list[tuple[str, str, dict, dict | None]] = []
        list_change: list[str] = []
        with contextlib.closing(self._open_history(main_root)) as connection:
            list_preset = args.presets or [preset for preset in ALL_PRESETS if self._has_reference(connection, main_root, preset, args.measured)]
            if not list_preset:
                raise CommandError(f"빌드 로그가 있는 프리셋이 없다({main_root / DIR_BUILD})" if args.measured is None else f"측정 {args.measured} 에 프리셋이 하나도 없다")
            for preset in list_preset:
                label, summary = self._read_log(main_root, preset) if args.measured is None else self._read_reference(connection, preset, args.measured)
                before = self._read_reference(connection, preset, args.against) if args.against else _read_previous(connection, preset, head)
                list_row.append((preset, label, summary, before and before[1]))
                list_change += _make_change_lines(preset, before[0], summary, before[1]) if before else []
        list_commit = self._read_header_commits(main_root) if any("headers" in summary for _, _, summary, _ in list_row) else []
        list_detail: list[str] = []
        for preset, _, summary, previous in list_row:
            list_detail += ["", f"## {preset}", "", "```text", *_format_build_time(preset, summary, previous), *(format_fanout(summary, previous, list_commit) if "headers" in summary else ()), "```"]
        list_table = _make_totals_table(list_row)
        if list_alone := [preset for preset, _, _, previous in list_row if previous is None]:
            list_change.append(f"이력에 견줄 앞 측정이 없다: {' · '.join(list_alone)}")
        out.mkdir(parents=True, exist_ok=True)
        for preset, _, summary, _ in list_row:   # 견줄 측정을 모두 읽은 뒤에 쓴다 — --against 가 같은 폴더일 수 있다
            (out / f"{preset}.json").write_text(json.dumps(summary, ensure_ascii=False), encoding="utf-8")
        (out / REPORT_NAME).write_text("\n".join(["# 빌드 시간", "", "산출물마다 마지막 기록의 태스크 시간(초). 괄호는 견준 측정과의 차이다.", "", *list_table, *list_detail]) + "\n", encoding="utf-8")
        output.data("\n".join([*list_table, *list_change]))
        output.add_summary(f"전체 {(out / REPORT_NAME).as_posix()}")
        return ExitCode.PASSED

    @staticmethod
    def _read_header_commits(main_root: Path) -> list[set[str]]:
        return parse_header_commits(run_git_or_raise(["log", f"--since={CHURN_DAYS}.days", "--no-merges", "--format=%x00", "--name-only", "--", SOURCE_FOLDER, TEST_FOLDER], cwd=main_root))

    @staticmethod
    def _open_history(main_root: Path) -> sqlite3.Connection:
        """이력을 읽기 전용으로 연다. 파일이나 표 `build` 가 없으면(한 번도 쌓지 않았다) 빈 이력이다."""
        path = main_root / DEFAULT_DATABASE
        if path.is_file():
            connection = sqlite3.connect(f"{path.resolve().as_uri()}?mode=ro", uri=True)
            if connection.execute("SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'build'").fetchone():
                return connection
            connection.close()
        return open_database(Path(":memory:"))

    @staticmethod
    def _has_reference(connection: sqlite3.Connection, main_root: Path, preset: str, reference: str | None) -> bool:
        if reference is None:
            return (get_build_dir(preset, main_root) / NINJA_LOG).is_file()
        if Path(reference).is_dir():
            return (Path(reference) / f"{preset}.json").is_file()
        return connection.execute("SELECT 1 FROM build WHERE preset = ? AND substr(commitSha, 1, ?) = ?", (preset, len(reference), reference)).fetchone() is not None

    @staticmethod
    def _read_log(main_root: Path, preset: str) -> tuple[str, dict]:
        """(로그를 마지막으로 쓴 때, 지금 로그의 요약과 헤더 표)."""
        build_folder = get_build_dir(preset, main_root)
        log = build_folder / NINJA_LOG
        if not log.is_file():
            raise CommandError(f"{log} 가 없다 - {preset} 을 짓지 않았다")
        list_edge = read_build_edges(log.read_text(encoding="utf-8", errors="replace"), read_ninja_targets(main_root, preset), build_folder)
        headers = compute_header_fanout(read_ninja_deps((build_folder / NINJA_DEPS).read_bytes()), list_edge, main_root, preset)
        return time.strftime("%m-%d %H:%M", time.localtime(log.stat().st_mtime)), {**summarize_build(list_edge), "headers": headers}

    @staticmethod
    def _read_reference(connection: sqlite3.Connection, preset: str, reference: str) -> tuple[str, dict]:
        """(이름, 요약) — @p reference 는 이 명령이 쓴 폴더이거나 이력의 커밋 앞자리다."""
        if Path(reference).is_dir():
            path = Path(reference) / f"{preset}.json"
            if not path.is_file():
                raise CommandError(f"{path} 가 없다 - 그 측정에 {preset} 이 없다")
            return reference, json.loads(path.read_text(encoding="utf-8"))
        rows = connection.execute("SELECT commitSha, summary FROM build WHERE preset = ? AND substr(commitSha, 1, ?) = ?", (preset, len(reference), reference)).fetchall()
        if len(rows) != 1:
            raise CommandError(f"측정 '{reference}' 은 폴더가 아니고 이력에서 {preset} 의 커밋 {len(rows)} 개와 맞는다")
        return rows[0][0][:10], json.loads(rows[0][1])
