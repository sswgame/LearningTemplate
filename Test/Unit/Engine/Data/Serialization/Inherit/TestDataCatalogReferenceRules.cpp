// DataCatalogReferencesTest — 카탈로그 참조 규칙 표: 목록 · 자식 원소 경로 · 선택 참조 · 빈 값, 표 오류, 엔진 팩의 실제 표가 읽히는 것,
#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Inherit/DataCatalogReferenceRules.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/Pack/AssetCookRootTestAccess.h"
#include "Unit/Engine/Data/Serialization/Inherit/DataCatalogReferenceRulesTestAccess.h"

SW_TEST_FILE_BEGIN( TestDataCatalogReferenceRules )

using namespace sw;

namespace
{
    constexpr const utf8* kTestTable = R"(<DataCatalogReferenceTable>
  <Catalog root="TestCatalog">
    <Reference owner="Room" attribute="ghosts" target="Ghost"/>
    <Reference owner="Class/Learn" attribute="spell" target="Spell"/>
    <Reference owner="Site/Garrison" attribute="unitID" target="Ghost"/>
    <Reference owner="Hint" attribute="topic" target="Spell" optional="true"/>
    <Unique owner="Spell" attribute="id"/>
  </Catalog>
</DataCatalogReferenceTable>)";

    /** @brief 표 규칙으로 글 @p xmlText 를 봅니다. */
    bool validateText( const DataCatalogReferenceRules& rules, string_view xmlText )
    {
        XMLDocument doc;
        SW_EXPECT_TRUE( doc.parse( xmlText, "test" ) );
        ValidationContext issues( "test" );
        const bool        bValid = rules.validateDocument( doc.getRoot(), issues );
        (void)issues.report();
        return bValid;
    }
} // namespace

