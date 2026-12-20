#pragma once
#include "Foundation/Network/Connection/NetEndpoint.h"

namespace sw
{
    /** @brief `NetEndpoint` 의 테스트 전용 읽기 창구입니다. 운영 코드는 이 값을 부르지 않아 멤버를 private 로 닫았다. */
    struct NetEndpointTestAccess
    {
        /** @brief 지금 디버거 대기를 알리는지입니다(마지막 `update` 기준, Shipping 은 항상 false). */
        static bool isDebugHoldAnnounced( const NetEndpoint& endpoint ) { return endpoint.isDebugHoldAnnounced(); }
        /** @brief `update` 가 지금까지 들여다본 슬롯 수의 합입니다(기한이 된 연결만 보는지 확인한다). */
        static uint64 getSlotVisitCount( const NetEndpoint& endpoint ) { return endpoint.getSlotVisitCount(); }
    };
} // namespace sw
