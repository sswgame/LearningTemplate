// UIResolutionPresetTableTest — 해상도 견본 표 글을 `ReflectedXMLFile::loadAsset` 한 길로 읽고, 빈 표 · 목록 밖 기본 견본은 검사(`validate`)가 거절한다(nogpu).
#include "pch.h"

#include "Dev/Engine/Client/UI/Layout/UIResolutionPresetTable.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestUIResolutionPresetTable )

using namespace sw;

/**
 * @brief [UIResolutionPresetTableTest] 견본 줄을 그대로 읽고, 처음 여는 견본은 목록 차례가 아니라 `_defaultResolution` 의 이름이 정한다
 */
SW_TEST_CASE( UIResolutionPresetTableTest, LoadKeepsRows )
{
    UIResolutionPresetTable table;
    SW_REQUIRE_TRUE( table.loadFromDetachedText(
        R"(<UIResolutionPresetTable _defaultResolution="Phone"><_listResolution><UIResolutionPreset _name="Desktop" _width="1920" _height="1080"/><UIResolutionPreset _name="Phone" _width="1080" _height="1920" _contentScale="2.5"/></_listResolution></UIResolutionPresetTable>)",
        "UIResolutionPresetTableTest" ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), table._listResolution.size() );
    SW_EXPECT_EQUAL( 1080u, table._listResolution[1]._width );
    SW_EXPECT_EQUAL( 1920u, table._listResolution[1]._height );
    SW_EXPECT_EQUAL( 2.5f, table._listResolution[1]._contentScale );
    SW_EXPECT_EQUAL( 1u, table.findDefaultIndex() );
}

/**
 * @brief [UIResolutionPresetTableTest] 빈 표는 오류다. 코드에 내장 견본이 없어 빈 목록을 쓸 길이 없다
 */
SW_TEST_CASE( UIResolutionPresetTableTest, EmptyTableIsRejected )
{
    UIResolutionPresetTable table;
    SW_EXPECT_LOG( "UIResolutionPresetTable.NoResolutionsListResolution" );
    SW_EXPECT_FALSE( table.loadFromDetachedText( R"(<UIResolutionPresetTable _defaultResolution="Phone"/>)", "UIResolutionPresetTableTest" ) );
    SW_EXPECT_TRUE( table._listResolution.empty() );
}

/**
 * @brief [UIResolutionPresetTableTest] 기본 견본 칸이 없거나 목록에 없는 이름이면 읽기 오류다(첫 줄로 대신하지 않는다)
 * @details 변이: `validate` 가 이름을 대조하지 않으면 첫 단언이, 칸의 `Required` 를 빼면 둘째 단언이 진다.
 */
SW_TEST_CASE( UIResolutionPresetTableTest, DefaultResolutionMustNameARow )
{
    UIResolutionPresetTable table;
    SW_EXPECT_LOG( "UIResolutionPresetTable.DefaultResolutionNotListed" );
    SW_EXPECT_FALSE( table.loadFromDetachedText(
        R"(<UIResolutionPresetTable _defaultResolution="Tablet"><_listResolution><UIResolutionPreset _name="Phone" _width="1080" _height="1920"/></_listResolution></UIResolutionPresetTable>)",
        "UIResolutionPresetTableTest" ) );

    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    SW_EXPECT_FALSE( table.loadFromDetachedText(
        R"(<UIResolutionPresetTable><_listResolution><UIResolutionPreset _name="Phone" _width="1080" _height="1920"/></_listResolution></UIResolutionPresetTable>)",
        "UIResolutionPresetTableTest" ) );
}

SW_TEST_FILE_END()
