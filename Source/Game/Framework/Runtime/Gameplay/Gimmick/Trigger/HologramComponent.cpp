#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/HologramComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Match/TagProximityUtil.h"

namespace sw
{
    HologramComponent::HologramComponent( GameObject& owner )
        : Component{ owner }
        , _bCaptured{ SW_FALSE }
    {
    }

    float32 HologramComponent::advanceReveal( float32 reveal, bool bShow, float32 step )
    {
        return MathUtil::clamp( bShow ? reveal + step : reveal - step, 0.0f, 1.0f );
    }

    void HologramComponent::onStateApplied( bool /*bRestored*/ )
    {
        if ( _bCaptured == SW_TRUE )
            GimmickUtil::setBodyActive( getOwner(), _reveal > 0.0f, this );
    }

    void HologramComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &HologramComponent::queueStep );
        context.deferPostTickOnComponent( *this, []( HologramComponent& self, GameObjectManager& manager )
        { self.advance( manager ); } );
    }

    void HologramComponent::advance( GameObjectManager& manager )
    {
        SceneComponent* const pScene = getOwner().getPrimarySceneComponent();
        if ( pScene == nullptr || _pendingStepCount == 0 )
            return;
        if ( _bCaptured == SW_FALSE )
        {
            _bCaptured = SW_TRUE;
            _fullScale = pScene->getLocalScale();
            GimmickUtil::setBodyActive( getOwner(), false, this );
        }
        const float32 seconds = kTickInterval.toSecondsFloat32() * static_cast<float32>( _pendingStepCount );
        _pendingStepCount     = 0;

        TagProximityUtil::collectWithin( manager, _viewerTags, getOwner(), _radius, _listFound );
        const float32 revealSeconds = _revealTime.toSecondsFloat32();
        const float32 step          = revealSeconds > 0.0f ? seconds / revealSeconds : 1.0f;
        const float32 previous      = _reveal;
        _reveal                     = advanceReveal( previous, _listFound.empty() == false, step );
        const bool bShown           = _reveal > 0.0f;
        if ( bShown != ( previous > 0.0f ) )
            GimmickUtil::setBodyActive( getOwner(), bShown, this );
        if ( bShown == false )
            return;
        pScene->setLocalScale( float3{ _fullScale._x, _fullScale._y * _reveal, _fullScale._z } );
        float3 rotation = pScene->getLocalRotation();
        rotation._y += MathUtil::toRadian( _spinSpeed ) * seconds;
        pScene->setLocalRotation( rotation );
    }
} // namespace sw
