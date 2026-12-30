// TerrainColliderTest — 높이를 고친 청크는 바디를 다시 만들지 않고 셰이프만 갈아, 그 위에 놓인 바디의 접촉에 끝 → 시작이 나지 않는다(감사 S-4). 디바이스 없음(nogpu).
// 언리얼 Landscape 의 콜리전 갱신(같은 컴포넌트의 높이장 교체) · Godot HeightMapShape3D 의 map_data 교체와 같은 계약이다.
#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/File/FileUtil.h"

#include "Engine/World/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/World/Environment/Terrain/TerrainColliderComponent.h"
#include "Engine/World/Environment/Terrain/TerrainComponent.h"
#include "Engine/World/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Collision/PhysicsContactTracker.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Framework/TestCaseRegistration.h"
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
    const test::ScopedScratchDomain domain;
    const string                    heightfieldID = test::TerrainTestUtil::writeFlatHeightfield( domain, Internal::kResolution );
    const test::TerrainTestServices services;
    GameObjectManager               manager{ services.makeServices() };
    GameObject*                     pGround = manager.createGameObject( hashed_string( "Ground" ) );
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

SW_TEST_FILE_END()
