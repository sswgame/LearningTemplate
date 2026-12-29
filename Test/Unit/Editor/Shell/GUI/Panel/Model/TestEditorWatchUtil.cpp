#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"

#include "Editor/Shell/GUI/Panel/Model/EditorWatchUtil.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"

SW_TEST_FILE_BEGIN( TestEditorWatchUtil )

using namespace sw;
using namespace sw::editor;

/**
 * @brief [EditorWatchUtilTest] 감시 대상 에셋은 풀린 경로이고, 풀지 못한 `guid:` 는 값이 없다. 빈 변수는 빈 글이다
 * @details 변이: 적힌 글을 돌려주면(`getPath`) `Editor.ReferenceCount` · `…DocumentIsWatchAsset` 이 0 을 내고, 0 을 기대하는 단계가 낡은 GUID 로 통과한다.
 */
SW_TEST_CASE( EditorWatchUtilTest, UnresolvedWatchAssetHasNoValue )
{
    const AssetGUID         guid = *AssetGUID::tryParse( "0000000000000000000000000000a5e7" );
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexLayer{ "test", { AssetIndexEntry{ guid, "dev/game/maps/a.scene.xml" } } } );
    const test::ScopedAssetIndex scope{ std::move( *AssetIndex::merge( listLayer ) ) };

    GlobalVariableInfo* pInfo = editor::EditorSubsystem::getSubsystem<GlobalVariableManager>().findVariable( "gv_editorWatchAsset" );
    SW_REQUIRE_NOT_NULL( pInfo );

    {
        test::ScopedGlobalVariableValue value{ *pInfo, "guid:0000000000000000000000000000dead" };
        SW_REQUIRE_TRUE( value.isApplied() );
        SW_EXPECT_LOG( "EditorWatch.AssetUnresolved" );
        SW_EXPECT_FALSE( EditorWatchUtil::findWatchedAssetPath().has_value() );
    }
    {
        test::ScopedGlobalVariableValue value{ *pInfo, "guid:0000000000000000000000000000a5e7" };
        SW_REQUIRE_TRUE( value.isApplied() );
        const optional<string> path = EditorWatchUtil::findWatchedAssetPath();
        SW_REQUIRE_TRUE( path.has_value() );
        SW_EXPECT_EQUAL( string( "dev/game/maps/a.scene.xml" ), *path );
    }
    {
        test::ScopedGlobalVariableValue value{ *pInfo, "" };
        SW_REQUIRE_TRUE( value.isApplied() );
        const optional<string> path = EditorWatchUtil::findWatchedAssetPath();
        SW_REQUIRE_TRUE( path.has_value() );
        SW_EXPECT_TRUE( path->empty() );
    }
}

SW_TEST_FILE_END()
