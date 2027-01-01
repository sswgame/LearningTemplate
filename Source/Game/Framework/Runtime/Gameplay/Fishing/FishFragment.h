/**
 * @file FishFragment.h
 * @brief 아이템에 붙는 물고기 조각입니다. 언제 낚이는지(계절 · 시각 · 비)와 무게를 적고, 지금 낚이는 것 가운데 하나를 뽑습니다.
 * @details 낚이는 목록을 따로 두지 않는다 — 조각이 붙은 아이템이 곧 물고기다(언리얼 Lyra 아이템 조각). 입질을 기다렸다 채는 판정은 `TimedReaction` 이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ItemCatalog;
    struct DeterministicRandom32;
    struct ItemDef;

    /** @brief `<Item id="trout"><Fish season="Spring" fromHour="6" toHour="12" weight="3"/></Item>` 조각입니다. 시각은 [`_fromHour`, `_toHour`) 입니다. */
    REFLECT()
    struct SW_GAME_API FishFragment
    {
        REFLECT_BODY();

        static constexpr const utf8* kFragmentName = "Fish";

        PROPERTY()
        hashed_string _season{}; ///< 비면 어느 계절이든 낚인다
        PROPERTY( Min = 0, Max = 24 )
        int32 _fromHour{ 0 };
        PROPERTY( Min = 0, Max = 24 )
        int32 _toHour{ 24 };
        PROPERTY( Name = "rainOnly" )
        bool _bRainOnly{ false };
        PROPERTY( Min = 0.0 )
        float32 _weight{ 1.0f }; ///< 함께 낚이는 것들 가운데 뽑히는 몫

        /** @brief 계절 @p season · 시각 @p hour · 비 @p bRain 에 낚이면 true 입니다. */
        bool canCatch( const hashed_string& season, int32 hour, bool bRain ) const;
        /** @brief @p items 에서 지금 낚이는 물고기 하나를 `_weight` 로 뽑습니다. 뽑는 차례는 카탈로그에 적은 차례이고 난수는 한 번 씁니다. 낚이는 것이 없으면 난수를 쓰지 않고 nullptr 입니다. */
        [[nodiscard]] static const ItemDef* pickItem( const ItemCatalog& items, const hashed_string& season, int32 hour, bool bRain, DeterministicRandom32& random );
    };
} // namespace sw
