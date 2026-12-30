// EditorDocumentPanelRestoreTest — 저장하지 않은 편집이 창을 거쳐 살아남는 두 길입니다: 자동 저장 사본의 복원과, 연 에셋을 옮긴 뒤의 다시 읽기(nogpu).
// 복원 청은 복구 창과 같은 자리(`EditorAutosaveSubsystem::requestDocumentRestore`)에, 옮김은 콘텐츠 브라우저와 같은 알림(`EditorAssetPathSubsystem::notifyAssetsMoved`)으로 넣는다.
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Commands/Asset/EditorDocumentAutosaveWriteJob.h"
#include "Editor/Base/Commands/Scene/EditorAutosaveSubsystem.h"
#include "Editor/Base/Workspace/Asset/EditorAssetPathSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Shell/GUI/Panel/EditorDocumentPanel.h"
#include "Editor/Shell/GUI/Panel/EditorStateDocumentPanel.h"

#include "Engine/Rendering/Visual/2D/Sprite/SpriteClipAsset.h"

#include "Framework/TestCaseRegistration.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestEditorDocumentPanelRestore )

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr const utf8* kPath      = "raw/common/textures/restore_probe.png";
    constexpr const utf8* kMovedPath = "raw/common/textures/moved/restore_probe.png";

    /** @brief 포커스로 열리고 디스크 글(`_diskText`)을 읽는 시험용 에셋 문서입니다. */
    class AssetTestPanel final : public EditorDocumentPanel
    {
    public:
        string _diskText{ "disk" };
        string _savedPath;
        string _savedText;
        uint32 _loadCount{ 0 };
        uint8  _bRejectApply : 1;

        AssetTestPanel()
            : EditorDocumentPanel{ EditorAssetType{ SpriteClipAsset::kAssetType }, EditorDocumentLoadPolicy::OnFocus }
            , _bRejectApply{ SW_FALSE }
        {
        }

        using EditorDocumentPanel::ensureDocumentLoaded;
        using EditorDocumentPanel::getDocumentCommandStack;
        using EditorDocumentPanel::getLoadedAssetPath;
        using EditorDocumentPanel::getRecentDocumentPaths;

        /** @brief 창의 그리기 앞부분입니다(포커스 받기 → 읽기). */
        void update()
        {
            updateFocusedDocument();
            ensureDocumentLoaded();
        }
        void edit( string_view text )
        {
            _text = string{ text };
            getDocumentEditRecorder().notifyEdited( "Probe Edit" );
        }
        const string& getText() const { return _text; }

    protected:
        void               drawDocumentContent() override {}
        /** @brief 저장이 쓸 자리와 글만 적고 집니다 — 파일이 없는 시험 경로를 저장하면 핫 리로드가 그 파일을 읽으려 든다. */
        [[nodiscard]] bool saveDocument( AssetWriter& /*writer*/ ) override
        {
            _savedPath = getSaveAssetPath();
            _savedText = _text;
            return false;
        }
        string             captureDocumentText() const override { return _text; }
        [[nodiscard]] bool applyDocumentText( string_view text ) override
        {
            if ( _bRejectApply == SW_TRUE )
                return false;
            _text = string{ text };
            return true;
        }

    private:
        ReadResult loadDocument( string_view /*path*/ ) override
        {
            ++_loadCount;
            _text = _diskText;
            return ReadResult::Read;
        }

    private:
        string _text;
    };

    /** @brief 파일 하나를 고치는 시험용 상태 문서입니다. */
    class StateRestoreTestPanel final : public EditorStateDocumentPanel
    {
    public:
        explicit StateRestoreTestPanel( const DiskPath& file )
            : _file{ file }
            , _text{ "live" }
            , _bRejectApply{ SW_FALSE }
        {
        }

        const utf8*   getPanelTitle() const override { return "State Restore Probe"; }
        void          setRejectApply( bool bReject ) { _bRejectApply = bReject ? SW_TRUE : SW_FALSE; }
        const string& getText() const { return _text; }
        void          collectFilesToSave( vector<DiskPath>& outListPath ) const override { outListPath.push_back( _file ); }

    protected:
        void                           drawContent() override {}
        [[nodiscard]] bool             saveDocument( AssetWriter& writer ) override { return writer.writeText( _file, _text ) == AssetWriteResult::Written; }
        void                           revertDocument() override {}
        [[nodiscard]] expected<string> makeFileText( const DiskPath& /*absolutePath*/ ) const override { return _text; }
        [[nodiscard]] bool             prepareFileRestore( const DiskPath& absolutePath ) override { return absolutePath == _file; }
        [[nodiscard]] bool             applyFileText( const DiskPath& /*absolutePath*/, const string& text ) override
        {
            if ( _bRejectApply == SW_TRUE )
                return false;
            _text = text;
            return true;
        }

    private:
        DiskPath _file;
        string   _text;
        uint8    _bRejectApply : 1;
    };

    /** @brief 에셋 포커스와 남은 복원 청을 테스트 앞 상태로 돌려놓습니다. */
    class ScopedFocusAndRestore final
    {
    public:
        ScopedFocusAndRestore()
            : _assetPath{ editor::EditorSubsystem::getSubsystem<EditorAssetPathSubsystem>() }
            , _autosave{ editor::EditorSubsystem::getSubsystem<EditorAutosaveSubsystem>() }
            , _focusBefore{ _assetPath.getFocusedAssetPath() }
        {
        }
        ~ScopedFocusAndRestore()
        {
            _assetPath.setFocusedAssetPath( _focusBefore.c_str() );
            _autosave.cancelPendingDocumentRestore();
        }
        ScopedFocusAndRestore( const ScopedFocusAndRestore& )            = delete;
        ScopedFocusAndRestore& operator=( const ScopedFocusAndRestore& ) = delete;

        EditorAssetPathSubsystem& getAssetPath() const { return _assetPath; }
        EditorAutosaveSubsystem&  getAutosave() const { return _autosave; }
        bool                      hasPendingRestore() const
        {
            string_view path;
            string_view text;
            return _autosave.peekPendingDocumentRestore( path, text );
        }

    private:
        EditorAssetPathSubsystem& _assetPath;
        EditorAutosaveSubsystem&  _autosave;
        string                    _focusBefore;
    };

    EditorAssetMoveEvent makeMove( const utf8* pOldPath, const utf8* pNewPath )
    {
        EditorAssetMoveEvent event;
        event._listMove = {
            EditorAssetMoveEvent::IDMove{pOldPath, pNewPath}
        };
        return event;
    }
} // namespace

