// EditorDocumentPanelStackTest — 문서 패널마다 되돌리기 스택이 하나다(감사 E-3): 문서 편집은 그 문서의 스택에만 쌓여 메인(씬) 스택의 플레이 경계(`suspendHistory`)와 무관하고,
// 그 스택으로 되돌리면 글과 dirty 가 돌아오며, 문서를 다시 읽으면 앞 글의 기록을 비운다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/DocumentEditRecorder.h"
#include "Editor/Shell/GUI/Panel/EditorDocumentPanel.h"
#include "Editor/Shell/GUI/Panel/EditorGraphDocumentPanel.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"

#include "Engine/Gameplay/Dialogue/DialogueGraphAsset.h"
#include "Engine/Rendering/Visual/2D/Sprite/SpriteClipAsset.h"

#include "Framework/TestCaseRegistration.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorDocumentPanelStack )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorPanelCollectionSubsystemTestAccess @brief `EditorPanelCollectionSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorPanelCollectionSubsystemTestAccess
    {
        static constexpr const utf8* kChoosePanelForDocument = "choosePanelForDocument";

        static EditorPanel* choosePanelForDocument( const vector<EditorPanel*>& listPanel, string_view assetPath ) { return test::ReflectedMethod<EditorPanel*( const vector<EditorPanel*>&, string_view )>::callStatic<EditorPanelCollectionSubsystem>( kChoosePanelForDocument, listPanel, assetPath ); }
    };

    /** @brief 글 한 줄이 문서인 시험용 문서 패널입니다. 그리지 않고 편집 · 되돌리기 · 다시 읽기만 부른다. */
    class StackTestPanel final : public EditorDocumentPanel
    {
    public:
        StackTestPanel()
            : EditorDocumentPanel{ EditorAssetType{}, EditorDocumentLoadPolicy::OnFocus }
            , _bLossyApply{ SW_FALSE }
            , _bRejectApply{ SW_FALSE }
        {
        }

        using EditorDocumentPanel::getDocumentCommandStack;
        using EditorDocumentPanel::syncDocumentUndoBaseline;

        /** @brief 글을 @p text 로 바꾸고 편집을 알립니다. */
        void edit( string_view text )
        {
            _text = string{ text };
            getDocumentEditRecorder().notifyEdited( "Probe Edit" ); // 패널의 Model 이 하는 일 — 창구로 알린다
        }
        /** @brief 디스크에서 다시 읽은 것처럼 @p text 로 문서를 읽습니다(`reloadDocument`). */
        void reloadFrom( string_view text )
        {
            _diskText = string{ text };
            EditorDocumentPanel::reloadDocument();
        }
        const string& getText() const { return _text; }
        /** @brief 글을 적용할 때 끝 글자를 잃게 합니다 — 적용 → 직렬화가 같은 글이 아닌 패널(되돌리기가 문서를 다른 상태로 돌린다)을 흉내 낸다. */
        void makeApplyLossy() { _bLossyApply = SW_TRUE; }
        /** @brief 글을 읽지 못하는 패널을 흉내 냅니다 — 적용이 문서를 그대로 두고 false 를 돌려준다. */
        void setRejectApply( bool bReject ) { _bRejectApply = bReject ? SW_TRUE : SW_FALSE; }

    protected:
        void               drawDocumentContent() override {}
        [[nodiscard]] bool saveDocument( AssetWriter& /*writer*/ ) override { return true; }
        string             captureDocumentText() const override { return _text; }
        bool               applyDocumentText( string_view text ) override
        {
            if ( _bRejectApply == SW_TRUE )
                return false;
            _text = string{ _bLossyApply == SW_TRUE && text.empty() == false ? text.substr( 0, text.size() - 1 ) : text };
            return true;
        }

    private:
        ReadResult loadDocument( string_view /*path*/ ) override
        {
            _text = _diskText;
            return ReadResult::Read;
        }

    private:
        string _text{ "a" };
        string _diskText{ "a" };
        uint8  _bLossyApply  : 1;
        uint8  _bRejectApply : 1;
    };

    /** @brief 작업 공간 포커스로 문서를 바꾸는 시험용 패널입니다. 이름이 `broken` 으로 끝나는 문서는 읽지 못한다. */
    class FocusTestPanel final : public EditorDocumentPanel
    {
    public:
        FocusTestPanel()
            : EditorDocumentPanel{ EditorAssetType{ SpriteClipAsset::kAssetType }, EditorDocumentLoadPolicy::OnFocus }
        {
        }

        using EditorDocumentPanel::canSaveDocument;
        using EditorDocumentPanel::ensureDocumentLoaded;
        using EditorDocumentPanel::getLoadedAssetPath;
        using EditorDocumentPanel::getRecentDocumentPaths;
        using EditorDocumentPanel::isDocumentLoadFailed;
        using EditorDocumentPanel::reloadDocument;
        using EditorDocumentPanel::updateFocusedDocument;
        const string& getText() const { return _text; }

    protected:
        void               drawDocumentContent() override {}
        [[nodiscard]] bool saveDocument( AssetWriter& /*writer*/ ) override { return true; }
        string             captureDocumentText() const override { return _text; }
        bool               applyDocumentText( string_view text ) override
        {
            _text = string{ text };
            return true;
        }

    private:
        ReadResult loadDocument( string_view path ) override
        {
            if ( StringUtil::endsWith( path, "broken.png" ) )
                return ReadResult::Invalid;
            _text = string{ path };
            return ReadResult::Read;
        }

    private:
        string _text;
    };

    /** @brief 받는 접미사와 넓이만 정해 둔 Data 문서 패널입니다(여는 창 고르기 테스트). */
    class ScopeTestPanel final : public EditorDocumentPanel
    {
    public:
        ScopeTestPanel( const utf8* pSuffix, EditorDocumentScope scope )
            : EditorDocumentPanel{ EditorAssetType{ EditorAssetTypeIDs::kData }, EditorDocumentLoadPolicy::OnFocus }
            , _pSuffix{ pSuffix }
            , _scope{ scope }
        {
        }

        EditorDocumentScope getDocumentScope() const override { return _scope; }

    protected:
        void drawDocumentContent() override {}
        bool canAcceptDocumentPath( string_view assetPath ) const override { return StringUtil::endsWith( assetPath, _pSuffix ); }

    private:
        ReadResult loadDocument( string_view /*path*/ ) override { return ReadResult::Read; }

    private:
        const utf8*         _pSuffix;
        EditorDocumentScope _scope;
    };

    /** @brief 디스크 대신 노드 id 하나로 그래프를 읽는 그래프 문서 패널입니다. 캔버스는 그리지 않는다. */
    class GraphTestPanel final : public EditorGraphDocumentPanel<DialogueGraphAsset>
    {
    public:
        uint32 _diskNodeID{ 7 };
        uint32 _appliedCount{ 0 };
        uint8  _bDiskMalformed : 1;

        GraphTestPanel()
            : EditorGraphDocumentPanel{ EditorAssetType{ DialogueGraphAsset::kAssetType }, "Move Probe Nodes", []( ax::NodeEditor::EditorContext* ) {} }
            , _bDiskMalformed{ SW_FALSE }
        {
        }

        using EditorDocumentPanel::isDocumentLoadFailed;
        using EditorDocumentPanel::reloadDocument;
        using EditorGraphDocumentPanel::applyDocumentText;

        /** @brief 열린 그래프가 노드 @p nodeID 하나뿐이면 true 입니다. */
        bool hasOnlyNode( uint32 nodeID ) const { return _graph._listNode.size() == 1 && _graph._listNode[0]._id == nodeID; }

    protected:
        void               drawDocumentContent() override {}
        [[nodiscard]] bool saveDocument( AssetWriter& /*writer*/ ) override { return true; }
        void               ensureDefaults() override
        {
            NodeType node{};
            node._id = 1;
            _graph._listNode.push_back( node );
        }

    private:
        ReadResult readGraph( string_view /*path*/, DialogueGraphAsset& outStaged ) const override
        {
            if ( _bDiskMalformed == SW_TRUE )
                return ReadResult::Invalid;
            NodeType node{};
            node._id = _diskNodeID;
            outStaged._listNode.push_back( node );
            return ReadResult::Read;
        }
        void onGraphApplied( string_view /*path*/ ) noexcept override { ++_appliedCount; }
    };

    /** @brief 저장 자리를 경로 칸(`setSaveAsPath`)으로 바꿀 수 있는 시험용 패널입니다. 쓰기는 기반이 내준 자리에만 한다. */
    class SaveAsTestPanel final : public EditorDocumentPanel
    {
    public:
        explicit SaveAsTestPanel( string openPath )
            : EditorDocumentPanel{ EditorAssetType{}, EditorDocumentLoadPolicy::OnFocus }
            , _openPath{ std::move( openPath ) }
            , _bFailsToWrite{ SW_FALSE }
        {
        }

        using EditorDocumentPanel::getLoadedAssetPath;
        using EditorDocumentPanel::getRecentDocumentPaths;

        void open() { EditorDocumentPanel::reloadDocument(); }
        void edit( string_view text )
        {
            _text = string{ text };
            getDocumentEditRecorder().notifyEdited( "Probe Edit" );
        }
        void setSaveAsPath( string_view path ) { _saveAsPath = string{ path }; }
        void setFailsToWrite( bool bFails ) { _bFailsToWrite = bFails ? SW_TRUE : SW_FALSE; }

    protected:
        void               drawDocumentContent() override {}
        string             getSaveAssetPath() const override { return _saveAsPath.empty() ? EditorDocumentPanel::getSaveAssetPath() : _saveAsPath; }
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) override
        {
            vector<DiskPath> listPath;
            appendFileToSave( getSaveAssetPath(), listPath ); // 시험 경로는 절대 경로다
            return _bFailsToWrite == SW_FALSE && listPath.empty() == false && writer.writeText( listPath.front(), _text ) == AssetWriteResult::Written;
        }
        string captureDocumentText() const override { return _text; }
        bool   applyDocumentText( string_view text ) override
        {
            _text = string{ text };
            return true;
        }

    private:
        ReadResult loadDocument( string_view /*path*/ ) override { return ReadResult::Missing; }

    private:
        string getDefaultDocumentPath() const override { return _openPath; }

    private:
        string _openPath;
        string _saveAsPath;
        string _text{ "a" };
        uint8  _bFailsToWrite : 1;
    };
} // namespace

