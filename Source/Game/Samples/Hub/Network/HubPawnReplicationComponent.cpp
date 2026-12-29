#include "pch.h"

#include "Game/Samples/Hub/Network/HubPawnReplicationComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Scene/Scene.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/GimmickSnapshotCodec.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/RemoteControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/InterpToMovementComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/ScopedMovingPlatformPose.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"
#include "Game/Samples/Hub/Simulation/HubSimulationComponent.h"

#include "Foundation/Network/Connection/NetEndpoint.h"

#include <utility>

namespace sw
{
    namespace
    {
        static_assert( HubPawnReplicationComponent::kMaxFloor == HubPawnReplicationComponent::kMaxMount * 2u, "HubPawnPose::_floorNumber 의 Max 를 kMaxFloor 와 맞춘다" );
        static_assert( HubPawnReplicationComponent::kMaxMount == 8, "HubPawnState · HubPawnPose 의 _mountNumber Max 를 kMaxMount 와 맞춘다" );
        static_assert( static_cast<uint8>( MountGait::Count ) - 1 == 4, "HubPawnPose::_gait 의 Max 를 열거의 끝 값과 맞춘다" );
        static_assert( HubNetIDRanges::kGimmickNetObjectSpan == GimmickSnapshotCodec::kMaxCircuitCount * GimmickSnapshotCodec::kMaxChunksPerCircuit,
                       "HubNetIDRanges 의 기믹 범위 폭을 코덱이 쓰는 복제 객체 수와 맞춘다" );
        struct HubPawnReplicationComponentInternal
        {
            /** @brief 남의 폰 모습 오브젝트의 이름입니다(시나리오가 이 이름으로 자리를 읽는다). */
            static constexpr const utf8* kRemotePawnName = "HubRemotePawn";
            static constexpr const utf8* kServerPawnName = "HubPawn";

            static AbsolutePosition getPosition( const HubPawnState& state ) { return AbsolutePosition{ state._mountNumber != 0 ? state._ride._position : state._walk._motion._position }; }

            /** @brief 자리를 @p position 에 두고 이어 가던 운동을 지웁니다(규칙이 받지 않은 걸음을 되돌린다). */
            static void placeAtRest( HubPawnState& inoutState, const AbsolutePosition& position )
            {
                if ( inoutState._mountNumber != 0 )
                {
                    inoutState._ride._position     = position._value;
                    inoutState._ride._forwardSpeed = 0.0f;
                    return;
                }
                CharacterMotionState rest;
                rest._position             = position._value;
                rest._movementMode         = inoutState._walk._motion._movementMode;
                rest._bGrounded            = inoutState._walk._motion._bGrounded;
                inoutState._walk._motion   = rest;
                inoutState._walk._velocity = float3{};
            }
        };
    } // namespace

    HubPawnReplicationComponent::HubPawnReplicationComponent( GameObject& owner )
        : Component{ owner }
        , _session{ HubNetTypeTable::makeReceivedSet<HubNetReceiver::HubSnapshot>() }
        , _localBodySuspension{}
        , _predictedPawn{}
        , _listServerPawn{}
        , _remotePawnTable{}
        , _pickups{}
        , _tameables{}
        , _listAvatarBody{}
        , _listSession{}
        , _listClaimScratch{}
        , _listNetObjectScratch{}
        , _bytesScratch{}
        , _pFloorStep{ nullptr }
        , _floor{}
        , _floorTickOffset{}
        , _previousPosition{}
        , _pendingFrameSeconds{ 0.0f }
        , _pendingPawnNetObjectID{ 0 }
        , _stride{ 1 }
        , _tick{ 0 }
        , _localAvatarID{ 0 }
        , _bStartTried{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    HubPawnReplicationComponent::~HubPawnReplicationComponent() = default;

    void HubPawnReplicationComponent::onEndPlay()
    {
        // 세운 오브젝트는 씬과 함께 사라진다 — 등록만 뗀다(끝나는 중의 씬에서 오브젝트를 지우지 않는다).
        _session.stop();
        _listServerPawn.clear();
        _remotePawnTable.clear( []( const RemotePawn& ) {} );
        _pickups.clear();
        _tameables.clear();
        _localAvatarID = 0;
        _bStartTried   = SW_FALSE;
        Component::onEndPlay();
    }

    void HubPawnReplicationComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        // 예측 틱 · 입력 몫 · 보간은 틱의 게임 시간으로 센다. 벽시계로 세면 고정 프레임 시간(결정적 실행)에서도 걸음 수가 실행마다 달라진다.
        _pendingFrameSeconds += context.getDeltaTime().count();
        // 폰마다의 물리 이동 · 스폰 · 소켓 전송이라 틱 워커에서 돌지 않는다. 씬에 하나뿐인 컴포넌트라 이 한 일만 큐에 든다.
        context.deferPostTickOnComponent( *this, []( HubPawnReplicationComponent& component, GameObjectManager& manager )
        { component.runNetFrame( manager ); } );
    }

    void HubPawnReplicationComponent::runNetFrame( GameObjectManager& manager )
    {
        const float32 seconds               = _pendingFrameSeconds;
        _pendingFrameSeconds                = 0.0f;
        const SceneNetContext*        pLink = SceneNetContextSubsystem::findBoundFor( *this );
        const HubSimulationComponent* pHub  = getOwner().getComponent<HubSimulationComponent>();
        if ( pLink == nullptr || pHub == nullptr )
        {
            stopRole( manager );
            return;
        }
        if ( _session.isLinkLost() )
            stopRole( manager ); // 틱 사이에 세션이 닫히고 새로 열렸다 — 새 세션에 다시 건다
        if ( _session.getRole() == NetSessionRole::None )
            startRole( *pLink, *pHub );
        // 명령마다 바닥을 그 명령의 틱 자세에 둔다 — 프레임이 끝나면 물리 바디를 되돌린다.
        ScopedMovingPlatformPose floorStep{ manager, _stride };
        _pFloorStep = &floorStep;
        if ( _session.isServer() )
            runServerFrame( manager, *pHub, *pLink, seconds );
        else if ( _session.isClient() )
            runClientFrame( manager, *pHub, seconds );
        _pFloorStep = nullptr;
    }

