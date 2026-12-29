// AssetHotReloadPendingTest — 에디터 모듈 리로드가 끝내지 못한 바뀐 파일 목록을 다음 인스턴스가 한 번 되찾는다(감시 사건은 한 번만 온다, nogpu).
#include "pch.h"

#include "Editor/Base/Workspace/HotReload/AssetHotReloadSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Workspace/EditorTestWorkspace.h"
#include "Unit/Editor/Base/Workspace/HotReload/AssetHotReloadSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestAssetHotReloadPending )

using namespace sw;
using namespace sw::editor;

/** @brief [AssetHotReloadPendingTest] 맡긴 목록은 같은 순서로 한 번만 꺼내지고, 빈 목록은 맡기지 않으며, 읽을 수 없는 칸은 빈 목록이다 */
SW_TEST_CASE( AssetHotReloadPendingTest, PendingPathsRoundTripOnce )
{
    test::FakeModuleStateTable store;
    AssetHotReloadSubsystemTestAccess::storePendingPaths( store, {} );
    SW_EXPECT_EQUAL( size_t{ 0 }, store.getStoredCount() );

    const vector<string> paths{ "game/models/hub/a.fbx", "engine/materials/b.material" };
    AssetHotReloadSubsystemTestAccess::storePendingPaths( store, paths );
    vector<string> takenList;
    AssetHotReloadSubsystemTestAccess::takePendingPaths( store, takenList );
    SW_EXPECT_TRUE( takenList == paths );
    AssetHotReloadSubsystemTestAccess::takePendingPaths( store, takenList );
    SW_EXPECT_TRUE( takenList.empty() );

    SW_EXPECT_LOG( "AssetHotReloadSubsystem.PendingPathsUnreadable" );
    store.store( "editor.assetHotReload.pending", vector<uint8>{ 0xFF, 0xFF, 0xFF, 0xFF } );
    AssetHotReloadSubsystemTestAccess::takePendingPaths( store, takenList );
    SW_EXPECT_TRUE( takenList.empty() );
}

/**
 * @brief [AssetHotReloadPendingTest] 답을 기다리는 덮어쓰기 질문의 원본도 맡길 목록에 든다(이미 든 원본은 겹치지 않는다)
 * @details 결함이면 리로드가 질문을 버려, 그 원본은 다시 바뀔 때까지 임포트되지도 묻지도 않는다.
 */
SW_TEST_CASE( AssetHotReloadPendingTest, OverwriteQuestionsAreHandedOver )
{
    vector<AssetHotReloadSubsystem::OverwriteQuestion> questions( 2 );
    questions[0]._item._relativePath = "game/models/hub/a.fbx";
    questions[1]._item._relativePath = "game/models/hub/c.fbx";
    vector<string> paths{ "game/models/hub/a.fbx", "game/textures/hub/b.png" };
    AssetHotReloadSubsystemTestAccess::appendQuestionPaths( questions, paths );
    const vector<string> expectedList{ "game/models/hub/a.fbx", "game/textures/hub/b.png", "game/models/hub/c.fbx" };
    SW_EXPECT_TRUE( paths == expectedList );
}

SW_TEST_FILE_END()
