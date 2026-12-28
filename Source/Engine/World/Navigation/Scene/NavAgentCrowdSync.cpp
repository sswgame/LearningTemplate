#include "pch.h"

#include "Engine/World/Navigation/Scene/NavAgentCrowdSync.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Navigation/Component/NavMeshLinkComponent.h"
#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Navigation/Scene/NavMeshState.h"
#include "Engine/World/Navigation/Scene/NavStreamRoute.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneTeleportCursor.h"
#include "Engine/World/Object/Component/SceneTransformHierarchy.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"

namespace sw
{
    namespace
    {
        struct NavAgentCrowdSyncInternal
        {
            /** @brief 순간이동이라고 알리지 않고 바깥이 이보다 멀리 옮기면 통로로 이어 가지 않고 다시 길을 찾습니다(미터). */
            static constexpr float32 kTeleportDistance = 0.5f;
            /** @brief 몸을 돌리기 시작하는 속도(m/s)입니다. */
            static constexpr float32 kTurnSpeed = 0.05f;

            /** @brief 에이전트가 속도를 넘길 캐릭터 컨트롤러입니다 — 방식이 `CharacterController` 이고 오브젝트에 있을 때만, 아니면 nullptr 입니다. */
            static CharacterControllerComponent* findDrivenController( const NavMeshAgentComponent& agent )
            {
                if ( agent.getDriveMode() != NavAgentDriveMode::CharacterController )
                    return nullptr;
                return agent.getOwner().getComponent<CharacterControllerComponent>();
            }
        };
    } // namespace

