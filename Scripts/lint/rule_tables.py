"""
Scripts/lint/rule_tables.py

린트 규칙의 표 형식 — 규칙 모듈은 판정만 하고, 표 경로 · 머리 칸 확인 · 까닭 검사 · 낡은 줄 찾기 · 래칫 기준선 쓰기는 이 형식이 한다.
예전에는 규칙 모듈마다 표 읽기 · "까닭이 비었다" · 낡은 예외 · 기준선 래칫을 손으로 다시 짜, 표 모양이 규칙마다 달라졌다(목록 · 사전 · `_why` · `_reason`).

경로: 규칙 id 하나에 표 하나 — 규칙 폴더 `Scripts/lint/rules/<규칙>/<규칙 id 의 PascalCase>.json`(`code-patterns` → `code_patterns/CodePatterns.json`), 린트 밖에서도 읽는
표만 `Config/Lint/`(그 폴더에 파일을 두면 공유 표다 — 이름을 적는 목록은 없다). 경로는 `get_table_path` 만 짓는다.
기계가 통째로 다시 쓰는 표는 같은 머리에 종류를 붙인 다른 파일이다(`MagicLiteralsBaseline.json` · `NamingWordsBannedNames.json`) — 사람이 까닭을 적는
예외와 `--ratchet` 이 다시 쓰는 수를 한 파일에 두면 갈래마다 병합이 부딪힌다(ESLint 설정과 `eslint-suppressions.json`, PHPStan `phpstan-baseline.neon` 이 나눈 것과 같다).

머리: 모든 표는 `_comment`(무엇을 담고 누가 읽는가) 하나를 머리로 두고, 칸 키는 모두 `_` 접두 camelCase 다 — 읽을 때 형식이 확인한다.

두 형식:
- `ExceptionTable` — 칸 → {키: 까닭}(언리얼 ini 의 섹션 → 키 = 값). 값은 까닭 글이다(까닭과 수를 함께 드는 줄은 `Baseline` 의 `_reason`). 까닭이 빈 줄은
  위반이고(clang-tidy NOLINT 는 까닭을 강제하지 않아 이유 없는 예외가 쌓인다), 판정이 쓴 키를 기록해 저장소 전체 실행에서 쓰이지 않은 줄을 낡은 예외로 낸다
  (ESLint `--report-unused-disable-directives`).
- `Baseline` — 파일 → 종류 → 수(줄마다 선택 `_reason`). 늘면 실패, 줄면 `--ratchet` 이 낮추고, 올리는 길은 `--accept` 하나다. 파일 하나가 한 줄이라
  갈래가 다른 파일을 고쳐도 병합이 부딪히지 않는다.
"""

from __future__ import annotations

import functools
import json
from pathlib import Path
from typing import Callable, Iterable, Mapping, Sequence

from common.config_file import require_table, require_table_head
from common.project_paths import get_project_root

TABLE_FOLDER = "Config/Lint/"   # 린트 밖에서도 읽는 표
RULE_FOLDER = "Scripts/lint/rules/"   # 규칙마다 폴더 하나 — 린트만 읽는 표는 그 안에 둔다


@functools.cache
def _list_shared_tables() -> frozenset[str]:
    """
    린트 밖에서도 읽는 표의 이름 — `Config/Lint/` 에 있는 파일이다(이름 이력은 개명 도구가 읽고 쓴다). 표를 그 폴더로 옮기면 공유 표가 되고 규칙 폴더로 옮기면
    그 규칙만의 표가 된다. 이름을 따로 적은 목록을 두면 표를 옮길 때 고칠 곳이 둘이다. 같은 이름이 두 폴더에 다 있으면 `find_orphan_tables` 가 규칙 폴더 쪽을 주인 없는 표로 낸다.
    """
    return frozenset(path.name for path in (get_project_root() / TABLE_FOLDER).glob("*.json"))


