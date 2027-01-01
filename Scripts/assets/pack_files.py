"""
Scripts/assets/pack_files.py

팩과 팩 매니페스트 — 배포 패키지가 담는 팩 파일 · 라이선스 고지 고르기, 팩 항목 목록 읽기, 매니페스트 `<Data>` 줄의 차례(`sort-pack-manifest`), 콘텐츠가 쓰는 형식의 모듈 검사(`require-content-modules`).
"""

from __future__ import annotations

import argparse
import os
import re
import struct
from dataclasses import dataclass
from pathlib import Path
from typing import IO, TYPE_CHECKING, NamedTuple

from common.config_file import ConfigError, require_config, require_value
from common.content_layout import get_content_layout
from common.git import list_tracked_files
from common.key_tables import ScriptMember
from common.module_manifest import GAME_DEPENDENCY_KEY, ModuleManifest, collect_dependency_closure, read_module_manifests
from common.project_constants import DIR_RUNTIME_GAME_PRESET
from common.project_paths import SOURCE_FOLDER, get_project_root
from common.run_process import ExitCode
from common.script_command import Command, ScriptContext
from generators.generator_output import GeneratorError
from assets.asset_guid import make_source_disk_path


# ------------------------------------------------------------------------------
# 배포 패키지가 담는 팩 파일 · 라이선스 고지 고르기. 패키지 만들기(`build-package` — Android · 웹 묶기 포함)와 배포 확인(`shipping-check` · `web-package-check`)이 함께 쓴다.
# ------------------------------------------------------------------------------
if TYPE_CHECKING:
    import xml.etree.ElementTree as ElementTree

#: Bin 에서 베끼는 폴더 · 파일.
PACK_FOLDER_NAME = "Packs"
#: 팩 폴더의 하위 폴더(C++ `PackFolderLayout`). 도메인의 기동 팩은 도메인 첫 마디 폴더에, 미룬 청크 팩(씬을 열 때 올린다)은 `chunks/` 에 있다.
#: 청크 목록과 그 서명은 도메인 기본 팩 안의 항목이라 따로 담을 파일이 없다.
CHUNK_FOLDER_NAME = "chunks"
_LAYOUT = get_content_layout(get_project_root())
LIST_DOMAIN_FOLDER_NAME: tuple[str, ...] = _LAYOUT.reference_domains
#: 설치된 빌드의 기록(`PackBuildRecord::kFileName`). 팩 쿠킹이 늘 팩 폴더에 쓴다(빌드 번호가 없으면 패치를 받지 않는 기록).
#: 패키지에서 빠지면 나중에 얹는 패치가 설치된 빌드를 몰라 기동이 멈춘다(`PackManager::mountPatchChain`).
BUILD_RECORD_FILE_NAME = "base.packbuild"
#: 서드파티 라이선스 고지. 빌드가 `Bin` 에 만들고(cmake/Modules/Build/CookTargets.cmake) 모든 플랫폼의 패키지가 담는다.
NOTICE_FILE_NAME = "THIRD_PARTY_NOTICES.txt"
#: 서버 패키지의 팩을 어디서 구웠고 무엇이 들었는지 적은 기록 — 첫 줄 `<커밋> <플랫폼>`, 이어 파일마다 `<팩 폴더 기준 경로> <바이트> <sha256>`.
#: 다른 기계가 그 팩을 받을 때(`build-package --packs`) 제 체크아웃과 받은 파일에서 다시 만들어 견준다. 런타임은 읽지 않는다.
COOK_RECORD_FILE_NAME = "cook.record"


#: 런타임이 늘 올리는 공용 팩. 게임 팩은 `game/game.pack` 이다(파일 이름은 `PackCooker::makePackFileName`). 팩 이름은 팩 폴더 기준 상대 경로(`/` 구분)다.
LIST_SHARED_PACK: tuple[str, ...] = ("engine", "common")
LIST_SHARED_PACK_NAME: tuple[str, ...] = tuple(f"{pack}/{pack}.pack" for pack in LIST_SHARED_PACK)


