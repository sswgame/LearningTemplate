/**
 * @file TestEditorNetPlaySessionStart.cpp
 * @brief 멀티 프로세스 재생 세션의 시작 거절(플레이어 수 상한), 실패한 시작이 디버그 채널을 내놓는지, 클라이언트 줄로 옮기는 준비 상태를 봅니다(nogpu — 자식 프로세스는 띄우지 않는다).
 */
#include "pch.h"

#include "Core/File/ProcessRoots.h"

#include "Editor/Base/Workspace/NetPlay/EditorNetPlaySessionSubsystem.h"

#include "Engine/Network/Session/NetSessionSubsystem.h"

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

/**
 * @brief [EditorNetPlaySessionStartTest] 새 편집기 상태는 로그 창 줄을 비우고 번호를 올린다 — 번호가 같으면 패널이 앞 단계의 줄을 계속 보인다
 */
SW_TEST_CASE( EditorNetPlaySessionStartTest, ResetToFreshEditorDropsTheLogView )
{
    EditorNetPlaySessionSubsystem session;
    const uint64                  serial = session.getLogSerial();

    session.resetToFreshEditor();

    SW_EXPECT_TRUE( session.getLogSerial() != serial );
    SW_EXPECT_TRUE( session.getLogLines().empty() );
}

/**
 * @brief [EditorNetPlaySessionReadyTest] 결함: `netplay.wait` 가 접속만 기다려, 서버가 첫 씬을 읽기 전에 시나리오가 서버에 물었다(`editor.net_inspector` · `net_conditions`).
 *        접속한 클라이언트는 서버의 월드에 들어온 줄까지 남겨야 준비된 것이고, 두 줄은 어느 쪽이 먼저여도 된다. 서버를 잃으면 둘 다 풀린다.
 */
SW_TEST_CASE( EditorNetPlaySessionReadyTest, ConnectedClientIsNotReadyUntilItEntersTheServerWorld )
{
    EditorNetPlayProcessStatus status;
    status.applyClientLogID( SW_LOG_ID_NET_SESSION_CONNECTED );
    SW_EXPECT_TRUE( status._bConnected );
    SW_EXPECT_FALSE( status.isReady() );
    status.applyClientLogID( SW_LOG_ID_NET_SESSION_WORLD_ENTERED );
    SW_EXPECT_TRUE( status.isReady() );
    status.applyClientLogID( SW_LOG_ID_NET_SESSION_LOST_SERVER );
    SW_EXPECT_FALSE( status._bConnected );
    SW_EXPECT_FALSE( status.isReady() );

    status.applyClientLogID( SW_LOG_ID_NET_SESSION_WORLD_ENTERED );
    status.applyClientLogID( SW_LOG_ID_NET_SESSION_CONNECTED );
    SW_EXPECT_TRUE( status.isReady() );
}

SW_TEST_FILE_END()