    void NavAgentCrowdSync::syncAgentIntoCrowd( NavMeshAgentComponent& agent, NavMeshState& runtime, const vector<unique_ptr<NavMeshState>>& runtimes )
    {
        using Internal                                = NavAgentCrowdSyncInternal;
        GameObject&                   owner           = agent.getOwner();
        CharacterControllerComponent* pController     = Internal::findDrivenController( agent );
        SceneComponent*               pScene          = agent.findOwnerScene();
        const float3                  currentPosition = pController != nullptr ? pController->getWorldPosition() : ( pScene != nullptr ? pScene->getWorldPosition() : agent._agentPosition );
        INavCrowd&                    crowd           = *runtime._pCrowd;
        const WorldOrigin&            origin          = agent.getWorldOrigin(); // 에이전트는 로컬, 군중은 절대 자리다
        const bool                    bJoining        = agent._crowdAgentID == NavCrowdAgentID{};
        NavExternalMove               outsideMove     = NavExternalMove::None; // 막 넣은 에이전트는 그 자리 그대로다
        if ( bJoining )
        {
            if ( agent._driveMode == NavAgentDriveMode::CharacterController && pController == nullptr )
                SW_LOG_WARNING_ID( "SceneNavigationSubsystem.NavMeshAgentDrivesCharacter", "NavMesh agent '%#' drives a character controller but the object has none - it does not move", owner.getName().c_str() );
            const NavCrowdAgentParams params = agent.makeCrowdParams( runtime._pNavMesh->getAgentType() );
            // 키 복원이면 기록 쪽 슬롯에 넣는다(`INavCrowd::addAgent`). 슬롯을 다른 에이전트가 차지했으면 대신 넣지 않고 오류로 알린다.
            const NavCrowdAgentID savedSlot = agent._pendingCrowdSlot;
            agent._crowdAgentID             = crowd.addAgent( origin.toAbsolute( currentPosition ), params, savedSlot );
            agent._pendingCrowdSlot         = NavCrowdAgentID{};
            if ( agent._crowdAgentID == NavCrowdAgentID{} && savedSlot != NavCrowdAgentID{} )
            {
                SW_LOG_ERROR_ID( "NavAgentCrowdSync.CrowdSlotTaken", "내비메시 에이전트 '%#': 리플레이 키의 군중 슬롯 %# 에 넣지 못했다(다른 에이전트가 차지했다) - 움직이지 않는다", owner.getName().c_str(), savedSlot.getValue() );
                agent._moveStatus = NavMoveStatus::Failed;
                return;
            }
            if ( agent._crowdAgentID == NavCrowdAgentID{} )
            {
                SW_LOG_WARNING_ID( "SceneNavigationSubsystem.NavmeshCrowdFullAgents", "Navmesh '%#' crowd is full (%# agents) - '%#' does not move", runtime._agentType.c_str(), crowd.getMaxAgentCount(),
                                   owner.getName().c_str() );
                agent._moveStatus = NavMoveStatus::Failed;
                return;
            }
            for ( size_t runtimeIndex = 0; runtimeIndex < runtimes.size(); ++runtimeIndex )
            {
                if ( runtimes[runtimeIndex].get() == &runtime )
                    agent._crowdIndex = static_cast<uint32>( runtimeIndex );
            }
            agent._writtenPosition = currentPosition;
            agent._bHasWritten     = SW_TRUE;
            if ( pScene != nullptr )
                (void)agent._teleport.consume( *pScene ); // 들어오기 전의 순간이동은 이미 이 자리다
            // 키 복원 뒤 이 갱신 앞에 건 목적지(AI 의 새 요청)다. 키의 상태를 입은 뒤에도 요청해야 한다 — 기록 쪽은 같은 틱에 요청했다.
            const uint8 requestedSinceRestore = agent._bDestinationDirty;
            agent._bDestinationDirty          = agent._bHasDestination;
            agent._bParamsDirty               = SW_FALSE;
            if ( agent._pendingCrowdState.empty() == false )
            {
                // 키 복원 — 통로 · 속도 · 목표 요청을 기록 그대로 잇는다. 목적지를 다시 요청하면 경로를 처음부터 다시 찾아 기록과 갈린다.
                vector<uint8> bytes;
                bytes.swap( agent._pendingCrowdState );
                if ( crowd.readAgentState( agent._crowdAgentID, bytes ) )
                {
                    agent._bDestinationDirty = requestedSinceRestore;
                    agent._routeRevision     = runtime._pNavMesh->getRevision(); // 기록의 먼 경로를 잇는다 — 판 번호 차이로 다시 계획하지 않는다
                    // 기록에서 이 갱신은 이미 든 에이전트의 갈래를 탔다 — `Transform` 은 키가 실은 바깥 이동을, 다른 방식은 바깥이 옮긴 자리를 받는다.
                    outsideMove = agent._driveMode == NavAgentDriveMode::Transform ? agent._pendingOutsideMove : NavExternalMove::Push;
                    if ( pScene != nullptr )
                        agent._writtenTransformVersion = pScene->getWorldTransformVersion();
                }
                else
                {
                    SW_LOG_ERROR_ID( "NavAgentCrowdSync.CrowdStateRejected", "NavMesh agent '%#': the crowd state of the replay key does not fit this navmesh - the path is found again from the destination",
                                     owner.getName().c_str() );
                }
            }
        }
        else if ( agent._driveMode != NavAgentDriveMode::Transform )
        {
            outsideMove = NavExternalMove::Push; // 컨트롤러 · 폰 이동이 옮긴 자리(SteerOnly 는 군중이 낸 속도를 조종자가 의도로 바꿔 폰이 걸었다)
        }
        else
        {
            outsideMove = classifyExternalMove( agent, agent._teleport );
        }
        // 군중에 들기 전에 건 순간이동(풀에서 꺼낸 직후)도 여기서 한다.
        if ( agent._bWarpPending == SW_TRUE )
        {
            crowd.teleportAgent( agent._crowdAgentID, origin.toAbsolute( agent._pendingWarp ) );
            if ( pController == nullptr && pScene != nullptr )
                pScene->teleportTo( agent._pendingWarp ); // 걸어간 길이 아니다 — 몸 · 칼 궤적 · 화면 속도가 사이를 쓸지 않는다
            else if ( pController != nullptr )
                pController->teleportTo( agent._pendingWarp );
            if ( pScene != nullptr )
                (void)agent._teleport.consume( *pScene ); // 스스로 한 순간이동이다
            agent._writtenPosition   = agent._pendingWarp;
            agent._bDestinationDirty = agent._bHasDestination;
            NavStreamRoute::clearAgentRoute( agent ); // 새 자리에서 다시 계획한다(가상 이동도 끝난다)
        }
        else if ( outsideMove == NavExternalMove::Push )
        {
            crowd.syncAgentPosition( agent._crowdAgentID, origin.toAbsolute( currentPosition ) );
        }
        else if ( outsideMove == NavExternalMove::Teleport )
        {
            crowd.teleportAgent( agent._crowdAgentID, origin.toAbsolute( currentPosition ) );
            agent._bDestinationDirty = agent._bHasDestination;
            NavStreamRoute::clearAgentRoute( agent );
        }
        agent._bWarpPending = SW_FALSE;
        if ( agent._bParamsDirty == SW_TRUE )
        {
            crowd.updateAgentParams( agent._crowdAgentID, agent.makeCrowdParams( runtime._pNavMesh->getAgentType() ) );
            agent._bParamsDirty = SW_FALSE;
        }
        // 스트리밍 월드의 먼 경로 — 타일이 오르내렸거나 가상 이동이 오른 타일에 들었으면 다시 계획한다.
        NavStreamRoute::refreshAgent( agent, runtime, currentPosition );
        if ( agent._bDestinationDirty == SW_TRUE )
        {
            agent._bDestinationDirty = SW_FALSE;
            if ( agent._bHasDestination == SW_FALSE )
            {
                NavStreamRoute::clearAgentRoute( agent );
                crowd.resetMoveTarget( agent._crowdAgentID );
            }
            else if ( NavStreamRoute::usesRoutes( runtime ) )
            {
                NavStreamRoute::requestAgentMove( agent, runtime, currentPosition );
            }
            else
            {
                agent._moveStatus = crowd.requestMoveTarget( agent._crowdAgentID, origin.toAbsolute( agent._destination ) ) ? NavMoveStatus::Moving : NavMoveStatus::Failed;
            }
        }
    }

