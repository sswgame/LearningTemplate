#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Trade/Runtime/TradeTypes.h"

#include "Core/Base/Constants.h"

namespace sw
{
    optional<int32> TradeSnapshot::findSideIndex( AccountID accountID ) const
    {
        if ( accountID == kInvalidAccountID )
            return nullopt;
        if ( _arrSide[0]._accountID == accountID )
            return 0;
        if ( _arrSide[1]._accountID == accountID )
            return 1;
        return nullopt;
    }

    TradeServiceResult TradeSnapshot::getConfirmResult() const
    {
        if ( _state == TradeState::Settled )
            return TradeResult::Ok;
        if ( _state != TradeState::Failed )
            return TradeResult::WrongState;
        switch ( _closeReason )
        {
            case TradeCloseReason::InsufficientFunds:
                return TradeServiceResult::fail( OnlineError::kInsufficientFunds );
            case TradeCloseReason::CapExceeded:
                return TradeServiceResult::fail( OnlineError::kCapExceeded );
            case TradeCloseReason::NotTradable:
                return TradeResult::NotTradable;
            case TradeCloseReason::PartyLeft:
                return TradeServiceResult::fail( OnlineError::kNotFound ); // 정산 중 상대가 탈퇴로 지워졌다
            case TradeCloseReason::None:
            case TradeCloseReason::Declined:
            case TradeCloseReason::CancelledByParty:
            case TradeCloseReason::Timeout:
            case TradeCloseReason::ServerRestart:
            case TradeCloseReason::Sanctioned:
                return TradeResult::WrongState; // 정산 실패가 이 까닭으로 닫지 않는다
        }
        return TradeResult::WrongState;
    }
} // namespace sw
