"""
Scripts/source_edit/rename_table.py

개명 표(TSV) — 이름 조사(`naming-census`)가 쓰고, 사람이 새 이름을 채우고, `rename-symbol --pairs <표>.tsv` 가 읽는다.

칸(앞의 셋만 있어도 된다. 머리 줄이 없어도 이 차례로 읽는다):
- `old`     옛 이름. `형식.칸` · `열거형.값` 이면 그 형식 하나만 바꾼다. `/` 가 들면 저장소 기준 파일 · 폴더다.
- `new`     새 이름. `=` 는 그대로 두기로 정한 줄이다. 비어 있으면 아직 정하지 않은 줄이라 적용이 멈춘다.
- `paths`   바꿀 파일(`;` 로 잇는다). 비면 저장소 전체, `-` 면 도구가 바꿀 파일이 없고 손으로만 고친다. 그 사이 옮겨진 파일은 파일 이름으로 다시 찾는다.
- `group`   묶음 열쇠. 금지 이름 표에 적는 까닭에 들어간다.
- `owners`  옛 이름을 선언한 형식(`,`). 좁힌 줄이 놓친 사용처를 이 형식을 적은 파일에서 찾는다.
- `byHand`  같은 철자의 다른 이름이 함께 있어 손으로 고칠 파일(`;`). 도구가 건드리지 않고 자리를 알린다.
- 그 뒤(`suggest` · `declared` · `places` · `hint`)는 사람이 읽는 칸이라 적용이 보지 않는다.
"""

from __future__ import annotations

from collections import defaultdict
from pathlib import Path
from typing import Collection, Iterable, NamedTuple, Sequence

from common.script_command import CommandError

COLUMNS = ("old", "new", "paths", "group", "owners", "byHand", "suggest", "declared", "places", "hint")
TABLE_SUFFIX = ".tsv"
KEEP_NAME = "="
NO_PATHS = "-"


def is_path_name(old: str) -> bool:
    """표의 옛 이름이 식별자가 아니라 파일 · 폴더 경로인가."""
    return "/" in old


class TableRow(NamedTuple):
    old: str
    new: str = ""
    paths: str = ""
    group: str = ""
    owners: str = ""
    by_hand: str = ""
    suggest: str = ""
    declared: str = ""
    places: str = ""
    hint: str = ""


def write_rename_table(path: Path, list_row: Iterable[TableRow]) -> None:
    lines = ["\t".join(COLUMNS)] + ["\t".join(" ".join(cell.split()) for cell in row) for row in list_row]
    path.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")


def read_rename_rows(path: Path) -> list[tuple[int, TableRow]]:
    """(줄 번호, 줄). 머리 줄 · 빈 줄은 뺀다."""
    list_row: list[tuple[int, TableRow]] = []
    for number, line in enumerate(path.read_text(encoding="utf-8-sig").splitlines(), 1):
        cells = [cell.strip() for cell in line.split("\t")]
        if not line.strip() or cells[:2] == list(COLUMNS[:2]):
            continue
        if len(cells) < 2 or not cells[0]:
            raise CommandError(f"{path}:{number}: 탭으로 나눈 `옛 이름 · 새 이름` 이 없다")
        list_row.append((number, TableRow(*cells[:len(COLUMNS)])))
    return list_row


def _find_moved_files(list_path: Sequence[str], set_file: Collection[str], map_by_name: dict[str, list[str]], set_using: Collection[str]) -> tuple[list[str], list[str], list[str]]:
    """(찾은 파일 · 폴더, 정할 수 없는 까닭, 없어진 파일). 옮겨진 파일은 같은 이름의 파일 가운데 옛 이름이 든 것이 하나뿐일 때 그것이다."""
    list_found: list[str] = []
    list_problem: list[str] = []
    list_gone: list[str] = []
    for path in list_path:
        if path in set_file or any(file.startswith(path.rstrip("/") + "/") for file in set_using):
            list_found.append(path)
            continue
        candidates = [file for file in map_by_name.get(path.rsplit("/", 1)[-1], ()) if file in set_using]
        if len(candidates) == 1:
            list_found += candidates
        elif candidates:
            list_problem.append(f"{path} 가 없고 같은 이름의 파일이 여럿이다({', '.join(candidates)})")
        else:
            list_gone.append(path)
    return list_found, list_problem, list_gone


def make_table_pairs(table: Path, list_row: Sequence[tuple[int, TableRow]], list_file: Sequence[str], map_word_file: dict[str, set[str]], why: str) -> tuple[list[dict], list[str]]:
    """
    표의 줄을 `rename-symbol` 쌍으로. 반환은 (쌍, `표:줄: 문제`). @p map_word_file 은 옛 이름 → 그 낱말이 든 파일이다.
    좁힌 줄은 사람이 파일을 보고 정했으므로 멤버 접근도 바꾸고(`externalName`), 옛 이름을 막지 않는다. 겹침은 저장소 전체의 철자가 아니라 범위마다 본다(`scopeClash`).
    """
    map_by_name: dict[str, list[str]] = defaultdict(list)
    for file in list_file:
        map_by_name[file.rsplit("/", 1)[-1]].append(file)
    set_file = set(list_file)
    list_pair: list[dict] = []
    list_problem: list[str] = []
    for number, row in list_row:
        if row.new == KEEP_NAME or row.new == row.old:
            continue
        if not row.new:
            list_problem.append(f"{table.as_posix()}:{number}: '{row.old}' 의 새 이름이 비었다 — 새 이름을 적거나, 그대로 두기로 했으면 `{KEEP_NAME}` 를 적는다")
            continue
        if is_path_name(row.old):
            list_pair.append({"old": row.old, "new": row.new, "table": f"{table.as_posix()}:{number}"})
            continue
        set_using = map_word_file.get(row.old.rpartition(".")[2], set())
        by_hand, list_reason, list_gone = _find_moved_files([path for path in row.by_hand.split(";") if path], set_file, map_by_name, set_using)
        pair = {"old": row.old, "new": row.new, "why": f"{why}({row.group})" if why and row.group else why or row.group, "table": f"{table.as_posix()}:{number}", "scopeClash": True,
                "owners": [owner for owner in row.owners.split(",") if owner], "byHand": by_hand, "gone": list_gone}
        if row.paths and row.paths != NO_PATHS:
            pair["paths"], list_ambiguous, list_gone_path = _find_moved_files([path for path in row.paths.split(";") if path], set_file, map_by_name, set_using)
            list_reason += list_ambiguous
            pair["gone"] += list_gone_path
            if not pair["paths"] and not list_reason and set_using:   # 빈 `paths` 는 저장소 전체로 읽히므로 넘기지 않는다
                list_reason.append(f"적힌 파일이 모두 없는데 {len(set_using)} 파일이 아직 쓴다({', '.join(sorted(set_using)[:3])})")
            pair.update(ban=False, externalName=True)
        if list_reason:
            list_problem += [f"{table.as_posix()}:{number}: '{row.old}' — {reason}" for reason in list_reason]
        elif row.paths == NO_PATHS:
            pair["paths"] = []
            pair["handOnly"] = True
            list_pair.append(pair)
        elif not row.paths or pair["paths"]:
            list_pair.append(pair)
    return list_pair, list_problem
