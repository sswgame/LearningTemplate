/**
 * @file DebugHUDBudgetPolicy.h
 * @brief 디버그 HUD 줄의 기본 예산(`Config/Dev/DevConfig.json:_debugHUDBudget`)입니다. 넘은 줄은 경고색 · `(warning)` 이 됩니다.
 * @details 언리얼 `stat` 그룹의 예산 표 · 유니티 Profiler 의 목표 프레임 선처럼 값마다의 상한은 코드가 아니라 데이터에 둡니다. `hud.budget` 이 실행 중에 덮고, `hud.budget reset` 이 데이터로 되돌립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/System/Config/ConfigFileID.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct DebugHUDBudgetEntry @brief 섹션 `_section` 의 줄 `_label` 값의 첫 수가 `_maxValue` 를 넘으면 경고입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API DebugHUDBudgetEntry
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _section{};
        PROPERTY( Required )
        string _label{};
        PROPERTY( Required, Min = 0.0 )
        float32 _maxValue{ 0.0f };
    };

    /** @struct DebugHUDBudgetPolicy @brief 파일 머리말 참고. */
    REFLECT()
    struct SW_DEV_ENGINE_API DebugHUDBudgetPolicy
    {
        REFLECT_BODY();

        static constexpr ConfigFileID<DebugHUDBudgetPolicy> kConfigFile{ kDevConfigFile, "_debugHUDBudget" };

        PROPERTY( Required )
        vector<DebugHUDBudgetEntry> _listBudget{};
    };
} // namespace sw