/** @brief [EditorDocumentPanelStackTest] 문서 편집은 그 문서의 스택에만 쌓이고 메인 스택 수는 그대로다. 그 스택의 undo 가 글과 dirty 를 돌린다 */
SW_TEST_CASE( EditorDocumentPanelStackTest, EditGoesToTheDocumentStack )
{
    const CommandStack* const pMain           = editor::EditorSubsystem::findSubsystem<CommandStack>(); // 에디터 범위의 메인 스택(없는 호스트면 비교를 건너뛴다)
    const size_t              mainCountBefore = pMain != nullptr ? pMain->getCommandCount() : 0u;

    StackTestPanel panel;
    panel.syncDocumentUndoBaseline();
    panel.edit( "ab" );

    CommandStack& stack = panel.getDocumentCommandStack();
    SW_REQUIRE_TRUE( &stack != pMain ); // 플레이 경계(`suspendHistory`)는 메인 스택만 맡는다 — 문서 스택은 다른 객체라 넘는다
    SW_REQUIRE_EQUAL( 1u, stack.getCommandCount() );
    SW_EXPECT_TRUE( panel.isDocumentDirty() );
    if ( pMain != nullptr )
        SW_EXPECT_EQUAL( mainCountBefore, pMain->getCommandCount() ); // 예전에는 미리보기 없는 문서 패널이 메인 스택에 쌓아 플레이 경계가 함께 버렸다

    stack.undo();
    SW_EXPECT_TRUE( panel.getText() == "a" );
    SW_EXPECT_FALSE( panel.isDocumentDirty() ); // 저장한 글로 돌아왔다
    stack.redo();
    SW_EXPECT_TRUE( panel.getText() == "ab" );
    SW_EXPECT_TRUE( panel.isDocumentDirty() );
}

