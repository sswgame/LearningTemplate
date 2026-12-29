/**
 * @file CampSupplyComponent.h
 * @brief 야영지 창고입니다(레드 데드 2 의 야영지 기부 · 사기). 가방의 물자를 넣고, 하루마다 줄어듭니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 남은 물자로 정해지는 야영지의 사기입니다. */
    ENUM()
    enum class CampMorale : uint8
    {
        Empty = 0,
        Low,
        Good,
    };

    /**
     * @class CampSupplyComponent
     * @brief 들어온 활성자의 가방에서 `_item` 을 모두 꺼내 물자에 더합니다. 물자는 날마다 `_dailyUse` 만큼 줄어듭니다.
     * @details 틱은 없습니다. 넣은 날의 양만 적고 읽을 때 지난 날만큼 뺍니다. 날짜는 씬의 판 상태(`GameStateComponent`)입니다.
     *          씬에서 `_bOnce` 를 끄고 둡니다.
     */
    REFLECT( Category = "Survival", DisplayName = "Camp Supply", Tooltip = "Takes supply from the visitor's bag; the stock runs down every game day" )
    class SW_GAME_API CampSupplyComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();

        explicit CampSupplyComponent( GameObject& owner );
        ~CampSupplyComponent() override = default;

        FUNCTION( Watch = "Camp.Supply", Tooltip = "Supplies left in the camp today" )
        int32 getSupply() const;
        FUNCTION( Watch = "Camp.Morale", Tooltip = "0 no supply, 1 low, 2 good" )
        int32 getMoraleIndex() const;

    protected:
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;

    private:
        friend struct CampSupplyComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief @p day 에 남은 물자입니다. */
        static int32 computeSupply( int32 stored, int32 storedDay, int32 day, int32 dailyUse );
        /** @brief 남은 물자 @p supply 의 사기입니다. @p goodDays 일치 이상이면 좋음입니다. */
        static CampMorale computeMorale( int32 supply, int32 dailyUse, int32 goodDays );

    private:
        PROPERTY( Category = "Camp", DisplayName = "Item", Tooltip = "Bag item the camp takes" )
        hashed_string _item{};
        PROPERTY( Category = "Camp", DisplayName = "Supply Per Item", Min = 1 )
        int32 _supplyPerItem{ 1 };
        PROPERTY( Category = "Camp", DisplayName = "Daily Use", Min = 0 )
        int32 _dailyUse{ 2 };
        PROPERTY( Category = "Camp", DisplayName = "Good Days", Min = 1, Tooltip = "Days of stock that keep the camp in good spirits" )
        int32 _goodDays{ 3 };

        PROPERTY( RuntimeState, Min = 0 )
        int32 _stored{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _storedDay{ 0 };
    };
} // namespace sw
