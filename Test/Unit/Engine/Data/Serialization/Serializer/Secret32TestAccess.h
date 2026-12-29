/**
 * @file Secret32TestAccess.h
 * @brief 테스트가 `Secret32` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Hash/SecureUtil.h"

#include "Engine/Data/Serialization/Serializer/SecretText.h"

#if defined( SW_SHIPPING )
    #error "Secret32TestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct Secret32TestAccess @brief `Secret32` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct Secret32TestAccess
    {
        static bool isEqual( const Secret32& self, const Secret32& other )
        {
            return SecureUtil::equalsConstantTime( self._byteArray, other._byteArray, sizeof( self._byteArray ) );
        }
    };
} // namespace sw
