/**
 * @file TrafficRules.h
 * @brief 차량 통행의 순수 규칙입니다 — 신호 주기와 앞차 · 정지선에 맞춘 속도. 차로 그래프(`TrafficLaneComponent`)와 통행 차(`TrafficVehicleComponent`)가 읽습니다.
 * @details 언리얼 ZoneGraph + Mass Traffic 의 자리를 줄인 것이다: 차로는 스플라인, 교차로는 다음 차로 목록, 신호는 차로 끝의 정지선.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 신호등 색입니다. */
    ENUM()
    enum class TrafficLight : uint8
    {
        Green = 0,
        Yellow,
        Red,
    };

    /** @struct TrafficSignalCycle @brief 차로 끝 신호의 주기입니다(초). 초록 시간이 0 이면 신호가 없는 차로입니다. */
    REFLECT()
    struct SW_GAME_API TrafficSignalCycle
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Tooltip = "0 = no signal on this lane", Units = s )
        float32 _greenTime{ 0.0f };
        PROPERTY( Min = 0.0, Units = s )
        float32 _yellowTime{ 3.0f };
        PROPERTY( Min = 0.0, Units = s )
        float32 _redTime{ 10.0f };
        PROPERTY( Min = 0.0, Tooltip = "Time into the cycle at the start; crossing lanes use different offsets", Units = s )
        float32 _offset{ 0.0f };

        /** @brief 통행 시계 @p time(초)의 색입니다. 신호가 없으면 늘 초록입니다. */
        TrafficLight computeLight( float32 time ) const;
    };

    /** @struct TrafficRules @brief 통행 차의 속도 · 정지 규칙입니다. */
    struct SW_GAME_API TrafficRules
    {
        static constexpr float32 kAcceleration     = 3.0f;   ///< 출발 가속(m/s2)
        static constexpr float32 kDeceleration     = 4.0f;   ///< 편안한 감속(m/s2)
        static constexpr float32 kHardDeceleration = 6.0f;   ///< 노랑에 설 수 있는지 판정하는 감속(m/s2)
        static constexpr float32 kMinGap           = 2.0f;   ///< 앞차와 두는 간격(m)
        static constexpr float32 kStopMargin       = 1.0f;   ///< 정지선 앞에 서는 거리(m)
        static constexpr float32 kNoLimit          = 1.0e6f; ///< 막는 것이 없을 때의 거리(m)

        /** @brief 남은 빈 거리 @p freeDistance 안에서 설 수 있는 속도를 @p desiredSpeed 이하로 냅니다. */
        [[nodiscard]] static float32 computeApproachSpeed( float32 desiredSpeed, float32 freeDistance );
        /** @brief 정지선까지 @p remaining 남은 차가 이 신호에 서야 하면 true 입니다. 노랑은 설 수 있을 때만 섭니다. */
        [[nodiscard]] static bool shouldStop( TrafficLight light, float32 remaining, float32 speed );
    };
} // namespace sw
