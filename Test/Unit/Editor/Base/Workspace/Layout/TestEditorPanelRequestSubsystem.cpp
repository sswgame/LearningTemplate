// EditorPanelOpenRequestTest — UI · 명령이 남긴 패널 열기 요청이 값으로 쌓이고, 셸이 요청한 순서대로 한 번만 꺼내는지 봅니다(nogpu).
#include "pch.h"

#include "Editor/Base/Workspace/Layout/EditorPanelRequestSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorPanelRequestSubsystem )

/**
 * @brief [EditorPanelOpenRequestTest] 한 프레임에 온 패널 열기 요청은 모두 요청한 순서대로 꺼내진다. 결함이면 한 칸이라 앞 요청이 말없이 사라졌다
 */
SW_TEST_CASE( EditorPanelOpenRequestTest, SameFrameRequestsAreAllKeptInOrder )
{
    sw::editor::EditorPanelRequestSubsystem panelRequests;
    panelRequests.requestOpenPanelByID( "material" );
    panelRequests.requestFloatPanelByID( "outputlog" );

    sw::vector<sw::editor::EditorPanelOpenRequest> listRequest;
    SW_REQUIRE_TRUE( panelRequests.takeOpenPanelRequests( listRequest ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listRequest.size() );
    SW_EXPECT_TRUE( listRequest[0]._panelID == "material" );
    SW_EXPECT_FALSE( listRequest[0]._bFloat );
    SW_EXPECT_TRUE( listRequest[1]._panelID == "outputlog" );
    SW_EXPECT_TRUE( listRequest[1]._bFloat );
    SW_EXPECT_FALSE( panelRequests.takeOpenPanelRequests( listRequest ) );
}

/**
 * @brief [EditorPanelOpenRequestTest] 문서 경로 요청은 경로만 든다 — 패널 id · 종류가 비어 있어 셸이 받는 창을 고른다
 */
SW_TEST_CASE( EditorPanelOpenRequestTest, DocumentRequestCarriesOnlyThePath )
{
    sw::editor::EditorPanelRequestSubsystem panelRequests;
    panelRequests.requestOpenPanelForDocument( "game/definitions/hub/a.leaderboards.xml" );

    sw::vector<sw::editor::EditorPanelOpenRequest> listRequest;
    SW_REQUIRE_TRUE( panelRequests.takeOpenPanelRequests( listRequest ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listRequest.size() );
    SW_EXPECT_TRUE( listRequest[0]._documentPath == "game/definitions/hub/a.leaderboards.xml" );
    SW_EXPECT_TRUE( listRequest[0]._panelID.empty() );
    SW_EXPECT_TRUE( listRequest[0]._documentType.isUnknown() );
    SW_EXPECT_FALSE( listRequest[0]._bFloat );
}

/** @brief [EditorPanelOpenRequestTest] 새로 띄운 에디터로 되돌리면 앞 단계의 열기 요청이 남지 않는다 */
SW_TEST_CASE( EditorPanelOpenRequestTest, ResetForgetsRequests )
{
    sw::editor::EditorPanelRequestSubsystem panelRequests;
    panelRequests.requestOpenPanelByID( "material" );
    panelRequests.resetToFreshEditor();
    sw::vector<sw::editor::EditorPanelOpenRequest> listRequest;
    SW_EXPECT_FALSE( panelRequests.takeOpenPanelRequests( listRequest ) );
}

SW_TEST_FILE_END()
