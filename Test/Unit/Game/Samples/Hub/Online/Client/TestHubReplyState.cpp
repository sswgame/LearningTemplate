// HubReplyStateTest — 온라인 창구의 안내 줄이 거절을 보이고 다음 새로 고침 · 답이 지우는지(nogpu).
#include "pch.h"

#include "Game/Samples/Hub/Online/Client/HubReplyState.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestHubReplyState )

using namespace sw;

namespace
{
    /** @struct HubReplyStateTestAccess @brief `HubReplyState` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HubReplyStateTestAccess
    {
        static constexpr const utf8* kRecordRefreshRefusal = "recordRefreshRefusal";

        static void recordRefreshRefusal( HubReplyState& self, string_view errorName ) { test::ReflectedMethod<void( string_view )>::call( self, kRecordRefreshRefusal, errorName ); }
    };
} // namespace

/**
 * @brief [HubReplyStateTest] 새로 고침의 거절은 마지막 결과보다 앞서 보이고, 새로 고침을 다시 내거나 답이 오면 지워진다
 * @details 결함: 지갑 · 내역 · 거래소 목록 요청이 답을 받지 않아 거절돼도 화면에 까닭이 없었고 낡은 잔액 · 목록이 그대로 보였다.
 */
SW_TEST_CASE( HubReplyStateTest, RefreshRefusalShowsUntilTheNextRefreshOrRequest )
{
    HubReplyState state;
    SW_EXPECT_TRUE( state.getShownResult().empty() );

    state.recordResult( "InsufficientFunds" );
    SW_EXPECT_TRUE( state.getShownResult() == "InsufficientFunds" );
    SW_EXPECT_EQUAL( 1u, state._replyCount );

    HubReplyStateTestAccess::recordRefreshRefusal( state, "RateLimited" );
    SW_EXPECT_TRUE( state.getShownResult() == "RateLimited" );
    SW_EXPECT_TRUE( state._lastResult == "InsufficientFunds" ); // 감시 값 `Hub.CashShopLastReply` 는 마지막 결과 그대로다
    SW_EXPECT_EQUAL( 2u, state._replyCount );                   // 화면이 줄을 다시 만든다

    state.beginRefresh();
    SW_EXPECT_TRUE( state.getShownResult() == "InsufficientFunds" );

    HubReplyStateTestAccess::recordRefreshRefusal( state, "Unavailable" );
    state.recordResult( "Ok" );
    SW_EXPECT_TRUE( state.getShownResult() == "Ok" );
}

/**
 * @brief [HubReplyStateTest] 채널 옮기기의 거절(업무 결과 · 공통 오류)은 까닭이 남고, 받아들여진 답과 대기열은 지운다
 * @details 결함: 채널 창구가 옮기기의 답을 받지 않아 가득 참 · 입장 금지로 거절돼도 화면에 까닭이 없었다.
 */
SW_TEST_CASE( HubReplyStateTest, RefusedChannelMoveShowsItsReason )
{
    HubReplyState state;
    state.recordChannelMove( OnlineError::kOk, ChannelResult::Full );
    SW_EXPECT_TRUE( state.getShownResult() == "Full" );

    state.recordChannelMove( OnlineError::kOk, ChannelResult::Queued );
    SW_EXPECT_TRUE( state.getShownResult().empty() );

    state.recordChannelMove( OnlineError::kRateLimited, ChannelResult::Ok );
    SW_EXPECT_TRUE( state.getShownResult() == "RateLimited" );

    state.recordChannelMove( OnlineError::kOk, ChannelResult::Ok );
    SW_EXPECT_TRUE( state.getShownResult().empty() );
    SW_EXPECT_EQUAL( 4u, state._replyCount );
}

SW_TEST_FILE_END()
