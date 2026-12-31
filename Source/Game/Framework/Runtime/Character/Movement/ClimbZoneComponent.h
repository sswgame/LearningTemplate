/**
 * @file ClimbZoneComponent.h
 * @brief 사다리 · 밧줄 · 등반 벽 구역입니다.
 * @details 이동기가 묻는 자리라 캐릭터 층이다. 겹친 것은 겹침 원천(보통 기믹 트리거)이 채우는 역색인(`OccupantIndex`)에서 읽어 기믹을 모른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectHandle;

    /**
     * @class ClimbZoneComponent
     * @brief 사다리 · 밧줄 · 등반 벽 구역입니다. 같은 오브젝트의 트리거에 겹친 것은 `_axis` 를 따라 오를 수 있습니다. 캐릭터 이동기(`CharacterMovementComponent`)가 `findClimbZone` 으로 묻습니다.
     * @details 오르는 쪽이 보는 벽 방향은 이 오브젝트의 앞(+Z)이다(`computeFacing`). 옆 속도(`_lateralSpeed`)가 있으면 등반 벽이고, `_bSwing` 이면 밧줄이다(가는 쪽으로 뛰어내린다).
     *          틱 중에 바뀌는 칸이 없어(겹침 색인은 게임 스레드의 겹침 사건만 바꾼다) 이동기가 병렬 틱에서 읽는다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Climb Zone", Tooltip = "Ladder, rope or climbable wall volume: overlapping characters may climb along the axis" )
    class SW_GAME_API ClimbZoneComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ClimbZoneComponent );

        static constexpr bool kTickReadSafe = true;

        explicit ClimbZoneComponent( GameObject& owner )
            : Component{ owner }
            , _bSwing{ SW_FALSE }
        {
        }
        ~ClimbZoneComponent() override = default;

        /** @brief 오르는 축(0 이면 오류)과 겹친 것을 세는 트리거 · 감지체(`OccupantIndex::requireOverlapSensor`)가 있는지 봅니다. */
        void onBeginPlay() override;
        /** @brief @p object 가 들어 있는 구역입니다. 겹침 색인(`OccupantIndex`)에서 찾으며, 없으면 nullptr 입니다. */
        static const ClimbZoneComponent* findClimbZone( const GameObjectManager& manager, GameObjectHandle object );

        /** @brief 오르는 축(월드, 길이 1)입니다. 저작 값이 0 이면 0 이고(오르지 못한다) 시작할 때 오류를 남깁니다. */
        float3 computeAxis() const;
        /** @brief 오르는 쪽이 보는 벽 방향(월드, 수평, 길이 1)입니다 — 이 오브젝트의 앞(+Z). */
        float3  computeFacing() const;
        float32 getClimbSpeed() const { return _climbSpeed; }
        float32 getLateralSpeed() const { return _lateralSpeed; }
        bool    isSwing() const { return _bSwing; }

    private:
        PROPERTY( Category = "Climb", DisplayName = "Axis", Tooltip = "Climb direction (world)", Meta = "Shape=Arrow, ShapeAxes=World" )
        float3 _axis{ 0.0f, 1.0f, 0.0f };
        PROPERTY( Category = "Climb", DisplayName = "Climb Speed", Min = 0.0, Units = "m/s" )
        float32 _climbSpeed{ 3.0f };
        PROPERTY( Category = "Climb", DisplayName = "Lateral Speed", Min = 0.0, Tooltip = "Sideways climb speed (climbable wall); 0 = ladder or rope", Units = "m/s" )
        float32 _lateralSpeed{ 0.0f };
        PROPERTY( Category = "Climb", DisplayName = "Swing", Tooltip = "Rope: can swing and jump off sideways" )
        uint8 _bSwing : 1;
    };
} // namespace sw
