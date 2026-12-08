"""
팩 매니페스트(`<팩 루트>/<팩 이름>.pack.xml`, C++ `ContentPackManifest`)가 옛 경로 규칙과 같은 에셋을 찾는지 본다.

옛 조회는 종류 등록 줄의 팩 안 접미(지운 `AssetPathRule::game( "/data/items.xml" )`), 미니게임 폴더(`minigames/<이름>.minigame.xml`),
소유 폴더(`<팩>/<미니게임>/data/…`)로 경로를 지었다. 그 규칙을 아래 표에 얼려 두고, 지금 배치에서 그 규칙이 찾던 (종류, 소유, 에셋) 집합과
매니페스트 선언(GUID · 폴더)을 푼 집합을 견준다. L7 이 파일을 옮기면 옛 규칙이 더는 맞지 않으므로 그때 이 테스트를 지운다.

실행: python -X utf8 Scripts/assets/tests/test_pack_manifest_lookup.py
"""

from __future__ import annotations

import re
import sys
import unittest
import xml.etree.ElementTree as ElementTree
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))   # Scripts

from common.paths import get_project_root  # noqa: E402

# 옛 경로 규칙(종류 이름 → 팩 루트 기준 파일). 등록 줄의 `kDataKind` 와 접미를 그대로 옮겼다.
FILE_KINDS: tuple[tuple[str, str], ...] = (
    ("modsupport", "data/modsupport.xml"),
    ("housingparts", "data/housingparts.xml"),
    ("voxelblocks", "data/blocks.xml"),
    ("adventureregions", "data/regions.xml"),
    ("MonsterCatalog", "data/monsters.xml"),
    ("ActionPlatformerCatalog", "data/actionplatformer.xml"),
    ("BattleRoyaleCatalog", "data/battleroyale.xml"),
    ("FighterCatalog", "data/fighters.xml"),
    ("MechCatalog", "data/mechs.xml"),
    ("MetroidvaniaCatalog", "data/metroidvania.xml"),
    ("CardBattleCatalog", "data/deckbattle.xml"),
    ("KartTrackCatalog", "data/karttracks.xml"),
    ("PartyRoundSeries", "data/partyrounds.xml"),
    ("AsymmetricHorrorRulesCatalog", "data/asymhorror.xml"),
    ("ScavengerCatalog", "data/scavenger.xml"),
    ("GhostCatalog", "data/ghosts.xml"),
    ("SurvivalHorrorCatalog", "data/horror.xml"),
    ("JRPGCatalog", "data/jrpg.xml"),
    ("MonsterCollectorCatalog", "data/monstercollector.xml"),
    ("MonsterHuntCatalog", "data/monsterhunt.xml"),
    ("western", "data/western.xml"),
    ("creatures", "data/creatures.xml"),
    ("crops", "data/crops.xml"),
    ("RestaurantCatalog", "data/restaurant.xml"),
    ("coasters", "data/coasters.xml"),
    ("parklayout", "data/rides.xml"),
    ("city", "data/city.xml"),
    ("rtsunits", "data/units.xml"),
    ("ConquestCatalog", "data/conquest.xml"),
    ("SRPGCatalog", "data/srpg.xml"),
    ("charactereditor", "data/charactereditor.xml"),
    ("gamesettings", "data/gamesettings.xml"),
    ("autosave", "data/autosave.xml"),
    ("projectiles", "data/projectiles.xml"),
    ("weapons", "data/weapons.xml"),
    ("abilities", "data/abilities.xml"),
    ("RecipeCatalog", "data/recipes.xml"),
    ("friendship", "data/friendship.xml"),
    ("quests", "data/quests.xml"),
    ("benchscene", "automation/benchscene.xml"),
    ("nileautoplan", "data/autoplan.xml"),
    ("items", "data/items.xml"),
    ("tags", "data/tags.xml"),
    ("flags", "data/flags.xml"),
)
# 폴더 종류는 파일 묶음이라 GUID 가 없다. 매니페스트가 팩 루트 기준 폴더를 적는다.
FOLDER_KINDS: tuple[tuple[str, str], ...] = (("appearance", "data/appearance"),)
MINIGAME_KIND = "minigame"
MINIGAME_FOLDER = "minigames"
MINIGAME_SUFFIX = ".minigame.xml"
MANIFEST_SUFFIX = ".pack.xml"
SHARED_PACKS = ("engine", "editor", "common")   # 게임 팩이 아닌 콘텐츠 팩(태그 · 플래그 표 · 공용 데이터)

