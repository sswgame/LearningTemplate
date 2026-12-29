// 군중 결과 쓰기(`NavAgentCrowdSync::writeAgentResult`)의 일괄 길(부모 없는 에이전트 → `applyTransformBatch` 한 번)이 예전 세터 길(`setWorldPosition` · `setLocalRotation`)과
// 같은 트랜스폼을 낸다. 쓰는 쪽: 게임 스레드(`SceneNavigationSubsystem::completeFrameJob` — 군중 일을 기다린 뒤). 읽는 쪽: 군중 상태는 워커의 군중 진행이 썼고 게임 스레드가 읽는다.
#include "pch.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Core/Container/vector.h"

#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/Scene/NavAgentCrowdSync.h"
#include "Engine/World/Navigation/Scene/NavMeshState.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneTransformHierarchy.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Foundation/Reflection/TypeInfo.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestNavAgentCrowdSync )

using namespace sw;

namespace
{
    /** @brief 모든 에이전트에 같은 상태를 내는 군중입니다 — 쓰기 길만 본다(Detour 진행은 이 테스트의 일이 아니다). */
    class FixedStateCrowd final : public INavCrowd
    {
    public:
        float3              _receivedPosition{}; ///< 마지막으로 받은 자리
        NavCrowdAgentParams _receivedParams{};   ///< 마지막으로 받은 몸 · 움직임 값
        uint32              _teleportCount{ 0 };
        uint32              _syncCount{ 0 };
        uint32              _paramsUpdateCount{ 0 };
        uint32              _resetTargetCount{ 0 };

        explicit FixedStateCrowd( const NavCrowdAgentState& state )
            : _state{ state }
        {
        }

        NavCrowdAgentID addAgent( const float3&, const NavCrowdAgentParams& params, NavCrowdAgentID ) override
        {
            _receivedParams = params;
            return NavCrowdAgentID{ 0 };
        }
        void removeAgent( NavCrowdAgentID ) override {}
        void updateAgentParams( NavCrowdAgentID, const NavCrowdAgentParams& params ) override
        {
            ++_paramsUpdateCount;
            _receivedParams = params;
        }
        bool            requestMoveTarget( NavCrowdAgentID, const float3& ) override { return true; }
        void            resetMoveTarget( NavCrowdAgentID ) override { ++_resetTargetCount; }
        void            teleportAgent( NavCrowdAgentID, const float3& position ) override
        {
            ++_teleportCount;
            _receivedPosition = position;
        }
        void syncAgentPosition( NavCrowdAgentID, const float3& position ) override
        {
            ++_syncCount;
            _receivedPosition = position;
        }
        void update( float32 ) override {}
        bool tryGetAgentState( NavCrowdAgentID, NavCrowdAgentState& outState ) const override
        {
            outState = _state;
            return true;
        }
        bool   writeAgentState( NavCrowdAgentID, vector<uint8>& ) const override { return false; }
        bool   readAgentState( NavCrowdAgentID, const vector<uint8>& ) override { return false; }
        void   restartPathSearches() const override {}
        uint32 getPendingPathSearchCount() const override { return 0; }
        void   setQueryFilter( const NavQueryFilter& ) override {}
        uint32 getActiveAgentCount() const override { return 1; }
        uint32 getMaxAgentCount() const override { return 1; }
        void   drawDebug( IPhysicsDebugRenderer&, bool, bool ) const override {}

    private:
        NavCrowdAgentState _state;
    };

    /** @brief `completeFrameJob` 처럼 결과를 쓰고 게임 스레드 일을 마친 뒤 트랜스폼 쓰기를 @p inoutListWrite 에 모읍니다. */
    bool writeAndFinish( NavMeshAgentComponent& agent, NavMeshState& runtime, float32 deltaTime, vector<SceneTransformWrite>& inoutListWrite )
    {
        const NavAgentWriteResult result = NavAgentCrowdSync::writeAgentResult( agent, runtime, deltaTime );
        if ( result._bWritten == false )
            return false;
        NavAgentCrowdSync::finishAgentResult( agent, runtime, result );
        if ( result._write.getValueMask() != SceneTransformPage::LocalValueBit::None )
            inoutListWrite.push_back( result._write );
        return true;
    }
} // namespace

