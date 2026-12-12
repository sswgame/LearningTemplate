/**
 * @file RigidBodyComponent.h
 * @brief 3D 강체 하나 — 바디 종류 · 셰이프(여럿이면 컴파운드) · 레이어 · 재질 · 질량을 데이터로 들고, 바디를 이 컴포넌트의 월드 자세와 맞춥니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Physics/Asset/PhysicsAsset.h"
#include "Engine/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/Physics/Component/PhysicsComponent.h"
#include "Engine/Physics/IPhysicsScene.h"
#include "Engine/Physics/PhysicsBodyDesc.h"
#include "Engine/Physics/PhysicsBodyType.h"
#include "Engine/Physics/PhysicsFieldSample.h"
#include "Engine/Physics/Scene/ISocketPhysicsBody.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class RigidBodyComponent;
    class ValidationContext;
    template <typename TDimension>
    struct PhysicsBodyPage;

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
        [[nodiscard]] bool findBodyWorldTransform( float4x4& outWorldTransform ) const override;

    private:
        RigidBodyComponent& _owner;
    };
} // namespace sw

namespace sw
{
    /**
     * @class RigidBodyComponent
     * @brief 3D 강체입니다(유니티 Rigidbody + Collider · 언리얼 바디 인스턴스를 든 프리미티브). 셰이프는 이 컴포넌트의 속성입니다 — 둘 이상이면 컴파운드.
     * @details 바디는 이 컴포넌트의 월드 자세를 따릅니다(붙은 자식도 함께 움직인다 — 보통 오브젝트의 루트에 둔다).
     *          - Dynamic: 물리가 움직이고 보간한 자세를 트랜스폼에 씁니다. 코드가 트랜스폼을 옮기면(`setWorldPosition` · `teleportTo`) 순간이동입니다.
     *          - Kinematic: 트랜스폼이 원본입니다 — 프레임의 새 자세로 스텝마다 나눠 움직이고(`moveKinematic`), 밀린 동적 바디가 그 속도를 받습니다.
     *          - Static: 움직이지 않습니다. 트랜스폼을 옮기면 순간이동합니다.
     *          셰이프 크기는 바디를 만들 때의 월드 배율을 받습니다(그 뒤의 배율 변화는 속성을 바꿔야 다시 짓는다).
     *
     *          힘 · 충격량 · 속도 설정은 어느 틱에서든 부를 수 있습니다 — 다음 물리 프레임에 게임 스레드가 바디에 줍니다(`PhysicsBodyCommand`).
     */
    REFLECT( Category = "Physics", DisplayName = "Rigid Body", Tooltip = "3D rigid body with its collision shapes", Meta = "Icon=Physics, IconColor=Physics" )
    class SW_API RigidBodyComponent : public PhysicsComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 강체 칸(`PhysicsPoseStorageSubsystem`)을 받습니다. */
        RigidBodyComponent();
        /** @brief 강체 칸을 놓습니다. */
        ~RigidBodyComponent() override;

        /** @brief 바디 핸들입니다(시작 전 · 꺼짐이면 무효). 질의 결과 · 이벤트의 바디와 비교합니다. */
        PhysicsBodyHandle getBodyHandle() const;
        /** @brief 강체 칸 번호입니다(`PhysicsPoseStorageSubsystem`, 컴포넌트 수명 동안 그대로). 씬이 바디 칸 → 강체 칸 표에 적는다(`ScenePhysicsSubsystem::registerBodyOwner`). */
        uint32 getPoseSlot() const { return _poseSlot; }
        /** @brief 바디가 사는 3D 씬입니다(없으면 nullptr). */
        IPhysicsScene3D* findScene() const;

        PhysicsBodyType getBodyType() const { return _bodyType; }
        /** @brief 바디 종류를 바꿉니다. 시작했으면 다음 물리 프레임에 바디에도 듭니다. */
        void setBodyType( PhysicsBodyType type );

        const vector<PhysicsShapeDesc3D>& getShapes() const { return _listShape; }
        /** @brief 셰이프를 바꿉니다(바디를 다시 짓는다). */
        void setShapes( const vector<PhysicsShapeDesc3D>& listShape );
        /** @brief 셰이프 하나로 바꿉니다. */
        void setShape( const PhysicsShapeDesc3D& shape );

        const hashed_string& getLayer() const { return _layer; }
        /** @brief 충돌 레이어 이름을 바꿉니다(물리 설정 표의 이름). */
        void                 setLayer( const hashed_string& layer );
        const hashed_string& getMaterial() const { return _material; }
        void                 setMaterial( const hashed_string& material );
        /** @brief 무기 판정이 이 바디를 맞혔을 때의 히트 존(이름 · 피해 배율)입니다(`CharacterRayHit::resolveHitZone`). */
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

        /** @brief 이번 프레임 동안 힘을 줍니다(무게 중심, 뉴턴). 프레임의 스텝마다 듭니다. */
        void addForce( const float3& force );
        /** @brief 충격량을 줍니다(무게 중심, 뉴턴초). 다음 스텝에 한 번 듭니다. */
        void addImpulse( const float3& impulse );
        /** @brief 이번 프레임 동안 토크를 줍니다. */
        void addTorque( const float3& torque );
        /** @brief 선속도를 정합니다(다음 물리 프레임에). */
        void setLinearVelocity( const float3& velocity );
        /** @brief 각속도를 정합니다. */
        void setAngularVelocity( const float3& velocity );
        /** @brief 잠든 바디를 깨웁니다. */
        void wake();
        /** @brief 마지막 스텝 뒤의 선속도입니다. */
        float3 getLinearVelocity() const;
        /** @brief 마지막 스텝 뒤의 각속도입니다. */
        float3 getAngularVelocity() const;
        /** @brief 바디의 질량(kg)입니다(바디가 없으면 0). */
        float32 getBodyMass() const;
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
        bool isSleeping() const;
        /** @brief 소켓 부착이 물리로 뗄 때 쓰는 얼굴입니다(`SocketBindingComponent` 가 같은 오브젝트의 강체를 찾아 건다). */
        ISocketPhysicsBody& getSocketPhysicsBody() { return _socketPhysics; }
        /** @brief 상태 해시에 트랜스폼과 선속도 · 각속도를 접습니다. */
        void foldStateHash( Hasher& inoutBuilder ) const override;
        /** @brief 움직이는 동적 바디의 선속도 · 각속도입니다(언리얼 `FRepMovement` 자리 — 자세는 트랜스폼이 싣는다). 멈춘 바디 · 정적 · 키네마틱은 쓰는 것이 없다. */
        SW_DECLARE_STATE_IO_IN_PLACE();
        /** @brief 셰이프를 덮는 월드 상자입니다 — 메시 없이 충돌만 있는 바닥 · 벽도 자기 크기만큼 스트리밍된다. 메시 에셋에서 점을 채우는 셰이프(`_meshPath`)는 잴 점이 없어 뺀다(그 메시를 그리는 컴포넌트가 낸다). */
        bool computeStreamingBounds( AABB& outBox ) const override;

    protected:
        /** @brief 동적 바디면 선속도 · 각속도를 0 으로 줍니다(정적 · 키네마틱은 트랜스폼이 운동이다). */
        void resetMotion() override;
        /** @brief 동적 바디만 바닥 없이 떨어진다. */
        bool needsStreamingFloor() const override { return _bodyType == PhysicsBodyType::Dynamic; }
        /** @brief 바디의 셰이프 전부입니다(동적 바디가 쓰지 못하는 삼각 메시는 빼고). */
        void collectStreamingFloorShapes( const float3& scale, vector<PhysicsShapeDesc3D>& outListShape ) const override;
        /** @brief 쓰는 고정 스텝 그룹마다 메서드를 등록합니다(`registerFixedStep`). */
        void onRegister( GameObjectManager& manager ) override;
        void onPhysicsFrameBegin( const FixedStepContext& context );
        /** @brief 보간하는 두 자세와 키네마틱 목표를 옮깁니다 — 바디는 물리 씬이 옮긴다(`ScenePhysicsSubsystem::onWorldOriginShifted`). */
        void onWorldOriginShifted( const float3& delta ) override;
        void onPrePhysicsStep( const FixedStepContext& context );
        /** @brief 키네마틱 바디의 이동 출발 자세를 키에서 되돌린 바디 자세로 맞춥니다(트랜스폼에서 다시 지은 바디는 이미 옮긴 목표에서 출발해 첫 스텝이 기록과 갈렸다). */
        void onSimulationStateRestored( ScenePhysicsSubsystem& physics ) override;
        void onPhysicsFrameEnd( const FixedStepContext& context );
        void releasePhysics( ScenePhysicsSubsystem& physics ) override;
        /** @brief 정적이고 트리거가 아니면 지금 자리의 바디 서술자 하나를 냅니다(`createBody` 와 같은 서술자). */
        void appendStaticBodies3D( const ScenePhysicsSubsystem& physics, vector<PhysicsBodyDesc3D>& outListBody ) const override;

    private:
        /** @brief 강체 칸의 페이지 안 자리입니다. */
        uint32 getPoseIndex() const;
        /** @brief 지금 속성과 자세 @p position · @p rotation · @p scale 의 바디 서술자입니다. @p layer 는 `_layer` 를 푼 번호다(`ScenePhysicsSubsystem::resolveLayer`). */
        PhysicsBodyDesc3D makeBodyDesc( uint8 layer, const float3& position, const quaternion& rotation, const float3& scale ) const;
        /** @brief 이번 물리 프레임의 필드가 이 스텝에 바디에 줄 힘입니다(중력 배율의 차이 · 가속 · 부력 · 흐름 쪽 저항). */
        float3 computeFieldForce( const ScenePhysicsSubsystem& physics, IPhysicsScene3D& scene, float32 fixedDeltaTime ) const;
        /** @brief 지금 속성 · 자세로 바디를 만듭니다. */
        void createBody( ScenePhysicsSubsystem& physics, IPhysicsScene3D& scene, const float3& position, const quaternion& rotation, const float3& scale );
        /** @brief 쌓인 명령(속도 설정 · 충격량 · 깨우기)과 이번 프레임 필드를 바디 @p body 에 주고 명령 칸을 비웁니다. */
        void applyPendingCommand( IPhysicsScene3D& scene, PhysicsBodyHandle body );
        /**
         * @brief 바디는 두고 셰이프만 지금 배율(`_worldScale`)로 갑니다(`IPhysicsScene::setBodyShape` — 핸들 · 속도 · 닿아 있는 접촉이 이어진다).
         * @details 셰이프를 짓지 못하면 바디를 놓고 무효 핸들을 돌려준다(다음 물리 프레임이 다시 만든다).
         */
        PhysicsBodyHandle applyScaledShape( ScenePhysicsSubsystem& physics, IPhysicsScene3D& scene );

    private:
        PROPERTY( Category = "Body", Tooltip = "Static never moves, Kinematic follows the transform, Dynamic is simulated" )
        PhysicsBodyType _bodyType{ PhysicsBodyType::Dynamic };
        PROPERTY( Category = "Body", Tooltip = "Collision shapes; more than one makes a compound body" )
        vector<PhysicsShapeDesc3D> _listShape{ PhysicsShapeDesc3D{} };
        PROPERTY( DefaultName, Category = "Body", DisplayName = "Collision Profile", Tooltip = "Collision profile name from the physics settings (object channel and responses)", NameSource = CollisionProfile )
        hashed_string _layer{ "Default" };
        PROPERTY( Category = "Body", Tooltip = "Physics material name (empty: the physics settings' _defaultMaterial)", NameSource = PhysicsMaterial )
        hashed_string _material{};
        PROPERTY( Category = "Body", Tooltip = "Hit zone of this body for weapon traces (name and damage multiplier); empty name is no zone" )
        PhysicsHitZoneDef _hitZone{};
        PROPERTY( Category = "Body", Min = 0.0, Tooltip = "Mass in kg; 0 computes it from the shapes and material density", Units = kg )
        float32 _mass{ 0.0f };
        PROPERTY( Category = "Body", Min = 0.0, Tooltip = "Linear velocity damping" )
        float32 _linearDamping{ 0.05f };
        PROPERTY( Category = "Body", Min = 0.0, Tooltip = "Angular velocity damping" )
        float32 _angularDamping{ 0.05f };
        PROPERTY( Category = "Body", Tooltip = "Multiplier on gravity (0 floats)" )
        float32 _gravityFactor{ 1.0f };

        PROPERTY( Transient )
        RigidBodySocketPhysics               _socketPhysics;
        PhysicsBodyPage<PhysicsDimension3D>* _pPosePage; ///< 강체 칸이 든 페이지 — 바디 핸들 · 스텝 자세 · 속도 · 명령(`PhysicsPoseStorageSubsystem`)
        PROPERTY( Transient )
        uint32 _poseSlot; ///< 강체 칸 번호
        PROPERTY( Transient )
        PhysicsFieldSample _pendingField; ///< 이번 게임 프레임에 모인 물리 필드 — 명령과 같은 칸 잠금(`PhysicsBodyPage::_arrCommandLock`) 아래다
        PROPERTY( Transient )
        PhysicsFieldSample _frameField; ///< 이번 물리 프레임의 필드(`onPhysicsFrameBegin` 이 옮긴다)
        PROPERTY( Transient )
        float3 _worldScale; ///< 트랜스폼에서 마지막으로 읽은 월드 배율(변경 번호가 같으면 그대로다)
        PROPERTY( Transient )
        float3 _kinematicStartPosition;
        PROPERTY( Transient )
        float3 _kinematicTargetPosition;
        PROPERTY( Transient )
        quaternion _kinematicStartRotation;
        PROPERTY( Transient )
        quaternion _kinematicTargetRotation;
        PROPERTY( Transient )
        PhysicsBodyType _appliedBodyType; ///< 바디에 든 종류(`_bodyType` 이 바뀌면 다음 프레임에 맞춘다)
        PROPERTY( Category = "Body", Tooltip = "Detects overlaps without blocking" )
        uint8 _bTrigger : 1;
        PROPERTY( Category = "Body", Tooltip = "Continuous collision for fast bodies" )
        uint8 _bContinuous : 1;
        PROPERTY( Category = "Body", Tooltip = "Never rotates" )
        uint8 _bLockRotation : 1;
        PROPERTY( Category = "Body", Tooltip = "Draw the pose interpolated between the last two physics steps" )
        uint8 _bInterpolate : 1;
        PROPERTY( Transient )
        uint8 _bRestPoseWritten : 1; ///< 잠든 자세를 트랜스폼에 이미 썼다 — 깨기 전까지 다시 쓰지 않는다
    };
} // namespace sw
