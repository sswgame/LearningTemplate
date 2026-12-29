/**
 * @file TradeTypes.h
 * @brief 거래 키트의 와이어 타입입니다. 클라이언트와 서버가 공유하며 항목, 상태, 닫힌 이유, 결과, 한쪽, 스냅샷을 정의합니다.
 * @details 플레이어 간 거래는 양쪽 제시, 잠금, 양쪽 확정 순서로 진행하며, 정산은 에스크로 없이 원장 이동 하나로 처리한다(분개 키는 거래 id). 사용자가 정한 방식이다.
 *          제시를 바꾸면 양쪽의 잠금과 확정이 풀리고 제시 버전이 올라간다. 확정은 "내가 본 (내 버전, 상대 버전)" 을 싣는다. 바꿔치기 사기를 막으려는 것이며 WoW 와 언리얼 예제의 거래창과 같은 규칙이다.
 *          와이어에는 스키마 결합형으로, 저장소의 거래 레코드에는 자기 기술형(A, 거래 표 `trade_session` 의 레코드 형식 `TradeSessionRecord`)으로 실린다. 배치는 아래 `PROPERTY` 선언 순서와 키가 정한다.
 *          자산 id 상한은 `PROPERTY( MaxCount = LedgerConstant::kMaxAssetIDSize )` 로 원장 상수를 이름으로 가리킨다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 거래 상한 값들입니다. */
    struct TradeConstant
    {
        static constexpr int32    kMaxLegsPerSide  = 8;                          ///< 원장 이동 항목은 16개이며 양쪽이 8개씩이다
        static constexpr int32    kMaxLegsOnWire   = kMaxLegsPerSide * 2;        ///< 요청 · 응답 한 번이 싣는 항목 수이며 양쪽 항목 수의 합이다
        static constexpr int32    kMaxPeerNameSize = 64;                         ///< 신청 요청의 상대 표시 이름(UTF-8 바이트)이다
        static constexpr Duration kExpiryRetry     = Duration::fromSeconds( 5 ); ///< 시한 처리가 저장소 실패로 졌을 때 다시 시도할 간격이다
    };

    /** @brief 거래 상태입니다. 와이어와 저장에 쓰는 값입니다. */
    ENUM()
    enum class TradeState : uint8
    {
        Invited = 0, ///< 신청했다. 상대가 받으면 Open 이 된다
        Open,        ///< 제시, 잠금, 확정을 진행 중이다
        Settled,     ///< 정산했다. 분개 하나로 처리한다
        Failed,      ///< 정산할 때 잔액이 모자라거나 상한을 넘었거나 넘길 수 없는 장비가 있었다. 아무것도 움직이지 않았다
        Cancelled,   ///< 취소, 거절, 떠남, 시한, 재시작으로 닫혔다. 아무것도 움직이지 않았다
    };

    /** @brief 거래가 닫힌 이유입니다. 와이어와 저장에 쓰는 값입니다. */
    ENUM()
    enum class TradeCloseReason : uint8
    {
        None = 0,
        Declined,
        CancelledByParty,
        PartyLeft,
        Timeout,
        ServerRestart,
        Sanctioned,
        InsufficientFunds,
        CapExceeded,
        NotTradable, ///< 올린 뒤 장비의 이전 횟수가 바닥났다
    };

    /** @brief 거래 호출의 결과입니다. 와이어 값입니다. */
    ENUM()
    enum class TradeResult : uint8
    {
        Ok = 0,
        NotParty,
        AlreadyTrading, ///< 신청한 쪽이 이미 다른 거래 중이다
        PeerOffline,
        PeerBusy,    ///< 상대가 이미 다른 거래 중이다
        WrongState,  ///< 그 상태에서 할 수 없는 명령이다
        StaleOffer,  ///< 확정이 본 버전이 지금 버전과 다르다. 그사이 제시가 바뀌었다
        NotTradable, ///< 거래할 수 없는 자산이다
        TooManyLegs,
        YouBlocked, ///< 신청한 쪽이 상대를 막았다(친구 키트의 차단). 상대가 신청한 쪽을 막았으면 막음을 드러내지 않고 PeerOffline 이다
        Count,
    };

    /**
     * @brief 거래 결과입니다. 업무 결과(`TradeResult`) 또는 공통 범주(`OnlineError`)입니다.
     * @details 없는 거래는 `kNotFound`, 잠금 · 정산 때 잔액이 모자라면 `kInsufficientFunds`, 받으면 상한을 넘으면 `kCapExceeded` 이다(정산 실패는 거래를 그 까닭으로 닫는다).
     *          규칙 밖 값(자기 자신 · 0 · 범위 밖 양 · 겹친 자산)은 `kInvalidRequest`, 저장소 장애는 `kUnavailable`(같은 멱등 키로 다시 한다)이다.
     */
    using TradeServiceResult = OnlineServiceResult<TradeResult>;

    /** @brief 거래의 한쪽입니다. */
    REFLECT()
    struct TradeSide
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = TradeConstant::kMaxLegsPerSide )
        vector<LedgerAssetAmount> _listLeg{}; ///< 상한은 `TradeConstant::kMaxLegsPerSide` 와 같다
        /// `_listLeg` 의 장비 개체(인스턴스 아이템)마다 서버가 원장에서 읽어 채운 상태다. 상대 거래 창이 강화 · 끼운 어빌리티를 보인다(클라이언트가 보낸 값이 아니다)
        PROPERTY( MaxCount = TradeConstant::kMaxLegsPerSide )
        vector<LedgerItem> _listItem{};
        PROPERTY()
        AccountID _accountID{ kInvalidAccountID };
        PROPERTY()
        uint32 _offerRevision{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bLocked{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bConfirmed{ SW_FALSE };
    };

    /** @brief 거래 하나의 스냅샷입니다. 두 당사자에게 알리는 값입니다. */
    REFLECT()
    struct SW_KIT_API TradeSnapshot
    {
        REFLECT_BODY();
        PROPERTY()
        TradeSide _arrSide[2]{}; ///< 0번이 신청한 쪽이다
        PROPERTY()
        uint64 _tradeID{ 0 };
        PROPERTY( Name = "_createdMs" )
        UnixMilliseconds _created{};
        PROPERTY( Name = "_updatedMs" )
        UnixMilliseconds _updated{};
        PROPERTY()
        TradeState _state{ TradeState::Invited };
        PROPERTY()
        TradeCloseReason _closeReason{ TradeCloseReason::None };

        /** @brief 계정의 쪽 번호(0 또는 1)를 반환합니다. 당사자가 아니면 비어 있습니다. */
        [[nodiscard]] optional<int32> findSideIndex( AccountID accountID ) const;
        bool                          isClosed() const { return _state == TradeState::Settled || _state == TradeState::Failed || _state == TradeState::Cancelled; }
        bool                          isBothConfirmed() const { return _arrSide[0]._bConfirmed == SW_TRUE && _arrSide[1]._bConfirmed == SW_TRUE; }
        /**
         * @brief 이 스냅샷이 들고 있던 @p held 를 대신해도 되는가입니다. 같은 거래면 갱신 시각이, 다른 거래면 만든 시각이 뒤지지 않아야 합니다.
         * @details 한 계정은 거래를 하나만 하므로(`AlreadyTrading` · `PeerBusy`) 먼저 만든 거래의 소식은 이미 끝난 거래의 늦은 답 · 알림이다.
         */
        [[nodiscard]] bool canReplace( const TradeSnapshot& held ) const { return _tradeID == held._tradeID ? _updated >= held._updated : _created >= held._created; }
        /** @brief 닫힌 거래에 보내는 확정의 결과입니다. 정산했으면 Ok, 정산 실패는 그 까닭의 공통 범주(잔액 · 상한 · 상대 탈퇴는 `kNotFound`), 그 밖의 닫힘은 WrongState 입니다. */
        [[nodiscard]] TradeServiceResult getConfirmResult() const;
    };
} // namespace sw
