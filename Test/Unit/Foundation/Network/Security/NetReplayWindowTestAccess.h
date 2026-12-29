/**
 * @file NetReplayWindowTestAccess.h
 * @brief 테스트가 `NetReplayWindow` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Foundation/Network/Security/NetPacketSealer.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "NetReplayWindowTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct NetReplayWindowTestAccess @brief `NetReplayWindow` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NetReplayWindowTestAccess
    {
        static constexpr const utf8* kHighestField = "_highest";
        static constexpr const utf8* kHasReceivedField = "_bHasReceived";

        static uint64 getHighest( const NetReplayWindow& self ) { return test::ReflectedFieldRead::read<uint64>( self, kHighestField ); }
        static bool   hasReceived( const NetReplayWindow& self ) { return test::ReflectedFieldRead::read<uint8>( self, kHasReceivedField ) == SW_TRUE; }
    };
} // namespace sw
