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
        /** @brief 땅에서 방향타(앞바퀴)가 다 듣는 속력(m/s)입니다. */
        constexpr float32 kRudderFullSpeed = 3.0f;
        /** @brief 회전익이 기울어도 콜렉티브를 이만큼까지만 키웁니다(뒤집히면 무한대가 되지 않게). */
        constexpr float32 kMinUpright = 0.5f;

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

    AircraftInput AircraftComponent::toAircraftInput( const ControlIntent& intent, const optional<int32> rudderIndex )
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

    AircraftFlightDef::PhysicsOutput AircraftFlightDef::step( const AircraftInput& input, const Axes& axes, const float3& velocity, float32 gravity, float32 deltaTime, float32& inoutThrottle ) const
    {
        PhysicsOutput output;
        const float3  worldUp{ 0.0f, 1.0f, 0.0f };
        if ( _type == AircraftType::Spacecraft )
        {
            // 6DOF 는 공기가 없어 관성으로 난다. 입력이 없는 축의 속도만 비행 보조(`_hoverDamping`, 0 = 없음)가 죽인다
            const auto thrustAlong = [this, &velocity]( const float3& axis, float32 command )
            {
                const float32 amount = command != 0.0f ? command * _thrust : -_hoverDamping * velocity.dot( axis );
                return axis * amount;
            };
            output._acceleration    = worldUp * gravity + thrustAlong( axes._forward, input._surge ) + thrustAlong( axes._right, input._strafe ) +
                                      thrustAlong( axes._up, input._lift );
            output._angularVelocity = axes._right * ( -input._pitch * _pitchRate ) + axes._forward * ( -input._roll * _rollRate ) + axes._up * ( input._yaw * _aero._turnRate );
            return output;
        }
        const float3 drag = velocity * ( -_aero._dragCoefficient * velocity.getLength() );
        // 각속도 부호: 오른쪽 축 + 는 기수 내림, 앞 축 + 는 왼쪽으로 기울임, 위 축 + 는 오른쪽으로 돌기다.
        // 되돌림(`_autoLevel`)은 조종과 반대로 걸리므로 조종을 누르고 있으면 (조종 빠르기 ÷ 되돌림)의 기울기에서 선다.
        const float32 pitch     = -input._pitch * _pitchRate + axes._forward._y * _autoLevel;
        const float32 roll      = -( input._roll * _rollRate + axes._right._y * _autoLevel );
        float32       yaw       = input._yaw * _aero._turnRate;
        float32       authority = 1.0f; // 조종면이 공기를 받는 비율
        if ( _type == AircraftType::Rotorcraft )
        {
            const float32 upright   = MathUtil::max( axes._up._y, kMinUpright );
            const float32 rotorLift = ( gravity + input._lift * _climbAcceleration - _hoverDamping * velocity._y ) / upright;
            output._acceleration    = axes._up * MathUtil::max( 0.0f, rotorLift ) + drag;
        }
        else
        {
            inoutThrottle              = MathUtil::saturate( inoutThrottle + input._lift * _throttleRate * deltaTime );
            const float32 forwardSpeed = MathUtil::max( 0.0f, velocity.dot( axes._forward ) );
            authority                  = _aero._stallSpeed > 0.0f ? MathUtil::saturate( forwardSpeed / _aero._stallSpeed ) : 1.0f;
            const float3 slip          = axes._right * velocity.dot( axes._right ) + axes._up * velocity.dot( axes._up );
            output._acceleration       = axes._forward * ( _thrust * inoutThrottle ) + axes._up * _aero.computeLiftAcceleration( forwardSpeed, 1.0f, gravity ) + drag -
                                         slip * ( _gripRate * authority );
            yaw                        = yaw * MathUtil::saturate( forwardSpeed / kRudderFullSpeed ) - axes._right._y * _bankTurnRate * authority;
        }
        output._angularVelocity = axes._right * ( pitch * authority ) + axes._forward * ( roll * authority ) + worldUp * yaw;
        return output;
    }
} // namespace sw
