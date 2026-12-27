#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/StompTargetComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/SurfaceModifierComponent.h"

namespace sw
{
    StompTargetComponent::StompTargetComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Server )
    {
    }

    optional<float3> StompTargetComponent::computeBounce( const float3& incoming, float32 bounceSpeed )
    {
        if ( incoming._y >= 0.0f )
            return nullopt;
        return SurfaceModifierComponent::computeVelocity( GelKind::Repulsion, incoming, float3{ 0.0f, 1.0f, 0.0f }, bounceSpeed );
    }

    bool StompTargetComponent::onVolumeActivated( const GameObject& activator )
    {
        GameObject* const      pTarget  = resolveMutableActivator( activator );
        const optional<float3> incoming = pTarget != nullptr ? GimmickUtil::findBodyVelocity( *pTarget ) : nullopt;
        const optional<float3> bounce   = incoming.has_value() ? computeBounce( *incoming, _bounceSpeed ) : nullopt;
        if ( bounce.has_value() == false )
            return false;
        GimmickUtil::launchBody( *pTarget, *bounce );
        GimmickUtil::setBodyActive( getOwner(), false, this );
        ++_stompCount;
        return true;
    }
} // namespace sw
