#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/AircraftComponent.h"

#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"

#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    AircraftComponent::AircraftComponent( GameObject& owner )
        : Component{ owner }
        , _rudderIndex{}
    {
    }

    void AircraftComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        const PawnComponent* pPawn = getOwner().getComponent<PawnComponent>();
        _rudderIndex               = pPawn != nullptr && _rudderAnalog.empty() == false ? pPawn->findAnalog( _rudderAnalog ) : nullopt;
        if ( _rudderAnalog.empty() == false && _rudderIndex.has_value() == false )
            SW_LOG_ERROR_ID( "Aircraft.RudderUnknown", "'%#': 방향타 아날로그 '%#' 가 폰의 입력 목록에 없다 - 방향타 없이 난다", getOwnerName().c_str(), _rudderAnalog.c_str() );
    }

    AircraftInput AircraftComponent::toAircraftInput( const ControlIntent& intent, optional<int32> rudderIndex )
    {
        AircraftInput input{};
        input._pitch          = -intent._move._y;
        input._roll           = intent._move._x;
        input._lift           = intent._moveUp;
        const bool bHasRudder = rudderIndex.has_value() && 0 <= *rudderIndex && *rudderIndex < ControlIntent::kAnalogCount;
        input._yaw            = bHasRudder ? intent._arrAnalog[*rudderIndex] : 0.0f;
        return input;
    }

    void AircraftComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent*  pPawn  = getOwner().getComponent<PawnComponent>();
        RigidBodyComponent*   pBody  = getOwner().getComponent<RigidBodyComponent>();
        const SceneComponent* pRoot  = findOwnerScene();
        const bool            bReady = pPawn != nullptr && pBody != nullptr && pRoot != nullptr;
        if ( bReady == false )
        {
            SW_LOG_ERROR_ONCE_ID( "Aircraft.MissingParts", "'%#' 의 AircraftComponent 에 폰 · 강체 · 씬 컴포넌트 가운데 없는 것이 있다 - 날지 않는다", getOwnerName().c_str() );
            return;
        }
        const float32 mass = pBody->getBodyMass();
        if ( pPawn->isPossessed() == false || mass <= 0.0f )
        {
            _throttle = 0.0f;
            return;
        }
        const float4x4 world = pRoot->getWorldMatrix();
        AircraftAxes   axes;
        axes._right   = float3::transformVector( float3{ 1.0f, 0.0f, 0.0f }, world ).normalize();
        axes._up      = float3::transformVector( float3{ 0.0f, 1.0f, 0.0f }, world ).normalize();
        axes._forward = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, world ).normalize();

        const AircraftStep step = _flight.step( toAircraftInput( pPawn->getIntent(), _rudderIndex ), axes, pBody->getLinearVelocity(),
                                                PhysicsSubsystem::getConfiguredGravityMagnitude(), context.getDeltaTime().count(), _throttle );
        pBody->wake();
        pBody->addForce( step._acceleration * mass );
        pBody->setAngularVelocity( step._angularVelocity );
    }

    float32 AircraftComponent::getAirspeed() const
    {
        const RigidBodyComponent* pBody = getOwner().getComponent<RigidBodyComponent>();
        return pBody != nullptr ? pBody->getLinearVelocity().getLength() : 0.0f;
    }
} // namespace sw
