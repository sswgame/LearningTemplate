#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearancePartDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/ItemVisualCatalog.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Appearance/ItemVisualTestCatalog.h"
#include "Unit/Foundation/Reflection/ValidationContextTestAccess.h"

SW_TEST_FILE_BEGIN( TestItemVisualSections )

// ItemVisualSectionsTest: 스킨드 부품의 <Section name material>: 구간마다 머티리얼(머티리얼이 여럿인 몸: 몸 · 머리카락 · 눈), 부품 material 과 함께 쓰면 오류.

/**
 * @brief [ItemVisualSectionsTest] 구간을 적은 순서대로 읽는다 — 첫 구간은 주 메시가, 나머지는 구간 컴포넌트가 그린다
 */
SW_TEST_CASE( ItemVisualSectionsTest, ReadsSectionMaterialsInOrder )
{
    sw::ItemVisualCatalog catalog;
    sw::ValidationContext context;
    SW_REQUIRE_TRUE( sw::test::ItemVisualTestCatalog::load( R"(<ItemVisualCatalog>
        <ItemVisual id="body_ubc">
          <Part name="Body" type="Skinned" mesh="body.mesh">
            <Section name="mi_body" material="body.material"/>
            <Section name="mi_hair" material="hair.material"/>
          </Part>
        </ItemVisual>
      </ItemVisualCatalog>)",
                                                            catalog, context ) );
    SW_REQUIRE_FALSE( context.hasError() );
    const sw::ItemVisualDef* pVisual = catalog.findVisual( sw::hashed_string( "body_ubc" ) );
    SW_REQUIRE_TRUE( pVisual != nullptr );
    const sw::AppearancePartDef& part = pVisual->_listPart.front();
    SW_REQUIRE_EQUAL( size_t{ 2 }, part._listSection.size() );
    SW_EXPECT_TRUE( part._listSection[0]._name == sw::hashed_string( "mi_body" ) );
    SW_EXPECT_TRUE( part._listSection[1]._material == "hair.material" );
}

/**
 * @brief [ItemVisualSectionsTest] 부품 material 과 구간을 함께 적으면 오류다 — 어느 구간의 머티리얼인지 모른다
 */
SW_TEST_CASE( ItemVisualSectionsTest, SectionsWithPartMaterialFail )
{
    sw::ItemVisualCatalog catalog;
    sw::ValidationContext context;
    // 지는 읽기다 — 오류는 context 에 있고 아래가 그 글을 본다
    (void)sw::test::ItemVisualTestCatalog::load( R"(<ItemVisualCatalog>
        <ItemVisual id="body_ubc">
          <Part name="Body" type="Skinned" mesh="body.mesh" material="body.material">
            <Section name="mi_body" material="body.material"/>
          </Part>
        </ItemVisual>
      </ItemVisualCatalog>)",
                                                 catalog, context );
    SW_EXPECT_EQUAL( uint32{ 1 }, sw::ValidationContextTestAccess::countWithLogID( context, "Appearance.SectionWithPartMaterial" ) );
}

/** @brief [ItemVisualSectionsTest] 부품의 <Render> 는 적은 깃발만 바꾸고, 적지 않은 부품은 저작한 값을 쓰게 비어 있다. 두 번 적으면 오류다 */
SW_TEST_CASE( ItemVisualSectionsTest, RenderFlagsAreReadOncePerPart )
{
    sw::ItemVisualCatalog catalog;
    sw::ValidationContext context;
    SW_REQUIRE_TRUE( sw::test::ItemVisualTestCatalog::load( R"(<ItemVisualCatalog>
        <ItemVisual id="hat">
          <Part name="Veil" type="SocketPrefab" prefab="veil.prefab" socket="Head"><Render castShadow="false"/></Part>
          <Part name="Brim" type="SocketPrefab" prefab="brim.prefab" socket="Head"/>
        </ItemVisual>
      </ItemVisualCatalog>)",
                                                            catalog, context ) );
    const sw::ItemVisualDef* pVisual = catalog.findVisual( sw::hashed_string( "hat" ) );
    SW_REQUIRE_TRUE( pVisual != nullptr );
    const sw::AppearancePartDef& shaded = pVisual->_listPart[0];
    SW_REQUIRE_TRUE( shaded._renderFlags.has_value() );
    SW_EXPECT_FALSE( shaded._renderFlags->_bCastShadow );
    SW_EXPECT_TRUE( shaded._renderFlags->_bRenderInMainPass );
    SW_EXPECT_FALSE( pVisual->_listPart[1]._renderFlags.has_value() );

    (void)sw::test::ItemVisualTestCatalog::load( R"(<ItemVisualCatalog><ItemVisual id="hat">
        <Part name="Veil" type="SocketPrefab" prefab="veil.prefab" socket="Head"><Render castShadow="false"/><Render castShadow="true"/></Part>
      </ItemVisual></ItemVisualCatalog>)",
                                                 catalog, context );
    SW_EXPECT_EQUAL( uint32{ 1 }, sw::ValidationContextTestAccess::countWithLogID( context, "Appearance.PartRenderDuplicate" ) );
}

/** @brief [ItemVisualSectionsTest] 망가지는 방식과 맞지 않는 칸은 오류다 — 영역 없는 Sever, Sever 아닌 영역, 소켓 프리팹이 아닌 Debris, 단계를 적은 None */
SW_TEST_CASE( ItemVisualSectionsTest, BreakModeRefusesMismatchedAttributes )
{
    const sw::pair<const utf8*, uint32> arrCase[] = {
        {R"(type="SocketPrefab" prefab="a.prefab" socket="Arm" breakMode="Sever" severRegion="Arm")", 0u},
        {                    R"(type="SocketPrefab" prefab="a.prefab" socket="Arm" breakMode="Sever")", 1u},
        {                      R"(type="SocketPrefab" prefab="a.prefab" socket="Arm" severRegion="Arm")", 1u},
        {                   R"(type="SocketPrefab" prefab="a.prefab" socket="Arm" breakMode="Debris")", 0u},
        {                                      R"(type="Skinned" mesh="a.mesh" breakMode="Debris")", 1u},
        {  R"(type="SocketPrefab" prefab="a.prefab" socket="Arm" breakMode="None" breakStage="Ruined")", 1u}
    };
    for ( const sw::pair<const utf8*, uint32>& row : arrCase )
    {
        sw::StringBuilder<sw::constant::buffer::kMax512> text;
        text.appendFormat( R"(<ItemVisualCatalog><ItemVisual id="guard"><Part name="Guard" %#/><DamageStage name="Ruined" threshold="0.5"/></ItemVisual></ItemVisualCatalog>)", row.first );
        sw::ItemVisualCatalog catalog;
        sw::ValidationContext context;
        // 지는 읽기가 섞여 있다 — 오류는 context 에 있고 아래가 그 수를 본다
        (void)sw::test::ItemVisualTestCatalog::load( text.c_str(), catalog, context );
        SW_EXPECT_EQUAL( row.second, sw::ValidationContextTestAccess::countWithLogID( context, "Appearance.PartBreakModeInvalid" ) );
    }
}

SW_TEST_FILE_END()
