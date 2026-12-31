/**
 * @file TestNavSimulationState.cpp
 * @brief 리플레이 키의 내비게이션 상태(`SceneNavigationSubsystem::writeSimulationState`)를 새 씬에 되돌리면 군중 에이전트가 기록과 비트까지 같게 잇는지 봅니다. 장치 없이 돈다.
 */
#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemSimulationRestoreContext.h"

#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Navigation/Component/NavMeshObstacleComponent.h"
#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/NavMeshAsset.h"
#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Navigation/NavTestSettings.h"
#include "Unit/Engine/World/Navigation/Scene/NavBoxSourceTestComponent.h"
#include "Unit/Engine/World/Navigation/Scene/SceneNavigationSubsystemTestAccess.h"
#include "Unit/Engine/World/Scene/SceneTestNode.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestNavSimulationState )

using namespace sw;

namespace
{
    constexpr const utf8* kWrittenTransformVersionField = "_writtenTransformVersion"; ///< `NavMeshAgentComponent` 의 비공개 칸

    /** @brief 되돌리기 테스트의 바닥 모양입니다. */
    enum class NavRestoreFloor : uint8
    {
        Walled,      ///< `NavRestoreFloorTestUtil::makeWalledFloor`
        PillarField, ///< `NavRestoreFloorTestUtil::makePillarField`
    };

    struct NavRestoreFloorTestUtil
    {
        /** @brief 16 m × 16 m 바닥 가운데에 벽 하나를 세운 상자들입니다. 에이전트가 벽을 돌아가야 해 통로가 여러 폴리곤이다. */
        static vector<NavTestBox> makeWalledFloor()
        {
            return {
                NavTestBox{ float3{}, float3{ 8.0f, 0.5f, 8.0f } },
                NavTestBox{ float3{ 0.0f, 2.0f, 0.0f }, float3{ 0.5f, 2.0f, 5.0f } },
            };
        }

        /**
         * @brief 32 m × 32 m 바닥에 0.4 m 기둥을 2 m 간격(16 × 16)으로 세운 상자들입니다. 구석에서 맞은편 구석까지의 탐색이 폴리곤 수백 개를 펼친다.
         * @details 군중 안의 첫 탐색(반복 20)과 Detour 가 갱신마다 더 도는 반복 100 을 넘겨야 키를 뜰 때 탐색이 반쯤 돈 채로 남는다(테스트가 그것을 먼저 확인한다).
         */
        static vector<NavTestBox> makePillarField()
        {
            vector<NavTestBox> listBox{
                NavTestBox{ float3{}, float3{ 16.0f, 0.5f, 16.0f } }
            };
            for ( int32 row = 0; row < 16; ++row )
            {
                for ( int32 column = 0; column < 16; ++column )
                {
                    // 기둥은 홀수 자리(±1, ±3 … ±15)에 서고 에이전트는 짝수 자리에 선다.
                    const float3 center{ static_cast<float32>( column * 2 - 15 ), 2.0f, static_cast<float32>( row * 2 - 15 ) };
                    listBox.push_back( NavTestBox{ center, float3{ 0.2f, 2.0f, 0.2f } } );
                }
            }
            return listBox;
        }
    };

    /** @brief 에이전트 하나의 한 틱 결과입니다. */
    struct AgentSample
    {
        float3 _position{};
        float3 _velocity{};
    };

    /** @brief 바닥 씬 하나 — 내비메시를 마련하고 에이전트를 세운다. 기록 쪽과 되돌린 쪽이 같은 모양으로 하나씩 든다. */
    struct NavRestoreWorld
    {
        static constexpr float32 kDeltaTime = 1.0f / 30.0f;

        Scene                          _scene{ "NavRestore" };
        vector<NavMeshAgentComponent*> _listAgent;
        uint32                         _maxCrowdAgentCount{ NavAgentTypeDef{}._maxCrowdAgentCount }; ///< `prepare` 앞에서 바꾼다

        static SceneDocument makeDocument()
        {
            SceneDocument doc{};
            doc._name   = "NavRestore";
            doc._bValid = true;
            doc._listGameObjectNode.push_back( test::SceneTestNode::make( 1, "Ground", "0,0,0", {}, "<NavMeshSurfaceComponent _geometrySource=\"Both\" />" ) );
            return doc;
        }

        static NavMeshSettings makeSettings( uint32 pathSearchIterationsPerUpdate, NavObstacleMode obstacleMode, uint32 maxConcurrentTileBakeCount )
        {
            NavMeshSettings  settings                = test::NavTestSettings::makeSingleAgent();
            NavAgentTypeDef& agentType               = settings._listAgentType[0];
            agentType._pathSearchIterationsPerUpdate = pathSearchIterationsPerUpdate;
            agentType._obstacleMode                  = obstacleMode;
            settings._maxConcurrentTileBakeCount     = maxConcurrentTileBakeCount;
            return settings;
        }

        /** @brief 씬을 세우고 내비메시를 굽습니다. 실패하면 false 입니다. */
        bool prepare( NavRestoreFloor floor = NavRestoreFloor::Walled, uint32 pathSearchIterationsPerUpdate = NavAgentTypeDef{}._pathSearchIterationsPerUpdate,
                      NavObstacleMode obstacleMode = NavObstacleMode::RebakeTiles, uint32 maxConcurrentTileBakeCount = NavMeshSettings{}._maxConcurrentTileBakeCount )
        {
            if ( _scene.instantiate( makeDocument() ) == false )
                return false;
            NavBoxSourceTestComponent::attach( getObjects().findGameObjectByName( hashed_string{ "Ground" } ),
                                               floor == NavRestoreFloor::PillarField ? NavRestoreFloorTestUtil::makePillarField() : NavRestoreFloorTestUtil::makeWalledFloor() );
            NavMeshSettings settings                       = makeSettings( pathSearchIterationsPerUpdate, obstacleMode, maxConcurrentTileBakeCount );
            settings._listAgentType[0]._maxCrowdAgentCount = _maxCrowdAgentCount;
            getNavigation().setSettings( settings );
            return SceneNavigationSubsystemTestAccess::ensureNavMesh( getNavigation(), settings._defaultAgentType ) != nullptr;
        }

        /** @brief 이름 붙은 오브젝트에 씬 컴포넌트 · 에이전트(`Transform` 방식)를 붙입니다. */
        NavMeshAgentComponent* spawnAgent( const utf8* pName, const float3& position, const float3& rotation )
        {
            GameObject* pObject = getObjects().createGameObject( hashed_string{ pName } );
            if ( pObject == nullptr )
                return nullptr;
            SceneComponent* pScene = pObject->addComponent<SceneComponent>();
            pScene->setWorldPosition( position );
            pScene->setLocalRotation( rotation );
            NavMeshAgentComponent* pAgent = pObject->addComponent<NavMeshAgentComponent>();
            pAgent->setMaxSpeed( 3.0f );
            _listAgent.push_back( pAgent );
            return pAgent;
        }

        /** @brief 상자 장애물 하나를 세웁니다(반 크기 @p halfExtents, 발자국 가운데 @p position). */
        NavMeshObstacleComponent* spawnObstacle( const utf8* pName, const float3& position, const float3& halfExtents )
        {
            GameObject* pObject = getObjects().createGameObject( hashed_string{ pName } );
            if ( pObject == nullptr )
                return nullptr;
            pObject->addComponent<SceneComponent>()->setWorldPosition( position );
            NavMeshObstacleComponent* pObstacle = pObject->addComponent<NavMeshObstacleComponent>();
            pObstacle->setHalfExtents( halfExtents );
            return pObstacle;
        }

        /** @brief 지금 내비메시의 변경 번호입니다(장애물 캐시가 타일을 하나 지을 때마다 오른다). */
        uint32 getNavMeshRevision() const
        {
            const INavMesh* pNavMesh = getNavigation().findNavMesh( hashed_string{ "Walker" } );
            return pNavMesh != nullptr ? pNavMesh->getRevision() : 0;
        }

        /** @brief 내비게이션 갱신 한 번(갱신 → 결과 쓰기 — 매니저의 `Navigation` · `FlushPostAnimation` 단계 차례)입니다. */
        void step()
        {
            getNavigation().update( GameSeconds{ kDeltaTime } );
            getNavigation().completeFrameJob();
        }

        void collectSamples( vector<AgentSample>& inoutListSample ) const
        {
            for ( const NavMeshAgentComponent* pAgent : _listAgent )
            {
                inoutListSample.push_back( AgentSample{ pAgent->getAgentPosition(), pAgent->getVelocity() } );
            }
        }

        GameObjectManager&        getObjects() const { return *_scene.getObjectManager(); }
        SceneNavigationSubsystem& getNavigation() const { return getObjects().getSubsystem<SceneNavigationSubsystem>(); }

        static bool isSameBits( const float3& lhs, const float3& rhs ) { return Memory::compare( &lhs, &rhs, sizeof( float3 ) ) == 0; }
    };

    /** @brief 걷는 에이전트 둘의 키를 뜨고, 같은 이름의 에이전트 둘을 세운 되돌릴 씬을 마련합니다(되돌리기 전). */
    struct NavRestorePair
    {
        NavRestoreWorld               _recorded;
        NavRestoreWorld               _restored;
        vector<uint8>                 _bytes;
        unordered_map<uint64, uint64> _mapObjectID;

