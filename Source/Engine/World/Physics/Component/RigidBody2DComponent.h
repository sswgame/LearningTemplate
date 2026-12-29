/**
 * @file RigidBody2DComponent.h
 * @brief 2D 강체 하나(XY 평면, Z 축 둘레 회전) — 셰이프(여럿이면 컴파운드)를 데이터로 들고, 바디를 이 컴포넌트의 월드 자세와 맞춥니다. 공통 속성과 몸통은 `RigidBodyBaseComponent` 에 있습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/Component/RigidBodyBaseComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsBodyDesc.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class RigidBody2DComponent
     * @brief 2D 강체입니다(유니티 Rigidbody2D + Collider2D). 셰이프는 이 컴포넌트의 속성입니다 — 둘 이상이면 컴파운드. 3D 판(`RigidBodyComponent`)과 몸통이 같고
     *        자세만 2D 입니다 — 월드 XY 와 Z 축 둘레 각을 바디로 옮기고, 쓸 때는 Z 자리와 다른 축 회전을 그대로 둡니다.
     * @details 바디 종류 · 순간이동 · 명령 규칙은 `RigidBodyBaseComponent` 를 본다.
     */
    REFLECT( Category = "Physics 2D", DisplayName = "Rigid Body 2D", Tooltip = "2D rigid body with its collision shapes", Meta = "Icon=Physics, IconColor=Physics" )
    class SW_API RigidBody2DComponent : public RigidBodyBaseComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 강체 칸(`PhysicsPoseStorageSubsystem`)을 받습니다(`RigidBodyMotion`). */
        explicit RigidBody2DComponent( GameObject& owner );
        ~RigidBody2DComponent() override = default;

        /** @brief 바디 핸들입니다(시작 전 · 꺼짐이면 무효). 질의 결과 · 이벤트의 바디와 비교합니다. */
        PhysicsBodyHandle getBodyHandle() const { return _motion.getBodyHandle(); }
        /** @brief 바디가 사는 2D 씬입니다(없으면 nullptr). */
        IPhysicsScene2D* findScene() const { return _motion.findScene(); }

        const vector<PhysicsShapeDesc2D>& getShapes() const { return _listShape; }
        /** @brief 셰이프를 바꿉니다(바디를 다시 짓는다). */
        void setShapes( const vector<PhysicsShapeDesc2D>& listShape );
        /** @brief 셰이프 하나로 바꿉니다. */
        void setShape( const PhysicsShapeDesc2D& shape );

        /** @brief 이번 프레임 동안 힘을 줍니다(무게 중심, 뉴턴). 프레임의 스텝마다 듭니다. */
        void addForce( const float2& force ) { _motion.addForce( force ); }
        /** @brief 충격량을 줍니다(무게 중심, 뉴턴초). 다음 스텝에 한 번 듭니다. */
        void addImpulse( const float2& impulse ) { _motion.addImpulse( impulse ); }
        /** @brief 이번 프레임 동안 토크를 줍니다. */
        void addTorque( float32 torque ) { _motion.addTorque( torque ); }
        /** @brief 선속도를 정합니다(다음 물리 프레임에). */
        void setLinearVelocity( const float2& velocity ) { _motion.setLinearVelocity( velocity ); }
        /** @brief 각속도를 정합니다. */
        void setAngularVelocity( float32 velocity ) { _motion.setAngularVelocity( velocity ); }
        /** @brief 잠든 바디를 깨웁니다. */
        void wake() { _motion.wake(); }
        /** @brief 이번 프레임 동안 표면이 흐르는 속도를 더합니다(컨베이어). 2D 는 바디 X 축 성분만 납니다(`Box2DPhysicsScene::setBodySurfaceVelocity`). */
        void addSurfaceVelocity( const float2& velocity ) { _motion.addSurfaceVelocity( velocity ); }
        /** @brief 마지막 스텝 뒤의 선속도입니다. */
        float2 getLinearVelocity() const { return _motion.getLinearVelocity(); }
        /** @brief 마지막 스텝 뒤의 각속도입니다. */
        float32 getAngularVelocity() const { return _motion.getAngularVelocity(); }
        /** @brief 바디의 질량(kg)입니다(바디가 없으면 0). */
        float32 getBodyMass() const { return _motion.getBodyMass(); }
        /** @brief 바디가 잠들었는지입니다. */
        bool isSleeping() const { return _motion.isSleeping(); }
        /** @brief 상태 해시에 트랜스폼과, 동적 바디면 선속도 · 각속도를 접습니다. */
        void hashCombineState( Hasher& inoutBuilder ) const override;
        /** @brief 움직이는 동적 바디의 선속도 · 각속도입니다(언리얼 `FRepMovement` 자리 — 자세는 트랜스폼이 싣는다). 멈춘 바디 · 정적 · 키네마틱은 쓰는 것이 없다. */
        SW_DECLARE_STATE_IO_IN_PLACE();
        /** @brief 보간하는 두 자세 · 키네마틱 목표 · 읽어 둔 월드 자리를 옮깁니다 — 바디는 물리 씬이 옮긴다(`ScenePhysicsSubsystem::onWorldOriginShifted`). */
        void onWorldOriginShifted( const float3& delta ) override { _motion.applyWorldOffset( delta ); }
        /** @brief 자기 오브젝트가 링크를 넘었으면 동적 바디의 선속도 · 각속도를 돌립니다(3D 판과 같다 — XY 평면 성분만 남긴다). */
        void onLinkTraversed( const GameObject& traveler, const SceneLinkTransform& link ) override;

    protected:
        /** @brief 동적 바디면 선속도 · 각속도를 0 으로 줍니다. */
        void resetMotion() override { _motion.resetMotion(); }
        /** @brief 쓰는 고정 스텝 그룹마다 메서드를 등록합니다(`registerFixedStep`). */
        void onRegister( GameObjectManager& manager ) override;
        void onPhysicsFrameBegin( const FixedStepContext& context );
        void onPrePhysicsStep( const FixedStepContext& context );
        /** @brief 3D 와 같은 창구입니다. 2D 씬은 시뮬레이션 상태를 뜨지 못해 지금은 싣는 것이 없다(`RigidBodyMotion::serializeStepState`). */
        void serializeStepState( StateIO& io ) override { _motion.serializeStepState( io ); }
        void onPhysicsFrameEnd( const FixedStepContext& context ) { _motion.endFrame( context ); }
        void releasePhysics( ScenePhysicsSubsystem& physics ) override { _motion.releaseBody( physics ); }

    private:
        PROPERTY( Category = "Body", Tooltip = "Collision shapes; more than one makes a compound body" )
        vector<PhysicsShapeDesc2D> _listShape{ PhysicsShapeDesc2D{} };

        PROPERTY( Transient )
        RigidBodyMotion<PhysicsDimension2D> _motion; ///< 바디 몸통(강체 칸 · 키네마틱 목표 · 읽어 둔 월드 자세)
    };
} // namespace sw
