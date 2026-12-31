// TerrainColliderTest — 높이를 고친 청크는 바디를 다시 만들지 않고 셰이프만 갈아, 그 위에 놓인 바디의 접촉에 끝 → 시작이 나지 않는다(감사 S-4). 디바이스 없음(nogpu).
// 언리얼 Landscape 의 콜리전 갱신(같은 컴포넌트의 높이장 교체) · Godot HeightMapShape3D 의 map_data 교체와 같은 계약이다.
#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/World/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/World/Environment/Terrain/TerrainColliderComponent.h"
#include "Engine/World/Environment/Terrain/TerrainComponent.h"
#include "Engine/World/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"
#include "Engine/World/Physics/Collision/PhysicsContactTracker.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Environment/Terrain/TerrainComponentTestAccess.h"
#include "Unit/Engine/World/Environment/Terrain/TerrainTestServices.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestTerrainCollider )

using namespace sw;

namespace
{
    struct TerrainColliderTestInternal
    {
        static constexpr float32 kFrame = 1.0f / 60.0f;
        /** @brief 해상도 — 청크 칸 기본값(32)의 청크 하나다. 크기 32 m 라 칸 하나가 1 m 다. */
        static constexpr uint32 kResolution = 33;
        /// 칸 이름은 여기 한 곳에만 적는다. 이름이 바뀌면 `requireCodeProperty` 가 치명 오류로 멈춘다(컴파일 오류가 아니다).
        static constexpr const utf8* kChunkBuildCountField = "_chunkBuildCount";

        /** @brief 바디를 만든(다시 만든) 청크 수의 누계입니다(개발 구성 칸). */
        static uint64 getChunkBuildCount( const TerrainColliderComponent& collider ) { return test::ReflectedFieldRead::readReference<DevCounter>( collider, kChunkBuildCountField ).get(); }

        /** @brief 살아 있는 청크 바디 수입니다. */
        static uint32 countBodies( const TerrainColliderComponent& collider )
        {
            return static_cast<uint32>( ContainerUtil::countIf( test::ReflectedFieldRead::readReference<vector<PhysicsBodyHandle>>( collider, "_listBody" ), []( const PhysicsBodyHandle& body ) { return body.isValid(); } ) );
        }

        /** @brief 이번 프레임 3D 이벤트 가운데 바디 @p body 가 낀 시작 · 끝 수입니다. */
        static uint32 countEdges( const ScenePhysicsSubsystem& physics, PhysicsBodyHandle body )
        {
            return test::PhysicsTestBodies::countContacts( physics.getContacts().getFrameEvents3D(), body, []( const PhysicsContactEvent3D& event ) { return event._phase != PhysicsContactPhase::Stay; } );
        }
    };
} // namespace

/**
 * @brief [TerrainColliderTest] 상자가 놓인 청크의 먼 샘플 높이를 고치면 청크 셰이프는 새로 지어지되(빌드 수 +1) 바디 수는 그대로이고 상자의 접촉은 끝 → 시작을 내지 않는다
 * @details 평평한 32 m 지형(청크 하나) 위 샘플 (8, 8) 에 상자를 얹어 닿은 뒤, 같은 청크의 샘플 (30, 30) 을 3 m 올린다 — 상자 밑 삼각형은 그대로다.
 */