        bool prepare()
        {
            const utf8* arrName[2] = { "Walker0", "Walker1" };
            if ( _recorded.prepare() == false || _restored.prepare() == false )
                return false;
            for ( uint32 agentIndex = 0; agentIndex < 2; ++agentIndex )
            {
                const float32 z = agentIndex == 0 ? -1.0f : 1.0f;
                if ( _recorded.spawnAgent( arrName[agentIndex], float3{ -6.0f, 0.5f, z }, float3{} ) == nullptr )
                    return false;
            }
            _recorded.getObjects().beginPlay();
            _recorded.step();
            for ( NavMeshAgentComponent* pAgent : _recorded._listAgent )
            {
                pAgent->setDestination( float3{ 6.0f, 0.5f, 0.0f } );
            }
            for ( uint32 tick = 0; tick < 10; ++tick )
            {
                _recorded.step();
            }
            if ( _recorded.getNavigation().writeSimulationState( _bytes ) == false )
                return false;
            for ( uint32 agentIndex = 0; agentIndex < 2; ++agentIndex )
            {
                NavMeshAgentComponent* pAgent = _restored.spawnAgent( arrName[agentIndex], float3{ -6.0f, 0.5f, 0.0f }, float3{} );
                if ( pAgent == nullptr )
                    return false;
                _mapObjectID.emplace( _recorded._listAgent[agentIndex]->getOwner().getObjectID(), pAgent->getOwner().getObjectID() );
            }
            _restored.getObjects().beginPlay();
            return true;
        }

        bool restore( const vector<uint8>& bytes ) { return _restored.getNavigation().restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SubsystemSimulationRestoreContext{ _mapObjectID } ); }
    };

    /** @brief 키를 뜨기 직전, 다음 내비게이션 갱신 앞에 일어난 일입니다. */
    enum class NavKeyPending : uint8
    {
        Warp,         ///< 키를 뜨는 쪽이 `warp` 를 걸었다
        Destination,  ///< 새 목적지를 걸었다
        Push,         ///< 바깥이 오브젝트를 밀었다
        Teleport,     ///< 바깥이 오브젝트를 순간이동했다
        RestoredWarp, ///< 뜬 쪽은 아무 일 없고, 되돌릴 쪽이 입히기 전에 `warp` 를 걸었다(키가 덮는다)
    };

    struct NavKeyPendingTestUtil
    {
        static void apply( NavMeshAgentComponent& agent, NavKeyPending pending )
        {
            SceneComponent* pScene = agent.getOwner().getPrimarySceneComponent();
            const float3    moved  = pScene->getWorldPosition() + float3{ 0.0f, 0.0f, 0.3f };
            const float3    aside{ -6.0f, 0.5f, 4.0f };
            switch ( pending )
            {
                case NavKeyPending::Warp:
                case NavKeyPending::RestoredWarp:
                {
                    agent.warp( aside );
                    break;
                }
                case NavKeyPending::Destination:
                {
                    agent.setDestination( aside );
                    break;
                }
                case NavKeyPending::Push:
                {
                    pScene->setWorldPosition( moved );
                    break;
                }
                case NavKeyPending::Teleport:
                {
                    pScene->teleportTo( moved );
                    break;
                }
            }
        }
    };

    /**
     * @brief 기둥 숲(`NavRestoreFloorTestUtil::makePillarField`)을 x = 12.3 의 벽으로 막은 내비메시와 에이전트 하나의 군중입니다. 타일을 갱신 사이에 직접 다시 끼운다.
     * @details 목적지는 벽 너머라 탐색이 벽 앞까지 모두 펼친 뒤 부분 경로로 끝난다. 타일 경계(원점 -16, 9.6 m)는 x = 12.8 이라 벽 앞과 목적지는 서로 다른 타일이다.
     */
    struct BlockedPathWorld
    {
        const float3          _start{ -14.0f, 0.5f, -14.0f };
        const float3          _goal{ 14.0f, 0.5f, 14.0f };
        unique_ptr<INavMesh>  _pNavMesh;
        vector<NavTileData>   _listTile;
        unique_ptr<INavCrowd> _pCrowd; ///< 내비메시보다 먼저 놓는다
        NavCrowdAgentID       _agentID{};
        float3                _pathEnd{}; ///< 부분 경로가 끝나는 벽 앞

        bool prepare( uint32 pathSearchIterationsPerUpdate )
        {
            const NavMeshSettings  settings  = NavRestoreWorld::makeSettings( pathSearchIterationsPerUpdate, NavObstacleMode::RebakeTiles, NavMeshSettings{}._maxConcurrentTileBakeCount );
            const NavAgentTypeDef& agentType = settings._listAgentType[0];
            NavMeshGeometry        geometry;
            NavBoxSourceTestComponent::addBoxes( NavRestoreFloorTestUtil::makePillarField(), 0, geometry );
            if ( geometry.addBox( float3{ 0.2f, 2.0f, 16.0f }, float4x4::makeTranslation( float3{ 12.3f, 2.0f, 0.0f } ), 0 ) == false )
                return false;
            _pNavMesh = NavMeshBackend::createNavMesh();
            if ( _pNavMesh->initialize( agentType, settings, NavMeshAsset::computeBakeBounds( geometry ) ) == false || NavMeshAsset::bakeAllTiles( *_pNavMesh, geometry ) == false )
                return false;
            _pNavMesh->collectTiles( _listTile );
            const NavQueryFilter filter = settings.makeDefaultFilter();
            NavPath              path;
            if ( _pNavMesh->findPath( _start, _goal, float3{ 1.0f, 2.0f, 1.0f }, filter, path ) != NavPathStatus::Partial )
                return false;
            _pathEnd = path._listPoint.back();
            _pCrowd  = _pNavMesh->createCrowd( agentType._maxCrowdAgentCount, 1.0f );
            if ( _pCrowd == nullptr )
                return false;
            _pCrowd->setQueryFilter( filter );
            _agentID = _pCrowd->addAgent( _start, NavCrowdAgentParams{}, NavCrowdAgentID{} );
            return _agentID != NavCrowdAgentID{} && _pCrowd->requestMoveTarget( _agentID, _goal );
        }

        int2 findTileAt( const float3& position ) const
        {
            const NavTileGrid& grid = _pNavMesh->getTileGrid();
            return int2{ static_cast<int32>( ( position._x - grid._origin._x ) / grid._tileWorldSize ), static_cast<int32>( ( position._z - grid._origin._z ) / grid._tileWorldSize ) };
        }

        /** @brief @p position 의 타일을 같은 바이트로 다시 끼웁니다 — 모양은 그대로이고 폴리곤 참조만 바뀐다. */
        bool replaceTileAt( const float3& position )
        {
            const int2 at = findTileAt( position );
            for ( const NavTileData& tile : _listTile )
            {
                if ( tile._tileX == at._x && tile._tileZ == at._y )
                    return _pNavMesh->replaceTile( tile );
            }
            return false;
        }

        NavCrowdAgentState getAgentState() const
        {
            NavCrowdAgentState state{};
            SW_EXPECT_TRUE( _pCrowd->tryGetAgentState( _agentID, state ) );
            return state;
        }
    };
} // namespace

/**
 * @brief [NavSimulationStateTest] 결함: 리플레이 키가 군중 상태를 싣지 않아 되돌린 에이전트가 경로를 처음부터 찾고 속도 0 에서 출발했다(키 뒤 적이 쫓는 틱에서 재생이 갈렸다)
 *        — 걷는 중에 뜬 상태를 새 씬에 되돌리면 다음 틱들의 자리 · 속도가 기록과 비트까지 같다
 * @details 두 에이전트가 벽 양쪽에서 엇갈려 걸어 통로 · 지역 경계 · 이웃 회피가 모두 상태를 쓴다. 되돌린 씬은 내비메시를 새로 굽고 에이전트를 새로 세운다(키 복원과 같다).
 */
SW_TEST_CASE( NavSimulationStateTest, RestoredCrowdContinuesBitExact )
{
    constexpr uint32 kWarmTicks   = 20;
    constexpr uint32 kVerifyTicks = 45;
    const float3     arrStart[2]  = {
        float3{-6.0f, 0.5f, -1.0f},
        float3{ 6.0f, 0.5f,  1.0f}
    };
    const float3 arrGoal[2] = {
        float3{ 6.0f, 0.5f, -1.5f},
        float3{-6.0f, 0.5f,  1.5f}
    };
    const utf8* arrName[2] = { "Walker0", "Walker1" };

    NavRestoreWorld recorded;
    SW_REQUIRE_TRUE( recorded.prepare() );
    for ( uint32 agentIndex = 0; agentIndex < 2; ++agentIndex )
    {
        SW_REQUIRE_NOT_NULL( recorded.spawnAgent( arrName[agentIndex], arrStart[agentIndex], float3{} ) );
    }
    recorded.getObjects().beginPlay();
    recorded.step();
    for ( uint32 agentIndex = 0; agentIndex < 2; ++agentIndex )
    {
        recorded._listAgent[agentIndex]->setDestination( arrGoal[agentIndex] );
    }
    for ( uint32 tick = 0; tick < kWarmTicks; ++tick )
    {
        recorded.step();
    }
    for ( const NavMeshAgentComponent* pAgent : recorded._listAgent )
    {
        SW_REQUIRE_TRUE( pAgent->getMoveStatus() == NavMoveStatus::Moving );
        SW_REQUIRE_TRUE( pAgent->getVelocity().getLength() > 0.5f ); // 걷는 중에 뜬다 — 멈춘 상태는 비교할 것이 없다
    }

    // 키: 씬 스냅숏이 싣는 오브젝트 자리 · 회전과 내비게이션 상태.
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( recorded.getNavigation().writeSimulationState( bytes ) );
    float3 arrKeyPosition[2]{};
    float3 arrKeyRotation[2]{};
    for ( uint32 agentIndex = 0; agentIndex < 2; ++agentIndex )
    {
        const SceneComponent* pScene = recorded._listAgent[agentIndex]->getOwner().getPrimarySceneComponent();
        arrKeyPosition[agentIndex]   = pScene->getWorldPosition();
        arrKeyRotation[agentIndex]   = pScene->getLocalRotation();
    }
    vector<AgentSample> listRecorded;
    for ( uint32 tick = 0; tick < kVerifyTicks; ++tick )
    {
        recorded.step();
        recorded.collectSamples( listRecorded );
    }

    NavRestoreWorld restored;
    SW_REQUIRE_TRUE( restored.prepare() );
    unordered_map<uint64, uint64> mapObjectID;
    for ( uint32 agentIndex = 0; agentIndex < 2; ++agentIndex )
    {
        NavMeshAgentComponent* pAgent = restored.spawnAgent( arrName[agentIndex], arrKeyPosition[agentIndex], arrKeyRotation[agentIndex] );
        SW_REQUIRE_NOT_NULL( pAgent );
        mapObjectID.emplace( recorded._listAgent[agentIndex]->getOwner().getObjectID(), pAgent->getOwner().getObjectID() );
    }
    restored.getObjects().beginPlay();
    SW_REQUIRE_TRUE( restored.getNavigation().restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SubsystemSimulationRestoreContext{ mapObjectID } ) );
    vector<AgentSample> listRestored;
    for ( uint32 tick = 0; tick < kVerifyTicks; ++tick )
    {
        restored.step();
        restored.collectSamples( listRestored );
    }

    SW_REQUIRE_EQUAL( listRecorded.size(), listRestored.size() );
    for ( size_t sampleIndex = 0; sampleIndex < listRecorded.size(); ++sampleIndex )
    {
        SW_EXPECT_TRUE( NavRestoreWorld::isSameBits( listRecorded[sampleIndex]._position, listRestored[sampleIndex]._position ) );
        SW_EXPECT_TRUE( NavRestoreWorld::isSameBits( listRecorded[sampleIndex]._velocity, listRestored[sampleIndex]._velocity ) );
    }
}

