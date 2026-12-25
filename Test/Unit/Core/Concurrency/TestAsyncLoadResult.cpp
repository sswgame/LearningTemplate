#include "pch.h"

#include "Core/Base/AsyncLoadState.h"
#include "Core/Concurrency/AsyncLoadResult.h"
#include "Core/Concurrency/thread.h"
#include "Core/Memory/Memory.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestAsyncLoadResult )

// 비동기 읽기 결과 하나 — 워커가 값을 채운 뒤 단계를 올리고, 주인은 단계를 본 뒤에만 값을 읽는다.
// 취소 · 다시 요청은 주인이 결과를 바꿔 쥐는 것이라, 늦게 끝난 워커는 아무도 보지 않는 옛 결과를 채운다.

using namespace sw;

/** @brief [AsyncLoadResultTest] 워커가 값을 채우고 Ready 를 올리면 주인은 그 값을 본다. Failed 도 끝난 단계이고 그 값을 읽을 수 있다 */
SW_TEST_CASE( AsyncLoadResultTest, OwnerSeesTheValueOnceTheWorkerPublishes )
{
    AsyncLoadResult<int32> result;
    SW_EXPECT_TRUE( result.getState() == AsyncLoadState::Pending );
    {
        thread worker( ThreadTestAccess::getKey(), "TestWorker", [&result]
        {
            result.getValueToFill() = 42;
            result.publish( AsyncLoadState::Ready );
        } );
    } // 소멸자가 합류한다
    SW_REQUIRE_TRUE( result.getState() == AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( 42, result.getValue() );

    AsyncLoadResult<int32> failed;
    failed.getValueToFill() = -1;
    failed.publish( AsyncLoadState::Failed );
    SW_EXPECT_TRUE( failed.getState() == AsyncLoadState::Failed );
    SW_EXPECT_EQUAL( -1, failed.getValue() );
}

/**
 * @brief [AsyncLoadResultTest] 주인이 결과를 놓은 뒤(취소 · 다시 요청) 늦게 끝난 옛 요청은 새 결과의 단계를 바꾸지 않고, 실패한 뒤에도 새 결과로 다시 요청할 수 있다
 * @details 결과는 한 번만 채운다. 취소는 주인이 제 `shared_ptr` 을 놓는 것이고 다시 요청은 새 결과를 쥐는 것이다 — 워커는 제가 받은 결과만 채운다.
 */
SW_TEST_CASE( AsyncLoadResultTest, LateResultOfADroppedRequestDoesNotReachTheNewOne )
{
    using Result                    = AsyncLoadResult<int32>;
    shared_ptr<Result>       owner  = make_shared<Result>();
    const shared_ptr<Result> oldJob = owner; // 첫 요청의 워커가 쥔 결과
    owner                         = make_shared<Result>(); // 취소하고 다시 요청했다
    const shared_ptr<Result> newJob = owner;

    oldJob->getValueToFill() = 1; // 옛 요청이 늦게 끝난다
    oldJob->publish( AsyncLoadState::Ready );
    SW_EXPECT_TRUE( owner->getState() == AsyncLoadState::Pending );

    newJob->getValueToFill() = 2;
    newJob->publish( AsyncLoadState::Failed );
    SW_EXPECT_TRUE( owner->getState() == AsyncLoadState::Failed );

    owner = make_shared<Result>(); // 실패한 뒤 다시 요청한다
    SW_EXPECT_TRUE( owner->getState() == AsyncLoadState::Pending );
    owner->getValueToFill() = 3;
    owner->publish( AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( 3, owner->getValue() );
    SW_EXPECT_EQUAL( 1, oldJob->getValue() ); // 옛 결과는 옛 객체에만 있다
}

/** @brief [AsyncLoadResultTest] 단계를 올린 뒤에 채울 값을 다시 달라고 하거나, 끝나기 전에 결과 값을 읽으면 단언이다(검사 구성) */
SW_TEST_CASE( AsyncLoadResultTest, ReadingOrFillingAtTheWrongStageAsserts )
{
    AsyncLoadResult<int32>          result;
    const test::ScopedAssertCapture capture;
    (void)result.getValue(); // 아직 Pending 이다
    result.publish( AsyncLoadState::Ready );
    (void)result.getValueToFill(); // 올린 뒤에는 채우지 않는다
    SW_EXPECT_EQUAL( test::ScopedAssertCapture::kAssertsAreActive ? 2u : 0u, capture.getCount() );
}

SW_TEST_FILE_END()
