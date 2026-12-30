#include "pch.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProtocolService.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMailStore.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Service/OnlineProtocolEntryTestAccess.h"

SW_TEST_FILE_BEGIN( TestOnlineProtocolTable )

// OnlineProtocolTableTest — 프로토콜 표: 메서드 줄의 번호와 호출 규칙, 메서드와 타입의 짝이 스키마 해시에 섞임, 번호로 메서드 찾기, 본문 없는 메시지,
// 저장 함수 결과(업무 결과와 공통 범주), 재시도 범주, 공통 범주 지표. 서버 · 클라이언트 끝단은 우편함 키트(`MailboxServiceTest`)가 본다. 파일 · 네트워크 없음(nogpu).

using namespace sw;

namespace
{
    enum class TestResult : uint8
    {
        Ok,
        NotFound,
        Count
    };

    /** @brief 키트가 메서드 줄에 적는 규칙의 견본입니다. */
    struct TestMethodRule
    {
        static constexpr int32 kValue = 7;
    };

    struct TestProtocol
    {
        using Read    = OnlineMethodDesc<struct TestReadMethod, LedgerAssetAmount, LedgerBalance, OnlineMethodFlag::ReadOnly>;
        using Write   = OnlineMethodDesc<struct TestWriteMethod, LedgerBalance, LedgerAssetAmount, OnlineMethodFlag::RequiresIdempotencyKey, TestMethodRule>;
        using Login   = OnlineMethodDesc<struct TestLoginMethod, OnlineNoBody, OnlineNoBody, OnlineMethodFlag::IdempotentIssue | OnlineMethodFlag::Anonymous>;
        using Changed = OnlinePushList<OnlinePushDesc<struct TestChangedPush, LedgerBalance>>;

        // 두 메서드의 타입만 맞바꾼 표 — 메시지 집합과 이름 순서가 같아도 짝이 다르다
        using SwappedRead  = OnlineMethodDesc<TestReadMethod, LedgerBalance, LedgerAssetAmount, OnlineMethodFlag::ReadOnly>;
        using SwappedWrite = OnlineMethodDesc<TestWriteMethod, LedgerAssetAmount, LedgerBalance, OnlineMethodFlag::RequiresIdempotencyKey>;
        // 호출 규칙만 다른 메서드 — 본래 멱등으로 적었고, 까닭만 다른 것도 따로 둔다
        using UnkeyedWrite = OnlineMethodDesc<TestWriteMethod, LedgerBalance, LedgerAssetAmount, OnlineMethodFlag::IdempotentSet>;
        using RemoveWrite  = OnlineMethodDesc<TestWriteMethod, LedgerBalance, LedgerAssetAmount, OnlineMethodFlag::IdempotentRemove>;

        template <typename... TMethod>
        using TableOf = OnlineProtocolTable<TestProtocol, OnlineMethodRange::kGame, OnlineMethodList<TMethod...>, Changed>;
    };

    using TestTable    = TestProtocol::TableOf<TestProtocol::Read, TestProtocol::Write, TestProtocol::Login>;
    using SwappedTable = TestProtocol::TableOf<TestProtocol::SwappedRead, TestProtocol::SwappedWrite, TestProtocol::Login>;
    using UnkeyedTable = TestProtocol::TableOf<TestProtocol::Read, TestProtocol::UnkeyedWrite, TestProtocol::Login>;
    using RemoveTable  = TestProtocol::TableOf<TestProtocol::Read, TestProtocol::RemoveWrite, TestProtocol::Login>;
    using ReorderTable = TestProtocol::TableOf<TestProtocol::Write, TestProtocol::Read, TestProtocol::Login>;

    struct TestVisitor
    {
        bool _bWrite{ false };
        bool _bChanged{ false };

        template <typename TKey>
        void visit()
        {
            _bWrite   = std::is_same_v<TKey, TestWriteMethod>;
            _bChanged = std::is_same_v<TKey, TestChangedPush>;
        }
    };

    struct NoResultReply
    {
        int32 _count{ 0 };
    };

    struct ResultReply
    {
        TestResult _result{ TestResult::Ok };
    };
} // namespace

