/**
 * @file SceneEntryDef.h
 * @brief 데이터 한 줄이 여는 씬과 여는 방식입니다 — 미니게임(`MinigameDef`)과 갈 수 있는 곳(`WorldDef`)이 이어받는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/Data/Serialization/Reference/DataPath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 씬을 여는 방식입니다. */
    ENUM()
    enum class SceneEntryMode : uint8
    {
        SubLevel,    ///< 활성 씬에 하위 레벨을 더한다(바탕 씬이 보이고 그대로 돈다 — 언리얼 레벨 인스턴스 액터 · 유니티 Additive 씬). 미니게임은 진입을 건 사물의 변환에, 월드는 적은 자리에 놓는다
        SceneSwitch, ///< 맵 씬으로 바꾼다(떠나는 씬을 `GameStateSnapshot` 으로 찍어 두고 돌아올 때 복원)
        Streaming,   ///< 셀을 나눈 맵 씬으로 바꾼다 — 그 안에서는 입구로 플레이어만 옮기면 셀이 따라온다. 씬이 스트리밍하는지는 쿠킹이 본다(`WorldDef::validateScene`)
        DataLayer,   ///< 맵 씬의 데이터 레이어를 켠다(같은 자리의 다른 모습 — 언리얼 Data Layer)
    };

    /** @brief 여는 씬과 방식입니다. */
    REFLECT()
    struct SW_GAME_API SceneEntryDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        DataPath _map; ///< 들어갈 맵 씬(에셋 id)
        PROPERTY( Required )
        SceneEntryMode _entry{ SceneEntryMode::SceneSwitch }; ///< 들어가는 방식

        /** @brief 맵 씬이 있으면 true 입니다. 없으면 @p sourceName 을 적은 오류를 남깁니다. */
        [[nodiscard]] bool validateMap( string_view sourceName ) const;
    };
} // namespace sw
