"""
changed 단계의 항목(시나리오 · ctest 항목 · 단위 실행 · 결정성)마다 결과를 바꾸는 입력의 해시와, 그 입력으로 통과했다는 기록.

해시가 같으면 어느 커밋 · 끊긴 실행에서 통과했든 다시 돌지 않는다(Bazel 의 테스트 결과 캐시와 같은 판정). 해시에 드는 것:

  모두 함께   추적 파일과 무시하지 않은 새 파일 가운데 changed 의 입력이 아닌 경로(`verify_record.read_non_input_paths` — Verify.json 의 두 표와 changed 가 실행하지 않는 검증 스크립트)를 뺀 것, `Bin/` 의 실행 파일 · 모듈, OS 판.
              에셋도 여기 든다. 코드가 이름으로 여는 에셋은 참조 표에 없어서, 어느 시나리오가 읽지 않는지 말할 수 없다.
  항목마다    명령줄, 그 시나리오와 거기서 참조로 닿는 시나리오의 글 · 메타 · 골든. 다른 시나리오의 것은 빠지므로 시나리오 하나를 고치면 그것만 다시 돈다.
              어느 시나리오를 읽는지 모르는 항목(단위 테스트)은 모든 시나리오 · 골든이 입력이다.

진 실행을 잇는 실행은 해시가 어긋나도 항목의 것(명령줄 · 시나리오 · 골든)이 그대로이고, 통과한 커밋이 이번 범위 안이면 시나리오 항목을 다시 돌지 않는다(`carry`). 고친 것이 빌드라
바이너리 해시가 모두 어긋나도 통과한 것을 처음부터 다시 돌지 않는다(gpu-release 의 이어 돌기와 같은 판정, 사용자 결정 2026-11-30). 앞 실행 뒤 바뀐 파일이 닿는 시나리오는 부르는 쪽이 빼고 묻는다.

GPU 드라이버는 보지 않는다. 바꿨으면 `--full` 로 돈다.
"""

from __future__ import annotations

import hashlib
import json
import platform
from dataclasses import dataclass
from functools import cached_property
from pathlib import Path
from typing import Callable, Iterable, Mapping

from assets.asset_guid import CONTENT_FOLDER, find_asset_id
from common.content_layout import SCENARIO_SUFFIX, GoldenMetaError, find_golden_scenario, is_golden_path
from common.git import list_tracked_files, run_git_bytes_or_raise, run_git_or_raise
from verify.affected_tests import find_asset_of, find_referrer_closure, read_reference_map
from verify.verify_record import find_input_changes, read_non_input_paths, read_passed_items, update_passed_items

BINARY_FOLDERS = ("Modules", "ThirdParty")   # `Bin/` 바로 아래 실행 파일과 함께 앱이 적재하는 것. 나머지 폴더는 실행 산출물 · 팩(에셋과 앱에서 굽는다)이다
NON_BINARY_SUFFIXES = (".pdb", ".stamp")     # 기호와 빌드 시각 — 바뀐 것 없이 다시 지어도 달라진다


@dataclass(frozen=True)
class ItemInput:
    key: str                              # 기록의 이름(`scenario:` · `test:` · `determinism:` + 항목)
    command: tuple[str, ...]
    scenarios: tuple[str, ...] | None     # 띄우는 시나리오(에셋 id). None 이면 모른다


def _make_digest(value: object) -> str:
    return hashlib.sha256(json.dumps(value, sort_keys=True).encode("utf-8")).hexdigest()


@dataclass(frozen=True)
class InputSnapshot:
    """한 때의 입력 전부. 실행 앞뒤로 떠서 도는 사이에 입력이 바뀌었는지도 본다."""

    shared_map: Mapping[str, str]                  # 모든 항목의 입력(경로 → 내용 해시)
    owned_map: Mapping[str, Mapping[str, str]]     # 시나리오 → 그 시나리오만의 파일(글 · 메타 · 골든)
    reference_map: Mapping[str, set[str]]

    @cached_property
    def _shared_digest(self) -> str:
        # 시나리오의 목록은 모두의 입력이다 — 에디터의 에셋 목록처럼 폴더를 훑는 항목이 있다
        return _make_digest([self.shared_map, sorted(self.owned_map)])

    def compute_digest(self, item: ItemInput) -> str:
        return _make_digest([self._shared_digest, self.compute_own_digest(item)])

    def compute_own_digest(self, item: ItemInput) -> str:
        """항목의 것만 — 명령줄과 그 시나리오의 파일. 바이너리 · 공유 파일은 들지 않는다."""
        if item.scenarios is None:
            scenario_set = set(self.owned_map)
        else:
            scenario_set = {asset for scenario in item.scenarios for asset in find_referrer_closure(scenario, self.reference_map)}
        return _make_digest([item.command, {name: self.owned_map[name] for name in scenario_set if name in self.owned_map}])


