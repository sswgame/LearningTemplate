// EditorDocumentTest — 창 없는 문서 하나의 판정입니다: 어떤 문서를 받아들이는지, 바꾸기를 취소하면 어디로 돌아가는지, 어떤 자동 저장 사본이 낡았는지(nogpu).
#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Editor/Base/Workspace/Asset/EditorAssetPathSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Base/Workspace/Undo/EditInteraction.h"
#include "Editor/Base/Workspace/Undo/EditSnapshotHistory.h"
#include "Editor/Base/Workspace/Undo/EditorDocument.h"

#include "Framework/TestCaseRegistration.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestEditorDocument )

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr const utf8* kPathA = "raw/common/textures/a.png";
    constexpr const utf8* kPathB = "raw/common/textures/b.png";

    /** @brief 글 한 줄을 든 문서 내용입니다. 이름이 `broken.png` 로 끝나는 문서는 읽지 못한다. */
    class TestDocumentContent final : public IEditorDocumentContent
    {
    public:
        string         _text;
        vector<string> _listRemovedCopy;
        mutable uint32 _captureCount{ 0 }; ///< 문서 전체를 글로 쓴 횟수

        const utf8* getTitle() const override { return "Document Probe"; }
        string      captureText() const override
        {
            ++_captureCount;
            return _text;
        }
        bool        applyText( string_view text ) override
        {
            _text = string{ text };
            return true;
        }
        ReadResult loadContent( string_view path ) override
        {
            if ( StringUtil::endsWith( path, "broken.png" ) )
                return ReadResult::Invalid;
            _text = string{ path };
            return ReadResult::Read;
        }
        string getDefaultPath() const override { return {}; }
        string getSavePath() const override { return {}; }
        bool   isUnsaved() const override { return false; }
        void   onAssetMoved( string_view /*oldPath*/, string_view /*newPath*/ ) override {}
        void   removeCopy( string_view path ) override { _listRemovedCopy.push_back( string{ path } ); }
        bool   takeRestoreText( string_view /*path*/, string& /*outText*/ ) override { return false; }
    };

    /** @brief 에셋 포커스를 테스트 앞 상태로 돌려놓습니다. */
    class ScopedFocus final
    {
    public:
        ScopedFocus()
            : _assetPath{ editor::EditorSubsystem::getSubsystem<EditorAssetPathSubsystem>() }
            , _focusBefore{ _assetPath.getFocusedAssetPath() }
        {
        }
        ~ScopedFocus() { _assetPath.setFocusedAssetPath( _focusBefore.c_str() ); }
        ScopedFocus( const ScopedFocus& )            = delete;
        ScopedFocus& operator=( const ScopedFocus& ) = delete;

        EditorAssetPathSubsystem& getAssetPath() const { return _assetPath; }

    private:
        EditorAssetPathSubsystem& _assetPath;
        string                    _focusBefore;
    };
} // namespace

/** @brief [EditorDocumentTest] 새 문서는 지금 문서와 다른 경로뿐이다. 받아들였지만 아직 읽지 않은 문서도 지금 문서로 친다 */
SW_TEST_CASE( EditorDocumentTest, NewPathIsAnotherDocumentOnly )
{
    TestDocumentContent content;
    EditorDocument   document{ UndoBufferLimit::makeDraft() };
    document.linkContent( content, false );
    SW_EXPECT_TRUE( document.hasNoPath() );
    SW_EXPECT_TRUE( document.isNewPath( kPathA ) );
    SW_EXPECT_FALSE( document.isNewPath( "" ) );

    document.acceptPath( kPathA );
    SW_EXPECT_FALSE( document.hasNoPath() );
    SW_EXPECT_FALSE( document.isNewPath( kPathA ) );
    SW_EXPECT_TRUE( document.getAssetPath().empty() ); // 읽기에 성공해야 바뀐다
    SW_REQUIRE_TRUE( document.read() );
    SW_EXPECT_EQUAL( document.getAssetPath(), string( kPathA ) );
    SW_EXPECT_FALSE( document.isNewPath( kPathA ) );
    SW_EXPECT_TRUE( document.isNewPath( kPathB ) );
}