    NavExternalMove NavAgentCrowdSync::classifyExternalMove( const NavMeshAgentComponent& agent, SceneTeleportCursor& inoutCursor )
    {
        const SceneComponent* pScene = agent.findOwnerScene();
        if ( pScene == nullptr )
            return NavExternalMove::None;
        // 마지막 쓰기 뒤 월드 변경 번호가 그대로면 바깥이 옮기지 않았다 — 거리를 재지 않는다. 순간이동이거나 통로로 이어 갈 수 없게 멀리 옮겼으면 `Teleport` 다.
        const bool bMovedOutside = agent._bHasWritten == SW_TRUE && pScene->getWorldTransformVersion() != agent._writtenTransformVersion;
        const bool bTeleported   = inoutCursor.consume( *pScene ).has_value() ||
                                   ( bMovedOutside && float3::getHorizontalDistance( pScene->getWorldPosition(), agent._writtenPosition ) > NavAgentCrowdSyncInternal::kTeleportDistance );
        if ( bTeleported )
            return NavExternalMove::Teleport;
        return bMovedOutside ? NavExternalMove::Push : NavExternalMove::None;
    }

    bool NavAgentCrowdSync::canWriteOnWorker( const NavMeshAgentComponent& agent, const INavCrowd& crowd )
    {
        // 가상 이동은 군중을 옮기고, 부모 있는 트랜스폼은 세터로 다른 상태를 쓴다.
        if ( agent._bVirtualMove == SW_TRUE )
            return false;
        const SceneComponent* pScene = agent.findOwnerScene();
        if ( pScene != nullptr && pScene->getParent() != nullptr )
            return false;
        if ( agent._driveMode != NavAgentDriveMode::CharacterController )
            return true;
        // 컨트롤러 방식: 속도 넘기기(`setMoveVelocity`)는 잠근 입력 칸에 적는 것이라 아무 스레드에서 된다. 링크 위에서는 컨트롤러를 군중의 자리로 옮기므로(세터) 게임 스레드 몫이다.
        NavCrowdAgentState state;
        return crowd.tryGetAgentState( agent._crowdAgentID, state ) && state._bOnOffMeshLink == false;
    }