/** @brief [EditorDocumentPanelRestoreTest] 열려 있지 않은 문서의 복원 청은 읽은 직후 적용된다 — 사본 글이 보이고 미저장이며 청이 비고, 다른 문서의 청은 건드리지 않는다 */
SW_TEST_CASE( EditorDocumentPanelRestoreTest, ACopyIsAppliedRightAfterTheRead )
{
    const ScopedFocusAndRestore scope;
    AssetTestPanel              panel;
    scope.getAssetPath().setFocusedAssetPath( kPath );
    scope.getAutosave().requestDocumentRestore( kMovedPath, "other" );
    panel.update();
    SW_REQUIRE_TRUE( panel.getLoadedAssetPath() == kPath );
    SW_EXPECT_EQUAL( panel.getText(), string( "disk" ) );
    SW_EXPECT_FALSE( panel.isDocumentDirty() );
    SW_EXPECT_TRUE( scope.hasPendingRestore() );

    AssetTestPanel restored;
    scope.getAutosave().requestDocumentRestore( kPath, "copy" );
    restored.update();
    SW_EXPECT_EQUAL( restored.getText(), string( "copy" ) );
    SW_EXPECT_TRUE( restored.isDocumentDirty() ); // 원본은 저장할 때만 바뀐다
    SW_EXPECT_EQUAL( size_t{ 0 }, restored.getDocumentCommandStack().getCommandCount() );
    SW_EXPECT_FALSE( scope.hasPendingRestore() );
}

