/**
 * @file MonsterSpawnDef.h
 * @brief 싸움터 평면에 세울 몬스터 하나(종 id 와 자리)입니다. 액션 룸의 배치와 지역 표의 전투(`<Hall|Boss monster at/>`)가 함께 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 세울 몬스터 하나입니다. 종 id(`MonsterCatalog`)와 평면 위 자리(m)입니다. */
    REFLECT()
    struct SW_KIT_BASE_API MonsterSpawnDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "monster", Tooltip = "Monster id (MonsterCatalog)" )
        hashed_string _monsterID{};
        PROPERTY( Required, Name = "at", Units = m, Tooltip = "Room-plane position", Meta = "Shape=None" )
        float2 _position{ 0.0f, 0.0f };
    };
} // namespace sw
