#include "pch.h"

#include "Engine/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/AppearancePartDef.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/ItemVisualCatalog.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestItemVisualSections )

// ItemVisualSectionsTest: 스킨드 부품의 <Section name material>: 구간마다 머티리얼(머티리얼이 여럿인 몸: 몸 · 머리카락 · 눈), 부품 material 과 함께 쓰면 오류.

namespace
{
    bool registerCatalog( const char* pText, sw::ItemVisualCatalog& outCatalog, sw::ValidationContext& outContext )
    {
        sw::XMLDocument document;
        if ( document.parse( pText ) == false )
            return false;
        return outCatalog.load( document.getRoot( "ItemVisualCatalog" ), outContext, sw::XMLSourceText{ "test", document.getSourceText() } );
    }
} // namespace

/**
 * @brief [ItemVisualSectionsTest] 구간을 적은 순서대로 읽는다 — 첫 구간은 주 메시가, 나머지는 구간 컴포넌트가 그린다
 */
SW_TEST_CASE( ItemVisualSectionsTest, ReadsSectionMaterialsInOrder )
{
    sw::ItemVisualCatalog catalog;
    sw::ValidationContext context;
    SW_REQUIRE_TRUE( registerCatalog( R"(<ItemVisualCatalog>
        <ItemVisual id="body_ubc">
          <Part name="Body" kind="Skinned" mesh="body.mesh">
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
    (void)registerCatalog( R"(<ItemVisualCatalog>
        <ItemVisual id="body_ubc">
          <Part name="Body" kind="Skinned" mesh="body.mesh" material="body.material">
            <Section name="mi_body" material="body.material"/>
          </Part>
        </ItemVisual>
      </ItemVisualCatalog>)",
                           catalog, context );
    SW_EXPECT_EQUAL( uint32{ 1 }, context.countWithLogID( "Appearance.SectionWithPartMaterial" ) );
}

SW_TEST_FILE_END()