/** @brief [EditorDocumentPanelRestoreTest] 이미 열린 문서의 복원은 되돌릴 수 있는 편집 한 단계다. 적용하지 못하면 문서 · 기록이 그대로다 */
SW_TEST_CASE( EditorDocumentPanelRestoreTest, ACopyOfTheOpenDocumentIsOneUndoStep )
{
    const ScopedFocusAndRestore scope;
    AssetTestPanel              panel;
    scope.getAssetPath().setFocusedAssetPath( kPath );
    panel.update();
    SW_REQUIRE_TRUE( panel.getLoadedAssetPath() == kPath );

    scope.getAutosave().requestDocumentRestore( kPath, "copy" );
    panel.update();
    SW_EXPECT_EQUAL( uint32{ 1 }, panel._loadCount ); // 다시 읽지 않는다
    SW_EXPECT_EQUAL( panel.getText(), string( "copy" ) );
    SW_EXPECT_TRUE( panel.isDocumentDirty() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, panel.getDocumentCommandStack().getCommandCount() );
    SW_EXPECT_TRUE( panel.getDocumentCommandStack().undo() );
    SW_EXPECT_EQUAL( panel.getText(), string( "disk" ) );
    SW_EXPECT_FALSE( panel.isDocumentDirty() );

    panel._bRejectApply = SW_TRUE;
    scope.getAutosave().requestDocumentRestore( kPath, "unreadable" );
    SW_EXPECT_LOG( "EditorDocumentPanel.AutosaveCopyNotApplied" );
    panel.update();
    SW_EXPECT_EQUAL( panel.getText(), string( "disk" ) );
    SW_EXPECT_FALSE( panel.isDocumentDirty() );
}

/** @brief [EditorDocumentPanelRestoreTest] 상태 문서는 자기 파일의 사본만 미저장 편집으로 적용한다. 적용하지 못하면 청만 거두고 상태는 그대로다 */
SW_TEST_CASE( EditorDocumentPanelRestoreTest, AStateDocumentAppliesTheCopyOfItsOwnFile )
{
    const ScopedFocusAndRestore     scope;
    const test::ScopedScratchDomain domain;
    const AbsolutePath              file  = domain.makeDiskPath( "state.txt" );
    const AbsolutePath              other = domain.makeDiskPath( "other.txt" );
    StateRestoreTestPanel           panel{ file };

    scope.getAutosave().requestDocumentRestore( EditorDocumentAutosaveEntry::makeFileID( other.str() ), "copy" );
    panel.flushDocumentInteraction();
    SW_EXPECT_EQUAL( panel.getText(), string( "live" ) );
    SW_EXPECT_FALSE( panel.isDocumentDirty() );
    SW_EXPECT_TRUE( scope.hasPendingRestore() );

    scope.getAutosave().requestDocumentRestore( EditorDocumentAutosaveEntry::makeFileID( file.str() ), "copy" );
    panel.setRejectApply( true );
    SW_EXPECT_LOG( "EditorStateDocumentPanel.CopyNotApplied" );
    panel.flushDocumentInteraction();
    SW_EXPECT_EQUAL( panel.getText(), string( "live" ) );
    SW_EXPECT_FALSE( panel.isDocumentDirty() );
    SW_EXPECT_FALSE( scope.hasPendingRestore() );

    panel.setRejectApply( false );
    scope.getAutosave().requestDocumentRestore( EditorDocumentAutosaveEntry::makeFileID( file.str() ), "copy" );
    panel.flushDocumentInteraction();
    SW_EXPECT_EQUAL( panel.getText(), string( "copy" ) );
    SW_EXPECT_TRUE( panel.isDocumentDirty() );
    SW_EXPECT_FALSE( scope.hasPendingRestore() );
}

