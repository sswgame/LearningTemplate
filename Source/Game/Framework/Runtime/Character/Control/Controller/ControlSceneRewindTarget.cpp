#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/Controller/ControlSceneRewindTarget.h"

#include "Core/Container/unordered_map.h"
#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Subsystem/SubsystemSimulationRestoreContext.h"

#include "Engine/Base/Subsystem/EngineScopeUtil.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/SerializePurpose.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SubsystemSimulationChunks.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Save/IGameStateHost.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/IntentPlayback.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 키에 드는 서브시스템을 씬 · 엔진 범위 · 게임 범위 차례로 @p outListEntry 에 채웁니다. 씬은 등록 줄의 선언, 엔진 · 게임 범위는 컬렉션이 붙인 형식의 선언(`Subsystem::getSimulationState`)이다.
         * @details 엔진 범위는 호스트가 넘긴 범위부터 부모까지 걷는다(`engine::EngineScopeUtil::getEngineSubsystems`). 엔진 · 게임 범위에 매단 씬 범위가 있어도 씬 서브시스템은 컬렉션이 선언을 붙이지 않아 `Process` 로 보이므로 덩이가 두 번 들지 않는다.
         */
        void collectSimulationStateEntries( const GameObjectManager& manager, vector<Subsystem*>& outListSubsystem )
        {
            manager.collectSimulationStateEntries( outListSubsystem );
            for ( const ISubsystemLocator* pScope = engine::EngineScopeUtil::getEngineSubsystems(); pScope != nullptr; pScope = pScope->getParentScope() )
            {
                pScope->collectInitializedSubsystems( outListSubsystem );
            }
            // 도는 인스턴스의 게임 범위다(`GameInstance::startInstance` 가 건다). 키를 찍는 인스턴스와 같다.
            if ( const SubsystemCollection* const pGameScope = GameInstanceSubsystem::findGameScope() )
                pGameScope->collectInitializedSubsystems( outListSubsystem );
        }

        /**
         * @brief 틱 안에서 큐에 넣은 게임 이벤트(`GameEventUtil::send` 가 틱 중에는 `push` 한다)를 지금 나눕니다.
         * @details 플레이는 한 프레임에 한 틱을 돌고 프레임 경계(`Engine` 의 `processEvents`)에서 큐를 비운다. 되감기는 한 프레임에 여러 틱을 도므로
         *          틱마다 비우지 않으면 앞 틱의 이벤트가 뒤 틱 뒤에 나뉘어 기록과 갈라진다. 키를 찍기 전에도 비워 큐가 키 밖의 상태로 남지 않게 한다.
         */
        void dispatchQueuedEvents()
        {
            if ( EventDispatcherSubsystem* const pDispatcher = GameInstanceSubsystem::findSubsystem<EventDispatcherSubsystem>() )
                pDispatcher->processEvents();
        }

        /** @brief 키를 찍거나 되돌리는 씬의 지연 파괴를 그 자리에서 끝냅니다(프레임 사이). */
        struct RewindObjectDestruction : private PassKeyAccess<ObjectDestructionKey>
        {
            static void run( GameObjectManager& manager ) { manager.processDeferredDestruction( makeKey() ); }
        };

        /** @brief 되감기 키입니다. 씬 스냅샷과 서브시스템 덩이(`SubsystemSimulationChunks`)는 각자 쓴 바이트 그대로입니다. */
        struct RewindKey
        {
            uint32        _appliedCommandBytes{ 0 }; ///< 이 틱에 실릴 명령 중 키를 찍기 전에 이미 적용한 바이트 수 — 이 키로 되돌린 재생은 그만큼 건너뛴다(두 번 적용하지 않게)
            vector<uint8> _snapshot;
            vector<uint8> _subsystems;

            SW_DECLARE_STATE_IO();
        };

        void RewindKey::serializeState( StateIO& io )
        {
            io.value( _appliedCommandBytes );
            io.value( _snapshot );
            io.value( _subsystems );
            io.end();
        }
    } // namespace

    ControlSceneRewindTarget::ControlSceneRewindTarget( IGameStateHost& instance, GameObjectManager& manager, float32 fixedDeltaSeconds )
        : _instance{ instance }
        , _manager{ manager }
        , _history{}
        , _fixedDeltaSeconds{ fixedDeltaSeconds }
        , _keyTick{ 0 }
        , _appliedCommandBytes{ 0 }
        , _syncStepSubscription{ manager.getSubsystem<ScenePhysicsSubsystem>().requireSyncStep() }
    {
    }

    uint32 ControlSceneRewindTarget::getTick() const
    {
        const ControlSystem* pControl = ControlSystem::find( _manager );
        return pControl != nullptr ? pControl->getTick() : 0;
    }

    bool ControlSceneRewindTarget::loadRecording( const ReplayFile& file )
    {
        const expected<void> read = _history.readChunks( file, "replay" );
        if ( read.has_value() )
            return true;
        SW_LOG_ERROR_ID( "ControlSceneRewindTarget.IntentsNotRead", "Replay: the intent track could not be read: %#", read.error() );
        return false;
    }

    bool ControlSceneRewindTarget::captureKey( vector<uint8>& outBytes )
    {
        // 키 = [씬 스냅샷 길이 · 씬 스냅샷][씬 · 엔진 · 게임 범위 서브시스템의 시뮬레이션 상태 덩이들]. 덩이는 `carried` 를 고른 서브시스템만 싣는다.
        // 큐에 남은 이벤트는 키에 실을 수 없어(형식이 지워진 값) 먼저 나눈다.
        dispatchQueuedEvents();
        // 다음 프레임으로 미룬 일도 키에 실리지 않는다. 줄에 선 갈아입기를 두고 찍으면 선택은 새 차림인데 물리에는 옛 부품의 바디가 남아, 새 차림으로 선 복원이 그 바디를 짝짓지 못했다.
        // 끝낸 일이 지운 부품의 바디도 지연 파괴를 비워야 물리에서 빠진다.
        _manager.finishFrameSystemJobs();
        RewindObjectDestruction::run( _manager );
        vector<Subsystem*> listSubsystem;
        collectSimulationStateEntries( _manager, listSubsystem );
        RewindKey key;
        if ( _instance.captureSnapshot( SerializePurpose::Snapshot, key._snapshot ) == false || SubsystemSimulationChunks::write( listSubsystem, key._subsystems ) == false )
            return false;
        const ControlSystem* const pControl = ControlSystem::find( _manager );
        key._appliedCommandBytes            = pControl != nullptr ? pControl->getPendingCommandByteCount() : 0u;
        Archive arch;
        key.writeState( arch );
        if ( arch.isOk() == false )
            return false;
        outBytes = arch.releaseBytes();
        return true;
    }

    bool ControlSceneRewindTarget::restoreKey( uint32 keyTick, const vector<uint8>& bytes )
    {
        // 차례: 씬 스냅샷(씬을 비우고 오브젝트를 다시 세운다) → 씬 서브시스템의 시뮬레이션 상태(등록 차례) → 조종 틱 · 의도.
        RewindKey key;
        Archive   arch( bytes.data(), bytes.size() );
        if ( key.readState( arch ) == false )
        {
            SW_LOG_ERROR_ID( "ControlSceneRewindTarget.KeyTruncated", "Rewind to tick %#: the key bytes are truncated", keyTick );
            return false;
        }
        // 버린 시간선에서 큐에 넣은 이벤트가 되돌린 시간선에 나뉘지 않게 먼저 버린다.
        if ( EventDispatcherSubsystem* const pDispatcher = GameInstanceSubsystem::findSubsystem<EventDispatcherSubsystem>() )
            pDispatcher->discardQueuedEvents();
        // 서브시스템 상태는 오브젝트를 주인 id 로 짝짓는다. 다른 실행에서 찍은 키는 id 가 새로 매겨지므로 스냅샷 복원이 낸 id 표로 옮긴다.
        unordered_map<uint64, uint64> mapObjectID;
        if ( _instance.restoreSnapshot( SerializePurpose::Snapshot, key._snapshot, &mapObjectID ) == false )
            return false;
        // 복원이 걷은 파생 오브젝트(키 뒤에 감독이 세운 적 · 그 몸)는 지연 파괴로 남아 있다. 물리 상태는 씬의 바디 수를 키와 견주므로 그 바디를 먼저 지운다 —
        // 남기면 키에 없던 바디가 세어져 되돌리기가 거절됐다(`PhysicsScene.SimulationStateBodyCount`).
        RewindObjectDestruction::run( _manager );
        vector<Subsystem*> listSubsystem;
        collectSimulationStateEntries( _manager, listSubsystem );
        if ( SubsystemSimulationChunks::restore( span<const uint8>{ key._subsystems.data(), key._subsystems.size() }, listSubsystem, SubsystemSimulationRestoreContext{ mapObjectID } ) == false )
            return false;
        // 장면을 비울 때 조종 시스템도 떨어졌다. 폰이 다시 등록되며 붙은 시스템의 틱을 키 틱으로 맞춘다.
        ControlSystem::getOrCreate( _manager ).setTick( keyTick );
        _keyTick             = keyTick;
        _appliedCommandBytes = key._appliedCommandBytes;
        // 키 뒤에 처음 선 폰의 트랙은 여기서 걸지 않는다. 그 첫 틱 앞에서 `advanceScene` 이 건다.
        uint32 skippedCount = 0;
        IntentPlayback::resumeAt( _manager, _history, keyTick, &skippedCount );
        if ( skippedCount > 0 )
            SW_LOG_WARNING_ID( "ControlSceneRewindTarget.RewindTickTrackCould", "Rewind to tick %#: %# track(s) could not be replayed from there", keyTick, skippedCount );
        return true;
    }

    void ControlSceneRewindTarget::advanceScene( GameSeconds deltaTime )
    {
        const uint32 tickBefore = getTick();
        // 디렉터 뷰는 이 틱 동안 실제 입력 대신 기록한 디렉터 입력을 낸다(`GameModeInput`). 호스트 프레임에서는 걸려 있지 않다.
        ControlSystem::getOrCreate( _manager ).setPlaybackHistory( &_history );
        // 기록 때 이 틱 앞(프레임 사이)에 UI 가 낸 명령을 같은 자리에서 다시 낸다. 되돌린 키 틱이면 키가 이미 담은 앞부분을 건너뛴다.
        const optional<int32> commandTrack = _history.findTrack( ControlIntentTrackType::Command, hashed_string( ControlIntentHistory::kCommandTrackName ) );
        const ControlIntent*  pCommands    = commandTrack.has_value() ? _history.findIntent( *commandTrack, tickBefore ) : nullptr;
        if ( pCommands != nullptr )
            ControlSystem::replayCommands( _manager, pCommands->_listCommandByte, tickBefore == _keyTick ? _appliedCommandBytes : 0u );
        _appliedCommandBytes = 0;
        // 씬이 가진 매니저면 플레이와 같은 길(`Scene::update`)로 돈다 — 스트리밍 원점 · 프레임 카메라 · 원점 옮기기가 매니저 앞에서 선다.
        // 매니저만 돌리면 재생에서 그 셋이 빠져 키 복원으로 세운 셀을 원점이 없다며 내렸다(배포 재생 tick 1). 씬 없는 매니저(테스트 세계)는 그 일이 없다.
        Scene* const pScene = game::ActiveSceneUtil::findActiveScene();
        if ( pScene != nullptr && pScene->getObjectManager() == &_manager )
            pScene->update( deltaTime );
        else
            _manager.update( deltaTime );
        if ( ControlSystem* const pControl = ControlSystem::find( _manager ) )
            pControl->setPlaybackHistory( nullptr );
        // 이 틱이 큐에 넣은 이벤트를 다음 틱 앞에 나눈다(플레이의 프레임 경계와 같은 자리).
        dispatchQueuedEvents();
        // 다음 틱에 처음 의도를 낸 폰의 트랙을 지금 건다(다음 조종 단계 전). 자동 빙의가 AI 인 폰(감독이 세운 적)은 걸지 않고 그 단계가 세우는 AI 조종자가 몬다.
        // 틱이 오르지 않은 프레임은 걸지 않는다(같은 트랙을 다시 걸면 커서가 처음으로 돌아간다).
        const uint32 tickAfter = getTick();
        if ( tickAfter == tickBefore )
            return;
        uint32 skippedCount = 0;
        IntentPlayback::startTracksBeginningAt( _manager, _history, tickAfter, &skippedCount );
        if ( skippedCount > 0 )
            SW_LOG_WARNING_ID( "ControlSceneRewindTarget.TrackPawnMissing", "Replay tick %#: %# track(s) that begin at this tick found no pawn", tickAfter, skippedCount );
    }

    void ControlSceneRewindTarget::stepTick()
    {
        advanceScene( StepSeconds{ _fixedDeltaSeconds } );
    }

    uint64 ControlSceneRewindTarget::stepReplayTick( float32 deltaSeconds )
    {
        // 키로 되돌리면 조종 시스템이 새로 붙어 깃발이 지워지므로 틱마다 켠다.
        ControlSystem::getOrCreate( _manager ).setStateHashMeasured( true );
        advanceScene( GameSeconds{ deltaSeconds } ); // 기록 파일에서 읽은 프레임 dt 다
        const ControlSystem* const pControl = ControlSystem::find( _manager );
        return pControl != nullptr ? pControl->getTickStateHash() : 0;
    }

    const vector<GameObjectHash>* ControlSceneRewindTarget::findTickObjectHashes() const
    {
        const ControlSystem* const pControl = ControlSystem::find( _manager );
        return pControl != nullptr ? &pControl->getTickObjectHashes() : nullptr;
    }
} // namespace sw