SW_TEST_CASE( TerrainColliderTest, HeightEditKeepsContact )
{
    using Internal = TerrainColliderTestInternal;
    const test::ScopedDeterministicRunPolicy finishJobs{ true }; // 새 셰이프가 걸리는 프레임이 워커 속도에 달리지 않는다
    const test::ScopedScratchDomain          domain;
    const string                             heightfieldID = test::TerrainTestUtil::writeFlatHeightfield( domain, Internal::kResolution );
    const test::TerrainTestServices          services;
    GameObjectManager                        manager{ services.makeServices() };
    GameObject*                              pGround = manager.createGameObject( hashed_string( "Ground" ) );
    SW_REQUIRE_NOT_NULL( pGround );
    TerrainComponent* pTerrain = pGround->addComponent<TerrainComponent>();
    SW_REQUIRE_NOT_NULL( pTerrain );
    pTerrain->setSize( float2{ 32.0f, 32.0f } );
    pTerrain->setHeightfieldPath( heightfieldID );
    pTerrain->setMaterialPath( "guid:f8349c02da55a1d5c28265c9247af3a9" );
    SW_REQUIRE_TRUE( TerrainComponentTestAccess::reloadTerrain( *pTerrain ) );
    TerrainColliderComponent* pCollider = pGround->addComponent<TerrainColliderComponent>();
    SW_REQUIRE_NOT_NULL( pCollider );

    const float3 origin = pTerrain->getHeightfield().getOrigin();
    float32      groundHeight{ 0.0f };
    SW_REQUIRE_TRUE( pTerrain->tryGetHeightAt( origin._x + 8.0f, origin._z + 8.0f, groundHeight ) );
    RigidBodyComponent* pCrate =
        test::PhysicsTestBodies::addBox( manager, "Crate", float3{ origin._x + 8.0f, groundHeight + 0.45f, origin._z + 8.0f }, float3{ 0.4f, 0.4f, 0.4f }, PhysicsBodyType::Dynamic );
    SW_REQUIRE_NOT_NULL( pCrate );

    const ScenePhysicsSubsystem& physics = manager.getSubsystem<ScenePhysicsSubsystem>();
    manager.beginPlay();
    uint32 edges = 0;
    for ( uint32 frame = 0; frame < 60; ++frame )
    {
        manager.update( GameSeconds{ Internal::kFrame } );
        edges += Internal::countEdges( physics, pCrate->getBodyHandle() );
    }
    // 지형에 닿았다(시작 하나). 60 프레임이면 상자는 잠든다 — 잠들어도 끝이 나지 않는다(Jolt 의 잠듦 제거는 쉼으로 둔다, `suspendSubContact`).
    SW_REQUIRE_EQUAL( 1u, edges );
    SW_REQUIRE_EQUAL( 1u, Internal::countBodies( *pCollider ) );
    const uint64 buildCount = Internal::getChunkBuildCount( *pCollider );

    constexpr uint32 kSampleX    = 30;
    constexpr uint32 kSampleZ    = 30;
    vector<float32>  listHeight  = pTerrain->getHeightfield().getHeightSamples();
    const size_t     sampleIndex = static_cast<size_t>( kSampleZ ) * Internal::kResolution + kSampleX;
    listHeight[sampleIndex] += 3.0f;
    TerrainSampleRect editedRect{};
    editedRect.include( kSampleX, kSampleZ );
    SW_REQUIRE_TRUE( pTerrain->writeHeights( listHeight, editedRect ) );
    uint32 restart = 0;
    for ( uint32 frame = 0; frame < 5; ++frame )
    {
        manager.update( GameSeconds{ Internal::kFrame } );
        restart += Internal::countEdges( physics, pCrate->getBodyHandle() );
    }
    SW_EXPECT_TRUE( Internal::getChunkBuildCount( *pCollider ) > buildCount ); // 청크 셰이프를 새 높이로 지었다
    SW_EXPECT_EQUAL( 1u, Internal::countBodies( *pCollider ) );
    SW_EXPECT_EQUAL( 0u, restart ); // 셰이프가 바뀌며 깨운 상자도 같은 접촉을 잇는다
}

/**
 * @brief [TerrainColliderTest] 워커가 구워 뒤 프레임에 건 청크 셰이프는 그 자리에서 구운 것과 레이 높이가 같고, 걸기 전까지는 옛 셰이프가 남는다
 * @details 청크 넷(65 샘플)인 같은 지형 둘의 샘플 둘을 올린다. 한쪽은 결정적 실행으로, 다른 쪽은 백그라운드로 갱신한다.
 */
