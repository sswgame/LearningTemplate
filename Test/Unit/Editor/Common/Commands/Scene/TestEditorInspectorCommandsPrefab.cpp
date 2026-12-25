// EditorInspectorCommandsPrefabTest — "Apply to prefab" 이 이미 있는 프리팹 파일을 읽지 못하거나 인스턴스가 나온 뒤 밖에서 바뀌었으면 덮지 않고 멈춘다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Common/Commands/Asset/EditorAssetCommands.h"
#include "Editor/Common/Commands/Scene/EditorInspectorCommands.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Framework/TestCaseRegistration.h"

#include "Unit/Editor/Common/Asset/EditorScratchDomain.h"
#include "Unit/Editor/Common/Workspace/EditorTestWorkspace.h"

SW_TEST_FILE_BEGIN( TestEditorInspectorCommandsPrefab )

namespace
{
    struct EditorInspectorCommandsPrefabTestInternal
    {
        /** @brief 디스크의 프리팹 하나와 그 에셋 id 입니다. 케이스마다 이름이 달라 캐시가 앞 케이스의 내용을 주지 않는다. */
        struct PrefabFile
        {
            sw::AbsolutePath _diskPath;
            sw::string       _id;

            PrefabFile( const sw::test::EditorScratchDomain& domain, sw::string_view fileName )
                : _diskPath{ domain.makeDiskPath( fileName ) }
                , _id{ sw::test::EditorScratchDomain::makeID( fileName ) }
            {
            }

            /** @brief 에디터 밖에서 바꾼 것처럼 파일을 쓰고 캐시를 다시 읽힙니다. */
            void writeOutside( const utf8* pText ) const
            {
                SW_EXPECT_TRUE( sw::FileUtil::writeFile( _diskPath, sw::string_view( pText ) ).has_value() );
                SW_EXPECT_TRUE( sw::editor::getSubsystem<sw::AssetManager>().getAssetCache<sw::PrefabCache>().reload( sw::AssetID{ _id } ) != sw::ReloadResult::Failed );
            }

            [[nodiscard]] sw::string readText() const
            {
                sw::string text;
                SW_EXPECT_TRUE( sw::FileUtil::readTextFile( _diskPath, text ).has_value() );
                return text;
            }

            [[nodiscard]] sw::GameObject* spawn( sw::GameObjectManager& manager ) const
            {
                return sw::editor::EditorAssetCommands::spawnPrefab( &manager, _id.c_str(), { nullptr, nullptr, sw::editor::EditorSpawnUndo::Skip } );
            }

            [[nodiscard]] bool applyFrom( sw::GameObject* pObject ) const { return sw::editor::EditorInspectorCommands::applyToPrefab( pObject, sw::AssetID{ _id } ); }
        };

        static constexpr const utf8* kFirstText =
            "<Prefab formatVersion=\"0\" name=\"Crate\"><GameObject _schemaVersion=\"0\" _name=\"Crate\" _bActive=\"true\"><_listComponent></_listComponent></GameObject></Prefab>";
        static constexpr const utf8* kOutsideText =
            "<Prefab formatVersion=\"0\" name=\"Crate\"><GameObject _schemaVersion=\"0\" _name=\"Crate\" _bActive=\"false\"><_listComponent></_listComponent></GameObject></Prefab>";
    };
    using Util = EditorInspectorCommandsPrefabTestInternal;
} // namespace

/**
 * @brief [EditorInspectorCommandsPrefabTest] 프리팹 자리에 읽을 수 없는 항목(같은 이름의 폴더)이 있으면 적용은 false 이고 그 자리를 덮지 않는다
 */
