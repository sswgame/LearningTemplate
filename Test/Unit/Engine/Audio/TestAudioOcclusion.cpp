#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Audio/Component/AudioEmitterComponent.h"
#include "Engine/Audio/Component/AudioListenerComponent.h"
#include "Engine/Audio/Scene/PhysicsAudioOcclusionQuery.h"
#include "Engine/Audio/Scene/SceneAudioSubsystem.h"
#include "Engine/Audio/Spatial/AudioRoomGraph.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Audio/OfflineAudioEngine.h"
#include "Unit/Engine/Audio/Scene/SceneAudioSubsystemTestAccess.h"
#include "Unit/Engine/World/Physics/Scene/FakePhysicsScene.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestAudioOcclusion )
using namespace sw;

namespace
{
    /** @struct AudioRoomGraphTestAccess @brief `AudioRoomGraph` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AudioRoomGraphTestAccess
    {
        static constexpr const utf8* kListRoomField = "_listRoom";
        static constexpr const utf8* kFindRoom = "findRoom";

        static uint32 getRoomCount( const AudioRoomGraph& self ) { return static_cast<uint32>( test::ReflectedFieldRead::readReference<vector<AudioRoomGraph::Room>>( self, kListRoomField ).size() ); }
        static uint32 findRoom( const AudioRoomGraph& self, const float3& point ) { return test::ReflectedMethod<uint32( const float3& )>::call( self, kFindRoom, point ); }
    };
} // namespace

// ------------------------------------------------------------------------------
// AudioOcclusionTest — 2D 물리 레이 가림 · 방/포털 그래프 가림 · 씬 가림 광선이 보는 몸
// ------------------------------------------------------------------------------

namespace
{
    /** @brief 세로 벽 하나(x = 벽 위치, y 구간 [yMin, yMax])만 있는 가짜 2D 씬입니다. 레이캐스트만 답한다. */
    class WallQueryScene2D final : public sw::FakePhysicsScene2D
    {
    public:
        WallQueryScene2D( float32 wallX, float32 yMin, float32 yMax )
            : _wallX{ wallX }
            , _yMin{ yMin }
            , _yMax{ yMax }
        {
        }

        bool raycast( const sw::float2& origin, const sw::float2& direction, float32 maxDistance, const sw::PhysicsQueryFilter& /*filter*/,
                      sw::PhysicsCastHit2D& outHit ) const override
        {
            if ( sw::MathUtil::abs( direction._x ) < 1e-6f )
                return false;
            const float32 distance = ( _wallX - origin._x ) / direction._x;
            if ( distance < 0.0f || maxDistance < distance )
                return false;
            const float32 y = origin._y + direction._y * distance;
            if ( y < _yMin || _yMax < y )
                return false;
            outHit._distance = distance;
            return true;
        }

    private:
        float32 _wallX;
        float32 _yMin;
        float32 _yMax;
    };
} // namespace

/**
 * @brief [AudioOcclusionTest] 2D 물리 가림 — 벽이 사이에 있으면 1, 없으면 0, 레이 셋 중 하나만 막히면 1/3, 씬이 없으면 0
 */
