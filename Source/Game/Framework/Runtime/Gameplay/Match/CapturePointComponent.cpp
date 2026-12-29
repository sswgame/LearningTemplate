#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/CapturePointComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Match/ObjectiveUtil.h"
#include "Game/Framework/Runtime/Gameplay/Match/TagProximityUtil.h"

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

    void CapturePointComponent::advance( GameObjectManager& manager )
    {
        TagProximityUtil::collectWithin( manager, _firstTeamTags, getOwner(), _radius, _listTagged );
        _firstCount = static_cast<int32>( _listTagged.size() );
        TagProximityUtil::collectWithin( manager, _secondTeamTags, getOwner(), _radius, _listTagged );
        _secondCount = static_cast<int32>( _listTagged.size() );

        ObjectiveUtil::CaptureProgress state{};
        state._owner     = _ownerTeam;
        state._capturing = _capturingTeam;
        state._progress  = _progress;
        for ( ; _pendingStepCount > 0; --_pendingStepCount )
        {
            (void)ObjectiveUtil::advanceCapture( state, _firstCount, _secondCount, kTickInterval.toSecondsFloat32(), _captureTime );
        }
        _ownerTeam     = state._owner;
        _capturingTeam = state._capturing;
        _progress      = state._progress;
    }
} // namespace sw