def _make_pack_name(pack_root: str) -> str:
    """팩 루트(`game` · `dev/engine`)의 기본 팩 상대 경로(`game/game.pack` · `dev/dev_engine.pack`, C++ `PackCooker::makePackFileName` · `PackFolderLayout::findDomainFolder`)."""
    return f"{pack_root.split('/', 1)[0]}/{pack_root.lower().replace('/', '_')}.pack"


def list_pack_name_of_game(project_root: Path, game: str, *, include_automation: bool) -> list[str]:
    """그 게임의 배포 패키지가 담는 기본 팩의 상대 경로들입니다 — 공용 팩, 그 게임이 싣는 팩 목록(`_read_pack_list`)의 나머지.

    게임 팩은 게임 프리셋(`Config/Game/<게임>.json`)의 `_packRoot` 에서 읽고, 매니페스트의 `<Depends pack=…/>` 를 따라 닿는 팩이 함께 담을 팩이다.
    자동화 · 편집기 전용 팩(매니페스트 머리 `automationOnly`, `dev/<도메인>`)은 @p include_automation 일 때만 담는다 — 배포 패키지는 거짓, 시나리오를 돌리는
    개발 빌드 묶기(`web-package-check --scenario`)만 참이다. 쿠커도 자동화 실행기가 없는 구성에서는 그 팩을 굽지 않는다(`PackCooker` 도메인 고르기).
    프리셋 · 키 · 매니페스트가 없으면 ConfigError 로 멈춘다.
    """
    preset_path = project_root / DIR_RUNTIME_GAME_PRESET / f"{game}.json"
    pack_root = require_value(require_config(preset_path), ScriptMember.GameConfig._packRoot, str, preset_path)
    return [*LIST_SHARED_PACK_NAME, *(_make_pack_name(pack) for pack, manifest in read_pack_list_manifests(project_root, game, pack_root)
                                      if pack not in LIST_SHARED_PACK and (include_automation or not manifest.automation_only))]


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
    has_dlc_app_id: bool                    # 머리에 `dlcAppID` 를 적었는가 — 본편 패키지가 담는 팩은 적지 못한다


def make_manifest_path(project_root: Path, game: str, pack_root: str) -> Path:
    """게임 @p game 이 싣는 팩 @p pack_root 의 매니페스트 파일(`<팩 루트>/<팩 이름>.pack.xml`, C++ `ContentPackManifest::makeAssetID` 와 같은 자리). `game` · `dlc/<이름>` 은 그 게임의 폴더다."""
    root = pack_root.rstrip("/")
    return project_root / get_content_layout(get_project_root(), game).make_content_path(root) / f"{root.rsplit('/', 1)[-1]}.pack.xml"   # 배치 표는 스크립트의 체크아웃 것이다


def _read_flag(manifest_path: Path, element: ElementTree.Element, name: str) -> bool:
    value = element.get(name, "false")
    if value not in ("true", "false"):
        raise ConfigError(manifest_path, f'{name} 는 "true" · "false" 다("{value}")')
    return value == "true"


def _read_pack_manifest(manifest_path: Path) -> PackManifest:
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
    return PackManifest(list_dependency, _read_flag(manifest_path, root, "automationOnly"), root.get("dlcAppID", "0") != "0")


def _read_pack_list(project_root: Path, game: str, game_pack_root: str) -> list[str]:
    """게임 @p game 의 게임 팩 @p game_pack_root 가 싣는 팩 목록 — 게임 팩을 맨 앞에, `<Depends>` 를 적은 차례로 너비 우선으로 따라가 닿는 팩을 한 번씩.

    C++ `ContentPackList::loadWith` 와 같은 규칙이다 — 끝의 `/` 를 떼고 대소문자를 무시해 같은 팩을 가린다. 목록의 팩마다 매니페스트가 있어야 하고,
    자동화 전용 의존(`<Depends automationOnly="true">`)만 매니페스트가 없으면(그 팩을 굽지 않은 배포본) 빠진다. 의존 줄의 `automationOnly` 는 그 팩 머리와 같아야 한다.
    DLC 팩은 이 목록에 없다 — 따로 파는 팩이라 본편 패키지에 담지 않고, 의존으로 적으면 오류다(사지 않은 플레이어가 기동하지 못한다). C++ 만 붙은 DLC 를 뒤에 잇는다.
    두 쪽 테스트가 사례 파일 `Test/Unit/Engine/Data/Serialization/Pack/ContentPackListCases.json` 을 함께 읽는다.
    """
    return [pack for pack, _ in read_pack_list_manifests(project_root, game, game_pack_root)]