/** @brief [EditorDocumentPanelRestoreTest] 미저장 문서를 옮기면 새 경로에서 다시 읽은 뒤에도 편집한 글 · 미저장 · 되돌리기 기록 · 최근 목록이 이어진다 */
SW_TEST_CASE( EditorDocumentPanelRestoreTest, UnsavedEditsSurviveAnAssetMove )
{
    const ScopedFocusAndRestore scope;
    AssetTestPanel              panel;
    scope.getAssetPath().setFocusedAssetPath( kPath );
    panel.update();
    panel.edit( "edited" );
    SW_REQUIRE_TRUE( panel.isDocumentDirty() );

    scope.getAssetPath().notifyAssetsMoved( makeMove( kPath, kMovedPath ) );
    SW_EXPECT_TRUE( panel.getLoadedAssetPath() == kMovedPath );
    panel.update();
    SW_EXPECT_EQUAL( uint32{ 2 }, panel._loadCount ); // 모델이 든 경로를 새 자리로 맞춘다
    SW_EXPECT_EQUAL( panel.getText(), string( "edited" ) );
    SW_EXPECT_TRUE( panel.isDocumentDirty() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, panel.getRecentDocumentPaths().size() );
    SW_EXPECT_TRUE( panel.getRecentDocumentPaths().front() == kMovedPath );
    SW_REQUIRE_EQUAL( size_t{ 1 }, panel.getDocumentCommandStack().getCommandCount() );
    SW_EXPECT_TRUE( panel.getDocumentCommandStack().undo() );
    SW_EXPECT_EQUAL( panel.getText(), string( "disk" ) );
}

/** @brief [EditorDocumentPanelRestoreTest] 옮긴 뒤 그리기 전에 저장해도 새 경로에서 먼저 읽고 편집한 글을 저장한다 */
SW_TEST_CASE( EditorDocumentPanelRestoreTest, SavingAMovedDocumentReadsTheNewPathFirst )
{
    const ScopedFocusAndRestore scope;
    AssetTestPanel              panel;
    scope.getAssetPath().setFocusedAssetPath( kPath );
    panel.update();
    panel.edit( "edited" );
    scope.getAssetPath().notifyAssetsMoved( makeMove( kPath, kMovedPath ) );

    (void)panel.saveDocumentAndClearDirty(); // 시험 패널의 저장은 늘 진다
    SW_EXPECT_EQUAL( uint32{ 2 }, panel._loadCount );
    SW_EXPECT_EQUAL( panel._savedPath, string( kMovedPath ) );
    SW_EXPECT_EQUAL( panel._savedText, string( "edited" ) );
    SW_EXPECT_TRUE( panel.isDocumentDirty() ); // 진 저장은 편집을 지우지 않는다
}

/**
 * @brief [EditorDocumentPanelRestoreTest] 옮기며 글을 고친 참조 문서는 깨끗하면 다시 읽고, 상관없는 문서는 다시 읽지 않는다
 * @details 결함(감사 P0-4): 디스크에서 글을 고친 깨끗한 참조 문서가 옛 id 를 든 채 남아 다음 저장이 고친 참조를 덮었다.
 */
SW_TEST_CASE( EditorDocumentPanelRestoreTest, ACleanRewrittenReferrerIsReadAgain )
{
    const ScopedFocusAndRestore scope;
    AssetTestPanel              panel;
    scope.getAssetPath().setFocusedAssetPath( kPath );
    panel.update();

    EditorAssetMoveEvent event = makeMove( "raw/common/textures/rock.png", "raw/common/textures/stone.png" );
    scope.getAssetPath().notifyAssetsMoved( event );
    panel.update();
    SW_EXPECT_EQUAL( uint32{ 1 }, panel._loadCount );

    event._listRewrittenID = { kPath };
    panel._diskText        = "rewritten";
    scope.getAssetPath().notifyAssetsMoved( event );
    panel.update();
    SW_EXPECT_EQUAL( uint32{ 2 }, panel._loadCount );
    SW_EXPECT_EQUAL( panel.getText(), string( "rewritten" ) );
    SW_EXPECT_FALSE( panel.isDocumentDirty() );
    SW_EXPECT_TRUE( panel.getLoadedAssetPath() == kPath );

    // 함께 옮긴 참조 문서: 새 id 로 바꾼 뒤 그 id 로 찾는다
    EditorAssetMoveEvent movedReferrer = makeMove( kPath, kMovedPath );
    movedReferrer._listRewrittenID     = { kMovedPath };
    panel._diskText                    = "rewritten twice";
    scope.getAssetPath().notifyAssetsMoved( movedReferrer );
    panel.update();
    SW_EXPECT_EQUAL( panel.getText(), string( "rewritten twice" ) );
    SW_EXPECT_FALSE( panel.isDocumentDirty() );
    SW_EXPECT_TRUE( panel.getLoadedAssetPath() == kMovedPath );
}

SW_TEST_FILE_END()
