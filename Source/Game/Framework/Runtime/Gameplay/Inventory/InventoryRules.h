/**
 * @file InventoryRules.h
 * @brief 게임이 데이터로 켜고 끄는 가방 규칙(칸 제한 · 무게 제한 · 내구도 · 과적 단계)입니다.
 * @details 타르코프 · 검은사막의 과적 단계처럼, 무게 비율이 단계를 넘으면 어빌리티 이펙트 하나를 건다. 감속 · 달리기 · 점프 차단은 이펙트의
 *          `MoveSpeedScale` 모디파이어와 `State.SprintBlocked` · `State.JumpBlocked` 태그로 적으므로(`MovementConstraint`) 새 벌칙도 데이터만으로 만든다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct EncumbranceTier @brief 과적 단계 하나입니다. */
    REFLECT()
    struct SW_GAME_API EncumbranceTier
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Tooltip = "Carried weight / max weight above which this tier applies" )
        float32 _fromRatio{ 0.0f };
        PROPERTY( Tooltip = "Infinite ability effect applied while this tier is the current one" )
        hashed_string _effect{};
    };

    /** @struct InventoryRules @brief 가방 하나의 규칙입니다. 기본값은 규칙 컴포넌트가 없는 가방과 같습니다. */
    REFLECT()
    struct SW_GAME_API InventoryRules
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Off: the bag grows as needed and only weight limits it" )
        bool _bSlotLimit{ true };
        PROPERTY( Tooltip = "Off: weight never refuses an item" )
        bool _bWeightLimit{ true };
        PROPERTY( Tooltip = "Off: items do not wear out" )
        bool _bDurability{ true };
        PROPERTY( Min = 1.0, Tooltip = "How many times the max weight can be picked up (1: up to the limit)" )
        float32 _overloadRatio{ 1.0f };
        PROPERTY( Tooltip = "Encumbrance tiers in ascending ratio order" )
        vector<EncumbranceTier> _listTier{};

        /** @brief 무게 비율 @p loadRatio 의 단계입니다. 0 은 과적 아님, n 은 `_listTier[n-1]` 입니다. */
        int32 findTier( float32 loadRatio ) const
        {
            int32 tier = 0;
            for ( size_t index = 0; index < _listTier.size(); ++index )
            {
                if ( loadRatio > _listTier[index]._fromRatio )
                    tier = static_cast<int32>( index ) + 1;
            }
            return tier;
        }
    };
} // namespace sw