/**
 * @brief [NavAgentCrowdSyncTest] 부모 없는 에이전트는 쓰기 목록 한 건으로, 원점 부모 아래 에이전트는 세터로 쓰는데 두 길의 자리 · 회전이 같다
 * @details 원점 · 회전 없는 부모 아래라 월드 = 로컬이므로 예전 세터 길과 같은 값이 나와야 한다. 자리는 군중의 자리, 회전은 속도 쪽으로 한 프레임만큼 돈 각이다.
 */
SW_TEST_CASE( NavAgentCrowdSyncTest, BatchedWriteMatchesSetterWrite )
{
    NavCrowdAgentState state;
    state._position   = float3{ 3.0f, 0.5f, -2.0f };
    state._velocity   = float3{ 2.0f, 0.0f, 0.0f };
    state._bOnNavMesh = true;
    NavMeshState runtime;
    runtime._pCrowd = make_unique<FixedStateCrowd>( state );

    GameObjectManager manager;
    GameObject*       pLoose = manager.createGameObject( hashed_string( "Loose" ) );
    SW_REQUIRE_NOT_NULL( pLoose );
    SceneComponent* pLooseScene = pLoose->addComponent<SceneComponent>();
    SW_REQUIRE_NOT_NULL( pLooseScene );
    NavMeshAgentComponent* pLooseAgent = pLoose->addComponent<NavMeshAgentComponent>();
    SW_REQUIRE_NOT_NULL( pLooseAgent );

    GameObject* pParent = manager.createGameObject( hashed_string( "Parent" ) );
    GameObject* pChild  = manager.createGameObject( hashed_string( "Child" ) );
    SW_REQUIRE_NOT_NULL( pParent );
    SW_REQUIRE_NOT_NULL( pChild );
    (void)pParent->addComponent<SceneComponent>();
    SceneComponent* pChildScene = pChild->addComponent<SceneComponent>();
    SW_REQUIRE_NOT_NULL( pChildScene );
    SW_REQUIRE_TRUE( pChild->attachToParent( pParent ) );
    NavMeshAgentComponent* pChildAgent = pChild->addComponent<NavMeshAgentComponent>();
    SW_REQUIRE_NOT_NULL( pChildAgent );

    // `SceneNavigationSubsystem::completeFrameJob` 과 같은 차례: 쓰기 → 일괄 적용 → 펼치기 → 쓴 번호 적기.
    constexpr float32           kDeltaTime = 0.1f;
    vector<SceneTransformWrite> listWrite;
    SW_EXPECT_TRUE( NavAgentCrowdSync::canWriteOnWorker( *pLooseAgent, *runtime._pCrowd ) );
    SW_EXPECT_TRUE( NavAgentCrowdSync::canWriteOnWorker( *pChildAgent, *runtime._pCrowd ) == false ); // 세터로 쓰므로 게임 스레드 몫이다
    SW_REQUIRE_TRUE( writeAndFinish( *pLooseAgent, runtime, kDeltaTime, listWrite ) );
    SW_REQUIRE_TRUE( writeAndFinish( *pChildAgent, runtime, kDeltaTime, listWrite ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listWrite.size() ); // 부모 있는 쪽은 세터로 이미 썼다
    (void)manager.applyTransformBatch( listWrite.data(), static_cast<uint32>( listWrite.size() ) );
    if ( manager.hasDirtySceneTransforms() )
        manager.flushSceneTransforms();
    NavAgentCrowdSync::recordWrittenTransform( *pLooseAgent );
    NavAgentCrowdSync::recordWrittenTransform( *pChildAgent );

    const float3 loosePosition = pLooseScene->getWorldPosition();
    const float3 childPosition = pChildScene->getWorldPosition();
    SW_EXPECT_EQUAL( state._position._x, loosePosition._x );
    SW_EXPECT_EQUAL( state._position._y, loosePosition._y );
    SW_EXPECT_EQUAL( state._position._z, loosePosition._z );
    SW_EXPECT_EQUAL( childPosition._x, loosePosition._x );
    SW_EXPECT_EQUAL( childPosition._y, loosePosition._y );
    SW_EXPECT_EQUAL( childPosition._z, loosePosition._z );

    const float3 looseRotation = pLooseScene->getLocalRotation();
    const float3 childRotation = pChildScene->getLocalRotation();
    SW_EXPECT_TRUE( looseRotation._y != 0.0f ); // 속도 쪽으로 돌았다
    SW_EXPECT_EQUAL( childRotation._x, looseRotation._x );
    SW_EXPECT_EQUAL( childRotation._y, looseRotation._y );
    SW_EXPECT_EQUAL( childRotation._z, looseRotation._z );

    SW_EXPECT_EQUAL( state._position._x, pLooseAgent->getAgentPosition()._x );
    SW_EXPECT_EQUAL( state._velocity._x, pChildAgent->getVelocity()._x );
}

/**
 * @brief [NavAgentCrowdSyncTest] 결함: `Transform` 에이전트를 바깥이 0.5 m 보다 작게 밀면(넉백 · 컨베이어) 군중이 모른 채 제자리로 되돌렸고, 그보다 짧은 순간이동은 길을 다시 찾지 않았다
 *        — 밀림은 군중이 받아들이고, 순간이동이라고 알리면 거리와 무관하게 그 자리에서 다시 찾는다
 */
SW_TEST_CASE( NavAgentCrowdSyncTest, OutsidePushAndTeleportReachTheCrowd )
{
    NavCrowdAgentState state;
    state._position   = float3{ 3.0f, 0.0f, -2.0f };
    state._bOnNavMesh = true;
    vector<unique_ptr<NavMeshState>> listRuntime;
    listRuntime.push_back( make_unique<NavMeshState>() );
    NavMeshState& runtime                  = *listRuntime.back();
    runtime._pNavMesh                      = NavMeshBackend::createNavMesh();
    unique_ptr<FixedStateCrowd> ownedCrowd = make_unique<FixedStateCrowd>( state );
    FixedStateCrowd* const      pCrowd     = ownedCrowd.get();
    runtime._pCrowd                        = std::move( ownedCrowd );

    GameObjectManager      manager;
    GameObject*            pObject = manager.createGameObject( hashed_string( "Walker" ) );
    SceneComponent*        pScene  = pObject->addComponent<SceneComponent>();
    NavMeshAgentComponent* pAgent  = pObject->addComponent<NavMeshAgentComponent>();
    const auto             step    = [&]()
    {
        NavAgentCrowdSync::syncAgentIntoCrowd( *pAgent, runtime, listRuntime );
        vector<SceneTransformWrite> listWrite;
        SW_EXPECT_TRUE( writeAndFinish( *pAgent, runtime, 0.1f, listWrite ) );
        (void)manager.applyTransformBatch( listWrite.data(), static_cast<uint32>( listWrite.size() ) );
        if ( manager.hasDirtySceneTransforms() )
            manager.flushSceneTransforms();
        NavAgentCrowdSync::recordWrittenTransform( *pAgent );
    };
    step(); // 군중에 들었다
    step(); // 스스로 쓴 자리는 바깥의 이동이 아니다
    SW_EXPECT_EQUAL( 0u, pCrowd->_syncCount );
    SW_EXPECT_EQUAL( 0u, pCrowd->_teleportCount );

    pScene->setWorldPosition( state._position + float3{ 0.2f, 0.0f, 0.0f } );
    step();
    SW_EXPECT_EQUAL( 1u, pCrowd->_syncCount );
    SW_EXPECT_NEAR( 3.2f, pCrowd->_receivedPosition._x, 1.0e-4f );
    SW_EXPECT_EQUAL( 0u, pCrowd->_teleportCount );

    pScene->teleportTo( state._position + float3{ 0.3f, 0.0f, 0.0f } );
    step();
    SW_EXPECT_EQUAL( 1u, pCrowd->_teleportCount );
    SW_EXPECT_NEAR( 3.3f, pCrowd->_receivedPosition._x, 1.0e-4f );
    step();
    SW_EXPECT_EQUAL( 1u, pCrowd->_teleportCount );
    SW_EXPECT_EQUAL( 1u, pCrowd->_syncCount );
}

/**
 * @brief [NavAgentCrowdSyncTest] 결함: 군중에 든 뒤 몸 · 움직임 값을 바꾸면 갱신 쪽이 이웃 · 지름길 범위를 채우지 않아 0 이 되었다(DetourCrowd 회피 · 분리 · 지름길이 꺼짐)
 *        — 반지름 0(에이전트 종류 값)이어도 들 때와 바꾼 뒤의 범위가 같고 0 보다 크다. 인스펙터 편집(`onPropertyChanged`)도 군중 값을 다시 넣는다
 */
SW_TEST_CASE( NavAgentCrowdSyncTest, ParamsUpdateKeepsQueryRanges )
{
    NavCrowdAgentState state;
    state._bOnNavMesh = true;
    vector<unique_ptr<NavMeshState>> listRuntime;
    listRuntime.push_back( make_unique<NavMeshState>() );
    NavMeshState& runtime                  = *listRuntime.back();
    runtime._pNavMesh                      = NavMeshBackend::createNavMesh();
    unique_ptr<FixedStateCrowd> ownedCrowd = make_unique<FixedStateCrowd>( state );
    FixedStateCrowd* const      pCrowd     = ownedCrowd.get();
    runtime._pCrowd                        = std::move( ownedCrowd );

    GameObjectManager      manager;
    GameObject*            pObject = manager.createGameObject( hashed_string( "Walker" ) );
    NavMeshAgentComponent* pAgent  = pObject->addComponent<NavMeshAgentComponent>();
    SW_REQUIRE_NOT_NULL( pAgent );
    NavAgentCrowdSync::syncAgentIntoCrowd( *pAgent, runtime, listRuntime );
    const NavCrowdAgentParams added = pCrowd->_receivedParams;
    SW_EXPECT_TRUE( added._collisionQueryRange > 0.0f );
    SW_EXPECT_TRUE( added._pathOptimizationRange > 0.0f );

    pAgent->setMaxSpeed( 5.0f );
    NavAgentCrowdSync::syncAgentIntoCrowd( *pAgent, runtime, listRuntime );
    SW_EXPECT_EQUAL( 1u, pCrowd->_paramsUpdateCount );
    SW_EXPECT_EQUAL( 5.0f, pCrowd->_receivedParams._maxSpeed );
    SW_EXPECT_EQUAL( added._radius, pCrowd->_receivedParams._radius );
    SW_EXPECT_EQUAL( added._height, pCrowd->_receivedParams._height );
    SW_EXPECT_EQUAL( added._collisionQueryRange, pCrowd->_receivedParams._collisionQueryRange );
    SW_EXPECT_EQUAL( added._pathOptimizationRange, pCrowd->_receivedParams._pathOptimizationRange );

    pAgent->onPropertyChanged( pAgent->getTypeInfo()->requireCodeProperty( hashed_string( "_maxAcceleration" ) ).getPropertyName() );
    NavAgentCrowdSync::syncAgentIntoCrowd( *pAgent, runtime, listRuntime );
    SW_EXPECT_EQUAL( 2u, pCrowd->_paramsUpdateCount );
}

/** @brief [NavAgentCrowdSyncTest] 워커가 부르는 `writeAgentResult` 는 군중을 바꾸지 않는다 — 닿은 에이전트의 목표 풀기는 `finishAgentResult` 가 한다 */
SW_TEST_CASE( NavAgentCrowdSyncTest, ArrivalReleasesTheCrowdTargetOnlyWhenFinished )
{
    NavCrowdAgentState state;
    state._bOnNavMesh = true;
    state._moveState  = NavMoveStatus::Arrived;
    NavMeshState runtime;
    unique_ptr<FixedStateCrowd> ownedCrowd = make_unique<FixedStateCrowd>( state );
    FixedStateCrowd* const      pCrowd     = ownedCrowd.get();
    runtime._pCrowd                        = std::move( ownedCrowd );

    GameObjectManager      manager;
    GameObject*            pObject = manager.createGameObject( hashed_string( "Walker" ) );
    NavMeshAgentComponent* pAgent  = pObject->addComponent<NavMeshAgentComponent>();
    SW_REQUIRE_NOT_NULL( pAgent );
    pAgent->setDestination( float3{ 0.0f, 0.0f, 0.0f } );

    const NavAgentWriteResult result = NavAgentCrowdSync::writeAgentResult( *pAgent, runtime, 0.1f );
    SW_EXPECT_TRUE( result._bArrived );
    SW_EXPECT_TRUE( pAgent->getMoveStatus() == NavMoveStatus::Arrived );
    SW_EXPECT_EQUAL( 0u, pCrowd->_resetTargetCount );
    NavAgentCrowdSync::finishAgentResult( *pAgent, runtime, result );
    SW_EXPECT_EQUAL( 1u, pCrowd->_resetTargetCount );
}

/**
 * @brief [NavAgentCrowdSyncTest] 결함: 컨트롤러 방식 에이전트의 결과 쓰기가 모두 게임 스레드에 남아 캐릭터 수만큼 직렬이었다
 *        — 걷는 중이면 워커가 쓰고(속도는 컨트롤러의 잠근 입력 칸에 든다), 링크를 건너는 중이면 게임 스레드가 쓴다(부모 아래 에이전트는 `BatchedWriteMatchesSetterWrite` 가 본다)
 */
SW_TEST_CASE( NavAgentCrowdSyncTest, ControllerAgentWritesOnWorkerUnlessOnLink )
{
    NavCrowdAgentState groundState;
    groundState._bOnNavMesh = true;
    groundState._velocity   = float3{ 1.5f, 0.0f, -0.5f };
    NavMeshState runtime;
    runtime._pCrowd                 = make_unique<FixedStateCrowd>( groundState );
    NavCrowdAgentState crossingLink = groundState;
    crossingLink._bOnOffMeshLink    = true;
    NavMeshState linkRuntime;
    linkRuntime._pCrowd = make_unique<FixedStateCrowd>( crossingLink );

    GameObjectManager             manager;
    GameObject*                   pObject     = manager.createGameObject( hashed_string( "Walker" ) );
    CharacterControllerComponent* pController = pObject->addComponent<CharacterControllerComponent>();
    NavMeshAgentComponent*        pAgent      = pObject->addComponent<NavMeshAgentComponent>();
    SW_REQUIRE_NOT_NULL( pController );
    SW_REQUIRE_NOT_NULL( pAgent );
    pAgent->setDriveMode( NavAgentDriveMode::CharacterController );

    SW_EXPECT_TRUE( NavAgentCrowdSync::canWriteOnWorker( *pAgent, *runtime._pCrowd ) );
    SW_EXPECT_TRUE( NavAgentCrowdSync::canWriteOnWorker( *pAgent, *linkRuntime._pCrowd ) == false ); // 컨트롤러를 군중의 자리로 옮긴다(세터)
    const NavAgentWriteResult result = NavAgentCrowdSync::writeAgentResult( *pAgent, runtime, 0.1f );
    SW_EXPECT_TRUE( result._bWritten );
    const float3 requested = pController->getRequestedMoveVelocity();
    SW_EXPECT_EQUAL( groundState._velocity._x, requested._x );
    SW_EXPECT_EQUAL( groundState._velocity._z, requested._z );
}

/** @brief [NavAgentCrowdSyncTest] 결함: 군중에 들기 전에 건 순간이동(풀에서 꺼낸 직후)이 드는 갱신에서 버려졌다 */
SW_TEST_CASE( NavAgentCrowdSyncTest, WarpBeforeJoiningMovesTheAgent )
{
    NavCrowdAgentState               state;
    vector<unique_ptr<NavMeshState>> listRuntime;
    listRuntime.push_back( make_unique<NavMeshState>() );
    NavMeshState& runtime                  = *listRuntime.back();
    runtime._pNavMesh                      = NavMeshBackend::createNavMesh();
    unique_ptr<FixedStateCrowd> ownedCrowd = make_unique<FixedStateCrowd>( state );
    FixedStateCrowd* const      pCrowd     = ownedCrowd.get();
    runtime._pCrowd                        = std::move( ownedCrowd );

    GameObjectManager      manager;
    GameObject*            pObject = manager.createGameObject( hashed_string( "Walker" ) );
    SceneComponent*        pScene  = pObject->addComponent<SceneComponent>();
    NavMeshAgentComponent* pAgent  = pObject->addComponent<NavMeshAgentComponent>();
    SW_REQUIRE_NOT_NULL( pAgent );
    pAgent->warp( float3{ 4.0f, 0.0f, 1.0f } );
    NavAgentCrowdSync::syncAgentIntoCrowd( *pAgent, runtime, listRuntime );
    SW_EXPECT_EQUAL( 1u, pCrowd->_teleportCount );
    SW_EXPECT_NEAR( 4.0f, pCrowd->_receivedPosition._x, 1.0e-4f );
    SW_EXPECT_NEAR( 4.0f, pScene->getWorldPosition()._x, 1.0e-4f );
}

/** @brief [NavAgentCrowdSyncTest] 걸어 둔 목적지는 상태로 남는다 — 되살린 에이전트가 같은 곳으로 걷고(월드 원점이 옮겨졌어도 같은 절대 자리), 멈춘 에이전트는 쓰는 것이 없다 */
SW_TEST_CASE( NavAgentCrowdSyncTest, DestinationSurvivesRestore )
{
    GameObjectManager      manager;
    GameObject*            pObject = manager.createGameObject( hashed_string( "Walker" ) );
    NavMeshAgentComponent* pAgent  = pObject->addComponent<NavMeshAgentComponent>();
    Archive                empty;
    pAgent->writeState( empty );
    SW_EXPECT_EQUAL( uint64{ 0 }, static_cast<uint64>( empty.getSize() ) );

    pAgent->setDestination( float3{ 1012.0f, 0.0f, -4.0f } );
    Archive archive;
    pAgent->writeState( archive );
    vector<uint8> bytes;
    archive.writeData( bytes );

    GameObjectManager      restoredManager;
    GameObject*            pRestoredObject = restoredManager.createGameObject( hashed_string( "Walker" ) );
    NavMeshAgentComponent* pRestored       = pRestoredObject->addComponent<NavMeshAgentComponent>();
    restoredManager.setWorldOrigin( double3{ 1000.0, 0.0, 0.0 } );
    ComponentStateCodec::restoreComponent( *pRestored, std::move( bytes ) );
    SW_EXPECT_TRUE( pRestored->hasDestination() );
    SW_EXPECT_NEAR( 12.0f, pRestored->getDestination()._x, 1.0e-3f );
    SW_EXPECT_NEAR( -4.0f, pRestored->getDestination()._z, 1.0e-3f );
    SW_EXPECT_TRUE( pRestored->getMoveStatus() == NavMoveStatus::Moving );
}

SW_TEST_FILE_END()
