"""
glTF 원본(`.gltf` · `.glb` · `.vrm`)이 곁 파일(버퍼 · 이미지)을 가리키는 상대 `uri` 를 읽고 고친다 — `move-asset` 이 원본을 옮길 때 쓴다.

경로 칸 표(`Config/Dev/AssetReferenceFields.json`)는 에셋 id 를 적는 글 에셋의 것이라 glTF 의 상대 경로를 모른다.
"""

from __future__ import annotations

import posixpath
import re
import struct
from typing import Callable
from urllib.parse import quote, unquote

GLTF_SUFFIXES = (".gltf", ".glb", ".vrm")
GLB_MAGIC = b"glTF"
GLB_HEADER_SIZE = 12
GLB_CHUNK_HEADER_SIZE = 8
# `uri` 는 images · buffers 에만 있다. JSON 이스케이프가 든 값은 고치지 않는다(`find_missing_targets` 도 보지 않는다).
URI_FIELD = re.compile(rb'(?P<head>"uri"\s*:\s*")(?P<uri>[^"\\]*)(?P<tail>")')


def _split_document(data: bytes) -> tuple[bytes, bytes]:
    """(JSON 글, 그 뒤의 이진 덩어리). `.gltf` 는 뒤가 비어 있다."""
    if not data.startswith(GLB_MAGIC):
        return data, b""
    size = struct.unpack_from("<I", data, GLB_HEADER_SIZE)[0]
    start = GLB_HEADER_SIZE + GLB_CHUNK_HEADER_SIZE
    return data[start:start + size], data[start + size:]


def _resolve_uri(folder: str, raw_uri: bytes) -> str | None:
    """원본 폴더 @p folder 의 `uri` 가 가리키는 경로. 파일 안에 담긴 것(`data:`)이면 None."""
    uri = unquote(raw_uri.decode("utf-8"))
    return None if not uri or uri.startswith("data:") else posixpath.normpath(posixpath.join(folder, uri))


def find_missing_targets(path: str, data: bytes, exists: Callable[[str], bool]) -> list[str]:
    """원본 @p path(저장소 기준)가 가리키는데 없는 파일의 경로."""
    folder = posixpath.dirname(path)
    list_target = [_resolve_uri(folder, match.group("uri")) for match in URI_FIELD.finditer(_split_document(data)[0])]
    return [target for target in list_target if target is not None and not exists(target)]


def rewrite_links(old_path: str, new_path: str, data: bytes, map_moved: dict[str, str]) -> bytes:
    """@p old_path 에 있던 원본 글 @p data 의 `uri` 가 @p new_path 에서 옮긴 자리(@p map_moved: 옛 경로 → 새 경로)를 가리키게 고친다. 고칠 것이 없으면 그대로다."""
    old_folder, new_folder = posixpath.dirname(old_path), posixpath.dirname(new_path)

    def replace(match: re.Match[bytes]) -> bytes:
        target = _resolve_uri(old_folder, match.group("uri"))
        if target is None or (target not in map_moved and new_folder == old_folder):
            return match.group(0)
        relative = posixpath.relpath(map_moved.get(target, target), new_folder)
        return match.group("head") + quote(relative).encode("utf-8") + match.group("tail")

    document, tail = _split_document(data)
    rewritten = URI_FIELD.sub(replace, document)
    if rewritten == document or not data.startswith(GLB_MAGIC):
        return rewritten if rewritten != document else data
    rewritten = rewritten.rstrip(b" ")
    rewritten += b" " * (-len(rewritten) % 4)   # GLB 덩어리는 4 바이트 경계에서 끝난다(JSON 은 빈칸으로 채운다)
    chunk_type = data[GLB_HEADER_SIZE + 4:GLB_HEADER_SIZE + GLB_CHUNK_HEADER_SIZE]
    total = GLB_HEADER_SIZE + GLB_CHUNK_HEADER_SIZE + len(rewritten) + len(tail)
    return data[:8] + struct.pack("<II", total, len(rewritten)) + chunk_type + rewritten + tail
