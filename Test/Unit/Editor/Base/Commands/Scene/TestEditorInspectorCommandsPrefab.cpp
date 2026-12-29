// EditorInspectorCommandsPrefabTest — "Apply to prefab" 이 이미 있는 프리팹 파일을 읽지 못하거나 인스턴스가 나온 뒤 밖에서 바뀌었으면 덮지 않고 멈춘다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Base/Commands/Asset/EditorAssetCommands.h"
#include "Editor/Base/Commands/Scene/EditorInspectorCommands.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/Selection/ObjectClipboardSubsystem.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/ReloadResult.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Asset/EditorScratchDomain.h"
#include "Unit/Editor/Base/Workspace/EditorTestWorkspace.h"
#include "Unit/Editor/Base/Workspace/ScopedEditorScope.h"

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
                SW_EXPECT_TRUE( sw::editor::EditorSubsystem::getSubsystem<sw::AssetManager>().getAssetCache<sw::PrefabCache>().reload( sw::AssetID{ _id } ) != sw::ReloadResult::Failed );
            }

            [[nodiscard]] sw::string readText() const
            {
                sw::string text;
                SW_EXPECT_TRUE( sw::FileUtil::readTextFile( _diskPath, text ).has_value() );
                return text;
            }

            /** @brief 디스크의 바이트 그대로입니다(BOM 포함). */
            [[nodiscard]] sw::string readBytes() const
            {
                sw::vector<uint8> bytes;
                SW_EXPECT_TRUE( sw::FileUtil::readFile( _diskPath, bytes ).has_value() );
                return sw::string( sw::StringUtil::viewBytes( bytes ) );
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

/**
 * @brief [EditorInspectorCommandsPrefabTest] UTF-8 BOM 이 있는 프리팹도 바깥 변경이 없으면 첫 적용이 써지고, 되돌리면 파일이 BOM 까지 원래 바이트다. 바깥에서 바뀌었으면 거절한다
 * @details 읽을 때 BOM 을 뗀 글을 해시하면 디스크 바이트의 해시와 늘 달라, 아무도 바꾸지 않은 파일의 첫 적용이 거절된다.
 */
SW_TEST_CASE( EditorInspectorCommandsPrefabTest, ByteOrderMarkIsNotAnOutsideChange )
{
    const sw::test::EditorScratchDomain domain;
    const Util::PrefabFile              prefab{ domain, "bom.prefab.xml" };
    sw::string                          firstBytes{ "\xEF\xBB\xBF" };
    sw::string                          outsideBytes{ "\xEF\xBB\xBF" };
    firstBytes += Util::kFirstText;
    outsideBytes += Util::kOutsideText;
    prefab.writeOutside( firstBytes.c_str() );
    sw::test::EditorTestWorkspace::runWithPreviewSelection( "ApplyBomPreview", [&]( sw::GameObjectManager& manager, sw::editor::EditorSelectionSubsystem&, sw::CommandStack& )
    {
        // 파일 단계는 미리보기 스택이 아니라 에디터 범위의 스택에 오른다(`EditorTransaction::push`).
        sw::CommandStack        stack{ sw::test::EditorTestWorkspace::makeUndoLimit() };
        sw::SubsystemCollection scope;
        SW_REQUIRE_TRUE( scope.registerBorrowed( &stack ) );
        const sw::editor::ScopedEditorScope scopedEditor( scope );

        sw::GameObject* const pCrate = prefab.spawn( manager );
        SW_REQUIRE_NOT_NULL( pCrate );
        manager.mergePendingAdds();
        pCrate->setActive( false );
        SW_REQUIRE_TRUE( prefab.applyFrom( pCrate ) );
        SW_EXPECT_FALSE( prefab.readBytes() == firstBytes );

        SW_REQUIRE_TRUE( stack.undo() );
        SW_EXPECT_TRUE( prefab.readBytes() == firstBytes );
        SW_REQUIRE_TRUE( stack.redo() ); // BOM 있는 글을 기대하는 쓰기도 바깥 변경으로 보지 않는다
        SW_EXPECT_FALSE( prefab.readBytes() == firstBytes );
        SW_REQUIRE_TRUE( stack.undo() );
        SW_EXPECT_TRUE( prefab.applyFrom( pCrate ) ); // 되돌린 판과 디스크가 맞는다

        prefab.writeOutside( outsideBytes.c_str() );
        SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
        SW_EXPECT_FALSE( prefab.applyFrom( pCrate ) );
        SW_EXPECT_TRUE( prefab.readBytes() == outsideBytes );
    } );
}

/** @brief [EditorInspectorCommandsPrefabTest] 되돌리기 기록과 복사 버퍼를 바이트로 맡겼다 되찾아도(모듈 리로드) 프리팹의 판이 남는다 — 판을 잃으면 옛 내용이 바깥 변경을 덮는다 */
SW_TEST_CASE( EditorInspectorCommandsPrefabTest, VersionSurvivesUndoAndClipboardReload )
{
    const sw::test::EditorScratchDomain domain;
    const Util::PrefabFile              prefab{ domain, "reload.prefab.xml" };
    prefab.writeOutside( Util::kFirstText );
    sw::test::EditorTestWorkspace::runWithPreviewSelection( "ApplyReloadPreview", [&prefab]( sw::GameObjectManager& manager, sw::editor::EditorSelectionSubsystem&, sw::CommandStack& stack )
    {
        sw::GameObject* const pCrate = prefab.spawn( manager );
        SW_REQUIRE_NOT_NULL( pCrate );
        const uint64 firstHash = sw::editor::EditorWorkspaceSubsystem::findPrefabSourceHash( *pCrate );
        prefab.writeOutside( Util::kOutsideText );
        SW_REQUIRE_TRUE( sw::editor::EditorInspectorCommands::revertToPrefab( pCrate, prefab._id ) );
        const uint64 outsideHash = sw::editor::EditorWorkspaceSubsystem::findPrefabSourceHash( *pCrate );
        SW_REQUIRE_TRUE( firstHash != 0 && outsideHash != 0 && firstHash != outsideHash );

        sw::Archive written;
        stack.save( written );
        sw::Archive      readBack{ written.getData(), written.getSize() };
        sw::CommandStack reloadedStack{ sw::test::EditorTestWorkspace::makeUndoLimit() };
        SW_REQUIRE_TRUE( reloadedStack.load( readBack ) );
        SW_REQUIRE_TRUE( reloadedStack.undo() );
        SW_EXPECT_EQUAL( firstHash, sw::editor::EditorWorkspaceSubsystem::findPrefabSourceHash( *pCrate ) );
        SW_REQUIRE_TRUE( reloadedStack.redo() );
        SW_EXPECT_EQUAL( outsideHash, sw::editor::EditorWorkspaceSubsystem::findPrefabSourceHash( *pCrate ) );

        sw::test::FakeModuleStateTable store;
        sw::SubsystemCollection        scope;
        SW_REQUIRE_TRUE( scope.registerBorrowed<sw::IModuleStateTable>( &store ) );
        const sw::editor::ScopedEditorScope         scopedEditor( scope );
        sw::editor::ObjectClipboardSubsystem::Entry entry;
        entry._name             = sw::hashed_string( "Crate" );
        entry._savedID          = 7;
        entry._stateBytes       = { 0, 1, 255 };
        entry._prefabPath       = prefab._id;
        entry._prefabSourceHash = outsideHash;
        entry._bRoot            = true;
        sw::vector<sw::editor::ObjectClipboardSubsystem::Entry> listCopied;
        listCopied.push_back( entry );
        sw::editor::ObjectClipboardSubsystem before;
        before.setEntries( std::move( listCopied ) );
        before.shutdownSubsystem();
        sw::editor::ObjectClipboardSubsystem after;
        SW_REQUIRE_TRUE( after.initializeSubsystem() == sw::SubsystemInitResult::Succeeded );
        SW_REQUIRE_EQUAL( size_t{ 1 }, after.getEntries().size() );
        const sw::editor::ObjectClipboardSubsystem::Entry& restored = after.getEntries().front();
        SW_EXPECT_EQUAL( outsideHash, restored._prefabSourceHash );
        SW_EXPECT_TRUE( restored._name == entry._name );
        SW_EXPECT_EQUAL( entry._savedID, restored._savedID );
        SW_EXPECT_TRUE( restored._stateBytes == entry._stateBytes );
        SW_EXPECT_EQUAL( entry._prefabPath, restored._prefabPath );
        SW_EXPECT_TRUE( restored._bRoot );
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