SW_TEST_CASE( TerrainColliderTest, BackgroundCookMatchesImmediateCook )
{
    using Internal                  = TerrainColliderTestInternal;
    constexpr uint32 kResolution    = 65;
    constexpr uint32 kArrSample[][2]{ { 10, 10 }, { 50, 50 } };
    const test::ScopedDeterministicRunPolicy finishJobs{ true };
    const test::ScopedScratchDomain          domain;
    const string                             heightfieldID = test::TerrainTestUtil::writeFlatHeightfield( domain, kResolution );
    const test::TerrainTestServices          services;
    GameObjectManager                        immediate{ services.makeServices() };
    GameObjectManager                        background{ services.makeServices() };
    GameObjectManager* const                 arrManager[2]{ &immediate, &background };
    TerrainComponent*                        arrTerrain[2]{};
    for ( uint32 side = 0; side < 2; ++side )
    {
        GameObject* pGround = arrManager[side]->createGameObject( hashed_string( "Ground" ) );
        SW_REQUIRE_NOT_NULL( pGround );
        arrTerrain[side] = pGround->addComponent<TerrainComponent>();
        SW_REQUIRE_NOT_NULL( arrTerrain[side] );
        arrTerrain[side]->setSize( float2{ 64.0f, 64.0f } );
        arrTerrain[side]->setHeightfieldPath( heightfieldID );
        arrTerrain[side]->setMaterialPath( "guid:f8349c02da55a1d5c28265c9247af3a9" );
        SW_REQUIRE_TRUE( TerrainComponentTestAccess::reloadTerrain( *arrTerrain[side] ) );
        SW_REQUIRE_NOT_NULL( pGround->addComponent<TerrainColliderComponent>() );
        arrManager[side]->beginPlay();
        arrManager[side]->update( GameSeconds{ Internal::kFrame } ); // 첫 짓기는 어느 쪽이나 그 프레임에 끝난다
    }

    const float3 origin   = arrTerrain[0]->getHeightfield().getOrigin();
    const auto   heightAt = [&origin]( GameObjectManager& manager, uint32 sampleX, uint32 sampleZ )
    {
        IPhysicsScene3D* pScene = manager.getSubsystem<ScenePhysicsSubsystem>().getScene3D();
        PhysicsCastHit3D hit{};
        // 1 m 칸의 (0.25, 0.5) — 대각선을 피해 삼각형 안쪽을 쏜다
        const float3 from{ origin._x + static_cast<float32>( sampleX ) + 0.25f, origin._y + 50.0f, origin._z + static_cast<float32>( sampleZ ) + 0.5f };
        SW_EXPECT_TRUE( pScene != nullptr && pScene->raycast( from, float3{ 0.0f, -1.0f, 0.0f }, 100.0f, PhysicsQueryFilter{ PhysicsLayerMask::makeAll() }, hit ) );
        return hit._point._y;
    };
    const float32 flatHeight = heightAt( background, kArrSample[0][0], kArrSample[0][1] );

    for ( uint32 side = 0; side < 2; ++side )
    {
        vector<float32>   listHeight = arrTerrain[side]->getHeightfield().getHeightSamples();
        TerrainSampleRect editedRect{};
        for ( const uint32( &sample )[2] : kArrSample )
        {
            listHeight[static_cast<size_t>( sample[1] ) * kResolution + sample[0]] += 3.0f;
            editedRect.include( sample[0], sample[1] );
        }
        SW_REQUIRE_TRUE( arrTerrain[side]->writeHeights( listHeight, editedRect ) );
    }
    immediate.update( GameSeconds{ Internal::kFrame } );
    {
        const test::ScopedDeterministicRunPolicy inBackground{ false };
        background.update( GameSeconds{ Internal::kFrame } ); // 넘긴다
        if ( FrameJob::isBackgroundAvailable() )
            SW_EXPECT_NEAR( flatHeight, heightAt( background, kArrSample[0][0], kArrSample[0][1] ), 0.01f ); // 걸기 전에는 옛 셰이프다
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
            engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().waitAll( "TerrainColliderTest" );
        background.update( GameSeconds{ Internal::kFrame } ); // 건다
    }

    for ( const uint32( &sample )[2] : kArrSample )
    {
        const float32 expected = heightAt( immediate, sample[0], sample[1] );
        SW_EXPECT_TRUE( expected > flatHeight + 1.0f );
        SW_EXPECT_EQUAL( expected, heightAt( background, sample[0], sample[1] ) ); // 같은 기하를 구운 셰이프다
    }
}

/**
 * @brief [TerrainColliderTest] 구운 청크 여럿을 프레임 예산으로 나눠 준비해도 바디에는 한 프레임에 함께 걸린다 — 그 사이 모든 자리에 옛 충돌이 남고 이웃 청크의 높이가 섞이지 않는다
 * @details 청크 넷인 지형 전체를 3 m 올린다. 예산이 1 us 라 청크마다 한 프레임이 든다. 변이: 준비한 청크부터 걸면 자리마다 높이가 다른 프레임이 나오고, 예산을 보지 않으면 첫 프레임에 끝난다.
 */
