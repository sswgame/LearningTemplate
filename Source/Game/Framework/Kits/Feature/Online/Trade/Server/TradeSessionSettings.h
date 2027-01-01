/**
 * @file TradeSessionSettings.h
 * @brief 거래 한 건의 시한과 신청 속도 제한의 설정입니다. 키트 설정(`_mapKit` 의 `trade` 객체, `TradeOnlineServerKit.cpp`)이 담습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Time/Duration.h"

#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeTypes.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 거래 신청의 속도 제한입니다. 신청마다 상대에게 푸시가 가므로 보낸 계정과 받는 계정을 따로 센다(서버 전체 창, 파티 초대와 같은 규칙).
     * @details 받는 쪽 창은 여러 계정이 나눠 보내는 도배를 묶는다. 어느 쪽이든 넘으면 `kRateLimited` 이다.
     */
    REFLECT()
    struct SW_KIT_SERVER_API TradeInviteSettings
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 1000, Max = 3600000, Units = ms )
        Duration _span{}; ///< 두 창의 길이
        PROPERTY( Required, Min = 1 )
        int32 _sentLimit{ 0 }; ///< 계정 하나가 `_span` 안에 보낼 수 있는 신청 수. 상대 이름을 찾기 전에 센다
        PROPERTY( Required, Min = 1 )
        int32 _receivedLimit{ 0 }; ///< 계정 하나가 `_span` 안에 받을 수 있는 신청 수
    };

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
} // namespace sw