/** @brief [EditorDocumentPanelStackTest] 문서를 다시 읽으면 그 문서의 기록을 비운다 — 앞 글의 구간을 새 글에 붙이면 문서가 깨진다 */
SW_TEST_CASE( EditorDocumentPanelStackTest, ReloadClearsTheDocumentStack )
{
    StackTestPanel panel;
    panel.syncDocumentUndoBaseline();
    panel.edit( "abc" );
    SW_REQUIRE_EQUAL( 1u, panel.getDocumentCommandStack().getCommandCount() );

    panel.reloadFrom( "rewritten on disk" );
    SW_EXPECT_EQUAL( 0u, panel.getDocumentCommandStack().getCommandCount() );
    SW_EXPECT_TRUE( panel.getText() == "rewritten on disk" );
    SW_EXPECT_FALSE( panel.isDocumentDirty() );
}

/** @brief [EditorDocumentPanelStackTest] 되돌리기 왕복(감사 E-16): 적용 → 직렬화가 같은 글이면 통과, 글을 잃는 적용이면 실패다 — 전수 시나리오(`panel.expectUndoRoundTrip`)가 이 답을 본다 */
SW_TEST_CASE( EditorDocumentPanelStackTest, UndoRoundTripCatchesLossyApply )
{
    StackTestPanel panel;
    panel.syncDocumentUndoBaseline();
    panel.edit( "abc" );
    SW_EXPECT_TRUE( panel.validateUndoRoundTrip().has_value() );

    panel.makeApplyLossy();
    SW_EXPECT_FALSE( panel.validateUndoRoundTrip().has_value() );
}

