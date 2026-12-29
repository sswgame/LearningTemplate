/**
 * @file TradeSessionSettings.h
 * @brief 거래 한 건의 시한 설정입니다. 키트 설정(`_mapKit` 의 `trade` 객체, `TradeOnlineServerKit.cpp`)이 담습니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"

#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeTypes.h"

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
} // namespace sw
