// EditorDocumentAutosaveTest — 문서 패널 자동 저장 사본의 디스크 규칙(감사 E-1): 쓴 사본은 복구 후보로 읽히고 글이 같으며, 정상 저장(remove)하면 사라지고,
// 다른 프로젝트 · 사본 뒤에 바뀐 원본은 거절 이유가 붙는다. 스크래치 폴더만 쓴다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/File/ProcessRoots.h"

#include "Editor/Base/Commands/Asset/EditorDocumentAutosaveWriteJob.h"
#include "Editor/Base/Commands/Scene/EditorAutosaveSubsystem.h"

#include "Engine/Data/Content/AssetIndex.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/AssetIndexTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"

SW_TEST_FILE_BEGIN( TestEditorDocumentAutosave )

namespace
{
    struct EditorDocumentAutosaveTestInternal
    {
        static constexpr uint64 kSourceHash = 0x1234u;

        static sw::expected<uint64> computeKeptSourceHash( const sw::editor::EditorDocumentAutosaveEntry& /*entry*/ ) { return kSourceHash; }
        static sw::expected<uint64> computeEditedSourceHash( const sw::editor::EditorDocumentAutosaveEntry& /*entry*/ ) { return kSourceHash + 1u; }
        static sw::expected<uint64> computeNewSourceHash( const sw::editor::EditorDocumentAutosaveEntry& /*entry*/ ) { return uint64{ 0 }; }
        static sw::expected<uint64> computeUnreadableSourceHash( const sw::editor::EditorDocumentAutosaveEntry& /*entry*/ )
        {
            return sw::unexpected( sw::Error{ sw::Error::Type::AccessDenied, "refused by the test" } );
        }

        static sw::editor::EditorDocumentAutosaveEntry makeEntry( sw::string_view projectRoot )
        {
            sw::editor::EditorDocumentAutosaveEntry entry{};
            entry._documentPath      = "game/materials/hub/probe.material";
            entry._text              = "<Material roughness=\"0.7\"/>";
            entry._projectRoot       = sw::string{ projectRoot };
            entry._sourceContentHash = kSourceHash;
            return entry;
        }
    };
} // namespace

/** @brief [EditorDocumentAutosaveTest] 쓴 사본은 복구 후보로 읽히고 그 글이 같다. 문서를 정상 저장하면(remove) 후보가 사라진다 */
SW_TEST_CASE( EditorDocumentAutosaveTest, WrittenCopyIsRecoverableUntilSaved )
{
    using Internal                                   = EditorDocumentAutosaveTestInternal;
    const sw::AbsolutePath             sessionFolder = sw::test::TestRunner::makeScratchPath( "DocumentAutosave" );
    const sw::AbsolutePath             projectRoot   = sw::test::TestRunner::makeScratchPath( "Project" );
    const sw::editor::EditorDocumentAutosaveEntry entry         = Internal::makeEntry( projectRoot.str() );
    const sw::vector<sw::AbsolutePath> listSession{ sessionFolder };
    SW_REQUIRE_TRUE( entry.write( sessionFolder ) );

    sw::vector<sw::editor::EditorDocumentAutosaveEntry> listEntry;
    sw::editor::EditorDocumentAutosaveEntry::scan( listSession, projectRoot.str(), &Internal::computeKeptSourceHash, listEntry );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEntry.size() );
    SW_EXPECT_TRUE( listEntry[0]._documentPath == entry._documentPath );
    SW_EXPECT_TRUE( listEntry[0]._refusal.empty() );
    sw::string text;
    SW_REQUIRE_TRUE( listEntry[0].readText( text ) );
    SW_EXPECT_TRUE( text == entry._text );

    sw::editor::EditorDocumentAutosaveEntry::remove( sessionFolder, entry._documentPath );
    sw::editor::EditorDocumentAutosaveEntry::scan( listSession, projectRoot.str(), &Internal::computeKeptSourceHash, listEntry );
    SW_EXPECT_EQUAL( size_t{ 0 }, listEntry.size() ); // 저장한 원본이 사본보다 새것이다 — 다음 기동이 묻지 않는다
}

