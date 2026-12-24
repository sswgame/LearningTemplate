/**
 * @file JointBaseComponent.h
 * @brief 3D(`JointComponent`) · 2D(`Joint2DComponent`) 관절의 공통 속성과 짓기 · 놓기 몸통입니다.
 * @details 강체(`RigidBodyBaseComponent`)와 같은 까닭으로 기반은 템플릿이 아닌 반사 클래스다(`REFLECT` 는 클래스 템플릿을 받지 않는다). 차원마다 다른 몸통은
 *          보호 템플릿 함수로 두고 정의는 `JointBaseComponent.inl` 에 있다(두 관절 .cpp 만 include 한다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Physics/Component/PhysicsComponent.h"
#include "Engine/World/Physics/PhysicsBodyType.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class JointBaseComponent
     * @brief 관절 종류 · 한계 · 모터 · 바디 고르기와 관절 핸들입니다. 축 · 스윙 한계처럼 차원 형식인 값은 각 컴포넌트에 있습니다.
     * @details 바디 A 는 이 오브젝트의 강체, 바디 B 는 부모 사슬에서 가장 가까운 강체를 가진 오브젝트입니다(`_bConnectToWorld` 면 월드).
     *          Pulley 만 다릅니다 — 바디 A · B 는 강체를 가진 첫 · 둘째 자식이고, 자식이 하나면 B 는 월드(윈치)입니다.
     *          두 바디가 생긴 뒤 첫 물리 프레임에 만들고, 어느 바디든 바뀌거나 사라지면 다시 짓습니다. 백엔드가 거절한 값은 값 · 바디가 바뀔 때까지 다시 짓지 않습니다.
     */
    REFLECT( Abstract, Category = "Physics", DisplayName = "Joint Base", Tooltip = "Base of the 3D and 2D joint components" )
    class SW_API JointBaseComponent : public PhysicsComponent
    {
    public:
        REFLECT_BODY();

        explicit JointBaseComponent( GameObject& owner );
        ~JointBaseComponent() override = default;

        /** @brief 관절 핸들입니다(아직 없으면 무효). */
        PhysicsJointHandle getJointHandle() const { return _joint; }
        PhysicsJointType   getJointType() const { return _jointType; }
        void               setJointType( PhysicsJointType type );
        /** @brief 한계를 바꿉니다(다음 물리 프레임에 관절을 다시 짓는다). */
        void setLimits( bool bEnabled, float32 minLimit, float32 maxLimit );
        void setConnectToWorld( bool bConnectToWorld );

    protected:
        /** @brief 차원 @p TDimension 씬에서 지금 관절 자리(Hinge 각 · Slider 거리 · Distance 길이)를 읽습니다. 씬 · 관절이 없으면 0 입니다. */
        template <typename TDimension>
        float32 getSceneJointPosition() const;
        /** @brief 모터 값을 적고, 관절이 있으면 바로 넣습니다. */
        template <typename TDimension>
        void applyMotor( PhysicsMotorMode mode, float32 target, float32 maxForce );
        /** @brief 관절을 지우고 지은 바디를 비웁니다(다음 바디 비교가 거절 표시를 푼다). */
        template <typename TDimension>
        void destroyJoint( ScenePhysicsSubsystem& physics );
        /**
         * @brief 물리 프레임 시작의 관절 갱신입니다. 시뮬레이션 밖이면 놓고, 바디가 바뀌었으면 다시 짓습니다.
         * @param makeDesc `( position, rotation, pBodyA, pBodyB ) -> 차원 관절 서술자` — 자리 · 축만 채운다. 바디 · 종류 · 한계 · 모터는 여기서 채운다.
         */
        template <typename TDimension, typename TBody, typename TMakeDesc>
        void updateJoint( ScenePhysicsSubsystem& physics, TMakeDesc&& makeDesc );
        /** @brief 도르래의 @p index 번째(0 = A, 1 = B) 짐입니다. 강체 @p TBody 를 가진 자식을 차례로 센다. 없으면 nullptr 입니다. */
        template <typename TBody>
        const TBody* findPulleyLoadBody( uint32 index ) const;

    private:
        /** @brief 바디 B — 부모 사슬에서 가장 가까운 강체 @p TBody 입니다. 없거나 월드에 이으면 nullptr 입니다. */
        template <typename TBody>
        const TBody* findConnectedBody() const;

    private:
        PROPERTY( Category = "Joint", Tooltip = "Fixed, Hinge, Cone (swing-twist, 3D only), Distance, Slider or Pulley (3D only, loads are children)" )
        PhysicsJointType _jointType{ PhysicsJointType::Hinge };
        PROPERTY( Category = "Joint", Tooltip = "Hinge angle (-pi..0) / slider distance / distance length / cone twist lower limit (-pi..pi)" )
        float32 _minLimit{ 0.0f };
        PROPERTY( Category = "Joint", Tooltip = "Upper limit (hinge 0..pi, above the lower limit)" )
        float32 _maxLimit{ 0.0f };
        PROPERTY( Category = "Motor", Tooltip = "Off, Velocity or Position" )
        PhysicsMotorMode _motorMode{ PhysicsMotorMode::Off };
        PROPERTY( Category = "Motor", Tooltip = "Target velocity or position" )
        float32 _motorTarget{ 0.0f };
        PROPERTY( Category = "Motor", Min = 0.0, Tooltip = "Largest force / torque the motor applies" )
        float32 _motorMaxForce{ 0.0f };
        PROPERTY( Transient )
        PhysicsJointHandle _joint;
        PROPERTY( Transient )
        PhysicsBodyHandle _jointBodyA; ///< 관절을 만들 때의 바디(바뀌면 다시 짓는다)
        PROPERTY( Transient )
        PhysicsBodyHandle _jointBodyB;
        PROPERTY( Category = "Joint", Tooltip = "Hinge / slider / distance limits are applied" )
        uint8 _bLimitsEnabled : 1;
        PROPERTY( Category = "Joint", Tooltip = "The two connected bodies collide with each other" )
        uint8 _bCollideConnectedBodies : 1;
        PROPERTY( Category = "Joint", Tooltip = "Connect to the world instead of the parent's body" )
        uint8 _bConnectToWorld : 1;
        PROPERTY( Transient )
        uint8 _bJointRejected : 1; ///< 백엔드가 이 값을 거절했다(오류를 냈다) — 값 · 바디가 바뀔 때까지 다시 짓지 않는다
    };
} // namespace sw
