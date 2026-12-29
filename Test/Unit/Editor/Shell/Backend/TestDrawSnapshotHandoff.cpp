/**
 * @file TestDrawSnapshotHandoff.cpp
 * @brief UI 스레드와 렌더 스레드가 draw 스냅샷 칸을 주고받는 약속(`DrawSnapshotHandoff`) 테스트입니다. 한 스레드에서 두 쪽의 호출 순서를 그대로 밟습니다.
 */
#include "pch.h"

#include "Editor/Shell/Backend/DrawSnapshotHandoff.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestDrawSnapshotHandoff )
using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct DrawSnapshotHandoffTestAccess @brief `DrawSnapshotHandoff` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct DrawSnapshotHandoffTestAccess
    {
        static constexpr const utf8* kIsIdle = "isIdle";

        static bool isIdle( const DrawSnapshotHandoff& self ) { return test::ReflectedMethod<bool()>::call( self, kIsIdle ); }
    };
} // namespace

using sw::editor::DrawSnapshotHandoff;

/**
 * @brief [DrawSnapshotHandoffTest] 렌더 스레드가 앞 스냅샷을 그리는 동안 UI 스레드는 다른 칸에 쓰고 낸다 — 그리는 칸은 내주지 않고, 낸 스냅샷은 건너뛰지 않는다
 */
SW_TEST_CASE( DrawSnapshotHandoffTest, UIWritesTheNextSlotWhileTheRenderThreadDrawsThePublishedOne )
{
    DrawSnapshotHandoff handoff;
    SW_EXPECT_TRUE( DrawSnapshotHandoffTestAccess::isIdle( handoff ) );

    const uint32 first = handoff.waitForWriteSlot();
    handoff.publish( first );
    SW_EXPECT_FALSE( DrawSnapshotHandoffTestAccess::isIdle( handoff ) ); // 낸 것을 렌더 스레드가 아직 집지 않았다

    SW_EXPECT_EQUAL( first, handoff.beginRender() );
    const uint32 second = handoff.waitForWriteSlot(); // 그리는 동안 받는다 — 기다리지 않는다
    SW_EXPECT_NOT_EQUAL( first, second );
    handoff.publish( second ); // 앞 것은 이미 집혔다 — 기다리지 않는다
    handoff.endRender();
    SW_EXPECT_FALSE( DrawSnapshotHandoffTestAccess::isIdle( handoff ) ); // 두 번째를 아직 그리지 않았다 — 그린 프레임의 끝은 낸 것을 건너뛰지 않고 다음 프레임 몫으로 집는다

    SW_EXPECT_EQUAL( second, handoff.beginRender() );
    handoff.endRender();
    SW_EXPECT_TRUE( DrawSnapshotHandoffTestAccess::isIdle( handoff ) );

    SW_EXPECT_EQUAL( second, handoff.beginRender() ); // 새로 낸 것이 없으면 같은 칸을 다시 그린다
    SW_EXPECT_NOT_EQUAL( second, handoff.waitForWriteSlot() );
    handoff.endRender();
}

/**
 * @brief [DrawSnapshotHandoffTest] 그린 프레임의 끝이 기다리는 스냅샷을 다음 프레임 몫으로 집는다 — UI 스레드의 다음 게시가 다음 렌더 프레임의 `beginRender`(씬 기록 뒤)를 기다리지 않는다
 * @details 집기를 `beginRender` 까지 미루면 세 번째 게시가 여기서 서 있다(한 스레드 테스트라 60 초 상한에서 멈춘다) — 게임 틱이 렌더 스레드의 씬 기록과 겹치지 못하던 모양이다.
 *          미리 집어도 낸 차례대로 그린다.
 */
SW_TEST_CASE( DrawSnapshotHandoffTest, TheEndOfADrawnFrameClaimsThePendingSnapshot )
{
    DrawSnapshotHandoff handoff;
    const uint32        first = handoff.waitForWriteSlot();
    handoff.publish( first );
    SW_EXPECT_EQUAL( first, handoff.beginRender() );
    const uint32 second = handoff.waitForWriteSlot();
    handoff.publish( second );
    handoff.endRender();                 // 그린 프레임의 끝 — 두 번째를 집는다
    SW_EXPECT_FALSE( DrawSnapshotHandoffTestAccess::isIdle( handoff ) ); // 집었지만 아직 그리지 않았다

    const uint32 third = handoff.waitForWriteSlot(); // 집힌 칸은 내주지 않는다
    SW_EXPECT_NOT_EQUAL( second, third );
    handoff.publish( third ); // 다음 렌더 프레임이 `beginRender` 를 부르기 전이다 — 기다리지 않는다

    SW_EXPECT_EQUAL( second, handoff.beginRender() ); // 미리 집은 것이 먼저다
    handoff.endRender();                              // 세 번째를 집는다
    SW_EXPECT_EQUAL( third, handoff.beginRender() );
    handoff.endRender();
    SW_EXPECT_TRUE( DrawSnapshotHandoffTestAccess::isIdle( handoff ) );
}