class InputReader:
    """작업 트리와 빌드 폴더에서 `InputSnapshot` 을 뜬다. 실행마다 부르므로 바이너리 해시 · 골든의 주인은 바뀐 파일만 다시 읽는다."""

    def __init__(self, project_root: Path, bin_dir: Path) -> None:
        self._project_root = project_root
        self._bin_dir = bin_dir
        self._non_inputs = read_non_input_paths(project_root, "changed")
        self._reference_map = read_reference_map(project_root, list_tracked_files(project_root, CONTENT_FOLDER))[1]
        self._binary_map: dict[tuple[str, int, int], str] = {}
        self._owner_map: dict[tuple[str, str], str | None] = {}

    def take(self) -> InputSnapshot:
        shared_map = {"platform": platform.platform(), **self._read_binaries()}
        owned_map: dict[str, dict[str, str]] = {}
        blob_map = self._read_blobs()
        for path in find_input_changes(blob_map, self._non_inputs):
            owner = self._find_owner(path, blob_map[path])
            (shared_map if owner is None else owned_map.setdefault(owner, {}))[path] = blob_map[path]
        return InputSnapshot(shared_map, owned_map, self._reference_map)

    def _read_blobs(self) -> dict[str, str]:
        """작업 트리의 파일 → git 블롭 id. 커밋하지 않은 파일도 같은 셈이라 그대로 커밋하면 해시가 같다."""
        blob_map: dict[str, str] = {}
        for entry in filter(None, run_git_or_raise(["ls-files", "-s", "-z"], cwd=self._project_root).split("\0")):
            head, path = entry.split("\t", 1)
            blob_map[path] = head.split()[1]
        statuses = run_git_or_raise(["status", "--porcelain", "-z", "--no-renames", "--untracked-files=all"], cwd=self._project_root).split("\0")
        dirty_list = [line[3:] for line in statuses if line]
        for path in dirty_list:
            blob_map.pop(path, None)
        presents = [path for path in dirty_list if (self._project_root / path).is_file()]
        if presents:
            output = run_git_bytes_or_raise(["hash-object", "--stdin-paths"], cwd=self._project_root, input_bytes="".join(f"{path}\n" for path in presents).encode("utf-8"),
                                            hook_repository=False)
            blob_map.update(zip(presents, output.decode("ascii").split(), strict=True))
        return blob_map

    def _read_binaries(self) -> dict[str, str]:
        path_list = [path for path in self._bin_dir.iterdir() if path.is_file()]
        path_list += [path for folder in BINARY_FOLDERS for path in (self._bin_dir / folder).rglob("*") if path.is_file()]
        digest_map: dict[str, str] = {}
        for path in path_list:
            if path.suffix in NON_BINARY_SUFFIXES:
                continue
            stat = path.stat()
            key = (path.as_posix(), stat.st_mtime_ns, stat.st_size)
            if key not in self._binary_map:
                with path.open("rb") as file:
                    self._binary_map[key] = hashlib.file_digest(file, "sha256").hexdigest()
            digest_map[f"Bin/{path.relative_to(self._bin_dir).as_posix()}"] = self._binary_map[key]
        return digest_map

    def _find_owner(self, path: str, blob: str) -> str | None:
        """그 파일을 읽는 단 하나의 시나리오(에셋 id). 시나리오의 글 · 메타 · 골든이 아니거나 골든의 주인을 못 찾으면 None(모두의 입력)."""
        if not is_golden_path(path) and SCENARIO_SUFFIX not in path:
            return None
        if (path, blob) not in self._owner_map:
            self._owner_map[(path, blob)] = self._read_owner(path)
        return self._owner_map[(path, blob)]

    def _read_owner(self, path: str) -> str | None:
        if is_golden_path(path):
            try:
                path = find_golden_scenario(self._project_root, path)
            except GoldenMetaError:
                return None
        asset_id = find_asset_id(path)
        asset = None if asset_id is None else find_asset_of(asset_id)
        return asset if asset is not None and asset.endswith(SCENARIO_SUFFIX) else None


class PassedItems:
    """
    항목 → 통과한 입력(`verify_record.PASSED_ITEMS_FILE`: 전체 해시 · 항목의 해시 · 커밋). @p full 이면 기록을 보지 않고 쓰기만 한다.
    @p is_in_chain 은 통과한 커밋이 이번 범위(기준의 자손이고 @p sha 의 조상)인가다 — `carry` 가 옛 실행의 기록을 잇지 않게 한다.
    """

    def __init__(self, project_root: Path, bin_dir: Path, *, full: bool, sha: str, is_in_chain: Callable[[str], bool]) -> None:
        self._project_root = project_root
        self._reader = InputReader(project_root, bin_dir)
        self._passed_map = {} if full else read_passed_items(project_root)
        self._sha = sha
        self._is_in_chain = is_in_chain
        self.snapshot = self._reader.take()   # 지금 띄우는 실행의 입력

    def is_passed(self, item: ItemInput, *, carry: bool = False) -> bool:
        """지금 입력으로 통과했나. @p carry 면 항목의 것만 같아도 통과로 친다(시나리오를 모르는 항목 — 단위 — 은 늘 전체를 본다)."""
        entry = self._passed_map.get(item.key)
        if not isinstance(entry, dict):
            return False
        if entry["digest"] == self.snapshot.compute_digest(item):
            return True
        return carry and item.scenarios is not None and entry["own"] == self.snapshot.compute_own_digest(item) and self._is_in_chain(entry["sha"])

    def remove_records(self, item_list: Iterable[ItemInput]) -> None:
        """다시 띄울 항목의 기록을 띄우기 전에 지운다 — 끊기면 옛 기록이 남아 다음 실행이 안 돈 것을 잇지 않게."""
        update_passed_items(self._project_root, {item.key: None for item in item_list})

    def record(self, before: InputSnapshot, result_map: Mapping[ItemInput, bool]) -> None:
        """실행 하나의 결과(항목 → 통과했나)를 곧바로 적는다. 진 항목과 도는 사이(@p before 뒤) 입력이 바뀐 항목은 기록에서 지운다."""
        after = self._reader.take()
        self.snapshot = after
        entry_map: dict[str, dict[str, str] | None] = {}
        for item, passed in result_map.items():
            digest = before.compute_digest(item)
            is_kept = passed and after.compute_digest(item) == digest
            entry_map[item.key] = {"digest": digest, "own": before.compute_own_digest(item), "sha": self._sha} if is_kept else None
        update_passed_items(self._project_root, entry_map)
