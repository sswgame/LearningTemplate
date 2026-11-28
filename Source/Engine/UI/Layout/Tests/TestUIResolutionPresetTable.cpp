// UIResolutionPresetTableTest — 해상도 견본 표 글을 `ReflectedXMLFile::loadAsset` 한 길로 읽고, 빈 표는 검사(`validate`)가 거절한다(nogpu).
#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/UI/Layout/UIResolutionPresetTable.h"

using namespace sw;

/**
 * @brief [UIResolutionPresetTableTest] 견본 줄을 그대로 읽는다
 */
SW_TEST_CASE( UIResolutionPresetTableTest, LoadKeepsRows )
{
    UIResolutionPresetTable table;
    SW_REQUIRE_TRUE( table.loadFromDetachedText(
        R"(<UIResolutionPresetTable><_listResolution><UIResolutionPreset _name="Phone" _width="1080" _height="1920" _contentScale="2.5"/></_listResolution></UIResolutionPresetTable>)",
        "UIResolutionPresetTableTest" ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), table._listResolution.size() );
    SW_EXPECT_EQUAL( 1080u, table._listResolution[0]._width );
    SW_EXPECT_EQUAL( 1920u, table._listResolution[0]._height );
    SW_EXPECT_EQUAL( 2.5f, table._listResolution[0]._contentScale );
}

/**
 * @brief [UIResolutionPresetTableTest] 빈 표는 오류다. 코드에 내장 견본이 없어 빈 목록을 쓸 길이 없다
 */
SW_TEST_CASE( UIResolutionPresetTableTest, EmptyTableIsRejected )
{
    UIResolutionPresetTable table;
    SW_EXPECT_LOG( "UIResolutionPresetTable.NoResolutionsListResolution" );
    SW_EXPECT_FALSE( table.loadFromDetachedText( "<UIResolutionPresetTable/>", "UIResolutionPresetTableTest" ) );
    SW_EXPECT_TRUE( table._listResolution.empty() );
}
