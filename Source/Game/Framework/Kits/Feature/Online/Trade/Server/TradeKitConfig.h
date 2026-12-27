/**
 * @file TradeKitConfig.h
 * @brief 거래 키트의 서버 설정입니다(`_mapKit` 의 `trade` 객체).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeTypes.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Server/OnlineServerConfig.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 거래 한 건의 시한입니다. 둘 다 필수이며 코드 기본값이 없다(감사 O-18). 거래 로직(`TradeLogic` · `TradeStoreLogic`)이 이 형식을 그대로 받는다. */
    REFLECT()
    struct SW_KIT_SERVER_API TradeSessionSettings
    {
        REFLECT_BODY();
        /** @brief 신청이 답을 기다리는 시간입니다. 지나면 거래가 닫힌다. */
        PROPERTY( Required, Min = 1000, Max = 600000, Units = ms )
        Duration _inviteTimeout{};
        /** @brief 수락한 거래가 움직임 없이 열려 있을 수 있는 시간입니다. 지나면 거래가 닫힌다. */
        PROPERTY( Required, Min = 1000, Max = 3600000, Units = ms )
        Duration _idleTimeout{};

        /** @brief 열린 거래 @p trade 가 움직임 없이 닫히는 시각입니다. 신청 중이면 신청 시한, 아니면 유휴 시한이다. */
        UnixMilliseconds computeIdleDeadline( const TradeSnapshot& trade ) const { return trade._updated + ( trade._state == TradeState::Invited ? _inviteTimeout : _idleTimeout ); }
    };

    /** @brief 거래 키트의 서버 설정입니다. */
    REFLECT()
    struct TradeKitConfig
    {
        REFLECT_BODY();
        /** @brief 종류 전체를 거래할 수 있는 자산 종류입니다(예: `Item`). 이 목록과 `_listTradableDefinitionID` 가운데 하나는 비어 있지 않아야 합니다. */
        PROPERTY()
        vector<LedgerAssetKind> _listTradableKind{};
        /** @brief 거래할 수 있는 정의 id 입니다(예: `cur.gold`). 인스턴스 아이템은 정의 id `item.<정의>` 로 맞춘다(`LedgerAssetID::getDefinitionID`). */
        PROPERTY()
        vector<string> _listTradableDefinitionID{};
        /** @brief 한쪽이 내놓을 수 있는 자산 줄 수입니다. */
        PROPERTY( Required, Min = 1 )
        int32 _maxLegsPerSide{ 0 };
        /** @brief 닫힌 거래 레코드의 TTL 입니다. TTL 쓸기가 닫은 뒤 이 기간이 지난 거래를 지웁니다(분쟁 조회 기간). */
        PROPERTY( Required )
        ServiceTTLConfig _closedSessionTTL{};
        /** @brief 거래 한 건의 시한입니다. */
        PROPERTY( Required )
        TradeSessionSettings _session{};
    };
} // namespace sw
