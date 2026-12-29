/**
 * @file DynamicLibraryTestAccess.h
 * @brief 테스트가 `DynamicLibrary` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Module/DynamicLibrary.h"

#if defined( SW_SHIPPING )
    #error "DynamicLibraryTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct DynamicLibraryTestAccess @brief `DynamicLibrary` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DynamicLibraryTestAccess
    {
        static string findImageNameContaining( const void* pAddress ) { return DynamicLibrary::findImageNameContaining( pAddress ); }
    };
} // namespace sw
