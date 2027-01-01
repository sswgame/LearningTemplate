// DataCatalogKeyTableTest — 카탈로그 키 칸(`CatalogKey<Tag>`)의 상속 · 다른 팩 · 깨진 값, 쿠커의 글 앞검사, 빌드가 구운 줄의 리플렉션 대조.
#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/Logger.h"

#include "Dev/Tools/Cook/DataCatalogKeyTable.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Inherit/DataCatalogReferenceRules.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Inherit/DataCatalogReferenceRulesTestAccess.h"

SW_TEST_FILE_BEGIN( TestDataCatalogKeyTable )

using namespace sw;

namespace
{
    constexpr DataCatalogKeyTarget kArrItemTarget[] = {
        { "ItemDef", "ItemCatalog", "Item", "id" }
    };
    constexpr DataCatalogKeyField kArrLootField[] = {
        {"LootComponent",     "_item", "ItemDef"},
        {"LootComponent", "_listItem", "ItemDef"}
    };
    constexpr DataCatalogKeyRows kLootRows{ kArrItemTarget, kArrLootField, {}, {}, {} };

    constexpr const utf8* kLootScene = R"(<Scene><gameObjects><node id="1"><GameObject><_listComponent>
  <LootComponent _item="helmet_knight"><_listItem><item>cape_rogue</item><item> my_extra </item></_listItem></LootComponent>
</_listComponent></GameObject></node></gameObjects></Scene>)";

    /** @brief 글 @p xmlText 를 데이터 문서로 읽어(`_base` 를 펼친다) @p inoutCheck 에 넘깁니다. */
    void addDataText( DataCatalogKeyCheck& inoutCheck, string_view xmlText, string_view sourceName )
    {
        XMLDocument doc;
        const bool  bParsed = DataDocumentUtil::parseData( doc, xmlText, sourceName );
        SW_EXPECT_TRUE( bParsed );
        if ( bParsed )
            inoutCheck.addDocument( doc.getRoot(), sourceName );
    }

    const DataCatalogKeyField* findKeyField( const DataCatalogKeyRows& rows, string_view owner, string_view field )
    {
        return VectorUtil::findIf( rows._listField, [owner, field]( const DataCatalogKeyField& row )
        { return row._owner == owner && row._field == field; } );
    }

    const DataCatalogKeyStruct* findKeyStruct( const DataCatalogKeyRows& rows, string_view owner, string_view field )
    {
        return VectorUtil::findIf( rows._listStruct, [owner, field]( const DataCatalogKeyStruct& row )
        { return row._owner == owner && row._field == field; } );
    }

    const DataCatalogKeyElement* findKeyElement( const DataCatalogKeyRows& rows, string_view type )
    {
        return VectorUtil::findIf( rows._listElement, [type]( const DataCatalogKeyElement& row )
        { return row._type == type; } );
    }

    const DataCatalogKeyDerived* findKeyDerived( const DataCatalogKeyRows& rows, string_view type )
    {
        return VectorUtil::findIf( rows._listDerived, [type]( const DataCatalogKeyDerived& row )
        { return row._type == type; } );
    }
} // namespace

/** @brief [DataCatalogKeyTableTest] 쿠커의 앞검사는 규칙이 있는 루트가 원소로 적힌 글만 고른다(이름이 앞부분만 같은 원소는 고르지 않는다) */
SW_TEST_CASE( DataCatalogKeyTableTest, RootMentionPrefilter )
{
    DataCatalogReferenceRules rules;
    SW_REQUIRE_TRUE( DataCatalogReferenceRulesTestAccess::loadFromDetachedText( rules, R"(<DataCatalogReferenceTable><Catalog root="TestCatalog"><Reference owner="Room" attribute="ghosts" target="Ghost"/></Catalog></DataCatalogReferenceTable>)", "table" ) );
    SW_EXPECT_TRUE( DataCatalogTextFilter::isRootMentioned( rules, R"(<?xml version="1.0"?><TestCatalog><Room/></TestCatalog>)" ) );
    SW_EXPECT_TRUE( DataCatalogTextFilter::isRootMentioned( rules, "<TestCatalog/>" ) );
    SW_EXPECT_FALSE( DataCatalogTextFilter::isRootMentioned( rules, "<TestCatalogExtra/>" ) );
    SW_EXPECT_FALSE( DataCatalogTextFilter::isRootMentioned( rules, "no xml here" ) );
}

