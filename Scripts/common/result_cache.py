"""
통과한 검사 결과의 캐시(ccache 꼴). `tidy` · `shader-syntax-check` · `cpp-syntax-check` 가 함께 쓴다. 캐시 폴더는 본 트리 `Saved/` 아래라 워크트리도 같은 캐시를 읽는다.

키 재료의 경로는 자리표시자로 바꿔 둔다(이 트리, 워크트리도 본 트리 것을 쓰는 build · Tools, 부르는 쪽이 더한 임시 폴더). 그래서 같은 내용의 두 트리는 같은 키를 낸다.
항목은 두 꼴이다.
- 출력(`read` · `write`): 키가 입력 전체를 담는다(tidy 는 포함 닫힘을 미리 훑어 키에 넣는다). 통과한 TU 의 출력 글을 둔다.
- 의존 목록(`is_passed` · `record_passed`): 키는 도구 · 명령만 담고, 컴파일러가 낸 "읽은 파일" 목록과 그 내용 해시를 항목에 둔다(ccache depend 모드 ·
  ninja deps). 목록의 파일이 모두 같은 내용이면 적중이다. 같은 명령에 내용이 다른 트리 몇 개가 번갈아 와도 맞도록 목록을 `MANIFEST_ENTRY_LIMIT` 개까지 둔다.
  여러 항목이 같이 읽는 파일 묶음(PCH 헤더 수백 개)은 내용 주소 묶음 파일 하나에 두고 항목은 그 해시만 적는다(`SET_ENTRY_NAME`). 묶음은 한 실행에서 한 번만 대조한다.
통과만 적는다. 진 것은 고친 뒤 늘 다시 돌아야 한다. 정리는 `clean-dev-caches` 가 맡는다(`Config/Dev/DevConfig.json:_cacheEviction`).
shortcut: 의존 목록은 읽은 파일만 담아, 앞 포함 폴더에 같은 이름 헤더가 새로 생겨 찾는 자리가 바뀌는 경우는 못 본다. 그 꼴의 거짓 통과가 나오면 포함 폴더 목록을 키에 넣는다.
"""

from __future__ import annotations

import hashlib
import json
import os
import re
import threading
from collections.abc import Sequence
from pathlib import Path
from common.config_file import read_json
from common.file_digest import file_sha256
from common.shared_file_update import lock_shared_file

#: 명령 하나에 둘 의존 목록 수. 본 트리와 워크트리 몇 개가 같은 명령을 서로 다른 내용으로 번갈아 돌린다.
MANIFEST_ENTRY_LIMIT = 4
TREE_PLACEHOLDER = "<SW_TREE>"
MAIN_PLACEHOLDER = "<SW_MAIN>"
#: 의존 목록에서 묶음 파일(`<해시>.set.json`)을 가리키는 칸의 이름 자리. 값은 묶음 해시다.
SET_ENTRY_NAME = "<SW_SET>"


def root_pattern(root: Path) -> str:
    """@p root 를 대소문자 · 구분자(`/` · `\\`)를 가리지 않고 찾는 꼴. 뒤가 구분자 · 따옴표 · 공백 · 끝일 때만 맞아 `…/tree2` 의 앞머리는 `…/tree` 가 아니다."""
    return r"[/\\]".join(map(re.escape, root.as_posix().rstrip("/").split("/"))) + r'(?=[/\\"\s]|$)'


def normalize_path(path: str) -> str:
    return os.path.normcase(os.path.normpath(path))


