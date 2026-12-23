#include "pch.h"

#include "Engine/World/Physics/Smoke/SmokeHoleSubsystem.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"

namespace sw
{
    SW_SCENE_SUBSYSTEM( SmokeHoleSubsystem, FlushEnd, SceneFrameAccess::make( SceneDataKindSet{}, SceneDataKindSet{}, SceneDataKindSet{} ) )

    SmokeHoleSubsystem::SmokeHoleSubsystem( GameObjectManager& /*manager*/ )
        : _mutex{}
        , _listPending{}
    {
    }

    void SmokeHoleSubsystem::addHole( const GameObjectManager& manager, const SmokeHole& hole )
    {
        manager.getSubsystem<SmokeHoleSubsystem>().push( hole );
    }

    void SmokeHoleSubsystem::push( const SmokeHole& hole ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        _listPending.push_back( hole );
    }

    void SmokeHoleSubsystem::take( vector<SmokeHole>& outListHole )
    {
        outListHole.clear();
        ScopedLock<mutex> lock{ _mutex };
        outListHole.swap( _listPending );
    }

    void SmokeHoleSubsystem::onSceneCleared()
    {
        ScopedLock<mutex> lock{ _mutex };
        _listPending.clear();
    }
} // namespace sw