    void HubPawnReplicationComponent::startRole( const SceneNetContext& link, const HubSimulationComponent& hub )
    {
        const bool bServer   = link._role == NetPeerRole::Server;
        const bool bHubReady = bServer ? hub.findServer() != nullptr : hub.getClient().isActive();
        if ( _bStartTried == SW_TRUE || bHubReady == false )
            return; // 티켓 없는 서버 세션에는 허브 서버가 없다 — 폰도 세우지 않는다
        _bStartTried                  = SW_TRUE;
        const optional<uint32> stride = NetClock::computeStride( _net._netTickInterval );
        if ( stride.has_value() == false )
        {
            SW_LOG_ERROR_ID( "Hub.PawnTickIntervalNotMultiple", "[Hub] pawn replication tick interval %# s is not a multiple of the server tick (%# s) - pawns stay local", _net.getTickDeltaTime(), NetClock::kTickStep );
            return;
        }
        _stride              = *stride;
        const bool bRidesFit = _listMount.size() <= kMaxMount && _listFloor.size() <= kMaxFloor;
        const bool bListsFit = bRidesFit && _listWildCreature.size() <= kHubNetIDRanges._tameables.getCount();
        if ( bListsFit == false || _predictedPawn.initialize( _net._netTickInterval, _net.makeSmoothing() ) == false )
        {
            SW_LOG_ERROR_ID( "Hub.PawnReplicationSettings", "[Hub] pawn replication settings are not usable (%# mounts of at most %#, %# creatures, smoothing half life %# s, snap %# m) - pawns stay local",
                             static_cast<uint32>( _listMount.size() ), kMaxMount, static_cast<uint32>( _listWildCreature.size() ), _net._smoothingHalfLife.toSecondsFloat32(), _net._smoothingSnapDistance );
            return;
        }
        if ( _session.start( link, _net ) == false )
        {
            SW_LOG_ERROR_ID( "Hub.PawnReplicationNotStarted", "[Hub] the pawn replication did not start (reason above) - pawns stay local" );
            return;
        }
        // 씬의 노드 번호가 바뀌어 다른 오브젝트를 가리키면 바닥 번호가 조용히 0 이 된다(바닥 위의 폰이 절대 자리로 복제된다).
        const GameObjectManager* pManager = getOwner().getManager();
        for ( const GameObjectHandle floorHandle : _listFloor )
        {
            const GameObject* const pFloor = pManager != nullptr ? pManager->resolveGameObject( floorHandle ) : nullptr;
            if ( pFloor == nullptr || pFloor->getComponent<InterpToMovementComponent>() == nullptr )
                SW_LOG_ERROR_ID( "Hub.PawnFloorInvalid", "[Hub] _listFloor 의 '%#' 는 움직이는 바닥(InterpToMovementComponent)이 아닙니다", pFloor != nullptr ? pFloor->getName().c_str() : "없는 오브젝트" );
        }
        if ( bServer == false )
            return;
        _tick = link._pRouter->getWorldClock().getWholeTick( _stride );
        // 서버 씬의 플레이어 오브젝트는 아무도 조종하지 않는다 — 나는 자리에 선 캡슐이 접속한 폰을 막지 않게 물리 몸만 멈춘다(튜닝의 원본으로는 남는다).
        const GameObject*             pLocal      = pManager != nullptr ? pManager->resolveGameObject( _localPawn ) : nullptr;
        CharacterControllerComponent* pController = pLocal != nullptr ? pLocal->getComponent<CharacterControllerComponent>() : nullptr;
        if ( pController != nullptr )
            _localBodySuspension = pController->suspend();
        SW_LOG_INFO_ID( "Hub.PawnReplicationStarted", "[Hub] a server-authoritative pawn stands for each connected account (%# Hz)", MathUtil::roundToInt<int32>( 1.0f / _net.getTickDeltaTime() ) );
    }

    void HubPawnReplicationComponent::stopRole( GameObjectManager& manager )
    {
        _bStartTried = SW_FALSE;
        if ( _session.getRole() == NetSessionRole::None )
            return;
        _session.stop();
        for ( const ServerPawn& pawn : _listServerPawn )
        {
            removeServerPawn( manager, pawn );
        }
        _listServerPawn.clear();
        _remotePawnTable.clear( [&manager]( const RemotePawn& remote )
        { manager.destroyGameObject( remote._object ); } );
        _pickups.stop( manager );
        _tameables.stop( manager );
        GameObject* pLocal = manager.resolveGameObject( _localPawn );
        _localBodySuspension.reset();
        if ( pLocal != nullptr && _localAvatarID != 0 )
        {
            CharacterMovementComponent* pMovement = pLocal->getComponent<CharacterMovementComponent>();
            if ( pMovement != nullptr )
                pMovement->setNetDriven( false );
        }
        for ( size_t mountIndex = 0; mountIndex < _listMount.size(); ++mountIndex )
        {
            MountMovementComponent* pMount = findMount( manager, static_cast<uint8>( mountIndex + 1u ) );
            if ( pMount != nullptr )
                (void)pMount->setNetDriven( false ); // 끄기는 실패하지 않는다
        }
        _localAvatarID = 0;
        _floorTickOffset.reset(); // 새 세션의 서버는 바닥 틱 차이를 다시 정한다. 앞 서버의 차이를 첫 소유자 상태 전까지 더하지 않는다
    }

    // ------------------------------------------------------------------------------
    // 서버
    // ------------------------------------------------------------------------------
    void HubPawnReplicationComponent::runServerFrame( GameObjectManager& manager, const HubSimulationComponent& hub, const SceneNetContext& link, float32 seconds )
    {
        if ( hub.findServer() == nullptr )
            return;
        syncServerPawnList( manager, hub );
        collectAvatarBodies();
        hub.findServer()->updateGroundItems();
        syncServerMountList( manager );
        _session.getServer().accumulateInputBudget( seconds );
        // 월드의 서버 시계가 지난 이 컴포넌트의 틱을 차례로 돈다 — 번호를 따로 세지 않는다. 바닥의 자세도 같은 시계다.
        const uint32 presentTick = link._pRouter->getWorldClock().getWholeTick( _stride );
        while ( _tick < presentTick )
        {
            ++_tick;
            _session.getServer().beginTick( _tick );
            for ( ServerPawn& pawn : _listServerPawn )
            {
                stepServerPawn( manager, hub, pawn );
            }
            publishPoses( manager );
            _pickups.publish( manager, _session );
            _tameables.publish( manager, _session, _listWildCreature, _listAvatarBody );
            GimmickSnapshotCodec::encodeScene( _session.getServer(), manager, kGimmickNetObjectIDBase, HubNetTypeTable::get<HubGimmickNetType>() ); // 문 · 엘리베이터는 서버가 정한다(언리얼 액터 복제 자리)
            _session.getServer().endTick();
            _session.getInterest().updateRelevancy();
            _session.getServer().sendSnapshots();
        }
    }

    void HubPawnReplicationComponent::syncServerPawnList( GameObjectManager& manager, const HubSimulationComponent& hub )
    {
        hub.findServer()->collectAvatars( _listSession );
        for ( ServerPawn& pawn : _listServerPawn )
        {
            pawn._bSeen = SW_FALSE;
            for ( const HubAvatarSession& session : _listSession )
            {
                if ( session._avatarID != pawn._avatarID || session._connectionID != pawn._connectionID )
                    continue;
                pawn._bSeen            = SW_TRUE;
                pawn._acceptedPosition = session._position;
            }
            if ( pawn._bSeen == SW_FALSE )
                removeServerPawn( manager, pawn );
        }
        VectorUtil::removeIf( _listServerPawn, []( const ServerPawn& pawn )
        { return pawn._bSeen == SW_FALSE; } );
        for ( const HubAvatarSession& session : _listSession )
        {
            if ( VectorUtil::containsBy<&ServerPawn::_avatarID>( _listServerPawn, session._avatarID ) )
                continue;
            spawnServerPawn( manager, hub, session );
            return; // 프레임마다 하나 — 막 세운 폰의 캡슐은 이번 물리 프레임에 서므로, 다음 폰은 그것을 보고 빈 자리를 고른다
        }
    }