SW_TEST_CASE( AudioOcclusionTest, Physics2DRayQueryCountsBlockedRays )
{
    sw::PhysicsAudioOcclusionQuery query;
    SW_EXPECT_NEAR( 0.0f, query.computePropagation( sw::float3( 0.0f, 0.0f, 0.0f ), sw::float3( 10.0f, 0.0f, 0.0f ) )._occlusion, 1e-6f ); // 씬 없음

    const WallQueryScene2D fullWall( 5.0f, -10.0f, 10.0f );
    query.setScene( &fullWall, sw::PhysicsLayerMask::makeAll() );
    SW_EXPECT_NEAR( 1.0f, query.computePropagation( sw::float3( 0.0f, 0.0f, 0.0f ), sw::float3( 10.0f, 0.0f, 0.0f ) )._occlusion, 1e-6f );
    SW_EXPECT_NEAR( 0.0f, query.computePropagation( sw::float3( 0.0f, 0.0f, 0.0f ), sw::float3( 4.0f, 0.0f, 0.0f ) )._occlusion, 1e-6f );  // 벽 앞
    SW_EXPECT_NEAR( 0.0f, query.computePropagation( sw::float3( 0.0f, 0.0f, 0.0f ), sw::float3( 0.0f, 0.0f, 50.0f ) )._occlusion, 1e-6f ); // Z 는 평면 밖이라 무시한다

    // 벽이 위쪽 레이(+0.4)만 가린다.
    const WallQueryScene2D partialWall( 5.0f, 0.2f, 5.0f );
    query.setScene( &partialWall, sw::PhysicsLayerMask::makeAll() );
    SW_EXPECT_NEAR( 1.0f / 3.0f, query.computePropagation( sw::float3( 0.0f, 0.0f, 0.0f ), sw::float3( 10.0f, 0.0f, 0.0f ) )._occlusion, 1e-5f );

    // 리스너 껍질(0.3 m) 안의 벽은 세지 않는다 — 서 있는 캐릭터 자신이다.
    const WallQueryScene2D nearWall( 0.1f, -10.0f, 10.0f );
    query.setScene( &nearWall, sw::PhysicsLayerMask::makeAll() );
    SW_EXPECT_NEAR( 0.0f, query.computePropagation( sw::float3( 0.0f, 0.0f, 0.0f ), sw::float3( 10.0f, 0.0f, 0.0f ) )._occlusion, 1e-6f );
}

/**
 * @brief [AudioOcclusionTest] 같은 방은 열려 있고, 이웃 방은 포털 열림이 가림을 정한다 — 열린 문 0.15, 닫힌 문 1
 */
SW_TEST_CASE( AudioOcclusionTest, RoomGraphUsesPortalOpenness )
{
    sw::AudioRoomGraph graph;
    const uint32       roomA = graph.addRoom( sw::float3( 5.0f, 0.0f, 0.0f ), sw::float3( 5.0f, 5.0f, 5.0f ) );  // x 0..10
    const uint32       roomB = graph.addRoom( sw::float3( 15.0f, 0.0f, 0.0f ), sw::float3( 5.0f, 5.0f, 5.0f ) ); // x 10..20
    const uint32       door  = graph.addPortal( roomA, roomB, sw::float3( 10.0f, 0.0f, 0.0f ), 1.0f );
    SW_REQUIRE_TRUE( door != sw::constant::invalid_index::kUint32 );

    const sw::float3 inA( 2.0f, 0.0f, 0.0f );
    const sw::float3 inA2( 8.0f, 0.0f, 0.0f );
    const sw::float3 inB( 18.0f, 0.0f, 0.0f );
    SW_EXPECT_EQUAL( roomA, AudioRoomGraphTestAccess::findRoom( graph, inA ) );
    SW_EXPECT_EQUAL( roomB, AudioRoomGraphTestAccess::findRoom( graph, inB ) );
    SW_EXPECT_EQUAL( sw::AudioRoomGraph::kOutside, AudioRoomGraphTestAccess::findRoom( graph, sw::float3( 50.0f, 0.0f, 0.0f ) ) );

    SW_EXPECT_NEAR( 0.0f, graph.computePropagation( inA, inA2 )._occlusion, 1e-6f );
    SW_EXPECT_NEAR( 0.15f, graph.computePropagation( inA, inB )._occlusion, 1e-5f );

    SW_EXPECT_TRUE( graph.setPortalOpenness( door, 0.5f ) );
    SW_EXPECT_NEAR( 1.0f - 0.5f * 0.85f, graph.computePropagation( inA, inB )._occlusion, 1e-5f );

    SW_EXPECT_TRUE( graph.setPortalOpenness( door, 0.0f ) );
    SW_EXPECT_NEAR( 1.0f, graph.computePropagation( inA, inB )._occlusion, 1e-6f ); // 닫힌 문
    graph.setWallLeak( 0.1f );
    SW_EXPECT_NEAR( 0.9f, graph.computePropagation( inA, inB )._occlusion, 1e-5f ); // 벽으로 새는 소리

    SW_EXPECT_FALSE( graph.setPortalOpenness( 99, 1.0f ) );
}