/** @brief [DataCatalogReferencesTest] 목록 · 자식 원소 값을 따라가 모두 있으면 통과하고, 뒤에 적힌 대상도 찾는다. 빈 값은 적지 않은 것이다 */
SW_TEST_CASE( DataCatalogReferencesTest, CleanReferencesPass )
{
    DataCatalogReferenceRules rules;
    SW_REQUIRE_TRUE( DataCatalogReferenceRulesTestAccess::loadFromDetachedText( rules, kTestTable, "table" ) );
    SW_EXPECT_EQUAL( size_t( 5 ), DataCatalogReferenceRulesTestAccess::getRules( rules ).size() );
    SW_EXPECT_TRUE( DataCatalogReferenceRulesTestAccess::hasRulesFor( rules, "TestCatalog" ) );
    SW_EXPECT_FALSE( DataCatalogReferenceRulesTestAccess::hasRulesFor( rules, "OtherCatalog" ) );
    SW_EXPECT_TRUE( validateText( rules, R"(<TestCatalog>
  <Room id="r" ghosts="a, b;c"/>
  <Room id="empty" ghosts=""/>
  <Class id="hero"><Learn spell="fire"/><Learn spell="ice"/></Class>
  <Site id="s"><Garrison unitID="a" count="2"/><Garrison unitID="b" count="1"/></Site>
  <Ghost id="a"/><Ghost id="b"/><Ghost id="c"/>
  <Spell id="fire"/><Spell id="ice"/>
</TestCatalog>)" ) );
    SW_EXPECT_TRUE( validateText( rules, R"(<OtherCatalog><Room ghosts="nobody"/></OtherCatalog>)" ) ); // 규칙이 없는 루트
}

/** @brief [DataCatalogReferencesTest] 깨진 필수 참조는 목록 · 자식 경로 어디에 있든 하나마다 알리고 false 다 */
SW_TEST_CASE( DataCatalogReferencesTest, BrokenRequiredReferencesFail )
{
    DataCatalogReferenceRules rules;
    SW_REQUIRE_TRUE( DataCatalogReferenceRulesTestAccess::loadFromDetachedText( rules, kTestTable, "table" ) );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_FALSE( validateText( rules, R"(<TestCatalog>
  <Room id="r" ghosts="a,nobody"/>
  <Class id="hero"><Learn spell="nope"/></Class>
  <Site id="s"><Garrison unitID="phantom" count="3"/></Site>
  <Ghost id="a"/>
</TestCatalog>)" ) );
}

/** @brief [DataCatalogReferencesTest] 선택 참조는 깨져도 경고만 하고 통과한다 */
SW_TEST_CASE( DataCatalogReferencesTest, BrokenOptionalReferenceOnlyWarns )
{
    DataCatalogReferenceRules rules;
    SW_REQUIRE_TRUE( DataCatalogReferenceRulesTestAccess::loadFromDetachedText( rules, kTestTable, "table" ) );
    SW_EXPECT_LOG( "XMLCatalog.UnknownOptionalReference" );
    SW_EXPECT_TRUE( validateText( rules, R"(<TestCatalog><Hint id="h" topic="elsewhere"/></TestCatalog>)" ) );
}

/** @brief [DataCatalogReferencesTest] 표의 줄이 칸을 빠뜨리거나 모르는 속성 · 원소를 적으면 표 전체가 오류다(반만 검사하지 않는다) */
SW_TEST_CASE( DataCatalogReferencesTest, BrokenTableIsRejected )
{
    SW_EXPECT_LOG( "DataCatalogReferences.RuleInvalid" );
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    DataCatalogReferenceRules rules;
    SW_EXPECT_FALSE( DataCatalogReferenceRulesTestAccess::loadFromDetachedText( rules, R"(<DataCatalogReferenceTable><Catalog root="A"><Reference owner="X" target="Y"/></Catalog></DataCatalogReferenceTable>)", "table" ) );
    SW_EXPECT_TRUE( DataCatalogReferenceRulesTestAccess::getRules( rules ).empty() );
    SW_EXPECT_FALSE( DataCatalogReferenceRulesTestAccess::loadFromDetachedText( rules, R"(<DataCatalogReferenceTable><Catalog root="A"><Reference owner="X" attribute="a" target="Y" typo="1"/></Catalog></DataCatalogReferenceTable>)", "table" ) );
    SW_EXPECT_FALSE( DataCatalogReferenceRulesTestAccess::loadFromDetachedText( rules, R"(<DataCatalogReferenceTable><Row/></DataCatalogReferenceTable>)", "table" ) );
}

/** @brief [DataCatalogReferencesTest] 엔진 팩의 실제 표가 읽히고 엔진 팩에 담긴다(쿠커 · 배포 런타임이 같은 표를 본다) */
SW_TEST_CASE( DataCatalogReferencesTest, ShippedTableLoads )
{
    SW_EXPECT_TRUE( AssetCookRootTestAccess::hasRoot( DataCatalogReferenceRules::kTableAssetID ) );
    const shared_ptr<const DataCatalogReferenceRules> pRules = DataCatalogReferenceRules::load();
    SW_REQUIRE_TRUE( pRules != nullptr );
    const DataCatalogReferenceRules& rules = *pRules;
    SW_EXPECT_TRUE( DataCatalogReferenceRulesTestAccess::hasRulesFor( rules, "JRPGCatalog" ) );
    SW_EXPECT_TRUE( DataCatalogReferenceRulesTestAccess::hasRulesFor( rules, "ConquestCatalog" ) );
    SW_EXPECT_TRUE( rules.isCookedRoot( "QuestCatalog" ) );
    SW_EXPECT_FALSE( rules.isCookedRoot( "Scene" ) ); // 카탈로그 프레임의 루트가 아니다
}

/**
 * @brief [DataCatalogReferencesTest] 표 글이 그대로면 `load` 는 푼 표 한 벌을 나눠 준다 — 부를 때마다 표를 다시 풀거나 통째로 베끼지 않는다
 * @details 변이: 캐시 서브시스템이 칸에 담지 않거나 담은 표를 사본으로 돌려주면 두 포인터가 달라 진다. 단위 테스트 호스트는 엔진 서브시스템을 세우므로 칸이 있다.
 */
SW_TEST_CASE( DataCatalogReferencesTest, LoadSharesTheParsedTable )
{
    const shared_ptr<const DataCatalogReferenceRules> pFirst = DataCatalogReferenceRules::load();
    SW_REQUIRE_TRUE( pFirst != nullptr );
    const shared_ptr<const DataCatalogReferenceRules> pSecond = DataCatalogReferenceRules::load();
    SW_EXPECT_TRUE( pSecond == pFirst );
}

/** @brief [DataCatalogReferencesTest] 겹침 줄(`<Unique>`)은 한 파일 안의 같은 값을 하나마다 알리고 false 다. 다른 원소 종류의 같은 값은 겹침이 아니다 */
SW_TEST_CASE( DataCatalogReferencesTest, UniqueRowRejectsDuplicates )
{
    DataCatalogReferenceRules rules;
    SW_REQUIRE_TRUE( DataCatalogReferenceRulesTestAccess::loadFromDetachedText( rules, kTestTable, "table" ) );
    SW_EXPECT_TRUE( validateText( rules, R"(<TestCatalog><Spell id="fire"/><Ghost id="fire"/></TestCatalog>)" ) );
    SW_EXPECT_LOG( "XMLCatalog.DuplicateID" );
    SW_EXPECT_FALSE( validateText( rules, R"(<TestCatalog><Spell id="fire"/><Spell id="fire"/></TestCatalog>)" ) );
    SW_EXPECT_LOG( "DataCatalogReferences.RuleInvalid" );
    DataCatalogReferenceRules broken;
    SW_EXPECT_FALSE( DataCatalogReferenceRulesTestAccess::loadFromDetachedText( broken, R"(<DataCatalogReferenceTable><Catalog root="A"><Unique owner="X" attribute="id" target="Y"/></Catalog></DataCatalogReferenceTable>)", "table" ) );
}

/** @brief [DataCatalogReferencesTest] 항목 안 참조(`inEntry`)는 같은 항목의 자식에서만 찾는다 — 다른 항목에 같은 id 가 있어도 통과하지 않는다 */
SW_TEST_CASE( DataCatalogReferencesTest, InEntryReferencesStayInTheEntry )
{
    DataCatalogReferenceRules rules;
    SW_REQUIRE_TRUE( DataCatalogReferenceRulesTestAccess::loadFromDetachedText( rules, R"(<DataCatalogReferenceTable><Catalog root="Quests">
  <Reference owner="Quest/Stage" attribute="next" target="Stage" inEntry="true"/>
</Catalog></DataCatalogReferenceTable>)",
                                                                                "table" ) );
    SW_EXPECT_TRUE( validateText( rules, R"(<Quests><Quest id="q"><Stage id="a" next="b"/><Stage id="b"/></Quest></Quests>)" ) );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_FALSE( validateText( rules, R"(<Quests><Quest id="q"><Stage id="a" next="b"/></Quest><Quest id="r"><Stage id="b"/></Quest></Quests>)" ) );
}

/** @brief [DataCatalogReferencesTest] 적 패턴 줄은 루트를 가리지 않는다 — 표에 이름이 없는 새 카탈로그의 `<Pattern>` 도 실제 표가 보고, 쿠커의 앞검사도 그 글을 고른다 */
SW_TEST_CASE( DataCatalogReferencesTest, PatternRowsCoverEveryRoot )
{
    const shared_ptr<const DataCatalogReferenceRules> pRules = DataCatalogReferenceRules::load();
    SW_REQUIRE_TRUE( pRules != nullptr );
    constexpr const utf8* kBroken = R"(<NotInTheTable><Pattern id="p" start="gone"><State id="a" next="b"/></Pattern><Pattern id="q" start="b"><State id="b"/></Pattern></NotInTheTable>)";
    SW_EXPECT_TRUE( validateText( *pRules, R"(<NotInTheTable><Pattern id="p" start="a"><State id="a" next="b"/><State id="b"/><Phase start="b"/></Pattern></NotInTheTable>)" ) );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_FALSE( validateText( *pRules, kBroken ) );
}

/** @brief [DataCatalogReferencesTest] 덮어쓰기 층의 행은 원본의 행을 가리키고 부모로 삼을 수 있다 — 층만 보면 깨진 참조이고, 원본과 합친 문서(`AssetComposer::mergeLayer`)에서 본다 */
SW_TEST_CASE( DataCatalogReferencesTest, LayerRowsReferToTheBaseRows )
{
    DataCatalogReferenceRules rules;
    SW_REQUIRE_TRUE( DataCatalogReferenceRulesTestAccess::loadFromDetachedText( rules, R"(<DataCatalogReferenceTable><Catalog root="ItemCatalog">
  <Reference owner="Item" attribute="upgrade" target="Item"/>
</Catalog></DataCatalogReferenceTable>)",
                                                                                "table" ) );
    constexpr const utf8* kBase  = R"(<ItemCatalog><Item id="a" name="n" category="C"/></ItemCatalog>)";
    constexpr const utf8* kLayer = R"(<ItemCatalog _base="items.xml"><Item id="b" _base="a" upgrade="a"/></ItemCatalog>)";
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_FALSE( validateText( rules, kLayer ) );

    string mergedText{ kBase };
    SW_REQUIRE_TRUE( AssetComposer::mergeLayer( kLayer, "layers/x/items.xml", AssetComposeContext::forDocument(), "items.xml", mergedText ) );
    SW_EXPECT_TRUE( validateText( rules, mergedText ) );
    XMLDocument merged;
    SW_REQUIRE_TRUE( merged.parse( mergedText ) );
    const XMLNode added = merged.getRoot().findChild( "Item" ).findNextSibling( "Item" );
    SW_EXPECT_EQUAL( string( "C" ), string( added.getAttributeText( "category" ) ) );

    // 원본에도 층에도 없는 id 는 합쳐도 깨진 참조다.
    string brokenText{ kBase };
    SW_REQUIRE_TRUE( AssetComposer::mergeLayer( R"(<ItemCatalog _base="items.xml"><Item id="b" upgrade="nobody"/></ItemCatalog>)", "layer", AssetComposeContext::forDocument(), "items.xml", brokenText ) );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_FALSE( validateText( rules, brokenText ) );

    // 층은 루트 `_base` 에 덮는 에셋을 적는다. 빠졌거나 다른 에셋을 적으면 읽기 오류다(같은 경로를 부모로 끼우지 않는다).
    SW_EXPECT_LOG( "AssetLayer.NoBase" );
    SW_EXPECT_FALSE( AssetComposer::mergeLayer( R"(<ItemCatalog><Item id="c"/></ItemCatalog>)", "layer", AssetComposeContext::forDocument(), "items.xml", mergedText ) );
    SW_EXPECT_LOG( "AssetLayer.BaseMismatch" );
    SW_EXPECT_FALSE( AssetComposer::mergeLayer( R"(<ItemCatalog _base="other.xml"><Item id="c"/></ItemCatalog>)", "layer", AssetComposeContext::forDocument(), "items.xml", mergedText ) );
}

