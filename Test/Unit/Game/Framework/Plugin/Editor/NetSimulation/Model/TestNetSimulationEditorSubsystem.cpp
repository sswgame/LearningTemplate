#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Network/Session/Interface/NetSimulationGameRegistry.h"
#include "Dev/Tools/Network/Session/Interface/NetSimulationHarness.h"

#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPreviewViewport.h"

#include "Game/Framework/Plugin/Editor/NetSimulation/Model/MultiplayerInProcessViewModel.h"
#include "Game/Framework/Plugin/Editor/NetSimulation/Model/NetSimulationEditorSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestNetSimulationEditorSubsystem )

// MultiplayerInProcessViewModelTest · NetSimulationEditorSubsystemTest — 한 프로세스 재생: 뷰포트 칸 크기, 돌지 않는 세션의 답과 시작 거절(에디터 케이스, 씬을 세우지 않는다).

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief 세션 없는 게임입니다 — 월드만 돈다. */
    class WorldOnlyGame final : public INetSimulationGame
    {
    public:
        unique_ptr<INetSimulationSession> createSession( NetSimulationWorld& /*world*/ ) override { return nullptr; }
    };
} // namespace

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
    session.requestUpdate( GameSeconds{ 1.0f } );
    SW_EXPECT_EQUAL( uint32( 0 ), session.updateRequested() );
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

/** @brief 탭은 그리는 동안 시간만 요청하고 월드는 게임 단계가 돌린다. 요청은 한 번만 쓰이고(탭이 보이지 않는 프레임은 진행하지 않는다) 멈추면 사라진다. */
SW_TEST_CASE( NetSimulationEditorSubsystemTest, TheGameStepRunsOnlyWhatTheTabRequested )
{
    const NetSimulationGameEntry entry{ "NetSimulationEditorSubsystemTest.WorldOnly", []() -> unique_ptr<INetSimulationGame>
    { return make_unique<WorldOnlyGame>(); } };
    const Subscription           registration = NetSimulationGameRegistry::subscribeEntry( &entry );
    SW_REQUIRE_TRUE( registration.isActive() );

    NetSimulationEditorSubsystem       session;
    NetSimulationEditorSubsystem::Desc settings;
    settings._gameName    = entry._name;
    settings._clientCount = 1;
    SW_REQUIRE_TRUE( session.start( settings ).has_value() );
    const GameSeconds tickTime{ session.getHarness()->getTickInterval().toSecondsFloat32() };

    session.requestUpdate( tickTime );
    SW_EXPECT_EQUAL( uint32( 0 ), session.getHarness()->getTick() ); // 그리는 동안에는 월드가 돌지 않는다
    SW_EXPECT_EQUAL( uint32( 1 ), session.updateRequested() );
    SW_EXPECT_EQUAL( uint32( 1 ), session.getHarness()->getTick() );
    SW_EXPECT_EQUAL( uint32( 0 ), session.updateRequested() ); // 요청이 없는 프레임
    SW_EXPECT_EQUAL( uint32( 1 ), session.getHarness()->getTick() );

    session.requestUpdate( tickTime );
    session.stop();
    SW_REQUIRE_TRUE( session.start( settings ).has_value() );
    SW_EXPECT_EQUAL( uint32( 0 ), session.updateRequested() ); // 앞 판의 요청이 새 판을 진행시키지 않는다
}

/** @brief 월드 뷰포트는 탭이 그린 프레임마다 하나씩 붙는다 — 결함: 재생을 시작한 UI 프레임이 모든 월드의 뷰포트 · 조명 환경을 한꺼번에 세워 13 ms 까지 멈췄다. */
SW_TEST_CASE( NetSimulationEditorSubsystemTest, OneWorldViewportAttachesPerDrawnFrame )
{
    SW_REQUIRE_NOT_NULL( EditorSubsystem::findEditorScope() ); // 뷰포트는 에디터의 미리보기 타깃을 받는다
    const NetSimulationGameEntry entry{ "NetSimulationEditorSubsystemTest.Viewports", []() -> unique_ptr<INetSimulationGame>
    { return make_unique<WorldOnlyGame>(); } };
    const Subscription           registration = NetSimulationGameRegistry::subscribeEntry( &entry );
    SW_REQUIRE_TRUE( registration.isActive() );

    NetSimulationEditorSubsystem       session;
    NetSimulationEditorSubsystem::Desc settings;
    settings._gameName    = entry._name;
    settings._clientCount = 1;
    SW_REQUIRE_TRUE( session.start( settings ).has_value() );

    session.requestUpdate( GameSeconds{} );
    const EditorPreviewViewport* const pServerView = session.findViewport( 0 );
    SW_REQUIRE_NOT_NULL( pServerView );
    SW_EXPECT_NULL( session.findViewport( 1 ) );
    SW_EXPECT_EQUAL( 1, session.getViewportCount() );

    session.requestUpdate( GameSeconds{} );
    SW_EXPECT_TRUE( session.findViewport( 0 ) == pServerView ); // 붙은 것을 다시 묻는 일은 이 프레임의 몫을 쓰지 않는다
    SW_EXPECT_NOT_NULL( session.findViewport( 1 ) );
    SW_EXPECT_EQUAL( 2, session.getViewportCount() );

    session.stop();
    SW_REQUIRE_TRUE( session.start( settings ).has_value() );
    SW_EXPECT_NOT_NULL( session.findViewport( 1 ) ); // 앞 판이 쓴 몫이 새 판에 남지 않는다
}