    void HubPawnReplicationComponent::spawnServerPawn( GameObjectManager& manager, const HubSimulationComponent& hub, const HubAvatarSession& session )
    {
        ServerPawn pawn;
        pawn._acceptedPosition     = session._position;
        pawn._avatarID             = session._avatarID;
        pawn._connectionID         = session._connectionID;
        pawn._bSeen                = SW_TRUE;
        const WorldOrigin& origin  = manager.getWorldOrigin();
        GameObject*        pObject = spawnPawnObject( manager, HubPawnReplicationComponentInternal::kServerPawnName, origin.toLocal( session._position ) );
        PawnComponent*     pPawn   = pObject != nullptr ? pObject->getComponent<PawnComponent>() : nullptr;
        // 언리얼 서버가 접속마다 PlayerController 를 세워 폰을 쥐게 하는 자리다 — 소유 연결(`PawnComponent::findInputConnection`)이 여기서 잡힌다.
        RemoteControllerComponent* pRemote =
            pPawn != nullptr ? RemoteControllerComponent::spawnForConnection( manager, hashed_string( "HubRemoteController" ), session._connectionID, *pPawn ) : nullptr;
        if ( pRemote != nullptr )
        {
            pawn._object           = pObject->getHandle();
            pawn._remoteController = pRemote->getOwner().getHandle();
            pRemote->getOwner().setAlwaysLoaded( true );
            // 저장된 자리 · 시작 자리에 다른 몸이 서 있으면 곁의 빈 자리에 세운다(언리얼 `FindTeleportSpot`). 빈 자리가 없거나 규칙이 받지 않으면 그 자리 그대로다(서로 밀려난다).
            const optional<float3> spot = pObject->getComponent<CharacterControllerComponent>()->findFreeSpot( origin.toLocal( session._position ), _spawnSearchRadius );
            if ( spot.has_value() && hub.findServer()->moveAvatar( session._avatarID, AbsolutePosition{ origin.toAbsolute( *spot ) }, StepSeconds{}, false ) == HubActionResult::Ok )
            {
                pawn._acceptedPosition = AbsolutePosition{ origin.toAbsolute( *spot ) };
                pObject->getPrimarySceneComponent()->teleportTo( *spot );
            }
            CharacterEquipmentComponent* const pEquipment = pObject->getComponent<CharacterEquipmentComponent>();
            if ( pEquipment != nullptr )
                pEquipment->holdRemoteTarget( hub.findServer()->registerEquipment( session._avatarID, session._connectionID, *pEquipment ) );
            else
                SW_LOG_ERROR_ID( "Hub.PawnHasNoEquipment", "[Hub] 폰 프리팹 '%#' 에 CharacterEquipmentComponent 가 없다 — 접속한 플레이어가 가방 명령을 부를 수 없다", _pawnPrefab.path().c_str() );
        }
        // 세우지 못한 접속도 목록에 둔다 — 프레임마다 다시 시도해 같은 오류를 되풀이하지 않는다(오류는 위에서 알렸다). 그 접속은 나는 자리에 서 있기만 한다.
        _listServerPawn.push_back( pawn );
    }

    void HubPawnReplicationComponent::removeServerPawn( GameObjectManager& manager, const ServerPawn& pawn )
    {
        _session.getInterest().removeNetObject( pawn._avatarID );
        _session.getInterest().removeObserver( pawn._connectionID );
        GameObject*    pObject = manager.resolveGameObject( pawn._object );
        PawnComponent* pPawn   = pObject != nullptr ? pObject->getComponent<PawnComponent>() : nullptr;
        if ( pPawn != nullptr )
            (void)VehicleSeatComponent::dismount( *pPawn, false ); // 타고 있지 않으면 할 일이 없다 — 말은 말 AI 에게 돌아간다
        CharacterEquipmentComponent* const pEquipment = pObject != nullptr ? pObject->getComponent<CharacterEquipmentComponent>() : nullptr;
        if ( pEquipment != nullptr )
            pEquipment->holdRemoteTarget( Subscription{} ); // 같은 계정이 다시 붙으면 이번 프레임에 새 폰이 같은 번호를 쓸 수 있다
        pawn.destroyObjects( manager );
    }

    void HubPawnReplicationComponent::syncServerMountList( GameObjectManager& manager )
    {
        for ( size_t mountIndex = 0; mountIndex < _listMount.size(); ++mountIndex )
        {
            const uint8             mountNumber = static_cast<uint8>( mountIndex + 1u );
            MountMovementComponent* pMount      = findMount( manager, mountNumber );
            if ( pMount == nullptr )
                continue;
            const bool bRidden = ContainerUtil::containsIf( _listServerPawn, [&]( const ServerPawn& pawn )
            {
                const GameObject* pObject = manager.resolveGameObject( pawn._object );
                return pObject != nullptr && findMountNumber( manager, *pObject ) == mountNumber;
            } );
            if ( pMount->isNetDriven() != bRidden )
                (void)pMount->setNetDriven( bRidden ); // 켤 수 없는 탈것이면 오류를 남기고 틱이 그대로 몬다
        }
    }

    void HubPawnReplicationComponent::stepServerPawn( GameObjectManager& manager, const HubSimulationComponent& hub, ServerPawn& pawn )
    {
        using Internal      = HubPawnReplicationComponentInternal;
        GameObject* pObject = manager.resolveGameObject( pawn._object );
        if ( pObject == nullptr )
            return;
        const GameObject*          pControllerObject = manager.resolveGameObject( pawn._remoteController );
        RemoteControllerComponent* pRemote           = pControllerObject != nullptr ? pControllerObject->getComponent<RemoteControllerComponent>() : nullptr;
        HubPawnState               state             = captureState( manager, *pObject );
        Input                      input;
        const optional<uint32>     lastTick = pawn.pollIntents( _session.getServer(), _tick, input._intent, input._pawnNetObjectID, _listClaimScratch, [&]( uint32 inputTick, const optional<int64>& previousFloorTick )
        {
            input._inputTick       = inputTick;
            state._floorTickOffset = pawn._floorTickOffset; // 이 명령의 바닥 틱 차이(꺼내기가 명령마다 고친다)
            const bool bOwnPawn    = input._pawnNetObjectID == makePawnNetObjectID( pawn._avatarID, state._mountNumber );
            if ( pRemote != nullptr )
                pRemote->receiveIntent( inputTick, bOwnPawn ? input._intent : input._intent.makeLookOnly() );                           // 상호작용(타기 · 내리기)은 이 의도로 서버의 폰이 한다
            state = simulateTick( manager, hub, *pObject, state, input, pawn._avatarID, CharacterMotionPass::Live, previousFloorTick ); // 바닥은 앞 명령의 바닥 틱에서 싣는다
            if ( hub.findServer()->moveAvatar( pawn._avatarID, Internal::getPosition( state ), StepSeconds{ _net.getTickDeltaTime() }, state._mountNumber != 0 ) == HubActionResult::Ok )
            {
                pawn._acceptedPosition = Internal::getPosition( state );
            }
            else
            {
                Internal::placeAtRest( state, pawn._acceptedPosition ); // 이동기 밖에서 옮겨졌다(순간이동 · 발사) — 규칙이 받은 마지막 자리로 되돌린다
                ++pawn._teleportCount;
            }
            applyState( manager, *pObject, state );
        } );
        state._floorTickOffset              = pawn._floorTickOffset; // 입력이 없던 틱에도 소유자 상태는 지금 차이를 싣는다
        if ( lastTick.has_value() == false )
            return; // 입력이 오지 않았다 — 언리얼 서버처럼 원격 폰은 입력이 올 때까지 그 자리다
        // 칸 선언이 곧 바이트다 — 스키마는 핸드셰이크가 확인했다(`HubGame::onRegisterReplicatedTypes`).
        if ( ReplicatedLayout::writeFullBytes( state, _bytesScratch ) )
        {
            (void)_session.getServer().setOwnerState( pawn._connectionID, *lastTick, _bytesScratch ); // 상태는 상한(작은 고정 크기) 안이다
        }
        else
        {
            SW_LOG_ERROR_ID( "Hub.PawnStateOutOfRange", "[Hub] the pawn of avatar %# is outside the replicated range (%#, %#, %#) - not sent this tick", pawn._avatarID,
                             Internal::getPosition( state )._value._x, Internal::getPosition( state )._value._y, Internal::getPosition( state )._value._z );
        }
    }

