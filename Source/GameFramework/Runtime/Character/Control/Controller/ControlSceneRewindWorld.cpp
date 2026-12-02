#include "pch.h"

#include "GameFramework/Runtime/Character/Control/Controller/ControlSceneRewindWorld.h"

#include "Core/Container/unordered_map.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/Subsystem/SubsystemSimulationState.h"

#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Serialization/Serializer/SerializePurpose.h"

#include "GameFramework/Runtime/Character/Control/ControlSystem.h"
#include "GameFramework/Runtime/Character/Control/Controller/IntentPlayback.h"
#include "GameFramework/Runtime/Foundation/Flow/GameInstance.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace sw
{
    ControlSceneRewindWorld::ControlSceneRewindWorld( GameInstance& instance, GameObjectManager& manager, float32 fixedDeltaSeconds )
        : _instance{ instance }
        , _manager{ manager }
        , _history{}
        , _fixedDeltaSeconds{ fixedDeltaSeconds }
    {
    }

    uint32 ControlSceneRewindWorld::getTick() const
    {
        const ControlSystem* pControl = ControlSystem::find( _manager );
        return pControl != nullptr ? pControl->getTick() : 0;
    }

    bool ControlSceneRewindWorld::loadRecording( const ReplayFile& file )
    {
        const expected<void> read = _history.readChunks( file, "replay" );
        if ( read.has_value() )
            return true;
        SW_LOG_ERROR_ID( "ControlSceneRewindWorld.IntentsNotRead", "Replay: the intent track could not be read: %# (%#)", read.error().message(), read.error().detail() );
        return false;
    }

    bool ControlSceneRewindWorld::captureKey( vector<uint8>& outBytes )
    {
        // 키 = [씬 스냅샷 길이 · 씬 스냅샷][씬 서브시스템의 시뮬레이션 상태 덩이들]. 덩이는 등록 줄이 `carried` 를 고른 서브시스템이 싣는다(`GameObjectManager::writeSimulationState`).
        vector<uint8> snapshot;
        vector<uint8> subsystems;
        if ( _instance.captureSnapshot( SerializePurpose::Snapshot, snapshot ) == false || _manager.writeSimulationState( subsystems ) == false )
            return false;
        outBytes.clear();
        ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( snapshot.size() ) );
        outBytes.insert( outBytes.end(), snapshot.begin(), snapshot.end() );
        outBytes.insert( outBytes.end(), subsystems.begin(), subsystems.end() );
        return true;
    }

    bool ControlSceneRewindWorld::restoreKey( uint32 keyTick, const vector<uint8>& bytes )
    {
        // 차례: 씬 스냅샷(씬을 비우고 오브젝트를 다시 세운다) → 씬 서브시스템의 시뮬레이션 상태(등록 차례) → 조종 틱 · 의도.
        ByteReader          reader{ bytes.data(), bytes.size() };
        const vector<uint8> snapshot = reader.readByteVector();
        if ( reader.hasOverflowed() )
        {
            SW_LOG_ERROR_ID( "ControlSceneRewindWorld.KeyTruncated", "Rewind to tick %#: the key bytes are truncated", keyTick );
            return false;
        }
        const span<const uint8> subsystems{ bytes.data() + reader.getOffset(), bytes.size() - reader.getOffset() };
        // 서브시스템 상태는 오브젝트를 주인 id 로 짝짓는다. 다른 실행에서 찍은 키는 id 가 새로 매겨지므로 스냅샷 복원이 낸 id 표로 옮긴다.
        unordered_map<uint64, uint64> mapObjectID;
        if ( _instance.restoreSnapshot( SerializePurpose::Snapshot, snapshot, &mapObjectID ) == false )
            return false;
        // 복원이 걷은 파생 오브젝트(키 뒤에 감독이 세운 적 · 그 몸)는 지연 파괴로 남아 있다. 물리 상태는 씬의 바디 수를 키와 견주므로 그 바디를 먼저 지운다 —
        // 남기면 키에 없던 바디가 세어져 되돌리기가 거절됐다(`PhysicsScene.SimulationStateBodyCount`).
        _manager.processDeferredDestruction();
        if ( _manager.restoreSimulationState( subsystems, SubsystemSimulationRestoreContext{ mapObjectID } ) == false )
            return false;
        // 장면을 비울 때 조종 시스템도 떨어졌다. 폰이 다시 등록되며 붙은 시스템의 틱을 키 틱으로 맞춘다.
        ControlSystem::getOrCreate( _manager ).setTick( keyTick );
        // 키 뒤에 처음 선 폰의 트랙은 여기서 걸지 않는다. 그 첫 틱 앞에서 `advanceScene` 이 건다.
        uint32 skippedCount = 0;
        IntentPlayback::resumeAt( _manager, _history, keyTick, &skippedCount );
        if ( skippedCount > 0 )
            SW_LOG_WARNING_ID( "ControlSceneRewindWorld.RewindTickTrackCould", "Rewind to tick %#: %# track(s) could not be replayed from there", keyTick, skippedCount );
        return true;
    }

    void ControlSceneRewindWorld::advanceScene( float32 deltaSeconds )
    {
        const uint32 tickBefore = getTick();
        // 디렉터 뷰는 이 틱 동안 실제 입력 대신 기록한 디렉터 입력을 낸다(`GameModeInput`). 호스트 프레임에서는 걸려 있지 않다.
        ControlSystem::getOrCreate( _manager ).setPlaybackHistory( &_history );
        // 씬이 가진 매니저면 플레이와 같은 길(`Scene::update`)로 돈다 — 스트리밍 원점 · 프레임 카메라 · 원점 옮기기가 매니저 앞에서 선다.
        // 매니저만 돌리면 재생에서 그 셋이 빠져 키 복원으로 세운 셀을 원점이 없다며 내렸다(배포 재생 tick 1). 씬 없는 매니저(테스트 세계)는 그 일이 없다.
        const SceneSubsystem* const pScenes = game::findSubsystem<SceneSubsystem>();
        Scene* const                pScene  = pScenes != nullptr ? pScenes->getActiveScene() : nullptr;
        if ( pScene != nullptr && pScene->getObjectManager() == &_manager )
            pScene->update( deltaSeconds );
        else
            _manager.update( deltaSeconds );
        if ( ControlSystem* const pControl = ControlSystem::find( _manager ) )
            pControl->setPlaybackHistory( nullptr );
        // 다음 틱에 처음 의도를 낸 폰의 트랙을 지금 건다(다음 조종 단계 전). 자동 빙의가 AI 인 폰(감독이 세운 적)은 걸지 않고 그 단계가 세우는 AI 조종자가 몬다.
        // 틱이 오르지 않은 프레임은 걸지 않는다(같은 트랙을 다시 걸면 커서가 처음으로 돌아간다).
        const uint32 tickAfter = getTick();
        if ( tickAfter == tickBefore )
            return;
        uint32 skippedCount = 0;
        IntentPlayback::startTracksBeginningAt( _manager, _history, tickAfter, &skippedCount );
        if ( skippedCount > 0 )
            SW_LOG_WARNING_ID( "ControlSceneRewindWorld.TrackPawnMissing", "Replay tick %#: %# track(s) that begin at this tick found no pawn", tickAfter, skippedCount );
    }

    void ControlSceneRewindWorld::stepTick()
    {
        advanceScene( _fixedDeltaSeconds );
    }

    uint64 ControlSceneRewindWorld::stepReplayTick( float32 deltaSeconds )
    {
        // 키로 되돌리면 조종 시스템이 새로 붙어 깃발이 지워지므로 틱마다 켠다.
        ControlSystem::getOrCreate( _manager ).setStateHashMeasured( true );
        advanceScene( deltaSeconds );
        const ControlSystem* const pControl = ControlSystem::find( _manager );
        return pControl != nullptr ? pControl->getTickStateHash() : 0;
    }

    const vector<SceneObjectHash>* ControlSceneRewindWorld::findTickObjectHashes() const
    {
        const ControlSystem* const pControl = ControlSystem::find( _manager );
        return pControl != nullptr ? &pControl->getTickObjectHashes() : nullptr;
    }
} // namespace sw