SW_TEST_CASE( TerrainColliderTest, BudgetedApplyChangesEveryChunkInOneFrame )
{
    using Internal                  = TerrainColliderTestInternal;
    constexpr uint32 kResolution    = 65;
    constexpr uint32 kMaxFrames     = 32;
    constexpr float32 kArrPlace[][2]{ { 10.25f, 10.5f }, { 50.25f, 10.5f }, { 10.25f, 50.5f }, { 50.25f, 50.5f } }; // 청크마다 하나
    const test::ScopedDeterministicRunPolicy inBackground{ false };
    if ( FrameJob::isBackgroundAvailable() == false )
        return; // 워커가 없으면 나누지 않는다
    const test::ScopedScratchDomain domain;
    const string                    heightfieldID = test::TerrainTestUtil::writeFlatHeightfield( domain, kResolution );
    test::TerrainTestServices       services;
    services._config._sceneTransition._activationBudgetMicroseconds = 1;
    GameObjectManager manager{ services.makeServices() };
    GameObject*       pGround = manager.createGameObject( hashed_string( "Ground" ) );
    SW_REQUIRE_NOT_NULL( pGround );
    TerrainComponent* pTerrain = pGround->addComponent<TerrainComponent>();
    SW_REQUIRE_NOT_NULL( pTerrain );
    pTerrain->setSize( float2{ 64.0f, 64.0f } );
    pTerrain->setHeightfieldPath( heightfieldID );
    pTerrain->setMaterialPath( "guid:f8349c02da55a1d5c28265c9247af3a9" );
    SW_REQUIRE_TRUE( TerrainComponentTestAccess::reloadTerrain( *pTerrain ) );
    SW_REQUIRE_NOT_NULL( pGround->addComponent<TerrainColliderComponent>() );
    manager.beginPlay();
    manager.update( GameSeconds{ Internal::kFrame } ); // 지킬 옛 셰이프가 없는 첫 짓기는 그 프레임에 끝난다

    const float3 origin  = pTerrain->getHeightfield().getOrigin();
    const auto   countAt = [&manager, &origin, &kArrPlace]( float32 height )
    {
        uint32           count  = 0;
        IPhysicsScene3D* pScene = manager.getSubsystem<ScenePhysicsSubsystem>().getScene3D();
        for ( const float32( &place )[2] : kArrPlace )
        {
            PhysicsCastHit3D hit{};
            const float3     from{ origin._x + place[0], origin._y + 50.0f, origin._z + place[1] };
            const bool       bHit = pScene != nullptr && pScene->raycast( from, float3{ 0.0f, -1.0f, 0.0f }, 100.0f, PhysicsQueryFilter{ PhysicsLayerMask::makeAll() }, hit );
            count += bHit && MathUtil::abs( hit._point._y - height ) < 0.01f ? 1u : 0u;
        }
        return count;
    };
    float32 oldHeight{ 0.0f };
    SW_REQUIRE_TRUE( pTerrain->tryGetHeightAt( origin._x + kArrPlace[0][0], origin._z + kArrPlace[0][1], oldHeight ) );
    SW_REQUIRE_EQUAL( 4u, countAt( oldHeight ) );

    vector<float32> listHeight = pTerrain->getHeightfield().getHeightSamples();
    for ( float32& height : listHeight )
    {
        height += 3.0f;
    }
    SW_REQUIRE_TRUE( pTerrain->writeHeights( listHeight, TerrainSampleRect::whole( kResolution, kResolution ) ) );
    manager.update( GameSeconds{ Internal::kFrame } ); // 넘긴다
    engine::EngineScopeUtil::getSubsystem<TaskSubsystem>().waitAll( "TerrainColliderTest" );
    uint32 heldFrames = 0; // 다 구운 뒤에도 옛 셰이프로 버틴 프레임
    for ( uint32 frame = 0; frame < kMaxFrames && countAt( oldHeight + 3.0f ) != 4u; ++frame )
    {
        SW_REQUIRE_EQUAL( 4u, countAt( oldHeight ) );
        ++heldFrames;
        manager.update( GameSeconds{ Internal::kFrame } );
    }
    SW_EXPECT_EQUAL( 4u, countAt( oldHeight + 3.0f ) );
    SW_EXPECT_TRUE( heldFrames > 1 ); // 준비를 여러 프레임에 나눴다
}

SW_TEST_FILE_END()
