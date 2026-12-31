// FractureLeafShapeTableTest — 파괴 잎 셰이프를 조건이 같은 파괴물끼리 나눠 쓴다. 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/World/Destruction/FractureAsset.h"
#include "Engine/World/Destruction/FractureLeafShapeCacheSubsystem.h"
#include "Engine/World/Destruction/FractureSettings.h"
#include "Engine/World/Destruction/PolygonFractureUtil.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestFractureLeafShapeCacheSubsystem )

using namespace sw;

namespace
{
    /** @struct FractureLeafShapeCacheSubsystemTestAccess @brief `FractureLeafShapeCacheSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FractureLeafShapeCacheSubsystemTestAccess
    {
        static constexpr const utf8* kTableField = "_table";

        static size_t countLive( const FractureLeafShapeCacheSubsystem& self ) { return test::ReflectedFieldRead::readReference<WeakInternTable<FractureLeafShapeCacheSubsystem::Key, FractureLeafShapeCacheSubsystem::Manager>>( self, kTableField ).countLive(); }
    };

    /** @brief 네모 하나를 여섯 조각으로 쪼갠 에셋입니다. 쪼개지 못하면 nullptr 입니다. */
    shared_ptr<const FractureAsset> makeFractureCacheAsset()
    {
        const vector<float2> listBorder{
            float2{-1.0f, 0.0f},
            float2{ 1.0f, 0.0f},
            float2{ 1.0f, 2.0f},
            float2{-1.0f, 2.0f}
        };
        FractureSettings settings;
        settings._pieceCount            = 6;
        settings._seed                  = 3;
        shared_ptr<FractureAsset> asset = sw::make_shared<FractureAsset>();
        return PolygonFractureUtil::fracture( listBorder, settings, *asset ).has_value() ? asset : nullptr;
    }

    /** @brief 크기가 다른 상자 셋을 조각으로 둔 3D 에셋입니다. 잎 셰이프가 읽는 칸(조각 · 껍질 점 · 무게 중심)만 채웁니다. */
    shared_ptr<const FractureAsset> makeBoxPieceAsset()
    {
        shared_ptr<FractureAsset> asset = sw::make_shared<FractureAsset>();
        asset->_graph._leafCount        = 3;
        for ( uint32 piece = 0; piece < 3; ++piece )
        {
            FractureGraph::Node& node   = asset->_graph._listNode.emplace_back();
            node._centroid              =float3{ static_cast<float32>( piece ) * 2.0f, 0.0f, 0.0f };
            FractureAsset::Piece& range = asset->_listPiece.emplace_back();
            range._firstHullPoint       = static_cast<uint32>( asset->_listHullPoint.size() );
            range._hullPointCount       = 8;
            const float32 half          = 0.25f * static_cast<float32>( piece + 1 );
            for ( uint32 corner = 0; corner < 8; ++corner )
            {
                asset->_listHullPoint.push_back( float3{ ( corner & 1u ) != 0 ? half : -half, ( corner & 2u ) != 0 ? half : -half, ( corner & 4u ) != 0 ? half : -half } );
            }
        }
        return asset;
    }
} // namespace

/**
 * @brief [FractureLeafShapeTableTest] 에셋 · 배율 · 축소 · 재질이 같으면 묶음 하나를 나눠 쓰고, 하나라도 다르면 다른 묶음이며, 마지막으로 놓으면 표에서 사라진다
 * @details 예전에는 파괴물마다 잎 셰이프를 따로 지어 같은 벽 수백 장이 같은 껍질을 수백 벌 만들었다.
 */
