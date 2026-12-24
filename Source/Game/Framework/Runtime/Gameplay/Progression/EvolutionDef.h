/**
 * @file EvolutionDef.h
 * @brief 진화 분기 하나(`EvolutionDef`)와 그 조건 판정입니다. 종 · 장비 · 스킬이 같은 조건 칸(아이템 · 레벨 · 친밀도 · 시간대 · 장소 · 교환)을 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ItemDef;

    /** @brief 지금 대상의 상태와 일어난 계기(아이템 사용 · 교환 · 성장)입니다. */
    struct EvolutionContext
    {
        hashed_string _itemID{};    ///< 쓴 아이템. 비어 있으면 아이템 계기가 아니다
        hashed_string _timeOfDay{}; ///< 지금 시간대
        hashed_string _place{};     ///< 지금 장소
        int32         _level{ 0 };
        int32         _friendship{ 0 };
        bool          _bTrade{ false }; ///< 교환 직후
    };

    /**
     * @brief `<Evolve to="…" item="…" level="16" friendship="220" time="Night" place="glade" trade="true"/>` 분기 하나입니다. 적은 조건이 모두 맞아야 합니다.
     * @details 계기는 서로 섞이지 않는다: `item` 이 있으면 그 아이템을 쓸 때만, `trade` 면 교환 직후에만, 둘 다 없으면 레벨업 같은 성장 때만 본다(포켓몬의 돌 · 교환 · 레벨 진화).
     */
    REFLECT()
    struct SW_GAME_API EvolutionDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "to", Required )
        hashed_string _targetID{};
        PROPERTY( Name = "item" )
        CatalogKey<ItemDef> _itemID{};
        PROPERTY( Min = 0 )
        int32 _level{ 0 }; ///< 0이면 레벨 조건이 없다
        PROPERTY( Min = 0 )
        int32 _friendship{ 0 }; ///< 0이면 친밀도 조건이 없다
        PROPERTY( Name = "time" )
        hashed_string _timeOfDay{}; ///< 비면 아무 때나
        PROPERTY( Name = "place" )
        hashed_string _place{}; ///< 비면 아무 데서나
        PROPERTY( Name = "trade" )
        bool _bTrade{ false };

        bool isMet( const EvolutionContext& context ) const
        {
            const bool bTriggerMatches = _itemID.key() == context._itemID && _bTrade == context._bTrade;
            const bool bGrown          = context._level >= _level && context._friendship >= _friendship;
            const bool bAtTime         = _timeOfDay.empty() || _timeOfDay == context._timeOfDay;
            const bool bAtPlace        = _place.empty() || _place == context._place;
            return bTriggerMatches && bGrown && bAtTime && bAtPlace;
        }
    };
} // namespace sw
