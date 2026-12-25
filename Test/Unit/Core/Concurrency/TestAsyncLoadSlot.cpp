#include "pch.h"

#include "Core/Base/AsyncLoadState.h"
#include "Core/Concurrency/AsyncLoadSlot.h"
#include "Core/Concurrency/thread.h"
#include "Core/Memory/Memory.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

SW_TEST_FILE_BEGIN( TestAsyncLoadSlot )

// 비동기 읽기 결과 한 칸 — 워커가 값을 채운 뒤 단계를 올리고, 주인은 단계를 본 뒤에만 값을 읽는다.
// 취소 · 다시 요청은 주인이 칸을 바꿔 쥐는 것이라, 늦게 끝난 워커는 아무도 보지 않는 옛 칸을 채운다.

using namespace sw;

/** @brief [AsyncLoadSlotTest] 워커가 값을 채우고 Ready 를 올리면 주인은 그 값을 본다. Failed 도 끝난 단계이고 그 값을 읽을 수 있다 */
SW_TEST_CASE( AsyncLoadSlotTest, OwnerSeesTheValueOnceTheWorkerPublishes )
{
    AsyncLoadSlot<int32> slot;
    SW_EXPECT_TRUE( slot.getState() == AsyncLoadState::Pending );
    {
        thread worker( ThreadTestAccess::getKey(), "TestWorker", [&slot]
        {
            slot.getValueToFill() = 42;
            slot.publish( AsyncLoadState::Ready );
        } );
    } // 소멸자가 합류한다
    SW_REQUIRE_TRUE( slot.getState() == AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( 42, slot.getValue() );

    AsyncLoadSlot<int32> failed;
    failed.getValueToFill() = -1;
    failed.publish( AsyncLoadState::Failed );
    SW_EXPECT_TRUE( failed.getState() == AsyncLoadState::Failed );
    SW_EXPECT_EQUAL( -1, failed.getValue() );
}

/**
 * @brief [AsyncLoadSlotTest] 주인이 칸을 놓은 뒤(취소 · 다시 요청) 늦게 끝난 옛 요청의 결과는 새 칸의 단계를 바꾸지 않고, 실패한 뒤에도 새 칸으로 다시 요청할 수 있다
 * @details 칸은 한 번만 채운다. 취소는 주인이 제 `shared_ptr` 을 놓는 것이고 다시 요청은 새 칸을 쥐는 것이다 — 워커는 제가 받은 칸만 채운다.
 */
SW_TEST_CASE( AsyncLoadSlotTest, LateResultOfADroppedRequestDoesNotReachTheNewOne )
{
    using Slot                    = AsyncLoadSlot<int32>;
    shared_ptr<Slot>       owner  = make_shared<Slot>();
    const shared_ptr<Slot> oldJob = owner; // 첫 요청의 워커가 쥔 칸
    owner                         = make_shared<Slot>(); // 취소하고 다시 요청했다
    const shared_ptr<Slot> newJob = owner;

    oldJob->getValueToFill() = 1; // 옛 요청이 늦게 끝난다
    oldJob->publish( AsyncLoadState::Ready );
    SW_EXPECT_TRUE( owner->getState() == AsyncLoadState::Pending );

    newJob->getValueToFill() = 2;
    newJob->publish( AsyncLoadState::Failed );
    SW_EXPECT_TRUE( owner->getState() == AsyncLoadState::Failed );

    owner = make_shared<Slot>(); // 실패한 뒤 다시 요청한다
    SW_EXPECT_TRUE( owner->getState() == AsyncLoadState::Pending );
    owner->getValueToFill() = 3;
    owner->publish( AsyncLoadState::Ready );
    SW_EXPECT_EQUAL( 3, owner->getValue() );
    SW_EXPECT_EQUAL( 1, oldJob->getValue() ); // 옛 결과는 옛 칸에만 있다
}

/** @brief [AsyncLoadSlotTest] 단계를 올린 뒤에 채울 값을 다시 달라고 하거나, 끝나기 전에 결과 값을 읽으면 단언이다(검사 구성) */
SW_TEST_CASE( AsyncLoadSlotTest, ReadingOrFillingAtTheWrongStageAsserts )
{
    AsyncLoadSlot<int32>          slot;
    const test::ScopedAssertCapture capture;
    (void)slot.getValue(); // 아직 Pending 이다
    slot.publish( AsyncLoadState::Ready );
    (void)slot.getValueToFill(); // 올린 뒤에는 채우지 않는다
    SW_EXPECT_EQUAL( test::ScopedAssertCapture::kAssertsAreActive ? 2u : 0u, capture.getCount() );
}

SW_TEST_FILE_END()
