#include "pch.h"

#include "GameFramework/Runtime/Character/Control/Controller/ControlSceneRewindWorld.h"

#include "Core/Container/unordered_map.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Physics/Scene/ScenePhysicsSubsystem.h"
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
        // 키 = [씬 스냅샷 길이 · 씬 스냅샷][물리 상태 길이 · 물리 상태][내비게이션 상태]. 둘 다 씬 스냅샷이 싣지 않는 시뮬레이션 상태다 —
        // 물리는 누적기 · 접촉 캐시(`ScenePhysicsSubsystem::writeSimulationState`), 내비게이션은 군중의 통로 · 속도 · 목표 요청(`SceneNavigationSubsystem::writeSimulationState`).
        vector<uint8> snapshot;
        vector<uint8> physics;
        vector<uint8> navigation;
        if ( _instance.captureSnapshot( SerializePurpose::Snapshot, snapshot ) == false || _manager.getSubsystem<ScenePhysicsSubsystem>().writeSimulationState( physics ) == false ||
             _manager.getSubsystem<SceneNavigationSubsystem>().writeSimulationState( navigation ) == false )
            return false;
        outBytes.clear();
        ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( snapshot.size() ) );
        outBytes.insert( outBytes.end(), snapshot.begin(), snapshot.end() );
        ByteOrderCodec::appendUint32( outBytes, static_cast<uint32>( physics.size() ) );
        outBytes.insert( outBytes.end(), physics.begin(), physics.end() );
        outBytes.insert( outBytes.end(), navigation.begin(), navigation.end() );
        return true;
    }

    bool ControlSceneRewindWorld::restoreKey( uint32 keyTick, const vector<uint8>& bytes )
    {
        // 차례: 씬 스냅샷(씬을 비우고 오브젝트를 다시 세운다) → 물리 상태(누적기는 바로, 접촉 캐시는 다음 물리 프레임에 바디가 선 뒤) → 내비게이션 상태(군중은 다음 갱신이
        // 에이전트를 넣을 때) → 조종 틱 · 의도.
        ByteReader          reader{ bytes.data(), bytes.size() };
        const vector<uint8> snapshot     = reader.readByteVector();
        const vector<uint8> physicsBytes = reader.readByteVector();
        if ( reader.hasOverflowed() )
        {
            SW_LOG_ERROR_ID( "ControlSceneRewindWorld.KeyTruncated", "Rewind to tick %#: the key bytes are truncated", keyTick );
            return false;
        }
        const span<const uint8> physics{ physicsBytes.data(), physicsBytes.size() };
        const vector<uint8>     navigation( bytes.begin() + static_cast<ptrdiff_t>( reader.getOffset() ), bytes.end() );
        // 물리 상태는 바디를 주인 오브젝트 id 로 짝짓는다. 다른 실행에서 찍은 키는 id 가 새로 매겨지므로 스냅샷 복원이 낸 id 표로 옮긴다.
        unordered_map<uint64, uint64> mapObjectID;
        if ( _instance.restoreSnapshot( SerializePurpose::Snapshot, snapshot, &mapObjectID ) == false )
            return false;
        // 복원이 걷은 파생 오브젝트(키 뒤에 감독이 세운 적 · 그 몸)는 지연 파괴로 남아 있다. 물리 상태는 씬의 바디 수를 키와 견주므로 그 바디를 먼저 지운다 —
        // 남기면 키에 없던 바디가 세어져 되돌리기가 거절됐다(`PhysicsScene.SimulationStateBodyCount`).
        _manager.processDeferredDestruction();
        if ( _manager.getSubsystem<ScenePhysicsSubsystem>().restoreSimulationState( physics, mapObjectID ) == false ||
             _manager.getSubsystem<SceneNavigationSubsystem>().restoreSimulationState( navigation, mapObjectID ) == false )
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
        // 씬이 가진 매니저면 플레이와 같은 길(`Scene::update`)로 돈다 — 스트리밍 원점 · 프레임 카메라 · 원점 옮기기가 매니저 앞에서 선다.
        // 매니저만 돌리면 재생에서 그 셋이 빠져 키 복원으로 세운 셀을 원점이 없다며 내렸다(배포 재생 tick 1). 씬 없는 매니저(테스트 세계)는 그 일이 없다.
        const SceneSubsystem* const pScenes = game::findSubsystem<SceneSubsystem>();
        Scene* const                pScene  = pScenes != nullptr ? pScenes->getActiveScene() : nullptr;
        if ( pScene != nullptr && pScene->getObjectManager() == &_manager )
            pScene->update( deltaSeconds );
        else
            _manager.update( deltaSeconds );
        // 다음 틱에 처음 의도를 낸 폰(이 틱의 틱 뒤 처리에서 감독이 세운 적)의 트랙을 지금 건다. 조종 단계가 그 폰에 AI 조종자를 붙이기 전이다.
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
