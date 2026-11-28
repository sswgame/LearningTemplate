#include "pch.h"

#include "GameFramework/Runtime/Character/Control/Controller/ControlSceneRewindWorld.h"

#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/SerializePurpose.h"

#include "GameFramework/Runtime/Character/Control/ControlSystem.h"
#include "GameFramework/Runtime/Character/Control/Controller/IntentPlayback.h"
#include "GameFramework/Runtime/Foundation/Flow/GameInstance.h"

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
        return _instance.captureSnapshot( SerializePurpose::Snapshot, outBytes );
    }

    bool ControlSceneRewindWorld::restoreKey( uint32 keyTick, const vector<uint8>& bytes )
    {
        if ( _instance.restoreSnapshot( SerializePurpose::Snapshot, bytes ) == false )
            return false;
        // 장면을 비울 때 조종 시스템도 떨어졌다. 폰이 다시 등록되며 붙은 시스템의 틱을 키 틱으로 맞춘다.
        ControlSystem::getOrCreate( _manager ).setTick( keyTick );
        uint32 skippedCount = 0;
        IntentPlayback::start( _manager, _history, false, keyTick, &skippedCount );
        if ( skippedCount > 0 )
            SW_LOG_WARNING_ID( "ControlSceneRewindWorld.RewindTickTrackCould", "Rewind to tick %#: %# track(s) could not be replayed from there", keyTick, skippedCount );
        return true;
    }

    void ControlSceneRewindWorld::stepTick()
    {
        _manager.update( _fixedDeltaSeconds );
    }

    uint64 ControlSceneRewindWorld::stepReplayTick( float32 deltaSeconds )
    {
        // 키로 되돌리면 조종 시스템이 새로 붙어 깃발이 지워지므로 틱마다 켠다.
        ControlSystem::getOrCreate( _manager ).setStateHashMeasured( true );
        _manager.update( deltaSeconds );
        const ControlSystem* const pControl = ControlSystem::find( _manager );
        return pControl != nullptr ? pControl->getTickStateHash() : 0;
    }
} // namespace sw
