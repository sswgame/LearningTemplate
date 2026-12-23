/**
 * @file CharacterControllerBaseComponent.h
 * @brief 3D · 2D 캐릭터 컨트롤러가 함께 쓰는 칸(경사 한도 · 중력 배율 · 충돌 프로파일 · 이어받는 수직 속도와 이동 방식 · 캐릭터 핸들)의 바탕입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Physics/Component/PhysicsComponent.h"
#include "Engine/World/Physics/PhysicsBodyType.h"
#include "Engine/World/Physics/PhysicsFieldSample.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class CharacterControllerBaseComponent
     * @brief 캐릭터 컨트롤러 3D(`CharacterControllerComponent`) · 2D(`CharacterController2DComponent`)의 바탕입니다(`RigidBodyBaseComponent` 와 같은 자리).
     * @details 캡슐 반지름 · 높이는 기즈모 Meta(축 · 배율 공간)와 기본값이 판마다 달라 파생에 둔다. 걸음 계산은 백엔드(3D · 2D 물리 씬)가 달라 파생이 한다.
     */
    REFLECT( Abstract, Category = "Physics", DisplayName = "Character Controller Base", Tooltip = "Base of the 3D and 2D character controllers", Meta = "Icon=Character" )
    class SW_API CharacterControllerBaseComponent : public PhysicsComponent
    {
    public:
        REFLECT_BODY();

        explicit CharacterControllerBaseComponent( GameObject& owner );
        ~CharacterControllerBaseComponent() override = default;

        /** @brief 지난 스텝이 고른 이동 방식입니다. */
        CharacterMovementMode getMovementMode() const { return _movementMode; }
        /** @brief 캐릭터 핸들입니다(시작 전이면 무효). */
        PhysicsCharacterHandle getCharacterHandle() const { return _character; }
        float32                getMaxSlopeAngle() const { return _maxSlopeAngle.radians(); }
        void                   setMaxSlopeAngle( float32 angle );

    protected:
        /**
         * @brief 걸음 결과에서 다음 걸음이 이어받을 수직 속도와 수평 공중 관성(@p inoutAirVelocity)을 정합니다. 3D · 2D 가 같은 규칙입니다.
         * @param carriedHorizontal 바닥이 실어 나르던 속도의 수평 몫
         */
        template <typename TState, typename TAir>
        void inheritStepMotion( const TState& state, const TAir& carriedHorizontal, TAir& inoutAirVelocity )
        {
            // 디디면 수직 속도는 0 이고 발사가 끝난다. 천장에 막혔으면 오르던 속도가 줄었으니 실제로 난 수직 속도를 잇는다.
            if ( state._bGrounded && _verticalSpeed <= 0.0f )
            {
                _verticalSpeed   = 0.0f;
                inoutAirVelocity = TAir{};
            }
            else if ( state.isRiseBlocked( _verticalSpeed ) )
            {
                _verticalSpeed = state._velocity._y;
            }
            // 결정: 바닥을 떠나는 스텝(점프 · 걸어 내려섬)에 바닥이 실어 나르던 속도를 관성으로 잇는다(수평은 공중 관성, 오르는 바닥이면 수직 속도에도).
            // 바닥 속도는 딛고 있는 스텝에만 얹히므로(`moveCharacter`), 이을 곳은 떠나는 순간을 아는 여기뿐이다. 위의 천장 판정 뒤에 둔다
            // (`_velocity` 는 바닥 몫을 뺀 값이라 앞에 두면 더한 수직 속도를 도로 깎는다).
            const bool bLeftGround = state._bGrounded == false && state._carriedVelocity.getLengthSquared() > 0.0f;
            if ( bLeftGround )
            {
                inoutAirVelocity += carriedHorizontal;
                if ( state._carriedVelocity._y > 0.0f )
                    _verticalSpeed += state._carriedVelocity._y;
            }
        }

    protected:
        PROPERTY( Category = "Character", Min = 0.0, Max = 89.95, Tooltip = "Steepest walkable floor" )
        Radians _maxSlopeAngle;
        PROPERTY( Category = "Character", Tooltip = "Multiplier on scene gravity (0 floats)" )
        float32 _gravityScale{ 1.0f };
        PROPERTY( DefaultName, Category = "Character", DisplayName = "Collision Profile", Tooltip = "Collision profile name from the physics settings (object channel and responses)", NameSource = CollisionProfile )
        hashed_string _layer{ "Character" };
        // 이어받는 운동 상태 — 상태 칸이라 스냅샷 복원 · 상태 해시가 싣는다.
        PROPERTY( RuntimeState, Category = "Character", Tooltip = "Runtime: vertical speed" )
        float32 _verticalSpeed{ 0.0f };
        PROPERTY( RuntimeState, Category = "Character", Tooltip = "Runtime: movement mode of the last step" )
        CharacterMovementMode _movementMode{ CharacterMovementMode::Walking };
        PROPERTY( Transient )
        PhysicsCharacterHandle _character;
    };
} // namespace sw
