/**
 * @file LayoutSerializerTestAccess.h
 * @brief 테스트가 `LayoutSerializer` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "LayoutSerializerTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct LayoutSerializerTestAccess @brief `LayoutSerializer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LayoutSerializerTestAccess
    {
        static constexpr const utf8* kEqualsWithSchema = "equalsWithSchema";

        template <typename T>
        static bool equals( const T& a, const T& b )
        {
            const expected<const LayoutSchema*> schema = LayoutSerializer::findSchema<T>();
            SW_EXPECT_TRUE( schema.has_value() );
            return schema.has_value() && test::ReflectedMethod<bool( const LayoutSchema&, const void*, const void* )>::callStatic<LayoutSerializer>( kEqualsWithSchema, **schema, &a, &b );
        }
    };
} // namespace sw