/** @brief [EditorDocumentAutosaveTest] 다른 프로젝트의 사본 · 사본 뒤에 바뀐 원본에는 거절 이유가 붙는다(남의 일을 덮지 않는다) */
SW_TEST_CASE( EditorDocumentAutosaveTest, ForeignProjectAndChangedSourceAreRefused )
{
    using Internal                                   = EditorDocumentAutosaveTestInternal;
    const sw::AbsolutePath             sessionFolder = sw::test::TestRunner::makeScratchPath( "DocumentAutosave" );
    const sw::AbsolutePath             projectRoot   = sw::test::TestRunner::makeScratchPath( "Project" );
    const sw::vector<sw::AbsolutePath> listSession{ sessionFolder };
    SW_REQUIRE_TRUE( Internal::makeEntry( projectRoot.str() ).write( sessionFolder ) );

    sw::vector<sw::editor::EditorDocumentAutosaveEntry> listEntry;
    sw::editor::EditorDocumentAutosaveEntry::scan( listSession, projectRoot.str(), &Internal::computeEditedSourceHash, listEntry );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEntry.size() );
    SW_EXPECT_FALSE( listEntry[0]._refusal.empty() );

    sw::editor::EditorDocumentAutosaveEntry::scan( listSession, sw::test::TestRunner::makeScratchPath( "OtherProject" ).str(), &Internal::computeKeptSourceHash, listEntry );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEntry.size() );
    SW_EXPECT_FALSE( listEntry[0]._refusal.empty() );
}

/** @brief [EditorDocumentAutosaveTest] 새 문서(기록 해시 0)의 사본도 읽지 못한 원본에는 거절 이유가 붙는다 — 읽기 실패를 0(없음)으로 접으면 그 사본이 원본을 덮는다 */
SW_TEST_CASE( EditorDocumentAutosaveTest, UnreadableSourceIsRefused )
{
    using Internal                                   = EditorDocumentAutosaveTestInternal;
    const sw::AbsolutePath             sessionFolder = sw::test::TestRunner::makeScratchPath( "DocumentAutosave" );
    const sw::AbsolutePath             projectRoot   = sw::test::TestRunner::makeScratchPath( "Project" );
    const sw::vector<sw::AbsolutePath> listSession{ sessionFolder };
    sw::editor::EditorDocumentAutosaveEntry entry = Internal::makeEntry( projectRoot.str() );
    entry._sourceContentHash                 = 0;
    SW_REQUIRE_TRUE( entry.write( sessionFolder ) );

    sw::vector<sw::editor::EditorDocumentAutosaveEntry> listEntry;
    sw::editor::EditorDocumentAutosaveEntry::scan( listSession, projectRoot.str(), &Internal::computeNewSourceHash, listEntry );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEntry.size() );
    SW_EXPECT_TRUE( listEntry[0]._refusal.empty() ); // 원본이 아직 없다 — 복원할 수 있다

    sw::editor::EditorDocumentAutosaveEntry::scan( listSession, projectRoot.str(), &Internal::computeUnreadableSourceHash, listEntry );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEntry.size() );
    SW_EXPECT_FALSE( listEntry[0]._refusal.empty() );
}

/** @brief [EditorDocumentAutosaveTest] 상태 문서의 사본은 패널 id 를 싣고, 파일 id 는 프로젝트 기준 경로로 적혀 같은 파일로 풀린다(절대 경로를 사본 이름에 쓰지 않는다) */
SW_TEST_CASE( EditorDocumentAutosaveTest, StateDocumentCopyKeepsItsPanel )
{
    using Internal                                   = EditorDocumentAutosaveTestInternal;
    const sw::AbsolutePath             sessionFolder = sw::test::TestRunner::makeScratchPath( "DocumentAutosave" );
    const sw::AbsolutePath             projectRoot   = sw::test::TestRunner::makeScratchPath( "Project" );
    const sw::vector<sw::AbsolutePath> listSession{ sessionFolder };
    const sw::AbsolutePath             configPath = sw::ProcessRoots::get()._project.join( "Config/Engine/Probe.json" );
    sw::editor::EditorDocumentAutosaveEntry entry      = Internal::makeEntry( projectRoot.str() );
    entry._documentPath                           = sw::editor::EditorDocumentAutosaveEntry::makeFileID( configPath.str() );
    entry._panelID                                = "projectsettings";
    SW_EXPECT_EQUAL( sw::string( "Config/Engine/Probe.json" ), entry._documentPath );
    const sw::optional<sw::AbsolutePath> resolved = sw::editor::EditorDocumentAutosaveEntry::resolveFileID( entry._documentPath );
    SW_REQUIRE_TRUE( resolved.has_value() );
    SW_EXPECT_TRUE( sw::PathUtil::isSameDiskPath( resolved->str(), configPath.str() ) );
    SW_REQUIRE_TRUE( entry.write( sessionFolder ) );

    sw::vector<sw::editor::EditorDocumentAutosaveEntry> listEntry;
    sw::editor::EditorDocumentAutosaveEntry::scan( listSession, projectRoot.str(), &Internal::computeKeptSourceHash, listEntry );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listEntry.size() );
    SW_EXPECT_EQUAL( sw::string( "projectsettings" ), listEntry[0]._panelID );
    SW_EXPECT_EQUAL( entry._documentPath, listEntry[0]._documentPath );
}

