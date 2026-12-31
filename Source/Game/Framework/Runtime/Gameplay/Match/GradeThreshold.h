/**
 * @file GradeThreshold.h
 * @brief 점수(0..100)를 등급 이름으로 바꾸는 문턱 표 한 줄입니다. 액션 스테이지 평가와 리듬 곡 등급이 같이 씁니다.
 * @details 언리얼은 등급을 데이터 테이블 행으로, 유니티는 문턱 배열로 둔다. 표 순서와 상관없이 닿은 문턱 가운데 가장 높은 것이 이긴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 점수가 `_min` 이상이면 이 등급입니다. XML: `<Grade id="S" min="90"/>`. */
    REFLECT()
    struct GradeThreshold
    {
        REFLECT_BODY();

        PROPERTY( Name = "id", Required, InheritKey )
        hashed_string _grade{};
        PROPERTY( Name = "min", Required, Min = 0.0, Max = 100.0 )
        float32 _min{ 0.0f };

        /** @brief @p score 가 닿은 문턱 가운데 가장 높은 줄입니다. 어디에도 닿지 않으면 nullptr 입니다. 가중 평균의 부동소수 오차로 문턱 바로 아래가 되지 않게 느슨한 엡실론을 둔다. */
        static const GradeThreshold* find( const vector<GradeThreshold>& listThreshold, float32 score )
        {
            const GradeThreshold* pBest = nullptr;
            for ( const GradeThreshold& threshold : listThreshold )
            {
                const bool bHigher = pBest == nullptr || threshold._min > pBest->_min;
                if ( score + MathUtil::kLooseEpsilon >= threshold._min && bHigher )
                    pBest = &threshold;
            }
            return pBest;
        }
    };
} // namespace sw