def read_pack_list_manifests(project_root: Path, game: str, game_pack_root: str) -> list[tuple[str, PackManifest]]:
    """`_read_pack_list` 의 팩마다 읽은 매니페스트를 함께 돌려준다. 어긋나면 ConfigError."""
    first = game_pack_root.rstrip("/")
    if not first:
        raise ConfigError(project_root, "게임 팩 루트가 비었다 — 싣는 팩을 정하지 못한다")
    list_pending: list[tuple[str, bool]] = [(first, False)]   # (팩, 처음 적은 의존 줄의 automationOnly)
    map_index = {first.lower(): 0}
    list_manifest: list[PackManifest | None] = []             # None 은 매니페스트가 없어 건너뛴 자동화 전용 팩
    while len(list_manifest) < len(list_pending):
        pack, automation_only = list_pending[len(list_manifest)]
        manifest_path = make_manifest_path(project_root, game, pack)
        try:
            manifest = _read_pack_manifest(manifest_path)
        except FileNotFoundError as error:
            if not automation_only:
                raise ConfigError(manifest_path, "팩 매니페스트가 없다 — 그 팩이 싣는 팩을 정하지 못한다") from error
            list_manifest.append(None)
            continue
        list_manifest.append(manifest)
        if manifest.has_dlc_app_id:
            raise ConfigError(manifest_path, "dlcAppID 는 DLC 팩(dlc/<이름>)의 매니페스트에만 적는다")
        for dependency in manifest.list_dependency:
            root = dependency.pack.rstrip("/")
            if root.lower().startswith(f"{_LAYOUT.dlc_folder}/"):
                raise ConfigError(manifest_path, f"<Depends pack=\"{dependency.pack}\"> 가 DLC 팩을 적었다 — 그 DLC 를 사지 않은 플레이어는 게임을 띄우지 못한다")
            if root and root.lower() not in map_index:
                map_index[root.lower()] = len(list_pending)
                list_pending.append((root, dependency.automation_only))
    for (pack, _), manifest in zip(list_pending, list_manifest):
        for dependency in manifest.list_dependency if manifest else []:
            if not dependency.pack.rstrip("/"):
                continue
            target = list_manifest[map_index[dependency.pack.rstrip("/").lower()]]
            if target is None and not dependency.automation_only:
                raise ConfigError(make_manifest_path(project_root, game, dependency.pack), "팩 매니페스트가 없다 — 그 팩이 싣는 팩을 정하지 못한다")
            if (target is None or target.automation_only) != dependency.automation_only:
                raise ConfigError(make_manifest_path(project_root, game, pack), f"<Depends pack=\"{dependency.pack}\"> 의 automationOnly 가 그 팩 머리와 다르다")
    return [(pack, manifest) for (pack, _), manifest in zip(list_pending, list_manifest) if manifest is not None]


class PackageError(Exception):
    """단계 하나가 실패했다. 메시지가 `[package] FAILED` 줄의 이유다."""


def require_notice_file(bin_dir: Path) -> Path:
    """@p bin_dir 의 서드파티 고지 파일입니다. 없으면 PackageError — 라이선스 전문이 빠진 배포본은 글꼴 · 라이브러리의 배포 조건을 어긴다."""
    notice = bin_dir / NOTICE_FILE_NAME
    if notice.is_file() is False:
        raise PackageError(f"{notice} not found - build the ThirdPartyNotices target first (a package must ship the license texts)")
    return notice


