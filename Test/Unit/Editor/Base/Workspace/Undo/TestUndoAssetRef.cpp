/**
 * @file TestUndoAssetRef.cpp
 * @brief 되돌리기 단계 인자의 에셋 참조(`UndoAssetRef`)가 정체성으로 적히고 실행 때 지금 경로로 풀리는지 봅니다(nogpu).
 */
#include "pch.h"

#include "Editor/Base/Workspace/Undo/UndoStep.h"

#include "Engine/Data/Content/AssetIndex.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/AssetIndexTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"

SW_TEST_FILE_BEGIN( TestUndoAssetRef )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct UndoAssetRefTestInternal
    {
        /** @brief 단계 인자처럼 바이트로 적었다 다시 읽습니다. */
        static UndoAssetRef roundTrip( const UndoAssetRef& value )
        {
            Archive archive;
            editor::UndoStep::writeUndoArgument( archive, value );
            Archive      reader( archive.getData(), archive.getSize() );
            UndoAssetRef loaded;
            SW_EXPECT_TRUE( editor::UndoStep::readUndoArgument( reader, loaded ) );
            return loaded;
        }
    };
} // namespace

/**
 * @brief [UndoAssetRefTest] 기록 뒤에 에셋을 옮기면 단계가 새 경로로 풀린다. 지운 에셋은 옛 경로로 대신하지 않고 없음이다. 색인에 없는 경로와 빈 글은 그대로다
 */
SW_TEST_CASE( UndoAssetRefTest, ResolvesToTheCurrentPathAfterMove )
{
    const AssetGUID         guid = AssetGUID::create();
    vector<AssetIndexLayer> listLayer;
    listLayer.push_back( AssetIndexLayer{ "test", { AssetIndexEntry{ guid, "common/prefabs/old.prefab.xml" } } } );
    expected<AssetIndex> registry = AssetIndex::merge( listLayer );
    SW_REQUIRE_TRUE( registry.has_value() );
    const test::ScopedAssetIndex scope{ std::move( *registry ) };

    const UndoAssetRef captured = UndoAssetRef::capture( "common/prefabs/old.prefab.xml" );
    SW_EXPECT_TRUE( AssetIndex::isReferenceText( captured.getText() ) );
    SW_EXPECT_TRUE( AssetIndex::move( "common/prefabs/old.prefab.xml", "common/prefabs/sub/new.prefab.xml" ) );
    const optional<string> moved = UndoAssetRefTestInternal::roundTrip( captured ).resolve();
    SW_REQUIRE_TRUE( moved.has_value() );
    SW_EXPECT_TRUE( *moved == "common/prefabs/sub/new.prefab.xml" );

    const optional<string> unindexed = UndoAssetRef::capture( "game/loose.txt" ).resolve();
    SW_REQUIRE_TRUE( unindexed.has_value() );
    SW_EXPECT_TRUE( *unindexed == "game/loose.txt" );
    const optional<string> none = UndoAssetRef{}.resolve();
    SW_REQUIRE_TRUE( none.has_value() );
    SW_EXPECT_TRUE( none->empty() );

    (void)AssetIndexTestAccess::install( AssetIndex{} ); // 에셋을 지웠다
    SW_EXPECT_LOG( "UndoAssetRef.NotResolved" );
    SW_EXPECT_FALSE( captured.resolve().has_value() );
}

SW_TEST_FILE_END()
