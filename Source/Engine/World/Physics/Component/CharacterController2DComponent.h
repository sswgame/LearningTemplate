/**
 * @file CharacterController2DComponent.h
 * @brief 캐릭터 컨트롤러(2D) — 선 캡슐 하나를 2D 씬의 캐릭터 무버(쓸기 · 닿은 평면 풀기)로 움직입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/World/Physics/Component/CharacterControllerBaseComponent.h"
#include "Engine/World/Physics/Scene/PhysicsBodyStorageSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct CharacterCommand2D @brief 2D 캐릭터 컨트롤러가 다음 물리 프레임에 받을 입력입니다(이동 요청 · 점프 · 오르기 대기 — `CharacterCommand3D` 와 같은 계약). */
    struct CharacterCommand2D
    {
        float2  _pendingClimbVelocity{};         ///< 이번 게임 프레임의 오르기 속도(`_bPendingClimb` 일 때)
        float2  _pendingLaunch{};                ///< 0 이 아니면 다음 스텝에 쏜다(`launch`)
        float32 _moveVelocity{ 0.0f };           ///< 요청된 수평 속도 — 다시 부를 때까지 유지한다
        float32 _pendingJumpSpeed{ 0.0f };       ///< 0 이 아니면 다음 스텝에 준다
        float32 _pendingSurfaceVelocity{ 0.0f }; ///< 이번 게임 프레임에 쌓인 수평 면 속도(컨베이어)
        bool    _bPendingClimb{ false };
        bool    _bPendingStop{ false };

        /** @brief 대기(점프 · 발사 · 오르기 · 면 속도 · 멈춤)만 버리고 이동 요청은 남깁니다(`CharacterCommand3D::discardPending` 과 같은 계약). */
        void discardPending()
        {
            CharacterCommand2D kept{};
            kept._moveVelocity = _moveVelocity;
            *this              = kept;
        }

        /** @brief 칸을 선언 차례로 싣고 되읽습니다(`CharacterCommand3D::serializeCommand` 와 같은 계약). 칸을 더하면 여기에도 더한다. */
        template <typename TStateIO>
        void serializeCommand( TStateIO& io )
        {
            io.value( _pendingClimbVelocity );
            io.value( _pendingLaunch );
            io.value( _moveVelocity );
            io.value( _pendingJumpSpeed );
            io.value( _pendingSurfaceVelocity );
            io.value( _bPendingClimb );
            io.value( _bPendingStop );
        }
    };

    /**
     * @class CharacterController2DComponent
     * @brief 2D 캐릭터 컨트롤러입니다(플랫포머의 키네마틱 무버). 이 컴포넌트의 월드 XY 가 발이고 Z 는 그대로 둡니다. 3D 판과 규칙이 같습니다 —
     *        둥근 바닥이 작은 턱을 타고 넘으므로 턱 높이 칸이 없습니다.
     * @details 시뮬레이션 바디가 아닙니다 — 고정 스텝마다 원하는 속도(`setMoveVelocity`) + 중력으로 캡슐을 쓸어 옮깁니다. 서 있으면 수직 속도를 지우고,
     *          `jump` 가 수직 속도를 줍니다. 자리는 마지막 두 스텝 사이를 보간해 씁니다. 코드가 트랜스폼을 옮기면 순간이동입니다.
     *          이동 요청은 어느 틱에서든 부를 수 있습니다(다음 물리 프레임에 든다).
     */
    REFLECT( Category = "Physics 2D", DisplayName = "Character Controller 2D", Tooltip = "2D capsule mover: slides on walls, blocked by steep slopes", Meta = "Icon=Character" )
    class SW_API CharacterController2DComponent : public CharacterControllerBaseComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 입력 칸(`PhysicsBodyStorageSubsystem` 의 캐릭터 저장소)을 받습니다. */
        explicit CharacterController2DComponent( GameObject& owner );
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
        /** @brief 이번 물리 프레임 동안 수평 면 속도(컨베이어)를 더합니다(3D `CharacterControllerComponent::addSurfaceVelocity` 와 같은 계약 — 프레임마다 다시 부른다). */
        void addSurfaceVelocity( float32 velocity );
        /** @brief 마지막 스텝에 바닥을 딛고 있었는지입니다. */
        bool isGrounded() const { return _bGrounded; }
        /** @brief 마지막 스텝에서 실제로 난 속도입니다. */
        float2 getVelocity() const { return _state._velocity; }
        /** @brief 마지막 스텝 뒤의 발 자리입니다(보간 전). */
        float2 getSimulatedPosition() const { return _state._position; }
        /** @brief 마지막 스텝의 이동 결과 전부입니다(이동 디버거가 읽는다). */
        const PhysicsCharacterState2D& getCharacterState() const { return _state; }
        /** @brief 조종이 요청한 수평 속도(`setMoveVelocity`)입니다 — "요청 → 실제" 를 비교한다. 아무 스레드에서 읽어도 된다. */
        float32 getRequestedMoveVelocity() const;
        /** @brief 상태 해시에 트랜스폼과 속도 · 접지를 접습니다. */
        void hashCombineState( Hasher& inoutBuilder ) const override;

        void setRadius( float32 radius );
        /** @brief 보간하는 두 자리와 읽어 둔 월드 자리를 옮깁니다 — 캐릭터 상태는 2D 씬이 옮긴다(`Box2DPhysicsScene::applyWorldOffset`). */
        void onWorldOriginShifted( const float3& delta ) override;
        /** @brief 자기 오브젝트가 링크를 넘었으면 공중 속도 · 수직 속도 · 입력을 링크 변환으로 돌립니다(3D 컨트롤러와 같다). */
        void onLinkTraversed( const GameObject& traveler, const SceneLinkTransform& link ) override;

    protected:
        /** @brief 쓰는 고정 스텝 그룹마다 메서드를 등록합니다(`registerFixedStep`). */
        void onRegister( GameObjectManager& manager ) override;
        void onPhysicsFrameBegin( const FixedStepContext& context );
        void onPrePhysicsStep( const FixedStepContext& context );
        void onPhysicsFrameEnd( const FixedStepContext& context );
        void releasePhysics( ScenePhysicsSubsystem& physics ) override;
        /**
         * @brief 보간하는 앞 스텝 자리와 마지막 걸음의 자리 · 속도 · 바닥 법선을 리플레이 키에 싣고 되읽습니다(3D 컨트롤러와 같다). 캐릭터가 없으면 싣지 않는다.
         * @details 2D 씬은 시뮬레이션 상태를 뜨지 못해 캐릭터가 트랜스폼(두 스텝 사이를 그린 자리)에 다시 선다 — 되읽은 걸음 자리와 다르면 백엔드 캐릭터도 그 자리로 옮긴다.
         */
        void serializeStepState( StateIO& io ) override;
        /** @brief 입력 칸(대기 · 유지하는 요청)을 리플레이 키에 싣고 되읽습니다(`PhysicsComponent::serializeInputState`). */
        void serializeInputState( StateIO& io ) override;
        /** @brief 이어받은 운동(떨어지던 속도 · 공중 관성)과 대기 중인 점프 · 발사를 다음 스텝에 지웁니다(3D `stopMovementImmediately` 와 같은 계약). */
        void resetMotion() override;

    private:
        /** @brief 월드 배율(마지막 물리 프레임에 읽은 값)을 굽은 충돌 캡슐입니다 — 백엔드 캐릭터가 이 크기로 지어진다(반지름은 X, 높이는 Y). */
        PhysicsShapeDesc2D getScaledCapsule() const;

    private:
        PROPERTY( Category = "Character", Min = 0.01, Tooltip = "Capsule radius", Units = m, Meta = "Shape=Capsule, ShapeRange=_halfHeight, ShapeOrigin=Base, ShapeAxes=World, ShapeScale=Physics2D" )
        float32 _radius{ 0.3f };
        PROPERTY( Category = "Character", Min = 0.0, Tooltip = "Half the cylinder part; height = 2 * (half height + radius)", Units = m )
        float32 _halfHeight{ 0.4f };
        PROPERTY( RuntimeState, Category = "Character", Tooltip = "Runtime: horizontal velocity kept in the air" )
        float32 _airVelocity{ 0.0f }; ///< 발사 · 떠난 바닥이 실어 나르던 수평 속도 — 땅에 다시 닿으면 0

        PROPERTY( NoSave )
        PhysicsCharacterState2D                _state;
        PhysicsCommandSlot<CharacterCommand2D> _commandSlot; ///< 입력 칸 — 이동 요청 · 점프 대기(`PhysicsBodyStorageSubsystem::getCommandPool`)
        PROPERTY( NoSave )
        float2 _previousPosition;
        PROPERTY( NoSave )
        float3 _worldPosition; ///< 트랜스폼에서 마지막으로 읽은 월드 자리(Z 를 쓴다). 변경 번호가 같으면 그대로다
        PROPERTY( NoSave )
        quaternion _worldRotation; ///< 마지막으로 읽은 월드 회전(캐릭터는 회전을 바꾸지 않는다)
        PROPERTY( NoSave )
        float3 _worldScale; ///< 마지막으로 읽은 월드 배율
        PROPERTY( NoSave )
        float2 _frameClimbVelocity; ///< 이번 물리 프레임의 오르기 속도(`_bFrameClimb` 일 때)
        PROPERTY( NoSave )
        float32 _frameSurfaceVelocity; ///< 이번 물리 프레임의 수평 면 속도
        PROPERTY( NoSave )
        uint8 _bFrameClimb : 1; ///< 이번 물리 프레임에 오르기 요청이 있다
        PROPERTY( Category = "Character", DisplayName = "Inner Body", Tooltip = "Keep an overlap-only capsule body on the character so triggers feel it (it neither blocks nor pushes)" )
        uint8 _bInnerBody : 1;
        PROPERTY( RuntimeState, Category = "Character", Tooltip = "Runtime: stood on a floor after the last step" )
        uint8                  _bGrounded : 1;
        [[maybe_unused]] uint8 _reserved  : 5;
    };
} // namespace sw
