/**
 * @file TestEditorNetProfilerHistory.cpp
 * @brief Profiler 탭의 프로세스별 시계열이 세션이 바뀔 때만 지워지는지 봅니다(nogpu).
 */
#include "pch.h"

#include "Core/Time/TimePointFwd.h"

#include "Editor/Base/Workspace/NetPlay/EditorNetProfilerHistory.h"

#include "Foundation/Network/Message/NetStatsReport.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorNetProfilerHistory )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorNetProfilerHistoryTestAccess @brief `EditorNetProfilerHistory` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorNetProfilerHistoryTestAccess
    {
        static constexpr const utf8* kFollowSession = "followSession";
        static constexpr const utf8* kIngest = "ingest";

        static void followSession( EditorNetProfilerHistory& self, uint32 sessionSerial ) { test::ReflectedMethod<void( uint32 )>::call( self, kFollowSession, sessionSerial ); }
        static void ingest( EditorNetProfilerHistory& self, int32 processIndex, const NetStatsReport& report, MonotonicNanoseconds time ) { test::ReflectedMethod<void( int32, const NetStatsReport&, MonotonicNanoseconds )>::call( self, kIngest, processIndex, report, time ); }
    };
} // namespace

/**
 * @brief [EditorNetProfilerHistoryTest] 같은 세션이면 시계열이 남고, 새 세션(같은 고정 포트로 다시 선 세션 포함)이면 지운다
 * @details 결함이면 세션을 포트로 가려, 프리셋이 포트를 고정한 두 세션의 시계열이 이어 붙는다.
 */
SW_TEST_CASE( EditorNetProfilerHistoryTest, NewSessionClearsTheTracks )
{
    EditorNetProfilerHistory history;
    EditorNetProfilerHistoryTestAccess::followSession( history, 1 );
    EditorNetProfilerHistoryTestAccess::ingest( history, 0, NetStatsReport{}, MonotonicNanoseconds{} );
    SW_EXPECT_EQUAL( 1, history.getTrackCount() );
    EditorNetProfilerHistoryTestAccess::followSession( history, 1 );
    SW_EXPECT_EQUAL( 1, history.getTrackCount() );
    EditorNetProfilerHistoryTestAccess::followSession( history, 2 );
    SW_EXPECT_EQUAL( 0, history.getTrackCount() );
}

SW_TEST_FILE_END()