/** @brief [DataCatalogKeyTableTest] 실제 표의 앞검사 — 쿠킹하는 루트와, 루트를 가리지 않는 적 패턴 줄의 항목 원소가 적힌 글을 고른다 */
SW_TEST_CASE( DataCatalogKeyTableTest, ShippedTableTextFilter )
{
    const shared_ptr<const DataCatalogReferenceRules> pRules = DataCatalogReferenceRules::load();
    SW_REQUIRE_TRUE( pRules != nullptr );
    SW_EXPECT_TRUE( DataCatalogTextFilter::isCookedRootMentioned( *pRules, "<?xml version=\"1.0\"?><QuestCatalog/>" ) );
    SW_EXPECT_TRUE( DataCatalogTextFilter::isRootMentioned( *pRules, R"(<NotInTheTable><Pattern id="p" start="a"/></NotInTheTable>)" ) );
    SW_EXPECT_FALSE( DataCatalogTextFilter::isRootMentioned( *pRules, R"(<NotInTheTable><PatternExtra id="p"/></NotInTheTable>)" ) );
}

/**
 * @brief [DataCatalogKeyTableTest] 카탈로그 키 칸은 물려받은 항목(루트 `_base`)과 다른 팩의 카탈로그 항목도 찾고, 넘긴 차례(씬이 먼저)에 기대지 않는다
 * @details 게임 팩 카탈로그가 `common/definitions/catalogs/common.items.xml` 을 통째로 물려받고 항목 하나를 더한 모양이다 — 키는 부모에만 있는 항목(`helmet_knight`)과 자식이 더한 항목을 가리킨다.
 */
SW_TEST_CASE( DataCatalogKeyTableTest, KeyValuesFindInheritedAndOtherPackEntries )
{
    const DataCatalogKeyTable table( kLootRows );
    DataCatalogKeyCheck       inherited( table );
    SW_EXPECT_TRUE( inherited.isMentioned( kLootScene ) );
    SW_EXPECT_FALSE( inherited.isMentioned( "<LootComponentExtra/>" ) );
    addDataText( inherited, kLootScene, "game/maps/test/loot.scene.xml" );
    addDataText( inherited, R"(<ItemCatalog _base="common/definitions/catalogs/common.items.xml"><Item id="my_extra" name="Extra"/></ItemCatalog>)", "game/data/test/items.xml" );
    SW_EXPECT_TRUE( inherited.validate() );

    DataCatalogKeyCheck otherPack( table );
    addDataText( otherPack, kLootScene, "game/maps/test/loot.scene.xml" );
    addDataText( otherPack, R"(<ItemCatalog><Item id="my_extra" name="Extra"/></ItemCatalog>)", "game/data/test/items.xml" );
    XMLDocument common;
    SW_REQUIRE_TRUE( DataDocumentUtil::loadAsset( common, AssetID{ "common/definitions/catalogs/common.items.xml" } ) );
    otherPack.addDocument( common.getRoot(), "common/definitions/catalogs/common.items.xml" );
    SW_EXPECT_TRUE( otherPack.validate() );
}

/** @brief [DataCatalogKeyTableTest] 어느 카탈로그에도 없는 항목을 가리키는 칸 값은 값 하나 · 목록 원소 · 열거자 표 값 어디에 있든 하나마다 알리고 false 다(쿠킹 실패). "None" 은 빈 키다 */
SW_TEST_CASE( DataCatalogKeyTableTest, BrokenKeyValuesFail )
{
    const DataCatalogKeyTable table( kLootRows );
    DataCatalogKeyCheck       check( table );
    addDataText( check, R"(<ItemCatalog><Item id="my_extra"/></ItemCatalog>)", "game/data/test/items.xml" );
    addDataText( check, R"(<Prefab><GameObject><LootComponent _item="nope"><_listItem><item>my_extra</item><item>None</item><item>gone</item></_listItem></LootComponent></GameObject></Prefab>)",
                 "game/prefabs/test/loot.prefab.xml" );
    SW_EXPECT_LOG( "DataCatalogKey.UnknownEntry" );
    SW_EXPECT_LOG( "DataCatalogKey.UnknownEntry" );
    SW_EXPECT_FALSE( check.validate() );

    // 열거자 표(`EnumArray<E, CatalogKey<T>>`)의 `<entry>` 값도 본다. 빈 값은 명시적 없음이다.
    DataCatalogKeyCheck mapCheck( table );
    addDataText( mapCheck, R"(<ItemCatalog><Item id="my_extra"/></ItemCatalog>)", "game/data/test/items.xml" );
    addDataText( mapCheck, R"(<Prefab><GameObject><LootComponent><_listItem><entry key="A">my_extra</entry><entry key="B"></entry><entry key="C">gone</entry></_listItem></LootComponent></GameObject></Prefab>)",
                 "game/prefabs/test/lootmap.prefab.xml" );
    SW_EXPECT_LOG( "DataCatalogKey.UnknownEntry" );
    SW_EXPECT_FALSE( mapCheck.validate() );
}