/**
 * @brief [AudioOcclusionTest] 사슬 방은 투과율이 곱해지고, 여러 길이면 가장 잘 통하는 길을 고르며, 바깥도 노드다
 */
SW_TEST_CASE( AudioOcclusionTest, RoomGraphPicksTheBestPath )
{
    sw::AudioRoomGraph graph;
    const uint32       roomA = graph.addRoom( sw::float3( 5.0f, 0.0f, 0.0f ), sw::float3( 5.0f, 5.0f, 5.0f ) );
    const uint32       roomB = graph.addRoom( sw::float3( 15.0f, 0.0f, 0.0f ), sw::float3( 5.0f, 5.0f, 5.0f ) );
    const uint32       roomC = graph.addRoom( sw::float3( 25.0f, 0.0f, 0.0f ), sw::float3( 5.0f, 5.0f, 5.0f ) );
    const uint32       ab    = graph.addPortal( roomA, roomB, sw::float3( 10.0f, 0.0f, 0.0f ), 1.0f );
    const uint32       bc    = graph.addPortal( roomB, roomC, sw::float3( 20.0f, 0.0f, 0.0f ), 1.0f );
    SW_REQUIRE_TRUE( ab != sw::constant::invalid_index::kUint32 && bc != sw::constant::invalid_index::kUint32 );

    const sw::float3 inA( 2.0f, 0.0f, 0.0f );
    const sw::float3 inC( 28.0f, 0.0f, 0.0f );
    SW_EXPECT_NEAR( 1.0f - 0.85f * 0.85f, graph.computePropagation( inA, inC )._occlusion, 1e-5f ); // 문 둘을 지난다

    // 바로 잇는 닫힌 문 AC 가 있어도 열린 AB-BC 길이 이긴다. AC 를 열면 한 번만 지나는 길이 이긴다.
    const uint32 ac = graph.addPortal( roomA, roomC, sw::float3( 15.0f, 0.0f, 5.0f ), 0.0f );
    SW_EXPECT_NEAR( 1.0f - 0.85f * 0.85f, graph.computePropagation( inA, inC )._occlusion, 1e-5f );
    SW_EXPECT_TRUE( graph.setPortalOpenness( ac, 1.0f ) );
    SW_EXPECT_NEAR( 0.15f, graph.computePropagation( inA, inC )._occlusion, 1e-5f );

    // 이어지지 않은 바깥 소리는 막히고, 바깥으로 잇는 문이 있으면 들린다.
    const sw::float3 outdoors( 100.0f, 0.0f, 0.0f );
    SW_EXPECT_NEAR( 1.0f, graph.computePropagation( inA, outdoors )._occlusion, 1e-6f );
    const uint32 front = graph.addPortal( roomC, sw::AudioRoomGraph::kOutside, sw::float3( 30.0f, 0.0f, 0.0f ), 1.0f );
    SW_REQUIRE_TRUE( front != sw::constant::invalid_index::kUint32 );
    SW_EXPECT_NEAR( 1.0f - 0.85f * 0.85f, graph.computePropagation( inA, outdoors )._occlusion, 1e-5f ); // A -> C(열린 AC) -> 바깥

    // 잘못된 포털은 거절한다.
    SW_EXPECT_TRUE( graph.addPortal( roomA, roomA, sw::float3( 0.0f, 0.0f, 0.0f ), 1.0f ) == sw::constant::invalid_index::kUint32 );
    SW_EXPECT_TRUE( graph.addPortal( roomA, 77, sw::float3( 0.0f, 0.0f, 0.0f ), 1.0f ) == sw::constant::invalid_index::kUint32 );
}

/**
 * @brief [AudioOcclusionTest] 회절 — 문을 돌아 오는 소리는 리스너 쪽 문 방향에서 길 전체 길이만큼 떨어져 들리고, 꺾인 각 / 180° 가 회절이다. 같은 방이나 벽 누설이 이기면 곧게 온다
 */
