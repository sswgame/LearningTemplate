/**
 * @file AssetTagsTestAccess.h
 * @brief 테스트가 `AssetTags` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Serialization/Compose/AssetTags.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AssetTagsTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AssetTagsTestAccess @brief `AssetTags` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetTagsTestAccess
    {
        static constexpr const utf8* kExchange = "exchange";

        static AssetTagSet exchange( AssetTags& self, const AssetTagSet& tags ) { return test::ReflectedMethod<AssetTagSet( const AssetTagSet& )>::call( self, kExchange, tags ); }
    };
} // namespace sw