def get_table_path(rule_id: str, kind: str = "") -> str:
    """규칙 @p rule_id 의 표 경로(저장소 기준) — @p kind 는 같은 규칙의 기계가 쓰는 표(`Baseline` · `BannedNames`)."""
    name = "".join(part.capitalize() for part in rule_id.split("-")) + kind + ".json"
    return TABLE_FOLDER + name if name in _list_shared_tables() else f"{RULE_FOLDER}{rule_id.replace('-', '_')}/{name}"


def read_table(project_root: Path, path: str) -> dict:
    """표 하나를 읽고 머리를 확인한다. 파일이 없으면 멈춘다(빈 표로 대신하지 않는다)."""
    return require_table(project_root / path)


def read_rule_table(project_root: Path, rule_id: str, kind: str = "") -> dict:
    return read_table(project_root, get_table_path(rule_id, kind))


def _get_reason(value: object) -> str:
    """예외 값의 까닭 글(글이 아니면 빈 글 — 까닭 없는 줄로 센다)."""
    return value.strip() if isinstance(value, str) else ""


class ExceptionTable:
    """
    사유가 붙은 예외 표 — 칸(@p sections) → {키: 까닭}. 판정은 `allows` · `allows_prefix` 로 묻고(쓴 키가 기록된다),
    끝에 `list_problems` 가 까닭 빈 줄과(저장소 전체일 때) 쓰이지 않은 줄을 낸다. 칸이 없으면 멈춘다.
    """

    def __init__(self, path: str, data: Mapping, sections: Sequence[str]) -> None:
        require_table_head(path, data)
        self.path = path
        self._map_section: dict[str, dict[str, object]] = {}
        for section in sections:
            if section not in data:
                raise ValueError(f"{path}: 칸 `{section}` 이 없다")
            entries = data[section]
            if not isinstance(entries, dict):
                raise ValueError(f"{path}: 칸 `{section}` 은 키 → 까닭 객체여야 한다")
            self._map_section[section] = dict(entries)
        self._set_used: set[tuple[str, str]] = set()

    @classmethod
    def load(cls, project_root: Path, rule_id: str, sections: Sequence[str]) -> "ExceptionTable":
        path = get_table_path(rule_id)
        return cls(path, read_table(project_root, path), sections)

    @classmethod
    def make(cls, rule_id: str, **sections: Mapping[str, object]) -> "ExceptionTable":
        """파일 없이 만든 표 — 규칙 모듈의 판정 테스트가 쓴다."""
        return cls(get_table_path(rule_id), {"_comment": "테스트 표", **sections}, tuple(sections))

    def get(self, section: str) -> dict[str, object]:
        return self._map_section[section]

    def mark_used(self, section: str, key: str) -> None:
        self._set_used.add((section, key))

    def allows(self, section: str, key: str) -> bool:
        """@p key 가 칸에 있으면 쓴 것으로 기록하고 참."""
        if key not in self._map_section[section]:
            return False
        self.mark_used(section, key)
        return True

    def allows_prefix(self, section: str, text: str) -> bool:
        """칸의 키 가운데 @p text 의 앞머리인 것이 있으면 쓴 것으로 기록하고 참(폴더 · 경로 앞머리 예외)."""
        for key in self._map_section[section]:
            if text.startswith(key):
                self.mark_used(section, key)
                return True
        return False

    def hint(self, section: str) -> str:
        """위반 안내 끝 — 예외를 어디에 적는가."""
        return f"{self.path} 의 {section} 에 까닭과 함께"

    def list_problems(self, whole_repo: bool) -> list[str]:
        """까닭이 빈 줄(늘)과 쓰이지 않은 줄(@p whole_repo 일 때만 — 바뀐 파일만 보고 "쓰이지 않는다" 고 말할 수 없다). 낡은 줄은 모든 칸에서 센다.
        칸마다 끌 수 있으면 꺼 둔 칸에 낡은 줄이 쌓인다 — 판정이 예외를 묻는 자리마다 `allows` · `allows_prefix` · `mark_used` 로 쓴 키를 남긴다."""
        list_problem = [f"{self.path}: {section} '{key}' 의 까닭이 비었다" for section, entries in self._map_section.items()
                        for key, value in entries.items() if not _get_reason(value)]
        if whole_repo:
            for section in self._map_section:
                list_problem += [f"{self.path}: 낡은 예외 {section} '{key}' — 더는 걸리지 않는다, 줄을 지운다"
                                 for key in self._map_section[section] if (section, key) not in self._set_used]
        return list_problem


