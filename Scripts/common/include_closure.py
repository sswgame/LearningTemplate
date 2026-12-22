"""
Scripts/common/include_closure.py

전이 include 닫힘(파일과 그것이 거쳐서라도 포함하는 파일)을 한 곳에서 계산한다. tidy 결과 캐시 키(C++ TU)와 shader-syntax-check 의
바뀐 셰이더 고르기 · fxc 의존 목록(HLSL)이 함께 쓴다. 조건부 include 도 모두 따라가 넘치게 잡는다.
"""

from __future__ import annotations

import hashlib
import os
import re
import threading
from pathlib import Path

from common.result_cache import normalize_path

#: 따옴표 · 꺾쇠 · 매크로(`#include MACRO`) 포함. 매크로 포함은 풀 수 없어 닫힘이 닫히지 않는다.
ANY_INCLUDE_PATTERN = re.compile(r'^[ \t]*#[ \t]*include[ \t]*(?:"([^"]+)"|<([^>]+)>|(\S.*))', re.MULTILINE)


class IncludeClosure:
    """포함 닫힘을 (경로, 내용 해시) 목록으로 낸다. 파일 읽기 · 포함 풀기 · 강제 포함(PCH 헤더)의 닫힘은 한 실행 안에서 한 번씩만 한다.

    경로는 `normalize_path`(normcase · normpath) 꼴 글자다. 찾는 차례는 따옴표 포함이면 포함한 파일의 폴더, 그다음 포함 폴더 목록이다(MSVC · clang · dxc 와 같다).
    포함 폴더에서 찾지 못한 것은 시스템 헤더로 보고 닫힘에 넣지 않는다."""

    def __init__(self) -> None:
        self._map_digest: dict[str, str] = {}
        self._map_include: dict[str, list[tuple[str, bool, bool]]] = {}   # 경로 → (글, 따옴표인가, 매크로인가)
        self._map_dirs_id: dict[tuple[str, ...], int] = {}
        self._map_children: dict[tuple[str, int], list[str] | None] = {}
        self._map_root_closure: dict[tuple[str, int], frozenset[str] | None] = {}
        self._map_is_file: dict[tuple[str, str], bool] = {}
        self._lock = threading.Lock()

    def _is_file(self, directory: str, spec: str) -> bool:
        """포함 폴더 @p directory 에 @p spec 이 있나. 헤더 · 포함 폴더 목록마다 같은 (폴더, 글) 을 다시 물어, tidy 키 계산 시간의 절반 가까이가 파일 존재 확인이었다(TU 221 개에 72 만 번)."""
        # 이 클래스의 join · isfile · dirname 은 os.path 로 둔다 — pathlib 은 존재 확인이 1.7 배(3 천 헤더 21 → 35 ms), 이어 붙이기가 4 배다.
        key = (directory, spec)
        if key not in self._map_is_file:
            self._map_is_file[key] = os.path.isfile(os.path.join(directory, spec))
        return self._map_is_file[key]

    def _children(self, path: str, include_dirs: tuple[str, ...], dirs_id: int) -> list[str] | None:
        """@p path 가 포함하는 파일 중 찾은 것. 매크로 포함이 있으면 None."""
        key = (path, dirs_id)
        if key not in self._map_children:
            if path not in self._map_digest:
                data = Path(path).read_bytes()
                self._map_digest[path] = hashlib.sha256(data).hexdigest()   # file_sha256 과 같은 값. 포함을 읽느라 이미 든 바이트로 잰다
                self._map_include[path] = [(quoted or angled or other.strip(), bool(quoted), bool(other))
                                           for quoted, angled, other in ANY_INCLUDE_PATTERN.findall(data.decode("utf-8", errors="replace"))]
            list_child: list[str] | None = []
            includer_dir = os.path.dirname(path)
            for spec, quoted, is_macro in self._map_include[path]:
                if is_macro:
                    list_child = None
                    break
                candidates = ([includer_dir] if quoted else []) + list(include_dirs)
                resolved = next((normalize_path(os.path.join(d, spec)) for d in candidates if self._is_file(d, spec)), None)
                if resolved is not None:
                    list_child.append(resolved)
            self._map_children[key] = list_child
        return self._map_children[key]

    def _traverse(self, path: str, include_dirs: tuple[str, ...], dirs_id: int, seen: set[str]) -> bool:
        """@p seen 에 @p path 의 닫힘을 더한다(이미 든 것 아래는 닫혀 있어 내려가지 않는다). 매크로 포함을 만나면 거짓."""
        list_pending = [path]
        while list_pending:
            current = list_pending.pop()
            if current in seen:
                continue
            seen.add(current)
            list_child = self._children(current, include_dirs, dirs_id)
            if list_child is None:
                return False
            list_pending.extend(child for child in list_child if child not in seen)
        return True

    def collect(self, file_path: str, list_forced: list[str], include_dirs: tuple[str, ...]) -> list[tuple[str, str]] | None:
        """
        @p file_path 와 강제 포함(@p list_forced)의 닫힘을 (경로, 해시) 경로 순으로. @p include_dirs 는 `normalize_path` 꼴이다. 풀린 경로가 키에 들어가므로
        앞 폴더에 같은 이름 헤더가 새로 생겨도 다음 실행의 키가 바뀐다. 매크로 포함을 만나면 None(풀 수 없어 키가 닫히지 않는다).
        """
        with self._lock:   # shader-syntax-check 는 작업 스레드마다 부른다. 폴더 목록 번호(len 으로 매긴다)가 겹치면 다른 목록의 풀이를 나눠 쓴다
            return self._collect(file_path, list_forced, include_dirs)

    def _collect(self, file_path: str, list_forced: list[str], include_dirs: tuple[str, ...]) -> list[tuple[str, str]] | None:
        dirs_id = self._map_dirs_id.setdefault(include_dirs, len(self._map_dirs_id))
        seen: set[str] = set()
        for forced in map(normalize_path, list_forced):
            key = (forced, dirs_id)
            if key not in self._map_root_closure:
                closure: set[str] = set()
                self._map_root_closure[key] = frozenset(closure) if self._traverse(forced, include_dirs, dirs_id, closure) else None
            if self._map_root_closure[key] is None:
                return None
            seen |= self._map_root_closure[key]
        if not self._traverse(normalize_path(file_path), include_dirs, dirs_id, seen):
            return None
        return sorted((path, self._map_digest[path]) for path in seen)

    def collect_paths(self, file_path: Path, list_include_dir: list[Path]) -> set[str] | None:
        """강제 포함 없이 @p file_path 의 닫힘 경로(`normalize_path` 꼴)만. 매크로 포함을 만나면 None."""
        list_file = self.collect(str(file_path), [], tuple(normalize_path(str(folder)) for folder in list_include_dir))
        return None if list_file is None else {path for path, _ in list_file}