/** @brief [NavSimulationStateTest] 결함: 상태 바이트에 판 표지가 없어 칸이 바뀐 옛 키를 길이로만 걸렀다 — 판이 다른 키는 읽지 않고 거절한다 */
SW_TEST_CASE( NavSimulationStateTest, StateOfAnotherVersionIsRefused )
{
    SW_EXPECT_LOG( "Format.HeadRefused" );
    NavRestorePair pair;
    SW_REQUIRE_TRUE( pair.prepare() );
    vector<uint8> other = pair._bytes;
    SW_REQUIRE_TRUE( other.size() > 8u );
    other[4] = static_cast<uint8>( other[4] + 1u ); // 판(머리의 둘째 uint32)
    SW_EXPECT_FALSE( pair.restore( other ) );
    for ( const NavMeshAgentComponent* pAgent : pair._restored._listAgent )
    {
        SW_EXPECT_FALSE( pAgent->hasDestination() );
    }
    SW_EXPECT_TRUE( pair.restore( pair._bytes ) );
}

/** @brief [NavSimulationStateTest] 결함: 가운데 에이전트에서 바이트가 깨지면 앞 에이전트는 이미 키의 상태로 바뀐 채 false 였다 — 이제 하나도 바꾸지 않는다 */
SW_TEST_CASE( NavSimulationStateTest, BrokenStateLeavesEveryAgentUnchanged )
{
    SW_EXPECT_LOG( "SceneNavigationSubsystem.SimulationStateUnread" );
    NavRestorePair pair;
    SW_REQUIRE_TRUE( pair.prepare() );
    vector<uint8> cut = pair._bytes;
    cut.pop_back(); // 마지막 에이전트의 꼬리만 깨진다
    SW_EXPECT_FALSE( pair.restore( cut ) );
    for ( const NavMeshAgentComponent* pAgent : pair._restored._listAgent )
    {
        SW_EXPECT_FALSE( pAgent->hasDestination() );
        SW_EXPECT_TRUE( pAgent->getMoveStatus() != NavMoveStatus::Moving );
    }
}

/** @brief [NavSimulationStateTest] 결함: 키 복원 뒤 첫 갱신 앞에 AI 가 새로 건 목적지를 군중에 다시 넣는 갈래가 버려, 키의 옛 목표를 계속 쫓았다 */
SW_TEST_CASE( NavSimulationStateTest, DestinationSetAfterRestoreIsRequested )
{
    NavRestorePair pair;
    SW_REQUIRE_TRUE( pair.prepare() );
    SW_REQUIRE_TRUE( pair.restore( pair._bytes ) );
    for ( NavMeshAgentComponent* pAgent : pair._restored._listAgent )
    {
        pAgent->setDestination( float3{ -7.5f, 0.5f, 0.0f } ); // 키의 목적지(+x)와 반대쪽(바닥은 x ±8)
    }
    for ( uint32 tick = 0; tick < 5; ++tick )
    {
        pair._restored.step();
    }
    for ( const NavMeshAgentComponent* pAgent : pair._restored._listAgent )
    {
        SW_EXPECT_TRUE( pAgent->getDesiredVelocity()._x < 0.0f );
    }
}

/**
 * @brief [NavSimulationStateTest] 결함: 다음 갱신을 기다리는 순간이동 · 목적지 요청 · 바깥 이동이 키에 실리지 않아 기록 쪽만 했다
 *        — 키를 뜨기 직전의 일이 되돌린 쪽에서도 일어나 다음 틱들의 자리 · 속도가 기록과 비트까지 같다
 */
SW_TEST_CASE( NavSimulationStateTest, RequestsPendingAtTheKeyAreApplied )
{
    constexpr uint32 kVerifyTicks = 20;
    for ( const NavKeyPending pending : { NavKeyPending::Warp, NavKeyPending::Destination, NavKeyPending::Push, NavKeyPending::Teleport, NavKeyPending::RestoredWarp } )
    {
        NavRestoreWorld recorded;
        SW_REQUIRE_TRUE( recorded.prepare() );
        NavMeshAgentComponent* pRecorded = recorded.spawnAgent( "Walker0", float3{ -6.0f, 0.5f, -1.0f }, float3{} );
        SW_REQUIRE_NOT_NULL( pRecorded );
        recorded.getObjects().beginPlay();
        recorded.step();
        pRecorded->setDestination( float3{ 6.0f, 0.5f, -1.5f } );
        for ( uint32 tick = 0; tick < 10; ++tick )
        {
            recorded.step();
        }
        if ( pending != NavKeyPending::RestoredWarp )
            NavKeyPendingTestUtil::apply( *pRecorded, pending );

        vector<uint8> bytes;
        SW_REQUIRE_TRUE( recorded.getNavigation().writeSimulationState( bytes ) );
        const SceneComponent* pRecordedScene = pRecorded->getOwner().getPrimarySceneComponent();
        const float3          keyPosition    = pRecordedScene->getWorldPosition();
        const float3          keyRotation    = pRecordedScene->getLocalRotation();
        vector<AgentSample>   listRecorded;
        for ( uint32 tick = 0; tick < kVerifyTicks; ++tick )
        {
            recorded.step();
            recorded.collectSamples( listRecorded );
        }

        NavRestoreWorld restored;
        SW_REQUIRE_TRUE( restored.prepare() );
        NavMeshAgentComponent* pRestored = restored.spawnAgent( "Walker0", keyPosition, keyRotation );
        SW_REQUIRE_NOT_NULL( pRestored );
        unordered_map<uint64, uint64> mapObjectID;
        mapObjectID.emplace( pRecorded->getOwner().getObjectID(), pRestored->getOwner().getObjectID() );
        restored.getObjects().beginPlay();
        if ( pending == NavKeyPending::RestoredWarp )
            NavKeyPendingTestUtil::apply( *pRestored, pending );
        SW_REQUIRE_TRUE( restored.getNavigation().restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SubsystemSimulationRestoreContext{ mapObjectID } ) );
        vector<AgentSample> listRestored;
        for ( uint32 tick = 0; tick < kVerifyTicks; ++tick )
        {
            restored.step();
            restored.collectSamples( listRestored );
        }

        SW_REQUIRE_EQUAL( listRecorded.size(), listRestored.size() );
        for ( size_t sampleIndex = 0; sampleIndex < listRecorded.size(); ++sampleIndex )
        {
            SW_EXPECT_TRUE( NavRestoreWorld::isSameBits( listRecorded[sampleIndex]._position, listRestored[sampleIndex]._position ) );
            SW_EXPECT_TRUE( NavRestoreWorld::isSameBits( listRecorded[sampleIndex]._velocity, listRestored[sampleIndex]._velocity ) );
        }
    }
}

/**
 * @brief [NavSimulationStateTest] 결함: 군중 경로 줄의 탐색이 반쯤 돈 채로 키를 뜨면 되돌린 쪽은 처음부터 다시 찾아 결과를 늦게 받았다(줄 예산이 작을수록 재생이 갈렸다)
 *        — 키를 뜨고 입힌 뒤 첫 갱신이 두 쪽 줄을 같은 빈 줄에서 다시 세우므로 다음 틱들의 자리 · 속도가 기록과 비트까지 같다
 * @details 기둥 숲을 구석에서 맞은편 구석으로 가로지르는 탐색 둘을 걸고, 줄 예산을 반복 1 로 줄여 탐색이 여러 갱신에 걸치게 한다. 키를 뜰 때 탐색이 남아 있는지 먼저 확인한다.
 */
