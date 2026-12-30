#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Network/Session/Interface/NetSimulationGameRegistry.h"

#include "Game/Framework/Plugin/Editor/NetSimulation/Model/MultiplayerInProcessViewModel.h"
#include "Game/Framework/Plugin/Editor/NetSimulation/Model/NetSimulationEditorSubsystem.h"
#include "Game/Framework/Plugin/Editor/NetSimulation/Sample/NetSimulationSampleGame.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestNetSimulationEditorSubsystem )

// MultiplayerInProcessViewModelTest · NetSimulationEditorSubsystemTest — 한 프로세스 재생: 뷰포트 칸 크기, 돌지 않는 세션의 답과 시작 거절(에디터 케이스, 씬을 세우지 않는다).

using namespace sw;
using namespace sw::editor;

SW_TEST_CASE( MultiplayerInProcessViewModelTest, ViewSizeSplitsTheWidthAndKeepsAMinimumHeight )
{
    const float2 three = MultiplayerInProcessViewModel::computeWorldViewSize( float2{ 900.0f, 600.0f }, 3, 8.0f, 20.0f, 160.0f );
    SW_EXPECT_NEAR( 292.0f, three._x, 0.001f );
    SW_EXPECT_NEAR( 560.0f, three._y, 0.001f ); // 머리글 두 줄을 뺀다

    const float2 cramped = MultiplayerInProcessViewModel::computeWorldViewSize( float2{ 4.0f, 50.0f }, 3, 8.0f, 20.0f, 160.0f ); // `small` 은 Windows 헤더의 매크로다
    SW_EXPECT_NEAR( 1.0f, cramped._x, 0.001f );                                                                                  // 뷰포트 크기가 0 이하로 가지 않는다
    SW_EXPECT_NEAR( 160.0f, cramped._y, 0.001f );

    const float2 none = MultiplayerInProcessViewModel::computeWorldViewSize( float2{ 100.0f, 600.0f }, 0, 8.0f, 20.0f, 160.0f );
    SW_EXPECT_NEAR( 92.0f, none._x, 0.001f ); // 0 으로 나누지 않는다
}

/** @brief 돌지 않는 세션은 값을 지어내지 않는다 — 탭과 자동화 감시 값이 돌기 전에도 부른다. */
SW_TEST_CASE( NetSimulationEditorSubsystemTest, IdleSessionAnswersEmpty )
{
    NetSimulationEditorSubsystem session;
    SW_EXPECT_FALSE( session.isRunning() );
    SW_EXPECT_EQUAL( uint32( 0 ), session.update( 1.0 ) );
    SW_EXPECT_FALSE( session.setInputFocus( 1 ) );
    SW_EXPECT_EQUAL( -1, session.getInputFocus() );
    vector<int32> listWorldIndex{ 7 };
    session.collectWorldIndices( listWorldIndex );
    SW_EXPECT_TRUE( listWorldIndex.empty() ); // 앞의 값을 남기지 않는다
    SW_EXPECT_NULL( session.findViewport( 0 ) );
    SW_EXPECT_NULL( session.getHarness() );
    SW_EXPECT_EQUAL( 0, session.getViewportCount() );
    session.stop(); // 두 번 내려도 된다
}

SW_TEST_CASE( NetSimulationEditorSubsystemTest, StartRefusesWhatCannotRunAndLeavesNothing )
{
    NetSimulationEditorSubsystem       session;
    NetSimulationEditorSubsystem::Desc settings;
    settings._gameName           = "no such game";
    const expected<void> unknown = session.start( settings );
    SW_REQUIRE_FALSE( unknown.has_value() );
    SW_EXPECT_TRUE( unknown.error().detail() == "no such game" );
    SW_EXPECT_FALSE( session.isRunning() );

    settings._gameName = NetSimulationSampleGame::kName; // 이 확장이 올린다
    SW_REQUIRE_NOT_NULL( NetSimulationGameRegistry::find( settings._gameName ) );
    for ( const int32 clientCount : { 0, -1, NetSimulationEditorSubsystem::kMaxClients + 1 } )
    {
        settings._clientCount        = clientCount;
        const expected<void> started = session.start( settings ); // 범위로 맞추지 않는다
        SW_REQUIRE_FALSE( started.has_value() );
        SW_EXPECT_FALSE( started.error().message().empty() );
        SW_EXPECT_FALSE( session.isRunning() );
    }
}

/** @brief 본보기 게임이 등록할 때 뷰포트에 아레나 전체를 잡아 준다(기본 조정 값의 아레나). */
SW_TEST_CASE( NetSimulationEditorSubsystemTest, SampleGameFramesItsArena )
{
    const NetSimulationSampleGame::Settings settings;
    const NetSimulationGameEntry*           pEntry = NetSimulationGameRegistry::find( NetSimulationSampleGame::kName );
    SW_REQUIRE_NOT_NULL( pEntry );
    SW_REQUIRE_TRUE( pEntry->_framing.has_value() );
    SW_EXPECT_NEAR( settings._arenaHalfSize * 3.0f, pEntry->_framing->_distance, 0.001f );
    SW_EXPECT_TRUE( pEntry->_framing->_floorSize > settings._arenaHalfSize * 2.0f ); // 바닥이 벽 밖으로 더 나간다
}

SW_TEST_FILE_END()
