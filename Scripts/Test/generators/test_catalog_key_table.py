"""
Scripts/Test/generators/test_catalog_key_table.py

카탈로그 키 표 생성기(`catalog_key_table.py`) 검사 — 여섯 목록이 선언과 읽기 코드에서 나오는지, 모르는 읽기 꼴에서 멈추는지.

실행: python -X utf8 Scripts/Test/generators/test_catalog_key_table.py (CTest `Scripts.CatalogKeyTable`).
"""

from __future__ import annotations

import argparse
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "Scripts"))   # Scripts

from common.script_command import ScriptContext  # noqa: E402
from generators.catalog_key_table import CatalogKeyRows, CatalogKeyTableCommand, collect_rows, is_table_source, make_header_text  # noqa: E402
from generators.generator_output import GeneratorError  # noqa: E402

RUNTIME = "Source/Game/Framework/Runtime/Item"
KIT = "Source/Game/Framework/Kits/Genre/Turret"

ITEM_HEADER = """#pragma once
REFLECT()
struct ItemDef
{
    REFLECT_BODY();
    PROPERTY( Required )
    hashed_string _id;
};
class ItemCatalog : public XMLCatalog
{
public:
    static constexpr const utf8* kXMLRootName = "ItemCatalog";
    bool loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
    XMLCatalogFieldList<ItemCatalog> _elementRows{};
    GameCatalog<ItemDef> _itemCatalog{ _elementRows.add<&ItemCatalog::_itemCatalog>( "Item" ) };
};
"""
ITEM_SOURCE = """
bool ItemCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
{
    return XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows );
}
"""
TURRET_HEADER = """#pragma once
REFLECT()
struct LootDrop
{
    REFLECT_BODY();
    PROPERTY()
    CatalogKey<ItemDef> _item;
};
REFLECT()
struct TurretDef
{
    REFLECT_BODY();
    PROPERTY()
    hashed_string _id;
    PROPERTY( Name = "loot" )
    vector<CatalogKey<ItemDef>> _listLootID;
};
REFLECT()
class TurretComponent : public Component
{
    REFLECT_BODY();
    PROPERTY()
    LootDrop _drop;
    PROPERTY()
    CatalogKey<TurretDef> _turret;
};
REFLECT()
class NetTurretComponent : public TurretComponent
{
    REFLECT_BODY();
};
class TurretCatalog : public XMLCatalog
{
public:
    static constexpr const utf8* kXMLRootName = "Turrets";
    bool loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
    vector<TurretDef> _listTurret;
};
"""
TURRET_SOURCE = """
bool TurretCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
{
    for ( const XMLNode group : root.children( "Group" ) )
    {
        for ( const XMLNode node : group.children( "Turret" ) )
        {
            auto [turret, bRead] = XMLFields::readProperties<TurretDef>( node, context );
            if ( bRead )
                _listTurret.push_back( turret );
        }
    }
    return true;
}
"""
ACTION_SOURCE = """
REFLECT()
struct TurretLoadParams
{
    REFLECT_BODY();
    PROPERTY()
    int32 _count;
    PROPERTY()
    CatalogKey<ItemDef> _shell;
};
SW_GAME_ACTION( TurretFire, "turret.fire", EmptyParams, &runFire );
SW_GAME_ACTION( TurretLoad, "turret.load", TurretLoadParams, &runLoad );
"""
MAP_SOURCE = {f"{RUNTIME}/ItemCatalog.h": ITEM_HEADER, f"{RUNTIME}/ItemCatalog.cpp": ITEM_SOURCE, f"{KIT}/TurretCatalog.h": TURRET_HEADER, f"{KIT}/TurretCatalog.cpp": TURRET_SOURCE,
              f"{KIT}/TurretActions.cpp": ACTION_SOURCE}