SW_TEST_CASE( NavSimulationStateTest, RestoredCrowdRestartsUnfinishedPathSearchesBitExact )
{
    constexpr uint32 kPathSearchIterations = 1;
    constexpr uint32 kVerifyTicks          = 60;
    const float3     arrStart[2]           = {
        float3{-14.0f, 0.5f, -14.0f},
        float3{ 14.0f, 0.5f,  14.0f}
    };
    const float3 arrGoal[2] = {
        float3{ 14.0f, 0.5f,  14.0f},
        float3{-14.0f, 0.5f, -14.0f}
    };
    const utf8*         arrName[2] = { "Walker0", "Walker1" };
    const hashed_string agentType{ "Walker" };

    NavRestoreWorld recorded;
    SW_REQUIRE_TRUE( recorded.prepare( NavRestoreFloor::PillarField, kPathSearchIterations ) );
    for ( uint32 agentIndex = 0; agentIndex < 2; ++agentIndex )
    {
        SW_REQUIRE_NOT_NULL( recorded.spawnAgent( arrName[agentIndex], arrStart[agentIndex], float3{} ) );
    }
    recorded.getObjects().beginPlay();
    recorded.step();
    for ( uint32 agentIndex = 0; agentIndex < 2; ++agentIndex )
    {
        recorded._listAgent[agentIndex]->setDestination( arrGoal[agentIndex] );
    }
    recorded.step(); // 목적지를 군중에 넣고 줄에 세운다. Detour 가 반복 100 만 돌린 채 갱신이 끝난다
    const INavCrowd* pRecordedCrowd = SceneNavigationSubsystemTestAccess::findCrowd( recorded.getNavigation(), agentType );
    SW_REQUIRE_NOT_NULL( pRecordedCrowd );
    SW_REQUIRE_TRUE( pRecordedCrowd->getPendingPathSearchCount() > 0 ); // 탐색이 이미 끝났으면 이 테스트는 결함 자리를 지나지 않는다

    vector<uint8> bytes;
    SW_REQUIRE_TRUE( recorded.getNavigation().writeSimulationState( bytes ) );
    float3 arrKeyPosition[2]{};
    float3 arrKeyRotation[2]{};
    for ( uint32 agentIndex = 0; agentIndex < 2; ++agentIndex )
    {
        const SceneComponent* pScene = recorded._listAgent[agentIndex]->getOwner().getPrimarySceneComponent();
        arrKeyPosition[agentIndex]   = pScene->getWorldPosition();
        arrKeyRotation[agentIndex]   = pScene->getLocalRotation();
    }
    vector<AgentSample> listRecorded;
    for ( uint32 tick = 0; tick < kVerifyTicks; ++tick )
    {
        recorded.step();
        recorded.collectSamples( listRecorded );
    }

    NavRestoreWorld restored;
    SW_REQUIRE_TRUE( restored.prepare( NavRestoreFloor::PillarField, kPathSearchIterations ) );
    unordered_map<uint64, uint64> mapObjectID;
    for ( uint32 agentIndex = 0; agentIndex < 2; ++agentIndex )
    {
        NavMeshAgentComponent* pAgent = restored.spawnAgent( arrName[agentIndex], arrKeyPosition[agentIndex], arrKeyRotation[agentIndex] );
        SW_REQUIRE_NOT_NULL( pAgent );
        mapObjectID.emplace( recorded._listAgent[agentIndex]->getOwner().getObjectID(), pAgent->getOwner().getObjectID() );
    }
    restored.getObjects().beginPlay();
    SW_REQUIRE_TRUE( restored.getNavigation().restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SubsystemSimulationRestoreContext{ mapObjectID } ) );
    vector<AgentSample> listRestored;
    for ( uint32 tick = 0; tick < kVerifyTicks; ++tick )
    {
        restored.step();
        restored.collectSamples( listRestored );
    }

    SW_REQUIRE_EQUAL( listRecorded.size(), listRestored.size() );
    for ( size_t sampleIndex = 0; sampleIndex < listRecorded.size(); ++sampleIndex )
    {
        SW_EXPECT_TRUE( NavRestoreWorld::isSameBits( listRecorded[sampleIndex]._position, listRestored[sampleIndex]._position ) );
        SW_EXPECT_TRUE( NavRestoreWorld::isSameBits( listRecorded[sampleIndex]._velocity, listRestored[sampleIndex]._velocity ) );
    }
}

/**
 * @brief [NavSimulationStateTest] 결함: 키 복원은 에이전트를 모두 빼고 등록 차례로 다시 넣어 기록 쪽 군중 슬롯을 당겨 채웠다. Detour 는 슬롯 차례로 돌며
 *        경로 요청 줄 · 위상 최적화의 동률을 가르고 빈 슬롯은 뒤에 든 에이전트가 채우므로, 키 뒤에 든 적부터 차례가 갈렸다 — 되돌린 군중의 슬롯이 빈 자리까지 기록과 같다
 * @details 기록 쪽: A · B · D 가 슬롯 0 · 1 · 2 에 들고 A 가 꺼져 슬롯 0 이 빈 채로 키를 뜬다. 두 쪽 모두 키 뒤에 E 를 세우면 빈 슬롯 0 에 들어야 한다.
 *          등록 차례로 넣으면 되돌린 쪽은 B · D 가 0 · 1 에 들고 E 가 2 에 든다(상대 차례만 지켜도 같다). 목적지가 없어 에이전트는 서 있고, 슬롯의 자리로 누가 들었는지 가린다.
 */
SW_TEST_CASE( NavSimulationStateTest, RestoredCrowdKeepsRecordedSlots )
{
    const hashed_string agentType{ "Walker" };
    const float3        positionA{ -6.0f, 0.5f, 4.0f };
    const float3        positionB{ 6.0f, 0.5f, 1.0f };
    const float3        positionD{ 6.0f, 0.5f, -3.0f };
    const float3        positionE{ -6.0f, 0.5f, -2.0f };
    // 슬롯에 든 에이전트가 @p position 에 서 있으면 true 입니다(빈 슬롯은 false).
    const auto isSlotAt = [&agentType]( const NavRestoreWorld& world, int32 slot, const float3& position )
    {
        const INavCrowd*   pCrowd = SceneNavigationSubsystemTestAccess::findCrowd( world.getNavigation(), agentType );
        NavCrowdAgentState state{};
        const bool         bFound = pCrowd != nullptr && pCrowd->tryGetAgentState( NavCrowdAgentID{ slot }, state );
        const float32      dx     = state._position._x - position._x;
        const float32      dz     = state._position._z - position._z;
        return bFound && dx * dx + dz * dz < 0.25f;
    };
    // 플레이 중에 E 를 세워 씬 프레임의 시작 단계처럼 합치고 시작한 뒤 한 번 갱신한다.
    const auto spawnLateAgent = [&positionE]( NavRestoreWorld& world )
    {
        NavMeshAgentComponent* pAgent = world.spawnAgent( "WalkerE", positionE, float3{} );
        world.getObjects().mergePendingAdds();
        (void)world.getObjects().dispatchPendingBeginPlay();
        world.step();
        return pAgent != nullptr;
    };

    NavRestoreWorld recorded;
    SW_REQUIRE_TRUE( recorded.prepare() );
    NavMeshAgentComponent* pRecordedA = recorded.spawnAgent( "WalkerA", positionA, float3{} );
    NavMeshAgentComponent* pRecordedB = recorded.spawnAgent( "WalkerB", positionB, float3{} );
    NavMeshAgentComponent* pRecordedD = recorded.spawnAgent( "WalkerD", positionD, float3{} );
    SW_REQUIRE_NOT_NULL( pRecordedA );
    SW_REQUIRE_NOT_NULL( pRecordedB );
    SW_REQUIRE_NOT_NULL( pRecordedD );
    recorded.getObjects().beginPlay();
    recorded.step();
    pRecordedA->getOwner().setActive( false );
    recorded.step();
    SW_REQUIRE_FALSE( isSlotAt( recorded, 0, positionA ) ); // A 가 빠져 슬롯 0 이 비었다. 아니면 이 테스트는 결함 자리를 지나지 않는다
    SW_REQUIRE_TRUE( isSlotAt( recorded, 1, positionB ) );
    SW_REQUIRE_TRUE( isSlotAt( recorded, 2, positionD ) );

    vector<uint8> bytes;
    SW_REQUIRE_TRUE( recorded.getNavigation().writeSimulationState( bytes ) );
    SW_REQUIRE_TRUE( spawnLateAgent( recorded ) );
    SW_REQUIRE_TRUE( isSlotAt( recorded, 0, positionE ) );

    NavRestoreWorld restored;
    SW_REQUIRE_TRUE( restored.prepare() );
    NavMeshAgentComponent* pRestoredB = restored.spawnAgent( "WalkerB", positionB, float3{} );
    NavMeshAgentComponent* pRestoredD = restored.spawnAgent( "WalkerD", positionD, float3{} );
    SW_REQUIRE_NOT_NULL( pRestoredB );
    SW_REQUIRE_NOT_NULL( pRestoredD );
    unordered_map<uint64, uint64> mapObjectID;
    mapObjectID.emplace( pRecordedB->getOwner().getObjectID(), pRestoredB->getOwner().getObjectID() );
    mapObjectID.emplace( pRecordedD->getOwner().getObjectID(), pRestoredD->getOwner().getObjectID() );
    restored.getObjects().beginPlay();
    SW_REQUIRE_TRUE( restored.getNavigation().restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SubsystemSimulationRestoreContext{ mapObjectID } ) );
    restored.step();
    SW_EXPECT_TRUE( isSlotAt( restored, 1, positionB ) );
    SW_EXPECT_TRUE( isSlotAt( restored, 2, positionD ) );
    SW_REQUIRE_TRUE( spawnLateAgent( restored ) );
    SW_EXPECT_TRUE( isSlotAt( restored, 0, positionE ) );
}

/**
 * @brief [NavSimulationStateTest] 결함: 장애물 캐시(Detour `dtTileCache`)는 다시 지을 타일 줄을 갱신마다 하나씩 줄이는데 이 줄이 키에 실리지 않았다.
 *        기록 쪽은 남은 타일만 이어 짓고 되돌린 쪽은 장애물을 처음부터 다시 넣어 같은 틱의 내비메시가 달랐다
 *        — 키를 뜨고 입힌 뒤 첫 갱신이 두 쪽 모두 줄을 남김없이 지어 같은 내비메시에서 잇는다
 * @details 바닥 타일 경계(9.6 m 타일, 원점 -8 이라 1.6 m)에 걸친 상자 하나가 타일 넷에 닿는다. 견줌 씬이 두 갱신 뒤에도 지을 타일이 남는지 먼저 확인한다.
 */
