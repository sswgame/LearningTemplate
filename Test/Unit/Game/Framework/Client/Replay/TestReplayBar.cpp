// ReplayBarTest: 재생 막대를 열기 전의 계약(닫기 · 갱신은 할 일이 없다)과 배속 단계(렌더 프레임당 기록 틱 수 1 → 2 → 4 → 8 → 1). 화면 없음(nogpu).
#include "pch.h"

#include "Game/Framework/Client/Replay/ReplayBar.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestReplayBar )

using namespace sw;

namespace
{
    /** @struct ReplayBarTestAccess @brief `ReplayBar` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ReplayBarTestAccess
    {
        static constexpr const utf8* kFindNextTicksPerFrame = "findNextTicksPerFrame";

        static uint32 findNextTicksPerFrame( uint32 ticksPerFrame ) { return test::ReflectedMethod<uint32( uint32 )>::callStatic<ReplayBar>( kFindNextTicksPerFrame, ticksPerFrame ); }
    };
} // namespace

/** @brief [ReplayBarTest] 닫힌 막대는 닫기 · 갱신을 불러도 그대로이고 배속은 1 틱에서 시작한다 */
SW_TEST_CASE( ReplayBarTest, ClosedBarIgnoresCloseAndUpdate )
{
    ReplayBar bar;
    SW_EXPECT_FALSE( bar.isOpen() );
    SW_EXPECT_FALSE( bar.isPaused() );
    SW_EXPECT_EQUAL( 1u, bar.getTicksPerFrame() );
    bar.update();
    bar.close();
    SW_EXPECT_FALSE( bar.isOpen() );
}

/** @brief [ReplayBarTest] 배속 버튼은 2 의 거듭제곱으로 올라가 상한 다음에 1 로 돌아가고, 멈춤(0) · 단계 사이 값은 그 위 단계로 간다 */
SW_TEST_CASE( ReplayBarTest, SpeedStepsDoubleAndWrapAtTheCap )
{
    SW_EXPECT_EQUAL( 2u, ReplayBarTestAccess::findNextTicksPerFrame( 1 ) );
    SW_EXPECT_EQUAL( 4u, ReplayBarTestAccess::findNextTicksPerFrame( 2 ) );
    SW_EXPECT_EQUAL( 8u, ReplayBarTestAccess::findNextTicksPerFrame( 4 ) );
    SW_EXPECT_EQUAL( 1u, ReplayBarTestAccess::findNextTicksPerFrame( ReplayBar::kMaxTicksPerFrame ) );
    SW_EXPECT_EQUAL( 1u, ReplayBarTestAccess::findNextTicksPerFrame( 0 ) );
    SW_EXPECT_EQUAL( 4u, ReplayBarTestAccess::findNextTicksPerFrame( 3 ) );
    SW_EXPECT_EQUAL( 1u, ReplayBarTestAccess::findNextTicksPerFrame( 100 ) );
}

SW_TEST_FILE_END()
