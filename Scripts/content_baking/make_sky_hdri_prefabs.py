"""HDRI 하늘 프리팹을 짓는다 — Content/engine/raw/textures/sky/*.hdr 를 SH9 로 투영해 SkyComponent 프리팹(Content/engine/resource/prefabs/sky/<이름>.prefab.xml)에 적고,
옥타헤드럴로 접은 원본(<이름>.radiancemap — C++ OctahedralRadianceMap)을 곁에 쓴다.

런타임은 그림(BC6H)을 CPU 로 읽지 않는다. 간접 조명(프로브 베이크 · 실시간 프로브)이 쓰는 저주파 빛은 SH9 계수이고, 스카이 라이트의 반사는 .radiancemap 을
거칠기 단계마다 거른 것이며(SkyLightData::make), 하늘 패스는 텍스처다.
원본을 바꾸면 다시 돌린다: py -3 -m Scripts make-sky-hdri-prefabs
방향 식은 sky.hlsl 의 evaluateHdri 와 같고, 기저 순서는 Core/Math/SH9Color.cpp 의 computeBasis 와,
옥타헤드럴 접기는 ReflectionProbeAsset::encodeOctahedral 과 같다.
프리팹의 에셋 칸은 `guid:` 참조다. 텍스처는 원본 .hdr .meta 의 산출물 표 줄, .radiancemap 은 곁 .meta 의 GUID 를 쓰고, 있던 프리팹의 GUID(`.meta`) · 컴포넌트 `_localID` 는 지킨다.
"""

from __future__ import annotations

import argparse
import math
import re
import struct
from pathlib import Path
from typing import TYPE_CHECKING, Sequence

from common.script_command import Command, CommandError, ScriptContext  # noqa: E402
from common.exit_code import ExitCode  # noqa: E402
from common.project_paths import get_project_root  # noqa: E402
from common.script_read_keys import SchemaKey, ScriptMember  # noqa: E402
from assets.asset_guid import (GUID_REFERENCE_PREFIX, META_EXTENSION, create_guid, make_meta_text, make_output_guid,  # noqa: E402
                               parse_meta, write_with_identity)

if TYPE_CHECKING:
    import numpy as np   # 굽는 함수만 numpy 를 import 한다. 프리팹 글 테스트는 numpy 없이 돈다

_ROOT = get_project_root()
_SOURCE = _ROOT / "Content/engine/raw/textures/sky"
_OUTPUT = _ROOT / "Content/engine/resource/prefabs/sky"
# .radiancemap 한 변 텍셀 수 — 2K 등장방형의 해 원반이 텍셀 몇 개에 남고 파일이 약 200 KB 다. 스카이 라이트는 이것을 밉 사슬로 줄여 거른다.
_RADIANCE_RESOLUTION = 128
# OctahedralRadianceMap 파일 머리말(매직 SWRM · 버전 · 한 변) — C++ kMagic(ByteOrderCodec::makeFourCC 는 첫 글자가 낮은 바이트) · kVersion 과 같다.
_RADIANCE_MAGIC = b"SWRM"
_RADIANCE_VERSION = 0
# 원본 .hdr 에서 임포트가 내는 텍스처 산출물의 이름(원본 .meta `_listOutput` 줄)
_TEXTURE_OUTPUT_NAME = ".dds"
# 프리팹에 쓰는 칸 이름(C++ 멤버)
_ObjectField = ScriptMember.GameObject
_ComponentField = ScriptMember.Component
_SkyField = ScriptMember.SkyComponent
_LOCAL_ID = re.compile(rf'<SkyComponent {_ComponentField._localID}="(\d+)"')


def _read_hdr(path: Path) -> np.ndarray:
    """Radiance RGBE(새 RLE 형식)를 (높이, 너비, 3) 선형 float 배열로 읽는다."""
    import numpy as np
    data = path.read_bytes()
    position = data.index(b"\n\n") + 2
    line_end = data.index(b"\n", position)
    parts = data[position:line_end].split()
    if parts[0] != b"-Y" or parts[2] != b"+X":
        raise ValueError(f"{path}: unsupported orientation {parts}")
    height, width = int(parts[1]), int(parts[3])
    position = line_end + 1
    rgbe = np.zeros((height, width, 4), dtype=np.uint8)
    for row in range(height):
        if data[position] != 2 or data[position + 1] != 2:
            raise ValueError(f"{path}: not new-style RLE")
        position += 4
        for channel in range(4):
            column = 0
            while column < width:
                count = data[position]
                position += 1
                if count > 128:
                    rgbe[row, column : column + count - 128, channel] = data[position]
                    position += 1
                    column += count - 128
                else:
                    rgbe[row, column : column + count, channel] = np.frombuffer(data, np.uint8, count, position)
                    position += count
                    column += count
    scale = np.where(rgbe[..., 3] > 0, np.ldexp(1.0, rgbe[..., 3].astype(int) - (128 + 8)), 0.0)
    return rgbe[..., :3].astype(np.float64) * scale[..., None]


