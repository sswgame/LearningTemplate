/**
 * @file DDSFormatTestAccess.h
 * @brief 테스트가 `DDSFormat` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Asset/Image/DDSFormat.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "DDSFormatTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct DDSFormatTestAccess @brief `DDSFormat` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DDSFormatTestAccess
    {
        static constexpr const utf8* kGetFormatTable = "getFormatTable";

        static const map<uint32, DDSFormatRow>& getFormatTable() { return test::ReflectedMethod<const map<uint32, DDSFormatRow>&()>::callStatic<DDSFormat>( kGetFormatTable ); }
    };
} // namespace sw