    void HubPawnReplicationComponent::publishPoses( GameObjectManager& manager )
    {
        const WorldOrigin& origin = manager.getWorldOrigin();
        for ( ServerPawn& pawn : _listServerPawn )
        {
            const GameObject*                 pObject   = manager.resolveGameObject( pawn._object );
            const SceneComponent*             pRoot     = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            const CharacterMovementComponent* pMovement = pObject != nullptr ? pObject->getComponent<CharacterMovementComponent>() : nullptr;
            if ( pRoot == nullptr || pMovement == nullptr )
                continue;
            HubPawnPose pose;
            pose._mountNumber = findMountNumber( manager, *pObject );
            if ( pose._mountNumber != pawn._mountNumber )
                ++pawn._teleportCount; // 타고 내림은 자리를 옮긴다 — 선 자리와 안장을 잇지 않는다
            pawn._mountNumber                    = pose._mountNumber;
            pose._teleportCount                  = pawn._teleportCount;
            const MountMovementComponent* pMount = pose._mountNumber != 0 ? findMount( manager, pose._mountNumber ) : nullptr;
            pose._position                       = origin.toAbsolute( pMount != nullptr ? pRoot->getWorldPosition() : pMovement->getState()._motion._position );
            pose._yaw                            = MathUtil::wrapAngle( pMount != nullptr ? pMount->getFacingYaw() : pMovement->getFacingYaw() );
            _session.getInterest().setNetObjectPosition( pawn._avatarID, AbsolutePosition{ pose._position } );
            _session.getInterest().setObserver( pawn._connectionID, AbsolutePosition{ pose._position } );
            // 움직이는 바닥 위의 폰은 바닥 기준으로 싣는다 — 받는 쪽의 바닥은 다른 틱(예측)에 있어 절대 자리면 바닥에서 떨어져 보인다(언리얼 `FBasedMovementInfo`).
            float3      floorPosition;
            quaternion  floorRotation;
            const uint8 floorNumber = pose._mountNumber == 0 ? findFloorNumber( manager, *pObject ) : uint8{ 0 };
            if ( tryComputeFloorPose( manager, floorNumber, static_cast<float64>( pawn._floorTick ), floorPosition, floorRotation ) )
            {
                const quaternion toFloor = std::as_const( floorRotation ).inverse();
                pose._position           = float3::transform( origin.toLocal( pose._position ) - floorPosition, toFloor );
                pose._yaw                = MathUtil::wrapAngle( pose._yaw - floorRotation.getEulerAngles()._y );
                pose._floorNumber        = floorNumber;
            }
            if ( ReplicatedLayout::writeFullBytes( pose, _bytesScratch ) )
                _session.getServer().setNetObject( pawn._avatarID, HubNetTypeTable::get<HubPawnNetType>(), _bytesScratch );
        }
        for ( size_t mountIndex = 0; mountIndex < _listMount.size(); ++mountIndex )
        {
            const MountMovementComponent* pMount = findMount( manager, static_cast<uint8>( mountIndex + 1u ) );
            if ( pMount == nullptr )
                continue;
            const MountMoveState state       = pMount->getState();
            const uint32         netObjectID = kMountNetObjectIDBase + static_cast<uint32>( mountIndex );
            HubPawnPose          pose;
            pose._position = origin.toAbsolute( state._position );
            pose._yaw      = state._facingYaw;
            pose._gait     = state._gait;
            if ( ReplicatedLayout::writeFullBytes( pose, _bytesScratch ) )
                _session.getServer().setNetObject( netObjectID, HubNetTypeTable::get<HubMountNetType>(), _bytesScratch );
            _session.getInterest().setNetObjectPosition( netObjectID, AbsolutePosition{ pose._position } );
        }
    }

    // ------------------------------------------------------------------------------
    // 클라이언트
    // ------------------------------------------------------------------------------
    void HubPawnReplicationComponent::runClientFrame( GameObjectManager& manager, const HubSimulationComponent& hub, float32 seconds )
    {
        _session.applyGimmicks( manager, kGimmickNetObjectIDBase, HubNetTypeTable::get<HubGimmickNetType>() );
        const uint32 avatarID = hub.getClient().getPlayerController()._avatarID;
        if ( avatarID == 0 )
            return; // 서버가 아직 계정 진행을 읽는 중이다
        if ( _localAvatarID != avatarID && startPrediction( manager, avatarID ) == false )
            return;
        GameObject* pPawnObject = manager.resolveGameObject( _localPawn );
        if ( pPawnObject == nullptr )
            return;
        // 발동은 한 프레임만 참이다 — 입력 틱이 없던 프레임의 발동이 사라지지 않게 매 프레임 모은다.
        const uint8          mountNumber = findMountNumber( manager, *pPawnObject );
        const GameObject*    pControlled = mountNumber != 0 ? manager.resolveGameObject( _listMount[mountNumber - 1u] ) : pPawnObject;
        const PawnComponent* pPawn       = pControlled != nullptr ? pControlled->getComponent<PawnComponent>() : nullptr;
        if ( pPawn != nullptr )
            collectPendingTriggers( *pPawn, makePawnNetObjectID( _localAvatarID, mountNumber ) );
        const int32 tickCount = _predictedPawn.consumeTicks( seconds );
        for ( int32 tickIndex = 0; tickIndex < tickCount; ++tickIndex )
        {
            stepClient( manager, hub, *pPawnObject );
        }
        _predictedPawn.updateSmoothing( seconds );
        applyDisplay( manager, *pPawnObject );
        updateRemotePawnList( manager );
        _pickups.applyVisible( manager, _session.getClient(), _listNetObjectScratch ); // 앞 줄이 모은 보이는 것 목록을 같이 쓴다
        collectAvatarBodies();
        _tameables.applyVisible( manager, _session.getClient(), _listWildCreature, _listAvatarBody, _listNetObjectScratch );
        // 이번 프레임에 그린 시각이다 — 다음 프레임의 입력은 이 화면을 보고 낸 것이다.
        ControlSystem* const pControl = ControlSystem::find( manager );
        if ( pControl != nullptr )
            pControl->publishViewTick( _session.getClient().getViewTick() );
    }