def _make_pixel_direction(height: int, width: int) -> tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
    """등장방형 픽셀 중심의 방향(x, y, z)과 입체각이다. 행 0 이 +Y, u 0.5 가 +Z 다(sky.hlsl evaluateHdri)."""
    import numpy as np
    theta = (np.arange(height) + 0.5) / height * math.pi
    phi = ((np.arange(width) + 0.5) / width - 0.5) * 2.0 * math.pi
    sin_theta = np.sin(theta)[:, None]
    x = sin_theta * np.sin(phi)[None, :]
    y = np.cos(theta)[:, None] * np.ones_like(x)
    z = sin_theta * np.cos(phi)[None, :]
    solid_angle = sin_theta * (2.0 * math.pi / width) * (math.pi / height) * np.ones_like(x)
    return x, y, z, solid_angle


def _project(image: np.ndarray) -> list[float]:
    """등장방형 그림의 SH9 계수(9 × 3, 기저마다 RGB 차례로 편 목록)다."""
    import numpy as np
    x, y, z, weight = _make_pixel_direction(*image.shape[:2])

    band0 = 0.5 / math.sqrt(math.pi)
    band1 = math.sqrt(3.0) * band0
    cross = math.sqrt(15.0) * band0
    zonal = math.sqrt(5.0) * band0 * 0.5
    square = cross * 0.5
    bases = [
        np.full_like(x, band0),
        band1 * y,
        band1 * z,
        band1 * x,
        cross * x * y,
        cross * y * z,
        zonal * (3.0 * z * z - 1.0),
        cross * x * z,
        square * (x * x - y * y),
    ]
    return [float(np.sum(image[..., channel] * basis * weight)) for basis in bases for channel in range(3)]


def _fold_octahedral(image: np.ndarray, resolution: int) -> np.ndarray:
    """등장방형 그림을 옥타헤드럴 사각형(행 → 열, +Y 가 가운데)으로 접는다. 텍셀은 그 안에 드는 픽셀의 입체각 가중 평균이라 해 원반의 빛이 줄지 않는다."""
    import numpy as np
    height, width = image.shape[:2]
    x, y, z, solid_angle = _make_pixel_direction(height, width)
    axis_sum = np.maximum(np.abs(x) + np.abs(y) + np.abs(z), 1e-8)
    px, py, pz = x / axis_sum, y / axis_sum, z / axis_sum
    sign_x = np.where(px >= 0.0, 1.0, -1.0)
    sign_z = np.where(pz >= 0.0, 1.0, -1.0)
    u = np.where(py >= 0.0, px, (1.0 - np.abs(pz)) * sign_x) * 0.5 + 0.5
    v = np.where(py >= 0.0, pz, (1.0 - np.abs(px)) * sign_z) * 0.5 + 0.5
    column = np.clip((u * resolution).astype(int), 0, resolution - 1)
    row = np.clip((v * resolution).astype(int), 0, resolution - 1)
    index = (row * resolution + column).ravel()
    weight = np.bincount(index, solid_angle.ravel(), resolution * resolution)
    if np.any(weight <= 0.0):
        raise ValueError(f"octahedral resolution {resolution} has texels no equirectangular pixel reaches - the source is too small")
    folded = np.stack([np.bincount(index, (image[..., channel] * solid_angle).ravel(), resolution * resolution) / weight for channel in range(3)], axis=-1)
    return folded


def _write_radiance_map(name: str, folded: np.ndarray, resolution: int) -> None:
    data = _RADIANCE_MAGIC + struct.pack("<II", _RADIANCE_VERSION, resolution) + folded.astype("<f4").tobytes()
    (_OUTPUT / f"{name}.radiancemap").write_bytes(data)


