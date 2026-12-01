#include "pch.h"

#include "Engine/Navigation/Scene/NavAgentCrowdSync.h"

#include "Core/Math/DeterministicMathUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Foundation/WorldOrigin.h"
#include "Engine/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/Navigation/Component/NavMeshLinkComponent.h"
#include "Engine/Navigation/INavMesh.h"
#include "Engine/Navigation/NavMeshSettings.h"
#include "Engine/Navigation/Scene/NavMeshRuntime.h"
#include "Engine/Navigation/Scene/NavStreamRoute.h"
#include "Engine/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/Component/SceneTransformHierarchy.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Physics/Component/CharacterControllerComponent.h"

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
                return agent.getOwner()->getComponent<CharacterControllerComponent>();
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    void NavAgentCrowdSync::syncAgentIntoCrowd( NavMeshAgentComponent& agent, NavMeshRuntime& runtime, const vector<unique_ptr<NavMeshRuntime>>& listRuntime )
    {
        using Internal                                = NavAgentCrowdSyncInternal;
        GameObject*                   pOwner          = agent.getOwner();
        CharacterControllerComponent* pController     = Internal::findDrivenController( agent );
        SceneComponent*               pScene          = pOwner->getPrimarySceneComponent();
        const float3                  currentPosition = pController != nullptr ? pController->getWorldPosition() : ( pScene != nullptr ? pScene->getWorldPosition() : agent._agentPosition );
        INavCrowd&                    crowd           = *runtime._pCrowd;
        const WorldOrigin&            origin          = agent.getWorldOrigin(); // 에이전트는 로컬, 군중은 절대 자리다
        if ( agent._crowdAgentID == NavigationConstant::kInvalidAgentID )
        {
            if ( agent._driveMode == NavAgentDriveMode::CharacterController && pController == nullptr )
                SW_LOG_WARNING_ID( "SceneNavigationSubsystem.NavMeshAgentDrivesCharacter", "NavMesh agent '%#' drives a character controller but the object has none - it does not move", pOwner->getName().c_str() );
            NavCrowdAgentParams    params = agent.makeCrowdParams();
            const NavAgentTypeDef& type   = runtime._pNavMesh->getAgentType();
            if ( params._radius <= 0.0f )
            {
                params._radius                = type._radius;
                params._collisionQueryRange   = type._radius * 12.0f;
                params._pathOptimizationRange = type._radius * 30.0f;
            }
            params._height      = type._height;
            agent._crowdAgentID = crowd.addAgent( origin.toAbsolute( currentPosition ), params );
            if ( agent._crowdAgentID == NavigationConstant::kInvalidAgentID )
            {
                SW_LOG_WARNING_ID( "SceneNavigationSubsystem.NavmeshCrowdFullAgents", "Navmesh '%#' crowd is full (%# agents) - '%#' does not move", runtime._agentType.c_str(), crowd.getMaxAgentCount(),
                                   pOwner->getName().c_str() );
                agent._moveStatus = NavMoveStatus::Failed;
                return;
            }
            for ( size_t runtimeIndex = 0; runtimeIndex < listRuntime.size(); ++runtimeIndex )
            {
                if ( listRuntime[runtimeIndex].get() == &runtime )
                    agent._crowdIndex = static_cast<uint32>( runtimeIndex );
            }
            agent._writtenPosition = currentPosition;
            agent._bHasWritten     = SW_TRUE;
            if ( pScene != nullptr )
                (void)agent._teleport.consume( *pScene ); // 들어오기 전의 순간이동은 이미 이 자리다
            agent._bDestinationDirty = agent._bHasDestination;
            agent._bParamsDirty      = SW_FALSE;
        }
        else if ( agent._bWarpPending == SW_TRUE )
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
        else if ( agent._driveMode != NavAgentDriveMode::Transform )
        {
            // 컨트롤러 · 폰 이동이 옮긴 자리를 받아들인다(SteerOnly 는 군중이 낸 속도를 조종자가 의도로 바꿔 폰이 걸었다).
            crowd.syncAgentPosition( agent._crowdAgentID, origin.toAbsolute( currentPosition ) );
        }
        else
        {
            // 마지막 쓰기 뒤 월드 변경 번호가 그대로면 바깥이 옮기지 않았다 — 거리를 재지 않는다. 밀림(넉백 · 컨베이어 · 움직이는 부모)은 다른 방식처럼 군중이 받아들이고,
            // 순간이동이거나 통로로 이어 갈 수 없게 멀리 옮겼으면 그 자리에서 다시 길을 찾는다.
            const bool bMovedOutside = agent._bHasWritten == SW_TRUE && pScene != nullptr && pScene->getWorldTransformVersion() != agent._writtenTransformVersion;
            const bool bTeleported   = ( pScene != nullptr && agent._teleport.consume( *pScene ).has_value() ) ||
                                     ( bMovedOutside && float3::getHorizontalDistance( currentPosition, agent._writtenPosition ) > Internal::kTeleportDistance );
            if ( bMovedOutside && bTeleported == false )
                crowd.syncAgentPosition( agent._crowdAgentID, origin.toAbsolute( currentPosition ) );
            if ( bTeleported )
            {
                crowd.teleportAgent( agent._crowdAgentID, origin.toAbsolute( currentPosition ) );
                agent._bDestinationDirty = agent._bHasDestination;
                NavStreamRoute::clearAgentRoute( agent );
            }
        }
        agent._bWarpPending = SW_FALSE;
        if ( agent._bParamsDirty == SW_TRUE )
        {
            NavCrowdAgentParams params = agent.makeCrowdParams();
            if ( params._radius <= 0.0f )
                params._radius = runtime._pNavMesh->getAgentType()._radius;
            params._height = runtime._pNavMesh->getAgentType()._height;
            crowd.updateAgentParams( agent._crowdAgentID, params );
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

    bool NavAgentCrowdSync::writeAgentResult( NavMeshAgentComponent& agent, NavMeshRuntime& runtime, float32 deltaTime, vector<SceneTransformWrite>& inoutListWrite )
    {
        using Internal = NavAgentCrowdSyncInternal;
        if ( agent._bVirtualMove == SW_TRUE )
        {
            // 내려간 타일 위 — 군중이 아니라 대략 점을 따라 시간을 진행한다(`NavStreamRoute` 머리말).
            NavStreamRoute::writeVirtualResult( agent, runtime, deltaTime, inoutListWrite );
            return true;
        }
        NavCrowdAgentState state;
        if ( runtime._pCrowd->findAgentState( agent._crowdAgentID, state ) == false )
            return false;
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
        // 링크에 오른 첫 갱신에만 종류 이름을 찾는다(링크 컴포넌트 수만큼 훑는다).
        const bool bEnteredLink = state._bOnOffMeshLink && ( agent._bOnOffMeshLink == SW_FALSE || agent._linkTraversal._linkID != state._link._linkID );
        if ( bEnteredLink )
        {
            const NavMeshLinkComponent* pLink = agent._pSceneNavigation != nullptr ? agent._pSceneNavigation->findLink( state._link._linkID ) : nullptr;
            agent._linkType                   = pLink != nullptr ? pLink->getLinkType() : hashed_string{};
        }
        agent._bOnOffMeshLink = state._bOnOffMeshLink ? SW_TRUE : SW_FALSE;
        agent._linkTraversal  = state._link;
        if ( agent._bHasDestination == SW_TRUE && agent._moveStatus != NavMoveStatus::Arrived )
        {
            const bool bWithinStop = float3::getHorizontalDistance( state._position, agent._destination ) <= agent._stoppingDistance;
            if ( agent._bRouteIntermediate == SW_TRUE && bWithinStop == false )
            {
                // 목적지가 아니라 앞선 타일 가장자리로 가는 중이다 — 닿으면 다시 계획하고 도착으로 두지 않는다.
                NavStreamRoute::handleIntermediateReached( agent, state._position, state._moveState == NavCrowdMoveState::Arrived );
                agent._moveStatus = state._moveState == NavCrowdMoveState::Failed ? NavMoveStatus::Failed : NavMoveStatus::Moving;
            }
            else
            {
                switch ( state._moveState )
                {
                    case NavCrowdMoveState::Failed:
                    {
                        agent._moveStatus = NavMoveStatus::Failed;
                        break;
                    }
                    case NavCrowdMoveState::Arrived:
                    {
                        agent._moveStatus = NavMoveStatus::Arrived;
                        break;
                    }
                    case NavCrowdMoveState::Idle:
                    case NavCrowdMoveState::Pending:
                    case NavCrowdMoveState::Moving:
                    {
                        agent._moveStatus = bWithinStop ? NavMoveStatus::Arrived : NavMoveStatus::Moving;
                        break;
                    }
                }
            }
            if ( agent._moveStatus == NavMoveStatus::Arrived )
            {
                runtime._pCrowd->resetMoveTarget( agent._crowdAgentID );
                NavStreamRoute::clearAgentRoute( agent );
            }
        }

        GameObject*                   pOwner      = agent.getOwner();
        CharacterControllerComponent* pController = Internal::findDrivenController( agent );
        SceneComponent*               pScene      = pOwner->getPrimarySceneComponent();
        // 부모 없는 트랜스폼은 월드가 곧 로컬이다 — 자리 · 회전을 한 건으로 모아 부른 쪽이 한 번에 적용한다(에이전트마다 세터 · 월드 합성을 부르지 않는다).
        const bool          bBatched = pScene != nullptr && pScene->getParent() == nullptr;
        SceneTransformWrite write{};
        if ( pController != nullptr && state._bOnOffMeshLink )
        {
            // 링크(사다리 · 틈)는 물리로 걸을 수 없다 — 건너는 동안은 군중이 정한 위치로 컨트롤러를 옮긴다.
            pController->setMoveVelocity( float3{} );
            pController->setWorldPosition( state._position );
        }
        else if ( pController != nullptr )
        {
            pController->setMoveVelocity( float3{ state._velocity._x, 0.0f, state._velocity._z } );
        }
        else if ( agent._driveMode == NavAgentDriveMode::Transform && pScene != nullptr )
        {
            if ( bBatched )
            {
                write._localPosition = state._position;
                write._bSetPosition  = SW_TRUE;
            }
            else
            {
                pScene->setWorldPosition( state._position );
            }
            agent._writtenPosition = state._position;
            agent._bHasWritten     = SW_TRUE;
        }
        const float32 speed           = MathUtil::sqrt( state._velocity._x * state._velocity._x + state._velocity._z * state._velocity._z );
        const bool    bTurnToVelocity = agent._bUpdateRotation && pScene != nullptr && speed > Internal::kTurnSpeed;
        if ( bTurnToVelocity )
        {
            float3        rotation = pScene->getLocalRotation();
            const float32 wantYaw  = DeterministicMathUtil::atan2( state._velocity._x, state._velocity._z );
            const float32 delta    = MathUtil::wrapAngle( wantYaw - rotation._y );
            const float32 maxTurn  = agent._turnRate * deltaTime;
            rotation._y            = MathUtil::wrapAngle( rotation._y + MathUtil::clamp( delta, -maxTurn, maxTurn ) );
            if ( bBatched )
            {
                write._localRotation = rotation;
                write._bSetRotation  = SW_TRUE;
            }
            else
            {
                pScene->setLocalRotation( rotation );
            }
        }
        if ( write._bSetPosition == SW_TRUE || write._bSetRotation == SW_TRUE )
        {
            write._handle = pScene->getHandle();
            inoutListWrite.push_back( write );
        }
        return true;
    }

    void NavAgentCrowdSync::recordWrittenTransform( NavMeshAgentComponent& agent )
    {
        // 자기 쓰기(자리 · 회전) 뒤의 번호를 적어 다음 갱신이 그것을 바깥 이동으로 보지 않게 한다.
        SceneComponent* pScene = agent.getOwner()->getPrimarySceneComponent();
        if ( agent._driveMode == NavAgentDriveMode::Transform && pScene != nullptr )
            agent._writtenTransformVersion = pScene->getWorldTransformVersion();
    }
} // namespace sw