/** @brief [OnlineProtocolTableTest] 번호는 줄 순서이고(영역 + 1 부터 · 알림은 + 0x80 부터) 호출 규칙이 형식에 있다 */
SW_TEST_CASE( OnlineProtocolTableTest, RowsCarryNumbersAndRules )
{
    SW_EXPECT_EQUAL( uint16( OnlineMethodRange::kGame + 2 ), TestTable::getIDOf<TestWriteMethod>() );
    SW_EXPECT_EQUAL( uint16( OnlineMethodRange::kGame + 0x80 ), TestTable::getPushTypeOf<TestChangedPush>() );
    SW_EXPECT_EQUAL( 1, TestTable::getIndexOf<TestWriteMethod>() );
    SW_EXPECT_TRUE( TestTable::MethodOf<TestWriteMethod>::kRequiresIdempotencyKey );
    SW_EXPECT_FALSE( TestTable::MethodOf<TestReadMethod>::kRequiresIdempotencyKey );
    SW_EXPECT_TRUE( TestTable::MethodOf<TestLoginMethod>::kAnonymous );
    SW_EXPECT_FALSE( TestTable::MethodOf<TestWriteMethod>::kAnonymous );
    SW_EXPECT_TRUE( TestTable::isAnonymous( TestTable::getIDOf<TestLoginMethod>() ) );
    SW_EXPECT_FALSE( TestTable::isAnonymous( TestTable::getIDOf<TestReadMethod>() ) );
}

/** @brief [OnlineProtocolTableTest] 이름은 이름표에서 키트 이름과 뒷말을 뺀 글이고 줄 순서대로 나온다 - 두 줄을 맞바꾸면 번호와 이름 순서 해시가 함께 바뀐다 */
SW_TEST_CASE( OnlineProtocolTableTest, NamesAndNumbersFollowRowOrder )
{
    SW_EXPECT_TRUE( TestTable::makeListMethodName() == vector<string>( { "Read", "Write", "Login" } ) );
    SW_EXPECT_TRUE( TestTable::makeListPushName() == vector<string>( { "Changed" } ) );
    SW_EXPECT_TRUE( TestTable::findMethodName( TestTable::getIDOf<TestLoginMethod>() ) == "Login" );
    SW_EXPECT_TRUE( TestTable::findMethodName( TestTable::getPushTypeOf<TestChangedPush>() ).empty() );
    SW_EXPECT_EQUAL( TestTable::getIDOf<TestReadMethod>(), ReorderTable::getIDOf<TestWriteMethod>() );
    SW_EXPECT_NOT_EQUAL( OnlineProtocolEntryTestAccess::computeMethodHash<TestTable>(), OnlineProtocolEntryTestAccess::computeMethodHash<ReorderTable>() );
}

/** @brief [OnlineProtocolTableTest] 해시는 메서드와 타입의 짝과 호출 규칙을 본다 - 같은 타입 집합이어도 짝을 맞바꾸거나 멱등 규칙을 빼면 값이 다르다 */
SW_TEST_CASE( OnlineProtocolTableTest, HashSeesMethodTypePairs )
{
    const uint64 hash = TestTable::computeMessageHash();
    SW_EXPECT_EQUAL( hash, TestTable::computeMessageHash() );
    SW_EXPECT_NOT_EQUAL( hash, SwappedTable::computeMessageHash() );
    SW_EXPECT_NOT_EQUAL( hash, UnkeyedTable::computeMessageHash() );
    SW_EXPECT_NOT_EQUAL( UnkeyedTable::computeMessageHash(), RemoveTable::computeMessageHash() ); // 본래 멱등의 까닭도 와이어의 뜻이다
}

/**
 * @brief [OnlineProtocolTableTest] 호출 종류가 키를 정한다 — 상태 변경만 키가 필수이고(클라이언트가 만들고 서버가 없으면 거절), 읽기 · 본래 멱등(덮어쓰기 · 지우기 · 발급)은 키가 없다.
 *        종류를 빠뜨리거나 둘 적은 줄은 `static_assert` 로 컴파일되지 않으므로 실행 테스트로는 재지 않는다.
 */
SW_TEST_CASE( OnlineProtocolTableTest, CallTypeDecidesTheKey )
{
    SW_EXPECT_TRUE( TestTable::MethodOf<TestWriteMethod>::kRequiresIdempotencyKey );
    SW_EXPECT_FALSE( TestTable::MethodOf<TestReadMethod>::kRequiresIdempotencyKey );
    SW_EXPECT_FALSE( TestProtocol::UnkeyedWrite::kRequiresIdempotencyKey );
    SW_EXPECT_FALSE( TestProtocol::RemoveWrite::kRequiresIdempotencyKey );
    SW_EXPECT_FALSE( TestTable::MethodOf<TestLoginMethod>::kRequiresIdempotencyKey );
    SW_EXPECT_EQUAL( static_cast<uint8>( OnlineMethodFlag::ReadOnly ), TestTable::MethodOf<TestReadMethod>::kCallTypeBits );
    SW_EXPECT_EQUAL( static_cast<uint8>( OnlineMethodFlag::IdempotentIssue ), TestTable::MethodOf<TestLoginMethod>::kCallTypeBits ); // 익명은 종류가 아니다
    SW_EXPECT_EQUAL( static_cast<uint8>( OnlineMethodFlag::IdempotentSet ), TestProtocol::UnkeyedWrite::kCallTypeBits );
}

