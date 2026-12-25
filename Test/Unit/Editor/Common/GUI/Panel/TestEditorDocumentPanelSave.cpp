// EditorDocumentPanelSaveTest — 문서 저장은 기반 하나를 지난다: 파생은 문(`AssetWriter`)에 쓰기만 하고 읽기 전용 · 밖에서 바뀜 · 저장 실패 · 되돌리기 기준 · 자동 저장 사본은 기반이 맞춘다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Commands/Asset/EditorDocumentAutosaveWriteJob.h"
#include "Editor/Common/GUI/Panel/EditorDocumentPanel.h"
#include "Editor/Common/GUI/Panel/EditorStateDocumentPanel.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Undo/CommandStack.h"
#include "Editor/Common/Workspace/Undo/DocumentEditRecorder.h"

#include "Framework/TestCaseRegistration.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestEditorDocumentPanelSave )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief 파일 하나가 문서인 시험용 패널입니다. 그리지 않고 편집 · 저장 · 되돌리기만 부른다. */
    class SaveProbePanel final : public EditorDocumentPanel
    {
    public:
        explicit SaveProbePanel( const DiskPath& file )
            : EditorDocumentPanel{ EditorAssetType{}, EditorDocumentLoadPolicy::OnFocus }
            , _file{ file }
            , _savedCount{ 0 }
            , _bFailsToWrite{ SW_FALSE }
        {
        }

        using EditorDocumentPanel::getDocumentCommandStack;
        using EditorDocumentPanel::validateSaveAsTarget;

        /** @brief 파일을 읽어 엽니다(`reloadDocument`). */
        void open() { EditorDocumentPanel::reloadDocument(); }
        void edit( string_view text )
        {
            _text = string{ text };
            getDocumentEditRecorder().notifyEdited( "Probe Edit" );
        }
        void          setFailsToWrite( bool bFails ) { _bFailsToWrite = bFails ? SW_TRUE : SW_FALSE; }
        /** @brief 다음 열기가 파일을 읽은 직후 다른 프로그램이 @p text 를 쓴 것으로 합니다. */
        void          setOutsideWriteAfterRead( string_view text ) { _outsideTextAfterRead = string{ text }; }
        uint32        getSavedCount() const { return _savedCount; }
        const string& getText() const { return _text; }
        void collectFilesToSave( vector<DiskPath>& outListPath ) const override { outListPath.push_back( _file ); }

    protected:
        void                drawDocumentContent() override {}
        [[nodiscard]] bool  saveDocument( AssetWriter& writer ) override
        {
            return writer.save( _file, [this]( const AbsolutePath& writable )
            { return _bFailsToWrite == SW_FALSE && FileUtil::writeFile( writable, _text ).has_value(); } ) == AssetWriteResult::Written;
        }
        void onDocumentSaved() override
        {
            ++_savedCount;
            EditorDocumentPanel::onDocumentSaved();
        }
        string captureDocumentText() const override { return _text; }
        bool   applyDocumentText( string_view text ) override
        {
            _text = string{ text };
            return true;
        }

    private:
        ToolAssetLoadResult loadDocument( string_view /*path*/ ) override
        {
            const bool bRead = FileUtil::readTextFile( _file, _text ).has_value();
            if ( _outsideTextAfterRead.empty() == false )
                SW_EXPECT_TRUE( FileUtil::writeFile( FileUtil::toDiskPath( _file.str() ), _outsideTextAfterRead ).has_value() );
            _outsideTextAfterRead.clear();
            return bRead ? ToolAssetLoadResult::Loaded : ToolAssetLoadResult::Malformed;
        }
        string getDefaultDocumentPath() const override { return string{ _file.str() }; }

    private:
        DiskPath _file;
        string   _text;
        string   _outsideTextAfterRead;
        uint32   _savedCount;
        uint8    _bFailsToWrite : 1;
    };

    /** @brief 파일 하나를 고치는 시험용 상태 문서입니다. */
    class StateProbePanel final : public EditorStateDocumentPanel
    {
    public:
        explicit StateProbePanel( const DiskPath& file )
            : _file{ file }
        {
        }

        const utf8* getPanelTitle() const override { return "State Probe"; }
        void        edit( string_view text )
        {
            _text = string{ text };
            markDocumentDirty();
        }
        void                           collectFilesToSave( vector<DiskPath>& outListPath ) const override { outListPath.push_back( _file ); }

    protected:
        void                           drawContent() override {}
        [[nodiscard]] bool             saveDocument( AssetWriter& writer ) override { return writer.writeText( _file, _text ) == AssetWriteResult::Written; }
        void                           revertDocument() override {}
        [[nodiscard]] expected<string> makeFileText( const DiskPath& /*absolutePath*/ ) const override { return _text; }
        [[nodiscard]] bool             isEditingFile( const DiskPath& absolutePath ) override { return absolutePath == _file; }
        [[nodiscard]] bool             applyFileText( const DiskPath& /*absolutePath*/, const string& text ) override
        {
            _text = text;
            return true;
        }

    private:
        DiskPath _file;
        string   _text;
    };

    string readText( const DiskPath& path )
    {
        string text;
        SW_EXPECT_TRUE( FileUtil::readTextFile( path, text ).has_value() );
        return text;
    }
} // namespace

