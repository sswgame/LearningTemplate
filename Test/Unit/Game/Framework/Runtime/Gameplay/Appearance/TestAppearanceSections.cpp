#include "pch.h"

#include "Core/String/fixed_string.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearancePartDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceRuleCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSlotRequest.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CharacterAppearanceCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CustomizationSchemaDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/ItemVisualCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/ResolvedAppearance.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Appearance/AppearanceTestSlot.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabaseTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Appearance/ItemVisualTestCatalog.h"
#include "Unit/Foundation/Reflection/ValidationContextTestAccess.h"

SW_TEST_FILE_BEGIN( TestAppearanceSections )

using namespace sw;

namespace
{
    struct AppearanceSectionsTestUtil
    {
        static constexpr const utf8* kSlotsXML = R"(<SlotCatalog><Slot name="Head"/><Slot name="Torso"/><Slot name="Shoulder"/></SlotCatalog>)";

        // 구간이 둘인 옷: 메시 변형(피해 단계가 고른다)과 머티리얼 변형(꾸미기가 고른다)이 구간 하나씩 바꾸고, 변형 · 피해 단계가 구간 하나에 값을 건다.
        static constexpr const utf8* kVisualsXML = R"(<ItemVisualCatalog>
            <ItemVisual id="body"><Part name="Body" type="Skinned" mesh="body.mesh" material="body.material"/></ItemVisual>
            <ItemVisual id="suit" customization="Suit">
              <Part name="Suit" type="Skinned" mesh="suit.mesh">
                <Section name="cloth" material="cloth.material"/>
                <Section name="trim" material="trim.material"/>
                <Variant name="Worn"><Section name="trim" material="trim_worn.material"/><Material section="cloth" name="_dirt" value="0.5"/></Variant>
                <MaterialVariant name="Gold" material="gold.material"><Section name="trim" material="trim_gold.material"/></MaterialVariant>
              </Part>
              <DamageStage name="Hit" threshold="0.5"><Variant part="Suit" name="Worn"/><Material part="Suit" section="trim" name="_scorch" value="1"/></DamageStage>
            </ItemVisual>
            <ItemVisual id="pauldron"><Part name="Plate" type="Skinned" deforms="false" mesh="plate.mesh" socket="Shoulder"/></ItemVisual>
            <ItemVisual id="paper"><Part name="Cap" type="Sprite" sprite="cap.sprite.xml" socket="Head" layer="3"/></ItemVisual>
        </ItemVisualCatalog>)";

        static constexpr const utf8* kSchemaXML = R"(<CustomizationSchemaCatalog><Schema id="Suit">
            <Choice name="Finish" default="Plain"><Option name="Plain"/><Option name="Gold" materialVariant="Gold"/></Choice>
        </Schema></CustomizationSchemaCatalog>)";

        static void load( AppearanceDatabase& database, const utf8* pXML ) { SW_REQUIRE_TRUE( database.loadSectionFromDetachedText( pXML, "test" ) ); }

        static void loadAll( AppearanceDatabase& database )
        {
            load( database, kSlotsXML );
            load( database, kVisualsXML );
            load( database, kSchemaXML );
            bindNoItems( database );
        }

        // 해석은 아이템 카탈로그를 빌려 읽는다(`finishLoad`). 이 테스트는 아이템 없이 외형만 읽으므로 빈 표를 묶고, 검증 결과는 보지 않는다.
        static void bindNoItems( AppearanceDatabase& database )
        {
            static const ItemCatalog kNoItems;
            (void)AppearanceDatabaseTestAccess::finishLoad( database, kNoItems );
        }

        static hashed_string findSectionMaterial( const ResolvedPart& part, const utf8* pSection )
        {
            for ( const AppearanceSectionDef& section : part._listSection )
            {
                if ( section._name == hashed_string( pSection ) )
                    return section._material.getKey();
            }
            return hashed_string{};
        }
    };
} // namespace

