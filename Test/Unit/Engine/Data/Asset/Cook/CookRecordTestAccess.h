/**
 * @file CookRecordTestAccess.h
 * @brief 테스트가 `CookRecord` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Asset/Cook/CookRecord.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "CookRecordTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct CookRecordTestAccess @brief `CookRecord` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CookRecordTestAccess
    {
        static constexpr const utf8* kMakeHeader = "makeHeader";

        static string makeHeader() { return test::ReflectedMethod<string()>::callStatic<CookRecord>( kMakeHeader ); }
    };
} // namespace sw