SW_TEST_CASE( EditorInspectorCommandsPrefabTest, UnreadablePrefabIsNotOverwritten )
{
    const sw::test::EditorScratchDomain domain;
    const sw::AbsolutePath              blocked = domain.makeDiskPath( "blocked.prefab.xml" );
    SW_REQUIRE_TRUE( sw::FileUtil::ensureFolderExists( blocked ).has_value() ); // 있는데 열 수 없다 — 읽기 결과는 Invalid 다

    sw::GameObjectManager manager;
    sw::GameObject*       pObject = manager.createGameObject( sw::hashed_string( "Crate" ) );
    SW_REQUIRE_NOT_NULL( pObject );

    SW_EXPECT_LOG( "File.NotFound" );
    SW_EXPECT_LOG( "EditorInspectorCommands.ApplyPrefabUnreadable" );
    SW_EXPECT_FALSE( sw::editor::EditorInspectorCommands::applyToPrefab( pObject, sw::AssetID{ sw::test::EditorScratchDomain::makeID( "blocked.prefab.xml" ) } ) );
    SW_EXPECT_TRUE( sw::FileUtil::isFolder( blocked ) );
}

/**
 * @brief [EditorInspectorCommandsPrefabTest] 놓은 뒤 프리팹 파일이 밖에서 바뀌면 첫 적용은 알리고 거절하며 파일을 그대로 둔다. 같은 내용에 다시 적용하면 덮는다
 */
SW_TEST_CASE( EditorInspectorCommandsPrefabTest, OutsideChangeRefusesTheFirstApply )
{
    const sw::test::EditorScratchDomain domain;
    const Util::PrefabFile              prefab{ domain, "outside.prefab.xml" };
    prefab.writeOutside( Util::kFirstText );
    sw::test::EditorTestWorkspace::runWithPreviewSelection( "ApplyOutsidePreview", [&prefab]( sw::GameObjectManager& manager, sw::editor::EditorSelectionSubsystem&, sw::CommandStack& )
    {
        sw::GameObject* const pCrate = prefab.spawn( manager );
        SW_REQUIRE_NOT_NULL( pCrate );
        prefab.writeOutside( Util::kOutsideText );

        SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
        SW_EXPECT_FALSE( prefab.applyFrom( pCrate ) );
        SW_EXPECT_TRUE( prefab.readText() == Util::kOutsideText );
        SW_EXPECT_TRUE( prefab.applyFrom( pCrate ) );
        SW_EXPECT_FALSE( prefab.readText() == Util::kOutsideText );
    } );
}

/** @brief [EditorInspectorCommandsPrefabTest] 에디터가 직접 쓴 판은 바깥 변경이 아니다 — 거듭 적용하거나 같은 판의 다른 인스턴스로 적용해도 거절하지 않는다 */
SW_TEST_CASE( EditorInspectorCommandsPrefabTest, OwnApplyAdvancesEveryInstanceOfThatVersion )
{
    const sw::test::EditorScratchDomain domain;
    const Util::PrefabFile              prefab{ domain, "own.prefab.xml" };
    prefab.writeOutside( Util::kFirstText );
    sw::test::EditorTestWorkspace::runWithPreviewSelection( "ApplyOwnPreview", [&prefab]( sw::GameObjectManager& manager, sw::editor::EditorSelectionSubsystem&, sw::CommandStack& )
    {
        sw::GameObject* const pFirst  = prefab.spawn( manager );
        sw::GameObject* const pSecond = prefab.spawn( manager );
        SW_REQUIRE_NOT_NULL( pFirst );
        SW_REQUIRE_NOT_NULL( pSecond );
        manager.mergePendingAdds();
        pFirst->setActive( false );
        SW_EXPECT_TRUE( prefab.applyFrom( pFirst ) );
        SW_EXPECT_TRUE( prefab.applyFrom( pFirst ) );
        SW_EXPECT_TRUE( prefab.applyFrom( pSecond ) );
    } );
}

