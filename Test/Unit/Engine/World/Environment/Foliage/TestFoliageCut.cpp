// FoliageCutTest — 풀베기의 닿음 판정: 수평 거리와 식물의 키 구간으로 본다. 베고 다시 자라는 길은 시나리오 game.outdoor.weather_garden 이 본다. 디바이스 없음(nogpu).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Rendering/Visual/MeshInstanceBatch.h"
#include "Engine/World/Environment/Foliage/FoliageComponent.h"
#include "Engine/World/Environment/Terrain/TerrainComponent.h"
#include "Engine/World/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateIOTestAccess.h"
#include "Unit/Engine/World/Environment/Terrain/TerrainComponentTestAccess.h"
#include "Unit/Engine/World/Environment/Terrain/TerrainTestServices.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestFoliageCut )

using namespace sw;

namespace
{
    /** @struct FoliageComponentTestAccess @brief `FoliageComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FoliageComponentTestAccess
    {
        static constexpr const utf8* kIsTouchedByCut          = "isTouchedByCut";
        static constexpr const utf8* kTryFinishPlacement      = "tryFinishPlacement";
        static constexpr const utf8* kRefreshFromTerrainEdits = "refreshFromTerrainEdits";

        static bool tryFinishPlacement( FoliageComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kTryFinishPlacement ); }
        static void refreshFromTerrainEdits( FoliageComponent& self ) { test::ReflectedMethod<void()>::call( self, kRefreshFromTerrainEdits ); }
        static bool isTouchedByCut( const float3& root, float32 height, const float3& center, float32 radius ) { return test::ReflectedMethod<bool( const float3&, float32, const float3&, float32 )>::callStatic<FoliageComponent>( kIsTouchedByCut, root, height, center, radius ); }
    };

    // 칸 이름은 여기 한 곳에만 적는다. 이름이 바뀌면 `requireCodeProperty` 가 치명 오류로 멈춘다(컴파일 오류가 아니다).
    constexpr const utf8* kCutInstanceCountField = "_cutInstanceCount";

    struct FoliagePlacementTestUtil
    {
        static constexpr uint32 kResolution = 65;

        /** @brief 백그라운드로 넘긴 배치가 끝나길 기다립니다. 워커가 없으면 이미 끝나 있다. */
        static void waitForBackground()
        {
            if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
                engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().waitAll( "FoliagePlacementTest" );
        }

        /** @brief 레지스트리에 걸린 @p foliage 의 인스턴스 행렬입니다. 등록 순서는 갈아 끼운 셀에 따라 달라 바이트 순서로 정렬한다. */
        static vector<float4x4> collectWorlds( const GameObjectManager& manager, const FoliageComponent& foliage )
        {
            vector<float4x4> listWorld;
            for ( const PrimitiveInstanceEntry& entry : manager.getPrimitiveRegistry().getInstanceEntries() )
            {
                if ( entry._pBatch != nullptr && entry._pBatch->getOwnerComponent() == &foliage )
                    listWorld.push_back( entry._pBatch->getEntry( entry._index )._world );
            }
            VectorUtil::sort( listWorld, []( const float4x4& lhs, const float4x4& rhs )
            { return Memory::compare( &lhs, &rhs, sizeof( float4x4 ) ) < 0; } );
            return listWorld;
        }

        static bool isSame( const vector<float4x4>& lhs, const vector<float4x4>& rhs )
        {
            return lhs.size() == rhs.size() && Memory::compare( lhs.data(), rhs.data(), lhs.size() * sizeof( float4x4 ) ) == 0;
        }
    };
} // namespace

/** @brief [FoliageCutTest] 칼날 구가 풀의 키 안을 지나면 베고, 옆으로 벗어나거나 위 · 아래로 지나면 베지 않는다 */
SW_TEST_CASE( FoliageCutTest, BladeCutsWhatItTouches )
{
    const float3 root{ 2.0f, 1.0f, 3.0f };
    SW_EXPECT_TRUE( FoliageComponentTestAccess::isTouchedByCut( root, 0.6f, float3{ 2.3f, 1.4f, 3.0f }, 0.5f ) );
    SW_EXPECT_FALSE( FoliageComponentTestAccess::isTouchedByCut( root, 0.6f, float3{ 2.6f, 1.4f, 3.0f }, 0.5f ) ); // 옆으로 벗어났다
    SW_EXPECT_TRUE( FoliageComponentTestAccess::isTouchedByCut( root, 0.6f, float3{ 2.0f, 2.0f, 3.0f }, 0.5f ) );  // 칼끝(1.5)이 풀 끝(1.6) 아래다
    SW_EXPECT_FALSE( FoliageComponentTestAccess::isTouchedByCut( root, 0.6f, float3{ 2.0f, 2.2f, 3.0f }, 0.5f ) ); // 풀 위로 지나갔다
    SW_EXPECT_FALSE( FoliageComponentTestAccess::isTouchedByCut( root, 0.6f, float3{ 2.0f, 0.4f, 3.0f }, 0.5f ) ); // 뿌리 아래다
}