/** @brief [DataCatalogKeyTableTest] 물려받은 형식(`DataCatalogKeyDerived`)의 원소는 바탕 · 바탕의 바탕이 가진 키 칸을 대조한다 — 예전에는 원소 이름이 바탕 이름이 아니라 놓쳤다 */
SW_TEST_CASE( DataCatalogKeyTableTest, DerivedRowsFollowTheBaseType )
{
    static constexpr DataCatalogKeyDerived kArrDerived[] = {
        {"ChestComponent",  "LootComponent"},
        {"MimicComponent", "ChestComponent"}
    };
    const DataCatalogKeyTable table( DataCatalogKeyRows{ kArrItemTarget, kArrLootField, {}, {}, kArrDerived } );
    DataCatalogKeyCheck       check( table );
    SW_EXPECT_TRUE( check.isMentioned( R"(<Scene><MimicComponent _item="gold"/></Scene>)" ) );
    addDataText( check, R"(<ItemCatalog><Item id="gold"/></ItemCatalog>)", "items" );
    addDataText( check, R"(<Scene><ChestComponent _item="gold"/><MimicComponent _item="gone"/></Scene>)", "scene" );
    SW_EXPECT_LOG( "DataCatalogKey.UnknownEntry" ); // 미믹의 gone 하나
    SW_EXPECT_FALSE( check.validate() );
}

/** @brief [DataCatalogKeyTableTest] 동작 글(속성 · 원소 글의 호출 목록)이 적은 키도 대조한다 — `character.spawn` 의 캐릭터 id 는 쿠킹이 보지 않았다 */
SW_TEST_CASE( DataCatalogKeyTableTest, ActionTextKeyValuesAreChecked )
{
    static constexpr DataCatalogKeyField kArrActionField[] = {
        { "CookKeyParams", "_name", "ItemDef" }
    };
    static constexpr DataCatalogKeyAction kArrAction[] = {
        { "test.cookKey", "CookKeyParams", "name" }
    };
    const DataCatalogKeyTable table( DataCatalogKeyRows{ kArrItemTarget, kArrActionField, {}, {}, {}, kArrAction } );
    const auto                cook = [&table]( string_view document )
    {
        DataCatalogKeyCheck check( table );
        SW_EXPECT_TRUE( check.isMentioned( document ) );
        addDataText( check, R"(<ItemCatalog><Item id="gold"/></ItemCatalog>)", "items" );
        addDataText( check, document, "actions" );
        return check.validate();
    };

    SW_EXPECT_TRUE( cook( R"xml(<ActionTestRoot onEnter="test.other(1); test.cookKey(gold)"/>)xml" ) );
    SW_EXPECT_LOG( "DataCatalogKey.UnknownEntry" );
    SW_EXPECT_FALSE( cook( R"xml(<ActionTestRoot onEnter="test.other(1); test.cookKey(name=gone)"/>)xml" ) );
    SW_EXPECT_LOG( "DataCatalogKey.UnknownEntry" );
    SW_EXPECT_FALSE( cook( R"(<ActionTestRoot><item>test.cookKey(gone)</item></ActionTestRoot>)" ) );

    // 구운 줄에 카탈로그 항목을 받는 동작 칸이 모두 있다 — `hashed_string` 으로 되돌리면 줄이 빠진다
    static constexpr pair<const utf8*, const utf8*> kActionKeyField[] = {
        {"AbilityEffectActionParams",  "_effect"   },
        {"AbilityEffectRemoveParams",  "_effect"   },
        {"AbilityGrantParams",         "_ability"  },
        {"AbilityStackRemoveParams",   "_effect"   },
        {"DispatchReportActionParams", "_service"  },
        {"GrowthProficiencyParams",    "_ability"  },
        {"GrowthSkillParams",          "_skill"    },
        {"ReputationActActionParams",  "_faction"  },
        {"ReputationAddActionParams",  "_faction"  },
        {"ArcanaBrewActionParams",     "_first"    },
        {"ArcanaBrewActionParams",     "_second"   },
        {"ArcanaEnchantActionParams",  "_gem"      },
        {"ArcanaEnchantActionParams",  "_item"     },
        {"ArcanaItemActionParams",     "_item"     },
        {"CameraPresetActionParams",   "_preset"   },
        {"CharacterSpawnParams",       "_character"},
        {"EquipmentItemActionParams",  "_item"     },
        {"QuestStartActionParams",     "_quest"    },
        {"WeatherForceActionParams",   "_weather"  },
    };
    const DataCatalogKeyRows builtRows = DataCatalogKeyTable::makeBuilt().getRows();
    for ( const pair<const utf8*, const utf8*>& key : kActionKeyField )
    {
        SW_EXPECT_TRUE_MSG( findKeyField( builtRows, key.first, key.second ) != nullptr, key.first );
    }
}