/** @brief 월드 하나의 조명 환경도 그린 프레임마다 부분 하나씩 놓인다 — 결함: 뷰포트를 붙인 UI 프레임이 방향광 · 바닥 · 하늘을 함께 스폰해 몇 ms 를 썼다. */
SW_TEST_CASE( NetSimulationEditorSubsystemTest, WorldEnvironmentSpawnsOnePartPerDrawnFrame )
{
    SW_REQUIRE_NOT_NULL( EditorSubsystem::findEditorScope() ); // 뷰포트는 에디터의 미리보기 타깃을 받는다
    const NetSimulationGameEntry entry{ "NetSimulationEditorSubsystemTest.Environment", []() -> unique_ptr<INetSimulationGame>
    { return make_unique<WorldOnlyGame>(); }, NetSimulationPreviewFraming{} };
    const Subscription           registration = NetSimulationGameRegistry::subscribeEntry( &entry );
    SW_REQUIRE_TRUE( registration.isActive() );

    NetSimulationEditorSubsystem       session;
    NetSimulationEditorSubsystem::Desc settings;
    settings._gameName    = entry._name;
    settings._clientCount = 1;
    SW_REQUIRE_TRUE( session.start( settings ).has_value() );

    session.requestUpdate( GameSeconds{} );
    const EditorPreviewViewport* const pView = session.findViewport( 0 );
    SW_REQUIRE_NOT_NULL( pView );
    SW_EXPECT_FALSE( pView->hasFloor() );
    SW_EXPECT_FALSE( pView->hasSky() );

    session.requestUpdate( GameSeconds{} ); // 방향광
    SW_EXPECT_TRUE( session.findViewport( 0 ) == pView );
    SW_EXPECT_TRUE( session.findViewport( 0 ) == pView ); // 같은 프레임에 다시 물어도 다음 부분을 놓지 않는다
    SW_EXPECT_FALSE( pView->hasFloor() );

    session.requestUpdate( GameSeconds{} );
    SW_EXPECT_TRUE( session.findViewport( 0 ) == pView );
    SW_EXPECT_TRUE( pView->hasFloor() );
    SW_EXPECT_FALSE( pView->hasSky() );
    SW_EXPECT_EQUAL( 0, session.getViewportCount() ); // 다 놓기 전에는 붙은 것으로 세지 않는다(시나리오가 이 수를 기다려 찍는다)
    SW_EXPECT_NULL( session.findViewport( 1 ) );      // 부분도 이 프레임의 몫을 쓴다

    session.requestUpdate( GameSeconds{} );
    SW_EXPECT_TRUE( session.findViewport( 0 ) == pView );
    SW_EXPECT_TRUE( pView->hasSky() );
    SW_EXPECT_EQUAL( 1, session.getViewportCount() );

    session.requestUpdate( GameSeconds{} );
    SW_EXPECT_TRUE( session.findViewport( 0 ) == pView );
    SW_EXPECT_NOT_NULL( session.findViewport( 1 ) ); // 다 놓은 월드는 몫을 쓰지 않는다
}

SW_TEST_CASE( NetSimulationEditorSubsystemTest, StartRefusesWhatCannotRunAndLeavesNothing )
{
    // 본보기 게임은 다른 모듈(DevFeature_NetSimulation)이 올린다. 여기서는 만들어지지 않는 게임 하나를 올려 수 검사까지만 간다.
    const NetSimulationGameEntry entry{ "NetSimulationEditorSubsystemTest", []() -> unique_ptr<INetSimulationGame>
    { return nullptr; } };
    const Subscription           registration = NetSimulationGameRegistry::subscribeEntry( &entry );
    SW_REQUIRE_TRUE( registration.isActive() );

    NetSimulationEditorSubsystem       session;
    NetSimulationEditorSubsystem::Desc settings;
    settings._gameName           = "no such game";
    const expected<void> unknown = session.start( settings );
    SW_REQUIRE_FALSE( unknown.has_value() );
    SW_EXPECT_TRUE( unknown.error().detail() == "no such game" );
    SW_EXPECT_FALSE( session.isRunning() );

    settings._gameName = entry._name;
    for ( const int32 clientCount : { 0, -1, NetSimulationEditorSubsystem::kMaxClients + 1 } )
    {
        settings._clientCount        = clientCount;
        const expected<void> started = session.start( settings ); // 범위로 맞추지 않는다
        SW_REQUIRE_FALSE( started.has_value() );
        SW_EXPECT_FALSE( started.error().message().empty() );
        SW_EXPECT_FALSE( session.isRunning() );
    }
}

SW_TEST_FILE_END()
