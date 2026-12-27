#include "pch.h"

#include "Engine/World/Physics/Component/JointComponent.h"

#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Physics/Component/JointBaseComponent.inl"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

namespace sw
{
    namespace
    {
        struct JointComponentInternal
        {
            /** @brief Cone 기준 축의 수직 성분이 이보다 짧으면 비틀림 축과 평행하다고 본다(단위 축 기준). */
            static constexpr float32 kMinNormalAxisLength = MathUtil::kCoarseEpsilon;
        };
    } // namespace

    float32 JointComponent::getJointPosition() const
    {
        return getSceneJointPosition<PhysicsDimension3D>();
    }

    void JointComponent::setMotor( PhysicsMotorMode mode, float32 target, float32 maxForce )
    {
        applyMotor<PhysicsDimension3D>( mode, target, maxForce );
    }

    void JointComponent::setSwingLimits( float32 swingLimitNormal, float32 swingLimitPlane )
    {
        _swingLimitNormal = Radians::fromRadians( swingLimitNormal );
        _swingLimitPlane  = Radians::fromRadians( swingLimitPlane );
        requestRebuild();
    }

    void JointComponent::setRopeLength( float32 length )
    {
        const ScenePhysicsSubsystem* const pPhysics = findScenePhysics();
        IPhysicsScene3D* const             pScene   = pPhysics != nullptr ? pPhysics->findScene<PhysicsDimension3D>() : nullptr;
        if ( pScene != nullptr && getJointHandle().isValid() )
            pScene->setPulleyLength( getJointHandle(), length );
    }

    const RigidBodyComponent* JointComponent::findPulleyLoad( uint32 index ) const
    {
        return findPulleyLoadBody<RigidBodyComponent>( index );
    }

    bool JointComponent::tryComputePulleyWheelPoint( uint32 index, float3& outPoint ) const
    {
        float3     position{};
        quaternion rotation{};
        float3     scale{};
        if ( readWorldPose( *this, position, rotation, scale ) == false )
            return false;
        outPoint = computeWheelPoint( position, rotation, index );
        return true;
    }

    void JointComponent::onRegister( GameObjectManager& manager )
    {
        PhysicsComponent::onRegister( manager );
        registerFixedStep<&JointComponent::onPhysicsFrameBegin>( manager, FixedStepGroup::FrameBegin );
    }

    void JointComponent::onPhysicsFrameBegin( const FixedStepContext& context )
    {
        updateJoint<PhysicsDimension3D, RigidBodyComponent>( context.getPhysics(), [this]( const float3& position, const quaternion& rotation, const RigidBodyComponent* pBodyA, const RigidBodyComponent* pBodyB )
        {
            const PhysicsJointType type = getJointType();
            PhysicsJointDesc3D     desc;
            desc._anchor  = position;
            desc._anchorB = position;
            if ( type == PhysicsJointType::Distance && pBodyB != nullptr )
                desc._anchorB = pBodyB->getWorldPosition();
            if ( type == PhysicsJointType::Pulley )
            {
                // 로프는 짐의 중심에서 바퀴 점을 지난다. 짐 B 가 없으면(윈치) B 쪽 로프는 길이 0 이다.
                desc._fixedPointA = computeWheelPoint( position, rotation, 0 );
                desc._fixedPointB = pBodyB != nullptr ? computeWheelPoint( position, rotation, 1 ) : desc._fixedPointA;
                desc._anchor      = pBodyA->getWorldPosition();
                desc._anchorB     = pBodyB != nullptr ? pBodyB->getWorldPosition() : desc._fixedPointA;
            }
            desc._axis = float3::transform( _axis, rotation ).normalized();
            // Cone 기준 축은 비틀림 축에 수직이어야 한다(Jolt 가 두 축과 그 외적으로 기준 회전을 짓는다). 수직 성분만 남기고(그람-슈미트, 언리얼 구속 틀과 같다),
            // 평행해 남는 것이 없으면 0 축을 넘겨 백엔드가 거절한다.
            const float3 twist     = _axis.normalized();
            const float3 normal    = type == PhysicsJointType::Cone ? ( _normalAxis - twist * _normalAxis.dot( twist ) ).normalizedOr( float3{}, JointComponentInternal::kMinNormalAxisLength ) : _normalAxis;
            desc._normalAxis       = float3::transform( normal, rotation ).normalized();
            desc._swingLimitNormal = _swingLimitNormal.radians();
            desc._swingLimitPlane  = _swingLimitPlane.radians();
            return desc;
        } );
    }

    void JointComponent::releasePhysics( ScenePhysicsSubsystem& physics )
    {
        destroyJoint<PhysicsDimension3D>( physics );
    }
} // namespace sw
