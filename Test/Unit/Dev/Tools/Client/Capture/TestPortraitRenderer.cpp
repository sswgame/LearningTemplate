#include "pch.h"

#include "Dev/Tools/Client/Capture/PortraitRenderer.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPortraitRenderer )

using namespace sw;

namespace
{
    /** @struct PortraitRendererTestAccess @brief `PortraitRenderer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PortraitRendererTestAccess
    {
        static constexpr const utf8* kParsePrefabList = "parsePrefabList";

        static expected<vector<string>> parsePrefabList( string_view prefabList ) { return test::ReflectedMethod<expected<vector<string>>( string_view )>::callStatic<PortraitRenderer>( kParsePrefabList, prefabList ); }
    };
} // namespace

/** @brief [PortraitStudioTest] 목록은 쉼표로 나뉘고 앞뒤 공백 · 빈 칸을 버린다 */
SW_TEST_CASE( PortraitStudioTest, PrefabListSplitsOnCommas )
{
    const expected<vector<string>> listPath = PortraitRendererTestAccess::parsePrefabList( " game/a/hero.prefab.xml ,, game/b/villain.prefab.xml" );
    SW_REQUIRE_TRUE( listPath.has_value() );
    SW_REQUIRE_EQUAL( size_t( 2 ), listPath->size() );
    SW_EXPECT_EQUAL( string( "game/a/hero.prefab.xml" ), ( *listPath )[0] );
    SW_EXPECT_EQUAL( string( "game/b/villain.prefab.xml" ), ( *listPath )[1] );
}

/**
 * @brief [PortraitStudioTest] 폴더만 다르고 파일 이름이 같은 두 프리팹은 같은 초상화 파일에 쓰므로 그리기 전에 거절한다
 * @details 변이: 줄기 중복을 보지 않으면 두 장을 워커 둘이 같은 `hero.portrait.dds` 에 함께 쓰거나, 다른 묶음이면 뒤 장이 앞 장을 덮는다.
 */
SW_TEST_CASE( PortraitStudioTest, SameFileStemIsRejected )
{
    const expected<vector<string>> listPath = PortraitRendererTestAccess::parsePrefabList( "game/a/hero.prefab.xml,game/b/hero.prefab.xml" );
    SW_REQUIRE_FALSE( listPath.has_value() );
    SW_EXPECT_TRUE( listPath.error().type() == Error::Type::AlreadyExists );
    SW_EXPECT_TRUE( listPath.error().detail() == "game/b/hero.prefab.xml" );
}

SW_TEST_FILE_END()