def list_sibling_packs(pack_dir: Path, pack_name: str) -> list[Path]:
    """기본 팩 @p pack_name(팩 폴더 기준 상대 경로)의 형제 팩입니다 — 같은 도메인 폴더의 `<도메인>.<번호>.pack` 다음에 `chunks/` 의 `<도메인>.<청크>.<번호>.pack`
    (`PackCooker::makePackFileName`). 쿠커가 쓰지 않은 형제는 지운다.
    """
    pattern = f"{Path(pack_name).stem}.*.pack"
    return [path for folder in ((pack_dir / pack_name).parent, pack_dir / CHUNK_FOLDER_NAME) for path in sorted(folder.glob(pattern)) if path.is_file()]


def select_staged_packs(project_root: Path, pack_dir: Path, game: str, *, include_automation: bool) -> list[Path]:
    """패키지에 담는 파일입니다 — 공용 팩과 그 게임의 팩(나눈 형제 팩 포함)만(`list_pack_name_of_game`)과 빌드 기록. 패키지 안 자리는 @p pack_dir 기준 상대 경로 그대로다.

    Bin/Packs 는 Dev · Shipping 빌드가 모든 게임의 팩을 굽는 폴더라 통째로 베끼지 않는다.
    이름은 게임 프리셋에서 고르고, 그 팩이나 빌드 기록이 없으면 실패다(빠진 팩을 둔 패키지는 기동하지 못한다). 자동화 전용 팩은 @p include_automation 일 때만 담는다.
    """
    try:
        list_name = list_pack_name_of_game(project_root, game, include_automation=include_automation)
    except ConfigError as error:
        raise PackageError(str(error)) from error
    list_missing = [name for name in list_name + [BUILD_RECORD_FILE_NAME] if (pack_dir / name).is_file() is False]
    if list_missing:
        raise PackageError(f"{pack_dir} has no {', '.join(list_missing)} for game {game} - cook first")
    list_pack: list[Path] = []
    for name in list_name:
        list_pack.append(pack_dir / name)
        list_pack.extend(list_sibling_packs(pack_dir, name))
    list_pack.append(pack_dir / BUILD_RECORD_FILE_NAME)
    return list_pack


# ------------------------------------------------------------------------------
# 팩(`.pack`)의 항목 경로 목록을 읽는다 — 배포 확인(`shipping-check`)이 "굽은 팩에 이것이 들었는가" 를 본다.
# 레이아웃의 원본은 `Source/Engine/Data/Content/Pack/PackHeader.h` 의 `PackHeader`(파일 끝 96 바이트)다. 페이로드는 풀지 않는다(경로 목록은 압축하지 않는다).
# ------------------------------------------------------------------------------
#!/usr/bin/env python3
# -*- coding: utf-8 -*-


#: `PackHeader` — 매직 · 판 · DLC · 압축 · 암호화 · 섹터 · 플래그 · 파일 수 · 색인 자리와 크기 · 경로 목록 자리와 크기 · 페이로드 · 블록 표 · 블록 해시 · 블록 수 · 블록 크기 · 마운트 우선순위 · 예약.
HEADER = struct.Struct("<4sIIBBHHIQQQQQQQIIi6s")
MAGIC = b"SWPK"
FLAG_HAS_STRING_POOL = 1 << 0   # PackFlag::HasStringPool
FLAG_ENCRYPTED = 1 << 2         # PackFlag::Encrypted


class PackIndexError(Exception):
    """팩의 경로 목록을 읽지 못했다. 메시지가 이유다."""


class PackHeader(NamedTuple):
    """팩 끝 96 바이트(C++ `PackHeader.h`)의 칸 — 차례가 `HEADER` 와 같다."""
    magic: bytes
    version: int
    dlc_app_id: int
    compression: int
    encryption: int
    sector_alignment: int
    flags: int
    file_count: int
    index_offset: int
    index_size: int
    pool_offset: int
    pool_size: int
    payload_size: int
    block_table_offset: int
    block_hash_offset: int
    block_count: int
    block_size: int
    mount_priority: int
    reserved: bytes


