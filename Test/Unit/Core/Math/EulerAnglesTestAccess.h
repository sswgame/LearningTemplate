/**
 * @file EulerAnglesTestAccess.h
 * @brief 테스트가 `EulerAngles` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/Radians.h"

#if defined( SW_SHIPPING )
    #error "EulerAnglesTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct EulerAnglesTestAccess @brief `EulerAngles` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EulerAnglesTestAccess
    {
        static EulerAngles fromRadians( const float3& radians )
        {
            return EulerAngles{ radians._x, radians._y, radians._z };
        }
    };
} // namespace sw
