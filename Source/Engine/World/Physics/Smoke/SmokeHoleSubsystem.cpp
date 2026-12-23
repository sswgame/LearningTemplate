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

    void SmokeHoleSubsystem::addHole( GameObjectManager& manager, const SmokeHole& hole )
    {
        SmokeHoleSubsystem& holes = manager.getSubsystem<SmokeHoleSubsystem>();
        ScopedLock<mutex>   lock{ holes._mutex };
        holes._listPending.push_back( hole );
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