/** @brief [EditorDocumentPanelSaveTest] 저장하면 파일에 쓰고 dirty 를 지우며 그 글이 되돌리기의 새 기준이다 — 앞 글로 되돌리면 다시 미저장이다 */
SW_TEST_CASE( EditorDocumentPanelSaveTest, SavedTextIsTheNewUndoBaseline )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              file = domain.makeDiskPath( "doc.txt" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( file, "a" ).has_value() );
    SaveProbePanel panel{ file };
    panel.open();
    panel.edit( "ab" );
    SW_REQUIRE_TRUE( panel.isDocumentDirty() );

    SW_EXPECT_TRUE( panel.saveDocumentAndClearDirty() );
    SW_EXPECT_FALSE( panel.isDocumentDirty() );
    SW_EXPECT_EQUAL( 1u, panel.getSavedCount() );
    SW_EXPECT_EQUAL( readText( file ), string( "ab" ) );
    SW_EXPECT_TRUE( panel.getDocumentCommandStack().isAtSavePoint() ); // 스택으로 미저장을 읽는 미리보기 창의 기준이다

    panel.getDocumentCommandStack().undo();
    SW_EXPECT_EQUAL( panel.getText(), string( "a" ) );
    SW_EXPECT_TRUE( panel.isDocumentDirty() ); // 디스크는 "ab" 다
    SW_EXPECT_FALSE( panel.getDocumentCommandStack().isAtSavePoint() );
    panel.getDocumentCommandStack().redo();
    SW_EXPECT_FALSE( panel.isDocumentDirty() );
    SW_EXPECT_TRUE( panel.getDocumentCommandStack().isAtSavePoint() );
    SW_EXPECT_TRUE( panel.saveDocumentAndClearDirty() ); // 우리가 쓴 내용은 밖에서 바뀐 것이 아니다
}