/** @brief [EditorDocumentTest] 확인하는 동안 포커스가 바뀌어도 사용자가 답한 문서를 연다. 답이 없으면 포커스를 따르고, 둘 다 없으면 그대로다 */
SW_TEST_CASE( EditorDocumentTest, TheDocumentTheUserAnsweredForWinsOverTheFocus )
{
    TestDocumentContent content;
    EditorDocument   document{ UndoBufferLimit::makeDraft() };
    document.linkContent( content, false );
    document.requestSwitch( kPathA );
    SW_EXPECT_TRUE( document.isSwitchPending() );
    document.acceptPath( kPathB );
    SW_EXPECT_FALSE( document.isSwitchPending() );
    SW_REQUIRE_TRUE( document.read() );
    SW_EXPECT_EQUAL( document.getAssetPath(), string( kPathA ) );

    document.acceptPath( "" );
    SW_EXPECT_TRUE( document.isRead() ); // 받아들인 것이 없어 다시 읽지 않는다
    document.acceptPath( kPathB );
    SW_REQUIRE_TRUE( document.read() );
    SW_EXPECT_EQUAL( document.getAssetPath(), string( kPathB ) );
}

/**
 * @brief [EditorDocumentTest] 바꾸기를 취소하면 포커스가 열린 문서로 돌아가고, 열린 문서가 없으면 빈다
 * @details 결함: 저장 안 한 새 문서(열린 경로 없음)에서 취소하면 포커스가 그대로 남아, 다음 그리기가 같은 확인 창을 또 띄웠다.
 */
SW_TEST_CASE( EditorDocumentTest, CancelGoesBackToTheOpenDocument )
{
    const ScopedFocus         scope;
    EditorAssetPathSubsystem& assetPath = scope.getAssetPath();
    TestDocumentContent          content;
    EditorDocument            document{ UndoBufferLimit::makeDraft() };
    document.linkContent( content, false );

    assetPath.setFocusedAssetPath( kPathB );
    document.requestSwitch( assetPath.getFocusedAssetPath() );
    document.cancelSwitch();
    document.restoreFocus();
    SW_EXPECT_FALSE( document.isSwitchPending() );
    SW_EXPECT_TRUE( assetPath.getFocusedAssetPath().empty() );
    SW_EXPECT_FALSE( document.isNewPath( assetPath.getFocusedAssetPath() ) );

    document.acceptPath( kPathA );
    SW_REQUIRE_TRUE( document.read() );
    assetPath.setFocusedAssetPath( kPathB );
    document.requestSwitch( assetPath.getFocusedAssetPath() );
    document.cancelSwitch();
    document.restoreFocus();
    SW_EXPECT_EQUAL( string( kPathA ), assetPath.getFocusedAssetPath() );
    SW_EXPECT_FALSE( document.isNewPath( assetPath.getFocusedAssetPath() ) );
}

/**
 * @brief [EditorDocumentTest] 읽기와 저장은 문서를 글로 한 번만 쓰고, 미리 읽은 쪽이 글을 주면 쓰지 않는다. 어느 쪽이든 읽은 문서는 저장된 상태다
 * @details 결함: 되돌리기 기준과 저장한 글을 따로 써서 129 KB 문서를 여는 프레임이 같은 직렬화를 두 번 했다.
 */
