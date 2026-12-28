#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/ThreatProximityComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Visual/Component/LightComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"

namespace sw
{
    ThreatProximityComponent::ThreatProximityComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void ThreatProximityComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.deferPostTickOnComponent( *this, []( ThreatProximityComponent& radio, GameObjectManager& manager )
        { radio.refresh( manager ); } );
    }

    float32 ThreatProximityComponent::computeStrength( float32 distance, float32 range )
    {
        return range > 0.0f ? MathUtil::saturate( 1.0f - distance / range ) : 0.0f;
    }

    void ThreatProximityComponent::refresh( const GameObjectManager& manager )
    {
        const SceneComponent* const pScene = findOwnerScene();
        if ( pScene == nullptr )
            return;
        const optional<float32> nearest = GimmickUtil::findNearestTaggedDistance( manager, _threatTags, pScene->getWorldPosition(), getOwner().getObjectID(), false, _taggedList );
        _strength                       = nearest.has_value() ? computeStrength( *nearest, _range ) : 0.0f;
        LightComponent* const pLight    = getOwner().getComponent<LightComponent>();
        if ( pLight != nullptr )
            pLight->setIntensity( _peakIntensity * _strength );
        const bool bSilent = _sound.empty() || _strength <= 0.0f;
        if ( bSilent || _soundPeriod <= Duration{} )
            return;
        _soundCharge += _strength * kTickInterval.toSecondsFloat32() / _soundPeriod.toSecondsFloat32();
        if ( _soundCharge < 1.0f )
            return;
        _soundCharge = 0.0f;
        ++_burstCount;
        (void)GameSound::postEvent( _sound, pScene->getWorldPosition() ); // 소리 창구가 없는 구성에서는 0 이다
    }
} // namespace sw
