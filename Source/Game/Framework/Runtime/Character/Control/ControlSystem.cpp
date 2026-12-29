#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"
#include "Engine/World/Scene/GameObjectHash.h"

#include "Game/Framework/Runtime/Base/GameFrameworkSceneIterationAccess.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/ICommandable.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Replay/ReplayRecorder.h"
#include "Game/Framework/Runtime/Character/Replay/ReplaySubsystem.h"

#include "Foundation/Reflection/HasStaticType.h"

namespace sw
{
    namespace
    {
        struct ControlSystemInternal
        {
            /** @brief @p pawn 을 쥘 AI 조종자를 세웁니다 — 폰의 프리팹이 있으면 그것(그 안의 AI 조종자), 없으면 기본 AI 조종자 하나. */
            static AIControllerComponent* createAIController( GameObjectManager& manager, const PawnComponent& pawn )
            {
                const string& prefabPath = pawn.getAIControllerPrefab();
                if ( prefabPath.empty() )
                {
                    // 폰 오브젝트 상태에 실린 조종자 상태(파생 몸 기록)는 지역 id 로 짝을 찾는다. `addComponent` 가 이름 · 순번에서 id 를 정해 다시 세워도 같다.
                    GameObject* pObject = manager.createGameObject( hashed_string( "AIController" ) );
                    return pObject != nullptr ? pObject->addComponent<AIControllerComponent>() : nullptr;
                }
                GameObject*            pObject = PrefabCache::spawnInScene( manager, prefabPath, SpawnLifetime::Derived, "AIController" );
                AIControllerComponent* pAI     = pObject != nullptr ? pObject->getComponent<AIControllerComponent>() : nullptr;
                if ( pAI == nullptr )
                {
                    SW_LOG_WARNING_ID( "ControlSystem.PawnAutoPossessPrefab", "Pawn '%#' auto-possess prefab '%#' has no AI controller - the pawn stays unpossessed", pawn.getOwnerName().c_str(),
                                       prefabPath.c_str() );
                    if ( pObject != nullptr )
                        manager.destroyGameObject( pObject ); // 쥘 조종자가 없어 아무도 갖지 않는다
                }
                return pAI;
            }
        };
    } // namespace

