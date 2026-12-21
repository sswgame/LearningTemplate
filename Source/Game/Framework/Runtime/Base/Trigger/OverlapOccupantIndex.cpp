#include "pch.h"

#include "Game/Framework/Runtime/Base/Trigger/OverlapOccupantIndex.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"

namespace sw
{
    OverlapOccupantIndex::OverlapOccupantIndex()
        : _mapSource{}
        , _userCount{ 0 }
    {
    }

    OverlapOccupantIndex* OverlapOccupantIndex::find( const GameObjectManager& manager )
    {
        return manager.findFrameSystem<OverlapOccupantIndex>();
    }

    OverlapOccupantIndex& OverlapOccupantIndex::acquire( GameObjectManager& manager )
    {
        OverlapOccupantIndex& index = manager.getOrCreateFrameSystem<OverlapOccupantIndex>();
        ++index._userCount;
        return index;
    }

    void OverlapOccupantIndex::release( GameObjectManager& manager )
    {
        OverlapOccupantIndex* pIndex = manager.findFrameSystem<OverlapOccupantIndex>();
        SW_ASSERT( pIndex != nullptr && pIndex->_userCount > 0 );
        if ( pIndex == nullptr || pIndex->_userCount == 0 )
            return;
        --pIndex->_userCount;
        if ( pIndex->_userCount == 0 )
            manager.removeFrameSystem<OverlapOccupantIndex>();
    }

    void OverlapOccupantIndex::runMain( GameObjectManager& manager, GameSeconds deltaTime )
    {
        (void)manager;
        (void)deltaTime;
    }

    SceneFrameAccess OverlapOccupantIndex::getFrameAccess() const
    {
        // 감사: 일을 하지 않는다. 쓰기는 원천의 겹침 사건 · 등록 때 게임 스레드에서만 한다.
        return SceneFrameAccess{};
    }

    void OverlapOccupantIndex::add( GameObjectHandle occupant, GameObjectHandle source )
    {
        (void)VectorUtil::addUnique( _mapSource[occupant], source );
    }

    void OverlapOccupantIndex::remove( GameObjectHandle occupant, GameObjectHandle source )
    {
        const auto found = _mapSource.find( occupant );
        if ( found == _mapSource.end() )
            return;
        VectorUtil::removeSingle( found->second, source );
        if ( found->second.empty() )
            (void)_mapSource.erase( occupant );
    }

    const vector<GameObjectHandle>* OverlapOccupantIndex::findSources( GameObjectHandle occupant ) const
    {
        const auto found = _mapSource.find( occupant );
        return found != _mapSource.end() ? &found->second : nullptr;
    }
} // namespace sw