/** @brief [AppearanceSectionsTest] 메시 변형(피해 단계)과 머티리얼 변형(꾸미기)이 이름이 같은 구간의 머티리얼만 바꾸고, 변형 · 피해 단계의 값은 구간을 단 채로 나온다 */
SW_TEST_CASE( AppearanceSectionsTest, VariantsChangeNamedSections )
{
    using Util = AppearanceSectionsTestUtil;
    AppearanceDatabase database;
    Util::loadAll( database );
    ExpandedAppearance spec;
    spec._bodyVisual            = hashed_string( "body" );
    AppearanceSlotRequest& suit = test::AppearanceTestSlot::equip( spec, "Torso", "suit" );
    suit._damage                = 0.5f;
    ResolvedAppearance resolved;
    ResolvedAppearance::resolve( database, spec, resolved );

    const ResolvedPart* pSuit = resolved.findPart( hashed_string( "Torso" ), hashed_string( "Suit" ) );
    SW_REQUIRE_NOT_NULL( pSuit );
    SW_EXPECT_TRUE( Util::findSectionMaterial( *pSuit, "cloth" ) == hashed_string( "cloth.material" ) ); // 변형이 적지 않은 구간은 그대로다
    SW_EXPECT_TRUE( Util::findSectionMaterial( *pSuit, "trim" ) == hashed_string( "trim_worn.material" ) );
    SW_REQUIRE_EQUAL( resolved._listMaterialValue.size(), size_t{ 2 } );
    SW_EXPECT_TRUE( resolved._listMaterialValue[0]._name == hashed_string( "_dirt" ) ); // 변형의 값이 먼저, 피해 단계의 값이 뒤다
    SW_EXPECT_TRUE( resolved._listMaterialValue[0]._section == hashed_string( "cloth" ) );
    SW_EXPECT_TRUE( resolved._listMaterialValue[0]._part == hashed_string( "Suit" ) );
    SW_EXPECT_TRUE( resolved._listMaterialValue[0]._owner == hashed_string( "Torso" ) );
    SW_EXPECT_TRUE( resolved._listMaterialValue[1]._section == hashed_string( "trim" ) );
    const uint64 wornHash = resolved._meshHash;

    // 머티리얼 변형은 메시 변형 위에 걸린다: 부품 머티리얼이 모든 구간을 바꾸고, 그 위에 구간 하나를 덮는다.
    spec.findSlot( hashed_string( "Torso" ) )->_customization.setOption( hashed_string( "Finish" ), hashed_string( "Gold" ) );
    ResolvedAppearance::resolve( database, spec, resolved );
    pSuit = resolved.findPart( hashed_string( "Torso" ), hashed_string( "Suit" ) );
    SW_REQUIRE_NOT_NULL( pSuit );
    SW_EXPECT_TRUE( Util::findSectionMaterial( *pSuit, "cloth" ) == hashed_string( "gold.material" ) );
    SW_EXPECT_TRUE( Util::findSectionMaterial( *pSuit, "trim" ) == hashed_string( "trim_gold.material" ) );
    SW_EXPECT_TRUE( pSuit->_material.empty() );          // 구간이 있는 부품은 부품 머티리얼을 쓰지 않는다
    SW_EXPECT_NOT_EQUAL( resolved._meshHash, wornHash ); // 구간 머티리얼이 병합 캐시 키(메시 해시)에 든다
}

/** @brief [AppearanceSectionsTest] 규칙의 머티리얼 교체는 넓은 것(주인 전체)을 먼저, 구간 하나를 뒤에 덮고, 규칙의 머티리얼 값은 구간을 단다 */
SW_TEST_CASE( AppearanceSectionsTest, RulesSwapSectionsNarrowestLast )
{
    using Util = AppearanceSectionsTestUtil;
    AppearanceDatabase database;
    Util::loadAll( database );
    // 좁은 규칙을 먼저 적어도 넓은 규칙이 덮지 않는다. 대상이 달라 같은 우선순위끼리 충돌이 아니다.
    Util::load( database, R"(<AppearanceRuleCatalog>
        <Rule id="Trim" priority="1"><When occupied="Torso"/><SwapMaterial target="Torso" part="Suit" section="trim" material="trim_rule.material"/></Rule>
        <Rule id="All" priority="1"><When occupied="Torso"/><SwapMaterial target="Torso" material="all.material"/></Rule>
        <Rule id="Glow" priority="1"><When occupied="Torso"/><MaterialValue target="Torso" part="Suit" section="cloth" name="_glow" value="1 0.5 0 1"/></Rule>
    </AppearanceRuleCatalog>)" );
    ExpandedAppearance spec;
    spec._bodyVisual = hashed_string( "body" );
    (void)test::AppearanceTestSlot::equip( spec, "Torso", "suit" );
    ResolvedAppearance resolved;
    ResolvedAppearance::resolve( database, spec, resolved );

    const ResolvedPart* pSuit = resolved.findPart( hashed_string( "Torso" ), hashed_string( "Suit" ) );
    SW_REQUIRE_NOT_NULL( pSuit );
    SW_EXPECT_TRUE( Util::findSectionMaterial( *pSuit, "cloth" ) == hashed_string( "all.material" ) );
    SW_EXPECT_TRUE( Util::findSectionMaterial( *pSuit, "trim" ) == hashed_string( "trim_rule.material" ) );
    SW_REQUIRE_EQUAL( resolved._listMaterialValue.size(), size_t{ 1 } );
    SW_EXPECT_TRUE( resolved._listMaterialValue[0]._section == hashed_string( "cloth" ) );
    SW_EXPECT_NEAR( resolved._listMaterialValue[0]._value._y, 0.5f, 1.0e-6f );
}