    bool HubPawnReplicationComponent::startPrediction( GameObjectManager& manager, uint32 avatarID )
    {
        GameObject*                   pObject     = manager.resolveGameObject( _localPawn );
        PawnComponent*                pPawn       = pObject != nullptr ? pObject->getComponent<PawnComponent>() : nullptr;
        CharacterMovementComponent*   pMovement   = pObject != nullptr ? pObject->getComponent<CharacterMovementComponent>() : nullptr;
        CharacterControllerComponent* pController = pObject != nullptr ? pObject->getComponent<CharacterControllerComponent>() : nullptr;
        const bool                    bHasParts   = pPawn != nullptr && pMovement != nullptr && pController != nullptr;
        if ( bHasParts == false )
        {
            SW_LOG_ERROR_ONCE_ID( "Hub.LocalPawnMissing", "[Hub] Local Pawn has no pawn, character movement and controller - this client's pawn is not predicted" );
            return false;
        }
        (void)VehicleSeatComponent::dismount( *pPawn, false ); // 접속 전에 혼자 탄 말에서 내린다 — 타고 내리는 것은 이제 서버가 정한다
        if ( pController->getCharacterHandle().isValid() == false )
            return false; // 몸은 다음 물리 프레임에 선다
        const MinigameSubsystem* const pMinigames = GameInstanceSubsystem::findSubsystem<MinigameSubsystem>();
        if ( pMinigames != nullptr && pMinigames->isServerWorldReady() == false )
            return false; // 서버가 들어간 하위 레벨이 아직 다 서지 않았다 — 서버에는 있는 바닥 · 벽 없이 걷지 않는다
        pMovement->setNetDriven( true );
        for ( size_t mountIndex = 0; mountIndex < _listMount.size(); ++mountIndex )
        {
            MountMovementComponent* pMount = findMount( manager, static_cast<uint8>( mountIndex + 1u ) );
            if ( pMount != nullptr )
                (void)pMount->setNetDriven( true ); // 켤 수 없는 탈것이면 오류를 남기고 틱이 그대로 몬다
        }
        _predictedPawn.resetPrediction();
        _previousPosition = AbsolutePosition{ manager.getWorldOrigin().toAbsolute( pController->getMotionState()._position ) };
        _localAvatarID    = avatarID; // 입력 틱은 이어 센다 — 줄이면 서버의 입력 창이 낡은 틱으로 본다
        SW_LOG_INFO_ID( "Hub.PawnPredicted", "[Hub] this client predicts the pawn of avatar %# (%# Hz)", avatarID, MathUtil::roundToInt<int32>( 1.0f / _net.getTickDeltaTime() ) );
        return true;
    }

    void HubPawnReplicationComponent::stepClient( GameObjectManager& manager, const HubSimulationComponent& hub, GameObject& pawnObject )
    {
        using Internal = HubPawnReplicationComponentInternal;
        ++_tick;
        // 이 입력 틱의 바닥은 서버가 정해 준 차이만큼 앞의 틱이다(소유자 상태) — 서버가 그 명령을 푸는 바닥과 같다. 물리 프레임의 바닥도 그 틱을 따른다.
        ControlSystem* const  pControl  = ControlSystem::find( manager );
        const optional<int64> floorTick = _floorTickOffset.findTick( _tick );
        if ( floorTick.has_value() && pControl != nullptr )
            publishFloorTick( *pControl, *floorTick );

        HubPawnState before              = captureState( manager, pawnObject );
        before._floorTickOffset          = _floorTickOffset;
        const uint32         netObjectID = makePawnNetObjectID( _localAvatarID, before._mountNumber );
        const GameObject*    pControlled = before._mountNumber != 0 ? manager.resolveGameObject( _listMount[before._mountNumber - 1u] ) : &pawnObject;
        const PawnComponent* pPawn       = pControlled != nullptr ? pControlled->getComponent<PawnComponent>() : nullptr;
        Input                input       = pPawn != nullptr ? takeInput( *pPawn, netObjectID ) : Input{};
        input._inputTick                 = _tick;
        if ( _session.getClient().sendIntent( _tick, input._intent, {}, input._pawnNetObjectID ) == false )
            SW_LOG_WARNING_ID( "Hub.PawnInputNotSent", "[Hub] the intent of tick %# was not sent", _tick );
        _previousPosition    = Internal::getPosition( before );
        HubPawnState current = simulateTick( manager, hub, pawnObject, before, input, _localAvatarID, CharacterMotionPass::Live );
        if ( _predictedPawn.record( _tick, input, current ) == false )
            SW_LOG_WARNING_ID( "Hub.PawnPredictionGap", "[Hub] prediction tick %# does not follow %# - not recorded", _tick, _predictedPawn.getLatestTick() );

        // 서버가 새 소유자 상태(그 입력 틱까지 처리한 내 폰)를 보냈으면 예측을 맞춘다.
        const NetOwnerState* pOwner = _session.getClient().findOwnerState();
        HubPawnState         serverState;
        const bool           bNewOwnerState = _predictedPawn.isNewOwnerState( pOwner ) && ReplicatedLayout::readFullBytes( pOwner->_buffer, serverState );
        if ( bNewOwnerState )
        {
            _floorTickOffset                       = serverState._floorTickOffset;
            const float3                    shown  = Internal::getPosition( current )._value;
            const PredictionReconcileResult result = _predictedPawn.reconcile(
                pOwner->_inputTick, serverState, current, []( const HubPawnState& state )
            { return Internal::getPosition( state )._value; },
                [this, &manager, &hub, &pawnObject]( const HubPawnState& state, const Input& tickInput )
            { return simulateTick( manager, hub, pawnObject, state, tickInput, _localAvatarID, CharacterMotionPass::Replay ); },
                [this]( const HubPawnState& left, const HubPawnState& right )
            { return isClose( left, right, _net._reconcileTolerance ); } );
            if ( result == PredictionReconcileResult::Corrected || result == PredictionReconcileResult::TickOverwritten )
                _previousPosition = _previousPosition + ( Internal::getPosition( current )._value - shown ); // 그리기 보간의 앞 자리도 보정한 만큼 옮긴다
        }
        syncLocalMount( manager, pawnObject, current._mountNumber );
        applyState( manager, pawnObject, current );
        updateFloorSlip( manager, pawnObject, input._intent._move.getLengthSquared() > 0.0f );
    }

    void HubPawnReplicationComponent::syncLocalMount( GameObjectManager& manager, GameObject& pawnObject, uint8 mountNumber )
    {
        PawnComponent* const pPawn = pawnObject.getComponent<PawnComponent>();
        if ( pPawn == nullptr || findMountNumber( manager, pawnObject ) == mountNumber )
            return;
        (void)VehicleSeatComponent::dismount( *pPawn, false ); // 앉아 있지 않으면 할 일이 없다. 자리는 뒤의 `applyState` 가 서버 상태로 정한다
        const MountMovementComponent* pMount = mountNumber != 0 ? findMount( manager, mountNumber ) : nullptr;
        if ( pMount == nullptr )
            return;
        // 말은 보간 지연만큼 과거에 그려진다 — 서버가 이미 태운 것이라 거리를 다시 보지 않게 말 곁에 둔다.
        SceneComponent* const pRoot = pawnObject.getPrimarySceneComponent();
        if ( pRoot != nullptr )
            pRoot->teleportTo( pMount->getState()._position );
        VehicleSeatComponent* const pSeat = VehicleSeatComponent::findDriverSeat( &pMount->getOwner() );
        if ( pSeat == nullptr )
            return;
        const MountResult result = VehicleSeatComponent::mount( *pPawn, *pSeat );
        if ( result != MountResult::Mounted )
            SW_LOG_ERROR_ID( "Hub.LocalMountFailed", "[Hub] the server mounted horse %# but this client could not (result %#)", static_cast<uint32>( mountNumber ), static_cast<int32>( result ) );
    }