    NavAgentWriteResult NavAgentCrowdSync::writeAgentResult( NavMeshAgentComponent& agent, NavMeshState& runtime, float32 deltaTime )
    {
        using Internal = NavAgentCrowdSyncInternal;
        NavAgentWriteResult result{};
        if ( agent._bVirtualMove == SW_TRUE )
        {
            // 내려간 타일 위 — 군중이 아니라 대략 점을 따라 시간을 진행한다(`NavStreamRoute` 머리말).
            NavStreamRoute::writeVirtualResult( agent, runtime, deltaTime, result._write );
            result._bWritten = true;
            return result;
        }
        NavCrowdAgentState state;
        if ( runtime._pCrowd->tryGetAgentState( agent._crowdAgentID, state ) == false )
            return result;
        result._bWritten          = true;
        const WorldOrigin& origin = agent.getWorldOrigin();
        state._position           = origin.toLocal( state._position ); // 이 아래로는 모두 로컬이다
        state._target             = origin.toLocal( state._target );
        state._nextCorner         = origin.toLocal( state._nextCorner );
        state._link._start        = origin.toLocal( state._link._start );
        state._link._end          = origin.toLocal( state._link._end );
        agent._agentPosition      = state._position;
        agent._velocity           = state._velocity;
        agent._desiredVelocity    = state._desiredVelocity;
        agent._nextCorner         = state._nextCorner;
        agent._bOnNavMesh         = state._bOnNavMesh ? SW_TRUE : SW_FALSE;
        // 링크에 오른 첫 갱신에만 종류 이름을 찾는다. 찾기는 링크의 월드 캐시를 채울 수 있어 `finishAgentResult` 가 한다.
        result._bEnteredLink  = state._bOnOffMeshLink && ( agent._bOnOffMeshLink == SW_FALSE || agent._linkTraversal._linkID != state._link._linkID );
        agent._bOnOffMeshLink = state._bOnOffMeshLink ? SW_TRUE : SW_FALSE;
        agent._linkTraversal  = state._link;
        if ( agent._bHasDestination == SW_TRUE && agent._moveStatus != NavMoveStatus::Arrived )
        {
            const bool bWithinStop = float3::getHorizontalDistance( state._position, agent._destination ) <= agent._stoppingDistance;
            if ( agent._bRouteIntermediate == SW_TRUE && bWithinStop == false )
            {
                // 목적지가 아니라 앞선 타일 가장자리로 가는 중이다 — 닿으면 다시 계획하고 도착으로 두지 않는다.
                NavStreamRoute::handleIntermediateReached( agent, state._position, state._moveState == NavMoveStatus::Arrived );
                agent._moveStatus = state._moveState == NavMoveStatus::Failed ? NavMoveStatus::Failed : NavMoveStatus::Moving;
            }
            else
            {
                switch ( state._moveState )
                {
                    case NavMoveStatus::Failed:
                    {
                        agent._moveStatus = NavMoveStatus::Failed;
                        break;
                    }
                    case NavMoveStatus::Arrived:
                    {
                        agent._moveStatus = NavMoveStatus::Arrived;
                        break;
                    }
                    case NavMoveStatus::Idle:
                    case NavMoveStatus::Moving:
                    {
                        agent._moveStatus = bWithinStop ? NavMoveStatus::Arrived : NavMoveStatus::Moving;
                        break;
                    }
                }
            }
            if ( agent._moveStatus == NavMoveStatus::Arrived )
            {
                result._bArrived = true;
                NavStreamRoute::clearAgentRoute( agent );
            }
        }

        CharacterControllerComponent* pController = Internal::findDrivenController( agent );
        SceneComponent*               pScene      = agent.findOwnerScene();
        // 부모 없는 트랜스폼은 월드가 곧 로컬이다 — 자리 · 회전을 한 건으로 모아 부른 쪽이 한 번에 적용한다(에이전트마다 세터 · 월드 합성을 부르지 않는다).
        const bool           bBatched = pScene != nullptr && pScene->getParent() == nullptr;
        SceneTransformWrite& write    = result._write;
        // 링크(사다리 · 틈)는 물리로 걸을 수 없다 — 건너는 동안은 군중이 정한 위치로 컨트롤러를 옮긴다.
        if ( pController != nullptr && state._bOnOffMeshLink == false )
            pController->setMoveVelocity( float3{ state._velocity._x, 0.0f, state._velocity._z } );
        else
            writeAgentPosition( agent, state._position, write );
        const float32 speed           = MathUtil::sqrt( state._velocity._x * state._velocity._x + state._velocity._z * state._velocity._z );
        const bool    bTurnToVelocity = agent._bUpdateRotation && pScene != nullptr && speed > Internal::kTurnSpeed;
        if ( bTurnToVelocity )
        {
            float3        rotation = pScene->getLocalRotation();
            const float32 wantYaw  = OrientationUtil::computeYaw( state._velocity );
            const float32 delta    = MathUtil::wrapAngle( wantYaw - rotation._y );
            const float32 maxTurn  = agent._turnRate * deltaTime;
            rotation._y            = MathUtil::wrapAngle( rotation._y + MathUtil::clamp( delta, -maxTurn, maxTurn ) );
            if ( bBatched )
                write.setValue( SceneTransformPage::LocalValueBit::Rotation, rotation );
            else
                pScene->setLocalRotation( rotation );
        }
        if ( pScene != nullptr && write.getValueMask() != SceneTransformPage::LocalValueBit::None ) // 모은 쓰기는 씬 컴포넌트가 있을 때만 생긴다
            write._handle = pScene->getHandle();
        return result;
    }