SW_TEST_CASE( AudioOcclusionTest, RoomGraphDiffractsAroundPortals )
{
    sw::AudioRoomGraph graph;
    const uint32       roomA = graph.addRoom( sw::float3( 5.0f, 0.0f, 0.0f ), sw::float3( 5.0f, 5.0f, 5.0f ) );  // x 0..10
    const uint32       roomB = graph.addRoom( sw::float3( 15.0f, 0.0f, 0.0f ), sw::float3( 5.0f, 5.0f, 5.0f ) ); // x 10..20
    SW_REQUIRE_TRUE( graph.addPortal( roomA, roomB, sw::float3( 10.0f, 0.0f, 4.0f ), 1.0f ) != sw::constant::invalid_index::kUint32 );

    // 리스너 (2,0,0) → 문 (10,0,4) → 에미터 (18,0,0): 두 토막 √80 씩, 꺾임 acos(0.6).
    const sw::AudioPropagation around = graph.computePropagation( sw::float3( 2.0f, 0.0f, 0.0f ), sw::float3( 18.0f, 0.0f, 0.0f ) );
    SW_EXPECT_TRUE( around._bRedirected );
    SW_EXPECT_NEAR( 0.15f, around._occlusion, 1e-5f );
    SW_EXPECT_NEAR( sw::MathUtil::acos( 0.6f ) / sw::MathUtil::kPi, around._diffraction, 1e-4f );
    SW_EXPECT_NEAR( 18.0f, around._apparentPosition._x, 1e-3f );
    SW_EXPECT_NEAR( 8.0f, around._apparentPosition._z, 1e-3f );

    const sw::AudioPropagation sameRoom = graph.computePropagation( sw::float3( 2.0f, 0.0f, 0.0f ), sw::float3( 8.0f, 0.0f, 0.0f ) );
    SW_EXPECT_FALSE( sameRoom._bRedirected );
    SW_EXPECT_NEAR( 0.0f, sameRoom._diffraction, 1e-6f );

    graph.setWallLeak( 0.9f ); // 벽이 문(0.85)보다 잘 통하면 곧게 온다
    SW_EXPECT_FALSE( graph.computePropagation( sw::float3( 2.0f, 0.0f, 0.0f ), sw::float3( 18.0f, 0.0f, 0.0f ) )._bRedirected );
}

/**
 * @brief [AudioOcclusionTest] 방 안의 작은 방은 부피가 작은 쪽이 그 점의 방이고, 방이 없으면 가림은 0 이다
 */
SW_TEST_CASE( AudioOcclusionTest, NestedRoomsPreferTheSmallest )
{
    sw::AudioRoomGraph graph;
    SW_EXPECT_NEAR( 0.0f, graph.computePropagation( sw::float3( 0.0f, 0.0f, 0.0f ), sw::float3( 9.0f, 0.0f, 0.0f ) )._occlusion, 1e-6f ); // 방이 없는 씬

    const uint32 hall   = graph.addRoom( sw::float3( 0.0f, 0.0f, 0.0f ), sw::float3( 20.0f, 5.0f, 20.0f ) );
    const uint32 closet = graph.addRoom( sw::float3( 0.0f, 0.0f, 0.0f ), sw::float3( 2.0f, 2.0f, 2.0f ) );
    SW_EXPECT_EQUAL( closet, AudioRoomGraphTestAccess::findRoom( graph, sw::float3( 1.0f, 0.0f, 0.0f ) ) );
    SW_EXPECT_EQUAL( hall, AudioRoomGraphTestAccess::findRoom( graph, sw::float3( 10.0f, 0.0f, 0.0f ) ) );

    SW_EXPECT_NEAR( 1.0f, graph.computePropagation( sw::float3( 1.0f, 0.0f, 0.0f ), sw::float3( 10.0f, 0.0f, 0.0f ) )._occlusion, 1e-6f ); // 이어 주는 문이 없다
    SW_EXPECT_TRUE( graph.addPortal( hall, closet, sw::float3( 2.0f, 0.0f, 0.0f ), 1.0f ) != sw::constant::invalid_index::kUint32 );
    SW_EXPECT_NEAR( 0.15f, graph.computePropagation( sw::float3( 1.0f, 0.0f, 0.0f ), sw::float3( 10.0f, 0.0f, 0.0f ) )._occlusion, 1e-5f );
    graph.clear();
    SW_EXPECT_EQUAL( uint32( 0 ), AudioRoomGraphTestAccess::getRoomCount( graph ) );
}