HEADER = re.compile(r'<\?asset guid="([0-9a-f]{32})"\?>')

Entry = tuple[str, str, str]   # (종류, 소유, 에셋 id)


def read_guid(path: Path) -> str | None:
    with path.open("rb") as file:
        match = HEADER.search(file.read(512).decode("utf-8", errors="replace"))
    return match.group(1) if match else None


def collect_rule_entries(content: Path, pack: str) -> set[Entry]:
    """옛 규칙이 팩 @p pack 에서 찾던 것: 팩 공용 자리, 소유 폴더(팩 바로 아래 폴더) 자리, 미니게임 폴더."""
    folder = content / pack
    owners = [p.name for p in folder.iterdir() if p.is_dir()]
    found: set[Entry] = set()
    for kind, relative in FILE_KINDS:
        for owner, base in [("", relative)] + [(o, f"{o}/{relative}") for o in owners]:
            if (folder / base).is_file():
                found.add((kind, owner, f"{pack}/{base}"))
    for kind, relative in FOLDER_KINDS:
        for owner, base in [("", relative)] + [(o, f"{o}/{relative}") for o in owners]:
            if (folder / base).is_dir():
                found.add((kind, owner, f"{pack}/{base}"))
    minigames = folder / MINIGAME_FOLDER
    for path in minigames.glob("*" + MINIGAME_SUFFIX) if minigames.is_dir() else []:
        found.add((MINIGAME_KIND, path.name[: -len(MINIGAME_SUFFIX)], f"{pack}/{MINIGAME_FOLDER}/{path.name}"))
    return found


def collect_manifest_entries(content: Path, pack: str, manifest: Path) -> set[Entry]:
    """매니페스트 선언을 푼 것. GUID 는 그 팩 아래 XML 의 머리로 찾는다(C++ 은 `AssetIndex`)."""
    map_guid: dict[str, str] = {}
    for path in (content / pack).rglob("*.xml"):
        guid = read_guid(path)
        if guid is not None:
            map_guid[guid] = path.relative_to(content).as_posix()
    found: set[Entry] = set()
    for line in ElementTree.parse(manifest).getroot().iter("Data"):
        kind, owner = line.get("kind", ""), line.get("owner", "")
        asset, folder = line.get("asset"), line.get("folder")
        assert (asset is None) != (folder is None), f"{manifest}: <Data kind={kind}> needs either asset or folder"
        found.add((kind, owner, map_guid.get(asset, f"<missing {asset}>") if asset is not None else f"{pack}/{folder}"))
    return found


class PackManifestLookupTest(unittest.TestCase):
    def test_manifests_find_what_the_path_rules_found(self) -> None:
        content = get_project_root() / "Content"
        list_manifest = sorted(content.glob("game/*/*" + MANIFEST_SUFFIX))
        for pack in SHARED_PACKS:
            list_manifest += sorted(content.glob(f"{pack}/*" + MANIFEST_SUFFIX))
        self.assertTrue(list_manifest, "no pack manifest under Content")
        for manifest in list_manifest:
            pack = manifest.parent.relative_to(content).as_posix()
            with self.subTest(pack=pack):
                self.assertEqual(manifest.name, pack.rsplit("/", 1)[-1] + MANIFEST_SUFFIX)
                self.assertEqual(sorted(collect_manifest_entries(content, pack, manifest)), sorted(collect_rule_entries(content, pack)))

    def test_every_data_pack_has_a_manifest(self) -> None:
        content = get_project_root() / "Content"
        list_pack = [p for p in (content / "game").iterdir() if p.is_dir()] + [content / pack for pack in SHARED_PACKS]
        for folder in sorted(list_pack):
            with self.subTest(pack=folder.name):
                self.assertTrue((folder / (folder.name + MANIFEST_SUFFIX)).is_file())


if __name__ == "__main__":
    unittest.main()