class CollectRowsTest(unittest.TestCase):
    def test_six_lists_come_from_the_code(self) -> None:
        self.assertEqual(collect_rows(MAP_SOURCE), CatalogKeyRows(
            targets=[("ItemDef", "ItemCatalog", "Item", "id"), ("TurretDef", "Turrets", "Group/Turret", "id")],
            fields=[("LootDrop", "_item", "ItemDef"), ("TurretComponent", "_turret", "TurretDef"), ("TurretDef", "loot", "ItemDef"), ("TurretLoadParams", "_shell", "ItemDef")],
            structs=[("TurretComponent", "_drop", "LootDrop")],
            elements=[("TurretDef", "Turrets", "Group/Turret")],
            derived=[("NetTurretComponent", "TurretComponent")],
            actions=[("turret.load", "TurretLoadParams", "count,shell")]))

    def test_row_list_struct_reads_the_outer_element(self) -> None:
        """이름 없는 되풀이 목록 하나뿐인 구조체 칸의 줄은 바깥 칸 이름의 원소다. 목록이 이름을 적었으면 감싼 원소 아래의 그 이름이다."""
        for name, element in ((None, "Turret/Cost"), ("Row", "Turret/Cost/Row")):
            row_list = 'REFLECT()\nstruct CostList\n{\n    REFLECT_BODY();\n    PROPERTY( XMLForm = Repeated' + (f', Name = "{name}"' if name else "") + ' )\n    vector<LootDrop> _listCost;\n};\n'
            header = TURRET_HEADER.replace("REFLECT()\nstruct TurretDef", row_list + "REFLECT()\nstruct TurretDef").replace("    hashed_string _id;\n", '    hashed_string _id;\n    PROPERTY( Name = "Cost" )\n    CostList _cost;\n')
            rows = collect_rows(MAP_SOURCE | {f"{KIT}/TurretCatalog.h": header})
            self.assertIn(("LootDrop", "Turrets", f"Group/{element}"), rows.elements)

    def test_flattened_struct_key_is_a_field_of_the_outer_type(self) -> None:
        """실제 사례: 슈터 플레이어의 투척 설정을 안쪽 구조체로 옮겼다. 데이터에는 컴포넌트의 속성으로 적히므로 바깥 형식의 줄이 있어야 쿠킹이 그 키를 본다."""
        nested = "    REFLECT()\n    struct Setup\n    {\n        REFLECT_BODY();\n        PROPERTY()\n        CatalogKey<ItemDef> _ammo;\n    };\n    PROPERTY( Flatten )\n    Setup _setup{};\n"
        header = TURRET_HEADER.replace("    CatalogKey<TurretDef> _turret;\n", "    CatalogKey<TurretDef> _turret;\n" + nested)
        rows = collect_rows(MAP_SOURCE | {f"{KIT}/TurretCatalog.h": header})
        self.assertIn(("TurretComponent", "_ammo", "ItemDef"), rows.fields)
        self.assertNotIn("Setup", {type_name for _, _, type_name in rows.structs})

    def test_unresolved_read_stops_with_its_place(self) -> None:
        """원소 이름을 실행 때 정하는 읽기는 경로를 모른다 — 줄을 조용히 빼지 않는다."""
        broken = MAP_SOURCE | {f"{KIT}/TurretCatalog.cpp": TURRET_SOURCE.replace('group.children( "Turret" )', "group.children( _elementName.c_str() )")}
        with self.assertRaisesRegex(GeneratorError, r"TurretCatalog\.cpp:8: TurretDef"):
            collect_rows(broken)

    def test_element_constant_in_the_class_header_is_read(self) -> None:
        """실제 사례: `CharacterCatalog` 는 원소 이름을 헤더 상수(`kCharacterElement`)로 두고 .cpp 에서 이름만 적는다."""
        header = TURRET_HEADER.replace('kXMLRootName = "Turrets";\n', 'kXMLRootName = "Turrets";\n    static constexpr const utf8* kTurretElement = "Turret";\n')
        source = TURRET_SOURCE.replace('group.children( "Turret" )', "group.children( kTurretElement )")
        self.assertEqual(collect_rows(MAP_SOURCE | {f"{KIT}/TurretCatalog.h": header, f"{KIT}/TurretCatalog.cpp": source}), collect_rows(MAP_SOURCE))

    def test_key_without_a_catalog_stops(self) -> None:
        with self.assertRaisesRegex(GeneratorError, "CatalogKey<ItemDef>"):
            collect_rows({path: text for path, text in MAP_SOURCE.items() if "ItemCatalog" not in path})

    def test_key_no_data_can_hold_stops(self) -> None:
        orphan = "#pragma once\nREFLECT()\nstruct OrphanDef\n{\n    REFLECT_BODY();\n    PROPERTY()\n    CatalogKey<ItemDef> _item;\n};\n"
        with self.assertRaisesRegex(GeneratorError, "OrphanDef"):
            collect_rows(MAP_SOURCE | {f"{KIT}/Orphan.h": orphan})

    def test_kit_field_means_the_catalog_of_its_kit(self) -> None:
        """같은 정의를 두 카탈로그가 읽으면 칸이 있는 키트의 것이고, 그 밖의 칸은 키트 밖의 것이다."""
        kit_catalog = {f"{KIT}/TurretItems.h": ITEM_HEADER[ITEM_HEADER.index("class ItemCatalog"):].replace("ItemCatalog", "TurretItems"),
                       f"{KIT}/TurretItems.cpp": ITEM_SOURCE.replace("ItemCatalog", "TurretItems")}
        rows = collect_rows(MAP_SOURCE | kit_catalog)
        self.assertIn(("ItemDef", "TurretItems", "Item", "id"), rows.targets)
        other = {path.replace(KIT, "Source/Game/Framework/Kits/Genre/Other"): text for path, text in MAP_SOURCE.items() if path.startswith(KIT)}
        rows = collect_rows({path: text for path, text in MAP_SOURCE.items() if path.startswith(RUNTIME)} | other | kit_catalog)
        self.assertIn(("ItemDef", "ItemCatalog", "Item", "id"), rows.targets)


