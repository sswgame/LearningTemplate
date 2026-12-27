/**
 * @file TestEditorNetPlaySessionStart.cpp
 * @brief 멀티 프로세스 재생 세션의 시작 거절(플레이어 수 상한)과 실패한 시작이 디버그 채널을 내놓는지 봅니다(nogpu — 자식 프로세스는 띄우지 않는다).
 */
#include "pch.h"

#include "Core/File/ProcessRoots.h"

#include "Editor/Common/Workspace/NetPlay/EditorNetPlaySessionSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorNetPlaySessionStart )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct EditorNetPlaySessionStartTestUtil
    {
        /** @brief 없는 실행 파일을 가리키는 전용 서버 구성입니다(트레이스 · 창 배치 없음). */
        static EditorNetPlayParams makeMissingServerParams()
        {
            EditorNetPlayParams params;
            params._mode                 = EditorNetMode::DedicatedServer;
            params._clientCount          = 1;
            params._bRecordTraces        = false;
            params._bArrangeWindows      = false;
            params._serverExecutablePath = ProcessRoots::get()._output.join( "NetPlayMissing" ).join( "Server.exe" ).str();
            params._clientExecutablePath = params._serverExecutablePath;
            return params;
        }
    };
} // namespace

/**
 * @brief [EditorNetPlaySessionStartTest] 상한을 넘는 플레이어 수 · 창 열 수는 포트를 고르거나 프로세스를 띄우기 전에 거절한다
 * @details 프리셋 파일은 손으로 고칠 수 있는 바깥 입력이다. 결함이면 500 을 적은 프리셋이 프로세스 500 개를 띄운다.
 */
SW_TEST_CASE( EditorNetPlaySessionStartTest, PlayerCountOverTheLimitIsRefused )
{
    SW_EXPECT_LOG( "NetPlay.PlayerCountOverLimit" );
    EditorNetPlaySessionSubsystem session;
    EditorNetPlayParams           params = EditorNetPlaySessionStartTestUtil::makeMissingServerParams();
    params._clientCount                  = EditorNetPlayParams::kMaxPlayerCount + 1;
    SW_EXPECT_FALSE( session.start( params, {} ) );
    params._clientCount       = 1;
    params._windowColumnCount = 500;
    SW_EXPECT_FALSE( session.start( params, {} ) );
    SW_EXPECT_EQUAL( 0, session.getProcessCount() );
    SW_EXPECT_EQUAL( uint16{ 0 }, session.getPort() );
}

/**
 * @brief [EditorNetPlaySessionStartTest] 첫 프로세스(전용 서버)를 띄우지 못한 시작은 디버그 채널 포트와 토큰을 남기지 않는다
 * @details 결함이면 띄운 프로세스가 없어 멈추기가 바로 돌아가, 쓰지 않을 토큰이 메모리에 남고 Inspector 탭이 없는 채널 포트를 본다.
 */
SW_TEST_CASE( EditorNetPlaySessionStartTest, FailedStartReleasesTheDebugChannel )
{
    SW_EXPECT_LOG( "NetPlay.ExecutableMissing" );
    EditorNetPlaySessionSubsystem session;
    SW_EXPECT_FALSE( session.start( EditorNetPlaySessionStartTestUtil::makeMissingServerParams(), {} ) );
    SW_EXPECT_FALSE( session.isRunning() );
    SW_EXPECT_EQUAL( uint16{ 0 }, session.getDebugChannelPort() );
    SW_EXPECT_TRUE( session.getDebugChannelToken().empty() );
}

SW_TEST_FILE_END()