/** @brief [AppearanceSectionsTest] 휘지 않는 스킨드 조각과 스프라이트는 소켓에 붙는 부품이고 병합 메시 해시에 들지 않으며, 스프라이트는 그리기 순서를 가진다 */
SW_TEST_CASE( AppearanceSectionsTest, RigidAndSpritePartsAreSocketBound )
{
    using Util = AppearanceSectionsTestUtil;
    AppearanceDatabase database;
    Util::loadAll( database );
    ExpandedAppearance spec;
    spec._bodyVisual = hashed_string( "body" );
    ResolvedAppearance bare;
    ResolvedAppearance::resolve( database, spec, bare );

    (void)test::AppearanceTestSlot::equip( spec, "Shoulder", "pauldron" );
    (void)test::AppearanceTestSlot::equip( spec, "Head", "paper" );
    ResolvedAppearance resolved;
    ResolvedAppearance::resolve( database, spec, resolved );
    const ResolvedPart* pPlate = resolved.findPart( hashed_string( "Shoulder" ), hashed_string( "Plate" ) );
    const ResolvedPart* pCap   = resolved.findPart( hashed_string( "Head" ), hashed_string( "Cap" ) );
    SW_REQUIRE_NOT_NULL( pPlate );
    SW_REQUIRE_NOT_NULL( pCap );
    SW_EXPECT_FALSE( pPlate->isSkinnedFollower() );
    SW_EXPECT_TRUE( pPlate->isSocketBound() );
    SW_EXPECT_TRUE( pCap->isSocketBound() );
    SW_EXPECT_EQUAL( pCap->_layer, 3 );
    SW_EXPECT_TRUE( resolved._listPart[0].isSkinnedFollower() ); // 몸
    SW_EXPECT_EQUAL( resolved._meshHash, bare._meshHash );
    SW_EXPECT_NOT_EQUAL( resolved._hash, bare._hash );
}

/** @brief [AppearanceSectionsTest] 읽지 못할 칸은 로드 오류다: 휘는 스프라이트, 소켓 없는 단단한 조각, 스프라이트가 아닌 부품의 layer, 부품에 없는 구간을 짚는 변형 */
SW_TEST_CASE( AppearanceSectionsTest, UnreadablePropertiesFailToLoad )
{
    ItemVisualCatalog catalog;
    ValidationContext context;
    // 지는 읽기다 — 오류는 context 에 있고 아래가 그 글을 본다
    (void)test::ItemVisualTestCatalog::load( R"(<ItemVisualCatalog>
        <ItemVisual id="a"><Part name="Cap" type="Sprite" sprite="cap.sprite.xml" socket="Head" deforms="true"/></ItemVisual>
        <ItemVisual id="b"><Part name="Plate" type="Skinned" mesh="plate.mesh" deforms="false"/></ItemVisual>
        <ItemVisual id="c"><Part name="Gun" type="SocketPrefab" prefab="gun.prefab" socket="Grip" layer="1"/></ItemVisual>
        <ItemVisual id="d"><Part name="Suit" type="Skinned" mesh="suit.mesh"><Section name="cloth" material="cloth.material"/><Variant name="V"><Section name="trim" material="trim.material"/></Variant></Part></ItemVisual>
    </ItemVisualCatalog>)",
                                             catalog, context );
    SW_EXPECT_EQUAL( ValidationContextTestAccess::countWithLogID( context, "Appearance.PartDeformsInvalid" ), uint32{ 1 } );
    SW_EXPECT_EQUAL( ValidationContextTestAccess::countWithLogID( context, "Appearance.PartSocketMissing" ), uint32{ 1 } );
    SW_EXPECT_EQUAL( ValidationContextTestAccess::countWithLogID( context, "Appearance.PartAttributeNotAllowed" ), uint32{ 1 } );
    SW_EXPECT_EQUAL( ValidationContextTestAccess::countWithLogID( context, "Appearance.SectionUnknown" ), uint32{ 1 } );
}

