/**
 * @file ProxyProtocolHeaderTestAccess.h
 * @brief 테스트가 `ProxyProtocolHeader` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Foundation/Network/Transport/ProxyProtocolAcceptTransport.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "ProxyProtocolHeaderTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ProxyProtocolHeaderTestAccess @brief `ProxyProtocolHeader` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ProxyProtocolHeaderTestAccess
    {
        static constexpr const utf8* kAppendIpv4 = "appendIpv4";

        static void appendIpv4( vector<uint8>& outBytes, const NetAddress& source, const NetAddress& destination ) { test::ReflectedMethod<void( vector<uint8>&, const NetAddress&, const NetAddress& )>::callStatic<ProxyProtocolHeader>( kAppendIpv4, outBytes, source, destination ); }
    };
} // namespace sw
