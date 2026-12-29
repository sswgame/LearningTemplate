# -*- coding: utf-8 -*-
"""
소켓 초안(`*.sockets.xml`) 만들기 — 엔진 `SocketSet::loadFromDetachedText` 가 읽는 꼴. **bpy 를 쓰지 않는다.**

초안은 **파일이 없을 때만** 쓴다. 그 뒤로는 사람이 고치는 원본이라
다시 내보내도 덮어쓰지 않는다 — 소켓을 임포트 산출물과 따로 두는 이유가 그것이다. 덮어쓰려면 지우고 다시 내보낸다.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path
from xml.sax.saxutils import quoteattr

from . import conventions


@dataclass
class SocketDraft:
    """소켓 하나 — 엔진 공간 값(이동 m · 회전 도 · 스케일)."""

    name: str
    parent: str = ""
    socket_type: str = "Attach"
    translation: list[float] = field(default_factory=lambda: [0.0, 0.0, 0.0])
    rotation_degrees: list[float] = field(default_factory=lambda: [0.0, 0.0, 0.0])
    scale: list[float] = field(default_factory=lambda: [1.0, 1.0, 1.0])
    preview: str = ""


def make_socket_draft(name: str, parent_bone: str, local_matrix: conventions.Matrix4, socket_type: str = "Attach", preview: str = "") -> SocketDraft:
    """Blender 공간의 부모 기준 행렬(열벡터 4x4)에서 엔진 공간 소켓을 만듭니다."""
    translation, rotation, scale = conventions.decompose_matrix4(local_matrix)
    engine_rotation = conventions.convert_rotation_to_engine(rotation)
    return SocketDraft(
        name=conventions.make_socket_name(name),
        parent=parent_bone,
        socket_type=socket_type or "Attach",
        translation=conventions.convert_vector_to_engine(translation),
        rotation_degrees=conventions.compute_engine_euler_degrees(engine_rotation),
        scale=conventions.convert_scale_to_engine(scale),
        preview=preview,
    )


def _make_socket_xml(sockets: list[SocketDraft]) -> str:
    """소켓 목록을 XML 텍스트로 씁니다(이름순 · 기본값인 칸은 생략 · 끝에 줄바꿈). 이름이 겹치면 ValueError 입니다."""
    names: set[str] = set()
    lines = ["<SocketSet>"]
    for socket in sorted(sockets, key=lambda item: item.name):
        if socket.name in names:
            raise ValueError(f"socket '{socket.name}' appears twice")
        names.add(socket.name)
        list_attribute = [f"name={quoteattr(socket.name)}"]
        if socket.parent:
            list_attribute.append(f"parent={quoteattr(socket.parent)}")
        list_attribute.append(f"type={quoteattr(socket.socket_type)}")
        list_attribute.append(f'translation="{conventions.format_float3(socket.translation)}"')
        if any(abs(value) > 1e-4 for value in socket.rotation_degrees):
            list_attribute.append(f'rotation="{conventions.format_float3(socket.rotation_degrees)}"')
        if any(abs(value - 1.0) > 1e-4 for value in socket.scale):
            list_attribute.append(f'scale="{conventions.format_float3(socket.scale)}"')
        if socket.preview:
            list_attribute.append(f"preview={quoteattr(socket.preview)}")
        lines.append(f"\t<Socket {' '.join(list_attribute)} />")
    lines.append("</SocketSet>")
    return "\n".join(lines) + "\n"


def write_socket_xml_if_missing(path: str, sockets: list[SocketDraft]) -> bool:
    """파일이 없을 때만 씁니다. 썼으면 True, 이미 있어 두었으면 False 입니다(소켓이 없으면 쓰지 않고 False)."""
    if not sockets or Path(path).exists():
        return False
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as file:
        file.write(_make_socket_xml(sockets))
    return True
