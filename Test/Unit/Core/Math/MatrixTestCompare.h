/**
 * @file MatrixTestCompare.h
 * @brief 행렬을 허용 오차로 견주는 테스트 도우미입니다.
 */
#pragma once
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"

namespace sw::test
{
    struct MatrixTestCompare
    {
        /** @brief 열여섯 성분이 모두 @p tolerance 안에서 같으면 true 입니다. 성분마다 진단이 필요하면 `SW_EXPECT_NEAR` 를 성분마다 쓴다. */
        static bool isNear( const float4x4& expected, const float4x4& actual, float32 tolerance )
        {
            for ( uint32 element = 0; element < 16; ++element )
            {
                if ( MathUtil::abs( expected.data()[element] - actual.data()[element] ) > tolerance )
                    return false;
            }
            return true;
        }
    };
} // namespace sw::test