/** @brief [EditorDocumentPanelSaveTest] 쓰기가 지거나 읽기 전용이면 파일 · dirty · 저장 뒤 알림(자동 저장 사본 지우기 · 핫 리로드)이 그대로다 */
SW_TEST_CASE( EditorDocumentPanelSaveTest, AFailedSaveKeepsTheEditAndTheFile )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              file = domain.makeDiskPath( "doc.txt" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( file, "a" ).has_value() );
    SaveProbePanel panel{ file };
    panel.open();
    panel.edit( "ab" );

    panel.setFailsToWrite( true );
    SW_EXPECT_FALSE( panel.saveDocumentAndClearDirty() );
    SW_EXPECT_TRUE( panel.isDocumentDirty() );
    panel.setFailsToWrite( false );

    SW_REQUIRE_TRUE( FileUtil::setWritable( file, false ).has_value() );
    SW_EXPECT_LOG( "AssetWriter.ReadOnly" );
    SW_EXPECT_FALSE( panel.saveDocumentAndClearDirty() );
    SW_REQUIRE_TRUE( FileUtil::setWritable( file, true ).has_value() );
    SW_EXPECT_TRUE( panel.isDocumentDirty() );
    SW_EXPECT_EQUAL( 0u, panel.getSavedCount() );
    SW_EXPECT_EQUAL( readText( file ), string( "a" ) );

    SW_EXPECT_TRUE( panel.saveDocumentAndClearDirty() ); // 거절된 저장이 기준을 흐리지 않았다
    SW_EXPECT_EQUAL( readText( file ), string( "ab" ) );
}

/** @brief [EditorDocumentPanelSaveTest] 연 뒤 밖에서 바뀐 파일은 첫 저장이 덮지 않고 알린다. 다시 읽으면 그 내용이 기준이고, 알고 다시 저장하면 덮는다 */
SW_TEST_CASE( EditorDocumentPanelSaveTest, AFileChangedOutsideIsNotOverwrittenSilently )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              file = domain.makeDiskPath( "doc.txt" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( file, "a" ).has_value() );
    SaveProbePanel panel{ file };
    panel.open();
    panel.edit( "ab" );

    SW_REQUIRE_TRUE( FileUtil::writeFile( file, "outside" ).has_value() );
    SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
    SW_EXPECT_FALSE( panel.saveDocumentAndClearDirty() );
    SW_EXPECT_EQUAL( readText( file ), string( "outside" ) );
    SW_EXPECT_TRUE( panel.isDocumentDirty() );
    SW_EXPECT_TRUE( panel.saveDocumentAndClearDirty() );
    SW_EXPECT_EQUAL( readText( file ), string( "ab" ) );

    SW_REQUIRE_TRUE( FileUtil::writeFile( file, "outside again" ).has_value() );
    panel.open(); // 다시 읽었다
    panel.edit( "mine" );
    SW_EXPECT_TRUE( panel.saveDocumentAndClearDirty() );
    SW_EXPECT_EQUAL( readText( file ), string( "mine" ) );
}

/**
 * @brief [EditorDocumentPanelSaveTest] 여는 동안(읽은 직후) 바깥이 쓴 파일도 첫 저장이 덮지 않고 알린다
 * @details 결함: 기반이 읽은 뒤에 디스크 기준을 재어, 패널이 읽지 못한 새 내용이 기준이 되고 저장이 말없이 덮었다.
 */
SW_TEST_CASE( EditorDocumentPanelSaveTest, AnOutsideWriteWhileOpeningIsNotOverwrittenSilently )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              file = domain.makeDiskPath( "doc.txt" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( file, "a" ).has_value() );
    SaveProbePanel panel{ file };
    panel.setOutsideWriteAfterRead( "outside" );
    panel.open();
    SW_REQUIRE_TRUE( panel.getText() == "a" );
    panel.edit( "ab" );

    SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
    SW_EXPECT_FALSE( panel.saveDocumentAndClearDirty() );
    SW_EXPECT_EQUAL( readText( file ), string( "outside" ) );
    SW_EXPECT_TRUE( panel.saveDocumentAndClearDirty() ); // 알고 다시 저장한다
    SW_EXPECT_EQUAL( readText( file ), string( "ab" ) );
}

