#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/WheeledVehicleDriveComponent.h"

#include "Core/Base/Constants.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/WheeledVehicleComponent.h"
#include "Engine/World/Physics/Scene/PhysicsPoseStorageSubsystem.h"

#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

#include <utility>

namespace sw
{
    WheeledVehicleDriveComponent::WheeledVehicleDriveComponent( GameObject& owner )
        : Component{ owner }
        , _handBrakeIndex{}
    {
    }

    void WheeledVehicleDriveComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _handBrakeIndex = PawnComponent::findOwnerButton( *this, _handBrakeButton );
    }

    VehicleDriverInput WheeledVehicleDriveComponent::toCarInput( const ControlIntent& intent, const float3& carForward, float32 forwardSpeed, float32 reverseSpeed,
                                                                 optional<int32> handBrakeIndex )
    {
        const float2       localMove = intent.computeLocalMove( carForward );
        const float32      pedal     = localMove._y;
        VehicleDriverInput input{};
        input._right     = localMove._x;
        input._handBrake = intent.isDown( std::move( handBrakeIndex ) ) ? 1.0f : 0.0f;
        if ( pedal < 0.0f && forwardSpeed > reverseSpeed )
            input._brake = -pedal; // 앞으로 가는 중이므로 먼저 멈춘다
        else
            input._forward = pedal;
        return input;
    }

    void WheeledVehicleDriveComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent*     pPawn            = getOwner().getComponent<PawnComponent>();
        WheeledVehicleComponent* pVehicle         = getOwner().getComponent<WheeledVehicleComponent>();
        const SceneComponent*    pRoot            = findOwnerScene();
        const bool               bMissingCarParts = pPawn == nullptr || pVehicle == nullptr || pRoot == nullptr;
        if ( bMissingCarParts )
            return;
        const float3 forward = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, pRoot->getWorldMatrix() );
        pVehicle->setDriverInput( toCarInput( pPawn->getIntent(), forward, pVehicle->getVehicleState()._forwardSpeed, _reverseSpeed, _handBrakeIndex ) );
    }
} // namespace sw
