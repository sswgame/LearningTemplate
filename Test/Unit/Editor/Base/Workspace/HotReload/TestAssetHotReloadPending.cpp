// AssetHotReloadPendingTest — 에디터 모듈 리로드가 끝내지 못한 바뀐 파일 목록을 다음 인스턴스가 한 번 되찾는다(감시 사건은 한 번만 온다, nogpu).
#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/HotReload/AssetHotReloadSubsystem.h"

#include "Engine/Data/Content/AssetPaths.h"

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

    const vector<string> listPath{ "game/models/hub/a.fbx", "engine/materials/b.material" };
    AssetHotReloadSubsystemTestAccess::storePendingPaths( store, listPath );
    vector<string> listTaken;
    AssetHotReloadSubsystemTestAccess::takePendingPaths( store, listTaken );
    SW_EXPECT_TRUE( listTaken == listPath );
    AssetHotReloadSubsystemTestAccess::takePendingPaths( store, listTaken );
    SW_EXPECT_TRUE( listTaken.empty() );

    SW_EXPECT_LOG( "AssetHotReloadSubsystem.PendingPathsUnreadable" );
    store.store( "editor.assetHotReload.pending", vector<uint8>{ 0xFF, 0xFF, 0xFF, 0xFF } );
    AssetHotReloadSubsystemTestAccess::takePendingPaths( store, listTaken );
    SW_EXPECT_TRUE( listTaken.empty() );
}

/**
 * @brief [AssetHotReloadPendingTest] 답을 기다리는 덮어쓰기 질문의 원본도 맡길 목록에 든다(이미 든 원본은 겹치지 않는다)
 * @details 결함이면 리로드가 질문을 버려, 그 원본은 다시 바뀔 때까지 임포트되지도 묻지도 않는다.
 */
SW_TEST_CASE( AssetHotReloadPendingTest, OverwriteQuestionsAreHandedOver )
{
    vector<AssetHotReloadSubsystem::OverwriteQuestion> listQuestion( 2 );
    listQuestion[0]._item._relativePath = "game/models/hub/a.fbx";
    listQuestion[1]._item._relativePath = "game/models/hub/c.fbx";
    vector<string> listPath{ "game/models/hub/a.fbx", "game/textures/hub/b.png" };
    AssetHotReloadSubsystemTestAccess::appendQuestionPaths( listQuestion, listPath );
    const vector<string> listExpected{ "game/models/hub/a.fbx", "game/textures/hub/b.png", "game/models/hub/c.fbx" };
    SW_EXPECT_TRUE( listPath == listExpected );
}

/** @brief [AssetHotReloadPendingTest] 바뀐 파일은 겹침 없이 경로 차례로 꺼내지고, 한도(`kMaxTrackedChangedPaths`)는 사건 수가 아니라 겹치지 않는 파일 수로 잰다 */
SW_TEST_CASE( AssetHotReloadPendingTest, ChangedPathsCountDistinctFiles )
{
    AssetHotReloadSubsystem hotReload;
    const AbsolutePath&     rootFolder = EditorSubsystem::getSubsystem<AssetPaths>().getRootFolderPath();
    const auto              makeEvent  = [&rootFolder]( string_view assetID ) // 감시는 id 가 아니라 디스크 배치(`game/<게임>/resource/…`)로 알린다
    {
        const AbsolutePath diskPath = AssetPaths::joinContentPath( rootFolder, assetID );
        return FileChangeEvent{ FileWatcherAction::Modified, string{ diskPath.getParent().str() }, string{ PathUtil::getFileNamePart( diskPath.str() ) } };
    };

    AssetHotReloadSubsystemTestAccess::onAssetTreeChanged( hotReload, { makeEvent( "game/b.material" ), makeEvent( "game/a.material" ), makeEvent( "game/b.material" ) } );
    vector<string> listChanged;
    SW_EXPECT_TRUE( hotReload.takeChangedPaths( listChanged ) );
    SW_EXPECT_TRUE( ( listChanged == vector<string>{ "game/a.material", "game/b.material" } ) );

    AssetHotReloadSubsystemTestAccess::onAssetTreeChanged( hotReload, vector<FileChangeEvent>( 3 * AssetHotReloadSubsystem::kMaxTrackedChangedPaths, makeEvent( "game/b.material" ) ) );
    SW_EXPECT_TRUE( hotReload.takeChangedPaths( listChanged ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, listChanged.size() );

    vector<FileChangeEvent> listOverLimit;
    for ( size_t index = 0; index <= AssetHotReloadSubsystem::kMaxTrackedChangedPaths; ++index )
    {
        StringBuilder<constant::buffer::kMax64> assetID;
        assetID.appendFormat( "game/%#.material", static_cast<uint64>( index ) );
        listOverLimit.push_back( makeEvent( assetID.toString() ) );
    }
    AssetHotReloadSubsystemTestAccess::onAssetTreeChanged( hotReload, listOverLimit );
    SW_EXPECT_FALSE( hotReload.takeChangedPaths( listChanged ) );
    SW_EXPECT_TRUE( listChanged.empty() );
    SW_EXPECT_TRUE( hotReload.takeChangedPaths( listChanged ) ); // 꺼내면 모름도 비워진다
}

SW_TEST_FILE_END()
