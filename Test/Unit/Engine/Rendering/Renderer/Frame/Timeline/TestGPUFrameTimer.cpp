#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Timeline/GPUFrameTimer.h"
#include "Engine/Rendering/Renderer/Frame/Timeline/GPUTimestampSlotLayout.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Graphics/RHI/IRHIDeviceTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestGPUFrameTimer )

// GPU 프레임 시계 — 표본은 끝 - 시작, 기록되지 않은 슬롯은 표본이 없고, 타임스탬프 없는 디바이스는 Unsupported, 순번은 읽을 때마다 하나씩. GPU 없이 돈다.

using namespace sw;

namespace
{
    /** @struct GPUFrameTimerTestAccess @brief `GPUFrameTimer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GPUFrameTimerTestAccess
    {
        static constexpr const utf8* kPublishFrame = "publishFrame";

        static bool publishFrame( GPUFrameTimer& self, const RHITimestampFrame& frame ) { return test::ReflectedMethod<bool( const RHITimestampFrame& )>::call( self, kPublishFrame, frame ); }
    };

    RHITimestampFrame makeFrame( float32 beginMicro, float32 endMicro )
    {
        RHITimestampFrame frame;
        frame._listMicro.assign( constant::render::kMaxGPUTimestampSlot, -1.0f );
        frame._listMicro[GPUTimestampSlotLayout::kFrameBegin] = beginMicro;
        frame._listMicro[GPUTimestampSlotLayout::kFrameEnd]   = endMicro;
        return frame;
    }

    constexpr float32 kTolerance = MathUtil::kLooseEpsilon;
} // namespace

/** @brief [GPUFrameClockTest] 표본은 끝 슬롯 - 시작 슬롯(ms)이고 순번은 1 부터다. */
SW_TEST_CASE( GPUFrameClockTest, SampleIsEndMinusBegin )
{
    GPUFrameTimer clock;
    SW_EXPECT_EQUAL( clock.getLatest()._serial, 0u );
    SW_EXPECT_TRUE( GPUFrameTimerTestAccess::publishFrame( clock, makeFrame( 100.0f, 4100.0f ) ) );
    const GPUFrameSample sample = clock.getLatest();
    SW_EXPECT_EQUAL( sample._serial, 1u );
    SW_EXPECT_NEAR( 4.0f, sample._gpuMs, kTolerance );
    SW_EXPECT_TRUE( clock.getState() == GPUFrameTimerState::Ready );
}

/** @brief [GPUFrameClockTest] 시작이나 끝이 기록되지 않았으면(음수) 표본을 내지 않는다 — 옛 표본이 그대로다. */
SW_TEST_CASE( GPUFrameClockTest, UnrecordedSlotGivesNoSample )
{
    GPUFrameTimer clock;
    SW_EXPECT_FALSE( GPUFrameTimerTestAccess::publishFrame( clock, makeFrame( 100.0f, -1.0f ) ) );
    SW_EXPECT_FALSE( GPUFrameTimerTestAccess::publishFrame( clock, makeFrame( -1.0f, 500.0f ) ) );
    SW_EXPECT_FALSE( GPUFrameTimerTestAccess::publishFrame( clock, makeFrame( 500.0f, 100.0f ) ) ); // 거꾸로
    SW_EXPECT_EQUAL( clock.getLatest()._serial, 0u );
    SW_EXPECT_TRUE( GPUFrameTimerTestAccess::publishFrame( clock, makeFrame( 0.0f, 1000.0f ) ) );
    SW_EXPECT_FALSE( GPUFrameTimerTestAccess::publishFrame( clock, RHITimestampFrame{} ) ); // 빈 프레임
    SW_EXPECT_EQUAL( clock.getLatest()._serial, 1u );
}

/** @brief [GPUFrameClockTest] 타임스탬프 능력이 없거나, 켠 뒤에도 슬롯이 열리지 않으면 Unsupported 다. 원하지 않으면 Off 다. */
SW_TEST_CASE( GPUFrameClockTest, DeviceWithoutTimestampsIsUnsupported )
{
    GPUFrameTimer clock;
    SW_EXPECT_TRUE( clock.readBack( nullptr, false ) == nullptr );
    SW_EXPECT_TRUE( clock.getState() == GPUFrameTimerState::Off );
    clock.setWanted( true );
    SW_EXPECT_TRUE( clock.readBack( nullptr, false ) == nullptr );
    SW_EXPECT_TRUE( clock.getState() == GPUFrameTimerState::Unsupported );

    GPUFrameTimer       closedClock;
    test::FakeRHIDevice provider; // 슬롯 수 0 — 드라이버가 쿼리를 주지 않는다
    closedClock.setWanted( true );
    SW_EXPECT_TRUE( closedClock.readBack( &provider, false ) == nullptr );
    SW_EXPECT_TRUE( IRHIDeviceTestAccess::isTimestampEnabled( provider ) );
    SW_EXPECT_TRUE( closedClock.getState() == GPUFrameTimerState::WarmingUp );
    for ( uint32 frameIndex = 0; frameIndex < GPUFrameTimer::kSlotOpenWaitFrames; ++frameIndex )
    {
        std::ignore = closedClock.readBack( &provider, false );
    }
    SW_EXPECT_TRUE( closedClock.getState() == GPUFrameTimerState::Unsupported );
    SW_EXPECT_FALSE( closedClock.isWritingFrame() );
}

/** @brief [GPUFrameClockTest] 읽을 때마다 순번이 하나씩 오르고, 읽지 못한 프레임은 순번을 올리지 않는다. 아무도 원하지 않으면 스위치를 끈다. */
SW_TEST_CASE( GPUFrameClockTest, SerialAdvancesOncePerReadBack )
{
    GPUFrameTimer       clock;
    test::FakeRHIDevice provider;
    provider._timestampSlotCount = constant::render::kMaxGPUTimestampSlot; // 켜면 슬롯이 다 열린다
    provider._timestampFrame     = makeFrame( 0.0f, 2000.0f );
    clock.setWanted( true );
    SW_EXPECT_TRUE( clock.readBack( &provider, false ) != nullptr );
    SW_EXPECT_TRUE( clock.isWritingFrame() );
    SW_EXPECT_EQUAL( clock.getLatest()._serial, 1u );
    SW_EXPECT_TRUE( clock.readBack( &provider, false ) != nullptr );
    SW_EXPECT_EQUAL( clock.getLatest()._serial, 2u );

    provider._timestampFrame = RHITimestampFrame{}; // GPU 가 아직 끝내지 않았다
    SW_EXPECT_TRUE( clock.readBack( &provider, false ) == nullptr );
    SW_EXPECT_EQUAL( clock.getLatest()._serial, 2u );
    SW_EXPECT_NEAR( 2.0f, clock.getLatest()._gpuMs, kTolerance );

    // 프로파일러만 기록 중이어도 스위치는 켜져 있다. 둘 다 아니면 끈다.
    clock.setWanted( false );
    provider._timestampFrame = makeFrame( 0.0f, 2000.0f );
    SW_EXPECT_TRUE( clock.readBack( &provider, true ) != nullptr );
    SW_EXPECT_TRUE( IRHIDeviceTestAccess::isTimestampEnabled( provider ) );
    SW_EXPECT_TRUE( clock.readBack( &provider, false ) == nullptr );
    SW_EXPECT_FALSE( IRHIDeviceTestAccess::isTimestampEnabled( provider ) );
    SW_EXPECT_TRUE( clock.getState() == GPUFrameTimerState::Off );
    SW_EXPECT_FALSE( clock.isWritingFrame() );
}

/** @brief [RenderFrameClockTest] 고정 프레임 시간이 있으면 벽시계와 무관하게 프레임마다 그만큼 나아간다(결정적 실행의 LOD 전환 · 인스턴스 회전 시각). */
SW_TEST_CASE( RenderFrameClockTest, FixedFrameDeltaIgnoresWallClock )
{
    RenderFrameClock  clock;
    constexpr float32 kFixed = 1.0f / 60.0f;
    for ( uint32 frame = 0; frame < 120; ++frame )
    {
        clock.advance( kFixed );
        SW_EXPECT_EQUAL( clock.getFrameSeconds(), kFixed );
    }
    SW_EXPECT_NEAR( 120.0 * static_cast<float64>( kFixed ), clock.getElapsedSeconds(), 1e-9 );
}

/** @brief [RenderFrameClockTest] 벽시계 모드의 첫 간격은 0 이고 누적은 줄지 않는다. */
SW_TEST_CASE( RenderFrameClockTest, WallClockFirstFrameIsZero )
{
    RenderFrameClock clock;
    clock.advance( 0.0f );
    SW_EXPECT_EQUAL( clock.getFrameSeconds(), 0.0f );
    SW_EXPECT_EQUAL( clock.getElapsedSeconds(), 0.0 );
    clock.advance( 0.0f );
    SW_EXPECT_TRUE( clock.getElapsedSeconds() >= 0.0 );
}

SW_TEST_FILE_END()