    void NavAgentCrowdSync::finishAgentResult( NavMeshAgentComponent& agent, NavMeshState& runtime, const NavAgentWriteResult& result )
    {
        if ( result._bEnteredLink )
        {
            const NavMeshLinkComponent* pLink = agent._pSceneNavigation != nullptr ? agent._pSceneNavigation->findLink( agent._linkTraversal._linkID ) : nullptr;
            agent._linkType                   = pLink != nullptr ? pLink->getLinkType() : hashed_string{};
        }
        if ( result._bArrived )
            runtime._pCrowd->resetMoveTarget( agent._crowdAgentID );
    }

    void NavAgentCrowdSync::writeAgentPosition( NavMeshAgentComponent& agent, const float3& position, SceneTransformWrite& inoutWrite )
    {
        CharacterControllerComponent* pController = NavAgentCrowdSyncInternal::findDrivenController( agent );
        if ( pController != nullptr )
        {
            pController->setMoveVelocity( float3{} );
            pController->setWorldPosition( position );
            return;
        }
        SceneComponent* pScene = agent.findOwnerScene();
        if ( agent._driveMode != NavAgentDriveMode::Transform || pScene == nullptr )
            return;
        agent._writtenPosition = position;
        agent._bHasWritten     = SW_TRUE;
        if ( pScene->getParent() != nullptr )
        {
            pScene->setWorldPosition( position );
            return;
        }
        inoutWrite._handle = pScene->getHandle();
        inoutWrite.setValue( SceneTransformPage::LocalValueBit::Position, position );
    }