    void HubPawnReplicationComponent::collectPendingTriggers( const PawnComponent& controlledPawn, uint32 pawnNetObjectID )
    {
        if ( _pendingPawnNetObjectID != pawnNetObjectID )
        {
            // 폰이 바뀌었다 — 앞 폰 스키마의 발동을 새 폰의 버튼으로 보내지 않는다.
            _pendingPawnNetObjectID = pawnNetObjectID;
            _predictedPawn.clearTriggers();
        }
        _predictedPawn.collectTriggers( controlledPawn.getIntent()._listTrigger );
    }

    HubPawnReplicationComponent::Input HubPawnReplicationComponent::takeInput( const PawnComponent& controlledPawn, uint32 pawnNetObjectID )
    {
        const bool bSamePawn = _pendingPawnNetObjectID == pawnNetObjectID;
        Input      input;
        input._pawnNetObjectID = pawnNetObjectID;
        input._intent          = controlledPawn.getIntent();
        input._intent._listTrigger.clear();
        if ( bSamePawn == false )
            return input;
        _predictedPawn.takeTriggers( input._intent ); // 사건마다 보던 시각을 든다
        return input;
    }

    void HubPawnReplicationComponent::applyDisplay( GameObjectManager& manager, GameObject& pawnObject )
    {
        for ( const GameObjectHandle floor : _listFloor )
        {
            GameObject*                pFloorObject = _floorTickOffset.isKnown() ? manager.resolveGameObject( floor ) : nullptr;
            InterpToMovementComponent* pFloor       = pFloorObject != nullptr ? pFloorObject->getComponent<InterpToMovementComponent>() : nullptr;
            if ( pFloor != nullptr )
                pFloor->applySeconds( MovingPlatformTickOffset::toSeconds( computeDisplayFloorTick(), _stride ) ); // 위에 선 자기 폰과 같은 시각에 그린다
        }
        const float32 alpha       = _predictedPawn.computeTickAlpha();
        const float3  previous    = manager.getWorldOrigin().toLocal( _previousPosition ); // 틱 사이에 원점이 옮겨져도 지금 씬의 자리다
        const uint8   mountNumber = findMountNumber( manager, pawnObject );
        if ( mountNumber != 0 )
        {
            MountMovementComponent* const pMount = findMount( manager, mountNumber );
            if ( pMount == nullptr )
                return;
            const MountMoveState state = pMount->getState();
            pMount->setState( state, float3::lerp( previous, state._position, alpha ) + _predictedPawn.getDisplayOffset() );
            return;
        }
        CharacterControllerComponent* const pController = pawnObject.getComponent<CharacterControllerComponent>();
        if ( pController != nullptr )
            pController->setMotionDisplay( previous, alpha, _predictedPawn.getDisplayOffset() );
    }

    void HubPawnReplicationComponent::updateRemotePawnList( GameObjectManager& manager )
    {
        const GameObject* pLocal         = manager.resolveGameObject( _localPawn );
        const uint8       ownMountNumber = pLocal != nullptr ? findMountNumber( manager, *pLocal ) : 0;
        _listNetObjectScratch.clear();
        _session.getClient().collectVisibleNetObjects( _listNetObjectScratch );
        _remotePawnTable.retainVisible( _listNetObjectScratch, [&manager]( const RemotePawn& remote )
        { manager.destroyGameObject( remote._object ); } );
        for ( const uint32 netObjectID : _listNetObjectScratch )
        {
            if ( netObjectID == _localAvatarID )
                continue;
            const bool                                                     bMount = netObjectID >= kMountNetObjectIDBase && netObjectID - kMountNetObjectIDBase < kMaxMount;
            const optional<ReplicationClient::NetStateSample<HubPawnPose>> sample = _session.getClient().sampleState<HubPawnPose>( netObjectID, bMount ? HubNetTypeTable::get<HubMountNetType>() : HubNetTypeTable::get<HubPawnNetType>() );
            if ( sample.has_value() == false )
                continue;
            const HubPawnPose& from  = sample->_from;
            const HubPawnPose& to    = sample->_to;
            NetSampleRatio     ratio = sample->_ratio;
            ratio.breakAt( from._floorNumber, to._floorNumber ); // 바닥을 옮겨 탄 두 자리는 기준이 다르다
            float3      position    = ratio.interpolate( from._position, to._position );
            float32     yaw         = ratio.interpolateAngle( from._yaw, to._yaw );
            const uint8 floorNumber = ratio.choose( from._floorNumber, to._floorNumber );
            float3      floorPosition;
            quaternion  floorRotation;
            // 바닥 위의 남은 이 화면의 바닥에 얹는다 — 바닥은 예측 시각에 그려진다.
            if ( tryComputeFloorPose( manager, floorNumber, computeDisplayFloorTick(), floorPosition, floorRotation ) )
            {
                position = floorPosition + float3::transform( position, floorRotation );
                yaw      = MathUtil::wrapAngle( yaw + floorRotation.getEulerAngles()._y );
            }
            else if ( floorNumber == 0 )
            {
                position = manager.getWorldOrigin().toLocal( position );
            }
            else
            {
                continue; // 이 씬에 없는 바닥이다 — 데이터가 어긋났다(번호는 씬의 같은 목록이다)
            }
            if ( bMount )
            {
                const uint32            mountIndex = netObjectID - kMountNetObjectIDBase;
                const bool              bListed    = mountIndex < static_cast<uint32>( _listMount.size() );
                MountMovementComponent* pMount     = bListed ? findMount( manager, static_cast<uint8>( mountIndex + 1u ) ) : nullptr;
                const bool              bOwnRide   = bListed && mountIndex + 1u == ownMountNumber;
                const bool              bOtherRide = pMount != nullptr && bOwnRide == false;
                if ( bOtherRide == false || pMount->isNetDriven() == false )
                    continue; // 내가 탄 말은 예측한다
                MountMoveState state = pMount->getState();
                state._position      = position;
                state._facingYaw     = yaw;
                state._gait          = ratio.choose( from._gait, to._gait );
                pMount->setState( state, position );
                continue;
            }
            RemotePawn* const pRemote                 = &_remotePawnTable.getOrCreate( netObjectID, [this, &manager, &position]( RemotePawn& added )
            {
                GameObject* pSpawned = spawnPawnObject( manager, HubPawnReplicationComponentInternal::kRemotePawnName, position );
                added._object        = pSpawned != nullptr ? pSpawned->getHandle() : GameObjectHandle{};
            } );
            pRemote->_floor._number                   = floorNumber;
            pRemote->_floor._localPosition            = floorNumber != 0 ? float3::transform( position - floorPosition, std::as_const( floorRotation ).inverse() ) : float3{};
            GameObject*                   pObject     = manager.resolveGameObject( pRemote->_object );
            SceneComponent*               pRoot       = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            CharacterMovementComponent*   pMovement   = pObject != nullptr ? pObject->getComponent<CharacterMovementComponent>() : nullptr;
            CharacterControllerComponent* pController = pObject != nullptr ? pObject->getComponent<CharacterControllerComponent>() : nullptr;
            const bool                    bHasParts   = pRoot != nullptr && pMovement != nullptr && pController != nullptr;
            if ( bHasParts == false )
                continue;
            // 탄 사람의 캡슐은 서버에도 없다(`VehicleSeatComponent::mount`).
            if ( ratio.choose( from._mountNumber, to._mountNumber ) == 0 )
                pRemote->_seatSuspension.reset();
            else if ( pRemote->_seatSuspension.isActive() == false )
                pRemote->_seatSuspension = pController->suspend();
            pRoot->setWorldPosition( position ); // 손으로 돌리는 몸이라 옮긴 자리에 캡슐만 따라간다(걸음은 돌지 않는다)
            if ( yaw != pMovement->getFacingYaw() )
                pMovement->setFacingYaw( yaw );
        }
    }