SW_TEST_CASE( EditorDocumentTest, ReadingAndSavingCaptureTheTextOnce )
{
    TestDocumentContent content;
    EditorDocument      document{ UndoBufferLimit::makeDraft() };
    document.getTextHistory().bindBaseline( SW_DELEGATE_LAMBDA( UndoRecorder::InteractionDelegate, []()
    { return EditInteraction::Commit; } ) );
    document.linkContent( content, false );
    document.acceptPath( kPathA );
    content._captureCount = 0;
    SW_REQUIRE_TRUE( document.read() );
    SW_EXPECT_EQUAL( content._captureCount, 1u );
    SW_EXPECT_EQUAL( document.getTextHistory().getSaved(), string( kPathA ) );

    document.syncTextBaseline(); // 저장 뒤와 같은 길이다(`finishSave`)
    SW_EXPECT_EQUAL( content._captureCount, 2u );

    document.acceptPath( kPathB );
    content._captureCount = 0;
    EditorDocumentPreparedRead prepared;
    prepared._text = string( kPathB );
    SW_REQUIRE_TRUE( document.read( std::move( prepared ) ) );
    SW_EXPECT_EQUAL( content._captureCount, 0u );
    SW_EXPECT_EQUAL( document.getTextHistory().getSaved(), string( kPathB ) );
    SW_EXPECT_FALSE( document.isUnsaved() );

    content._text = "edited"; // 준 글이 다음 편집의 기준이다
    document.getTextHistory().getEditRecorder().notifyEdited( "Edit" );
    SW_EXPECT_TRUE( document.isUnsaved() );
    SW_REQUIRE_TRUE( document.getStack().undo() );
    SW_EXPECT_EQUAL( content._text, string( kPathB ) );
    SW_EXPECT_FALSE( document.isUnsaved() );
}

/**
 * @brief [EditorDocumentTest] 쓴 사본 가운데 낼 목록에 없는 것만 낡았다. 저장 · 문서 바꾸기 뒤에 늦게 온 확정도 받아 다음에 지운다. 읽지 못한 동안은 지우지 않는다
 * @details 결함: 에셋 문서는 늦은 확정을 무시해, 저장한 뒤 워커가 쓴 사본이 디스크에 남아 다음 기동이 이미 저장한 일을 복구하라고 물었다.
 */
SW_TEST_CASE( EditorDocumentTest, ALateCopyIsStaleOnceTheDocumentIsClean )
{
    const ScopedFocus               scope; // 못 읽은 문서는 포커스를 앞 문서로 되돌린다
    const test::ScopedScratchDomain domain;
    const string                    path = domain.makeDiskPath( "late.txt" ).str();
    TestDocumentContent                content;
    EditorDocument                  document{ UndoBufferLimit::makeDraft() };
    document.linkContent( content, false );
    document.acceptPath( path );
    SW_REQUIRE_TRUE( document.read() );

    document.confirmCopy( path, 7 );
    SW_EXPECT_TRUE( document.isCopyWritten( path, 7 ) );
    SW_EXPECT_FALSE( document.isCopyWritten( path, 8 ) );
    SW_EXPECT_TRUE( document.takeStaleCopies( { path } ).empty() ); // 아직 미저장이라 낼 목록에 있다

    document.finishSave();
    SW_EXPECT_FALSE( document.isCopyWritten( path, 7 ) );
    SW_EXPECT_TRUE( content._listRemovedCopy.back() == path );
    document.confirmCopy( path, 7 ); // 저장 앞에 시작한 쓰기가 늦게 끝났다
    SW_EXPECT_TRUE( ( document.takeStaleCopies( {} ) == vector<string>{ path } ) );
    SW_EXPECT_TRUE( document.takeStaleCopies( {} ).empty() );

    document.confirmCopy( path, 7 );
    document.acceptPath( domain.makeDiskPath( "broken.png" ).str() );
    SW_EXPECT_LOG( "EditorDocumentPanel.CouldNotLoadSaving" );
    SW_EXPECT_FALSE( document.read() );
    SW_EXPECT_EQUAL( document.getAssetPath(), path );
    SW_EXPECT_TRUE( document.takeStaleCopies( {} ).empty() );
}

SW_TEST_FILE_END()
