/**
 * @file ParkStaff.h
 * @brief 공원 직원(롤러코스터 타이쿤의 청소부 · 정비공 · 안내원, 주 타이쿤의 사육사)의 상태입니다.
 * @details 규칙을 돌리는 것은 `ThemeParkSimulation` 입니다(`ThemeParkSimulationOperations.cpp`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 직원의 일입니다. */
    ENUM()
    enum class ParkStaffRole : uint8
    {
        Handyman = 0, ///< 쓰레기를 치운다
        Mechanic,     ///< 고장 난 놀이기구를 고치고 점검한다
        Entertainer,  ///< 줄 선 손님의 기분을 돋운다
        Zookeeper,    ///< 우리를 돌보고 탈출한 동물을 잡는다
        Count
    };

    /** @brief 직원 한 명입니다. */
    REFLECT()
    struct ParkStaff
    {
        REFLECT_BODY();

        PROPERTY()
        float3 _position{};
        PROPERTY()
        float3 _target{}; ///< `_listRoute` 가 향하는 곳
        PROPERTY()
        vector<float3> _listRoute{}; ///< 남은 걷는 점
        PROPERTY()
        ParkStaffRole _role{ ParkStaffRole::Handyman };
    };
} // namespace sw
