/**
 * @file PlatformThermal.h
 * @brief 기기의 열 상태를 묻는 플랫폼 질의입니다(창 계층). 자동 렌더 배율(`RenderScaleAdjuster`)이 목표 프레임 시간과 배율 상한을 낮추는 데 쓴다.
 * @details Android 는 `PowerManager.getCurrentThermalStatus`(API 29) 값을 그대로 옮기고, 열 상태를 알려 주지 않는 플랫폼(Windows · Linux · 웹 · 서버)은 `Unknown` 이다.
 *          언리얼 `FAndroidMisc::GetThermalStatus` 류 질의 · 유니티 Adaptive Performance 의 `ThermalStatus.WarningLevel` 자리다.
 */
#pragma once
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 기기의 열 상태입니다. `None` 부터 `Shutdown` 까지는 Android `PowerManager.THERMAL_STATUS_*`(0 ~ 6)와 같은 차례다.
     * @details 리플렉션 enum 이라 개발 변수(`-gv_thermalStatusForce=<이름>`)가 이름으로 고른다.
     */
    ENUM()
    enum class ThermalStatus : uint8
    {
        Unknown,   ///< 플랫폼이 알려 주지 않는다(질의 실패 포함). 제한하지 않는다
        None,      ///< 스로틀링 없음
        Light,     ///< 가벼운 스로틀링, 사용자 경험에 영향 없음
        Moderate,  ///< 중간 스로틀링
        Severe,    ///< 심한 스로틀링, 사용자 경험이 크게 나빠진다
        Critical,  ///< 플랫폼이 전력을 줄일 수 있는 만큼 줄였다
        Emergency, ///< 주요 부품이 열 때문에 꺼지고 있다
        Shutdown,  ///< 곧 꺼진다
    };

    /** @struct PlatformThermal @brief 열 상태 질의 창구입니다. 호출 하나가 바인더 IPC(Android)라 부르는 쪽이 주기를 정한다(1 초에 한 번이면 충분하다 — 피부 온도 센서가 느리다). */
    struct SW_API PlatformThermal
    {
        /** @brief 지금 열 상태입니다. 알 수 없으면 `ThermalStatus::Unknown` 입니다. 게임 스레드에서 부른다. */
        [[nodiscard]] static ThermalStatus queryStatus();
    };
} // namespace sw
