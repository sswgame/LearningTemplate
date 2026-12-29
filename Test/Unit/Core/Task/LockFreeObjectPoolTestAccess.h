/**
 * @file LockFreeObjectPoolTestAccess.h
 * @brief 테스트가 `LockFreeObjectPool` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Task/LockFreeObjectPool.h"

#if defined( SW_SHIPPING )
    #error "LockFreeObjectPoolTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct LockFreeObjectPoolTestAccess @brief `LockFreeObjectPool` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LockFreeObjectPoolTestAccess
    {
        template <typename Object, typename... Args>
        static decltype( auto ) getActiveCount( Object& self, Args&&... args )
        {
            return self.getActiveCount( std::forward<Args>( args )... );
        }
    };
} // namespace sw
