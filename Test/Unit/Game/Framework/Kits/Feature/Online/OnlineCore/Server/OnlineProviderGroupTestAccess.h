/**
 * @file OnlineProviderGroupTestAccess.h
 * @brief 테스트가 `OnlineProviderGroup` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroup.h"

#if defined( SW_SHIPPING )
    #error "OnlineProviderGroupTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct OnlineProviderGroupTestAccess @brief `OnlineProviderGroup` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct OnlineProviderGroupTestAccess
    {
        template <typename Object, typename... Args>
        static decltype( auto ) initialize( Object& self, Args&&... args )
        {
            return self.initialize( std::forward<Args>( args )... );
        }
    };
} // namespace sw
