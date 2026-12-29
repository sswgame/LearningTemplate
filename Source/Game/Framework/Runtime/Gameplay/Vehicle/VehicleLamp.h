/**
 * @file VehicleLamp.h
 * @brief 차 램프(전조등 · 미등 · 제동등 · 후진등 · 방향지시등 · 비상등)를 켤지 정하는 규칙입니다. 입력은 운전 입력 · 속도 · 어두움이고 출력은 램프 깃발입니다.
 * @details 상용 주행 게임의 동작을 따른다: 어두우면 전조등 · 미등, 앞으로 가며 뒤로 당기면 제동등, 서서 뒤로 당기면 후진등, 느리게 크게 꺾으면 그쪽 방향지시등.
 *          순수 함수라 테스트와 AI 가 같은 규칙을 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 램프 종류입니다. 깃발은 `VehicleLampInput::toVehicleLampFlag` 입니다. */
    ENUM()
    enum class VehicleLamp : uint8
    {
        Headlight = 0, ///< 전조등
        Tail,          ///< 미등
        Brake,         ///< 제동등
        Reverse,       ///< 후진등
        TurnLeft,      ///< 왼쪽 방향지시등(비상등이면 함께 켜진다)
        TurnRight,     ///< 오른쪽 방향지시등
    };

    /** @struct VehicleLampInput @brief 램프를 정하는 값입니다. 운전 입력은 −1..1(앞 · 오른쪽이 +), 브레이크는 0..1 입니다. */
    struct VehicleLampInput
    {
        float32 _throttle{ 0.0f };
        float32 _steer{ 0.0f };
        float32 _brake{ 0.0f };
        float32 _forwardSpeed{ 0.0f }; ///< 차 앞 방향 속도(m/s)
        int32   _turnIntent{ 0 };      ///< AI · 플레이어가 정한 방향지시(−1 왼쪽, 1 오른쪽, 0 자동)
        bool    _bHazard{ false };     ///< 비상등
        bool    _bDark{ false };       ///< 밤이거나 젖은 날씨

        /** @brief 켜야 할 램프의 깃발(`toVehicleLampFlag` 의 합)입니다. */
        [[nodiscard]] SW_GAME_API uint32 computeFlags() const;

        /** @brief 램프 하나의 깃발 비트입니다. */
        [[nodiscard]] static constexpr uint32 toVehicleLampFlag( VehicleLamp lamp )
        {
            return 1u << static_cast<uint32>( lamp );
        }
    };

} // namespace sw