/** @brief [FoliageCutTest] 레이어가 없는 식생은 벨 것이 없다 */
SW_TEST_CASE( FoliageCutTest, EmptyFoliageCutsNothing )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Grass" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    FoliageComponent* pFoliage = pObject->addComponent<FoliageComponent>();
    SW_REQUIRE_NOT_NULL( pFoliage );
    SW_EXPECT_EQUAL( 0u, FoliageComponent::cutAll( manager, float3{}, 10.0f ) );
    SW_EXPECT_EQUAL( 0u, test::ReflectedFieldRead::read<uint32>( *pFoliage, kCutInstanceCountField ) );
}

/** @brief [FoliageCutTest] 벤 자리는 상태로 실려 다시 만든 식생에 그대로 돌아오고, 깨진 바이트는 지금 값을 바꾸지 않는다 */
SW_TEST_CASE( FoliageCutTest, CutAreasRoundTrip )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Grass" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    FoliageComponent* pFoliage = pObject->addComponent<FoliageComponent>();
    SW_REQUIRE_NOT_NULL( pFoliage );
    Archive source; // 리플렉션 머리, 벤 자리 하나(기준 자리 1 2 3, 반지름 0.5, 남은 2 초)
    StateIOTestAccess::writeReflectedHeader<FoliageComponent>( source );
    source << uint32{ 1 } << float3{ 1.0f, 2.0f, 3.0f } << 0.5f << 2.0f;
    const vector<uint8> bytes( source.getData(), source.getData() + source.getSize() );
    sw::ComponentStateCodec::restoreComponent( *pFoliage, vector<uint8>( bytes ) );
    Archive written;
    pFoliage->writeState( written );
    SW_EXPECT_TRUE( bytes == vector<uint8>( written.getData(), written.getData() + written.getSize() ) );

    SW_EXPECT_LOG( "ComponentStateCodec.SavedStateUnreadable" );
    sw::ComponentStateCodec::restoreComponent( *pFoliage, vector<uint8>( bytes.begin(), bytes.end() - 2 ) );
    Archive kept;
    pFoliage->writeState( kept );
    SW_EXPECT_TRUE( bytes == vector<uint8>( kept.getData(), kept.getData() + kept.getSize() ) );
}

/**
 * @brief [FoliagePlacementTest] 프레임을 넘겨 지은 배치는 그 자리에서 지은 것과 같다 — 로드와, 지형을 고친 뒤 바뀐 곳만 다시 계산하는 길 둘 다
 * @details 변이: 부분 계산이 옛 높이장이나 옛 후보를 읽으면 고친 곳의 인스턴스 높이가 통째로 다시 지은 것과 갈린다.
 */
