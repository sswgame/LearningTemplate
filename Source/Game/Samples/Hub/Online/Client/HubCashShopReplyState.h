/**
 * @file HubCashShopReplyState.h
 * @brief 캐시 상점 · 거래소 창구(`HubCashShopComponent`)가 낸 요청의 답이 남기는 상태입니다. 화면의 "마지막 요청" 줄과 감시 값 `Hub.CashShopLastReply` 가 읽습니다.
 * @details 답은 이 상태를 약한 참조로 잡는다 — 컴포넌트가 먼저 사라지면 끊긴다. 서버 없이 정해지는 판정만 담아 창구 없이 테스트한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

namespace sw
{
    /** @brief 거래 요청의 마지막 결과와 새로 고침(지갑 · 내역 · 거래소 목록)의 거절입니다. */
    struct HubCashShopReplyState
    {
        string _tradeResult{};    ///< 마지막 거래 요청의 결과 이름(`Ok` · 업무 결과 · 공통 오류). 비면 아직 없다
        string _refreshRefusal{}; ///< 새로 고침의 읽기 요청이 거절된 까닭(공통 오류 이름). 비면 거절이 없다
        uint32 _replyCount{ 0 };  ///< 보이는 줄이 바뀌는 답마다 올라 화면이 줄을 다시 만든다

        /** @brief 새로 고침을 새로 냅니다. 앞 새로 고침의 거절은 지웁니다. */
        void beginRefresh() { _refreshRefusal.clear(); }
        /** @brief 거래 요청의 답입니다. 이 답이 마지막 요청이 되므로 앞 새로 고침의 거절은 지웁니다. */
        void recordTrade( string_view resultName )
        {
            _tradeResult.assign( resultName.data(), resultName.size() );
            _refreshRefusal.clear();
            ++_replyCount;
        }
        /** @brief 읽기 요청이 거절됐습니다. 받아들여진 답은 경제 클라이언트가 캐시에 넣으므로 여기 오지 않습니다. */
        void recordRefreshRefusal( string_view errorName )
        {
            _refreshRefusal.assign( errorName.data(), errorName.size() );
            ++_replyCount;
        }
        /** @brief "마지막 요청" 줄에 적을 이름입니다. 새로 고침이 거절됐으면 그 까닭이 거래 결과보다 앞섭니다(보이는 잔액 · 목록이 낡았다). 비면 줄이 없습니다. */
        const string& getShownResult() const { return _refreshRefusal.empty() ? _tradeResult : _refreshRefusal; }
    };
} // namespace sw
