// HubCashShopReplyStateTest — 캐시 상점 창구의 "마지막 요청" 줄이 새로 고침 거절을 보이고 다음 새로 고침 · 거래 답이 지우는지(nogpu).
#include "pch.h"

#include "Game/Samples/Hub/Online/Client/HubCashShopReplyState.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestHubCashShopReplyState )

using namespace sw;

/**
 * @brief [HubCashShopReplyStateTest] 새로 고침의 거절은 거래 결과보다 앞서 보이고, 새로 고침을 다시 내거나 거래 답이 오면 지워진다
 * @details 결함: 지갑 · 내역 · 거래소 목록 요청이 답을 받지 않아 거절돼도 화면에 까닭이 없었고 낡은 잔액 · 목록이 그대로 보였다.
 */
SW_TEST_CASE( HubCashShopReplyStateTest, RefreshRefusalShowsUntilTheNextRefreshOrTrade )
{
    HubCashShopReplyState state;
    SW_EXPECT_TRUE( state.getShownResult().empty() );

    state.recordTrade( "InsufficientFunds" );
    SW_EXPECT_TRUE( state.getShownResult() == "InsufficientFunds" );
    SW_EXPECT_EQUAL( 1u, state._replyCount );

    state.recordRefreshRefusal( "RateLimited" );
    SW_EXPECT_TRUE( state.getShownResult() == "RateLimited" );
    SW_EXPECT_TRUE( state._tradeResult == "InsufficientFunds" ); // 감시 값 `Hub.CashShopLastReply` 는 거래 결과 그대로다
    SW_EXPECT_EQUAL( 2u, state._replyCount );                    // 화면이 줄을 다시 만든다

    state.beginRefresh();
    SW_EXPECT_TRUE( state.getShownResult() == "InsufficientFunds" );

    state.recordRefreshRefusal( "Unavailable" );
    state.recordTrade( "Ok" );
    SW_EXPECT_TRUE( state.getShownResult() == "Ok" );
}

SW_TEST_FILE_END()
