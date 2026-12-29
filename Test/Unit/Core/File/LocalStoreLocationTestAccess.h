/**
 * @file LocalStoreLocationTestAccess.h
 * @brief 테스트가 `LocalStoreLocation` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/File/UserDataPath.h"
#include "Core/Memory/Memory.h"

#if defined( SW_SHIPPING )
    #error "LocalStoreLocationTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct LocalStoreLocationTestAccess @brief `LocalStoreLocation` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct LocalStoreLocationTestAccess
    {
        static LocalStoreLocation memory()
        {
            return LocalStoreLocation( LocalStoreLocation::Type::Memory, string{} );
        }
    };
} // namespace sw