    ControlSystem::ControlSystem()
        : _history{}
        , _listAutoPossessPawn{}
        , _listQueuedPossess{}
        , _pInputOverride{ nullptr }
        , _pReplayRecorder{ nullptr }
        , _pPlaybackHistory{ nullptr }
        , _serverTickSource{}
        , _serverTickOffset{ 0 }
        , _viewTick{ ControlViewTick::makePresent() }
        , _listTickObject{}
        , _listPendingCommandByte{}
        , _tickStateHash{ 0 }
        , _tick{ 0 }
        , _tickHolderCount{ 0 }
        , _bRecording{ SW_FALSE }
        , _bMeasureStateHash{ SW_FALSE }
        , _bCommandTrackOpen{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    ControlSystem::~ControlSystem()
    {
        detachReplayRecorder();
    }

    ControlSystem& ControlSystem::getOrCreate( GameObjectManager& manager )
    {
        return manager.getOrCreateFrameSystem<ControlSystem>();
    }

    ControlSystem* ControlSystem::find( const GameObjectManager& manager )
    {
        return manager.findFrameSystem<ControlSystem>();
    }

    void ControlSystem::collectStateObjects( const GameObjectManager& manager, vector<GameObjectHash>& outListObject )
    {
        GameObjectHash::collectObjects( GameFrameworkSceneIterationAccess::getKey(), manager, outListObject );
    }

    uint64 ControlSystem::computeStateHash( const GameObjectManager& manager )
    {
        return GameObjectHash::compute( GameFrameworkSceneIterationAccess::getKey(), manager );
    }

    void ControlSystem::releaseIfUnused( GameObjectManager& manager )
    {
        const ControlSystem* pControl = find( manager );
        if ( pControl != nullptr && pControl->_tickHolderCount == 0 )
            manager.removeFrameSystemIfUnused<ControlSystem, PawnComponent, ControllerComponent>();
    }

    void ControlSystem::holdTick( GameObjectManager& manager )
    {
        ++getOrCreate( manager )._tickHolderCount;
    }

    void ControlSystem::releaseTick( GameObjectManager& manager )
    {
        ControlSystem* pControl = find( manager );
        if ( pControl == nullptr )
            return; // 씬을 비우는 중이다(시스템이 먼저 떨어진다)
        --pControl->_tickHolderCount;
        releaseIfUnused( manager );
    }

    PlayerControllerComponent* ControlSystem::getOrCreatePlayerController( GameObjectManager& manager, uint32 playerIndex )
    {
        for ( PlayerControllerComponent* pPlayer : manager.getComponentRegistry().getAll<PlayerControllerComponent>() )
        {
            if ( pPlayer != nullptr && pPlayer->getPlayerIndex() == playerIndex )
                return pPlayer;
        }
        // 언리얼 GameMode 가 플레이어마다 PlayerController 를 세우는 것과 같다 — 씬에 없으면 만든다.
        GameObject*                pObject = manager.createGameObject( hashed_string( "PlayerController" ) );
        PlayerControllerComponent* pPlayer = pObject != nullptr ? pObject->addComponent<PlayerControllerComponent>() : nullptr;
        if ( pPlayer != nullptr )
            pPlayer->setPlayerIndex( playerIndex );
        return pPlayer;
    }

    bool ControlSystem::isPawnControlledBy( const GameObjectManager& manager, const PawnComponent& pawn, GameObjectHandle controllerObject )
    {
        const GameObject*          pObject     = manager.resolveGameObject( controllerObject );
        const ControllerComponent* pController = pObject != nullptr ? manager.resolveComponent( pawn.getController() ) : nullptr;
        return pController != nullptr && &pController->getOwner() == pObject;
    }

    PawnControllerType ControlSystem::findControllerType( const GameObjectManager& manager, const PawnComponent& pawn )
    {
        const ControllerComponent* pController = manager.resolveComponent( pawn.getController() );
        if ( pController == nullptr )
            return PawnControllerType::None;
        if ( TypeCastUtil::isA<PlayerControllerComponent>( pController ) )
            return PawnControllerType::Player;
        if ( TypeCastUtil::isA<AIControllerComponent>( pController ) )
            return PawnControllerType::AI;
        return PawnControllerType::Other;
    }

    optional<PawnControllerType> ControlSystem::findControllerType( const PawnComponent* pPawn )
    {
        const GameObjectManager* const pManager = pPawn != nullptr ? pPawn->findManager() : nullptr;
        if ( pManager == nullptr )
            return nullopt;
        return findControllerType( *pManager, *pPawn );
    }

    bool ControlSystem::isLocallyControlled( const GameObjectManager& manager, const PawnComponent& pawn )
    {
        const ControllerComponent* pController = manager.resolveComponent( pawn.getController() );
        return pController != nullptr && pawn.getInputPeer() == 0 && TypeCastUtil::isA<PlayerControllerComponent>( pController );
    }

    bool ControlSystem::returnPawnToPlayer( GameObjectManager& manager, PawnComponent& pawn, GameObjectHandle autoPlayObject )
    {
        if ( pawn.isPossessed() && isPawnControlledBy( manager, pawn, autoPlayObject ) == false )
            return false;
        PlayerControllerComponent* pPlayer = getOrCreatePlayerController( manager, 0 );
        if ( pPlayer != nullptr && pPlayer->getPawn() != pawn.getHandle() )
            pPlayer->possess( pawn );
        return true;
    }

    InputSubsystem* ControlSystem::findInputManager() const
    {
        return _pInputOverride != nullptr ? _pInputOverride : GameInstanceSubsystem::findSubsystem<InputSubsystem>();
    }

    InputSubsystem* ControlSystem::findLiveInput( const GameObjectManager& manager )
    {
        // 재생 세계가 틱을 돌 때만 걸리는 기록(`isPlayingBack`)으로는 트는 동안의 호스트 dt 0 프레임을 못 거른다 — 세션이 트는지도 본다.
        if ( ReplaySubsystem::isPlayingInGame() )
            return nullptr;
        const ControlSystem* const pControl = find( manager );
        if ( pControl == nullptr )
            return GameInstanceSubsystem::findSubsystem<InputSubsystem>();
        return pControl->isPlayingBack() ? nullptr : pControl->findInputManager();
    }

    bool ControlSystem::wasLiveActionTriggered( const GameObjectManager& manager, const hashed_string& action )
    {
        const InputSubsystem* const pInput = action.empty() ? nullptr : findLiveInput( manager );
        return pInput != nullptr && GameInputView( pInput->getInputMap(), GameInstanceSubsystem::findSubsystem<IInputCaptureQuery>() ).wasActionTriggered( action );
    }

    void ControlSystem::setRecording( bool bRecording, int32 capacityTicks )
    {
        if ( bRecording && _bRecording == SW_FALSE )
        {
            _history.initialize( capacityTicks );
            _listPendingCommandByte.clear();
            _bCommandTrackOpen = SW_FALSE;
        }
        _bRecording = bRecording ? SW_TRUE : SW_FALSE;
    }

    bool ControlSystem::attachReplayRecorder( ReplayRecorder& recorder )
    {
        if ( recorder.getAttachTick() != _tick )
        {
            SW_LOG_ERROR_ID( "ControlSystem.ReplayRecorderTickMismatch", "Replay recording: the recorder continues at tick %# but the control system stands at tick %# - not attached", recorder.getAttachTick(), _tick );
            return false;
        }
        if ( recorder._pControlSystem != nullptr && recorder._pControlSystem != this )
        {
            SW_LOG_ERROR_ID( "ControlSystem.ReplayRecorderAlreadyAttached", "Replay recording: the recorder is already fed by another control system - not attached" );
            return false;
        }
        detachReplayRecorder();
        _pReplayRecorder         = &recorder;
        recorder._pControlSystem = this;
        setRecording( true );
        return true;
    }

    void ControlSystem::detachReplayRecorder()
    {
        if ( _pReplayRecorder == nullptr )
            return;
        _pReplayRecorder->_attachTick     = _tick; // 덩이는 이 틱부터 이어진다. 다시 붙는 시스템은 이 틱에 서 있어야 한다
        _pReplayRecorder->_pControlSystem = nullptr;
        _pReplayRecorder                  = nullptr;
    }

    void ControlSystem::queuePossess( const TComponentHandle<ControllerComponent>& controller, const TComponentHandle<PawnComponent>& pawn )
    {
        QueuedPossess& queued = _listQueuedPossess.emplace_back();
        queued._controller    = controller;
        queued._pawn          = pawn;
    }

    void ControlSystem::cancelQueuedPossess( const TComponentHandle<ControllerComponent>& releasingController, const TComponentHandle<PawnComponent>& pawn )
    {
        VectorUtil::removeIf( _listQueuedPossess, [&releasingController, &pawn]( const QueuedPossess& queued )
        { return queued._pawn == pawn || ( queued._pawn.isValid() == false && queued._controller == releasingController ); } );
    }

    SceneFrameAccess ControlSystem::getFrameAccess() const
    {
        SceneFrameAccess access{};
        access._writes        = { SceneDataType::ControlIntent, SceneDataType::Navigation, SceneDataType::Structure };
        access._reads         = { SceneDataType::ControlIntent };
        access._readsPrevious = { SceneDataType::Navigation, SceneDataType::Structure, SceneDataType::Transform };
        // 감사(병렬 불안전): 조종자를 만들고(`createGameObject` — 게임 스레드 전용), 입력 · UI 싱글턴을 읽고, 조종자의 `produceIntent`(AI · 게임 코드)를 부른다. 게임 스레드 시스템(`ISceneMainFrameSystem`)이다(병렬 시스템이 Structure 를 쓰면 등록이 거절된다).
        return access;
    }

    void ControlSystem::runMain( GameObjectManager& manager, GameSeconds deltaTime )
    {
        // 틱은 시뮬레이션 시간이다. 게임 시간이 멈춘 프레임(정지 · 시나리오 붙잡기 · 리플레이 재생 중 호스트의 씬 틱, deltaTime 0)에는 빙의도 의도도 손대지 않는다.
        // 여기서 조종자가 의도를 내면 기록 조종자가 트랙을 한 칸 넘기고 AI 가 판단을 돌려, 키를 되돌린 뒤 dt 0 프레임을 지난 재생이 첫 틱부터 기록과 갈렸다.
        // 언리얼도 일시 정지 동안 폰 · AI 컨트롤러를 틱하지 않는다(`bTickEvenWhenPaused` 를 켠 액터만 돈다).
        if ( ( deltaTime > GameSeconds{} ) == false )
        {
            // 세계보다 빠른 시계만 도는 추가 걸음: 조종자는 세계 걸음마다 한 번 판단한다(리플레이는 세계 틱마다 의도 하나를 적는다).
            // 빠른 폰은 누르고 있는 입력을 이어 쓰고 발동은 첫 걸음에만 본다.
            clearRepeatedTriggers( manager );
            return;
        }
        // 리플레이 해시는 기록과 재생 모두 여기서만 잰다(이 틱의 판단 전 상태). 재생 세계는 이 값을 틱 뒤에 읽는다(`IIntentRewindTarget::stepReplayTick`).
        // 언리얼 데모 재생은 패킷을 다시 틀어 해시로 견주지 않는다. 의도 재생은 결정성에 기대므로 갈라짐을 틱마다 같은 자리에서 잡는다.
        const bool bReplayTick = _pReplayRecorder != nullptr;
        if ( bReplayTick || _bMeasureStateHash == SW_TRUE )
        {
            GameObjectHash::collectObjects( GameFrameworkSceneIterationAccess::getKey(), manager, _listTickObject );
            _tickStateHash = GameObjectHash::fold( _listTickObject );
            if ( bReplayTick )
            {
                _pReplayRecorder->recordStateHash( _tickStateHash );
                // 오브젝트 요약은 갈림 진단용이라 배포 기록에 싣지 않는다(오브젝트 78 개면 틱당 약 620 바이트).
                if constexpr ( build::kShipping == false )
                    _pReplayRecorder->recordObjectHashes( _listTickObject );
            }
        }
        applyQueuedPossess( manager );
        autoPossess( manager );

        ControlFrameContext context{};
        context._pInput        = findInputManager();
        context._pInputCapture = GameInstanceSubsystem::findSubsystem<IInputCaptureQuery>();
        context._deltaTime     = deltaTime;
        context._tick          = _tick;
        context._viewTick      = _viewTick;

        // 레지스트리의 창은 등록 · 해제가 일어나면 버려야 한다 — 조종자가 판단 중에 오브젝트를 만들 수 있으므로 자리 번호로 돌며 매번 크기를 다시 본다.
        const ComponentRegistry::View<PawnComponent> pawnView = manager.getComponentRegistry().getAll<PawnComponent>();
        // NOLINTNEXTLINE(modernize-loop-convert): 위 주석대로 자리 번호로 돌며 매번 크기를 다시 본다
        for ( size_t pawnIndex = 0; pawnIndex < pawnView.size(); ++pawnIndex )
        {
            PawnComponent* pPawn = pawnView[pawnIndex];
            if ( pPawn != nullptr && pPawn->isPossessed() == false )
            {
                pPawn->clearMotion();
                pPawn->applyPendingControlRotation();
            }
        }
        const ComponentRegistry::View<ControllerComponent> controllerView = manager.getComponentRegistry().getAll<ControllerComponent>();
        // NOLINTNEXTLINE(modernize-loop-convert): 조종자가 판단 중에 오브젝트를 만들면 창이 바뀐다 — 자리 번호로 돌며 매번 크기를 다시 본다
        for ( size_t controllerIndex = 0; controllerIndex < controllerView.size(); ++controllerIndex )
        {
            ControllerComponent* pController = controllerView[controllerIndex];
            PawnComponent*       pPawn       = pController != nullptr && pController->isActiveInHierarchy() ? pController->findPawn() : nullptr;
            if ( pPawn == nullptr )
                continue;
            // 코드가 정한 시선(요청)이 먼저, 그 뒤에 쌓인 반동(오프셋) — 요청은 그 앞의 오프셋을 이미 버렸다.
            float2 requested{};
            if ( pPawn->consumeControlRotationRequest( requested ) )
                pController->setControlRotation( requested._x, requested._y );
            const float2  offset = pPawn->consumeControlRotationOffset();
            const float32 pitch  = MathUtil::clamp( pController->getControlPitch() + offset._y, -pPawn->getMaxPitch(), pPawn->getMaxPitch() );
            pController->setControlRotation( MathUtil::wrapAngle( pController->getControlYaw() + offset._x ), pitch );
            ControlIntent intent{};
            intent._viewTick = _viewTick;
            pController->produceIntent( context, *pPawn, intent );
            intent._controlYaw   = pController->getControlYaw();
            intent._controlPitch = pController->getControlPitch();
            intent.quantize();
            pPawn->applyIntent( intent );
        }
        if ( _bRecording == SW_TRUE )
            recordIntents( manager );
        if ( bReplayTick )
        {
            _pReplayRecorder->recordFrameDelta( deltaTime );
            if ( _pReplayRecorder->recordIntents( _history ) == false )
                SW_LOG_ERROR_ID( "ControlSystem.ReplayIntentNotRecorded", "Replay recording: the intents of tick %# could not be written - the replay will not match from this tick", _tick );
        }
        // dt 0 프레임은 첫머리에서 돌아갔으니 틱도 세지 않는다. 물리 · 캐릭터는 멈춰 있는데 틱만 오르면 틱의 함수로 자리를 내는 바닥(`InterpToMovementComponent`)이
        // 혼자 앞서 간다. 언리얼 GameState 의 서버 월드 시각도 일시 정지 동안 흐르지 않는다.
        ++_tick;
    }

    void ControlSystem::clearRepeatedTriggers( GameObjectManager& manager )
    {
        const SceneTimeClocks& clocks = manager.getTimeClocks();
        if ( clocks.isExtraStep() == false )
            return;
        for ( PawnComponent* pPawn : manager.getComponentRegistry().getAll<PawnComponent>() )
        {
            if ( pPawn != nullptr && clocks.isSteppedOut( pPawn->getOwner().getTimeClock() ) == false )
                pPawn->clearTriggers();
        }
    }

    void ControlSystem::applyQueuedPossess( GameObjectManager& manager )
    {
        // NOLINTNEXTLINE(modernize-loop-convert): 빙의 · 놓기가 `queuePossess` 를 다시 부르면 목록이 자란다 — 사본을 꺼내 자리 번호로 돈다
        for ( size_t queuedIndex = 0; queuedIndex < _listQueuedPossess.size(); ++queuedIndex )
        {
            const QueuedPossess  queued      = _listQueuedPossess[queuedIndex];
            ControllerComponent* pController = manager.resolveComponent( queued._controller );
            if ( pController == nullptr )
                continue;
            PawnComponent* pPawn = queued._pawn.isValid() ? manager.resolveComponent( queued._pawn ) : nullptr;
            if ( pPawn != nullptr )
                pController->possess( *pPawn );
            else
                pController->unpossess();
        }
        _listQueuedPossess.clear();
    }

    void ControlSystem::recordIntents( GameObjectManager& manager )
    {
        for ( PawnComponent* pPawn : manager.getComponentRegistry().getAll<PawnComponent>() )
        {
            const GameObject* pOwner = pPawn != nullptr ? &pPawn->getOwner() : nullptr;
            if ( pOwner != nullptr )
                _history.record( _tick, TComponentHandle<PawnComponent>{ pPawn }, pOwner->getName(), pPawn->getIntent() );
        }
        // 명령 트랙은 한 번 열리면 빈 틱도 싣는다. 틱이 비면 읽기가 그 틱부터 트랙을 다시 쌓아 앞 명령을 잃는다(`ControlIntentHistory::readChunks`).
        if ( _bCommandTrackOpen == SW_FALSE )
            return;
        ControlIntent commands{};
        commands._listCommandByte.swap( _listPendingCommandByte );
        _history.record( _tick, ControlIntentTrackType::Command, hashed_string( ControlIntentHistory::kCommandTrackName ), commands );
    }

    bool ControlSystem::recordCommand( GameObject& target, const BitWriter& command )
    {
        if ( ReplaySubsystem::isPlayingInGame() )
        {
            SW_LOG_INFO_ID( "ControlSystem.CommandDuringReplay", "'%#' refused a game state command: a replay is playing (the screen is read-only)", target.getName().c_str() );
            return false;
        }
        GameObjectManager* const pManager = target.getMutableManager();
        ControlSystem* const     pControl = pManager != nullptr ? find( *pManager ) : nullptr;
        if ( pControl == nullptr || pControl->isRecording() == false )
            return true;
        BitWriter         entry;
        const string_view name = target.getName().view();
        if ( name.size() > static_cast<size_t>( ControlIntentHistory::kMaxNameBytes ) )
        {
            // 재생(`replayCommands`)이 이 이름을 읽지 못해 그 틱의 남은 명령을 버린다. 적용하면 재생이 갈리므로 거절한다.
            SW_LOG_ERROR_ID( "ControlSystem.CommandTargetNameTooLong", "A game state command was refused: the target name is %# bytes (limit %#)", name.size(), ControlIntentHistory::kMaxNameBytes );
            return false;
        }
        entry.writeBlob( reinterpret_cast<const uint8*>( name.data() ), static_cast<int32>( name.size() ) );
        entry.writeBlob( command.getBytes().data(), command.getByteCount() );
        const size_t total = pControl->_listPendingCommandByte.size() + static_cast<size_t>( entry.getByteCount() );
        if ( total > static_cast<size_t>( ControlIntent::kMaxCommandBytes ) )
        {
            // 싣지 못한 명령을 적용하면 재생이 이 틱부터 갈린다. 상태를 바꾸지 않게 거절한다.
            SW_LOG_ERROR_ID( "ControlSystem.CommandTickFull", "'%#' refused a game state command: tick %# already holds %# command bytes (limit %#)", target.getName().c_str(), pControl->_tick,
                             pControl->_listPendingCommandByte.size(), ControlIntent::kMaxCommandBytes );
            return false;
        }
        const uint8* const pEntry = entry.getBytes().data();
        pControl->_listPendingCommandByte.insert( pControl->_listPendingCommandByte.end(), pEntry, pEntry + entry.getByteCount() );
        pControl->_bCommandTrackOpen = SW_TRUE;
        return true;
    }

    void ControlSystem::replayCommands( GameObjectManager& manager, const vector<uint8>& bytes, size_t firstByte )
    {
        if ( firstByte >= bytes.size() )
            return;
        BitReader     reader( bytes.data() + firstByte, static_cast<int32>( bytes.size() - firstByte ) );
        vector<uint8> nameBytes;
        vector<uint8> commandBytes;
        while ( reader.getBitsRemaining() >= 8 )
        {
            if ( reader.readBlob( nameBytes, ControlIntentHistory::kMaxNameBytes ) == false || reader.readBlob( commandBytes, ControlIntent::kMaxCommandBytes ) == false )
            {
                SW_LOG_ERROR_ID( "ControlSystem.CommandBytesBroken", "Replay: the command bytes of tick %# are broken - the rest of that tick is skipped", find( manager ) != nullptr ? find( manager )->getTick() : 0 );
                return;
            }
            const hashed_string name( string_view( reinterpret_cast<const utf8*>( nameBytes.data() ), nameBytes.size() ) );
            GameObject* const   pObject   = manager.findGameObjectByName( name );
            ICommandable* const pReceiver = pObject != nullptr ? pObject->findInterface<ICommandable>() : nullptr;
            if ( pReceiver == nullptr )
            {
                SW_LOG_WARNING_ID( "ControlSystem.CommandReceiverMissing", "Replay: no command receiver named '%#' - its recorded command is skipped", name.c_str() );
                continue;
            }
            BitReader commandReader( commandBytes.data(), static_cast<int32>( commandBytes.size() ) );
            pReceiver->receiveCommand( commandReader, AcceptedGameCommand{} ); // 기록 때 입구를 지난 명령이다
        }
    }

    void ControlSystem::recordGameModeInput( const hashed_string& trackName, const ControlIntent& intent )
    {
        if ( _bRecording == SW_TRUE )
            _history.record( _tick, ControlIntentTrackType::GameModeInput, trackName, intent );
    }

    const ControlIntent* ControlSystem::findPlaybackIntent( const hashed_string& trackName ) const
    {
        if ( _pPlaybackHistory == nullptr )
            return nullptr;
        const optional<int32> trackIndex = _pPlaybackHistory->findTrack( ControlIntentTrackType::GameModeInput, trackName );
        return trackIndex.has_value() ? _pPlaybackHistory->findIntent( *trackIndex, _tick ) : nullptr;
    }

    void ControlSystem::autoPossess( GameObjectManager& manager )
    {
        // 플레이 전(에디터)에는 쥐지 않는다 — 시작한 뒤 첫 프레임에 쥔다.
        if ( manager.hasBegunPlay() == false )
            return;
        _listAutoPossessPawn.clear();
        for ( PawnComponent* pPawn : manager.getComponentRegistry().getAll<PawnComponent>() )
        {
            // 꺼진 폰(풀에서 쉬는 인스턴스)은 켜질 때까지 쥐지 않는다 — 시도한 것으로 적지 않는다.
            const bool bWantsController = pPawn != nullptr && pPawn->getAutoPossess() != PawnAutoPossess::None && pPawn->_bAutoPossessDone == SW_FALSE &&
                                          pPawn->getOwner().isActiveInHierarchy();
            if ( bWantsController )
                _listAutoPossessPawn.push_back( TComponentHandle<PawnComponent>{ pPawn } );
        }
        // 조종자를 세우면 레지스트리가 바뀐다 — 다 모은 뒤에 세운다.
        for ( const TComponentHandle<PawnComponent>& handle : _listAutoPossessPawn )
        {
            PawnComponent* pPawn = manager.resolveComponent( handle );
            if ( pPawn != nullptr )
                autoPossessPawn( manager, *pPawn );
        }
        _listAutoPossessPawn.clear();
    }

    void ControlSystem::autoPossessPawn( GameObjectManager& manager, PawnComponent& pawn )
    {
        pawn._bAutoPossessDone = SW_TRUE;
        if ( pawn.isPossessed() )
            return;
        ControllerComponent*   pController = nullptr;
        const optional<uint32> playerIndex = PawnComponent::findPlayerIndex( pawn.getAutoPossess() );
        if ( playerIndex.has_value() )
            pController = getOrCreatePlayerController( manager, *playerIndex );
        else if ( pawn.getAutoPossess() == PawnAutoPossess::AI )
            pController = ControlSystemInternal::createAIController( manager, pawn );
        if ( pController == nullptr )
            return;
        const bool bSpawnedForPawn = pawn.getAutoPossess() == PawnAutoPossess::AI;
        pController->setSpawnedForPawn( bSpawnedForPawn );
        // 폰이 세운 파생으로 적는다. 스냅숏에 실으면 복원한 폰이 새 조종자를 또 세워 이어 하기마다 쥐지 않은 조종자가 남고, 파생으로 적으면 그 상태가 폰 오브젝트 상태에 실린다.
        if ( bSpawnedForPawn )
            pawn.recordSpawnedChild( pController->getOwner(), PawnComponent::kSpawnedControllerKey );
        pController->possess( pawn );
    }
} // namespace sw