class Baseline:
    """
    래칫 기준선 표 — `_files` 칸에 파일 → 종류 → 수. 판정(`compare`)은 늘면 실패 · 줄면 낮추라고 하고, `lower` · `accept` 가 고친 뒤 `write` 가
    머리(`_comment`)를 지켜 파일 하나를 한 줄로 쓴다. 파일이 없으면 멈춘다(빈 기준선으로 돌면 검사 없이 지나갈 수 있다).
    """

    def __init__(self, path: str, data: Mapping) -> None:
        require_table_head(path, data)
        self.path = path
        self.comment: str = data["_comment"]
        self.files: dict[str, dict[str, int]] = {}
        self.reasons: dict[str, str] = {}   # 줄마다 선택 `_reason` — 까닭이 있는 줄은 수가 모두 0 이어도 남는다(상한 0 도 제약이다)
        for file, counts in data["_files"].items():
            counts = dict(counts)
            if "_reason" in counts:
                self.reasons[file] = counts.pop("_reason")
            self.files[file] = counts

    @classmethod
    def load(cls, project_root: Path, rule_id: str, new_comment: str = "") -> "Baseline":
        """판정은 @p new_comment 없이 부른다(없는 파일은 멈춘다). 기준선을 처음 만드는 `--accept` 만 머리 글을 주어 빈 기준선에서 시작한다."""
        path = get_table_path(rule_id, "Baseline")
        if new_comment and not (project_root / path).is_file():
            return cls(path, {"_comment": new_comment, "_files": {}})
        return cls(path, read_table(project_root, path))

    def get_limits(self, path: str, map_old: Mapping[str, str]) -> dict[str, int]:
        """그 파일의 종류 → 수(옮긴 파일은 옛 경로 @p map_old 의 것)."""
        return self.files.get(path, self.files.get(map_old.get(path, ""), {}))

    def find_changes(self, actual: Mapping[str, Mapping[str, int]], list_path: Iterable[str], map_old: Mapping[str, str],
                     kinds: Sequence[str] | None = None) -> list[tuple[str, str, int, int]]:
        """@p list_path 파일마다 지금 수(@p actual)가 기준선과 다른 (파일, 종류, 기준선, 지금 수). 옮긴 파일(@p map_old 새 → 옛)은 옛 경로의 기준선을 이어받는다. @p kinds 가 없으면 양쪽에 있는 종류 모두."""
        list_change: list[tuple[str, str, int, int]] = []
        for path in sorted(set(list_path)):
            allowed = self.get_limits(path, map_old)
            have = actual.get(path, {})
            for kind in sorted({*have, *allowed}) if kinds is None else kinds:
                count, limit = have.get(kind, 0), allowed.get(kind, 0)
                if count != limit:
                    list_change.append((path, kind, limit, count))
        return list_change

    @staticmethod
    def describe_lowered(path: str, kind: str, limit: int, count: int, rule_id: str) -> str:
        """줄어든 줄의 안내 — 래칫 명령은 규칙 id 하나로 짓는다(규칙마다 명령 글을 따로 적으면 id 를 바꿀 때 안내만 낡는다)."""
        return f"{path}: {kind} {limit} -> {count} — 줄었다: `py -3 -m Scripts lint {rule_id} --ratchet` 로 기준선을 낮추고 함께 커밋한다"

    def compare(self, actual: Mapping[str, Mapping[str, int]], list_path: Iterable[str], map_old: Mapping[str, str], kinds: Sequence[str],
                advise: Callable[[str], str], rule_id: str) -> list[str]:
        """@p list_path 파일마다 지금 수(@p actual)를 기준선과 견준다 — 늘면 `advise` 의 안내, 줄면 래칫 안내."""
        return [f"{path}: {kind} {limit} -> {count} — 늘었다: {advise(kind)}" if count > limit else self.describe_lowered(path, kind, limit, count, rule_id)
                for path, kind, limit, count in self.find_changes(actual, list_path, map_old, kinds)]

    def list_missing(self, set_existing: set[str]) -> list[str]:
        return [f"{path}: 없는 파일의 기준선 — `--ratchet` 으로 지운다" for path in sorted(self.files) if path not in set_existing]

    def lower(self, actual: Mapping[str, Mapping[str, int]], set_existing: set[str]) -> None:
        """줄어든 수만 낮춘다(늘어난 수는 기준선을 지킨다). 없어진 파일은 지운다."""
        lowered: dict[str, dict[str, int]] = {}
        for path, allowed in self.files.items():
            if path not in set_existing:
                continue
            have = actual.get(path, {})
            lowered[path] = {kind: min(limit, have.get(kind, 0)) for kind, limit in allowed.items() if min(limit, have.get(kind, 0)) > 0}
        self.files = lowered

    def accept(self, path: str, counts: Mapping[str, int]) -> None:
        """그 파일의 기준선을 지금 수로(올리는 유일한 길)."""
        self.files[path] = dict(counts)

    def dump(self) -> str:
        # 파일 하나가 한 줄이고 합계 줄은 두지 않는다 — 병렬 브랜치가 다른 파일을 낮출 때 병합이 부딪히지 않는다.
        list_line = [f"    {json.dumps(path)}: {json.dumps({**self.files[path], **({'_reason': self.reasons[path]} if path in self.reasons else {})}, ensure_ascii=False)}"
                     for path in sorted(self.files) if self.files[path] or path in self.reasons]
        return f"{{\n  \"_comment\": {json.dumps(self.comment, ensure_ascii=False)},\n  \"_files\": {{\n" + ",\n".join(list_line) + "\n  }\n}\n"

    def write(self, project_root: Path) -> None:
        (project_root / self.path).write_text(self.dump(), encoding="utf-8", newline="\n")

    def update(self, project_root: Path, actual: Mapping[str, Mapping[str, int]], list_accept: Sequence[str] | None) -> None:
        """`--ratchet`(@p list_accept 없음 — 저장소 전체를 센 @p actual 로 낮춘다) · `--accept <파일 · 폴더…>`(그것만 지금 수로)을 적용하고 쓴다."""
        if list_accept is None:
            self.lower(actual, {path for path in self.files if (project_root / path).is_file()})
        else:
            for path in list_accept:
                # 상대 경로는 저장소 뿌리 기준이다 — 지금 폴더(`py -3 -m Scripts` 를 다른 폴더에서 부를 때)로 풀면 relative_to 가 저장소 밖이라 멈추거나 다른 파일을 집는다
                given = Path(path)
                relative = (given if given.is_absolute() else project_root / given).resolve().relative_to(project_root.resolve()).as_posix()
                list_relative = [relative]
                if (project_root / relative).is_dir():   # 폴더면 그 아래에서 센 파일과 기준선에 있던 파일 모두
                    prefix = "" if relative == "." else relative.rstrip("/") + "/"
                    list_relative = sorted(file for file in {*actual, *self.files} if file.startswith(prefix))
                for file in list_relative:
                    print(f"[lint] accept {file}: {self.files.get(file, {})} -> {actual.get(file, {})}")
                    self.accept(file, actual.get(file, {}))
        self.write(project_root)
        print(f"[lint] baseline -> {self.path}")
