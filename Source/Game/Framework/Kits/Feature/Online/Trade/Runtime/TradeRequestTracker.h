/**
 * @file TradeRequestTracker.h
 * @brief 거래 화면이 읽는 거절 · 정산의 수입니다. 거래 클라이언트의 답과 알림을 꺼내 셉니다. 지금 거래의 스냅숏은 `TradeClient::getSnapshot` 이 듭니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeClient.h"

namespace sw
{
    /**
     * @class TradeRequestTracker
     * @brief 거래 요청의 거절과 정산의 수입니다. 게임 스레드에서 씁니다. 답 · 알림 버퍼를 비우므로 클라이언트 하나에 하나만 둡니다.
     */
    class SW_KIT_API TradeRequestTracker final
    {
    public:
        TradeRequestTracker();

        /** @brief @p client 의 답 · 알림을 꺼내 셉니다. 프레임마다 부릅니다. */
        void update( TradeClient& client );

        /** @brief 마지막으로 거절된 거래 요청의 결과입니다(업무 결과 또는 공통 범주). 거절된 적이 없으면 Ok 입니다. */
        const TradeServiceResult& getLastRefusal() const { return _lastRefusal; }
        /** @brief 거절된 거래 요청 수입니다. */
        int32 getRefusedCount() const { return _refusedCount; }
        /** @brief 정산된 거래 수입니다(서버 원장이 한 번에 옮겼다). */
        int32 getSettledCount() const { return _settledCount; }

    private:
        vector<TradeClientReply>  _listReply;
        vector<TradeClientUpdate> _listUpdate;
        TradeServiceResult        _lastRefusal;
        int32                     _refusedCount;
        int32                     _settledCount;
    };
} // namespace sw