SW_TEST_CASE( NavSimulationStateTest, ObstacleCacheRebuildsFinishOnFirstUpdateAfterKey )
{
    const float3 obstaclePosition{ 1.6f, 0.5f, 1.6f };
    const float3 obstacleHalfExtents{ 0.8f, 1.0f, 0.8f };
    const auto   prepareWorld = [&]( NavRestoreWorld& world )
    {
        if ( world.prepare( NavRestoreFloor::Walled, NavAgentTypeDef{}._pathSearchIterationsPerUpdate, NavObstacleMode::TileCache ) == false ||
             world.spawnObstacle( "Crate", obstaclePosition, obstacleHalfExtents ) == nullptr )
            return false;
        world.getObjects().beginPlay();
        return true;
    };

    NavRestoreWorld control;
    SW_REQUIRE_TRUE( prepareWorld( control ) );
    control.step(); // 장애물을 넣고 타일 하나를 짓는다
    control.step();
    const uint32 controlRevision = control.getNavMeshRevision();
    control.step();
    SW_REQUIRE_TRUE( control.getNavMeshRevision() > controlRevision ); // 두 갱신 뒤에 지을 타일이 없으면 이 테스트는 결함 자리를 지나지 않는다

    NavRestoreWorld recorded;
    SW_REQUIRE_TRUE( prepareWorld( recorded ) );
    recorded.step();
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( recorded.getNavigation().writeSimulationState( bytes ) );
    recorded.step();
    const uint32 recordedRevision = recorded.getNavMeshRevision();
    recorded.step();
    SW_EXPECT_EQUAL( recorded.getNavMeshRevision(), recordedRevision );

    NavRestoreWorld restored;
    SW_REQUIRE_TRUE( prepareWorld( restored ) );
    SW_REQUIRE_TRUE( restored.getNavigation().restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SubsystemSimulationRestoreContext{ unordered_map<uint64, uint64>{} } ) );
    restored.step();
    const uint32 restoredRevision = restored.getNavMeshRevision();
    restored.step();
    SW_EXPECT_EQUAL( restored.getNavMeshRevision(), restoredRevision );

    const INavMesh* pRecordedMesh = recorded.getNavigation().findNavMesh( hashed_string{ "Walker" } );
    const INavMesh* pRestoredMesh = restored.getNavigation().findNavMesh( hashed_string{ "Walker" } );
    SW_REQUIRE_NOT_NULL( pRecordedMesh );
    SW_REQUIRE_NOT_NULL( pRestoredMesh );
    SW_EXPECT_EQUAL( pRecordedMesh->getPolygonCount(), pRestoredMesh->getPolygonCount() );
}

/**
 * @brief [NavSimulationStateTest] 결함: 다시 베이크 종류(`RebakeTiles`)의 재베이크 줄과 워커 베이크가 키에 실리지 않았다. 기록 쪽은 남은 타일만 이어 굽고
 *        되돌린 쪽은 장애물 자리를 처음부터 다시 줄에 넣어, 같은 틱의 내비메시가 달랐다
 *        — 키를 뜨고 입힌 뒤 첫 갱신이 두 쪽 모두 줄을 그 자리에서 비워 같은 내비메시에서 잇는다
 * @details 동시 베이크를 1 로 줄여 타일 넷에 걸친 장애물이 여러 갱신에 걸쳐 끼워지게 한다. 견줌 씬이 두 갱신 뒤에도 줄에 타일이 남는지 먼저 확인한다.
 */
SW_TEST_CASE( NavSimulationStateTest, RebakeQueueFinishesOnFirstUpdateAfterKey )
{
    const float3 obstaclePosition{ 1.6f, 0.5f, 1.6f };
    const float3 obstacleHalfExtents{ 0.8f, 1.0f, 0.8f };
    const auto   prepareWorld = [&]( NavRestoreWorld& world )
    {
        if ( world.prepare( NavRestoreFloor::Walled, NavAgentTypeDef{}._pathSearchIterationsPerUpdate, NavObstacleMode::RebakeTiles, 1 ) == false ||
             world.spawnObstacle( "Crate", obstaclePosition, obstacleHalfExtents ) == nullptr )
            return false;
        world.getObjects().beginPlay();
        return true;
    };

    NavRestoreWorld control;
    SW_REQUIRE_TRUE( prepareWorld( control ) );
    control.step(); // 장애물 자리를 줄에 넣고 타일 하나를 굽는다
    control.step();
    SW_REQUIRE_TRUE( SceneNavigationSubsystemTestAccess::getPendingTileCount( control.getNavigation() ) > 0 ); // 두 갱신 뒤에 줄이 비었으면 이 테스트는 결함 자리를 지나지 않는다

    NavRestoreWorld recorded;
    SW_REQUIRE_TRUE( prepareWorld( recorded ) );
    recorded.step();
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( recorded.getNavigation().writeSimulationState( bytes ) );
    recorded.step();
    SW_EXPECT_EQUAL( SceneNavigationSubsystemTestAccess::getPendingTileCount( recorded.getNavigation() ), 0u );

    NavRestoreWorld restored;
    SW_REQUIRE_TRUE( prepareWorld( restored ) );
    SW_REQUIRE_TRUE( restored.getNavigation().restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SubsystemSimulationRestoreContext{ unordered_map<uint64, uint64>{} } ) );
    restored.step();
    SW_EXPECT_EQUAL( SceneNavigationSubsystemTestAccess::getPendingTileCount( restored.getNavigation() ), 0u );

    const INavMesh* pRecordedMesh = recorded.getNavigation().findNavMesh( hashed_string{ "Walker" } );
    const INavMesh* pRestoredMesh = restored.getNavigation().findNavMesh( hashed_string{ "Walker" } );
    SW_REQUIRE_NOT_NULL( pRecordedMesh );
    SW_REQUIRE_NOT_NULL( pRestoredMesh );
    SW_EXPECT_EQUAL( pRecordedMesh->getPolygonCount(), pRestoredMesh->getPolygonCount() );
}

/**
 * @brief [NavSimulationStateTest] 군중 갱신의 단계(경로 확인 · 조향 · 회피 · 적분 · 밀어내기 · 이동)를 작업 풀이 나눠 돌아도 같은 입력의 군중은 모든 에이전트의 상태가 비트까지 같다.
 *        칸을 미리 늘린 군중도 같다(이웃 격자의 크기가 결과에 닿지 않는다)
 * @details 탐색 · 회피 단계의 청크는 에이전트 32 명마다 하나라 96 명이면 셋이다. 벽 양쪽의 두 무리가 서로의 자리로 걸어 회피가 모두 돈다.
 *          청크 경계가 어긋나 빠진 에이전트는 두 실행이 똑같이 빠지므로, 속도가 한 번도 나지 않은 에이전트가 있으면 따로 진다(빠진 에이전트는 회피 속도가 0 에 남는다).
 *          shortcut: 워커 수를 테스트가 정하지 못해 직렬 결과와는 견주지 않는다(청크끼리 상태를 나눠 쓰면 실행마다 갈려 걸린다). 청크 수를 설정으로 빼면 직렬과 견준다.
 */
SW_TEST_CASE( NavSimulationStateTest, ParallelCrowdUpdateIsRepeatable )
{
    const auto simulate = []( bool bGrowFirst, vector<vector<uint8>>& outListState )
    {
        constexpr uint32 kSideAgentCount = 48;
        constexpr uint32 kColumnCount    = 6;
        constexpr uint32 kTickCount      = 60;
        NavRestoreWorld  world;
        if ( world.prepare() == false )
            return false;
        INavCrowd* pCrowd = SceneNavigationSubsystemTestAccess::findCrowd( world.getNavigation(), hashed_string{ "Walker" } );
        if ( pCrowd == nullptr )
            return false;
        if ( bGrowFirst )
        {
            const NavCrowdAgentID lastSlot{ static_cast<int32>( pCrowd->getMaxAgentCount() ) - 1 };
            if ( pCrowd->addAgent( float3{ 6.0f, 0.5f, 0.0f }, NavCrowdAgentParams{}, lastSlot ) != lastSlot )
                return false;
            pCrowd->removeAgent( lastSlot );
        }
        vector<NavCrowdAgentID> listAgentID;
        for ( uint32 index = 0; index < kSideAgentCount * 2; ++index )
        {
            const uint32          slot = index % kSideAgentCount;
            const float32         side = index < kSideAgentCount ? -1.0f : 1.0f;
            const float32         x    = side * ( 2.0f + static_cast<float32>( slot % kColumnCount ) );
            const uint32          row  = slot / kColumnCount;
            const float32         z    = -6.3f + 1.8f * static_cast<float32>( row );
            const NavCrowdAgentID id   = pCrowd->addAgent( float3{ x, 0.5f, z }, NavCrowdAgentParams{}, NavCrowdAgentID{} );
            if ( id == NavCrowdAgentID{} || pCrowd->requestMoveTarget( id, float3{ -x, 0.5f, z } ) == false )
                return false;
            listAgentID.push_back( id );
        }
        vector<uint8> listMoved( listAgentID.size(), SW_FALSE );
        for ( uint32 tick = 0; tick < kTickCount; ++tick )
        {
            pCrowd->update( NavRestoreWorld::kDeltaTime );
            for ( size_t index = 0; index < listAgentID.size(); ++index )
            {
                NavCrowdAgentState agentState{};
                if ( pCrowd->tryGetAgentState( listAgentID[index], agentState ) && agentState._velocity.getLength() > 0.1f )
                    listMoved[index] = SW_TRUE;
            }
        }
        for ( const uint8 bMoved : listMoved )
        {
            if ( bMoved == SW_FALSE )
                return false;
        }
        for ( const NavCrowdAgentID id : listAgentID )
        {
            vector<uint8> state;
            if ( pCrowd->writeAgentState( id, state ) == false )
                return false;
            outListState.push_back( std::move( state ) );
        }
        return true;
    };

    vector<vector<uint8>> listFirst;
    vector<vector<uint8>> listSecond;
    vector<vector<uint8>> listGrown;
    SW_REQUIRE_TRUE( simulate( false, listFirst ) );
    SW_REQUIRE_TRUE( simulate( false, listSecond ) );
    SW_REQUIRE_TRUE( simulate( true, listGrown ) );
    SW_REQUIRE_EQUAL( listFirst.size(), listSecond.size() );
    SW_REQUIRE_EQUAL( listFirst.size(), listGrown.size() );
    for ( size_t index = 0; index < listFirst.size(); ++index )
    {
        SW_EXPECT_TRUE( listFirst[index] == listSecond[index] );
        SW_EXPECT_TRUE( listFirst[index] == listGrown[index] );
    }
}