/**
 * @brief [AppearanceSectionsTest] 원소마다 받는 칸은 그 원소의 칸 구조체에서 나온다: 규칙 동작 · 꾸미기 매개변수는 다른 원소의 칸을 모르는 칸으로 거절하고,
 *        부품 · 변형은 종류가 쓰지 않는 에셋 칸을 거절한다. 맞게 적은 원소는 오류가 없어야 한다(칸을 개명하면 맞게 적은 줄이 모르는 칸이 되어 수가 바뀐다).
 */
SW_TEST_CASE( AppearanceSectionsTest, ElementAttributesComeFromTheirParams )
{
    {
        XMLDocument document;
        SW_REQUIRE_TRUE( document.parse( R"(<AppearanceRuleCatalog>
            <Rule id="Ok"><When occupied="Torso"/>
              <Hide target="Hair" part="Bangs"/><Hide itemTag="Helmet"/><Hide region="Scalp"/>
              <Variant target="Torso" name="Short"/>
              <SwapMesh target="Torso" part="Suit" mesh="suit_alt.mesh"/>
              <SwapMaterial target="Torso" part="Suit" section="trim" material="trim.material"/>
              <Morph target="Torso" name="Slim" weight="0.5"/>
              <OverrideSocket name="Hip" parent="Pelvis" offset="0 0.1 0"/>
              <MaterialValue target="Torso" part="Suit" section="cloth" name="_glow" value="1"/>
            </Rule>
            <Rule id="Wrong"><When occupied="Head"/><Hide target="Hair" mesh="suit_alt.mesh"/><Variant target="Head" name="Short" weight="1"/></Rule>
        </AppearanceRuleCatalog>)" ) );
        AppearanceRuleCatalog rules;
        ValidationContext     context;
        (void)rules.load( document.getRoot( "AppearanceRuleCatalog" ), context, XMLSourceText{ "test", document.getSourceText() } ); // 오류는 모두 context 에 있다 — 아래가 그 글을 본다
        SW_EXPECT_EQUAL( ValidationContextTestAccess::countWithLogID( context, "XMLFields.UnknownField" ), uint32{ 2 } );
        // 동작 칸 오류는 그 원소의 줄(`Wrong` 규칙은 원문 11 번째 줄)을 `경로:줄:` 로 단다. 읽기가 원문을 버리면 `test:` 뿐이다.
        for ( const ValidationIssue& issue : context.getIssues() )
        {
            const bool bUnknownField = issue._pLogID != nullptr && string_view( issue._pLogID ) == "XMLFields.UnknownField";
            if ( bUnknownField )
                SW_EXPECT_TRUE( string_view( issue._message.c_str() ).substr( 0, 8 ) == "test:11:" );
        }
    }
    {
        XMLDocument document;
        SW_REQUIRE_TRUE( document.parse( R"(<CustomizationSchemaCatalog><Schema id="Ok">
            <Slider name="Height" category="Body" symmetry="Size" min="-1" max="1" default="0"/>
            <Color name="Tint" default="1 1 1 1"/>
            <Choice name="Hair"><Option name="Short"/></Choice>
            <Attachment name="Scope" socket="Rail"><Option name="Red" sprite="red"/></Attachment>
            <Choice name="Look" min="0"><Option name="A"/></Choice>
            <Slider name="Weight" socket="Hip"/>
        </Schema></CustomizationSchemaCatalog>)" ) );
        CustomizationSchemaCatalog schemas;
        ValidationContext          context;
        (void)schemas.load( document.getRoot( "CustomizationSchemaCatalog" ), context, XMLSourceText{ "test", document.getSourceText() } ); // 오류는 모두 context 에 있다 — 아래가 그 글을 본다
        SW_EXPECT_EQUAL( ValidationContextTestAccess::countWithLogID( context, "XMLFields.UnknownField" ), uint32{ 2 } );
    }
    {
        ItemVisualCatalog catalog;
        ValidationContext context;
        // 지는 읽기다 — 오류는 context 에 있고 아래가 그 글을 본다
        (void)test::ItemVisualTestCatalog::load( R"(<ItemVisualCatalog>
            <ItemVisual id="ok"><Part name="Gun" type="SocketPrefab" prefab="gun.prefab" socket="Grip"/></ItemVisual>
            <ItemVisual id="part"><Part name="Gun" type="SocketPrefab" prefab="gun.prefab" mesh="gun.mesh" socket="Grip"/></ItemVisual>
            <ItemVisual id="variant"><Part name="Cap" type="Sprite" sprite="cap.sprite.xml" socket="Head"><Variant name="V" mesh="cap.mesh"/></Part></ItemVisual>
            <ItemVisual id="missing"><Part name="Coat" type="Skinned"/></ItemVisual>
        </ItemVisualCatalog>)",
                                                 catalog, context );
        SW_EXPECT_EQUAL( ValidationContextTestAccess::countWithLogID( context, "Appearance.PartAttributeNotAllowed" ), uint32{ 2 } );
        SW_EXPECT_EQUAL( ValidationContextTestAccess::countWithLogID( context, "Appearance.PartAssetMissing" ), uint32{ 1 } );
    }
}

/** @brief [AppearanceSectionsTest] 염색(아이템 인스턴스의 색 값)은 메시 해시에 들지 않고 해석 해시에만 든다 — 색마다 같은 메시를 다시 굽지 않는다 */
SW_TEST_CASE( AppearanceSectionsTest, DyeChangesResolveHashButNotMeshHash )
{
    using Util = AppearanceSectionsTestUtil;
    AppearanceDatabase database;
    Util::load( database, Util::kSlotsXML );
    Util::load( database, R"(<ItemVisualCatalog>
        <ItemVisual id="body"><Part name="Body" type="Skinned" mesh="body.mesh" material="body.material"/></ItemVisual>
        <ItemVisual id="cloak" customization="Dye"><Part name="Cloak" type="Skinned" mesh="cloak.mesh" material="cloak.material"/></ItemVisual>
    </ItemVisualCatalog>)" );
    Util::load( database, R"(<CustomizationSchemaCatalog><Schema id="Dye">
        <Color name="Tint" default="1 1 1 1"><Drive type="MaterialColor" target="_color"/></Color>
    </Schema></CustomizationSchemaCatalog>)" );
    Util::bindNoItems( database );
    ExpandedAppearance spec;
    spec._bodyVisual               = hashed_string( "body" );
    AppearanceSlotRequest& request = test::AppearanceTestSlot::equip( spec, "Torso", "cloak" );
    ResolvedAppearance     plain;
    ResolvedAppearance::resolve( database, spec, plain );
    request._customization.setColor( hashed_string( "Tint" ), float4{ 0.8f, 0.1f, 0.1f, 1.0f } );
    ResolvedAppearance dyed;
    ResolvedAppearance::resolve( database, spec, dyed );
    SW_EXPECT_EQUAL( dyed._meshHash, plain._meshHash );
    SW_EXPECT_NOT_EQUAL( dyed._hash, plain._hash );
}

/** @brief [AppearanceSectionsTest] 주인(`owner`)이 있는 드라이브의 구간 별칭은 몸이 아니라 그 고르기의 선택지 외형에서 찾고, 어느 선택지에도 없으면 로드 오류다 */
SW_TEST_CASE( AppearanceSectionsTest, OwnerDriveSectionTagsComeFromOptionVisuals )
{
    using Util = AppearanceSectionsTestUtil;
    const ItemCatalog kNoItems;
    for ( const bool bKnown : { true, false } )
    {
        AppearanceDatabase database;
        Util::load( database, Util::kSlotsXML );
        Util::load( database, R"(<ItemVisualCatalog>
            <ItemVisual id="body"><Part name="Body" type="Skinned" mesh="body.mesh" material="body.material"/></ItemVisual>
            <ItemVisual id="robe"><Part name="Robe" type="Skinned" mesh="robe.mesh"><Section name="cloth" alias="top" material="cloth.material"/></Part></ItemVisual>
        </ItemVisualCatalog>)" );
        fixed_string<constant::buffer::kMax1024> schema;
        formatstring( schema, R"(<CustomizationSchemaCatalog><Schema id="Look">
            <Choice name="Outfit"><Option name="Robe" visual="robe"/></Choice>
            <Color name="Dye" default="1 1 1 1"><Drive type="MaterialColor" target="_color" owner="Outfit" include="%#"/></Color>
        </Schema></CustomizationSchemaCatalog>)",
                         bKnown ? "top" : "hem" );
        Util::load( database, schema.c_str() );
        (void)AppearanceDatabaseTestAccess::finishLoad( database, kNoItems );
        SW_EXPECT_EQUAL( ValidationContextTestAccess::countWithLogID( database.getLoadIssues(), "Appearance.SectionTagUnknown" ), bKnown ? uint32{ 0 } : uint32{ 1 } );
    }
}

SW_TEST_FILE_END()
