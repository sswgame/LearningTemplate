/**
 * @file TestDebugDrawBench.cpp
 * @brief 디버그 그리기의 수에 따라 느는 자리입니다 — 한 프레임에 넣은 도형 1 천 · 1 만 · 10 만의 넣기 · 확정 · 비우기, 비주얼 로거의 600 프레임 기록.
 *        시간 문턱은 두지 않고 값을 로그(`DebugDrawBenchTest.*`)로 남긴다.
 * @details 재는 법: Release 에서 `App --test --test-run-disabled --test-filter=DebugDrawBenchTest.*` 5 번, 줄마다 중앙값.
 */
#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/DebugDraw/DebugDrawQueueSubsystem.h"
#include "Dev/Tools/DebugDraw/VisualLoggerSubsystem.h"

#include "Engine/Base/WorldOrigin.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/DebugDraw/DebugDrawQueueSubsystemTestAccess.h"
#include "Unit/Dev/Tools/DebugDraw/VisualLoggerSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestDebugDrawBench )

using namespace sw;

namespace
{
    struct DebugDrawBenchInternal
    {
        /** @brief 한 프레임짜리 도형 @p shapeCount 개(선 · 구 · 글자를 번갈아)의 비용을 로그로 남깁니다. 모두 보였다가 다음 프레임에 모두 사라졌으면 true 입니다. */
        static bool measureOneFrame( uint32 shapeCount )
        {
            DebugDrawQueueSubsystem queue;
            const float4            color{ 1.0f, 1.0f, 1.0f, 1.0f };
            const GameSeconds       frameTime{ 1.0f / 60.0f };
            const hashed_string     category( "Bench" );

            const Stopwatch drawWatch;
            for ( uint32 index = 0; index < shapeCount; ++index )
            {
                const float3 position{ static_cast<float32>( index ), 0.0f, 0.0f };
                if ( index % 3 == 0 )
                    DebugDrawQueueSubsystemTestAccess::drawLine( queue, position, float3{ position._x, 1.0f, 0.0f }, color, Duration::zero(), category );
                else if ( index % 3 == 1 )
                    queue.drawSphere( position, 0.5f, color, Duration::zero(), category );
                else
                    queue.drawText( position, "bench label", color, Duration::zero(), category );
            }
            const int64     drawMicros = drawWatch.getElapsed().toMicroseconds();
            const Stopwatch commitWatch;
            DebugDrawQueueSubsystemTestAccess::endFrame( queue, frameTime );
            const int64     commitMicros = commitWatch.getElapsed().toMicroseconds();
            const size_t    visibleCount = countVisible( queue );
            const Stopwatch expireWatch;
            DebugDrawQueueSubsystemTestAccess::endFrame( queue, frameTime );
            SW_LOG_INFO_ID( "DebugDrawBenchTest.OneFrameShapeCost", "%# shapes: draw %# us / commit %# us / expire %# us", shapeCount, drawMicros, commitMicros,
                            expireWatch.getElapsed().toMicroseconds() );
            return visibleCount == shapeCount && countVisible( queue ) == 0;
        }

        static size_t countVisible( const DebugDrawQueueSubsystem& queue )
        {
            return DebugDrawQueueSubsystemTestAccess::getVisibleLines( queue ).size() + DebugDrawQueueSubsystemTestAccess::getVisibleSpheres( queue ).size() + queue.getVisibleTexts().size();
        }

        /** @brief 프레임 @p frameCount 개에 프레임마다 @p entryCount 개를 적는 시간과 한 프레임을 되묻는 시간을 로그로 남깁니다. 용량 안에서 남은 기록 수가 맞으면 true 입니다. */
        static bool measureVisualLog( uint32 frameCount, uint32 entryCount )
        {
            VisualLoggerSubsystem logger;
            const bool            bWasEnabled = logger.isEnabled(); // 스위치는 프로세스 전체 값이다
            logger.setEnabled( true );
            const hashed_string category( "Bench" );
            const float4        color{ 1.0f, 1.0f, 1.0f, 1.0f };
            const Stopwatch     recordWatch;
            for ( uint32 frame = 0; frame < frameCount; ++frame )
            {
                for ( uint32 index = 0; index < entryCount; ++index )
                {
                    VisualLoggerSubsystemTestAccess::logSphere( logger, index + 1, category, AbsolutePosition{
                                                                                                 float3{ static_cast<float32>( index ), 0.0f, 0.0f }
                    },
                                                                1.0f, color, "bench note" );
                }
                VisualLoggerSubsystemTestAccess::endFrame( logger );
            }
            const int64 recordMicros = recordWatch.getElapsed().toMicroseconds();
            logger.setEnabled( bWasEnabled );

            vector<VisualLogEntry> listEntry;
            const uint64           lastFrame = logger.getFrame() - 1;
            const Stopwatch        collectWatch;
            VisualLoggerSubsystemTestAccess::collect( logger, lastFrame, lastFrame, 0, {}, listEntry );
            SW_LOG_INFO_ID( "DebugDrawBenchTest.VisualLogCost", "%# frames x %# entries: record %# us / collect the last frame %# us (%# kept)", frameCount, entryCount, recordMicros,
                            collectWatch.getElapsed().toMicroseconds(), logger.getEntryCount() );
            const size_t recordedCount = static_cast<size_t>( frameCount ) * entryCount;
            const size_t keptCount     = recordedCount < VisualLoggerSubsystem::kCapacity ? recordedCount : VisualLoggerSubsystem::kCapacity;
            return logger.getEntryCount() == keptCount && listEntry.size() == entryCount;
        }
    };
} // namespace

/** @brief [DebugDrawBenchTest] 한 프레임짜리 도형 1 천 · 1 만 · 10 만 개의 넣기 · 확정 · 비우기 비용입니다. */
SW_TEST_CASE( DebugDrawBenchTest, OneFrameShapeCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = DebugDrawBenchInternal;
    SW_EXPECT_TRUE( Internal::measureOneFrame( 1000 ) );
    SW_EXPECT_TRUE( Internal::measureOneFrame( 10000 ) );
    SW_EXPECT_TRUE( Internal::measureOneFrame( 100000 ) );
}

/** @brief [DebugDrawBenchTest] 비주얼 로거의 600 프레임 기록 비용입니다. 프레임마다 32 개는 용량 안이고 128 개는 오래된 기록을 버리는 길을 지난다. */
SW_TEST_CASE( DebugDrawBenchTest, VisualLogCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    using Internal = DebugDrawBenchInternal;
    SW_EXPECT_TRUE( Internal::measureVisualLog( 600, 32 ) );
    SW_EXPECT_TRUE( Internal::measureVisualLog( 600, 128 ) );
}

SW_TEST_FILE_END()