/** @brief [EditorDocumentPanelStackTest] 글을 적용하지 못한 되돌리기는 스택 위치 · 글 · dirty 를 그대로 두고, 적용할 수 있게 되면 그 단계부터 다시 된다 */
SW_TEST_CASE( EditorDocumentPanelStackTest, RefusedApplyKeepsTheStackPosition )
{
    StackTestPanel panel;
    panel.syncDocumentUndoBaseline();
    panel.edit( "ab" );
    CommandStack& stack = panel.getDocumentCommandStack();

    panel.setRejectApply( true );
    SW_EXPECT_LOG( "CommandStack.UndoNotApplied" );
    SW_EXPECT_FALSE( stack.undo() );
    SW_EXPECT_EQUAL( size_t{ 1 }, stack.getCurrentIndex() ); // 옮기면 글은 "ab" 인데 스택은 저장한 판이라 깨끗하다고 보인다
    SW_EXPECT_TRUE( panel.getText() == "ab" );
    SW_EXPECT_TRUE( panel.isDocumentDirty() );

    panel.setRejectApply( false );
    SW_EXPECT_TRUE( stack.undo() );
    SW_EXPECT_TRUE( panel.getText() == "a" );
    SW_EXPECT_FALSE( panel.isDocumentDirty() );
}

/** @brief [EditorDocumentPanelStackTest] 읽지 못한 문서로 바꾸면 열린 경로 · 글 · 포커스 · 최근 목록이 앞 문서 그대로이고 저장만 막힌다. 다시 읽기로 앞 문서가 풀린다 */
SW_TEST_CASE( EditorDocumentPanelStackTest, AFailedSwitchKeepsTheOpenPath )
{
    EditorWorkspaceSubsystem& workspace   = editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>();
    const string              focusBefore = workspace.getFocusedAssetPath();
    const string              good        = "raw/common/textures/good.png";
    FocusTestPanel            panel;

    workspace.setFocusedAssetPath( good.c_str() );
    panel.updateFocusedDocument();
    panel.ensureDocumentLoaded();
    SW_REQUIRE_TRUE( panel.getLoadedAssetPath() == good );

    SW_EXPECT_LOG( "EditorDocumentPanel.CouldNotLoadSaving" );
    workspace.setFocusedAssetPath( "raw/common/textures/broken.png" );
    panel.updateFocusedDocument();
    SW_EXPECT_TRUE( panel.getLoadedAssetPath() == good ); // 받아들이기는 경로를 바꾸지 않는다
    panel.ensureDocumentLoaded();
    SW_EXPECT_TRUE( panel.isDocumentLoadFailed() );
    SW_EXPECT_FALSE( panel.canSaveDocument() );
    SW_EXPECT_TRUE( panel.getLoadedAssetPath() == good );
    SW_EXPECT_TRUE( panel.getText() == good );
    SW_EXPECT_TRUE( workspace.getFocusedAssetPath() == good ); // 다음 그리기가 같은 파일을 다시 읽지 않는다
    SW_EXPECT_EQUAL( size_t{ 1 }, panel.getRecentDocumentPaths().size() );

    panel.reloadDocument();
    SW_EXPECT_FALSE( panel.isDocumentLoadFailed() );
    SW_EXPECT_TRUE( panel.getLoadedAssetPath() == good );
    workspace.setFocusedAssetPath( focusBefore.c_str() );
}

