#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterNetPawnComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Module/IServerKitLocator.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"
#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Character/Hit/RagdollComponent.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/GimmickSnapshotCodec.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/ILeaderboardScoreSink.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/IMatchBackfillSink.h"
#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/IMatchStateStore.h"
#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/IChannelRules.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/FirstPersonCameraComponent.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/RemoteControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/ScopedMovingPlatformPose.h"
#include "Game/Samples/Hub/Shooter3D/ShooterEnemyComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterViewComponent.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Network/Message/NetMessageRouter.h"
#include "Foundation/Network/Message/NetRequestClient.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /** @brief 슈터 서버가 받는 서버 키트 인터페이스 형식 목록입니다. 백필 · 경기 상태 저장은 매칭 키트가 `gameServer` 로 선 서버에, 점수 제출은 순위표 키트가, 채널 규칙은 디렉터리 키트가 선 서버에만 있어 선택이다. */
        using ShooterServerKits = ServerKitDependencies<ServerKitRequired<>, ServerKitOptional<IMatchBackfillSink, ILeaderboardScoreSink, IChannelRules, IMatchStateStore>>;

        struct ShooterNetPawnComponentInternal
        {
            /**
             * @brief 서버 키트 표 @p pLocator 의 창구 @p T 입니다. 그 키트가 선 전용 서버에만 있다 — 없으면 nullptr(클라이언트 · 한 프로세스 재생).
             * @details 백필 · 경기 상태 저장 창구는 매칭 키트가 `gameServer` 로 선 서버에만 있다.
             */
            template <typename T>
            static T* findOptionalKit( const IServerKitLocator* pLocator )
            {
                const optional<ShooterServerKits> kits = ShooterServerKits::resolve( pLocator );
                return kits.has_value() ? kits->find<T>() : nullptr;
            }

            /**
             * @brief 빈 아레나에 첫 사람 @p accountID 가 앉을 때 그 경기의 방 설정을 콘텐츠 규칙에 적용합니다. 설정 없는 경기면 앞 경기의 값을 선언 기본값으로 되돌립니다.
             * @details 값은 매치 서버가 검사해 명단 기록에 실은 것이다(클라이언트가 게임 서버에 보낸 값이 아니다). 명단에 없는 접속(개발 접속)은 아무것도 바꾸지 않는다.
             * @return 지금 규칙이 방 설정으로 바뀐 것이면 true 입니다. 아무것도 바꾸지 않았으면 @p bCustomRoom 그대로입니다.
             */
            static bool applyRoomRules( GameObjectManager& manager, uint64 accountID, bool bCustomRoom )
            {
                const IMatchBackfillSink* const pBackfill = findOptionalKit<IMatchBackfillSink>( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
                if ( pBackfill == nullptr )
                    return bCustomRoom;
                const optional<vector<LobbySetting>> listSetting = pBackfill->findMatchSettings( static_cast<AccountID>( accountID ) );
                if ( listSetting.has_value() == false )
                    return bCustomRoom;
                for ( ContentRulesComponent* const pRules : manager.getComponentRegistry().getAll<ContentRulesComponent>() )
                {
                    pRules->resetRules();
                    for ( const LobbySetting& setting : listSetting.value() )
                    {
                        int32 value = 0;
                        if ( StringUtil::parseInt( setting._value, value ) && pRules->setRule( hashed_string( setting._key ), value ) )
                            SW_LOG_INFO_ID( "Shooter.RoomRuleApplied", "[Shooter] room rule applied: %# = %#", setting._key.c_str(), value );
                        else
                            SW_LOG_WARNING_ID( "Shooter.RoomRuleRejected", "[Shooter] the arena does not declare room rule '%#' = '%#'", setting._key.c_str(), setting._value.c_str() );
                    }
                }
                return listSetting.value().empty() == false;
            }

            /**
             * @brief 조종하던 계정 @p accountID 가 나갔다고 매칭에 알려 그 자리를 채우게 합니다(경기 중 백필).
             * @details 전용 서버에 매칭 키트가 `gameServer` 로 서 있을 때만 창구가 있다 — 클라이언트 · 한 프로세스 재생 · 매칭 없는 서버는 아무것도 하지 않는다.
             *          경기 · 팀은 게임이 적지 않고 키트가 읽은 명단에서 찾는다. 명단 밖 접속(개발 접속)이면 NotQueued 로 끝나고 맡기지 않는다.
             */
            static void reportPlayerLeft( uint64 accountID )
            {
                IMatchBackfillSink* const pBackfill = findOptionalKit<IMatchBackfillSink>( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
                if ( pBackfill == nullptr )
                    return;
                const MatchmakingServiceResult result = pBackfill->submitPlayerLeft( static_cast<AccountID>( accountID ), DeterministicRunUtil::nowUnixMilliseconds() );
                if ( result.isFailed() )
                    SW_LOG_WARNING_ID( "Shooter.BackfillPlayerLeftFailed", "[Shooter] backfill for the player who left %# was refused (error %#)", accountID, result._errorCode );
            }

            /** @brief 같은 오브젝트 몸 이동 하나의 한 틱입니다 — 서버 시뮬레이션과 클라이언트 재시뮬레이션이 같은 이 함수를 쓴다. */
            static ShooterMoveState simulateTick( const ShooterBodyMovementComponent& movement, const vector<ShooterArenaBox>& listBox, const vector<ShooterFloorStep>& listFloor, const ShooterMoveState& state,
                                                  const ControlIntent& intent, float32 deltaTime )
            {
                bool bLanded = false;
                return movement.simulate( listBox, listFloor, state, movement.makeInput( intent ), deltaTime, bLanded );
            }

            /** @brief 한 틱 걸음 @p next 를 몸에 넣습니다. 속도는 걸음 전후 자리의 수평 차이다(보간 · 발소리가 읽는다). */
            static void applyStep( ShooterBodyMovementComponent& movement, const ShooterMoveState& before, const ShooterMoveState& next, float32 deltaTime )
            {
                movement.setState( next, float3{ next._position._x - before._position._x, 0.0f, next._position._z - before._position._z } * ( 1.0f / deltaTime ) );
            }

            static_assert( ShooterPlayerComponent::kWeaponCount == 3, "ShooterPawnNetState::_weaponIndex 의 Max 를 무기 슬롯 수와 맞춘다" );
            static_assert( static_cast<uint8>( ShooterEnemyPhase::Dying ) == 4, "ShooterEnemyNetState::_phase 의 Max 를 열거의 끝 값과 맞춘다" );

            /** @brief 복제하는 적 체력의 간격입니다(`ShooterEnemyNetState::_health` 의 `Step`). 산 적은 이보다 적게 남아도 0 으로 보내지 않는다 — 받는 쪽이 쓰러진 것으로 읽는다. */
            static constexpr float32 kEnemyHealthStep = 0.1f;

            /** @brief 적 하나의 복제 객체 상태를 씁니다 — 칸은 `ShooterEnemyNetState` 의 선언이다. 자리 · 체력이 복제 범위 밖이면 false 입니다. */
            [[nodiscard]] static bool writeEnemy( const ShooterGameModeComponent::EnemyView& view, const HealthReading& health, vector<uint8>& outBytes )
            {
                ShooterEnemyNetState state;
                state._position       = view._position._value;
                state._yaw            = MathUtil::wrapAngle( view._yaw ); // 회전은 같고 범위([-π, π])에 든다
                state._phase          = static_cast<uint8>( view._phase );
                state._typeIndex      = view._typeIndex;
                state._appearanceSeed = view._appearanceSeed;
                state._teleportCount  = view._teleportCount;
                state._health         = MathUtil::max( health._health, kEnemyHealthStep );
                state._maxHealth      = health._maxHealth;
                return ReplicatedLayout::writeFullBytes( state, outBytes );
            }

            /**
             * @brief 클라이언트가 예측하는 월드의 서버 틱 @p serverTick 을 씬에 알린다 — 틱 함수 바닥(`InterpToMovementComponent`)이 자기 서브틱에서 그 자리를 읽는다(바닥을 돌지 않는다).
             *        조종 시스템이 없는 씬이면 바닥도 움직이지 않으므로 알릴 곳이 없다. 서버의 바닥은 월드의 서버 시계를 바로 본다.
             */
            static void publishServerTick( const GameObjectManager* pManager, int64 serverTick )
            {
                ControlSystem* pControl = pManager != nullptr ? ControlSystem::find( *pManager ) : nullptr;
                if ( pControl != nullptr )
                    pControl->publishServerTick( serverTick );
            }
        };
    } // namespace

    ShooterNetPawnComponent::ShooterNetPawnComponent( GameObject& owner )
        : Component{ owner }
        , _session{ HubNetTypeTable::makeReceivedSet<HubNetReceiver::ShooterSnapshot>() }
        , _predictedPawn{}
        , _bytesScratch{}
        , _listClaim{}
        , _listServerPawn{}
        , _remotePawnTable{}
        , _listConnectionScratch{}
        , _listLagScratch{}
        , _listRewindCastScratch{}
        , _listFloorScratch{}
        , _listEnemyNetObjectID{}
        , _listNetObjectScratch{}
        , _lagHistory{ ReplicationServerDesc{}._maxViewLagTicks + 1 } // 보던 시각의 되감기 한도(서버 클램프)까지 기억한다
        , _stride{ 1 }
        , _tick{ 0 }
        , _pawnNetObjectID{ 0 }
        , _rewoundShotCount{ 0 }
        , _rewoundHitCount{ 0 }
        , _rewoundBulletHitCount{ 0 }
        , _lastRewindTicks{ 0.0 }
        , _sentClaimCount{ 0 }
        , _confirmedClaimCount{ 0 }
        , _rejectedClaimCount{ 0 }
        , _floor{}
        , _floorTickOffset{}
        , _pendingStepCount{ 0 }
        , _bSeatsReported{ SW_FALSE }
        , _bCustomRoom{ SW_FALSE }
        , _reserved{ 0 }
        , _sessionKick{}
        , _matchSave{}
    {
    }

    ShooterNetPawnComponent::~ShooterNetPawnComponent() = default;

    void ShooterNetPawnComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _session.stop();
        // 넷 링크는 이 컴포넌트의 월드(오브젝트 매니저)에 올라 있다 — 전역 세션을 찾지 않는다. 한 프로세스에 월드가 여럿이어도(가상 서버 하니스) 각자 자기 링크를 본다.
        const SceneNetContext*        pLink      = SceneNetContextSubsystem::findBoundFor( *this );
        ShooterBodyMovementComponent* pMovement  = findMovement();
        const bool                    bNoSession = pLink == nullptr || pMovement == nullptr;
        if ( bNoSession )
            return; // 혼자 하는 게임 — 몸 이동은 프레임마다 예전 길로 돈다
        const SceneNetContext& link   = *pLink;
        const optional<uint32> stride = NetClock::computeStride( _net._netTickInterval );
        if ( stride.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ShooterNetPawn.TickIntervalNotMultiple", "Shooter net pawn: tick interval %# s is not a multiple of the server tick (%# s) - the networked movement stays off", _net.getTickDeltaTime(), NetClock::kTickStep );
            return;
        }
        _stride = *stride;

        if ( _predictedPawn.initialize( _net._netTickInterval, _net.makeSmoothing() ) == false )
        {
            SW_LOG_ERROR_ID( "ShooterNetPawn.ShooterNetPawnSmoothing", "Shooter net pawn: smoothing half life %# s is not usable - the networked movement stays off", _net._smoothingHalfLife.toSecondsFloat32() );
            return;
        }
        const bool bServer = link._role == NetPeerRole::Server;
        if ( bServer && _listGuestSpawn.size() >= kMaxSeat )
        {
            SW_LOG_ERROR_ID( "ShooterNetPawn.TooManySeats", "Shooter net pawn: %# guest spawns do not fit %# seats - the networked movement stays off", static_cast<uint32>( _listGuestSpawn.size() ), kMaxSeat );
            return;
        }
        if ( _session.start( link, _net ) == false )
        {
            SW_LOG_ERROR_ID( "ShooterNetPawn.ShooterNetPawnReplication", "Shooter net pawn: the replication %# did not start (reason above) - the networked movement stays off", bServer ? "server" : "client" );
            return;
        }
        if ( bServer )
        {
            (void)MeleeSweepHistory::getOrCreate( *getOwner().getMutableManager() ); // 서버만 켠다 — 권위 있는 스윕이 여기에 적힌다
            _listServerPawn.clear();
            _listServerPawn.resize( _listGuestSpawn.size() + 1u );
            for ( ServerPawn& pawn : _listServerPawn )
            {
                pawn._viewTickByInput.initialize( RemoteControllerComponent::kReceiveCapacity );
            }
            _listServerPawn.front()._object = getOwner().getHandle();
        }
        _predictedPawn.restart();
        _tick             = bServer ? link._pRouter->getWorldClock().getWholeTick( _stride ) : 0u;
        _pawnNetObjectID  = 0;
        _pendingStepCount = 0;
        _floorTickOffset.reset();
        _bSeatsReported = SW_FALSE;
        _matchSave      = SaveState{};
        pMovement->setNetDriven( true );
        // 클라이언트가 알리는 서버 틱을 읽는 바닥이 이 틱 뒤에 돌게 한다(바닥 서브틱의 선행 조건).
        ControlSystem* pControl = _session.isClient() ? ControlSystem::find( *getOwner().getManager() ) : nullptr;
        if ( pControl != nullptr )
            pControl->setServerTickSource( getTickHandle() );
        SW_LOG_INFO_ID( "ShooterNetPawn.ShooterNetPawnMovement", "Shooter net pawn: %# movement at %# Hz", _session.isServer() ? "server-authoritative" : "predicted", MathUtil::roundToInt<int32>( 1.0f / _net.getTickDeltaTime() ) );
    }

    void ShooterNetPawnComponent::onEndPlay()
    {
        stopRole();
        Component::onEndPlay();
    }

    void ShooterNetPawnComponent::stopRole()
    {
        const bool bServer = _session.isServer();
        _session.stop();
        _sessionKick.close();
        _matchSave                        = SaveState{};          // 저장한 상태는 지우지 않는다 — 다음 실행이 잇는다
        GameObjectManager* const pManager = findMutableManager(); // 아래에서 원격 폰을 지우므로 어차피 쓰기 매니저가 필요하다
        if ( bServer && pManager != nullptr )
            MeleeSweepHistory::release( *pManager );
        ControlSystem* pControl = pManager != nullptr ? ControlSystem::find( *pManager ) : nullptr;
        if ( pControl != nullptr && pControl->getServerTickSource() == getTickHandle() )
            pControl->setServerTickSource( SubTickHandle{} );
        ShooterBodyMovementComponent* pMovement = findMovement();
        if ( pMovement != nullptr )
        {
            pMovement->setNetDriven( false );
            pMovement->setDisplayOffset( float3{ 0.0f, 0.0f, 0.0f } );
        }
        if ( pManager != nullptr )
        {
            clearRemotePawnList( *pManager );
            for ( size_t seatIndex = 1; seatIndex < _listServerPawn.size(); ++seatIndex )
            {
                _listServerPawn[seatIndex].destroyObjects( *pManager ); // 자리 0 의 몸은 씬의 것이다
            }
        }
        _listServerPawn.clear();
        _listClaim.clear();
        _predictedPawn.clearTriggers();
        if ( pControl != nullptr )
            pControl->publishViewTick( ControlViewTick::makePresent() );
    }

    void ShooterNetPawnComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _session.isLinkLost() )
        {
            // 플레이 중에 세션이 닫혔다 — 닫힌 창구로 입력을 보내지 않고, 아무도 옮기지 않는 몸(netDriven)도 남기지 않는다. 조종 시스템을 쓰므로 틱 뒤에 놓는다.
            context.deferPostTickOnComponent( *this, []( ShooterNetPawnComponent& netPawn )
            { netPawn.stopRole(); } );
            return;
        }
        ShooterBodyMovementComponent* pMovement = findMovement();
        const bool                    bIdle     = isActive() == false || pMovement == nullptr || findGameMode() == nullptr || context.getDeltaTime().count() <= 0.0f;
        if ( bIdle )
            return;
        // 발동은 한 프레임만 참이다 — 입력 틱(30 Hz)이 없던 프레임의 발동이 사라지지 않게 매 프레임 모은다.
        if ( _session.isClient() )
            collectPendingTriggers( *pMovement );
        // 걸음은 여러 몸을 옮기고 바로 판정한다(물리 질의 · 남의 체력) — 서버 · 클라이언트 모두 틱 뒤(게임 스레드)의 한 자리에서 돈다.
        if ( _session.isServer() )
        {
            // 입력 몫도 틱과 같은 시계(게임 시간)로 채운다 — 클라이언트의 입력 틱이 이 시계로 돌고, 고정 간격으로 되풀이하는 넷 재생에서도 같은 몫이 된다.
            _session.getServer().accumulateInputBudget( context.getDeltaTime().count() );
            context.deferPostTickOnComponent( *this, []( ShooterNetPawnComponent& netPawn, GameObjectManager& manager )
            { netPawn.runServerFrame( manager ); } );
            return;
        }
        _pendingStepCount += _predictedPawn.consumeTicks( context.getDeltaTime().count() );
        _predictedPawn.updateSmoothing( context.getDeltaTime().count() );
        context.deferPostTickOnComponent( *this, []( ShooterNetPawnComponent& netPawn, GameObjectManager& manager )
        { netPawn.runClientFrame( manager ); } );
    }

    // ------------------------------------------------------------------------------
    // 서버(틱 뒤 · 게임 스레드)
    // ------------------------------------------------------------------------------
    void ShooterNetPawnComponent::runServerFrame( GameObjectManager& manager )
    {
        const SceneNetContext*          pLink     = SceneNetContextSubsystem::findBoundFor( *this );
        const ShooterGameModeComponent* pGameMode = findGameMode();
        const bool                      bLinked   = pGameMode != nullptr && pLink != nullptr;
        if ( _session.isServer() == false || bLinked == false )
            return;
        if ( _bSeatsReported == SW_FALSE )
        {
            _bSeatsReported = SW_TRUE;
            reportSeatCapacity();
            openSessionKick( *pLink->_pPeers, *pLink->_pRouter );
            if ( IServerKitLocator* const pLocator = GameInstanceSubsystem::findSubsystem<IServerKitLocator>() )
                _matchSave._withdrawSubscription = pLocator->subscribeBeforeWithdraw( SW_DELEGATE_METHOD( Delegate<void()>, &ShooterNetPawnComponent::saveMatchBeforeWithdraw, this ) );
        }
        // 월드의 서버 시계가 지난 이 컴포넌트의 틱을 차례로 돈다 — 번호를 따로 세지 않는다(시계가 한 프레임에 흐르는 상한을 갖는다).
        const uint32 presentTick = pLink->_pRouter->getWorldClock().getWholeTick( _stride );
        while ( _tick < presentTick )
        {
            ++_tick;
            stepServer( manager, *pLink->_pPeers, *pGameMode );
        }
        syncServerPawnList( manager );
        for ( ServerPawn& pawn : _listServerPawn )
        {
            resolveClaims( manager, pawn );
        }
        updateMatchSave( manager );
    }

    bool ShooterNetPawnComponent::loadMatchState()
    {
        IMatchStateStore* const pStore = ShooterNetPawnComponentInternal::findOptionalKit<IMatchStateStore>( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
        if ( pStore == nullptr || _matchSave._bLoaded == SW_TRUE )
            return true;
        vector<uint8> bytes;
        if ( pStore->tryGetLoaded( bytes ) == false )
            return false;
        _matchSave._bLoaded = SW_TRUE;
        if ( bytes.empty() == false && _matchSave._pending.decode( bytes, kMaxSeat ) == false )
            SW_LOG_ERROR_ID( "Shooter.MatchStateCorrupt", "저장한 경기 상태를 읽을 수 없어 새 경기로 시작합니다" );
        return true;
    }

    void ShooterNetPawnComponent::takeMatchRestore( ServerPawn& pawn, uint64 accountID )
    {
        pawn._restore.reset();
        IMatchStateStore* const pStore = ShooterNetPawnComponentInternal::findOptionalKit<IMatchStateStore>( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
        if ( pStore == nullptr || accountID == 0 )
            return;
        vector<ShooterMatchPlayerSlot>& listSeat = _matchSave._pending._listSeat;
        for ( size_t index = 0; index < listSeat.size(); ++index )
        {
            if ( listSeat[index]._accountID != accountID )
                continue;
            const ShooterMatchPlayerSlot seat = listSeat[index];
            listSeat.erase( listSeat.begin() + static_cast<ptrdiff_t>( index ) );
            if ( seat._matchID != pStore->findMatchID( static_cast<AccountID>( accountID ) ) )
                return; // 다른 경기에 배정받았다 — 앞 경기의 기록을 잇지 않는다
            pawn._restore        = seat;
            pawn._bScoreReported = seat._bScoreReported;
            return;
        }
    }

    void ShooterNetPawnComponent::updateMatchSave( const GameObjectManager& manager )
    {
        const IMatchStateStore* const pStore = ShooterNetPawnComponentInternal::findOptionalKit<IMatchStateStore>( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
        if ( pStore == nullptr )
            return;
        const float32 seconds       = pStore->getSaveInterval().toSecondsFloat32();
        const uint32  intervalTicks = static_cast<uint32>( MathUtil::max( 1, MathUtil::roundToInt<int32>( seconds / _net.getTickDeltaTime() ) ) );
        const bool    bDue          = _matchSave._bSaveRequested == SW_TRUE || _tick - _matchSave._lastSaveTick >= intervalTicks;
        if ( bDue == false )
            return;
        _matchSave._lastSaveTick   = _tick;
        _matchSave._bSaveRequested = SW_FALSE;
        saveMatchState( manager );
    }

    void ShooterNetPawnComponent::saveMatchState( const GameObjectManager& manager, optional<uint64> leftMatchID )
    {
        IMatchStateStore* const pStore    = ShooterNetPawnComponentInternal::findOptionalKit<IMatchStateStore>( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
        const bool              bWritable = pStore != nullptr && _matchSave._bLoaded == SW_TRUE;
        const bool              bNobody   = hasConnectedPlayer() == false && leftMatchID.has_value() == false;
        if ( bWritable == false || bNobody )
            return;
        ShooterMatchState state;
        for ( const ServerPawn& pawn : _listServerPawn )
        {
            if ( pawn._accountID == 0 )
                continue;
            if ( pawn._restore.has_value() )
            {
                state._listSeat.push_back( *pawn._restore );
                continue;
            }
            const GameObject* const             pObject = manager.resolveGameObject( pawn._object );
            const ShooterPlayerComponent* const pPlayer = pObject != nullptr ? pObject->getComponent<ShooterPlayerComponent>() : nullptr;
            if ( pPlayer == nullptr )
                continue;
            ShooterMatchPlayerSlot& seat = state._listSeat.emplace_back();
            seat._accountID              = pawn._accountID;
            seat._matchID                = pStore->findMatchID( static_cast<AccountID>( pawn._accountID ) );
            seat._killCount              = pPlayer->getKillCount();
            seat._downCount              = pPlayer->getDownCount();
            seat._health                 = pPlayer->getHealth();
            seat._feet                   = pPlayer->getFeetPosition()._value;
            seat._bScoreReported         = pawn._bScoreReported;
            seat._bOut                   = pPlayer->isOut() ? SW_TRUE : SW_FALSE;
        }
        // 돌아오지 않은 사람은 지금 경기의 것만 남긴다 — 앞 경기의 기록이 저장할 때마다 수명을 새로 받지 않게
        vector<ShooterMatchPlayerSlot> listWaiting;
        for ( const ShooterMatchPlayerSlot& waiting : _matchSave._pending._listSeat )
        {
            const bool bSeatedMatch = VectorUtil::findBy<&ShooterMatchPlayerSlot::_matchID>( state._listSeat, waiting._matchID ) != nullptr;
            const bool bLeftMatch   = leftMatchID.has_value() && *leftMatchID == waiting._matchID;
            if ( bSeatedMatch || bLeftMatch )
                listWaiting.push_back( waiting );
        }
        _matchSave._pending._listSeat = listWaiting;
        state._listSeat.insert( state._listSeat.end(), listWaiting.begin(), listWaiting.end() );
        if ( state._listSeat.empty() )
        {
            pStore->remove( DeterministicRunUtil::nowUnixMilliseconds() ); // 남은 사람도 돌아올 사람도 없다 — 경기가 끝났다
            return;
        }
        vector<uint8> bytes;
        state.encode( bytes );
        pStore->save( bytes, DeterministicRunUtil::nowUnixMilliseconds() );
    }

    void ShooterNetPawnComponent::saveMatchBeforeWithdraw()
    {
        const GameObjectManager* const pManager = getOwner().getManager();
        IMatchStateStore* const        pStore   = ShooterNetPawnComponentInternal::findOptionalKit<IMatchStateStore>( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
        if ( pManager == nullptr || pStore == nullptr )
            return;
        saveMatchState( *pManager );
        pStore->flush();
    }

    void ShooterNetPawnComponent::stepServer( GameObjectManager& manager, INetPeers& peers, const ShooterGameModeComponent& gameMode )
    {
        _session.getServer().beginTick( _tick ); // 입력을 꺼내기 전에 — 보던 틱은 서버의 지금 틱으로 자른다
        assignSeats( manager, peers );
        for ( ServerPawn& pawn : _listServerPawn )
        {
            stepServerPawn( manager, pawn, gameMode );
        }
        recordBodies( manager );
        publishPawnStates( manager );
        GimmickSnapshotCodec::encodeScene( _session.getServer(), manager, kGimmickNetObjectIDBase, HubNetTypeTable::get<ShooterGimmickNetType>() );
        _session.getServer().endTick();
        sendOwnerStates( manager );
        _session.getInterest().updateRelevancy();
        _session.getServer().sendSnapshots();
    }

    void ShooterNetPawnComponent::assignSeats( GameObjectManager& manager, INetPeers& peers )
    {
        bool bFreeSeat = false;
        for ( ServerPawn& pawn : _listServerPawn )
        {
            // 끊긴 사이 같은 id 로 새 연결이 섰어도 앞사람의 자리를 물려주지 않는다 — 주체(계정)가 다르면 떠난 것이다.
            const bool bGone = pawn._connectionID >= 0 && ( peers.getConnectionState( pawn._connectionID ) != NetConnectionState::Connected ||
                                                            peers.getConnectionPrincipal( pawn._connectionID ) != pawn._accountID );
            if ( bGone )
            {
                // 나감 처리(점수 · 빈 자리)는 이 프레임의 걸음 뒤다 — 끊긴 연결의 번호는 그때 이미 비었거나 새 연결의 것일 수 있어 앉을 때 적어 둔 계정을 쓴다
                _session.getInterest().removeObserver( pawn._connectionID );
                _sessionKick.leave( pawn._connectionID );
                pawn._leftAccountID = pawn._accountID;
                pawn._accountID     = 0;
                pawn._connectionID  = constant::invalid_index::kInt32;
                pawn._nextInputTick = kInputTickUnknown;
                pawn._floorTickOffset.reset(); // 다음 사람의 입력 시계는 다르다 — 앞사람의 바닥 틱에서 싣지 않는다
                pawn._bLeft = SW_TRUE;
                if ( RemoteControllerComponent* pRemote = findRemoteController( *getOwner().getManager(), pawn ) )
                    pRemote->clearReceived(); // 나간 사람의 마지막 의도를 되풀이하지 않는다
            }
            bFreeSeat = bFreeSeat || pawn.isFreeSeat();
        }
        if ( bFreeSeat == false || loadMatchState() == false )
            return;
        // 주체는 접속 티켓이 정한 계정이며 클라이언트가 보낸 값이 아니다. 매칭이 배정한 서버에서는 주체 없는 연결(티켓 없이 들어온 것)에 몸을 맡기지 않는다 —
        // 세션 역할만 보면 티켓을 요구하지 않는 설정의 매치 서버가 아무 연결에나 배정받은 사람의 몸을 넘긴다. 매칭 없는 서버(개발 접속 · 한 프로세스 재생)는 붙은 차례다.
        const bool bAccountRequired = ShooterNetPawnComponentInternal::findOptionalKit<IMatchBackfillSink>( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() ) != nullptr;
        bool       bArenaEmpty      = VectorUtil::findIf( _listServerPawn, []( const ServerPawn& pawn )
        { return pawn._connectionID >= 0; } ) == nullptr;
        _listConnectionScratch.clear();
        peers.collectInWorld( _listConnectionScratch ); // 씬을 읽는 중인 연결의 몸은 아직 세우지 않는다 — 조종할 사람이 없다
        for ( const int32 connectionID : _listConnectionScratch )
        {
            const uint64 accountID       = peers.getConnectionPrincipal( connectionID );
            const bool   bAccountMissing = bAccountRequired && accountID == 0;
            const bool   bClosing        = peers.getConnectionState( connectionID ) != NetConnectionState::Connected; // 내보낸 연결이 사유를 비우는 중
            const bool   bSeated         = VectorUtil::findBy<&ServerPawn::_connectionID>( _listServerPawn, connectionID ) != nullptr;
            const bool   bRefused        = bAccountMissing || bClosing;
            if ( bRefused || bSeated )
                continue;
            ServerPawn* const pFree = VectorUtil::findIf( _listServerPawn, []( const ServerPawn& pawn )
            { return pawn.isFreeSeat(); } );
            if ( pFree == nullptr )
                return;
            if ( _sessionKick.accept( connectionID, static_cast<AccountID>( accountID ) ) == false )
            {
                // 내보낸 사람이 백필로 다시 배정됐다 — 받지 않고 그 자리를 다시 맡긴다(두면 자리가 시한까지 잡힌다)
                ShooterNetPawnComponentInternal::reportPlayerLeft( accountID );
                continue;
            }
            // 받은 사람만 방 규칙을 정한다 — 거절한 접속의 명단은 적용하지 않는다
            if ( bArenaEmpty )
                _bCustomRoom = ShooterNetPawnComponentInternal::applyRoomRules( manager, accountID, _bCustomRoom == SW_TRUE ) ? SW_TRUE : SW_FALSE;
            bArenaEmpty            = false;
            pFree->_connectionID   = connectionID;
            pFree->_accountID      = accountID;
            pFree->_nextInputTick  = kInputTickUnknown;
            pFree->_bBodyRequested = SW_FALSE;
            pFree->_bScoreReported = SW_FALSE;
            takeMatchRestore( *pFree, accountID );
            RemoteControllerComponent* pRemote = findRemoteController( *getOwner().getManager(), *pFree );
            if ( pRemote != nullptr )
            {
                pRemote->clearReceived();
                pRemote->setNextInputTick( pFree->_nextInputTick );
                pRemote->transferToConnection( connectionID ); // 다음 클라이언트가 맡는다 — 폰의 소유 연결도 따라간다
            }
        }
    }

    void ShooterNetPawnComponent::stepServerPawn( GameObjectManager& manager, ServerPawn& pawn, const ShooterGameModeComponent& gameMode )
    {
        pawn._lastInputTick                     = nullopt;
        GameObject*                   pObject   = manager.resolveGameObject( pawn._object );
        ShooterBodyMovementComponent* pMovement = pObject != nullptr ? pObject->getComponent<ShooterBodyMovementComponent>() : nullptr;
        ShooterPlayerComponent*       pPlayer   = pObject != nullptr ? pObject->getComponent<ShooterPlayerComponent>() : nullptr;
        RemoteControllerComponent*    pRemote   = findRemoteController( manager, pawn );
        if ( pMovement == nullptr )
            return; // 막 앉아 몸이 아직 서지 않았다
        const bool bCanRestore = pawn._restore.has_value() && pPlayer != nullptr && pPlayer->hasBegunPlay();
        if ( bCanRestore )
        {
            const ShooterMatchPlayerSlot& seat = *pawn._restore;
            pPlayer->restoreMatch( seat._killCount, seat._downCount, seat._health, seat._bOut == SW_TRUE, AbsolutePosition{ seat._feet } );
            SW_LOG_INFO_ID( "Shooter.MatchStateRestored", "계정 %# 의 경기 기록을 되돌렸습니다 (처치 %#, 체력 %#)", pawn._accountID, seat._killCount, seat._health );
            pawn._restore.reset();
        }
        ControlIntent intent;
        uint32        pawnNetObjectID = 0; // 자리는 연결이 정한다 — 입력이 적은 폰 번호는 쓰지 않는다
        // 명령마다 바닥은 그 명령의 틱이다(꺼내기가 고친다).
        pawn._lastInputTick = pawn.pollIntents( _session.getServer(), _tick, intent, pawnNetObjectID, _listClaim, [&]( uint32 inputTick, const optional<int64>& previousFloorTick )
        {
            if ( pRemote != nullptr )
            {
                // 클라이언트는 접속 전에도 틱을 센다 — 조종을 맡은 뒤 처음 받은 틱에서 시작한다.
                if ( pawn._nextInputTick == kInputTickUnknown )
                    pRemote->setNextInputTick( inputTick );
                pRemote->receiveIntent( inputTick, intent ); // 폰의 시선 · 감시 값(다음 조종 시스템 틱). 판정은 아래 걸음이 한다
            }
            pawn._nextInputTick                      = inputTick + 1u;
            pawn._viewTickByInput.claim( inputTick ) = intent._viewTick.getServerTick( static_cast<float64>( _tick ) );
            for ( const MeleeHitClaim& claim : _listClaim )
            {
                if ( claim._step <= inputTick && pawn._listPendingClaim.size() < kMaxPendingClaim )
                    pawn._listPendingClaim.push_back( claim );
                else
                    ++_rejectedClaimCount; // 아직 오지 않은 걸음을 지어냈거나 줄이 찼다
            }
            const bool bDown = pPlayer != nullptr && pPlayer->isAlive() == false; // 쓰러진 몸은 걷지 않는다 — 같은 프레임의 앞 걸음에서 쓰러졌을 수 있다
            // 바닥은 앞 명령이 선 틱에서 싣는다. 차이를 다시 맞추면 두 명령의 바닥 틱이 한 틱보다 멀어, 한 틱만 실으면 몸이 바닥 위에서 그만큼 미끄러진다.
            stepMovement( *pMovement, gameMode, previousFloorTick.value_or( pawn._floorTick - 1 ), pawn._floorTick, bDown ? intent.makeLookOnly() : intent );
            if ( pPlayer != nullptr )
                pPlayer->stepNetCommand( manager, intent, StepSeconds{ _net.getTickDeltaTime() }, inputTick ); // 이동한 자리에서 바로 쏜다 — 명령 하나가 한 걸음이다
        } );
        // 조종자가 있는데 입력이 오지 않았으면 그 자리다(언리얼 서버의 원격 폰 — 온 입력은 다음 틱에 몰아서 걷는다). 조종자가 없는 몸은 빈 의도로 계속 돈다(떨어지던 몸이 공중에 남지 않게).
        if ( pawn._connectionID < 0 )
        {
            pawn._floorTick = static_cast<int64>( _tick );
            stepMovement( *pMovement, gameMode, pawn._floorTick - 1, pawn._floorTick, ControlIntent{} );
        }
    }

    void ShooterNetPawnComponent::publishPawnStates( const GameObjectManager& manager )
    {
        for ( const ServerPawn& pawn : _listServerPawn )
        {
            const uint32                        netObjectID = makePawnNetObjectID( pawn );
            const GameObject*                   pObject     = manager.resolveGameObject( pawn._object );
            const ShooterBodyMovementComponent* pMovement   = pObject != nullptr ? pObject->getComponent<ShooterBodyMovementComponent>() : nullptr;
            const ShooterPlayerComponent*       pPlayer     = pObject != nullptr ? pObject->getComponent<ShooterPlayerComponent>() : nullptr;
            if ( pMovement == nullptr || isPlaying( pawn ) == false )
            {
                _session.getInterest().removeNetObject( netObjectID );
                continue;
            }
            const ShooterMoveState move = pMovement->getState();
            ShooterPawnNetState    state;
            state._position      = move._position;
            state._bOnGround     = move._bOnGround;
            state._teleportCount = pMovement->getTeleportCount();
            if ( pPlayer != nullptr )
            {
                state._yaw              = MathUtil::wrapAngle( pPlayer->getLookYaw() );
                state._weaponIndex      = static_cast<uint8>( pPlayer->getWeaponIndex() );
                state._bAlive           = pPlayer->isAlive() ? SW_TRUE : SW_FALSE;
                state._timeSinceShot    = pPlayer->getTimeSinceShot();                          // 복제 범위의 상한에서 잘려 실린다(`Step` 칸)
                state._hitReactionCount = static_cast<uint8>( pPlayer->getHitReactionCount() ); // 아래 8 비트만 — 받는 쪽은 바뀌었는지만 본다
            }
            // 바닥 위의 몸은 바닥 기준으로 보낸다 — 받는 쪽은 자기가 그리는 시각의 바닥에 얹는다(절대 자리면 지연만큼 바닥에서 미끄러져 보인다).
            const ShooterGameModeComponent* pGameMode = findGameMode();
            float3                          floorPosition;
            float32                         floorYaw = 0.0f;
            if ( pGameMode != nullptr )
                computeFloorSteps( *pGameMode, pawn._floorTick, _listFloorScratch );
            const uint8 floorNumber = pGameMode != nullptr && state._bOnGround == SW_TRUE ? ShooterFloorStep::findNumber( _listFloorScratch, move._position ) : uint8{ 0 };
            if ( floorNumber != 0 && pGameMode->tryComputeFloorPose( floorNumber, computeFloorTime( pawn._floorTick ), floorPosition, floorYaw ) )
            {
                state._position    = ShooterFloorStep::toLocal( floorPosition, floorYaw, move._position );
                state._yaw         = MathUtil::wrapAngle( state._yaw - floorYaw );
                state._floorNumber = floorNumber;
            }
            if ( ReplicatedLayout::writeFullBytes( state, _bytesScratch ) )
                _session.getServer().setNetObject( netObjectID, HubNetTypeTable::get<ShooterPawnNetType>(), _bytesScratch );
            else
                SW_LOG_ERROR_ID( "ShooterNetPawn.StateOutOfRange", "Pawn state is outside the replicated range (%#, %#, %#) - not replicated this tick", move._position._x, move._position._y, move._position._z );
            _session.getInterest().setNetObjectPosition( netObjectID, AbsolutePosition{ move._position } );
            if ( pawn._connectionID >= 0 )
                _session.getInterest().setObserver( pawn._connectionID, AbsolutePosition{ move._position } );
        }
    }

    void ShooterNetPawnComponent::sendOwnerStates( const GameObjectManager& manager )
    {
        for ( const ServerPawn& pawn : _listServerPawn )
        {
            const GameObject*                   pObject   = manager.resolveGameObject( pawn._object );
            const ShooterBodyMovementComponent* pMovement = pObject != nullptr ? pObject->getComponent<ShooterBodyMovementComponent>() : nullptr;
            const ShooterPlayerComponent*       pPlayer   = pObject != nullptr ? pObject->getComponent<ShooterPlayerComponent>() : nullptr;
            if ( pMovement == nullptr || pawn._lastInputTick.has_value() == false )
                continue;
            ShooterOwnerNetState state;
            state._move            = pMovement->getState();
            state._pawnNetObjectID = makePawnNetObjectID( pawn );
            state._floorTickOffset = pawn._floorTickOffset;
            if ( pPlayer != nullptr )
            {
                state._confirmedHitCount = pPlayer->getHitCount();
                state._killCount         = pPlayer->getKillCount();
                state._health            = pPlayer->getHealth();
                state._bOut              = pPlayer->isOut() ? SW_TRUE : SW_FALSE;
            }
            if ( ReplicatedLayout::writeFullBytes( state, _bytesScratch ) )                                          // 칸 선언이 곧 바이트다 — 스키마는 핸드셰이크가 확인했다(`HubGame::onRegisterReplicatedTypes`)
                (void)_session.getServer().setOwnerState( pawn._connectionID, *pawn._lastInputTick, _bytesScratch ); // 상태는 상한(작은 고정 크기) 안이다
        }
    }

    void ShooterNetPawnComponent::syncServerPawnList( GameObjectManager& manager )
    {
        for ( size_t seatIndex = 0; seatIndex < _listServerPawn.size(); ++seatIndex )
        {
            ServerPawn& pawn = _listServerPawn[seatIndex];
            if ( pawn._bLeft == SW_TRUE )
                finishLeftPlayer( manager, seatIndex );
            if ( pawn._connectionID < 0 || pawn._bBodyRequested == SW_TRUE )
                continue;
            pawn._bBodyRequested = SW_TRUE;
            if ( manager.resolveGameObject( pawn._object ) == nullptr )
                pawn._object = spawnServerBody( manager, seatIndex );
            possessRemote( manager, pawn );
        }
    }

    GameObjectHandle ShooterNetPawnComponent::spawnServerBody( GameObjectManager& manager, size_t seatIndex ) const
    {
        const GameObject&                   owner           = getOwner();
        const PawnComponent*                pSourcePawn     = owner.getComponent<PawnComponent>();
        const ShooterBodyMovementComponent* pSourceMovement = owner.getComponent<ShooterBodyMovementComponent>();
        const ShooterPlayerComponent*       pSourcePlayer   = owner.getComponent<ShooterPlayerComponent>();
        const bool                          bHasSource      = pSourcePawn != nullptr && pSourceMovement != nullptr && pSourcePlayer != nullptr;
        if ( bHasSource == false )
        {
            SW_LOG_ERROR_ID( "ShooterNetPawn.SceneBodyIncomplete", "Shooter net pawn: the scene body has no pawn, movement or player - no further player can be seated" );
            return GameObjectHandle{};
        }
        // 설정은 씬의 플레이어 몸 하나가 원본이다 — 서버의 폰이 클라이언트가 예측하는 몸과 다른 걸음 · 버튼 차례 · 무기를 갖지 않는다(프리팹에 한 벌 더 적지 않는다).
        // 화면 · 소리 · HUD 는 갖지 않는다. 카메라는 눈 자리와 조준만 들고 화면 후보가 아니다.
        GameObject* pObject = manager.createGameObject( hashed_string( "ShooterNetPawn" ) );
        pObject->setAlwaysLoaded( true ); // 존재는 접속이 정한다 — 스트리밍 셀이 내리지 않는다
        pObject->setTransient( true );    // 세이브 · 스냅샷도 싣지 않는다 — 접속마다 다시 세운다
        pObject->addComponent<CameraComponent>()->setRole( CameraRole::Custom );
        PawnComponent* pPawn = pObject->addComponent<PawnComponent>();
        pPawn->setButtonNames( pSourcePawn->getButtonNames() );
        pPawn->setAnalogNames( pSourcePawn->getAnalogNames() );
        ShooterBodyMovementComponent* pMovement = pObject->addComponent<ShooterBodyMovementComponent>();
        pMovement->copyTuning( *pSourceMovement );
        pMovement->teleport( AbsolutePosition{ _listGuestSpawn[seatIndex - 1u] } );
        pMovement->setNetDriven( true );
        (void)pObject->addComponent<FirstPersonCameraComponent>();
        pObject->addComponent<ShooterPlayerComponent>()->copySetup( *pSourcePlayer, _listGuestSpawn[seatIndex - 1u] );
        return pObject->getHandle();
    }

    void ShooterNetPawnComponent::possessRemote( GameObjectManager& manager, ServerPawn& pawn ) const
    {
        GameObject*    pObject = manager.resolveGameObject( pawn._object );
        PawnComponent* pPawn   = pObject != nullptr ? pObject->getComponent<PawnComponent>() : nullptr;
        if ( pPawn == nullptr )
        {
            SW_LOG_ERROR_ID( "ShooterNetPawn.ShooterNetPawnNoPawn", "Shooter net pawn: the server body has no pawn - the client's shots and weapons do not reach it" );
            return;
        }
        if ( findRemoteController( manager, pawn ) != nullptr )
            return; // 앞사람의 조종자를 이어 맡았다(`assignSeats`)
        // 언리얼 서버가 접속마다 PlayerController 를 세우는 자리다 — 씬 데이터가 아니라 네트 역할이 정한다(혼자 하는 게임에는 없다). 씬과 함께 지워진다.
        // 앉은 연결로 세워 폰의 소유 연결(`PawnComponent::findInputConnection`)이 잡힌다.
        RemoteControllerComponent* pRemote = RemoteControllerComponent::spawnForConnection( manager, hashed_string( "ShooterRemoteController" ), pawn._connectionID, *pPawn );
        if ( pRemote == nullptr )
        {
            SW_LOG_ERROR_ID( "ShooterNetPawn.ShooterNetPawnNoRemote", "Shooter net pawn: the remote controller could not be created - the client's shots and weapons do not reach the server body" );
            return;
        }
        pRemote->setNextInputTick( pawn._nextInputTick );
        pawn._remoteController = pRemote->getOwner().getHandle();
    }

    void ShooterNetPawnComponent::finishLeftPlayer( GameObjectManager& manager, size_t seatIndex )
    {
        ServerPawn&             pawn      = _listServerPawn[seatIndex];
        const uint64            accountID = pawn._leftAccountID;
        GameObject*             pObject   = manager.resolveGameObject( pawn._object );
        ShooterPlayerComponent* pPlayer   = pObject != nullptr ? pObject->getComponent<ShooterPlayerComponent>() : nullptr;
        pawn._leftAccountID               = 0;
        pawn._bLeft                       = SW_FALSE;
        pawn._bBodyRequested              = SW_FALSE;
        pawn._listPendingClaim.clear();
        pawn._viewTickByInput.reset();
        pawn._restore.reset();
        if ( pPlayer != nullptr )
            reportMatchScore( pawn, *pPlayer, accountID );
        if ( accountID != 0 )
            ShooterNetPawnComponentInternal::reportPlayerLeft( accountID );
        const IMatchStateStore* const pStore = ShooterNetPawnComponentInternal::findOptionalKit<IMatchStateStore>( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
        if ( pStore != nullptr && accountID != 0 )
            saveMatchState( manager, pStore->findMatchID( static_cast<AccountID>( accountID ) ) ); // 나간 사람을 뺀 상태
        if ( seatIndex != 0 )
        {
            pawn.destroyObjects( manager );
            pawn._remoteController = GameObjectHandle{};
            pawn._object           = GameObjectHandle{};
            _session.getInterest().removeNetObject( makePawnNetObjectID( pawn ) );
        }
        if ( isMatchServer() == false )
            return;
        // 매치 서버의 판은 아무도 남지 않았을 때 다음에 배정받은 사람이 처음부터 잇는다 — 앞사람의 처치 수 · 적을 물려받지 않는다. 남은 사람이 있으면 그 판은 이어지고 빈 몸만 되돌린다.
        ShooterPlayerComponent* const pScenePlayer = getOwner().getComponent<ShooterPlayerComponent>();
        if ( pScenePlayer != nullptr && hasConnectedPlayer() == false )
            pScenePlayer->restartRound();
        else if ( seatIndex == 0 && pPlayer != nullptr )
            pPlayer->resetMatch();
    }

    bool ShooterNetPawnComponent::hasConnectedPlayer() const
    {
        return ContainerUtil::containsIf( _listServerPawn, []( const ServerPawn& pawn )
        { return pawn._connectionID >= 0; } );
    }

    bool ShooterNetPawnComponent::isPlaying( const ServerPawn& pawn ) const
    {
        return pawn._connectionID >= 0 || ( &pawn == _listServerPawn.data() && hasConnectedPlayer() == false );
    }

    const ShooterNetPawnComponent::ServerPawn* ShooterNetPawnComponent::findServerPawn( GameObjectHandle object ) const
    {
        return VectorUtil::findBy<&ServerPawn::_object>( _listServerPawn, object );
    }

    bool ShooterNetPawnComponent::hasController( const GameObject& pawnObject ) const
    {
        const ServerPawn* const pPawn = findServerPawn( pawnObject.getHandle() );
        return pPawn != nullptr && pPawn->_connectionID >= 0;
    }

    void ShooterNetPawnComponent::collectPlayerObjects( vector<GameObjectHandle>& outListObject ) const
    {
        for ( const ServerPawn& pawn : _listServerPawn )
        {
            if ( isPlaying( pawn ) && pawn._object != GameObjectHandle{} )
                outListObject.push_back( pawn._object );
        }
        if ( outListObject.empty() )
            outListObject.push_back( getOwner().getHandle() );
    }

    void ShooterNetPawnComponent::computeFloorSteps( const ShooterGameModeComponent& gameMode, optional<int64> floorTick, vector<ShooterFloorStep>& outListFloor ) const
    {
        outListFloor.clear();
        if ( floorTick.has_value() == false )
            return; // 서버가 아직 바닥 틱을 알려 주지 않았다
        gameMode.computeFloorSteps( computeFloorTime( *floorTick - 1 ), computeFloorTime( *floorTick ), outListFloor );
    }

    optional<int64> ShooterNetPawnComponent::findDisplayFloorTick() const
    {
        return _floorTickOffset.findTick( _tick );
    }

    void ShooterNetPawnComponent::stepMovement( ShooterBodyMovementComponent& movement, const ShooterGameModeComponent& gameMode, int64 fromFloorTick, int64 floorTick, const ControlIntent& intent )
    {
        gameMode.computeFloorSteps( computeFloorTime( fromFloorTick ), computeFloorTime( floorTick ), _listFloorScratch );
        const ShooterMoveState before = movement.getState();
        const ShooterMoveState next   = ShooterNetPawnComponentInternal::simulateTick( movement, gameMode.getBoxes(), _listFloorScratch, before, intent, _net.getTickDeltaTime() );
        ShooterNetPawnComponentInternal::applyStep( movement, before, next, _net.getTickDeltaTime() );
    }

    // ------------------------------------------------------------------------------
    // 클라이언트
    // ------------------------------------------------------------------------------
    void ShooterNetPawnComponent::runClientFrame( GameObjectManager& manager )
    {
        const int32 stepCount                     = _pendingStepCount;
        _pendingStepCount                         = 0;
        ShooterBodyMovementComponent*   pMovement = findMovement();
        const ShooterGameModeComponent* pGameMode = findGameMode();
        const bool                      bHasParts = pMovement != nullptr && pGameMode != nullptr;
        if ( _session.isClient() == false || bHasParts == false )
            return;
        _session.applyGimmicks( manager, kGimmickNetObjectIDBase, HubNetTypeTable::get<ShooterGimmickNetType>() );
        for ( int32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
        {
            stepClient( manager, *pMovement, *pGameMode );
        }
        pMovement->setDisplayOffset( _predictedPawn.getDisplayOffset() );
        syncRemotePawnList( manager );
        // 이번 프레임에 그린 시각이다 — 다음 프레임의 입력은 이 화면을 보고 낸 것이라 발동에 이 값이 실린다.
        ControlSystem* const pControl = ControlSystem::find( manager );
        if ( pControl != nullptr )
            pControl->publishViewTick( _session.getClient().getViewTick() );
    }

    void ShooterNetPawnComponent::stepClient( GameObjectManager& manager, ShooterBodyMovementComponent& movement, const ShooterGameModeComponent& gameMode )
    {
        ++_tick;
        // 예측하는 이 입력 틱의 바닥은 서버가 정해 준 차이만큼 앞의 틱이다(소유자 상태) — 서버가 그 명령을 푸는 바닥과 같고, 보이는 바닥도 그 틱을 따른다.
        const optional<int64> floorTick = findDisplayFloorTick();
        if ( floorTick.has_value() )
            ShooterNetPawnComponentInternal::publishServerTick( findManager(), *floorTick * static_cast<int64>( _stride ) );
        computeFloorSteps( gameMode, floorTick, _listFloorScratch );
        const ControlIntent intent = takeNetIntent( movement );
        // 입력 하나의 상한을 넘는 주장은 다음 입력 틱에 싣는다. 주장의 걸음은 휘두른 입력 틱이다.
        const size_t claimCount = MathUtil::min( _listClaim.size(), static_cast<size_t>( NetClientServerMessage::kMaxClaimsPerIntent ) );
        if ( _session.getClient().sendIntent( _tick, intent, vector_reference<const MeleeHitClaim>( _listClaim.data(), claimCount ) ) == false )
            SW_LOG_WARNING_ID( "ShooterNetPawn.ShooterNetPawnInput", "Shooter net pawn: intent of tick %# was not sent", _tick );
        _sentClaimCount += static_cast<uint32>( claimCount );
        _listClaim.erase( _listClaim.begin(), _listClaim.begin() + static_cast<std::ptrdiff_t>( claimCount ) );
        const ShooterMoveState before  = movement.getState();
        ShooterMoveState       current = ShooterNetPawnComponentInternal::simulateTick( movement, gameMode.getBoxes(), _listFloorScratch, before, intent, _net.getTickDeltaTime() );
        if ( _predictedPawn.record( _tick, intent, current ) == false )
            SW_LOG_WARNING_ID( "ShooterNetPawn.ShooterNetPawnPrediction", "Shooter net pawn: prediction tick %# does not follow %# - not recorded", _tick, _predictedPawn.getLatestTick() );

        // 서버가 새 소유자 상태(그 입력 틱까지 처리한 내 몸)를 보냈으면 예측을 맞춘다.
        const NetOwnerState* pOwner = _session.getClient().findOwnerState();
        ShooterOwnerNetState serverOwner;
        const bool           bNewOwnerState = _predictedPawn.isNewOwnerState( pOwner ) && ReplicatedLayout::readFullBytes( pOwner->_buffer, serverOwner );
        if ( bNewOwnerState )
        {
            _pawnNetObjectID                    = serverOwner._pawnNetObjectID;
            _floorTickOffset                    = serverOwner._floorTickOffset;
            const ShooterMoveState& serverState = serverOwner._move;
            ShooterPlayerComponent* pPlayer     = getOwner().getComponent<ShooterPlayerComponent>();
            if ( pPlayer != nullptr )
                pPlayer->applyServerReport( serverOwner._confirmedHitCount, serverOwner._killCount, serverOwner._health, serverOwner._bOut == SW_TRUE );
            uint32 replayTick = pOwner->_inputTick; // 다시 돌리는 명령은 서버 틱 다음부터 하나씩 차례다
            (void)_predictedPawn.reconcile(
                pOwner->_inputTick, serverState, current, []( const ShooterMoveState& state )
            { return state._position; },
                [&movement, &gameMode, &replayTick, this]( const ShooterMoveState& state, const ControlIntent& tickIntent )
            {
                ++replayTick;
                computeFloorSteps( gameMode, _floorTickOffset.findTick( replayTick ), _listFloorScratch );
                return ShooterNetPawnComponentInternal::simulateTick( movement, gameMode.getBoxes(), _listFloorScratch, state, tickIntent, _net.getTickDeltaTime() );
            },
                [this]( const ShooterMoveState& left, const ShooterMoveState& right )
            { return isClose( left, right ); } );
        }
        ShooterNetPawnComponentInternal::applyStep( movement, before, current, _net.getTickDeltaTime() );
        float3  floorPosition;
        float32 floorYaw   = 0.0f;
        _floor._number     = current._bOnGround == SW_TRUE ? ShooterFloorStep::findNumber( _listFloorScratch, current._position ) : uint8{ 0 };
        const bool bRiding = _floor._number != 0 && floorTick.has_value() && gameMode.tryComputeFloorPose( _floor._number, computeFloorTime( *floorTick ), floorPosition, floorYaw );
        if ( bRiding )
            _floor._localPosition = ShooterFloorStep::toLocal( floorPosition, floorYaw, current._position );
        // 서버와 같은 순서다 — 이동한 자리에서 이 명령의 발동을 예측한다.
        ShooterPlayerComponent* const pPlayer = getOwner().getComponent<ShooterPlayerComponent>();
        if ( pPlayer != nullptr && movement.isSuspended() == false )
            pPlayer->stepNetCommand( manager, intent, StepSeconds{ _net.getTickDeltaTime() }, _tick );
    }

    ShooterBodyMovementComponent* ShooterNetPawnComponent::findMovement() const
    {
        return getOwner().getComponent<ShooterBodyMovementComponent>();
    }

    const PawnComponent* ShooterNetPawnComponent::findPawn() const
    {
        return getOwner().getComponent<PawnComponent>();
    }

    const ShooterPlayerComponent* ShooterNetPawnComponent::findPlayer() const
    {
        return getOwner().getComponent<ShooterPlayerComponent>();
    }

    RemoteControllerComponent* ShooterNetPawnComponent::findRemoteController( const GameObjectManager& manager, const ServerPawn& pawn )
    {
        const GameObject* pObject = manager.resolveGameObject( pawn._remoteController );
        return pObject != nullptr ? pObject->getComponent<RemoteControllerComponent>() : nullptr;
    }

    void ShooterNetPawnComponent::collectPendingTriggers( const ShooterBodyMovementComponent& movement )
    {
        const PawnComponent* pPawn = findPawn();
        if ( pPawn == nullptr || movement.isSuspended() )
            return;
        _predictedPawn.collectTriggers( pPawn->getIntent()._listTrigger );
    }

    ControlIntent ShooterNetPawnComponent::takeNetIntent( const ShooterBodyMovementComponent& movement )
    {
        ControlIntent        intent;
        const PawnComponent* pPawn = findPawn();
        if ( pPawn != nullptr )
        {
            const ShooterPlayerComponent* pPlayer = findPlayer();
            const bool                    bStill  = movement.isSuspended() || ( pPlayer != nullptr && pPlayer->isServerDown() ); // 서버가 쓰러뜨린 몸은 서버에서도 걷지 않는다
            intent                                = bStill ? pPawn->getIntent().makeLookOnly() : pPawn->getIntent();
        }
        _predictedPawn.takeTriggers( intent ); // 사건마다 보던 시각을 들어 늦어도 판정이 같다
        return intent;
    }

    const ShooterGameModeComponent* ShooterNetPawnComponent::findGameMode() const
    {
        const GameObjectManager*      pManager = findManager();
        const ShooterPlayerComponent* pPlayer  = findPlayer();
        return pManager != nullptr && pPlayer != nullptr ? GameModeComponent::resolve<ShooterGameModeComponent>( *pManager, pPlayer->getGameMode() ) : nullptr;
    }

    void ShooterNetPawnComponent::recordBodies( const GameObjectManager& manager )
    {
        _listLagScratch.clear();
        _listNetObjectScratch.clear();
        for ( const ServerPawn& pawn : _listServerPawn )
        {
            const GameObject*                   pObject    = manager.resolveGameObject( pawn._object );
            const ShooterBodyMovementComponent* pMovement  = pObject != nullptr ? pObject->getComponent<ShooterBodyMovementComponent>() : nullptr;
            const ShooterPlayerComponent*       pPlayer    = pObject != nullptr ? pObject->getComponent<ShooterPlayerComponent>() : nullptr;
            const bool                          bConnected = pMovement != nullptr && pPlayer != nullptr && pawn._connectionID >= 0;
            if ( bConnected == false || pPlayer->isAlive() == false )
                continue;
            LagRecord& record   = _listLagScratch.emplace_back();
            record._position    = pMovement->getFeetPosition()._value;
            record._radius      = pMovement->getRadius();
            record._height      = _pawnHitHeight;
            record._netObjectID = makePawnNetObjectID( pawn );
            // 바닥 위의 몸은 바닥 기준으로 기억한다 — 쏜 사람은 그 몸을 자기 시각의 바닥 위에서 봤다.
            const ShooterGameModeComponent* pArena = findGameMode();
            float3                          floorPosition;
            float32                         floorYaw = 0.0f;
            if ( pArena != nullptr )
                computeFloorSteps( *pArena, pawn._floorTick, _listFloorScratch );
            const uint8 floorNumber = pArena != nullptr && pMovement->isOnGround() ? ShooterFloorStep::findNumber( _listFloorScratch, record._position ) : uint8{ 0 };
            if ( floorNumber != 0 && pArena->tryComputeFloorPose( floorNumber, computeFloorTime( pawn._floorTick ), floorPosition, floorYaw ) )
            {
                record._position    = ShooterFloorStep::toLocal( floorPosition, floorYaw, record._position );
                record._frameNumber = floorNumber;
            }
            record._teleportCount = pMovement->getTeleportCount();
        }
        const ShooterGameModeComponent* pGameMode = findGameMode();
        if ( pGameMode != nullptr )
        {
            for ( const ShooterGameModeComponent::EnemyView& listed : pGameMode->getEnemyViews() )
            {
                // 감독의 목록은 이번 프레임 앞의 자리다 — 누가 있는지만 쓰고 자리 · 자세는 물리가 끝난 지금 읽는다. 복제 상태와 되감기 기록이 같은 한 시점이다.
                const ShooterEnemyComponent* pEnemy = ShooterEnemyComponent::findOn( manager, listed._object );
                if ( pEnemy == nullptr || pEnemy->isAlive() == false )
                    continue; // 이 프레임의 앞 걸음에서 쓰러졌다
                const GameObject&                   enemyObject = pEnemy->getOwner();
                ShooterGameModeComponent::EnemyView view        = listed;
                view._position                                  = pEnemy->getPosition();
                view._yaw                                       = pEnemy->getYaw();
                view._phase                                     = pEnemy->getPhase();
                const ShooterBodyMovementComponent* pEnemyBody  = enemyObject.getComponent<ShooterBodyMovementComponent>();
                view._teleportCount                             = pEnemyBody != nullptr ? pEnemyBody->getTeleportCount() : uint8{ 0 };
                LagRecord& record                               = _listLagScratch.emplace_back();
                record._position                                = view._position._value;
                record._radius                                  = view._radius;
                record._height                                  = view._height;
                record._netObjectID                             = view._netObjectID;
                record._teleportCount                           = view._teleportCount;
                collectBodyPoses( manager, enemyObject, record._listBody );
                if ( ShooterNetPawnComponentInternal::writeEnemy( view, pEnemy->getHealthReading(), _bytesScratch ) )
                {
                    _session.getServer().setNetObject( view._netObjectID, HubNetTypeTable::get<ShooterEnemyNetType>(), _bytesScratch );
                }
                else
                {
                    SW_LOG_ERROR_ID( "ShooterNetPawn.EnemyOutOfRange", "Enemy %# is outside the replicated range (%#, %#, %#) - not replicated this tick", view._netObjectID,
                                     view._position._value._x, view._position._value._y, view._position._value._z );
                }
                _session.getInterest().setNetObjectPosition( view._netObjectID, view._position );
                _listNetObjectScratch.push_back( view._netObjectID );
            }
        }
        _lagHistory.record( _tick, _listLagScratch );
        VectorUtil::sort( _listNetObjectScratch );
        for ( const uint32 netObjectID : _listEnemyNetObjectID )
        {
            if ( std::binary_search( _listNetObjectScratch.begin(), _listNetObjectScratch.end(), netObjectID ) == false )
                _session.getInterest().removeNetObject( netObjectID );
        }
        _listEnemyNetObjectID.swap( _listNetObjectScratch );
    }

    void ShooterNetPawnComponent::queueMeleeClaim( uint32 enemyNetObjectID, uint32 commandTick )
    {
        MeleeHitClaim& claim = _listClaim.emplace_back();
        claim._step          = commandTick;
        claim._targetID      = enemyNetObjectID;
    }

    void ShooterNetPawnComponent::reportMatchScore( ServerPawn& pawn, const ShooterPlayerComponent& player, uint64 accountID )
    {
        const MinigameSubsystem* const  pFlow      = GameInstanceSubsystem::findSubsystem<MinigameSubsystem>();
        const MinigameDef* const        pActive    = pFlow != nullptr ? pFlow->findActiveDefinition() : nullptr;
        GameObjectManager* const        pManager   = getOwner().getMutableManager();
        ShooterGameModeComponent* const pGameMode  = pManager != nullptr ? player.findMutableGameMode<ShooterGameModeComponent>( *pManager ) : nullptr;
        const bool                      bMatchRun  = pFlow != nullptr && pGameMode != nullptr && isMatchServer();
        const bool                      bCanReport = accountID != 0 && pawn._bScoreReported != SW_TRUE;
        if ( bMatchRun == false || bCanReport == false )
            return;                                             // 매치 서버가 아니거나(개발 접속 포함) 이 사람의 판을 이미 냈다
        pGameMode->setResultKillCount( player.getKillCount() ); // 결과는 사람마다다 — 어떤 값이 점수인지는 미니게임 데이터가 고른다
        const optional<int64> score = pFlow->findMatchScore();
        if ( score.has_value() == false )
            return;
        pawn._bScoreReported       = SW_TRUE;
        _matchSave._bSaveRequested = SW_TRUE; // 재시작해도 점수를 다시 내지 않게 바로 남긴다
        if ( _bCustomRoom == SW_TRUE )
        {
            // 방장이 고른 설정(난이도)은 점수를 쉽게 만들 수 있다 — 사용자 설정 방은 순위에 들지 않는다.
            SW_LOG_INFO_ID( "Shooter.MatchScoreUnranked", "[Shooter] match score of account %# is not ranked - the room changed the rules", accountID );
            return;
        }
        ILeaderboardScoreSink* const pSender = ShooterNetPawnComponentInternal::findOptionalKit<ILeaderboardScoreSink>( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
        if ( pSender == nullptr )
        {
            SW_LOG_ERROR_ID( "Shooter.MatchScoreNoLeaderboard", "[Shooter] the match score %# for the board '%#' is lost - the server config lists no leaderboard kit", *score, pActive->_matchBoard.c_str() );
            return;
        }
        const UnixMilliseconds now = DeterministicRunUtil::nowUnixMilliseconds();
        // 보드는 한 판의 가장 좋은 점수, 같은 이름의 통계는 모든 판의 합이다 — 업적과 채널 입장 조건(`_requiredStat`)이 통계를 읽는다.
        if ( *score > 0 && pSender->addStat( pActive->_matchBoard, static_cast<AccountID>( accountID ), *score, NetIdempotencyKey::create(), now ) != LeaderboardResult::Ok )
            SW_LOG_ERROR_ID( "Shooter.MatchStatRefused", "[Shooter] 계정 %# 의 누적 통계 '%#' 를 키트가 받지 않았다", accountID, pActive->_matchBoard.c_str() );
        const LeaderboardResult result = pSender->submitScore( pActive->_matchBoard, static_cast<AccountID>( accountID ), *score, NetIdempotencyKey::create(), now );
        if ( result == LeaderboardResult::Ok )
            SW_LOG_INFO_ID( "Shooter.MatchScoreReported", "[Shooter] match score of account %# reported: %# = %#", accountID, pActive->_matchBoard.c_str(), *score );
        else
            SW_LOG_ERROR_ID( "Shooter.MatchScoreRefused", "[Shooter] the match score %# for the board '%#' was refused (result %#)", *score, pActive->_matchBoard.c_str(), static_cast<int32>( result ) );
    }

    void ShooterNetPawnComponent::reportMatchScore( const GameObject& pawnObject )
    {
        ServerPawn* const             pPawn      = VectorUtil::findBy<&ServerPawn::_object>( _listServerPawn, pawnObject.getHandle() );
        const ShooterPlayerComponent* pPlayer    = pawnObject.getComponent<ShooterPlayerComponent>();
        const bool                    bBothFound = pPawn != nullptr && pPlayer != nullptr;
        if ( _session.isServer() && bBothFound )
            reportMatchScore( *pPawn, *pPlayer, pPawn->_accountID );
    }

    bool ShooterNetPawnComponent::isMatchServer() const
    {
        const MinigameSubsystem* const pFlow = GameInstanceSubsystem::findSubsystem<MinigameSubsystem>();
        return _session.isServer() && pFlow != nullptr && pFlow->findMatchScore().has_value();
    }

    bool ShooterNetPawnComponent::isPlayerDamageAllowed( const GameObject& attacker, const GameObject& victim ) const
    {
        if ( isMatchServer() )
            return true; // 매치 인스턴스의 사람끼리 피해는 모드 규칙이 정한다(채널은 상시 구역의 규칙이다)
        const IChannelRules* const pRules = ShooterNetPawnComponentInternal::findOptionalKit<IChannelRules>( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
        if ( pRules == nullptr )
            return true; // 디렉터리 키트 없는 서버(개발 접속 · 한 프로세스 재생)는 채널이 없다
        const ServerPawn* const pAttacker  = VectorUtil::findBy<&ServerPawn::_object>( _listServerPawn, attacker.getHandle() );
        const ServerPawn* const pVictim    = VectorUtil::findBy<&ServerPawn::_object>( _listServerPawn, victim.getHandle() );
        const bool              bBothFound = pAttacker != nullptr && pVictim != nullptr;
        return bBothFound && pRules->isPlayerKillAllowed( static_cast<AccountID>( pAttacker->_accountID ), static_cast<AccountID>( pVictim->_accountID ) );
    }

    void ShooterNetPawnComponent::reportSeatCapacity()
    {
        IMatchBackfillSink* const pSender = ShooterNetPawnComponentInternal::findOptionalKit<IMatchBackfillSink>( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
        if ( pSender != nullptr )
            pSender->setPlayerCapacity( static_cast<int32>( _listServerPawn.size() ) ); // 관전 · 공동 조종이 없다 — 자리 수가 정원이다
    }

    void ShooterNetPawnComponent::openSessionKick( INetPeers& peers, NetMessageRouter& router )
    {
        const GameSettings* const pSettings = GameInstanceSubsystem::findSubsystem<GameSettings>();
        if ( pSettings == nullptr || _sessionKick.open( peers, router, pSettings->_minSessionKickVote, pSettings->_maxSessionKickBan ) == false )
            return;
        _sessionKick.setOwnerCheck( SW_DELEGATE_METHOD( Delegate<bool( AccountID, AccountID )>, &ShooterNetPawnComponent::isSessionOwner, this ) );
    }

    bool ShooterNetPawnComponent::isSessionOwner( AccountID callerID, AccountID targetID ) const
    {
        const IMatchBackfillSink* const pSink = ShooterNetPawnComponentInternal::findOptionalKit<IMatchBackfillSink>( GameInstanceSubsystem::findSubsystem<IServerKitLocator>() );
        return pSink != nullptr && pSink->isMatchOwner( callerID, targetID );
    }

    void ShooterNetPawnComponent::resolveClaims( GameObjectManager& manager, ServerPawn& pawn )
    {
        if ( pawn._listPendingClaim.empty() )
            return;
        GameObject*                     pObject   = manager.resolveGameObject( pawn._object );
        ShooterPlayerComponent*         pPlayer   = pObject != nullptr ? pObject->getComponent<ShooterPlayerComponent>() : nullptr;
        const MeleeSweepHistory*        pHistory  = MeleeSweepHistory::find( manager );
        const ShooterGameModeComponent* pGameMode = findGameMode();
        const bool                      bHasParts = pHistory != nullptr && pPlayer != nullptr && pGameMode != nullptr;
        if ( bHasParts == false )
        {
            pawn._listPendingClaim.clear();
            return;
        }
        size_t keptCount = 0;
        for ( const MeleeHitClaim& claim : pawn._listPendingClaim )
        {
            // 그 걸음 안팎의 입력을 모두 처리해야 스윕이 다 적힌다 — 입력이 몰려 와도 걸음 번호로 맞춘다.
            if ( pawn._nextInputTick <= claim._step + MeleeSweepHistory::kClaimSlackSteps )
            {
                pawn._listPendingClaim[keptCount++] = claim;
                continue;
            }
            const uint32                 netObjectID = static_cast<uint32>( claim._targetID );
            LagRecord                    past;
            const ShooterEnemyComponent* pEnemy    = ShooterEnemyComponent::findOn( manager, pGameMode->findEnemyObject( netObjectID ) );
            vector<GameObjectHandle>&    listHit   = pPlayer->getMeleeHitTargets();
            const float64*               pViewTick = pawn._viewTickByInput.find( claim._step );
            // 쓰러진 표적은 이 휘두름의 서버 스윕이 맞힌 것만 인정한다 — 스윕이 먼저 쓰러뜨린 것이 주장의 맞음이다. 남의 탄에 쓰러진 것은 아니다.
            const bool bClaimable = pEnemy != nullptr && ( pEnemy->isAlive() || VectorUtil::contains( listHit, pEnemy->getOwner().getHandle() ) );
            const bool bCanSample = bClaimable && pViewTick != nullptr;
            if ( bCanSample == false || _lagHistory.trySampleAt( *pViewTick, netObjectID, past ) == false )
            {
                ++_rejectedClaimCount; // 표적이 그 사이 쓰러졌거나 지어낸 번호 · 걸음이다
                continue;
            }
            // 장부는 표적을 구로 본다 — 몸 가운데에 몸 전체를 덮는 구다(근접은 뼈마다 가르지 않는다).
            const float3  center         = manager.getWorldOrigin().toLocal( past._position + float3{ 0.0f, past._height * 0.5f, 0.0f } ); // 장부의 칼날은 씬 자리다
            const float32 radius         = MathUtil::max( past._radius, past._height * 0.5f );
            const size_t  hitCountBefore = listHit.size();
            if ( pHistory->claimHit( *pObject, pEnemy->getOwner(), claim, center, radius, listHit ) != MeleeClaimResult::Confirmed )
            {
                ++_rejectedClaimCount;
                continue;
            }
            ++_confirmedClaimCount;
            if ( listHit.size() > hitCountBefore )
                pPlayer->recordMeleeHit(); // 서버 스윕이 먼저 맞히지 못한 것만 — 창 하나에 한 번이다
        }
        pawn._listPendingClaim.resize( keptCount );
    }

    void ShooterNetPawnComponent::collectReplicatedEnemies( vector<ShooterReplicatedEnemy>& outListEnemy ) const
    {
        vector<uint32> listNetObject;
        _session.getClient().collectVisibleNetObjects( listNetObject );
        for ( const uint32 netObjectID : listNetObject )
        {
            const optional<ReplicationClient::NetStateSample<ShooterEnemyNetState>> sample = _session.getClient().sampleState<ShooterEnemyNetState>( netObjectID, HubNetTypeTable::get<ShooterEnemyNetType>() );
            if ( sample.has_value() == false )
                continue;
            const ShooterEnemyNetState& from  = sample->_from;
            const ShooterEnemyNetState& to    = sample->_to;
            ShooterReplicatedEnemy&     enemy = outListEnemy.emplace_back();
            enemy._netObjectID                = netObjectID;
            enemy._position                   = AbsolutePosition{ sample->_ratio.interpolate( from._position, to._position ) };
            enemy._velocity                   = sample->_ratio.computeVelocity( from._position, to._position, _net._netTickInterval );
            enemy._yaw                        = sample->_ratio.interpolateAngle( from._yaw, to._yaw );
            enemy._phase                      = static_cast<ShooterEnemyPhase>( sample->_ratio.choose( from._phase, to._phase ) );
            enemy._typeIndex                  = sample->_ratio.choose( from._typeIndex, to._typeIndex );
            enemy._appearanceSeed             = sample->_ratio.choose( from._appearanceSeed, to._appearanceSeed );
            enemy._health                     = sample->_ratio.choose( from._health, to._health );
            enemy._maxHealth                  = sample->_ratio.choose( from._maxHealth, to._maxHealth );
        }
    }

    struct ShooterNetPawnComponent::RemotePawnSample
    {
        ShooterAvatarPose _pose{};
        float3            _floorLocalPosition{}; ///< 디딘 바닥 기준 발(바닥 밖이면 0)
        uint8             _weaponIndex{ 0 };
        uint8             _floorNumber{ 0 }; ///< 디딘 바닥(0 이면 없다)
    };

    bool ShooterNetPawnComponent::trySampleRemotePawn( uint32 netObjectID, RemotePawnSample& outSample ) const
    {
        const ShooterPlayerComponent* const pSelf = findPlayer();
        // 내 몸을 알기 전에는 남을 가리지 못한다.
        const bool                                                             bRemote = pSelf != nullptr && _session.isClient() && _pawnNetObjectID != 0 && netObjectID != _pawnNetObjectID;
        const optional<ReplicationClient::NetStateSample<ShooterPawnNetState>> sample  = bRemote ? _session.getClient().sampleState<ShooterPawnNetState>( netObjectID, HubNetTypeTable::get<ShooterPawnNetType>() ) : nullopt;
        if ( sample.has_value() == false )
            return false;
        const ShooterPawnNetState& from  = sample->_from;
        const ShooterPawnNetState& to    = sample->_to;
        NetSampleRatio             ratio = sample->_ratio;
        ratio.breakAt( from._floorNumber, to._floorNumber ); // 바닥을 옮겨 탄 두 자리는 기준이 다르다
        RemotePawnSample   result;
        ShooterAvatarPose& pose = result._pose;
        result._weaponIndex     = ratio.choose( from._weaponIndex, to._weaponIndex );
        pose._feet              = AbsolutePosition{ ratio.interpolate( from._position, to._position ) };
        pose._yaw               = ratio.interpolateAngle( from._yaw, to._yaw );
        pose._bAlive            = ratio.choose( from._bAlive, to._bAlive );
        pose._bOnGround         = ratio.choose( from._bOnGround, to._bOnGround );
        pose._hitReactionCount  = ratio.choose( from._hitReactionCount, to._hitReactionCount );
        const float3 velocity   = ratio.computeVelocity( from._position, to._position, _net._netTickInterval );
        pose._velocity          = float3{ velocity._x, 0.0f, velocity._z };
        // shortcut: 남의 부착물은 복제하지 않아 두 손 여부 · 반동 크기를 이 화면의 같은 슬롯 총 정의로 읽는다, 부착물을 복제하게 되면 그 총의 정의로 바꾼다.
        pose._bTwoHanded    = pSelf->getWeapon( result._weaponIndex ).getDef()._bTwoHanded;
        pose._timeSinceShot = ratio.interpolateElapsed( from._timeSinceShot, to._timeSinceShot, _net._netTickInterval );
        pose._gunKick       = pSelf->computeWeaponKick( result._weaponIndex, pose._timeSinceShot );
        // 바닥 위의 남은 이 화면의 바닥에 얹는다 — 바닥은 예측 시각에 그려진다.
        result._floorNumber = ratio.choose( from._floorNumber, to._floorNumber );
        if ( result._floorNumber != 0 )
        {
            const optional<int64>           floorTick = findDisplayFloorTick();
            const ShooterGameModeComponent* pArena    = findGameMode();
            float3                          floorPosition;
            float32                         floorYaw = 0.0f;
            const bool                      bPosed   = pArena != nullptr && floorTick.has_value() && pArena->tryComputeFloorPose( result._floorNumber, computeFloorTime( *floorTick ), floorPosition, floorYaw );
            if ( bPosed == false )
                return false;
            pose._feet                 = AbsolutePosition{ ShooterFloorStep::toAbsolute( floorPosition, floorYaw, pose._feet._value ) };
            pose._yaw                  = MathUtil::wrapAngle( pose._yaw + floorYaw );
            result._floorLocalPosition = ShooterFloorStep::toLocal( floorPosition, floorYaw, pose._feet._value );
        }
        outSample = result;
        return true;
    }

    bool ShooterNetPawnComponent::tryComputeRemotePose( uint32 netObjectID, ShooterAvatarPose& outPose ) const
    {
        RemotePawnSample sample;
        if ( trySampleRemotePawn( netObjectID, sample ) == false )
            return false;
        outPose = sample._pose;
        return true;
    }

    void ShooterNetPawnComponent::syncRemotePawnList( GameObjectManager& manager )
    {
        const ShooterPlayerComponent* pSelf = findPlayer();
        if ( _session.isClient() == false || pSelf == nullptr )
            return;
        _listNetObjectScratch.clear();
        if ( _pawnNetObjectID != 0 ) // 내 몸을 알기 전에는 남을 가리지 못한다
            _session.getClient().collectVisibleNetObjects( _listNetObjectScratch );
        _remotePawnTable.retainVisible( _listNetObjectScratch, [&manager]( const RemotePawn& remote )
        { ShooterPlayerComponent::destroyBodyObject( manager, remote._object ); } );
        for ( const uint32 netObjectID : _listNetObjectScratch )
        {
            RemotePawnSample sample;
            if ( trySampleRemotePawn( netObjectID, sample ) == false )
                continue; // 몸이 아니거나, 이 씬에 없는 바닥이거나 아직 바닥 틱을 모른다 — 이번 프레임은 표를 고치지 않는다(몸은 복제 id 가 있는 동안 남는다)
            RemotePawn* const pRemote      = &_remotePawnTable.getOrCreate( netObjectID, [pSelf, &manager]( RemotePawn& added )
            {
                added._object = pSelf->spawnBodyObject( manager, "RemotePlayerBody" );
                if ( GameObject* const pBody = manager.resolveGameObject( added._object ) )
                    pBody->setTransient( true ); // 받은 복제에서 다시 세운다
                added._bArmed = SW_FALSE;
            } );
            pRemote->_position             = sample._pose._feet;
            pRemote->_floor._number        = sample._floorNumber;
            pRemote->_floor._localPosition = sample._floorLocalPosition;

            GameObject*           pObject = manager.resolveGameObject( pRemote->_object );
            ShooterViewComponent* pAvatar = pObject != nullptr ? pObject->getComponent<ShooterViewComponent>() : nullptr;
            const bool            bNew    = pAvatar != nullptr && pRemote->_bArmed == SW_FALSE;
            if ( bNew )
            {
                // 자세는 몸이 제 틱에서 읽는다 — 여기서는 원천을 한 번 잇고, 첫 틱(다음 프레임)이 오기 전의 이 프레임만 발 자리에 둔다.
                pAvatar->setRemoteSource( getOwner(), netObjectID );
                pAvatar->placeAtFeet( sample._pose._feet );
            }
            const bool bWeaponChanged = pAvatar != nullptr && ( bNew || pRemote->_weaponIndex != sample._weaponIndex );
            if ( bWeaponChanged )
                pAvatar->setWeaponItem( pSelf->getWeaponItem( sample._weaponIndex ) );
            pRemote->_weaponIndex = sample._weaponIndex;
            pRemote->_bArmed      = SW_TRUE;
        }
    }

    void ShooterNetPawnComponent::clearRemotePawnList( GameObjectManager& manager )
    {
        _remotePawnTable.clear( [&manager]( const RemotePawn& remote )
        { ShooterPlayerComponent::destroyBodyObject( manager, remote._object ); } );
        _pawnNetObjectID = 0;
    }

    optional<AbsolutePosition> ShooterNetPawnComponent::findNearestRemotePawn( const AbsolutePosition& from ) const
    {
        optional<AbsolutePosition> nearest;
        for ( const RemotePawn& remote : _remotePawnTable.getEntries() )
        {
            if ( nearest.has_value() == false || float3::getDistance( remote._position._value, from._value ) < float3::getDistance( nearest->_value, from._value ) )
                nearest = remote._position;
        }
        return nearest;
    }

    void ShooterNetPawnComponent::collectBodyPoses( const GameObjectManager& manager, const GameObject& object, vector<RigidTransform>& outListBody )
    {
        outListBody.clear();
        const RagdollComponent* pRagdoll = object.getComponent<RagdollComponent>();
        const IPhysicsScene3D*  pScene   = manager.getSubsystem<ScenePhysicsSubsystem>().findScene3D();
        if ( pRagdoll == nullptr || pScene == nullptr )
            return;
        for ( const PhysicsBodyHandle body : pRagdoll->getRagdoll()._listBody )
        {
            RigidTransform& pose = outListBody.emplace_back();
            if ( pScene->tryGetBodyTransform( body, pose._position, pose._rotation ) == false )
            {
                outListBody.clear();
                return; // 바디가 막 사라졌다 — 일부만으로 판정하지 않는다
            }
            pose._position = manager.getWorldOrigin().toAbsolute( pose._position );
        }
    }

    bool ShooterNetPawnComponent::raycastRewoundBodies( const GameObjectManager& manager, const GameObject& object, const LagRecord& past, const Ray& ray, float32 maxDistance, PhysicsLayerMask layerMask,
                                                        vector<PhysicsCastHit3D>& inoutListCastScratch, CharacterHitResult& outHit )
    {
        const RagdollComponent* pRagdoll = object.getComponent<RagdollComponent>();
        const IPhysicsScene3D*  pScene   = manager.getSubsystem<ScenePhysicsSubsystem>().findScene3D();
        vector<RigidTransform>  listNow;
        collectBodyPoses( manager, object, listNow );
        // 바디 수가 다르면 그 사이 바디가 다시 만들어졌다 — 짝이 없어 과거 자세로 물을 수 없다.
        const bool bHasBody       = pRagdoll != nullptr && pScene != nullptr;
        const bool bBodyCountSame = listNow.empty() == false && listNow.size() == past._listBody.size();
        if ( bHasBody == false || bBodyCountSame == false )
            return false;
        const WorldOrigin& origin      = manager.getWorldOrigin();
        Ray                absoluteRay = ray;
        absoluteRay._origin            = origin.toAbsolute( ray._origin );
        const PhysicsQueryFilter filter{ layerMask };
        bool                     bHit = false;
        for ( size_t bodyIndex = 0; bodyIndex < listNow.size(); ++bodyIndex )
        {
            // 과거 자세의 바디를 쏜 광선을 지금 자세의 바디로 옮겨 실제 셰이프에 묻는다. 다른 바디에 먼저 닿아도 이 바디만 본다.
            const Ray               moved = absoluteRay.moveWithBody( past._listBody[bodyIndex], listNow[bodyIndex] );
            const PhysicsBodyHandle body  = pRagdoll->getRagdoll()._listBody[bodyIndex];
            inoutListCastScratch.clear();
            (void)pScene->raycastAll( origin.toLocal( moved._origin ), moved._direction, maxDistance, filter, inoutListCastScratch );
            for ( const PhysicsCastHit3D& hit : inoutListCastScratch )
            {
                const bool bFarther = bHit && hit._distance >= outHit._distance;
                if ( hit._body != body || bFarther )
                    continue;
                bHit             = true;
                outHit._pObject  = &object;
                outHit._body     = body;
                outHit._point    = ray.getPoint( hit._distance ); // 맞은 자리는 쏜 사람이 본 자리다
                outHit._normal   = ray._direction * -1.0f;
                outHit._material = hit._material;
                outHit._distance = hit._distance;
                outHit._bIs2D    = false;
            }
        }
        return bHit;
    }

    bool ShooterNetPawnComponent::raycastRewound( const GameObjectManager& manager, const GameObject& shooter, const Ray& ray, float32 maxDistance, PhysicsLayerMask layerMask, uint64 ignoreObjectID, ControlViewTick viewTick,
                                                  CharacterHitResult& outHit )
    {
        if ( findServerPawn( shooter.getHandle() ) == nullptr || findGameMode() == nullptr )
            return false; // 자리가 없는 몸은 쏘지 않는다
        ++_rewoundShotCount;
        _lastRewindTicks = computeRewindTicks( viewTick );
        const bool bHit  = traceRewound( manager, shooter, ray, maxDistance, layerMask, ignoreObjectID, _lastRewindTicks, outHit );
        _rewoundHitCount += bHit ? 1u : 0u;
        return bHit;
    }

    float64 ShooterNetPawnComponent::computeRewindTicks( ControlViewTick viewTick ) const
    {
        const float64 presentTick = static_cast<float64>( _tick );
        return presentTick - viewTick.getServerTick( presentTick );
    }

    bool ShooterNetPawnComponent::traceRewound( const GameObjectManager& manager, const GameObject& shooter, const Ray& ray, float32 maxDistance, PhysicsLayerMask layerMask, uint64 ignoreObjectID, float64 rewindTicks,
                                                CharacterHitResult& outHit )
    {
        const ServerPawn* const         pShooter  = findServerPawn( shooter.getHandle() );
        const ShooterGameModeComponent* pGameMode = findGameMode();
        if ( pShooter == nullptr || pGameMode == nullptr )
            return false;
        const float64 seenTick    = static_cast<float64>( _tick ) - rewindTicks;
        Ray           absoluteRay = ray;
        absoluteRay._origin       = manager.getWorldOrigin().toAbsolute( ray._origin );
        vector<LagRecord> listPast;
        collectRewoundBodies( *pShooter, seenTick, listPast );
        bool bHit = false;
        for ( const LagRecord& past : listPast )
        {
            CharacterHitResult hit;
            if ( past._netObjectID < kEnemyNetObjectIDBase )
            {
                // 다른 플레이어다 — 되감은 캡슐이 곧 맞음 상자다(몸 프리팹에 히트박스가 없다).
                const size_t seatIndex = past._netObjectID - kPawnNetObjectID;
                if ( seatIndex >= _listServerPawn.size() || LagCompensationHistory::intersectBody( past, absoluteRay, hit._distance ) == false )
                    continue;
                hit._pObject = manager.resolveGameObject( _listServerPawn[seatIndex]._object );
                hit._point   = ray.getPoint( hit._distance );
                hit._normal  = ray._direction * -1.0f;
            }
            else
            {
                const ShooterGameModeComponent::EnemyView* pView   = VectorUtil::findBy<&ShooterGameModeComponent::EnemyView::_netObjectID>( pGameMode->getEnemyViews(), past._netObjectID );
                const GameObject*                          pObject = pView != nullptr ? manager.resolveGameObject( pView->_object ) : nullptr;
                const bool                                 bMissed = pObject == nullptr || past.mayIntersect( absoluteRay, maxDistance ) == false ||
                                                                     raycastRewoundBodies( manager, *pObject, past, ray, maxDistance, layerMask, _listRewindCastScratch, hit ) == false;
                if ( bMissed )
                    continue;
            }
            const bool bFarther = hit._pObject == nullptr || hit._pObject->getObjectID() == ignoreObjectID || hit._distance > maxDistance || ( bHit && hit._distance >= outHit._distance );
            if ( bFarther )
                continue;
            outHit = hit;
            bHit   = true;
        }
        return bHit;
    }

    void ShooterNetPawnComponent::collectRewoundBodies( const ServerPawn& shooter, float64 seenTick, vector<LagRecord>& outListRecord ) const
    {
        _lagHistory.collectAt( seenTick, makePawnNetObjectID( shooter ), outListRecord );
        const ShooterGameModeComponent* pGameMode = findGameMode();
        const float64                   seconds   = computeFloorTime( shooter._floorTick );
        VectorUtil::removeIf( outListRecord, [pGameMode, seconds]( LagRecord& record )
        {
            if ( record._frameNumber == 0 )
                return false;
            float3  floorPosition;
            float32 floorYaw = 0.0f;
            if ( pGameMode == nullptr || pGameMode->tryComputeFloorPose( static_cast<uint8>( record._frameNumber ), seconds, floorPosition, floorYaw ) == false )
                return true; // 그 바닥은 사라졌다 — 쏜 사람의 화면에도 없다
            record._position    = ShooterFloorStep::toAbsolute( floorPosition, floorYaw, record._position );
            record._frameNumber = 0;
            return false;
        } );
    }

    void ShooterNetPawnComponent::collectRewoundMelee( const GameObjectManager& manager, const GameObject& shooter, const vector<float3>& listPrevious, const vector<float3>& listCurrent, float32 radius,
                                                       ControlViewTick viewTick, vector<GameObjectHandle>& outListTarget ) const
    {
        const ServerPawn* const pShooter = findServerPawn( shooter.getHandle() );
        if ( pShooter == nullptr || listCurrent.empty() )
            return;
        const WorldOrigin& origin = manager.getWorldOrigin(); // 기록은 절대, 칼날은 씬 자리다
        vector<uint32>     listTouched;
        vector<LagRecord>  listPast;
        collectRewoundBodies( *pShooter, viewTick.getServerTick( static_cast<float64>( _tick ) ), listPast );
        if ( listPrevious.size() == listCurrent.size() )
        {
            for ( size_t pointIndex = 0; pointIndex < listCurrent.size(); ++pointIndex )
            {
                LagCompensationHistory::collectTouched( listPast, origin.toAbsolute( listPrevious[pointIndex] ), origin.toAbsolute( listCurrent[pointIndex] ), radius, listTouched );
            }
        }
        LagCompensationHistory::collectTouched( listPast, origin.toAbsolute( listCurrent.front() ), origin.toAbsolute( listCurrent.back() ), radius, listTouched );
        for ( const uint32 netObjectID : listTouched )
        {
            if ( netObjectID < kEnemyNetObjectIDBase )
                outListTarget.push_back( _listServerPawn[netObjectID - kPawnNetObjectID]._object );
        }
    }

    bool ShooterNetPawnComponent::isClose( const ShooterMoveState& left, const ShooterMoveState& right ) const
    {
        const float3 delta = left._position - right._position;
        return delta.getLength() <= _net._reconcileTolerance && left._bOnGround == right._bOnGround;
    }
} // namespace sw
