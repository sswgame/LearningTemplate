#include "pch.h"

#include "Engine/World/Environment/Water/BoatComponent.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Environment/Water/BuoyancyComponent.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Physics/Field/ForceFieldSubsystem.h"
#include "Engine/World/Physics/Field/WindComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    namespace
    {
        struct BoatComponentInternal
        {
            static constexpr float32 kAnchorFrequency = 2.0f; ///< 닻줄 스프링의 고유 진동수(rad/s), 임계 감쇠
        };
    } // namespace

    BoatComponent::BoatComponent( GameObject& owner )
        // 부력(`Joint`)이 이번 걸음에 센 잠긴 폰툰 수를 읽으므로 그 뒤 단계에 선다 — 같은 단계면 컴포넌트를 붙인 순서에 따라 지난 걸음 값을 읽는다.
        : PhysicsComponent{ owner, PhysicsComponentPhase::Character }
        , _bAnchorSet{ SW_FALSE }
        , _bAnchorDown{ SW_FALSE }
        , _bManualSailTrim{ SW_FALSE }
        , _input{}
        , _state{}
        , _arrRollPeak{ 0.0f, 0.0f }
        , _arrPitchPeak{ 0.0f, 0.0f }
        , _peakSpan{ kPeakWindowSeconds }
    {
    }

    void BoatComponent::onBeginPlay()
    {
        PhysicsComponent::onBeginPlay();
        if ( _sailArea > 0.0f && _sailEfficiency._listKey.empty() )
            SW_LOG_ERROR_ID( "Boat.SailCurveEmpty", "'%#' has a sail (area %# m2) without Sail Efficiency keys - the sail gives no force", getOwnerName().c_str(), _sailArea );
    }

    void BoatComponent::setHelmInput( const BoatHelmInput& input )
    {
        _input._throttle = MathUtil::clamp( input._throttle, -1.0f, 1.0f );
        _input._rudder   = MathUtil::clamp( input._rudder, -1.0f, 1.0f );
    }

    void BoatComponent::setSailTrim( float32 trim )
    {
        _sailTrim = MathUtil::saturate( trim );
    }

    void BoatComponent::setSailReef( float32 reef )
    {
        _sailReef = MathUtil::saturate( reef );
    }

    float32 BoatComponent::computeTrimEfficiency( float32 sailAngle, float32 trim )
    {
        // 알맞은 활대 각은 겉보기 바람이 이루는 각의 나머지의 절반이다(뒤바람 90 도, 옆바람 45 도, 맞바람 0 도).
        const float32 ideal = MathUtil::max( 0.0f, 0.5f * ( MathUtil::kPi - sailAngle ) );
        const float32 boom  = MathUtil::saturate( trim ) * MathUtil::kHalfPi;
        return MathUtil::max( 0.0f, MathUtil::cos( 2.0f * ( boom - ideal ) ) );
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

    void BoatComponent::setAnchorDown( bool bDown )
    {
        if ( isAnchorDown() == bDown )
            return; // 매 프레임 같은 값을 넣는 호출자가 있다 — 닻 자리를 다시 잡으면 붙들지 못한다
        _bAnchorDown = bDown ? SW_TRUE : SW_FALSE;
        _bAnchorSet  = SW_FALSE;
    }

    void BoatComponent::onWorldOriginShifted( const float3& delta )
    {
        PhysicsComponent::onWorldOriginShifted( delta );
        _anchorPoint += delta;
    }

    void BoatComponent::pullAnchor( IPhysicsScene3D& scene, const PhysicsBodyHandle& body, const float3& bow, float32 fixedDeltaTime )
    {
        if ( _bAnchorSet == SW_FALSE )
        {
            _anchorPoint = bow;
            _bAnchorSet  = SW_TRUE;
        }
        const float3  offset{ bow._x - _anchorPoint._x, 0.0f, bow._z - _anchorPoint._z };
        const float32 distance = offset.getLength();
        float32       excess   = distance - _anchorLength;
        if ( excess <= 0.0f || distance <= MathUtil::kEpsilon )
            return;
        const float3  away      = offset * ( 1.0f / distance );
        const float32 frequency = BoatComponentInternal::kAnchorFrequency;
        const float32 mass      = scene.getBodyMass( body );
        const float32 stiffness = frequency * frequency * mass;
        const float32 maxExcess = stiffness > 0.0f ? _anchorHoldForce / stiffness : excess;
        if ( excess > maxExcess )
        {
            _anchorPoint += away * ( excess - maxExcess ); // 끌리는 닻
            excess = maxExcess;
        }
        const float32 outwardSpeed = MathUtil::max( scene.getLinearVelocity( body ).dot( away ), 0.0f );
        const float32 force        = MathUtil::min( stiffness * excess + 2.0f * frequency * mass * outwardSpeed, _anchorHoldForce );
        scene.addImpulseAtPoint( body, away * ( -force * fixedDeltaTime ), bow );
    }

    float32 BoatComponent::computeRudderForce( float32 forceRate, float32 forwardWaterSpeed, float32 rudderAngle )
    {
        return forceRate * forwardWaterSpeed * MathUtil::sin( rudderAngle );
    }

    bool BoatComponent::computeSailAngle( const float3& boatForward, const float3& apparentWind, float32& outAngle )
    {
        const float2  wind{ apparentWind._x, apparentWind._z };
        const float2  forward{ boatForward._x, boatForward._z };
        const float32 windLength    = wind.getLength();
        const float32 forwardLength = forward.getLength();
        if ( windLength <= MathUtil::kEpsilon || forwardLength <= MathUtil::kEpsilon )
            return false;
        outAngle = MathUtil::acos( MathUtil::clamp( wind.dot( forward ) / ( windLength * forwardLength ), -1.0f, 1.0f ) );
        return true;
    }

    float32 BoatComponent::computeSailForce( float32 sailArea, float32 apparentWindSpeed, float32 efficiency )
    {
        return 0.5f * WindSettings::kAirDensity * apparentWindSpeed * apparentWindSpeed * sailArea * efficiency;
    }

    void BoatComponent::recordTilt( float32 roll, float32 pitch, GameSeconds deltaTime )
    {
        if ( _peakSpan.updateRepeat( deltaTime, kPeakWindowSeconds, true ) )
        {
            _arrRollPeak[0]  = _arrRollPeak[1];
            _arrPitchPeak[0] = _arrPitchPeak[1];
            _arrRollPeak[1]  = 0.0f;
            _arrPitchPeak[1] = 0.0f;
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
        IPhysicsScene3D*          pScene   = physics.findScene3D();
        const RigidBodyComponent* pRigid   = getOwner().getComponent<RigidBodyComponent>();
        const GameObjectManager*  pManager = findManager();
        PhysicsBodyHandle         body{};
        float3                    bodyPosition{};
        quaternion                bodyRotation{};
        const bool                bHasInput = pScene != nullptr && pRigid != nullptr && pManager != nullptr;
        if ( bHasInput == false || pRigid->tryGetDynamicBodyPose( *pScene, body, bodyPosition, bodyRotation ) == false )
            return;

        const float3 right           = bodyRotation.getRightVector();
        const float3 up              = bodyRotation.getUpVector();
        const float3 forward         = bodyRotation.getForwardVector();
        const float3 linearVelocity  = pScene->getLinearVelocity( body );
        const float3 angularVelocity = pScene->getAngularVelocity( body );
        _state._forwardSpeed         = linearVelocity.dot( forward );
        _state._yawRate              = angularVelocity._y;
        _state._roll                 = MathUtil::asin( MathUtil::clamp( right._y, -1.0f, 1.0f ) );
        _state._pitch                = MathUtil::asin( MathUtil::clamp( forward._y, -1.0f, 1.0f ) );
        recordTilt( _state._roll, _state._pitch, context.getFixedDeltaTime() );
        if ( _bAnchorDown )
            pullAnchor( *pScene, body, bodyPosition + float3::transform( _anchorPosition, bodyRotation ), fixedDeltaTime );

        // 잠긴 비율은 같은 오브젝트의 폰툰이 정한다(뜨기의 정본). 물 밖이면 키 · 노 · 저항이 없다.
        const BuoyancyComponent* pFloat       = getOwner().getComponent<BuoyancyComponent>();
        const size_t             pontoonCount = pFloat != nullptr ? pFloat->getPontoons().size() : 0;
        if ( pontoonCount == 0 )
        {
            SW_LOG_ERROR_ONCE_ID( "Boat.NoPontoons", "'%#' has a BoatComponent without a BuoyancyComponent with pontoons - it never touches the water", getOwnerName().c_str() );
            return;
        }
        const float32 submergedRatio = static_cast<float32>( pFloat->getSubmergedPontoonCount() ) / static_cast<float32>( pontoonCount );
        _state._submergedRatio       = submergedRatio;
        if ( submergedRatio <= 0.0f )
            return;

        // 물에 대한 상대 속도 — 흐르는 물에서는 흐름을 탄다(해류에 밀린다).
        float32 surfaceHeight{ 0.0f };
        float3  flowVelocity{}; // 덮는 물이 없으면 0 으로 남는다
        (void)WaterBodyComponent::findSurfaceAt( *pManager, bodyPosition._x, bodyPosition._z, surfaceHeight, flowVelocity );
        const float3  waterVelocity = linearVelocity - flowVelocity;
        const float32 sideSpeed     = waterVelocity.dot( right );
        const float32 upSpeed       = waterVelocity.dot( up );
        const float32 forwardSpeed  = waterVelocity.dot( forward );
        // 저항 충격량은 축마다 질량 × 상대 속도를 넘지 않는다 — 넘으면 속도가 뒤집혀 걸음마다 커진다.
        const float32 mass        = pScene->getBodyMass( body );
        const float32 step        = submergedRatio * fixedDeltaTime;
        const float32 sideRate    = MathUtil::min( _waterDrag._x * step, mass );
        const float32 upRate      = MathUtil::min( _waterDrag._y * step, mass );
        const float32 forwardRate = MathUtil::min( _waterDrag._z * step, mass );
        const float3  dragImpulse = ( right * ( sideRate * sideSpeed ) + up * ( upRate * upSpeed ) + forward * ( forwardRate * forwardSpeed ) ) * -1.0f;

        // 추진: 노 · 엔진은 조타 입력 그대로, 돛은 편 만큼(양수만) 겉보기 바람을 받는다.
        float32    thrust    = _engineThrust * _input._throttle * submergedRatio;
        const bool bSailOpen = _sailArea > 0.0f && _input._throttle > 0.0f;
        if ( bSailOpen && _sailEfficiency._listKey.empty() == false )
        {
            // 천과 같은 바람이다 — 바람 컴포넌트가 없는 씬은 바람이 없어 돛은 제 속도의 맞바람만 받는다.
            const float3 windVelocity = pManager->getSubsystem<ForceFieldSubsystem>().computeWindVelocity( bodyPosition );
            const float3 apparentWind = windVelocity - linearVelocity;
            float32      sailAngle    = 0.0f;
            if ( computeSailAngle( forward, apparentWind, sailAngle ) )
            {
                const optional<float32> efficiency = _sailEfficiency.evaluate( sailAngle ); // 키가 있는 곡선만 여기에 온다
                if ( efficiency.has_value() )
                {
                    const float32 trim = _bManualSailTrim ? computeTrimEfficiency( sailAngle, _sailTrim ) : 1.0f;
                    const float32 area = _sailArea * ( 1.0f - _sailReef );
                    _state._sailForce  = computeSailForce( area, float2{ apparentWind._x, apparentWind._z }.getLength(), *efficiency ) * _input._throttle * trim;
                    thrust += _state._sailForce;
                }
            }
        }
        pScene->addImpulse( body, dragImpulse + forward * ( thrust * fixedDeltaTime ) );

        // 키: 선미를 옆으로 민다. 위 축 회전 저항이 선회를 멈춘다.
        const float32 rudderForce = computeRudderForce( _rudderForce, forwardSpeed, _input._rudder * _maxRudderAngle.radians() ) * submergedRatio;
        const float3  rudderPoint = bodyPosition + float3::transform( _rudderPosition, bodyRotation );
        pScene->addImpulseAtPoint( body, right * ( -rudderForce * fixedDeltaTime ), rudderPoint );
        pScene->addTorque( body, float3{ 0.0f, -_yawDrag * angularVelocity._y * submergedRatio, 0.0f } );
    }

    void BoatComponent::releasePhysics( ScenePhysicsSubsystem& /*physics*/ )
    {
        _state = BoatState{};
    }
} // namespace sw