/** @brief [EditorDocumentPanelStackTest] 한 파일을 여러 창이 받으면 전용 창 → 열린 범용 창 → 좁은 범용 창 차례로 연다. 등록 차례와 무관하고, 받는 창이 없으면 고르지 않는다 */
SW_TEST_CASE( EditorDocumentPanelStackTest, TheNarrowestPanelOpensADataFile )
{
    ScopeTestPanel             table{ ".xml", EditorDocumentScope::AnyData };
    ScopeTestPanel             catalog{ "s.xml", EditorDocumentScope::Catalog };
    ScopeTestPanel             dedicated{ ".boards.xml", EditorDocumentScope::Dedicated };
    const vector<EditorPanel*> listPanel{ &table, &catalog, &dedicated };

    const auto choose = [&listPanel]( string_view path )
    { return EditorPanelCollectionSubsystemTestAccess::choosePanelForDocument( listPanel, path ); };

    SW_EXPECT_TRUE( choose( "game/a.boards.xml" ) == &dedicated );
    SW_EXPECT_TRUE( choose( "game/a.items.xml" ) == &catalog );
    SW_EXPECT_TRUE( choose( "game/a.xml" ) == &table );
    SW_EXPECT_TRUE( choose( "game/a.json" ) == nullptr );
    SW_EXPECT_TRUE( choose( "" ) == nullptr );

    table.setOpen( true ); // 표로 보던 사람의 창을 두고 새 창을 열지 않는다. 전용 창은 닫혀 있어도 먼저다
    SW_EXPECT_TRUE( choose( "game/a.items.xml" ) == &table );
    SW_EXPECT_TRUE( choose( "game/a.boards.xml" ) == &dedicated );
    catalog.setOpen( true );
    SW_EXPECT_TRUE( choose( "game/a.items.xml" ) == &catalog );
}

/** @brief [EditorDocumentPanelStackTest] 패널을 모두 되돌리면 새 프로세스의 가시성이다 — 열린 채 시작하는 도구 패널도 열린다. 도구만 되돌리면 도구는 모두 닫힌다 */
SW_TEST_CASE( EditorDocumentPanelStackTest, ResetAllPanelsRestoresTheStartVisibility )
{
    EditorPanelCollectionSubsystem panels;
    panels.registerDefaultPanels();
    SW_REQUIRE_FALSE( panels.getPanels().empty() );
    bool bToolStartsOpen{ false };
    for ( const EditorPanelCollectionSubsystem::Entry& entry : panels.getPanels() )
    {
        SW_REQUIRE_NOT_NULL( entry._pInstance.get() );
        bToolStartsOpen = bToolStartsOpen || ( entry._category != EditorPanelCategory::Core && entry._bOpenByDefault );
        entry._pInstance->setOpen( entry._bOpenByDefault == false );
    }
    SW_EXPECT_TRUE( bToolStartsOpen ); // Prefab Overrides — 없어지면 아래 비교가 이 경우를 보지 못한다

    (void)panels.resetAllPanels();
    for ( const EditorPanelCollectionSubsystem::Entry& entry : panels.getPanels() )
    {
        SW_EXPECT_EQUAL( entry._bOpenByDefault, entry._pInstance->isOpen() );
    }

    (void)panels.resetOptionalPanels();
    for ( const EditorPanelCollectionSubsystem::Entry& entry : panels.getPanels() )
    {
        SW_EXPECT_EQUAL( entry._category == EditorPanelCategory::Core && entry._bOpenByDefault, entry._pInstance->isOpen() );
    }
}

/** @brief [EditorDocumentPanelStackTest] 그래프 문서를 읽지 못하면 열린 그래프 · 패널 상태(넘겨받기 뒤 정리)가 그대로이고, 읽으면 새 그래프를 넘겨받는다 */
SW_TEST_CASE( EditorDocumentPanelStackTest, AFailedGraphReadKeepsTheGraph )
{
    GraphTestPanel panel;
    panel.reloadDocument();
    SW_REQUIRE_TRUE( panel.hasOnlyNode( 7 ) );
    SW_REQUIRE_EQUAL( 1u, panel._appliedCount );

    SW_EXPECT_LOG( "EditorDocumentPanel.CouldNotLoadSaving" );
    panel._bDiskMalformed = SW_TRUE;
    panel.reloadDocument();
    SW_EXPECT_TRUE( panel.isDocumentLoadFailed() );
    SW_EXPECT_TRUE( panel.hasOnlyNode( 7 ) );
    SW_EXPECT_EQUAL( 1u, panel._appliedCount );

    panel._bDiskMalformed = SW_FALSE;
    panel._diskNodeID     = 9;
    panel.reloadDocument();
    SW_EXPECT_FALSE( panel.isDocumentLoadFailed() );
    SW_EXPECT_TRUE( panel.hasOnlyNode( 9 ) );
    SW_EXPECT_EQUAL( 2u, panel._appliedCount );
}

