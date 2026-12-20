"""
배포 패키지가 담는 팩 파일 고르기. 패키지 만들기(`build-package`, 플랫폼 묶기 `android_apk_builder` · `web_package_builder` 포함)와 배포 확인(`shipping-check` · `web-package-check`)이 함께 쓴다.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path

from common.project_constants import DIR_RUNTIME_GAME_PRESET
from common.config_file import ConfigError, require_config, require_value

#: Bin 에서 베끼는 폴더 · 파일.
PACK_FOLDER_NAME = "Packs"
#: 미룬 청크(씬 청크 · 공유 청크)의 목록. 쿠커가 팩 도메인마다 팩 폴더에 바이너리로 쓴다(`PackChunkManifest::makeFileName`, `<도메인 줄기>.packchunks`).
#: 런타임은 폴더의 목록을 모두 합쳐 목록에 든 팩을 기동 때 올리지 않고 씬을 열 때 올린다.
CHUNK_MANIFEST_EXTENSION = ".packchunks"
#: 청크 목록 옆의 분리 서명(`PackChunkManifest::kSignatureSuffix`). 서명한 쿠킹(`-patch-sign-key`)만 쓴다. 신뢰 키를 둔 채널은 이 파일이 없으면 목록을 거절한다.
CHUNK_SIGNATURE_SUFFIX = ".sig"
#: 청크 목록 바이트의 머리(`PackChunkManifest::kFormat` — 표 `SWPC`, 판 0). 판이 다른 목록은 다시 쿠킹해야 한다.
CHUNK_MANIFEST_TAG = b"SWPC"
CHUNK_MANIFEST_VERSION = 0
#: 팩 한 줄에서 이름 뒤의 고정 칸(크기 uint64 · 파일 SHA-256 · 색인 SHA-256).
CHUNK_PACK_FIXED_BYTES = 8 + 32 + 32
#: 설치된 빌드의 기록(`PackBuildRecord::kFileName`). 팩 쿠킹이 늘 팩 폴더에 쓴다(빌드 번호가 없으면 패치를 받지 않는 기록).
#: 패키지에서 빠지면 나중에 얹는 패치가 설치된 빌드를 몰라 기동이 멈춘다(`PackManager::mountPatchChain`).
BUILD_RECORD_FILE_NAME = "base.packbuild"


def is_chunk_manifest(path: Path) -> bool:
    """`<줄기>.packchunks` 이면 참입니다(대소문자 무시)."""
    name = path.name.lower()
    return name.endswith(CHUNK_MANIFEST_EXTENSION) and len(name) > len(CHUNK_MANIFEST_EXTENSION)


#: 런타임이 늘 올리는 공용 팩. 게임 팩은 `game_<팩 폴더>.pack` 이다(`PackCooker::makePackFileName` 과 같은 이름).
LIST_SHARED_PACK_NAME: tuple[str, ...] = ("engine.pack", "common.pack")


def list_pack_name_of_game(project_root: Path, game: str, *, include_automation: bool) -> list[str]:
    """그 게임의 배포 패키지가 담는 팩 파일 이름들입니다 — 공용 팩, 그 게임이 싣는 팩 목록(`read_pack_list`)의 게임 팩들(허브가 싣는 미니게임 팩).

    팩 폴더는 게임 프리셋(`Config/Game/<게임>.json`)의 `_packRoot`(`game/<폴더>`)에서 읽는다 — 게임 이름과 폴더 이름이 다를 수 있다.
    게임마다 팩이라(언리얼 GameFeature 플러그인마다 Content 뿌리) 매니페스트의 `<Depends pack="game/<팩>"/>` 를 따라 닿는 팩이 함께 담을 팩이다.
    자동화 · 편집기 전용 팩(매니페스트 머리 `automationOnly`, testbed)은 @p include_automation 일 때만 담는다 — 배포 패키지는 거짓, 시나리오를 돌리는
    개발 빌드 묶기(`web-package-check --scenario`)만 참이다. 쿠커도 자동화 실행기가 없는 구성에서는 그 팩을 굽지 않는다(`PackCooker` 도메인 고르기).
    프리셋 · 키 · 매니페스트가 없으면 ConfigError 로 멈춘다.
    """
    preset_path = project_root / DIR_RUNTIME_GAME_PRESET / f"{game}.json"
    pack_root = require_value(require_config(preset_path), "_packRoot", str, preset_path)
    folder_name = pack_root.removeprefix("game/")
    if not pack_root.startswith("game/") or not folder_name or "/" in folder_name:
        raise ConfigError(preset_path, f"`_packRoot` 는 `game/<폴더>` 다(`{pack_root}`)")
    list_folder = [pack.removeprefix("game/") for pack, manifest in read_pack_list_manifests(project_root / "Content", pack_root)
                   if pack.startswith("game/") and (include_automation or not manifest.automation_only)]
    return [*LIST_SHARED_PACK_NAME, *(f"game_{name.lower()}.pack" for name in list_folder)]


@dataclass(frozen=True)
class PackDependency:
    """매니페스트의 의존 한 줄(`<Depends pack automationOnly>`)."""
    pack: str
    automation_only: bool   # 자동화 전용 팩에 기대는 줄 — 그 팩을 싣지 않은 구성(배포)에는 없어도 된다


@dataclass(frozen=True)
class PackManifest:
    """팩 매니페스트(C++ `ContentPackManifest`)에서 팩 목록이 보는 칸."""
    list_dependency: list[PackDependency]   # 적은 순서로
    automation_only: bool                   # 머리 `<ContentPack automationOnly="true">` — 자동화 · 편집기 전용 팩


def make_manifest_path(content_root: Path, pack_root: str) -> Path:
    """팩 @p pack_root 의 매니페스트 파일(`<팩 루트>/<팩 이름>.pack.xml`, C++ `ContentPackManifest::makeAssetID` 와 같은 자리)."""
    root = pack_root.rstrip("/")
    return content_root / root / f"{root.rsplit('/', 1)[-1]}.pack.xml"


def _read_flag(manifest_path: Path, element, name: str) -> bool:
    value = element.get(name, "false")
    if value not in ("true", "false"):
        raise ConfigError(manifest_path, f'{name} 는 "true" · "false" 다("{value}")')
    return value == "true"


def read_pack_manifest(manifest_path: Path) -> PackManifest:
    """팩 매니페스트를 읽는다. 파일이 없거나(FileNotFoundError) XML 이 틀렸거나 뿌리가 `<ContentPack>` 이 아니면(ConfigError) 멈춘다."""
    import xml.etree.ElementTree as ElementTree   # 쓸 때만 — 패키지 명령 밖에서 이 모듈을 부르는 검사가 많다
    if not manifest_path.is_file():
        raise FileNotFoundError(manifest_path)
    try:
        root = ElementTree.parse(manifest_path).getroot()
    except ElementTree.ParseError as error:
        raise ConfigError(manifest_path, f"팩 매니페스트를 읽지 못했다: {error}") from error
    if root.tag != "ContentPack":
        raise ConfigError(manifest_path, f"팩 매니페스트의 뿌리가 <ContentPack> 이 아니다(<{root.tag}>)")
    list_dependency = [PackDependency(pack, _read_flag(manifest_path, line, "automationOnly")) for line in root.iter("Depends") if (pack := line.get("pack", ""))]
    return PackManifest(list_dependency, _read_flag(manifest_path, root, "automationOnly"))


def read_pack_list(content_root: Path, game_pack_root: str) -> list[str]:
    """게임 팩 @p game_pack_root 가 싣는 팩 목록 — 게임 팩을 맨 앞에, `<Depends>` 를 적은 차례로 너비 우선으로 따라가 닿는 팩을 한 번씩.

    C++ `ContentPackList::loadWith` 와 같은 규칙이다 — 끝의 `/` 를 떼고 대소문자를 무시해 같은 팩을 가린다. 목록의 팩마다 매니페스트가 있어야 하고,
    자동화 전용 의존(`<Depends automationOnly="true">`)만 매니페스트가 없으면(그 팩을 굽지 않은 배포본) 빠진다. 의존 줄의 `automationOnly` 는 그 팩 머리와 같아야 한다.
    두 쪽 테스트가 사례 파일 `Test/Unit/Engine/Serialization/Pack/ContentPackListCases.json` 을 함께 읽는다.
    """
    return [pack for pack, _ in read_pack_list_manifests(content_root, game_pack_root)]


def read_pack_list_manifests(content_root: Path, game_pack_root: str) -> list[tuple[str, PackManifest]]:
    """`read_pack_list` 의 팩마다 읽은 매니페스트를 함께 돌려준다. 어긋나면 ConfigError."""
    first = game_pack_root.rstrip("/")
    if not first:
        raise ConfigError(content_root, "게임 팩 루트가 비었다 — 싣는 팩을 정하지 못한다")
    list_pending: list[tuple[str, bool]] = [(first, False)]   # (팩, 처음 적은 의존 줄의 automationOnly)
    map_index = {first.lower(): 0}
    list_manifest: list[PackManifest | None] = []             # None 은 매니페스트가 없어 건너뛴 자동화 전용 팩
    while len(list_manifest) < len(list_pending):
        pack, automation_only = list_pending[len(list_manifest)]
        manifest_path = make_manifest_path(content_root, pack)
        try:
            manifest = read_pack_manifest(manifest_path)
        except FileNotFoundError as error:
            if not automation_only:
                raise ConfigError(manifest_path, "팩 매니페스트가 없다 — 그 팩이 싣는 팩을 정하지 못한다") from error
            list_manifest.append(None)
            continue
        list_manifest.append(manifest)
        for dependency in manifest.list_dependency:
            root = dependency.pack.rstrip("/")
            if root and root.lower() not in map_index:
                map_index[root.lower()] = len(list_pending)
                list_pending.append((root, dependency.automation_only))
    for (pack, _), manifest in zip(list_pending, list_manifest):
        for dependency in manifest.list_dependency if manifest else []:
            if not dependency.pack.rstrip("/"):
                continue
            target = list_manifest[map_index[dependency.pack.rstrip("/").lower()]]
            if target is None and not dependency.automation_only:
                raise ConfigError(make_manifest_path(content_root, dependency.pack), "팩 매니페스트가 없다 — 그 팩이 싣는 팩을 정하지 못한다")
            if (target is None or target.automation_only) != dependency.automation_only:
                raise ConfigError(make_manifest_path(content_root, pack), f"<Depends pack=\"{dependency.pack}\"> 의 automationOnly 가 그 팩 머리와 다르다")
    return [(pack, manifest) for (pack, _), manifest in zip(list_pending, list_manifest) if manifest is not None]


class PackageError(Exception):
    """단계 하나가 실패했다. 메시지가 `[package] FAILED` 줄의 이유다."""


def read_chunk_manifest_pack_names(data: bytes, source: str) -> list[str]:
    """청크 목록 바이트(C++ `PackChunkManifest::makeBytes`)가 적은 팩 파일 이름들(적은 차례)입니다.

    머리 · 판이 다르거나, 바이트가 모자라거나 남거나, 이름이 UTF-8 이 아니면 PackageError 다(@p source 는 오류에 적을 이름).
    C++ `readFromBytes` 와 두 쪽 테스트가 사례 파일 `Test/Unit/Engine/Content/Pack/PackChunkManifestCases.json` 을 함께 읽는다.
    """
    offset = 0

    def take(size: int) -> bytes:
        nonlocal offset
        if offset + size > len(data):
            raise PackageError(f"{source} is a truncated chunk manifest - cook again")
        offset += size
        return data[offset - size:offset]

    def read_uint32() -> int:
        return int.from_bytes(take(4), "little")

    def read_string() -> str:
        try:
            return take(read_uint32()).decode("utf-8")
        except UnicodeDecodeError as error:
            raise PackageError(f"{source} has a name that is not UTF-8 - cook again") from error

    tag, version = take(4), read_uint32()
    if tag != CHUNK_MANIFEST_TAG or version != CHUNK_MANIFEST_VERSION:
        raise PackageError(f"{source} is not a chunk manifest of format {CHUNK_MANIFEST_TAG!r} version {CHUNK_MANIFEST_VERSION} (got {tag!r} version {version}) - cook again")
    list_pack_name: list[str] = []
    for _ in range(read_uint32()):
        read_string()   # 청크 이름
        for _ in range(read_uint32()):
            list_pack_name.append(read_string())
            take(CHUNK_PACK_FIXED_BYTES)
    for _ in range(read_uint32()):
        read_string()   # 씬 id
        for _ in range(read_uint32()):
            read_string()   # 씬이 기다리는 청크 이름
    if offset != len(data):
        raise PackageError(f"{source} has {len(data) - offset} trailing bytes after the chunk manifest - cook again")
    return list_pack_name


def select_staged_packs(project_root: Path, pack_dir: Path, game: str, *, include_automation: bool) -> list[Path]:
    """패키지에 담는 팩입니다 — 공용 팩과 그 게임의 팩(나눈 형제 팩 포함)만(`list_pack_name_of_game`), 그 팩 도메인들의 청크 목록(있으면)과 빌드 기록.

    Bin/Packs 는 Dev · Shipping 빌드가 모든 게임의 팩을 굽고 지난 쿠킹의 팩도 남는 폴더라 통째로 베끼지 않는다.
    이름은 게임 프리셋에서 고르고, 그 팩이나 빌드 기록이 없으면 실패다(빠진 팩을 둔 패키지는 기동하지 못한다). 자동화 전용 팩은 @p include_automation 일 때만 담는다.
    """
    try:
        list_name = list_pack_name_of_game(project_root, game, include_automation=include_automation)
    except ConfigError as error:
        raise PackageError(str(error)) from error
    list_missing = [name for name in list_name + [BUILD_RECORD_FILE_NAME] if (pack_dir / name).is_file() is False]
    if list_missing:
        raise PackageError(f"{pack_dir} has no {', '.join(list_missing)} for game {game} - cook first")
    # 나눈 도메인은 형제 팩(`<도메인>.<번호>.pack` · `<도메인>.<청크>.<번호>.pack` — `PackCooker::makePackFileName`)을 함께 싣는다. 쿠커가 쓰지 않은 형제는 지운다.
    list_pack: list[Path] = []
    for name in list_name:
        list_pack.append(pack_dir / name)
        list_pack.extend(sorted(path for path in pack_dir.glob(f"{Path(name).stem}.*.pack") if path.is_file()))
    # 청크 목록은 팩과 같은 폴더에 함께 간다(도메인마다 하나) — 빠지면 런타임이 미룬 청크까지 기동 때 올리고, 씬이 기다릴 청크를 모른다.
    for name in list_name:
        manifest = pack_dir / f"{Path(name).stem}{CHUNK_MANIFEST_EXTENSION}"
        if manifest.is_file():
            list_pack.append(manifest)
            signature = manifest.with_name(manifest.name + CHUNK_SIGNATURE_SUFFIX)
            if signature.is_file():
                list_pack.append(signature)
    list_pack.append(pack_dir / BUILD_RECORD_FILE_NAME)
    return list_pack
