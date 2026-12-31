// 문서 패널의 그리기(열기 막대 · 열기 팝업 · 문서 바꾸기 확인)와, 패널의 내용을 문서(`EditorDocument`)에 잇는 연결입니다.
#include "pch.h"

#include "Editor/Shell/GUI/Panel/EditorDocumentPanel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/File/PathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Workspace/Play/EditorSessionPolicy.h"
#include "Editor/Base/Workspace/Undo/EditSnapshotHistory.h"
#include "Editor/Base/Workspace/Undo/EditorDocument.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/Model/EditorDocumentPanelViewModel.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    class EditorDocumentPanel::OpenBar final
    {
    public:
        explicit OpenBar( EditorDocumentPanel& panel )
            : _panel{ panel }
            , _listRecentPath{}
            , _listCandidate{}
            , _listShown{}
            , _filter{}
            , _shownFilter{}
            , _bCandidatesCollected{ SW_FALSE }
            , _reserved{ 0 }
        {
        }

        void draw( const utf8* pMarkPrefix );
        /** @brief 연 문서를 최근 목록 맨 앞에 둡니다. */
        void remember( string_view assetPath ) { EditorDocumentPanel::rememberRecent( _listRecentPath, assetPath, kMaxRecentDocumentCount ); }
        /** @brief 옮긴 에셋이 최근 목록에 있으면 새 id 로 고칩니다. */
        void onAssetMoved( string_view oldPath, string_view newPath )
        {
            for ( string& recentPath : _listRecentPath )
            {
                if ( string_view{ recentPath } == oldPath )
                    recentPath = string{ newPath };
            }
        }
        const vector<string>& getRecentPaths() const { return _listRecentPath; }

    private:
        /** @brief 이 종류의 에셋 목록 팝업을 그립니다. */
        void drawPopup( const utf8* pMarkPrefix );

    private:
        EditorDocumentPanel&                    _panel;
        vector<string>                          _listRecentPath;
        vector<string>                          _listCandidate; ///< 팝업을 열 때 모은 이 종류의 에셋(에셋 id)
        vector<uint32>                          _listShown;     ///< `_filter` 를 통과한 `_listCandidate` 번호(프레임마다 다시 거르지 않는다)
        fixed_string<constant::buffer::kMax128> _filter;
        optional<string>                        _shownFilter;              ///< `_listShown` 을 만든 필터 글. 비면 후보를 다시 모은 것이라 다시 건다
        uint8                                   _bCandidatesCollected : 1; ///< 팝업을 연 뒤 후보를 모았다(에셋 색인의 첫 스캔 전에는 프레임마다 다시 묻는다)
        [[maybe_unused]] uint8                  _reserved             : 7;
    };

    class EditorDocumentPanel::DocumentContent final : public IEditorDocumentContent
    {
    public:
        explicit DocumentContent( EditorDocumentPanel& panel )
            : _panel{ panel }
        {
        }

        const utf8* getTitle() const override { return _panel.getPanelTitle(); }
        string      captureText() const override { return _panel.captureDocumentText(); }
        bool        applyText( string_view text ) override { return _panel.applyDocumentText( text ); }
        ReadResult  loadContent( string_view path ) override { return _panel.loadDocument( path ); }
        string      getDefaultPath() const override { return _panel.getDefaultDocumentPath(); }
        string      getSavePath() const override { return _panel.getSaveAssetPath(); }
        bool        isUnsaved() const override { return _panel.isDocumentDirty(); }
        void        onAssetMoved( string_view oldPath, string_view newPath ) override
        {
            _panel._pOpenBar->onAssetMoved( oldPath, newPath );
            _panel.onAssetMoved( oldPath, newPath );
        }
        void removeCopy( string_view path ) override { EditorDocumentPanelViewModel::removeCopy( path ); }
        bool takeRestoreText( string_view path, string& outText ) override { return EditorDocumentPanelViewModel::takeRestoreText( path, outText ); }

    private:
        EditorDocumentPanel& _panel;
    };

    void EditorDocumentPanel::OpenBar::draw( const utf8* pMarkPrefix )
    {
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "Open" ) } ) )
        {
            _bCandidatesCollected = SW_FALSE; // 후보는 팝업이 열 때 한 번 모은다
            _listCandidate.clear();
            _filter.clear();
            _shownFilter.reset();
            EditorInputGUI::openPopup( "##DocumentOpen" );
        }
        EditorAutomationTags::recordFormat( "%#.open", pMarkPrefix );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "DocumentOpen" ) );
        drawPopup( pMarkPrefix );

        ImGui::SameLine();
        const string& openedPath = _panel.getLoadedAssetPath();
        const utf8*   pPreview   = openedPath.empty() ? SW_LOCKEY( "EdCommon", "NoDocument" ) : openedPath.c_str();
        ImGui::SetNextItemWidth( -1.0f );
        string openPath;
        if ( const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( "##RecentDocuments", pPreview ) )
        {
            if ( _listRecentPath.empty() )
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "NoRecentDocuments" ) );
            for ( const string& path : _listRecentPath )
            {
                if ( EditorWidgets::drawSelectable( { path.c_str(), path == openedPath } ) )
                    openPath = path;
            }
        }
        if ( openPath.empty() == false )
            _panel.requestOpenDocument( openPath );
        EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "RecentDocuments" ) );
    }

    void EditorDocumentPanel::OpenBar::drawPopup( const utf8* pMarkPrefix )
    {
        const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "##DocumentOpen" );
        if ( popupScope.isOpen() == false )
            return;
        StringBuilder<constant::buffer::kMax128> markPrefix;
        markPrefix.appendFormat( "%#.open.", pMarkPrefix );
        if ( ImGui::IsWindowAppearing() )
            ImGui::SetKeyboardFocusHere();
        StringBuilder<constant::buffer::kMax256> searchMark;
        searchMark.appendFormat( "%#search", markPrefix.view() );
        constexpr float32 kSearchFieldColumns = 52.0f; ///< 글자 칸 수
        EditorWidgets::drawSearchField( "##DocumentOpenSearch", _filter, SW_LOCKEY( "EdCommon", "SearchAssetsHint" ), EditorWidth::columns( kSearchFieldColumns ), false, searchMark.c_str() );

        if ( _bCandidatesCollected == SW_FALSE )
        {
            // 에디터의 에셋 색인에서 읽는다(디스크를 걷지 않는다). 첫 스캔 전이면 다음 프레임에 다시 묻는다.
            const bool bCollected = EditorDocumentPanelViewModel::tryCollectOpenCandidates( _panel._type, SW_DELEGATE_LAMBDA( Delegate<bool( string_view )>, [this]( string_view path )
            { return _panel.canAcceptDocumentPath( path ); } ),
                                                                                            _listCandidate );
            if ( bCollected == false )
            {
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "QuickOpenIndexing" ) );
                return;
            }
            _bCandidatesCollected = SW_TRUE;
        }

        const EditorListFilter filter{ _filter.c_str() };
        // 후보는 에셋 수천이 될 수 있다 — 필터가 바뀔 때만 거르고 보이는 줄만 그린다.
        if ( _shownFilter.has_value() == false || *_shownFilter != filter.getText() )
        {
            _shownFilter = string{ filter.getText() };
            _listShown.clear();
            for ( size_t candidateIndex = 0; candidateIndex < _listCandidate.size(); ++candidateIndex )
            {
                if ( filter.matchesAny( { string_view{ _listCandidate[candidateIndex] } } ) )
                    _listShown.push_back( static_cast<uint32>( candidateIndex ) );
            }
        }
        string            openPath;
        EditorVirtualList virtualList( static_cast<int32>( _listShown.size() ) );
        while ( virtualList.step() )
        {
            for ( int32 shownIndex = virtualList.getBegin(); shownIndex < virtualList.getEnd(); ++shownIndex )
            {
                const string& path = _listCandidate[_listShown[static_cast<size_t>( shownIndex )]];
                if ( EditorWidgets::drawSelectable( { path.c_str(), path == _panel.getLoadedAssetPath() } ) )
                    openPath = path;
                EditorAutomationTags::recordFormat( "%#%#", markPrefix.view(), PathUtil::getFileNamePart( path ) );
            }
        }
        if ( _listShown.empty() )
        {
            if ( filter.isActive() )
                EditorWidgets::drawNoSearchResultHint( filter.getText() );
            else
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "NoAssetsOfType" ) );
        }
        if ( openPath.empty() == false )
        {
            _panel.requestOpenDocument( openPath );
            ImGui::CloseCurrentPopup();
        }
    }

    EditorDocumentPanel::EditorDocumentPanel( const EditorAssetType& type, EditorDocumentLoadPolicy loadPolicy, EditorTextExtent initialSize )
        : EditorDocumentPanelBase{ OwnerKey<EditorDocumentPanel>{}, initialSize }
        , _type{ type }
        , _pOpenBar{ make_unique<OpenBar>( *this ) }
        , _pDocumentContent{ make_unique<DocumentContent>( *this ) }
        , _bPreparingContent{ SW_FALSE }
        , _reserved{ 0 }
    {
        getEditorDocument().linkContent( *_pDocumentContent, loadPolicy == EditorDocumentLoadPolicy::OnOpen );
    }

    EditorDocumentPanel::~EditorDocumentPanel() = default;

    void EditorDocumentPanel::drawContent()
    {
        _bPreparingContent = prepareContentStep() ? SW_TRUE : SW_FALSE;
        if ( isPreparingContent() )
            drawPreparingContent();
        else
            drawDocumentContent();
    }

    bool EditorDocumentPanel::prepareContentStep()
    {
        const bool bHoldsEdit = isDocumentDirty() || isSwitchConfirmPending() || getDocumentCommandStack().isEditOpen();
        if ( bHoldsEdit )
            return false;
        updateFocusedDocument();
        if ( isSwitchConfirmPending() )
            return true; // 방금 되살린 사본이 미저장이라 확인 창이 떴다 — 본문이 한 번 더 그리면 창이 겹친다
        if ( isDocumentLoaded() )
            return false;
        const string previousPath = getLoadedAssetPath();
        ensureDocumentLoaded();
        return isDocumentLoaded() && getLoadedAssetPath() != previousPath;
    }

    void EditorDocumentPanel::drawDocumentOpenBar( const utf8* pMarkPrefix )
    {
        _pOpenBar->draw( pMarkPrefix );
    }

    bool EditorDocumentPanel::drawDocumentFileButton( EditorDocumentFileAction action, const utf8* pMarkPrefix, const utf8* pTooltip, EditorButtonType shape )
    {
        // 패널마다 단추 · 동작 · 표지 · 툴팁을 따로 적으면 저장 단추 하나가 저장 길을 건너뛰기 쉽다(못 읽은 문서 덮어쓰기). 언리얼 FAssetEditorToolkit 의 Save · Reload 도구 줄 자리다.
        const bool bSave    = action == EditorDocumentFileAction::Save;
        const bool bIcon    = shape == EditorButtonType::Icon;
        bool       bPressed = false;
        if ( bIcon )
            bPressed = EditorWidgets::drawInlineButton( { EditorButtonType::Icon, bSave ? "##documentSave" : "##documentReload", false, bSave ? SW_EDITOR_ICON( "Save" ) : SW_EDITOR_ICON( "Refresh" ), pTooltip } );
        else
            bPressed = EditorWidgets::drawInlineButton( { EditorButtonType::Text, bSave ? SW_LOCKEY( "EdVerb", "Save" ) : SW_LOCKEY( "EdVerb", "Reload" ) } );
        EditorAutomationTags::recordFormat( bSave ? "%#.save" : "%#.reload", pMarkPrefix );
        if ( bIcon == false && pTooltip != nullptr )
            EditorWidgets::drawTooltip( pTooltip );
        if ( bPressed && bSave )
            (void)saveDocumentAndClearDirty(); // 실패하면 dirty 가 남고 까닭은 상태 줄 · 로그에 있다
        else if ( bPressed )
            reloadDocument();
        return bPressed;
    }

    void EditorDocumentPanel::updateFocusedDocument()
    {
        EditorDocument& document = getEditorDocument();
        document.applyPendingRestore();
        if ( document.isSwitchPending() == false )
        {
            const string_view focused = getMatchingFocusedPath();
            if ( document.isNewPath( focused ) == false )
                return;
            if ( isDocumentDirty() == false )
            {
                acceptFocusedDocument();
                return;
            }
            document.requestSwitch( focused );
        }
        drawUnsavedDocumentPopup();
    }

    void EditorDocumentPanel::drawUnsavedDocumentPopup()
    {
        const EditorUnsavedChoice choice = EditorWidgets::drawUnsavedChangesModal( "##UnsavedDocumentSwitch", SW_LOCKEY( "EdText", "DocumentHasUnsavedChangesSwitchAnyway" ) );
        if ( choice == EditorUnsavedChoice::None )
            return;

        // 저장 순서는 기반 클래스가 정한다. 성공했을 때만 dirty 가 지워진다.
        const bool bActionRun = EditorSessionPolicy::applyUnsavedChoice(
            choice, [this]
        { return saveDocumentAndClearDirty(); }, [this]
        { clearDocumentDirty(); }, [this]
        { acceptFocusedDocument(); } );
        if ( bActionRun )
            return;
        getEditorDocument().cancelSwitch();
        if ( choice == EditorUnsavedChoice::Cancel )
            getEditorDocument().restoreFocus();
    }

    // 문서에 넘기는 길
    void EditorDocumentPanel::requestOpenDocument( string_view assetPath )
    {
        EditorDocumentPanelViewModel::setFocusedPath( assetPath );
    }

    const vector<string>& EditorDocumentPanel::getRecentDocumentPaths() const
    {
        return _pOpenBar->getRecentPaths();
    }

    const string& EditorDocumentPanel::getLoadedAssetPath() const
    {
        return getEditorDocument().getAssetPath();
    }

    bool EditorDocumentPanel::isDocumentLoaded() const
    {
        return getEditorDocument().isRead();
    }

    bool EditorDocumentPanel::isDocumentLoadFailed() const
    {
        return getEditorDocument().isReadFailed();
    }

    bool EditorDocumentPanel::isSwitchConfirmPending() const
    {
        return getEditorDocument().isSwitchPending();
    }

    string_view EditorDocumentPanel::getMatchingFocusedPath() const
    {
        const string_view focused = EditorDocumentPanelViewModel::getFocusedPath();
        return isDocumentPathAccepted( focused ) ? focused : string_view{};
    }

    bool EditorDocumentPanel::isDocumentPathAccepted( string_view assetPath ) const
    {
        return EditorAssetTypeRegistry::matches( _type, assetPath ) && canAcceptDocumentPath( assetPath ); // 빈 경로는 어느 종류에도 맞지 않는다
    }

    const utf8* EditorDocumentPanel::getPanelTitle() const
    {
        return EditorAssetTypeRegistry::getPanelTitle( _type );
    }

    void EditorDocumentPanel::acceptFocusedDocument()
    {
        getEditorDocument().acceptPath( getMatchingFocusedPath() );
    }

    void EditorDocumentPanel::reloadDocument()
    {
        // 첫 읽기(`EditorDocumentLoadPolicy::OnOpen`) · 그리기 전 Reload 도 포커스 문서를 연다
        if ( getEditorDocument().hasNoPath() )
            acceptFocusedDocument();
        readAcceptedDocument( EditorDocumentPreparedRead{} );
    }

    void EditorDocumentPanel::ensureDocumentLoaded()
    {
        if ( isDocumentLoaded() )
            return;
        if ( getEditorDocument().hasNoPath() )
            acceptFocusedDocument();
        EditorDocumentPreparedRead prepared{};
        if ( prepareDocumentRead( getEditorDocument().getNextReadPath(), prepared ) )
            readAcceptedDocument( std::move( prepared ) );
        else
            requestAnimationFrame(); // 끝난 읽기를 받을 프레임이 온다(에디터 유휴로 들지 않는다)
    }

    bool EditorDocumentPanel::prepareDocumentRead( string_view /*path*/, EditorDocumentPreparedRead& /*outPrepared*/ )
    {
        return true;
    }

    void EditorDocumentPanel::readAcceptedDocument( EditorDocumentPreparedRead prepared )
    {
        EditorDocument& document = getEditorDocument();
        if ( document.read( std::move( prepared ) ) )
            _pOpenBar->remember( document.getAssetPath() );
    }

    void EditorDocumentPanel::collectFilesToSave( vector<DiskPath>& outListPath ) const
    {
        appendFileToSave( getSaveAssetPath(), outListPath );
    }

    void EditorDocumentPanel::collectFileTexts( vector<EditorDocumentFileText>& outListFile ) const
    {
        const EditorDocument& document = getEditorDocument();
        if ( document.hasReadAsset() == false )
            return;
        string text = captureDocumentText();
        outListFile.push_back( EditorDocumentFileText{ document.getAssetPath(), text.empty() ? optional<string>{} : optional<string>{ std::move( text ) } } );
    }

    void EditorDocumentPanel::appendFileToSave( string_view path, vector<DiskPath>& outListPath )
    {
        const optional<DiskPath> diskPath = toDocumentDiskPath( path );
        if ( diskPath.has_value() )
            outListPath.push_back( *diskPath );
    }

    bool EditorDocumentPanel::validateSaveAsTarget( string_view assetPath ) const
    {
        return getEditorDocument().validateSaveTarget( assetPath );
    }

    bool EditorDocumentPanel::prepareDocumentForSave()
    {
        return getEditorDocument().prepareSave();
    }

    bool EditorDocumentPanel::saveDocument( AssetWriter& writer )
    {
        const optional<DiskPath> diskPath = toDocumentDiskPath( getSaveAssetPath() );
        const string             text     = captureDocumentText();
        return diskPath.has_value() && text.empty() == false && writer.writeText( *diskPath, text ) == AssetWriteResult::Written;
    }

    void EditorDocumentPanel::onDocumentSaved()
    {
        EditorDocument& document = getEditorDocument();
        document.finishSave();
        _pOpenBar->remember( document.getAssetPath() ); // 다른 이름 저장이면 새 자리다
    }

    optional<DiskPath> EditorDocumentPanel::toDocumentDiskPath( string_view assetPath )
    {
        return assetPath.empty() ? nullopt : EditorPaths::resolveWritePath( assetPath );
    }

    const DocumentEditRecorder& EditorDocumentPanel::getDocumentEditRecorder() const
    {
        return getEditorDocument().getTextHistory().getEditRecorder();
    }

    void EditorDocumentPanel::resetDocumentHistory()
    {
        getEditorDocument().clearHistory();
    }

    void EditorDocumentPanel::syncDocumentUndoBaseline()
    {
        getEditorDocument().syncTextBaseline();
    }

    expected<void> EditorDocumentPanel::validateUndoRoundTrip()
    {
        return getEditorDocument().validateUndoRoundTrip();
    }

    void EditorDocumentPanel::rememberRecent( vector<string>& inoutListPath, string_view assetPath, size_t maxCount )
    {
        if ( assetPath.empty() )
            return;
        string path{ assetPath }; // 지우기 전에 복사한다 — @p assetPath 가 목록 안의 글을 가리킬 수 있다
        VectorUtil::removeValue( inoutListPath, path );
        inoutListPath.insert( inoutListPath.begin(), std::move( path ) );
        if ( inoutListPath.size() > maxCount )
            inoutListPath.resize( maxCount );
    }
} // namespace sw::editor
