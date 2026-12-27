"""
배포 패키지가 담는 팩 파일 · 라이선스 고지 고르기. 패키지 만들기(`build-package`, 플랫폼 묶기 `android_apk_builder` · `web_package_builder` 포함)와 배포 확인(`shipping-check` · `web-package-check`)이 함께 쓴다.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
from typing import TYPE_CHECKING

from common.project_constants import DIR_RUNTIME_GAME_PRESET
from common.config_file import ConfigError, require_config, require_value
from common.content_layout import get_content_layout
from common.project_paths import get_project_root
from common.key_tables import ScriptMember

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
    """그 게임의 배포 패키지가 담는 기본 팩의 상대 경로들입니다 — 공용 팩, 그 게임이 싣는 팩 목록(`read_pack_list`)의 나머지.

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


def read_pack_list(project_root: Path, game: str, game_pack_root: str) -> list[str]:
    """게임 @p game 의 게임 팩 @p game_pack_root 가 싣는 팩 목록 — 게임 팩을 맨 앞에, `<Depends>` 를 적은 차례로 너비 우선으로 따라가 닿는 팩을 한 번씩.

    C++ `ContentPackList::loadWith` 와 같은 규칙이다 — 끝의 `/` 를 떼고 대소문자를 무시해 같은 팩을 가린다. 목록의 팩마다 매니페스트가 있어야 하고,
    자동화 전용 의존(`<Depends automationOnly="true">`)만 매니페스트가 없으면(그 팩을 굽지 않은 배포본) 빠진다. 의존 줄의 `automationOnly` 는 그 팩 머리와 같아야 한다.
    DLC 팩은 이 목록에 없다 — 따로 파는 팩이라 본편 패키지에 담지 않고, 의존으로 적으면 오류다(사지 않은 플레이어가 기동하지 못한다). C++ 만 붙은 DLC 를 뒤에 잇는다.
    두 쪽 테스트가 사례 파일 `Test/Unit/Engine/Data/Serialization/Pack/ContentPackListCases.json` 을 함께 읽는다.
    """
    return [pack for pack, _ in read_pack_list_manifests(project_root, game, game_pack_root)]


def read_pack_list_manifests(project_root: Path, game: str, game_pack_root: str) -> list[tuple[str, PackManifest]]:
    """`read_pack_list` 의 팩마다 읽은 매니페스트를 함께 돌려준다. 어긋나면 ConfigError."""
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
    list_pack: list[Path] = []
    for name in list_name:
        list_pack.append(pack_dir / name)
        list_pack.extend(list_sibling_packs(pack_dir, name))
    list_pack.append(pack_dir / BUILD_RECORD_FILE_NAME)
    return list_pack
