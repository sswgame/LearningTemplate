#pragma once
#include "Foundation/Network/Connection/NetEndpoint.h"

namespace sw
{
    /** @brief `NetEndpoint` 의 테스트 전용 읽기 창구입니다. 운영 코드는 이 값을 부르지 않아 멤버를 private 로 닫았고, 잠금이 필요한 칸은 여기서 직접 잡는다. */
    struct NetEndpointTestAccess
    {
        /** @brief 지금 디버거 대기를 알리는지입니다(마지막 `update` 기준, Shipping 은 항상 false). */
        static bool isDebugHoldAnnounced( const NetEndpoint& endpoint )
        {
            ScopedLock<mutex> lock{ endpoint._mutex };
            return endpoint._bDebugHold == SW_TRUE;
        }
        /** @brief `update` 가 지금까지 들여다본 슬롯 수의 합입니다(기한이 된 연결만 보는지 확인한다). */
        static uint64 getSlotVisitCount( const NetEndpoint& endpoint )
        {
            ScopedLock<mutex> lock{ endpoint._mutex };
            return endpoint._slotVisitCount;
        }
    };
} // namespace sw