class ResultCache:
    """@p cache_dir 아래의 결과 캐시. 파일 해시는 한 실행 안에서 경로마다 한 번만 잰다(검사 도중 입력이 바뀌지 않는다고 본다)."""

    def __init__(self, cache_dir: Path, tree_root: Path, main_root: Path) -> None:
        self.cache_dir = cache_dir
        self._tree_root = tree_root
        self._main_root = main_root
        self._map_root: dict[str, Path] = {}
        self._map_digest: dict[str, str | None] = {}
        self._map_set_current: dict[str, bool] = {}

    def set_root(self, placeholder: str, root: Path) -> None:
        """@p root(임시 작업 폴더 · 워크트리 가드 폴더처럼 실행마다 이름이 다른 곳)를 @p placeholder 로 바꿔 적는다. 트리 경로보다 먼저 바꾼다."""
        self._map_root[placeholder] = root

    def to_placeholder(self, text: str) -> str:
        """경로를 자리표시자로 바꾼다. 더한 폴더, 본 트리의 build · Tools(워크트리도 본 트리 것을 쓴다), 이 트리 경로 차례다."""
        for placeholder, root in self._map_root.items():
            text = re.sub(root_pattern(root), lambda _, p=placeholder: p, text, flags=re.IGNORECASE)
        text = re.sub(root_pattern(self._main_root) + r"(?=[/\\](?:build|tools)(?:[/\\]|$))", lambda _: MAIN_PLACEHOLDER, text, flags=re.IGNORECASE)
        return re.sub(root_pattern(self._tree_root), lambda _: TREE_PLACEHOLDER, text, flags=re.IGNORECASE)

    def from_placeholder(self, text: str) -> str:
        text = text.replace(MAIN_PLACEHOLDER, str(self._main_root)).replace(TREE_PLACEHOLDER, str(self._tree_root))
        for placeholder, root in self._map_root.items():
            text = text.replace(placeholder, str(root))
        return text

    def make_key(self, *list_part: str) -> str:
        """키 재료(도구 판 · 명령 · 원본 경로 등)를 자리표시자 꼴로 바꿔 해시한다."""
        return hashlib.sha256(self.to_placeholder("\n".join(list_part)).encode("utf-8")).hexdigest()

    def digest(self, path: str) -> str | None:
        """파일 내용 해시. 없으면 None."""
        if path not in self._map_digest:
            try:
                self._map_digest[path] = file_sha256(Path(path))
            except OSError:
                self._map_digest[path] = None
        return self._map_digest[path]

    def _path(self, key: str, suffix: str) -> Path:
        return self.cache_dir / key[:2] / f"{key}{suffix}"

    def _write_text(self, path: Path, text: str) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        temporary = path.with_suffix(f".{os.getpid()}.{threading.get_ident()}.tmp")
        temporary.write_text(text, encoding="utf-8")
        os.replace(temporary, path)   # 두 실행 · 두 스레드가 같은 키를 써도 반쯤 쓴 파일을 읽지 않는다

    def read(self, key: str) -> str | None:
        """출력 항목. 없으면 None. 적중은 정리(`clean-dev-caches`)의 "마지막 사용" 시각을 올린다."""
        path = self._path(key, ".txt")
        if not path.is_file():
            return None
        os.utime(path)
        return self.from_placeholder(path.read_text(encoding="utf-8"))

    def write(self, key: str, output: str) -> None:
        self._write_text(self._path(key, ".txt"), self.to_placeholder(output))

    def is_passed(self, key: str) -> bool:
        """@p key 의 의존 목록 가운데 하나라도 파일이 모두 지금 내용과 같으면 참이다."""
        path = self._path(key, ".json")
        try:
            list_entry = read_json(path)
        except (OSError, ValueError):
            return False
        for list_file in list_entry:
            if all(self._is_current(name, file_digest) for name, file_digest in list_file):
                os.utime(path)
                return True
        return False

    def _is_current(self, name: str, file_digest: str) -> bool:
        if name != SET_ENTRY_NAME:
            return self.digest(self.from_placeholder(name)) == file_digest
        if file_digest not in self._map_set_current:
            path = self._path(file_digest, ".set.json")
            try:
                list_file = read_json(path)
            except (OSError, ValueError):
                list_file = None
            current = list_file is not None and all(self.digest(self.from_placeholder(name)) == digest for name, digest in list_file)
            if current:
                os.utime(path)   # 정리의 "마지막 사용" — 묶음을 쓰는 항목보다 먼저 지워지지 않게
            self._map_set_current[file_digest] = current
        return self._map_set_current[file_digest]

    def _make_file_list(self, list_dependency: Sequence[str]) -> list[list[str]] | None:
        """(자리표시자 경로, 내용 해시) 목록. 그새 사라진 파일이 있으면 None."""
        list_file: list[list[str]] = []
        for name in sorted({normalize_path(path) for path in list_dependency}):
            file_digest = self.digest(name)
            if file_digest is None:
                return None
            list_file.append([self.to_placeholder(name), file_digest])
        return list_file

    def record_passed(self, key: str, list_dependency: Sequence[str], list_shared: Sequence[str] = ()) -> None:
        """통과한 실행이 읽은 파일 @p list_dependency 를 @p key 의 의존 목록 맨 앞에 더한다. 그새 사라진 파일이 있으면 적지 않는다.
        @p list_shared 는 다른 항목도 같이 읽는 파일(PCH 헤더)이라 묶음 파일 하나에 두고 해시만 적는다."""
        list_file = self._make_file_list(list_dependency)
        list_shared_file = self._make_file_list(list_shared) if list_shared else []
        if list_file is None or list_shared_file is None:
            return
        if list_shared_file:
            text = json.dumps(list_shared_file)
            set_key = hashlib.sha256(text.encode("utf-8")).hexdigest()
            if not self._path(set_key, ".set.json").is_file():
                self._write_text(self._path(set_key, ".set.json"), text)
            list_file.append([SET_ENTRY_NAME, set_key])
        path = self._path(key, ".json")
        with lock_shared_file(path):   # 여러 워크트리가 같은 키를 고친다. 잠금이 없으면 한쪽이 더한 목록을 다른 쪽이 덮어쓴다
            try:
                list_entry = read_json(path)
            except (OSError, ValueError):
                list_entry = []
            list_entry = [list_file, *(entry for entry in list_entry if entry != list_file)][:MANIFEST_ENTRY_LIMIT]
            self._write_text(path, json.dumps(list_entry))
