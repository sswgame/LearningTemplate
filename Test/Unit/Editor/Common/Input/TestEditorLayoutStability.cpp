// EditorLayoutStability — 기다림을 시작한 뒤에 연 프레임 둘이 연속으로 같은 배치면 자리 잡았다. 둘째 프레임을 닫은 자리에서 바로 판정이 선다(nogpu, ImGui 없음).
#include "pch.h"

#include "Editor/Common/Input/EditorLayoutStability.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorLayoutStability )

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr uint64 kLayout      = 0x1111;
    constexpr uint64 kOtherLayout = 0x2222;

    /** @brief 입력이 다 들어간 프레임 하나를 열고 @p signature 로 닫습니다. */
    bool drawFrame( EditorLayoutStability& layout, uint32 frame, uint64 signature )
    {
        layout.openFrame( true );
        return layout.closeFrame( frame, signature );
    }

    /** @brief 입력이 큐에 남은 채(끌기 · 더블클릭의 중간) 프레임 하나를 열고 @p signature 로 닫습니다. */
    bool drawFrameWithInputQueued( EditorLayoutStability& layout, uint32 frame, uint64 signature )
    {
        layout.openFrame( false );
        return layout.closeFrame( frame, signature );
    }
} // namespace

/**
 * @brief [EditorLayoutStabilityTest] 프레임을 닫은 뒤(시나리오 실행기의 프레임 끝) 시작한 기다림은 그 뒤에 연 둘째 프레임을 닫자마자 선다 —
 *        셋째 프레임을 열어야 서던 때는 `<EditorWaitStable/>` 마다 호스트 프레임 하나를 더 썼다
 */
SW_TEST_CASE( EditorLayoutStabilityTest, WaitIsReadyWhenTheSecondFrameAfterItCloses )
{
    EditorLayoutStability layout;
    (void)drawFrame( layout, 1, kLayout );
    (void)drawFrame( layout, 2, kLayout );
    const uint32 wait = layout.beginWait();
    SW_EXPECT_FALSE( layout.isStableAfter( wait ) ); // 같은 두 프레임이 있어도 기다림 앞의 화면이다
    (void)drawFrame( layout, 3, kLayout );
    SW_EXPECT_FALSE( layout.isStableAfter( wait ) );
    (void)drawFrame( layout, 4, kLayout );
    SW_EXPECT_TRUE( layout.isStableAfter( wait ) );
}

/**
 * @brief [EditorLayoutStabilityTest] 프레임 안에서(에디터 자체 테스트의 본문) 시작한 기다림은 그때 열려 있던 프레임을 세지 않는다 — 그 프레임은 앞 단계의 요청을 받기 전에 열렸다
 */
SW_TEST_CASE( EditorLayoutStabilityTest, FrameOpenWhenTheWaitBeganDoesNotCount )
{
    EditorLayoutStability layout;
    layout.openFrame( true );
    const uint32 wait = layout.beginWait();
    (void)layout.closeFrame( 1, kLayout );
    (void)drawFrame( layout, 2, kLayout );
    SW_EXPECT_FALSE( layout.isStableAfter( wait ) );
    (void)drawFrame( layout, 3, kLayout );
    SW_EXPECT_TRUE( layout.isStableAfter( wait ) );
}

/**
 * @brief [EditorLayoutStabilityTest] 배치가 바뀐 프레임과 표본이 빠진 프레임은 짝을 다시 센다
 */
SW_TEST_CASE( EditorLayoutStabilityTest, ChangedOrSkippedFramesRestartThePair )
{
    EditorLayoutStability layout;
    const uint32          wait = layout.beginWait();
    SW_EXPECT_TRUE( drawFrame( layout, 1, kLayout ) );
    SW_EXPECT_TRUE( drawFrame( layout, 2, kOtherLayout ) );
    SW_EXPECT_FALSE( layout.isStableAfter( wait ) );
    SW_EXPECT_FALSE( drawFrame( layout, 3, kOtherLayout ) );
    SW_EXPECT_TRUE( layout.isStableAfter( wait ) );

    const uint32 nextWait = layout.beginWait();
    (void)drawFrame( layout, 4, kOtherLayout );
    (void)drawFrame( layout, 6, kOtherLayout ); // 5 번 프레임은 표본이 없다(기록이 꺼져 있었다)
    SW_EXPECT_FALSE( layout.isStableAfter( nextWait ) );
    (void)drawFrame( layout, 7, kOtherLayout );
    SW_EXPECT_TRUE( layout.isStableAfter( nextWait ) );
}

/**
 * @brief [EditorLayoutStabilityTest] 번호 0 은 기다림을 시작하지 못했다는 뜻이라(에디터 범위 없음) 자리 잡은 적이 없다
 */
SW_TEST_CASE( EditorLayoutStabilityTest, ZeroSerialIsNeverStable )
{
    EditorLayoutStability layout;
    (void)drawFrame( layout, 1, kLayout );
    (void)drawFrame( layout, 2, kLayout );
    SW_EXPECT_FALSE( layout.isStableAfter( 0 ) );
    SW_EXPECT_EQUAL( 0u, layout.getWaitSerial() );
}

/**
 * @brief [EditorLayoutStabilityTest] 입력이 남은 채 연 프레임(끌기 · 더블클릭의 중간)은 기다림 뒤의 화면으로 세지 않는다 — 마지막 입력이 들어간 프레임과
 *        그다음 프레임이 같아야 선다. 세던 때는 마지막 뗌이 들어간 프레임을 닫자마자 놓여, 뗌이 다음 프레임에 띄우는 창을 보지 못했다
 */
SW_TEST_CASE( EditorLayoutStabilityTest, FramesWithInputStillQueuedDoNotCount )
{
    EditorLayoutStability layout;
    (void)drawFrame( layout, 1, kLayout );
    const uint32 wait = layout.beginWait();
    (void)drawFrameWithInputQueued( layout, 2, kLayout );
    (void)drawFrameWithInputQueued( layout, 3, kLayout );
    SW_EXPECT_FALSE( layout.isStableAfter( wait ) );
    (void)drawFrame( layout, 4, kLayout ); // 마지막 뗌이 들어간 프레임
    SW_EXPECT_FALSE( layout.isStableAfter( wait ) );
    (void)drawFrame( layout, 5, kLayout );
    SW_EXPECT_TRUE( layout.isStableAfter( wait ) );

    // 선 뒤에 입력이 다시 남으면 그 프레임이 낀 짝은 서지 않는다.
    (void)drawFrameWithInputQueued( layout, 6, kLayout );
    SW_EXPECT_FALSE( layout.isStableAfter( wait ) );
}

SW_TEST_FILE_END()