/**
 * @brief [NavSimulationStateTest] 결함: 군중 칸을 처음에 정한 수만큼만 잡아 1024 를 넘은 에이전트가 서 있었다 — 군중은 데이터의 상한까지 자라고, 자라도 걷던 에이전트의
 *        번호와 상태가 그대로이며, 상한을 넘은 에이전트만 거절한다
 */
SW_TEST_CASE( NavSimulationStateTest, CrowdGrowsToDataLimitAndKeepsSlots )
{
    constexpr uint32 kMaxAgentCount    = 1100;
    constexpr uint32 kMovingCount      = 100;
    constexpr uint32 kColumnCount      = 34;
    const auto       makeStartPosition = []( uint32 index )
    {
        return float3{ -15.0f + 0.9f * static_cast<float32>( index % kColumnCount ), 0.5f, -15.0f + 0.9f * static_cast<float32>( index / kColumnCount ) };
    };

    NavRestoreWorld world;
    world._maxCrowdAgentCount = kMaxAgentCount;
    SW_REQUIRE_TRUE( world.prepare( NavRestoreFloor::PillarField ) );
    INavCrowd* pCrowd = SceneNavigationSubsystemTestAccess::findCrowd( world.getNavigation(), hashed_string{ "Walker" } );
    SW_REQUIRE_NOT_NULL( pCrowd );
    SW_EXPECT_EQUAL( pCrowd->getMaxAgentCount(), kMaxAgentCount );

    for ( uint32 index = 0; index < kMovingCount; ++index )
    {
        const NavCrowdAgentID id = pCrowd->addAgent( makeStartPosition( index ), NavCrowdAgentParams{}, NavCrowdAgentID{} );
        SW_REQUIRE_EQUAL( id.getValue(), static_cast<int32>( index ) );
        SW_REQUIRE_TRUE( pCrowd->requestMoveTarget( id, float3{ 0.0f, 0.5f, 14.0f } ) );
    }
    for ( uint32 tick = 0; tick < 10; ++tick )
    {
        pCrowd->update( NavRestoreWorld::kDeltaTime );
    }
    vector<vector<uint8>> listBefore( kMovingCount );
    for ( uint32 index = 0; index < kMovingCount; ++index )
    {
        SW_REQUIRE_TRUE( pCrowd->writeAgentState( NavCrowdAgentID{ static_cast<int32>( index ) }, listBefore[index] ) );
    }

    for ( uint32 index = kMovingCount; index < kMaxAgentCount; ++index )
    {
        const NavCrowdAgentID id = pCrowd->addAgent( makeStartPosition( index ), NavCrowdAgentParams{}, NavCrowdAgentID{} );
        SW_REQUIRE_EQUAL( id.getValue(), static_cast<int32>( index ) );
    }
    SW_EXPECT_EQUAL( pCrowd->getActiveAgentCount(), kMaxAgentCount );
    SW_EXPECT_TRUE( pCrowd->addAgent( float3{}, NavCrowdAgentParams{}, NavCrowdAgentID{} ) == NavCrowdAgentID{} );
    SW_EXPECT_TRUE( pCrowd->addAgent( float3{}, NavCrowdAgentParams{}, NavCrowdAgentID{ static_cast<int32>( kMaxAgentCount ) } ) == NavCrowdAgentID{} );
    for ( uint32 index = 0; index < kMovingCount; ++index )
    {
        vector<uint8> after;
        SW_REQUIRE_TRUE( pCrowd->writeAgentState( NavCrowdAgentID{ static_cast<int32>( index ) }, after ) );
        SW_EXPECT_TRUE( after == listBefore[index] );
    }

    // 빠진 칸은 낮은 번호부터 다시 쓰고, 번호를 준 요청은 그 칸에 든다.
    pCrowd->removeAgent( NavCrowdAgentID{ 1050 } );
    pCrowd->removeAgent( NavCrowdAgentID{ 7 } );
    pCrowd->removeAgent( NavCrowdAgentID{ 300 } );
    SW_EXPECT_EQUAL( pCrowd->addAgent( float3{}, NavCrowdAgentParams{}, NavCrowdAgentID{ 300 } ).getValue(), 300 );
    SW_EXPECT_EQUAL( pCrowd->addAgent( float3{}, NavCrowdAgentParams{}, NavCrowdAgentID{} ).getValue(), 7 );
    SW_EXPECT_EQUAL( pCrowd->addAgent( float3{}, NavCrowdAgentParams{}, NavCrowdAgentID{} ).getValue(), 1050 );

    pCrowd->update( NavRestoreWorld::kDeltaTime );
    NavCrowdAgentState lastState{};
    SW_REQUIRE_TRUE( pCrowd->tryGetAgentState( NavCrowdAgentID{ static_cast<int32>( kMaxAgentCount ) - 1 }, lastState ) );
    SW_EXPECT_TRUE( lastState._bOnNavMesh );
}

/**
 * @brief [NavSimulationStateTest] 결함: 쓰는 중인 에이전트 수를 물을 때마다 칸(약 3 KB)을 모두 훑었다(갱신마다 게임 스레드가 군중을 띄울지 정하며 묻는다)
 *        — 넣고 뺄 때 센 수가 칸을 훑은 수와 같다: 거절된 넣기 · 없는 번호 빼기는 세지 않고, 뺀 칸에 다시 넣으면 다시 센다
 */
SW_TEST_CASE( NavSimulationStateTest, ActiveAgentCountFollowsAddAndRemove )
{
    NavRestoreWorld world;
    world._maxCrowdAgentCount = 2;
    SW_REQUIRE_TRUE( world.prepare() );
    INavCrowd* pCrowd = SceneNavigationSubsystemTestAccess::findCrowd( world.getNavigation(), hashed_string{ "Walker" } );
    SW_REQUIRE_NOT_NULL( pCrowd );
    SW_EXPECT_EQUAL( 0u, pCrowd->getActiveAgentCount() );

    const NavCrowdAgentID first  = pCrowd->addAgent( float3{ -6.0f, 0.5f, -4.0f }, NavCrowdAgentParams{}, NavCrowdAgentID{} );
    const NavCrowdAgentID second = pCrowd->addAgent( float3{ -6.0f, 0.5f, 4.0f }, NavCrowdAgentParams{}, NavCrowdAgentID{} );
    SW_REQUIRE_TRUE( first != NavCrowdAgentID{} );
    SW_REQUIRE_TRUE( second != NavCrowdAgentID{} );
    SW_EXPECT_EQUAL( 2u, pCrowd->getActiveAgentCount() );
    SW_EXPECT_TRUE( pCrowd->addAgent( float3{ 6.0f, 0.5f, 0.0f }, NavCrowdAgentParams{}, NavCrowdAgentID{} ) == NavCrowdAgentID{} ); // 상한을 넘었다
    SW_EXPECT_TRUE( pCrowd->addAgent( float3{ 6.0f, 0.5f, 0.0f }, NavCrowdAgentParams{}, second ) == NavCrowdAgentID{} );            // 찬 칸이다
    SW_EXPECT_EQUAL( 2u, pCrowd->getActiveAgentCount() );

    pCrowd->removeAgent( first );
    pCrowd->removeAgent( first ); // 이미 뺀 번호
    SW_EXPECT_EQUAL( 1u, pCrowd->getActiveAgentCount() );
    SW_EXPECT_TRUE( pCrowd->addAgent( float3{ 6.0f, 0.5f, 0.0f }, NavCrowdAgentParams{}, first ) == first );
    SW_EXPECT_EQUAL( 2u, pCrowd->getActiveAgentCount() );
    pCrowd->update( NavRestoreWorld::kDeltaTime ); // 갱신은 수를 바꾸지 않는다
    SW_EXPECT_EQUAL( 2u, pCrowd->getActiveAgentCount() );
}

/**
 * @brief [NavSimulationStateTest] 결함: 바깥이 옮긴 자리(`syncAgentPosition` — 컨트롤러 · 폰이 걸은 자리)를 받을 때마다 게임 스레드가 에이전트 하나씩 내비메시를 물었다
 *        — 자리만 적어 두고 다음 `update` 의 준비 단계가 청크로 나눠 받는다: 갱신 뒤에는 옮긴 자리에서 이어 가고, 그 사이의 순간이동 · 빼기 · 같은 칸의 새 에이전트는 적어 둔 자리를 버린다
 * @details 목적지가 없어 에이전트는 서 있다 — 갱신 뒤의 자리가 곧 받은 자리다. 시간이 서 있는 갱신(0 초)도 자리를 받는다.
 */
