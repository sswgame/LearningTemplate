/**
 * @file NetReplayWindowTestAccess.h
 * @brief 테스트가 `NetReplayWindow` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Foundation/Network/Security/NetPacketSealer.h"

#if defined( SW_SHIPPING )
    #error "NetReplayWindowTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct NetReplayWindowTestAccess @brief `NetReplayWindow` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct NetReplayWindowTestAccess
    {
        static uint64 getHighest( const NetReplayWindow& self ) { return self._highest; }
        static bool   hasReceived( const NetReplayWindow& self ) { return self._bHasReceived == SW_TRUE; }
    };
} // namespace sw
