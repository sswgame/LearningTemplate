/**
 * @file CountTierUtil.h
 * @brief "N 개 이상 모으면 걸리는 효과" 단계 목록의 규칙 한 벌입니다. 장비 세트의 조각 수 · 한 판 선택지의 태그 수(각인) · 수렵 방어구 세트가 함께 씁니다.
 * @details 채운 단계는 모두 걸립니다(가장 높은 하나만이 아니다). 단계 정의는 `CountTierDef` 를 물려받아 개수 칸(`count`)을 얻고 자기 효과 칸(이펙트 id · 능력치)만 더합니다.
 *          디아블로 · 몬스터 헌터의 세트 효과와 스컬의 각인이 같은 규칙이라 정의를 하나로 둔다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 개수 단계 한 줄의 개수 칸(`<Bonus count="2" …>`)입니다. 단계 정의가 물려받는다. */
    REFLECT()
    struct SW_GAME_API CountTierDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1 )
        int32 _count{ 1 }; ///< 이만큼 모으면 걸린다
    };

    /** @brief 개수 단계를 고르고 검사하는 규칙입니다. @p TTier 는 `CountTierDef` 를 물려받은 단계 정의입니다. */
    struct CountTierUtil
    {
        /** @brief 모은 수 @p count 로 채운 단계마다 @p visit( 단계 ) 를 적은 순서로 부릅니다. */
        template <typename TTier, typename TVisit>
        static void forEachReached( const vector<TTier>& listTier, int32 count, TVisit&& visit )
        {
            for ( const TTier& tier : listTier )
            {
                const CountTierDef& countTier = tier;
                if ( countTier._count <= count )
                    visit( tier );
            }
        }

        /**
         * @brief 영영 걸리지 않거나 뜻이 겹치는 단계마다 @p visit( 단계, 까닭 글 ) 를 적은 순서로 부릅니다. 읽은 쪽이 자기 원소 이름을 붙여 읽기 오류로 남깁니다.
         * @details 까닭은 둘이다: 다 모아도(@p maxCount) 채울 수 없는 개수, 뒤에 또 적은 개수(둘 다 걸려 한 줄로 적은 것과 구별되지 않는다).
         */
        template <typename TTier, typename TVisit>
        static void forEachProblem( const vector<TTier>& listTier, int32 maxCount, TVisit&& visit )
        {
            for ( size_t index = 0; index < listTier.size(); ++index )
            {
                const CountTierDef& countTier = listTier[index];
                if ( maxCount < countTier._count )
                    visit( listTier[index], "다 모아도 채울 수 없는 개수다" );
                if ( VectorUtil::hasLaterDuplicateBy<&CountTierDef::_count>( listTier, index ) )
                    visit( listTier[index], "같은 개수의 단계가 둘이다" );
            }
        }
    };
} // namespace sw