def read_pack_header(file: IO[bytes], path: Path) -> PackHeader:
    """열린 팩 @p file 의 헤더를 읽는다. 팩이 아니거나 경로 목록이 없거나 암호화됐으면 `PackIndexError`."""
    size = file.seek(0, os.SEEK_END)
    if size < HEADER.size:
        raise PackIndexError(f"{path} is missing or smaller than a pack header")
    file.seek(size - HEADER.size)
    header = PackHeader(*HEADER.unpack(file.read(HEADER.size)))
    if header.magic != MAGIC:
        raise PackIndexError(f"{path} has no pack header at its end (magic {header.magic!r})")
    if header.flags & FLAG_HAS_STRING_POOL == 0 or header.flags & FLAG_ENCRYPTED != 0 or header.pool_offset + header.pool_size > size:
        raise PackIndexError(f"{path} has no readable entry path list (flags {header.flags:#x})")
    return header


def read_pack_paths(path: Path) -> set[str]:
    """팩 @p path 의 항목 경로(도메인 제외, 소문자)를 읽는다. 팩이 아니거나 경로 목록이 없거나 암호화됐으면 `PackIndexError`."""
    if not path.is_file():
        raise PackIndexError(f"{path} is missing or smaller than a pack header")
    with path.open("rb") as file:
        header = read_pack_header(file, path)
        file.seek(header.pool_offset)
        return {name.decode("utf-8").lower() for name in file.read(header.pool_size).split(b"\0") if name}


# ------------------------------------------------------------------------------
# 팩 매니페스트(`<도메인>.pack.xml`)의 `<Data>` 줄 읽기와 차례: owner 없는 줄이 먼저, 그다음 owner · type(폴더 줄만 적는다) · 줄 순. 명령 `sort-pack-manifest` 와 린트 `assets` 의 `packManifest` 갈래가 함께 쓴다.
# ------------------------------------------------------------------------------
MANIFEST_SUFFIX = ".pack.xml"   # C++ `ContentPackManifest::kFileSuffix`
DATA_LINE = re.compile(r"^[ \t]*<Data\b[^\n]*$", re.M)
ATTRIBUTE = re.compile(r'\b(\w+)="([^"]*)"')


def read_data_rows(text: str) -> list[dict[str, str]]:
    """매니페스트 글의 `<Data>` 줄마다 속성 표."""
    return [dict(ATTRIBUTE.findall(line)) for line in DATA_LINE.findall(text)]


def sort_data_lines(text: str) -> str:
    """`<Data>` 줄만 owner · type · 줄(= GUID) 순으로 다시 놓은 글. 파일 줄의 종류는 접미사라 글에 없다 — 차례는 병합 충돌을 줄이려는 것이라 GUID 순이면 된다. 다른 줄(주석 · `<Depends>`)의 자리는 그대로다."""
    def make_key(line: str) -> tuple[str, str, str]:
        row = dict(ATTRIBUTE.findall(line))
        return row.get("owner", ""), row.get("type", ""), line

    list_sorted = iter(sorted(DATA_LINE.findall(text), key=make_key))
    return DATA_LINE.sub(lambda _: next(list_sorted), text)


# ------------------------------------------------------------------------------
# 팩 매니페스트(`SortPackManifestCommand`)
# ------------------------------------------------------------------------------
class SortPackManifestCommand(Command):
    """
    팩 매니페스트(`<도메인>.pack.xml`)의 `<Data>` 줄을 owner(없으면 앞) · GUID 순으로 맞춘다. 차례는 `assets/pack_files.py` 가 정한다.

      py -3 -m Scripts sort-pack-manifest     # Content 의 매니페스트 모두를 제자리에서(병합으로 섞인 줄도 이것으로 고친다)
    """

    name = "sort-pack-manifest"

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        for path in list_tracked_files(context.root, "Content"):
            if not path.endswith(MANIFEST_SUFFIX):
                continue
            file = Path(context.root) / path
            text = file.read_bytes().decode("utf-8")
            if (result := sort_data_lines(text)) != text:
                file.write_bytes(result.encode("utf-8"))
                print(f"[sort-pack-manifest] {path}")
        return ExitCode.PASSED


