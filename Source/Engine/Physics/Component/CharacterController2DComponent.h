/**
 * @file CharacterController2DComponent.h
 * @brief 캐릭터 컨트롤러(2D) — 선 캡슐 하나를 2D 씬의 캐릭터 무버(쓸기 · 닿은 평면 풀기)로 움직입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Physics/Component/PhysicsComponent.h"
#include "Engine/Physics/PhysicsBodyType.h"
#include "Engine/Physics/PhysicsFieldSample.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct CharacterCommand2D;
    template <typename TCommand>
    struct PhysicsCommandPage;

    class ValidationContext;
} // namespace sw

namespace sw
{
    /**
     * @class CharacterController2DComponent
     * @brief 2D 캐릭터 컨트롤러입니다(플랫포머의 키네마틱 무버). 이 컴포넌트의 월드 XY 가 발이고 Z 는 그대로 둡니다. 3D 판과 규칙이 같습니다 —
     *        둥근 바닥이 작은 턱을 타고 넘으므로 턱 높이 칸이 없습니다.
     * @details 시뮬레이션 바디가 아닙니다 — 고정 스텝마다 원하는 속도(`setMoveVelocity`) + 중력으로 캡슐을 쓸어 옮깁니다. 서 있으면 수직 속도를 지우고,
     *          `jump` 가 수직 속도를 줍니다. 자리는 마지막 두 스텝 사이를 보간해 씁니다. 코드가 트랜스폼을 옮기면 순간이동입니다.
     *          이동 요청은 어느 틱에서든 부를 수 있습니다(다음 물리 프레임에 든다).
     */
    REFLECT( Category = "Physics 2D", DisplayName = "Character Controller 2D", Tooltip = "2D capsule mover: slides on walls, blocked by steep slopes", Meta = "Icon=Character" )
    class SW_API CharacterController2DComponent : public PhysicsComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 입력 칸(`PhysicsPoseStorageSubsystem` 의 캐릭터 저장소)을 받습니다. */
        CharacterController2DComponent();
        /** @brief 입력 칸을 놓습니다. */
        ~CharacterController2DComponent() override;

        /** @brief 원하는 수평 이동 속도(미터/초)입니다. 다시 부를 때까지 유지합니다. */
        void setMoveVelocity( float32 velocity );
        /** @brief 위로 @p speed(미터/초)를 줍니다. 다음 스텝에 듭니다. */
        void jump( float32 speed );
        /** @brief 발사대 · 스프링이 쏩니다 — 수직은 그 속도로 덮고, 수평은 땅에 다시 닿을 때까지 이동 속도에 더합니다(3D `CharacterControllerComponent::launch` 와 같은 계약). 다음 스텝에 듭니다. */
        void launch( const float2& velocity );
        /** @brief 이번 물리 프레임은 사다리를 이 속도(미터/초)로 오릅니다. 중력을 쓰지 않고 이동 방식이 `Climbing` 이 됩니다(3D `CharacterControllerComponent::applyClimbVelocity` 와 같은 계약 — 프레임마다 다시 부르고 점프가 이긴다). */
        void applyClimbVelocity( const float2& velocity );
        /** @brief 지난 스텝의 이동 방식입니다(걷기 · 낙하 · 오르기). */
        CharacterMovementMode getMovementMode() const { return _movementMode; }
        /** @brief 마지막 스텝에 바닥을 딛고 있었는지입니다. */
        bool isGrounded() const { return _bGrounded; }
        /** @brief 마지막 스텝의 바닥 법선입니다. */
        float2 getGroundNormal() const { return _state._groundNormal; }
        /** @brief 마지막 스텝에서 실제로 난 속도입니다. */
        float2 getVelocity() const { return _state._velocity; }
        /** @brief 마지막 스텝 뒤의 발 자리입니다(보간 전). */
        float2 getSimulatedPosition() const { return _state._position; }
        /** @brief 캐릭터 핸들입니다(시작 전이면 무효). */
        PhysicsCharacterHandle getCharacterHandle() const { return _character; }
        /** @brief 마지막 스텝의 이동 결과 전부입니다(이동 디버거가 읽는다). */
        const PhysicsCharacterState2D& getCharacterState() const { return _state; }
        /** @brief 조종이 요청한 수평 속도(`setMoveVelocity`)입니다 — "요청 → 실제" 를 비교한다. 아무 스레드에서 읽어도 된다. */
        float32 getRequestedMoveVelocity() const;
        /** @brief 상태 해시에 트랜스폼과 속도 · 접지를 접습니다. */
        void foldStateHash( Hasher& inoutBuilder ) const override;

        /** @brief 월드 배율(마지막 물리 프레임에 읽은 값)을 굽은 충돌 캡슐입니다 — 백엔드 캐릭터가 이 크기로 지어진다(반지름은 X, 높이는 Y). */
        PhysicsShapeDesc2D getScaledCapsule() const;
        float32            getRadius() const { return _radius; }
        void               setRadius( float32 radius );
        float32            getHalfHeight() const { return _halfHeight; }
        void               setHalfHeight( float32 halfHeight );
        float32            getMaxSlopeAngle() const { return _maxSlopeAngle.radians(); }
        void               setMaxSlopeAngle( float32 angle );

    protected:
        /** @brief 쓰는 고정 스텝 그룹마다 메서드를 등록합니다(`registerFixedStep`). */
        void onRegister( GameObjectManager& manager ) override;
        void onPhysicsFrameBegin( const FixedStepContext& context );
        /** @brief 보간하는 두 자리와 읽어 둔 월드 자리를 옮깁니다 — 캐릭터 상태는 2D 씬이 옮긴다(`Box2DPhysicsScene::shiftOrigin`). */
        void onWorldOriginShifted( const float3& delta ) override;
        void onPrePhysicsStep( const FixedStepContext& context );
        void onPhysicsFrameEnd( const FixedStepContext& context );
        void releasePhysics( ScenePhysicsSubsystem& physics ) override;
        /** @brief 이어받은 운동(떨어지던 속도 · 공중 관성)과 대기 중인 점프 · 발사를 다음 스텝에 지웁니다(3D `stopMovementImmediately` 와 같은 계약). */
        void resetMotion() override;

    private:
        /** @brief 입력 칸을 잠그고 @p function( CharacterCommand2D& ) 을 부릅니다(아무 스레드). */
        template <typename TFunction>
        void editCommand( TFunction&& function ) const;

    private:
        PROPERTY( Category = "Character", Min = 0.01, Tooltip = "Capsule radius", Units = m, Meta = "Shape=Capsule, ShapeRange=_halfHeight, ShapeOrigin=Base, ShapeAxes=World, ShapeScale=Physics2D" )
        float32 _radius{ 0.3f };
        PROPERTY( Category = "Character", Min = 0.0, Tooltip = "Half the cylinder part; height = 2 * (half height + radius)", Units = m )
        float32 _halfHeight{ 0.4f };
        PROPERTY( Category = "Character", Min = 0.0, Max = 89.95, Tooltip = "Steepest walkable floor" )
        Radians _maxSlopeAngle;
        PROPERTY( Category = "Character", Tooltip = "Multiplier on scene gravity (0 floats)" )
        float32 _gravityScale{ 1.0f };
        PROPERTY( DefaultName, Category = "Character", DisplayName = "Collision Profile", Tooltip = "Collision profile name from the physics settings (object channel and responses)", NameSource = CollisionProfile )
        hashed_string _layer{ "Character" };
        // 이어받는 운동 상태 — 상태 칸이라 스냅샷 복원 · 상태 해시가 싣는다(3D 컨트롤러와 같다).
        PROPERTY( RuntimeState, Category = "Character", Tooltip = "Runtime: vertical speed" )
        float32 _verticalSpeed{ 0.0f };
        PROPERTY( RuntimeState, Category = "Character", Tooltip = "Runtime: horizontal velocity kept in the air" )
        float32 _airVelocity{ 0.0f }; ///< 발사 · 떠난 바닥이 실어 나르던 수평 속도 — 땅에 다시 닿으면 0
        PROPERTY( RuntimeState, Category = "Character", Tooltip = "Runtime: movement mode of the last step" )
        CharacterMovementMode _movementMode{ CharacterMovementMode::Walking };

        PROPERTY( Transient )
        PhysicsCharacterHandle _character;
        PROPERTY( Transient )
        PhysicsCharacterState2D                 _state;
        PhysicsCommandPage<CharacterCommand2D>* _pCommandPage; ///< 입력 칸이 든 페이지 — 이동 요청 · 점프 대기(`PhysicsPoseStorageSubsystem::getCommandPool`)
        PROPERTY( Transient )
        uint32 _commandSlot; ///< 입력 칸 번호(컴포넌트 수명 동안 그대로)
        PROPERTY( Transient )
        float2 _previousPosition;
        PROPERTY( Transient )
        float3 _worldPosition; ///< 트랜스폼에서 마지막으로 읽은 월드 자리(Z 를 쓴다). 변경 번호가 같으면 그대로다
        PROPERTY( Transient )
        quaternion _worldRotation; ///< 마지막으로 읽은 월드 회전(캐릭터는 회전을 바꾸지 않는다)
        PROPERTY( Transient )
        float3 _worldScale; ///< 마지막으로 읽은 월드 배율
        PROPERTY( Transient )
        float2 _frameClimbVelocity; ///< 이번 물리 프레임의 오르기 속도(`_bFrameClimb` 일 때)
        PROPERTY( Transient )
        uint8 _bFrameClimb : 1; ///< 이번 물리 프레임에 오르기 요청이 있다
        PROPERTY( Category = "Character", DisplayName = "Inner Body", Tooltip = "Keep an overlap-only capsule body on the character so triggers feel it (it neither blocks nor pushes)" )
        uint8 _bInnerBody : 1;
        PROPERTY( RuntimeState, Category = "Character", Tooltip = "Runtime: stood on a floor after the last step" )
        uint8                  _bGrounded : 1;
        [[maybe_unused]] uint8 _reserved  : 5;
    };
} // namespace sw
