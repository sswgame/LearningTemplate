#pragma once
/**
 * @file MetroidvaniaSoulRule.h
 * @brief 공격으로 모은 영혼과 그것을 써서 버튼을 누른 채 회복하는 집중의 규칙입니다(할로우 나이트). 수치는 `<Rules>` 의 `soul…` · `focus…` 칸입니다.
 */
#include "Core/Base/TypeAliases.h"
#include "Core/Time/Duration.h"

namespace sw
{
    /** @brief 영혼 칸의 규칙입니다. 값은 판이 쥐고 여기는 계산만 합니다. */
    struct MetroidvaniaSoulRule
    {
        static int32 gain( int32 soul, int32 amount, int32 soulMax )
        {
            const int32 filled = soul + ( amount > 0 ? amount : 0 );
            return filled < soulMax ? filled : soulMax;
        }

        /**
         * @brief 집중을 @p step 만큼 흘립니다. 버튼을 놓았거나 영혼이 모자라면 처음부터 다시입니다.
         * @return 이번에 한 번 채웠으면 true 이고, 그때 영혼에서 @p cost 를 뺐다(누른 채면 다음 번을 이어 채운다).
         */
        [[nodiscard]] static bool advanceFocus( int32& inoutSoul, Duration& inoutFocused, bool bHolding, Duration step, int32 cost, Duration needed )
        {
            if ( bHolding == false || inoutSoul < cost )
            {
                inoutFocused = Duration::zero();
                return false;
            }
            inoutFocused += step;
            if ( inoutFocused < needed )
                return false;
            inoutFocused = Duration::zero();
            inoutSoul -= cost;
            return true;
        }
    };
} // namespace sw