/**
 * @brief [DrawSnapshotHandoffTest] UI 를 그리지 못한 프레임의 끝은 미리 집어 둔 스냅샷도 푼다 — 그리지 못하는 프레임이 이어져도 `waitForIdle` 이 돌아오고, 낸 스냅샷은 다음에 그리는 프레임이 집는다
 */
SW_TEST_CASE( DrawSnapshotHandoffTest, AFrameThatSkippedTheUIDropsTheClaimedSnapshot )
{
    DrawSnapshotHandoff handoff;
    handoff.publish( handoff.waitForWriteSlot() );
    (void)handoff.beginRender();
    const uint32 second = handoff.waitForWriteSlot();
    handoff.publish( second );
    handoff.endRender(); // 두 번째를 집는다
    SW_EXPECT_FALSE( DrawSnapshotHandoffTestAccess::isIdle( handoff ) );

    handoff.endRender(); // beginRender 없이 — 이 프레임은 UI 를 그리지 못했다
    SW_EXPECT_TRUE( DrawSnapshotHandoffTestAccess::isIdle( handoff ) );
    SW_EXPECT_EQUAL( second, handoff.beginRender() ); // 게시 슬롯은 그대로라 다음에 그리는 프레임이 그린다
    handoff.endRender();
    SW_EXPECT_TRUE( DrawSnapshotHandoffTestAccess::isIdle( handoff ) );
}

/**
 * @brief [DrawSnapshotHandoffTest] UI 를 그리지 못한 프레임은 제 몫 하나만 건너뛴다 — 그사이 낸 스냅샷은 다음 패킷의 몫이라 다음 프레임이 그린다
 * @details 둘 다 버리면 거기 실린 UI 캡처 요청이 사라지고 스냅샷과 패킷의 짝이 한 칸 밀린다(`<AdvanceSimulation>` 의 그리지 않는 패킷).
 */
SW_TEST_CASE( DrawSnapshotHandoffTest, AFrameThatSkippedTheUIKeepsTheNextPendingSnapshot )
{
    DrawSnapshotHandoff handoff;
    handoff.publish( handoff.waitForWriteSlot() );
    (void)handoff.beginRender();
    handoff.publish( handoff.waitForWriteSlot() );
    handoff.endRender(); // 두 번째를 집는다
    const uint32 third = handoff.waitForWriteSlot();
    handoff.publish( third );

    handoff.endRender(); // beginRender 없이 — 두 번째만 건너뛰고 세 번째를 집는다
    SW_EXPECT_FALSE( DrawSnapshotHandoffTestAccess::isIdle( handoff ) );
    const uint32 fourth = handoff.waitForWriteSlot();
    SW_EXPECT_NOT_EQUAL( third, fourth );
    handoff.publish( fourth );

    SW_EXPECT_EQUAL( third, handoff.beginRender() );
    handoff.endRender();
    handoff.endRender(); // 그리지 못하는 프레임이 이어져도 패킷마다 하나씩 끝난다
    SW_EXPECT_TRUE( DrawSnapshotHandoffTestAccess::isIdle( handoff ) );
}

/**
 * @brief [DrawSnapshotHandoffTest] present 훅까지 가지 못한 프레임의 끝은 낸 스냅샷을 건너뛴 것으로 친다 — UI 스레드가 게시에서 멈추지 않는다
 * @details 렌더 스레드는 프레임 본문이 멈춰도 postPresent(`endRender`)는 부른다. 게시 대기를 풀지 않으면 UI 스레드는 다음 게시에서 기다리느라 패킷을 내지 못하고
 *          렌더 스레드는 그 패킷을 기다린다.
 */
SW_TEST_CASE( DrawSnapshotHandoffTest, AFrameThatSkippedTheUIReleasesThePublishedSnapshot )
{
    DrawSnapshotHandoff handoff;
    handoff.publish( handoff.waitForWriteSlot() );
    handoff.endRender(); // beginRender 없이
    SW_EXPECT_TRUE( DrawSnapshotHandoffTestAccess::isIdle( handoff ) );
    handoff.publish( handoff.waitForWriteSlot() ); // 기다리지 않는다
    SW_EXPECT_FALSE( DrawSnapshotHandoffTestAccess::isIdle( handoff ) );
}

/**
 * @brief [DrawSnapshotHandoffTest] 포기는 그리는 칸과 게시 대기를 함께 푼다(에디터 인스턴스를 없앨 때 — 그 프레임을 그릴 쪽이 없다)
 */
SW_TEST_CASE( DrawSnapshotHandoffTest, AbandonReleasesTheRenderingSlotAndThePendingSnapshot )
{
    DrawSnapshotHandoff handoff;
    handoff.publish( handoff.waitForWriteSlot() );
    (void)handoff.beginRender();
    handoff.publish( handoff.waitForWriteSlot() );
    handoff.abandon();
    SW_EXPECT_TRUE( DrawSnapshotHandoffTestAccess::isIdle( handoff ) );
}

SW_TEST_FILE_END()