SW_TEST_CASE( FractureLeafShapeTableTest, SameConditionsShareOneSet )
{
    const shared_ptr<const FractureAsset> asset = makeFractureCacheAsset();
    SW_REQUIRE_TRUE( asset != nullptr );
    const PhysicsSubsystem&           system   = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>();
    const unique_ptr<IPhysicsScene2D> pScene2D = system.createScene2D();
    const unique_ptr<IPhysicsScene2D> pOther2D = system.createScene2D();
    SW_REQUIRE_NOT_NULL( pScene2D.get() );
    SW_REQUIRE_NOT_NULL( pOther2D.get() );
    GameObjectManager                manager;
    FractureLeafShapeCacheSubsystem& table = manager.getSubsystem<FractureLeafShapeCacheSubsystem>();
    const hashed_string              stone{ "Stone" };

    shared_ptr<FractureLeafShapeCacheSubsystem::Manager> first  = table.getOrCreate( *pScene2D, asset, 1.0f, 0.0f, stone );
    shared_ptr<FractureLeafShapeCacheSubsystem::Manager> second = table.getOrCreate( *pScene2D, asset, 1.0f, 0.0f, stone );
    SW_REQUIRE_NOT_NULL( first.get() );
    SW_EXPECT_TRUE( first == second );
    SW_EXPECT_TRUE( first == table.getOrCreate( *pScene2D, asset, 1.0f, -0.0f, stone ) ); // -0.0 == 0.0 인 키는 해시도 같다
    SW_EXPECT_FALSE( first == table.getOrCreate( *pScene2D, asset, 2.0f, 0.0f, stone ) );
    SW_EXPECT_FALSE( first == table.getOrCreate( *pScene2D, asset, 1.0f, 0.1f, stone ) );
    SW_EXPECT_FALSE( first == table.getOrCreate( *pScene2D, asset, 1.0f, 0.0f, hashed_string( "Wood" ) ) );
    SW_EXPECT_FALSE( first == table.getOrCreate( *pScene2D, makeFractureCacheAsset(), 1.0f, 0.0f, stone ) );
    SW_EXPECT_FALSE( first == table.getOrCreate( *pOther2D, asset, 1.0f, 0.0f, stone ) );
    SW_EXPECT_EQUAL( FractureLeafShapeCacheSubsystemTestAccess::countLive( table ), size_t( 1 ) );

    first.reset();
    SW_EXPECT_EQUAL( FractureLeafShapeCacheSubsystemTestAccess::countLive( table ), size_t( 1 ) );
    second.reset();
    SW_EXPECT_EQUAL( FractureLeafShapeCacheSubsystemTestAccess::countLive( table ), size_t( 0 ) );

    const shared_ptr<FractureLeafShapeCacheSubsystem::Manager> zeroScale = table.getOrCreate( *pScene2D, asset, 0.0f, 0.0f, stone );
    SW_EXPECT_TRUE( zeroScale == table.getOrCreate( *pScene2D, asset, -0.0f, 0.0f, stone ) );
}

/**
 * @brief [FractureLeafShapeTableTest] 한 파괴물이 지은 잎 셰이프를 다른 파괴물이 그대로 받는다 — 미리 짓기도 묶음에 한 번이다
 */
SW_TEST_CASE( FractureLeafShapeTableTest, ShapesAreBuiltOncePerSet )
{
    const shared_ptr<const FractureAsset> asset = makeFractureCacheAsset();
    SW_REQUIRE_TRUE( asset != nullptr );
    const unique_ptr<IPhysicsScene2D> pScene2D = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().createScene2D();
    SW_REQUIRE_NOT_NULL( pScene2D.get() );
    GameObjectManager                          manager;
    FractureLeafShapeCacheSubsystem&           table     = manager.getSubsystem<FractureLeafShapeCacheSubsystem>();
    const uint32                               leafCount = asset->getPieceCount();
    const shared_ptr<FractureLeafShapeCacheSubsystem::Manager> first     = table.getOrCreate( *pScene2D, asset, 1.0f, 0.0f, hashed_string( "Stone" ) );
    const shared_ptr<FractureLeafShapeCacheSubsystem::Manager> second    = table.getOrCreate( *pScene2D, asset, 1.0f, 0.0f, hashed_string( "Stone" ) );
    SW_REQUIRE_NOT_NULL( first.get() );
    SW_REQUIRE_NOT_NULL( second.get() );
    SW_EXPECT_EQUAL( first->getPendingCount(), leafCount );

    const PhysicsShapeHandle shape = first->getOrCreateShape( 0 );
    SW_EXPECT_TRUE( shape.isValid() );
    SW_EXPECT_TRUE( second->getOrCreateShape( 0 ) == shape );
    SW_EXPECT_EQUAL( second->getPendingCount(), leafCount - 1 );
    SW_EXPECT_EQUAL( first->warm( FrameTimeBudget{} ), leafCount - 1 );
    SW_EXPECT_EQUAL( second->getPendingCount(), 0u );
    SW_EXPECT_EQUAL( second->warm( FrameTimeBudget{} ), 0u );
}

