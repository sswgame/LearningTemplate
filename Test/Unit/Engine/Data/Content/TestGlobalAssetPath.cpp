#include "pch.h"

#include "Engine/Data/Content/GlobalAssetPath.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"

SW_TEST_FILE_BEGIN( TestGlobalAssetPath )

using namespace sw;

/**
 * @brief [GlobalAssetPathTest] 에셋 참조 전역 변수는 `guid:` 값을 색인의 지금 경로로 읽고, 경로 글 · 빈 값은 적힌 그대로 읽는다. 적힌 글은 바뀌지 않는다
 * @details 변이: `getPath` 가 적힌 글을 그대로 돌려주면(옛 `GlobalString::get`) 시나리오 `<Launch variable="gv_firstScene" value="guid:…">` 가 씬을 못 연다.
 */
SW_TEST_CASE( GlobalAssetPathTest, ReadsGUIDReferencesThroughTheIndex )
{
    const AssetGUID         guid = *AssetGUID::tryParse( "0000000000000000000000000000a5e7" );
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexLayer{ "test", { AssetIndexEntry{ guid, "dev/maps/a.scene.xml" } } } );
    const test::ScopedAssetIndex scope{ std::move( *AssetIndex::merge( listLayer ) ) };

    GlobalAssetPath variable{ "" };
    SW_EXPECT_TRUE( variable.isEmpty() );
    SW_EXPECT_TRUE( variable.getPath().empty() );

    variable.set( "guid:0000000000000000000000000000a5e7" );
    SW_EXPECT_EQUAL( string( "dev/maps/a.scene.xml" ), variable.getPath() );
    SW_EXPECT_TRUE( variable.equals( "guid:0000000000000000000000000000a5e7" ) ); // 콘솔 · 프리셋 · `<Launch>` 확인은 적힌 글을 본다

    variable.set( "game/maps/b.scene.xml" );
    SW_EXPECT_EQUAL( string( "game/maps/b.scene.xml" ), variable.getPath() );
}

/**
 * @brief [GlobalAssetPathTest] 색인에 없는 `guid:` 값은 오류를 남기고 적힌 글을 돌려준다 — 다른 에셋으로 대신하지 않고, 그 글로 읽는 쪽이 "없음" 으로 멈춘다
 */
SW_TEST_CASE( GlobalAssetPathTest, UnknownGUIDIsReportedAndNotReplaced )
{
    const test::ScopedAssetIndex scope{ AssetIndex{} };
    GlobalAssetPath              variable{ "guid:0000000000000000000000000000dead" };

    SW_EXPECT_LOG( "GlobalAssetPath.Unresolved" );
    SW_EXPECT_EQUAL( string( "guid:0000000000000000000000000000dead" ), variable.getPath() );
}

SW_TEST_FILE_END()
