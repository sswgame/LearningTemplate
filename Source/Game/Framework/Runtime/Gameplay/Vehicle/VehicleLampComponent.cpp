#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleLampComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Visual/Component/LightComponent.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleLampControlComponent.h"

namespace sw
{
    VehicleLampComponent::VehicleLampComponent( GameObject& owner )
        : Component{ owner }
        , _bBroken{ SW_FALSE }
        , _bLit{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void VehicleLampComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _blinkTime = MathUtil::fmod( _blinkTime + context.getDeltaTime().count(), _blinkPeriod );
        context.deferPostTickOnComponent( *this, []( VehicleLampComponent& self, GameObjectManager& )
        { self.apply(); } );
    }

    void VehicleLampComponent::apply()
    {
        const GameObject*                  pVehicle = getOwner().getParent();
        const VehicleLampControlComponent* pControl = pVehicle != nullptr ? pVehicle->getComponent<VehicleLampControlComponent>() : nullptr;
        if ( pControl == nullptr )
            return;
        const bool bFlag = ( pControl->getLampFlags() & VehicleLampInput::toVehicleLampFlag( _lamp ) ) != 0;
        const bool bLit  = bFlag && _bBroken == SW_FALSE;
        _bLit            = bLit ? SW_TRUE : SW_FALSE;

        const bool    bBlinks     = _lamp == VehicleLamp::TurnLeft || _lamp == VehicleLamp::TurnRight;
        const bool    bBlinkDark  = bBlinks && _blinkTime >= _blinkPeriod * 0.5f;
        const bool    bShine      = bLit && bBlinkDark == false;
        const float32 brightness  = bShine ? 1.0f : _offBrightness;
        const float4  customValue = float4{ _onColor._x * brightness, _onColor._y * brightness, _onColor._z * brightness, _onColor._w };
        if ( MeshComponent* pMesh = getOwner().getComponent<MeshComponent>() )
            pMesh->setCustomData( 0, customValue );
        if ( LightComponent* pLight = getOwner().getComponent<LightComponent>() )
        {
            const bool bLight = bShine && pControl->isLightSourceEnabled();
            pLight->setIntensity( bLight ? _lightIntensity : 0.0f );
        }
    }
} // namespace sw
