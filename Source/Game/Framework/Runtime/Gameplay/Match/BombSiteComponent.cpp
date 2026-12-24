#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/BombSiteComponent.h"

#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    BombSiteComponent::BombSiteComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void BombSiteComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &BombSiteComponent::queueStep );
        context.deferPostTickOnComponent( *this, []( BombSiteComponent& site, GameObjectManager& manager )
        { site.advance( manager ); } );
    }

    bool BombSiteComponent::pollPresence( const GameObjectManager& manager, const TagContainer& tags )
    {
        const SceneComponent* pCenter = getOwner().getPrimarySceneComponent();
        if ( pCenter == nullptr )
            return false;
        const float3 origin = pCenter->getWorldPosition();
        manager.getTagIndex().findObjectsWithTags( tags, _listTagged );
        for ( const GameObject* pObject : _listTagged )
        {
            const SceneComponent* pOther = pObject->getPrimarySceneComponent();
            const bool            bSkip  = pOther == nullptr || pObject->getObjectID() == getOwner().getObjectID() || pObject->isActiveInHierarchy() == false;
            if ( bSkip )
                continue;
            float3 offset = pOther->getWorldPosition() - origin;
            offset._y     = 0.0f;
            if ( offset.getLength() <= _radius )
                return true;
        }
        return false;
    }

    void BombSiteComponent::advance( GameObjectManager& manager )
    {
        const bool bAttacker = pollPresence( manager, _attackerTags );
        const bool bDefender = pollPresence( manager, _defenderTags );

        BombRoundTimes times;
        times._round  = _roundTime.toSecondsFloat32();
        times._plant  = _plantTime.toSecondsFloat32();
        times._fuse   = _fuseTime.toSecondsFloat32();
        times._defuse = _defuseTime.toSecondsFloat32();

        BombRoundState state;
        state._elapsed = _elapsed;
        state._plant   = _plantProgress;
        state._fuse    = _fuseProgress;
        state._defuse  = _defuseProgress;
        state._phase   = _phase;
        for ( ; _pendingStepCount > 0; --_pendingStepCount )
        {
            state.advance( times, bAttacker, bDefender, StepSeconds{ kTickInterval.toSecondsFloat32() } );
        }
        _elapsed        = state._elapsed;
        _plantProgress  = state._plant;
        _fuseProgress   = state._fuse;
        _defuseProgress = state._defuse;
        _phase          = state._phase;
        _winner         = state.getWinner();
    }
} // namespace sw
