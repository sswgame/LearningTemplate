#include "pch.h"

#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Service/OnlineProtocolEntryTestAccess.h"

SW_TEST_FILE_BEGIN( TestOnlineServiceTable )

// OnlineServiceTableTest — 온라인 서비스의 와이어 표: 메서드 영역(메서드 · 알림 절반), 프로토콜 표의 번호(getIDOf · getPushTypeOf · toIndex),
// 공통 범주 표(양쪽 방향, 클라이언트 전용 줄), 메서드 이름 순서 해시.

namespace
{
    struct TestProtocol
    {
        static constexpr uint16 kMethodRange = 0x0100;

        using Table = sw::OnlineProtocolTable<TestProtocol, kMethodRange,
                                              sw::OnlineMethodList<sw::OnlineMethodDesc<struct TestLoginMethod, sw::OnlineNoBody, sw::OnlineNoBody, sw::OnlineMethodFlag::IdempotentIssue>,
                                                                   sw::OnlineMethodDesc<struct TestLogoutMethod, sw::OnlineNoBody, sw::OnlineNoBody, sw::OnlineMethodFlag::IdempotentRemove>,
                                                                   sw::OnlineMethodDesc<struct TestRefreshMethod, sw::OnlineNoBody, sw::OnlineNoBody, sw::OnlineMethodFlag::ReadOnly>>,
                                              sw::OnlinePushList<sw::OnlinePushDesc<struct TestKickedPush, sw::OnlineNoBody>>>;
    };
    using TestTable = TestProtocol::Table;

    enum class TestResult : uint8
    {
        Ok,
        NotFound,
        Count
    };
} // namespace

/**
 * @brief [OnlineServiceTableTest] 영역은 256 개 단위이고, 아래 절반(0x00..0x7F)은 메서드, 위 절반은 알림이다
 */
SW_TEST_CASE( OnlineServiceTableTest, MethodRangeSplitsMethodAndPushHalves )
{
    SW_EXPECT_TRUE( sw::OnlineMethodRange::isInRange( 0x0100, TestProtocol::kMethodRange ) );
    SW_EXPECT_TRUE( sw::OnlineMethodRange::isInRange( 0x01FF, TestProtocol::kMethodRange ) );
    SW_EXPECT_FALSE( sw::OnlineMethodRange::isInRange( 0x0200, TestProtocol::kMethodRange ) );
    SW_EXPECT_FALSE( sw::OnlineMethodRange::isInRange( 0x00FF, TestProtocol::kMethodRange ) );
    SW_EXPECT_EQUAL( uint16( 0x0700 ), sw::OnlineMethodRange::getRangeBase( 0x07AB ) );
    SW_EXPECT_EQUAL( sw::OnlineMethodRange::kGame, sw::OnlineMethodRange::getRangeBase( 0x8001 ) );
    SW_EXPECT_TRUE( sw::OnlineMethodRange::isMethod( 0x017F ) );
    SW_EXPECT_FALSE( sw::OnlineMethodRange::isMethod( 0x0180 ) );
    SW_EXPECT_TRUE( sw::OnlineMethodRange::isMethod( sw::OnlineMethodRange::kHello ) );
}

/**
 * @brief [OnlineServiceTableTest] 메서드 번호는 영역 + 1 부터 줄 순서, 알림은 영역 + 0x80 부터. toIndex 는 표 밖(영역 첫 값 · 알림 · 다른 영역)이면 -1
 */
SW_TEST_CASE( OnlineServiceTableTest, TableNumbersFollowRowOrder )
{
    SW_EXPECT_EQUAL( uint16( 0x0101 ), TestTable::getIDOf<TestLoginMethod>() );
    SW_EXPECT_EQUAL( uint16( 0x0103 ), TestTable::getIDOf<TestRefreshMethod>() );
    SW_EXPECT_EQUAL( uint16( 0x0180 ), TestTable::getPushTypeOf<TestKickedPush>() );
    SW_EXPECT_TRUE( sw::OnlineMethodRange::isMethod( TestTable::getIDOf<TestRefreshMethod>() ) );
    SW_EXPECT_FALSE( sw::OnlineMethodRange::isMethod( TestTable::getPushTypeOf<TestKickedPush>() ) );

    SW_EXPECT_EQUAL( 0, TestTable::toIndex( 0x0101 ) );
    SW_EXPECT_EQUAL( 2, TestTable::toIndex( 0x0103 ) );
    SW_EXPECT_EQUAL( -1, TestTable::toIndex( 0x0100 ) ); // 영역 첫 값은 메서드가 아니다
    SW_EXPECT_EQUAL( -1, TestTable::toIndex( 0x0104 ) ); // 표 끝 다음
    SW_EXPECT_EQUAL( -1, TestTable::toIndex( 0x0180 ) ); // 알림
    SW_EXPECT_EQUAL( -1, TestTable::toIndex( 0x0201 ) ); // 다른 영역
    SW_EXPECT_EQUAL( 3, TestTable::kCount );
    SW_EXPECT_EQUAL( 1, TestTable::kPushCount );
}