SW_TEST_CASE( NavSimulationStateTest, PushedPositionIsAppliedByTheNextUpdate )
{
    constexpr float32 kNear = MathUtil::kCoarseEpsilon;
    NavRestoreWorld   world;
    SW_REQUIRE_TRUE( world.prepare() );
    INavCrowd* pCrowd = SceneNavigationSubsystemTestAccess::findCrowd( world.getNavigation(), hashed_string{ "Walker" } );
    SW_REQUIRE_NOT_NULL( pCrowd );
    const NavCrowdAgentID pushed     = pCrowd->addAgent( float3{ -6.0f, 0.5f, -4.0f }, NavCrowdAgentParams{}, NavCrowdAgentID{} );
    const NavCrowdAgentID teleported = pCrowd->addAgent( float3{ -6.0f, 0.5f, 0.0f }, NavCrowdAgentParams{}, NavCrowdAgentID{} );
    const NavCrowdAgentID removed    = pCrowd->addAgent( float3{ -6.0f, 0.5f, 4.0f }, NavCrowdAgentParams{}, NavCrowdAgentID{} );
    const NavCrowdAgentID paused     = pCrowd->addAgent( float3{ 6.0f, 0.5f, -4.0f }, NavCrowdAgentParams{}, NavCrowdAgentID{} );
    for ( const NavCrowdAgentID id : { pushed, teleported, removed, paused } )
    {
        SW_REQUIRE_TRUE( id != NavCrowdAgentID{} );
    }
    pCrowd->update( NavRestoreWorld::kDeltaTime );
    NavCrowdAgentState before{};
    SW_REQUIRE_TRUE( pCrowd->tryGetAgentState( pushed, before ) );
    SW_REQUIRE_TRUE( before._bOnNavMesh );

    // 알린 자리는 갱신 전에는 군중에 들지 않는다(질의를 미뤘다).
    pCrowd->syncAgentPosition( pushed, float3{ -5.6f, 0.5f, -4.0f } );
    NavCrowdAgentState pending{};
    SW_REQUIRE_TRUE( pCrowd->tryGetAgentState( pushed, pending ) );
    SW_EXPECT_TRUE( NavRestoreWorld::isSameBits( before._position, pending._position ) );
    // 순간이동은 그 앞에 알린 자리를 이긴다.
    pCrowd->syncAgentPosition( teleported, float3{ -5.6f, 0.5f, 0.0f } );
    pCrowd->teleportAgent( teleported, float3{ -3.0f, 0.5f, 0.0f } );
    // 뺀 칸에 새로 든 에이전트는 옛 에이전트에게 알린 자리를 받지 않는다.
    pCrowd->syncAgentPosition( removed, float3{ -5.6f, 0.5f, 4.0f } );
    pCrowd->removeAgent( removed );
    SW_REQUIRE_TRUE( pCrowd->addAgent( float3{ 5.0f, 0.5f, 5.0f }, NavCrowdAgentParams{}, removed ) == removed );

    pCrowd->update( NavRestoreWorld::kDeltaTime );
    NavCrowdAgentState state{};
    SW_REQUIRE_TRUE( pCrowd->tryGetAgentState( pushed, state ) );
    SW_EXPECT_NEAR( -5.6f, state._position._x, kNear );
    SW_EXPECT_NEAR( -4.0f, state._position._z, kNear );
    SW_REQUIRE_TRUE( pCrowd->tryGetAgentState( teleported, state ) );
    SW_EXPECT_NEAR( -3.0f, state._position._x, kNear );
    SW_REQUIRE_TRUE( pCrowd->tryGetAgentState( removed, state ) );
    SW_EXPECT_NEAR( 5.0f, state._position._x, kNear );
    SW_EXPECT_NEAR( 5.0f, state._position._z, kNear );

    // 시간이 서 있는 갱신도 알린 자리를 받는다 — 받지 않은 자리는 리플레이 키(`writeAgentState`)에 실리지 않는다.
    pCrowd->syncAgentPosition( paused, float3{ 6.4f, 0.5f, -4.0f } );
    pCrowd->update( 0.0f );
    SW_REQUIRE_TRUE( pCrowd->tryGetAgentState( paused, state ) );
    SW_EXPECT_NEAR( 6.4f, state._position._x, kNear );
    // 알린 것이 없으면 다음 갱신은 그 자리 그대로다.
    pCrowd->update( NavRestoreWorld::kDeltaTime );
    NavCrowdAgentState nextState{};
    SW_REQUIRE_TRUE( pCrowd->tryGetAgentState( paused, nextState ) );
    SW_EXPECT_NEAR( state._position._x, nextState._position._x, kNear );
}

/**
 * @brief [NavSimulationStateTest] 바깥 자리 받기를 준비 단계의 청크들이 나눠 돌아도 같은 입력의 군중은 모든 에이전트의 상태가 비트까지 같다
 * @details 96 명이 걷는 동안 틱마다 모두를 옆으로 2 cm 민다(컨트롤러가 군중과 다르게 걸은 것과 같다). 청크 수는 알린 수로 정해 칸 256 개를 셋으로 자르고, 칸 0 ~ 95 의 에이전트는 앞의 두 청크에 든다.
 *          청크끼리 질의 객체나 칸을 나눠 쓰면 실행마다 갈려 걸린다.
 */
SW_TEST_CASE( NavSimulationStateTest, PushedPositionsAreRepeatableAcrossChunks )
{
    const auto simulate = []( vector<vector<uint8>>& outListState )
    {
        constexpr uint32 kAgentCount  = 96;
        constexpr uint32 kColumnCount = 6;
        constexpr uint32 kTickCount   = 30;
        NavRestoreWorld  world;
        if ( world.prepare() == false )
            return false;
        INavCrowd* pCrowd = SceneNavigationSubsystemTestAccess::findCrowd( world.getNavigation(), hashed_string{ "Walker" } );
        if ( pCrowd == nullptr )
            return false;
        vector<NavCrowdAgentID> listAgentID;
        for ( uint32 index = 0; index < kAgentCount; ++index )
        {
            const uint32          slot = index % ( kAgentCount / 2 );
            const float32         side = index < kAgentCount / 2 ? -1.0f : 1.0f;
            const float32         x    = side * ( 2.0f + static_cast<float32>( slot % kColumnCount ) );
            const float32         z    = -6.3f + 1.8f * static_cast<float32>( slot / kColumnCount );
            const NavCrowdAgentID id   = pCrowd->addAgent( float3{ x, 0.5f, z }, NavCrowdAgentParams{}, NavCrowdAgentID{} );
            if ( id == NavCrowdAgentID{} || pCrowd->requestMoveTarget( id, float3{ -x, 0.5f, z } ) == false )
                return false;
            listAgentID.push_back( id );
        }
        for ( uint32 tick = 0; tick < kTickCount; ++tick )
        {
            for ( const NavCrowdAgentID id : listAgentID )
            {
                NavCrowdAgentState agentState{};
                if ( pCrowd->tryGetAgentState( id, agentState ) == false )
                    return false;
                pCrowd->syncAgentPosition( id, agentState._position + float3{ 0.0f, 0.0f, 0.02f } );
            }
            pCrowd->update( NavRestoreWorld::kDeltaTime );
        }
        for ( const NavCrowdAgentID id : listAgentID )
        {
            vector<uint8> state;
            if ( pCrowd->writeAgentState( id, state ) == false )
                return false;
            outListState.push_back( std::move( state ) );
        }
        return true;
    };

    vector<vector<uint8>> listFirst;
    vector<vector<uint8>> listSecond;
    SW_REQUIRE_TRUE( simulate( listFirst ) );
    SW_REQUIRE_TRUE( simulate( listSecond ) );
    SW_REQUIRE_EQUAL( listFirst.size(), listSecond.size() );
    for ( size_t index = 0; index < listFirst.size(); ++index )
    {
        SW_EXPECT_TRUE( listFirst[index] == listSecond[index] );
    }
}

/**
 * @brief [NavSimulationStateTest] 결함: 경로 줄의 예산 탐색이 군중 일 첫머리에서 직렬로 돌아 게임 스레드의 합류(`GT.Navigation.waitCrowd`)가 그만큼 길었다
 *        — 회피 청크와 함께 내도 예산이 든다: 넉넉한 예산이면 먼 탐색이 몇 갱신 안에 끝나고, 반복 1 이면 같은 갱신 수에 남는다
 * @details 청크가 하나인 군중(2 명 — 줄을 먼저 돌린다)과 여럿인 군중(70 명 — 줄이 회피 청크와 함께 돈다) 두 길을 모두 지난다.
 *          2 명은 첫 갱신의 예산이 두 탐색을 끝낸다(반복 1 이면 둘째 탐색은 시작도 못 한다). 줄은 32 칸이고 받은 칸은 다음 갱신의 수확이 비우므로 70 명은
 *          다섯 갱신에 걸쳐 줄에 선다 — 넉넉히 열 갱신을 돈다(다시 계획하는 1 초보다 짧다). 같은 입력의 결과가 실행마다 같은지는 `ParallelCrowdUpdateIsRepeatable` 이 본다.
 */
SW_TEST_CASE( NavSimulationStateTest, PathQueueBudgetAdvancesBesideAvoidanceChunks )
{
    constexpr uint32 kFullBudgetIterations = 1000000; // 줄 32 칸이 저마다 노드 풀(4096)을 다 써도 한 갱신에 끝난다
    const auto       countPending          = []( uint32 agentCount, uint32 tickCount, uint32 pathSearchIterations, uint32& outPendingCount )
    {
        constexpr uint32 kColumnCount = 8;
        NavRestoreWorld  world;
        if ( world.prepare( NavRestoreFloor::PillarField, pathSearchIterations ) == false )
            return false;
        INavCrowd* pCrowd = SceneNavigationSubsystemTestAccess::findCrowd( world.getNavigation(), hashed_string{ "Walker" } );
        if ( pCrowd == nullptr )
            return false;
        for ( uint32 index = 0; index < agentCount; ++index )
        {
            // 기둥 사이(짝수 자리)에 서서 맞은편 구석으로 간다 — 탐색이 Detour 가 갱신마다 더 도는 반복 100 을 넘는다.
            const float3          start{ -14.0f + 2.0f * static_cast<float32>( index % kColumnCount ), 0.5f, -14.0f + 2.0f * static_cast<float32>( index / kColumnCount ) };
            const NavCrowdAgentID id = pCrowd->addAgent( start, NavCrowdAgentParams{}, NavCrowdAgentID{} );
            if ( id == NavCrowdAgentID{} || pCrowd->requestMoveTarget( id, float3{ 14.0f, 0.5f, 14.0f } ) == false )
                return false;
        }
        for ( uint32 tick = 0; tick < tickCount; ++tick )
        {
            pCrowd->update( NavRestoreWorld::kDeltaTime );
        }
        outPendingCount = pCrowd->getPendingPathSearchCount();
        return true;
    };

    const uint32 arrAgentCount[2] = { 2, 70 };
    const uint32 arrTickCount[2]  = { 1, 10 };
    for ( size_t caseIndex = 0; caseIndex < 2; ++caseIndex )
    {
        uint32 fullBudgetPending = 0;
        uint32 starvedPending    = 0;
        SW_REQUIRE_TRUE( countPending( arrAgentCount[caseIndex], arrTickCount[caseIndex], kFullBudgetIterations, fullBudgetPending ) );
        SW_REQUIRE_TRUE( countPending( arrAgentCount[caseIndex], arrTickCount[caseIndex], 1, starvedPending ) );
        SW_EXPECT_EQUAL( 0u, fullBudgetPending );
        SW_EXPECT_TRUE( starvedPending > 0 );
    }
}