/** @brief [DataCatalogKeyTableTest] 루트가 항목 원소 하나인 파일(에디터가 내보낸 프리셋)도 그 항목을 정의한다 — 카탈로그 루트만 보면 런타임이 읽는 항목을 모른다 */
SW_TEST_CASE( DataCatalogKeyTableTest, SingleEntryFileDefinesItsEntry )
{
    const DataCatalogKeyTable table( kLootRows );
    DataCatalogKeyCheck       check( table );
    addDataText( check, R"(<ItemCatalog><Item id="cape_rogue"/><Item id="my_extra"/></ItemCatalog>)", "game/data/test/items.xml" );
    addDataText( check, R"(<Item id="helmet_knight"/>)", "game/data/test/helmet_knight.xml" );
    addDataText( check, kLootScene, "game/maps/test/loot.scene.xml" );
    SW_EXPECT_TRUE( check.validate() );
    XMLDocument doc;
    SW_REQUIRE_TRUE( doc.parse( R"(<Item id="helmet_knight"/>)", "test" ) );
    vector<string_view> listID;
    DataCatalogKeyTable::collectEntryIDs( doc.getRoot(), *table.findKeyTarget( "ItemDef" ), listID );
    SW_EXPECT_EQUAL( size_t( 1 ), listID.size() );
}

/** @brief [DataCatalogKeyTableTest] 틀 항목(`_abstract`)을 가리키는 키는 오류다 — 실행 중에 없는 항목이다. 틀에서 물려받은 항목은 된다. 펼치지 않은 원문을 넘겨도 틀의 id 는 모이지 않는다 */
SW_TEST_CASE( DataCatalogKeyTableTest, AbstractEntryIsNotAKeyTarget )
{
    constexpr const utf8*     kItems = R"(<ItemCatalog><Item id="template" _abstract="true"/><Item id="real" _base="template"/></ItemCatalog>)";
    const DataCatalogKeyTable table( kLootRows );
    DataCatalogKeyCheck       realCheck( table );
    addDataText( realCheck, kItems, "game/data/test/items.xml" );
    addDataText( realCheck, R"(<Scene><LootComponent _item="real"/></Scene>)", "game/maps/test/loot.scene.xml" );
    SW_EXPECT_TRUE( realCheck.validate() );

    DataCatalogKeyCheck templateCheck( table );
    addDataText( templateCheck, kItems, "game/data/test/items.xml" );
    addDataText( templateCheck, R"(<Scene><LootComponent _item="template"/></Scene>)", "game/maps/test/loot.scene.xml" );
    SW_EXPECT_LOG( "DataCatalogKey.UnknownEntry" );
    SW_EXPECT_FALSE( templateCheck.validate() );

    XMLDocument rawDoc;
    SW_REQUIRE_TRUE( rawDoc.parse( kItems, "test" ) );
    vector<string_view> listID;
    DataCatalogKeyTable::collectEntryIDs( rawDoc.getRoot(), *table.findKeyTarget( "ItemDef" ), listID );
    SW_REQUIRE_EQUAL( size_t( 1 ), listID.size() );
    SW_EXPECT_EQUAL( string( "real" ), string( listID[0] ) );
}

/**
 * @brief [DataCatalogKeyTableTest] 구조체 칸 하나(`DataCatalogKeyStruct`)는 칸 이름의 원소로 적혀도 그 형식의 키 칸으로 본다 — 예전에는 원소 이름이 형식 이름이 아니라 놓쳤다
 */