    // ------------------------------------------------------------------------------
    // 공용
    // ------------------------------------------------------------------------------
    void HubPawnReplicationComponent::collectAvatarBodies()
    {
        _listAvatarBody.clear();
        for ( const ServerPawn& pawn : _listServerPawn )
        {
            _listAvatarBody.push_back( HubAvatarBody{ pawn._object, pawn._avatarID } );
        }
        if ( _localAvatarID != 0 )
            _listAvatarBody.push_back( HubAvatarBody{ _localPawn, _localAvatarID } );
        for ( const RemotePawn& remote : _remotePawnTable.getEntries() )
        {
            _listAvatarBody.push_back( HubAvatarBody{ remote._object, remote._netObjectID } );
        }
    }

    HubPawnState HubPawnReplicationComponent::simulateTick( GameObjectManager& manager, const HubSimulationComponent& hub, GameObject& pawnObject, const HubPawnState& state, const Input& input,
                                                            uint32 avatarID, CharacterMotionPass pass, const optional<int64>& fromFloorTick ) const
    {
        const WorldOrigin&    origin    = manager.getWorldOrigin();
        const optional<int64> floorTick = state._floorTickOffset.findTick( input._inputTick );
        if ( floorTick.has_value() && _pFloorStep != nullptr )
            _pFloorStep->beginTick( fromFloorTick.value_or( *floorTick - 1 ), *floorTick );
        const HubPawnState  local    = toLocalState( origin, state );
        HubPawnState        next     = local;
        const bool          bOwnPawn = input._pawnNetObjectID == makePawnNetObjectID( avatarID, state._mountNumber );
        const ControlIntent intent   = bOwnPawn ? input._intent : input._intent.makeLookOnly();
        const bool          bRiding  = state._mountNumber != 0;
        if ( bRiding )
        {
            const MountMovementComponent* const pMount = findMount( manager, state._mountNumber );
            if ( pMount != nullptr )
                next._ride = pMount->simulate( local._ride, intent, _net.getTickDeltaTime() );
        }
        else
        {
            CharacterMovementComponent* const pMovement = pawnObject.getComponent<CharacterMovementComponent>();
            if ( pMovement != nullptr )
                next._walk = pMovement->simulate( local._walk, intent, _net.getTickDeltaTime(), pass );
        }
        next                  = toAbsoluteState( origin, next );
        float3& movedPosition = bRiding ? next._ride._position : next._walk._motion._position;
        movedPosition         = hub.getRules().clampInside( AbsolutePosition{ movedPosition } )._value;
        if ( floorTick.has_value() && _pFloorStep != nullptr )
            _pFloorStep->endTick( *floorTick );
        return next;
    }

    void HubPawnReplicationComponent::publishFloorTick( ControlSystem& control, int64 netTick ) const
    {
        control.publishServerTick( netTick * static_cast<int64>( _stride ) ); // 씬의 바닥은 월드의 서버 틱으로 돈다
    }

    float64 HubPawnReplicationComponent::computeDisplayFloorTick() const
    {
        // 자기 폰은 지난 틱과 이 틱 사이를 그린다(`applyDisplay`) — 바닥도 같은 사이에 둔다.
        return static_cast<float64>( _floorTickOffset.findTick( _tick ).value_or( _tick ) ) - 1.0 + static_cast<float64>( _predictedPawn.computeTickAlpha() );
    }

    uint8 HubPawnReplicationComponent::findFloorNumber( const GameObjectManager& manager, const GameObject& pawnObject ) const
    {
        const CharacterControllerComponent* pController = pawnObject.getComponent<CharacterControllerComponent>();
        const PhysicsBodyHandle             ground      = pController != nullptr && pController->isGrounded() ? pController->getCharacterState()._groundBody : PhysicsBodyHandle{};
        if ( ground.isValid() == false )
            return 0;
        for ( size_t floorIndex = 0; floorIndex < _listFloor.size(); ++floorIndex )
        {
            const GameObject*         pFloor = manager.resolveGameObject( _listFloor[floorIndex] );
            const RigidBodyComponent* pBody  = pFloor != nullptr ? pFloor->getComponent<RigidBodyComponent>() : nullptr;
            if ( pBody != nullptr && pBody->getBodyHandle() == ground )
                return static_cast<uint8>( floorIndex + 1u );
        }
        return 0;
    }

    bool HubPawnReplicationComponent::tryComputeFloorPose( const GameObjectManager& manager, uint8 floorNumber, float64 tick, float3& outPosition, quaternion& outRotation ) const
    {
        if ( floorNumber == 0 || floorNumber > _listFloor.size() )
            return false;
        const GameObject*                pObject = manager.resolveGameObject( _listFloor[floorNumber - 1u] );
        const InterpToMovementComponent* pFloor  = pObject != nullptr ? pObject->getComponent<InterpToMovementComponent>() : nullptr;
        return pFloor != nullptr && pFloor->tryComputePose( MovingPlatformTickOffset::toSeconds( tick, _stride ), outPosition, outRotation );
    }

    void HubPawnReplicationComponent::updateFloorSlip( GameObjectManager& manager, const GameObject& pawnObject, bool bWalking )
    {
        const CharacterMovementComponent* pMovement   = pawnObject.getComponent<CharacterMovementComponent>();
        const uint8                       floorNumber = pMovement != nullptr ? findFloorNumber( manager, pawnObject ) : uint8{ 0 };
        float3                            floorPosition;
        quaternion                        floorRotation;
        const bool                        bOnFloor             = tryComputeFloorPose( manager, floorNumber, static_cast<float64>( _floorTickOffset.findTick( _tick ).value_or( _tick ) ), floorPosition, floorRotation );
        const bool                        bStandingOnSameFloor = bOnFloor && bWalking == false && floorNumber == _floor._number;
        if ( bStandingOnSameFloor == false )
            _floorSlip = 0.0f;
        const float3 local = bOnFloor ? float3::transform( pMovement->getState()._motion._position - floorPosition, std::as_const( floorRotation ).inverse() ) : float3{};
        if ( bStandingOnSameFloor )
            _floorSlip += float3::getDistance( local, _floor._localPosition );
        _floor._number        = bOnFloor ? floorNumber : uint8{ 0 };
        _floor._localPosition = local;
    }

    HubPawnState HubPawnReplicationComponent::captureState( GameObjectManager& manager, const GameObject& pawnObject ) const
    {
        HubPawnState                            state;
        const CharacterMovementComponent* const pMovement = pawnObject.getComponent<CharacterMovementComponent>();
        state._mountNumber                                = findMountNumber( manager, pawnObject );
        if ( pMovement != nullptr )
            state._walk = pMovement->getState();
        const MountMovementComponent* const pMount = state._mountNumber != 0 ? findMount( manager, state._mountNumber ) : nullptr;
        if ( pMount != nullptr )
            state._ride = pMount->getState();
        return toAbsoluteState( manager.getWorldOrigin(), state );
    }

