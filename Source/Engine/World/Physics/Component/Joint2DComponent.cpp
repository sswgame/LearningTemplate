#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Physics/Component/JointBaseComponent.h"
#include "Engine/World/Physics/Component/JointBaseComponent.inl"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"
#include "Engine/World/Physics/PhysicsBodyType.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class Joint2DComponent
     * @brief 2D 관절입니다(유니티 Joint2D). Cone 은 없습니다(평면에는 스윙이 없다 — 고르면 만들 때 오류 한 번, 설정이 바뀔 때까지 다시 만들지 않는다). Hinge 축은 늘 Z 이고 `_axis` 의 XY 는 Slider 의 축입니다.
     * @details 바디 A 는 이 오브젝트의 `RigidBody2DComponent`, 바디 B 는 부모 사슬에서 가장 가까운 `RigidBody2DComponent` 를 가진 오브젝트입니다
     *          (`_bConnectToWorld` 면 월드). 관절 자리는 이 컴포넌트의 월드 자리, 축은 이 컴포넌트의 회전으로 돌린 `_axis` 입니다.
     *          종류 · 한계 · 모터와 짓기 · 놓기는 `JointBaseComponent` 가 3D 와 함께 든다.
     */
    REFLECT( Category = "Physics 2D", DisplayName = "Joint 2D", Tooltip = "Connects this object's 2D rigid body to the parent's 2D body (or the world)" )
    class Joint2DComponent : public JointBaseComponent
    {
    public:
        REFLECT_BODY();

        explicit Joint2DComponent( GameObject& owner )
            : JointBaseComponent{ owner }
        {
        }
        ~Joint2DComponent() override = default;

        /** @brief Hinge 면 지금 각, Slider 면 지금 거리, Distance 면 지금 길이입니다. */
        float32 getJointPosition() const { return getSceneJointPosition<PhysicsDimension2D>(); }
        /** @brief 모터를 바꿉니다(Hinge · Slider · Distance). 관절이 있으면 바로 듭니다. */
        void setMotor( PhysicsMotorMode mode, float32 target, float32 maxForce ) { applyMotor<PhysicsDimension2D>( mode, target, maxForce ); }

    protected:
        /** @brief 쓰는 고정 스텝 그룹마다 메서드를 등록합니다(`registerFixedStep`). */
        void onRegister( GameObjectManager& manager ) override;
        void onPhysicsFrameBegin( const FixedStepContext& context );
        void releasePhysics( ScenePhysicsSubsystem& physics ) override { destroyJoint<PhysicsDimension2D>( physics ); }

    private:
        PROPERTY( Category = "Joint", Tooltip = "Slider axis in this component's space (XY)" )
        float2 _axis{ 1.0f, 0.0f };
    };

    void Joint2DComponent::onRegister( GameObjectManager& manager )
    {
        PhysicsComponent::onRegister( manager );
        registerFixedStep<&Joint2DComponent::onPhysicsFrameBegin>( manager, FixedStepGroup::FrameBegin );
    }

    void Joint2DComponent::onPhysicsFrameBegin( const FixedStepContext& context )
    {
        updateJoint<PhysicsDimension2D, RigidBody2DComponent>( context.getPhysics(), [this]( const float3& position, const quaternion& rotation, const RigidBody2DComponent* /*pBodyA*/, const RigidBody2DComponent* pBodyB )
        {
            PhysicsJointDesc2D desc;
            desc._anchor  = float2{ position._x, position._y };
            desc._anchorB = desc._anchor;
            if ( getJointType() == PhysicsJointType::Distance && pBodyB != nullptr )
                desc._anchorB = float2{ pBodyB->getWorldPosition()._x, pBodyB->getWorldPosition()._y };
            const float3 axis = float3::transform( float3::fromPlanar( _axis ), rotation );
            desc._axis        = float2{ axis._x, axis._y }.normalized();
            return desc;
        } );
    }
} // namespace sw

#include "Joint2DComponent.cpp.gen.inl"
