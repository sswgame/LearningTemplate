#include "pch.h"

#include "Engine/Environment/Water/BoatComponent.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/DeterministicMathUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Environment/Water/BuoyancyComponent.h"
#include "Engine/Environment/Water/WaterBodyComponent.h"
#include "Engine/Environment/Wind/WindComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/Physics/Component/RigidBodyComponent.h"
#include "Engine/Physics/IPhysicsScene.h"
#include "Engine/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    BoatComponent::BoatComponent()
        : PhysicsComponent{ PhysicsComponentPhase::Joint }
        , _maxRudderAngle{ Radians::fromRadians( 0.6f ) }
        , _rudderForce{ 150.0f }
        , _rudderPosition{ 0.0f, -0.3f, -2.8f }
        , _engineThrust{ 0.0f }
        , _sailArea{ 0.0f }
        , _sailEfficiency{}
        , _waterDrag{ 3000.0f, 3000.0f, 150.0f }
        , _yawDrag{ 2000.0f }
        , _input{}
        , _state{}
        , _arrRollPeak{ 0.0f, 0.0f }
        , _arrPitchPeak{ 0.0f, 0.0f }
        , _peakWindowElapsed{ 0.0f }
    {
    }

    void BoatComponent::onBeginPlay()
    {
        PhysicsComponent::onBeginPlay();
        if ( _sailArea > 0.0f && _sailEfficiency._listKey.empty() )
            SW_LOG_ERROR_ID( "Boat.SailCurveEmpty", "'%#' has a sail (area %# m2) without Sail Efficiency keys - the sail gives no force", getOwner()->getName().c_str(), _sailArea );
    }

    void BoatComponent::setHelmInput( const BoatHelmInput& input )
    {
        _input._throttle = MathUtil::clamp( input._throttle, -1.0f, 1.0f );
        _input._rudder   = MathUtil::clamp( input._rudder, -1.0f, 1.0f );
    }

    void BoatComponent::setSail( float32 area, const FloatCurve& efficiency )
    {
        _sailArea       = area;
        _sailEfficiency = efficiency;
    }

    void BoatComponent::setRudder( float32 maxAngle, float32 force, const float3& localPosition )
    {
        _maxRudderAngle = Radians::fromRadians( maxAngle );
        _rudderForce    = force;
        _rudderPosition = localPosition;
    }

    void BoatComponent::setWaterDrag( const float3& drag, float32 yawDrag )
    {
        _waterDrag = drag;
        _yawDrag   = yawDrag;
    }

    float32 BoatComponent::computeRudderForce( float32 forceRate, float32 forwardWaterSpeed, float32 rudderAngle )
    {
        return forceRate * forwardWaterSpeed * DeterministicMathUtil::sin( rudderAngle );
    }

    bool BoatComponent::computeSailAngle( const float3& boatForward, const float3& apparentWind, float32& outAngle )
    {
        const float2  wind{ apparentWind._x, apparentWind._z };
        const float2  forward{ boatForward._x, boatForward._z };
        const float32 windLength    = wind.getLength();
        const float32 forwardLength = forward.getLength();
        if ( windLength <= MathUtil::kEpsilon || forwardLength <= MathUtil::kEpsilon )
            return false;
        outAngle = DeterministicMathUtil::acos( MathUtil::clamp( wind.dot( forward ) / ( windLength * forwardLength ), -1.0f, 1.0f ) );
        return true;
    }

    float32 BoatComponent::computeSailForce( float32 sailArea, float32 apparentWindSpeed, float32 efficiency )
    {
        return 0.5f * WindSettings::kAirDensity * apparentWindSpeed * apparentWindSpeed * sailArea * efficiency;
    }

    void BoatComponent::recordTilt( float32 roll, float32 pitch, float32 deltaTime )
    {
        _peakWindowElapsed += deltaTime;
        if ( _peakWindowElapsed >= kPeakWindowSeconds.toSecondsFloat32() ) // 누적기 _peakWindowElapsed 가 float 라 견주는 자리에서 한 번 되돌린다
        {
            _peakWindowElapsed = 0.0f;
            _arrRollPeak[0]    = _arrRollPeak[1];
            _arrPitchPeak[0]   = _arrPitchPeak[1];
            _arrRollPeak[1]    = 0.0f;
            _arrPitchPeak[1]   = 0.0f;
        }
        _arrRollPeak[1]  = MathUtil::max( _arrRollPeak[1], MathUtil::abs( roll ) );
        _arrPitchPeak[1] = MathUtil::max( _arrPitchPeak[1], MathUtil::abs( pitch ) );
    }

    void BoatComponent::onRegister( GameObjectManager& manager )
    {
        PhysicsComponent::onRegister( manager );
        registerFixedStep<&BoatComponent::onPrePhysicsStep>( manager, FixedStepGroup::PreStep );
    }

    void BoatComponent::onPrePhysicsStep( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics        = context.getPhysics();
        const float32          fixedDeltaTime = context.getFixedDeltaTime().count();
        _state                                = BoatState{};
        if ( isSimulated() == false )
            return;
        IPhysicsScene3D*          pScene    = physics.findScene3D();
        const RigidBodyComponent* pRigid    = getOwner()->getComponent<RigidBodyComponent>();
        const GameObjectManager*  pManager  = getOwner()->getManager();
        const bool                bHasInput = pScene != nullptr && pRigid != nullptr && pManager != nullptr;
        if ( bHasInput == false || pRigid->getBodyType() != PhysicsBodyType::Dynamic )
            return;
        const PhysicsBodyHandle body = pRigid->getBodyHandle();
        if ( body.isValid() == false || pScene->isBodyValid( body ) == false )
            return;
        float3     bodyPosition{};
        quaternion bodyRotation{};
        if ( pScene->getBodyTransform( body, bodyPosition, bodyRotation ) == false )
            return;

        const float3 right           = float3::transform( float3{ 1.0f, 0.0f, 0.0f }, bodyRotation );
        const float3 up              = float3::transform( float3{ 0.0f, 1.0f, 0.0f }, bodyRotation );
        const float3 forward         = float3::transform( float3{ 0.0f, 0.0f, 1.0f }, bodyRotation );
        const float3 linearVelocity  = pScene->getLinearVelocity( body );
        const float3 angularVelocity = pScene->getAngularVelocity( body );
        _state._forwardSpeed         = linearVelocity.dot( forward );
        _state._yawRate              = angularVelocity._y;
        _state._roll                 = DeterministicMathUtil::asin( MathUtil::clamp( right._y, -1.0f, 1.0f ) );
        _state._pitch                = DeterministicMathUtil::asin( MathUtil::clamp( forward._y, -1.0f, 1.0f ) );
        recordTilt( _state._roll, _state._pitch, fixedDeltaTime );

        // 잠긴 비율은 같은 오브젝트의 폰툰이 정한다(뜨기의 정본). 물 밖이면 키 · 노 · 저항이 없다.
        const BuoyancyComponent* pFloat       = getOwner()->getComponent<BuoyancyComponent>();
        const size_t             pontoonCount = pFloat != nullptr ? pFloat->getPontoons().size() : 0;
        if ( pontoonCount == 0 )
        {
            SW_LOG_ERROR_ONCE_ID( "Boat.NoPontoons", "'%#' has a BoatComponent without a BuoyancyComponent with pontoons - it never touches the water", getOwner()->getName().c_str() );
            return;
        }
        const float32 submergedRatio = static_cast<float32>( pFloat->getSubmergedPontoonCount() ) / static_cast<float32>( pontoonCount );
        _state._submergedRatio       = submergedRatio;
        if ( submergedRatio <= 0.0f )
            return;

        // 물에 대한 상대 속도 — 흐르는 물에서는 흐름을 탄다(해류에 밀린다).
        const WaterBodyComponent* pWater = WaterBodyComponent::findWaterAt( *pManager, bodyPosition._x, bodyPosition._z );
        float3                    flowVelocity{};
        if ( pWater != nullptr )
            (void)pWater->computeFlowVelocity( bodyPosition._x, bodyPosition._z, flowVelocity ); // 같은 자리를 덮는 물이라 늘 참이다
        const float3  waterVelocity = linearVelocity - flowVelocity;
        const float32 sideSpeed     = waterVelocity.dot( right );
        const float32 upSpeed       = waterVelocity.dot( up );
        const float32 forwardSpeed  = waterVelocity.dot( forward );
        const float3  drag          = ( right * ( _waterDrag._x * sideSpeed ) + up * ( _waterDrag._y * upSpeed ) + forward * ( _waterDrag._z * forwardSpeed ) ) * ( -submergedRatio );

        // 추진: 노 · 엔진은 조타 입력 그대로, 돛은 편 만큼(양수만) 겉보기 바람을 받는다.
        float32 thrust = _engineThrust * _input._throttle * submergedRatio;
        if ( _sailArea > 0.0f && _input._throttle > 0.0f && _sailEfficiency._listKey.empty() == false )
        {
            WindSettings wind;
            (void)WindComponent::findWind( *pManager, wind ); // 바람 컴포넌트가 없으면 식생과 같은 엔진 기본 바람이다(WindSettings)
            const float3 windVelocity = float3{ wind._direction._x, 0.0f, wind._direction._y } * wind._speed;
            const float3 apparentWind = windVelocity - linearVelocity;
            float32      sailAngle    = 0.0f;
            if ( computeSailAngle( forward, apparentWind, sailAngle ) )
            {
                const optional<float32> efficiency = _sailEfficiency.evaluate( sailAngle ); // 키가 있는 곡선만 여기에 온다
                if ( efficiency.has_value() )
                {
                    _state._sailForce = computeSailForce( _sailArea, float2{ apparentWind._x, apparentWind._z }.getLength(), *efficiency ) * _input._throttle;
                    thrust += _state._sailForce;
                }
            }
        }
        pScene->addImpulse( body, ( drag + forward * thrust ) * fixedDeltaTime );

        // 키: 선미를 옆으로 민다. 위 축 회전 저항이 선회를 멈춘다.
        const float32 rudderForce = computeRudderForce( _rudderForce, forwardSpeed, _input._rudder * _maxRudderAngle.radians() ) * submergedRatio;
        const float3  rudderPoint = bodyPosition + float3::transform( _rudderPosition, bodyRotation );
        pScene->addImpulseAtPoint( body, right * ( -rudderForce * fixedDeltaTime ), rudderPoint );
        pScene->addTorque( body, float3{ 0.0f, -_yawDrag * angularVelocity._y * submergedRatio, 0.0f } );
    }

    void BoatComponent::releasePhysics( ScenePhysicsSubsystem& physics )
    {
        (void)physics;
        _state = BoatState{};
    }
} // namespace sw