# ------------------------------------------------------------------------------
# 콘텐츠(`ContentModulesCommand`)
# ------------------------------------------------------------------------------
#!/usr/bin/env python3
# -*- coding: utf-8 -*-


TAG = "ContentModules"
CONTENT_SUFFIX = (".scene.xml", ".prefab.xml")
SCOPE_SEPARATOR = "::"


def _read_type_owners(inputs_path: Path) -> dict[str, set[str | None]]:
    """리플렉션 형식의 짧은 이름(씬 요소 이름) → 주인 키 집합. 주인 None 은 늘 있는 것(엔진 · 실행 파일)이다.

    `inputs_path` 의 줄은 `<주인>\t<ReflectedTypes.list>`(CMake `sw_add_content_module_check`), 목록의 줄은 `<정규 이름>\t<모듈>`(파서)이다.
    목록 파일이 없거나 줄 꼴이 틀리면 멈춘다 — 빠진 목록의 타입을 "엔진 것" 으로 보면 검사가 조용히 통과한다.
    """
    map_owner: dict[str, set[str | None]] = {}
    try:
        list_input_line = inputs_path.read_text(encoding="utf-8").splitlines()
    except OSError as exception:
        raise GeneratorError(inputs_path, f"입력 목록을 읽지 못했다 ({exception!r})") from exception
    for input_line in list_input_line:
        if not input_line.strip():
            continue
        owner_text, separator, list_path_text = input_line.partition("\t")
        if not separator or not list_path_text:
            raise GeneratorError(inputs_path, f"'<주인>\\t<목록>' 꼴이 아닌 줄: {input_line!r}")
        owner = owner_text or None
        list_path = Path(list_path_text)
        try:
            list_type_line = list_path.read_text(encoding="utf-8").splitlines()
        except OSError as exception:
            raise GeneratorError(list_path, f"타입 목록을 읽지 못했다 ({exception!r}) — 리플렉션 단계가 먼저 돌아야 한다") from exception
        for type_line in list_type_line:
            if not type_line.strip():
                continue
            fully_qualified_name, separator, module = type_line.partition("\t")
            if not separator or not fully_qualified_name or not module:
                raise GeneratorError(list_path, f"'<정규 이름>\\t<모듈>' 꼴이 아닌 줄: {type_line!r}")
            map_owner.setdefault(fully_qualified_name.rsplit(SCOPE_SEPARATOR, 1)[-1], set()).add(owner)
    return map_owner


def _collect_game_modules(game_folder: Path, manifest: ModuleManifest, map_manifest_by_name: dict[str, ModuleManifest]) -> set[str]:
    """게임이 가진 모듈 키 — 자기 폴더, 의존을 따라 닿는 것(키트의 서버 · 클라이언트 짝 포함), 오버라이드로 켠 것."""
    def on_missing(name: str) -> None:
        raise GeneratorError(game_folder / "SWGame.module.json", f"의존 '{name}' 의 매니페스트가 없다")

    set_reached = collect_dependency_closure(manifest.list_dependency + manifest.list_enabled_override, map_manifest_by_name, include_kit_pairs=True, on_missing=on_missing)
    return set_reached | {f"game:{game_folder.name}"}


def _collect_content_types(pack_folder: Path) -> dict[str, list[str]]:
    """팩의 씬 · 프리팹이 쓰는 요소 이름 → 쓰는 파일(팩 기준)."""
    import xml.etree.ElementTree as ElementTree   # 쓸 때만 — 이 모듈의 팩 고르기만 부르는 검사가 많다
    map_use: dict[str, list[str]] = {}
    for path in sorted(pack_folder.rglob("*.xml")):
        if not path.name.endswith(CONTENT_SUFFIX):
            continue
        try:
            root = ElementTree.parse(path).getroot()
        except ElementTree.ParseError as exception:
            raise GeneratorError(path, f"XML 을 읽지 못했다 ({exception})") from exception
        relative = path.relative_to(pack_folder).as_posix()
        for tag in {element.tag for element in root.iter()}:
            map_use.setdefault(tag, []).append(relative)
    return map_use


