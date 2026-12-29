#include "pch.h"

#include "Engine/World/Physics/Smoke/SmokeHoleQueueSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"

namespace sw
{
    SW_SCENE_SUBSYSTEM( SmokeHoleQueueSubsystem, FlushEnd, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{} ) )

    SmokeHoleQueueSubsystem::SmokeHoleQueueSubsystem( GameObjectManager& /*manager*/ )
        : _mutex{}
        , _listPending{}
    {
    }

    void SmokeHoleQueueSubsystem::addHole( const GameObjectManager& manager, const SmokeHole& hole )
    {
        manager.getSubsystem<SmokeHoleQueueSubsystem>().push( hole );
    }

    void SmokeHoleQueueSubsystem::push( const SmokeHole& hole ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        _listPending.push_back( hole );
    }

    void SmokeHoleQueueSubsystem::take( vector<SmokeHole>& outListHole )
    {
        outListHole.clear();
        {
            scoped_lock<mutex> lock{ _mutex };
            outListHole.swap( _listPending );
        }
        // 쌓인 차례는 병렬 틱의 잠금 획득 순서라 값으로 다시 세운다(상한에서 버리는 구멍과 상태 비교가 스레드와 무관해진다).
        VectorUtil::sort( outListHole, SmokeHole::isOrderedBefore );
    }

    void SmokeHoleQueueSubsystem::onSceneCleared()
    {
        scoped_lock<mutex> lock{ _mutex };
        _listPending.clear();
    }
} // namespace sw