/** @brief [EditorDocumentAutosaveTest] 문서를 옮긴 뒤에도 사본은 그 문서의 것이다 — 경로로 적으면 옛 자리에 새로 생긴 문서가 남의 사본을 이어받는다 */
SW_TEST_CASE( EditorDocumentAutosaveTest, CopyFollowsTheMovedDocument )
{
    using Internal                                   = EditorDocumentAutosaveTestInternal;
    const sw::AbsolutePath             sessionFolder = sw::test::TestRunner::makeScratchPath( "DocumentAutosave" );
    const sw::AbsolutePath             projectRoot   = sw::test::TestRunner::makeScratchPath( "Project" );
    const sw::vector<sw::AbsolutePath> listSession{ sessionFolder };
    const sw::editor::EditorDocumentAutosaveEntry entry   = Internal::makeEntry( projectRoot.str() );
    const sw::string                   newPath = "game/materials/hub/moved/probe.material";
    sw::vector<sw::AssetIndexLayer>    listLayer;
    listLayer.push_back( sw::AssetIndexLayer{ "test", { sw::AssetIndexEntry{ sw::AssetGUID::create(), entry._documentPath } } } );
    const sw::test::ScopedAssetIndex scope{ std::move( *sw::AssetIndex::merge( listLayer ) ) };
    SW_EXPECT_TRUE( entry.write( sessionFolder ) );
    SW_EXPECT_TRUE( sw::AssetIndex::move( entry._documentPath, newPath ) );

    sw::vector<sw::editor::EditorDocumentAutosaveEntry> listEntry;
    sw::editor::EditorDocumentAutosaveEntry::scan( listSession, projectRoot.str(), &Internal::computeKeptSourceHash, listEntry );
    SW_EXPECT_EQUAL( size_t{ 1 }, listEntry.size() );
    for ( const sw::editor::EditorDocumentAutosaveEntry& recovered : listEntry )
    {
        SW_EXPECT_TRUE( recovered._documentPath == newPath );
        SW_EXPECT_TRUE( recovered._refusal.empty() );
        SW_EXPECT_TRUE( recovered.isCopyOf( newPath ) );
        SW_EXPECT_FALSE( recovered.isCopyOf( entry._documentPath ) );
    }

    // 지운 문서(색인에 없다)의 사본은 다른 문서에 얹지 않는다.
    (void)sw::AssetIndexTestAccess::install( sw::AssetIndex{} );
    sw::editor::EditorDocumentAutosaveEntry::scan( listSession, projectRoot.str(), &Internal::computeKeptSourceHash, listEntry );
    SW_EXPECT_EQUAL( size_t{ 1 }, listEntry.size() );
    if ( listEntry.empty() == false )
        SW_EXPECT_FALSE( listEntry[0]._refusal.empty() );
}

/** @brief [EditorDocumentAutosaveTest] 메타 글은 쓴 칸을 그대로 읽는다. 기록 해시가 있는데 원본 해시가 0 이면(사라진 원본) 거절하고, 같은 해시면 복원할 수 있다 */
SW_TEST_CASE( EditorDocumentAutosaveTest, MetaRoundTripsAndGoneSourceIsRefused )
{
    const sw::editor::EditorAutosaveMeta meta{ "guid:probe", "projectsettings", "Project", EditorDocumentAutosaveTestInternal::kSourceHash, 7 };
    const sw::editor::EditorAutosaveMeta read = sw::editor::EditorAutosaveMeta::read( meta.makeText() );
    SW_EXPECT_EQUAL( meta._sourceReference, read._sourceReference );
    SW_EXPECT_EQUAL( meta._panelID, read._panelID );
    SW_EXPECT_EQUAL( meta._projectRoot, read._projectRoot );
    SW_EXPECT_EQUAL( meta._sourceContentHash, read._sourceContentHash );
    SW_EXPECT_EQUAL( meta._savedTicks, read._savedTicks );

    const sw::ComparableDiskPath projectKey = sw::PathUtil::makeComparableDiskPath( "Project" );
    SW_EXPECT_TRUE( read.findRefusal( projectKey, "scene", true, sw::expected<uint64>{ EditorDocumentAutosaveTestInternal::kSourceHash } ).empty() );
    SW_EXPECT_FALSE( read.findRefusal( projectKey, "scene", true, sw::expected<uint64>{ uint64{ 0 } } ).empty() );
    SW_EXPECT_FALSE( read.findRefusal( projectKey, "scene", false, sw::expected<uint64>{ EditorDocumentAutosaveTestInternal::kSourceHash } ).empty() );
}

SW_TEST_FILE_END()
