#include "pch.h"

#include "Game/Framework/Runtime/Base/Trigger/OccupantIndex.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Physics/Component/BoxCollider2DComponent.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Base/Trigger/IOverlapOccupantSource.h"

namespace sw
{
    namespace
    {
        /** @brief @p object 에 트리거인 @p TCollider 가 하나라도 있으면 true 입니다. */
        template <typename TCollider>
        bool hasTriggerCollider( const GameObject& object )
        {
            bool bFound = false;
            object.forEachComponentOfType<TCollider>( [&bFound]( TCollider* pCollider )
            {
                bFound = bFound || pCollider->isTrigger();
            } );
            return bFound;
        }
    } // namespace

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
        // 매니저를 비울 때 프레임 시스템이 먼저 떨어지고 그 뒤에 컴포넌트가 해제된다(`GameObjectManager::clear`) — 색인이 없으면 뗄 것이 없다.
        OccupantIndex* pIndex = manager.findFrameSystem<OccupantIndex>();
        if ( pIndex == nullptr )
            return;
        SW_ASSERT( pIndex->_userCount > 0 );
        if ( pIndex->_userCount == 0 )
            return;
        --pIndex->_userCount;
        if ( pIndex->_userCount == 0 )
            manager.removeFrameSystem<OccupantIndex>();
    }

    void OccupantIndex::runMain( GameObjectManager& /*manager*/, GameSeconds /*deltaTime*/ )
    {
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
        unordered_map<GameObjectHandle, vector<GameObjectHandle>>& mapSource = _arrMapSource[static_cast<size_t>( relation )];
        const auto                                                 found     = mapSource.find( occupant );
        if ( found == mapSource.end() )
            return;
        VectorUtil::removeSingle( found->second, source );
        if ( found->second.empty() )
            (void)mapSource.erase( occupant );
    }

    const vector<GameObjectHandle>* OccupantIndex::findSources( OccupantRelation relation, GameObjectHandle occupant ) const
    {
        const unordered_map<GameObjectHandle, vector<GameObjectHandle>>& mapSource = _arrMapSource[static_cast<size_t>( relation )];
        const auto                                                       found     = mapSource.find( occupant );
        return found != mapSource.end() ? &found->second : nullptr;
    }

    void OccupantIndex::requireOverlapSensor( const GameObject& source, const utf8* pReader )
    {
        if ( source.findTickSafeInterface<IOverlapOccupantSource>() == nullptr )
        {
            SW_LOG_ERROR_ID( "OccupantIndex.OverlapSourceMissing", "'%#' 의 %# 는 겹친 것을 읽는데 같은 오브젝트에 겹침 원천(GimmickTriggerComponent)이 없다", source.getName().c_str(), pReader );
            return;
        }
        const bool bSensor = hasTriggerCollider<RigidBodyComponent>( source ) || hasTriggerCollider<RigidBody2DComponent>( source ) || hasTriggerCollider<BoxCollider2DComponent>( source );
        if ( bSensor )
            return;
        SW_LOG_ERROR_ID( "OccupantIndex.OverlapSensorMissing", "'%#' 의 %# 는 겹친 것을 읽는데 같은 오브젝트에 감지 트리거(트리거 강체 · 트리거 2D 콜라이더)가 없다 - 막는 몸은 올라선 것과 겹치지 않는다",
                         source.getName().c_str(), pReader );
    }
} // namespace sw
