#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Population/PopulationCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Population/PopulationViewer.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

SW_TEST_FILE_BEGIN( TestPopulation )

struct PopulationTestUtil
{
    static bool load( PopulationCatalog& outCatalog )
    {
        return outCatalog.loadFromDetachedText( R"(<PopulationCatalog spawnInner="10" spawnOuter="30" recycleDistance="40" maxDistance="80">
            <Density hour="6" crowd="2" traffic="4"/>
            <Density hour="18" crowd="10" traffic="4"/>
            <Density hour="0" zone="Market" crowd="7"/>
            <Member type="Crowd" prefab="engine/prefabs/visitor.prefab.xml"/>
            <Member type="Crowd" prefab="engine/prefabs/seller.prefab.xml" zone="Market"/>
            <Member type="Traffic" prefab="engine/prefabs/car.prefab.xml"/>
        </PopulationCatalog>)",
                                                "population" );
    }
};

/** @brief [PopulationTest] 목표 수는 시각 키 사이를 섞고 자정을 넘어 이어지며, 구역은 제 줄 · 제 후보가 있으면 그것만 쓴다 */
SW_TEST_CASE( PopulationTest, TargetFollowsHourAndZone )
{
    PopulationCatalog catalog;
    SW_REQUIRE_TRUE( PopulationTestUtil::load( catalog ) );
    const hashed_string market( "Market" );
    const hashed_string street( "Street" );
    SW_EXPECT_EQUAL( 2, catalog.computeTargetCount( PopulationType::Crowd, hashed_string{}, 6.0f ) );
    SW_EXPECT_EQUAL( 6, catalog.computeTargetCount( PopulationType::Crowd, hashed_string{}, 12.0f ) );
    SW_EXPECT_EQUAL( 6, catalog.computeTargetCount( PopulationType::Crowd, street, 0.0f ) ); // 18 시와 다음 날 6 시의 가운데
    SW_EXPECT_EQUAL( 4, catalog.computeTargetCount( PopulationType::Traffic, street, 15.0f ) );
    SW_EXPECT_EQUAL( 7, catalog.computeTargetCount( PopulationType::Crowd, market, 12.0f ) );
    SW_EXPECT_EQUAL( 0, catalog.computeTargetCount( PopulationType::Traffic, market, 12.0f ) );

    DeterministicRandom32   random{ 3 };
    const PopulationMember* pSeller  = catalog.pickMember( PopulationType::Crowd, market, random );
    const PopulationMember* pVisitor = catalog.pickMember( PopulationType::Crowd, street, random );
    SW_REQUIRE_NOT_NULL( pSeller );
    SW_REQUIRE_NOT_NULL( pVisitor );
    SW_EXPECT_TRUE( pSeller->_zone == market );
    SW_EXPECT_TRUE( pVisitor->_zone.empty() );
}

/** @brief [PopulationTest] 표는 세울 후보의 프리팹을 모두 함께 읽을 에셋으로 낸다 — 빠지면 후보가 처음 나온 프레임이 프리팹을 동기로 읽는다 */
SW_TEST_CASE( PopulationTest, ListsMemberPrefabs )
{
    PopulationCatalog catalog;
    SW_REQUIRE_TRUE( PopulationTestUtil::load( catalog ) );
    vector<string> listPath;
    catalog.collectReferencedAssetPaths( listPath );
    SW_EXPECT_EQUAL( size_t{ 3 }, listPath.size() );
    DeterministicRandom32   random{ 3 };
    const PopulationMember* pSeller = catalog.pickMember( PopulationType::Crowd, hashed_string( "Market" ), random );
    SW_REQUIRE_NOT_NULL( pSeller );
    SW_EXPECT_TRUE( VectorUtil::contains( listPath, pSeller->_prefab.path() ) );
}

/** @brief [PopulationTest] 거리 차례가 어긋나거나 세울 후보가 없는 표는 읽지 않는다 */
SW_TEST_CASE( PopulationTest, BrokenTablesAreRefused )
{
    SW_EXPECT_LOG( "XMLCatalog.NoEntries" ); // 첫 표는 루트 칸만 있다
    SW_EXPECT_LOG( "PopulationCatalog.DistanceOrder" );
    PopulationCatalog order;
    SW_EXPECT_FALSE( order.loadFromDetachedText( R"(<PopulationCatalog spawnInner="30" spawnOuter="20"/>)", "population" ) );
    SW_EXPECT_LOG( "PopulationCatalog.MemberMissing" );
    PopulationCatalog missing;
    SW_EXPECT_FALSE( missing.loadFromDetachedText( R"(<PopulationCatalog><Density hour="0" traffic="1"/></PopulationCatalog>)", "population" ) );
    SW_EXPECT_LOG( "PopulationCatalog.DensityDuplicate" );
    PopulationCatalog twice;
    SW_EXPECT_FALSE( twice.loadFromDetachedText( R"(<PopulationCatalog><Density hour="6" zone="Market"/><Density hour="6"/><Density hour="6" zone="Market"/></PopulationCatalog>)", "population" ) );
}

/** @brief [PopulationTest] 플레이어 폰이 없으면(리스폰 · 컷신) 아무리 멀어도 거두지 않고, 새로 세우지도 않는다 */
SW_TEST_CASE( PopulationTest, NobodyIsRemovedWithoutViewer )
{
    PopulationCatalog catalog;
    SW_REQUIRE_TRUE( PopulationTestUtil::load( catalog ) );
    const PopulationCatalogRootParams& params = catalog.getParams();
    const float3                       point{ 0.0f, 0.0f, 500.0f };
    const vector<PopulationViewer>     listNobody;
    SW_EXPECT_FALSE( params.shouldRecycle( PopulationViewer::computeNearestDistance( listNobody, point ), false ) );
    SW_EXPECT_FALSE( PopulationViewer::canSpawnAt( GameObjectManager{}, params, listNobody, point ) );
    SW_EXPECT_TRUE( params.shouldRecycle( PopulationViewer::computeNearestDistance( { PopulationViewer{} }, point ), true ) );
}

/** @brief [PopulationTest] 멀고 보이지 않는 것은 거두고 보이는 것은 더 멀 때만 거두며, 새로 세우는 자리는 시야 밖 · 안쪽 거리 밖이다 */
SW_TEST_CASE( PopulationTest, NothingAppearsOrDisappearsInSight )
{
    PopulationCatalog catalog;
    SW_REQUIRE_TRUE( PopulationTestUtil::load( catalog ) );
    const PopulationCatalogRootParams& params = catalog.getParams();
    SW_EXPECT_FALSE( params.shouldRecycle( 39.0f, false ) );
    SW_EXPECT_TRUE( params.shouldRecycle( 41.0f, false ) );
    SW_EXPECT_FALSE( params.shouldRecycle( 41.0f, true ) );
    SW_EXPECT_TRUE( params.shouldRecycle( 81.0f, true ) );

    const GameObjectManager        manager;
    const vector<PopulationViewer> listViewer{ PopulationViewer{} }; // 원점에서 +Z 를 본다
    SW_EXPECT_FALSE( PopulationViewer::canSpawnAt( manager, params, listViewer, float3{ 0.0f, 0.0f, 20.0f } ) );
    SW_EXPECT_TRUE( PopulationViewer::canSpawnAt( manager, params, listViewer, float3{ 0.0f, 0.0f, -20.0f } ) );
    SW_EXPECT_FALSE( PopulationViewer::canSpawnAt( manager, params, listViewer, float3{ 0.0f, 0.0f, -5.0f } ) );
}

SW_TEST_FILE_END()
