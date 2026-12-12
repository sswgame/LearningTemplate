#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Graphics/Debug/IVisualLogger.h"
#include "Engine/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/AI/BehaviorTreeAsset.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    namespace
    {
        struct AIControllerComponentInternal
        {
            /** @brief 이보다 짧은 이동 방향은 "서 있다" 로 봅니다(바라보기를 바꾸지 않는다). */
            static constexpr float32    kMinMoveLength = 1.0e-3f;
            static constexpr FormatDesc kStateFormat{ "AICS" };

            /** @brief 방금 한 판단(상태 이름 · 행동 트리의 머문 잎)을 비주얼 로거에 적습니다. 로거가 꺼져 있으면 하는 일이 없다. */
            static void logDecision( const AIControllerComponent& controller, const PawnComponent& pawn )
            {
                IVisualLogger* const        pLogger    = game::findSubsystem<IVisualLogger>();
                const GameObject* const     pPawnOwner = pawn.getOwner();
                const SceneComponent* const pScene     = pPawnOwner != nullptr ? pPawnOwner->getPrimarySceneComponent() : nullptr;
                const bool                  bLogging   = pLogger != nullptr && pLogger->isEnabled();
                if ( bLogging == false || pScene == nullptr )
                    return;
                const BehaviorTreeRunner* const          pRunner = controller.getBehaviorTreeRunner();
                const utf8* const                        pLeaf   = pRunner != nullptr ? pRunner->getActiveLeafName() : nullptr;
                StringBuilder<constant::buffer::kMax256> text;
                text.appendFormat( "%# / %#", controller.getStateName().c_str(), pLeaf != nullptr ? pLeaf : "-" );
                pLogger->logText( pPawnOwner->getObjectID(), hashed_string( AIControllerComponent::kDebugCategoryName ),
                                  AbsolutePosition{ pPawnOwner->getManager()->getWorldOrigin().toAbsolute( pScene->getWorldPosition() ) }, text.view(), float4( 1.0f, 1.0f, 1.0f, 1.0f ) );
            }
        };

        const StatefulComponentRegistrar<AIControllerComponent> s_aIControllerComponentStateRegistration{ "AIControllerComponent" };
    } // namespace
} // namespace sw