def _find_problems(pack_root: str, pack_folder: Path, set_module: set[str], map_owner: dict[str, set[str | None]], fix: str) -> list[str]:
    """팩 하나가 `set_module` 밖 모듈의 형식을 쓰는 자리. 엔진 형식(주인 None)은 늘 된다."""
    list_problem: list[str] = []
    for type_name, list_file in sorted(_collect_content_types(pack_folder).items()):
        set_owner = map_owner.get(type_name)
        if set_owner is None or None in set_owner or set_owner & set_module:
            continue
        list_owner = ", ".join(sorted(owner.removeprefix("game:") + " 게임" if owner.startswith("game:") else owner for owner in set_owner))
        list_problem.append(f"{pack_root}/{list_file[0]}{' 외 ' + str(len(list_file) - 1) + ' 파일' if len(list_file) > 1 else ''} 이 쓰는 {type_name}({list_owner})")
    if list_problem:
        list_problem.append(f"  → {fix}")
    return list_problem


def _require_content_modules(project_root: Path, inputs_path: Path) -> int:
    """어긋남이 있으면 `GeneratorError`. 본 팩 수를 돌려줍니다.

    도메인마다 쓸 수 있는 모듈: 게임 팩과 개발 전용 팩(`dev`)은 그 게임이 가진 것, `common/` 은 모든 게임이 가진 것(어느 게임이 쓸지 정적으로 알 수 없다 — 장치 프리팹은
    코드가 이름으로 찾는다), `editor/` 는 엔진과 `EditorModule`, `engine/` 은 엔진만(모든 호스트 — 서버 · 도구도 읽는다).
    """
    # 게임 매니페스트도 전체 읽기에서 받는다 — 적지 않은 키트 의존이 거기서 더해진다(`add_game_kit_dependencies`).
    list_manifest = read_module_manifests(project_root / SOURCE_FOLDER)
    map_manifest_by_name = {manifest.name: manifest for manifest in list_manifest if manifest.category != "Game"}
    map_game_manifest = {manifest.path.parent: manifest for manifest in list_manifest if manifest.category == "Game"}
    map_owner = _read_type_owners(inputs_path)

    list_problem: list[str] = []
    set_every_game: set[str] | None = None
    list_game_folder = sorted(map_game_manifest)
    for game_folder in list_game_folder:
        preset_path = project_root / DIR_RUNTIME_GAME_PRESET / f"{game_folder.name}.json"
        pack_root = require_value(require_config(preset_path), ScriptMember.GameConfig._packRoot, str, preset_path)
        layout = get_content_layout(project_root, game_folder.name)   # `game` · `dlc/<이름>` 은 이 게임의 폴더다
        pack_folder = project_root / layout.make_content_path(pack_root)
        if not pack_folder.is_dir():
            raise GeneratorError(preset_path, f"{ScriptMember.GameConfig._packRoot} '{pack_root}' 폴더가 없다")
        set_module = _collect_game_modules(game_folder, map_game_manifest[game_folder], map_manifest_by_name)
        set_shared = set_module - {f"game:{game_folder.name}"}
        set_every_game = set_shared if set_every_game is None else set_every_game & set_shared
        try:
            list_pack_root = [pack for pack in _read_pack_list(project_root, game_folder.name, pack_root) if pack not in LIST_SHARED_PACK]
        except ConfigError as error:
            raise GeneratorError(preset_path, f"그 게임이 싣는 팩을 모른다 — {error}") from error
        for game_pack_root in list_pack_root:
            list_problem += _find_problems(game_pack_root, project_root / layout.make_content_path(game_pack_root), set_module, map_owner,
                                        f"그 모듈을 게임 의존으로 두거나(키트 공유 모듈은 `{GAME_DEPENDENCY_KEY}: false` 를 지우고, 그 밖은 "
                                        f"Source/Game/Samples/{game_folder.name}/SWGame.module.json 의 _listDependency 에 더한다) 콘텐츠에서 빼세요")
    list_problem += _find_problems("common", project_root / make_source_disk_path("common"), set_every_game or set(), map_owner,
                                "common/ 은 모든 게임이 가진 모듈(" + ", ".join(sorted(set_every_game or set())) + ")의 형식만 쓴다 — 그 게임의 팩으로 옮기세요")
    list_problem += _find_problems("editor", project_root / make_source_disk_path("editor"), {"EditorModule"}, map_owner, "editor/ 는 엔진 · EditorModule 형식만 쓴다")
    list_problem += _find_problems("engine", project_root / make_source_disk_path("engine"), set(), map_owner, "engine/ 은 엔진 형식만 쓴다(모든 호스트가 읽는다)")
    if list_problem:
        raise GeneratorError(project_root, "그 도메인이 가질 수 없는 모듈의 형식을 쓴다:\n  " + "\n  ".join(list_problem))
    return len(list_game_folder)