SW_TEST_CASE( DataCatalogKeyTableTest, StructRowFindsSingleStructField )
{
    static constexpr DataCatalogKeyField kArrField[] = {
        { "LootDrop", "_item", "ItemDef" }
    };
    static constexpr DataCatalogKeyStruct kArrStruct[] = {
        {"LootComponent",  "_drop", "LootDrop"},
        {     "LootDrop", "_bonus", "LootDrop"}
    };
    const DataCatalogKeyTable table( DataCatalogKeyRows{ kArrItemTarget, kArrField, kArrStruct, {}, {} } );
    DataCatalogKeyCheck       check( table );
    SW_EXPECT_TRUE( check.isMentioned( "<LootComponent/>" ) );
    addDataText( check, R"(<ItemCatalog><Item id="coin"/></ItemCatalog>)", "game/data/test/items.xml" );
    addDataText( check, R"(<Scene><LootComponent><_drop _item="coin"><_bonus _item="gem"/></_drop></LootComponent></Scene>)", "game/maps/test/loot.scene.xml" );
    SW_EXPECT_LOG( "DataCatalogKey.UnknownEntry" );
    SW_EXPECT_FALSE( check.validate() ); // 구조체 안 구조체(`_bonus`)의 gem 하나만 없다
}

/**
 * @brief [DataCatalogKeyTableTest] 카탈로그 정의의 키 칸은 `DataCatalogKeyElement` 가 이은 원소에서 속성(목록은 쉼표 목록)으로 찾고, 항목 경로(`Honor/Action`)도 따라간다
 * @details 무기 → 탄처럼 카탈로그 사이의 참조다. 속성 이름은 칸 이름에서 `_` 를 뗀 것이다(`PROPERTY( Name )` 으로 바꾼 칸은 줄의 칸 이름이 이미 그 이름이다).
 */
SW_TEST_CASE( DataCatalogKeyTableTest, ElementRowFindsCatalogDefinitionKeys )
{
    static constexpr DataCatalogKeyTarget kArrTarget[] = {
        {  "ItemDef", "ItemCatalog",         "Item", "id"},
        {"ActionDef",     "Western", "Honor/Action", "id"}
    };
    static constexpr DataCatalogKeyField kArrField[] = {
        {"TurretDef",       "loot",   "ItemDef"},
        {"TurretDef", "_listSpare",   "ItemDef"},
        {"TurretDef",    "_action", "ActionDef"}
    };
    static constexpr DataCatalogKeyElement kArrElement[] = {
        { "TurretDef", "Turrets", "Turret" }
    };
    const DataCatalogKeyTable table( DataCatalogKeyRows{ kArrTarget, kArrField, {}, kArrElement, {} } );
    SW_EXPECT_EQUAL( string( "loot" ), DataCatalogKeyTable::findElementAttribute( *findKeyField( table.getRows(), "TurretDef", "loot" ) ) );
    SW_EXPECT_EQUAL( string( "listSpare" ), DataCatalogKeyTable::findElementAttribute( *findKeyField( table.getRows(), "TurretDef", "_listSpare" ) ) );
    DataCatalogKeyCheck check( table );
    addDataText( check, R"(<Turrets><Turret id="t" loot="coin" listSpare="coin, gone" action="help"/></Turrets>)", "game/data/test/turrets.xml" );
    addDataText( check, R"(<ItemCatalog><Item id="coin"/></ItemCatalog>)", "game/data/test/items.xml" );
    addDataText( check, R"(<Western><Honor><Action id="help"/></Honor></Western>)", "game/data/test/western.xml" );
    SW_EXPECT_LOG( "DataCatalogKey.UnknownEntry" );
    SW_EXPECT_FALSE( check.validate() ); // gone 하나만 없다
}

/**
 * @brief [DataCatalogKeyTableTest] 행동의 키 인자(`world.travel( world, entrance )` · `world.transition( transition )`)는 글에 차례로 · 이름으로 적었든, 행동을 적은 원소의 속성으로 적었든 대조한다. 포탈이 가리키는 전환 · 전환이 가리키는 월드도 같다
 * @details 원소 줄만 보면 퀘스트 · 대화 · 볼륨이 가리키는 없는 월드가 쿠킹을 지나고, 그 문을 밟아야 드러난다. 표는 구운 것을 쓴다 — 행동 줄이 생성기에서 나오는지도 함께 본다.
 */
