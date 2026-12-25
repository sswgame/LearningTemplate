/**
 * @file CountTierUtil.h
 * @brief "N 개 이상 모으면 걸리는 효과" 단계 목록의 규칙 한 벌입니다. 장비 세트의 조각 수 효과와 한 판 선택지의 태그 수 효과가 함께 씁니다.
 * @details 채운 단계는 모두 걸립니다(가장 높은 하나만이 아니다). 단계의 칸(효과 id · 능력치)은 쓰는 쪽의 정의가 들고, 여기서는 개수 칸(@p CountMember)만 봅니다.
 *          같은 개수를 두 번 적은 단계는 `VectorUtil::containsBy` · `findDuplicateBy` 로 봅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

namespace sw
{
    /** @brief 개수 단계를 고르는 규칙입니다. */
    struct CountTierUtil
    {
        /** @brief 모은 수 @p count 로 채운 단계마다 @p visit( 단계 ) 를 적은 순서로 부릅니다. */
        template <auto CountMember, typename TTier, typename TVisit>
        static void forEachReached( const vector<TTier>& listTier, int32 count, TVisit&& visit )
        {
            for ( const TTier& tier : listTier )
            {
                if ( tier.*CountMember <= count )
                    visit( tier );
            }
        }

        /** @brief 모두 모아도(@p maxCount) 채울 수 없는 첫 단계입니다. 없으면 nullptr 입니다. */
        template <auto CountMember, typename TTier>
        [[nodiscard]] static const TTier* findUnreachable( const vector<TTier>& listTier, int32 maxCount )
        {
            for ( const TTier& tier : listTier )
            {
                if ( maxCount < tier.*CountMember )
                    return &tier;
            }
            return nullptr;
        }
    };
} // namespace sw
