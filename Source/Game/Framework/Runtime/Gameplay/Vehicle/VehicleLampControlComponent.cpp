#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleLampControlComponent.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/WheeledVehicleComponent.h"

#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/KinematicVehicleComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleLamp.h"
#include "Game/Framework/Runtime/World/Environment/ITimeOfDaySource.h"
#include "Game/Framework/Runtime/World/Environment/WeatherState.h"

namespace sw
{
    VehicleLampControlComponent::VehicleLampControlComponent( GameObject& owner )
        : GameComponent{ owner }
        , _bHazard{ SW_FALSE }
        , _bLightSource{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void VehicleLampControlComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        VehicleLampInput                 input{};
        const WheeledVehicleComponent*   pWheels    = getOwner().getComponent<WheeledVehicleComponent>();
        const KinematicVehicleComponent* pKinematic = getOwner().getComponent<KinematicVehicleComponent>();
        if ( pWheels != nullptr )
        {
            const PhysicsVehicleState state = pWheels->getVehicleState();
            input._throttle                 = state._throttleInput;
            input._steer                    = state._steerInput;
            input._brake                    = state._brakeInput;
            input._forwardSpeed             = state._forwardSpeed;
        }
        else if ( pKinematic != nullptr )
        {
            input._throttle     = pKinematic->getLastInput()._throttle;
            input._steer        = pKinematic->getLastInput()._steer;
            input._forwardSpeed = pKinematic->getMotor().getForwardSpeed();
        }
        input._turnIntent = _turnIntent;
        input._bHazard    = _bHazard == SW_TRUE;
        input._bDark      = isDark( context );
        _lampFlags        = input.computeFlags();

        const CameraComponent* pCamera = context.getManager().getCameraRegistry().selectCamera( CameraRole::Game );
        const SceneComponent*  pRoot   = findOwnerScene();
        const bool             bSeen   = pCamera != nullptr && pRoot != nullptr;
        const bool             bNear   = bSeen && float3::getDistance( pCamera->getWorldPosition(), pRoot->getWorldPosition() ) <= _lightDistance;
        _bLightSource                  = bNear ? SW_TRUE : SW_FALSE;
    }

    bool VehicleLampControlComponent::isDark( TickContext& context ) const
    {
        const ITimeOfDaySource* pSource = context.readOtherInterface<ITimeOfDaySource>( getGameMode() );
        float32                 hour    = 0.0f;
        if ( pSource != nullptr && pSource->tryGetHourOfDay( hour ) )
        {
            const bool bNight = hour >= _nightStartHour || hour < _nightEndHour;
            if ( bNight )
                return true;
        }
        static const hashed_string s_wetnessValueName( WeatherState::kWetnessValueName );
        return GameStateComponent::readWeather( context.getManager(), s_wetnessValueName ) > _wetnessThreshold;
    }
} // namespace sw
