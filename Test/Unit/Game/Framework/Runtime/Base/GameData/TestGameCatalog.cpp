// GameCatalogTest — 카탈로그 키(`CatalogKey<TDef>`)로 찾기 · 반드시 있어야 하는 키(`require`)는 빈 키 · 없는 키를 오류로 멈춘다.
#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestGameCatalog )

using namespace sw;

namespace
{
    struct GameCatalogTestDef
    {
        hashed_string _id{};
        int32         _value{ 0 };
    };
} // namespace

/** @brief [GameCatalogTest] 키로 찾으면 id 로 찾은 것과 같고, 시작할 때 푸는 `require` 는 빈 키 · 없는 키를 `NotFound` 로 돌려준다(다른 항목으로 대신하지 않는다) */
SW_TEST_CASE( GameCatalogTest, KeyLookupAndRequire )
{
    GameCatalog<GameCatalogTestDef> catalog;
    SW_REQUIRE_TRUE( catalog.tryAdd( GameCatalogTestDef{ hashed_string( "fire" ), 3 } ).has_value() );
    const CatalogKey<GameCatalogTestDef> fire( hashed_string( "fire" ) );
    SW_REQUIRE_TRUE( catalog.find( fire ) != nullptr );
    SW_EXPECT_EQUAL( 3, catalog.find( fire )->_value );
    const expected<const GameCatalogTestDef*> found = catalog.validateKey( fire );
    SW_REQUIRE_TRUE( found.has_value() );
    SW_EXPECT_TRUE( *found == catalog.find( fire ) );

    const expected<const GameCatalogTestDef*> missing = catalog.validateKey( CatalogKey<GameCatalogTestDef>( hashed_string( "ice" ) ) );
    SW_REQUIRE_FALSE( missing.has_value() );
    SW_EXPECT_TRUE( missing.error().type() == Error::Type::NotFound );
    const expected<const GameCatalogTestDef*> typo = catalog.validateKey( CatalogKey<GameCatalogTestDef>( hashed_string( "fier" ) ) );
    SW_REQUIRE_FALSE( typo.has_value() );
    SW_EXPECT_TRUE( typo.error().detail() == "fier - 비슷한 이름: 'fire'" );
    SW_EXPECT_FALSE( catalog.validateKey( CatalogKey<GameCatalogTestDef>{} ).has_value() );
}

/** @brief [GameCatalogTest] `tryAdd` 는 빈 id 를 `InvalidArgument`, 겹친 id 를 `AlreadyExists` 로 돌려주고 앞 정의를 바꾸지 않는다 */
SW_TEST_CASE( GameCatalogTest, TryAddRejectsEmptyAndDuplicateIDs )
{
    GameCatalog<GameCatalogTestDef> catalog;
    const expected<int32>           first = catalog.tryAdd( GameCatalogTestDef{ hashed_string( "fire" ), 3 } );
    SW_REQUIRE_TRUE( first.has_value() );
    SW_EXPECT_EQUAL( 0, *first );

    const expected<int32> duplicate = catalog.tryAdd( GameCatalogTestDef{ hashed_string( "fire" ), 9 } );
    SW_REQUIRE_FALSE( duplicate.has_value() );
    SW_EXPECT_TRUE( duplicate.error().type() == Error::Type::AlreadyExists );
    SW_EXPECT_EQUAL( string_view( "fire" ), duplicate.error().detail() );

    const expected<int32> empty = catalog.tryAdd( GameCatalogTestDef{} );
    SW_REQUIRE_FALSE( empty.has_value() );
    SW_EXPECT_TRUE( empty.error().type() == Error::Type::InvalidArgument );

    SW_EXPECT_EQUAL( size_t( 1 ), catalog.getCount() );
    SW_EXPECT_EQUAL( 3, catalog.find( hashed_string( "fire" ) )->_value );
}

SW_TEST_FILE_END()