/** @brief [EditorDocumentPanelSaveTest] 다른 이름 저장은 새 파일만 만든다. 연 문서가 아닌 자리에 파일이 있으면 거절해 그 파일을 지키고, 빈 자리는 받는다 */
SW_TEST_CASE( EditorDocumentPanelSaveTest, SaveAsRefusesAnExistingFile )
{
    const test::ScopedScratchDomain domain;
    const AbsolutePath              file  = domain.makeDiskPath( "doc.txt" );
    const AbsolutePath              other = domain.makeDiskPath( "other.txt" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( other, "keep" ).has_value() );
    const SaveProbePanel panel{ file };

    SW_EXPECT_TRUE( panel.validateSaveAsTarget( file.str() ) ); // 아직 없는 자리다
    SW_EXPECT_LOG( "AssetWriter.TargetExists" );
    SW_EXPECT_FALSE( panel.validateSaveAsTarget( other.str() ) );
    SW_EXPECT_EQUAL( readText( other ), string( "keep" ) );
}

/** @brief [EditorDocumentPanelSaveTest] 상태 문서의 자동 저장 사본은 저장이 쓸 글 그대로이고, 저장해 깨끗해지면 낼 사본이 없다 */
SW_TEST_CASE( EditorDocumentPanelSaveTest, AStateDocumentCopiesTheTextItWouldSave )
{
    const test::ScopedScratchDomain     domain;
    const AbsolutePath                  file = domain.makeDiskPath( "state.txt" );
    StateProbePanel                     panel{ file };
    vector<EditorDocumentAutosaveEntry> listCopy;
    SW_EXPECT_TRUE( panel.takeAutosaveCopies( listCopy ) == DocumentAutosaveResult::Nothing );

    panel.edit( "state" );
    SW_EXPECT_TRUE( panel.takeAutosaveCopies( listCopy ) == DocumentAutosaveResult::Ready );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listCopy.size() );
    SW_EXPECT_EQUAL( listCopy[0]._text, string( "state" ) );

    SW_EXPECT_TRUE( panel.saveDocumentAndClearDirty() );
    SW_EXPECT_EQUAL( readText( file ), listCopy[0]._text );
    listCopy.clear();
    SW_EXPECT_TRUE( panel.takeAutosaveCopies( listCopy ) == DocumentAutosaveResult::Nothing );
    SW_EXPECT_TRUE( listCopy.empty() );
}

/**
 * @brief [EditorDocumentPanelSaveTest] 꺼낸 사본은 디스크에 썼다는 확정을 받기 전까지 다음 주기에 다시 나온다
 * @details 꺼낸 순간 해시를 확정하면 워커가 쓰기에 지거나 주기가 묶음에서 뺀 사본이 글이 다시 바뀔 때까지 나오지 않았다(크래시 뒤 편집이 사라진다).
 */
SW_TEST_CASE( EditorDocumentPanelSaveTest, AnUnconfirmedCopyIsTakenAgain )
{
    const test::ScopedScratchDomain     domain;
    StateProbePanel                     panel{ domain.makeDiskPath( "state.txt" ) };
    vector<EditorDocumentAutosaveEntry> listCopy;
    panel.edit( "state" );
    SW_REQUIRE_TRUE( panel.takeAutosaveCopies( listCopy ) == DocumentAutosaveResult::Ready );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listCopy.size() );
    SW_EXPECT_TRUE( listCopy[0]._textHash != 0 );

    vector<EditorDocumentAutosaveEntry> listRetry; // 쓰기가 졌다 — 확정이 오지 않았다
    SW_EXPECT_TRUE( panel.takeAutosaveCopies( listRetry ) == DocumentAutosaveResult::Ready );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listRetry.size() );
    SW_EXPECT_EQUAL( listCopy[0]._documentPath, listRetry[0]._documentPath );

    panel.confirmAutosaveCopy( listRetry[0]._documentPath, listRetry[0]._textHash );
    vector<EditorDocumentAutosaveEntry> listAfter;
    SW_EXPECT_TRUE( panel.takeAutosaveCopies( listAfter ) == DocumentAutosaveResult::Nothing );
    SW_EXPECT_TRUE( listAfter.empty() );

    panel.edit( "state 2" ); // 쓴 사본과 글이 다르다
    SW_EXPECT_TRUE( panel.takeAutosaveCopies( listAfter ) == DocumentAutosaveResult::Ready );
}

SW_TEST_FILE_END()