class ContentModulesCommand(Command):
    """
    콘텐츠(씬 · 프리팹)가 쓰는 리플렉션 형식의 모듈을 그 도메인이 가질 수 있는지 빌드 단계(`ContentModuleCheck`)가 본다 — `game/` 은 그 게임
    매니페스트의 의존(따라 닿는 것 포함), `common/` 은 모든 게임이 가진 것, `editor/` 는 엔진 · EditorModule, `engine/` 은 엔진만.

    왜 하는가. 키트는 게임 매니페스트의 의존으로만 링크된다(`sw_add_game_module`). 의존에 없는 키트의 컴포넌트를 쓰는 씬은 그 게임의 어떤 실행 ·
    쿠킹 · 배포에서도 서지 못하는데, 예전에는 헤드리스 쿠킹이 "등록하는 모듈 없음" 으로 멈출 때야 드러났다(Hub 의 넷 씬 둘, 2026-10-31). 씬은 데이터라
    형식으로 막을 수 없어서 콘텐츠와 매니페스트를 맞댄다. 상용 엔진: 언리얼은 콘텐츠가 쓰는 플러그인을 `.uproject` 에 켜야 하고, 켜지 않으면 에셋 로드가 실패한다.

      - 형식 → 모듈: 리플렉션 대상마다 파서가 쓴 `ReflectedTypes.list`(`<정규 이름>       <모듈>`)와 CMake 가 적은 그 대상의 주인(`--inputs` 파일의
        `<주인>       <목록>` 줄, 주인이 비면 엔진 · 실행 파일이라 늘 있다)만 본다. 헤더를 글자로 훑지 않는다(예전 정규식은 주석 · 템플릿의 REFLECT 도 셌다).
        이름이 여러 모듈에 있으면 그 가운데 하나라도 게임이 가지면 된다.
      - 게임 → 팩: 프리셋 `Config/Game/<게임>.json` 의 `_packRoot`(엔진이 쓰는 값 그대로)에서 시작한 팩 목록(`_read_pack_list`, C++ `ContentPackList`)의 공용 아닌 팩. 없으면 멈춘다.
      - 게임이 가진 모듈: 자기 폴더, 의존(`_listDependency` 와 적지 않아도 의존인 키트 공유 모듈 — `add_game_kit_dependencies`)을 따라 닿는 모듈, `_listModuleOverride` 로 켠 모듈.
      - 타입 목록이 바뀔 때(또는 다시 구성할 때) 돈다 — 씬마다 의존을 걸면 저장할 때마다 돈다.

      python -m Scripts require-content-modules --inputs <ContentModuleInputs.list> --stamp <ContentModules.stamp>
    """

    name = "require-content-modules"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--inputs", type=Path, required=True, help="CMake 가 쓴 `<주인>\\t<ReflectedTypes.list>` 줄 파일")
        parser.add_argument("--stamp", type=Path, required=True, help="검사가 통과하면 쓰는 스탬프(빌드 단계의 산출물)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        pack_count = _require_content_modules(context.root, args.inputs)
        args.stamp.write_text(f"{pack_count} game packs checked\n", encoding="utf-8")
        print(f"[{TAG}] {pack_count} game packs · common · editor · engine: content uses only modules its domain has")
        return ExitCode.PASSED