    HubPawnState HubPawnReplicationComponent::toLocalState( const WorldOrigin& origin, const HubPawnState& state )
    {
        HubPawnState local            = state;
        local._walk._motion._position = origin.toLocal( state._walk._motion._position );
        if ( state._walk._traversal._mode != TraversalMode::None )
            local._walk._traversal._anchor = origin.toLocal( state._walk._traversal._anchor );
        if ( state._mountNumber != 0 )
            local._ride._position = origin.toLocal( state._ride._position );
        return local;
    }

    HubPawnState HubPawnReplicationComponent::toAbsoluteState( const WorldOrigin& origin, const HubPawnState& state )
    {
        HubPawnState absolute            = state;
        absolute._walk._motion._position = origin.toAbsolute( state._walk._motion._position );
        if ( state._walk._traversal._mode != TraversalMode::None )
            absolute._walk._traversal._anchor = origin.toAbsolute( state._walk._traversal._anchor );
        if ( state._mountNumber != 0 )
            absolute._ride._position = origin.toAbsolute( state._ride._position );
        return absolute;
    }

    void HubPawnReplicationComponent::applyState( GameObjectManager& manager, GameObject& pawnObject, const HubPawnState& state ) const
    {
        const HubPawnState local = toLocalState( manager.getWorldOrigin(), state );
        if ( local._mountNumber != 0 )
        {
            MountMovementComponent* const pMount = findMount( manager, local._mountNumber );
            if ( pMount != nullptr && pMount->isNetDriven() )
                pMount->setState( local._ride, local._ride._position );
            return;
        }
        CharacterMovementComponent* const pMovement = pawnObject.getComponent<CharacterMovementComponent>();
        if ( pMovement != nullptr && findMountNumber( manager, pawnObject ) == 0 )
            pMovement->setState( local._walk );
    }

    GameObject* HubPawnReplicationComponent::spawnPawnObject( GameObjectManager& manager, const utf8* pName, const float3& localPosition ) const
    {
        GameObject* const pObject = PrefabCache::spawnInScene( manager, _pawnPrefab.path(), SpawnLifetime::Derived, pName );
        const GameObject* pLocal  = manager.resolveGameObject( _localPawn );
        SceneComponent*   pRoot   = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
        PawnComponent*    pPawn   = pObject != nullptr ? pObject->getComponent<PawnComponent>() : nullptr;
        // 튜닝은 씬의 플레이어 몸 하나가 원본이다 — 서버의 폰 · 남의 모습이 클라이언트가 예측하는 몸과 다른 걸음 · 캡슐을 갖지 않는다.
        CharacterMovementComponent*         pMovement         = pObject != nullptr ? pObject->getComponent<CharacterMovementComponent>() : nullptr;
        CharacterControllerComponent*       pController       = pObject != nullptr ? pObject->getComponent<CharacterControllerComponent>() : nullptr;
        const CharacterMovementComponent*   pSourceMovement   = pLocal != nullptr ? pLocal->getComponent<CharacterMovementComponent>() : nullptr;
        const CharacterControllerComponent* pSourceController = pLocal != nullptr ? pLocal->getComponent<CharacterControllerComponent>() : nullptr;
        const PawnComponent*                pSourcePawn       = pLocal != nullptr ? pLocal->getComponent<PawnComponent>() : nullptr;
        const bool                          bBody             = pRoot != nullptr && pPawn != nullptr && pMovement != nullptr && pController != nullptr;
        const bool                          bSource           = pSourceMovement != nullptr && pSourceController != nullptr && pSourcePawn != nullptr;
        const bool                          bBothPawnValid    = bBody && bSource;
        if ( bBothPawnValid == false )
        {
            SW_LOG_ERROR_ID( "Hub.PawnPrefabInvalid", "[Hub] the pawn prefab '%#' and Local Pawn both need a pawn, a character movement and a controller - the pawn is not spawned", _pawnPrefab.path().c_str() );
            if ( pObject != nullptr )
                manager.destroyGameObject( pObject );
            return nullptr;
        }
        // 버튼 비트는 스키마의 차례다 — 프리팹에 한 벌 더 적으면 바탕 씬에 버튼을 더할 때마다 어긋난다. 컴포넌트는 다음 틱 단계에 시작하며 버튼을 찾는다.
        pPawn->setButtonNames( pSourcePawn->getButtonNames() );
        pPawn->setAnalogNames( pSourcePawn->getAnalogNames() );
        pMovement->copyTuning( *pSourceMovement );
        pController->copyTuning( *pSourceController );
        pMovement->setNetDriven( true );
        pObject->setAlwaysLoaded( true ); // 존재는 접속 · 복제가 정한다 — 스트리밍 셀이 내리지 않고, 같은 까닭으로 세이브에도 싣지 않는다(`SpawnLifetime::Derived`)
        pRoot->teleportTo( localPosition );
        return pObject;
    }

    uint8 HubPawnReplicationComponent::findMountNumber( const GameObjectManager& manager, const GameObject& pawnObject ) const
    {
        const VehicleSeatComponent* const pSeat = VehicleSeatComponent::findSeatOf( manager, pawnObject.getHandle() );
        if ( pSeat == nullptr || pSeat->isDriverSeat() == false )
            return 0;
        for ( size_t mountIndex = 0; mountIndex < _listMount.size(); ++mountIndex )
        {
            if ( manager.resolveGameObject( _listMount[mountIndex] ) == &pSeat->getOwner() )
                return static_cast<uint8>( mountIndex + 1u );
        }
        return 0;
    }

    MountMovementComponent* HubPawnReplicationComponent::findMount( GameObjectManager& manager, uint8 mountNumber ) const
    {
        const size_t mountIndex = static_cast<size_t>( mountNumber ) - 1u;
        GameObject*  pObject    = mountNumber != 0 && mountIndex < _listMount.size() ? manager.resolveGameObject( _listMount[mountIndex] ) : nullptr;
        return pObject != nullptr ? pObject->getComponent<MountMovementComponent>() : nullptr;
    }

    const string* HubPawnReplicationComponent::findNearestPickupName() const
    {
        const GameObjectManager* const pManager = getOwner().getManager();
        const GameObject* const        pLocal   = pManager != nullptr ? pManager->resolveGameObject( _localPawn ) : nullptr;
        const SceneComponent* const    pRoot    = pLocal != nullptr ? pLocal->getPrimarySceneComponent() : nullptr;
        return pRoot != nullptr ? _pickups.findNearestName( *pManager, pRoot->getWorldPosition() ) : nullptr;
    }

    bool HubPawnReplicationComponent::isClose( const HubPawnState& left, const HubPawnState& right, float32 tolerance )
    {
        if ( left._mountNumber != right._mountNumber )
            return false;
        const float3 delta = HubPawnReplicationComponentInternal::getPosition( left )._value - HubPawnReplicationComponentInternal::getPosition( right )._value;
        if ( delta.getLength() > tolerance )
            return false;
        if ( left._mountNumber != 0 )
            return left._ride._gait == right._ride._gait && left._ride._bGallopAllowed == right._ride._bGallopAllowed && left._ride._maxGait == right._ride._maxGait;
        return left._walk._motion._movementMode == right._walk._motion._movementMode && left._walk._traversal._mode == right._walk._traversal._mode;
    }
} // namespace sw
