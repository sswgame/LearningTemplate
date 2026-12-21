#include "pch.h"

#include "Game/Framework/Runtime/Base/Trigger/OccupantIndex.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"

namespace sw
{
    OccupantIndex::OccupantIndex()
        : _arrMapSource{}
        , _userCount{ 0 }
    {
    }

    OccupantIndex* OccupantIndex::find( const GameObjectManager& manager )
    {
        return manager.findFrameSystem<OccupantIndex>();
    }

    OccupantIndex& OccupantIndex::acquire( GameObjectManager& manager )
    {
        OccupantIndex& index = manager.getOrCreateFrameSystem<OccupantIndex>();
        ++index._userCount;
        return index;
    }

    void OccupantIndex::release( GameObjectManager& manager )
    {
        OccupantIndex* pIndex = manager.findFrameSystem<OccupantIndex>();
        SW_ASSERT( pIndex != nullptr && pIndex->_userCount > 0 );
        if ( pIndex == nullptr || pIndex->_userCount == 0 )
            return;
        --pIndex->_userCount;
        if ( pIndex->_userCount == 0 )
            manager.removeFrameSystem<OccupantIndex>();
    }

    void OccupantIndex::runMain( GameObjectManager& manager, GameSeconds deltaTime )
    {
        (void)manager;
        (void)deltaTime;
    }

    SceneFrameAccess OccupantIndex::getFrameAccess() const
    {
        // 감사: 일을 하지 않는다. 쓰기는 원천의 겹침 사건 · 등록 때 게임 스레드에서만 한다.
        return SceneFrameAccess{};
    }

    void OccupantIndex::add( OccupantRelation relation, GameObjectHandle occupant, GameObjectHandle source )
    {
        (void)VectorUtil::addUnique( _arrMapSource[static_cast<size_t>( relation )][occupant], source );
    }

    void OccupantIndex::remove( OccupantRelation relation, GameObjectHandle occupant, GameObjectHandle source )
    {
        auto&      mapSource = _arrMapSource[static_cast<size_t>( relation )];
        const auto found     = mapSource.find( occupant );
        if ( found == mapSource.end() )
            return;
        VectorUtil::removeSingle( found->second, source );
        if ( found->second.empty() )
            (void)mapSource.erase( occupant );
    }

    const vector<GameObjectHandle>* OccupantIndex::findSources( OccupantRelation relation, GameObjectHandle occupant ) const
    {
        const auto& mapSource = _arrMapSource[static_cast<size_t>( relation )];
        const auto  found     = mapSource.find( occupant );
        return found != mapSource.end() ? &found->second : nullptr;
    }
} // namespace sw