    void NavAgentSimulationState::serializeState( StateIO& io )
    {
        io.flag( _bHasDestination );
        io.enumValue( _moveStatus, NavMoveStatus::Failed );
        io.flag( _bOnNavMesh );
        io.flag( _bOnOffMeshLink );
        for ( float3* pValue : { &_destination, &_agentPosition, &_nextCorner, &_linkStart, &_linkEnd, &_velocity, &_desiredVelocity } )
        {
            io.value( *pValue );
        }
        io.value( _linkProgress );
        io.value( _linkID );
        io.value( _crowdBytes );
        io.value( _crowdSlot );
        io.validate( _crowdSlot <= static_cast<uint32>( std::numeric_limits<int32>::max() ) ); // 슬롯은 `NavCrowdAgentID`(int32)로 돌아간다
        io.flag( _bRouteIntermediate );
        io.flag( _bVirtualMove );
        io.flag( _bVirtualOverLoaded );
        io.flag( _bDestinationDirty );
        io.flag( _bWarpPending );
        io.value( _pendingWarp );
        io.enumValue( _outsideMove, NavExternalMove::Teleport );
        io.value( _routeTarget );
        io.list( _routePoints, sizeof( float3 ), [&io]( float3& point )
        { io.value( point ); } );
    }

    void NavAgentCrowdSync::captureAgentState( const NavMeshAgentComponent& agent, const INavCrowd* pCrowd, NavAgentSimulationState& outState )
    {
        const WorldOrigin& origin    = agent.getWorldOrigin();
        outState                     = NavAgentSimulationState{};
        outState._bHasDestination    = agent._bHasDestination == SW_TRUE;
        outState._moveStatus         = agent._moveStatus;
        outState._bOnNavMesh         = agent._bOnNavMesh == SW_TRUE;
        outState._bOnOffMeshLink     = agent._bOnOffMeshLink == SW_TRUE;
        outState._destination        = origin.toAbsolute( agent._destination );
        outState._agentPosition      = origin.toAbsolute( agent._agentPosition );
        outState._nextCorner         = origin.toAbsolute( agent._nextCorner );
        outState._linkStart          = origin.toAbsolute( agent._linkTraversal._start );
        outState._linkEnd            = origin.toAbsolute( agent._linkTraversal._end );
        outState._velocity           = agent._velocity;
        outState._desiredVelocity    = agent._desiredVelocity;
        outState._linkProgress       = agent._linkTraversal._progress;
        outState._linkID             = agent._linkTraversal._linkID;
        outState._bRouteIntermediate = agent._bRouteIntermediate == SW_TRUE;
        outState._bVirtualMove       = agent._bVirtualMove == SW_TRUE;
        outState._bVirtualOverLoaded = agent._bVirtualOverLoaded == SW_TRUE;
        outState._routeTarget        = origin.toAbsolute( agent._routeTarget );
        for ( const float3& point : agent._routePoints )
        {
            outState._routePoints.push_back( origin.toAbsolute( point ) );
        }
        // 뜬 때 아직 다음 갱신을 기다리는 요청 — 싣지 않으면 기록 쪽만 한다.
        outState._bDestinationDirty = agent._bDestinationDirty == SW_TRUE;
        outState._bWarpPending      = agent._bWarpPending == SW_TRUE;
        if ( outState._bWarpPending )
            outState._pendingWarp = origin.toAbsolute( agent._pendingWarp );
        if ( agent._driveMode == NavAgentDriveMode::Transform && agent._crowdAgentID != NavCrowdAgentID{} )
        {
            SceneTeleportCursor cursor = agent._teleport; // 읽기만 한다 — 기록 쪽의 다음 갱신이 같은 이동을 받아야 한다
            outState._outsideMove      = classifyExternalMove( agent, cursor );
        }
        if ( pCrowd != nullptr && agent._crowdAgentID != NavCrowdAgentID{} )
            (void)pCrowd->writeAgentState( agent._crowdAgentID, outState._crowdBytes ); // 군중에 없는 번호면 빈 바이트(쓰기가 실패하면 군중이 오류를 남긴다) — 되돌린 에이전트는 목적지에서 경로를 찾는다
        // 되돌린 쪽은 같은 슬롯에 넣는다(`INavCrowd::addAgent`). Detour 는 슬롯 차례로 돌며 경로 요청 줄 · 위상 최적화의 동률을 가르고, 빈 슬롯은 뒤에 든 에이전트가 채운다.
        if ( outState._crowdBytes.empty() == false )
            outState._crowdSlot = static_cast<uint32>( agent._crowdAgentID.getValue() );
    }

