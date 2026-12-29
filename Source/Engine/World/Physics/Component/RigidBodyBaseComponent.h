/**
 * @file RigidBodyBaseComponent.h
 * @brief 3D · 2D 강체 컴포넌트의 공통 기반입니다. 차원과 상관없는 속성(바디 종류 · 레이어 · 재질 · 질량 · 감쇠 · 중력 배율 · 깃발)과 차원을 템플릿 인자로 받는 몸통(`RigidBodyMotion`)을 둡니다.
 * @details 언리얼은 3D 하나라 프리미티브의 `FBodyInstance` 한 벌이고, 유니티는 `Rigidbody` · `Rigidbody2D` 가 따로이면서 API 이름(AddForce · velocity · isKinematic)이 같다.
 *          여기는 유니티처럼 형식은 둘로 두고(벡터 · 회전 형식이 다르다) 몸통은 한 벌이다. 기반을 템플릿으로 두지 않는 까닭은 리플렉션이다. `REFLECT` 는 클래스
 *          템플릿을 받지 않고(`AstVisitor::onStructDeclaration` 앞의 `REFLECTClassTemplateNot`), 반사되지 않은 기반을 끼우면 부모 사슬이 끊겨 기반의 `PROPERTY` 와 `TypeCastUtil::castTo` 가 사라진다
 *          (`MemberCollector::collectBase`). 그래서 속성은 이 반사 기반에 두고, 차원 형식을 쓰는 상태와 일은 컴포넌트가 멤버로 드는 `RigidBodyMotion<TDimension>` 에 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Physics/Asset/PhysicsAsset.h"
#include "Engine/World/Physics/Component/PhysicsComponent.h"
#include "Engine/World/Physics/IPhysicsSceneFwd.h"
#include "Engine/World/Physics/PhysicsBodyDesc.h"
#include "Engine/World/Physics/PhysicsBodyType.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Hasher;
    class RigidBodyBaseComponent;
    class SpinLock;
    class StateIO;
    struct StateFormatDesc;
    template <typename TDimension>
    struct PhysicsBodyPage;

    /**
     * @class RigidBodyMotion
     * @brief 강체 하나의 바디 몸통입니다(차원 @p TDimension). 강체 칸(`PhysicsPoseStorageSubsystem`)을 들고, 바디 만들기 · 트랜스폼 맞추기 · 키네마틱 이동 ·
     *        명령 주기 · 보간한 자세 쓰기 · 속도 상태 바이트를 3D · 2D 가 같은 코드로 합니다.
     * @details 정의는 `RigidBodyBaseComponent.cpp` 에 두고 두 차원을 명시 인스턴스화한다(헤더가 물리 서비스 헤더를 끌어오지 않게). 주인 컴포넌트의 속성과
     *          물리 컴포넌트의 보호 함수(`consumeTransformChange` 등)는 주인의 friend 로 읽는다.
     */
    template <typename TDimension>
    class RigidBodyMotion
    {
    public:
        using Vector    = typename TDimension::Vector;
        using Rotation  = typename TDimension::Rotation;
        using Angular   = typename TDimension::Angular;
        using ShapeDesc = typename TDimension::ShapeDesc;
        using Scene     = typename TDimension::Scene;

        /** @brief 강체 칸을 받습니다. */
        explicit RigidBodyMotion( RigidBodyBaseComponent& owner );
        /** @brief 강체 칸을 놓습니다. */
        ~RigidBodyMotion();
        RigidBodyMotion( const RigidBodyMotion& )            = delete;
        RigidBodyMotion& operator=( const RigidBodyMotion& ) = delete;

        /** @brief 강체 칸 번호입니다(컴포넌트 수명 동안 그대로). 씬이 바디 칸 → 강체 칸 표에 적는다(`ScenePhysicsSubsystem::registerBodyOwner`). */
        uint32 getPoseSlot() const { return _poseSlot; }
        /** @brief 바디 핸들입니다(시작 전 · 꺼짐이면 무효). */
        PhysicsBodyHandle getBodyHandle() const;
        /** @brief 바디가 사는 씬입니다(없으면 nullptr). */
        Scene*  findScene() const;
        Vector  getLinearVelocity() const;
        Angular getAngularVelocity() const;
        /** @brief 바디의 질량(kg)입니다(바디가 없으면 0). */
        float32 getBodyMass() const;
        bool    isSleeping() const;
        /** @brief 명령 칸의 잠금입니다. 명령과 함께 꺼낼 값(3D 의 물리 필드)도 이 잠금 아래 둔다. */
        SpinLock& getCommandLock() const;

        void addForce( const Vector& force );
        void addImpulse( const Vector& impulse );
        void addTorque( const Angular& torque );
        void setLinearVelocity( const Vector& velocity );
        void setAngularVelocity( const Angular& velocity );
        void wake();
        /** @brief 이번 프레임 동안 표면이 흐르는 속도를 더합니다(컨베이어, `IPhysicsScene::setBodySurfaceVelocity`). 프레임마다 다시 부르고, 부르지 않으면 멈춥니다. */
        void addSurfaceVelocity( const Vector& velocity );
        /** @brief 동적 바디면 선속도 · 각속도를 0 으로 줍니다(정적 · 키네마틱은 트랜스폼이 운동이다). */
        void resetMotion();
        /** @brief 움직이는 동적 바디의 선속도 · 각속도를 머리 @p format 으로 싣고 읽습니다. 멈춘 바디 · 정적 · 키네마틱은 쓰는 것이 없다. */
        void serializeState( StateIO& io, const StateFormatDesc& format );
        /** @brief 동적 바디면 선속도 · 각속도를 접습니다. 키네마틱 속도는 자세 열에서 백엔드가 낸 잡음이라 접으면 키 복원 뒤 재생이 갈린다. */
        void hashCombineState( Hasher& inoutBuilder ) const;
        /** @brief 지금 속성과 자세의 바디 서술자입니다. @p layer 는 `_layer` 를 푼 번호다(`ScenePhysicsSubsystem::resolveLayer`). */
        PhysicsBodyDesc<TDimension> makeBodyDesc( span<const ShapeDesc> listShape, uint8 layer, const Vector& position, const Rotation& rotation, const float3& scale ) const;

        /**
         * @brief 물리 프레임 시작입니다. 바디를 만들거나(처음) 종류 · 배율 · 트랜스폼의 바깥 변화를 바디로 옮기고, 쌓인 명령을 줄 바디가 있으면 그 씬을 돌려줍니다.
         * @details 부르는 쪽이 돌려받은 씬으로 `applyPendingCommand` 를 부른다(3D 는 그 앞에 물리 필드를 옮긴다). 지은 프레임에도 준다. 미루면 스폰 프레임의
         *          속도 · 충격량이 한 프레임 늦고, 키 복원이 되돌린 속도를 다음 프레임에 덮는다.
         */
        Scene* beginFrame( ScenePhysicsSubsystem& physics, span<const ShapeDesc> listShape );
        /**
         * @brief 쌓인 명령(속도 설정 · 충격량 · 깨우기)을 바디에 주고 명령 칸을 비웁니다. @p bKeepAwake 면 깨운다(잠든 바디는 힘을 받지 않는다).
         * @details 먼저 오브젝트의 느린 배속(`GameObject::computePhysicsTimeScale`)을 바디에 옮긴다: 속도 · 충격량은 배속만큼, 힘 · 중력은 제곱만큼이면 같은 궤적을 느리게
         *          간다(빠른 배속은 그 바디의 스텝 수가 낸다). 0 이면 속도를 쥐고 키네마틱으로 세우며 명령은 쌓아 둔다(풀리면 한꺼번에 받는다).
         */
        void applyPendingCommand( Scene& scene, bool bKeepAwake );
        /** @brief 스텝 앞입니다. 키네마틱이면 이번 스텝 목표로 옮기고 nullptr 를, 동적 바디면 힘을 줄 씬(`applyDynamicForces`)을 돌려줍니다. */
        Scene* stepKinematic( const FixedStepContext& context );
        /** @brief 이번 프레임의 힘 · 토크를 동적 바디에 줍니다. @p pExtraForce 가 있으면 그 힘을 더한다. */
        void applyDynamicForces( Scene& scene, const Vector* pExtraForce );
        /** @brief 물리 프레임 끝입니다. 힘 · 토크를 비우고, 동적 바디면 보간한 자세를 트랜스폼에 쓰게 넣습니다(`ScenePhysicsSubsystem::queuePoseWrite`). */
        void endFrame( const FixedStepContext& context );
        /** @brief 월드 원점 이동만 있었으면 보간하는 두 자세 · 키네마틱 목표 · 읽어 둔 월드 자리를 @p delta 만큼 옮깁니다. 바디는 물리 씬이 옮긴다(`ScenePhysicsSubsystem::onWorldOriginShifted`). */
        void applyWorldOffset( const float3& delta );
        /** @brief 키에서 되돌린 바디 자세 · 속도로 강체 칸과 키네마틱 출발 자세를 맞춥니다. 트랜스폼에서 다시 지은 바디는 이미 옮긴 목표에서 출발해 첫 스텝이 기록과 갈렸다. */
        void restoreFromBody( const Scene& scene );
        /**
         * @brief 보간하는 앞 · 마지막 스텝 자세와 "마지막 스텝에 깨어 있었다" · "멈춘 자세를 썼다" 를 리플레이 키에 싣고 되읽습니다(`PhysicsComponent::serializeStepState`).
         * @details 바디가 없거나 정적이거나, 잠들어 멈춘 자세를 이미 쓴 바디는 싣지 않는다(`restoreFromBody` 가 세운 그대로다). 되읽기도 바디가 선 뒤에만 한다.
         *          씬이 시뮬레이션 상태를 뜨지 못하는 차원(2D)은 싣지 않는다 — 바디가 트랜스폼에서 다시 서므로 스텝 자세만 되돌리면 바디와 어긋난다.
         */
        void serializeStepState( StateIO& io );
        /** @brief 바디를 놓습니다. 몇 번 불려도 됩니다. */
        void releaseBody( ScenePhysicsSubsystem& physics );

    private:
        /** @brief 바디에 든 배속을 지금 오브젝트 배속으로 바꿉니다. */
        void applyTimeScale( Scene& scene, PhysicsBodyHandle body );
        /** @brief 배속을 곱하지 않은(오브젝트 시간의) 선속도 · 각속도입니다. */
        Vector  getLocalLinearVelocity() const;
        Angular getLocalAngularVelocity() const;
        /** @brief 강체 칸의 페이지 안 자리입니다. */
        uint32 getPoseIndex() const;
        /** @brief 트랜스폼에서 월드 자세를 읽어 `_world*` 에 두고 바디 자세를 돌려줍니다. 배율 축이 0 이면 false 입니다(`PhysicsComponent::readWorldPose`). */
        [[nodiscard]] bool readWorldPose( Vector& outPosition, Rotation& outRotation );
        void               createBody( ScenePhysicsSubsystem& physics, Scene& scene, span<const ShapeDesc> listShape, const Vector& position, const Rotation& rotation );
        /** @brief 키네마틱 출발 · 목표를 모두 @p position · @p rotation 으로 둡니다. */
        void resetKinematic( const Vector& position, const Rotation& rotation );
        /**
         * @brief 바디는 두고 셰이프만 지금 배율(`_worldScale`)로 갑니다(`IPhysicsScene::setBodyShape`, 핸들 · 속도 · 닿아 있는 접촉이 이어진다).
         * @details 셰이프를 짓지 못하면 바디를 놓고 무효 핸들을 돌려준다(다음 물리 프레임이 다시 만든다).
         */
        PhysicsBodyHandle applyScaledShape( ScenePhysicsSubsystem& physics, Scene& scene, span<const ShapeDesc> listShape );

    private:
        quaternion                   _worldRotation; ///< 트랜스폼에서 마지막으로 읽은 월드 회전(2D 는 Z 둘레 각 밖의 회전을 지킨다). 변경 번호가 같으면 그대로다
        Rotation                     _kinematicStartRotation;
        Rotation                     _kinematicTargetRotation;
        RigidBodyBaseComponent&      _owner;
        PhysicsBodyPage<TDimension>* _pPosePage;     ///< 강체 칸이 든 페이지(바디 핸들 · 스텝 자세 · 속도 · 명령, `PhysicsPoseStorageSubsystem`)
        float3                       _worldPosition; ///< 마지막으로 읽은 월드 자리(2D 는 Z 를 쓴다)
        float3                       _worldScale;    ///< 마지막으로 읽은 월드 배율
        Vector                       _kinematicStartPosition;
        Vector                       _kinematicTargetPosition;
        Vector                       _heldLinearVelocity;   ///< 시간이 멈춘 동안 쥔 오브젝트 시간의 선속도
        Angular                      _heldAngularVelocity;  ///< 위와 같은 각속도
        float32                      _timeScale;            ///< 바디에 든 오브젝트 배속
        uint32                       _poseSlot;             ///< 강체 칸 번호
        PhysicsBodyType              _appliedBodyType;      ///< 바디에 든 종류(`_bodyType` 이 바뀌면 다음 프레임에 맞춘다)
        uint8                        _bRestPoseWritten : 1; ///< 잠든 자세를 트랜스폼에 이미 썼다. 깨기 전까지 다시 쓰지 않는다
        uint8                        _bSurfaceMoving   : 1; ///< 바디에 0 이 아닌 면 속도를 줬다 — 요청이 끊기면 한 번 0 으로 돌린다
    };

    // 정의는 RigidBodyBaseComponent.cpp 한 곳에서 인스턴스화해 내보낸다(컴포넌트의 인라인 창구를 다른 모듈도 부른다, `PhysicsBodyDesc` 와 같은 꼴).
    extern template class SW_API_EXTERN_TEMPLATE RigidBodyMotion<PhysicsDimension3D>;
    extern template class SW_API_EXTERN_TEMPLATE RigidBodyMotion<PhysicsDimension2D>;

    /**
     * @class RigidBodyBaseComponent
     * @brief 3D(`RigidBodyComponent`) · 2D(`RigidBody2DComponent`) 강체의 공통 속성입니다. 셰이프 목록과 힘 · 속도 API 는 차원 형식이라 각 컴포넌트에 있습니다.
     * @details 바디는 컴포넌트의 월드 자세를 따릅니다(붙은 자식도 함께 움직인다. 보통 오브젝트의 루트에 둔다).
     *          - Dynamic: 물리가 움직이고 보간한 자세를 트랜스폼에 씁니다. 코드가 트랜스폼을 옮기면(`setWorldPosition` · `teleportTo`) 순간이동입니다.
     *          - Kinematic: 트랜스폼이 원본입니다. 프레임의 새 자세로 스텝마다 나눠 움직이고(`moveKinematic`), 밀린 동적 바디가 그 속도를 받습니다.
     *          - Static: 움직이지 않습니다. 트랜스폼을 옮기면 순간이동합니다.
     *          셰이프 크기는 바디를 만들 때의 월드 배율을 받습니다(그 뒤의 배율 변화는 속성을 바꿔야 다시 짓는다).
     *
     *          힘 · 충격량 · 속도 설정은 어느 틱에서든 부를 수 있습니다. 다음 물리 프레임에 게임 스레드가 바디에 줍니다(`PhysicsBodyCommand`).
     */
    REFLECT( Abstract, Category = "Physics", DisplayName = "Rigid Body Base", Tooltip = "Base of the 3D and 2D rigid body components", Meta = "Icon=Physics, IconColor=Physics" )
    class SW_API RigidBodyBaseComponent : public PhysicsComponent
    {
        template <typename TDimension>
        friend class RigidBodyMotion; ///< 몸통이 속성과 물리 컴포넌트의 보호 함수를 쓴다

    public:
        REFLECT_BODY();

        /** @brief 감쇠 기본값 @p defaultDamping 을 받습니다(3D 는 Jolt 의 0.05, 2D 는 Box2D 의 0. 유니티 Rigidbody · Rigidbody2D 도 백엔드 기본을 따른다). */
        explicit RigidBodyBaseComponent( GameObject& owner, float32 defaultDamping );
        ~RigidBodyBaseComponent() override = default;

        /** @brief 인스펙터가 `_bNotifyContactStay` 를 바꾸면 유지 듣기를 다시 겁니다. */
        void onPropertyChanged( PropertyName propertyName ) override;

        PhysicsBodyType getBodyType() const { return _bodyType; }
        /** @brief 바디 종류를 바꿉니다. 시작했으면 다음 물리 프레임에 바디에도 듭니다. */
        void setBodyType( PhysicsBodyType type ) { _bodyType = type; }

        const hashed_string& getLayer() const { return _layer; }
        /** @brief 충돌 레이어 이름을 바꿉니다(물리 설정 표의 이름). */
        void                 setLayer( const hashed_string& layer );
        const hashed_string& getMaterial() const { return _material; }
        void                 setMaterial( const hashed_string& material );
        /** @brief 무기 판정이 이 바디를 맞혔을 때의 히트 존(이름 · 피해 배율)입니다(`CharacterHitResult::resolveHitZone`). */
        const PhysicsHitZoneDef& getHitZone() const { return _hitZone; }
        void                     setHitZone( const PhysicsHitZoneDef& hitZone ) { _hitZone = hitZone; }
        float32                  getMass() const { return _mass; }
        /** @brief 질량(kg)입니다. 0 이면 셰이프 부피 × 재질 밀도입니다. */
        void    setMass( float32 mass );
        bool    isTrigger() const { return _bTrigger; }
        void    setTrigger( bool bTrigger );
        bool    isContinuous() const { return _bContinuous; }
        void    setContinuous( bool bContinuous );
        float32 getGravityFactor() const { return _gravityFactor; }
        void    setGravityFactor( float32 factor );

    protected:
        /** @brief 유지 사건을 켰으면(`_bNotifyContactStay`) 물리 씬에 이 오브젝트의 유지 듣기를 겁니다. */
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 유지 듣기 구독을 놓습니다. */
        void onUnregister( GameObjectManager& manager ) override;

    private:
        /** @brief 유지 사건을 켰고 등록됐으면 유지 듣기를 걸고, 아니면 놓습니다. */
        void applyContactStayListener();

    private:
        PROPERTY( Category = "Body", Tooltip = "Static never moves, Kinematic follows the transform, Dynamic is simulated" )
        PhysicsBodyType _bodyType{ PhysicsBodyType::Dynamic };
        PROPERTY( DefaultName, Category = "Body", DisplayName = "Collision Profile", Tooltip = "Collision profile name from the physics settings (object channel and responses)", NameSource = CollisionProfile )
        hashed_string _layer{ "Default" };
        PROPERTY( Category = "Body", Tooltip = "Physics material name (empty: the physics settings' _defaultMaterial)", NameSource = PhysicsMaterial )
        hashed_string _material{};
        PROPERTY( Category = "Body", Tooltip = "Hit zone of this body for weapon traces (name and damage multiplier); empty name is no zone" )
        PhysicsHitZoneDef _hitZone{};
        PROPERTY( Category = "Body", Min = 0.0, Tooltip = "Mass in kg; 0 computes it from the shapes and material density", Units = kg )
        float32 _mass{ 0.0f };
        PROPERTY( Category = "Body", Min = 0.0, Tooltip = "Linear velocity damping" )
        float32 _linearDamping;
        PROPERTY( Category = "Body", Min = 0.0, Tooltip = "Angular velocity damping" )
        float32 _angularDamping;
        PROPERTY( Category = "Body", Tooltip = "Multiplier on gravity (0 floats)" )
        float32 _gravityFactor{ 1.0f };
        PROPERTY( Transient )
        Subscription _contactStaySubscription; ///< 유지 듣기 구독(`_bNotifyContactStay` 를 켠 동안)
        PROPERTY( Category = "Body", Tooltip = "Detects overlaps without blocking" )
        uint8 _bTrigger : 1;
        PROPERTY( Category = "Body", Tooltip = "Continuous collision for fast bodies" )
        uint8 _bContinuous : 1;
        PROPERTY( Category = "Body", Tooltip = "Never rotates" )
        uint8 _bLockRotation : 1;
        PROPERTY( Category = "Body", Tooltip = "Draw the pose interpolated between the last two physics steps" )
        uint8 _bInterpolate : 1;
        PROPERTY( Category = "Body", Tooltip = "Reports touching contacts every step (Stay), so Slide and Roll surface reactions play for this body (impacts play without it)" )
        uint8 _bNotifyContactStay : 1;
    };
} // namespace sw