SW_TEST_CASE( DataCatalogKeyTableTest, ActionArgumentsAreKeyUses )
{
    const DataCatalogKeyTable table = DataCatalogKeyTable::makeBuilt();
    constexpr const utf8*     kWorlds = R"(<Worlds><World id="mine" map="testproject/mine.scene.xml" entry="SceneSwitch"><Entrance name="gate" object="Gate"/></World><Transition id="to_mine" to="mine" entrance="gate"/></Worlds>)";
    DataCatalogKeyCheck       valid( table );
    addDataText( valid, kWorlds, "worlds" );
    addDataText( valid, R"xml(<Quest onStart="flag.set(open); world.travel(mine, gate)"/>)xml", "positional" );
    addDataText( valid, R"xml(<Quest onStart="World.Travel(entrance=gate, world=&quot;mine&quot;)"/>)xml", "named" );
    addDataText( valid, R"(<Tree><Action task="world.travel" world="mine"/><item>world.travel(mine)</item></Tree>)", "attribute" );
    addDataText( valid, R"(<Scene><TeleportTriggerComponent _transition="to_mine"/><item>world.transition(to_mine)</item></Scene>)", "transition" );
    addDataText( valid, R"xml(<Quest text="We use world.travel here, not world.travelled(nowhere)"/>)xml", "prose" );
    SW_EXPECT_TRUE( valid.isMentioned( R"xml(<Quest onStart="world.travel(mine)"/>)xml" ) );
    SW_EXPECT_FALSE( valid.isMentioned( R"xml(<QuestLine onStart="flag.set(open)"/>)xml" ) );
    SW_EXPECT_TRUE( valid.validate() );

    static constexpr const utf8* kArrBroken[] = {
        R"xml(<Quest onStart="world.travel(nowhere, gate)"/>)xml",
        R"xml(<Quest onStart="world.travel(mine, entrance=roof)"/>)xml",
        R"(<Action task="world.travel" world="nowhere"/>)",
        R"xml(<Quest onStart="world.transition(nowhere)"/>)xml",
        R"(<Scene><TeleportTriggerComponent _transition="nowhere"/></Scene>)",
        R"(<Worlds><Transition id="lost" to="nowhere"/></Worlds>)",
    };
    for ( const utf8* const pText : kArrBroken )
    {
        DataCatalogKeyCheck broken( table );
        addDataText( broken, kWorlds, "worlds" );
        addDataText( broken, pText, "broken" );
        SW_EXPECT_LOG( "DataCatalogKey.UnknownEntry" );
        SW_EXPECT_FALSE( broken.validate() );
    }
}

/**
 * @brief [DataCatalogKeyTableTest] 빌드가 구운 칸 · 구조체 · 물려받음 줄은 이 실행 파일에 올라온 리플렉션과 같다
 * @details 게이트를 두는 까닭: 쿠커는 대상마다 올리는 모듈이 달라 리플렉션 대신 구운 줄을 읽고, 줄은 파이썬이 선언의 글에서 만든다(`catalog_key_table.py`). 그 글 읽기가 리플렉션 파서와 다르게 읽으면
 *          쿠킹이 그 칸을 보지 않는다. 올라오지 않은 모듈의 줄은 보지 않는다.
 *          - `CatalogKey<Tag>` 칸마다 칸 줄이 있고 종류 이름이 같다. 줄마다 그 칸이 있다.
 *          - 키를 든 구조체가 칸 하나로 들면(원소 이름이 칸 이름) 구조체 줄이 있다.
 *          - 칸 줄의 주인은 쿠커가 원소 이름으로 찾을 수 있다 — 컴포넌트, 목록 원소 구조체, 구조체 줄의 형식, 행동의 칸 구조체, 또는 원소 줄이 이은 카탈로그 정의다. 펼친 구조체(`PROPERTY( Flatten )`)는 바깥 형식에 같은 칸이 있다.
 *          - 키를 든 형식을 물려받은 형식마다 물려받음 줄이 있다(쿠커는 가장 아래 형식인 원소 이름에서 이 줄로 바탕의 칸 줄을 따라간다).
 *          - 카탈로그 정의의 칸 줄 속성 이름은 `XMLFields::getAttributeName` 과 같다.
 *          타입 표는 잠근 채 다시 물을 수 없어(공유 잠금은 재귀가 아니다) 먼저 칸을 모으고 잠금 밖에서 본다.
 */
