#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/DeliveryCarrierComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"

namespace sw
{
    DeliveryCarrierComponent::DeliveryCarrierComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }

    DeliveryCarrierDef DeliveryCarrierComponent::makeDef() const
    {
        return DeliveryCarrierDef{ getOwnerName(), _walkSpeed, _runSpeed, _runImpact };
    }
} // namespace sw

#include "DeliveryCarrierComponent.cpp.gen.inl"