/**
 * @brief [FractureLeafShapeTableTest] 3D 껍질은 예산이 있는 미리 짓기에서 워커가 굽고, 게임 스레드가 되살린 셰이프는 그 자리에서 지은 셰이프와 질량이 같다
 */
SW_TEST_CASE( FractureLeafShapeTableTest, WorkerBakedHullsMatchHullsBuiltInPlace )
{
    const test::ScopedDeterministicRunPolicy policy{ false };
    SW_REQUIRE_TRUE( FrameJob::isBackgroundAvailable() );
    const shared_ptr<const FractureAsset> asset     = makeBoxPieceAsset();
    const uint32                          leafCount = asset->getPieceCount();
    const unique_ptr<IPhysicsScene3D>     pScene3D  = engine::EngineScopeUtil::getSubsystem<PhysicsSubsystem>().createScene3D();
    SW_REQUIRE_NOT_NULL( pScene3D.get() );
    GameObjectManager                                          manager;
    FractureLeafShapeCacheSubsystem&                           table = manager.getSubsystem<FractureLeafShapeCacheSubsystem>();
    const shared_ptr<FractureLeafShapeCacheSubsystem::Manager> baked = table.getOrCreate( *pScene3D, asset, 1.0f, 0.01f, hashed_string( "Stone" ) );
    const shared_ptr<FractureLeafShapeCacheSubsystem::Manager> built = table.getOrCreate( *pScene3D, makeBoxPieceAsset(), 1.0f, 0.01f, hashed_string( "Stone" ) );
    SW_REQUIRE_NOT_NULL( baked.get() );
    SW_REQUIRE_NOT_NULL( built.get() );

    uint32 createdCount = 0;
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&]()
    {
        createdCount += baked->warm( FrameTimeBudget::fromMicroseconds( 1000 ) );
        return baked->isWarmFinished();
    } ) );
    SW_EXPECT_EQUAL( leafCount, createdCount );
    SW_EXPECT_EQUAL( 0u, baked->getPendingCount() );
    SW_EXPECT_EQUAL( leafCount, built->warm( FrameTimeBudget{} ) ); // 무제한이면 워커에 넘기지 않고 그 자리에서 짓는다

    for ( uint32 leaf = 0; leaf < leafCount; ++leaf )
    {
        PhysicsBodyDesc3D desc;
        desc._type                        = PhysicsBodyType::Dynamic;
        desc._sharedShape                 = baked->getOrCreateShape( leaf );
        const PhysicsBodyHandle bakedBody = pScene3D->createBody( desc );
        desc._sharedShape                 = built->getOrCreateShape( leaf );
        const PhysicsBodyHandle builtBody = pScene3D->createBody( desc );
        SW_REQUIRE_TRUE( bakedBody.isValid() && builtBody.isValid() );
        SW_EXPECT_TRUE( pScene3D->getBodyMass( bakedBody ) > 0.0f );
        SW_EXPECT_EQUAL( pScene3D->getBodyMass( builtBody ), pScene3D->getBodyMass( bakedBody ) );
    }
}

SW_TEST_FILE_END()