/** @brief [EditorInspectorCommandsPrefabTest] 바깥 변경을 받지 않은 인스턴스는 다른 인스턴스가 새 판을 적용한 뒤에도 옛 판이다 — 새 판으로 올리면 그 적용이 바깥 변경을 말없이 되돌린다 */
SW_TEST_CASE( EditorInspectorCommandsPrefabTest, StaleInstanceStaysStaleAfterAnotherApplies )
{
    const sw::test::EditorScratchDomain domain;
    const Util::PrefabFile              prefab{ domain, "stale.prefab.xml" };
    prefab.writeOutside( Util::kFirstText );
    sw::test::EditorTestWorkspace::runWithPreviewSelection( "ApplyStalePreview", [&prefab]( sw::GameObjectManager& manager, sw::editor::EditorSelectionSubsystem&, sw::CommandStack& )
    {
        sw::GameObject* const pReverted = prefab.spawn( manager );
        sw::GameObject* const pStale    = prefab.spawn( manager );
        SW_REQUIRE_NOT_NULL( pReverted );
        SW_REQUIRE_NOT_NULL( pStale );
        manager.mergePendingAdds();
        prefab.writeOutside( Util::kOutsideText );
        SW_REQUIRE_TRUE( sw::editor::EditorInspectorCommands::revertToPrefab( pReverted, prefab._id ) );
        SW_EXPECT_TRUE( prefab.applyFrom( pReverted ) );

        const sw::string applied = prefab.readText();
        SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
        SW_EXPECT_FALSE( prefab.applyFrom( pStale ) );
        SW_EXPECT_TRUE( prefab.readText() == applied );
    } );
}

/** @brief [EditorInspectorCommandsPrefabTest] "프리팹으로 되돌리기" 를 취소하면 상태와 함께 옛 판으로 돌아간다 — 판만 새것으로 남으면 옛 상태가 바깥 변경을 덮는다 */
SW_TEST_CASE( EditorInspectorCommandsPrefabTest, UndoneRevertRestoresTheOldVersion )
{
    const sw::test::EditorScratchDomain domain;
    const Util::PrefabFile              prefab{ domain, "undone.prefab.xml" };
    prefab.writeOutside( Util::kFirstText );
    sw::test::EditorTestWorkspace::runWithPreviewSelection( "ApplyUndonePreview", [&prefab]( sw::GameObjectManager& manager, sw::editor::EditorSelectionSubsystem&, sw::CommandStack& stack )
    {
        sw::GameObject* const pCrate = prefab.spawn( manager );
        SW_REQUIRE_NOT_NULL( pCrate );
        const uint64 firstHash = sw::editor::EditorWorkspaceSubsystem::findPrefabSourceHash( *pCrate );
        SW_EXPECT_NOT_EQUAL( uint64{ 0 }, firstHash );
        prefab.writeOutside( Util::kOutsideText );
        SW_REQUIRE_TRUE( sw::editor::EditorInspectorCommands::revertToPrefab( pCrate, prefab._id ) );
        const uint64 outsideHash = sw::editor::EditorWorkspaceSubsystem::findPrefabSourceHash( *pCrate );
        SW_EXPECT_NOT_EQUAL( firstHash, outsideHash );

        SW_REQUIRE_TRUE( stack.undo() );
        SW_EXPECT_EQUAL( firstHash, sw::editor::EditorWorkspaceSubsystem::findPrefabSourceHash( *pCrate ) );
        SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
        SW_EXPECT_FALSE( prefab.applyFrom( pCrate ) );
        SW_EXPECT_TRUE( prefab.readText() == Util::kOutsideText );
        SW_REQUIRE_TRUE( stack.redo() );
        SW_EXPECT_EQUAL( outsideHash, sw::editor::EditorWorkspaceSubsystem::findPrefabSourceHash( *pCrate ) );
    } );
}

/** @brief [EditorInspectorCommandsPrefabTest] 그 프리팹의 인스턴스가 아닌 오브젝트는 이미 있는 프리팹 파일을 덮지 못한다 */
SW_TEST_CASE( EditorInspectorCommandsPrefabTest, ObjectWithoutVersionCannotOverwrite )
{
    const sw::test::EditorScratchDomain domain;
    const Util::PrefabFile              prefab{ domain, "existing.prefab.xml" };
    prefab.writeOutside( Util::kFirstText );
    sw::GameObjectManager manager;
    sw::GameObject* const pOther = manager.createGameObject( sw::hashed_string( "Other" ) );
    SW_REQUIRE_NOT_NULL( pOther );

    SW_EXPECT_LOG( "AssetWriter.TargetExists" );
    SW_EXPECT_FALSE( prefab.applyFrom( pOther ) );
    SW_EXPECT_TRUE( prefab.readText() == Util::kFirstText );
}

SW_TEST_FILE_END()
