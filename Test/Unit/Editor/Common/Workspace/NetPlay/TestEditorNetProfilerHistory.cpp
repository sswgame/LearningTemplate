/**
 * @file TestEditorNetProfilerHistory.cpp
 * @brief Profiler 탭의 프로세스별 시계열이 세션이 바뀔 때만 지워지는지 봅니다(nogpu).
 */
#include "pch.h"

#include "Editor/Common/Workspace/NetPlay/EditorNetProfilerHistory.h"

#include "Foundation/Network/Message/NetStatsReport.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorNetProfilerHistory )

using namespace sw;
using namespace sw::editor;

/**
 * @brief [EditorNetProfilerHistoryTest] 같은 세션이면 시계열이 남고, 새 세션(같은 고정 포트로 다시 선 세션 포함)이면 지운다
 * @details 결함이면 세션을 포트로 가려, 프리셋이 포트를 고정한 두 세션의 시계열이 이어 붙는다.
 */
SW_TEST_CASE( EditorNetProfilerHistoryTest, NewSessionClearsTheTracks )
{
    EditorNetProfilerHistory history;
    history.followSession( 1 );
    history.ingest( 0, NetStatsReport{}, MonotonicNanoseconds{} );
    SW_EXPECT_EQUAL( 1, history.getTrackCount() );
    history.followSession( 1 );
    SW_EXPECT_EQUAL( 1, history.getTrackCount() );
    history.followSession( 2 );
    SW_EXPECT_EQUAL( 0, history.getTrackCount() );
}

SW_TEST_FILE_END()
