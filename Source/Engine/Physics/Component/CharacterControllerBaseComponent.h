/**
 * @file CharacterControllerBaseComponent.h
 * @brief 3D · 2D 캐릭터 컨트롤러가 함께 쓰는 칸(경사 한도 · 중력 배율 · 충돌 프로파일 · 이어받는 수직 속도와 이동 방식 · 캐릭터 핸들)의 바탕입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Physics/Component/PhysicsComponent.h"
#include "Engine/Physics/PhysicsBodyType.h"
#include "Engine/Physics/PhysicsFieldSample.h"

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

        CharacterControllerBaseComponent();
        ~CharacterControllerBaseComponent() override = default;

        /** @brief 지난 스텝이 고른 이동 방식입니다. */
        CharacterMovementMode getMovementMode() const { return _movementMode; }
        /** @brief 캐릭터 핸들입니다(시작 전이면 무효). */
        PhysicsCharacterHandle getCharacterHandle() const { return _character; }
        float32                getMaxSlopeAngle() const { return _maxSlopeAngle.radians(); }
        void                   setMaxSlopeAngle( float32 angle );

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
