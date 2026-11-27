#include "pch.h"

#include "Engine/Physics/Component/JointComponent.h"

#include "Engine/Automation/Watch/AutomationComponentWatch.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/Physics/Component/RigidBodyComponent.h"
#include "Engine/Physics/IPhysicsScene.h"
#include "Engine/Physics/Scene/ScenePhysics.h"

namespace sw
{
    namespace
    {
        struct JointComponentInternal
        {
            /** @brief Cone 기준 축의 수직 성분이 이보다 짧으면 비틀림 축과 평행하다고 본다(단위 축 기준). */
            static constexpr float32 kMinNormalAxisLength = 1.0e-3f;
        };
    } // namespace

    JointComponent::JointComponent()
        : PhysicsComponent{ PhysicsComponentPhase::Joint }
        , _jointType{ PhysicsJointType::Hinge }
        , _axis{ 0.0f, 1.0f, 0.0f }
        , _normalAxis{ 1.0f, 0.0f, 0.0f }
        , _minLimit{ 0.0f }
        , _maxLimit{ 0.0f }
        , _swingLimitNormal{ Radians::fromRadians( 0.5f ) }
        , _swingLimitPlane{ Radians::fromRadians( 0.5f ) }
        , _motorMode{ PhysicsMotorMode::Off }
        , _motorTarget{ 0.0f }
        , _motorMaxForce{ 0.0f }
        , _bLimitsEnabled{ false }
        , _bCollideConnectedBodies{ false }
        , _bConnectToWorld{ false }
        , _joint{}
        , _jointBodyA{}
        , _jointBodyB{}
        , _bJointRejected{ SW_FALSE }
    {
    }

    float32 JointComponent::getJointPosition() const
    {
        const IPhysicsScene3D* pScene = getScenePhysics() != nullptr ? getScenePhysics()->findScene3D() : nullptr;
        return pScene != nullptr ? pScene->getJointPosition( _joint ) : 0.0f;
    }

    void JointComponent::setMotor( PhysicsMotorMode mode, float32 target, float32 maxForce )
    {
        _motorMode              = mode;
        _motorTarget            = target;
        _motorMaxForce          = maxForce;
        IPhysicsScene3D* pScene = getScenePhysics() != nullptr ? getScenePhysics()->findScene3D() : nullptr;
        if ( pScene != nullptr && _joint.isValid() )
            pScene->setJointMotor( _joint, PhysicsJointMotor{ target, maxForce, mode } );
    }

    void JointComponent::setJointType( PhysicsJointType type )
    {
        _jointType = type;
        requestRebuild();
    }

    void JointComponent::setLimits( bool bEnabled, float32 minLimit, float32 maxLimit )
    {
        _bLimitsEnabled = bEnabled;
        _minLimit       = minLimit;
        _maxLimit       = maxLimit;
        requestRebuild();
    }

    void JointComponent::setSwingLimits( float32 swingLimitNormal, float32 swingLimitPlane )
    {
        _swingLimitNormal = Radians::fromRadians( swingLimitNormal );
        _swingLimitPlane  = Radians::fromRadians( swingLimitPlane );
        requestRebuild();
    }

    void JointComponent::setConnectToWorld( bool bConnectToWorld )
    {
        _bConnectToWorld = bConnectToWorld;
        requestRebuild();
    }

    const RigidBodyComponent* JointComponent::findConnectedBody() const
    {
        if ( _bConnectToWorld )
            return nullptr;
        for ( const GameObject* pObject = getOwner() != nullptr ? getOwner()->getParent() : nullptr; pObject != nullptr; pObject = pObject->getParent() )
        {
            const RigidBodyComponent* pBody = pObject->getComponent<RigidBodyComponent>();
            if ( pBody != nullptr )
                return pBody;
        }
        return nullptr;
    }

    void JointComponent::onRegister( GameObjectManager& manager )
    {
        PhysicsComponent::onRegister( manager );
        registerFixedStep<&JointComponent::onPhysicsFrameBegin>( manager, FixedStepGroup::FrameBegin );
    }

