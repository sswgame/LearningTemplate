/**
 * @file BeastHuntCamp.h
 * @brief 사냥과 사냥 사이의 야영지 상태입니다 — 재료 창고, 요리해 둔 식사와 남은 효과 시간, 마친 사냥 수(계절).
 * @details 계절은 사냥을 마칠 때마다 다음으로 넘어갑니다. 이 미니게임에는 낮밤 · 달력이 없어 진행 수를 시간 축으로 씁니다
 *          (몬스터 헌터 와일즈도 퀘스트 · 휴식 뒤에 환경이 바뀝니다).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"

namespace sw
{
    class BeastHuntCatalog;
    class LootCatalog;
    struct BeastHuntMealDef;

    /**
     * @class BeastHuntCamp
     * @brief 야영지 상태입니다. 플랫폼 진행 파일 하나로 저장합니다(`PlayerStatsSubsystem::writeProgress`).
     */
    class SW_KIT_API BeastHuntCamp
    {
    public:
        static constexpr StateFormatDesc kStateFormat{ "BHCP" };

        /** @brief 진행 파일의 바이트입니다. 음수 횟수 · 시간과 빈 재료 줄은 거절하고 상태는 그대로입니다. */
        SW_DECLARE_STATE_IO();

        /** @brief 저장이 없는 첫 야영지(`<Pantry>` 재료)로 되돌립니다. */
        void reset( const BeastHuntCatalog& catalog );

        /** @brief 지금 계절의 번호입니다. 계절이 없는 데이터면 0 입니다. */
        int32 findSeasonIndex( const BeastHuntCatalog& catalog ) const;
        /** @brief @p meal 을 지금 고르고 출발할 수 있는지(재료가 없는 식사이거나 요리해 뒀는지)입니다. */
        bool isMealReady( const BeastHuntMealDef& meal ) const;
        /** @brief 요리해 둔 @p meal 의 남은 효과 시간입니다. 0 이면 식사 데이터의 시간 그대로입니다. */
        Duration findMealTime( const BeastHuntMealDef& meal ) const;
        /** @brief 재료를 써서 @p meal 을 요리해 둡니다(앞 요리는 버린다). 재료가 없거나 모자라면 false 이고 그대로입니다. */
        [[nodiscard]] bool cook( const BeastHuntMealDef& meal );
        /**
         * @brief 마친 사냥 하나를 반영합니다. 이겼으면 전리품 @p listHaul 과 계절 채집을 창고에 넣고, 쓴 식사의 남은 시간 @p mealTimeLeft 를 적습니다.
         * @param seed 계절 채집을 굴리는 씨앗입니다.
         */
        void settleHunt( const BeastHuntCatalog& catalog, const LootCatalog& loot, const BeastHuntMealDef& meal, Duration mealTimeLeft, const vector<hashed_string>& listHaul,
                         bool bWon, uint32 seed );

        const ItemStackList& getPantry() const { return _pantry; }
        const hashed_string& getCookedMeal() const { return _cookedMeal; }
        int32                getHuntCount() const { return _huntCount; }
        /** @brief 마친 사냥 수를 바꿔 계절을 고릅니다(시나리오 · 확인용). */
        void setHuntCount( int32 count ) { _huntCount = count; }

    private:
        ItemStackList _pantry{};
        hashed_string _cookedMeal{};
        Duration      _cookedTime{}; ///< 시간제 식사의 남은 효과 시간
        int32         _huntCount{ 0 };
    };
} // namespace sw