class CatalogKeyTableCommandTest(unittest.TestCase):
    def test_header_has_one_line_per_row(self) -> None:
        text = make_header_text(collect_rows(MAP_SOURCE))
        self.assertIn('        { "TurretDef", "Turrets", "Group/Turret", "id" },\n', text)
        self.assertIn("inline constexpr DataCatalogKeyRows kCatalogKeyRows{ kArrCatalogKeyTarget, kArrCatalogKeyField, kArrCatalogKeyStruct, kArrCatalogKeyElement, kArrCatalogKeyDerived, kArrCatalogKeyAction };", text)
        with self.assertRaises(GeneratorError):
            make_header_text(CatalogKeyRows())   # 빈 표로 대신하지 않는다

    def test_editor_and_tests_are_not_read(self) -> None:
        for path in ("Source/Editor/A.h", "Source/Dev/Tools/A.h", f"{KIT}/Editor/A.h", "Source/ThirdParty/A.h", "Test/Unit/A.cpp", f"{KIT}/A.md"):
            self.assertFalse(is_table_source(path), path)
        for path in (f"{KIT}/A.h", "Source/Dev/Game/A.h"):   # 개발 도메인의 카탈로그도 데이터에 키를 적는다
            self.assertTrue(is_table_source(path), path)

    def test_unrelated_edits_are_skipped(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            unrelated = f"{KIT}/TurretMath.cpp"
            for relative, text in (MAP_SOURCE | {unrelated: "int add( int a ) { return a; }\n"}).items():
                (root / relative).parent.mkdir(parents=True, exist_ok=True)
                (root / relative).write_text(text, encoding="utf-8")
            (root / "sources.list").write_text("\n".join([*MAP_SOURCE, unrelated]) + "\n", encoding="utf-8")
            args = argparse.Namespace(sources=root / "sources.list", output=root / "CatalogKeyTable.gen.h", cache=root / "cache.json")

            def run() -> str:
                CatalogKeyTableCommand().run(ScriptContext(root), args)
                return args.output.read_text(encoding="utf-8")

            first = run()
            args.output.write_text(first + "// 표를 다시 쓰면 사라지는 줄\n", encoding="utf-8")
            (root / unrelated).write_text("int add( int a ) { return a + 1; }\n", encoding="utf-8")
            (root / f"{KIT}/TurretCatalog.h").write_text(TURRET_HEADER + "// 주석\n", encoding="utf-8")
            self.assertNotEqual(run(), first, "카탈로그와 무관한 .cpp · 주석만 고치면 표를 다시 만들지 않는다")
            (root / f"{KIT}/TurretCatalog.h").write_text(TURRET_HEADER.replace("_turret;", "_mounted;"), encoding="utf-8")
            self.assertIn('{ "TurretComponent", "_mounted", "TurretDef" }', run())


if __name__ == "__main__":
    unittest.main()