    void JointComponent::onPhysicsFrameBegin( const FixedStepContext& context )
    {
        ScenePhysics& physics = context.getPhysics();
        if ( isSimulated() == false )
        {
            releasePhysics( physics );
            return;
        }
        IPhysicsScene3D* pScene = physics.getScene3D();
        if ( pScene == nullptr )
            return;
        if ( consumeRebuild() )
        {
            releasePhysics( physics );
            _bJointRejected = SW_FALSE; // 값이 바뀌었다 — 거절된 관절도 새 값으로 다시 지어 본다
        }

        const RigidBodyComponent* pBodyA = getOwner()->getComponent<RigidBodyComponent>();
        const RigidBodyComponent* pBodyB = findConnectedBody();
        const PhysicsBodyHandle   bodyA  = pBodyA != nullptr ? pBodyA->getBodyHandle() : PhysicsBodyHandle{};
        const PhysicsBodyHandle   bodyB  = pBodyB != nullptr ? pBodyB->getBodyHandle() : PhysicsBodyHandle{};
        // 이은 바디가 바뀌었거나(다시 지어짐) 사라졌으면 관절을 다시 짓는다. 관절은 이 컴포넌트와, 이은 바디를 지울 때의 백엔드만 지우고 바디는 그
        // 강체 컴포넌트만 지우며 그때 핸들이 바뀐다 — 핸들 비교가 그 경우를 다 잡으므로 프레임마다 백엔드에 묻지 않고 Debug 에서만 확인한다.
        const bool bBodiesChanged = bodyA != _jointBodyA || bodyB != _jointBodyB;
        SW_ASSERT( _joint.isValid() == false || bBodiesChanged || pScene->isJointValid( _joint ) );
        if ( _joint.isValid() && bBodiesChanged )
            releasePhysics( physics );
        if ( bBodiesChanged )
            _bJointRejected = SW_FALSE;
        // 바디가 있는지는 핸들로 안다 — 강체 컴포넌트가 바디를 놓으면 핸들을 비우므로(바디 단계가 관절 단계보다 먼저 돈다) 백엔드에 묻지 않는다.
        if ( _joint.isValid() || _bJointRejected == SW_TRUE || bodyA.isValid() == false )
            return;
        if ( pBodyB != nullptr && bodyB.isValid() == false )
            return; // 부모 바디가 아직 없다 — 다음 프레임
        SW_ASSERT( pScene->isBodyValid( bodyA ) && ( pBodyB == nullptr || pScene->isBodyValid( bodyB ) ) );

        float3     position{};
        quaternion rotation{};
        float3     scale{};
        if ( PhysicsComponent::readWorldPose( *this, position, rotation, scale ) == false )
            return; // 배율 0 — 축을 정할 수 없다(`readWorldPose` 가 알렸다). 배율이 돌아오면 만든다
        PhysicsJointDesc3D desc;
        desc._bodyA   = bodyA;
        desc._bodyB   = bodyB;
        desc._anchor  = position;
        desc._anchorB = position;
        if ( _jointType == PhysicsJointType::Distance && pBodyB != nullptr )
            desc._anchorB = pBodyB->getWorldPosition();
        desc._axis = float3::transform( _axis, rotation ).normalize();
        // Cone 기준 축은 비틀림 축에 수직이어야 한다(Jolt 가 두 축과 그 외적으로 기준 회전을 짓는다). 수직 성분만 남기고(그람-슈미트, 언리얼 구속 틀과 같다),
        // 평행해 남는 것이 없으면 0 축을 넘겨 백엔드가 거절한다.
        const float3 twist            = _axis.normalize();
        const float3 normal           = _jointType == PhysicsJointType::Cone ? ( _normalAxis - twist * _normalAxis.dot( twist ) ).normalizeOr( float3{}, JointComponentInternal::kMinNormalAxisLength ) : _normalAxis;
        desc._normalAxis              = float3::transform( normal, rotation ).normalize();
        desc._motor                   = PhysicsJointMotor{ _motorTarget, _motorMaxForce, _motorMode };
        desc._minLimit                = _minLimit;
        desc._maxLimit                = _maxLimit;
        desc._swingLimitNormal        = _swingLimitNormal.radians();
        desc._swingLimitPlane         = _swingLimitPlane.radians();
        desc._type                    = _jointType;
        desc._bLimitsEnabled          = _bLimitsEnabled;
        desc._bCollideConnectedBodies = _bCollideConnectedBodies;
        _joint                        = pScene->createJoint( desc );
        _jointBodyA                   = bodyA;
        _jointBodyB                   = bodyB;
        _bJointRejected               = _joint.isValid() ? SW_FALSE : SW_TRUE; // 거절은 백엔드가 알렸다 — 값을 고칠 때까지 프레임마다 다시 알리지 않는다
    }

    void JointComponent::releasePhysics( ScenePhysics& physics )
    {
        if ( _joint.isValid() )
        {
            IPhysicsScene3D* pScene = physics.findScene3D();
            if ( pScene != nullptr )
                pScene->destroyJoint( _joint );
        }
        _joint      = PhysicsJointHandle{};
        _jointBodyA = PhysicsBodyHandle{};
        _jointBodyB = PhysicsBodyHandle{};
    }
} // namespace sw
