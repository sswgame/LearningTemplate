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
    namespace
    {
        /** @brief 아날로그 @p index 의 값입니다. 첨자가 없거나 범위 밖이면 0 입니다. */
        float32 readAnalog( const ControlIntent& intent, optional<int32> index )
        {
            const bool bValid = index.has_value() && 0 <= *index && *index < ControlIntent::kAnalogCount;
            return bValid ? intent._arrAnalog[*index] : 0.0f;
        }
    } // namespace

    AircraftComponent::AircraftComponent( GameObject& owner )
        : Component{ owner }
        , _rudderIndex{}
        , _pitchIndex{}
        , _rollIndex{}
    {
    }

    optional<int32> AircraftComponent::findAnalogIndex( const hashed_string& name ) const
    {
        if ( name.empty() )
            return nullopt;
        const PawnComponent*  pPawn = getOwner().getComponent<PawnComponent>();
        const optional<int32> index = pPawn != nullptr ? pPawn->findAnalog( name ) : nullopt;
        if ( index.has_value() == false )
            SW_LOG_ERROR_ID( "Aircraft.AnalogUnknown", "'%#': 아날로그 '%#' 가 폰의 입력 목록에 없다 - 그 축 없이 난다", getOwnerName().c_str(), name.c_str() );
        return index;
    }

    void AircraftComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _rudderIndex = findAnalogIndex( _rudderAnalog );
        _pitchIndex  = findAnalogIndex( _pitchAnalog );
        _rollIndex   = findAnalogIndex( _rollAnalog );
    }

    AircraftInput AircraftComponent::toAircraftInput( const ControlIntent& intent, const optional<int32>& rudderIndex )
    {
        AircraftInput input{};
        input._pitch  = -intent._move._y;
        input._roll   = intent._move._x;
        input._lift   = intent._moveUp;
        input._surge  = intent._move._y;
        input._strafe = intent._move._x;
        input._yaw    = readAnalog( intent, rudderIndex );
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
        const float4x4          world = pRoot->getWorldMatrix();
        AircraftFlightDef::Axes axes;
        axes._right   = float3::transformVector( float3{ 1.0f, 0.0f, 0.0f }, world ).normalized();
        axes._up      = float3::transformVector( float3{ 0.0f, 1.0f, 0.0f }, world ).normalized();
        axes._forward = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, world ).normalized();

        AircraftInput input = toAircraftInput( pPawn->getIntent(), _rudderIndex );
        if ( _flight._type == AircraftType::Spacecraft )
        {
            // 우주선은 이동 막대가 병진이라 기수 · 기울임은 따로 받는다
            input._pitch = readAnalog( pPawn->getIntent(), _pitchIndex );
            input._roll  = readAnalog( pPawn->getIntent(), _rollIndex );
        }
        const AircraftFlightDef::PhysicsOutput step =
            _flight.step( input, axes, pBody->getLinearVelocity(), PhysicsSubsystem::getConfiguredGravityMagnitude(), context.getDeltaTime().count(), _throttle );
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