namespace sw
{
    AIControllerComponent::AIControllerComponent()
        : _pBehaviorTree{}
        , _runner{}
        , _thinkSchedule{}
        , _blackboard{}
        , _stateName{}
        , _pending{}
        , _destination{}
        , _focusPoint{}
        , _pressedButtonMask{ 0 }
        , _heldButtonMask{ 0 }
        , _moveStatus{ NavMoveStatus::Idle }
        , _bHasDestination{ SW_FALSE }
        , _bHasFocus{ SW_FALSE }
        , _bDestinationSent{ SW_FALSE }
        , _bStopPending{ SW_FALSE }
        , _bWarnedDriveMode{ SW_FALSE }
        , _bTreeRequired{ SW_FALSE }
        , _bTreePrepared{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    SpawnStateReset AIControllerComponent::resetToSpawnState()
    {
        unpossess();
        _runner.reset();
        _thinkSchedule = ControlFrameInterval{};
        _blackboard.clear();
        _stateName         = hashed_string{};
        _pending           = ControlIntent{};
        _destination       = float3{};
        _focusPoint        = float3{};
        _pressedButtonMask = 0;
        _heldButtonMask    = 0;
        _moveStatus        = NavMoveStatus::Idle;
        _bHasDestination   = SW_FALSE;
        _bHasFocus         = SW_FALSE;
        _bDestinationSent  = SW_FALSE;
        _bStopPending      = SW_FALSE;
        return SpawnStateReset::Reset;
    }

    void AIControllerComponent::onPostLoad()
    {
        ControllerComponent::onPostLoad();
        for ( const BlackboardKeyDeclaration& key : _listBlackboardKey )
        {
            _blackboard.declareByName( key._name, key._kind );
        }
    }

    bool AIControllerComponent::prepareBehaviorTree()
    {
        if ( _bTreePrepared == SW_TRUE )
            return _pBehaviorTree != nullptr;
        _bTreePrepared   = SW_TRUE;
        const utf8* name = getOwner() != nullptr ? getOwner()->getName().c_str() : "?";
        if ( _behaviorTree.empty() )
        {
            if ( _bTreeRequired == SW_TRUE )
                SW_LOG_ERROR_ID( "AIControllerComponent.BehaviorTreeMissing", "AI controller '%#' decides only through a behavior tree but _behaviorTree is empty - it stands still", name );
            return false;
        }
        if ( _thinkInterval == 0 )
        {
            SW_LOG_ERROR_ID( "AIControllerComponent.ThinkIntervalZero", "AI controller '%#' has _thinkInterval 0 - set 1 or more (1 thinks every control frame); it stands still", name );
            return false;
        }
        _pBehaviorTree = _behaviorTree.acquire();
        if ( _pBehaviorTree == nullptr || _pBehaviorTree->getTree().isValid() == false )
        {
            SW_LOG_ERROR_ID( "AIControllerComponent.BehaviorTreeUnreadable", "AI controller '%#' could not read behavior tree '%#' - it stands still", name, _behaviorTree.path() );
            _pBehaviorTree = nullptr;
            return false;
        }
        if ( _pBehaviorTree->getTree().validateBlackboard( _blackboard, _behaviorTree.path() ) == false )
        {
            SW_LOG_ERROR_ID( "AIControllerComponent.BehaviorTreeBlackboard", "AI controller '%#' cannot run behavior tree '%#': its blackboard keys do not match - it stands still", name, _behaviorTree.path() );
            _pBehaviorTree = nullptr;
            return false;
        }
        // 트리의 동작 · 조건이 이 조종자를 칸으로 찾는다(`AIControllerSlot`). 블랙보드 칸과 씨앗은 실행기가 틱마다 얹는다.
        GameplayContext world;
        world.set<AIControllerSlot>( this );
        _runner.initialize( &_pBehaviorTree->getTree() );
        _runner.setGameplayContext( world );
        return true;
    }

    void AIControllerComponent::think( const ControlFrameContext& context, const PawnComponent& pawn )
    {
        if ( prepareBehaviorTree() == false )
        {
            if ( _bTreeRequired == SW_TRUE )
                stopMoving();
            return;
        }
        // 판단은 간격마다 한 번, 그 사이 시간을 모아 돈다. 바라보기 · 이동 축은 매 프레임 이번 프레임 시간으로 낸다(목표는 판단 사이에도 남는다).
        // 차례를 흩는 위상은 폰 오브젝트 이름의 해시다. 같은 간격의 적들이 한 프레임에 몰려 돌지 않고, 다시 세운 조종자(키 복원 · 다른 실행의 재생)도 같은 프레임에 판단한다.
        // 컴포넌트 id 는 실행마다 새로 매겨져 쓰지 않는다. shortcut: 이름이 같은 폰끼리는 같은 프레임에 돈다. 몰림이 측정되면 스폰한 쪽이 이름에 차례를 붙인다.
        ControlFrameContext thinkContext = context;
        if ( _thinkSchedule.advance( context, _thinkInterval, static_cast<uint32>( pawn.getOwnerName().getHash() ), thinkContext._deltaTime ) == false )
            return;
        updateBlackboard( thinkContext, pawn );
        (void)_runner.tick( _blackboard, this, thinkContext._deltaTime.count() ); // 루트의 결과는 쓰지 않는다 — 잎이 이미 목표를 정했다
        if constexpr ( build::kShipping == false )
            AIControllerComponentInternal::logDecision( *this, pawn );
    }

    void AIControllerComponent::produceIntent( const ControlFrameContext& context, const PawnComponent& pawn, ControlIntent& outIntent )
    {
        // 틱 사이(think 밖)에 부른 pressButton · setAnalog 도 이번 의도에 싣는다 — 낸 뒤에 비운다.
        think( context, pawn );
        outIntent           = _pending;
        outIntent._viewTick = context._viewTick;
        _pending            = ControlIntent{};
        outIntent._buttonDown |= _heldButtonMask | _pressedButtonMask;
        produceMove( context, pawn, outIntent );
        // 발동은 이번 틱의 조종 회전으로 낸다.
        for ( int32 buttonIndex = 0; buttonIndex < ControlIntent::kButtonCount; ++buttonIndex )
        {
            if ( ( _pressedButtonMask & ( 1u << buttonIndex ) ) != 0 )
                outIntent.addTrigger( buttonIndex, getControlYaw(), getControlPitch(), context._viewTick );
        }
        _pressedButtonMask = 0;
    }

    void AIControllerComponent::produceMove( const ControlFrameContext& context, const PawnComponent& pawn, ControlIntent& inoutIntent )
    {
        using Internal = AIControllerComponentInternal;

        const GameObject*     pPawnOwner = pawn.getOwner();
        const SceneComponent* pScene     = pPawnOwner != nullptr ? pPawnOwner->getPrimarySceneComponent() : nullptr;
        if ( pScene == nullptr )
            return;
        const float3  position      = pScene->getWorldPosition();
        const float3  moveDirection = computeMoveDirection( pawn, position );
        const float32 moveLength    = MathUtil::sqrt( moveDirection._x * moveDirection._x + moveDirection._z * moveDirection._z );

        // 바라보기 — 초점이 있으면 그쪽(요 · 피치), 없으면 움직이는 쪽(요만, 피치는 0 으로).
        const float32 maxStep = _turnRate * context._deltaTime.count();
        float32       yaw     = getControlYaw();
        float32       pitch   = getControlPitch();
        if ( _bHasFocus == SW_TRUE )
        {
            const float3  toFocus    = _focusPoint - position;
            const float32 horizontal = MathUtil::sqrt( toFocus._x * toFocus._x + toFocus._z * toFocus._z );
            if ( horizontal > Internal::kMinMoveLength )
                yaw = OrientationUtil::turnTowardAngle( yaw, MathUtil::atan2( toFocus._x, toFocus._z ), maxStep );
            const float32 targetPitch = MathUtil::clamp( MathUtil::atan2( toFocus._y, horizontal ), -pawn.getMaxPitch(), pawn.getMaxPitch() );
            pitch                     = OrientationUtil::turnTowardAngle( pitch, targetPitch, maxStep );
        }
        else if ( moveLength > Internal::kMinMoveLength )
        {
            yaw   = OrientationUtil::turnTowardAngle( yaw, MathUtil::atan2( moveDirection._x, moveDirection._z ), maxStep );
            pitch = OrientationUtil::turnTowardAngle( pitch, 0.0f, maxStep );
        }
        setControlRotation( yaw, pitch );

        // 이동 축은 이번 조종 요 기준이다(시스템이 같은 요를 의도에 넣는다).
        inoutIntent._controlYaw = yaw;
        inoutIntent.setWorldMove( moveDirection );
    }

    float3 AIControllerComponent::computeMoveDirection( const PawnComponent& pawn, const float3& pawnPosition )
    {
        GameObject*            pPawnOwner = pawn.getOwner();
        NavMeshAgentComponent* pAgent     = pPawnOwner != nullptr ? pPawnOwner->getComponent<NavMeshAgentComponent>() : nullptr;
        if ( pAgent != nullptr )
            return updateAgentMoveDirection( *pAgent );
        if ( _bHasDestination == SW_FALSE )
            return float3{};
        const float32 deltaX   = _destination._x - pawnPosition._x;
        const float32 deltaZ   = _destination._z - pawnPosition._z;
        const float32 distance = MathUtil::sqrt( deltaX * deltaX + deltaZ * deltaZ );
        if ( distance <= _arriveDistance )
        {
            _bHasDestination = SW_FALSE;
            _moveStatus      = NavMoveStatus::Arrived;
            return float3{};
        }
        return float3{ deltaX / distance, 0.0f, deltaZ / distance };
    }

    float3 AIControllerComponent::updateAgentMoveDirection( NavMeshAgentComponent& agent )
    {
        // 에이전트는 경로 · 군중 회피로 속도만 낸다(SteerOnly) — 그 속도를 이동 축으로 넣고, 움직이는 것은 플레이어와 같은 폰 이동이다.
        if ( agent.getDriveMode() != NavAgentDriveMode::SteerOnly && _bWarnedDriveMode == SW_FALSE )
        {
            _bWarnedDriveMode = SW_TRUE;
            SW_LOG_WARNING_ID( "AIControllerComponent.AIControllerSteersNavmesh", "AI controller '%#' steers a navmesh agent whose drive mode is not SteerOnly - the agent moves the body itself, the controller adds no move intent",
                               getOwner() != nullptr ? getOwner()->getName().c_str() : "?" );
        }
        if ( _bStopPending == SW_TRUE )
        {
            agent.stop();
            _bStopPending = SW_FALSE;
        }
        if ( _bHasDestination == SW_FALSE )
            return float3{};
        if ( _bDestinationSent == SW_FALSE )
        {
            // 이번 프레임의 내비게이션 단계가 경로를 잡는다 — 처음 걸면 속도는 다음 프레임부터 읽는다. 이미 걷던 중(목적지만 바꿈)이면 지금 속도를 그대로
            // 쓴다 — 쫓는 적이 목적지를 고칠 때마다 한 프레임 서면 걸음이 끊긴다.
            const bool bWasMoving = agent.hasDestination() && agent.getMoveStatus() == NavMoveStatus::Moving;
            agent.setDestination( _destination );
            _bDestinationSent = SW_TRUE;
            if ( bWasMoving == false )
                return float3{};
        }
        const NavMoveStatus status = agent.getMoveStatus();
        if ( status == NavMoveStatus::Arrived || status == NavMoveStatus::Failed )
        {
            _bHasDestination  = SW_FALSE;
            _bDestinationSent = SW_FALSE;
            _moveStatus       = status;
            return float3{};
        }
        if ( agent.getDriveMode() != NavAgentDriveMode::SteerOnly )
            return float3{};
        const float32 maxSpeed = agent.getMaxSpeed();
        const float3& velocity = agent.getVelocity();
        if ( maxSpeed <= 0.0f )
            return float3{};
        float3        direction{ velocity._x / maxSpeed, 0.0f, velocity._z / maxSpeed };
        const float32 length = MathUtil::sqrt( direction._x * direction._x + direction._z * direction._z );
        if ( length > 1.0f )
            direction = float3{ direction._x / length, 0.0f, direction._z / length };
        return direction;
    }

    void AIControllerComponent::serializeState( StateIO& io )
    {
        const GameObject* pOwner = getOwner();
        if ( pOwner == nullptr || pOwner->getManager() == nullptr )
            return;
        // 쓸 값으로 채운 사본을 놓고, 읽을 때는 끝까지 맞으면 옮긴다.
        const WorldOrigin&      origin     = pOwner->getManager()->getWorldOrigin();
        Blackboard              blackboard = _blackboard;
        BehaviorTreeRunnerState runnerState;
        if ( io.isWriting() )
            _runner.captureState( runnerState );
        for ( float3& target : runnerState._listMoveTarget )
        {
            target = origin.toAbsolute( target );
        }
        hashed_string stateName    = _stateName;
        float3        destination  = origin.toAbsolute( _destination );
        float3        focusPoint   = origin.toAbsolute( _focusPoint );
        float32       thinkElapsed = _thinkSchedule._elapsed.count();
        float32       arrAnalog[ControlIntent::kAnalogCount]{};
        uint32        heldButtonMask    = _heldButtonMask;
        uint32        pressedButtonMask = _pressedButtonMask;
        NavMoveStatus moveStatus        = _moveStatus;
        uint8         bHasDestination   = static_cast<uint8>( _bHasDestination );
        uint8         bHasFocus         = static_cast<uint8>( _bHasFocus );
        uint8         bDestinationSent  = static_cast<uint8>( _bDestinationSent );
        uint8         bStopPending      = static_cast<uint8>( _bStopPending );
        io.header( AIControllerComponentInternal::kStateFormat );
        blackboard.serializeState( io, origin );
        io.value( runnerState );
        io.value( stateName );
        io.value( destination );
        io.value( focusPoint );
        io.value( thinkElapsed );
        // 틱 사이(판단 밖)에 부른 setAnalog · pressButton 은 다음 의도에 실린다 — 키가 그 사이에서 찍히면 함께 싣는다.
        for ( int32 analogIndex = 0; analogIndex < ControlIntent::kAnalogCount; ++analogIndex )
        {
            arrAnalog[analogIndex] = _pending._arrAnalog[analogIndex];
            io.value( arrAnalog[analogIndex] );
        }
        io.value( heldButtonMask );
        io.value( pressedButtonMask );
        io.enumValue( moveStatus, NavMoveStatus::Failed );
        io.flag( bHasDestination );
        io.flag( bHasFocus );
        io.flag( bDestinationSent );
        io.flag( bStopPending );
        if ( io.isWriting() )
            return;
        io.end();
        bool bAnalogInRange = true;
        for ( const float32 analog : arrAnalog )
        {
            bAnalogInRange = bAnalogInRange && -1.0f <= analog && analog <= 1.0f; // NaN 도 거절한다
        }
        const bool bElapsedValid = 0.0f <= thinkElapsed && MathUtil::isFinite( thinkElapsed );
        if ( io.check( bAnalogInRange && bElapsedValid ) == false )
            return;
        for ( float3& target : runnerState._listMoveTarget )
        {
            target = origin.toLocal( target );
        }
        // 실행기는 트리를 읽어야 노드 수를 안다. 판단 전에 세운 조종자(키 복원 뒤 자동 빙의)도 여기서 트리를 읽는다.
        // 첫 판단 전에 뜬 상태는 실행기 목록이 비었다(트리는 첫 판단이 읽는다). 그때는 읽지 않아야 다시 뜬 바이트가 같고, 첫 판단이 기록처럼 트리를 읽는다.
        if ( runnerState.isStarted() )
            (void)prepareBehaviorTree(); // 읽지 못하면 오류를 남겼다 — 노드 수가 맞지 않아 아래에서 거절된다
        if ( io.check( _runner.restoreState( runnerState ) ) == false )
            return;
        if ( runnerState.isStarted() == false )
        {
            // 실행기가 트리를 놓았다(같은 실행에서 첫 판단 앞의 키로 되감은 경우). 기록처럼 첫 판단이 트리를 다시 읽는다.
            _bTreePrepared = SW_FALSE;
            _pBehaviorTree = nullptr;
        }
        _blackboard    = std::move( blackboard );
        _stateName     = stateName;
        _destination   = origin.toLocal( destination );
        _focusPoint    = origin.toLocal( focusPoint );
        _thinkSchedule = ControlFrameInterval{ GameSeconds{ thinkElapsed } };
        _pending       = ControlIntent{};
        for ( int32 analogIndex = 0; analogIndex < ControlIntent::kAnalogCount; ++analogIndex )
        {
            _pending._arrAnalog[analogIndex] = arrAnalog[analogIndex];
        }
        _heldButtonMask    = heldButtonMask;
        _pressedButtonMask = pressedButtonMask;
        _moveStatus        = moveStatus;
        _bHasDestination   = bHasDestination;
        _bHasFocus         = bHasFocus;
        _bDestinationSent  = bDestinationSent; // 내비 에이전트는 걸어 둔 목적지를 자기 상태로 되살린다(`NavMeshAgentComponent::serializeState`)
        _bStopPending      = bStopPending;
    }

    void AIControllerComponent::onWorldOriginShifted( const float3& delta )
    {
        _destination = _destination + delta;
        _focusPoint  = _focusPoint + delta;
        _blackboard.shiftWorldOrigin( delta );
        _runner.shiftWorldOrigin( delta );
    }

    void AIControllerComponent::moveTo( const float3& destination )
    {
        if ( _bHasDestination == SW_TRUE && _destination == destination )
            return;
        _destination      = destination;
        _bHasDestination  = SW_TRUE;
        _bDestinationSent = SW_FALSE;
        _bStopPending     = SW_FALSE;
        _moveStatus       = NavMoveStatus::Moving;
    }

    void AIControllerComponent::stopMoving()
    {
        if ( _bHasDestination == SW_TRUE )
            _bStopPending = SW_TRUE;
        _bHasDestination  = SW_FALSE;
        _bDestinationSent = SW_FALSE;
        _moveStatus       = NavMoveStatus::Idle;
    }

    void AIControllerComponent::setFocus( const float3& worldPoint )
    {
        _focusPoint = worldPoint;
        _bHasFocus  = SW_TRUE;
    }

    void AIControllerComponent::clearFocus()
    {
        _bHasFocus = SW_FALSE;
    }

    void AIControllerComponent::pressButton( const hashed_string& name )
    {
        const PawnComponent*  pPawn       = findPawn();
        const optional<int32> buttonIndex = pPawn != nullptr ? pPawn->findButton( name ) : nullopt;
        if ( ControlIntent::isInRange( buttonIndex ) )
            _pressedButtonMask |= 1u << *buttonIndex;
    }

    void AIControllerComponent::holdButton( const hashed_string& name, bool bHeld )
    {
        const PawnComponent*  pPawn       = findPawn();
        const optional<int32> buttonIndex = pPawn != nullptr ? pPawn->findButton( name ) : nullopt;
        if ( ControlIntent::isInRange( buttonIndex ) == false )
            return;
        const uint32 bit = 1u << *buttonIndex;
        _heldButtonMask  = bHeld ? ( _heldButtonMask | bit ) : ( _heldButtonMask & ~bit );
    }

    void AIControllerComponent::setAnalog( const hashed_string& name, float32 value )
    {
        const PawnComponent*  pPawn        = findPawn();
        const optional<int32> analogIndex  = pPawn != nullptr ? pPawn->findAnalog( name ) : nullopt;
        const bool            bKnownAnalog = analogIndex.has_value() && 0 <= *analogIndex && *analogIndex < ControlIntent::kAnalogCount;
        if ( bKnownAnalog )
            _pending._arrAnalog[*analogIndex] = MathUtil::clamp( value, -1.0f, 1.0f );
    }

    NavMoveStatus AIControllerComponent::getMoveStatus() const
    {
        return _moveStatus;
    }

    optional<float32> AIControllerComponent::readBlackboardNumber( const hashed_string& key ) const
    {
        const BlackboardValue* const pValue = _blackboard.findValue( key );
        if ( pValue == nullptr || pValue->_type == BlackboardValueKind::None )
            return nullopt;
        return pValue->_type == BlackboardValueKind::Vector ? pValue->_vector.getLength() : pValue->computeNumeric();
    }
} // namespace sw