/** @brief [OnlineProtocolTableTest] 번호로 줄을 찾아 부르고, 표에 없는 번호는 false 이다 */
SW_TEST_CASE( OnlineProtocolTableTest, VisitFindsRowByNumber )
{
    TestVisitor visitor;
    SW_EXPECT_TRUE( TestTable::visitMethod( TestTable::getIDOf<TestWriteMethod>(), visitor ) );
    SW_EXPECT_TRUE( visitor._bWrite );
    SW_EXPECT_TRUE( TestTable::visitPush( TestTable::getPushTypeOf<TestChangedPush>(), visitor ) );
    SW_EXPECT_TRUE( visitor._bChanged );
    visitor = TestVisitor{};
    SW_EXPECT_FALSE( TestTable::visitMethod( static_cast<uint16>( OnlineMethodRange::kGame + 0x7F ), visitor ) );
    SW_EXPECT_FALSE( TestTable::visitPush( TestTable::getIDOf<TestWriteMethod>(), visitor ) );
    SW_EXPECT_FALSE( visitor._bWrite || visitor._bChanged );
}

/** @brief [OnlineProtocolTableTest] 줄에 적은 키트 규칙을 번호로 읽고, 규칙 없는 줄과 표에 없는 번호는 넘긴 기본값이다 */
SW_TEST_CASE( OnlineProtocolTableTest, RuleIsReadFromTheRow )
{
    SW_EXPECT_EQUAL( 7, TestTable::getRuleOf<int32>( TestTable::getIDOf<TestWriteMethod>(), 0 ) );
    SW_EXPECT_EQUAL( 0, TestTable::getRuleOf<int32>( TestTable::getIDOf<TestReadMethod>(), 0 ) );
    SW_EXPECT_EQUAL( -1, TestTable::getRuleOf<int32>( static_cast<uint16>( OnlineMethodRange::kGame + 0x7F ), -1 ) );
}

/** @brief [OnlineProtocolTableTest] 본문 없는 메시지는 와이어에 아무것도 쓰지 않고 읽기는 언제나 된다 */
SW_TEST_CASE( OnlineProtocolTableTest, NoBodyWritesNothing )
{
    using Messages = TestTable::MessageTypes;
    BitWriter writer;
    SW_EXPECT_TRUE( Messages::write( writer, OnlineNoBody{} ) );
    SW_EXPECT_EQUAL( 0, writer.getByteCount() );
    BitReader    reader( nullptr, 0 );
    OnlineNoBody body;
    SW_EXPECT_TRUE( Messages::read( reader, body ) == LayoutReadResult::Ok );
}

/** @brief [OnlineProtocolTableTest] 저장 함수 결과: 공통 범주는 어떤 업무 결과와도 같지 않고, 재시도 범주는 일시 장애 · 과부하 · 충돌이다 */
SW_TEST_CASE( OnlineProtocolTableTest, ServiceResultSeparatesKitResultFromCommonCategory )
{
    const OnlineServiceResult<TestResult> found = TestResult::NotFound;
    SW_EXPECT_TRUE( found == TestResult::NotFound );
    SW_EXPECT_TRUE( found != TestResult::Ok );
    SW_EXPECT_FALSE( found.isFailed() );

    const OnlineServiceResult<TestResult> failed = OnlineServiceResult<TestResult>::fail( OnlineError::kBusy );
    SW_EXPECT_TRUE( failed.isFailed() );
    SW_EXPECT_TRUE( failed != TestResult::Ok );
    SW_EXPECT_TRUE( failed != TestResult::NotFound );

    SW_EXPECT_TRUE( OnlineError::isRetryable( OnlineError::kBusy ) );
    SW_EXPECT_TRUE( OnlineError::isRetryable( OnlineError::kUnavailable ) );
    SW_EXPECT_TRUE( OnlineError::isRetryable( OnlineError::kRateLimited ) );
    SW_EXPECT_FALSE( OnlineError::isRetryable( OnlineError::kConflict ) );
    SW_EXPECT_FALSE( OnlineError::isRetryable( OnlineError::kInvalidRequest ) );
}

/** @brief [OnlineProtocolTableTest] 응답의 결과 칸 유무를 형식으로 안다 */
SW_TEST_CASE( OnlineProtocolTableTest, ReplyResultFieldIsDetected )
{
    SW_EXPECT_TRUE( OnlineReplyHasResult<ResultReply>::value );
    SW_EXPECT_FALSE( OnlineReplyHasResult<NoResultReply>::value );
    SW_EXPECT_FALSE( OnlineReplyHasResult<OnlineNoBody>::value );
}

SW_TEST_FILE_END()