    bool NavAgentCrowdSync::applyAgentState( NavMeshAgentComponent& agent, NavAgentSimulationState&& state )
    {
        const WorldOrigin& origin         = agent.getWorldOrigin();
        agent._bHasDestination            = state._bHasDestination ? SW_TRUE : SW_FALSE;
        agent._moveStatus                 = state._moveStatus;
        agent._bOnNavMesh                 = state._bOnNavMesh ? SW_TRUE : SW_FALSE;
        agent._bOnOffMeshLink             = state._bOnOffMeshLink ? SW_TRUE : SW_FALSE;
        agent._destination                = origin.toLocal( state._destination );
        agent._agentPosition              = origin.toLocal( state._agentPosition );
        agent._nextCorner                 = origin.toLocal( state._nextCorner );
        agent._linkTraversal._start       = origin.toLocal( state._linkStart );
        agent._linkTraversal._end         = origin.toLocal( state._linkEnd );
        agent._linkTraversal._progress    = state._linkProgress;
        agent._linkTraversal._linkID      = state._linkID;
        agent._velocity                   = state._velocity;
        agent._desiredVelocity            = state._desiredVelocity;
        const NavMeshLinkComponent* pLink = state._bOnOffMeshLink && agent._pSceneNavigation != nullptr ? agent._pSceneNavigation->findLink( state._linkID ) : nullptr;
        agent._linkType                   = pLink != nullptr ? pLink->getLinkType() : hashed_string{};
        agent._bRouteIntermediate         = state._bRouteIntermediate ? SW_TRUE : SW_FALSE;
        agent._bVirtualMove               = state._bVirtualMove ? SW_TRUE : SW_FALSE;
        agent._bVirtualOverLoaded         = state._bVirtualOverLoaded ? SW_TRUE : SW_FALSE;
        agent._routeTarget                = origin.toLocal( state._routeTarget );
        agent._routePoints.clear();
        for ( const float3& point : state._routePoints )
        {
            agent._routePoints.push_back( origin.toLocal( point ) );
        }
        // 다시 세운 주인(감독의 적)이 건 순간이동 · 목적지 요청은 키의 상태가 덮는다. 군중 바이트가 없으면 군중에 넣을 때 목적지에서 경로를 찾는다.
        agent._bWarpPending       = state._bWarpPending ? SW_TRUE : SW_FALSE;
        agent._pendingWarp        = origin.toLocal( state._pendingWarp );
        agent._pendingOutsideMove = state._outsideMove;
        // 군중 바이트가 있으면 넣은 목표 요청은 그 안에 있다. 키의 밀린 요청과 여기 뒤에 새로 건 요청만 남는다(`syncAgentIntoCrowd`).
        const uint8 keyDirty     = state._bDestinationDirty ? SW_TRUE : SW_FALSE;
        agent._bDestinationDirty = state._crowdBytes.empty() ? agent._bHasDestination : keyDirty;
        agent._pendingCrowdSlot  = state._crowdBytes.empty() ? NavCrowdAgentID{} : NavCrowdAgentID{ static_cast<int32>( state._crowdSlot ) };
        agent._pendingCrowdState = std::move( state._crowdBytes );
        return agent._pendingCrowdSlot != NavCrowdAgentID{};
    }

    void NavAgentCrowdSync::recordWrittenTransform( NavMeshAgentComponent& agent )
    {
        // 자기 쓰기(자리 · 회전) 뒤의 번호를 적어 다음 갱신이 그것을 바깥 이동으로 보지 않게 한다.
        SceneComponent* pScene = agent.findOwnerScene();
        if ( agent._driveMode == NavAgentDriveMode::Transform && pScene != nullptr )
            agent._writtenTransformVersion = pScene->getWorldTransformVersion();
    }
} // namespace sw
