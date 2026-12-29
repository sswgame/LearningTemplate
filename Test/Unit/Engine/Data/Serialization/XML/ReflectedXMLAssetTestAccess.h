/**
 * @file ReflectedXMLAssetTestAccess.h
 * @brief 테스트가 `ReflectedXMLAsset` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Serialization/XML/ReflectedXMLFile.h"

#if defined( SW_SHIPPING )
    #error "ReflectedXMLAssetTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ReflectedXMLAssetTestAccess @brief `ReflectedXMLAsset` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ReflectedXMLAssetTestAccess
    {
        template <typename Object, typename... Args>
        static decltype( auto ) loadFromFile( Object& self, Args&&... args )
        {
            return self.loadFromFile( std::forward<Args>( args )... );
        }
    };
} // namespace sw
