/**
 * @file JointComponent.h
 * @brief 3D 관절 — 이 오브젝트의 강체를 부모 쪽 강체(또는 월드)에 잇습니다. 자리 · 축은 이 컴포넌트의 월드 자세에서 나옵니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"

#include "Engine/World/Physics/Component/JointBaseComponent.h"
#include "Engine/World/Physics/PhysicsBodyType.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class RigidBodyComponent;

    /**
     * @class JointComponent
     * @brief 3D 관절입니다(유니티 Joint · 언리얼 PhysicsConstraintComponent). 두 바디를 데이터로 고릅니다 — 다른 오브젝트를 이름으로 가리키지 않습니다.
     * @details 바디 A 는 이 오브젝트의 `RigidBodyComponent`, 바디 B 는 부모 사슬에서 가장 가까운 `RigidBodyComponent` 를 가진 오브젝트입니다
     *          (`_bConnectToWorld` 면 월드). 관절 자리는 이 컴포넌트의 월드 자리, 축은 이 컴포넌트의 회전으로 돌린 `_axis` · `_normalAxis` 입니다.
     *          두 바디가 생긴 뒤 첫 물리 프레임에 만들고, 어느 바디든 사라지면 다시 만들 때까지 기다립니다.
     */
    REFLECT( Category = "Physics", DisplayName = "Joint", Tooltip = "Connects this object's rigid body to the parent's body (or the world)" )
    class SW_API JointComponent : public JointBaseComponent
    {
    public:
        REFLECT_BODY();

        explicit JointComponent( GameObject& owner )
            : JointBaseComponent{ owner }
        {
        }
        ~JointComponent() override = default;

        /** @brief Hinge 면 지금 각, Slider 면 지금 거리, Distance · Pulley 면 지금 길이(Pulley 는 양쪽 로프의 합)입니다. */
        FUNCTION( Watch = "Joint.Position", Tooltip = "Hinge angle (rad), slider distance, distance or rope length of the first joint" )
        float32 getJointPosition() const;
        /** @brief Pulley 의 로프 최대 길이(m)를 바꿉니다(윈치). 관절이 없으면 아무 일도 하지 않습니다 — 다시 지으면 저작 길이라 감는 쪽이 계속 줍니다. */
        void setRopeLength( float32 length );
        /** @brief Pulley 의 @p index 번째(0 = A, 1 = B) 짐입니다. 없으면 nullptr 입니다. */
        const RigidBodyComponent* findPulleyLoad( uint32 index ) const;
        /** @brief Pulley 의 @p index 번째(0 = A, 1 = B) 바퀴 점(월드)입니다. 로프 그림이 지나는 점입니다. 배율이 0 이면 false 입니다. */
        [[nodiscard]] bool tryComputePulleyWheelPoint( uint32 index, float3& outPoint ) const;
        /** @brief 모터를 바꿉니다(Hinge · Slider · Distance). 관절이 있으면 바로 듭니다. */
        void setMotor( PhysicsMotorMode mode, float32 target, float32 maxForce );
        /** @brief Cone 의 스윙 한계를 바꿉니다. */
        void setSwingLimits( float32 swingLimitNormal, float32 swingLimitPlane );

    protected:
        /** @brief 쓰는 고정 스텝 그룹마다 메서드를 등록합니다(`registerFixedStep`). */
        void onRegister( GameObjectManager& manager ) override;
        void onPhysicsFrameBegin( const FixedStepContext& context );
        void releasePhysics( ScenePhysicsSubsystem& physics ) override;

    private:
        /** @brief 관절 자세 (@p position, @p rotation) 에서 본 @p index 번째 바퀴 점입니다(배율은 보지 않는다). */
        float3 computeWheelPoint( const float3& position, const quaternion& rotation, uint32 index ) const
        {
            return position + float3::transform( index == 0 ? _pulleyPointA : _pulleyPointB, rotation );
        }

    private:
        PROPERTY( Category = "Joint", Tooltip = "Hinge axis / slider axis / twist axis, in this component's space" )
        float3 _axis{ 0.0f, 1.0f, 0.0f };
        PROPERTY( Category = "Joint", Tooltip = "Cone: reference axis, in this component's space; only its part perpendicular to the twist axis is used and it must not be parallel" )
        float3 _normalAxis{ 1.0f, 0.0f, 0.0f };
        PROPERTY( Category = "Joint", Min = 0.0, Tooltip = "Cone: swing half angle around the normal axis" )
        Radians _swingLimitNormal{ Radians::fromRadians( 0.5f ) };
        PROPERTY( Category = "Joint", Min = 0.0, Tooltip = "Cone: swing half angle around the third axis" )
        Radians _swingLimitPlane{ Radians::fromRadians( 0.5f ) };
        PROPERTY( Category = "Joint", Units = "m", Tooltip = "Pulley: wheel point of load A, in this component's space (scale ignored)" )
        float3 _pulleyPointA{ -1.0f, 0.0f, 0.0f };
        PROPERTY( Category = "Joint", Units = "m", Tooltip = "Pulley: wheel point of load B, in this component's space (scale ignored)" )
        float3 _pulleyPointB{ 1.0f, 0.0f, 0.0f };
    };
} // namespace sw