SW_TEST_CASE( DataCatalogKeyTableTest, FieldTableMatchesReflection )
{
    struct PropertyRecord
    {
        string _owner;
        string _outerName; ///< 주인을 안에 선언한 형식(없으면 이름공간)의 이름
        string _field;
        string _typeName;
        string _elementTypeName;
        string _tag;
        string _attribute;
        bool   _bContainer{ false };      // NOLINT(sw-bool-flag): 테스트 안의 집합체다
        bool   _bComponentOwner{ false }; // NOLINT(sw-bool-flag): 테스트 안의 집합체다
    };
    const DataCatalogKeyRows     rows = DataCatalogKeyTable::makeBuilt().getRows();
    const hashed_string          keyTypeName( CatalogKeyBase::kTypeName );
    vector<PropertyRecord>       listRecord;
    vector<pair<string, string>> listParent; // (형식, 부모 형식 이름 — 이름공간 뺌)
    TypeRegistry&                registry = engine::EngineScopeUtil::getSubsystem<TypeRegistry>();
    const auto                   findLeafName = []( string_view name ) -> string_view
    {
        const size_t colon = name.rfind( ':' );
        return colon == string_view::npos ? name : name.substr( colon + 1 );
    };
    registry.forEachType( [&]( const TypeInfo& type )
    {
        const string_view leafName  = findLeafName( type._parentFullyQualifiedName.view() );
        const string_view fullName  = type._fullyQualifiedName.view();
        const size_t      scopeEnd  = fullName.rfind( "::" );
        const string_view outerName = scopeEnd == string_view::npos ? string_view{} : findLeafName( fullName.substr( 0, scopeEnd ) );
        if ( leafName.empty() == false )
            listParent.emplace_back( string( type._name.view() ), string( leafName ) );
        for ( const PropertyInfo& prop : type._listProperty )
        {
            PropertyRecord record;
            record._owner           = string( type._name.view() );
            record._outerName       = string( outerName );
            record._field           = string( prop._name.view() );
            record._typeName        = string( prop._typeName.view() );
            record._elementTypeName = string( prop._container._elementTypeName.view() );
            record._tag             = prop._metadata->_catalogKeyTag;
            record._attribute       = XMLFields::getAttributeName( prop );
            record._bContainer      = prop._bIsContainer != SW_FALSE;
            const ISequenceContainerWrapper* const pSequence = prop.findFlatSequence();
            if ( pSequence != nullptr && pSequence->isOptional() ) // 선택 칸은 값 하나라 칸 이름의 원소로 적힌다
            {
                record._typeName   = record._elementTypeName;
                record._bContainer = false;
            }
            record._bComponentOwner = type._addComponent != nullptr;
            listRecord.push_back( std::move( record ) );
        }
    } );
    const auto isKey = [&keyTypeName]( const PropertyRecord& record )
    { return record._typeName == keyTypeName.view() || record._elementTypeName == keyTypeName.view(); };
    const auto findRecord = [&listRecord]( string_view owner, string_view field ) -> const PropertyRecord*
    {
        return VectorUtil::findIf( listRecord, [owner, field]( const PropertyRecord& record )
        { return record._owner == owner && record._field == field; } );
    };
    const auto isLoadedType = [&listRecord]( string_view owner )
    {
        return ContainerUtil::containsIf( listRecord, [owner]( const PropertyRecord& record )
        { return record._owner == owner; } );
    };
    // 키를 든 형식: 키 칸이 있거나 구조체 줄의 주인이다(구조체 안의 구조체).
    unordered_set<string> uniqueKeyHolder;
    unordered_set<string> uniqueComponent;
    unordered_set<string> uniqueSequenceElement;
    for ( const PropertyRecord& record : listRecord )
    {
        if ( isKey( record ) )
            uniqueKeyHolder.insert( record._owner );
        if ( record._bComponentOwner )
            uniqueComponent.insert( record._owner );
        if ( record._bContainer && record._elementTypeName.empty() == false )
            uniqueSequenceElement.insert( record._elementTypeName );
    }
    for ( const DataCatalogKeyStruct& row : rows._listStruct )
    {
        uniqueKeyHolder.insert( string( row._owner ) );
    }
    vector<string>                           listProblem;
    StringBuilder<constant::buffer::kMax512> problem;
    // 키를 든 형식을 물려받은 형식도 키를 든다(바탕의 바탕까지 — 더 늘지 않을 때까지 돈다).
    for ( bool bGrown = true; bGrown; )
    {
        bGrown = false;
        for ( const auto& [typeName, parentName] : listParent )
        {
            if ( ContainerUtil::contains( uniqueKeyHolder, parentName ) == false )
                continue;
            const DataCatalogKeyDerived* pRow = findKeyDerived( rows, typeName );
            if ( ContainerUtil::contains( uniqueKeyHolder, typeName ) == false )
            {
                uniqueKeyHolder.insert( typeName );
                bGrown = true;
            }
            else if ( pRow != nullptr )
            {
                continue;
            }
            if ( pRow == nullptr || pRow->_base != parentName )
            {
                problem.clear();
                problem.appendFormat( "%# derives from the key holder %# but has no derived row with that base - the cook would not see the inherited key fields", typeName, parentName );
                VectorUtil::addUnique( listProblem, problem.view() );
            }
        }
    }
    for ( const PropertyRecord& record : listRecord )
    {
        if ( isKey( record ) )
        {
            const DataCatalogKeyField* pRow = findKeyField( rows, record._owner, record._field );
            problem.clear();
            if ( pRow == nullptr )
                problem.appendFormat( "%#::%# has no field row", record._owner, record._field );
            else if ( pRow->_tag != record._tag )
                problem.appendFormat( "%#::%# is CatalogKey<%#> but its row says %#", record._owner, record._field, record._tag, pRow->_tag );
            if ( problem.size() > 0 )
                listProblem.push_back( problem.toString() );
            continue;
        }
        if ( record._bContainer == false && ContainerUtil::contains( uniqueKeyHolder, record._typeName ) )
        {
            const DataCatalogKeyStruct* pRow = findKeyStruct( rows, record._owner, record._field );
            problem.clear();
            if ( pRow == nullptr )
                problem.appendFormat( "%#::%# holds the key struct %# but has no struct row", record._owner, record._field, record._typeName );
            else if ( pRow->_type != record._typeName )
                problem.appendFormat( "%#::%# is %# but its struct row says %#", record._owner, record._field, record._typeName, pRow->_type );
            if ( problem.size() > 0 )
                listProblem.push_back( problem.toString() );
        }
    }
    for ( const DataCatalogKeyField& row : rows._listField )
    {
        if ( isLoadedType( row._owner ) == false )
            continue; // 이 실행 파일에 올라오지 않은 모듈
        const PropertyRecord* pRecord = findRecord( row._owner, row._field );
        if ( pRecord == nullptr || isKey( *pRecord ) == false )
        {
            problem.clear();
            problem.appendFormat( "%#::%# row names no CatalogKey field", row._owner, row._field );
            listProblem.push_back( problem.toString() );
            continue;
        }
        const bool                   bStructType = ContainerUtil::containsIf( rows._listStruct, [&row]( const DataCatalogKeyStruct& structRow )
        { return structRow._type == row._owner; } );
        const DataCatalogKeyElement* pElement    = findKeyElement( rows, row._owner );
        const bool                   bActionType = ContainerUtil::containsIf( rows._listAction, [&row]( const DataCatalogKeyAction& actionRow )
        { return actionRow._type == row._owner; } );
        const bool                   bKnownOwner = ContainerUtil::contains( uniqueComponent, row._owner ) || ContainerUtil::contains( uniqueSequenceElement, row._owner ) || bStructType || bActionType || pElement != nullptr;
        const bool                   bFlattened  = findRecord( pRecord->_outerName, row._field ) != nullptr; // 바깥 형식의 줄이 데이터를 찾는다
        if ( bKnownOwner == false && bFlattened == false )
        {
            problem.clear();
            problem.appendFormat( "%# (field %#) is not a component, a list element, a struct row type, an action row type or an element row type - the cook cannot find it", row._owner, row._field );
            listProblem.push_back( problem.toString() );
        }
        if ( pElement != nullptr && DataCatalogKeyTable::findElementAttribute( row ) != pRecord->_attribute )
        {
            problem.clear();
            problem.appendFormat( "%#::%# is written as '%#' in the catalog but the row reads '%#'", row._owner, row._field, pRecord->_attribute,
                                  DataCatalogKeyTable::findElementAttribute( row ) );
            listProblem.push_back( problem.toString() );
        }
    }
    for ( const DataCatalogKeyDerived& row : rows._listDerived )
    {
        const bool bMatches = ContainerUtil::containsIf( listParent, [&row]( const pair<string, string>& parent )
        { return parent.first == row._type && parent.second == row._base; } );
        if ( isLoadedType( row._type ) && bMatches == false )
        {
            problem.clear();
            problem.appendFormat( "the derived row %# : %# does not match the reflected base type", row._type, row._base );
            listProblem.push_back( problem.toString() );
        }
    }
    for ( const DataCatalogKeyStruct& row : rows._listStruct )
    {
        if ( isLoadedType( row._owner ) == false )
            continue;
        const PropertyRecord* pRecord         = findRecord( row._owner, row._field );
        const bool            bNoScalarRecord = pRecord == nullptr || pRecord->_bContainer;
        if ( bNoScalarRecord || pRecord->_typeName != row._type )
        {
            problem.clear();
            problem.appendFormat( "%#::%# struct row names no %# field", row._owner, row._field, row._type );
            listProblem.push_back( problem.toString() );
        }
    }
    for ( const string& problem : listProblem )
    {
        SW_LOG_ERROR_ID( "DataCatalogKeyTableTest.FieldRowMismatch", "%# (CatalogKeyTable.gen.h)", problem );
    }
    SW_EXPECT_TRUE( listProblem.empty() );
}

SW_TEST_FILE_END()
