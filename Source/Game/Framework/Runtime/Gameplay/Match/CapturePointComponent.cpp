#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/CapturePointComponent.h"

#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Match/ObjectiveRules.h"

namespace sw
{
    CapturePointComponent::CapturePointComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void CapturePointComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &CapturePointComponent::queueStep );
        context.deferPostTickOnComponent( *this, []( CapturePointComponent& point, GameObjectManager& manager )
        { point.advance( manager ); } );
    }

    int32 CapturePointComponent::countPresent( const GameObjectManager& manager, const TagContainer& tags, const GameObject& center, float32 radius,
                                               vector<GameObject*>& inoutListTagged )
    {
        const SceneComponent* pCenter = center.getPrimarySceneComponent();
        if ( pCenter == nullptr )
            return 0;
        const float3 origin = pCenter->getWorldPosition();
        manager.getTagIndex().findObjectsWithTags( tags, inoutListTagged );
        int32 count = 0;
        for ( const GameObject* pObject : inoutListTagged )
        {
            const SceneComponent* pOther = pObject->getPrimarySceneComponent();
            const bool            bSkip  = pOther == nullptr || pObject->getObjectID() == center.getObjectID() || pObject->isActiveInHierarchy() == false;
            if ( bSkip )
                continue;
            float3 offset = pOther->getWorldPosition() - origin;
            offset._y     = 0.0f;
            if ( offset.getLength() <= radius )
                ++count;
        }
        return count;
    }

    void CapturePointComponent::advance( GameObjectManager& manager )
    {
        _firstCount  = countPresent( manager, _firstTeamTags, getOwner(), _radius, _listTagged );
        _secondCount = countPresent( manager, _secondTeamTags, getOwner(), _radius, _listTagged );

        CaptureProgress state{};
        state._owner     = _ownerTeam;
        state._capturing = _capturingTeam;
        state._progress  = _progress;
        for ( ; _pendingStepCount > 0; --_pendingStepCount )
        {
            (void)ObjectiveRules::advanceCapture( state, _firstCount, _secondCount, kTickInterval.toSecondsFloat32(), _captureTime );
        }
        _ownerTeam     = state._owner;
        _capturingTeam = state._capturing;
        _progress      = state._progress;
    }
} // namespace sw
