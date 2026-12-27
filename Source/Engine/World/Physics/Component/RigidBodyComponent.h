/**
 * @file RigidBodyComponent.h
 * @brief 3D 강체 하나 — 셰이프(여럿이면 컴파운드)를 데이터로 들고, 바디를 이 컴포넌트의 월드 자세와 맞춥니다. 공통 속성과 몸통은 `RigidBodyBaseComponent` 에 있습니다.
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
#include "Engine/World/Physics/PhysicsFieldSample.h"
#include "Engine/World/Physics/Scene/ISocketPhysicsBody.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class RigidBodyComponent;

    /**
     * @class RigidBodySocketPhysics
     * @brief 강체 컴포넌트가 소켓 부착에 보이는 얼굴입니다(리플렉션 컴포넌트는 기반 하나). 붙은 동안은 키네마틱(손을 따르는 히트박스), 떼면 동적 +
     *        시작 속도, 되돌아가면 다시 키네마틱입니다.
     */
    class SW_API RigidBodySocketPhysics final : public ISocketPhysicsBody
    {
    public:
        explicit RigidBodySocketPhysics( RigidBodyComponent& owner );

        void               beginPhysics( const float4x4& worldTransform, const float3& linearVelocity ) override;
        void               endPhysics() override;
        [[nodiscard]] bool tryGetBodyWorldTransform( float4x4& outWorldTransform ) const override;

    private:
        RigidBodyComponent& _owner;
    };

    /**
     * @class RigidBodyComponent
     * @brief 3D 강체입니다(유니티 Rigidbody + Collider · 언리얼 바디 인스턴스를 든 프리미티브). 셰이프는 이 컴포넌트의 속성입니다 — 둘 이상이면 컴파운드.
     * @details 바디 종류 · 순간이동 · 명령 규칙은 `RigidBodyBaseComponent` 와 같다. 3D 만 있는 것은 물리 필드(부력 · 흐름), 소켓 부착, 스트리밍 바닥 · 범위, 정적 베이크 바디다.
     */
    REFLECT( Category = "Physics", DisplayName = "Rigid Body", Tooltip = "3D rigid body with its collision shapes", Meta = "Icon=Physics, IconColor=Physics" )
    class SW_API RigidBodyComponent : public RigidBodyBaseComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( RigidBodyComponent ); ///< 물이 부력 컴포넌트 없는 강체를 훑는다(`WaterBodyComponent::applyFloatingBodies`)

        /** @brief 강체 칸(`PhysicsPoseStorageSubsystem`)을 받습니다(`RigidBodyMotion`). */
        explicit RigidBodyComponent( GameObject& owner );
        ~RigidBodyComponent() override = default;

        /** @brief 바디 핸들입니다(시작 전 · 꺼짐이면 무효). 질의 결과 · 이벤트의 바디와 비교합니다. */
        PhysicsBodyHandle getBodyHandle() const { return _motion.getBodyHandle(); }
        /** @brief 바디가 사는 3D 씬입니다(없으면 nullptr). */
        IPhysicsScene3D* findScene() const { return _motion.findScene(); }
        /**
         * @brief 동적 바디가 @p scene 에 살아 있으면 핸들 @p outBody 와 지금 자세를 냅니다. 아니면(정적 · 키네마틱 · 바디 없음) false 입니다.
         * @details 같은 오브젝트에서 스텝마다 힘을 거는 컴포넌트(부력 · 배)가 스텝 앞에서 이 한 번으로 확인한다.
         */
        [[nodiscard]] bool tryGetDynamicBodyPose( const IPhysicsScene3D& scene, PhysicsBodyHandle& outBody, float3& outPosition, quaternion& outRotation ) const;

        const vector<PhysicsShapeDesc3D>& getShapes() const { return _listShape; }
        /** @brief 셰이프를 바꿉니다(바디를 다시 짓는다). */
        void setShapes( const vector<PhysicsShapeDesc3D>& listShape );
        /** @brief 셰이프 하나로 바꿉니다. */
        void setShape( const PhysicsShapeDesc3D& shape );

        /** @brief 이번 프레임 동안 힘을 줍니다(무게 중심, 뉴턴). 프레임의 스텝마다 듭니다. */
        void addForce( const float3& force ) { _motion.addForce( force ); }
        /** @brief 충격량을 줍니다(무게 중심, 뉴턴초). 다음 스텝에 한 번 듭니다. */
        void addImpulse( const float3& impulse ) { _motion.addImpulse( impulse ); }
        /** @brief 이번 프레임 동안 토크를 줍니다. */
        void addTorque( const float3& torque ) { _motion.addTorque( torque ); }
        /** @brief 선속도를 정합니다(다음 물리 프레임에). */
        void setLinearVelocity( const float3& velocity ) { _motion.setLinearVelocity( velocity ); }
        /** @brief 각속도를 정합니다. */
        void setAngularVelocity( const float3& velocity ) { _motion.setAngularVelocity( velocity ); }
        /** @brief 잠든 바디를 깨웁니다. */
        void wake() { _motion.wake(); }
        /** @brief 이번 프레임 동안 표면이 흐르는 속도를 더합니다(컨베이어). 닿은 동적 바디를 마찰로 실어 나르고, 프레임마다 다시 부릅니다. */
        void addSurfaceVelocity( const float3& velocity ) { _motion.addSurfaceVelocity( velocity ); }
        /** @brief 마지막 스텝 뒤의 선속도입니다. */
        float3 getLinearVelocity() const { return _motion.getLinearVelocity(); }
        /** @brief 마지막 스텝 뒤의 각속도입니다. */
        float3 getAngularVelocity() const { return _motion.getAngularVelocity(); }
        /** @brief 바디의 질량(kg)입니다(바디가 없으면 0). */
        float32 getBodyMass() const { return _motion.getBodyMass(); }
        /**
         * @brief 이번 게임 프레임에 받는 물리 필드를 얹습니다(여러 지역이면 합친다). 움직이는 바디만 쓴다 — 중력 배율 · 가속 · 흐름 쪽 저항 · 부력을 스텝마다 힘으로 준다.
         * @details 부력은 자기 재질의 밀도(`PhysicsMaterialDef::_density`, 물 1000)와 유체 밀도를 견준다 — 나무는 뜨고 돌은 가라앉는다. 물리 프레임이 시작할 때 모은 값을
         *          그 프레임의 필드로 옮기고 비우므로 프레임마다 다시 받아야 이어진다(`CharacterControllerComponent::applyPhysicsField` 와 같은 규칙). 아무 스레드에서 불러도 된다.
         */
        void applyPhysicsField( const PhysicsFieldSample& sample );
        /** @brief 지난 물리 프레임에 쓴 필드입니다(진단 · 감시 값). */
        const PhysicsFieldSample& getPhysicsField() const { return _frameField; }
        /** @brief 이 바디 재질의 상대 밀도(물 = 1)입니다. 설정에 재질이 없으면 1 입니다(이름 검증이 따로 알린다). */
        float32 computeRelativeDensity( const ScenePhysicsSubsystem& physics ) const;
        /** @brief 바디가 잠들었는지입니다. */
        bool isSleeping() const { return _motion.isSleeping(); }
        /** @brief 소켓 부착이 물리로 뗄 때 쓰는 얼굴입니다(`SocketAttachmentComponent` 가 같은 오브젝트의 강체를 찾아 건다). */
        ISocketPhysicsBody& getSocketPhysicsBody() { return _socketPhysics; }
        /** @brief 상태 해시에 트랜스폼과 선속도 · 각속도를 접습니다. */
        void hashCombineState( Hasher& inoutBuilder ) const override;
        /** @brief 움직이는 동적 바디의 선속도 · 각속도입니다(언리얼 `FRepMovement` 자리 — 자세는 트랜스폼이 싣는다). 멈춘 바디 · 정적 · 키네마틱은 쓰는 것이 없다. */
        SW_DECLARE_STATE_IO_IN_PLACE();
        /** @brief 셰이프를 덮는 월드 상자입니다 — 메시 없이 충돌만 있는 바닥 · 벽도 자기 크기만큼 스트리밍된다. 메시 에셋에서 점을 채우는 셰이프(`_meshPath`)는 잴 점이 없어 뺀다(그 메시를 그리는 컴포넌트가 낸다). */
        bool tryComputeStreamingBounds( AABB& outBox ) const override;
        /** @brief 보간하는 두 자세와 키네마틱 목표를 옮깁니다 — 바디는 물리 씬이 옮긴다(`ScenePhysicsSubsystem::onWorldOriginShifted`). */
        void onWorldOriginShifted( const float3& delta ) override { _motion.applyWorldOffset( delta ); }
        /** @brief 자기 오브젝트가 링크를 넘었으면 동적 바디의 선속도 · 각속도를 돌립니다(자리는 순간이동이 옮긴다). */
        void onLinkTraversed( const GameObject& traveler, const SceneLinkTransform& link ) override;

    protected:
        /** @brief 동적 바디면 선속도 · 각속도를 0 으로 줍니다(정적 · 키네마틱은 트랜스폼이 운동이다). */
        void resetMotion() override { _motion.resetMotion(); }
        /** @brief 동적 바디만 바닥 없이 떨어진다. */
        bool needsStreamingFloor() const override { return getBodyType() == PhysicsBodyType::Dynamic; }
        /** @brief 바디의 셰이프 전부입니다(동적 바디가 쓰지 못하는 삼각 메시는 빼고). */
        void collectStreamingFloorShapes( const float3& scale, vector<PhysicsShapeDesc3D>& outListShape ) const override;
        /** @brief 쓰는 고정 스텝 그룹마다 메서드를 등록합니다(`registerFixedStep`). */
        void onRegister( GameObjectManager& manager ) override;
        void onPhysicsFrameBegin( const FixedStepContext& context );
        void onPrePhysicsStep( const FixedStepContext& context );
        /** @brief 키네마틱 바디의 이동 출발 자세를 키에서 되돌린 바디 자세로 맞춥니다(트랜스폼에서 다시 지은 바디는 이미 옮긴 목표에서 출발해 첫 스텝이 기록과 갈렸다). */
        void onSimulationStateRestored( ScenePhysicsSubsystem& physics ) override;
        /** @brief 보간하는 두 스텝 자세를 리플레이 키에 싣고 되읽습니다(`RigidBodyMotion::serializeStepState`). */
        void serializeStepState( StateIO& io ) override { _motion.serializeStepState( io ); }
        void onPhysicsFrameEnd( const FixedStepContext& context ) { _motion.endFrame( context ); }
        void releasePhysics( ScenePhysicsSubsystem& physics ) override { _motion.releaseBody( physics ); }
        /** @brief 정적이고 트리거가 아니면 지금 자리의 바디 서술자 하나를 냅니다(바디를 만들 때와 같은 서술자). */
        void appendStaticBodies3D( const ScenePhysicsSubsystem& physics, vector<PhysicsBodyDesc3D>& outListBody ) const override;

    private:
        /** @brief 이번 물리 프레임의 필드가 이 스텝에 바디에 줄 힘입니다(중력 배율의 차이 · 가속 · 부력 · 흐름 쪽 저항). */
        float3 computeFieldForce( const ScenePhysicsSubsystem& physics, IPhysicsScene3D& scene, float32 fixedDeltaTime ) const;

    private:
        PROPERTY( Category = "Body", Tooltip = "Collision shapes; more than one makes a compound body" )
        vector<PhysicsShapeDesc3D> _listShape{ PhysicsShapeDesc3D{} };

        PROPERTY( Transient )
        RigidBodyMotion<PhysicsDimension3D> _motion; ///< 바디 몸통(강체 칸 · 키네마틱 목표 · 읽어 둔 월드 자세)
        PROPERTY( Transient )
        RigidBodySocketPhysics _socketPhysics;
        PROPERTY( Transient )
        PhysicsFieldSample _pendingField; ///< 이번 게임 프레임에 모인 물리 필드 — 명령과 같은 칸 잠금(`RigidBodyMotion::getCommandLock`) 아래다
        PROPERTY( Transient )
        PhysicsFieldSample _frameField; ///< 이번 물리 프레임의 필드(`onPhysicsFrameBegin` 이 옮긴다)
    };
} // namespace sw