def read_texture_guid(source_meta: Path) -> str:
    """원본 .hdr .meta 의 텍스처 산출물 GUID. 표에 줄이 아직 없으면 임포터가 그 줄에 줄 GUID(`make_output_guid`)다. .meta 가 없거나 깨졌으면 멈춘다."""
    meta = parse_meta(source_meta.read_text(encoding="utf-8")) if source_meta.is_file() else None
    if meta is None:
        raise CommandError(f"{source_meta}: 원본 .meta 가 없거나 읽지 못했다(`asset-ids --fix` 로 만든다)")
    return next((guid for name, guid in meta[3] if name == _TEXTURE_OUTPUT_NAME), None) or make_output_guid(meta[0], _TEXTURE_OUTPUT_NAME)


def ensure_radiance_map_guid(radiance_map: Path) -> str:
    """.radiancemap 곁 .meta 의 GUID. 처음 짓는 하늘이면 새 GUID 로 .meta 를 쓴다. 있던 .meta 가 깨졌으면 멈춘다(새 GUID 로 덮으면 참조가 끊긴다)."""
    meta_path = radiance_map.with_name(radiance_map.name + META_EXTENSION)
    if not meta_path.is_file():
        guid = create_guid()
        meta_path.write_bytes(make_meta_text(radiance_map.name, guid).encode("utf-8"))
        return guid
    meta = parse_meta(meta_path.read_text(encoding="utf-8"))
    if meta is None:
        raise CommandError(f"{meta_path}: .meta 를 읽지 못했다 — 손으로 고친다")
    return meta[0]


def make_prefab_text(name: str, list_coefficient: Sequence[float], texture_guid: str, radiance_map_guid: str, local_id: str | None) -> str:
    """하늘 프리팹 글(`write_with_identity` 가 없는 .meta 를 함께 쓴다). @p local_id 는 있던 컴포넌트의 `_localID`(처음이면 None)."""
    items = "\n".join(f"\t\t\t\t\t<item>{value:.6f}</item>" for value in list_coefficient)
    local_id_attribute = f' {_ComponentField._localID}="{local_id}"' if local_id else ""
    return f"""<!-- Scripts/content_baking/make_sky_hdri_prefabs.py 가 지었다 — 손으로 고치지 않는다. 그림은 텍스처, 간접 조명은 원본을 투영한 SH9 계수, 반사는 곁의 .radiancemap 을 거른 것이다. -->
<Prefab formatVersion="0" name="Sky_{name}">
	<GameObject {SchemaKey._schemaVersion}="0" {_ObjectField._name}="Sky_{name}" {_ObjectField._bActive}="true">
		<{_ObjectField._listComponent}>
			<SkyComponent{local_id_attribute} {_SkyField._intensity}="1" {_SkyField._mode}="Hdri" {_SkyField._hdriTexture}="{GUID_REFERENCE_PREFIX}{texture_guid}" {_SkyField._hdriRotation}="0" {_SkyField._hdriRadianceMap}="{GUID_REFERENCE_PREFIX}{radiance_map_guid}">
				<{_SkyField._listHdriAmbient}>
{items}
				</{_SkyField._listHdriAmbient}>
			</SkyComponent>
		</{_ObjectField._listComponent}>
	</GameObject>
</Prefab>
"""


def read_local_id(prefab: Path) -> str | None:
    """있던 프리팹의 SkyComponent `_localID`. 지켜야 그 컴포넌트를 가리키는 덮어쓰기가 남는다."""
    match = _LOCAL_ID.search(prefab.read_text(encoding="utf-8")) if prefab.is_file() else None
    return match.group(1) if match else None


def _write_prefab(name: str, list_coefficient: list[float]) -> None:
    prefab = _OUTPUT / f"{name}.prefab.xml"
    texture_guid = read_texture_guid(_SOURCE / f"{name}.hdr{META_EXTENSION}")
    radiance_map_guid = ensure_radiance_map_guid(_OUTPUT / f"{name}.radiancemap")
    write_with_identity(prefab, make_prefab_text(name, list_coefficient, texture_guid, radiance_map_guid, read_local_id(prefab)))


class MakeSkyHdriPrefabsCommand(Command):
    name = "make-sky-hdri-prefabs"
    help = "HDRI 하늘 프리팹 · radiancemap 을 다시 짓는다(원본 .hdr 을 바꾼 뒤)"

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        for path in sorted(_SOURCE.glob("*.hdr")):
            image = _read_hdr(path)
            _write_radiance_map(path.stem, _fold_octahedral(image, _RADIANCE_RESOLUTION), _RADIANCE_RESOLUTION)
            _write_prefab(path.stem, _project(image))
            print(path.stem)
        return ExitCode.PASSED