/**
 * @brief [OnlineServiceTableTest] 로직의 결과: 업무 결과는 그 값과만 같고, 공통 범주로 끝난 결과는 어떤 업무 결과(Ok 포함)와도 같지 않으며 그 범주만 갖는다
 */
SW_TEST_CASE( OnlineServiceTableTest, ServiceResultSeparatesDomainResultAndCommonCategory )
{
    using TestServiceResult             = sw::OnlineServiceResult<TestResult>;
    const TestServiceResult found       = TestResult::NotFound;
    const TestServiceResult unavailable = TestServiceResult::fail( sw::OnlineError::kUnavailable );
    SW_EXPECT_TRUE( found == TestResult::NotFound );
    SW_EXPECT_FALSE( found.isFailed() );
    SW_EXPECT_TRUE( unavailable.isFailed() );
    SW_EXPECT_TRUE( unavailable.hasError( sw::OnlineError::kUnavailable ) );
    SW_EXPECT_FALSE( unavailable == TestResult::Ok ); // 실패한 결과의 기본값(Ok)을 성공으로 읽지 않는다
    SW_EXPECT_TRUE( unavailable != TestResult::NotFound );
    SW_EXPECT_TRUE( sw::OnlineError::isRetryable( unavailable._errorCode ) );
}

/**
 * @brief [OnlineServiceTableTest] 메서드 이름 순서 해시: 같은 입력은 같은 값, 두 이름을 맞바꾸거나 메서드와 알림의 경계를 옮기거나 이름을 나눠 붙이면 다른 값이다
 */
SW_TEST_CASE( OnlineServiceTableTest, NameOrderHashSeesOrderAndListBoundaries )
{
    using sw::OnlineProtocolEntry;
    const uint64 base = sw::OnlineProtocolEntryTestAccess::computeNameOrderHash( { "Lock", "Cancel" }, { "Changed" } );
    SW_EXPECT_EQUAL( base, sw::OnlineProtocolEntryTestAccess::computeNameOrderHash( { "Lock", "Cancel" }, { "Changed" } ) );
    SW_EXPECT_NOT_EQUAL( base, sw::OnlineProtocolEntryTestAccess::computeNameOrderHash( { "Cancel", "Lock" }, { "Changed" } ) );
    SW_EXPECT_NOT_EQUAL( base, sw::OnlineProtocolEntryTestAccess::computeNameOrderHash( { "Lock" }, { "Cancel", "Changed" } ) );
    SW_EXPECT_NOT_EQUAL( sw::OnlineProtocolEntryTestAccess::computeNameOrderHash( { "ab", "c" }, {} ), sw::OnlineProtocolEntryTestAccess::computeNameOrderHash( { "a", "bc" }, {} ) );
    SW_EXPECT_NOT_EQUAL( sw::OnlineProtocolEntryTestAccess::computeNameOrderHash( { "a" }, {} ), sw::OnlineProtocolEntryTestAccess::computeNameOrderHash( {}, { "a" } ) );
    SW_EXPECT_NOT_EQUAL( sw::OnlineProtocolEntryTestAccess::computeNameOrderHash( {}, {} ), sw::OnlineProtocolEntryTestAccess::computeNameOrderHash( { "a" }, {} ) );
}

/**
 * @brief [OnlineServiceTableTest] 메시지 타입 목록은 적힌 타입만 담고, 온라인 스키마 해시는 같은 빌드에서 같은 값이다
 * @details 메서드마다의 타입 해시는 프로토콜 표가 섞는다(`OnlineProtocolTableTest`).
 */
SW_TEST_CASE( OnlineServiceTableTest, MessageTypesContainOnlyListedTypes )
{
    using Both = sw::OnlineMessageTypes<sw::LedgerBalance, sw::LedgerAssetAmount>;
    SW_EXPECT_TRUE( Both::kContains<sw::LedgerBalance> );
    SW_EXPECT_FALSE( Both::kContains<sw::AccountIdentity> );
    SW_EXPECT_EQUAL( sw::OnlineProtocolRegistry::computeSchemaHash(), sw::OnlineProtocolRegistry::computeSchemaHash() );
}

SW_TEST_FILE_END()