SW_TEST_CASE( FoliagePlacementTest, BackgroundPlacementMatchesImmediatePlacement )
{
    using Util = FoliagePlacementTestUtil;
    const test::ScopedScratchDomain domain;
    const string                    heightfieldID = test::TerrainTestUtil::writeFlatHeightfield( domain, Util::kResolution, "foliage.heightfield" );
    const test::TerrainTestServices services;
    GameObjectManager               manager{ services.makeServices() };
    GameObject*                     pTerrainObject = manager.createGameObject( hashed_string( "Terrain" ) );
    SW_REQUIRE_NOT_NULL( pTerrainObject );
    TerrainComponent* pTerrain = pTerrainObject->addComponent<TerrainComponent>();
    SW_REQUIRE_NOT_NULL( pTerrain );
    pTerrain->setHeightfieldPath( heightfieldID );
    SW_REQUIRE_TRUE( TerrainComponentTestAccess::reloadTerrain( *pTerrain ) );

    GameObject* pObject = manager.createGameObject( hashed_string( "Grass" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    FoliageComponent* pFoliage = pObject->addComponent<FoliageComponent>();
    SW_REQUIRE_NOT_NULL( pFoliage );
    FoliageMesh cube;
    cube._meshID = "Cube"; // 내장 도형이라 메시를 기다리지 않는다
    FoliageLayer layer;
    layer._rule._density = 0.05f;
    layer._listMesh      = { cube };
    pFoliage->setLayers( { layer, layer } );

    pFoliage->rebuildFoliage();
    const vector<float4x4> listLoaded = Util::collectWorlds( manager, *pFoliage );
    SW_REQUIRE_FALSE( listLoaded.empty() );
    pFoliage->onPostLoad(); // 씬 로드의 길 - 배치를 워커에 넘긴다
    SW_EXPECT_EQUAL( FrameJob::isBackgroundAvailable(), Util::collectWorlds( manager, *pFoliage ).empty() );
    Util::waitForBackground();
    SW_REQUIRE_TRUE( FoliageComponentTestAccess::tryFinishPlacement( *pFoliage ) );
    SW_EXPECT_TRUE( Util::isSame( listLoaded, Util::collectWorlds( manager, *pFoliage ) ) );

    // 한쪽 구석의 높이를 올린다. 받기 전에는 앞 배치를 그대로 그린다.
    vector<float32>   listHeight = pTerrain->getHeightfield().getHeightSamples();
    TerrainSampleRect editedRect{};
    for ( uint32 sampleZ = 8; sampleZ < 24; ++sampleZ )
    {
        for ( uint32 sampleX = 8; sampleX < 24; ++sampleX )
        {
            listHeight[static_cast<size_t>( sampleZ ) * Util::kResolution + sampleX] += 2.0f;
            editedRect.include( sampleX, sampleZ );
        }
    }
    SW_REQUIRE_TRUE( pTerrain->writeHeights( listHeight, editedRect ) );
    FoliageComponentTestAccess::refreshFromTerrainEdits( *pFoliage );
    SW_EXPECT_EQUAL( FrameJob::isBackgroundAvailable(), Util::isSame( listLoaded, Util::collectWorlds( manager, *pFoliage ) ) );
    Util::waitForBackground();
    SW_REQUIRE_TRUE( FoliageComponentTestAccess::tryFinishPlacement( *pFoliage ) );
    const vector<float4x4> listRefreshed = Util::collectWorlds( manager, *pFoliage );
    SW_EXPECT_FALSE( Util::isSame( listLoaded, listRefreshed ) );
    pFoliage->rebuildFoliage();
    SW_EXPECT_TRUE( Util::isSame( listRefreshed, Util::collectWorlds( manager, *pFoliage ) ) );
}

/**
 * @brief [FoliagePlacementTest] 넘긴 배치의 셀을 프레임 예산으로 나눠 만들어도 셀은 한 프레임에 함께 걸리고, 결과는 그 자리에서 지은 것과 같다
 * @details 셀이 여럿인 평면 식생을 씬 프레임(`FoliageTerrainFollowerSubsystem`)이 거둔다. 예산이 1 us 라 프레임마다 셀 하나다. 변이: 만든 셀부터 걸면 인스턴스가 일부만 있는 프레임이 나온다.
 */
SW_TEST_CASE( FoliagePlacementTest, BudgetedPlacementAppearsInOneFrame )
{
    using Util                   = FoliagePlacementTestUtil;
    constexpr uint32 kMaxFrames  = 64;
    const test::ScopedDeterministicRunPolicy inBackground{ false };
    if ( FrameJob::isBackgroundAvailable() == false )
        return; // 워커가 없으면 나누지 않는다
    test::TerrainTestServices services;
    services._config._sceneTransition._activationBudgetMicroseconds = 1;
    GameObjectManager manager{ services.makeServices() };
    GameObject*       pObject = manager.createGameObject( hashed_string( "Grass" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    FoliageComponent* pFoliage = pObject->addComponent<FoliageComponent>();
    SW_REQUIRE_NOT_NULL( pFoliage );
    FoliageMesh cube;
    cube._meshID = "Cube";
    FoliageLayer layer;
    layer._rule._density = 0.05f;
    layer._listMesh      = { cube };
    pFoliage->setLayers( { layer, layer } );
    pFoliage->setRegionSize( float2{ 128.0f, 128.0f } ); // 셀(32 m) 열여섯 넘게
    pFoliage->rebuildFoliage();
    const vector<float4x4> listExpected = Util::collectWorlds( manager, *pFoliage );
    SW_REQUIRE_FALSE( listExpected.empty() );

    pFoliage->onPostLoad(); // 셀을 비우고 배치를 워커에 넘긴다
    Util::waitForBackground();
    uint32 emptyFrames = 0;
    for ( uint32 frame = 0; frame < kMaxFrames && Util::collectWorlds( manager, *pFoliage ).empty(); ++frame )
    {
        ++emptyFrames;
        manager.update( GameSeconds{ 1.0f / 60.0f } );
    }
    SW_EXPECT_TRUE( Util::isSame( listExpected, Util::collectWorlds( manager, *pFoliage ) ) );
    SW_EXPECT_TRUE( emptyFrames > 1 ); // 셀 만들기를 여러 프레임에 나눴다
}

SW_TEST_FILE_END()
