// LoadBotTradeProgressTest — 부하 봇의 거래 단계가 이 단계의 답 · 신청만 받는다: 지난 거래의 늦은 취소 답과 시한 뒤에 온 답은 버리고, 지난 신청 스냅샷을 새 신청으로 보지 않는다(nogpu).
#include "pch.h"

#include "Programs/OnlineLoadBot/LoadBot.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLoadBotTradeProgress )

using namespace sw;
using ReplyType = LoadBotTradeProgress::ReplyType;

namespace
{
    constexpr AccountID kInviterID = 7;
    constexpr AccountID kPeerID    = 9;

    TradeSnapshot makeSnapshot( uint64 tradeID, TradeState state )
    {
        TradeSnapshot snapshot;
        snapshot._arrSide[0]._accountID = kInviterID;
        snapshot._arrSide[1]._accountID = kPeerID;
        snapshot._tradeID               = tradeID;
        snapshot._state                 = state;
        return snapshot;
    }

    TradeClientReply makeReply( uint64 requestID, uint16 method, uint64 tradeID, TradeResult result = TradeResult::Ok )
    {
        TradeClientReply reply;
        reply._snapshot  = makeSnapshot( tradeID, TradeState::Open );
        reply._requestID = requestID;
        reply._method    = method;
        reply._result    = result;
        return reply;
    }
} // namespace

/**
 * @brief [LoadBotTradeProgressTest] 지난 거래의 취소가 실패로 늦게 와도 새 거래는 제 답을 계속 기다리고, 기다리던 답이 와야 풀린다
 * @details 결함: 요청 번호를 보지 않아 정산과 엇갈린 취소의 `WrongState` 가 다음 거래를 `trade.result` 로 끝냈다.
 */
SW_TEST_CASE( LoadBotTradeProgressTest, LateCancelReplyOfThePreviousTradeIsIgnored )
{
    LoadBotTradeProgress progress;
    progress.start( makeSnapshot( 5, TradeState::Open ) );
    progress.awaitReply( 21 );
    SW_EXPECT_TRUE( progress.applyReply( makeReply( 20, TradeProtocol::Table::getIDOf<TradeCancelMethod>(), 5, TradeResult::WrongState ) ) == ReplyType::Ignored );
    SW_EXPECT_TRUE( progress.isAwaitingReply() );
    SW_EXPECT_FALSE( progress.hasTrade() );

    SW_EXPECT_TRUE( progress.applyReply( makeReply( 21, TradeProtocol::Table::getIDOf<TradeInviteMethod>(), 6 ) ) == ReplyType::Accepted );
    SW_EXPECT_FALSE( progress.isAwaitingReply() );
    SW_EXPECT_EQUAL( uint64{ 6 }, progress.getTradeID() );

    progress.awaitReply( 22 );
    SW_EXPECT_TRUE( progress.applyReply( makeReply( 22, TradeProtocol::Table::getIDOf<TradeLockMethod>(), 6, TradeResult::WrongState ) ) == ReplyType::Failed ); // 기다리던 답의 실패는 단계의 실패다
}

/** @brief [LoadBotTradeProgressTest] 시한으로 끝난 단계의 답이 다음 단계에 와도 새 단계의 거래가 되지 않는다. 늦게 성사된 신청만 닫으라고 따로 알린다 */
SW_TEST_CASE( LoadBotTradeProgressTest, ReplyAfterTheTimeoutDoesNotBecomeTheNextTrade )
{
    LoadBotTradeProgress progress;
    progress.start( TradeSnapshot{} );
    progress.awaitReply( 30 ); // 답이 오기 전에 시한이 지났다
    progress.start( TradeSnapshot{} );
    SW_EXPECT_FALSE( progress.isAwaitingReply() );

    SW_EXPECT_TRUE( progress.applyReply( makeReply( 30, TradeProtocol::Table::getIDOf<TradeLockMethod>(), 5 ) ) == ReplyType::Ignored );
    SW_EXPECT_TRUE( progress.applyReply( makeReply( 30, TradeProtocol::Table::getIDOf<TradeInviteMethod>(), 0, TradeResult::PeerBusy ) ) == ReplyType::Ignored );
    SW_EXPECT_TRUE( progress.applyReply( makeReply( 30, TradeProtocol::Table::getIDOf<TradeInviteMethod>(), 5 ) ) == ReplyType::LateInvite );
    SW_EXPECT_FALSE( progress.hasTrade() );
}

/** @brief [LoadBotTradeProgressTest] 단계를 시작할 때 남아 있던 신청은 새 신청이 아니고, 새 신청은 받는 쪽만 잡는다 */
SW_TEST_CASE( LoadBotTradeProgressTest, OnlyANewInviteToThisAccountStartsTheTrade )
{
    const TradeSnapshot  stale = makeSnapshot( 5, TradeState::Invited );
    LoadBotTradeProgress progress;
    progress.start( stale );
    progress.applyInvite( stale, kPeerID );
    SW_EXPECT_FALSE( progress.hasTrade() );
    progress.applyInvite( makeSnapshot( 6, TradeState::Open ), kPeerID ); // 이미 열린 거래는 신청이 아니다
    SW_EXPECT_FALSE( progress.hasTrade() );
    progress.applyInvite( makeSnapshot( 6, TradeState::Invited ), kInviterID ); // 신청한 쪽은 답으로 안다
    SW_EXPECT_FALSE( progress.hasTrade() );
    progress.applyInvite( makeSnapshot( 6, TradeState::Invited ), kPeerID );
    SW_EXPECT_EQUAL( uint64{ 6 }, progress.getTradeID() );
}

/** @brief [LoadBotTradeProgressTest] 클라이언트가 보내지 않고 거절한 신청(요청 번호 0)도 그 답을 실패로 받는다 — 시한까지 기다리지 않는다 */
SW_TEST_CASE( LoadBotTradeProgressTest, RefusedRequestFailsAtOnce )
{
    LoadBotTradeProgress progress;
    progress.start( TradeSnapshot{} );
    progress.awaitReply( 0 );
    TradeClientReply refused = makeReply( 0, TradeProtocol::Table::getIDOf<TradeInviteMethod>(), 0 );
    refused._errorCode       = OnlineError::kForbidden;
    SW_EXPECT_TRUE( progress.applyReply( refused ) == ReplyType::Failed );
    SW_EXPECT_FALSE( progress.isAwaitingReply() );
}

SW_TEST_FILE_END()