/** @brief [DataCatalogReferencesTest] 지운 항목의 id(`absent`)는 이 파일에 없어야 한다 — 아직 있으면 하나마다 알리고 false 다. `optional` 과 함께 적으면 표 오류다 */
SW_TEST_CASE( DataCatalogReferencesTest, AbsentReferencesMustNameRemovedEntries )
{
    DataCatalogReferenceRules rules;
    SW_REQUIRE_TRUE( DataCatalogReferenceRulesTestAccess::loadFromDetachedText( rules, R"(<DataCatalogReferenceTable><Catalog root="Parts">
  <Reference owner="Part" attribute="replaces" target="Part" absent="true"/>
</Catalog></DataCatalogReferenceTable>)",
                                                                                "table" ) );
    SW_EXPECT_TRUE( validateText( rules, R"(<Parts><Part id="bed" replaces="cot"/><Part id="wall"/></Parts>)" ) );
    SW_EXPECT_LOG( "XMLCatalog.RemovedIDStillPresent" );
    SW_EXPECT_FALSE( validateText( rules, R"(<Parts><Part id="bed" replaces="cot"/><Part id="cot"/></Parts>)" ) );
    SW_EXPECT_LOG( "DataCatalogReferences.RuleInvalid" );
    DataCatalogReferenceRules broken;
    SW_EXPECT_FALSE( DataCatalogReferenceRulesTestAccess::loadFromDetachedText( broken, R"(<DataCatalogReferenceTable><Catalog root="A"><Reference owner="X" attribute="a" target="Y" absent="true" optional="true"/></Catalog></DataCatalogReferenceTable>)",
                                                                                "table" ) );
}

/** @brief [DataCatalogReferencesTest] 카탈로그 키 줄은 데이터 표가 받지 않는다 — C++ 선언이 말하는 사실을 두 번 적지 못한다. 팩에 담는 루트는 한 번만 적는다 */
SW_TEST_CASE( DataCatalogReferencesTest, KeyRowsAreNotWrittenInTheTable )
{
    DataCatalogReferenceRules rules;
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_FALSE( DataCatalogReferenceRulesTestAccess::loadFromDetachedText( rules, R"(<DataCatalogReferenceTable><Field owner="A" field="_b" tag="ItemDef"/></DataCatalogReferenceTable>)", "table" ) );
    SW_EXPECT_LOG( "DataCatalogReferences.RuleInvalid" );
    SW_EXPECT_FALSE( DataCatalogReferenceRulesTestAccess::loadFromDetachedText( rules, R"(<DataCatalogReferenceTable><Cooked root="TestRoot"/><Cooked root="TestRoot"/></DataCatalogReferenceTable>)", "table" ) );
}

SW_TEST_FILE_END()
