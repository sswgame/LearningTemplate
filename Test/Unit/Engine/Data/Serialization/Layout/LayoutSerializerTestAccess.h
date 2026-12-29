/**
 * @file LayoutSerializerTestAccess.h
 * @brief 테스트가 `LayoutSerializer` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"

#if defined( SW_SHIPPING )
    #error "LayoutSerializerTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct LayoutSerializerTestAccess @brief `LayoutSerializer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LayoutSerializerTestAccess
    {
        template <typename T>
        static bool equals( const T& a, const T& b )
        {
            return LayoutSerializer::equalsWithSchema( LayoutSerializer::requireSchema<T>(), &a, &b );
        }
    };
} // namespace sw