/**
 * @brief [AudioOcclusionTest] 씬 오디오의 가림 광선은 트레이스 채널 `Sound` 를 막는 몸만 본다(배포 설정) — 사이에 선 캐릭터는 소리를 가리지 않고 벽(Static)은 가린다
 * @details 변이: `SceneAudioSubsystem::updateOcclusion` 이 모든 층을 보면 캐릭터만 선 첫 단언이 1 이 된다.
 */
SW_TEST_CASE( AudioOcclusionTest, SceneRaysSkipCharactersAndHitWalls )
{
    sw::EngineConfig        config{};
    sw::SubsystemCollection scope{ sw::engine::EngineScopeUtil::getEngineSubsystems() };
    config._audio._occlusionChecksPerFrame = 1; // 기본 생성한 설정은 0 이라 재지 않는다
    SW_REQUIRE_TRUE( scope.registerBorrowed( &config ) );
    sw::SceneEngineSubsystems services = sw::SceneEngineSubsystems::makeFromBoundEngine();
    services._pEngineSubsystems        = &scope;

    sw::test::OfflineAudioEngine offline;
    sw::GameObjectManager        manager{ services };
    sw::SceneAudioSubsystem&     sceneAudio = manager.getSubsystem<sw::SceneAudioSubsystem>();
    sw::SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, &offline.getEngine() );

    SW_REQUIRE_NOT_NULL( manager.createGameObject( sw::hashed_string( "Listener" ) )->addComponent<sw::AudioListenerComponent>() );
    sw::AudioEmitterComponent* pEmitter = manager.createGameObject( sw::hashed_string( "Emitter" ) )->addComponent<sw::AudioEmitterComponent>();
    pEmitter->setWorldPosition( sw::float3( 10.0f, 0.0f, 0.0f ) );
    // 가운데 · 좌우(±0.4 m) 레이를 모두 덮는 정적 상자
    const auto addBox = [&manager]( const utf8* pName, float32 x, const utf8* pProfile )
    {
        sw::RigidBodyComponent* pBody = manager.createGameObject( sw::hashed_string( pName ) )->addComponent<sw::RigidBodyComponent>();
        sw::PhysicsShapeDesc3D  box;
        box._type        = sw::PhysicsShapeType3D::Box;
        box._halfExtents = sw::float3( 0.5f, 2.0f, 2.0f );
        pBody->setShape( box );
        pBody->setBodyType( sw::PhysicsBodyType::Static );
        pBody->setLayer( sw::hashed_string( pProfile ) );
        pBody->setLocalPosition( sw::float3( x, 0.0f, 0.0f ) );
    };
    addBox( "Bystander", 4.0f, "Character" );
    manager.beginPlay();
    manager.update( sw::GameSeconds{ 1.0f / 60.0f } );
    offline.renderBlocks( 1 );

    using EmitterMap              = sw::unordered_map<sw::AudioEmitterID, sw::AudioEngine::EmitterRecord>;
    const auto readOcclusionTarget = [&offline, pEmitter]()
    {
        const EmitterMap& mapEmitter = sw::test::ReflectedFieldRead::readReference<EmitterMap>( offline.getEngine(), "_mapEmitter" );
        const auto        it         = mapEmitter.find( pEmitter->getEmitterID() );
        return it != mapEmitter.end() ? it->second._state._occlusionTarget : -1.0f;
    };
    SW_EXPECT_NEAR( 0.0f, readOcclusionTarget(), 1e-6f );

    addBox( "Wall", 6.0f, "Static" );
    manager.update( sw::GameSeconds{ 1.0f / 60.0f } );
    manager.update( sw::GameSeconds{ 1.0f / 60.0f } );
    offline.renderBlocks( 1 );
    SW_EXPECT_NEAR( 1.0f, readOcclusionTarget(), 1e-6f );

    sw::SceneAudioSubsystemTestAccess::setAudioEngine( sceneAudio, nullptr );
}

SW_TEST_FILE_END()