/**
 * @brief [NavSimulationStateTest] 결함: 갱신 끝의 예산이 마친 탐색 결과가 다음 갱신의 수확까지 줄에 남아, 그 사이 부분 경로의 끝 타일을 다시 끼우면 옛 폴리곤 참조로 `Failed` 가 되었다
 *        — 내비메시가 바뀐 갱신은 기다리는 탐색을 새 내비메시에서 다시 찾는다
 * @details 예산 1 인 견줌 군중에 탐색이 남는 것으로, 첫 갱신의 결과가 Detour 의 반복 100 이 아니라 갱신 끝의 예산에서 나온 것(= 아직 받지 않은 것)임을 먼저 확인한다.
 */
SW_TEST_CASE( NavSimulationStateTest, FinishedSearchSurvivesTileReplacement )
{
    BlockedPathWorld control;
    SW_REQUIRE_TRUE( control.prepare( 1 ) );
    control._pCrowd->update( NavRestoreWorld::kDeltaTime );
    SW_REQUIRE_TRUE( control._pCrowd->getPendingPathSearchCount() > 0 );

    BlockedPathWorld world;
    SW_REQUIRE_TRUE( world.prepare( 1000000 ) );
    const int2 endTile  = world.findTileAt( world._pathEnd );
    const int2 goalTile = world.findTileAt( world._goal );
    SW_REQUIRE_TRUE( endTile._x != goalTile._x || endTile._y != goalTile._y ); // 목적지 타일이면 군중이 목적지를 다시 붙이며 처음부터 다시 계획한다
    world._pCrowd->update( NavRestoreWorld::kDeltaTime );
    SW_REQUIRE_EQUAL( 0u, world._pCrowd->getPendingPathSearchCount() );

    SW_REQUIRE_TRUE( world.replaceTileAt( world._pathEnd ) );
    for ( uint32 tick = 0; tick < 5; ++tick )
    {
        world._pCrowd->update( NavRestoreWorld::kDeltaTime );
        SW_EXPECT_TRUE( world.getAgentState()._moveState == NavMoveStatus::Moving );
    }
}

/**
 * @brief [NavSimulationStateTest] 갱신마다 타일이 바뀌어도(장애물 캐시 · 스트리밍) 탐색 결과가 도착한다 — 다시 세운 탐색은 예산이 작아도 그 갱신 안에 끝나 받는다
 * @details 경로에서 먼 구석 타일을 갱신마다 다시 끼운다. 결과를 받지 못하면 에이전트는 첫 탐색(반복 20)의 임시 통로 끝에 서서 벽 앞까지 가지 못한다. 거리 약 38 m 를 3.5 m/s 로 걷는다.
 */
SW_TEST_CASE( NavSimulationStateTest, SearchArrivesWhileTilesKeepChanging )
{
    constexpr uint32  kTickLimit   = 900;
    constexpr float32 kNearPathEnd = 2.0f;
    BlockedPathWorld  world;
    SW_REQUIRE_TRUE( world.prepare( 1 ) );
    world._pCrowd->update( NavRestoreWorld::kDeltaTime );
    SW_REQUIRE_TRUE( world._pCrowd->getPendingPathSearchCount() > 0 );
    bool bReached = false;
    for ( uint32 tick = 0; tick < kTickLimit && bReached == false; ++tick )
    {
        SW_REQUIRE_TRUE( world.replaceTileAt( float3{ -14.0f, 0.5f, 14.0f } ) );
        world._pCrowd->update( NavRestoreWorld::kDeltaTime );
        bReached = float3::getHorizontalDistance( world.getAgentState()._position, world._pathEnd ) < kNearPathEnd;
    }
    SW_EXPECT_TRUE( bReached );
}

/**
 * @brief [NavSimulationStateTest] 컨트롤러 방식 에이전트 여럿의 결과를 `completeFrameJob` 이 워커로 나눠 써도 저마다 자기 컨트롤러에 자기 속도가 든다
 * @details 열마다 번갈아 +z · -z 로 걷는다 — 남의 칸에 쓰면 부호가 어긋난다. 물리는 돌지 않으므로 컨트롤러에는 넘긴 속도만 남는다.
 */
SW_TEST_CASE( NavSimulationStateTest, ControllerAgentsReceiveTheirOwnVelocity )
{
    constexpr uint32 kColumnCount             = 6;
    constexpr uint32 kRowCount                = 4;
    const float32    arrColumnX[kColumnCount] = { -6.5f, -4.5f, -2.5f, 2.5f, 4.5f, 6.5f };
    NavRestoreWorld  world;
    SW_REQUIRE_TRUE( world.prepare() );
    vector<CharacterControllerComponent*> listController;
    for ( uint32 index = 0; index < kColumnCount * kRowCount; ++index )
    {
        const uint32 row = index / kColumnCount;
        const float3 position{ arrColumnX[index % kColumnCount], 0.5f, -4.5f + 3.0f * static_cast<float32>( row ) };
        GameObject*  pObject = world.getObjects().createGameObject( hashed_string( GameObject::kDefaultName ) );
        SW_REQUIRE_NOT_NULL( pObject );
        CharacterControllerComponent* pController = pObject->addComponent<CharacterControllerComponent>();
        pController->setWorldPosition( position );
        NavMeshAgentComponent* pAgent = pObject->addComponent<NavMeshAgentComponent>();
        pAgent->setDriveMode( NavAgentDriveMode::CharacterController );
        listController.push_back( pController );
        world._listAgent.push_back( pAgent );
    }
    world.getObjects().beginPlay();
    world.step();
    const auto getDirection = []( size_t index )
    { return index % kColumnCount % 2 == 0 ? 1.0f : -1.0f; };
    for ( size_t index = 0; index < world._listAgent.size(); ++index )
    {
        world._listAgent[index]->setDestination( listController[index]->getWorldPosition() + float3{ 0.0f, 0.0f, 2.0f * getDirection( index ) } );
    }
    for ( uint32 tick = 0; tick < 5; ++tick )
    {
        world.step();
    }
    for ( size_t index = 0; index < world._listAgent.size(); ++index )
    {
        const float3 requested = listController[index]->getRequestedMoveVelocity();
        const float3 velocity  = world._listAgent[index]->getVelocity();
        SW_EXPECT_EQUAL( velocity._x, requested._x );
        SW_EXPECT_EQUAL( velocity._z, requested._z );
        SW_EXPECT_TRUE( requested._z * getDirection( index ) > 0.1f );
    }
}

/**
 * @brief [NavSimulationStateTest] 트랜스폼 방식 에이전트 수백의 자리를 `completeFrameJob` 이 워커로 나눠 써도 저마다 제 군중 자리에 서고 쓴 변경 번호가 남는다
 * @details 자리 적용(`applyTransformBatch`)과 쓴 번호 적기가 나뉘어 돈다. 하나라도 빠지거나 남의 것을 적으면 다음 갱신이 바깥 이동으로 읽는다.
 */
SW_TEST_CASE( NavSimulationStateTest, ManyTransformAgentsAreWrittenAndRecorded )
{
    constexpr uint32 kColumnCount = 20;
    constexpr uint32 kRowCount    = 30;
    NavRestoreWorld  world;
    world._maxCrowdAgentCount = kColumnCount * kRowCount;
    SW_REQUIRE_TRUE( world.prepare() );
    for ( uint32 index = 0; index < kColumnCount * kRowCount; ++index )
    {
        const float3 position{ -7.4f + 0.3f * static_cast<float32>( index % kColumnCount ), 0.5f, -6.0f + 0.4f * static_cast<float32>( index / kColumnCount ) };
        SW_REQUIRE_NOT_NULL( world.spawnAgent( GameObject::kDefaultName.data(), position, float3{} ) );
    }
    world.getObjects().beginPlay();
    world.step();
    for ( NavMeshAgentComponent* pAgent : world._listAgent )
    {
        pAgent->setDestination( pAgent->getAgentPosition() + float3{ 0.0f, 0.0f, 2.0f } );
    }
    for ( uint32 tick = 0; tick < 5; ++tick )
    {
        world.step();
    }
    for ( const NavMeshAgentComponent* pAgent : world._listAgent )
    {
        const SceneComponent* pScene = pAgent->getOwner().getPrimarySceneComponent();
        SW_REQUIRE_NOT_NULL( pScene );
        SW_EXPECT_TRUE( pAgent->isOnNavMesh() );
        SW_EXPECT_TRUE( NavRestoreWorld::isSameBits( pAgent->getAgentPosition(), pScene->getWorldPosition() ) );
        SW_EXPECT_EQUAL( pScene->getWorldTransformVersion(), test::ReflectedFieldRead::read<uint32>( *pAgent, kWrittenTransformVersionField ) );
    }
}

SW_TEST_FILE_END()