/**
 * @brief [EditorDocumentPanelStackTest] 읽지 못한 되돌리기 글은 오류로 거절되고 편집 중인 그래프가 남는다. 빈 글은 기본 노드로 시작한다
 * @details 기본 그래프로 갈면 편집이 사라지고 다음 저장이 그것을 덮는다(`EditorGraphDocumentPanel::applyDocumentText`).
 */
SW_TEST_CASE( EditorDocumentPanelStackTest, UnreadableUndoTextKeepsTheGraph )
{
    GraphTestPanel panel;
    panel.reloadDocument();
    SW_REQUIRE_TRUE( panel.hasOnlyNode( 7 ) );

    SW_EXPECT_LOG( "Dialogue.StartNodeCount" ); // 시작 노드 없는 그래프라 읽기가 진다
    SW_EXPECT_LOG( "EditorGraphDocumentPanel.GraphUndoSnapshotUnreadable" );
    SW_EXPECT_FALSE( panel.applyDocumentText( R"(<DialogueGraphAsset><_listNode><DialogueAssetNode _id="1" _type="End" /></_listNode></DialogueGraphAsset>)" ) );
    SW_EXPECT_TRUE( panel.hasOnlyNode( 7 ) );

    SW_EXPECT_TRUE( panel.applyDocumentText( "" ) );
    SW_EXPECT_TRUE( panel.hasOnlyNode( 1 ) ); // `ensureDefaults`
}

/** @brief [EditorDocumentPanelStackTest] 다른 이름 저장이 성공하면 열린 경로 · 최근 목록이 새 자리다. 있는 파일 자리 · 쓰기 실패는 거절되고 열린 경로가 그대로다 */
SW_TEST_CASE( EditorDocumentPanelStackTest, SaveAsMovesTheOpenPath )
{
    EditorWorkspaceSubsystem&       workspace   = editor::EditorSubsystem::getSubsystem<EditorWorkspaceSubsystem>();
    const string                    focusBefore = workspace.getFocusedAssetPath();
    const test::ScopedScratchDomain domain;
    const string                    opened = domain.makeDiskPath( "opened.txt" ).str();
    const string                    copy   = domain.makeDiskPath( "copy.txt" ).str();
    const AbsolutePath              taken  = domain.makeDiskPath( "taken.txt" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( taken, "keep" ).has_value() );
    SaveAsTestPanel panel{ opened };
    panel.open();
    SW_REQUIRE_TRUE( panel.getLoadedAssetPath() == opened );

    panel.edit( "ab" );
    panel.setSaveAsPath( copy );
    SW_REQUIRE_TRUE( panel.saveDocumentAndClearDirty() );
    SW_EXPECT_TRUE( panel.getLoadedAssetPath() == copy ); // 감시 · 핫 리로드 · 자동 저장 사본도 이 경로를 본다
    SW_REQUIRE_FALSE( panel.getRecentDocumentPaths().empty() );
    SW_EXPECT_TRUE( panel.getRecentDocumentPaths().front() == copy );
    SW_EXPECT_FALSE( panel.isDocumentDirty() );

    panel.edit( "abc" );
    panel.setSaveAsPath( taken.str() );
    SW_EXPECT_LOG( "AssetWriter.TargetExists" );
    SW_EXPECT_FALSE( panel.saveDocumentAndClearDirty() ); // 연 문서가 아닌 있는 파일은 덮지 않는다
    SW_EXPECT_TRUE( panel.getLoadedAssetPath() == copy );
    string takenText;
    SW_EXPECT_TRUE( FileUtil::readTextFile( taken, takenText ).has_value() && takenText == "keep" );

    panel.setSaveAsPath( domain.makeDiskPath( "failed.txt" ).str() );
    panel.setFailsToWrite( true );
    SW_EXPECT_FALSE( panel.saveDocumentAndClearDirty() );
    SW_EXPECT_TRUE( panel.getLoadedAssetPath() == copy ); // 쓰지 못한 자리로 옮기지 않는다
    SW_EXPECT_TRUE( panel.isDocumentDirty() );
    workspace.setFocusedAssetPath( focusBefore.c_str() );
}

SW_TEST_FILE_END()
